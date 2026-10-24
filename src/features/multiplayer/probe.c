// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"
#include "features/multiplayer/remote_board.h"

#if defined(ADDR_MP_SKATER_COMPONENT_VTABLE)

// Observe-only (notes/re/multiplayer_00_plan.md, step S0): logs the skater component layout the first time each
// component is seen by the animation update, and the callers of the component factory / physics create. Calls the
// originals unchanged. Everything read from game memory goes through readable().

typedef float v4f __attribute__((vector_size(16)));
static Detour g_anim_detour, g_factory_detour, g_create_detour, g_core_detour;
static volatile int g_anim_installed, g_factory_installed, g_create_installed, g_core_installed;

static uint64_t q64(uint64_t a) {
    uint64_t v = 0;
    if (readable(a, 8, NULL, NULL))
        v = *(const volatile uint64_t *)a;
    return v;
}
static uint32_t q32(uint64_t a) {
    uint32_t v = 0;
    if (readable(a, 4, NULL, NULL))
        v = *(const volatile uint32_t *)a;
    return v;
}
static uint8_t q8(uint64_t a) {
    uint8_t v = 0;
    if (readable(a, 1, NULL, NULL))
        v = *(const volatile uint8_t *)a;
    return v;
}
static float qf(uint64_t a) {
    uint32_t u = q32(a);
    float f;
    memcpy(&f, &u, 4);
    return f;
}
static int in_module(uint64_t p) { return p >= g_base && p < g_seg_end; }
// IDA address of a module pointer (addr.h offset + 0x400000), 0 if outside the module.
static unsigned long ida(uint64_t p) { return in_module(p) ? (unsigned long)(p - g_base + 0x400000) : 0ul; }

static void log_bone(const char *what, uint64_t b) {
    rs_log("OrbiSkate: mp probe:   bone %s @%p scale %.3f %.3f %.3f rot %.3f %.3f %.3f %.3f pos %.3f %.3f %.3f", what,
           (void *)b, qf(b), qf(b + 4), qf(b + 8), qf(b + 16), qf(b + 20), qf(b + 24), qf(b + 28), qf(b + 32), qf(b + 36),
           qf(b + 40));
}

// Looks for the entity in the local player object (players vector of the manager, entry with u32 [+0x40] == 0).
static void scan_local_player(uint64_t entity, uint64_t coll) {
    uint64_t client = g_client;
    if (!client) {
        rs_log("OrbiSkate: mp probe:   player scan: no client yet");
        return;
    }
    uint64_t ctx = q64(client + 8), mgr = q64(ctx + q32(g_base + ADDR_MP_PLAYER_MANAGER_OFFSET));
    uint64_t b = q64(mgr + 0x4c8), e = q64(mgr + 0x4d0);
    rs_log("OrbiSkate: mp probe:   player scan: context %p manager %p players %p..%p (%lu)", (void *)ctx, (void *)mgr, (void *)b,
           (void *)e, e > b ? (unsigned long)((e - b) / 8) : 0ul);
    int n = 0;
    for (uint64_t p = b; p && p < e && n < 8; p += 8, n++) {
        uint64_t pl = q64(p);
        uint32_t flag = q32(pl + 0x40);
        rs_log("OrbiSkate: mp probe:   player %p [+40] %u%s", (void *)pl, flag, flag == 0 ? " (local)" : "");
        for (uint32_t o = 0; flag == 0 && o < 0x200; o += 8) {
            uint64_t v = q64(pl + o);
            if (v && (v == entity || v == coll))
                rs_log("OrbiSkate: mp probe:   player +0x%x = %p (%s)", o, (void *)v, v == entity ? "this entity" : "this collection");
        }
    }
}

// Layout of notes/re/multiplayer_skater_anim_update.md ("Pose buffer"), read the way rs_skater_anim_update reads it.
static uint64_t coll2_of(uint64_t entity) { return q64(entity + 0x70); }

static void describe_component(uint64_t comp, uint64_t info) {
    uint64_t vt = q64(comp);
    rs_log("OrbiSkate: mp probe: component %p vtable %p (%s skater_component_vtable) +38 %p +40 %p, update info %p", (void *)comp,
           (void *)vt, vt == g_base + ADDR_MP_SKATER_COMPONENT_VTABLE ? "=" : "!=", (void *)q64(comp + 0x38),
           (void *)q64(comp + 0x40), (void *)info);
    uint64_t core = q64(comp + 0x78), coll = q64(comp + 0x18), entity = q64(coll);
    rs_log("OrbiSkate: mp probe:   core %p word %p flag d8 %u cf %u d3 %u slot byte %u collection %p entity %p", (void *)core,
           (void *)q64(comp + 0x70), q8(comp + 0xd8), q8(comp + 0xcf), q8(comp + 0xd3), q8(comp + 0x10), (void *)coll,
           (void *)entity);
    if (entity) {
        uint64_t coll2 = q64(entity + 0x70), evt = q64(entity);
        uint8_t first = q8(coll2 + 9), extra = q8(coll2 + 0xa);
        uint64_t m = coll2 + 0x10 + (uint64_t)(first + 2 * extra) * 0x20;
        rs_log("OrbiSkate: mp probe:   entity vtable %p (IDA 0x%lx) flags +28 %08x +40 %p +20 %p collection %p back %s count %u "
               "first %u extra %u",
               (void *)evt, ida(evt), q32(entity + 0x28), (void *)q64(entity + 0x40), (void *)q64(entity + 0x20), (void *)coll2,
               q64(coll2) == entity ? "ok" : "BAD", q8(coll2 + 8), first, extra);
        rs_log("OrbiSkate: mp probe:   root matrix @%p %.3f %.3f %.3f %.3f | %.3f %.3f %.3f %.3f | %.3f %.3f %.3f %.3f | %.3f %.3f "
               "%.3f %.3f",
               (void *)m, qf(m), qf(m + 4), qf(m + 8), qf(m + 12), qf(m + 16), qf(m + 20), qf(m + 24), qf(m + 28), qf(m + 32),
               qf(m + 36), qf(m + 40), qf(m + 44), qf(m + 48), qf(m + 52), qf(m + 56), qf(m + 60));
    }
    rs_log("OrbiSkate: mp probe:   entity +f8 %p comp +68 %p cf %u", (void *)q64(entity + 0xf8), (void *)q64(comp + 0x68), q8(comp + 0xcf));
    scan_local_player(entity, coll2_of(entity));
    uint64_t holder = q64(comp + 0xa8), rig = q64(holder + 0x78), def = q64(rig + 0x18), header = q64(rig + 0x20);
    uint64_t tagged = q64(header + 0x10);
    int64_t value = (int64_t)(tagged << 4) >> 4;
    uint64_t table = (tagged >> 60) ? header + 0x10 + (uint64_t)value : (uint64_t)value;
    int32_t index = (int32_t)q32(table);
    uint32_t offset = q32(table - 32 * (int64_t)index + 40);
    uint16_t start = (uint16_t)(q32(header + 0x1c) & 0xffff);
    uint64_t buffer = start ? header + start + offset : offset;
    rs_log("OrbiSkate: mp probe:   holder %p rig %p def %p header %p tagged %016lx table %p index %d offset %u start %u buffer %p",
           (void *)holder, (void *)rig, (void *)def, (void *)header, (unsigned long)tagged, (void *)table, index, offset, start,
           (void *)buffer);
    // The game calls these virtuals on `def` in the same function; calling them from this hook on the same thread is what
    // it does. Each address is logged before the call.
    uint64_t dvt = q64(def), count_fn = q64(dvt + 0x90), layout_fn = q64(dvt + 0xa0), first_fn = q64(dvt + 0x38);
    rs_log("OrbiSkate: mp probe:   def vtable %p count fn %p (IDA 0x%lx) layout fn %p (IDA 0x%lx) first fn %p (IDA 0x%lx)",
           (void *)dvt, (void *)count_fn, ida(count_fn), (void *)layout_fn, ida(layout_fn), (void *)first_fn, ida(first_fn));
    uint32_t count = 0;
    if (in_module(count_fn)) {
        count = (uint32_t)((uint64_t (*)(uint64_t))count_fn)(def);
        rs_log("OrbiSkate: mp probe:   bone count %u", count);
    }
    if (in_module(layout_fn)) {
        uint64_t layout = ((uint64_t (*)(uint64_t))layout_fn)(def);
        rs_log("OrbiSkate: mp probe:   layout virtual returns %p (header %p: %s)", (void *)layout, (void *)header,
               layout == header ? "same" : "DIFFERENT");
    }
    if (in_module(first_fn)) {
        uint64_t o = ((uint64_t (*)(uint64_t))first_fn)(def);
        rs_log("OrbiSkate: mp probe:   first virtual returns %p, u32 at +8 = %u", (void *)o, q32(o + 8));
    }
    if (buffer && count > 1 && count <= 1024) {
        log_bone("0", buffer);
        log_bone("1", buffer + 0x30);
        log_bone("last", buffer + 0x30ull * (count - 1));
    }
}

static void anim_hook(uint64_t comp, uint64_t info) {
    ((void (*)(uint64_t, uint64_t))g_anim_detour.StubPtr)(comp, info);
    pose_sync_capture(comp);
    pose_sync_apply(comp); // a remote skater's component: the received pose replaces the native one
    rs_first_person_on_animation(comp); // after the capture: the pose sent to others keeps the real head
    // Runs every frame for every skater, possibly on several threads: lock-free fast path, one logger at a time.
    static uint64_t seen[16];
    static volatile int nseen, busy;
    static volatile uint32_t calls;
    uint32_t n = __sync_add_and_fetch(&calls, 1);
    int known = 0, count = nseen;
    for (int i = 0; i < count && i < 16; i++)
        known |= seen[i] == comp;
    if (!known && count < 16 && __sync_bool_compare_and_swap(&busy, 0, 1)) {
        if (nseen < 16) {
            seen[nseen] = comp;
            __sync_synchronize();
            nseen++;
            rs_log("OrbiSkate: [+%lu ms] mp probe: new component #%d (call %u)", elapsed_ms(), nseen, n);
            describe_component(comp, info);
        }
        __sync_lock_release(&busy);
    }
    if (n % 3600 == 0)
        rs_log("OrbiSkate: [+%lu ms] mp probe: skater_anim_update %u calls, %d distinct components", elapsed_ms(), n, nseen);
}

// Return addresses up the rbp chain (the game's functions keep frame pointers), as IDA addresses.
static void log_callers(const char *what, uint64_t a1, uint64_t a2, uint64_t a3) {
    uint64_t fp = (uint64_t)__builtin_frame_address(0);
    char chain[160] = "";
    for (int i = 0; i < 6 && fp; i++) {
        uint64_t ret = q64(fp + 8);
        size_t len = strlen(chain);
        snprintf(chain + len, sizeof(chain) - len, " 0x%lx", ida(ret));
        fp = q64(fp);
    }
    rs_log("OrbiSkate: [+%lu ms] mp probe: %s args %p %p %p, callers (IDA):%s", elapsed_ms(), what, (void *)a1, (void *)a2,
           (void *)a3, chain);
}

typedef uint64_t (*factory_fn)(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t);
static uint64_t factory_hook(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6) {
    uint64_t r = ((factory_fn)g_factory_detour.StubPtr)(a1, a2, a3, a4, a5, a6);
    static volatile int logged;
    if (__sync_fetch_and_add(&logged, 1) < 12) {
        log_callers("skater_component_factory", a1, a2, a3);
        rs_log("OrbiSkate: mp probe:   returned %p vtable %p", (void *)r, (void *)q64(r));
    }
    return r;
}

typedef uint64_t (*create_fn)(uint64_t, uint64_t, v4f);
static uint64_t create_hook(uint64_t comp, uint64_t a2, v4f xmm0) {
    static volatile int logged;
    if (__sync_fetch_and_add(&logged, 1) < 12) {
        log_callers("skater_component_create", comp, a2, 0);
        rs_log("OrbiSkate: mp probe:   core before %p (flag cf %u)", (void *)q64(comp + 0x78), q8(comp + 0xcf));
    }
    uint64_t r = ((create_fn)g_create_detour.StubPtr)(comp, a2, xmm0);
    if (logged <= 12)
        rs_log("OrbiSkate: mp probe:   core after %p", (void *)q64(comp + 0x78));
    return r;
}


// What the game passes when it creates a skater entity: the blueprint, the parent bus, the descriptor (notes/re/multiplayer_entity_create.md).
typedef uint64_t *(*core_fn)(uint64_t *, uint64_t, uint64_t *, uint64_t, uint32_t *);
static void log_skater_creation(uint64_t *result, uint64_t desc, uint64_t *params, uint64_t bus, uint32_t *a5) {
    uint64_t e = q64((uint64_t)result);
    log_callers("entity_create_core(skater)", (uint64_t)result, desc, (uint64_t)params);
    rs_log("OrbiSkate: mp probe:   entity %p result[1] %p result[2] %p bus %p a5 %p", (void *)e, (void *)q64((uint64_t)result + 8),
           (void *)q64((uint64_t)result + 16), (void *)bus, (void *)a5);
    rs_log("OrbiSkate: mp probe:   desc +10 %p +20 %p +38 %08x +140 %p +150 %p +158 %p", (void *)q64(desc + 0x10), (void *)q64(desc + 0x20),
           q32(desc + 0x38), (void *)q64(desc + 0x140), (void *)q64(desc + 0x150), (void *)q64(desc + 0x158));
    rs_log("OrbiSkate: mp probe:   desc transform %.3f %.3f %.3f %.3f | %.3f %.3f %.3f %.3f | %.3f %.3f %.3f %.3f | %.3f %.3f %.3f %.3f",
           qf(desc + 0x40), qf(desc + 0x44), qf(desc + 0x48), qf(desc + 0x4c), qf(desc + 0x50), qf(desc + 0x54), qf(desc + 0x58),
           qf(desc + 0x5c), qf(desc + 0x60), qf(desc + 0x64), qf(desc + 0x68), qf(desc + 0x6c), qf(desc + 0x70), qf(desc + 0x74),
           qf(desc + 0x78), qf(desc + 0x7c));
    rs_log("OrbiSkate: mp probe:   params %p %p %p %p %p %p, [params[0]+8] %p", (void *)q64((uint64_t)params), (void *)q64((uint64_t)params + 8),
           (void *)q64((uint64_t)params + 16), (void *)q64((uint64_t)params + 24), (void *)q64((uint64_t)params + 32),
           (void *)q64((uint64_t)params + 40), (void *)q64(q64((uint64_t)params) + 8));
    uint64_t owner = q64(e + 0x40), mgr = q64(owner + 8), mvt = q64(mgr), bmgr = q64(bus + 8), bvt = q64(bmgr);
    rs_log("OrbiSkate: mp probe:   owner [e+40] %p manager [owner+8] %p vtable %p slot+20 %p (IDA 0x%lx); [bus+8] %p vtable %p slot+20 %p "
           "(IDA 0x%lx); [e+f8] %p",
           (void *)owner, (void *)mgr, (void *)mvt, (void *)q64(mvt + 0x20), ida(q64(mvt + 0x20)), (void *)bmgr, (void *)bvt,
           (void *)q64(bvt + 0x20), ida(q64(bvt + 0x20)), (void *)q64(e + 0xf8));
}

static uint64_t *core_hook(uint64_t *result, uint64_t desc, uint64_t *params, uint64_t bus, uint32_t *a5) {
    uint64_t *r = ((core_fn)g_core_detour.StubPtr)(result, desc, params, bus, a5);
    static volatile int logged;
    uint64_t e = result ? q64((uint64_t)result) : 0;
    if (e)
        remote_board_note_creation(e, desc, params); // a remote skater's board is made from the local board's blueprint
    if (e && q64(e) == g_base + ADDR_MP_SKATER_ENTITY_VTABLE)
        pose_sync_note_creation(e, desc, params); // the remote skaters are made from the local one's blueprint and parent bus
    if (e && q64(e) == g_base + ADDR_MP_SKATER_ENTITY_VTABLE && __sync_fetch_and_add(&logged, 1) < 8) {
        rs_log("OrbiSkate: [+%lu ms] mp probe: the game created a skater entity (#%d)", elapsed_ms(), logged);
        log_skater_creation(result, desc, params, bus, a5);
    }
    return r;
}

void hook_multiplayer_probe(void) {
    // push rbp; mov rbp,rsp; push r15,r14,r13,r12,rbx; sub rsp,0x58  (17 bytes, no RIP-relative operand)
    static const uint8_t anim[17] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41,
                                     0x55, 0x41, 0x54, 0x53, 0x48, 0x83, 0xec, 0x58};
    // same, then sub rsp,0xc8 / 0x248 (20 bytes)
    static const uint8_t factory[20] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55,
                                        0x41, 0x54, 0x53, 0x48, 0x81, 0xec, 0xc8, 0x00, 0x00, 0x00};
    static const uint8_t core[20] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55,
                                     0x41, 0x54, 0x53, 0x48, 0x81, 0xec, 0x08, 0x03, 0x00, 0x00};
    static const uint8_t create[20] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55,
                                       0x41, 0x54, 0x53, 0x48, 0x81, 0xec, 0x48, 0x02, 0x00, 0x00};
    install_logging_hook("mp_probe", "skater_anim_update", &g_anim_detour, (void *)anim_hook, anim, sizeof(anim), &g_anim_installed);
    install_logging_hook("mp_probe_create", "skater_component_factory", &g_factory_detour, (void *)factory_hook, factory,
                         sizeof(factory), &g_factory_installed);
    install_logging_hook("mp_probe_create", "entity_create_core", &g_core_detour, (void *)core_hook, core, sizeof(core),
                         &g_core_installed);
    install_logging_hook("mp_probe_create", "skater_component_create", &g_create_detour, (void *)create_hook, create,
                         sizeof(create), &g_create_installed);
}
#else
void hook_multiplayer_probe(void) { rs_log("OrbiSkate: mp probe: no address for this game version"); }
#endif
