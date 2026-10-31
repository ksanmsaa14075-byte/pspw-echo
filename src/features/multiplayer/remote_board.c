// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"
#include "features/multiplayer/remote_board.h"
#include "features/multiplayer/remote_collision.h"

#if defined(ADDR_MP_BOARD_ENTITY_VTABLE) && defined(ADDR_MP_ENTITY_INIT_DATA_VTABLE)

// Board wire format: u8 'B', u8 flags (1 = a board matrix follows, 2 = the board's bones follow, 4 = the sender has the game's party
// collision on), u16 pose seq (the 'P' datagrams' one), [64 B board world matrix], [RS_BOARD_BONES bones of 48 B as the game's buffer holds them: scale, rotation xyzw, position].
// Sent with every pose. Peers without this file count it as "not ours" and drop it. The bones are written into the remote board's
// buffer each time the game publishes it to the renderer (board_render_pose hook, ReSkate apply_render_pose).
#define RS_BOARD_PEERS 8
#define RS_BOARD_MAX_CREATED 256
#define RS_BOARD_BONES 16 // ReSkate's board rig (Extension/Skater/skater_animation.cpp board_bones); any other count is not sent
#define RS_BOARD_BONE_BYTES 0x30

static uint64_t rd64(uint64_t a) {
    uint64_t v = 0;
    if (readable(a, 8, NULL, NULL))
        v = *(const volatile uint64_t *)a;
    return v;
}
static uint32_t rd32(uint64_t a) {
    uint32_t v = 0;
    if (readable(a, 4, NULL, NULL))
        v = *(const volatile uint32_t *)a;
    return v;
}
static uint8_t rd8(uint64_t a) {
    uint8_t v = 0;
    if (readable(a, 1, NULL, NULL))
        v = *(const volatile uint8_t *)a;
    return v;
}
static int code(uint64_t p) { return p >= g_base && p < g_seg_end; }
static int board_on(void) {
    static int on = -1;
    if (on < 0)
        on = cfg_enabled("mp_remote") && cfg_enabled("mp_sync");
    return on;
}

static int is_board(uint64_t e, uint64_t ctx) { return e && rd64(e) == g_base + ADDR_MP_BOARD_ENTITY_VTABLE && rd64(e + 0x20) == ctx; }

// Skater component -> its board entity, the way rs_board_from_skater_entity walks it: [comp+0x68] board component, [[bc+0x18]] entity.
static uint64_t board_of(uint64_t skater_comp, uint64_t ctx) {
    uint64_t bc = rd64(skater_comp + ADDR_MP_SKATER_COMP_BOARD);
    if (!bc || rd64(bc) != g_base + ADDR_MP_BOARD_COMPONENT_VTABLE)
        return 0;
    uint64_t e = rd64(rd64(bc + 0x18));
    return is_board(e, ctx) ? e : 0;
}

// World matrix of an entity (the root of pose_sync.c): collection [E+0x70] + 0x10 + (first + 2*extra) * 0x20.
static int world_of(uint64_t e, float m[16]) {
    uint64_t coll = rd64(e + 0x70);
    if (!coll || rd64(coll) != e)
        return 0;
    uint64_t at = coll + 0x10 + (uint64_t)(rd8(coll + 9) + 2u * rd8(coll + 0xa)) * 0x20;
    if (!readable(at, 64, NULL, NULL))
        return 0;
    memcpy(m, (const void *)at, 64);
    return 1;
}

// ---- local board creations (entity_create_core probe hook): the blueprint the game used ----
typedef struct {
    uint64_t entity, blueprint;
} creation;
static creation g_made[4];
static volatile unsigned g_made_n;
static volatile int g_spawning;

void remote_board_note_creation(uint64_t entity, uint64_t desc, const uint64_t *params) {
    if (g_spawning || rd64(entity) != g_base + ADDR_MP_BOARD_ENTITY_VTABLE)
        return;
    uint64_t lb = remote_board_local(); // the local board's creation is never evicted (the game makes puppet boards too)
    unsigned n = __sync_fetch_and_add(&g_made_n, 1);
    for (int i = 0; i < 4 && lb && g_made[n & 3].entity == lb; i++)
        n = __sync_fetch_and_add(&g_made_n, 1);
    creation *c = &g_made[n & 3];
    c->entity = 0;
    c->blueprint = rd64((uint64_t)params);
    c->entity = entity;
    if (n < 4)
        rs_log("OrbiSkate: [+%lu ms] remote board: the game created a skateboard %p, blueprint %p, parent %p, creation list %p", elapsed_ms(),
               (void *)entity, (void *)c->blueprint, (void *)rd64(desc + 0x10), (void *)rd64(desc + 0x158));
}

// ---- local board root and bones, sent with each pose ----
// The local board's skeleton definition and its bone count (definition vtable +0x90, as the skater's bone_count in pose_sync.c):
// a remote board's bones are written only when its definition is this one.
static volatile uint64_t g_local_def;
static volatile unsigned g_local_count;

static int holder_of(uint64_t e, uint64_t *holder) {
    uint64_t h = rd64(e + ADDR_MP_BOARD_HOLDER);
    *holder = h && rd64(h) == g_base + ADDR_MP_BOARD_HOLDER_VTABLE && rd64(h + 0x20) == rd64(e + 0x20) ? h : 0;
    return *holder != 0;
}

static unsigned local_bones(uint64_t holder) {
    uint64_t def = rd64(rd64(holder + 0x78) + 0x18), fn = def ? rd64(rd64(def) + 0x90) : 0;
    if (!def)
        return 0;
    if (def != g_local_def && code(fn)) {
        unsigned n = (unsigned)((uint64_t (*)(uint64_t))fn)(def);
        g_local_count = n, g_local_def = def;
        rs_log("OrbiSkate: [+%lu ms] remote board: local skateboard skeleton %p, %u bones%s", elapsed_ms(), (void *)def, n,
               n == RS_BOARD_BONES ? "" : " (not sent)");
    }
    return def == g_local_def ? g_local_count : 0;
}

void remote_board_send(uint64_t comp, unsigned seq) {
    if (!board_on())
        return;
    uint64_t le = rd64(rd64(comp + 0x18)), be = board_of(comp, rd64(le + 0x20)), holder, buf;
    uint8_t d[4 + 64 + RS_BOARD_BONES * RS_BOARD_BONE_BYTES];
    size_t n = 4 + 64;
    if (!be || !world_of(be, (float *)(void *)(d + 4)))
        return;
    d[0] = RS_BOARD_MAGIC, d[1] = 1 | (remote_collision_local_on() ? 4 : 0), d[2] = (uint8_t)seq, d[3] = (uint8_t)(seq >> 8);
    if (holder_of(be, &holder) && local_bones(holder) == RS_BOARD_BONES &&
        (buf = pose_sync_holder_buffer(holder, RS_BOARD_BONES)) != 0) {
        memcpy(d + n, (const void *)buf, RS_BOARD_BONES * RS_BOARD_BONE_BYTES);
        n += RS_BOARD_BONES * RS_BOARD_BONE_BYTES, d[1] |= 2;
    }
    online_send(ONLINE_BROADCAST, d, n);
}

// ---- remote boards ----
typedef void (*place_fn)(uint64_t, const float *);
typedef struct {
    volatile uint64_t entity; // read by the animation hook
    uint64_t context, skater, local;
    float root[16];
    volatile int has_root, collision;
    int failed;
    uint32_t placed;
    // bones: two copies, the receive writes the one the render hook is not reading; bones_at = the copy to read + 1, 0 none
    float bones[2][RS_BOARD_BONES * RS_BOARD_BONE_BYTES / 4];
    volatile int bones_at;
    volatile uint64_t holder; // the remote board's holder, compared by the render hook (any thread)
    volatile uint32_t posed;
    const char *pose_why;
} board;
static board g_board[RS_BOARD_PEERS];
static place_fn g_set_transform;                    // rs_blueprint_set_transform(transform, matrix)
static void (*g_rig_set)(uint64_t, const float *, int); // rs_rig_set_world_transform(rig, matrix, 0)

void remote_board_receive(int slot, const uint8_t *d, size_t len) {
    if (slot < 0 || slot >= RS_BOARD_PEERS || len < 4 + 64 || !(d[1] & 1))
        return;
    board *b = &g_board[slot];
    memcpy(b->root, d + 4, 64); // ponytail: no interpolation, the board moves at the 20 Hz of the poses (as the skater)
    b->has_root = 1, b->collision = (d[1] & 4) != 0;
    if ((d[1] & 2) && len >= 4 + 64 + RS_BOARD_BONES * RS_BOARD_BONE_BYTES) {
        int w = __atomic_load_n(&b->bones_at, __ATOMIC_ACQUIRE) == 1; // ponytail: a render hook slower than two poses may read a torn copy
        memcpy(b->bones[w], d + 4 + 64, RS_BOARD_BONES * RS_BOARD_BONE_BYTES);
        __atomic_store_n(&b->bones_at, w + 1, __ATOMIC_RELEASE);
    }
}

// rs_board_entity_event's placement (ReSkate place_board): the blueprint transform of its bus first, then the entity (vtable +0x170,
// which ends in +0x178 and the placement callback), then the rig input [[[E+0xe8]+0xb8]+0xe8].
static void place(uint64_t e, const float *m) {
    uint64_t tr = rd64(rd64(e + 0x40) + 0x18), fn = rd64(rd64(e) + 0x170);
    if (tr && g_set_transform)
        g_set_transform(tr, m);
    if (code(fn))
        ((place_fn)fn)(e, m);
    uint64_t holder = rd64(e + ADDR_MP_BOARD_HOLDER), ctl = holder ? rd64(holder + 0xb8) : 0, rig = ctl ? rd64(ctl + 0xe8) : 0;
    if (rig && g_rig_set)
        g_rig_set(rig, m, 0);
}

typedef void *(*desc_init_fn)(uint64_t, void *, uint64_t, uint64_t);
typedef uint64_t *(*create_fn)(uint64_t *, void *, const uint64_t *);
typedef void (*ptr_fn)(uint64_t);
typedef void (*place_notify_fn)(uint64_t, const float *, uint64_t, int);
typedef void (*init_fn)(uint64_t, void *);

// The game's init pair (rs_skateboard_source_event, rs_skater_source_spawn): EntityInitData {vtable, 0..., +0x28 dword, +0x2c word}.
static int init_entity(uint64_t ent, uint32_t dword, uint16_t word) {
    uint64_t flags = rd64(ent + 0x28), vt = rd64(ent);
    if (flags & 8)
        return 1;
    uint8_t id[0x40] __attribute__((aligned(16))) = {0};
    *(uint64_t *)id = g_base + ADDR_MP_ENTITY_INIT_DATA_VTABLE;
    *(uint32_t *)(id + 0x28) = dword;
    *(uint16_t *)(id + 0x2c) = word;
    uint64_t a = rd64(vt + 0x90), b = rd64(vt + 0xd0), c = rd64(vt + 0xa8);
    if (!(flags & 0x40) ? !code(a) || !code(b) : !code(c))
        return 0;
    if (!(flags & 0x40))
        ((init_fn)a)(ent, id), ((init_fn)b)(ent, id);
    else
        ((init_fn)c)(ent, id);
    return 1;
}

// rs_skateboard_source_event (the game's ClientSkateboardSource spawn, IDA 0x1f28ab0) and ReSkate show_board, step by step.
// Returns NULL once shown, else why not (an entity made but refused is left to the level, as for the skater).
static const char *spawn(board *b, uint64_t re, uint64_t le) {
    uint64_t ctx = rd64(le + 0x20), lb = board_of(rd64(le + ADDR_MP_SKATER_ENTITY_COMPONENT), ctx), blueprint = 0;
    if (!lb)
        return "no local skateboard";
    for (int i = 0; i < 4; i++)
        if (g_made[i].entity == lb)
            blueprint = g_made[i].blueprint;
    if (!blueprint || !rd64(blueprint + 8))
        return "the local skateboard's creation was not seen (mp_probe_create)";
    uint64_t parent = rd64(re + 0x40); // the remote skater's own bus: the board's bus is made under it (ReSkate r.parent)
    if (!parent || !rd64(parent + 8) || rd64(re + 0x20) != ctx)
        return "the remote skater has no bus";
    desc_init_fn desc_init = (desc_init_fn)checked_function("entity_descriptor_init");
    create_fn create = (create_fn)checked_function("entity_create");
    ptr_fn release = (ptr_fn)checked_function("bus_release"), desc_destroy = (ptr_fn)checked_function("entity_descriptor_base_destroy");
    place_notify_fn place_notify = (place_notify_fn)checked_function("entity_place_notify");
    g_set_transform = (place_fn)checked_function("blueprint_set_transform");
    g_rig_set = (void (*)(uint64_t, const float *, int))checked_function("rig_set_world_transform");
    if (!desc_init || !create || !release || !desc_destroy || !place_notify || !g_set_transform || !g_rig_set)
        return "a function's bytes differ (see the MISMATCH line)";

    // Descriptor as the source builds it: +0x38 = 0xff (ReSkate), +0x151 = 0, +0x158 = the creation list (0x28 bytes, zeroed).
    // params = {blueprint, 0, 0, [parent bus + 8], 0, 0}.
    float root[16];
    memcpy(root, b->root, sizeof(root));
    uint64_t list[5] __attribute__((aligned(16))) = {0};
    uint8_t desc[0x190] __attribute__((aligned(32))) = {0};
    desc_init(0, desc, 0, parent);
    memcpy(desc + 0x40, root, 64);
    *(uint32_t *)(desc + 0x38) = 0xff, desc[0x151] = 0, *(uint64_t *)(desc + 0x158) = (uint64_t)list;
    uint64_t params[6] = {blueprint, 0, 0, rd64(parent + 8), 0, 0}, result[3] = {0};
    g_spawning = 1;
    create(result, desc, params);
    g_spawning = 0;
    if (result[1])
        release(result[1]);
    desc_destroy((uint64_t)(desc + 0x10));
    uint64_t e = result[0];
    rs_log("OrbiSkate: [+%lu ms] remote board: created entity %p (vtable %s), bus %p, blueprint %p, list pages %u", elapsed_ms(), (void *)e,
           rd64(e) == g_base + ADDR_MP_BOARD_ENTITY_VTABLE ? "skateboard" : "OTHER", (void *)rd64(e + 0x40), (void *)blueprint,
           (uint32_t)list[4]);
    if (!e || e == lb)
        return "the game made no skateboard";
    if (!is_board(e, ctx))
        return "the new entity is not a skateboard of this level";
    // Board component of the new entity: +0x7d = 1, as the source does before the init (ReSkate: no board physics).
    uint64_t coll = rd64(e + 0x70), bc = 0;
    for (unsigned i = 0, n = rd8(coll + 8); coll && rd64(coll) == e && i < n && !bc; i++) {
        uint64_t c = rd64(coll + 0x20 + 0x20ull * i);
        if (c && rd64(c) == g_base + ADDR_MP_BOARD_COMPONENT_VTABLE)
            bc = c;
    }
    if (!bc)
        return "no board component";
    *(volatile uint8_t *)(bc + 0x7d) = 1;

    // The creation list (ReSkate native_creation_list.h): head +8, tail +0x10, spare +0x18, u32 pages +0x20, u32 spare pages +0x24;
    // a page holds 60 entities from +0x10, the last one (bit 0 of its first word) its count at +8, the others the next page at +8.
    static uint64_t made[RS_BOARD_MAX_CREATED];
    unsigned n = 0, pages = (uint32_t)list[4], seen = 0, root_in = 0;
    uint64_t page = list[1];
    if (list[3] || (list[4] >> 32) || pages > 64 || !page)
        return "creation list differs";
    for (; page && seen < pages; seen++) {
        int last = (int)(rd64(page) & 1);
        unsigned count = last ? rd32(page + 8) : 60;
        if (!count || count > 60 || last != (page == list[2]))
            return "creation list page differs";
        for (unsigned i = 0; i < count; i++) {
            uint64_t ent = rd64(page + 0x10 + 8ull * i);
            if (n >= RS_BOARD_MAX_CREATED || !ent || !code(rd64(ent)) || rd64(ent + 0x20) != ctx || ent == lb || ent == le || ent == re)
                return "creation list holds an unrelated entity";
            root_in |= ent == e;
            made[n++] = ent;
        }
        page = last ? 0 : rd64(page + 8);
    }
    if (page || seen != pages || !root_in)
        return "creation list chain differs";
    // ponytail: the list's pages (0x1f0 bytes each, usually one) are not given back: the source frees them through a run-time
    // allocator pointer (IDA off_C5FA470) not ported; a few hundred bytes per board made.
    for (unsigned i = 0; i < n; i++)
        if (!init_entity(made[i], 0, 0x101))
            return "init slots outside the game";

    // The root, then place-notify (skipped by the source when flags bit 25 is set), appearance, render resources, placement.
    if (!(rd64(e + 0x28) & 0x2000000)) {
        if (!init_entity(e, rd32(ctx + rd32(g_base + ADDR_MP_CONTEXT_INIT_OFFSET)), 1))
            return "init slots outside the game";
        place_notify(e, root, 0, 1);
    }
    uint64_t cust = pose_sync_request_appearance(e, lb), holder = rd64(e + ADDR_MP_BOARD_HOLDER), enable = rd64(rd64(holder) + 0x100);
    if (holder && code(enable))
        ((void (*)(uint64_t, int))enable)(holder, 1);
    if (!(rd32(e + 0x28) & 8))
        return "initialisation did not finish";
    place(e, root);
    b->context = ctx, b->skater = re, b->local = le, b->placed = 0, b->posed = 0, b->pose_why = NULL;
    uint64_t own;
    __atomic_store_n(&b->holder, holder_of(e, &own) ? own : 0, __ATOMIC_RELEASE);
    __atomic_store_n(&b->entity, e, __ATOMIC_RELEASE);
    rs_log("OrbiSkate: [+%lu ms] remote board: shown, entity %p, %u entities initialised, customization %p, holder %p (enable %s) at %.2f %.2f %.2f",
           elapsed_ms(), (void *)e, n, (void *)cust, (void *)holder, code(enable) ? "called" : "NOT called", root[12], root[13], root[14]);
    return NULL;
}

void remote_board_remove(int slot, const char *why, int destroy) {
    if (slot < 0 || slot >= RS_BOARD_PEERS)
        return;
    board *b = &g_board[slot];
    uint64_t e = b->entity;
    __atomic_store_n(&b->holder, 0, __ATOMIC_RELEASE); // before the destroy: the render hook stops writing into it
    __atomic_store_n(&b->entity, 0, __ATOMIC_RELEASE);
    b->has_root = 0, b->failed = 0, b->bones_at = 0, b->collision = 0;
    if (e)
        rs_log("OrbiSkate: [+%lu ms] remote board: slot %d %s (%s), entity %p, placed %u times, bones written %u times", elapsed_ms(),
               slot, destroy ? pose_sync_destroy_entity(e, g_base + ADDR_MP_BOARD_ENTITY_VTABLE, b->context) : "forgotten with its level",
               why, (void *)e, b->placed, b->posed);
}

void remote_board_tick(int slot, uint64_t re, uint64_t le) {
    if (!board_on() || slot < 0 || slot >= RS_BOARD_PEERS)
        return;
    board *b = &g_board[slot];
    if (b->entity) {
        if (b->skater != re || b->local != le)
            remote_board_remove(slot, "its skater changed", rd64(le + 0x20) == b->context);
        return;
    }
    if (b->failed && b->local == le)
        return; // a failure holds until the local skater changes, as for the skater
    if (!b->has_root)
        return;
    const char *why = spawn(b, re, le);
    b->failed = why != NULL, b->local = le;
    if (why)
        rs_log("OrbiSkate: [+%lu ms] remote board: slot %d not shown: %s", elapsed_ms(), slot, why);
}

uint64_t remote_board_local(void) {
    uint64_t le = pose_sync_local_entity();
    return le ? board_of(rd64(le + ADDR_MP_SKATER_ENTITY_COMPONENT), rd64(le + 0x20)) : 0;
}
uint64_t remote_board_entity(int slot) { return slot >= 0 && slot < RS_BOARD_PEERS ? g_board[slot].entity : 0; }
int remote_board_root(int slot, float m[16], int *collision) {
    if (slot < 0 || slot >= RS_BOARD_PEERS || !g_board[slot].has_root)
        return *collision = 0, 0;
    memcpy(m, g_board[slot].root, 64);
    *collision = g_board[slot].collision;
    return 1;
}

void remote_board_apply(int slot) {
    if (slot < 0 || slot >= RS_BOARD_PEERS)
        return;
    board *b = &g_board[slot];
    uint64_t e = __atomic_load_n(&b->entity, __ATOMIC_ACQUIRE);
    if (!e || !b->has_root || !is_board(e, b->context) || (rd8(e + 0x29) & 4))
        return;
    place(e, b->root);
    if (++b->placed == 1)
        rs_log("OrbiSkate: [+%lu ms] remote board: slot %d first placement at %.2f %.2f %.2f", elapsed_ms(), slot, b->root[12],
               b->root[13], b->root[14]);
}
// ---- board_render_pose hook (ReSkate render_pose_hook / apply_render_pose; notes/re/multiplayer_board_render_pose.md) ----
// rs_board_render_pose(holder, RenderPoseData *) publishes the holder's pose buffer at +0x10; after it ran, a remote board's buffer
// takes the bones its player sent (scale.xyz, rotation, position.xyz: the w lanes are left alone, as ReSkate's write_bones).
// Called by the game on its own thread for every board; only a holder of ours is touched.
static Detour g_render_detour;
static volatile int g_render_installed;

static uint64_t render_hook(uint64_t holder, uint64_t rd) {
    uint64_t r = ((uint64_t (*)(uint64_t, uint64_t))g_render_detour.StubPtr)(holder, rd);
    rs_first_person_on_render(holder);
    for (int s = 0; s < RS_BOARD_PEERS; s++) {
        board *b = &g_board[s];
        if (!holder || __atomic_load_n(&b->holder, __ATOMIC_ACQUIRE) != holder)
            continue;
        int at = __atomic_load_n(&b->bones_at, __ATOMIC_ACQUIRE);
        if (!at)
            break;
        uint64_t def = rd64(rd64(holder + 0x78) + 0x18), buf = pose_sync_holder_buffer(holder, RS_BOARD_BONES);
        const char *why = !def || def != g_local_def || g_local_count != RS_BOARD_BONES ? "its skeleton differs from the local board's"
                          : !buf || rd64(rd + 0x10) != buf                                ? "the renderer uses another buffer"
                                                                                          : NULL;
        if (why) {
            if (why != b->pose_why)
                rs_log("OrbiSkate: [+%lu ms] remote board: slot %d bones not written: %s", elapsed_ms(), s, why);
            b->pose_why = why;
            break;
        }
        const float *src = b->bones[at - 1];
        for (unsigned i = 0; i < RS_BOARD_BONES; i++) {
            float *dst = (float *)(buf + (uint64_t)RS_BOARD_BONE_BYTES * i);
            const float *in = src + i * (RS_BOARD_BONE_BYTES / 4);
            memcpy(dst, in, 12), memcpy(dst + 4, in + 4, 16), memcpy(dst + 8, in + 8, 12);
        }
        if (__atomic_add_fetch(&b->posed, 1, __ATOMIC_RELAXED) == 1)
            rs_log("OrbiSkate: [+%lu ms] remote board: slot %d bones written to the renderer, holder %p, buffer %p", elapsed_ms(), s,
                   (void *)holder, (void *)buf);
        break;
    }
    return r;
}

void hook_remote_board(void) {
    if (!board_on())
        return;
    // The interface slot that calls it must be the one read in IDA, or the function is not the board's render pose.
    uint64_t slot = g_base + ADDR_MP_BOARD_RENDER_IFACE_VTABLE + 0x18;
    if (!readable(slot, 8, NULL, NULL) || *(const uint64_t *)slot != g_base + ADDR_MP_BOARD_RENDER_IFACE) {
        rs_log("OrbiSkate: remote board: render pose interface slot differs, board bones not hooked");
        return;
    }
    // push rbp; mov rbp,rsp; push r15,r14,r13,r12,rbx; sub rsp,0x78  (17 bytes, no RIP-relative operand)
    static const uint8_t prologue[17] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41,
                                         0x55, 0x41, 0x54, 0x53, 0x48, 0x83, 0xec, 0x78};
    install_logging_hook("mp_remote", "board_render_pose", &g_render_detour, (void *)render_hook, prologue, sizeof(prologue),
                         &g_render_installed);
}
#else
void hook_remote_board(void) {}
void remote_board_note_creation(uint64_t entity, uint64_t desc, const uint64_t *params) { (void)entity, (void)desc, (void)params; }
void remote_board_send(uint64_t skater_component, unsigned seq) { (void)skater_component, (void)seq; }
void remote_board_receive(int slot, const uint8_t *data, size_t len) { (void)slot, (void)data, (void)len; }
void remote_board_tick(int slot, uint64_t remote_skater, uint64_t local_skater) { (void)slot, (void)remote_skater, (void)local_skater; }
void remote_board_apply(int slot) { (void)slot; }
void remote_board_remove(int slot, const char *why, int destroy) { (void)slot, (void)why, (void)destroy; }
uint64_t remote_board_local(void) { return 0; }
uint64_t remote_board_entity(int slot) { (void)slot; return 0; }
int remote_board_root(int slot, float m[16], int *collision) { (void)slot, (void)m; return *collision = 0, 0; }
#endif
