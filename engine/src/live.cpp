// TickScope live engine: replays one captured day at a chosen pace through the same 7-stage
// pipeline as replay.cpp and publishes the book, trades and latency to shared memory for the
// viewer (viewer/viewer.cpp). The engine never waits for the viewer.
//
//   live [--data DIR] [--day YYYYMMDD] [--book hash|baseline|flat|pool] [--speed X] [--security SID]
//
//   --data      folder of days, one sub-folder per day holding .slim files (default ../data.nosync/slim)
//   --speed     1 = real time (default), 0 = as fast as possible
//
// The viewer controls pace, pause, day, book implementation and restart through the shared
// Control block. Switching the book or restarting rebuilds the book by applying every packet
// up to the current position untimed ("catching up"), then carries on.
#include <algorithm>
#include <chrono>
#include <cctype>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <string>
#include <thread>
#include <vector>

#include "tickscope/book_baseline.hpp"
#include "tickscope/book_flat.hpp"
#include "tickscope/book_pool.hpp"
#include "tickscope/clock.hpp"
#include "tickscope/live_shm.hpp"
#include "tickscope/mdp3.hpp"
#include "tickscope/pipeline.hpp"

using namespace tickscope;
namespace L = tickscope::live;

static volatile std::sig_atomic_t g_stop = 0;
static void on_signal(int) { g_stop = 1; }

static const char* BOOKS[] = {"baseline", "flat", "pool", "hash"};

struct Day {
    std::string name;
    std::vector<std::vector<uint8_t>> buffers;
    std::vector<Packet> packets;
};

static std::vector<std::string> list_days(const std::string& root) {
    std::vector<std::string> days;
    if (DIR* d = opendir(root.c_str())) {
        while (dirent* e = readdir(d)) {
            const std::string n = e->d_name;
            if (n.size() == 8 && std::all_of(n.begin(), n.end(), ::isdigit)) days.push_back(n);
        }
        closedir(d);
    }
    std::sort(days.begin(), days.end());
    if (days.size() > size_t(L::MAX_DAYS)) days.resize(L::MAX_DAYS);
    return days;
}

static void load_day(const std::string& root, const std::string& name, Day& day) {
    day = Day{};
    day.name = name;
    std::vector<std::string> files;
    if (DIR* d = opendir((root + "/" + name).c_str())) {
        while (dirent* e = readdir(d)) {
            const std::string n = e->d_name;
            if (n.size() > 5 && n.substr(n.size() - 5) == ".slim") files.push_back(root + "/" + name + "/" + n);
        }
        closedir(d);
    }
    std::sort(files.begin(), files.end());
    for (const auto& f : files) {
        day.buffers.push_back(read_file(f.c_str()));
        index_packets(day.buffers.back(), 0, day.packets);
    }
    if (!day.packets.empty()) {
        const uint64_t t0 = day.packets.front().capture_ns;
        for (auto& p : day.packets) p.t = p.capture_ns - t0;
    }
}

// Rolling window of per-packet stage durations (ticks) for the published statistics.
struct Window {
    static constexpr size_t N = 1 << 16;
    std::vector<uint32_t> v[L::STAGES];
    size_t next = 0, filled = 0;
    Window() { for (auto& x : v) x.assign(N, 0); }
    void add(const uint64_t* d) {
        for (int k = 0; k < L::STAGES; ++k) v[k][next] = uint32_t(std::min<uint64_t>(d[k], UINT32_MAX));
        next = (next + 1) & (N - 1);
        filled = std::min(filled + 1, N);
    }
};

static void fill_stats(const Window& w, double ns_per_tick, L::Stats& st) {
    std::vector<uint32_t> tmp;
    for (int k = 0; k < L::STAGES; ++k) {
        tmp.assign(w.v[k].begin(), w.v[k].begin() + long(w.filled));
        if (tmp.empty()) { st.stage[k] = {}; continue; }
        double sum = 0;
        for (auto x : tmp) sum += x;
        auto q = [&](double f) {
            const size_t i = std::min(tmp.size() - 1, size_t(f * double(tmp.size())));
            std::nth_element(tmp.begin(), tmp.begin() + long(i), tmp.end());
            return double(tmp[i]) * ns_per_tick;
        };
        st.stage[k] = {sum / double(tmp.size()) * ns_per_tick, q(0.5), q(0.99), q(0.999),
                       double(*std::max_element(tmp.begin(), tmp.end())) * ns_per_tick};
        if (k == L::STAGES - 1) {
            std::memset(st.hist, 0, sizeof st.hist);
            for (auto x : tmp) {
                const double ns = std::max(1.0, double(x) * ns_per_tick);
                const int b = std::clamp(int(std::floor(2.0 * std::log2(ns))), 0, L::HIST - 1);
                ++st.hist[b];
            }
        }
    }
    st.window_packets = w.filled;
}

template <class Book>
static void snapshot(const Book& book, int32_t sid, uint64_t capture_ns, L::BookSnap& s) {
    s.capture_ns = capture_ns;
    s.security = sid;
    for (int side = 0; side < 2; ++side) {
        L::ShownLevel* out = side == BID ? s.bid : s.ask;
        int n = 0;
        book.for_each_level(sid, uint8_t(side), L::LEVELS, [&](int64_t px, int64_t qty, int32_t count) {
            L::ShownLevel& lv = out[n++];
            lv.price = px;
            lv.qty = qty;
            lv.count = count;
            lv.n_shown = 0;
            book.for_each_order(sid, uint8_t(side), px, [&](const QueuedOrder& q) {
                if (lv.n_shown < L::ORDERS) lv.orders[lv.n_shown++] = {q.order_id, q.qty, 0};
            });
        });
        (side == BID ? s.n_bid : s.n_ask) = n;
    }
}

struct Session {
    std::string root;
    std::vector<std::string> days;
    uint32_t day = 0;
    int book = 3;              // index into BOOKS
    int32_t security = 4916;
    size_t position = 0;       // next packet index
    Day loaded;
};

enum class Exit { Restart, Day, Book, Quit, Finished };

template <class Book>
static Exit run(Session& ss, L::Shared* sh, const ClockInfo& clk) {
    Day& day = ss.loaded;
    const auto& pk = day.packets;
    L::Status status{};
    status.security = ss.security;
    status.n_days = uint32_t(ss.days.size());
    status.day = ss.day;
    for (size_t i = 0; i < ss.days.size(); ++i) std::snprintf(status.days[i], 16, "%s", ss.days[i].c_str());
    std::snprintf(status.book, 16, "%s", BOOKS[ss.book]);
    status.packets_total = pk.size();
    status.day_start_ns = pk.empty() ? 0 : pk.front().capture_ns;
    status.day_end_ns = pk.empty() ? 0 : pk.back().capture_ns;

    auto publish_status = [&](L::RunState st, uint64_t cap, size_t done) {
        status.state = st;
        status.capture_ns = cap;
        status.packets_done = done;
        status.speed = sh->control.speed();
        ++status.heartbeat;
        sh->status.write(status);
    };

    Book book;
    if constexpr (requires(Book b) { b.set_tick(0, 1); }) {
        for (auto& [sid, t] : derive_ticks(pk)) book.set_tick(sid, t);
    }

    // catch up to the current position without timing or publishing
    Events ev;
    Frames fr;
    publish_status(L::RunState::CatchingUp, status.day_start_ns, 0);
    for (size_t i = 0; i < ss.position && i < pk.size(); ++i) {
        ev.clear();
        frame_packet(pk[i].data, pk[i].len, fr);
        decode_frames(fr, ev);
        for (const auto& o : ev.orders) book.apply(o);
    }

    static L::BookSnap snap;   // large; reused
    Window win;
    Outbox outbox;
    Strategy strat{ss.security};
    std::vector<int32_t> tob_sids;
    tob_sids.reserve(64);
    uint32_t last_seq = 0;

    const double tpn = 1.0 / clk.ns_per_tick;
    const uint64_t snap_every = uint64_t(16e6 * tpn), stats_every = uint64_t(250e6 * tpn);
    uint64_t next_snap = 0, next_stats = 0, publish_ticks = 0, publishes = 0;
    uint64_t done_at_stats = ss.position, wall_at_stats = ticks();

    uint32_t seen_cmd = sh->control.cmd_seq.load(std::memory_order_acquire);
    double speed = sh->control.speed();
    bool paused = sh->control.paused.load(std::memory_order_acquire) != 0;
    // pacing anchor: packet with replay time anchor_t is due at wall tick anchor_w
    uint64_t anchor_w = ticks(), anchor_t = ss.position < pk.size() ? pk[ss.position].t : 0;

    auto do_publish = [&](uint64_t now, uint64_t cap, size_t done, L::RunState st, bool force) {
        if (force || now >= next_snap) {
            const uint64_t a = ticks();
            snapshot(book, ss.security, cap, snap);
            sh->book.write(snap);
            status.resting_orders = book.resting_orders();
            status.orders_out = outbox.sent;
            publish_status(st, cap, done);
            publish_ticks += ticks() - a;
            ++publishes;
            next_snap = now + snap_every;
        }
        if (force || now >= next_stats) {
            L::Stats st_out{};
            fill_stats(win, clk.ns_per_tick, st_out);
            st_out.updated_wall_ns = uint64_t(double(now) * clk.ns_per_tick);
            const double secs = double(now - wall_at_stats) * clk.ns_per_tick * 1e-9;
            st_out.packets_per_second = secs > 0 ? double(done - done_at_stats) / secs : 0;
            st_out.publish_mean_ns = publishes ? double(publish_ticks) * clk.ns_per_tick / double(publishes) : 0;
            st_out.clock_resolution_ns = clk.resolution_ns;
            st_out.clock_overhead_ns = clk.overhead_ns;
            sh->stats.write(st_out);
            done_at_stats = done;
            wall_at_stats = now;
            next_stats = now + stats_every;
        }
    };

    // returns an exit reason if a command arrived
    auto poll = [&](size_t i, Exit& why) -> bool {
        const double sp = sh->control.speed();
        const bool pa = sh->control.paused.load(std::memory_order_relaxed) != 0;
        if (sp != speed || pa != paused) {           // re-anchor the pace at the current packet
            speed = sp;
            paused = pa;
            anchor_w = ticks();
            anchor_t = i < pk.size() ? pk[i].t : 0;
        }
        const uint32_t c = sh->control.cmd_seq.load(std::memory_order_acquire);
        if (c == seen_cmd) return false;
        seen_cmd = c;
        const auto cmd = L::Cmd(sh->control.cmd.load(std::memory_order_relaxed));
        const int32_t arg = sh->control.arg.load(std::memory_order_relaxed);
        switch (cmd) {
        case L::Cmd::Restart: ss.position = 0; why = Exit::Restart; return true;
        case L::Cmd::Day:
            if (arg >= 0 && size_t(arg) < ss.days.size()) { ss.day = uint32_t(arg); ss.position = 0; why = Exit::Day; return true; }
            return false;
        case L::Cmd::Book:
            if (arg >= 0 && arg < 4) { ss.book = arg; ss.position = i; why = Exit::Book; return true; }
            return false;
        case L::Cmd::Quit: why = Exit::Quit; return true;
        default: return false;
        }
    };

    size_t i = ss.position;
    while (!g_stop) {
        Exit why;
        if (poll(i, why)) return why;
        const uint64_t now0 = ticks();
        if (i >= pk.size()) {                         // end of the day: hold the last state
            do_publish(now0, status.day_end_ns, i, L::RunState::Finished, false);
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
            continue;
        }
        if (paused) {
            do_publish(now0, i ? pk[i - 1].capture_ns : status.day_start_ns, i, L::RunState::Paused, false);
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
            continue;
        }

        const Packet& p = pk[i];
        uint64_t t0;
        if (speed > 0) {
            t0 = anchor_w + uint64_t(double(p.t - anchor_t) / speed * tpn);
            bool interrupted = false;
            // Sleep while the packet is far away (stays responsive, saves power), spin for the
            // last 5 ms: OS sleeps can overshoot by milliseconds, which would show up as queueing.
            while (true) {
                const uint64_t now = ticks();
                if (now >= t0) break;
                const double wait_ns = double(t0 - now) * clk.ns_per_tick;
                if (wait_ns > 6e6) {
                    do_publish(now, i ? pk[i - 1].capture_ns : status.day_start_ns, i, L::RunState::Running, false);
                    std::this_thread::sleep_for(std::chrono::nanoseconds(int64_t(std::min(wait_ns - 5e6, 10e6))));
                    if (poll(i, why)) return why;
                    if (paused || sh->control.speed() != speed) { interrupted = true; break; }
                }
            }
            if (interrupted) continue;
        } else {
            t0 = ticks();
        }
        const uint64_t t1 = ticks();

        frame_packet<true>(p.data, p.len, fr);       // with trades, for the viewer's tape
        if (last_seq && fr.seq != last_seq + 1) ++status.sequence_gaps;
        last_seq = fr.seq;
        const uint64_t t2 = ticks();

        ev.clear();
        decode_frames(fr, ev);
        const uint64_t t3 = ticks();

        tob_sids.clear();
        for (const auto& o : ev.orders) {
            book.apply(o);
            tob_sids.push_back(o.security_id);
        }
        const uint64_t t4 = ticks();

        std::sort(tob_sids.begin(), tob_sids.end());
        tob_sids.erase(std::unique(tob_sids.begin(), tob_sids.end()), tob_sids.end());
        bool have_quote = false;
        int64_t bpx = 0, bq = 0, apx = 0, aq = 0;
        for (int32_t sid : tob_sids) {
            int64_t p1, q1, p2, q2;
            const bool hb = book.best(sid, BID, p1, q1);
            const bool ha = book.best(sid, ASK, p2, q2);
            if (sid == strat.sid && hb && ha) { have_quote = true; bpx = p1; bq = q1; apx = p2; aq = q2; }
        }
        const uint64_t t5 = ticks();

        OrderMsg om;
        const bool fire = have_quote && strat.decide(bpx, bq, apx, aq, om);
        const uint64_t t6 = ticks();

        if (fire) outbox.ring[outbox.sent++ & 4095] = om;
        if (have_quote) {
            Snapshot& s = outbox.snap;
            __atomic_store_n(&s.seq, s.seq + 1, __ATOMIC_RELEASE);
            s.sending_time = fr.sending_time;
            s.bid_px = bpx; s.bid_qty = bq; s.ask_px = apx; s.ask_qty = aq;
            __atomic_store_n(&s.seq, s.seq + 1, __ATOMIC_RELEASE);
        }
        const uint64_t t7 = ticks();

        const uint64_t d[L::STAGES] = {t1 - t0, t2 - t1, t3 - t2, t4 - t3, t5 - t4, t6 - t5, t7 - t6, t7 - t0};
        win.add(d);

        // trades of the shown security go to the tape (outside the timed stages)
        for (const auto& tr : ev.trades) {
            if (tr.security_id != ss.security) continue;
            const uint64_t n = sh->trade_count.load(std::memory_order_relaxed);
            sh->trades[n % L::TRADES] = {p.capture_ns, tr.price, tr.qty, tr.aggressor, {}};
            sh->trade_count.store(n + 1, std::memory_order_release);
        }

        ++i;
        do_publish(t7, p.capture_ns, i, L::RunState::Running, false);
    }
    return Exit::Quit;
}

int main(int argc, char** argv) {
    Session ss;
    ss.root = "../data.nosync/slim";
    std::string want_day;
    double speed = 1;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--data" && i + 1 < argc) ss.root = argv[++i];
        else if (a == "--day" && i + 1 < argc) want_day = argv[++i];
        else if (a == "--speed" && i + 1 < argc) speed = std::atof(argv[++i]);
        else if (a == "--security" && i + 1 < argc) ss.security = std::atoi(argv[++i]);
        else if (a == "--book" && i + 1 < argc) {
            const std::string b = argv[++i];
            for (int k = 0; k < 4; ++k) if (b == BOOKS[k]) ss.book = k;
        } else {
            std::fprintf(stderr, "usage: live [--data DIR] [--day YYYYMMDD] [--book hash|baseline|flat|pool] [--speed X] [--security SID]\n");
            return 2;
        }
    }
    ss.days = list_days(ss.root);
    if (ss.days.empty()) { std::fprintf(stderr, "no day folders with .slim files in %s\n", ss.root.c_str()); return 1; }
    for (size_t k = 0; k < ss.days.size(); ++k) if (ss.days[k] == want_day) ss.day = uint32_t(k);

    const ClockInfo clk = calibrate_clock();
    if (clk.backwards || clk.overhead_ns > 1000) { std::fprintf(stderr, "clock unusable\n"); return 3; }

    L::Shared* sh = L::open_shared(true);
    if (!sh) { std::perror("shared memory"); return 1; }
    sh->control.set_speed(speed);
    std::signal(SIGINT, on_signal);
    std::signal(SIGTERM, on_signal);

    std::string loaded;
    while (!g_stop) {
        if (loaded != ss.days[ss.day]) {
            L::Status st{};
            st.state = L::RunState::Loading;
            st.n_days = uint32_t(ss.days.size());
            st.day = ss.day;
            for (size_t k = 0; k < ss.days.size(); ++k) std::snprintf(st.days[k], 16, "%s", ss.days[k].c_str());
            std::snprintf(st.book, 16, "%s", BOOKS[ss.book]);
            sh->status.write(st);
            load_day(ss.root, ss.days[ss.day], ss.loaded);
            loaded = ss.days[ss.day];
            sh->trade_count.store(0, std::memory_order_release);
            std::fprintf(stderr, "live: %s, %zu packets, book %s\n", loaded.c_str(), ss.loaded.packets.size(), BOOKS[ss.book]);
        }
        Exit why;
        switch (ss.book) {
        case 0: why = run<BaselineBook>(ss, sh, clk); break;
        case 1: why = run<FlatBook>(ss, sh, clk); break;
        case 2: why = run<PoolBook>(ss, sh, clk); break;
        default: why = run<HashBook>(ss, sh, clk); break;
        }
        if (why == Exit::Quit) break;
        if (why == Exit::Restart || why == Exit::Day) sh->trade_count.store(0, std::memory_order_release);
    }
    L::close_shared(sh, true);
    return 0;
}
