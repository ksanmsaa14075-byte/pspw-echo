# music: the Spotify PS4 app (CUSA01780) — player core and eSDK bridge

Status: static reverse only (IDA 9.4, 2026-12-12). Nothing called, nothing tested on the console. Not an address of the game:
nothing here goes in `src/build/`. Complements `music_ps4_service.md` (system side) and `music_spotify_plan.md`.

## Files (from the console, `spotifyps4/app0/`, ignored by git, never committed)

Already decrypted ELF (`7f 45 4c 46`). Package built from `C:\work\GitHub\spotify-package-3.90\` (path in the strings).

| File | SHA-256 | Role |
|---|---|---|
| `eboot.bin` (54 KB) | `885f7824…dacc04b5` | small launcher (imports `libSceSystemServiceWebApp`, `ErrorDialog`, `NpManager`); not reversed |
| `eboot2.bin` (317 KB) | `387ac2b2…0b526b21` | **`sp_player_core`**: Sony's background player. Loads `/app0/libSceSpEsdk.prx`, plays through `libSceCustomMusicCore` (`BgmOpen/Output/Start`), registers the system's music-core callbacks |
| `libSceSpEsdk.prx` (770 KB) | `1b8bfb34…7fe623` | Spotify embedded SDK (`esdkSpPlayback*`), with a JSON request bridge (`ns` = `sonybgm`, `play`, `web`, `ZC`) |
| `sce_module/libc.prx`, `libSceFios2.prx` | | runtime |

IDA bases next to the files: `eboot2.bin.i64`, `libSceSpEsdk.prx.i64` (functions renamed `rs_spc_*` / `rs_esdk_*`).

## 1. eSDK: the `sonybgm` JSON request API (`sûr`, static)

Export NID `WfL+i2uDlfI` = `rs_esdk_sonybgm_request` (`libSceSpEsdk.prx` 0x4009A0, bytes
`55 48 89 e5 41 57 41 56 53 48 83 ec 18 4c 8b 3d`): `int request(const char *json, const char **out_json)`.
Returns 7 if the SDK is not initialised (`byte_8018B8`), 3 on bad args/parse error, 0 on success. `*out_json` points to a
**global** buffer (`qword_8018B0`) freed and replaced on the next call: one caller at a time, copy the reply at once.
Other exports: `yymkTHzJg6o` = init (config struct, `*(int*)cfg == 23`, device JSON with `display_name`, `brand_name`,
`model_name`, `device_type`, `unique_id`, `volume`, `client_id`...), `-JN1R1GrIgM` = terminate.

Request form: `{"ns":"sonybgm","func":N,"args":[...]}`. Dispatch `rs_esdk_sonybgm_dispatch` (0x43FB00): `func < 0x12`, table at
`0x801090`, 72-byte rows `{handler, name, arg types...}` (pointers stored image-relative, not relocated in the IDB):

| func | name in the table | args |
|---|---|---|
| 0 | `bridge_sony_reserved` | |
| 1 | `bridge_sony_play_uri` | object `{contextUri, trackIndex, startView, shuffleMode}` |
| 2 | `bridge_generic_play` | |
| 3 | `bridge_generic_pause` | |
| 4 | `bridge_generic_next` | |
| 5 | `bridge_generic_prev` | |
| 6 | `bridge_generic_set_shuffle` | bool |
| 7 | `bridge_generic_set_repeat` | int |
| 8 | `bridge_generic_seek` | int |
| 9 | `bridge_generic_volume` | int |
| 10 | `bridge_sony_available_to_play` | bool |
| 11 | `bridge_generic_set_connectivity` | int |
| 12 | `bridge_generic_login_oauth` | string |
| 13 | `bridge_sony_is_user_loggedin` | string |
| 14 | `bridge_sony_get_player_state` | (reply = player state JSON, same builder `sub_43FDE0` as event 2) |
| 15 | `bridge_sony_get_share_info` | |
| 16 | `bridge_generic_enqueue` | string |
| 17 | `bridge_generic_get_device_info` | |

Arg types are checked (`func '%s' parameter number %d type (%d) mismatch`). Events go the other way as `sonybgm` events 0-7
(`rs_esdk_sonybgm_emit_events` 0x43FB80; 2 = player state).

## 2. Player core (`eboot2.bin`)

- Builds the requests above (`sûr`): `rs_spc_sonybgm_play_uri` 0x419B00 formats
  `{"ns":"sonybgm","func":1,"args":[{"contextUri":"%s","trackIndex":%d,"startView":"%s","shuffleMode":%s}]}`
  (`startView` = `"quickmenu"` when the request's view field is 1, else empty) and calls `WfL+i2uDlfI`. func 2/3/4/5 at
  0x415230/0x415350/0x415470/0x415590 (class vtable at 0x601C30), 6-10/12/13 nearby.
- Player state from the eSDK (`rs_spc_OnPlayerStateChanged` 0x4189D0) reads keys `is_active_device`, `track`, `artist`, `album`,
  `cover_art`, `duration_ms`, `is_ad_playing`, `volume`, `position_ms`, `is_shuffled`, `is_repeated`, `can_skip_prev`,
  `track_uri`, `context_uri`.
- Hands the system its callbacks, `rs_spc_mcs_Initialize` 0x420EE0 (bytes `55 48 89 e5 41 57 41 56 53 48 81 ec a8 00 00 00`).
  The import NIDs are unresolved in the IDB; names are from the function's own log strings:
  - `4VoG2aG23vk` = `sceCustomMusicCoreRegisterImposeFunctionTable`: header `{0x50, 0}` + 8 callbacks (vtable slots of the
    wrapper `qword_800430`: +16, +24, +40, +32, then +72/+80/+88 taking a `uint32`, +104 taking a pointer).
  - `RK5Xmx3UweI` = `sceCustomMusicCoreRegisterSpImposeFunctionTable`: `{16, rs_spc_impose_PlaySpUri}`.
  - `E5YR9UllJEQ` = `sceCustomMusicCoreRegisterAppExFunctionTable`: 3 callbacks (`uint32`; `uint32`; `uint32, str, str`).
  - `sceCustomMusicCoreStartOperation2({40, 711, 0x10000, rs_spc_MusicCoreEvent, ctx})` (logged as `StartToAcceptUserOperation`).
- `rs_spc_impose_PlaySpUri` 0x420770: `(ctx, const char *uri, uint32 a3, uint32 a4, uint32 a5)` -> wrapper slot +96 -> play_uri.
  This is what the system calls on the core for `sceMusicCoreServerPlaySpUri`; `a3/a4/a5` = trackIndex / startView /
  shuffleMode by the request's getters order (`probable`, the slot +96 body is not read yet).
- Track info pushed to the system, `rs_spc_SetPlayerState` 0x40B730: `Ot1gEtXjGiY` = `sceCustomMusicCoreImposeSetPlayStatusInfo2`
  (48-byte struct: flags at +120..+132 of the core object, position/duration in ms), then `MsrJYWfdHuM` =
  `sceCustomMusicCoreImposeSetSpTrackInfo` with a **2072-byte** struct: `char[341]` at 0, 341, 682, a flag byte at 1023,
  `char[1048]` at 1024. Fields by getter offset (state object +0x08 `track`, +0x30 `artist`, +0x58 `album`, +0x80 `cover_art`,
  `probable`): **0 = title, 341 = album, 682 = artist, 1024 = cover URL**. This is very likely the out buffer of
  `sceMusicCoreServerGetSpTrackInfo` on the client side (`à vérifier`).

## 3. What it means for OrbiSkate

Audio: the core plays itself through the system BGM path (`sceCustomMusicCoreBgm*`), in its own process. Nothing to decode,
nothing to capture; the game's music has to be silenced by the plugin (no BGM port in the game, `music_ps4_service.md` §3).

Two ways to drive it, both control + now playing only:

| Route | How | Blocker |
|---|---|---|
| A. system client from the game process | `sceMusicCoreServerPlaySpUri(uri, ...)`, `PlayControl`, `GetSpTrackInfo(2072-byte buf)` through `libSceMusicCoreServerClient` | IPMI permission of the game process: the probe's `Initialize` / create rc (not reported yet); client-side signatures still to read in the client `.sprx` |
| B. companion GoldHEN plugin inside the core process | calls `WfL+i2uDlfI` with the JSON above (all 18 functions, including `get_player_state`), serves OrbiSkate over `127.0.0.1` | does GoldHEN load a plugin for `CUSA01780` into `eboot2.bin`'s process; the reply buffer is global, so calls must be serialised with the core's own thread (hook the core's caller, or run on its loop) |

Route B needs no IPMI right and gives everything (`play_uri` with any `spotify:playlist:`/`album:` URI, transport, state JSON).
Next console checks: (1) the probe log (route A), (2) which processes run under `/mnt/sandbox/CUSA01780_000` while music plays over
the game, and whether `plugins.ini [CUSA01780]` loads into it (route B; a log-only plugin is enough).

Out of scope: eSDK login/`web`/`ZC` namespaces, any use of the eSDK's audio delivery, loading `libSceSpEsdk.prx` into the game.
