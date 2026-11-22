// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"

#include <stdbool.h> // orbis/Http.h uses bool

#include <orbis/Http.h>
#include <orbis/Net.h>
#include <orbis/Ssl.h>

#define RS_DOWNLOAD_MAX (8u * 1024u * 1024u)
#define RS_DOWNLOAD_TIMEOUT_US (5u * 1000000u)

// Our own net pool, SSL and HTTP contexts: the game keeps its own. Created once, never freed.
static int32_t s_pool = -1;

int32_t rs_net_pool(void) {
    rs_http_context();
    return s_pool;
}

int32_t rs_http_context(void) {
    static int32_t s_http = -1;
    if (s_http >= 0)
        return s_http;
    int32_t pool = s_pool = sceNetPoolCreate("orbiskate_net", 16 * 1024, 0);
    int32_t ssl = pool >= 0 ? sceSslInit(256 * 1024) : -1;
    s_http = ssl >= 0 ? sceHttpInit(pool, ssl, 256 * 1024) : -1;
    if (s_http < 0)
        rs_log("OrbiSkate: download: HTTP init failed (pool 0x%x, ssl 0x%x, http 0x%x)", pool, ssl, s_http);
    return s_http;
}

// One download at a time: the save thread fetches the catalogs and the update thread fetches the manifest and the new
// plugin, and they share the read buffer below and one SceHttp context. The winner is the only one touching either.
static volatile int s_busy;
// HTTP status of the last download (0 when the request never got one): the caller tells a 404, meaning the file is not
// published yet, from a network failure.
static volatile int s_last_status;
static void download_lock(void) {
    while (__sync_lock_test_and_set(&s_busy, 1))
        sceKernelUsleep(1000);
}

// Downloads `url` to `path` (through `path`.part, renamed on success). Off the game thread only: it blocks up to a few
// timeouts. Returns 1 on success; on any failure the existing file is left as is.
int rs_download(const char *url, const char *path) { return rs_download_max(url, path, RS_DOWNLOAD_MAX); }

int rs_download_max(const char *url, const char *path, uint64_t max) {
    rs_log("OrbiSkate: download %s: start", url);
    download_lock();
    s_last_status = 0;
    int32_t http = rs_http_context();
    if (http < 0) {
        __sync_lock_release(&s_busy);
        return 0;
    }
    char part[160];
    snprintf(part, sizeof(part), "%s.part", path);
    int32_t tmpl = sceHttpCreateTemplate(http, "OrbiSkate", ORBIS_HTTP_VERSION_1_1, 1);
    int32_t conn = -1, req = -1, status = 0, fd = -1;
    uint64_t total = 0;
    int ok = 0;
    if (tmpl < 0)
        goto done;
    sceHttpSetResolveTimeOut(tmpl, RS_DOWNLOAD_TIMEOUT_US);
    sceHttpSetConnectTimeOut(tmpl, RS_DOWNLOAD_TIMEOUT_US);
    sceHttpSetSendTimeOut(tmpl, RS_DOWNLOAD_TIMEOUT_US);
    // orbis/Http.h declares it without parameters; the libSceHttp export takes (id, usec) like the other setters.
    ((int32_t (*)(int32_t, uint32_t))sceHttpSetRecvTimeOut)(tmpl, RS_DOWNLOAD_TIMEOUT_US);
    // A release asset is a redirect to the file on some storage backends, and the update is downloaded from there.
    ((int32_t (*)(int32_t, int32_t))sceHttpSetAutoRedirect)(tmpl, 1);
    conn = sceHttpCreateConnectionWithURL(tmpl, url, true);
    req = conn >= 0 ? sceHttpCreateRequestWithURL(conn, ORBIS_METHOD_GET, url, 0) : -1;
    if (req < 0 || sceHttpSendRequest(req, NULL, 0) < 0 || sceHttpGetStatusCode(req, &status) < 0 || status != 200)
        goto done;
    fd = sceKernelOpen(part, RS_O_WRONLY | RS_O_CREAT | RS_O_TRUNC, 0666);
    if (fd < 0)
        goto done;
    static uint8_t buf[16 * 1024]; // one caller at a time (the save thread)
    for (;;) {
        int32_t n = sceHttpReadData(req, buf, sizeof(buf));
        if (n == 0) {
            ok = total > 0;
            break;
        }
        if (n < 0 || (total += (uint64_t)n) > max || (int64_t)sceKernelWrite(fd, buf, (size_t)n) != n)
            break;
    }
done:
    if (fd >= 0) {
        // The update downloads the plugin over itself: what is written here has to be on the card before the rename, or a
        // console switched off later could load half a file. One flush per download is nothing next to the transfer.
        if (ok)
            sceKernelFsync(fd);
        sceKernelClose(fd);
    }
    if (ok)
        ok = sceKernelRename(part, path) == 0;
    else if (fd >= 0)
        sceKernelUnlink(part);
    if (req >= 0)
        sceHttpDeleteRequest(req);
    if (conn >= 0)
        sceHttpDeleteConnection(conn);
    if (tmpl >= 0)
        sceHttpDeleteTemplate(tmpl);
    s_last_status = status;
    __sync_lock_release(&s_busy);
    rs_log("OrbiSkate: download %s: %s (HTTP %d, %lu bytes)", url, ok ? "saved" : "FAILED, local copy kept", status,
           (unsigned long)total);
    return ok;
}

int rs_download_status(void) { return s_last_status; }

// One request with a body in memory, for the JSON APIs (features/online, features/discord). Off the game thread only.
// method: 0 GET, 1 POST, 2 DELETE. content_type and bearer may be NULL. Returns the HTTP status (0 on a transport
// failure); the reply body is in out (NUL-terminated, cut at cap - 1).
int rs_http(int method, const char *url, const char *content_type, const char *body, const char *bearer, char *out,
            size_t cap, uint32_t timeout_us) {
    out[0] = 0;
    int32_t http = rs_http_context();
    if (http < 0)
        return 0;
    int32_t tmpl = sceHttpCreateTemplate(http, "OrbiSkate", ORBIS_HTTP_VERSION_1_1, 1);
    int32_t conn = -1, req = -1, status = 0;
    size_t blen = body ? strlen(body) : 0, total = 0;
    if (tmpl < 0)
        return 0;
    sceHttpSetResolveTimeOut(tmpl, timeout_us);
    sceHttpSetConnectTimeOut(tmpl, timeout_us);
    sceHttpSetSendTimeOut(tmpl, timeout_us);
    ((int32_t (*)(int32_t, uint32_t))sceHttpSetRecvTimeOut)(tmpl, timeout_us); // see rs_download
    conn = sceHttpCreateConnectionWithURL(tmpl, url, true);
    req = conn >= 0 ? sceHttpCreateRequestWithURL(conn, method == 2 ? ORBIS_METHOD_DELETE : method ? ORBIS_METHOD_POST : ORBIS_METHOD_GET, url, blen) : -1;
    if (req >= 0) {
        char auth[288];
        if (content_type)
            sceHttpAddRequestHeader(req, "Content-Type", content_type, 0);
        if (bearer) {
            snprintf(auth, sizeof(auth), "Bearer %s", bearer);
            sceHttpAddRequestHeader(req, "Authorization", auth, 0);
        }
        if (sceHttpSendRequest(req, body, blen) < 0 || sceHttpGetStatusCode(req, &status) < 0)
            status = 0;
        for (; status && total < cap - 1;) {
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
