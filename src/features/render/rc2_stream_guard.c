// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"
#include "features/render/rc2_stream_guard.h"

// rc2_stream_guard: RenderCore2 replay op 30 (rs_rc2_cmd_set_vertex_streams, IDA 0xa43b490) builds one V# per element of
// the bound program. It reads the packet entry at the element's stream index, and the packet only holds the streams the
// mesh recorded (Mirage custom map: the program asks for stream 6 of fewer, the handler reads past the packet and faults
// on [buf+0x158] at e+0xa03b5f2). When the program's highest stream index is not in the packet, the hook replays a copy
// padded with empty streams {buf 0, off 0, size 0, stride 4}: num_records 0, so the shader's loads of them return 0.
// The game's packet is never written. notes/re/render_rc2_vertex_streams.md
// ponytail: hides the mismatch, it does not fix the merge that pairs the mesh with that program; the log names the program.

#if defined(ADDR_RC2_OP_RETURN)

typedef struct {
    uint64_t buf; // resource; the handler adds its [+0x158] base when non-NULL
    uint64_t off;
    uint32_t size;
    uint32_t stride; // non-zero: a zero stride takes num_records from the format's element size instead
} Rc2Stream;

typedef struct {
    uint16_t op, size; // size = whole packet; the next packet follows
    uint32_t count;
    Rc2Stream s[];
} Rc2StreamPacket;

typedef struct {
    const uint8_t *elements; // 20-byte elements: stream index u32 at +4, format byte at +17
    uint32_t count;
} Rc2ProgramElements;

typedef void *(*program_elements_fn)(void *program);
typedef void (*handler_fn)(void *ctx, const void *packet);

enum { kMaxStreams = 64 };

static Detour g_detour;
static volatile int g_installed;
static volatile uint32_t g_hits, g_too_many;

static void set_vertex_streams_hook(uint8_t *ctx, const Rc2StreamPacket *pkt) {
    handler_fn orig = (handler_fn)g_detour.StubPtr;
    // Same reads as the handler: program at ctx+0xae0, its vfunc +0x30 gives {elements, count}; byte +0xd8 == 0xff skips
    // the element loop.
    void *program = *(void **)(ctx + 0xae0);
    if (!program || ((const uint8_t *)program)[0xd8] == 0xff)
        { orig(ctx, pkt); return; }
    const Rc2ProgramElements *el =
        ((program_elements_fn)(*(void ***)program)[0x30 / 8])(program);
    uint32_t max_idx = 0;
    for (uint32_t i = 0; i < el->count; i++) {
        uint32_t idx = *(const uint32_t *)(el->elements + 20 * i + 4);
        if (idx > max_idx)
            max_idx = idx;
    }
    if (!el->count || max_idx < pkt->count)
        { orig(ctx, pkt); return; }

    uint32_t k = __atomic_fetch_add(&g_hits, 1, __ATOMIC_RELAXED);
    if (k < 16 || (k & 0x3ff) == 0)
        rs_log("OrbiSkate: rc2_stream_guard: #%u: program %p (vtable e+0x%lx, %u elements) reads stream %u, packet has %u",
               k + 1, program, (unsigned long)((uintptr_t)*(void **)program - g_base), el->count, max_idx, pkt->count);
    // Root cause (notes/re/render_rc2_vertex_streams.md, Open): once, dump the program's element layout and the packet's
    // streams, to tell a real required input the mesh lost at merge from a corrupt stream index. 20-byte element: u32 @0
    // (usage), idx @4, u32 @8, u32 @12, byte @16, format @17 (crc32 fields in the ctor at IDA 0x468A50). Reads only.
    static volatile int dumped;
    if (!__atomic_fetch_or(&dumped, 1, __ATOMIC_RELAXED)) {
        for (uint32_t i = 0; i < el->count; i++) {
            const uint8_t *e = el->elements + 20 * i;
            rs_log("OrbiSkate: rc2_stream_guard: element %u/%u: usage 0x%08x stream %u off 0x%x kind 0x%x fmt 0x%02x",
                   i, el->count, *(const uint32_t *)e, *(const uint32_t *)(e + 4), *(const uint32_t *)(e + 8),
                   *(const uint32_t *)(e + 12), e[17]);
        }
        for (uint32_t i = 0; i < pkt->count; i++)
            rs_log("OrbiSkate: rc2_stream_guard: packet stream %u/%u: buf 0x%lx off 0x%lx size 0x%x stride %u",
                   i, pkt->count, (unsigned long)pkt->s[i].buf, (unsigned long)pkt->s[i].off, pkt->s[i].size,
                   pkt->s[i].stride);
    }
    if (max_idx >= kMaxStreams) {
        if (__atomic_fetch_add(&g_too_many, 1, __ATOMIC_RELAXED) < 4)
            rs_log("OrbiSkate: rc2_stream_guard: stream %u beyond the %u-stream copy, left to the game", max_idx, kMaxStreams);
        { orig(ctx, pkt); return; }
    }

    // Copy + padding, then an op-57 packet: the handler tail-jumps to it, it sets ctx+8 past itself and returns here.
    _Alignas(8) uint8_t buf[sizeof(Rc2StreamPacket) + kMaxStreams * sizeof(Rc2Stream) + 8];
    Rc2StreamPacket *copy = (Rc2StreamPacket *)buf;
    uint32_t n = max_idx + 1;
    memcpy(copy, pkt, sizeof(*pkt) + pkt->count * sizeof(Rc2Stream));
    for (uint32_t i = pkt->count; i < n; i++)
        copy->s[i] = (Rc2Stream){0, 0, 0, 4};
    // A referenced slot beyond the packet is the mesh's data under the PC layout's slot number, not a missing input
    // (Mirage: element usage 5 on slot 6; the mesh writes that attribute as its appended stream at slot 4). Point such a
    // slot at the packet's last real stream so the attribute resolves instead of reading empty; unreferenced pad slots
    // stay empty. Safe: an in-range packet stream with a matching stride. notes/re/render_rc2_vertex_streams.md
    if (pkt->count)
        for (uint32_t i = 0; i < el->count; i++) {
            uint32_t idx = *(const uint32_t *)(el->elements + 20 * i + 4);
            if (idx >= pkt->count && idx < n)
                copy->s[idx] = pkt->s[pkt->count - 1];
        }
    copy->size = (uint16_t)(sizeof(*copy) + n * sizeof(Rc2Stream));
    copy->count = n;
    uint16_t *ret = (uint16_t *)(buf + copy->size);
    ret[0] = ADDR_RC2_OP_RETURN;
    ret[1] = 8;
    *(uint32_t *)(ret + 2) = 0;
    orig(ctx, copy);
    // Resume the replay at the game's next packet, as the handler would have.
    *(const uint8_t **)(ctx + 8) = (const uint8_t *)pkt + pkt->size;
}

void hook_rc2_stream_guard(void) {
    // push rbp; mov rbp,rsp; push r15..r12; push rbx; sub rsp,0x38  (17 bytes, no RIP use)
    static const uint8_t displaced[17] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41,
                                          0x55, 0x41, 0x54, 0x53, 0x48, 0x83, 0xec, 0x38};
    install_logging_hook("rc2_stream_guard", "rc2_set_vertex_streams", &g_detour, (void *)set_vertex_streams_hook, displaced,
                         sizeof(displaced), &g_installed);
}

#else
void hook_rc2_stream_guard(void) { rs_log("OrbiSkate: rc2_stream_guard: no address for this game version"); }
#endif
