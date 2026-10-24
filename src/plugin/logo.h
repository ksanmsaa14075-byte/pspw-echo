// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// The notification icon, built into the plugin and served on the loopback (ShellUI only takes an http(s) icon URL).
#define RS_LOGO_PORT 47821
#define RS_LOGO_URI "http://127.0.0.1:47821/orbiskate.png"
int logo_start(void); // 1 once 127.0.0.1:RS_LOGO_PORT serves the icon
