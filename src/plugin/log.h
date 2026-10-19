// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Log to klog and append to /data/OrbiSkate/orbiskate.log (defined in core/log.c).
void rs_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
// Deletes the previous run's log file, first thing at plugin start (defined in core/log.c).
void rs_log_reset(void);

// Starts a detached plugin thread at the normal FIFO priority (explicit scheduling, not the creator's, the game's main
// thread) (defined in core/log.c).
int rs_thread_start(void *(*fn)(void *), void *arg, unsigned long stack, const char *name);
