// TickScope validate: rebuilds the L3 book from captured packets and checks it against CME
// over long stretches (a whole night of warm-up, several days, every security).
//
//   validate [--book hash|baseline|flat|pool] [--begin T] [--from T] [--to T] [--bucket MIN]
//            [--front SID] [--out report.json] file.slim ...
//
//   T is UTC, e.g. 2025-03-27T13:30 (08:30 CT in daylight time).
//   --begin   ignore packets before T: the book starts empty here (default: first packet)
//   --from/--to  the summary window (default: everything); buckets cover everything
//   --bucket  bucket length in minutes for the time series (default 60)
//   --front   the security reported on its own (default: the outright with the largest traded volume)
//
// Files may overlap (e.g. an hourly archive file and the 10-minute slices of the same hour):
// packets are sorted by capture time and repeated MDP sequence numbers are dropped.
//
// Checks, at the end of every matching event:
//   levels  every price level in CME's MBP-10 (template 46) vs the L3 book at that price
//           (quantity and order count), for every security. A mismatch is "missing" (the L3
//           book has less quantity: orders it never saw), "extra" (more), or "count" (same
//           quantity, different number of orders).
//   queue   every resting order a trade fills (template 48) must be first in its queue (FIFO),
//           judged at the end of the event. Fills of orders the book never saw are counted
//           separately ("unknown"): that share shows how complete the book is.
//   crossed the front month's best bid >= best ask in the L3 book (normal in pre-open, where
//           orders are accepted but not matched; never in continuous trading)
#include <algorithm>
#include <cinttypes>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fstream>
#include <map>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

#include "tickscope/book_baseline.hpp"
#include "tickscope/book_flat.hpp"
#include "tickscope/book_pool.hpp"
#include "tickscope/mbp10.hpp"
#include "tickscope/mdp3.hpp"
#include "tickscope/pipeline.hpp"

using namespace tickscope;

struct Options {
    std::string book = "hash";
    uint64_t begin = 0, from = 0, to = UINT64_MAX;
    uint64_t bucket_ns = 3600ull * 1'000'000'000ull;
    int32_t front = -1;
    std::string out_path;
    std::vector<std::string> files;
};

static uint64_t parse_utc(const char* s) {
    std::tm tm{};
    int sec = 0;
    if (std::sscanf(s, "%d-%d-%dT%d:%d:%d", &tm.tm_year, &tm.tm_mon, &tm.tm_mday, &tm.tm_hour, &tm.tm_min, &sec) < 5) {
        std::fprintf(stderr, "bad time %s (want YYYY-MM-DDTHH:MM)\n", s);
        std::exit(2);
    }
    tm.tm_year -= 1900;
    tm.tm_mon -= 1;
    tm.tm_sec = sec;
    return uint64_t(timegm(&tm)) * 1'000'000'000ull;
}

static std::string utc(uint64_t ns) {
    const time_t t = time_t(ns / 1'000'000'000ull);
    char b[32];
    std::strftime(b, sizeof b, "%Y-%m-%dT%H:%M:%S", std::gmtime(&t));
    return b;
}

struct Stat {
    uint64_t levels = 0, matched = 0, missing = 0, extra = 0, count_only = 0;
    uint64_t f_levels = 0, f_matched = 0;                 // front month only
    uint64_t f_events = 0, f_crossed = 0;                 // front month: events, crossed L3 book
    uint64_t q_checked = 0, q_front = 0;                  // resting fills found in the book: at front?
    uint64_t q_resting = 0, q_unknown = 0;                // all resting fills, those never seen
    uint64_t f_by_level[10] = {}, f_by_level_match[10] = {};
    void add(const Stat& o) {
        levels += o.levels; matched += o.matched; missing += o.missing; extra += o.extra; count_only += o.count_only;
        f_levels += o.f_levels; f_matched += o.f_matched; f_events += o.f_events; f_crossed += o.f_crossed;
        q_checked += o.q_checked; q_front += o.q_front; q_resting += o.q_resting; q_unknown += o.q_unknown;
        for (int j = 0; j < 10; ++j) { f_by_level[j] += o.f_by_level[j]; f_by_level_match[j] += o.f_by_level_match[j]; }
    }
};

static double pct(uint64_t a, uint64_t b) { return b ? 100.0 * double(a) / double(b) : 0.0; }

struct StatusChange {
    uint64_t ts;
    char group[7];
    int32_t sid;
    uint8_t status, event;
};

// Security status (template 30) for the ES groups: shows close, pre-open, no-cancel and open.
static void scan_status(const Packet& pk, std::vector<StatusChange>& out) {
    const uint8_t* p = pk.data;
    uint32_t off = 12;
    while (off + 10 <= pk.len) {
        const uint16_t size = rd<uint16_t>(p + off);
        if (size < 10 || off + size > pk.len) return;
        if (rd<uint16_t>(p + off + 4) == 30 && size >= 10 + 30) {
            const uint8_t* b = p + off + 10;
            StatusChange s{pk.capture_ns, {}, rd<int32_t>(b + 20), b[27], b[29]};
            std::memcpy(s.group, b + 8, 6);
            if (out.size() < 400) out.push_back(s);
        }
        off += size;
    }
}

template <class Book>
static int run(const Options& opt, const std::vector<Packet>& packets, uint64_t dropped_dups) {
    Book book;
    if constexpr (requires(Book b) { b.set_tick(0, 1); }) {
        for (auto& [sid, t] : derive_ticks(packets)) book.set_tick(sid, t);
    }
    // front month: the outright with the largest traded volume (calendar spreads trade at a
    // difference of prices, far below 1000 index points, and are skipped)
    int32_t front = opt.front;
    if (front < 0) {
        std::unordered_map<int32_t, int64_t> vol;
        Frames fr;
        Events ev;
        for (const auto& pk : packets) {
            frame_packet<true>(pk.data, pk.len, fr);
            ev.clear();
            decode_frames(fr, ev);
            for (const auto& t : ev.trades)
                if (t.price > 1000 * 100'000'000'000ll) vol[t.security_id] += t.qty;
        }
        int64_t best = -1;
        for (auto& [sid, v] : vol) if (v > best) { best = v; front = sid; }
    }

    MBP10 mbp;
    Events ev;
    Frames fr;
    std::map<uint64_t, Stat> buckets;
    Stat win;
    std::unordered_map<int32_t, std::pair<uint64_t, uint64_t>> by_sid;   // window: levels, matched
    std::vector<StatusChange> status;
    std::set<uint64_t> touched;
    struct QueueCheck {
        int32_t sid;
        uint8_t side;
        int64_t px;
        std::vector<std::pair<uint64_t, uint64_t>> ahead;
    };
    std::vector<QueueCheck> pending;
    uint64_t framing_errors = 0, gaps = 0, last_seq = 0;
    // order IDs: are they increasing, and are the orders the book never saw older than the data?
    uint64_t first_new_id = 0, last_new_id = 0, news = 0, news_increasing = 0, first_new_prio = 0;
    uint64_t unknown_refs = 0, unknown_older = 0, unknown_prio_older = 0, skipped_refs = 0;
    std::map<std::pair<int, bool>, uint64_t> unknown_by_action;   // (action, id older than data)

    for (const Packet& pk : packets) {
        Stat st;                               // this packet; added to its bucket and the window
        const bool in_window = pk.capture_ns >= opt.from && pk.capture_ns < opt.to;
        scan_status(pk, status);
        frame_packet<true>(pk.data, pk.len, fr);
        if (!fr.ok) ++framing_errors;
        if (last_seq && fr.seq != last_seq + 1) ++gaps;
        last_seq = fr.seq;
        ev.clear();
        if (!decode_frames(fr, ev)) ++framing_errors;
        skipped_refs += ev.skipped_refs;

        uint32_t oi = 0, li = 0, fi = 0, ti = 0;
        for (const auto& m : ev.marks) {
            if (fi < m.n_fills) {
                // resting side = opposite of the aggressor; orders filled in the same trade
                // and the aggressor itself are not "ahead"
                const uint8_t aggr = ev.trades[ti].aggressor;
                const int resting = aggr == 1 ? ASK : aggr == 2 ? BID : -1;
                const int32_t tsid = ev.trades[ti].security_id;
                std::vector<uint64_t> ids;
                for (uint32_t k = fi; k < m.n_fills; ++k) ids.push_back(ev.fills[k].order_id);
                for (uint32_t k = fi; k < m.n_fills && resting >= 0; ++k) {
                    int32_t sid; uint8_t side; int64_t px;
                    if (!book.locate(ev.fills[k].order_id, sid, side, px)) continue;
                    if (side != resting || sid != tsid) continue;
                    QueueCheck qc{sid, side, px, {}};
                    bool reached = false;
                    book.for_each_order(sid, side, px, [&](const QueuedOrder& q) {
                        if (reached) return;
                        if (q.order_id == ev.fills[k].order_id) { reached = true; return; }
                        if (std::find(ids.begin(), ids.end(), q.order_id) == ids.end())
                            qc.ahead.push_back({q.order_id, q.priority});
                    });
                    pending.push_back(std::move(qc));
                }
                // fills of orders the book never saw: the aggressor (never rests) plus resting
                // orders placed before the data began; the latter show how complete the book is
                uint32_t unknown = 0;
                for (uint32_t k = fi; k < m.n_fills; ++k) {
                    int32_t sid; uint8_t side; int64_t px;
                    if (!book.locate(ev.fills[k].order_id, sid, side, px)) ++unknown;
                }
                st.q_resting += m.n_fills - fi - 1;
                st.q_unknown += unknown ? unknown - 1 : 0;
                fi = m.n_fills;
            }
            ti = m.n_trades;
            for (; oi < m.n_orders; ++oi) {
                const OrderEvent& o = ev.orders[oi];
                if (o.action == NEW) {
                    if (!first_new_id) first_new_id = o.order_id;
                    ++news; if (o.order_id > last_new_id) ++news_increasing;
                    last_new_id = std::max(last_new_id, o.order_id);
                } else {
                    int32_t s2; uint8_t d2; int64_t p2;
                    if (!book.locate(o.order_id, s2, d2, p2)) {
                        ++unknown_refs;
                        if (first_new_id && o.order_id < first_new_id) ++unknown_older;
                        ++unknown_by_action[{o.action, first_new_id && o.order_id < first_new_id}];
                        if (o.priority != UINT64_NULL && first_new_prio && o.priority < first_new_prio) ++unknown_prio_older;
                    }
                }
                if (o.action == NEW && !first_new_prio && o.priority != UINT64_NULL) first_new_prio = o.priority;
                book.apply(o);
            }
            for (; li < m.n_levels; ++li) {
                const LevelEvent& le = ev.levels[li];
                mbp.apply(le);
                touched.insert(MBP10::key(le.security_id, le.side));
            }
            if (!m.end_of_event) continue;
            for (const auto& qc : pending) {
                int still = 0;
                for (const auto& [oid, prio] : qc.ahead) {
                    int32_t s2; uint8_t d2; int64_t p2; uint64_t q2;
                    if (book.locate(oid, s2, d2, p2, &q2) && s2 == qc.sid && d2 == qc.side && p2 == qc.px && q2 == prio) ++still;
                }
                ++st.q_checked;
                if (still == 0) ++st.q_front;
            }
            pending.clear();
            bool front_touched = false;
            for (uint64_t k : touched) {
                const int32_t sid = int32_t(k >> 1);
                const uint8_t side = uint8_t(k & 1);
                const auto& slots = mbp.side(sid, side);
                const bool is_front = sid == front;
                front_touched |= is_front;
                auto& bs = by_sid[sid];
                for (int j = 0; j < 10; ++j) {
                    if (!slots[j].used) continue;
                    const auto* l = book.level(sid, side, slots[j].price);
                    const int64_t q = l ? l->qty : 0;
                    const int32_t c = l ? l->count : 0;
                    const bool ok = q == slots[j].qty && c == slots[j].orders;
                    ++st.levels;
                    if (ok) ++st.matched;
                    else if (q < slots[j].qty) ++st.missing;
                    else if (q > slots[j].qty) ++st.extra;
                    else ++st.count_only;
                    if (is_front) {
                        ++st.f_levels; ++st.f_by_level[j];
                        if (ok) { ++st.f_matched; ++st.f_by_level_match[j]; }
                    }
                    if (in_window) { ++bs.first; if (ok) ++bs.second; }
                }
            }
            touched.clear();
            if (front_touched) {
                ++st.f_events;
                int64_t bp, bq, ap, aq;
                if (book.best(front, BID, bp, bq) && book.best(front, ASK, ap, aq) && bp >= ap) ++st.f_crossed;
            }
        }
        buckets[pk.capture_ns / opt.bucket_ns * opt.bucket_ns].add(st);
        if (in_window) win.add(st);
    }

    // ---- report ----
    std::string js;
    char b[1024];
    std::snprintf(b, sizeof b,
                  "{\n \"book\": \"%s\",\n \"packets\": %zu,\n \"duplicates_dropped\": %" PRIu64 ",\n"
                  " \"first_packet\": \"%s\",\n \"last_packet\": \"%s\",\n"
                  " \"sequence_gaps\": %" PRIu64 ",\n \"framing_errors\": %" PRIu64 ",\n \"front_security\": %d,\n",
                  opt.book.c_str(), packets.size(), dropped_dups,
                  packets.empty() ? "" : utc(packets.front().capture_ns).c_str(),
                  packets.empty() ? "" : utc(packets.back().capture_ns).c_str(), gaps, framing_errors, front);
    js += b;
    std::snprintf(b, sizeof b,
                  " \"order_ids\": {\"new_orders\": %" PRIu64 ", \"new_ids_increasing_pct\": %.3f, \"refs_to_unknown_orders\": %" PRIu64
                  ", \"unknown_with_id_before_first_new_pct\": %.3f, \"unknown_with_priority_before_first_new_pct\": %.3f"
                  ", \"skipped_order_refs\": %" PRIu64 ", \"unknown_change_old\": %" PRIu64 ", \"unknown_change_new\": %" PRIu64
                  ", \"unknown_delete_old\": %" PRIu64 ", \"unknown_delete_new\": %" PRIu64 "},\n",
                  news, pct(news_increasing, news), unknown_refs, pct(unknown_older, unknown_refs), pct(unknown_prio_older, unknown_refs),
                  skipped_refs, unknown_by_action[{CHANGE, true}], unknown_by_action[{CHANGE, false}],
                  unknown_by_action[{DELETE, true}], unknown_by_action[{DELETE, false}]);
    js += b;
    auto stat_json = [&](const Stat& s) {
        std::string r;
        std::snprintf(b, sizeof b,
                      "{\"levels\": %" PRIu64 ", \"match_pct\": %.3f, \"missing_pct\": %.3f, \"extra_pct\": %.3f, "
                      "\"count_only_pct\": %.3f, \"front_levels\": %" PRIu64 ", \"front_match_pct\": %.3f, "
                      "\"front_crossed_pct\": %.2f, \"queue_checked\": %" PRIu64 ", \"queue_at_front_pct\": %.3f, "
                      "\"resting_fills\": %" PRIu64 ", \"resting_fills_unknown_pct\": %.3f, \"front_match_pct_by_level\": [",
                      s.levels, pct(s.matched, s.levels), pct(s.missing, s.levels), pct(s.extra, s.levels),
                      pct(s.count_only, s.levels), s.f_levels, pct(s.f_matched, s.f_levels),
                      pct(s.f_crossed, s.f_events), s.q_checked, pct(s.q_front, s.q_checked), s.q_resting, pct(s.q_unknown, s.q_resting));
        r += b;
        for (int j = 0; j < 10; ++j) {
            std::snprintf(b, sizeof b, "%s%.2f", j ? ", " : "", pct(s.f_by_level_match[j], s.f_by_level[j]));
            r += b;
        }
        return r + "]}";
    };
    js += " \"window\": {\"from\": \"" + (opt.from ? utc(opt.from) : std::string("start")) + "\", \"to\": \"" +
          (opt.to != UINT64_MAX ? utc(opt.to) : std::string("end")) + "\", \"stats\": " + stat_json(win) + "},\n";
    // securities in the window, most compared levels first
    std::vector<std::pair<int32_t, std::pair<uint64_t, uint64_t>>> sids(by_sid.begin(), by_sid.end());
    std::sort(sids.begin(), sids.end(), [](auto& a, auto& b) { return a.second.first > b.second.first; });
    js += " \"window_by_security\": [";
    for (size_t i = 0; i < sids.size() && i < 12; ++i) {
        std::snprintf(b, sizeof b, "%s\n  {\"security\": %d, \"levels\": %" PRIu64 ", \"match_pct\": %.3f}", i ? "," : "",
                      sids[i].first, sids[i].second.first, pct(sids[i].second.second, sids[i].second.first));
        js += b;
    }
    js += "\n ],\n \"buckets\": [";
    bool first = true;
    for (auto& [t, s] : buckets) {
        js += first ? "\n  " : ",\n  ";
        first = false;
        js += "{\"start\": \"" + utc(t) + "\", \"stats\": " + stat_json(s) + "}";
    }
    js += "\n ],\n \"es_status\": [";
    first = true;
    for (const auto& s : status) {
        if (std::strncmp(s.group, "ES", 2) != 0 && s.sid != front) continue;
        std::snprintf(b, sizeof b, "%s\n  {\"time\": \"%s.%06llu\", \"group\": \"%.6s\", \"security\": %d, \"status\": %u, \"event\": %u}",
                      first ? "" : ",", utc(s.ts).c_str(), (unsigned long long)(s.ts % 1'000'000'000ull / 1000),
                      s.group, s.sid == INT32_NULL ? 0 : s.sid, s.status, s.event);
        js += b;
        first = false;
    }
    js += "\n ]\n}\n";
    if (!opt.out_path.empty()) std::ofstream(opt.out_path) << js;
    std::snprintf(b, sizeof b,
                  "%s -> %s  front %d  levels %" PRIu64 "  match %.3f%%  front %.3f%%  queue %.3f%% of %" PRIu64
                  "  unknown fills %.2f%%  gaps %" PRIu64 "\n",
                  opt.from ? utc(opt.from).c_str() : "start", opt.to != UINT64_MAX ? utc(opt.to).c_str() : "end", front,
                  win.levels, pct(win.matched, win.levels), pct(win.f_matched, win.f_levels), pct(win.q_front, win.q_checked),
                  win.q_checked, pct(win.q_unknown, win.q_resting), gaps);
    std::fputs(b, stdout);
    return 0;
}

int main(int argc, char** argv) {
    Options opt;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--book" && i + 1 < argc) opt.book = argv[++i];
        else if (a == "--begin" && i + 1 < argc) opt.begin = parse_utc(argv[++i]);
        else if (a == "--from" && i + 1 < argc) opt.from = parse_utc(argv[++i]);
        else if (a == "--to" && i + 1 < argc) opt.to = parse_utc(argv[++i]);
        else if (a == "--bucket" && i + 1 < argc) opt.bucket_ns = uint64_t(std::atof(argv[++i]) * 60e9);
        else if (a == "--front" && i + 1 < argc) opt.front = std::atoi(argv[++i]);
        else if (a == "--out" && i + 1 < argc) opt.out_path = argv[++i];
        else opt.files.push_back(a);
    }
    if (opt.files.empty()) {
        std::fprintf(stderr, "usage: validate [--book B] [--begin T] [--from T] [--to T] [--bucket MIN] [--front SID] [--out f.json] file.slim ...\n");
        return 2;
    }
    std::vector<std::vector<uint8_t>> buffers;
    std::vector<Packet> packets;
    buffers.reserve(opt.files.size());
    for (auto& f : opt.files) {
        buffers.push_back(read_file(f.c_str()));
        index_packets(buffers.back(), 0, packets);
    }
    std::stable_sort(packets.begin(), packets.end(), [](const Packet& a, const Packet& b) { return a.capture_ns < b.capture_ns; });
    // drop packets before --begin and repeated sequence numbers (overlapping files)
    std::vector<Packet> kept;
    kept.reserve(packets.size());
    uint64_t dups = 0;
    uint32_t max_seq = 0;
    for (const auto& pk : packets) {
        if (pk.capture_ns < opt.begin || pk.len < 12) continue;
        const uint32_t seq = rd<uint32_t>(pk.data);
        if (max_seq && seq <= max_seq && max_seq - seq < 1'000'000) { ++dups; continue; }
        max_seq = seq;                        // higher, or a sequence reset (weekly)
        kept.push_back(pk);
    }
    if (opt.book == "baseline") return run<BaselineBook>(opt, kept, dups);
    if (opt.book == "flat") return run<FlatBook>(opt, kept, dups);
    if (opt.book == "pool") return run<PoolBook>(opt, kept, dups);
    if (opt.book == "hash") return run<HashBook>(opt, kept, dups);
    std::fprintf(stderr, "unknown --book %s\n", opt.book.c_str());
    return 2;
}
