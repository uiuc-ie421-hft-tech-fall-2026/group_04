// TickScope net_recv: the engine fed from a real UDP socket instead of memory. Times every
// packet from send() through the kernel into the order book and out again.
//
//   net_recv [--group 239.255.31.10] [--port 14310] [--iface 127.0.0.1] [--mode spin|block]
//            [--rcvbuf BYTES] [--book hash] [--rt none|qos|rt|slack] [--cpu N] [--out f.json] [--label TEXT]
//            file.slim ...
//
//   --mode spin   non-blocking recvmsg() in a busy loop (one core at 100%; what HFT feed
//                 handlers do)
//          block  blocking recvmsg(): the thread sleeps and the kernel wakes it per packet
//   files         used only to learn tick sizes before the first packet (a real engine reads
//                 the instrument definitions before the open); the packets come from the socket
//
// Per packet, on one clock shared with the sender and the kernel (net.hpp):
//   0a wire      send() called -> kernel received it on this socket (loopback: the sender's
//                network stack + the receive path up to the socket buffer)
//   0b wakeup    kernel received it -> recvmsg() returned it to the engine (waiting in the socket
//                buffer behind earlier packets + spin poll or thread wake-up + the system call)
// then the replay's stages on ticks() (clock.hpp):
//   2 parse, 3 decode, 4 apply, 5 top of book, 6 strategy, 7 out
// and  kernel -> out = 0b + stages 2..7: from the kernel holding the packet to the order and
// snapshot being out of the engine.
// Lost datagrams are counted from gaps in the MDP sequence numbers.
#include <algorithm>
#include <cinttypes>
#include <cstdio>
#include <fstream>
#include <string>
#include <sys/utsname.h>
#include <vector>

#include "tickscope/book_baseline.hpp"
#include "tickscope/book_flat.hpp"
#include "tickscope/book_pool.hpp"
#include "tickscope/clock.hpp"
#include "tickscope/mdp3.hpp"
#include "tickscope/net.hpp"
#include "tickscope/pipeline.hpp"
#include "tickscope/rt.hpp"

using namespace tickscope;

struct Options {
    std::string group = "239.255.31.10", iface = "127.0.0.1", mode = "spin", book = "hash", out, label;
    uint16_t port = 14310;
    int rcvbuf = 8 << 20;
    double idle_exit = 10;
    std::string rt = "none";   // scheduling of the receive thread (rt.hpp): none | qos | rt
    int cpu = -1;              // Linux: pin to this core     // give up if nothing arrives for this long (seconds)
    std::vector<std::string> files;
};

struct Pct { double mean, p50, p90, p99, p999, max; };

static Pct pct(std::vector<uint64_t> v, double scale) {
    if (v.empty()) return {};
    std::sort(v.begin(), v.end());
    auto at = [&](double q) { return double(v[std::min(v.size() - 1, size_t(q * double(v.size())))]) * scale; };
    double s = 0;
    for (auto x : v) s += double(x);
    return {s / double(v.size()) * scale, at(0.5), at(0.9), at(0.99), at(0.999), double(v.back()) * scale};
}

template <class Book>
static int run(const Options& o) {
    const ClockInfo clk = calibrate_clock();
    Book book;
    {
        std::vector<std::vector<uint8_t>> bufs;
        std::vector<Packet> pk;
        for (auto& f : o.files) { bufs.push_back(read_file(f.c_str())); index_packets(bufs.back(), 0, pk); }
        if constexpr (requires(Book b) { b.set_tick(0, 1); })
            for (auto& [sid, t] : derive_ticks(pk)) book.set_tick(sid, t);
    }
    const bool spin = o.mode == "spin";
    net::RxSocket rx = net::open_rx(o.group.c_str(), o.port, o.iface.c_str(), o.rcvbuf, spin);
    const std::string applied = rt::apply(o.rt, o.cpu);
    std::fprintf(stderr, "net_recv: %s:%u on %s, %s, rcvbuf %d, book %s, %s - waiting\n", o.group.c_str(), o.port,
                 o.iface.c_str(), o.mode.c_str(), rx.rcvbuf, o.book.c_str(), applied.c_str());

    Events ev;
    ev.orders.reserve(256); ev.levels.reserve(256); ev.marks.reserve(64);
    Frames fr;
    Outbox outbox;
    Strategy strat{4916};
    std::vector<int32_t> tob;
    constexpr size_t RES = 8'000'000;
    std::vector<uint64_t> wire, wake, k2out, stage[6], proc;
    for (auto* v : {&wire, &wake, &k2out, &proc}) v->reserve(RES);
    for (auto& v : stage) v.reserve(RES);

    alignas(64) static uint8_t buf[65536];
    uint64_t packets = 0, lost = 0, no_kernel_ts = 0, last_seq = 0, orders_out = 0, framing = 0;
    uint64_t first_ns = 0, last_ns = 0, polls_empty = 0;
    if (!spin) {                       // wake up now and then to notice a sender that never comes
        timeval tv{0, 200'000};
        setsockopt(rx.fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    }
    const uint64_t idle_ns = uint64_t(o.idle_exit * 1e9);
    uint64_t last_seen = net::now_ns();
    for (;;) {
        uint64_t kns;
        const ssize_t n = net::receive(rx.fd, buf, sizeof buf, kns);
        if (n < 0) {
            if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) net::die("recvmsg");
            if ((++polls_empty & 4095) == 0 || !spin)
                if (net::now_ns() - last_seen > idle_ns) { std::fprintf(stderr, "net_recv: nothing for %.0f s, stopping\n", o.idle_exit); break; }
            continue;
        }
        const uint64_t t_user = net::now_ns();
        const uint64_t T1 = ticks();
        last_seen = t_user;
        if (n == 4 && std::memcmp(buf, "END!", 4) == 0) { if (packets) break; continue; }
        if (n < 12 + 8) continue;
        const uint32_t len = uint32_t(n) - 8;
        uint64_t sent_ns;
        std::memcpy(&sent_ns, buf + len, 8);

        frame_packet(buf, len, fr);                                   // 2 parse
        if (!fr.ok) ++framing;
        if (last_seq && fr.seq > last_seq + 1) lost += fr.seq - last_seq - 1;
        last_seq = fr.seq;
        const uint64_t T2 = ticks();
        ev.clear();                                                   // 3 decode
        if (!decode_frames(fr, ev)) ++framing;
        const uint64_t T3 = ticks();
        tob.clear();                                                  // 4 apply
        for (const auto& e : ev.orders) { book.apply(e); tob.push_back(e.security_id); }
        const uint64_t T4 = ticks();
        std::sort(tob.begin(), tob.end());                            // 5 top of book
        tob.erase(std::unique(tob.begin(), tob.end()), tob.end());
        bool have = false;
        int64_t bp = 0, bq = 0, ap = 0, aq = 0;
        for (int32_t sid : tob) {
            int64_t p1, q1, p2, q2;
            const bool hb = book.best(sid, BID, p1, q1), ha = book.best(sid, ASK, p2, q2);
            if (sid == strat.sid && hb && ha) { have = true; bp = p1; bq = q1; ap = p2; aq = q2; }
        }
        const uint64_t T5 = ticks();
        OrderMsg om;                                                  // 6 strategy
        const bool fire = have && strat.decide(bp, bq, ap, aq, om);
        const uint64_t T6 = ticks();
        if (fire) { outbox.ring[outbox.sent++ & 4095] = om; ++orders_out; }   // 7 out
        if (have) {
            Snapshot& s = outbox.snap;
            __atomic_store_n(&s.seq, s.seq + 1, __ATOMIC_RELEASE);
            s.sending_time = fr.sending_time; s.bid_px = bp; s.bid_qty = bq; s.ask_px = ap; s.ask_qty = aq;
            __atomic_store_n(&s.seq, s.seq + 1, __ATOMIC_RELEASE);
        }
        const uint64_t T7 = ticks();

        const uint64_t ts[7] = {T1, T2, T3, T4, T5, T6, T7};
        for (int k = 0; k < 6; ++k) stage[k].push_back(ts[k + 1] - ts[k]);
        const uint64_t proc_ns = uint64_t(double(T7 - T1) * clk.ns_per_tick);
        proc.push_back(T7 - T1);
        if (kns) {
            wire.push_back(kns > sent_ns ? kns - sent_ns : 0);
            wake.push_back(t_user > kns ? t_user - kns : 0);
            k2out.push_back((t_user > kns ? t_user - kns : 0) + proc_ns);
        } else {
            ++no_kernel_ts;
        }
        if (!first_ns) first_ns = t_user;
        last_ns = t_user;
        ++packets;
    }
    const double secs = double(last_ns - first_ns) * 1e-9;

    std::string js;
    char b[900];
    utsname un{};
    uname(&un);
    std::snprintf(b, sizeof b,
                  "{\n \"label\": \"%s\",\n \"os\": \"%s %s %s\",\n \"scheduling\": \"%s\",\n \"mode\": \"%s\",\n \"book\": \"%s\",\n \"group\": \"%s\",\n \"iface\": \"%s\",\n"
                  " \"rcvbuf_bytes\": %d,\n \"packets\": %" PRIu64 ",\n \"lost\": %" PRIu64 ",\n \"lost_pct\": %.4f,\n"
                  " \"seconds\": %.2f,\n \"packets_per_second\": %.0f,\n \"no_kernel_timestamp\": %" PRIu64 ",\n"
                  " \"framing_errors\": %" PRIu64 ",\n \"orders_out\": %" PRIu64 ",\n \"empty_polls\": %" PRIu64 ",\n"
                  " \"clock\": {\"net\": \"%s\", \"stages\": \"%s\", \"stage_resolution_ns\": %.2f},\n",
                  o.label.c_str(), un.sysname, un.release, un.machine, applied.c_str(), o.mode.c_str(), o.book.c_str(), o.group.c_str(), o.iface.c_str(), rx.rcvbuf, packets, lost,
                  100.0 * double(lost) / double(std::max<uint64_t>(packets + lost, 1)), secs, double(packets) / std::max(secs, 1e-9),
                  no_kernel_ts, framing, orders_out, polls_empty, net::clock_name(), clk.source, clk.resolution_ns);
    js += b;
    js += " \"latency_ns\": {\n";
    auto line = [&](const char* name, const std::vector<uint64_t>& v, double scale, bool last) {
        const Pct p = pct(v, scale);
        std::snprintf(b, sizeof b, "  \"%s\": {\"mean\": %.1f, \"p50\": %.0f, \"p90\": %.0f, \"p99\": %.0f, \"p99.9\": %.0f, \"max\": %.0f}%s\n",
                      name, p.mean, p.p50, p.p90, p.p99, p.p999, p.max, last ? "" : ",");
        js += b;
    };
    static const char* names[6] = {"2_parse", "3_decode", "4_apply", "5_top_of_book", "6_strategy", "7_out"};
    line("0a_wire_send_to_kernel", wire, 1.0, false);
    line("0b_kernel_to_engine", wake, 1.0, false);
    for (int k = 0; k < 6; ++k) line(names[k], stage[k], clk.ns_per_tick, false);
    line("engine_2_to_7", proc, clk.ns_per_tick, false);
    line("kernel_to_out", k2out, 1.0, true);
    js += " }\n}\n";
    std::fputs(js.c_str(), stdout);
    if (!o.out.empty()) std::ofstream(o.out) << js;
    return 0;
}

int main(int argc, char** argv) {
    Options o;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--group" && i + 1 < argc) o.group = argv[++i];
        else if (a == "--port" && i + 1 < argc) o.port = uint16_t(std::atoi(argv[++i]));
        else if (a == "--iface" && i + 1 < argc) o.iface = argv[++i];
        else if (a == "--mode" && i + 1 < argc) o.mode = argv[++i];
        else if (a == "--rcvbuf" && i + 1 < argc) o.rcvbuf = std::atoi(argv[++i]);
        else if (a == "--book" && i + 1 < argc) o.book = argv[++i];
        else if (a == "--out" && i + 1 < argc) o.out = argv[++i];
        else if (a == "--label" && i + 1 < argc) o.label = argv[++i];
        else if (a == "--idle-exit" && i + 1 < argc) o.idle_exit = std::atof(argv[++i]);
        else if (a == "--rt" && i + 1 < argc) o.rt = argv[++i];
        else if (a == "--cpu" && i + 1 < argc) o.cpu = std::atoi(argv[++i]);
        else o.files.push_back(a);
    }
    if (o.mode != "spin" && o.mode != "block") { std::fprintf(stderr, "--mode spin|block\n"); return 2; }
    if (o.book == "baseline") return run<BaselineBook>(o);
    if (o.book == "flat") return run<FlatBook>(o);
    if (o.book == "pool") return run<PoolBook>(o);
    if (o.book == "hash") return run<HashBook>(o);
    std::fprintf(stderr, "unknown --book %s\n", o.book.c_str());
    return 2;
}
