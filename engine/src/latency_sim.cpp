// TickScope latency_sim (research question 2): what is speed worth?
//
// Replays one day of ES market data in exchange time and runs the same simple strategies many
// times side by side, each copy with a different reaction latency L: a decision made on the
// event stamped T (exchange TransactTime) reaches the matching engine at T + L and executes
// against the book as it is then. One-lot orders; they are assumed not to change anyone else's
// behaviour, so all copies can share one replay.
//
//   zstd -dc day/ch310_*.slim.zst | latency_sim --day 20250327 --out results/latency/20250327.json
//
// Strategies (each run at every latency in LAT_NS):
//   take_imb    taker: when the top-of-book imbalance (B-A)/(B+A) crosses +-IMB, buy (sell) at the
//               ask (bid) seen at decision time; IOC with that limit, so a later, worse price is a miss
//   take_sweep  taker: when an aggressive trade clears the best level and the price moves, follow it
//               at the new best price (same IOC rule)
//   make_join   maker: always quote one lot at the best bid and the best ask; when the best price
//               moves, cancel/replace to the new best (joins the back of the queue)
//   make_guard  make_join, but pull the quote when the imbalance turns against it (|imb| >= IMB on
//               the other side) and come back when it recovers
//
// Queue model for a resting quote: ahead = CME's own level quantity (template 46 MBP-10, complete
// even without warm-up) - quantity of orders that joined after us (tracked order by order through
// MDOrderPriority). A trade at our price fills us when its size exceeds what is ahead; a trade
// through our price always fills us.
//
// Per fill: spread = side x (mid at fill - price); markout(H) = side x (mid at fill+H - price),
// in ticks, H = 100 ms, 1 s, 10 s. A taker pays half the spread and hopes for the move; a maker
// earns half the spread and loses on adverse moves.
#include <algorithm>
#include <array>
#include <cinttypes>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <string>
#include <unordered_map>
#include <vector>

#include "tickscope/mbp10.hpp"
#include "tickscope/mdp3.hpp"

using namespace tickscope;

static const std::vector<int64_t> LAT_NS = {0,         1'000,      3'000,       10'000,      30'000,
                                            100'000,   300'000,    1'000'000,   3'000'000,   10'000'000,
                                            30'000'000, 100'000'000};
static const std::array<int64_t, 3> HORIZON_NS = {100'000'000, 1'000'000'000, 10'000'000'000};
static constexpr double IMB = 0.8;      // default imbalance threshold
static constexpr uint64_t BURN_IN_NS = 120'000'000'000ull;   // build the book, pick the front month
static constexpr int64_t ONE_K_POINTS = 1000 * 100'000'000'000ll;

enum Kind { TAKE_IMB, TAKE_SWEEP, MAKE_JOIN, MAKE_GUARD };

// Strategy variants: kind, imbalance threshold, and (take_imb) the most the thin side may hold.
struct Spec {
    const char* name;
    Kind kind;
    double thr;
    int32_t qcap;
};
static const Spec SPECS[] = {
    {"take_imb", TAKE_IMB, 0.8, INT32_MAX},       {"take_imb_90", TAKE_IMB, 0.9, INT32_MAX},
    {"take_imb_95", TAKE_IMB, 0.95, INT32_MAX},   {"take_deplete", TAKE_IMB, 0.8, 3},
    {"take_last", TAKE_IMB, 0.9, 1},              {"take_last_98", TAKE_IMB, 0.98, 1},
    {"take_sweep", TAKE_SWEEP, 0, INT32_MAX},     {"make_join", MAKE_JOIN, 0, INT32_MAX},
    {"make_guard", MAKE_GUARD, 0.8, INT32_MAX},   {"make_guard_95", MAKE_GUARD, 0.95, INT32_MAX},
};

struct Fill {
    uint64_t t;
    int side;          // +1 bought, -1 sold
    int64_t price;
    int64_t mid2;      // bid + ask at the fill (2 x mid)
};

enum ActType : uint8_t { TAKE, PLACE, CANCEL, REPLACE };
struct Act {
    uint64_t at;
    ActType type;
    int side;          // TAKE: +1 buy / -1 sell; quotes: 0 bid, 1 ask
    int64_t price;
};

struct Quote {
    enum State : uint8_t { NONE, PENDING, WORKING } state = NONE;
    int64_t price = 0;
    double prio = 0;
    bool cancel_sent = false;
    std::unordered_map<uint64_t, int32_t> behind;   // orders that joined after us at our price
    int64_t behind_qty = 0;
    void reset() {
        state = NONE;
        cancel_sent = false;
        behind.clear();
        behind_qty = 0;
    }
};

struct Agent {
    Kind kind;
    const Spec* spec;
    int64_t lat;
    std::deque<Act> q;
    Quote quote[2];
    bool imb_on[2] = {false, false};   // taker: signal state (edge-triggered)
    uint64_t signals = 0, sent = 0, misses = 0, cancels = 0, replaces = 0, placed = 0, crossed = 0;
    std::vector<Fill> fills;
};

struct Top {
    int64_t bp = 0, ap = 0;
    int32_t bq = 0, aq = 0;
    bool ok() const { return bp > 0 && ap > bp && bq > 0 && aq > 0; }
};

class Sim {
public:
    explicit Sim(std::string day) : day_(std::move(day)) {
        for (const Spec& sp : SPECS)
            for (int64_t l : LAT_NS) {
                Agent a;
                a.kind = sp.kind;
                a.spec = &sp;
                a.lat = l;
                agents_.push_back(std::move(a));
            }
    }

    void packet(uint64_t capture_ns, const uint8_t* p, uint32_t len) {
        if (!first_capture_) first_capture_ = capture_ns;
        last_capture_ = capture_ns;
        Frames fr;
        frame_packet<true>(p, len, fr);
        if (!fr.ok && fr.n == 0) { ++bad_; return; }
        if (seen_seq_ && fr.seq <= max_seq_) { ++dups_; return; }   // A/B feed duplicates
        if (seen_seq_ && fr.seq > max_seq_ + 1) gaps_ += fr.seq - max_seq_ - 1;
        max_seq_ = fr.seq;
        seen_seq_ = true;
        for (uint32_t k = 0; k < fr.n; ++k) message(fr.f[k]);
    }

    void finish(const char* out_path);

private:
    // ---- market state -------------------------------------------------------------------
    Top top() {
        Top t;
        if (front_ < 0) return t;
        const auto& b = mbp_.side(front_, BID)[0];
        const auto& a = mbp_.side(front_, ASK)[0];
        if (b.used) { t.bp = b.price; t.bq = b.qty; }
        if (a.used) { t.ap = a.price; t.aq = a.qty; }
        return t;
    }
    int64_t level_qty(int side, int64_t price) {
        for (const auto& s : mbp_.side(front_, uint8_t(side)))
            if (s.used && s.price == price) return s.qty;
        return INT64_MAX / 4;   // not in the top 10: treat as a long queue
    }
    bool tradable(const Top& t) const {
        return front_ >= 0 && t.ok() && t.ap - t.bp <= 4 * tick_ && now_ >= first_t_ + BURN_IN_NS;
    }

    // ---- one MDP message ------------------------------------------------------------------
    void message(const Frame& f) {
        const uint64_t t = rd<uint64_t>(f.body);   // TransactTime
        const bool eoe = (f.body[8] & END_OF_EVENT) != 0;
        if (!first_t_) first_t_ = t;
        if (t > now_) now_ = t;
        run_due(now_, false);    // orders that reach the exchange before this event
        Frames one;
        one.n = 1;
        one.f[0] = f;
        ev_.clear();
        if (!decode_frames(one, ev_)) { ++bad_; return; }

        if (front_ < 0) pick_front();
        if (event_start_) {
            ev_top_ = top();
            ev_touched_ = false;
            sweep_[0] = sweep_[1] = false;
            event_start_ = false;
        }
        if (f.tid == 48) trades();
        else {
            orders();
            if (f.tid == 46) {
                for (const auto& l : ev_.levels) {
                    mbp_.apply(l);
                    if (l.security_id == front_) ev_touched_ = true;
                }
                consumed_.clear();
            }
        }
        if (eoe) {
            end_of_event();
            event_start_ = true;
        }
    }

    void pick_front() {
        for (const auto& tr : ev_.trades)
            if (tr.price > ONE_K_POINTS && tr.price != PRICE_NULL) vol_[tr.security_id] += tr.qty;
        if (now_ < first_t_ + BURN_IN_NS / 2 || vol_.empty()) return;
        int64_t best = -1;
        for (auto& [sid, v] : vol_)
            if (v > best) { best = v; front_ = sid; }
        tick_ = 25'000'000'000ll;   // ES tick 0.25 points; prices are in units of 1e-11 points
    }

    void trades() {
        if (front_ < 0) return;
        for (const auto& tr : ev_.trades) {
            if (tr.security_id != front_ || tr.price == PRICE_NULL || tr.qty <= 0) continue;
            ev_touched_ = true;
            if (tr.aggressor == 1 && ev_top_.ap > 0 && tr.price >= ev_top_.ap) sweep_[0] = true;
            if (tr.aggressor == 2 && ev_top_.bp > 0 && tr.price <= ev_top_.bp) sweep_[1] = true;
            if (tr.aggressor != 1 && tr.aggressor != 2) continue;
            const int hit = tr.aggressor == 1 ? ASK : BID;   // the side whose resting orders fill
            int64_t& used = consumed_[uint64_t(tr.price) * 2 + hit];
            const Top tp = top();
            for (auto& a : agents_) {
                Quote& qu = a.quote[hit];
                if (qu.state != Quote::WORKING) continue;
                bool fill = false;
                if (hit == BID ? tr.price < qu.price : tr.price > qu.price) fill = true;   // traded through
                else if (tr.price == qu.price) {
                    const int64_t ahead = std::max<int64_t>(0, level_qty(hit, qu.price) - qu.behind_qty - used);
                    fill = tr.qty > ahead;
                }
                if (fill) {
                    a.fills.push_back({now_, hit == BID ? +1 : -1, qu.price, tp.bp + tp.ap});
                    qu.reset();
                }
            }
            used += tr.qty;
        }
    }

    void orders() {
        for (const auto& e : ev_.orders) {
            if (e.security_id != front_) continue;
            ev_touched_ = true;
            const double pr = e.priority == UINT64_NULL ? 1e30 : double(e.priority);
            if (e.priority != UINT64_NULL && double(e.priority) > max_prio_) max_prio_ = double(e.priority);
            for (auto& a : agents_) {
                if (a.kind < MAKE_JOIN) continue;
                Quote& qu = a.quote[e.side];
                if (qu.state != Quote::WORKING) continue;
                auto it = qu.behind.find(e.order_id);
                if (it != qu.behind.end()) {
                    qu.behind_qty -= it->second;
                    qu.behind.erase(it);
                }
                if (e.action == DELETE) continue;
                if ((e.action == NEW || e.action == CHANGE) && e.price == qu.price && pr > qu.prio) {
                    qu.behind[e.order_id] = e.qty;
                    qu.behind_qty += e.qty;
                }
            }
        }
    }

    // ---- decisions ------------------------------------------------------------------------
    void end_of_event() {
        const Top t = top();
        if (t.ok() && front_ >= 0) {
            const int64_t m2 = t.bp + t.ap;
            if (mids_.empty() || mids_.back().second != m2) mids_.push_back({now_, m2});
        }
        if (ev_touched_ && tradable(t)) {
            const double imb = double(t.bq - t.aq) / double(t.bq + t.aq);
            const bool sw[2] = {sweep_[0] && t.ap > ev_top_.ap, sweep_[1] && t.bp < ev_top_.bp};
            for (auto& a : agents_) {
                const double th = a.spec->thr;
                const bool on[2] = {imb >= th && t.aq <= a.spec->qcap,     // 0: buy pressure
                                    imb <= -th && t.bq <= a.spec->qcap};   // 1: sell pressure
                decide(a, t, on, sw);
            }
        }
        run_due(now_, true);     // L = 0: acts before the next event
    }

    void send(Agent& a, ActType type, int side, int64_t price) {
        a.q.push_back({now_ + uint64_t(a.lat), type, side, price});
        ++a.sent;
    }

    void decide(Agent& a, const Top& t, const bool on[2], const bool sw[2]) {
        switch (a.kind) {
        case TAKE_IMB:
            for (int s = 0; s < 2; ++s) {
                if (on[s] && !a.imb_on[s]) {
                    ++a.signals;
                    send(a, TAKE, s == 0 ? +1 : -1, s == 0 ? t.ap : t.bp);
                }
                a.imb_on[s] = on[s];
            }
            break;
        case TAKE_SWEEP:
            for (int s = 0; s < 2; ++s)
                if (sw[s]) {
                    ++a.signals;
                    send(a, TAKE, s == 0 ? +1 : -1, s == 0 ? t.ap : t.bp);
                }
            break;
        default:
            for (int s = 0; s < 2; ++s) {   // s: BID / ASK quote
                Quote& qu = a.quote[s];
                const int64_t want_px = s == BID ? t.bp : t.ap;
                bool want = true;
                if (a.kind == MAKE_GUARD) want = s == BID ? !on[1] : !on[0];   // pull when pressure is against us
                if (qu.state == Quote::NONE) {
                    if (want) { qu.state = Quote::PENDING; qu.price = want_px; send(a, PLACE, s, want_px); }
                } else if (qu.state == Quote::WORKING && !qu.cancel_sent) {
                    if (!want) { qu.cancel_sent = true; ++a.cancels; send(a, CANCEL, s, 0); }
                    else if (qu.price != want_px) { qu.cancel_sent = true; ++a.replaces; send(a, REPLACE, s, want_px); }
                }
            }
        }
    }

    void run_due(uint64_t t, bool inclusive) {
        for (auto& a : agents_)
            while (!a.q.empty() && (inclusive ? a.q.front().at <= t : a.q.front().at < t)) {
                const Act act = a.q.front();
                a.q.pop_front();
                arrive(a, act);
            }
    }

    void arrive(Agent& a, const Act& act) {
        const Top t = top();
        if (act.type == TAKE) {
            const bool buy = act.side > 0;
            const int64_t px = buy ? t.ap : t.bp;
            const bool ok = t.ok() && (buy ? px <= act.price : px >= act.price);
            if (ok) a.fills.push_back({now_, act.side, px, t.bp + t.ap});
            else ++a.misses;
            return;
        }
        Quote& qu = a.quote[act.side];
        if (act.type == CANCEL) {
            if (qu.state == Quote::WORKING) qu.reset();
            return;
        }
        // PLACE, or REPLACE (old order leaves the book; if it was filled meanwhile, just place)
        qu.reset();
        const bool cross = act.side == BID ? (t.ap > 0 && act.price >= t.ap) : (t.bp > 0 && act.price <= t.bp);
        if (cross || !t.ok()) { ++a.crossed; return; }   // would trade as a taker: stay out
        qu.state = Quote::WORKING;
        qu.price = act.price;
        qu.prio = max_prio_ + 0.5;                       // behind everything already resting
        ++a.placed;
    }

    // ---- state ----------------------------------------------------------------------------
    std::string day_;
    std::vector<Agent> agents_;
    MBP10 mbp_;
    Events ev_;
    std::unordered_map<int32_t, int64_t> vol_;
    std::unordered_map<uint64_t, int64_t> consumed_;   // traded so far at (price, side) in this event
    std::vector<std::pair<uint64_t, int64_t>> mids_;
    int32_t front_ = -1;
    int64_t tick_ = 0;
    double max_prio_ = 0;
    uint64_t now_ = 0, first_t_ = 0, first_capture_ = 0, last_capture_ = 0;
    uint64_t dups_ = 0, gaps_ = 0, bad_ = 0;
    uint32_t max_seq_ = 0;
    bool seen_seq_ = false, event_start_ = true, ev_touched_ = false, sweep_[2] = {false, false};
    Top ev_top_;
};

void Sim::finish(const char* out_path) {
    auto mid_at = [&](uint64_t t, int64_t& m2) {
        if (mids_.empty() || t > mids_.back().first) return false;
        auto it = std::upper_bound(mids_.begin(), mids_.end(), std::make_pair(t, INT64_MAX));
        if (it == mids_.begin()) return false;
        m2 = std::prev(it)->second;
        return true;
    };
    const double tick2 = 2.0 * double(tick_);   // mid2 units per tick
    const double hours = double(now_ - (first_t_ + BURN_IN_NS)) / 3.6e12;
    FILE* f = out_path ? std::fopen(out_path, "w") : stdout;
    std::fprintf(f, "{\n \"day\": \"%s\", \"front_security\": %d, \"hours\": %.3f, \"duplicates_dropped\": %" PRIu64
                 ", \"sequence_gaps\": %" PRIu64 ", \"bad_packets\": %" PRIu64 ", \"imbalance_threshold\": %.2f,\n"
                 " \"horizons_ms\": [100, 1000, 10000],\n \"agents\": [\n",
                 day_.c_str(), front_, hours, dups_, gaps_, bad_, IMB);
    for (size_t i = 0; i < agents_.size(); ++i) {
        const Agent& a = agents_[i];
        double spread = 0, mk[3] = {0, 0, 0};
        uint64_t n[3] = {0, 0, 0};
        uint64_t buys = 0;
        for (const Fill& x : a.fills) {
            spread += a.fills.empty() ? 0 : x.side * (double(x.mid2) - 2.0 * double(x.price)) / tick2;
            buys += x.side > 0;
            for (int h = 0; h < 3; ++h) {
                int64_t m2;
                if (mid_at(x.t + uint64_t(HORIZON_NS[h]), m2)) {
                    mk[h] += x.side * (double(m2) - 2.0 * double(x.price)) / tick2;
                    ++n[h];
                }
            }
        }
        const double nf = double(a.fills.size());
        std::fprintf(f,
                     "  {\"strategy\": \"%s\", \"latency_ns\": %" PRId64 ", \"signals\": %" PRIu64 ", \"sent\": %" PRIu64
                     ", \"fills\": %zu, \"buys\": %" PRIu64 ", \"misses\": %" PRIu64 ", \"placed\": %" PRIu64
                     ", \"replaces\": %" PRIu64 ", \"cancels\": %" PRIu64 ", \"crossed_skipped\": %" PRIu64
                     ", \"spread_ticks_sum\": %.2f, \"markout_ticks_sum\": [%.2f, %.2f, %.2f], \"markout_n\": [%" PRIu64
                     ", %" PRIu64 ", %" PRIu64 "], \"spread_per_fill\": %.4f, \"markout_per_fill\": [%.4f, %.4f, %.4f]}%s\n",
                     a.spec->name, a.lat, a.signals, a.sent, a.fills.size(), buys, a.misses, a.placed, a.replaces,
                     a.cancels, a.crossed, spread, mk[0], mk[1], mk[2], n[0], n[1], n[2], nf ? spread / nf : 0,
                     n[0] ? mk[0] / double(n[0]) : 0, n[1] ? mk[1] / double(n[1]) : 0, n[2] ? mk[2] / double(n[2]) : 0,
                     i + 1 < agents_.size() ? "," : "");
    }
    std::fprintf(f, " ]\n}\n");
    if (out_path) std::fclose(f);
}

int main(int argc, char** argv) {
    std::string day = "?";
    const char* out = nullptr;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--day" && i + 1 < argc) day = argv[++i];
        else if (a == "--out" && i + 1 < argc) out = argv[++i];
        else { std::fprintf(stderr, "usage: zstd -dc f.slim.zst ... | latency_sim --day D [--out f.json]\n"); return 2; }
    }
    Sim sim(day);
    std::vector<uint8_t> buf(1 << 16);
    uint8_t h[16];
    uint64_t n = 0;
    while (std::fread(h, 1, 16, stdin) == 16) {
        const uint16_t len = rd<uint16_t>(h + 14);
        if (std::fread(buf.data(), 1, len, stdin) != len) break;
        sim.packet(rd<uint64_t>(h), buf.data(), len);
        if ((++n & ((1u << 22) - 1)) == 0) std::fprintf(stderr, "  %" PRIu64 " M packets\n", n >> 20);
    }
    sim.finish(out);
    return 0;
}
