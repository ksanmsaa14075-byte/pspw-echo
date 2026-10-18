// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"

#include <stdbool.h> // orbis/Http.h uses bool

#include <orbis/Http.h>
#include <orbis/Net.h>
#include <orbis/Ssl.h>

#define RS_DOWNLOAD_MAX (8u * 1024u * 1024u)
#define RS_DOWNLOAD_TIMEOUT_US (5u * 1000000u)

// Our own net pool, SSL and HTTP contexts: the game keeps its own. Created once, never freed.
static int32_t http_context(void) {
    static int32_t s_http = -1;
    if (s_http >= 0)
        return s_http;
    int32_t pool = sceNetPoolCreate("orbiskate_net", 16 * 1024, 0);
    int32_t ssl = pool >= 0 ? sceSslInit(256 * 1024) : -1;
    s_http = ssl >= 0 ? sceHttpInit(pool, ssl, 256 * 1024) : -1;
    if (s_http < 0)
        rs_log("OrbiSkate: download: HTTP init failed (pool 0x%x, ssl 0x%x, http 0x%x)", pool, ssl, s_http);
    return s_http;
}

// Downloads `url` to `path` (through `path`.part, renamed on success). Off the game thread only: it blocks up to a few
// timeouts. Returns 1 on success; on any failure the existing file is left as is.
volatile int g_download_active; // read by the heartbeat (runtime/diagnostics.c)

int rs_download(const char *url, const char *path) {
    rs_log("OrbiSkate: download %s: start", url);
    g_download_active = 1;
    int32_t http = http_context();
    if (http < 0) {
        g_download_active = 0;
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
        if (n < 0 || (total += (uint64_t)n) > RS_DOWNLOAD_MAX || (int64_t)sceKernelWrite(fd, buf, (size_t)n) != n)
            break;
    }
done:
    if (fd >= 0)
        sceKernelClose(fd);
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
    g_download_active = 0;
    rs_log("OrbiSkate: download %s: %s (HTTP %d, %lu bytes)", url, ok ? "saved" : "FAILED, local copy kept", status,
           (unsigned long)total);
    return ok;
}
