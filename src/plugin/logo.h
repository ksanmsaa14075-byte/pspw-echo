// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// The notification icon, built into the plugin and served on the loopback (ShellUI only takes an http(s) icon URL).
#define RS_LOGO_PORT 47821
#define RS_LOGO_URI "http://127.0.0.1:47821/orbiskate.png"
// ShellUI downloads the icon itself: it must be an http(s) URL it can reach (a /data path shows a plain blue square).
// A toast that has to go out before the loopback server is up uses the public one.
#define RS_LOGO_FALLBACK_URI RS_ASSETS_URL "/orbiskate.png"
#include "core/download.h"
int logo_start(void); // 1 once 127.0.0.1:RS_LOGO_PORT serves the icon; not idempotent, call it once
int logo_ready(void); // 1 once logo_start() succeeded
