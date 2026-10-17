// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Log to klog and append to /data/OrbiSkate/orbiskate.log (defined in core/log.c).
void rs_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
