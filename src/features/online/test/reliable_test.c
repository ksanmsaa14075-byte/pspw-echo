// SPDX-License-Identifier: GPL-3.0-or-later
// Host self-test of the reliable layer. Build/run: see reliable.h. Two endpoints (slots 0 and 1) exchange 1000 messages each
// way over a fake link with 20% loss, reordering and 10% duplicates; each must arrive exactly once and in order.
#include "../reliable.c"
#include <assert.h>

typedef struct {
    uint8_t d[1500];
    size_t n;
    int dst, src;
    uint64_t at;
} Pkt;
static Pkt q[4096];
static int nq;
static uint64_t g_t;
static Rel A, B;
static unsigned sent_dg, dropped, duped;

static int tsend(Rel *r, int dst, const void *data, size_t len) {
    sent_dg++;
    int copies = 1 + (rand() % 10 == 0);
    duped += copies - 1;
    for (int c = 0; c < copies; c++) {
        if (rand() % 5 == 0) { // 20% loss
            dropped++;
            continue;
        }
        assert(nq < 4096);
        q[nq] = (Pkt){.n = len, .dst = dst, .src = r->self, .at = g_t + (uint64_t)(rand() % 60)}; // jitter reorders
        memcpy(q[nq++].d, data, len);
    }
    return 1;
}
static int tpresent(Rel *r, int s) { (void)r, (void)s; return 1; }

#define N 1000
static int next_in[2], bad;
static unsigned lost_calls;
static void on_msg(int src, const uint8_t *body, size_t len) {
    int me = 1 - src; // two endpoints: the receiver is the other one
    uint32_t v;
    if (len != 4 + (size_t)(src * 7))
        bad++;
    memcpy(&v, body, 4);
    if ((int)v != next_in[me]++)
        bad++;
}
static void on_lost(int s) { (void)s, lost_calls++; }

int main(void) {
    srand(12345);
    Rel *e[2] = {&A, &B};
    for (int i = 0; i < 2; i++) {
        e[i]->self = i, e[i]->send = tsend, e[i]->present = tpresent, e[i]->lost = on_lost;
        e[i]->handler[7] = on_msg;
    }
    int sent[2] = {0, 0}, full = 0;
    for (g_t = 0; g_t < 120000; g_t++) {
        for (int i = 0; i < 2; i++) // one message every 3 ms per side, retried when the window is full
            if (g_t % 3 == 0 && sent[i] < N) {
                uint8_t body[64];
                uint32_t v = (uint32_t)sent[i];
                memcpy(body, &v, 4);
                if (rel_send(e[i], 1 - i, 7, body, 4 + (size_t)(i * 7)))
                    sent[i]++;
                else
                    full++;
            }
        for (int k = 0; k < nq;) { // deliver what is due, in arbitrary order
            if (q[k].at > g_t) { k++; continue; }
            Pkt p = q[k];
            q[k] = q[--nq];
            e[p.dst]->now = g_t;
            rel_recv(e[p.dst], p.src, p.d, p.n);
        }
        rel_tick(&A, g_t), rel_tick(&B, g_t);
        if (next_in[0] == N && next_in[1] == N && sent[0] == N && sent[1] == N) {
            // let the last acks land, then check that nothing is left unacked
            int pending = A.peer[1].tx_base != A.peer[1].tx_next || B.peer[0].tx_base != B.peer[0].tx_next;
            if (!pending)
                break;
        }
    }
    printf("sent %d+%d messages (window full %d times); datagrams %u, dropped %u, duplicated %u; ended at t=%llu ms\n", sent[0], sent[1],
           full, sent_dg, dropped, duped, (unsigned long long)g_t);
    printf("delivered A->B %d, B->A %d, out-of-order/duplicate/bad %d, lost-peer callbacks %u\n", next_in[1], next_in[0], bad, lost_calls);
    assert(next_in[0] == N && next_in[1] == N && !bad && !lost_calls);
    assert(A.peer[1].tx_base == A.peer[1].tx_next && B.peer[0].tx_base == B.peer[0].tx_next);

    // dead peer: nothing answers, the 8th try declares it lost
    nq = 0;
    rel_reset(&A), rel_reset(&B);
    A.now = g_t = 0;
    assert(rel_send(&A, 1, 7, "abcd", 4) == 1);
    assert(rel_send(&A, 1, 0, "x", 1) == 0 && rel_send(&A, 1, 7, NULL, RS_REL_MAX_BODY + 1) == 0);
    unsigned before = lost_calls;
    for (g_t = 0; g_t < 20000 && lost_calls == before; g_t++)
        nq = 0, rel_tick(&A, g_t);
    printf("dead peer declared lost after %llu ms\n", (unsigned long long)g_t);
    assert(lost_calls == before + 1 && A.peer[1].tx_next == 0);
    printf("OK\n");
    return 0;
}
