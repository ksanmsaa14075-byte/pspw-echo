// SPDX-License-Identifier: GPL-3.0-or-later

// Other players as solid bodies for the local skater (ReSkate Extension/Multiplayer/Remote/remote_collision.cpp): each nearby remote
// skater gets a keyframed capsule in the RemoteCharacterProxy category, plus a thin one along their skateboard, placed every tick at
// the pose shown for them. The game's own party collision (both players' "Enable Party Collision") decides: with it off, nothing in
// the physics world is touched. notes/re/multiplayer_remote_collision.md. Config key `mp_collision`.
//
// Bodies and shapes are FBPhysics handles {world, index, generation}. The world is the local skater's own (its core's body handle).
// Capsules are never freed: they go inert (no categories) and wait for the slot's next player, as ReSkate's. A new world (level load)
// forgets the old handles without touching them.

#include "core/common.h"
#include "features/multiplayer/remote_board.h"
#include "features/multiplayer/remote_collision.h"

#include <math.h>

#if defined(ADDR_PHYS_STATE) && defined(ADDR_SKATER_CORE_DERIVED_VTABLE)

#define RS_COL_PEERS 8
#define RS_COL_IN (1u << 21)                       // RemoteCharacterProxy
#define RS_COL_WITH ((1u << 28) | (1u << 26))      // CharacterProxy | LocalSkater
#define RS_COL_RADIUS 0.5f                         // ProxySkater: radius 0.5, the capsule spans 0.15..1.45 m above the root
#define RS_COL_BOTTOM 0.15f
#define RS_COL_TOP 1.45f
#define RS_COL_BOARD_RADIUS 0.12f
#define RS_COL_BOARD_HALF 0.3f
#define RS_COL_REACH 40.0f                         // solid within 40 m of the local skater
#define RS_COL_BOARD_REACH 3.0f                    // the board only under and beside its skater

typedef struct {
    uint64_t world;
    uint32_t index, generation;
} handle;
typedef struct {
    uint64_t a, b; // a returned handle: rax = world, rdx = index | generation << 32
} ret2;
typedef struct {
    handle body, shape;
    float last[3];
    uint64_t last_us;
    int created, solid;
} part;
typedef struct {
    uint64_t world;
    part skater, board;
    uint64_t retry_us;
} slot_parts;
static slot_parts g_slots[RS_COL_PEERS];

typedef ret2 (*allocate_fn)(uint64_t world);
typedef void (*motion_fn)(handle *, int);
typedef void (*vec_fn)(handle *, const float *);
typedef void (*touch_fn)(handle *);
typedef ret2 (*shape_fn)(uint64_t world, float radius, float half, uint64_t unused, uint64_t body, uint32_t one, uint32_t kind,
                         const float *centre, const float *rotation);
static struct {
    allocate_fn allocate;
    motion_fn motion;
    vec_fn com, transform, linear, angular;
    touch_fn wake;
    shape_fn shape;
    int state; // 0 unchecked, 1 ready, -1 unavailable
} n;

static uint64_t rd64(uint64_t a) { return readable(a, 8, NULL, NULL) ? *(const volatile uint64_t *)a : 0; }
static uint32_t rd32(uint64_t a) { return readable(a, 4, NULL, NULL) ? *(const volatile uint32_t *)a : 0; }
static uint8_t rd8(uint64_t a) { return readable(a, 1, NULL, NULL) ? *(const volatile uint8_t *)a : 0; }

static int collision_on(void) {
    static int on = -1;
    if (on < 0)
        on = cfg_enabled("mp_collision") && cfg_enabled("mp_remote") && cfg_enabled("mp_sync");
    return on;
}

static int resolve(void) {
    if (n.state)
        return n.state > 0;
    n.allocate = (allocate_fn)checked_function("physics_allocate_body");
    n.motion = (motion_fn)checked_function("physics_set_motion_type");
    n.com = (vec_fn)checked_function("physics_set_center_of_mass");
    n.shape = (shape_fn)checked_function("physics_create_shape");
    n.transform = (vec_fn)checked_function("physics_set_transform");
    n.linear = (vec_fn)checked_function("physics_set_linear_velocity");
    n.angular = (vec_fn)checked_function("physics_set_angular_velocity");
    n.wake = (touch_fn)checked_function("physics_wake_body");
    n.state = n.allocate && n.motion && n.com && n.shape && n.transform && n.linear && n.angular && n.wake ? 1 : -1;
    if (n.state < 0)
        rs_log("OrbiSkate: remote collision: a physics function's bytes differ (see the MISMATCH line), player collision off");
    return n.state > 0;
}

static uint64_t state_of(uint64_t world) { return rd64(world + ADDR_PHYS_STATE); }

static int body_valid(const handle *h) {
    uint64_t gens = rd64(h->world + ADDR_PHYS_BODY_GENERATION);
    return h->index != 0xffffffffu && gens && rd32(gens + 4ull * h->index) == h->generation;
}
static int shape_valid(const handle *h) {
    uint64_t st = state_of(h->world), bits = rd64(st + ADDR_PHYS_SHAPE_ALLOCATED), gens = rd64(st + ADDR_PHYS_SHAPE_GENERATION);
    return h->index != 0xffffffffu && bits && gens && ((rd8(bits + (h->index >> 3)) >> (h->index & 7)) & 1) &&
           rd8(gens + h->index) == (uint8_t)h->generation;
}

// The game's inlined category write (rs_skater_capsule_body_create, rs_skater_core_set_party_collision): the mask, then, for a shape
// in the filter range that the world tracks, its bit in the world's changed set.
static void set_mask(const handle *s, uint32_t off, uint32_t value) {
    uint64_t st = state_of(s->world), arr = rd64(st + off);
    volatile uint32_t *at = (volatile uint32_t *)(arr + 4ull * s->index);
    if (!arr || *at == value)
        return;
    *at = value;
    uint32_t i = s->index;
    uint64_t test = rd64(s->world + ADDR_PHYS_WORLD_SHAPE_TEST), bits = rd64(s->world + ADDR_PHYS_WORLD_FILTER_BITS);
    if (rd32(st + ADDR_PHYS_FILTER_FIRST) > i || rd32(st + ADDR_PHYS_FILTER_END) <= i || !test || !bits || (int32_t)rd32(test + 4ull * i) < 0)
        return;
    uint32_t bit = 1u << (i & 31), old = __atomic_fetch_or((volatile uint32_t *)(bits + 4ull * (i >> 5)), bit, __ATOMIC_SEQ_CST);
    if (!(old & bit))
        __atomic_fetch_add((volatile uint32_t *)(s->world + ADDR_PHYS_WORLD_FILTER_COUNT), 1, __ATOMIC_SEQ_CST);
}

// A handle from before the world at this address was replaced: the shape must still have no owner and no categories but ours.
static int still_ours(const part *p) {
    uint64_t st = state_of(p->shape.world);
    uint32_t owner = rd32(rd64(st + ADDR_PHYS_SHAPE_OWNER) + 4ull * p->shape.index);
    uint32_t in = rd32(rd64(st + ADDR_PHYS_SHAPE_IN) + 4ull * p->shape.index);
    return owner == 0xffffffffu && (!in || in == RS_COL_IN) && body_valid(&p->body) && shape_valid(&p->shape);
}

// Shortest-arc rotation from the capsule's own axis (X, as rs_skater_capsule_body_create builds it) to `axis` (unit).
static void axis_quat(const float axis[3], float q[4]) {
    float x = 0, y = -axis[2], z = axis[1], w = 1.0f + axis[0], l = sqrtf(x * x + y * y + z * z + w * w);
    if (l < 1e-6f)
        x = 0, y = 1, z = 0, w = 0, l = 1; // opposite: half a turn about Y
    q[0] = x / l, q[1] = y / l, q[2] = z / l, q[3] = w / l;
}

// ReSkate create_part, with the PS4 shape call: a keyframed body, inert until switched on.
static int create_part(uint64_t world, part *p, const float centre[3], const float axis[3], float radius, float half) {
    ret2 b = n.allocate(world);
    handle body = {b.a, (uint32_t)b.b, (uint32_t)(b.b >> 32)};
    if (body.world != world || !body_valid(&body))
        return 0;
    n.motion(&body, 2);
    uint64_t st = state_of(world), inv = rd64(st + ADDR_PHYS_BODY_INV_MASS), flags = rd64(st + ADDR_PHYS_BODY_AA0);
    if (inv)
        *(volatile float *)(inv + 4ull * body.index) = 0.01f;
    if (flags)
        __atomic_fetch_and((volatile uint32_t *)(flags + 4ull * (body.index >> 5)), ~(1u << (body.index & 31)), __ATOMIC_SEQ_CST);
    float origin[4] __attribute__((aligned(16))) = {0, 0, 0, 0}, c[4] __attribute__((aligned(16))) = {centre[0], centre[1], centre[2], 0};
    float q[4] __attribute__((aligned(16)));
    n.com(&body, origin);
    axis_quat(axis, q);
    ret2 s = n.shape(world, radius, half, 0, body.index, 1, 1, c, q);
    handle shape = {s.a, (uint32_t)s.b, (uint32_t)(s.b >> 32)};
    if (shape.world != world || !shape_valid(&shape))
        return 0;
    set_mask(&shape, ADDR_PHYS_SHAPE_IN, 0);
    set_mask(&shape, ADDR_PHYS_SHAPE_WITH, 0);
    p->body = body, p->shape = shape, p->created = 1, p->solid = 0, p->last_us = 0;
    return 1;
}

static void switch_off(part *p) {
    if (!p->created || !p->solid)
        return;
    if (!still_ours(p)) {
        memset(p, 0, sizeof(*p));
        return;
    }
    float zero[4] __attribute__((aligned(16))) = {0, 0, 0, 0};
    set_mask(&p->shape, ADDR_PHYS_SHAPE_IN, 0);
    set_mask(&p->shape, ADDR_PHYS_SHAPE_WITH, 0);
    n.linear(&p->body, zero);
    p->solid = 0;
}

// Places a part at `pos` / rotation `q` (x y z w), moving at the speed it moved since the last tick (a push has the player's speed
// behind it; a jump is a teleport, not a hit).
static void move_part(part *p, const float pos[3], const float q[4], uint64_t now) {
    float v[4] __attribute__((aligned(16))) = {0, 0, 0, 0}, zero[4] __attribute__((aligned(16))) = {0, 0, 0, 0};
    if (p->last_us && now > p->last_us && now - p->last_us < 250000u) {
        float dt = (float)(now - p->last_us) * 1e-6f, s2 = 0;
        for (int i = 0; i < 3; i++)
            v[i] = (pos[i] - p->last[i]) / dt, s2 += v[i] * v[i];
        if (!(s2 < 30.f * 30.f))
            v[0] = v[1] = v[2] = 0;
    }
    memcpy(p->last, pos, sizeof(p->last));
    p->last_us = now;
    if (!still_ours(p)) {
        memset(p, 0, sizeof(*p));
        return;
    }
    float t[8] __attribute__((aligned(16))) = {q[0], q[1], q[2], q[3], pos[0], pos[1], pos[2], 1.0f};
    set_mask(&p->shape, ADDR_PHYS_SHAPE_IN, RS_COL_IN);
    set_mask(&p->shape, ADDR_PHYS_SHAPE_WITH, RS_COL_WITH);
    n.transform(&p->body, t);
    n.linear(&p->body, v);
    n.angular(&p->body, zero);
    n.wake(&p->body);
    p->solid = 1;
}

// Rotation of a world matrix (rows right, up, back) as a quaternion x y z w.
static void matrix_quat(const float *m, float q[4]) {
    float r00 = m[0], r11 = m[5], r22 = m[10], t = r00 + r11 + r22;
    // R[i][j] = m[j * 4 + i]: the rows are the images of the axes
    if (t > 0) {
        float s = sqrtf(t + 1.0f) * 2;
        q[3] = 0.25f * s, q[0] = (m[6] - m[9]) / s, q[1] = (m[8] - m[2]) / s, q[2] = (m[1] - m[4]) / s;
    } else if (r00 > r11 && r00 > r22) {
        float s = sqrtf(1.0f + r00 - r11 - r22) * 2;
        q[3] = (m[6] - m[9]) / s, q[0] = 0.25f * s, q[1] = (m[4] + m[1]) / s, q[2] = (m[8] + m[2]) / s;
    } else if (r11 > r22) {
        float s = sqrtf(1.0f + r11 - r00 - r22) * 2;
        q[3] = (m[8] - m[2]) / s, q[0] = (m[4] + m[1]) / s, q[1] = 0.25f * s, q[2] = (m[9] + m[6]) / s;
    } else {
        float s = sqrtf(1.0f + r22 - r00 - r11) * 2;
        q[3] = (m[1] - m[4]) / s, q[0] = (m[8] + m[2]) / s, q[1] = (m[9] + m[6]) / s, q[2] = 0.25f * s;
    }
}

// Every other skater-category shape of the world (the rig's bodies, the board's): Skateboard (bit 25, the nine board shapes: 0x2001000), LocalSkater (bit 26) or CharacterProxy (bit 28) in their
// categories. The capsule alone did not let the flight through buildings (console log of 2026-10-27), the others are the likely blockers.
// The histogram of the categories found is logged once, to refine this list. Game thread.
#define GHOST_MAX 256
static struct {
    uint32_t index, in, with;
} s_others[GHOST_MAX];
static int s_others_n;
static uint64_t s_others_world; // the indices above belong to this world only

static int shape_allocated(uint64_t st, uint32_t i) {
    uint64_t bits = rd64(st + ADDR_PHYS_SHAPE_ALLOCATED);
    return bits && ((rd8(bits + (i >> 3)) >> (i & 7)) & 1);
}

static void ghost_others(const handle *capsule, int on) {
    uint64_t st = state_of(capsule->world);
    uint64_t ins = rd64(st + ADDR_PHYS_SHAPE_IN), withs = rd64(st + ADDR_PHYS_SHAPE_WITH);
    if (!ins || !withs)
        return;
    if (on) {
        uint32_t first = rd32(st + ADDR_PHYS_FILTER_FIRST), end = rd32(st + ADDR_PHYS_FILTER_END), hist_in[12] = {0}, hist_n[12] = {0}, kinds = 0;
        s_others_n = 0, s_others_world = capsule->world;
        for (uint32_t i = first; i < end && i < 100000; i++) {
            if (!shape_allocated(st, i))
                continue;
            uint32_t in = rd32(ins + 4ull * i), with = rd32(withs + 4ull * i);
            uint32_t k = 0;
            while (k < kinds && hist_in[k] != in)
                k++;
            if (k == kinds && kinds < 12)
                hist_in[kinds++] = in;
            if (k < kinds)
                hist_n[k]++;
            if (i == capsule->index || !(in & ((1u << 25) | (1u << 26) | (1u << 28))) || s_others_n == GHOST_MAX)
                continue;
            s_others[s_others_n].index = i, s_others[s_others_n].in = in, s_others[s_others_n].with = with;
            s_others_n++;
            handle h = {capsule->world, i, 0};
            set_mask(&h, ADDR_PHYS_SHAPE_WITH, 0);
        }
        rs_log("OrbiSkate: noclip: %d other skater-category shapes cleared (filter range %u..%u)", s_others_n, first, end);
        // ponytail: the skeleton's bodies stopped at a wall (log 2026-10-27: body1 25 m behind the root), so some of their shapes are not in the list
        // above; every shape allocated next to the capsule's, with owner, to tell them apart. Drop once the rule is known.
        uint64_t owners = rd64(st + ADDR_PHYS_SHAPE_OWNER);
        for (uint32_t i = capsule->index > 80 ? capsule->index - 80 : 0; i < capsule->index + 80 && i < end; i++)
            if (shape_allocated(st, i) && rd32(ins + 4ull * i))
                rs_log("OrbiSkate: noclip:   near shape %u in 0x%x with 0x%x owner 0x%x%s", i, rd32(ins + 4ull * i), rd32(withs + 4ull * i),
                       owners ? rd32(owners + 4ull * i) : 0u, (rd32(withs + 4ull * i) == 0) ? " (cleared)" : "");
        for (uint32_t k = 0; k < kinds; k++)
            rs_log("OrbiSkate: noclip:   shapes with categories 0x%x: %u", hist_in[k], hist_n[k]);
    } else {
        // The game rewrites some categories while riding (the board's shapes): matching on `in` left those shapes colliding with
        // nothing after the flight, and the skater bailed on the board until a caveman or a map reload (user reports, 0.1.8).
        // A shape whose collides-with mask is still the 0 written above is ours to put back, whatever its categories now.
        int restored = 0, skipped = 0;
        for (int k = 0; k < s_others_n && s_others_world == capsule->world; k++) {
            uint32_t i = s_others[k].index;
            if (shape_allocated(st, i) && rd32(withs + 4ull * i) == 0) {
                handle h = {capsule->world, i, 0};
                set_mask(&h, ADDR_PHYS_SHAPE_WITH, s_others[k].with);
                restored++;
            } else
                skipped++;
        }
        rs_log("OrbiSkate: noclip: %d other shapes restored, %d left (freed or rewritten by the game)", restored, skipped);
        s_others_n = 0;
    }
}

// The skater core's capsule shape: handle {world +0xa80, index +0xa88, generation +0xa8c} (rs_skater_core_set_party_collision, IDA 0xc25c10).
void rs_core_ghost(uint64_t core, int on) {
    static uint64_t s_core;
    static handle s_shape;
    static uint32_t s_in, s_with;
    if (!on && s_core != core)
        return;
    if (on && s_core && s_core != core) // the flight moved to another core (a level load, a respawn): the old world is gone
        s_core = 0, s_others_n = 0;
    handle h = {rd64(core + ADDR_CORE_BODY + 0x10), rd32(core + ADDR_CORE_BODY + 0x18), rd32(core + ADDR_CORE_BODY + 0x1c)};
    if (!h.world || !shape_valid(&h)) {
        if (!on)
            s_core = 0;
        return;
    }
    uint64_t st = state_of(h.world);
    if (on && !s_core) {
        s_core = core, s_shape = h;
        s_in = rd32(rd64(st + ADDR_PHYS_SHAPE_IN) + 4ull * h.index), s_with = rd32(rd64(st + ADDR_PHYS_SHAPE_WITH) + 4ull * h.index);
        rs_log("OrbiSkate: noclip: capsule shape %u masks in 0x%x with 0x%x cleared", h.index, s_in, s_with);
        ghost_others(&h, 1);
    }
    if (on && s_core == core && s_shape.index == h.index && s_shape.generation == h.generation) {
        set_mask(&h, ADDR_PHYS_SHAPE_IN, 0);
        set_mask(&h, ADDR_PHYS_SHAPE_WITH, 0);
    } else if (!on || s_core == core) {
        if (s_shape.index == h.index && s_shape.generation == h.generation && s_shape.world == h.world)
            set_mask(&h, ADDR_PHYS_SHAPE_IN, s_in), set_mask(&h, ADDR_PHYS_SHAPE_WITH, s_with);
        ghost_others(&h, 0);
        s_core = 0;
        rs_log("OrbiSkate: noclip: capsule masks restored");
    }
}

int remote_collision_local_on(void) {
    uint64_t core = pose_sync_local_core();
    uint64_t vt = rd64(core);
    return core && (vt == g_base + ADDR_SKATER_CORE_VTABLE || vt == g_base + ADDR_SKATER_CORE_DERIVED_VTABLE) &&
           rd8(core + ADDR_CORE_PARTY_COLLISION) != 0;
}

void remote_collision_tick(void) {
    static int logged_world;
    if (!collision_on())
        return;
    uint64_t now = sceKernelGetProcessTime(), core = pose_sync_local_core();
    int local = remote_collision_local_on();
    // the client physics world: the one the local skater's own body lives in
    handle mine = {rd64(core + ADDR_CORE_BODY), rd32(core + ADDR_CORE_BODY + 8), rd32(core + ADDR_CORE_BODY + 12)};
    uint64_t world = local && mine.world && body_valid(&mine) ? mine.world : 0;
    float me[16];
    int have_me = pose_sync_local_root(me);
    for (int s = 0; s < RS_COL_PEERS; s++) {
        slot_parts *sp = &g_slots[s];
        if (sp->world && world && sp->world != world) // another world (a level load): its handles are not ours to touch
            memset(sp, 0, sizeof(*sp));
        float root[16], board[16];
        int peer_on = 0, has_board = remote_board_root(s, board, &peer_on);
        int solid = world && have_me && pose_sync_remote_entity(s) && pose_sync_peer_root(s, root) && peer_on;
        if (solid) {
            float dx = root[12] - me[12], dy = root[13] - me[13], dz = root[14] - me[14];
            solid = dx * dx + dy * dy + dz * dz < RS_COL_REACH * RS_COL_REACH;
        }
        if (!solid) {
            if ((sp->skater.solid || sp->board.solid) && world && sp->world == world)
                switch_off(&sp->skater), switch_off(&sp->board);
            continue;
        }
        if (!resolve())
            return;
        if (!logged_world) {
            logged_world = 1;
            rs_log("OrbiSkate: [+%lu ms] remote collision: client physics world %p (local body %u)", elapsed_ms(), (void *)world, mine.index);
        }
        sp->world = world;
        if ((!sp->skater.created || !sp->board.created) && now >= sp->retry_us) {
            const float up[3] = {0, 1, 0}, along[3] = {0, 0, 1};
            const float mid[3] = {0, (RS_COL_BOTTOM + RS_COL_TOP) * 0.5f, 0}, deck[3] = {0, 0.08f, 0};
            float half = (RS_COL_TOP - RS_COL_RADIUS - (RS_COL_BOTTOM + RS_COL_RADIUS)) * 0.5f;
            if ((!sp->skater.created && !create_part(world, &sp->skater, mid, up, RS_COL_RADIUS, half)) ||
                (!sp->board.created && !create_part(world, &sp->board, deck, along, RS_COL_BOARD_RADIUS, RS_COL_BOARD_HALF))) {
                sp->retry_us = now + 5000000u;
                rs_log("OrbiSkate: [+%lu ms] remote collision: slot %d capsule not made, tried again in 5 s", elapsed_ms(), s);
            } else if (sp->skater.created && sp->board.created && !sp->skater.last_us)
                rs_log("OrbiSkate: [+%lu ms] remote collision: slot %d capsules made (bodies %u / %u, shapes %u / %u)", elapsed_ms(), s,
                       sp->skater.body.index, sp->board.body.index, sp->skater.shape.index, sp->board.shape.index);
        }
        const float upright[4] = {0, 0, 0, 1}; // upright at the skater's root, as retail's proxy stands
        if (sp->skater.created)
            move_part(&sp->skater, root + 12, upright, now);
        if (sp->board.created) {
            float dx = board[12] - root[12], dy = board[13] - root[13], dz = board[14] - root[14], q[4];
            if (!has_board || !(dx * dx + dy * dy + dz * dz <= RS_COL_BOARD_REACH * RS_COL_BOARD_REACH))
                switch_off(&sp->board);
            else
                matrix_quat(board, q), move_part(&sp->board, board + 12, q, now);
        }
    }
}

const char *remote_collision_status(void) {
    static char s[96];
    if (!collision_on())
        return "off (mp_collision=0)";
    if (n.state < 0)
        return "unavailable (code differs)";
    if (!remote_collision_local_on())
        return "off: turn on the game's party collision (SETTINGS > Skater collision)";
    int solid = 0;
    for (int i = 0; i < RS_COL_PEERS; i++)
        solid += g_slots[i].skater.solid;
    snprintf(s, sizeof(s), "on, %d solid player(s)", solid);
    return s;
}
#else
void remote_collision_tick(void) {}
void rs_core_ghost(uint64_t core, int on) { (void)core, (void)on; }
int remote_collision_local_on(void) { return 0; }
const char *remote_collision_status(void) { return "no address for this game version"; }
#endif
