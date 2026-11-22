// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// OrbiSkate backend (backend/): HTTP API behind Nginx Proxy Manager (TLS), UDP relay straight on the node.
#define RS_ONLINE_URL "https://api.orbiskate.interverti.fr"
#define RS_ONLINE_RELAY_HOST "api.orbiskate.interverti.fr"
#define RS_ONLINE_RELAY_PORT 7777
// Device token (made by pairing, see online_request_pairing), kept here. Not the PSN account: the plugin never contacts PSN.
#define RS_ONLINE_TOKEN_FILE RS_LOG_DIR "/online.token"

// Nothing online runs at boot. The net thread (saved token check, pairing, sessions, relay socket) starts on the first
// online_request_*; with no token, a create or join first shows the pairing code and runs once the console is paired.
int online_start(void); // starts the thread now (same as the first request)

enum { ONLINE_OFFLINE, ONLINE_LOGGED_IN, ONLINE_JOINING, ONLINE_IN_SESSION, ONLINE_PAIRING, ONLINE_CONNECTING };
// The menu's Online switch is cfg "online": off, requests are refused and the net thread leaves any session and stays offline.

// Pairing: the console shows a 6-character code, the player types it on the website while logged in. Valid while
// online_state() == ONLINE_PAIRING (about 10 minutes), then ONLINE_LOGGED_IN (paired) or ONLINE_OFFLINE (expired).
int online_request_pairing(void);      // 0 unless offline
const char *online_pairing_code(void); // NULL outside ONLINE_PAIRING
#define ONLINE_BROADCAST 0xff

// Everything below is safe to call from the game thread: requests only queue work for the net thread (latest wins), and
// sends and receives never block. Follow a request with online_state() / online_slot().
int online_request_create(const char *name, int capacity, const char *map, const char *password); // 0 if refused
int online_request_join(uint32_t session_id, const char *password);
int online_request_join_code(const char *code, const char *password); // POST /v1/sessions/join-by-code
void online_request_leave(void);

// Session catalog (GET /v1/sessions): online_request_list() asks the net thread for it, online_sessions() copies the last one.
typedef struct {
    uint32_t id;
    char name[49], map[65], host[33];
    char destination[65]; // the host's current travel destination id (online_request_map), "" until it says
    int players, capacity, locked;
    char code[8];     // the 6-character join code (online_request_join_code)
    uint32_t host_id; // the host's account id (favorites)
    char names[256];  // the players' account names, comma-joined, host first ("alice,bob")
} OnlineSession;
#define ONLINE_LIST_MAX 16
void online_request_list(void);
int online_sessions(OnlineSession *out, int max, int *refreshing); // count copied; *refreshing: a request is under way

int online_state(void);
int online_slot(void);            // our slot, -1 outside a session
uint32_t online_session_id(void); // 0 outside a session
int online_peer_present(int slot);

// Datagrams of up to 1492 bytes, relayed to a slot or to everyone else (ONLINE_BROADCAST). Unreliable, unordered.
int online_send(int dst_slot, const void *data, size_t len);
// Next received datagram: its length (0: none), sender slot in *src_slot.
int online_recv(int *src_slot, void *buf, size_t cap);

// Session page. online_current(): the session we are in (0 outside one). online_members(): its players, refreshed on
// online_request_members() and when the relay says someone joined or left. Kick and close are for the host only.
typedef struct {
    int slot;
    char name[33];
    int host, connected;
    char tag[16]; // "" or "creator" (content creator badge)
    char tag_color[8]; // "RRGGBB" custom badge colour of a creator, "" for the default
    uint32_t account_id;
} OnlineMember;
#define ONLINE_MEMBERS_MAX 32
int online_current(OnlineSession *out);
void online_request_members(void);
int online_members(OnlineMember *out, int max);
// Per-slot lookups from the members (kept fresh by the relay's join / leave events, no menu needed). Thread-safe: they copy
// into the caller's buffer (cap >= 1) and return the length written. A slot not known yet gives "" (name) / 0 (label).
// online_slot_name: the account name. online_slot_label: "HOST" for the host (wins), else "CONTENT CREATOR" if tag is
// "creator", else "PLAYER"; 0 and "" when the slot is not a known member.
int online_slot_name(int slot, char *out, size_t cap);
int online_slot_label(int slot, char *out, size_t cap);
// The creator's custom badge colour (0xRRGGBB) of the slot: 1 if set, else 0 (*rgb untouched). Label priority is
// HOST > CONTENT CREATOR > FRIEND (the member's account is a friend with status friends) > PLAYER.
int online_slot_color(int slot, uint32_t *rgb);
void online_request_kick(int slot);
void online_request_close(void);
// Bans (host only): ban = kick + the player cannot come back; online_bans() is refreshed on online_request_bans() and after
// a ban / unban.
typedef struct {
    uint32_t account_id;
    char name[33];
} OnlineBan;
#define ONLINE_BANS_MAX 16
void online_request_ban(int slot);
void online_request_unban(uint32_t account_id);
void online_request_bans(void);
int online_bans(OnlineBan *out, int max);
// Favorite hosts (GET /v1/favorites, refreshed with the session list).
#define ONLINE_FAV_MAX 32
int online_favorite(uint32_t host_id);
void online_request_favorite(uint32_t host_id, int on);
// The map the host is on (host only): POST /v1/sessions/{id}/map, then online_current().destination; guests are told
// by the relay (EVENT 5) and read it back with the members. online_is_host(): 1 host, 0 guest, -1 not known yet.
void online_request_map(const char *destination, const char *name);
// The host's enabled mods (host only): POST /v1/sessions/{id}/mods {mods: json}, json a JSON array [{"id":..,"version":..}]
// of Thunderstore characters only (session_mods.c builds it). Guests are told by the relay (EVENT 6) and read it back
// with the members: online_session_mods() copies the array as the server has it ("" when it has none, cap >= 1) and
// returns its length. Any thread.
void online_request_mods(const char *json);
int online_session_mods(char *out, size_t cap);
int online_is_host(void);
const char *online_account_name(void); // the linked account's name, "" until the backend said (not a PSN name)
const char *online_ended(void);      // why the last session ended (kicked, closed), NULL in a session or if left on purpose
const char *online_last_error(void); // server error code of the last failed join / create / host action ("wrong_password"...)

// Friends (GET /v1/friends, fetched on session join and on online_request_friends()). Add, remove, accept, decline and cancel
// are queued for the net thread; the list is refreshed after each. add on an incoming request accepts it, remove on an
// incoming one declines it (on an outgoing one, cancels it).
enum { ONLINE_FRIEND_YES, ONLINE_FRIEND_INCOMING, ONLINE_FRIEND_OUTGOING };
typedef struct {
    uint32_t id;
    char name[33];
    int status; // ONLINE_FRIEND_*
} OnlineFriend;
#define ONLINE_FRIENDS_MAX 32
void online_request_friends(void);
int online_friends(OnlineFriend *out, int max);
int online_is_friend(uint32_t account_id); // 1 only for status friends
void online_request_friend_add(uint32_t account_id);
void online_request_friend_remove(uint32_t account_id);
// Invites: online_request_invite(friend's account id) invites them to the current session (POST /v1/sessions/{id}/invite; the
// error, if any, is in online_last_error(): not_member, not_friend, already_in, rate_limited...). The net thread polls
// GET /v1/invites every ~8 s while linked, shows a toast for each and keeps the last ones, newest first.
typedef struct {
    uint32_t id, session_id;
    char from[33];
    char session[49];
} OnlineInvite;
#define ONLINE_INVITES_MAX 4
void online_request_invite(uint32_t account_id);
int online_recent_invites(OnlineInvite *out, int max);
// Own badge (content creators): online_my_tag() fills tag (cap 16: "creator" or ""), color (cap 8: "RRGGBB" or ""), hidden and
// returns 1 if the account is a creator. online_request_my_tag(color, hidden): POST /v1/me/tag; color "" = default.
int online_my_tag(char *tag, char *color, int *hidden);
void online_request_my_tag(const char *color, int hidden);
