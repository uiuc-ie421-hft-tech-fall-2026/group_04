// TickScope book_export: a short excerpt of the front-month L3 book for the results web page.
//
//   zstd -dc day/ch310_*.slim.zst | book_export --front SID --from EPOCH_S --to EPOCH_S [--every-ms 250] > book.json
//
// Replays the whole stream (so the book is as complete as the capture allows) and, between --from
// and --to, writes:
//   frames  every --every-ms: the top 10 price levels per side. For each level: CME's own quantity
//           and order count (MBP-10, always right), then the known orders in queue order (L3), and
//           "unknown" = CME quantity not explained by orders seen since the capture began. Unknown
//           orders were resting before the capture, so they are older and sit at the front.
//   trades  every trade: time, price, size, aggressor (1 buy, 2 sell)
//   tob     best bid / ask, at most one point per 5 ms
// Prices are in quarter points (ES ticks): 5730.25 -> 22921. Times are ms from --from.
// The output is derived from CME data: course use only, keep it out of the repository.
#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

#include "tickscope/mbp10.hpp"
#include "tickscope/mdp3.hpp"

using namespace tickscope;

static constexpr int64_t ONE_K_POINTS = 1000 * 100'000'000'000ll;
static constexpr int64_t QTR = 25'000'000'000ll;   // one ES tick in price units

struct Ord {
    uint8_t side;
    int64_t price;
    int32_t qty;
    uint64_t prio;
};

int main(int argc, char** argv) {
    uint64_t from = 0, to = 0, every = 250'000'000;
    int32_t front_arg = -1;
    for (int i = 1; i + 1 < argc; i += 2) {
        const std::string a = argv[i];
        if (a == "--from") from = std::strtoull(argv[i + 1], nullptr, 10) * 1'000'000'000ull;
        else if (a == "--to") to = std::strtoull(argv[i + 1], nullptr, 10) * 1'000'000'000ull;
        else if (a == "--every-ms") every = std::strtoull(argv[i + 1], nullptr, 10) * 1'000'000ull;
        else if (a == "--front") front_arg = std::atoi(argv[i + 1]);
    }
    if (!from || to <= from || front_arg < 0) { std::fprintf(stderr, "usage: ... | book_export --front SID --from S --to S [--every-ms N]\n"); return 2; }

    MBP10 mbp;
    std::unordered_map<uint64_t, Ord> orders;
    std::map<std::pair<int, int64_t>, std::map<uint64_t, uint64_t>> queues;   // (side, price) -> prio -> oid
    std::unordered_map<int32_t, int64_t> vol;
    int32_t front = front_arg;   // --front: the security to export (orders are tracked from the start)
    uint64_t now = 0, next_frame = from, last_tob = 0, null_prio = 1ull << 62;
    int64_t tob_b = 0, tob_a = 0;
    uint32_t max_seq = 0;
    bool seen = false;
    std::string frames, trades, tob;
    Events ev;

    auto erase = [&](uint64_t oid) {
        auto it = orders.find(oid);
        if (it == orders.end()) return;
        auto q = queues.find({it->second.side, it->second.price});
        if (q != queues.end()) { q->second.erase(it->second.prio); if (q->second.empty()) queues.erase(q); }
        orders.erase(it);
    };
    auto ms = [&](uint64_t t) { return double(t - from) / 1e6; };
    auto frame = [&]() {
        char buf[64];
        std::snprintf(buf, sizeof buf, "%s[%.0f", frames.empty() ? "" : ",\n", ms(next_frame));
        frames += buf;
        for (int side = 0; side < 2; ++side) {
            frames += ",[";
            bool first = true;
            for (const auto& s : mbp.side(front, uint8_t(side))) {
                if (!s.used) continue;
                std::string known;
                int64_t sum = 0;
                int n = 0;
                auto q = queues.find({side, s.price});
                if (q != queues.end())
                    for (auto& [p, oid] : q->second) {
                        const int32_t qq = orders[oid].qty;
                        sum += qq;
                        if (n++ < 40) { known += known.empty() ? "" : ","; known += std::to_string(qq); }
                    }
                const int64_t unknown = s.qty > sum ? s.qty - sum : 0;
                std::snprintf(buf, sizeof buf, "%s[%" PRId64 ",%d,%d,%" PRId64 ",[", first ? "" : ",", s.price / QTR, s.qty, s.orders, unknown);
                frames += buf;
                frames += known + "]]";
                first = false;
            }
            frames += "]";
        }
        frames += "]";
        next_frame += every;
    };

    std::vector<uint8_t> buf(1 << 16);
    uint8_t h[16];
    while (std::fread(h, 1, 16, stdin) == 16) {
        const uint16_t len = rd<uint16_t>(h + 14);
        if (std::fread(buf.data(), 1, len, stdin) != len) break;
        Frames fr;
        frame_packet<true>(buf.data(), len, fr);
        if (len < 12) continue;
        if (seen && fr.seq <= max_seq) continue;
        max_seq = fr.seq;
        seen = true;
        for (uint32_t k = 0; k < fr.n; ++k) {
            const Frame& f = fr.f[k];
            const uint64_t t = rd<uint64_t>(f.body);
            if (t > now) now = t;
            while (front >= 0 && now >= next_frame && next_frame < to) frame();
            if (now >= to) break;
            Frames one;
            one.n = 1;
            one.f[0] = f;
            ev.clear();
            if (!decode_frames(one, ev)) continue;
            if (front < 0) {
                for (const auto& tr : ev.trades)
                    if (tr.price > ONE_K_POINTS && tr.price != PRICE_NULL) vol[tr.security_id] += tr.qty;
                if (now + 600'000'000'000ull >= from && !vol.empty()) {   // pick 10 minutes before the window
                    int64_t best = -1;
                    for (auto& [sid, v] : vol) if (v > best) { best = v; front = sid; }
                }
            }
            for (const auto& tr : ev.trades) {
                if (tr.security_id != front || now < from || tr.price == PRICE_NULL) continue;
                char b[80];
                std::snprintf(b, sizeof b, "%s[%.3f,%" PRId64 ",%d,%d]", trades.empty() ? "" : ",", ms(now), tr.price / QTR, tr.qty, tr.aggressor);
                trades += b;
            }
            for (const auto& e : ev.orders) {
                if (e.security_id != front) continue;
                erase(e.order_id);
                if (e.action == DELETE) continue;
                const uint64_t pr = e.priority == UINT64_NULL ? null_prio++ : e.priority;
                orders[e.order_id] = {e.side, e.price, e.qty, pr};
                queues[{e.side, e.price}][pr] = e.order_id;
            }
            for (const auto& l : ev.levels) mbp.apply(l);
            if (front >= 0 && now >= from && (f.body[8] & END_OF_EVENT)) {
                const auto& b = mbp.side(front, BID)[0];
                const auto& a = mbp.side(front, ASK)[0];
                if (b.used && a.used && (b.price != tob_b || a.price != tob_a || now >= last_tob + 5'000'000)) {
                    if (b.price != tob_b || a.price != tob_a || now >= last_tob + 50'000'000) {
                        char s[96];
                        std::snprintf(s, sizeof s, "%s[%.3f,%" PRId64 ",%" PRId64 ",%d,%d]", tob.empty() ? "" : ",", ms(now), b.price / QTR,
                                      a.price / QTR, b.qty, a.qty);
                        tob += s;
                        tob_b = b.price;
                        tob_a = a.price;
                        last_tob = now;
                    }
                }
            }
        }
        if (now >= to) break;
    }
    std::printf("{\"front_security\":%d,\"every_ms\":%" PRIu64 ",\"seconds\":%.1f,\n\"frames\":[\n%s],\n\"trades\":[%s],\n\"tob\":[%s]}\n",
                front, every / 1'000'000, double(to - from) / 1e9, frames.c_str(), trades.c_str(), tob.c_str());
    return 0;
}
