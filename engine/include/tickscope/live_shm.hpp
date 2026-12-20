// Shared memory between the live engine (writer) and the viewer (reader).
//
// The engine never waits for the viewer: every block it publishes is a seqlock (the writer
// bumps `seq` to odd, copies, bumps to even; a reader retries if it saw an odd or changed
// value), trades go into a ring buffer with a monotonically increasing counter, and viewer
// commands are plain atomics the engine polls between packets.
//
// POSIX shared memory object "/tickscope.live" (shm_open + mmap), created by the engine.
#pragma once
#include <atomic>
#include <cstdint>
#include <cstring>
#include <fcntl.h>
#include <new>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

namespace tickscope::live {

constexpr const char* SHM_NAME = "/tickscope.live";
constexpr uint32_t MAGIC = 0x5453'4C56;   // "TSLV"
constexpr uint32_t VERSION = 1;
constexpr int LEVELS = 15;                // price levels per side in a snapshot
constexpr int ORDERS = 64;                // orders per level in a snapshot (front of the queue)
constexpr int TRADES = 4096;              // trade ring size
constexpr int MAX_DAYS = 8;
constexpr int STAGES = 8;                 // 7 stages + total
constexpr int HIST = 40;                  // total-latency histogram: bucket b = [2^(b/2), 2^((b+1)/2)) ns

// ---- seqlock -------------------------------------------------------------------------
template <class T>
struct Seqlocked {
    std::atomic<uint64_t> seq{0};
    T value;

    void write(const T& v) {
        const uint64_t s = seq.load(std::memory_order_relaxed);
        seq.store(s + 1, std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_release);
        std::memcpy(static_cast<void*>(&value), &v, sizeof(T));
        std::atomic_thread_fence(std::memory_order_release);
        seq.store(s + 2, std::memory_order_release);
    }

    // false if the writer kept overwriting (caller keeps its previous copy)
    bool read(T& out) const {
        for (int tries = 0; tries < 64; ++tries) {
            const uint64_t s1 = seq.load(std::memory_order_acquire);
            if (s1 & 1) continue;
            std::memcpy(static_cast<void*>(&out), &value, sizeof(T));
            std::atomic_thread_fence(std::memory_order_acquire);
            if (seq.load(std::memory_order_relaxed) == s1) return s1 != 0;
        }
        return false;
    }
};

// ---- published blocks ----------------------------------------------------------------
struct ShownOrder {
    uint64_t order_id;
    int32_t qty;
    uint32_t reserved;
};

struct ShownLevel {
    int64_t price;      // mantissa (ES: / 1e11)
    int64_t qty;
    int32_t count;      // orders at this price
    int32_t n_shown;    // orders copied into `orders`, front of the queue first
    ShownOrder orders[ORDERS];
};

struct BookSnap {
    uint64_t capture_ns;     // capture time of the last packet applied
    int32_t security;
    int32_t n_bid, n_ask;
    int32_t reserved;
    ShownLevel bid[LEVELS];  // best first
    ShownLevel ask[LEVELS];
};

struct Trade {
    uint64_t capture_ns;
    int64_t price;
    int32_t qty;
    uint8_t aggressor;       // 1 buy, 2 sell
    uint8_t reserved[3];
};

struct StageStats {
    double mean, p50, p99, p999, max;
};

struct Stats {                  // latency over the last WINDOW packets
    uint64_t updated_wall_ns;
    uint64_t window_packets;
    double packets_per_second;  // processed per wall second, last update interval
    double publish_mean_ns;     // cost of building a book snapshot (outside the 7 stages)
    double clock_resolution_ns;
    double clock_overhead_ns;
    StageStats stage[STAGES];   // 1_queue .. 7_out, total
    uint32_t hist[HIST];        // total latency histogram of the window
};

enum class RunState : uint32_t { Loading = 0, CatchingUp = 1, Running = 2, Paused = 3, Finished = 4 };

struct Status {
    uint64_t heartbeat;         // increments on every publish
    uint64_t capture_ns;        // replay clock
    uint64_t day_start_ns, day_end_ns;
    uint64_t packets_done, packets_total;
    uint64_t resting_orders, sequence_gaps, orders_out;
    double speed;               // 0 = as fast as possible
    RunState state;
    int32_t security;
    uint32_t day, n_days;
    char days[MAX_DAYS][16];    // folder names, e.g. 20250327
    char book[16];              // book implementation in use
};

// ---- viewer -> engine ----------------------------------------------------------------
enum class Cmd : uint32_t { None = 0, Restart = 1, Day = 2, Book = 3, Quit = 4 };

struct Control {
    std::atomic<uint64_t> speed_bits{0};   // double; 0 = max
    std::atomic<uint32_t> paused{0};
    std::atomic<uint32_t> cmd_seq{0};      // bumped after cmd/arg are written
    std::atomic<uint32_t> cmd{0};
    std::atomic<int32_t> arg{0};

    void set_speed(double s) { uint64_t b; std::memcpy(&b, &s, 8); speed_bits.store(b, std::memory_order_release); }
    double speed() const { uint64_t b = speed_bits.load(std::memory_order_acquire); double s; std::memcpy(&s, &b, 8); return s; }
    void send(Cmd c, int32_t a = 0) {
        cmd.store(uint32_t(c), std::memory_order_relaxed);
        arg.store(a, std::memory_order_relaxed);
        cmd_seq.fetch_add(1, std::memory_order_release);
    }
};

struct Shared {
    uint32_t magic;
    uint32_t version;
    Control control;
    Seqlocked<Status> status;
    Seqlocked<BookSnap> book;
    Seqlocked<Stats> stats;
    std::atomic<uint64_t> trade_count{0};  // trades written so far; slot = count % TRADES
    Trade trades[TRADES];
};

// Engine: create (or reuse) and initialise. Viewer: open; nullptr until the engine exists.
inline Shared* open_shared(bool create) {
    if (create) shm_unlink(SHM_NAME);      // start clean (macOS cannot resize an existing object)
    const int fd = shm_open(SHM_NAME, create ? (O_CREAT | O_RDWR) : O_RDWR, 0600);
    if (fd < 0) return nullptr;
    if (create && ftruncate(fd, sizeof(Shared)) != 0) { close(fd); return nullptr; }
    if (!create) {
        struct stat st;
        if (fstat(fd, &st) != 0 || size_t(st.st_size) < sizeof(Shared)) { close(fd); return nullptr; }
    }
    void* p = mmap(nullptr, sizeof(Shared), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    if (p == MAP_FAILED) return nullptr;
    auto* s = static_cast<Shared*>(p);
    if (create) {
        std::memset(p, 0, sizeof(Shared));
        new (&s->control) Control();
        s->version = VERSION;
        std::atomic_thread_fence(std::memory_order_release);
        s->magic = MAGIC;
    } else if (s->magic != MAGIC || s->version != VERSION) {
        munmap(p, sizeof(Shared));
        return nullptr;
    }
    return s;
}

inline void close_shared(Shared* s, bool unlink) {
    if (s) munmap(s, sizeof(Shared));
    if (unlink) shm_unlink(SHM_NAME);
}

}  // namespace tickscope::live
