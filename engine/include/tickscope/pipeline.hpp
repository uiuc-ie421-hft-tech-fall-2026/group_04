// Pieces shared by the benchmark replay (replay.cpp) and the live engine (live.cpp):
// capture loading, per-day ID remapping, tick derivation, and stages 6-7 (strategy stub,
// outbound order, top-of-book snapshot).
#pragma once
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <numeric>
#include <unordered_map>
#include <vector>

#include "mdp3.hpp"

namespace tickscope {

struct Packet {
    uint64_t capture_ns;
    uint64_t t;           // replay time: ns since the start of its own stream
    const uint8_t* data;
    uint32_t len;
    uint8_t stream;       // 0 unless --merge combines several days
};

// Streams of different days share SecurityIDs and OrderIDs, so merged streams get their own
// ID ranges. Stream 0 keeps the original IDs.
inline void remap(Events& ev, uint8_t stream) {
    if (!stream) return;
    const int32_t sid_off = int32_t(stream) << 28;
    const uint64_t oid_tag = uint64_t(stream) << 56;
    for (auto& o : ev.orders) { o.security_id += sid_off; o.order_id ^= oid_tag; }
    for (auto& l : ev.levels) l.security_id += sid_off;
    for (auto& t : ev.trades) t.security_id += sid_off;
    for (auto& f : ev.fills) f.order_id ^= oid_tag;
}

inline std::vector<uint8_t> read_file(const char* path) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) { std::fprintf(stderr, "cannot open %s\n", path); std::exit(1); }
    std::vector<uint8_t> buf(size_t(f.tellg()));
    f.seekg(0);
    f.read(reinterpret_cast<char*>(buf.data()), std::streamsize(buf.size()));
    return buf;
}

inline void index_packets(const std::vector<uint8_t>& buf, uint8_t stream, std::vector<Packet>& out) {
    size_t off = 0;
    while (off + 16 <= buf.size()) {
        const uint8_t* h = buf.data() + off;
        const uint16_t len = rd<uint16_t>(h + 14);
        if (off + 16 + len > buf.size()) break;
        out.push_back({rd<uint64_t>(h), 0, h + 16, len, stream});
        off += 16 + len;
    }
}

// Tick size per security = gcd of every price seen (stand-in for template 54 definitions).
inline std::unordered_map<int32_t, int64_t> derive_ticks(const std::vector<Packet>& packets) {
    std::unordered_map<int32_t, int64_t> g;
    Events ev;
    for (const auto& pk : packets) {
        ev.clear();
        decode_packet(pk.data, pk.len, ev);
        remap(ev, pk.stream);
        for (const auto& o : ev.orders)
            if (o.price != PRICE_NULL) g[o.security_id] = std::gcd(g[o.security_id], o.price < 0 ? -o.price : o.price);
        for (const auto& l : ev.levels)
            if (l.price != PRICE_NULL) g[l.security_id] = std::gcd(g[l.security_id], l.price < 0 ? -l.price : l.price);
    }
    for (auto& [sid, t] : g)
        if (t == 0) t = 1'000'000'000;
    return g;
}

// ---- stages 6 and 7: strategy stub, order encoding, snapshot publishing ----------------

struct OrderMsg {              // fixed-size outbound order (iLink-like layout, not sent anywhere)
    uint64_t client_id;
    int64_t price;
    int32_t security_id;
    int32_t qty;
    uint8_t side;
    uint8_t pad[7];
};

struct Snapshot {              // what the live viewer will read from shared memory
    uint64_t seq;              // seqlock: odd while writing
    uint64_t sending_time;
    int64_t bid_px, bid_qty, ask_px, ask_qty;
};

struct Outbox {
    std::vector<OrderMsg> ring = std::vector<OrderMsg>(4096);
    uint64_t sent = 0;
    Snapshot snap{};
};

// Imbalance rule on the front month: join the bid when it is 4x the ask (and vice versa).
// The rule only exists to put a realistic decision on the critical path.
struct Strategy {
    int32_t sid;
    uint64_t next_id = 1;
    bool decide(int64_t bpx, int64_t bq, int64_t apx, int64_t aq, OrderMsg& out) {
        if (bq > 4 * aq) { out = {next_id++, bpx, sid, 1, BID, {}}; return true; }
        if (aq > 4 * bq) { out = {next_id++, apx, sid, 1, ASK, {}}; return true; }
        return false;
    }
};

}  // namespace tickscope
