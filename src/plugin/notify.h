// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// A toast with the OrbiSkate logo. sceKernelSendNotificationRequest only queues it (the system shows each one about 5 s,
// in order), so it can be called from any thread, including the plugin's own.
void rs_notify(const char *message);
