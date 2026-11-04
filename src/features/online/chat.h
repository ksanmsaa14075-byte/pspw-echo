// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <stddef.h>
#include <stdint.h>

// Session chat and log in the bottom-right corner, as ReSkate's (Extension/UI/Overlay/chat_overlay.cpp): the newest lines stay up a
// few seconds and fade, taking no input; a press of the touchpad opens the system keyboard (features/online/ime.c) and the text goes
// to the other players on the relay. Also the session's own lines (joined, players in and out, map, end, errors), ReSkate's server
// lines. Config key `chat`. Wire format: u8 'M', u8 0, u8 name length, the name, then the text, no terminator.
#define RS_CHAT_NAME 24 // characters kept of a sender's name
#define RS_CHAT_TEXT 64 // characters kept of a message (the system keyboard's limit)
#define RS_CHAT_HOLD_US 10000000ull  // a line stays fully lit this long (ReSkate chat_hold)
#define RS_CHAT_FADE_US 1000000ull   // then fades out over this (ReSkate chat_fade)
#define RS_CHAT_MAGIC 'M'           // the datagram's first byte; not 'C', which is the skater's outfit (remote_cosmetics.h)
#define RS_CHAT_COLOUR 0xfff09ba9u  // the session's own lines (ReSkate's muted lavender)

typedef struct {
    char name[RS_CHAT_NAME + 1]; // "" for one of the session's own lines
    char text[RS_CHAT_TEXT + 1];
    uint32_t colour; // RGBA of the sender's name, as the caller's palette gives it
} ChatLine;

// Game thread, every client tick: the session's lines (state changes, players in and out, the map, errors) into the feed.
void chat_tick(void);
// Game thread, from pose_sync_tick's receive loop: one chat datagram from another slot.
void chat_receive(int src_slot, const uint8_t *buf, size_t len);
// Any thread: says `text` to the session and shows it at once. 0 when chat is off, not in a session, or the text is empty.
int chat_say(const char *text);
// Overlay thread, every pass: the touchpad opens the keyboard, and the keyboard's text is sent (features/online/ime.c).
void chat_input_tick(void);
// Overlay thread: the lines still on screen, oldest first, with the time each arrived; returns how many (at most `max`).
int chat_rows(ChatLine *out, uint64_t *at_us, int max);
// Overlay thread: the whole kept history (up to RS_CHAT_KEEP lines), oldest first, whatever their age; `*written` is the count of
// lines ever written, to tell how many arrived between two calls.
#define RS_CHAT_KEEP 100
int chat_history(ChatLine *out, uint64_t *at_us, int max, unsigned *written);
int chat_enabled(void);
// Any thread: one line of the developer console's output into the feed (features/console), drawn like a session line (red when
// `error`). The touchpad keyboard feeds the console outside a session, or inside one when the text starts with '/'.
void chat_console_line(const char *text, int error);
