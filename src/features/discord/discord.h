// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Discord status (ReSkate Extension/Boot/discord_presence): the map and the session on the player's Discord profile.
// ReSkate writes to the Discord app's local pipe; a PS4 has none, so this goes to Discord's servers instead: the console
// is linked once with a code (OAuth2 device flow, Social SDK scope sdk.social_layer_presence), then keeps a "headless
// session" up (POST /users/@me/headless-sessions). Contacts discord.com only, and only once the player linked it.
enum {
    DISCORD_UNLINKED = 0,
    DISCORD_LINKING, // the code is shown, waiting for the player to approve it on discord.com/activate
    DISCORD_LINKED,
};

int discord_start(void);  // plugin_load: own thread, HTTP only, no game call. Returns 1 if the thread started.
void discord_tick(void);  // game thread (client tick): what to show, read from the travel and online state
int discord_state(void);
const char *discord_link_code(void); // the code to type, NULL when none is shown
const char *discord_status_text(void);
void discord_request_link(void);
void discord_request_unlink(void);
void discord_quit(void); // menu: clears the status (if any), then closes the game
