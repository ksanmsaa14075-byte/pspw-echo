// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"

#include <stdbool.h> // orbis/Http.h uses bool

#include <orbis/Http.h>
#include <orbis/Net.h>

#define ONLINE_TIMEOUT_US (5u * 1000000u)
// FreeBSD socket option numbers (SceNet uses the same): SOL_SOCKET, SO_RCVTIMEO (microseconds in SceNet).
#define RS_SOL_SOCKET 0xffff
#define RS_SO_RCVTIMEO 0x1006

typedef struct {
    uint8_t len, family;
    uint16_t port; // network order
    uint32_t addr; // network order
    char zero[8];
} rs_sockaddr_in;

static char s_token[64];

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
static int http_json(int post, const char *path, const char *body, const char *token, char *out, size_t cap) {
    char url[160];
    snprintf(url, sizeof(url), "%s%s", RS_ONLINE_URL, path);
    out[0] = 0;
    int32_t http = rs_http_context();
    if (http < 0)
        return 0;
    int32_t tmpl = sceHttpCreateTemplate(http, "OrbiSkate", ORBIS_HTTP_VERSION_1_1, 1);
    int32_t conn = -1, req = -1, status = 0;
    size_t blen = body ? strlen(body) : 0, total = 0;
    if (tmpl < 0)
        return 0;
    sceHttpSetResolveTimeOut(tmpl, ONLINE_TIMEOUT_US);
    sceHttpSetConnectTimeOut(tmpl, ONLINE_TIMEOUT_US);
    sceHttpSetSendTimeOut(tmpl, ONLINE_TIMEOUT_US);
    ((int32_t (*)(int32_t, uint32_t))sceHttpSetRecvTimeOut)(tmpl, ONLINE_TIMEOUT_US); // see core/download.c
    conn = sceHttpCreateConnectionWithURL(tmpl, url, true);
    req = conn >= 0 ? sceHttpCreateRequestWithURL(conn, post ? ORBIS_METHOD_POST : ORBIS_METHOD_GET, url, blen) : -1;
    if (req >= 0) {
        char auth[96];
        if (post)
            sceHttpAddRequestHeader(req, "Content-Type", "application/json", 0);
        if (token) {
            snprintf(auth, sizeof(auth), "Bearer %s", token);
            sceHttpAddRequestHeader(req, "Authorization", auth, 0);
        }
        if (sceHttpSendRequest(req, body, blen) < 0 || sceHttpGetStatusCode(req, &status) < 0)
            status = 0;
        for (; status; ) {
            int32_t n = sceHttpReadData(req, out + total, cap - 1 - total);
            if (n <= 0)
                break;
            total += (size_t)n;
        }
        out[total] = 0;
    }
    if (req >= 0)
        sceHttpDeleteRequest(req);
    if (conn >= 0)
        sceHttpDeleteConnection(conn);
    sceHttpDeleteTemplate(tmpl);
    return status;
}

static int random_hex(char *out, size_t bytes) {
    uint8_t raw[16];
    int32_t fd = sceKernelOpen("/dev/urandom", 0, 0);
    if (fd < 0 || bytes > sizeof(raw))
        return 0;
    int ok = (size_t)sceKernelRead(fd, raw, bytes) == bytes;
    sceKernelClose(fd);
    for (size_t i = 0; ok && i < bytes; i++)
        snprintf(out + 2 * i, 3, "%02x", raw[i]);
    return ok;
}

// The device account is "name password" on one line; made once, on the first successful registration.
static int load_account(char *name, char *pass) {
    char buf[128] = {0};
    int32_t fd = sceKernelOpen(RS_ONLINE_ACCOUNT_FILE, 0, 0);
    if (fd < 0)
        return 0;
    sceKernelRead(fd, buf, sizeof(buf) - 1);
    sceKernelClose(fd);
    return sscanf(buf, "%24s %48s", name, pass) == 2;
}

static void save_account(const char *name, const char *pass) {
    char line[96];
    int32_t fd = sceKernelOpen(RS_ONLINE_ACCOUNT_FILE, RS_O_WRONLY | RS_O_CREAT | RS_O_TRUNC, 0600);
    if (fd < 0)
        return;
    int n = snprintf(line, sizeof(line), "%s %s\n", name, pass);
    sceKernelWrite(fd, line, (size_t)n);
    sceKernelClose(fd);
}

static int login(void) {
    static char reply[1024];
    char name[32], pass[64], body[160];
    if (!load_account(name, pass)) {
        char suffix[9], secret[25];
        if (!random_hex(suffix, 4) || !random_hex(secret, 12)) {
            rs_log("OrbiSkate: online: no random source");
            return 0;
        }
        snprintf(name, sizeof(name), "ps4-%s", suffix);
        snprintf(pass, sizeof(pass), "%s", secret);
        snprintf(body, sizeof(body), "{\"name\":\"%s\",\"password\":\"%s\"}", name, pass);
        int st = http_json(1, "/v1/register", body, NULL, reply, sizeof(reply));
        rs_log("OrbiSkate: online: register %s -> HTTP %d", name, st);
        if (st != 201 || !json_str(reply, "token", s_token, sizeof(s_token)))
            return 0;
        save_account(name, pass); // only once the server has it
        return 1;
    }
    snprintf(body, sizeof(body), "{\"name\":\"%s\",\"password\":\"%s\"}", name, pass);
    int st = http_json(1, "/v1/login", body, NULL, reply, sizeof(reply));
    rs_log("OrbiSkate: online: login %s -> HTTP %d", name, st);
    return st == 200 && json_str(reply, "token", s_token, sizeof(s_token));
}

// PING needs no ticket and is echoed by the relay: proves UDP reaches it, and measures the round trip.
static void relay_ping(void) {
    int32_t pool = rs_net_pool();
    OrbisNetInAddr ip = {0};
    int32_t rid = pool >= 0 ? sceNetResolverCreate("orbiskate", pool, 0) : -1;
    if (rid < 0 || sceNetResolverStartNtoa(rid, RS_ONLINE_RELAY_HOST, &ip, 0, 0, 0) < 0) {
        rs_log("OrbiSkate: online: cannot resolve %s", RS_ONLINE_RELAY_HOST);
        if (rid >= 0)
            sceNetResolverDestroy(rid);
        return;
    }
    sceNetResolverDestroy(rid);
    int32_t sock = sceNetSocket("orbiskate_relay", ORBIS_NET_AF_INET, ORBIS_NET_SOCK_DGRAM, 0);
    if (sock < 0) {
        rs_log("OrbiSkate: online: socket 0x%x", sock);
        return;
    }
    int32_t timeout_us = 2 * 1000 * 1000;
    sceNetSetsockopt(sock, RS_SOL_SOCKET, RS_SO_RCVTIMEO, &timeout_us, sizeof(timeout_us));
    rs_sockaddr_in to = {.len = sizeof(to), .family = ORBIS_NET_AF_INET, .port = sceNetHtons(RS_ONLINE_RELAY_PORT), .addr = ip.s_addr};
    uint8_t pkt[12] = {0xa5, 6, 0, 0, 0, 0, 0, 0, 'O', 'S', 'K', 'A'}; // magic, PING, header, payload
    uint8_t echo[32];
    for (int attempt = 1; attempt <= 3; attempt++) {
        uint64_t t0 = sceKernelGetProcessTime();
        sceNetSendto(sock, pkt, sizeof(pkt), 0, (OrbisNetSockaddr *)&to, sizeof(to));
        int32_t n = sceNetRecvfrom(sock, echo, sizeof(echo), 0, NULL, NULL);
        if (n == (int32_t)sizeof(pkt) && echo[0] == 0xa5 && echo[1] == 6) {
            rs_log("OrbiSkate: online: relay ping %lu us", (unsigned long)(sceKernelGetProcessTime() - t0));
            sceNetSocketClose(sock);
            return;
        }
    }
    rs_log("OrbiSkate: online: relay did not answer (UDP %d)", RS_ONLINE_RELAY_PORT);
    sceNetSocketClose(sock);
}

static void *online_thread(void *arg) {
    if (!login()) {
        rs_log("OrbiSkate: online: login failed, staying offline");
        return NULL;
    }
    rs_log("OrbiSkate: online: logged in");
    relay_ping();
    return NULL;
}

int online_start(void) {
    return rs_thread_start(online_thread, NULL, 128 * 1024, "orbiskate_online");
}
