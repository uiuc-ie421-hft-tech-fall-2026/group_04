// TickScope net_send: plays captured CME packets onto the network as UDP datagrams, at the
// recorded pace (or faster), the way CME's multicast feed arrives at a trading server.
//
//   net_send [--group 239.255.31.10] [--port 14310] [--iface 127.0.0.1] [--speed X]
//            [--max-seconds N] file.slim ...
//
//   --speed  1 = recorded pace, X = X times faster, 0 = as fast as possible
//   --iface  IPv4 address of the interface multicast goes out on (127.0.0.1 = loopback);
//            TTL is 0, so the datagrams never leave this machine
//
// Each datagram is the original MDP3 payload (packet header + messages) followed by 8 bytes:
// the send time on the shared clock (net.hpp), read just before sendto(). net_recv strips them.
// A 4-byte "END!" datagram (sent 5 times) tells the receiver the replay is over.
#include <algorithm>
#include <cstdio>
#include <string>
#include <thread>
#include <vector>

#include "tickscope/net.hpp"
#include "tickscope/pipeline.hpp"

using namespace tickscope;

int main(int argc, char** argv) {
    std::string group = "239.255.31.10", iface = "127.0.0.1";
    uint16_t port = 14310;
    double speed = 1, max_seconds = 0;
    std::vector<std::string> files;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--group" && i + 1 < argc) group = argv[++i];
        else if (a == "--port" && i + 1 < argc) port = uint16_t(std::atoi(argv[++i]));
        else if (a == "--iface" && i + 1 < argc) iface = argv[++i];
        else if (a == "--speed" && i + 1 < argc) speed = std::atof(argv[++i]);
        else if (a == "--max-seconds" && i + 1 < argc) max_seconds = std::atof(argv[++i]);
        else files.push_back(a);
    }
    if (files.empty()) {
        std::fprintf(stderr, "usage: net_send [--group IP] [--port P] [--iface IP] [--speed X] [--max-seconds N] file.slim ...\n");
        return 2;
    }
    std::vector<std::vector<uint8_t>> bufs;
    std::vector<Packet> packets;
    for (auto& f : files) {
        bufs.push_back(read_file(f.c_str()));
        index_packets(bufs.back(), 0, packets);
    }
    std::stable_sort(packets.begin(), packets.end(), [](const Packet& a, const Packet& b) { return a.capture_ns < b.capture_ns; });
    const uint64_t first = packets.empty() ? 0 : packets.front().capture_ns;
    for (auto& p : packets) p.t = p.capture_ns - first;
    if (max_seconds > 0)
        packets.erase(std::remove_if(packets.begin(), packets.end(), [&](const Packet& p) { return p.t >= uint64_t(max_seconds * 1e9); }),
                      packets.end());

    net::TxSocket tx = net::open_tx(group.c_str(), port, iface.c_str());
    std::vector<uint8_t> dg(2048);
    uint64_t sent = 0, retries = 0, late_100us = 0, max_late = 0;
    const uint64_t start = net::now_ns() + 200'000'000;     // give the receiver a moment
    while (net::now_ns() < start) {}
    for (const Packet& p : packets) {
        if (speed > 0) {
            const uint64_t due = start + uint64_t(double(p.t) / speed);
            uint64_t now = net::now_ns();
            if (due > now + 2'000'000)                        // far ahead: sleep most of it
                std::this_thread::sleep_for(std::chrono::nanoseconds(due - now - 1'000'000));
            while ((now = net::now_ns()) < due) {}
            const uint64_t late = now - due;
            if (late > 100'000) ++late_100us;
            max_late = std::max(max_late, late);
        }
        const uint32_t n = std::min<uint32_t>(p.len, uint32_t(dg.size() - 8));
        std::memcpy(dg.data(), p.data, n);
        for (;;) {
            const uint64_t t = net::now_ns();
            std::memcpy(dg.data() + n, &t, 8);
            if (sendto(tx.fd, dg.data(), n + 8, 0, reinterpret_cast<sockaddr*>(&tx.to), sizeof tx.to) >= 0) break;
            if (errno != ENOBUFS && errno != EAGAIN) net::die("sendto");
            ++retries;                                       // interface queue full: try again
        }
        ++sent;
    }
    const double secs = double(net::now_ns() - start) * 1e-9;
    for (int i = 0; i < 5; ++i) {
        sendto(tx.fd, "END!", 4, 0, reinterpret_cast<sockaddr*>(&tx.to), sizeof tx.to);
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    const double span = packets.empty() ? 0 : double(packets.back().t) * 1e-9;
    std::printf("{\"sent\": %llu, \"recorded_seconds\": %.1f, \"wall_seconds\": %.2f, \"speed\": %g, \"sent_per_second\": %.0f, "
                "\"send_retries\": %llu, \"late_over_100us\": %llu, \"max_late_us\": %.1f}\n",
                (unsigned long long)sent, span, secs, speed, double(sent) / secs, (unsigned long long)retries,
                (unsigned long long)late_100us, double(max_late) * 1e-3);
    return 0;
}
