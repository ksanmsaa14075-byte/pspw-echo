// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"
#include "plugin/notify.h"

#include <stdbool.h> // orbis/Http.h uses bool

#include <orbis/Http.h>
#include <orbis/Net.h>

#define ONLINE_TIMEOUT_US (5u * 1000000u)
// FreeBSD socket option numbers (SceNet uses the same): SOL_SOCKET, SO_RCVTIMEO (microseconds in SceNet).
#define RS_SOL_SOCKET 0xffff
#define RS_SO_RCVTIMEO 0x1006
#define RS_SO_NBIO 0x1200 // non-blocking: the 1.29 console log showed sceNetRecvfrom blocking past a SO_RCVTIMEO of 1 s

typedef struct {
    uint8_t len, family;
    uint16_t port; // network order
    uint32_t addr; // network order
    char zero[8];
} rs_sockaddr_in;

static char s_token[64];
static char s_account[33]; // the linked account's name (GET /v1/me, device poll), "" until known
static void cmd_lock(void);
static void cmd_unlock(void);
static char s_my_tag[16], s_my_color[8]; // GET /v1/me: "creator" or "", its colour "RRGGBB" or ""
static int s_my_hidden;

// First `"key":"value"` of a flat JSON reply, copied to out. The backend never escapes the fields read here.
static int json_str(const char *json, const char *key, char *out, size_t cap) {
    char pat[40];
    snprintf(pat, sizeof(pat), "\"%s\":\"", key);
    const char *p = strstr(json, pat);
    if (!p)
        return 0;
    p += strlen(pat);
    const char *e = strchr(p, '"');
    if (!e || (size_t)(e - p) >= cap)
        return 0;
    memcpy(out, p, (size_t)(e - p));
    out[e - p] = 0;
    return 1;
}

// One JSON request. Returns the HTTP status (0 on a transport failure); the reply body is in out (NUL-terminated).
// post: 0 GET, 1 POST (JSON body), 2 DELETE.
static int http_json(int post, const char *path, const char *body, const char *token, char *out, size_t cap) {
    char url[160];
    snprintf(url, sizeof(url), "%s%s", RS_ONLINE_URL, path);
    return rs_http(post, url, post == 1 ? "application/json" : NULL, body, token, out, cap, ONLINE_TIMEOUT_US);
}

// The device token (never a password) is all the console keeps: made by pairing, see online_request_pairing().
static void load_token(void) {
    char buf[sizeof(s_token)] = {0};
    int32_t fd = sceKernelOpen(RS_ONLINE_TOKEN_FILE, 0, 0);
    s_token[0] = 0;
    if (fd < 0)
        return;
    sceKernelRead(fd, buf, sizeof(buf) - 1);
    sceKernelClose(fd);
    for (char *p = buf; *p; p++)
        if (*p <= ' ') {
            *p = 0;
            break;
        }
    snprintf(s_token, sizeof(s_token), "%s", buf);
}

// An empty token truncates the file: that is how a token the server dropped is forgotten.
static void save_token(const char *token) {
    int32_t fd = sceKernelOpen(RS_ONLINE_TOKEN_FILE, RS_O_WRONLY | RS_O_CREAT | RS_O_TRUNC, 0600);
    if (fd < 0)
        return;
    sceKernelWrite(fd, token, strlen(token));
    sceKernelClose(fd);
}

// Asks the server whether the token still works. 1 yes, 0 no (token forgotten), -1 server unreachable (token kept).
static int validate_token(void) {
    static char reply[384];
    if (!s_token[0])
        return 0;
    int st = http_json(0, "/v1/me", NULL, s_token, reply, sizeof(reply));
    rs_log("OrbiSkate: online: token check -> HTTP %d", st);
    if (st == 200) {
        if (!json_str(reply, "name", s_account, sizeof(s_account)))
            s_account[0] = 0;
        cmd_lock();
        s_my_tag[0] = s_my_color[0] = 0;
        json_str(reply, "tag", s_my_tag, sizeof(s_my_tag));
        json_str(reply, "tag_color", s_my_color, sizeof(s_my_color));
        s_my_hidden = strstr(reply, "\"tag_hidden\":true") != NULL;
        cmd_unlock();
        return 1;
    }
    if (st != 401)
        return -1;
    s_token[0] = 0;
    s_account[0] = 0;
    save_token("");
    return 0;
}

// Resolves `host` (name or dotted quad) to a network-order IPv4 address. Same call as the game's own name lookup
// (notes/re/boot_ea_block.md: StartNtoa(rid, host, &out, 0, 5, 1)); logged step by step because it blocks.
static int resolve(const char *host, uint32_t *addr) {
    OrbisNetInAddr ip = {0};
    if (sceNetInetPton(ORBIS_NET_AF_INET, host, &ip) == 1) {
        *addr = ip.s_addr;
        return 1;
    }
    int32_t pool = rs_net_pool();
    int32_t rid = pool >= 0 ? sceNetResolverCreate("orbiskate", pool, 0) : -1;
    rs_log("OrbiSkate: online: resolve %s (pool %d, resolver %d)", host, pool, rid);
    int32_t rc = rid >= 0 ? sceNetResolverStartNtoa(rid, host, &ip, 0, 5, 1) : -1;
    if (rid >= 0)
        sceNetResolverDestroy(rid);
    rs_log("OrbiSkate: online: resolve %s -> 0x%x ip 0x%08x", host, (unsigned)rc, (unsigned)ip.s_addr);
    *addr = ip.s_addr;
    return rc >= 0;
}

// Relay datagram, see backend/relay.go: [0] 0xA5 [1] type [2] source slot [3] destination slot [4..7] peer id (LE).
#define RELAY_MAGIC 0xa5
enum { R_HELLO = 1, R_ACK, R_DATA, R_KEEPALIVE, R_BYE, R_PING, R_EVENT };
#define RELAY_MAX 1500
#define RELAY_KEEPALIVE_US (5u * 1000000u)
#define RELAY_LOST_US (15u * 1000000u)

static int b64url_decode(const char *s, uint8_t *out, size_t cap) {
    uint32_t acc = 0;
    int bits = 0;
    size_t n = 0;
    for (; *s; s++) {
        int v;
        if (*s >= 'A' && *s <= 'Z') v = *s - 'A';
        else if (*s >= 'a' && *s <= 'z') v = *s - 'a' + 26;
        else if (*s >= '0' && *s <= '9') v = *s - '0' + 52;
        else if (*s == '-') v = 62;
        else if (*s == '_') v = 63;
        else return -1;
        acc = (acc << 6) | (uint32_t)v;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            if (n >= cap)
                return -1;
            out[n++] = (uint8_t)(acc >> bits);
        }
    }
    return (int)n;
}

// Receive with our own timeout: the socket is non-blocking (SO_RCVTIMEO did not stop a blocked sceNetRecvfrom on the console).
static int32_t recv_wait(int32_t sock, void *buf, size_t cap, uint32_t timeout_ms) {
    uint64_t end = sceKernelGetProcessTime() + (uint64_t)timeout_ms * 1000u;
    for (;;) {
        int32_t n = sceNetRecvfrom(sock, buf, cap, 0, NULL, NULL);
        if (n > 0 || sceKernelGetProcessTime() >= end)
            return n > 0 ? n : 0;
        sceKernelUsleep(5 * 1000);
    }
}

static void relay_header(uint8_t *h, int type, int dst, uint32_t peer) {
    h[0] = RELAY_MAGIC;
    h[1] = (uint8_t)type;
    h[2] = 0;
    h[3] = (uint8_t)dst;
    memcpy(h + 4, &peer, 4); // x86-64: little endian
}

// ---- state shared with the game thread -------------------------------------------------------------------------

static volatile int s_state = ONLINE_OFFLINE;
static volatile int s_slot = -1;
static volatile uint32_t s_session;
static volatile int s_sock = -1;
static uint32_t s_peer_id;
static OrbisNetSockaddr s_to_raw;
static uint8_t s_present[32]; // bit per slot, written by the net thread only

// Commands from the game thread: latest wins, taken by the net thread.
static struct {
    int kind; // 0 none, 1 create, 2 join, 3 leave, 4 kick (id = slot), 5 close, 6 join by code (name = code), 7 ban (id = slot),
              // 8 unban (id = account), 9 favorite (id = host), 10 unfavorite
    char name[49], map[129], pass[65];
    int capacity;
    uint32_t id;
} s_cmd;
static volatile int s_cmd_lock;
static void cmd_lock(void) { while (__sync_lock_test_and_set(&s_cmd_lock, 1)) sceKernelUsleep(50); }
static void cmd_unlock(void) { __sync_lock_release(&s_cmd_lock); }

// Packets received: single producer (net thread), single consumer (the game thread).
#define RING_SIZE 64
static struct {
    uint16_t len;
    uint8_t slot, data[RELAY_MAX];
} s_ring[RING_SIZE];
static volatile uint32_t s_ring_head, s_ring_tail;

static volatile int s_pair_req;
static char s_code[8];

// Session page: the session we are in, its players, why the last one ended or the last request failed (see the end of the file).
static OnlineSession s_current;
static int s_member_count; // defined with s_members below
static volatile int s_members_req;
static const char *volatile s_ended;
static char s_error[32];
static void fetch_members(void);
static void host_command(int kind, uint32_t slot);
static void post_map(void);
static void fetch_favorites(void);
static void fetch_bans(void);
static volatile int s_bans_req;
// The host's map to publish: its own slot, so a create / leave / kick in s_cmd is never overwritten by it.
static struct {
    char destination[65], name[65];
} s_map;
static volatile int s_map_req;
// The host's enabled mods: session.mods as the server has it (a JSON array, "" when it has none), and ours to publish.
#define RS_MODS_JSON 2304
static char s_host_mods[RS_MODS_JSON], s_mods_out[RS_MODS_JSON];
static volatile int s_mods_req;
static void post_mods(void);
static void take_mods(const char *session);

int online_state(void) { return s_state; }
static void *online_thread(void *arg);
// The net thread starts on the first request (nothing online runs at boot: offline stays offline). Game thread only.
static void ensure_thread(void) {
    static volatile int started;
    if (cfg_enabled("online") && __sync_bool_compare_and_swap(&started, 0, 1) && !rs_thread_start(online_thread, NULL, 192 * 1024, "orbiskate_online"))
        rs_log("OrbiSkate: online: cannot start the net thread");
}

int online_request_pairing(void) {
    if (!cfg_enabled("online"))
        return 0;
    ensure_thread();
    if (s_state != ONLINE_OFFLINE)
        return 0;
    s_pair_req = 1;
    return 1;
}
const char *online_pairing_code(void) { return s_state == ONLINE_PAIRING && s_code[0] ? s_code : NULL; }
int online_slot(void) { return s_state == ONLINE_IN_SESSION ? s_slot : -1; }
uint32_t online_session_id(void) { return s_state == ONLINE_IN_SESSION ? s_session : 0; }
int online_peer_present(int slot) {
    return slot >= 0 && slot < 256 && s_state == ONLINE_IN_SESSION && (s_present[slot >> 3] >> (slot & 7) & 1);
}

static int json_safe(const char *s) {
    for (; *s; s++)
        if (*s == '"' || *s == '\\' || (unsigned char)*s < 0x20)
            return 0;
    return 1;
}

int online_request_create(const char *name, int capacity, const char *map, const char *password) {
    if (!name || !*name || !json_safe(name) || strlen(name) > 48 || capacity < 2 || capacity > 250)
        return 0;
    if (!cfg_enabled("online")) // switched off in the menu: offline, no sessions
        return 0;
    map = map ? map : "";
    password = password ? password : "";
    if (!json_safe(map) || strlen(map) > 128 || !json_safe(password) || strlen(password) > 64)
        return 0;
    ensure_thread();
    cmd_lock();
    s_cmd.kind = 1;
    s_cmd.capacity = capacity;
    snprintf(s_cmd.name, sizeof(s_cmd.name), "%s", name);
    snprintf(s_cmd.map, sizeof(s_cmd.map), "%s", map);
    snprintf(s_cmd.pass, sizeof(s_cmd.pass), "%s", password);
    cmd_unlock();
    return 1;
}

int online_request_join(uint32_t id, const char *password) {
    password = password ? password : "";
    if (!cfg_enabled("online") || !json_safe(password) || strlen(password) > 64)
        return 0;
    ensure_thread();
    cmd_lock();
    s_cmd.kind = 2;
    s_cmd.id = id;
    snprintf(s_cmd.pass, sizeof(s_cmd.pass), "%s", password);
    cmd_unlock();
    return 1;
}

// Join by the 6-character code of a session (any case; the backend finds it whether or not it is listed).
int online_request_join_code(const char *code, const char *password) {
    password = password ? password : "";
    if (!cfg_enabled("online") || !code || !*code || strlen(code) > 8 || !json_safe(code) || !json_safe(password) || strlen(password) > 64)
        return 0;
    ensure_thread();
    cmd_lock();
    s_cmd.kind = 6;
    snprintf(s_cmd.name, sizeof(s_cmd.name), "%s", code);
    snprintf(s_cmd.pass, sizeof(s_cmd.pass), "%s", password);
    cmd_unlock();
    return 1;
}

void online_request_leave(void) {
    cmd_lock();
    s_cmd.kind = 3;
    cmd_unlock();
}

// Sends from any thread. UDP sendto on the net thread's socket; dst is a slot or ONLINE_BROADCAST.
int online_send(int dst, const void *data, size_t len) {
    int sock = s_sock;
    if (s_state != ONLINE_IN_SESSION || sock < 0 || len == 0 || len > RELAY_MAX - 8)
        return 0;
    uint8_t pkt[RELAY_MAX];
    relay_header(pkt, R_DATA, dst, s_peer_id);
    memcpy(pkt + 8, data, len);
    return sceNetSendto(sock, pkt, len + 8, 0, &s_to_raw, sizeof(rs_sockaddr_in)) == (int32_t)(len + 8);
}

// Next received packet, or 0 if none. Game thread only.
int online_recv(int *src_slot, void *buf, size_t cap) {
    if (s_ring_tail == s_ring_head)
        return 0;
    uint32_t i = s_ring_tail % RING_SIZE;
    int n = s_ring[i].len;
    if ((size_t)n > cap) {
        s_ring_tail++;
        return 0;
    }
    *src_slot = s_ring[i].slot;
    memcpy(buf, s_ring[i].data, (size_t)n);
    __sync_synchronize();
    s_ring_tail++;
    return n;
}

// ---- net thread ------------------------------------------------------------------------------------------------

static char s_reply[16384]; // a full session list (16 entries), 32 favorites, or 32 members and the host's mods

// 401 means the token is gone (expired, revoked): forget it and go back offline, the player pairs again.
static int api_call(int post, const char *path, const char *body) {
    int st = http_json(post, path, body, s_token, s_reply, sizeof(s_reply));
    if (st == 401) {
        s_token[0] = 0;
        save_token("");
        s_state = ONLINE_OFFLINE;
        rs_log("OrbiSkate: online: token rejected, pair the console again");
    }
    return st;
}

static int json_num(const char *json, const char *key, long *out) {
    char pat[40];
    snprintf(pat, sizeof(pat), "\"%s\":", key);
    const char *p = strstr(json, pat);
    if (!p)
        return 0;
    *out = strtol(p + strlen(pat), NULL, 10);
    return 1;
}

static void relay_close(void) {
    int sock = s_sock;
    if (sock >= 0) {
        uint8_t bye[8];
        relay_header(bye, R_BYE, 0, s_peer_id);
        sceNetSendto(sock, bye, sizeof(bye), 0, &s_to_raw, sizeof(rs_sockaddr_in));
        s_state = ONLINE_LOGGED_IN;
        s_sock = -1;
        sceNetSocketClose(sock);
    }
    memset(s_present, 0, sizeof(s_present));
    s_ring_tail = s_ring_head;
    s_slot = -1;
    s_session = 0;
}

// pump()'s relay clocks; relay_open zeroes them: a new session starts its own silence clock
static uint64_t s_last_rx, s_last_ka;

// The reply of create / join holds the relay address and ticket: open the socket and say hello until acked.
static int relay_open(const char *reply) {
    s_last_rx = s_last_ka = 0;
    const char *relay = strstr(reply, "\"relay\":{");
    const char *session = strstr(reply, "\"session\":{");
    char host[96], ticket_b64[64];
    uint8_t hello[8 + 29];
    long port = 0, slot = 0, sid = 0, sid2 = 0;
    uint32_t addr;
    if (!relay || !session || !json_str(relay, "host", host, sizeof(host)) || !json_num(relay, "port", &port) ||
        !json_str(relay, "ticket", ticket_b64, sizeof(ticket_b64)) || !json_num(session, "id", &sid) ||
        !json_num(reply, "slot", &slot) || b64url_decode(ticket_b64, hello + 8, 29) != 29) {
        rs_log("OrbiSkate: online: unreadable session reply");
        return 0;
    }
    if (!resolve(host, &addr)) {
        rs_log("OrbiSkate: online: cannot resolve relay %s", host);
        return 0;
    }
    int32_t sock = sceNetSocket("orbiskate_relay", ORBIS_NET_AF_INET, ORBIS_NET_SOCK_DGRAM, 0);
    rs_log("OrbiSkate: online: relay socket %d", sock);
    if (sock < 0)
        return 0;
    int32_t nbio = 1;
    int32_t rc_nbio = sceNetSetsockopt(sock, RS_SOL_SOCKET, RS_SO_NBIO, &nbio, sizeof(nbio));
    rs_log("OrbiSkate: online: non-blocking socket -> 0x%x", (unsigned)rc_nbio);
    rs_sockaddr_in to = {.len = sizeof(to), .family = ORBIS_NET_AF_INET, .port = sceNetHtons((uint16_t)port), .addr = addr};
    memcpy(&s_to_raw, &to, sizeof(to));
    relay_header(hello, R_HELLO, 0, 0);
    for (int attempt = 0; attempt < 5; attempt++) {
        uint8_t ack[64];
        int32_t sent = sceNetSendto(sock, hello, sizeof(hello), 0, &s_to_raw, sizeof(to));
        int32_t n = recv_wait(sock, ack, sizeof(ack), 1000);
        rs_log("OrbiSkate: online: hello %d: sent %d, received %d", attempt + 1, sent, n);
        if (n >= 8 && ack[0] == RELAY_MAGIC && ack[1] == R_ACK) {
            memcpy(&s_peer_id, ack + 4, 4);
            s_slot = ack[2];
            s_session = (uint32_t)sid;
            s_sock = sock;
            cmd_lock();
            memset(&s_current, 0, sizeof(s_current));
            s_member_count = 0; // the last session's members (and host flag) until fetch_members
            s_current.id = (uint32_t)sid;
            json_str(session, "name", s_current.name, sizeof(s_current.name));
            json_str(session, "map", s_current.map, sizeof(s_current.map));
            json_str(session, "host", s_current.host, sizeof(s_current.host));
            json_str(session, "destination", s_current.destination, sizeof(s_current.destination));
            json_str(session, "code", s_current.code, sizeof(s_current.code));
            if (json_num(session, "host_id", &sid2))
                s_current.host_id = (uint32_t)sid2;
            s_current.capacity = ack[3];
            s_current.locked = strstr(session, "\"locked\":true") != NULL;
            take_mods(session);
            cmd_unlock();
            s_ended = NULL;
            s_members_req = 1;
            s_state = ONLINE_IN_SESSION;
            rs_log("OrbiSkate: online: session %ld slot %ld (capacity %d), relay %s:%ld", sid, slot, ack[3], host, port);
            return 1;
        }
    }
    sceNetSocketClose(sock);
    rs_log("OrbiSkate: online: relay %s:%ld did not ack", host, port);
    return 0;
}

// Token check with the state the menu shows meanwhile. 1: logged in.
static int connect_backend(void) {
    s_state = ONLINE_CONNECTING;
    int ok = validate_token() == 1;
    s_state = ok ? ONLINE_LOGGED_IN : ONLINE_OFFLINE;
    return ok;
}

static void leave_session(void) {
    uint32_t sid = s_session;
    relay_close();
    if (sid) {
        char path[64];
        snprintf(path, sizeof(path), "/v1/sessions/%lu/leave", (unsigned long)sid);
        api_call(1, path, "");
    }
    rs_log("OrbiSkate: online: left session %lu", (unsigned long)sid);
}

// The session catalog: filled by the net thread, copied out under the command lock.
static OnlineSession s_list[ONLINE_LIST_MAX];
static int s_list_count;
static volatile int s_list_req;

void online_request_list(void) {
    if (!cfg_enabled("online"))
        return;
    ensure_thread();
    s_list_req = 1;
}

int online_sessions(OnlineSession *out, int max, int *refreshing) {
    cmd_lock();
    int n = s_list_count < max ? s_list_count : max;
    memcpy(out, s_list, (size_t)n * sizeof(*out));
    cmd_unlock();
    if (refreshing)
        *refreshing = s_list_req;
    return n;
}

// GET /v1/favorites -> {"favorites":[{id (host), name, session_id}]}: flat objects. Only the ids are kept.
static uint32_t s_fav[ONLINE_FAV_MAX];
static int s_fav_count;

static void fetch_favorites(void) {
    uint32_t ids[ONLINE_FAV_MAX];
    int n = 0;
    if (api_call(0, "/v1/favorites", NULL) / 100 != 2)
        return;
    const char *arr = strchr(s_reply, '[');
    for (const char *p = arr ? strchr(arr, '{') : NULL; p && n < ONLINE_FAV_MAX; p = strchr(p + 1, '{')) {
        const char *e = strchr(p, '}');
        char obj[160];
        long v;
        if (!e || (size_t)(e - p) >= sizeof(obj))
            break;
        memcpy(obj, p, (size_t)(e - p)), obj[e - p] = 0;
        if (json_num(obj, "id", &v))
            ids[n++] = (uint32_t)v;
        p = e;
    }
    cmd_lock();
    memcpy(s_fav, ids, (size_t)n * sizeof(ids[0]));
    s_fav_count = n;
    cmd_unlock();
}

int online_favorite(uint32_t host_id) {
    int r = 0;
    cmd_lock();
    for (int i = 0; i < s_fav_count; i++)
        r |= s_fav[i] == host_id;
    cmd_unlock();
    return r;
}

// Favorite taps wait here (not in s_cmd, whose single slot would keep only the last) until the net thread sends them.
#define FAVQ_MAX 8
static struct { uint32_t id; int on; } s_favq[FAVQ_MAX];
static int s_favq_head, s_favq_tail;

// Updated at once for the menu; the next list refresh confirms it with the server's answer.
void online_request_favorite(uint32_t host_id, int on) {
    if (!cfg_enabled("online") || !host_id)
        return;
    ensure_thread();
    cmd_lock();
    int at = -1;
    for (int i = 0; i < s_fav_count; i++)
        if (s_fav[i] == host_id)
            at = i;
    if (on && at < 0 && s_fav_count < ONLINE_FAV_MAX)
        s_fav[s_fav_count++] = host_id;
    else if (!on && at >= 0)
        s_fav[at] = s_fav[--s_fav_count];
    if (((s_favq_tail + 1) % FAVQ_MAX) != s_favq_head) { // full: the tap is dropped, the next refresh shows the truth
        s_favq[s_favq_tail].id = host_id;
        s_favq[s_favq_tail].on = on;
        s_favq_tail = (s_favq_tail + 1) % FAVQ_MAX;
    }
    cmd_unlock();
}

// GET /v1/sessions -> [{id, name, map, capacity, players, locked, host}, ...]: flat objects, no nesting.
static void fetch_list(void) {
    OnlineSession list[ONLINE_LIST_MAX];
    int n = 0;
    int st = api_call(0, "/v1/sessions", NULL);
    if (st / 100 != 2) {
        rs_log("OrbiSkate: online: session list -> HTTP %d", st);
        return;
    }
    for (const char *p = strchr(s_reply, '{'); p && n < ONLINE_LIST_MAX; p = strchr(p, '{')) {
        const char *e = strchr(p, '}');
        char obj[512];
        long v;
        if (!e || (size_t)(e - p) >= sizeof(obj))
            break;
        memcpy(obj, p, (size_t)(e - p)), obj[e - p] = 0;
        OnlineSession *o = &list[n];
        memset(o, 0, sizeof(*o));
        if (!json_num(obj, "id", &v))
            break;
        o->id = (uint32_t)v;
        json_str(obj, "name", o->name, sizeof(o->name));
        json_str(obj, "map", o->map, sizeof(o->map));
        json_str(obj, "host", o->host, sizeof(o->host));
        json_str(obj, "code", o->code, sizeof(o->code));
        json_str(obj, "destination", o->destination, sizeof(o->destination));
        json_str(obj, "names", o->names, sizeof(o->names));
        if (json_num(obj, "host_id", &v))
            o->host_id = (uint32_t)v;
        if (json_num(obj, "players", &v))
            o->players = (int)v;
        if (json_num(obj, "capacity", &v))
            o->capacity = (int)v;
        o->locked = strstr(obj, "\"locked\":true") != NULL;
        n++;
        p = e;
    }
    cmd_lock();
    memcpy(s_list, list, (size_t)n * sizeof(list[0]));
    s_list_count = n;
    cmd_unlock();
    fetch_favorites();
}

static void handle_command(void) {
    cmd_lock();
    struct { int kind, capacity; char name[49], map[129], pass[65]; uint32_t id; } c;
    c.kind = s_cmd.kind;
    c.capacity = s_cmd.capacity;
    c.id = s_cmd.id;
    memcpy(c.name, s_cmd.name, sizeof(c.name));
    memcpy(c.map, s_cmd.map, sizeof(c.map));
    memcpy(c.pass, s_cmd.pass, sizeof(c.pass));
    s_cmd.kind = 0;
    cmd_unlock();
    if (!c.kind)
        return;
    if (c.kind == 3) {
        leave_session();
        return;
    }
    if (c.kind != 1 && c.kind != 2 && c.kind != 6) {
        host_command(c.kind, c.id);
        return;
    }
    if (s_state == ONLINE_OFFLINE && !connect_backend()) { // a failed boot check (server unreachable) is retried here
        rs_log("OrbiSkate: online: not logged in, pair the console first");
        return;
    }
    relay_close(); // one session at a time; the server also drops the old membership
    s_state = ONLINE_JOINING;
    s_error[0] = 0;
    static char body[400], path[64];
    int st;
    if (c.kind == 1) {
        snprintf(body, sizeof(body), "{\"name\":\"%s\",\"capacity\":%d,\"map\":\"%s\",\"password\":\"%s\"}", c.name,
                 c.capacity, c.map, c.pass);
        st = api_call(1, "/v1/sessions", body);
    } else if (c.kind == 6) {
        snprintf(body, sizeof(body), "{\"code\":\"%s\",\"password\":\"%s\"}", c.name, c.pass);
        st = api_call(1, "/v1/sessions/join-by-code", body);
    } else {
        snprintf(path, sizeof(path), "/v1/sessions/%lu/join", (unsigned long)c.id);
        snprintf(body, sizeof(body), "{\"password\":\"%s\"}", c.pass);
        st = api_call(1, path, body);
    }
    rs_log("OrbiSkate: online: %s -> HTTP %d", c.kind == 1 ? "create session" : c.kind == 6 ? "join by code" : "join session", st);
    if (st / 100 != 2 && !json_str(s_reply, "error", s_error, sizeof(s_error)))
        snprintf(s_error, sizeof(s_error), st ? "http_%d" : "unreachable", st);
    if (st / 100 != 2 || !relay_open(s_reply)) {
        if (s_state == ONLINE_JOINING) // a 401 already sent us back to ONLINE_OFFLINE
            s_state = ONLINE_LOGGED_IN;
    }
}

// One poll of the relay socket (100 ms): store DATA, track EVENTs, keep the connection alive, notice a lost relay.
static void pump(void) {
    static uint8_t pkt[RELAY_MAX + 8];
    uint64_t now = sceKernelGetProcessTime();
    if (!s_last_rx || s_state != ONLINE_IN_SESSION)
        s_last_rx = s_last_ka = now;
    int32_t n = recv_wait(s_sock, pkt, sizeof(pkt), 100);
    if (n >= 8 && pkt[0] == RELAY_MAGIC) {
        s_last_rx = now;
        if (pkt[1] == R_DATA && n > 8 && s_ring_head - s_ring_tail < RING_SIZE) {
            uint32_t i = s_ring_head % RING_SIZE;
            s_ring[i].len = (uint16_t)(n - 8);
            s_ring[i].slot = pkt[2];
            s_present[pkt[2] >> 3] |= (uint8_t)(1u << (pkt[2] & 7)); // events are sent once and may be lost: data from a slot proves it is there
            memcpy(s_ring[i].data, pkt + 8, (size_t)(n - 8));
            __sync_synchronize();
            s_ring_head++;
        } else if (pkt[1] == R_EVENT && n >= 10) {
            rs_log("OrbiSkate: online: relay event %s slot %d",
                   pkt[8] == 1 ? "joined" : pkt[8] == 2 ? "left" : pkt[8] == 5 ? "map changed" : pkt[8] == 6 ? "mods changed" : "?", pkt[9]);
            if (pkt[8] == 1)
                s_present[pkt[9] >> 3] |= (uint8_t)(1u << (pkt[9] & 7));
            else if (pkt[8] == 2)
                s_present[pkt[9] >> 3] &= (uint8_t) ~(1u << (pkt[9] & 7));
            if (pkt[8] == 1 || pkt[8] == 2 || pkt[8] == 5 || pkt[8] == 6) // 5, 6: the host's map, mods, read back with the members
                s_members_req = 1;
            if (pkt[8] == 3 || pkt[8] == 4) { // the server already removed us: no leave call
                s_ended = pkt[8] == 3 ? "The host removed you from the session." : "The host closed the session.";
                relay_close();
                return;
            }
        }
    }
    if (now - s_last_ka >= RELAY_KEEPALIVE_US) {
        uint8_t ka[8];
        relay_header(ka, R_KEEPALIVE, 0, s_peer_id);
        sceNetSendto(s_sock, ka, sizeof(ka), 0, &s_to_raw, sizeof(rs_sockaddr_in));
        s_last_ka = now;
    }
    if (now - s_last_rx >= RELAY_LOST_US) {
        rs_log("OrbiSkate: online: relay silent for %u s, session dropped", RELAY_LOST_US / 1000000u);
        s_ended = "Connection to the relay lost.";
        relay_close();
    }
}

static void notify_code(const char *code) {
    static OrbisNotificationRequest req; // 3 KiB: not on the stack
    memset(&req, 0, sizeof(req));
    req.type = NotificationRequest;
    req.targetId = -1;
    snprintf(req.message, sizeof(req.message), "OrbiSkate\nPairing code: %s\napi.orbiskate.interverti.fr", code);
    sceKernelSendNotificationRequest(0, &req, sizeof(req), 0);
}

// Device flow: get a code, show it, poll until the player approves it on the web page. Returns 1 once logged in.
static int pair(void) {
    static char reply[512];
    char secret[64], body[96];
    long interval = 3, expires = 600;
    s_state = ONLINE_PAIRING;
    s_code[0] = 0;
    int st = http_json(1, "/v1/device/code", "{}", NULL, reply, sizeof(reply));
    if (st != 200 || !json_str(reply, "code", s_code, sizeof(s_code)) ||
        !json_str(reply, "device_secret", secret, sizeof(secret))) {
        rs_log("OrbiSkate: online: pairing code request -> HTTP %d", st);
        s_code[0] = 0;
        s_state = ONLINE_OFFLINE;
        return 0;
    }
    json_num(reply, "interval", &interval);
    json_num(reply, "expires_in", &expires);
    interval = interval < 1 ? 1 : interval > 30 ? 30 : interval;
    rs_log("OrbiSkate: online: pairing code %s at https://api.orbiskate.interverti.fr/", s_code);
    notify_code(s_code);
    snprintf(body, sizeof(body), "{\"device_secret\":\"%s\"}", secret);
    uint64_t deadline = sceKernelGetProcessTime() + (uint64_t)expires * 1000000u;
    while (sceKernelGetProcessTime() < deadline && cfg_enabled("online")) { // the menu switch cancels pairing
        sceKernelUsleep((unsigned)interval * 1000000u);
        st = http_json(1, "/v1/device/poll", body, NULL, reply, sizeof(reply));
        if (st == 200 && json_str(reply, "token", s_token, sizeof(s_token))) {
            save_token(s_token);
            if (!json_str(strstr(reply, "\"account\"") ? strstr(reply, "\"account\"") : reply, "name", s_account, sizeof(s_account)))
                s_account[0] = 0;
            s_code[0] = 0;
            s_state = ONLINE_LOGGED_IN;
            rs_log("OrbiSkate: online: paired, logged in");
            return 1;
        }
        if (st == 410) // expired; 202 (pending) and transport errors (0) keep waiting
            break;
    }
    rs_log("OrbiSkate: online: pairing code expired");
    s_code[0] = 0;
    s_state = ONLINE_OFFLINE;
    return 0;
}

static void drain_favorites(void);
static void drain_friends(void);
static void drain_invites(void);
static void poll_invites(void);
static void fetch_friends(void);
static void post_my_tag(void);
static volatile int s_friends_req, s_tag_req;

static void *online_thread(void *arg) {
    // The plugin patches game code while the game boots on its own threads: no network (TLS handshake, DNS, new threads) in
    // that window. Wait for the client tick (the game is running), then a little more; 60 s at most if it never comes.
    for (int i = 0; i < 300 && !g_client; i++)
        sceKernelUsleep(200 * 1000);
    sceKernelUsleep(3 * 1000 * 1000);
    load_token();
    // No token: contact nothing until the player asks to pair (or online_pair_on_boot says to).
    if (!cfg_enabled("online")) {
        // switched off in the menu while the thread waited: the loop below stays offline
    } else if (s_token[0] && connect_backend()) {
        rs_log("OrbiSkate: online: logged in");
    } else if (!s_token[0] && cfg_enabled("online_pair_on_boot"))
        s_pair_req = 1;
    uint64_t selftest_end = 0;
    if (cfg_enabled("online_selftest") && s_state == ONLINE_LOGGED_IN)
        online_request_create("OrbiSkate selftest", 2, "", "");
    for (int off = 0;;) {
        // The menu's Online switch (cfg "online"): off leaves the session, closes the relay socket and drops queued
        // requests; the game keeps playing locally. Back on, the saved token is checked again.
        if (!cfg_enabled("online")) {
            if (!off) {
                off = 1;
                cmd_lock();
                s_cmd.kind = 0;
                cmd_unlock();
                s_pair_req = 0;
                if (s_session)
                    leave_session();
                s_state = ONLINE_OFFLINE;
                rs_log("OrbiSkate: online: switched off in the menu, offline");
            }
            sceKernelUsleep(200 * 1000);
            continue;
        }
        if (off) {
            off = 0;
            rs_log("OrbiSkate: online: switched on in the menu");
            if (s_token[0] && connect_backend())
                rs_log("OrbiSkate: online: logged in");
        }
        if (s_pair_req) {
            s_pair_req = 0;
            if (s_state == ONLINE_OFFLINE)
                pair();
        }
        // A create or join with no token (or a rejected one): show the pairing code first; the request waits and runs once paired.
        if (s_state == ONLINE_OFFLINE && !s_token[0] && (s_cmd.kind == 1 || s_cmd.kind == 2 || s_cmd.kind == 6))
            if (!pair()) { // code expired or server unreachable: drop the request instead of asking again
                cmd_lock();
                s_cmd.kind = 0;
                cmd_unlock();
            }
        handle_command();
        drain_favorites();
        if (s_state == ONLINE_LOGGED_IN || s_state == ONLINE_IN_SESSION) {
            static int was_in_session;
            if (s_state == ONLINE_IN_SESSION && !was_in_session)
                s_friends_req = 1; // fetched on join
            was_in_session = s_state == ONLINE_IN_SESSION;
            drain_friends();
            drain_invites();
            poll_invites();
            if (s_tag_req)
                post_my_tag();
            if (s_friends_req) {
                s_friends_req = 0;
                fetch_friends();
            }
        }
        if (s_list_req) {
            if (s_state == ONLINE_OFFLINE && s_token[0])
                connect_backend();
            if (s_state != ONLINE_OFFLINE && s_state != ONLINE_PAIRING)
                fetch_list();
            s_list_req = 0;
        }
        if (s_state == ONLINE_IN_SESSION && s_map_req)
            post_map();
        if (s_state == ONLINE_IN_SESSION && s_mods_req)
            post_mods();
        if (s_state == ONLINE_IN_SESSION && s_bans_req) {
            s_bans_req = 0;
            fetch_bans();
        }
        if (s_state == ONLINE_IN_SESSION && s_members_req) {
            s_members_req = 0;
            fetch_members();
        }
        if (s_state == ONLINE_IN_SESSION) {
            pump();
            if (cfg_enabled("online_selftest") && !cfg_enabled("mp_sync")) { // mp_sync keeps the room open for the pose test
                if (!selftest_end)
                    selftest_end = sceKernelGetProcessTime() + 4u * 1000000u;
                else if (sceKernelGetProcessTime() > selftest_end) {
                    online_request_leave(); // 4 s in the room: acked, kept alive, then left
                    selftest_end = ~0ull;
                }
            }
        } else {
            sceKernelUsleep(50 * 1000);
        }
    }
    return NULL;
}

int online_start(void) {
    ensure_thread();
    return 1;
}

// ---- session page: players, host actions -----------------------------------------------------------------------

static OnlineMember s_members[ONLINE_MEMBERS_MAX];
static int s_member_count;

void online_request_members(void) { s_members_req = 1; }
void online_request_kick(int slot) {
    if (slot < 0 || slot > 255)
        return;
    cmd_lock();
    s_cmd.kind = 4;
    s_cmd.id = (uint32_t)slot;
    cmd_unlock();
}
void online_request_ban(int slot) {
    if (slot < 0 || slot > 255)
        return;
    cmd_lock();
    s_cmd.kind = 7;
    s_cmd.id = (uint32_t)slot;
    cmd_unlock();
}
void online_request_unban(uint32_t account_id) {
    cmd_lock();
    s_cmd.kind = 8;
    s_cmd.id = account_id;
    cmd_unlock();
}
void online_request_bans(void) { s_bans_req = 1; }

static OnlineBan s_bans[ONLINE_BANS_MAX];
static int s_ban_count;

int online_bans(OnlineBan *out, int max) {
    if (s_state != ONLINE_IN_SESSION)
        return 0;
    cmd_lock();
    int n = s_ban_count < max ? s_ban_count : max;
    memcpy(out, s_bans, (size_t)n * sizeof(*out));
    cmd_unlock();
    return n;
}

// GET /v1/sessions/{id}/bans -> {"bans":[{account_id, name}]} (host only: 403 for a guest leaves the list empty).
static void fetch_bans(void) {
    char path[48];
    OnlineBan rows[ONLINE_BANS_MAX];
    int n = 0;
    snprintf(path, sizeof(path), "/v1/sessions/%lu/bans", (unsigned long)s_session);
    int st = api_call(0, path, NULL);
    if (st == 200) {
        const char *arr = strchr(s_reply, '[');
        for (const char *p = arr ? strchr(arr, '{') : NULL; p && n < ONLINE_BANS_MAX; p = strchr(p + 1, '{')) {
            const char *e = strchr(p, '}');
            char obj[160];
            long v;
            if (!e || (size_t)(e - p) >= sizeof(obj))
                break;
            memcpy(obj, p, (size_t)(e - p)), obj[e - p] = 0;
            if (!json_num(obj, "account_id", &v))
                continue;
            memset(&rows[n], 0, sizeof(rows[n]));
            rows[n].account_id = (uint32_t)v;
            json_str(obj, "name", rows[n].name, sizeof(rows[n].name));
            n++;
            p = e;
        }
    } else if (st / 100 == 2 || st == 403) {
        n = 0;
    } else {
        return; // transport failure: keep the last list
    }
    cmd_lock();
    memcpy(s_bans, rows, (size_t)n * sizeof(rows[0]));
    s_ban_count = n;
    cmd_unlock();
}

void online_request_close(void) {
    cmd_lock();
    s_cmd.kind = 5;
    cmd_unlock();
}

int online_current(OnlineSession *out) {
    if (s_state != ONLINE_IN_SESSION)
        return 0;
    cmd_lock();
    *out = s_current;
    cmd_unlock();
    return 1;
}

int online_members(OnlineMember *out, int max) {
    if (s_state != ONLINE_IN_SESSION)
        return 0;
    cmd_lock();
    int n = s_member_count < max ? s_member_count : max;
    memcpy(out, s_members, (size_t)n * sizeof(*out));
    cmd_unlock();
    return n;
}

static int slot_lookup(int slot, OnlineMember *m) {
    OnlineMember all[ONLINE_MEMBERS_MAX];
    int n = online_members(all, ONLINE_MEMBERS_MAX);
    for (int i = 0; i < n; i++)
        if (all[i].slot == slot) {
            *m = all[i];
            return 1;
        }
    return 0;
}
static int copy_out(char *out, size_t cap, const char *s) {
    if (!out || !cap)
        return 0;
    size_t n = strlen(s);
    if (n >= cap)
        n = cap - 1;
    memcpy(out, s, n), out[n] = 0;
    return (int)n;
}
int online_slot_name(int slot, char *out, size_t cap) {
    OnlineMember m;
    return copy_out(out, cap, slot_lookup(slot, &m) ? m.name : "");
}
int online_slot_label(int slot, char *out, size_t cap) {
    OnlineMember m;
    if (!slot_lookup(slot, &m))
        return copy_out(out, cap, ""), 0;
    return copy_out(out, cap, m.host ? "HOST" : !strcmp(m.tag, "creator") ? "CONTENT CREATOR"
                                  : online_is_friend(m.account_id) ? "FRIEND" : "PLAYER");
}
int online_slot_color(int slot, uint32_t *rgb) {
    OnlineMember m;
    char *end;
    if (!slot_lookup(slot, &m) || strlen(m.tag_color) != 6)
        return 0;
    unsigned long v = strtoul(m.tag_color, &end, 16);
    if (*end)
        return 0;
    *rgb = (uint32_t)v;
    return 1;
}

const char *online_ended(void) { return s_state == ONLINE_IN_SESSION ? NULL : s_ended; }
const char *online_last_error(void) { return s_error[0] ? s_error : NULL; }

// GET /v1/sessions/{id} -> {members: [{slot, name, host, connected}], session: {...}}: flat member objects.
static void fetch_members(void) {
    char path[48];
    snprintf(path, sizeof(path), "/v1/sessions/%lu", (unsigned long)s_session);
    int st = api_call(0, path, NULL);
    if (st == 403 || st == 404) { // the session is gone or we are no longer in it (kick or close event lost)
        rs_log("OrbiSkate: online: session %lu ended on the server (HTTP %d)", (unsigned long)s_session, st);
        s_ended = "The session ended.";
        relay_close();
        return;
    }
    const char *list = strstr(s_reply, "\"members\":[");
    if (st != 200 || !list)
        return;
    OnlineMember rows[ONLINE_MEMBERS_MAX];
    int n = 0;
    long v;
    for (const char *p = strchr(list, '{'); p && n < ONLINE_MEMBERS_MAX; p = strchr(p, '{')) {
        const char *e = strchr(p, '}');
        char obj[280];
        if (!e || (size_t)(e - p) >= sizeof(obj))
            break;
        memcpy(obj, p, (size_t)(e - p)), obj[e - p] = 0;
        if (!json_num(obj, "slot", &v))
            break;
        OnlineMember *m = &rows[n++];
        memset(m, 0, sizeof(*m));
        m->slot = (int)v;
        json_str(obj, "name", m->name, sizeof(m->name));
        json_str(obj, "tag", m->tag, sizeof(m->tag));
        json_str(obj, "tag_color", m->tag_color, sizeof(m->tag_color));
        if (json_num(obj, "id", &v))
            m->account_id = (uint32_t)v;
        m->host = strstr(obj, "\"host\":true") != NULL;
        m->connected = strstr(obj, "\"connected\":true") != NULL;
        if (e[1] == ']') // end of the members array: the session object may follow
            break;
        p = e;
    }
    const char *session = strstr(s_reply, "\"session\":{");
    cmd_lock();
    memcpy(s_members, rows, (size_t)n * sizeof(rows[0]));
    s_member_count = n;
    if (session) { // the host's map: guests follow it (session_map.c)
        json_str(session, "destination", s_current.destination, sizeof(s_current.destination));
        json_str(session, "map", s_current.map, sizeof(s_current.map));
        take_mods(session);
    }
    cmd_unlock();
}

const char *online_account_name(void) { return s_account; }

int online_is_host(void) {
    int slot = online_slot(), host = -1;
    if (slot < 0)
        return -1;
    cmd_lock();
    for (int i = 0; i < s_member_count; i++)
        if (s_members[i].slot == slot)
            host = s_members[i].host;
    cmd_unlock();
    return host;
}

void online_request_map(const char *destination, const char *name) {
    if (!destination || !*destination || !json_safe(destination) || strlen(destination) > 64 || !name || !json_safe(name))
        return;
    cmd_lock();
    snprintf(s_map.destination, sizeof(s_map.destination), "%s", destination);
    snprintf(s_map.name, sizeof(s_map.name), "%s", name);
    cmd_unlock();
    s_map_req = 1;
}

static void post_map(void) {
    char path[64], body[192], dest[65], name[65];
    s_map_req = 0;
    cmd_lock();
    memcpy(dest, s_map.destination, sizeof(dest));
    memcpy(name, s_map.name, sizeof(name));
    cmd_unlock();
    snprintf(path, sizeof(path), "/v1/sessions/%lu/map", (unsigned long)s_session);
    snprintf(body, sizeof(body), "{\"destination\":\"%s\",\"name\":\"%s\"}", dest, name);
    int st = api_call(1, path, body);
    rs_log("OrbiSkate: online: host map %s -> HTTP %d", dest, st);
    if (st / 100 != 2)
        return;
    cmd_lock();
    memcpy(s_current.destination, dest, sizeof(s_current.destination));
    snprintf(s_current.map, sizeof(s_current.map), "%s", name);
    cmd_unlock();
}

// session.mods of a create / join / members reply: the array after "mods" (ModRef has no nested array), "" without one.
// cmd_lock held.
static void take_mods(const char *session) {
    const char *p = strstr(session, "\"mods\":[");
    const char *e = p ? strchr(p, ']') : NULL;
    s_host_mods[0] = 0;
    if (p && e && (size_t)(e - p - 6) < sizeof(s_host_mods)) {
        memcpy(s_host_mods, p + 7, (size_t)(e - p - 6));
        s_host_mods[e - p - 6] = 0;
    }
}

int online_session_mods(char *out, size_t cap) {
    cmd_lock();
    int n = copy_out(out, cap, s_host_mods);
    cmd_unlock();
    return n;
}

void online_request_mods(const char *json) {
    if (!json || json[0] != '[' || strlen(json) >= sizeof(s_mods_out))
        return;
    cmd_lock();
    snprintf(s_mods_out, sizeof(s_mods_out), "%s", json);
    cmd_unlock();
    s_mods_req = 1;
}

static void post_mods(void) {
    static char body[RS_MODS_JSON + 16];
    char path[64];
    s_mods_req = 0;
    cmd_lock();
    snprintf(body, sizeof(body), "{\"mods\":%s}", s_mods_out);
    cmd_unlock();
    snprintf(path, sizeof(path), "/v1/sessions/%lu/mods", (unsigned long)s_session);
    int st = api_call(1, path, body);
    rs_log("OrbiSkate: online: host mods %s -> HTTP %d", body, st);
    if (st / 100 != 2)
        return;
    cmd_lock();
    take_mods(body);
    cmd_unlock();
}

static void drain_favorites(void) {
    for (;;) {
        cmd_lock();
        if (s_favq_head == s_favq_tail) {
            cmd_unlock();
            return;
        }
        const uint32_t id = s_favq[s_favq_head].id;
        const int on = s_favq[s_favq_head].on;
        s_favq_head = (s_favq_head + 1) % FAVQ_MAX;
        cmd_unlock();
        char path[48];
        snprintf(path, sizeof(path), "/v1/favorites/%lu", (unsigned long)id);
        const int st = api_call(on ? 1 : 2, path, on ? "{}" : NULL);
        rs_log("OrbiSkate: online: %s host %lu -> HTTP %d", on ? "favorite" : "unfavorite", (unsigned long)id, st);
    }
}

// ---- friends: cache, queued add / remove / answer, own creator tag ----------------------------------------------

static OnlineFriend s_friends[ONLINE_FRIENDS_MAX];
static int s_friend_count;
#define FRQ_MAX 8
static struct { uint32_t id; int add; } s_frq[FRQ_MAX]; // add 1: POST (request or accept), 0: DELETE (remove, decline, cancel)
static int s_frq_head, s_frq_tail;
static struct { char color[8]; int hidden; } s_tagq;

void online_request_friends(void) {
    if (!cfg_enabled("online"))
        return;
    ensure_thread();
    s_friends_req = 1;
}

int online_friends(OnlineFriend *out, int max) {
    cmd_lock();
    int n = s_friend_count < max ? s_friend_count : max;
    memcpy(out, s_friends, (size_t)n * sizeof(*out));
    cmd_unlock();
    return n;
}

int online_is_friend(uint32_t account_id) {
    int r = 0;
    if (!account_id)
        return 0;
    cmd_lock();
    for (int i = 0; i < s_friend_count; i++)
        r |= s_friends[i].id == account_id && s_friends[i].status == ONLINE_FRIEND_YES;
    cmd_unlock();
    return r;
}

static void friend_request(uint32_t id, int add) {
    if (!cfg_enabled("online") || !id)
        return;
    ensure_thread();
    cmd_lock();
    if (((s_frq_tail + 1) % FRQ_MAX) != s_frq_head) { // full: dropped, the next refresh shows the truth
        s_frq[s_frq_tail].id = id;
        s_frq[s_frq_tail].add = add;
        s_frq_tail = (s_frq_tail + 1) % FRQ_MAX;
    }
    cmd_unlock();
}
void online_request_friend_add(uint32_t account_id) { friend_request(account_id, 1); }
void online_request_friend_remove(uint32_t account_id) { friend_request(account_id, 0); }

// GET /v1/friends -> {"friends":[{id, name, status}]}: flat objects.
static void fetch_friends(void) {
    OnlineFriend rows[ONLINE_FRIENDS_MAX];
    int n = 0;
    if (api_call(0, "/v1/friends", NULL) / 100 != 2)
        return;
    const char *arr = strchr(s_reply, '[');
    for (const char *p = arr ? strchr(arr, '{') : NULL; p && n < ONLINE_FRIENDS_MAX; p = strchr(p + 1, '{')) {
        const char *e = strchr(p, '}');
        char obj[160], st[16];
        long v;
        if (!e || (size_t)(e - p) >= sizeof(obj))
            break;
        memcpy(obj, p, (size_t)(e - p)), obj[e - p] = 0;
        if (json_num(obj, "id", &v)) {
            OnlineFriend *f = &rows[n++];
            memset(f, 0, sizeof(*f));
            f->id = (uint32_t)v;
            json_str(obj, "name", f->name, sizeof(f->name));
            st[0] = 0;
            json_str(obj, "status", st, sizeof(st));
            f->status = !strcmp(st, "incoming") ? ONLINE_FRIEND_INCOMING : !strcmp(st, "outgoing") ? ONLINE_FRIEND_OUTGOING
                                                                                                      : ONLINE_FRIEND_YES;
        }
        p = e;
    }
    cmd_lock();
    memcpy(s_friends, rows, (size_t)n * sizeof(rows[0]));
    s_friend_count = n;
    cmd_unlock();
}

static void drain_friends(void) {
    int any = 0;
    for (;;) {
        cmd_lock();
        if (s_frq_head == s_frq_tail) {
            cmd_unlock();
            break;
        }
        const uint32_t id = s_frq[s_frq_head].id;
        const int add = s_frq[s_frq_head].add;
        s_frq_head = (s_frq_head + 1) % FRQ_MAX;
        cmd_unlock();
        char path[48];
        snprintf(path, sizeof(path), "/v1/friends/%lu", (unsigned long)id);
        const int st = api_call(add ? 1 : 2, path, add ? "{}" : NULL);
        rs_log("OrbiSkate: online: friend %s %lu -> HTTP %d", add ? "add" : "remove", (unsigned long)id, st);
        any = 1;
    }
    if (any)
        s_friends_req = 1;
}

// ---- invites: POST /v1/sessions/{id}/invite, poll GET /v1/invites (each pending invite comes back once) ----------

#define INVQ_MAX 4
static uint32_t s_invq[INVQ_MAX];
static int s_invq_head, s_invq_tail;
static OnlineInvite s_invites[ONLINE_INVITES_MAX]; // newest first
static int s_invite_count;

void online_request_invite(uint32_t account_id) {
    if (!cfg_enabled("online") || !account_id)
        return;
    ensure_thread();
    cmd_lock();
    if (((s_invq_tail + 1) % INVQ_MAX) != s_invq_head) { // full: dropped, tap again
        s_invq[s_invq_tail] = account_id;
        s_invq_tail = (s_invq_tail + 1) % INVQ_MAX;
    }
    cmd_unlock();
}

int online_recent_invites(OnlineInvite *out, int max) {
    cmd_lock();
    int n = s_invite_count < max ? s_invite_count : max;
    memcpy(out, s_invites, (size_t)n * sizeof(*out));
    cmd_unlock();
    return n;
}

static void drain_invites(void) {
    for (;;) {
        cmd_lock();
        if (s_invq_head == s_invq_tail) {
            cmd_unlock();
            return;
        }
        const uint32_t id = s_invq[s_invq_head];
        s_invq_head = (s_invq_head + 1) % INVQ_MAX;
        cmd_unlock();
        if (s_state != ONLINE_IN_SESSION)
            continue;
        char path[64], body[40];
        snprintf(path, sizeof(path), "/v1/sessions/%lu/invite", (unsigned long)s_session);
        snprintf(body, sizeof(body), "{\"account_id\":%lu}", (unsigned long)id);
        const int st = api_call(1, path, body);
        rs_log("OrbiSkate: online: invite %lu -> HTTP %d", (unsigned long)id, st);
        s_error[0] = 0;
        if (st / 100 != 2 && !json_str(s_reply, "error", s_error, sizeof(s_error)))
            snprintf(s_error, sizeof(s_error), st ? "http_%d" : "unreachable", st);
    }
}

#define INVITE_POLL_US 8000000ull
static void poll_invites(void) {
    static uint64_t last;
    const uint64_t now = sceKernelGetProcessTime();
    if (last && now - last < INVITE_POLL_US)
        return;
    last = now;
    if (api_call(0, "/v1/invites", NULL) / 100 != 2)
        return;
    const char *arr = strchr(s_reply, '[');
    int seen = 0;
    for (const char *p = arr ? strchr(arr, '{') : NULL; p && seen < 8; p = strchr(p + 1, '{'), seen++) {
        const char *e = strchr(p, '}');
        char obj[256], text[128];
        long v;
        OnlineInvite inv;
        if (!e || (size_t)(e - p) >= sizeof(obj))
            break;
        memcpy(obj, p, (size_t)(e - p)), obj[e - p] = 0;
        p = e;
        memset(&inv, 0, sizeof(inv));
        if (!json_num(obj, "session_id", &v))
            continue;
        inv.session_id = (uint32_t)v;
        if (json_num(obj, "id", &v))
            inv.id = (uint32_t)v;
        json_str(obj, "from", inv.from, sizeof(inv.from));
        json_str(obj, "session", inv.session, sizeof(inv.session));
        cmd_lock();
        memmove(&s_invites[1], &s_invites[0], (ONLINE_INVITES_MAX - 1) * sizeof(s_invites[0]));
        s_invites[0] = inv;
        if (s_invite_count < ONLINE_INVITES_MAX)
            s_invite_count++;
        cmd_unlock();
        snprintf(text, sizeof(text), "%.32s invited you to %.48s, use the OrbiSkate menu to join", inv.from, inv.session);
        rs_notify(text); // only queues the toast: fine from this thread
        rs_log("OrbiSkate: online: invite %lu from %s to session %lu", (unsigned long)inv.id, inv.from, (unsigned long)inv.session_id);
    }
}

int online_my_tag(char *tag, char *color, int *hidden) {
    cmd_lock();
    if (tag)
        snprintf(tag, 16, "%s", s_my_tag);
    if (color)
        snprintf(color, 8, "%s", s_my_color);
    if (hidden)
        *hidden = s_my_hidden;
    int creator = !strcmp(s_my_tag, "creator");
    cmd_unlock();
    return creator;
}

// color: "RRGGBB" or "" (default). Applied locally at once, the server confirms (403 not_creator rolls back on the next /v1/me).
void online_request_my_tag(const char *color, int hidden) {
    if (!cfg_enabled("online") || !color || (color[0] && strlen(color) != 6))
        return;
    for (const char *c = color; *c; c++)
        if (!((*c >= '0' && *c <= '9') || (*c >= 'a' && *c <= 'f') || (*c >= 'A' && *c <= 'F')))
            return;
    ensure_thread();
    cmd_lock();
    snprintf(s_my_color, sizeof(s_my_color), "%s", color);
    s_my_hidden = hidden != 0;
    snprintf(s_tagq.color, sizeof(s_tagq.color), "%s", color);
    s_tagq.hidden = hidden != 0;
    cmd_unlock();
    s_tag_req = 1;
}

static void post_my_tag(void) {
    char body[64], color[8];
    int hidden;
    s_tag_req = 0;
    cmd_lock();
    memcpy(color, s_tagq.color, sizeof(color));
    hidden = s_tagq.hidden;
    cmd_unlock();
    snprintf(body, sizeof(body), "{\"color\":\"%s\",\"hidden\":%s}", color, hidden ? "true" : "false");
    const int st = api_call(1, "/v1/me/tag", body);
    rs_log("OrbiSkate: online: my tag %s%s -> HTTP %d", color, hidden ? " hidden" : "", st);
    if (st / 100 == 2 && s_state == ONLINE_IN_SESSION)
        s_members_req = 1; // others see the new colour
}

static void host_command(int kind, uint32_t id) {
    char path[64], body[40];
    const char *what;
    int st;
    if (s_state != ONLINE_IN_SESSION)
        return;
    what = kind == 4 ? "kick" : kind == 7 ? "ban" : kind == 8 ? "unban" : "close";
    snprintf(path, sizeof(path), "/v1/sessions/%lu/%s", (unsigned long)s_session, what);
    snprintf(body, sizeof(body), kind == 8 ? "{\"account_id\":%lu}" : "{\"slot\":%lu}", (unsigned long)id);
    st = api_call(1, path, kind == 5 ? "" : body);
    rs_log("OrbiSkate: online: %s %lu -> HTTP %d", what, (unsigned long)id, st);
    s_error[0] = 0;
    if (st / 100 != 2 && !json_str(s_reply, "error", s_error, sizeof(s_error)))
        snprintf(s_error, sizeof(s_error), "http_%d", st);
    if (kind == 5 && st / 100 == 2) {
        s_ended = "You closed the session.";
        relay_close();
    } else {
        s_members_req = 1;
        if (kind == 7 || kind == 8)
            s_bans_req = 1;
    }
}
