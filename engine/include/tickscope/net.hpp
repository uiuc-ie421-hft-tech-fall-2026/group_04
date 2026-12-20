// UDP sockets for the network path (net_send / net_recv), and the clock both sides and the
// kernel share, so one packet can be followed from send() through the kernel into the engine.
//
//   macOS   kernel receive timestamp SO_TIMESTAMP_MONOTONIC = mach_absolute_time() when the
//           datagram reached the socket; the programs read mach_absolute_time() too
//   Linux   SO_TIMESTAMPNS = CLOCK_REALTIME when the kernel received the packet; the programs
//           read CLOCK_REALTIME
//
// Multicast (224.0.0.0/4) joins the group on the interface given by its IPv4 address
// (127.0.0.1 = loopback). TTL is 0, so nothing leaves this machine. Any other address is
// plain unicast.
#pragma once
#include <arpa/inet.h>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <unistd.h>
#if defined(__APPLE__)
#include <mach/mach_time.h>
#endif

namespace tickscope::net {

// ---- the shared clock, in nanoseconds -----------------------------------------------------
inline double mach_ns_per_tick() {
#if defined(__APPLE__)
    static const double r = [] { mach_timebase_info_data_t tb; mach_timebase_info(&tb); return double(tb.numer) / tb.denom; }();
    return r;
#else
    return 1.0;
#endif
}

inline uint64_t now_ns() {
#if defined(__APPLE__)
    return uint64_t(double(mach_absolute_time()) * mach_ns_per_tick());
#else
    timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return uint64_t(ts.tv_sec) * 1'000'000'000ull + uint64_t(ts.tv_nsec);
#endif
}

inline const char* clock_name() {
#if defined(__APPLE__)
    return "mach_absolute_time + SO_TIMESTAMP_MONOTONIC";
#else
    return "CLOCK_REALTIME + SO_TIMESTAMPNS";
#endif
}

inline bool is_multicast(const char* ip) {
    in_addr a{};
    inet_pton(AF_INET, ip, &a);
    return (ntohl(a.s_addr) >> 28) == 0xE;
}

inline void die(const char* what) {
    std::fprintf(stderr, "%s: %s\n", what, std::strerror(errno));
    std::exit(1);
}

// ---- receive side -------------------------------------------------------------------------
struct RxSocket {
    int fd = -1;
    int rcvbuf = 0;          // what the kernel actually granted
};

inline RxSocket open_rx(const char* group, uint16_t port, const char* iface, int rcvbuf, bool nonblocking) {
    RxSocket s;
    s.fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (s.fd < 0) die("socket");
    int one = 1;
    setsockopt(s.fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
#ifdef SO_REUSEPORT
    setsockopt(s.fd, SOL_SOCKET, SO_REUSEPORT, &one, sizeof one);
#endif
    if (rcvbuf > 0) {
        // macOS caps the buffer at kern.ipc.maxsockbuf: step down until the kernel accepts
        for (int b = rcvbuf; b >= 65536; b -= b / 8)
            if (setsockopt(s.fd, SOL_SOCKET, SO_RCVBUF, &b, sizeof b) == 0) break;
    }
    socklen_t len = sizeof s.rcvbuf;
    getsockopt(s.fd, SOL_SOCKET, SO_RCVBUF, &s.rcvbuf, &len);
#if defined(__APPLE__)
    if (setsockopt(s.fd, SOL_SOCKET, SO_TIMESTAMP_MONOTONIC, &one, sizeof one) < 0) die("SO_TIMESTAMP_MONOTONIC");
#else
    if (setsockopt(s.fd, SOL_SOCKET, SO_TIMESTAMPNS, &one, sizeof one) < 0) die("SO_TIMESTAMPNS");
#endif
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(port);
    const bool mc = is_multicast(group);
    if (mc) a.sin_addr.s_addr = htonl(INADDR_ANY);
    else inet_pton(AF_INET, group, &a.sin_addr);
    if (bind(s.fd, reinterpret_cast<sockaddr*>(&a), sizeof a) < 0) die("bind");
    if (mc) {
        ip_mreq m{};
        inet_pton(AF_INET, group, &m.imr_multiaddr);
        inet_pton(AF_INET, iface, &m.imr_interface);
        if (setsockopt(s.fd, IPPROTO_IP, IP_ADD_MEMBERSHIP, &m, sizeof m) < 0) die("IP_ADD_MEMBERSHIP");
    }
    if (nonblocking) fcntl(s.fd, F_SETFL, fcntl(s.fd, F_GETFL) | O_NONBLOCK);
    return s;
}

// One datagram. Returns its length (-1: nothing yet in non-blocking mode); kernel_ns = 0 if
// the kernel attached no timestamp.
inline ssize_t receive(int fd, uint8_t* buf, size_t cap, uint64_t& kernel_ns) {
    alignas(cmsghdr) char ctl[128];
    iovec iov{buf, cap};
    msghdr msg{};
    msg.msg_iov = &iov;
    msg.msg_iovlen = 1;
    msg.msg_control = ctl;
    msg.msg_controllen = sizeof ctl;
    const ssize_t n = recvmsg(fd, &msg, 0);
    if (n < 0) return -1;
    kernel_ns = 0;
    for (cmsghdr* c = CMSG_FIRSTHDR(&msg); c; c = CMSG_NXTHDR(&msg, c)) {
        if (c->cmsg_level != SOL_SOCKET) continue;
#if defined(__APPLE__)
        if (c->cmsg_type == SCM_TIMESTAMP_MONOTONIC) {
            uint64_t t;
            std::memcpy(&t, CMSG_DATA(c), sizeof t);
            kernel_ns = uint64_t(double(t) * mach_ns_per_tick());
        }
#else
        if (c->cmsg_type == SCM_TIMESTAMPNS) {
            timespec ts;
            std::memcpy(&ts, CMSG_DATA(c), sizeof ts);
            kernel_ns = uint64_t(ts.tv_sec) * 1'000'000'000ull + uint64_t(ts.tv_nsec);
        }
#endif
    }
    return n;
}

// ---- send side ----------------------------------------------------------------------------
struct TxSocket {
    int fd = -1;
    sockaddr_in to{};
};

inline TxSocket open_tx(const char* group, uint16_t port, const char* iface) {
    TxSocket s;
    s.fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (s.fd < 0) die("socket");
    int big = 8 << 20;
    setsockopt(s.fd, SOL_SOCKET, SO_SNDBUF, &big, sizeof big);
    if (is_multicast(group)) {
        in_addr ifa{};
        inet_pton(AF_INET, iface, &ifa);
        if (setsockopt(s.fd, IPPROTO_IP, IP_MULTICAST_IF, &ifa, sizeof ifa) < 0) die("IP_MULTICAST_IF");
        unsigned char loop = 1, ttl = 0;      // deliver to this machine, never beyond it
        setsockopt(s.fd, IPPROTO_IP, IP_MULTICAST_LOOP, &loop, sizeof loop);
        setsockopt(s.fd, IPPROTO_IP, IP_MULTICAST_TTL, &ttl, sizeof ttl);
    }
    s.to.sin_family = AF_INET;
    s.to.sin_port = htons(port);
    inet_pton(AF_INET, group, &s.to.sin_addr);
    return s;
}

}  // namespace tickscope::net
