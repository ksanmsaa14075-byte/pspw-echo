// SPDX-License-Identifier: GPL-3.0-or-later

#ifdef RELIABLE_HOST_TEST
// Host self-test build: no game headers, online_* are provided by the test.
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define RS_LOG_DIR ""
#include "features/online/online.h"
#define rel_log(...) ((void)0)
#else
#include "core/common.h"
#include "features/online/online.h"
#define rel_log(...) rs_log(__VA_ARGS__)
#endif
#include "features/online/reliable.h"

#define HDR 10

typedef struct {
    uint8_t *pkt; // whole datagram; the ack fields are patched at each send
    uint16_t len;
    uint8_t tries;
    uint32_t rto;
    uint64_t next_ms;
} Tx;
typedef struct {
    uint8_t *body; // buffered out-of-order message: kind + body
    uint16_t len;
} Rx;
typedef struct {
    uint16_t tx_next, tx_base; // next seq to give, oldest unacked
    uint16_t rx_next;          // next seq we deliver
    int ack_due;
    uint64_t ack_at;
    Tx tx[RS_REL_WINDOW];
    Rx rx[RS_REL_WINDOW];
} Peer;

typedef struct Rel Rel;
struct Rel {
    Peer peer[RS_REL_PEERS];
    reliable_handler handler[256];
    reliable_lost_handler lost;
    uint64_t now;
    int self;
    uint32_t session;
    // transport, so the self-test can run two endpoints in one process
    int (*send)(Rel *r, int dst, const void *data, size_t len);
    int (*present)(Rel *r, int slot);
};

static void peer_clear(Peer *p) {
    for (int i = 0; i < RS_REL_WINDOW; i++) {
        free(p->tx[i].pkt);
        free(p->rx[i].body);
    }
    memset(p, 0, sizeof(*p));
}

static void put16(uint8_t *d, uint16_t v) { d[0] = (uint8_t)v, d[1] = (uint8_t)(v >> 8); }
static void put32(uint8_t *d, uint32_t v) { put16(d, (uint16_t)v), put16(d + 2, (uint16_t)(v >> 16)); }
static uint16_t get16(const uint8_t *d) { return (uint16_t)(d[0] | d[1] << 8); }
static uint32_t get32(const uint8_t *d) { return get16(d) | (uint32_t)get16(d + 2) << 16; }

// Fills the ack fields (our receive state for this peer) and sends.
static void xmit(Rel *r, int slot, uint8_t *pkt, size_t len) {
    Peer *p = &r->peer[slot];
    uint32_t bits = 0;
    for (int i = 0; i < RS_REL_WINDOW; i++)
        if (p->rx[(uint16_t)(p->rx_next + 1 + i) % RS_REL_WINDOW].body)
            bits |= 1u << i;
    put16(pkt + 4, p->rx_next);
    put32(pkt + 6, bits);
    p->ack_due = 0;
    r->send(r, slot, pkt, len);
}

static int send_one(Rel *r, int slot, uint8_t kind, const void *body, size_t len) {
    Peer *p = &r->peer[slot];
    if ((uint16_t)(p->tx_next - p->tx_base) >= RS_REL_WINDOW || !r->present(r, slot))
        return 0;
    Tx *t = &p->tx[p->tx_next % RS_REL_WINDOW];
    uint8_t *pkt = malloc(HDR + 1 + len);
    if (!pkt)
        return 0;
    pkt[0] = RS_REL_MAGIC, pkt[1] = 1;
    put16(pkt + 2, p->tx_next);
    pkt[HDR] = kind;
    if (len)
        memcpy(pkt + HDR + 1, body, len);
    t->pkt = pkt, t->len = (uint16_t)(HDR + 1 + len), t->tries = 1, t->rto = RS_REL_RTO_MS, t->next_ms = r->now + t->rto;
    p->tx_next++;
    xmit(r, slot, pkt, t->len);
    return 1;
}

static int rel_send(Rel *r, int dst, uint8_t kind, const void *body, size_t len) {
    if (!kind || len > RS_REL_MAX_BODY || (len && !body))
        return 0;
    if (dst != ONLINE_BROADCAST)
        return dst >= 0 && dst < RS_REL_PEERS && dst != r->self ? send_one(r, dst, kind, body, len) : 0;
    int n = 0;
    for (int s = 0; s < RS_REL_PEERS; s++)
        if (s != r->self)
            n += send_one(r, s, kind, body, len);
    return n;
}

static void deliver(Rel *r, int src, const uint8_t *msg, size_t len) {
    reliable_handler h = r->handler[msg[0]];
    if (h)
        h(src, msg + 1, len - 1);
}

static void tx_free(Peer *p, uint16_t s, uint16_t span) {
    if ((uint16_t)(s - p->tx_base) < span) {
        Tx *t = &p->tx[s % RS_REL_WINDOW];
        free(t->pkt);
        t->pkt = NULL;
    }
}

static void rel_recv(Rel *r, int src, const uint8_t *b, size_t n) {
    if (src < 0 || src >= RS_REL_PEERS || n < HDR || b[0] != RS_REL_MAGIC)
        return;
    Peer *p = &r->peer[src];
    // Acks: everything below `ack` is done, the bitmap lists later ones.
    uint16_t ack = get16(b + 4), span = (uint16_t)(p->tx_next - p->tx_base);
    uint32_t bits = get32(b + 6);
    if ((uint16_t)(ack - p->tx_base) <= span) {
        for (uint16_t s = p->tx_base; s != ack; s++)
            tx_free(p, s, span);
        for (int i = 0; i < RS_REL_WINDOW; i++)
            if (bits >> i & 1)
                tx_free(p, (uint16_t)(ack + 1 + i), span);
        while (p->tx_base != p->tx_next && !p->tx[p->tx_base % RS_REL_WINDOW].pkt)
            p->tx_base++;
    }
    if (!(b[1] & 1) || n < HDR + 1)
        return;
    uint16_t d = (uint16_t)(get16(b + 2) - p->rx_next);
    if (!p->ack_due)
        p->ack_due = 1, p->ack_at = r->now + RS_REL_ACK_MS;
    if (d >= 0x8000) { // duplicate of something delivered: the sender missed our ack
        p->ack_at = r->now;
        return;
    }
    if (d >= RS_REL_WINDOW)
        return;
    if (d) {
        Rx *x = &p->rx[get16(b + 2) % RS_REL_WINDOW];
        if (x->body) // duplicate of something buffered
            return;
        if ((x->body = malloc(n - HDR)))
            memcpy(x->body, b + HDR, x->len = (uint16_t)(n - HDR));
        return;
    }
    p->rx_next++;
    deliver(r, src, b + HDR, n - HDR);
    for (;;) { // the handler may have reset or fed this stream: look again each time
        Rx *x = &p->rx[p->rx_next % RS_REL_WINDOW];
        if (!x->body)
            break;
        uint8_t *m = x->body;
        uint16_t len = x->len;
        x->body = NULL;
        p->rx_next++;
        deliver(r, src, m, len);
        free(m);
    }
}

static void rel_tick(Rel *r, uint64_t now) {
    r->now = now;
    for (int s = 0; s < RS_REL_PEERS; s++) {
        Peer *p = &r->peer[s];
        if (s == r->self || (p->tx_next == p->tx_base && !p->ack_due && p->rx_next == 0))
            continue;
        int gone = !r->present(r, s), lost = gone && p->tx_next != p->tx_base;
        for (uint16_t q = p->tx_base; !gone && q != p->tx_next; q++) {
            Tx *t = &p->tx[q % RS_REL_WINDOW];
            if (!t->pkt || now < t->next_ms)
                continue;
            if (t->tries >= RS_REL_MAX_TRIES) {
                gone = lost = 1;
                break;
            }
            t->tries++;
            t->rto = t->rto * 3 / 2 > RS_REL_RTO_MAX_MS ? RS_REL_RTO_MAX_MS : t->rto * 3 / 2;
            t->next_ms = now + t->rto;
            xmit(r, s, t->pkt, t->len);
        }
        if (gone) {
            rel_log("OrbiSkate: reliable: peer %d %s", s, lost ? "lost" : "left");
            peer_clear(p);
            if (lost && r->lost)
                r->lost(s);
        } else if (p->ack_due && now >= p->ack_at) {
            uint8_t pkt[HDR] = {RS_REL_MAGIC, 0};
            xmit(r, s, pkt, sizeof(pkt));
        }
    }
}

static void rel_reset(Rel *r) {
    for (int s = 0; s < RS_REL_PEERS; s++)
        peer_clear(&r->peer[s]);
}

#ifndef RELIABLE_HOST_TEST
static int net_send(Rel *r, int dst, const void *data, size_t len) {
    (void)r;
    return online_send(dst, data, len);
}
static int net_present(Rel *r, int slot) {
    (void)r;
    return online_peer_present(slot);
}
static Rel g_rel = {.send = net_send, .present = net_present};

void reliable_set_handler(uint8_t kind, reliable_handler fn) { g_rel.handler[kind] = fn; }
void reliable_set_lost_handler(reliable_lost_handler fn) { g_rel.lost = fn; }
int reliable_send(int dst_slot, uint8_t kind, const void *body, size_t len) { return rel_send(&g_rel, dst_slot, kind, body, len); }
void reliable_receive(int src_slot, const uint8_t *buf, size_t n) { rel_recv(&g_rel, src_slot, buf, n); }
void reliable_reset(void) { rel_reset(&g_rel); }

void reliable_tick(uint64_t now_ms) {
    uint32_t id = online_session_id();
    if (id != g_rel.session) { // joined, left or switched session: old streams mean nothing
        g_rel.session = id;
        rel_reset(&g_rel);
    }
    g_rel.self = online_slot();
    rel_tick(&g_rel, now_ms);
}
#endif
