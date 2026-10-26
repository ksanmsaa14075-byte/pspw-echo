// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Public repository of the files the plugin needs besides the .prx (icon, challenge catalog): interverti/orbiskate-assets.
#define RS_ASSETS_URL "https://git.lbxmb.fr/interverti/orbiskate-assets/raw/branch/main"
// The plugin's own update channel: a release kept on the fixed tag `update`, whose assets the release workflow replaces at
// every version, so these URLs never move. Its updates.txt names the build of a version's own release, where it is frozen.
#define RS_UPDATE_CHANNEL_URL "https://git.lbxmb.fr/interverti/orbiskate/releases/download/update"

#include <stdint.h>

// Our own SceNet pool and SceHttp context (also used by features/online). Created on first call; < 0 on failure.
int32_t rs_net_pool(void);
int32_t rs_http_context(void);

int rs_download(const char *url, const char *path);

// HTTP status of the last rs_download (0 if the request never got one): 404 means the file is not published yet.
int rs_download_status(void);
