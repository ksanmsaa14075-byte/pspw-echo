// SPDX-License-Identifier: GPL-3.0-or-later
#include "dns_block.h"
#include "applog.h"

#include <cstddef> // size_t, used by orbis/Net.h prototypes below

// Net.h declares sceNetSetDnsInfoToKernel() with no parameters; the real symbol takes (info, flags).
#define sceNetSetDnsInfoToKernel hdr_sceNetSetDnsInfoToKernel
#include <orbis/Net.h>
#undef sceNetSetDnsInfoToKernel
extern "C" int sceNetSetDnsInfoToKernel(void *info, int flags); // info = OrbisNetDnsInfo, applies live to kernel

#include <atomic>
#include <cstdint>
#include <cstring>
#include <strings.h>
#include <thread>

namespace dns_block {
namespace {

// PS4 sockaddr_in (len + family + port + addr + 8 pad), all 16 bytes, net byte order.
struct SockAddrIn {
    uint8_t len, family;
    uint16_t port;
    uint32_t addr;
    uint8_t zero[8];
};
constexpr int AF_INET = 2, SOCK_DGRAM = 2;
constexpr uint32_t LOOPBACK = 0x0100007Fu; // 127.0.0.1 in network byte order
constexpr uint16_t PORT53 = 0x3500u;       // htons(53)

typedef OrbisNetDnsInfo Dns; // { uint32_t primary_dns; uint32_t secondary_dns; } net byte order

std::atomic<bool> g_stop{false};
int g_listen = -1;
std::thread g_worker;
Dns g_saved{0, 0};

SockAddrIn make_addr(uint32_t a, uint16_t p) {
    SockAddrIn s{};
    s.len = sizeof s;
    s.family = AF_INET;
    s.port = p;
    s.addr = a;
    return s;
}

// Lowercase the QNAME labels of a DNS query into out; return bytes consumed (name + qtype + qclass), or 0.
size_t question_len(const uint8_t *q, size_t n, char *out, size_t out_sz) {
    size_t i = 12, o = 0; // header is 12 bytes
    while (i < n && q[i] != 0) {
        size_t lbl = q[i++];
        if (lbl > 63 || i + lbl > n)
            return 0;
        for (size_t k = 0; k < lbl && o + 1 < out_sz; k++) {
            char c = (char)q[i + k];
            out[o++] = (c >= 'A' && c <= 'Z') ? c + 32 : c;
        }
        if (o + 1 < out_sz)
            out[o++] = '.';
        i += lbl;
    }
    out[o < out_sz ? o : out_sz - 1] = 0;
    if (i >= n || q[i] != 0)
        return 0;
    return i + 1 + 4; // null label + qtype + qclass
}

bool is_blocked(const char *name) {
    return strstr(name, "playstation") != nullptr || strstr(name, ".sony") != nullptr ||
           strstr(name, "sonyentertainmentnetwork") != nullptr;
}

// Build an A 0.0.0.0 answer in place after the question; return total packet length.
size_t make_block_reply(uint8_t *buf, size_t qlen) {
    buf[2] = 0x81; // QR=1, RD copied
    buf[3] = 0x80; // RA=1, RCODE=0
    buf[6] = 0x00; buf[7] = 0x01; // ANCOUNT=1
    buf[8] = buf[9] = buf[10] = buf[11] = 0; // NS/AR = 0
    static const uint8_t ans[] = {0xC0, 0x0C, 0, 1, 0, 1, 0, 0, 0, 0, 0, 4, 0, 0, 0, 0};
    memcpy(buf + qlen, ans, sizeof ans);
    return qlen + sizeof ans;
}

void worker(uint32_t upstream) {
    int up = sceNetSocket("rs_dns_up", AF_INET, SOCK_DGRAM, 0);
    SockAddrIn up_addr = make_addr(upstream, PORT53);
    uint8_t buf[2048];
    while (!g_stop.load()) {
        SockAddrIn from{};
        unsigned fl = sizeof from;
        int n = sceNetRecvfrom(g_listen, buf, sizeof buf, 0, (OrbisNetSockaddr *)&from, &fl);
        if (n < 12) // aborted on stop, or a runt packet
            continue;
        char name[256];
        size_t qlen = question_len(buf, n, name, sizeof name);
        if (qlen && is_blocked(name)) {
            size_t rlen = make_block_reply(buf, qlen);
            sceNetSendto(g_listen, buf, rlen, 0, (OrbisNetSockaddr *)&from, sizeof from);
            continue;
        }
        // Forward verbatim to the real upstream and relay its answer back.
        if (up < 0)
            continue;
        sceNetSendto(up, buf, n, 0, (OrbisNetSockaddr *)&up_addr, sizeof up_addr);
        SockAddrIn ru{};
        unsigned rl = sizeof ru;
        int m = sceNetRecvfrom(up, buf, sizeof buf, 0, (OrbisNetSockaddr *)&ru, &rl);
        if (m > 0)
            sceNetSendto(g_listen, buf, m, 0, (OrbisNetSockaddr *)&from, sizeof from);
    }
    if (up >= 0)
        sceNetSocketClose(up);
}

} // namespace

// ponytail: single worker, one query at a time, blocking upstream recv. Install-time
// DNS volume is tiny; fan out only if a lookup storm ever stalls the download.
Guard::Guard() {
    Dns cur{};
    if (sceNetGetDnsInfo(&cur, 0) < 0 || cur.primary_dns == 0 || cur.primary_dns == LOOPBACK) {
        applog::line("dns_block: no usable upstream DNS (primary=0x%08X); not blocking", cur.primary_dns);
        return;
    }
    g_saved = cur;
    g_listen = sceNetSocket("rs_dns", AF_INET, SOCK_DGRAM, 0);
    SockAddrIn bind = make_addr(LOOPBACK, PORT53);
    if (g_listen < 0 || sceNetBind(g_listen, (OrbisNetSockaddr *)&bind, sizeof bind) < 0) {
        applog::line("dns_block: bind 127.0.0.1:53 failed (sock=%d); not blocking", g_listen);
        if (g_listen >= 0) { sceNetSocketClose(g_listen); g_listen = -1; }
        return;
    }
    g_stop = false;
    g_worker = std::thread(worker, g_saved.primary_dns);
    Dns loop{LOOPBACK, 0};
    if (sceNetSetDnsInfoToKernel(&loop, 0) < 0) {
        applog::line("dns_block: sceNetSetDnsInfoToKernel failed; not blocking");
        g_stop = true;
        sceNetSocketAbort(g_listen, 0);
        if (g_worker.joinable()) g_worker.join();
        sceNetSocketClose(g_listen);
        g_listen = -1;
        return;
    }
    active = true;
    applog::line("dns_block: PSN blocked, upstream DNS 0x%08X", g_saved.primary_dns);
}

Guard::~Guard() {
    if (!active)
        return;
    sceNetSetDnsInfoToKernel(&g_saved, 0); // restore first, so lookups work even if the thread lingers
    g_stop = true;
    if (g_listen >= 0)
        sceNetSocketAbort(g_listen, 0); // unblock recvfrom
    if (g_worker.joinable())
        g_worker.join();
    if (g_listen >= 0)
        sceNetSocketClose(g_listen);
    g_listen = -1;
    applog::line("dns_block: DNS restored to 0x%08X", g_saved.primary_dns);
}

} // namespace dns_block
