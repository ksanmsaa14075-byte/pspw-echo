// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Log to klog and append to /data/OrbiSkate/orbiskate.log (defined in core/log.c).
void rs_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

// Starts a detached plugin thread at the lowest FIFO priority (explicit scheduling, not the creator's): the game threads
// always run first, so a busy plugin thread never starves one that holds a lock it waits for (defined in core/log.c).
int rs_thread_start(void *(*fn)(void *), void *arg, unsigned long stack, const char *name);
