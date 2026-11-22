// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Public repository of the files the plugin needs besides the .prx (icon, challenge catalog): interverti/orbiskate-assets.
#define RS_ASSETS_URL "https://git.lbxmb.fr/interverti/orbiskate-assets/raw/branch/main"
// The plugin's own update channel: a release kept on the fixed tag `update`, whose assets the release workflow replaces at
// every version, so these URLs never move. Its updates.txt names the build of a version's own release, where it is frozen.
#define RS_UPDATE_CHANNEL_URL "https://git.lbxmb.fr/interverti/orbiskate/releases/download/update"

#include <stddef.h>
#include <stdint.h>

// Our own SceNet pool and SceHttp context (also used by features/online). Created on first call; < 0 on failure.
int32_t rs_net_pool(void);
int32_t rs_http_context(void);

int rs_download(const char *url, const char *path); // at most 8 MiB
int rs_download_max(const char *url, const char *path, uint64_t max); // the same, at most `max` bytes
// One JSON / form request, reply in out: the HTTP status, 0 on a transport failure (core/download.c). Off the game thread.
int rs_http(int method, const char *url, const char *content_type, const char *body, const char *bearer, char *out,
            size_t cap, uint32_t timeout_us);

// HTTP status of the last rs_download (0 if the request never got one): 404 means the file is not published yet.
int rs_download_status(void);
