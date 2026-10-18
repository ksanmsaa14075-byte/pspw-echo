// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Public repository of the files the plugin needs besides the .prx (icon, challenge catalog): interverti/orbiskate-assets.
#define RS_ASSETS_URL "https://git.lbxmb.fr/interverti/orbiskate-assets/raw/branch/main"

int rs_download(const char *url, const char *path);

extern volatile int g_download_active; // 1 while rs_download runs
