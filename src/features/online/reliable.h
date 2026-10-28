// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Reliable, ordered, exactly-once datagrams over the relay's unreliable link (datagram magic 'T'; design:
// notes/throwdowns_net_design.md 2.4). Used by throwdowns / co-op challenges only; pose, voice, chat... stay loss-tolerant.
//
// Each peer has its own stream in each direction: u16 sequence numbers, cumulative ack + 32-bit selective-ack bitmap
// piggybacked on every datagram (a bare ack datagram goes out RS_REL_ACK_MS after a receipt if nothing else carried it).
// Resend after 150 ms, x1.5 each time (cap 1 s); the 8th unanswered try declares the peer lost. Delivery is strictly in
// sending order per sender (32-wide window, duplicates dropped). Cross-sender order is not guaranteed.
//
// Wire: u8 'T' | u8 flags (bit0: carries a message) | u16 seq | u16 ack | u32 ack_bits [| u8 kind | body...]
//   ack = next seq the sender of this datagram expects from you; bit i of ack_bits = seq (ack + 1 + i) already buffered.
//   Always unicast (a broadcast is one unicast per present peer, each with its own seq).
//
// Game thread only (reliable_send / reliable_receive / reliable_tick), like online_recv. Never blocks. Not fragmented:
// bodies over RS_REL_MAX_BODY are refused.
//
// Host self-test (loss, reorder, duplicates):
//   gcc -O1 -Wall -Wextra -DRELIABLE_HOST_TEST -I src src/features/online/test/reliable_test.c -o /tmp/reliable_test && /tmp/reliable_test

#include <stddef.h>
#include <stdint.h>

#define RS_REL_MAGIC 'T'
#define RS_REL_MAX_BODY 1400 // + 11 bytes of header stays under the relay's 1492
#define RS_REL_PEERS 32
#define RS_REL_WINDOW 32
#define RS_REL_RTO_MS 150
#define RS_REL_RTO_MAX_MS 1000
#define RS_REL_MAX_TRIES 8
#define RS_REL_ACK_MS 40

// Kind 0 is reserved. The body points into the receive buffer: copy what you keep.
typedef void (*reliable_handler)(int src_slot, const uint8_t *body, size_t len);
typedef void (*reliable_lost_handler)(int slot);

void reliable_set_handler(uint8_t kind, reliable_handler fn);
void reliable_set_lost_handler(reliable_lost_handler fn); // the peer's stream is reset right after the call

// dst_slot: a slot, or ONLINE_BROADCAST (every present peer but us). Returns the number of peers the message was queued
// for (0: refused: not in a session, body too large, kind 0, send window of 32 full for that peer, peer absent).
int reliable_send(int dst_slot, uint8_t kind, const void *body, size_t len);
void reliable_receive(int src_slot, const uint8_t *buf, size_t n); // a datagram whose first byte is RS_REL_MAGIC
void reliable_tick(uint64_t now_ms);                                 // resends, bare acks, peer departure, session change
void reliable_reset(void);                                           // drops every stream (done by the tick when the session changes)
