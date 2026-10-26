// SPDX-License-Identifier: GPL-3.0-or-later

// No core/common.h here: this file has no game address and no plugin helper, so scripts/check_sha256.sh builds it
// unchanged on the host (RS_HOST_TEST swaps the three kernel file calls for the host's).
#include "core/sha256.h"

#include <string.h>

#if defined(RS_HOST_TEST)
#include <fcntl.h>
#include <unistd.h>
#define RS_SHA_OPEN(p) open((p), O_RDONLY)
#define RS_SHA_READ(fd, b, n) read((fd), (b), (n))
#define RS_SHA_CLOSE(fd) close(fd)
#else
#include <orbis/libkernel.h>
#define RS_SHA_OPEN(p) sceKernelOpen((p), 0 /* O_RDONLY */, 0)
#define RS_SHA_READ(fd, b, n) sceKernelRead((fd), (b), (n))
#define RS_SHA_CLOSE(fd) sceKernelClose(fd)
#endif

static const uint32_t K[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u,
};

#define RS_ROR(x, n) (((x) >> (n)) | ((x) << (32 - (n))))

static void sha256_block(RsSha256 *c, const uint8_t *p) {
    uint32_t w[64];
    for (int i = 0; i < 16; i++)
        w[i] = (uint32_t)p[i * 4] << 24 | (uint32_t)p[i * 4 + 1] << 16 | (uint32_t)p[i * 4 + 2] << 8 | (uint32_t)p[i * 4 + 3];
    for (int i = 16; i < 64; i++) {
        const uint32_t s0 = RS_ROR(w[i - 15], 7) ^ RS_ROR(w[i - 15], 18) ^ (w[i - 15] >> 3);
        const uint32_t s1 = RS_ROR(w[i - 2], 17) ^ RS_ROR(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = c->h[0], b = c->h[1], cc = c->h[2], d = c->h[3];
    uint32_t e = c->h[4], f = c->h[5], g = c->h[6], h = c->h[7];
    for (int i = 0; i < 64; i++) {
        const uint32_t t1 = h + (RS_ROR(e, 6) ^ RS_ROR(e, 11) ^ RS_ROR(e, 25)) + ((e & f) ^ (~e & g)) + K[i] + w[i];
        const uint32_t t2 = (RS_ROR(a, 2) ^ RS_ROR(a, 13) ^ RS_ROR(a, 22)) + ((a & b) ^ (a & cc) ^ (b & cc));
        h = g;
        g = f;
        f = e;
        e = d + t1;
        d = cc;
        cc = b;
        b = a;
        a = t1 + t2;
    }
    c->h[0] += a;
    c->h[1] += b;
    c->h[2] += cc;
    c->h[3] += d;
    c->h[4] += e;
    c->h[5] += f;
    c->h[6] += g;
    c->h[7] += h;
}

void rs_sha256_init(RsSha256 *c) {
    static const uint32_t iv[8] = {0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
                                   0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u};
    memcpy(c->h, iv, sizeof(iv));
    c->len = 0;
    c->n = 0;
}

void rs_sha256_update(RsSha256 *c, const void *data, size_t len) {
    const uint8_t *p = data;
    c->len += len;
    if (c->n) {
        const size_t take = 64 - c->n < len ? 64 - c->n : len;
        memcpy(c->buf + c->n, p, take);
        c->n += take;
        p += take;
        len -= take;
        if (c->n < 64)
            return;
        sha256_block(c, c->buf);
        c->n = 0;
    }
    while (len >= 64) {
        sha256_block(c, p);
        p += 64;
        len -= 64;
    }
    if (len) {
        memcpy(c->buf, p, len);
        c->n = len;
    }
}

void rs_sha256_final(RsSha256 *c, uint8_t out[32]) {
    const uint64_t bits = c->len * 8;
    static const uint8_t pad[64] = {0x80};
    const size_t pad_len = c->n < 56 ? 56 - c->n : 120 - c->n;
    rs_sha256_update(c, pad, pad_len); // the padding zeros are already in `pad`
    uint8_t len_be[8];
    for (int i = 0; i < 8; i++)
        len_be[i] = (uint8_t)(bits >> (56 - i * 8));
    rs_sha256_update(c, len_be, sizeof(len_be));
    for (int i = 0; i < 8; i++) {
        out[i * 4] = (uint8_t)(c->h[i] >> 24);
        out[i * 4 + 1] = (uint8_t)(c->h[i] >> 16);
        out[i * 4 + 2] = (uint8_t)(c->h[i] >> 8);
        out[i * 4 + 3] = (uint8_t)c->h[i];
    }
}

void rs_sha256_hex(const uint8_t digest[32], char out[65]) {
    static const char digits[] = "0123456789abcdef";
    for (int i = 0; i < 32; i++) {
        out[i * 2] = digits[digest[i] >> 4];
        out[i * 2 + 1] = digits[digest[i] & 0xf];
    }
    out[64] = 0;
}

int rs_sha256_file(const char *path, char out_hex[65], uint64_t *out_size) {
    const int fd = (int)RS_SHA_OPEN(path);
    if (fd < 0)
        return 0;
    static uint8_t buf[16 * 1024];
    RsSha256 c;
    rs_sha256_init(&c);
    uint64_t total = 0;
    for (;;) {
        const int64_t n = (int64_t)RS_SHA_READ(fd, buf, sizeof(buf));
        if (n < 0) {
            RS_SHA_CLOSE(fd);
            return 0;
        }
        if (n == 0)
            break;
        rs_sha256_update(&c, buf, (size_t)n);
        total += (uint64_t)n;
    }
    RS_SHA_CLOSE(fd);
    uint8_t digest[32];
    rs_sha256_final(&c, digest);
    rs_sha256_hex(digest, out_hex);
    if (out_size)
        *out_size = total;
    return 1;
}
