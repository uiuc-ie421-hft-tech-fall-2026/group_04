// Scheduling settings that reduce jitter for the calling thread (#10).
//
//   none  the OS default
//   qos   macOS: QoS class USER_INTERACTIVE (runs on performance cores, scheduled first among
//         normal threads). Linux: nice -20 (needs root or CAP_SYS_NICE).
//   rt    qos, plus macOS: real-time "time constraint" policy (the thread is scheduled ahead of
//         all normal threads for `computation` out of every `constraint` window; a thread that
//         keeps running past its computation is demoted by the kernel, so this suits a thread
//         that wakes, works briefly and sleeps). Linux: SCHED_FIFO priority 80 and mlockall
//         (needs root or CAP_SYS_NICE / CAP_IPC_LOCK).
//   cpu   Linux only: pin the thread to one core (Apple Silicon has no core pinning).
// apply() returns a line saying what took effect, so a refused setting is never silent.
#pragma once
#include <cerrno>
#include <cstring>
#include <pthread.h>
#include <string>
#if defined(__APPLE__)
#include <mach/mach.h>
#include <mach/mach_time.h>
#include <mach/thread_policy.h>
#include <pthread/qos.h>
#else
#include <sched.h>
#include <sys/mman.h>
#include <sys/resource.h>
#endif

namespace tickscope::rt {

inline std::string apply(const std::string& mode, int cpu = -1, double computation_us = 200, double constraint_us = 1000) {
    std::string r;
    if (mode != "none" && mode != "qos" && mode != "rt") return "unknown --rt mode (none|qos|rt)";
#if defined(__APPLE__)
    (void)cpu;
    if (mode == "none") return "default scheduling";
    if (pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0) == 0) r = "QoS user-interactive";
    else r = "QoS user-interactive REFUSED";
    if (mode == "rt") {
        mach_timebase_info_data_t tb;
        mach_timebase_info(&tb);
        auto us_to_abs = [&](double us) { return uint32_t(us * 1000.0 * tb.denom / tb.numer); };
        thread_time_constraint_policy_data_t p;
        p.period = 0;
        p.computation = us_to_abs(computation_us);
        p.constraint = us_to_abs(constraint_us);
        p.preemptible = 1;
        const kern_return_t kr = thread_policy_set(mach_thread_self(), THREAD_TIME_CONSTRAINT_POLICY,
                                                   reinterpret_cast<thread_policy_t>(&p), THREAD_TIME_CONSTRAINT_POLICY_COUNT);
        r += kr == KERN_SUCCESS ? ", real-time policy (" + std::to_string(int(computation_us)) + " us of every " +
                                      std::to_string(int(constraint_us)) + " us)"
                                : ", real-time policy REFUSED (" + std::to_string(kr) + ")";
    }
#else
    (void)computation_us;
    (void)constraint_us;
    if (cpu >= 0) {
        cpu_set_t s;
        CPU_ZERO(&s);
        CPU_SET(cpu, &s);
        r += pthread_setaffinity_np(pthread_self(), sizeof s, &s) == 0 ? "pinned to cpu " + std::to_string(cpu)
                                                                         : "pinning REFUSED";
    }
    if (mode == "none") return r.empty() ? "default scheduling" : r;
    if (!r.empty()) r += ", ";
    r += setpriority(PRIO_PROCESS, 0, -20) == 0 ? "nice -20" : std::string("nice -20 REFUSED (") + std::strerror(errno) + ")";
    if (mode == "rt") {
        sched_param sp{};
        sp.sched_priority = 80;
        r += sched_setscheduler(0, SCHED_FIFO, &sp) == 0 ? ", SCHED_FIFO 80"
                                                         : std::string(", SCHED_FIFO REFUSED (") + std::strerror(errno) + ")";
        r += mlockall(MCL_CURRENT | MCL_FUTURE) == 0 ? ", mlockall" : ", mlockall REFUSED";
    }
#endif
    return r;
}

}  // namespace tickscope::rt
