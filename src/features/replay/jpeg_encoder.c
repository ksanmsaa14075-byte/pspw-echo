// SPDX-License-Identifier: GPL-3.0-or-later
//
// Baseline JPEG encoder for the replay export (MJPEG frames). No allocation, no libc math, no external code:
// transform and entropy coding follow the Go standard library's image/jpeg writer (BSD-3-Clause, see the header),
// which is itself the algorithm of ITU-T T.81 / ISO 10918-1 (Annex K tables). The 8x8 transform is the Loeffler,
// Lightenberg and Moschytz integer FDCT used there.

#include "features/replay/jpeg_encoder.h"

#include <string.h>

#define BLOCK 64

// Quantization tables of Annex K.1 (luminance, chrominance), in zig-zag order.
static const uint8_t k_quant[2][BLOCK] = {
    {16, 11, 12, 14, 12, 10, 16, 14, 13, 14, 18, 17, 16, 19, 24, 40, 26, 24, 22, 22, 24, 49, 35, 37, 29, 40, 58, 51, 61, 60, 57,
     51, 56, 55, 64, 72, 92, 78, 64, 68, 87, 69, 55, 56, 80, 109, 81, 87, 95, 98, 103, 104, 103, 62, 77, 113, 121, 112, 100, 120,
     92, 101, 103, 99},
    {17, 18, 18, 24, 21, 24, 47, 26, 26, 47, 99, 66, 56, 66, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99,
     99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99,
     99, 99},
};

// zig-zag position -> natural (row-major) coefficient index.
static const uint8_t k_unzig[BLOCK] = {0,  1,  8,  16, 9,  2,  3,  10, 17, 24, 32, 25, 18, 11, 4,  5,  12, 19, 26, 33, 40, 48,
                                       41, 34, 27, 20, 13, 6,  7,  14, 21, 28, 35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23,
                                       30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63};

// Annex K.3 Huffman specifications: counts per code length 1..16, then the symbols in code order.
static const uint8_t k_dc_lum_bits[16] = {0, 1, 5, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0};
static const uint8_t k_dc_lum_vals[12] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11};
static const uint8_t k_ac_lum_bits[16] = {0, 2, 1, 3, 3, 2, 4, 3, 5, 5, 4, 4, 0, 0, 1, 125};
static const uint8_t k_ac_lum_vals[162] = {
    0x01, 0x02, 0x03, 0x00, 0x04, 0x11, 0x05, 0x12, 0x21, 0x31, 0x41, 0x06, 0x13, 0x51, 0x61, 0x07, 0x22, 0x71, 0x14, 0x32, 0x81,
    0x91, 0xa1, 0x08, 0x23, 0x42, 0xb1, 0xc1, 0x15, 0x52, 0xd1, 0xf0, 0x24, 0x33, 0x62, 0x72, 0x82, 0x09, 0x0a, 0x16, 0x17, 0x18,
    0x19, 0x1a, 0x25, 0x26, 0x27, 0x28, 0x29, 0x2a, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3a, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48,
    0x49, 0x4a, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5a, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6a, 0x73, 0x74, 0x75,
    0x76, 0x77, 0x78, 0x79, 0x7a, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89, 0x8a, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99,
    0x9a, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7, 0xa8, 0xa9, 0xaa, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xc2, 0xc3,
    0xc4, 0xc5, 0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7, 0xd8, 0xd9, 0xda, 0xe1, 0xe2, 0xe3, 0xe4, 0xe5,
    0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xf1, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8, 0xf9, 0xfa};
static const uint8_t k_dc_chr_bits[16] = {0, 3, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0};
static const uint8_t k_dc_chr_vals[12] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11};
static const uint8_t k_ac_chr_bits[16] = {0, 2, 1, 2, 4, 4, 3, 4, 7, 5, 4, 4, 0, 1, 2, 119};
static const uint8_t k_ac_chr_vals[162] = {
    0x00, 0x01, 0x02, 0x03, 0x11, 0x04, 0x05, 0x21, 0x31, 0x06, 0x12, 0x41, 0x51, 0x07, 0x61, 0x71, 0x13, 0x22, 0x32, 0x81, 0x08,
    0x14, 0x42, 0x91, 0xa1, 0xb1, 0xc1, 0x09, 0x23, 0x33, 0x52, 0xf0, 0x15, 0x62, 0x72, 0xd1, 0x0a, 0x16, 0x24, 0x34, 0xe1, 0x25,
    0xf1, 0x17, 0x18, 0x19, 0x1a, 0x26, 0x27, 0x28, 0x29, 0x2a, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3a, 0x43, 0x44, 0x45, 0x46, 0x47,
    0x48, 0x49, 0x4a, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5a, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6a, 0x73, 0x74,
    0x75, 0x76, 0x77, 0x78, 0x79, 0x7a, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89, 0x8a, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97,
    0x98, 0x99, 0x9a, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7, 0xa8, 0xa9, 0xaa, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba,
    0xc2, 0xc3, 0xc4, 0xc5, 0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7, 0xd8, 0xd9, 0xda, 0xe2, 0xe3, 0xe4,
    0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8, 0xf9, 0xfa};

// Number of bits needed to hold 0..255, filled on the first encode.
static uint8_t g_bit_count[256];

// ---- bit writer: MSB first, 0xff stuffed with 0x00 ----
typedef struct {
    uint8_t *out;
    size_t cap, len;
    uint32_t acc;
    int nbits;
    int err;
} bitw;

static void bw_byte(bitw *w, uint8_t b) {
    if (w->len < w->cap)
        w->out[w->len++] = b;
    else
        w->err = 1;
}

static void bw_bits(bitw *w, uint32_t bits, int n) {
    if (w->err || n <= 0)
        return;
    w->acc = (w->acc << n) | (bits & ((1u << n) - 1));
    w->nbits += n;
    while (w->nbits >= 8) {
        uint8_t b;
        w->nbits -= 8;
        b = (uint8_t)(w->acc >> w->nbits);
        bw_byte(w, b);
        if (b == 0xff)
            bw_byte(w, 0x00);
    }
    w->acc &= (1u << w->nbits) - 1;
}

// Huffman code tables compiled from a specification: (length in bits << 24) | code.
static void huff_build(uint32_t *lut, const uint8_t *bits, const uint8_t *vals, int nvals) {
    uint32_t code = 0;
    int k = 0;
    memset(lut, 0, 256 * sizeof(*lut));
    for (int i = 0; i < 16; i++) {
        for (int j = 0; j < bits[i] && k < nvals; j++, k++) {
            lut[vals[k]] = ((uint32_t)(i + 1) << 24) | code;
            code++;
        }
        code <<= 1;
    }
}

static void bw_huff(bitw *w, const uint32_t *lut, int value) {
    uint32_t x = lut[value & 0xff];
    bw_bits(w, x & 0xffffffu, (int)(x >> 24));
}

// A DC difference or an AC coefficient: category + the value's low bits (negative values are offset by one).
static void bw_value(bitw *w, const uint32_t *lut, int run, int32_t value) {
    int32_t a = value < 0 ? -value : value;
    int32_t b = value < 0 ? value - 1 : value;
    int n = a < 256 ? g_bit_count[a] : 8 + g_bit_count[a >> 8];
    bw_huff(w, lut, (run << 4) | n);
    if (n > 0)
        bw_bits(w, (uint32_t)b, n);
}

// ---- forward DCT (Loeffler/Ligtenberg/Moschytz, as in the Go encoder) ----
// Constants rounded to 18, 14, 12 and 8 fractional bits from the 60-bit values of dct.go.
static const int32_t K_COS1_18 = 257107, K_SIN1_18 = 51142, K_COS3_18 = 217965, K_SIN3_18 = 145639;
static const int32_t K_SQ2COS6_18 = 141871, K_SQ2SIN6_18 = 342508, K_SQ2_12 = 5793;
static const int32_t K_COS1_14 = 16069, K_SIN1_14 = 3196, K_COS3_14 = 13623, K_SIN3_14 = 9102;
static const int32_t K_SQ2COS6_14 = 8867, K_SQ2SIN6_14 = 21407, K_SQ2_14 = 23170;

// 3-multiply rotation+scaling: (x0, x1) turned by the angle whose scaled cos/sin are given.
static inline void dct_box(int32_t x0, int32_t x1, int32_t kcos, int32_t ksin, int32_t *y0, int32_t *y1) {
    int32_t ksum = kcos * (x0 + x1);
    *y0 = ksum + (ksin - kcos) * x1;
    *y1 = ksum - (kcos + ksin) * x0;
}

static inline void butterfly(int32_t a, int32_t b, int32_t *sum, int32_t *diff) {
    *sum = a + b;
    *diff = a - b;
}

// Columns first (inputs UQ8.0, outputs Q10.18), then rows (outputs Q13.0).
static void fdct(int32_t *b) {
    for (int i = 0; i < 8; i++) {
        int32_t x0, x1, x2, x3, x4, x5, x6, x7, t0, t1;
        butterfly(b[0 * 8 + i], b[7 * 8 + i], &x0, &x7);
        butterfly(b[1 * 8 + i], b[6 * 8 + i], &x1, &x6);
        butterfly(b[2 * 8 + i], b[5 * 8 + i], &x2, &x5);
        butterfly(b[3 * 8 + i], b[4 * 8 + i], &x3, &x4);
        dct_box(x4, x7, K_COS3_18, K_SIN3_18, &t0, &t1), x4 = t0, x7 = t1;
        dct_box(x5, x6, K_COS1_18, K_SIN1_18, &t0, &t1), x5 = t0, x6 = t1;
        butterfly(x0, x3, &t0, &t1), x0 = t0, x3 = t1;
        butterfly(x1, x2, &t0, &t1), x1 = t0, x2 = t1;
        dct_box(x2, x3, K_SQ2COS6_18, K_SQ2SIN6_18, &t0, &t1), x2 = t0, x3 = t1;
        butterfly(x0, x1, &t0, &t1), x0 = t0, x1 = t1;
        b[0 * 8 + i] = (x0 - 128 * 8) << 18;
        b[4 * 8 + i] = x1 << 18;
        b[2 * 8 + i] = x2;
        b[6 * 8 + i] = x3;
        butterfly(x4, x6, &t0, &t1), x4 = t0, x6 = t1;
        butterfly(x7, x5, &t0, &t1), x7 = t0, x5 = t1;
        x5 = (x5 >> 12) * K_SQ2_12;
        x6 = (x6 >> 12) * K_SQ2_12;
        butterfly(x7, x4, &t0, &t1), x7 = t0, x4 = t1;
        b[1 * 8 + i] = x7;
        b[3 * 8 + i] = x5;
        b[5 * 8 + i] = x6;
        b[7 * 8 + i] = x4;
    }
    for (int i = 0; i < 8; i++) {
        int32_t *x = b + 8 * i;
        int32_t x0, x1, x2, x3, x4, x5, x6, x7, t0, t1;
        butterfly(x[0], x[7], &x0, &x7);
        butterfly(x[1], x[6], &x1, &x6);
        butterfly(x[2], x[5], &x2, &x5);
        butterfly(x[3], x[4], &x3, &x4);
        dct_box(x4 >> 14, x7 >> 14, K_COS3_14, K_SIN3_14, &t0, &t1), x4 = t0, x7 = t1;
        dct_box(x5 >> 14, x6 >> 14, K_COS1_14, K_SIN1_14, &t0, &t1), x5 = t0, x6 = t1;
        butterfly(x0, x3, &t0, &t1), x0 = t0, x3 = t1;
        butterfly(x1, x2, &t0, &t1), x1 = t0, x2 = t1;
        dct_box(x2 >> 14, x3 >> 14, K_SQ2COS6_14, K_SQ2SIN6_14, &t0, &t1), x2 = t0, x3 = t1;
        butterfly(x0, x1, &t0, &t1), x0 = t0, x1 = t1;
        butterfly(x4, x6, &t0, &t1), x4 = t0, x6 = t1;
        butterfly(x7, x5, &t0, &t1), x7 = t0, x5 = t1;
        x5 = (x5 >> 14) * K_SQ2_14;
        x6 = (x6 >> 14) * K_SQ2_14;
        butterfly(x7, x4, &t0, &t1), x7 = t0, x4 = t1;
        x[0] = (x0 + (1 << 17)) >> 18;
        x[1] = (x7 + (1 << 17)) >> 18;
        x[2] = (x2 + (1 << 17)) >> 18;
        x[3] = (x5 + (1 << 17)) >> 18;
        x[4] = (x1 + (1 << 17)) >> 18;
        x[5] = (x6 + (1 << 17)) >> 18;
        x[6] = (x3 + (1 << 17)) >> 18;
        x[7] = (x4 + (1 << 17)) >> 18;
    }
}

// Quantize and entropy-code one block (natural order in, DC value out for the delta of the next block).
// Divide by the quantizer, rounded to the nearest integer like libjpeg's DIV, not truncated: a small negative coefficient
// must quantize to 0, otherwise every block picks up a grid of -1 coefficients (audible as noise, and far more bits).
static inline int32_t quantize(int32_t b, int32_t recip) { return (b * recip + 32768) >> 16; }

static int32_t write_block(bitw *w, int32_t *b, const int32_t *recip, const uint32_t *dc_lut, const uint32_t *ac_lut,
                           int32_t prev_dc) {
    int32_t dc, run = 0;
    fdct(b);
    dc = quantize(b[0], recip[0]);
    bw_value(w, dc_lut, 0, dc - prev_dc);
    for (int zig = 1; zig < BLOCK; zig++) {
        int32_t ac = quantize(b[k_unzig[zig]], recip[zig]);
        if (ac == 0) {
            run++;
            continue;
        }
        while (run > 15) {
            bw_huff(w, ac_lut, 0xf0); // ZRL: 16 zeros
            run -= 16;
        }
        bw_value(w, ac_lut, (int)run, ac);
        run = 0;
    }
    if (run > 0)
        bw_huff(w, ac_lut, 0x00); // EOB
    return dc;
}

static void put_u8(bitw *w, uint32_t v) { bw_byte(w, (uint8_t)v); }
static void put_u16(bitw *w, uint32_t v) {
    put_u8(w, v >> 8);
    put_u8(w, v & 0xff);
}

static void put_marker(bitw *w, uint8_t marker, int len) {
    put_u8(w, 0xff);
    put_u8(w, marker);
    put_u16(w, (uint32_t)len);
}

// ---- colour ----
static inline int clamp8(int v) { return v < 0 ? 0 : v > 255 ? 255 : v; }

// One 8x8 luma block at (bx, by), edges clamped.
static void luma_block(const uint8_t *img, int stride, int width, int height, int bx, int by, int32_t *out) {
    for (int j = 0; j < 8; j++) {
        int y = by + j;
        const uint8_t *row;
        if (y >= height)
            y = height - 1;
        row = img + (size_t)y * stride;
        for (int i = 0; i < 8; i++) {
            int x = bx + i;
            const uint8_t *p;
            if (x >= width)
                x = width - 1;
            p = row + (size_t)x * 4;
            out[j * 8 + i] = (19595 * p[2] + 38470 * p[1] + 7471 * p[0] + 32768) >> 16;
        }
    }
}

// One 8x8 chroma block: the mean of each 2x2 group of pixels (4:2:0), edges clamped.
static void chroma_block(const uint8_t *img, int stride, int width, int height, int bx, int by, int chroma, int32_t *out) {
    for (int j = 0; j < 8; j++) {
        int y0 = by + 2 * j, y1 = y0 + 1;
        const uint8_t *row0, *row1;
        if (y1 >= height)
            y1 = height - 1;
        if (y0 >= height)
            y0 = height - 1;
        row0 = img + (size_t)y0 * stride;
        row1 = img + (size_t)y1 * stride;
        for (int i = 0; i < 8; i++) {
            int x0 = bx + 2 * i, x1 = x0 + 1;
            const uint8_t *p00, *p01, *p10, *p11;
            int r, g, b;
            if (x1 >= width)
                x1 = width - 1;
            if (x0 >= width)
                x0 = width - 1;
            p00 = row0 + (size_t)x0 * 4, p01 = row0 + (size_t)x1 * 4;
            p10 = row1 + (size_t)x0 * 4, p11 = row1 + (size_t)x1 * 4;
            b = p00[0] + p01[0] + p10[0] + p11[0];
            g = p00[1] + p01[1] + p10[1] + p11[1];
            r = p00[2] + p01[2] + p10[2] + p11[2];
            if (chroma == 0) // Cb
                out[j * 8 + i] = clamp8((-11059 * r - 21709 * g + 32768 * b) / (4 * 65536) + 128);
            else // Cr
                out[j * 8 + i] = clamp8((32768 * r - 27439 * g - 5329 * b) / (4 * 65536) + 128);
        }
    }
}

size_t jpeg_encode_bgra(uint8_t *out, size_t cap, const uint8_t *bgra, int width, int height, int stride, int quality) {
    uint32_t dc_lum[256], ac_lum[256], dc_chr[256], ac_chr[256];
    int32_t recip[2][BLOCK];
    int32_t block[BLOCK];
    int32_t prev_y = 0, prev_cb = 0, prev_cr = 0;
    bitw w;
    int scale, mcux, mcuy;

    if (!out || !bgra || width < 1 || height < 1 || stride < width * 4 || width >= (1 << 16) || height >= (1 << 16))
        return 0;
    if (quality < 1)
        quality = 1;
    if (quality > 100)
        quality = 100;
    memset(&w, 0, sizeof(w));
    w.out = out, w.cap = cap;

    if (!g_bit_count[1]) // first call: 1..255 -> number of significant bits
        for (int i = 1; i < 256; i++)
            g_bit_count[i] = (uint8_t)(32 - __builtin_clz((unsigned)i));

    huff_build(dc_lum, k_dc_lum_bits, k_dc_lum_vals, 12);
    huff_build(ac_lum, k_ac_lum_bits, k_ac_lum_vals, 162);
    huff_build(dc_chr, k_dc_chr_bits, k_dc_chr_vals, 12);
    huff_build(ac_chr, k_ac_chr_bits, k_ac_chr_vals, 162);

    // Quality -> quantizer scale (T.81 Annex K, as libjpeg and Go do it), then the 16.16 reciprocal of 8 * quantizer.
    scale = quality < 50 ? 5000 / quality : 200 - quality * 2;
    for (int t = 0; t < 2; t++) {
        for (int i = 0; i < BLOCK; i++) {
            int q = ((int)k_quant[t][i] * scale + 50) / 100;
            if (q < 1)
                q = 1;
            else if (q > 255)
                q = 255;
            recip[t][i] = 65536 / (8 * q);
        }
    }

    // SOI, APP0 JFIF, DQT, SOF0, DHT, SOS.
    put_u8(&w, 0xff), put_u8(&w, 0xd8);
    put_marker(&w, 0xe0, 16);
    put_u8(&w, 'J'), put_u8(&w, 'F'), put_u8(&w, 'I'), put_u8(&w, 'F'), put_u8(&w, 0);
    put_u8(&w, 1), put_u8(&w, 1), put_u8(&w, 0); // version 1.1, no density unit
    put_u16(&w, 1), put_u16(&w, 1), put_u8(&w, 0), put_u8(&w, 0); // 1x1 density, no thumbnail
    put_marker(&w, 0xdb, 2 + 2 * (1 + BLOCK));
    for (int t = 0; t < 2; t++) {
        put_u8(&w, (uint32_t)t);
        for (int i = 0; i < BLOCK; i++) {
            int q = ((int)k_quant[t][i] * scale + 50) / 100;
            if (q < 1)
                q = 1;
            else if (q > 255)
                q = 255;
            put_u8(&w, (uint32_t)q);
        }
    }
    put_marker(&w, 0xc0, 8 + 3 * 3);
    put_u8(&w, 8);
    put_u16(&w, (uint32_t)height);
    put_u16(&w, (uint32_t)width);
    put_u8(&w, 3);
    for (int c = 0; c < 3; c++) {
        put_u8(&w, (uint32_t)(c + 1));
        put_u8(&w, c == 0 ? 0x22 : 0x11); // Y 2x2, chroma 1x1 (4:2:0)
        put_u8(&w, c == 0 ? 0x00 : 0x01);
    }
    put_marker(&w, 0xc4, 2 + 2 * (1 + 16 + 12) + 2 * (1 + 16 + 162));
    {
        // Table id byte: class in the high nibble (0 = DC, 1 = AC), table id in the low nibble.
        static const struct {
            uint8_t id, n;
            const uint8_t *bits, *vals;
        } k_tables[4] = {
            {0x00, 12, k_dc_lum_bits, k_dc_lum_vals},
            {0x10, 162, k_ac_lum_bits, k_ac_lum_vals},
            {0x01, 12, k_dc_chr_bits, k_dc_chr_vals},
            {0x11, 162, k_ac_chr_bits, k_ac_chr_vals},
        };
        for (int t = 0; t < 4; t++) {
            put_u8(&w, k_tables[t].id);
            for (int i = 0; i < 16; i++)
                put_u8(&w, k_tables[t].bits[i]);
            for (int i = 0; i < k_tables[t].n; i++)
                put_u8(&w, k_tables[t].vals[i]);
        }
    }
    put_marker(&w, 0xda, 6 + 2 * 3);
    put_u8(&w, 3);
    put_u8(&w, 1), put_u8(&w, 0x00);
    put_u8(&w, 2), put_u8(&w, 0x11);
    put_u8(&w, 3), put_u8(&w, 0x11);
    put_u8(&w, 0), put_u8(&w, 0x3f), put_u8(&w, 0);

    mcux = (width + 15) / 16, mcuy = (height + 15) / 16;
    for (int my = 0; my < mcuy; my++) {
        for (int mx = 0; mx < mcux; mx++) {
            for (int by = 0; by < 2; by++)
                for (int bx = 0; bx < 2; bx++) {
                    luma_block(bgra, stride, width, height, mx * 16 + bx * 8, my * 16 + by * 8, block);
                    prev_y = write_block(&w, block, recip[0], dc_lum, ac_lum, prev_y);
                }
            chroma_block(bgra, stride, width, height, mx * 16, my * 16, 0, block);
            prev_cb = write_block(&w, block, recip[1], dc_chr, ac_chr, prev_cb);
            chroma_block(bgra, stride, width, height, mx * 16, my * 16, 1, block);
            prev_cr = write_block(&w, block, recip[1], dc_chr, ac_chr, prev_cr);
        }
    }
    bw_bits(&w, 0x7f, 7); // pad the last byte with ones
    put_u8(&w, 0xff), put_u8(&w, 0xd9);
    if (w.err)
        return 0;
    return w.len;
}
