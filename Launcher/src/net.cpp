// SPDX-License-Identifier: GPL-3.0-or-later
#include "net.h"
#include "config.h"

// Http.h declares these two with no parameters, which C++ reads as "takes nothing"; real prototypes below.
#define sceHttpSetAutoRedirect hdr_sceHttpSetAutoRedirect
#define sceHttpSetRecvTimeOut hdr_sceHttpSetRecvTimeOut
#include <orbis/Http.h>
#include <orbis/Net.h>
#include <orbis/Ssl.h>
#include <orbis/Sysmodule.h>
#undef sceHttpSetAutoRedirect
#undef sceHttpSetRecvTimeOut
extern "C" {
int32_t sceHttpSetAutoRedirect(int32_t id, int32_t enable);
int32_t sceHttpSetRecvTimeOut(int32_t id, uint32_t usec);
}

#include <stdio.h>
#include <vector>

namespace net {

static int g_http = 0;
static bool g_verify = true;

void set_verify_tls(bool on) { g_verify = on; }

static int32_t accept_any(int32_t, uint32_t, void *const[], int32_t, void *) { return 1; }

static std::string hex(const char *what, int32_t code) {
    char b[96];
    snprintf(b, sizeof b, "%s: 0x%08X", what, (unsigned)code);
    return b;
}

bool init(std::string &err) {
    if (g_http > 0)
        return true;
    if (sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_NET) < 0 ||
        sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_HTTP) < 0 ||
        sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_SSL) < 0) {
        err = "Cannot load the network modules.";
        return false;
    }
    sceNetInit();
    int pool = sceNetPoolCreate("orbiskate", 16 * 1024, 0);
    if (pool < 0) { err = hex("sceNetPoolCreate", pool); return false; }
    int ssl = sceSslInit(304 * 1024);
    if (ssl < 0) { err = hex("sceSslInit", ssl); return false; }
    int http = sceHttpInit(pool, ssl, 1024 * 1024);
    if (http < 0) { err = hex("sceHttpInit", http); return false; }
    g_http = http;
    return true;
}

bool get(const std::string &url, std::string *mem, const std::string &file, const Cancel &cancel,
         const Progress &prog, std::string &err, const char *range) {
    if (g_http <= 0) {
        err = "Network not initialised.";
        return false;
    }
    bool ok = false;
    int tpl = sceHttpCreateTemplate(g_http, USER_AGENT, ORBIS_HTTP_VERSION_1_1, 1);
    int conn = -1, req = -1;
    FILE *out = nullptr;
    if (tpl < 0) {
        err = hex("sceHttpCreateTemplate", tpl);
        return false;
    }
    if (!g_verify)
        sceHttpsSetSslCallback(tpl, accept_any, nullptr);
    sceHttpSetAutoRedirect(tpl, 1);
    sceHttpSetRecvTimeOut(tpl, 30u * 1000 * 1000);
    conn = sceHttpCreateConnectionWithURL(tpl, url.c_str(), true);
    if (conn < 0) {
        err = hex("connect", conn);
        goto done;
    }
    req = sceHttpCreateRequestWithURL(conn, ORBIS_METHOD_GET, url.c_str(), 0);
    if (req < 0) {
        err = hex("request", req);
        goto done;
    }
    if (range)
        sceHttpAddRequestHeader(req, "Range", range, 0);
    {
        int r = sceHttpSendRequest(req, nullptr, 0);
        if (r < 0) {
            err = hex(g_verify ? "send (TLS check on; see Settings)" : "send", r);
            goto done;
        }
        int32_t status = 0;
        sceHttpGetStatusCode(req, &status);
        if (status != (range ? 206 : 200)) {
            char b[48];
            snprintf(b, sizeof b, "HTTP %d", (int)status);
            err = b;
            goto done;
        }
        int ltype = 0;
        size_t total = 0;
        sceHttpGetResponseContentLength(req, &ltype, &total);
        if (!file.empty()) {
            out = fopen(file.c_str(), "wb");
            if (!out) {
                err = "Cannot write " + file;
                goto done;
            }
        } else if (mem) {
            mem->clear();
        }
        std::vector<char> buf_v(64 * 1024); // per call: icon fetches run beside jobs
        char *buf = buf_v.data();
        size_t got = 0;
        for (;;) {
            if (cancel) {
                err = "Cancelled.";
                goto done;
            }
            int n = sceHttpReadData(req, buf, (int)buf_v.size());
            if (n < 0) {
                err = hex("read", n);
                goto done;
            }
            if (n == 0)
                break;
            if (out) {
                if (fwrite(buf, 1, n, out) != (size_t)n) {
                    err = "Disk write failed.";
                    goto done;
                }
            } else if (mem) {
                mem->append(buf, n);
            }
            got += n;
            if (prog)
                prog("Downloading " + std::to_string(got >> 10) + " KB", total ? (float)got / (float)total : -1.0f);
        }
        ok = true;
    }
done:
    if (out)
        fclose(out);
    if (!ok && !file.empty())
        remove(file.c_str());
    if (req >= 0) sceHttpDeleteRequest(req);
    if (conn >= 0) sceHttpDeleteConnection(conn);
    sceHttpDeleteTemplate(tpl);
    return ok;
}

// POST `body` (application/octet-stream) and read the answer into `reply` (used by the Thunderstore profile service).
bool post(const std::string &url, const std::string &body, std::string &reply, const Cancel &cancel, std::string &err) {
    if (g_http <= 0) {
        err = "Network not initialised.";
        return false;
    }
    bool ok = false;
    int tpl = sceHttpCreateTemplate(g_http, USER_AGENT, ORBIS_HTTP_VERSION_1_1, 1);
    int conn = -1, req = -1;
    if (tpl < 0) {
        err = hex("sceHttpCreateTemplate", tpl);
        return false;
    }
    if (!g_verify)
        sceHttpsSetSslCallback(tpl, accept_any, nullptr);
    sceHttpSetAutoRedirect(tpl, 1);
    sceHttpSetRecvTimeOut(tpl, 30u * 1000 * 1000);
    conn = sceHttpCreateConnectionWithURL(tpl, url.c_str(), true);
    if (conn < 0) {
        err = hex("connect", conn);
        goto done;
    }
    req = sceHttpCreateRequestWithURL(conn, ORBIS_METHOD_POST, url.c_str(), body.size());
    if (req < 0) {
        err = hex("request", req);
        goto done;
    }
    sceHttpAddRequestHeader(req, "Content-Type", "application/octet-stream", 0);
    {
        int r = sceHttpSendRequest(req, body.data(), body.size());
        if (r < 0) {
            err = hex("send", r);
            goto done;
        }
        int32_t status = 0;
        sceHttpGetStatusCode(req, &status);
        if (status < 200 || status >= 300) {
            err = "HTTP " + std::to_string(status);
            goto done;
        }
        reply.clear();
        static char buf[16 * 1024];
        for (;;) {
            if (cancel) {
                err = "Cancelled.";
                goto done;
            }
            int n = sceHttpReadData(req, buf, sizeof buf);
            if (n < 0) {
                err = hex("read", n);
                goto done;
            }
            if (n == 0)
                break;
            reply.append(buf, n);
        }
        ok = true;
    }
done:
    if (req >= 0) sceHttpDeleteRequest(req);
    if (conn >= 0) sceHttpDeleteConnection(conn);
    sceHttpDeleteTemplate(tpl);
    return ok;
}

} // namespace net
