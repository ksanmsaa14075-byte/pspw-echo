// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// OrbiSkate backend (backend/): HTTP API behind Nginx Proxy Manager (TLS), UDP relay straight on the node.
#define RS_ONLINE_URL "https://api.orbiskate.interverti.fr"
#define RS_ONLINE_RELAY_HOST "api.orbiskate.interverti.fr"
#define RS_ONLINE_RELAY_PORT 7777
// Device account (name and password made on first run), kept here. Not the PSN account: the plugin never contacts PSN.
#define RS_ONLINE_ACCOUNT_FILE RS_LOG_DIR "/online.acc"

// Starts the online thread: registers or logs in the device account, then pings the relay. Returns 0 if the thread
// could not be created. The login token stays in the thread's memory until the game transport needs it.
int online_start(void);
