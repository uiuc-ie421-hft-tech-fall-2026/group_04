// TickScope race_scan (research question 3): latency races in ES.
//
// A race, after Aquilina, Budish and O'Neill (2022, QJE), is several participants trying to act
// on the same stale price at almost the same moment: takers trying to hit it, the makers resting
// there trying to cancel. Public market data shows only the winners (successful trades and
// cancels), never the failed attempts, so this scan uses the closest visible footprint:
//
//   a best price level that disappears (the best ask moves up / the best bid moves down), where
//   in the W microseconds before it disappeared at least two separate matching events removed
//   liquidity from that level (an aggressive trade or a cancel), at least one of them a trade.
//   Two kinds are counted separately: several takers (>= 2 trade events: snipers racing each
//   other) and taker vs maker (a trade and a cancel: the maker trying to get out in time).
//
// Every matching event has one exchange TransactTime, so separate events are separate messages
// that the engine processed one after the other. W = 100 µs, 500 µs (main), 1 ms and 3 ms.
//
//   zstd -dc day/ch310_*.slim.zst | race_scan --day 20250327 --out results/races/20250327.json
//
// Reported per day: races per hour, share of traded volume inside races, duration (first to last
// event), gap between the first and second event, takes vs cancels, the time-of-day profile, and
// the value at stake: for every contract taken in a race, side x (mid 1 s later - price), in ticks.
#include <algorithm>
#include <array>
#include <cinttypes>
#include <cstdio>
#include <cstring>
#include <deque>
#include <map>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "tickscope/mbp10.hpp"
#include "tickscope/mdp3.hpp"

using namespace tickscope;

static constexpr int64_t ONE_K_POINTS = 1000 * 100'000'000'000ll;
static constexpr int64_t TICK = 25'000'000'000ll;                 // ES: 0.25 points
static constexpr uint64_t BURN_IN_NS = 120'000'000'000ull;
static const std::array<uint64_t, 4> WIN_NS = {100'000, 500'000, 1'000'000, 3'000'000};
static constexpr int MAIN_W = 1;                                  // 500 µs
static const std::vector<double> BINS_US = {0, 1, 2, 5, 10, 20, 50, 100, 200, 500, 1000, 2000, 3000};

struct LevelAct {        // what one matching event did to one price level
    uint64_t t;
    int64_t take_qty = 0;
    int64_t cancel_qty = 0;
    int32_t cancels = 0;
};

struct Race {
    uint64_t t_clear, t_first;
    int side;            // level that disappeared: 0 bid, 1 ask
    int64_t price;
    int events, takes, cancel_events;
    int64_t take_qty, cancel_qty;
    uint64_t gap12;      // first -> second event
    double value_ticks = 0;   // filled later: sum over taken contracts of side x (mid 1 s later - price)
    std::vector<LevelAct> acts;
};

struct Hist {
    std::vector<uint64_t> n = std::vector<uint64_t>(BINS_US.size(), 0);
    void add(double us) {
        size_t i = 0;
        while (i + 1 < BINS_US.size() && us >= BINS_US[i + 1]) ++i;
        ++n[i];
    }
};

struct WinStats {
    uint64_t races = 0, take_events = 0, cancel_events = 0, with_cancel = 0, multi_take = 0;
    int64_t take_qty = 0;
    double dur_sum_us = 0, gap_sum_us = 0;
    std::vector<double> durs, gaps;
    Hist dur_h, gap_h;
};

class Scan {
public:
    explicit Scan(std::string day) : day_(std::move(day)) {}

    void packet(const uint8_t* p, uint32_t len) {
        Frames fr;
        frame_packet<true>(p, len, fr);
        if (len < 12) return;
        if (seen_ && fr.seq <= max_seq_) { ++dups_; return; }
        if (seen_ && fr.seq > max_seq_ + 1) gaps_ += fr.seq - max_seq_ - 1;
        max_seq_ = fr.seq;
        seen_ = true;
        for (uint32_t k = 0; k < fr.n; ++k) message(fr.f[k]);
    }

    void finish(const char* out);

private:
    struct Top {
        int64_t bp = 0, ap = 0;
        int32_t bq = 0, aq = 0;
        bool ok() const { return bp > 0 && ap > bp; }
    };
    Top top() {
        Top t;
        if (front_ < 0) return t;
        const auto& b = mbp_.side(front_, BID)[0];
        const auto& a = mbp_.side(front_, ASK)[0];
        if (b.used) { t.bp = b.price; t.bq = b.qty; }
        if (a.used) { t.ap = a.price; t.aq = a.qty; }
        return t;
    }
    static uint64_t key(int side, int64_t price) { return uint64_t(price) * 2 + uint64_t(side); }

    void message(const Frame& f) {
        const uint64_t t = rd<uint64_t>(f.body);
        const bool eoe = (f.body[8] & END_OF_EVENT) != 0;
        if (!first_t_) first_t_ = t;
        if (t > now_) now_ = t;
        Frames one;
        one.n = 1;
        one.f[0] = f;
        ev_.clear();
        if (!decode_frames(one, ev_)) return;
        if (front_ < 0) {
            for (const auto& tr : ev_.trades)
                if (tr.price > ONE_K_POINTS && tr.price != PRICE_NULL) vol_[tr.security_id] += tr.qty;
            if (now_ >= first_t_ + BURN_IN_NS / 2 && !vol_.empty()) {
                int64_t best = -1;
                for (auto& [sid, v] : vol_)
                    if (v > best) { best = v; front_ = sid; }
            }
        }
        if (f.tid == 48) {
            for (const auto& fl : ev_.fills) filled_.insert(fl.order_id);
            for (const auto& tr : ev_.trades) {
                if (tr.security_id != front_ || tr.price == PRICE_NULL || tr.qty <= 0) continue;
                touched_ = true;
                if (tr.aggressor != 1 && tr.aggressor != 2) continue;
                const int hit = tr.aggressor == 1 ? ASK : BID;
                cur_[key(hit, tr.price)].take_qty += tr.qty;
                if (counting()) {
                    vol_total_ += tr.qty;
                    bucket(now_).vol += tr.qty;
                }
            }
        } else {
            for (const auto& e : ev_.orders) {
                if (e.security_id != front_) continue;
                touched_ = true;
                auto it = qty_.find(e.order_id);
                const int32_t old = it == qty_.end() ? -1 : it->second;
                const bool fill = filled_.count(e.order_id) != 0;
                if (e.action == DELETE) {
                    if (!fill) {
                        LevelAct& la = cur_[key(e.side, e.price)];
                        ++la.cancels;
                        la.cancel_qty += old > 0 ? old : 0;
                    }
                    if (it != qty_.end()) qty_.erase(it);
                } else if (e.action == NEW || e.action == CHANGE) {
                    if (e.action == CHANGE && !fill && old > e.qty && e.qty >= 0) {
                        LevelAct& la = cur_[key(e.side, e.price)];
                        ++la.cancels;
                        la.cancel_qty += old - e.qty;
                    }
                    qty_[e.order_id] = e.qty;
                }
            }
            if (f.tid == 46)
                for (const auto& l : ev_.levels) mbp_.apply(l);
        }
        if (eoe) end_of_event();
    }

    bool counting() const { return front_ >= 0 && now_ >= first_t_ + BURN_IN_NS; }

    struct Bucket {
        uint64_t races = 0, clears = 0;
        int64_t vol = 0, race_vol = 0;
    };
    Bucket& bucket(uint64_t t) { return buckets_[t / 600'000'000'000ull]; }   // 10-minute buckets (UTC)

    void end_of_event() {
        // store this event's footprint per level
        for (auto& [k, la] : cur_) {
            if (la.take_qty == 0 && la.cancels == 0) continue;
            la.t = now_;
            auto& dq = acts_[k];
            dq.push_back(la);
            while (!dq.empty() && dq.front().t + WIN_NS.back() < now_) dq.pop_front();
        }
        cur_.clear();
        filled_.clear();
        if (!touched_) return;
        touched_ = false;
        const Top t = top();
        if (!t.ok()) return;
        if (mids_.empty() || mids_.back().second != t.bp + t.ap) mids_.push_back({now_, t.bp + t.ap});
        if (prev_.ok() && counting()) {
            if (t.ap > prev_.ap) clear(ASK, prev_.ap);
            if (t.bp < prev_.bp) clear(BID, prev_.bp);
        }
        prev_ = t;
    }

    void clear(int side, int64_t price) {
        ++clears_;
        Bucket& b = bucket(now_);
        ++b.clears;
        auto it = acts_.find(key(side, price));
        if (it == acts_.end() || it->second.empty() || it->second.back().t != now_) return;   // not cleared by trading
        const auto& dq = it->second;
        for (size_t w = 0; w < WIN_NS.size(); ++w) {
            std::vector<LevelAct> in;
            for (const auto& a : dq)
                if (a.t + WIN_NS[w] >= now_) in.push_back(a);
            int takes = 0, cancels = 0;
            int64_t tq = 0, cq = 0;
            for (const auto& a : in) {
                if (a.take_qty > 0) { ++takes; tq += a.take_qty; }
                else ++cancels;
                cq += a.cancel_qty;
            }
            if (in.size() < 2 || takes == 0) continue;
            WinStats& s = win_[w];
            ++s.races;
            s.take_events += takes;
            s.cancel_events += cancels;
            s.with_cancel += cancels > 0;
            s.multi_take += takes >= 2;
            s.take_qty += tq;
            const double dur = double(now_ - in.front().t) / 1e3, gap = double(in[1].t - in[0].t) / 1e3;
            s.dur_sum_us += dur;
            s.gap_sum_us += gap;
            s.durs.push_back(dur);
            s.gaps.push_back(gap);
            s.dur_h.add(dur);
            s.gap_h.add(gap);
            if (int(w) == MAIN_W) {
                ++b.races;
                b.race_vol += tq;
                races_.push_back({now_, in.front().t, side, price, int(in.size()), takes, cancels, tq, cq,
                                  in[1].t - in[0].t, 0, in});
            }
        }
        it->second.clear();   // these events belong to this clear; a later clear of the same price needs new ones
    }

    std::string day_;
    MBP10 mbp_;
    Events ev_;
    std::unordered_map<int32_t, int64_t> vol_;
    std::unordered_map<uint64_t, int32_t> qty_;
    std::unordered_set<uint64_t> filled_;
    std::unordered_map<uint64_t, LevelAct> cur_;
    std::unordered_map<uint64_t, std::deque<LevelAct>> acts_;
    std::map<uint64_t, Bucket> buckets_;
    std::vector<std::pair<uint64_t, int64_t>> mids_;
    std::vector<Race> races_;
    std::array<WinStats, 4> win_;
    Top prev_;
    int32_t front_ = -1;
    uint64_t now_ = 0, first_t_ = 0, dups_ = 0, gaps_ = 0, clears_ = 0;
    int64_t vol_total_ = 0;
    uint32_t max_seq_ = 0;
    bool seen_ = false, touched_ = false;
};

static double pct(std::vector<double> v, double q) {
    if (v.empty()) return 0;
    std::sort(v.begin(), v.end());
    return v[std::min(v.size() - 1, size_t(q * double(v.size())))];
}

void Scan::finish(const char* out) {
    auto mid_at = [&](uint64_t t, int64_t& m2) {
        if (mids_.empty() || t > mids_.back().first) return false;
        auto it = std::upper_bound(mids_.begin(), mids_.end(), std::make_pair(t, INT64_MAX));
        if (it == mids_.begin()) return false;
        m2 = std::prev(it)->second;
        return true;
    };
    // value at stake: takers of the ask (buyers) gain if the mid 1 s later is above the price
    double value = 0, value_10ms = 0;
    uint64_t valued = 0;
    for (auto& r : races_) {
        int64_t m2, m2f;
        const double sgn = r.side == ASK ? 1.0 : -1.0;
        if (mid_at(r.t_clear + 1'000'000'000ull, m2)) {
            r.value_ticks = sgn * (double(m2) - 2.0 * double(r.price)) / (2.0 * TICK) * double(r.take_qty);
            value += r.value_ticks;
            ++valued;
        }
        if (mid_at(r.t_clear + 10'000'000ull, m2f))
            value_10ms += sgn * (double(m2f) - 2.0 * double(r.price)) / (2.0 * TICK) * double(r.take_qty);
    }
    const double hours = double(now_ - (first_t_ + BURN_IN_NS)) / 3.6e12;
    FILE* f = out ? std::fopen(out, "w") : stdout;
    std::fprintf(f, "{\n \"day\": \"%s\", \"front_security\": %d, \"hours\": %.3f, \"sequence_gaps\": %" PRIu64
                 ", \"duplicates_dropped\": %" PRIu64 ",\n \"volume\": %" PRId64 ", \"level_clears\": %" PRIu64
                 ", \"bins_us\": [",
                 day_.c_str(), front_, hours, gaps_, dups_, vol_total_, clears_);
    for (size_t i = 0; i < BINS_US.size(); ++i) std::fprintf(f, "%s%g", i ? ", " : "", BINS_US[i]);
    std::fprintf(f, "],\n \"windows\": [\n");
    for (size_t w = 0; w < WIN_NS.size(); ++w) {
        const WinStats& s = win_[w];
        std::fprintf(f,
                     "  {\"window_us\": %" PRIu64 ", \"races\": %" PRIu64 ", \"take_events\": %" PRIu64
                     ", \"cancel_events\": %" PRIu64 ", \"races_with_cancel\": %" PRIu64 ", \"races_multi_take\": %" PRIu64 ", \"take_qty\": %" PRId64
                     ", \"duration_us\": {\"mean\": %.1f, \"p50\": %.1f, \"p90\": %.1f}, \"gap12_us\": {\"mean\": %.1f, "
                     "\"p50\": %.1f, \"p90\": %.1f}, \"duration_hist\": [",
                     WIN_NS[w] / 1000, s.races, s.take_events, s.cancel_events, s.with_cancel, s.multi_take, s.take_qty,
                     s.races ? s.dur_sum_us / double(s.races) : 0, pct(s.durs, 0.5), pct(s.durs, 0.9),
                     s.races ? s.gap_sum_us / double(s.races) : 0, pct(s.gaps, 0.5), pct(s.gaps, 0.9));
        for (size_t i = 0; i < s.dur_h.n.size(); ++i) std::fprintf(f, "%s%" PRIu64, i ? ", " : "", s.dur_h.n[i]);
        std::fprintf(f, "], \"gap12_hist\": [");
        for (size_t i = 0; i < s.gap_h.n.size(); ++i) std::fprintf(f, "%s%" PRIu64, i ? ", " : "", s.gap_h.n[i]);
        std::fprintf(f, "]}%s\n", w + 1 < WIN_NS.size() ? "," : "");
    }
    std::fprintf(f, " ],\n \"value_ticks_1s\": %.1f, \"value_ticks_10ms\": %.1f, \"races_valued\": %" PRIu64 ",\n \"buckets\": [\n",
                 value, value_10ms, valued);
    size_t bi = 0;
    for (const auto& [k, b] : buckets_) {
        std::fprintf(f, "  {\"start_utc_s\": %" PRIu64 ", \"races\": %" PRIu64 ", \"clears\": %" PRIu64 ", \"volume\": %" PRId64
                     ", \"race_volume\": %" PRId64 "}%s\n",
                     k * 600, b.races, b.clears, b.vol, b.race_vol, ++bi < buckets_.size() ? "," : "");
    }
    // a few examples for the replay page: the largest races by contracts taken
    std::vector<size_t> idx(races_.size());
    for (size_t i = 0; i < idx.size(); ++i) idx[i] = i;
    std::partial_sort(idx.begin(), idx.begin() + std::min<size_t>(8, idx.size()), idx.end(),
                      [&](size_t a, size_t b) { return races_[a].take_qty > races_[b].take_qty; });
    std::fprintf(f, " ],\n \"examples\": [\n");
    const size_t ne = std::min<size_t>(8, idx.size());
    for (size_t j = 0; j < ne; ++j) {
        const Race& r = races_[idx[j]];
        std::fprintf(f, "  {\"t_clear_ns\": %" PRIu64 ", \"side\": \"%s\", \"price\": %.2f, \"take_qty\": %" PRId64
                     ", \"cancel_qty\": %" PRId64 ", \"value_ticks_1s\": %.1f, \"events\": [",
                     r.t_clear, r.side == ASK ? "ask" : "bid", double(r.price) / 1e11, r.take_qty, r.cancel_qty, r.value_ticks);
        for (size_t i = 0; i < r.acts.size(); ++i) {
            const auto& a = r.acts[i];
            std::fprintf(f, "%s{\"dt_us\": %.3f, \"take\": %" PRId64 ", \"cancels\": %d, \"cancel_qty\": %" PRId64 "}",
                         i ? ", " : "", double(a.t - r.t_first) / 1e3, a.take_qty, a.cancels, a.cancel_qty);
        }
        std::fprintf(f, "]}%s\n", j + 1 < ne ? "," : "");
    }
    std::fprintf(f, " ]\n}\n");
    if (out) std::fclose(f);
}

int main(int argc, char** argv) {
    std::string day = "?";
    const char* out = nullptr;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--day" && i + 1 < argc) day = argv[++i];
        else if (a == "--out" && i + 1 < argc) out = argv[++i];
        else { std::fprintf(stderr, "usage: zstd -dc f.slim.zst ... | race_scan --day D [--out f.json]\n"); return 2; }
    }
    Scan s(day);
    std::vector<uint8_t> buf(1 << 16);
    uint8_t h[16];
    while (std::fread(h, 1, 16, stdin) == 16) {
        const uint16_t len = rd<uint16_t>(h + 14);
        if (std::fread(buf.data(), 1, len, stdin) != len) break;
        s.packet(buf.data(), len);
    }
    s.finish(out);
    return 0;
}
