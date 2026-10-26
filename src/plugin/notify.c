// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"

#include "plugin/logo.h"
#include "plugin/notify.h"

// A toast with the OrbiSkate icon. Only queues it (the system shows each one about 5 s, in order), so the plugin's own
// threads can call it: the update check announces a new build from its thread, long after the boot toasts.
void rs_notify(const char *message) {
    static OrbisNotificationRequest req; // 3 KiB: not on the stack
    memset(&req, 0, sizeof(req));
    req.type = NotificationRequest;
    req.targetId = -1;
    req.useIconImageUri = 1;
    strncpy(req.message, message, sizeof(req.message) - 1);
    strncpy(req.iconUri, logo_ready() ? RS_LOGO_URI : RS_LOGO_FALLBACK_URI, sizeof(req.iconUri) - 1);
    const int rc = sceKernelSendNotificationRequest(0, &req, sizeof(req), 0);
    rs_log("OrbiSkate: notification rc=%d icon %s", rc, req.iconUri);
}
