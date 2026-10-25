# Chat and session log in the bottom-right corner

Confidence: **`à vérifier`** (written 2026-10-25, never run on the console). **No new game address**: this feature reads no game memory
and calls no game function. It reuses the overlay that already exists (`notes/re/overlay_00_plan.md`, `notes/re/overlay_01_gpu.md`), the
backend's relay (`notes/re/multiplayer_00_plan.md`) and the system keyboard (`features/online/ime.c`).
ReSkate: `Extension/UI/Overlay/chat_overlay.cpp` (the closed view: 6 newest lines stacked from the bottom-right corner, each on a
rounded dark pill, 10 s hold then a 1 s fade), `Extension/Multiplayer/Session/session*.cpp` (the chat feed and its server lines).

## What it shows, and from where

| line | source |
|---|---|
| a player's message | an `'M'` datagram of the relay (`features/online/chat.c`), relayed to the others by `online_send(ONLINE_BROADCAST, …)` |
| `Name:` - the sender's colour | hashed from the name (ReSkate's six-colour palette, `sender_colour`) |
| `Joined <session>`, `Left the session`, `Session ended: <why>` | `online_state()` transitions, `online_current()`, `online_ended()` |
| `<name> joined the session` / `left the session` | diff of `online_members()` every 15 client ticks |
| `Map: <destination>` | `online_current().destination` changing (the host's map, `features/online/session_map.c`) |
| `Error: <code>` | `online_last_error()` changing |
| `Connected` | entering `ONLINE_LOGGED_IN` |

The session's own lines are drawn in a muted lavender (ReSkate's `nametag_server`), players' lines as `Name:` in their colour followed
by the message in white. The players already in the session when we arrive are not announced (they are the baseline); someone who joins
or leaves afterwards is.

Nothing is shown outside a session: `chat_rows` answers none, and the touchpad does nothing.

## Wire format

One datagram: `u8 'M'`, `u8 0` (flags, as the other sub-protocols), `u8 name length`, the name (UTF-8, at most 24 bytes), then the text
(UTF-8, at most 64 bytes, no terminator). 91 bytes at most. Received in `pose_sync_tick`'s loop (`features/multiplayer/pose_sync.c`),
which is the relay socket's only reader; with the pose sync off (`mp_sync=0`) that loop still drains the socket for `'M'` when `chat` is
on. Control codes are dropped and the text is cut at 64 characters on both ends.

`'M'`, not `'C'`: the first version sent chat as `'C'`, which is also `RS_COSMETICS_MAGIC` (the skater's outfit, `remote_cosmetics.h`).
The dispatch tests the chat byte first, so every outfit datagram (resent about once a second) was drawn as a chat line of `?` and the
outfit itself never reached `remote_cosmetics_receive` (run of 2026-10-25: the remote skater's board arrived, its clothes never did).

The sender's name travels in the datagram (as our own voice module carries nothing of the sort): the member list is a separate HTTP round
trip and lags behind a fresh joiner. Nothing authenticates it, the relay is not the place to (ReSkate resolves the name server-side).

## Input

A touchpad press (`ORBIS_PAD_BUTTON_TOUCH_PAD`, latched in `features/overlay/pad.c`: `overlay_pad_chat_press`) opens the system keyboard
(`ime_open("Chat", "", 64)`); the game gets an idle pad while it is up (`overlay_pad_chat_capture`, the same idle pad as the menu's). On
the keyboard's OK the text is sent and shown at once as our own line. The keyboard is polled from the overlay's UI thread, where the
menu's own keyboard already runs. Cancel sends nothing.

The keyboard used to open again right after sending, run of 2026-10-25: a press seen while it was up stayed latched (`g_chat_press` is
only read by `chat_input_tick`, which returns early while typing) and the first pass after the close opened a new one. Now every pass
while typing drops that press, `overlay_pad_chat_capture(0)` asks for the touchpad to go up once before a new press counts
(`g_chat_rearm`), and only a connected handle's touchpad opens the keyboard at all (the game also reads a disconnected one).

## Drawing

`rs_ui_chat` (`features/overlay/ui.cpp`) renders the lines into an `RS_CHAT_W` x (`RS_CHAT_ROWS * RS_CHAT_H`) image, each row a rounded
opaque pill at the left of its row, `name` in the menu's bold font and the message in the body font. `chat_ui` (overlay UI thread) hands
the sheet over to `draw_chat` (flip thread), which writes the drawn pixels right-aligned `W / 48` (~40 px at 1920) from the edges, the
newest at the bottom, through the same 8x8 tile lookup the nametags use (`write_sheet`, shared by both). Two sheets, no handshake: the
flip thread copies one in ~1 ms and the swap is 100 ms away at worst.

## Fixed after the first console run (2026-10-25)

- The rasterizer took its destination row stride from `RS_UI_W` (1080) whatever the target image: the chat sheet is `RS_CHAT_W` (1024)
  wide, so each row was written 56 px further right than the last and the eleven last rows wrote ~45 KB past the sheet, over `g_dst`
  itself. `features/overlay/ui.cpp` now keeps `g_dst_w` beside `g_dst_h`, set by the caller of each frame (1080 for the menu and the
  nametags, 1024 for the chat). That wrong stride is what the console showed: a thin smeared strip instead of pills and text.
- `draw_chat` logs `overlay: chat N line(s) at y a..b, W px wide, display 1920x1080` once each time the panel changes size, so a klog
  says where the panel went.

## Differences from ReSkate

- **No translucency and no real fade.** The overlay writes pixels without reading the screen, so a line cannot be blended with the game's
  picture: each line sits on an opaque pill (as the nametags), and the fade mixes the text's colour towards the pill's instead of lowering
  its alpha. The pill itself stays opaque until the line goes, so the last second of a line looks like dim text on the pill, not a
  vanishing line.
- **No typing in the overlay**: the system keyboard does the job, so there is no text box, no cursor, no Tab completion.
- **The touchpad, not T**, and the panel has no open state: no scrollback, no `/` commands, no emotes, no role badges, no announcements
  or votes (none of those exist on the backend).
- The panel is drawn with the plugin menu closed, and not at all on the GPU overlay path (`gpu_overlay=1`), as the nametags.

## To check on the console

1. Join a session: `Joined <name>` shows bottom-right for 10 s, then dims and goes.
2. Another player joins and leaves: their name in two lines; the touchpad opens the keyboard and the message shows as `Name: text` there
   and on the other console (two consoles needed for the receiving side).
3. `ONLINE > CONNECTION > Text chat` off: nothing is drawn, the touchpad does nothing.
