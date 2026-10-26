// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"

#include "plugin/logo.h"

#include <orbis/Net.h>

// The notification icon, built into the plugin (assets/orbiskate_icon.png, 256 x 256). ShellUI fetches a toast's icon itself
// and only from an http(s) URL (a /data path shows a plain blue square), so the plugin serves it on the loopback:
// http://127.0.0.1:RS_LOGO_PORT/orbiskate.png, one GET per connection, for as long as the game runs.
__asm__(".section .rodata\n.balign 16\n.global rs_logo_png\n.hidden rs_logo_png\nrs_logo_png:\n.incbin \"assets/orbiskate_icon.png\"\n"
        ".global rs_logo_png_end\n.hidden rs_logo_png_end\nrs_logo_png_end:\n.previous\n");
extern const unsigned char rs_logo_png[], rs_logo_png_end[];

typedef struct {
    uint8_t len, family;
    uint16_t port; // network order
    uint32_t addr; // network order
    char zero[8];
} logo_sockaddr_in;

static int32_t s_listen = -1;

static void send_all(int32_t sock, const void *data, size_t len) {
    const char *p = (const char *)data;
    while (len) {
        int32_t n = sceNetSend(sock, p, len, 0);
        if (n <= 0)
            return;
        p += n, len -= (size_t)n;
    }
}

static void *logo_thread(void *arg) {
    (void)arg;
    for (unsigned served = 0;;) {
        int32_t c = sceNetAccept(s_listen, NULL, NULL);
        if (c < 0) {
            rs_log("OrbiSkate: logo: accept -> 0x%x, server stopped", (unsigned)c);
            return NULL;
        }
        char req[512];
        sceNetRecv(c, req, sizeof(req), 0); // the request itself does not matter: there is one file
        const size_t size = (size_t)(rs_logo_png_end - rs_logo_png);
        char head[160];
        int n = snprintf(head, sizeof(head),
                         "HTTP/1.1 200 OK\r\nContent-Type: image/png\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n", size);
        send_all(c, head, (size_t)n);
        send_all(c, rs_logo_png, size);
        sceNetSocketClose(c);
        if (served++ < 4)
            rs_log("OrbiSkate: logo: icon served (%zu B)", size);
    }
}

int logo_start(void) {
    int32_t s = sceNetSocket("orbiskate_logo", ORBIS_NET_AF_INET, ORBIS_NET_SOCK_STREAM, 0);
    // 0.0.0.0, not 127.0.0.1: the app's SceNet refused a bind to a specific address (run 2026-10-25 17:12:
    // SCE_NET_ERROR_EACCES, 0x8041010d). A listener on INADDR_ANY still answers on 127.0.0.1, which is the URL ShellUI gets.
    logo_sockaddr_in at = {.len = sizeof(at), .family = ORBIS_NET_AF_INET, .port = sceNetHtons(RS_LOGO_PORT), .addr = 0};
    int32_t bind_rc = s < 0 ? s : sceNetBind(s, (const OrbisNetSockaddr *)&at, sizeof(at));
    int32_t rc = bind_rc < 0 ? bind_rc : sceNetListen(s, 4);
    s_listen = s;
    if (rc < 0 || !rs_thread_start(logo_thread, NULL, 16 * 1024, "orbiskate_logo")) {
        rs_log("OrbiSkate: logo: cannot serve the icon on port %d (socket 0x%x, bind 0x%x, listen 0x%x)", RS_LOGO_PORT,
               (unsigned)s, (unsigned)bind_rc, (unsigned)rc);
        if (s >= 0)
            sceNetSocketClose(s);
        s_listen = -1;
        return 0;
    }
    rs_log("OrbiSkate: logo: serving the icon on port %d", RS_LOGO_PORT);
    return 1;
}

int logo_ready(void) { return s_listen >= 0; }
