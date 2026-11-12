// SPDX-License-Identifier: GPL-3.0-or-later
// Launcher log: /data/OrbiSkate/launcher/launcher.log (appended, truncated at 256 KiB at start).
#pragma once
namespace applog {
void init();
void line(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
} // namespace applog
