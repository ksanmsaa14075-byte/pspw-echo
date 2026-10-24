// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"
#include "features/multiplayer/session_objects.h"

// mp_objects=1: placed objects (Object Browser) shared by everyone in an online session, after ReSkate's
// Extension/Multiplayer/Session/object_state.h and Extension/Objects/network_object_runtime.cpp (desired objects against
// the ones in the world, one create in flight, deletes in batches, copies never saved).
//
// The host holds the session's object list. It applies its own edits and the guests' ones, and broadcasts the whole list
// (revision, up to RS_SO_PART objects per datagram) on each change and every RS_SO_STATE_US, so a joiner or a lost
// datagram is caught up within 2 s. A guest sends each edit (upsert or delete of an object id) to the host with a sequence
// number, again every RS_SO_RESEND_US until the host acknowledges it; the host applies them in order only. Until a state
// with that edit arrives, the guest lays its unacknowledged edits over the last state, so its own objects never flicker.
// Anyone may move or delete any object (ReSkate keeps them per owner and hooks the game's owner checks; not done here).
// Ids are (slot + 1) << 24 | a counter, made by whoever places the object: no round trip.
//
// In the world: the client tick compares the list with what we spawned (g_live) and the placement tick (server thread,
// placements.c tick_hook) deletes what is not wanted any more or moved (a move is a delete then a create: no move
// function found yet) and creates one missing object per tick. Joining: a guest's own saved objects leave the world, the
// host's spawned ones become the session's first objects. Leaving (leave, kick, close, relay lost, Online off): every
// session object leaves the world, then the saved layout is restored again. Meanwhile placements.c saves nothing.

#if defined(ADDR_PLACEMENT_MANAGER_VTABLE)
#define RS_SO_MAX 256 // ponytail: fixed tables; raise them (and RS_SO_PARTS) if the log says the session is full
#define RS_SO_PART 32 // objects per state datagram (26 + 32 * 36 = 1178 bytes)
#define RS_SO_PARTS (RS_SO_MAX / RS_SO_PART)
#define RS_SO_OPS 64
#define RS_SO_SLOTS 32
#define RS_SO_HEADER 26
#define RS_SO_STATE_US 2000000u
#define RS_SO_RESEND_US 500000u
#define RS_SO_RETRY_US 5000000u // a create that gave no entity is tried again
#define RS_SO_STATUS_US 10000000u

enum { SO_STATE = 1, SO_OP, SO_ACK };
enum { SO_IDLE, SO_ACTIVE, SO_CLEARING };

typedef struct __attribute__((packed)) {
    uint32_t id, hash;
    float position[3], rotation[4];
} SoObject; // as sent
_Static_assert(sizeof(SoObject) == 36, "SoObject is 36 bytes on the wire");

typedef struct {
    uint16_t seq;
    uint8_t del;
    SoObject o;
    uint32_t ack_rev; // the host's revision when it acknowledged, 0 before
} SoOp;

typedef struct {
    uint32_t id;
    uint64_t entity, since_us, retry_us; // entity 0: the create failed, retried at retry_us
    SoObject applied;
} SoLive;

// The placement tick reads g_phase, g_desired, g_live, g_retire, g_manager under g_lock; everything else is the game
// thread's (client tick and pose_sync's receive loop).
static volatile int g_lock, g_phase;
static int g_host, g_slot;
static uint32_t g_session, g_next_id;
static SoObject g_state[RS_SO_MAX]; // host: the list; guest: the last complete one received
static int g_state_n;
static uint32_t g_rev;
static char g_state_map[16];
static struct {
    uint32_t rev, mask, count;
    uint8_t parts;
    char map[16];
    SoObject o[RS_SO_MAX];
} g_rx; // guest: the state being put together
static SoOp g_ops[RS_SO_OPS]; // guest: edits not yet in a state
static int g_ops_n;
static uint16_t g_seq, g_last_seq[RS_SO_SLOTS]; // guest: last sent; host: last applied per slot
static SoObject g_desired[RS_SO_MAX];
static int g_desired_n;
static SoLive g_live[RS_SO_MAX];
static int g_live_n;
static uint64_t g_retire[RS_SO_MAX + RS_SO_MAX]; // entities to delete, not session objects any more
static int g_retire_n;
static uint64_t g_manager, g_state_sent_us, g_ops_sent_us, g_status_us;
static int g_was_ready;

static void lock(void) {
    while (__sync_lock_test_and_set(&g_lock, 1))
        ;
}
static void unlock(void) { __sync_lock_release(&g_lock); }

int session_objects_owns_world(void) { return g_phase != SO_IDLE; }

static int finite_in(float v, float limit) { return v > -limit && v < limit; } // false for NaN

static int valid(const SoObject *o) {
    float norm = 0;
    for (int i = 0; i < 3; i++)
        if (!finite_in(o->position[i], 100000.0f))
            return 0;
    for (int i = 0; i < 4; i++) {
        if (!finite_in(o->rotation[i], 2.0f))
            return 0;
        norm += o->rotation[i] * o->rotation[i];
    }
    return o->id && o->hash && norm > 0.98f && norm < 1.02f;
}

static int same(const SoObject *a, const SoObject *b) {
    float distance = 0, dot = 0;
    for (int i = 0; i < 3; i++)
        distance += (a->position[i] - b->position[i]) * (a->position[i] - b->position[i]);
    for (int i = 0; i < 4; i++)
        dot += a->rotation[i] * b->rotation[i];
    return a->hash == b->hash && distance < 0.0001f && (dot > 0.99999f || dot < -0.99999f);
}

static SoObject *find(SoObject *list, int n, uint32_t id) {
    for (int i = 0; i < n; i++)
        if (list[i].id == id)
            return &list[i];
    return NULL;
}

static SoLive *find_live(uint32_t id) {
    for (int i = 0; i < g_live_n; i++)
        if (g_live[i].id == id)
            return &g_live[i];
    return NULL;
}

static void retire(uint64_t entity) {
    if (entity && g_retire_n < (int)(sizeof(g_retire) / sizeof(g_retire[0])))
        g_retire[g_retire_n++] = entity;
}

// An upsert or a delete on a list. Returns 0 when nothing changed (or no room).
static int apply_to(SoObject *list, int *n, int del, const SoObject *o) {
    SoObject *at = find(list, *n, o->id);
    if (del) {
        if (!at)
            return 0;
        *at = list[--*n];
        return 1;
    }
    if (at) {
        if (same(at, o))
            return 0;
        *at = *o;
        return 1;
    }
    if (*n == RS_SO_MAX) {
        rs_log("OrbiSkate: session objects: the session is full (%d objects), object 0x%08x not shared", RS_SO_MAX, o->id);
        return 0;
    }
    list[(*n)++] = *o;
    return 1;
}

// Under g_lock, game thread: the list laid over by our unacknowledged edits, objects not installed here left out. Kept
// as it is while the map is unknown (a load).
static void build_desired(void) {
    static SoObject next[RS_SO_MAX];
    const char *map = placements_map();
    int n = 0;
    if (!*map)
        return;
    if (strcmp(map, g_state_map) == 0) {
        memcpy(next, g_state, g_state_n * sizeof(next[0]));
        n = g_state_n;
        for (int i = 0; !g_host && i < g_ops_n; i++)
            apply_to(next, &n, g_ops[i].del, &g_ops[i].o);
    }
    g_desired_n = 0;
    for (int i = 0; i < n; i++)
        if (cosmetics_build_kit_key(next[i].hash))
            g_desired[g_desired_n++] = next[i];
}

static void send_state(void) {
    uint8_t d[RS_SO_HEADER + RS_SO_PART * sizeof(SoObject)];
    int parts = g_state_n ? (g_state_n + RS_SO_PART - 1) / RS_SO_PART : 1;
    for (int p = 0; p < parts; p++) {
        uint16_t n = (uint16_t)(g_state_n - p * RS_SO_PART < RS_SO_PART ? g_state_n - p * RS_SO_PART : RS_SO_PART);
        d[0] = RS_OBJECTS_MAGIC, d[1] = SO_STATE;
        memcpy(d + 2, &g_rev, 4);
        d[6] = (uint8_t)p, d[7] = (uint8_t)parts;
        memcpy(d + 8, &n, 2);
        memcpy(d + 10, g_state_map, 16);
        memcpy(d + RS_SO_HEADER, &g_state[p * RS_SO_PART], n * sizeof(SoObject));
        online_send(ONLINE_BROADCAST, d, RS_SO_HEADER + n * sizeof(SoObject));
    }
    g_state_sent_us = sceKernelGetProcessTime();
}

static void send_op(const SoOp *op) {
    uint8_t d[5 + sizeof(SoObject)];
    d[0] = RS_OBJECTS_MAGIC, d[1] = SO_OP;
    memcpy(d + 2, &op->seq, 2);
    d[4] = op->del;
    memcpy(d + 5, &op->o, sizeof(SoObject));
    online_send(ONLINE_BROADCAST, d, sizeof(d)); // only the host takes it
}

static void send_ack(int slot) {
    uint8_t d[8];
    d[0] = RS_OBJECTS_MAGIC, d[1] = SO_ACK;
    memcpy(d + 2, &g_last_seq[slot], 2);
    memcpy(d + 4, &g_rev, 4);
    online_send(slot, d, sizeof(d));
}

// Under g_lock: a guest's edits that a received state now has.
static void drop_applied_ops(void) {
    int n = 0;
    for (int i = 0; i < g_ops_n; i++)
        if (!g_ops[i].ack_rev || g_ops[i].ack_rev > g_rev)
            g_ops[n++] = g_ops[i];
    g_ops_n = n;
}

// Under g_lock: one of our edits, applied (host) or sent to the host (guest).
static void edit(int del, const SoObject *o) {
    if (g_host) {
        if (apply_to(g_state, &g_state_n, del, o)) {
            g_rev++;
            g_state_sent_us = 0; // broadcast at the next client tick
        }
    } else if (g_ops_n == RS_SO_OPS) {
        rs_log("OrbiSkate: session objects: %d edits wait for the host, object 0x%08x not shared", RS_SO_OPS, o->id);
    } else {
        SoOp *op = &g_ops[g_ops_n++];
        op->seq = ++g_seq, op->del = (uint8_t)del, op->o = *o, op->ack_rev = 0;
        send_op(op);
    }
    build_desired();
}

void session_objects_local_applied(uint64_t entity, const PlacementPose *pose) {
    SoObject o = {0, pose->hash, {0}, {0}};
    memcpy(o.position, pose->position, sizeof(o.position));
    memcpy(o.rotation, pose->rotation, sizeof(o.rotation));
    lock();
    if (g_phase != SO_ACTIVE) {
        unlock();
        return;
    }
    if (strcmp(placements_map(), g_state_map) != 0) {
        unlock();
        rs_log("OrbiSkate: session objects: object placed on '%s', the session is on '%s': kept here only, not saved",
               placements_map(), g_state_map);
        return;
    }
    SoLive *live = NULL;
    for (int i = 0; i < g_live_n && !live; i++)
        if (g_live[i].entity == entity)
            live = &g_live[i];
    const char *what = "moved";
    if (live) {
        o.id = live->id;
        if (same(&live->applied, &o)) {
            unlock();
            return;
        }
    } else if (g_live_n < RS_SO_MAX) {
        what = "placed";
        o.id = ((uint32_t)(g_slot + 1) << 24) | (++g_next_id & 0xffffff);
        live = &g_live[g_live_n++];
        live->id = o.id, live->entity = entity, live->retry_us = 0;
        live->since_us = sceKernelGetProcessTime();
    } else {
        unlock();
        rs_log("OrbiSkate: session objects: %d objects in the world, entity 0x%llx not shared", RS_SO_MAX, (unsigned long long)entity);
        return;
    }
    live->applied = o;
    edit(0, &o);
    unlock();
    rs_log("OrbiSkate: [+%lu ms] session objects: object 0x%08x %s (entity 0x%llx) at %.2f %.2f %.2f", elapsed_ms(), o.id, what,
           (unsigned long long)entity, o.position[0], o.position[1], o.position[2]);
}

void session_objects_local_live(const uint64_t *table, int count, uint64_t read_us) {
    lock();
    for (int i = 0; g_phase == SO_ACTIVE && i < g_live_n;) {
        int alive = !g_live[i].entity || g_live[i].since_us >= read_us; // spawned after the read: not in it yet
        for (int j = 0; !alive && j < count; j++)
            alive = table[j] == g_live[i].entity;
        if (alive) {
            i++;
            continue;
        }
        rs_log("OrbiSkate: [+%lu ms] session objects: object 0x%08x deleted here (entity 0x%llx)", elapsed_ms(), g_live[i].id,
               (unsigned long long)g_live[i].entity);
        SoObject gone = g_live[i].applied;
        g_live[i] = g_live[--g_live_n];
        edit(1, &gone);
    }
    unlock();
}

void session_objects_receive(int slot, const uint8_t *d, size_t len) {
    static int bad_logged;
    if (len < 2 || slot < 0 || slot >= RS_SO_SLOTS)
        return;
    lock();
    if (g_phase != SO_ACTIVE) {
        unlock();
        return;
    }
    const char *bad = NULL;
    if (d[1] == SO_STATE && !g_host) {
        uint32_t rev;
        uint16_t n;
        if (len < RS_SO_HEADER) {
            bad = "short state";
            goto out;
        }
        memcpy(&rev, d + 2, 4);
        memcpy(&n, d + 8, 2);
        uint8_t part = d[6], parts = d[7];
        if (!parts || parts > RS_SO_PARTS || part >= parts || n > RS_SO_PART || (part + 1 < parts && n != RS_SO_PART) ||
            len != RS_SO_HEADER + n * sizeof(SoObject) || !rev) {
            bad = "malformed state";
            goto out;
        }
        if (rev <= g_rev)
            goto out; // already have it (the host repeats it)
        if (g_rx.rev != rev) {
            memset(&g_rx, 0, sizeof(g_rx));
            g_rx.rev = rev, g_rx.parts = parts;
        }
        if (g_rx.parts != parts) {
            bad = "state parts changed";
            goto out;
        }
        memcpy(&g_rx.o[part * RS_SO_PART], d + RS_SO_HEADER, n * sizeof(SoObject));
        memcpy(g_rx.map, d + 10, 16);
        g_rx.map[15] = 0;
        g_rx.mask |= 1u << part;
        if (part + 1 == parts)
            g_rx.count = part * RS_SO_PART + n;
        if (g_rx.mask != (1u << parts) - 1)
            goto out;
        for (uint32_t i = 0; i < g_rx.count; i++)
            if (!valid(&g_rx.o[i])) {
                bad = "invalid object in state";
                g_rx.rev = 0;
                goto out;
            }
        memcpy(g_state, g_rx.o, g_rx.count * sizeof(SoObject));
        g_state_n = (int)g_rx.count;
        g_rev = rev;
        memcpy(g_state_map, g_rx.map, sizeof(g_state_map));
        g_rx.rev = 0;
        drop_applied_ops();
        build_desired();
        unlock();
        rs_log("OrbiSkate: [+%lu ms] session objects: state rev %u from slot %d, %d object(s) on '%s'", elapsed_ms(), rev, slot,
               g_state_n, g_state_map);
        return;
    } else if (d[1] == SO_OP && g_host) {
        SoObject o;
        uint16_t seq;
        if (len != 5 + sizeof(SoObject)) {
            bad = "malformed edit";
            goto out;
        }
        memcpy(&seq, d + 2, 2);
        memcpy(&o, d + 5, sizeof(o));
        if (seq == (uint16_t)(g_last_seq[slot] + 1)) {
            if (d[4] ? !o.id : !valid(&o)) {
                bad = "invalid edit"; // still acknowledged: resending it would not make it valid
            } else if (apply_to(g_state, &g_state_n, d[4], &o)) {
                g_rev++;
                g_state_sent_us = 0;
                build_desired();
            }
            g_last_seq[slot] = seq;
            if (!bad)
                rs_log("OrbiSkate: [+%lu ms] session objects: slot %d %s object 0x%08x (edit %u, rev %u)", elapsed_ms(), slot,
                       d[4] ? "deleted" : "placed/moved", o.id, seq, g_rev);
        }
        if ((int16_t)(seq - g_last_seq[slot]) <= 0)
            send_ack(slot); // later ones wait for the gap to be resent
    } else if (d[1] == SO_ACK && !g_host && len == 8) {
        uint16_t seq;
        uint32_t rev;
        memcpy(&seq, d + 2, 2);
        memcpy(&rev, d + 4, 4);
        for (int i = 0; i < g_ops_n; i++)
            if (!g_ops[i].ack_rev && (int16_t)(g_ops[i].seq - seq) <= 0)
                g_ops[i].ack_rev = rev ? rev : 1;
        drop_applied_ops();
    }
out:
    unlock();
    if (bad && bad_logged++ < 20)
        rs_log("OrbiSkate: session objects: %s from slot %d (%u bytes), ignored", bad, slot, (unsigned)len);
}

// Under g_lock: the session's objects leave the world, our saved layout comes back once they are gone.
static void leave(const char *why) {
    for (int i = 0; i < g_live_n; i++)
        retire(g_live[i].entity);
    rs_log("OrbiSkate: [+%lu ms] session objects: session %u left (%s): %d object(s) to remove", elapsed_ms(), g_session, why,
           g_retire_n);
    g_live_n = g_desired_n = g_ops_n = g_state_n = 0;
    g_phase = SO_CLEARING;
}

static void enter(int host) {
    static PlacementPose poses[RS_SO_MAX];
    static uint64_t entities[RS_SO_MAX];
    uint64_t now = sceKernelGetProcessTime();
    g_host = host, g_slot = online_slot(), g_session = online_session_id();
    g_next_id = (uint32_t)(now >> 16); // ponytail: a rejoin restarts past the old ids unless ~15 objects a second were placed
    g_rev = host, g_state_n = g_live_n = g_desired_n = g_ops_n = g_retire_n = 0, g_seq = 0;
    memset(g_last_seq, 0, sizeof(g_last_seq));
    memset(&g_rx, 0, sizeof(g_rx));
    strncpy(g_state_map, host ? placements_map() : "", sizeof(g_state_map) - 1);
    g_state_map[sizeof(g_state_map) - 1] = 0;
    int n = placements_take_spawned(poses, entities, RS_SO_MAX);
    for (int i = 0; i < n; i++) {
        SoObject o = {((uint32_t)(g_slot + 1) << 24) | (++g_next_id & 0xffffff), poses[i].hash, {0}, {0}};
        memcpy(o.position, poses[i].position, sizeof(o.position));
        memcpy(o.rotation, poses[i].rotation, sizeof(o.rotation));
        if (!host || !valid(&o)) {
            retire(entities[i]);
            continue;
        }
        g_state[g_state_n++] = o;
        g_live[g_live_n++] = (SoLive){o.id, entities[i], now, 0, o};
    }
    g_state_sent_us = g_ops_sent_us = 0;
    g_phase = SO_ACTIVE;
    build_desired();
    rs_log("OrbiSkate: [+%lu ms] session objects: session %u joined as %s (slot %d) on '%s': %d of our object(s) %s", elapsed_ms(),
           g_session, host ? "host" : "guest", g_slot, placements_map(), n, host ? "shared" : "put away until we leave");
}

void session_objects_tick(void) {
    int want = cfg_enabled("mp_objects") && cfg_enabled("local_placements") && placements_live_sync() &&
               online_state() == ONLINE_IN_SESSION && online_is_host() >= 0;
    int host = want && online_is_host() == 1;
    uint64_t now = sceKernelGetProcessTime();
    int cleared = 0;
    lock();
    if (g_phase == SO_ACTIVE && (!want || online_session_id() != g_session || host != g_host))
        leave(!want ? "not in a session" : host != g_host ? "host changed" : "another session");
    if (g_phase == SO_CLEARING && !g_retire_n) {
        g_phase = SO_IDLE;
        cleared = 1;
    }
    if (g_phase == SO_IDLE && want && !cleared)
        enter(host);
    if (g_phase == SO_ACTIVE) {
        if (g_host) {
            const char *map = placements_map();
            if (*map && strcmp(map, g_state_map) != 0) { // the host travelled: the session's objects stayed behind
                rs_log("OrbiSkate: [+%lu ms] session objects: host now on '%s', %d object(s) of '%s' dropped", elapsed_ms(), map,
                       g_state_n, g_state_map);
                strncpy(g_state_map, map, sizeof(g_state_map) - 1);
                g_state_n = 0;
                g_rev++;
                g_state_sent_us = 0;
            }
            for (int s = 0; s < RS_SO_SLOTS; s++)
                if (!online_peer_present(s))
                    g_last_seq[s] = 0; // a new player in that slot starts at edit 1
            if (now - g_state_sent_us >= RS_SO_STATE_US)
                send_state();
        } else if (now - g_ops_sent_us >= RS_SO_RESEND_US) {
            for (int i = 0, sent = 0; i < g_ops_n && sent < 8; i++)
                if (!g_ops[i].ack_rev)
                    send_op(&g_ops[i]), sent++;
            g_ops_sent_us = now;
        }
        build_desired(); // the map may have changed under us
    }
    if (g_phase != SO_IDLE && now - g_status_us >= RS_SO_STATUS_US) {
        g_status_us = now;
        rs_log("OrbiSkate: session objects: %s, rev %u, %d listed on '%s', %d wanted here, %d in the world, %d edit(s) waiting, "
               "%d to remove",
               g_phase == SO_CLEARING ? "leaving" : g_host ? "host" : "guest", g_rev, g_state_n, g_state_map, g_desired_n,
               g_live_n, g_ops_n, g_retire_n);
    }
    unlock();
    if (cleared)
        placements_restore_again();
}

void session_objects_server_tick(uint64_t manager, int ready) {
    static uint64_t doomed[64];
    lock();
    int fresh = manager != g_manager || (ready && !g_was_ready); // another level: its entities went with the old one
    g_manager = manager, g_was_ready = ready;
    if (g_phase == SO_IDLE) {
        unlock();
        return;
    }
    if (fresh && (g_live_n || g_retire_n)) {
        rs_log("OrbiSkate: [+%lu ms] session objects: new level, %d spawned object(s) gone with the old one", elapsed_ms(),
               g_live_n + g_retire_n);
        g_live_n = g_retire_n = 0;
    }
    int n = 0;
    while (g_retire_n && n < 64)
        doomed[n++] = g_retire[--g_retire_n];
    uint64_t now = sceKernelGetProcessTime();
    for (int i = 0; g_phase == SO_ACTIVE && i < g_live_n && n < 64;) {
        const SoObject *want = find(g_desired, g_desired_n, g_live[i].id);
        int failed = !g_live[i].entity;
        if ((want && !failed && same(want, &g_live[i].applied)) || (failed && now < g_live[i].retry_us)) {
            i++;
            continue;
        }
        if (!failed)
            doomed[n++] = g_live[i].entity; // gone from the list, or moved: a moved one is created again below
        g_live[i] = g_live[--g_live_n];
    }
    if (n) {
        unlock();
        int done = placements_delete(manager, doomed, n);
        if (done < 0) { // the table changed under the read: those go again next tick
            lock();
            if (g_manager == manager)
                for (int i = 0; i < n; i++)
                    retire(doomed[i]);
            unlock();
            return;
        }
        rs_log("OrbiSkate: [+%lu ms] session objects: deleted %d of %d object(s) from the world", elapsed_ms(), done, n);
        return;
    }
    const SoObject *next = NULL;
    for (int i = 0; g_phase == SO_ACTIVE && ready && i < g_desired_n && !next; i++)
        if (!find_live(g_desired[i].id))
            next = &g_desired[i];
    if (!next) {
        unlock();
        return;
    }
    SoObject o = *next;
    unlock();
    PlacementPose pose = {o.hash, {o.position[0], o.position[1], o.position[2]},
                          {o.rotation[0], o.rotation[1], o.rotation[2], o.rotation[3]}};
    uint64_t entity = placements_create(manager, &pose);
    lock();
    if (g_phase == SO_ACTIVE && g_manager == manager && !find_live(o.id) && g_live_n < RS_SO_MAX)
        g_live[g_live_n++] = (SoLive){o.id, entity, sceKernelGetProcessTime(), entity ? 0 : now + RS_SO_RETRY_US, o};
    else
        retire(entity); // the session went meanwhile
    unlock();
    rs_log("OrbiSkate: [+%lu ms] session objects: object 0x%08x (item 0x%08x) %s, entity 0x%llx", elapsed_ms(), o.id, o.hash,
           entity ? "created" : "NOT created (retried in 5 s)", (unsigned long long)entity);
}
#else
int session_objects_owns_world(void) { return 0; }
void session_objects_local_applied(uint64_t entity, const PlacementPose *pose) { (void)entity, (void)pose; }
void session_objects_local_live(const uint64_t *live, int count, uint64_t read_us) { (void)live, (void)count, (void)read_us; }
void session_objects_tick(void) {}
void session_objects_server_tick(uint64_t manager, int ready) { (void)manager, (void)ready; }
void session_objects_receive(int slot, const uint8_t *data, size_t len) { (void)slot, (void)data, (void)len; }
#endif
