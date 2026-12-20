// TickScope jitter (#10): how much the operating system disturbs one thread.
//
//   jitter --test spin|wake [--seconds 20] [--rt none|qos|rt|slack] [--cpu N] [--period-us 1000]
//          [--out f.json] [--label TEXT]
//
//   spin  a busy loop reads the clock as fast as it can; any gap above 1 us is time the thread
//         did not run (interrupts, other threads, the scheduler moving it). This is what a
//         spinning feed handler loses.
//   wake  the thread sleeps until a deadline every --period-us and records how late it woke
//         up. This is what a blocking receive (net_recv --mode block) pays per packet.
// --rt applies rt.hpp's settings to the thread first (and says what took effect).
#include <algorithm>
#include <cinttypes>
#include <cstdio>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#include "tickscope/net.hpp"
#include "tickscope/rt.hpp"

using namespace tickscope;

static void sleep_until_ns(uint64_t t) {
#if defined(__APPLE__)
    mach_wait_until(uint64_t(double(t) / net::mach_ns_per_tick()));
#else
    timespec ts{time_t(t / 1'000'000'000ull), long(t % 1'000'000'000ull)};
    while (clock_nanosleep(CLOCK_REALTIME, TIMER_ABSTIME, &ts, nullptr) == EINTR) {}
#endif
}

int main(int argc, char** argv) {
    std::string test = "spin", mode = "none", out, label;
    double seconds = 20, period_us = 1000;
    int cpu = -1;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--test" && i + 1 < argc) test = argv[++i];
        else if (a == "--seconds" && i + 1 < argc) seconds = std::atof(argv[++i]);
        else if (a == "--rt" && i + 1 < argc) mode = argv[++i];
        else if (a == "--cpu" && i + 1 < argc) cpu = std::atoi(argv[++i]);
        else if (a == "--period-us" && i + 1 < argc) period_us = std::atof(argv[++i]);
        else if (a == "--out" && i + 1 < argc) out = argv[++i];
        else if (a == "--label" && i + 1 < argc) label = argv[++i];
        else { std::fprintf(stderr, "unknown argument %s\n", a.c_str()); return 2; }
    }
    const std::string applied = rt::apply(mode, cpu);
    const uint64_t dur = uint64_t(seconds * 1e9);
    char b[1024];
    std::string js;

    if (test == "spin") {
        // gap buckets (us): >1, >2, >5, >10, >50, >100, >500, >1000
        static const double edges[] = {1, 2, 5, 10, 50, 100, 500, 1000};
        uint64_t count[8] = {}, loops = 0, lost = 0, max_gap = 0;
        const uint64_t start = net::now_ns();
        uint64_t prev = start;
        for (;;) {
            const uint64_t t = net::now_ns();
            const uint64_t gap = t - prev;
            prev = t;
            ++loops;
            if (gap > 1000) {
                lost += gap;
                max_gap = std::max(max_gap, gap);
                for (int k = 7; k >= 0; --k) if (double(gap) > edges[k] * 1000) { ++count[k]; break; }
            }
            if (t - start >= dur) break;
        }
        const double secs = double(prev - start) * 1e-9;
        uint64_t total = 0;
        for (auto c : count) total += c;
        std::snprintf(b, sizeof b,
                      "{\"label\": \"%s\", \"test\": \"spin\", \"rt\": \"%s\", \"applied\": \"%s\", \"seconds\": %.1f, "
                      "\"loops_per_us\": %.1f, \"gaps_over_1us_per_s\": %.1f, \"time_lost_pct\": %.4f, \"max_gap_us\": %.1f, "
                      "\"gaps_by_size_us\": {\"1-2\": %" PRIu64 ", \"2-5\": %" PRIu64 ", \"5-10\": %" PRIu64 ", \"10-50\": %" PRIu64
                      ", \"50-100\": %" PRIu64 ", \"100-500\": %" PRIu64 ", \"500-1000\": %" PRIu64 ", \">1000\": %" PRIu64 "}}\n",
                      label.c_str(), mode.c_str(), applied.c_str(), secs, double(loops) / (secs * 1e6), double(total) / secs,
                      100.0 * double(lost) / (secs * 1e9), double(max_gap) * 1e-3, count[0], count[1], count[2], count[3],
                      count[4], count[5], count[6], count[7]);
        js = b;
    } else if (test == "wake") {
        const uint64_t period = uint64_t(period_us * 1000);
        std::vector<uint64_t> late;
        late.reserve(size_t(seconds * 1e9 / double(period)) + 16);
        const uint64_t start = net::now_ns() + period;
        for (uint64_t deadline = start; deadline < start + dur; deadline += period) {
            sleep_until_ns(deadline);
            const uint64_t t = net::now_ns();
            late.push_back(t > deadline ? t - deadline : 0);
        }
        std::sort(late.begin(), late.end());
        auto q = [&](double p) { return double(late[std::min(late.size() - 1, size_t(p * double(late.size())))]) * 1e-3; };
        double mean = 0;
        for (auto x : late) mean += double(x);
        mean = mean / double(late.size()) * 1e-3;
        std::snprintf(b, sizeof b,
                      "{\"label\": \"%s\", \"test\": \"wake\", \"rt\": \"%s\", \"applied\": \"%s\", \"wakeups\": %zu, "
                      "\"period_us\": %.0f, \"late_us\": {\"mean\": %.2f, \"p50\": %.2f, \"p90\": %.2f, \"p99\": %.2f, "
                      "\"p99.9\": %.2f, \"max\": %.2f}}\n",
                      label.c_str(), mode.c_str(), applied.c_str(), late.size(), period_us, mean, q(0.5), q(0.9), q(0.99),
                      q(0.999), double(late.back()) * 1e-3);
        js = b;
    } else {
        std::fprintf(stderr, "--test spin|wake\n");
        return 2;
    }
    std::fputs(js.c_str(), stdout);
    if (!out.empty()) std::ofstream(out) << js;
    return 0;
}
