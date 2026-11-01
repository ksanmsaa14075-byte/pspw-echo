// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Protobuf wire writer and the PS4 shared pointer, as the game's message decoders and shared blocks use them.

#include <stdint.h>
#include <string.h>

typedef struct {
    uint8_t *p;
    size_t len, cap;
    int ok;
} Buf;

static inline void put(Buf *b, const void *d, size_t n) {
    if (!b->ok || b->len + n > b->cap) {
        b->ok = 0;
        return;
    }
    memcpy(b->p + b->len, d, n);
    b->len += n;
}
static inline void varint(Buf *b, uint64_t v) {
    do {
        uint8_t c = (uint8_t)(v & 0x7f) | (v > 0x7f ? 0x80 : 0);
        put(b, &c, 1);
        v >>= 7;
    } while (v);
}
static inline void wire_number(Buf *b, unsigned field, uint64_t v) {
    varint(b, field << 3);
    varint(b, v);
}
static inline void wire_bytes(Buf *b, unsigned field, const void *d, size_t n) {
    varint(b, field << 3 | 2);
    varint(b, n);
    put(b, d, n);
}
static inline void wire_string(Buf *b, unsigned field, const char *s) { wire_bytes(b, field, s, strlen(s)); }

typedef struct {
    uint64_t body, control;
} Shared;

// PS4 shared control blocks: +0x10 destroys the object with the last strong reference, +0x18 frees the block with the
// last weak one.
static inline void release(Shared *s) {
    uint64_t c = s->control;
    s->body = s->control = 0;
    if (!c)
        return;
    const uint64_t *table = *(const uint64_t *const *)c;
    if (__sync_sub_and_fetch((volatile int32_t *)(c + 8), 1) == 0)
        ((void (*)(uint64_t))table[2])(c);
    if (__sync_sub_and_fetch((volatile int32_t *)(c + 12), 1) == 0)
        ((void (*)(uint64_t))table[3])(c);
}
