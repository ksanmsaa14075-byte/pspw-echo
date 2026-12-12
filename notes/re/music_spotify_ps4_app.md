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
- Track info pushed to the system, `rs_spc_SetPlayerState` 0x40B730 (`sûr`, read in both the core and `libSceCustomMusicCore`):
  - `Ot1gEtXjGiY` = `sceCustomMusicCoreImposeSetPlayStatusInfo2`: 48-byte struct (flags at +120..+132 of the core object,
    position/duration in ms).
  - `MsrJYWfdHuM` = `sceCustomMusicCoreImposeSetSpTrackInfo(info2072, info400)`:
    - `info2072`: `char[341]` title at 0, album at 341, artist at 682, flag byte at 1023, `char[1048]` cover URL at 1024
      (state object +0x08 `track`, +0x58 `album`, +0x30 `artist`, +0x80 `cover_art`, same order as the JSON keys). The library
      checks nothing in it and forwards it with a 2088-byte header (`sub_409040`).
    - `info400`: `u64 size = 400`, `char[128]` at 8 = taken from `track_uri` (`sub_401670`, the part around its last `:`),
      `char[128]` at 136 = `track_uri` (+0xC0), `char[128]` at 264 = `context_uri` (+0xE8), `u32` at 392 and 396 = flag
      (+0xB4), each `<= 1` (checked by the library, else `0x81380001`). The library keeps a copy (`a1+2336`).

## 2b. The system client: `libSceMusicCoreServerClient.sprx` (FW 11.50, `sûr`, static)

Pulled from the console with the GoldHEN FTP (it decrypts SELF by default; the `DECRYPT` command toggles that off), kept in
`spotifyps4/syslib/` (ignored). IPMI client of the server `SceMusicCoreServer`. Every export takes the global mutex and returns
`0x80FD0009` before `Initialize`, `0x80FD0001` on a bad argument. Method IDs and buffers:

| Export | IPMI method | In | Out |
|---|---|---|---|
| `Initialize()` | connect | | `sceLncUtilInitialize()` first, then `IPMI::Client::create` + connect (`0x80FD0004` mapped to `0x80FD0003`, thread failure `0x80FD0008`) |
| `PlayControl(u32 a, u32 op <= 3, void *p, u32 b)` | `0x110002` | `{a, op, p, b}` 24 bytes | |
| `GetTrackInfo(u32 i, void *out)` | `0x110003` | `i` | 3136 bytes |
| `GetPlayStatus(void *out)` | `0x110005` | | 112 bytes |
| `GetTitleId(char *out, u32)` | `0x11000D` | | 10 bytes |
| `PlaySpUri(const void *a, const char *b, u32 c, u32 d == 0, u32 e <= 1)` | `0x110013` | `{c, 0, e}` 12 bytes, `a` 1065 bytes (`char[41]` + `char[1024]`), `b` `char[128]` | |
| `LaunchSpCore()` | `0x110015` | | 4 bytes (kept at client+80) |
| `GetCoreInfo(void *out)` | `0x110016` | | 72 bytes |
| `GetSpTrackInfo(void *out)` | `0x110017` | | 386 bytes = the three `char[128]` of `info400` + 2 flag bytes (`à vérifier`) |

So `GetSpTrackInfo` gives the track and context URIs, **not** the title or the artist. Those come in the 2072-byte struct:
which client call returns it (`GetTrackInfo`'s 3136 bytes, `GetPlayStatus`, an event) is decided by the server, not read
(the server is in a system process, not dumped). The meaning of `PlayControl`'s and `PlaySpUri`'s fields is `à vérifier`: the
core side has `rs_spc_impose_PlaySpUri(ctx, uri, a3, a4, a5)`.

`libSceMusicCoreServerClientJsEx.sprx` (used by `libSceMusicPlayerService`) is a second client of the same server
(`SceMcsIpmiClientJsEx`: `TryLoadCore`, `CheckCoreStatus`, `RegistEventCallback`, `TriggerEvent[Sync]`,
`UpdateSpWakeupAuthorityList`). `libSceCustomMusicCore` (the core side) imports `sceLncUtilKillApp`, `sceAudioOutAttachToApplicationByPid`,
`sceSystemStateMgrTickMusicPlayback`, `sceMbusSetProxy`: system calls a game process is not meant to make, which fits the
`SYSTEM_INTERNAL_SERVICE_CALL_FATAL` seen when the game loaded it.

## 2c. What the game process can reach (console, 2026-12-12)

- `libSceMusicCoreServerClient.sprx` is **not** loadable by the game (`validé console`): the bare name and
  `/system/common/lib/` give `0x80020002`, the sandbox path `/<sandbox word>/common/lib/` gives `0x80020008` (ENOEXEC).
  `libSceSysmodule.sprx` (FW 11.50) has no entry for it: its music names are `libSceMusicPlayerService`,
  `libSceMusicCoreServerClientJsEx`, `libSceCustomMusicCore`, `libSceCustomMusicService`. Route A through this client is closed.
- `sceMusicPlayerServiceInitialize` returned `0x812f0003` and the whole game froze on the splash, twice (2026-11-11 and
  2026-12-12): the probe no longer calls it.
- `libSceMusicCoreServerClientJsEx` (loaded in the game with sysmodule `0xDD`, `sûr`, static) is a second IPMI client of
  `SceMusicCoreServer` (thread `SceMcsIpmiClientJsEx`), errors in the same `0x80FDxxxx` range:
  - connect: `sceLncUtilInitialize`, `IPMI::Client::create`, connect to `SceMusicCoreServer` (`0x80FD0004` mapped to
    `0x80FD0003`), at image `0x380` (export not named) and in `rs_jsex_lnc_ipmi_connect` 0x400540 (IDB address);
  - `sceMusicCoreServerRegistEventCallback(cb, arg, u32, ptr, const char *)` creates the client singleton (0xFD8 bytes);
  - `sceMusicCoreServerTriggerEvent(const char *name /* 32 */, const char *json /* 3796 */)` queues to the client thread,
    `TriggerEventSync` (same arguments) sends at once; `0x80FD0009` before the client exists.
  - On the core side, `libSceCustomMusicCore` has `_custom_req_` / `_custom_evt_` and `MusicCoreTriggerEventHandler`; the
    Spotify core registers an AppEx table of three callbacks (`sub_4208E0`, `sub_420990`, `sub_420A40(u32, string, string)`)
    that end in its wrapper object (vtable +48, +56, +64).
- Spotify core receive side (eboot2, `sûr`, static): `sub_420A40` → wrapper `SceSpcSvrMgr`+0x40 (vtable `0x601758`, +64)
  → `rs_spc_ReceiveRequest` 0x40CC20 (`spc_trigger_event_handler.cpp`). Only three event names are accepted:
  `Internal`, `Webcore`, `Zeroconf`; others log `Invalid event name`. Replies go out through `rs_spc_SendResponse`
  0x40D110 as `<name>_ok` / `_fail` / `_external_fail` / `_internal_fail` / `_event`.
  - `Internal`: JSON parsed with `sce::Json`, key `cmd`; `{"cmd":0}` gives `Internal_ok`, anything else
    `Internal_fail`. It is a ping with no side effect, the safe first test from the game.
  - `Webcore`: queued to the manager thread (message type 1); it carries the Spotify web UI requests (the UI is the
    online TV web app, `eboot.bin` only launches it). The queued `{name,json}` object is `sub_4003B0` (vtable `0x6018D8`).

### Webcore control protocol (eboot2, `sûr`, static)

The sp core drives Spotify over the ESDK webcore with a `{"ns":"sonybgm","func":N,"args":[...]}` JSON wire format
(builders send through the ESDK export `WfL+i2uDlfI`). The verbs, from the format strings:

| func | args | builder | meaning |
|---|---|---|---|
| 1 | `{contextUri,trackIndex,startView,shuffleMode}` | `rs_spc_sonybgm_play_uri` 0x419B00 | play a context/playlist |
| 2 | `[]` | `rs_spc_sonybgm_play` 0x415340 | resume |
| 3 | `[]` | `rs_spc_sonybgm_pause` 0x415460 | pause |
| 4 | `[]` | `rs_spc_sonybgm_next` 0x415580 | next track |
| 5 | `[]` | `rs_spc_sonybgm_prev` 0x4156A0 | previous track |
| 6 | `[%s]` | `rs_spc_sonybgm_func6` 0x415A10 | — |
| 7 | `[%d]` | `rs_spc_sonybgm_func7` 0x415870 | — |
| 8 | `[%d]` | `rs_spc_sonybgm_func8` 0x415E30 | — |
| 9 | `[%d]` | `rs_spc_sonybgm_seek` 0x4156B0 | seek (ms) |
| 10 | `[%s]` | `rs_spc_sonybgm_func10` 0x415FD0 | — |
| 12 | `["%s"]` | `sub_419600` | raw webcore passthrough? |
| 13 | `["%s"]` | `sub_419600`,`sub_41B810` | raw webcore passthrough? |

These builders are a vtable (SpBridgeAdapter, vtable `0x601CD0`): +40 play, +48 pause, +56 next, +64 prev, then seek/vol…
The system Impose callbacks (`rs_spc_mcs_Initialize` registers `sub_420440`..`sub_4206D0`) call the mediator wrapper
`qword_800430` vtable +16/+24/+32/+40, which routes through the mediator state machine to these builders. So a system
impose play/pause/next/prev becomes a `sonybgm` func 2/3/4/5.

Inbound events from the Spotify backend are dispatched by `rs_spc_webcore_event_dispatch` 0x418440 on the `ns` field
(`zc` → `Zeroconf_event`, else `sonybgm`/`pbctl` → `Webcore_event`) and pushed to the connected clients. So a JsEx client
that registers a callback receives `Webcore_event` carrying the now-playing / playback-state JSON.

### What this means for the game (`déduit`, to verify on console)

- Control and now-playing both ride the `Webcore` event name between a client and the core; the game already has the
  `libSceMusicCoreServerClientJsEx` client. The remaining unknown is whether the server forwards a client `Webcore` request
  straight to the ESDK (letting the game send `sonybgm` func 2/3/4/5 directly) or only the shell UI may, and the exact
  wrapping the client must use. The safe first probe stays the `Internal {"cmd":0}` ping.
- `libSceCustomMusicCore` is the **core** side (register tables + `StartOperation2` + `SendSpMessage`/`SendEvent`/`PostEvent`);
  a client does not use it to send controls.

## 3. What it means for OrbiSkate

Audio: the core plays itself through the system BGM path (`sceCustomMusicCoreBgm*`), in its own process. Nothing to decode,
nothing to capture; the game's music has to be silenced by the plugin (no BGM port in the game, `music_ps4_service.md` §3).

Two ways to drive it, both control + now playing only:

| Route | How | Blocker |
|---|---|---|
| A. system client from the game process | `sceMusicCoreServerPlaySpUri`, `PlayControl`, `GetSpTrackInfo` through `libSceMusicCoreServerClient` (§2b) | `Initialize` calls `sceLncUtilInitialize` and connects to `SceMusicCoreServer`: allowed in the game process or not, the probe answers (`music_service_probe`); title/artist not in `GetSpTrackInfo` |
| B. companion GoldHEN plugin inside the core process | calls `WfL+i2uDlfI` with the JSON above (all 18 functions, including `get_player_state`), serves OrbiSkate over `127.0.0.1` | does GoldHEN load a plugin for `CUSA01780` into `eboot2.bin`'s process; the reply buffer is global, so calls must be serialised with the core's own thread (hook the core's caller, or run on its loop) |

Route B needs no IPMI right and gives everything (`play_uri` with any `spotify:playlist:`/`album:` URI, transport, state JSON).
Next console checks: (1) the probe log, `sceMusicCoreServerInitialize` and the three read-only calls (route A), (2) which processes run under `/mnt/sandbox/CUSA01780_000` while music plays over
the game, and whether `plugins.ini [CUSA01780]` loads into it (route B; a log-only plugin is enough).

Out of scope: eSDK login/`web`/`ZC` namespaces, any use of the eSDK's audio delivery, loading `libSceSpEsdk.prx` into the game.

## 4. Console test log

### Run c86f928 (2026-12-12, Spotify playing before the game)

`lu dans le log` (orbiskate.log, probe thread, 30 s after boot):
- `module 'libSceMusicCoreServerClientJsEx.sprx' handle 156`, `JsEx handle 156`, no crash (signals 4/8/10/11 handlers idle).
- `RegistEventCallback(NULL,NULL,0,0,"OrbiSkate") -> 0x80fd0001` (bad arg).
- `TriggerEventSync(Internal ping) -> 0x80fd0009` (not initialised).
- `TriggerEventSync(Webcore sonybgm pause) -> 0x80fd0009`.

`déduit`: impossible against the IDB alone. `RegistEventCallback` (0x4018C0) runs the ctor `sub_401AB0` whenever the
singleton `qword_40C068` is null, and the ctor (0x402C30) only does local init (mutex/event flag/arg copy, no IPMI connect,
no throw), so after `RegistEventCallback` returns 0x80FD0001 the singleton must be non-null — yet the next
`TriggerEventSync` reads it null (0x80FD0009). So the firmware 11.50 module differs from the dumped `.sprx`, or the
singleton is cleared between the two calls. The return value 0x80FD0001 does match the IDB `a1==0` path, so the mismatch
(if any) is narrow. Next run (diagnostic) reads `qword_40C068` (= RegistEventCallback + 0xA7A8) before/after the ctor call
and after the ping, and dumps 16 bytes at RegistEventCallback to compare with the IDB
`55 48 89 e5 41 57 41 56 53 50 4c 8d 3d 97 a7 00`.

### Run 488d6e4 (2026-12-12, diagnostic): splash freeze

Game froze on the boot splash. The truncated log stopped mid module-walk (handle 157, `libSceMusicPlayerService`
symbols just resolved), BEFORE the 30 s sleep and `call_music_jsex`, so the singleton-read diagnostic never ran and the
marker was never written. Disabling the probe (`music_service_probe` = 0, f4cf9fb) made the game boot again (confirmed on
console), proving the probe thread caused the freeze.

### Spotify-process probe (route B, 2026-12-12): route B dead

A standalone log-only GoldHEN plugin (`src/spotify_probe/`) listed under `plugins.ini [CUSA01780]` and `[NPXS20981]`.

`lu dans le log` (klog + `/data/OrbiSkate/sp_probe.eboot.bin.log`, two passes identical):
- `[CUSA01780]` loads a plugin: `plugin_load, main module 'eboot.bin'`, no crash.
- Its 19 modules: `eboot.bin, libSceLibcInternal, libSceSysmodule, libSceFios2, libc, libSceNet, libSceIpmi,
  libSceMbus, libSceRegMgr, libSceRtc, libSceNetCtl, libSceHttp, libSceSsl2, libSceNpCommon, libSceNpManager,
  libSceSystemService, libSceUserService, libSceSysUtil, game_patch.prx`.
- `[NPXS20981]` produced no `plugin_load` and no log file.

`déduit`:
- `CUSA01780`'s `eboot.bin` is a thin net/http/NP launcher. It has NO ESDK / Sp / webcore module, so the webcore export
  `WfL+i2uDlfI` and `rs_spc_*` are not in this process — they live in the separate core process (`NPXS20981`, see §1).
- GoldHEN did not inject into `NPXS20981` (no load, no log): that process is likely already running before the plugin
  list applies, or NPXS titles are not hooked. **Route B is blocked**: the process that owns the webcore is not
  reachable through `plugins.ini`.

### Decision: route C — drive the game's existing JsEx from `client_tick`

The game loads `libSceMusicCoreServerClientJsEx` dynamically at runtime (handle 156); it imports no Music/Ipmi module
statically (eboot 1.29 import table). JsEx exports only `RegistEventCallback` / `TriggerEvent` / `TriggerEventSync`, the
event channel to `SceMusicCoreServer`, which forwards `Webcore` sonybgm controls to the core (§1). Decompiled signatures
(JsEx `.sprx`, base 0x400000):

- `RegistEventCallback(a1=event_name, a2=callback, a3, a4, a5)` → `0x80FD0001` unless `a1 != 0 && a2 != 0`. The earlier
  call passed `a1=a2=NULL`, so it only ran the initialiser `sub_401AB0(a3,a4,a5)` (which `operator new(0xFD8)` +
  `rs_jsex_Client_ctor` + sets `qword_40C068`, always returns 0) and returned bad-arg without registering.
- `TriggerEvent(name, json)` / `TriggerEventSync(name, json)` → `0x80FD0009` while `qword_40C068 == 0`.

Root-cause hypothesis for runs c86f928 / 488d6e4: `music_service_probe_start` runs `call_music_jsex` on the plugin
monitor thread (`probe_thread`), which CLAUDE.md forbids — game/music calls must run on the game thread from the
`client_tick` hook. Wrong-thread IPMI calls plausibly cause both the not-initialised reading and the splash freeze.

Route C plan: from `on_client_tick` (game thread), once, gated by config, after verifying the live JsEx bytes match the
IDB: call `RegistEventCallback("OrbiSkate", dummy_cb, 0, 0, 0)` to initialise + register, then
`TriggerEventSync("Internal", "{\"cmd\":0}")` (ping), then a `Webcore` sonybgm pause/resume. Full control + now-playing,
in the game process, no `.sprx` dlload, no Spotify-process injection.

### Run 3928cf0 (2026-12-12): route C works on the game thread — JsEx initialises, only the core name is wrong

With `music_jsex_tick` on the game thread (commits 5006ea4, 404aa0e, f846e25, 3928cf0), console klog:

- The game does **not** load JsEx on its own. `sceSysmoduleLoadModule(ORBIS_SYSMODULE_MUSIC_PLAYER_SERVICE, 0xDD) -> 0x0`
  (no freeze, from the game thread) brings in both `libSceMusicPlayerService.sprx` (handle 490) **and**
  `libSceMusicCoreServerClientJsEx.sprx` (handle 492). `sceKernelGetModuleList` returns 1 on console, so handles are found
  by brute-forcing 0..511; JsEx sits at 492.
- `RegistEventCallback("Internal", cb, 0, 0, "OrbiSkate") -> 0x0`, singleton set to `0x8803cfa20`. So on the game thread the
  init + register **succeed** (the earlier `0x80FD0009` not-initialised was the monitor-thread violation, now confirmed).
- `TriggerEventSync("Internal", "{\"cmd\":0}") -> 0x80FD0008`. **Not** not-initialised. The IPMI connect to
  `"SceMusicCoreServer"` happened (else the precheck would return a connect error); the trigger failed because `"Internal"`
  is not a valid core.

Decompiled truth (JsEx IDB `c29f471b1270`, base 0x400000):

- JsEx exports: `RegistEventCallback` 0x18c0, `UnregistEventCallback` 0x1920, `TriggerEvent` 0x1950, `TriggerEventSync`
  0x1980, `CheckCoreStatus` 0x19f0, `TryLoadCore` 0x1a70, `UpdateSpWakeupAuthorityList` 0x1a80. **No** PlayControl/PlaySpUri
  (those are the full client `libSceMusicCoreServerClient`, which is not loadable in-process — route A ENOEXEC — and is not
  pulled in by MUSIC_PLAYER_SERVICE: only 490 + 492 load).
- `RegistEventCallback(a1, …, a5)`: **a1 is the CORE name**, not an event type. `TriggerEventSync_impl` (sub_4021F0) calls
  the precheck `sub_401E60`, which reads the registered core name (callback node at `*(singleton+96)`, field +16), calls
  `sub_400860` (CheckCoreStatus) and, on `0x80FD0009` / `0x8001...`, `rs_jsex_lnc_ipmi_connect(singleton,
  "SceMusicCoreServer")`, then retries. So the registered name must be the real core; `TriggerEvent`'s own first arg is the
  **event** name (`"Webcore"` / `"Zeroconf"`), second arg the JSON.
- `0x80FD0008` is `LABEL_14` in `TriggerEventSync_impl`: the IPMI send `sub_402380` returned a generic error (wrong/absent
  core).

sonybgm protocol, verbatim from the sp-core eboot2 (`rs_spc_webcore_event_dispatch`, strings at 0x42af1a…0x42b8d7), sent as
the JSON of a `"Webcore"` event:

| func | args | action |
|------|------|--------|
| 1 | `[{"contextUri":"%s","trackIndex":%d,"startView":…}]` | play context (playlist/uri) |
| 2 | `[]` | resume |
| 3 | `[]` | pause |
| 4 | `[]` | next |
| 5 | `[]` | previous |
| 9 | `[%d]` | seek |
| 6/7/8/10/12/13 | `[%s]`/`[%d]` | misc (repeat/shuffle/volume/context) |

Next test (this commit): init under core name `"SceSpcPlayerCore"`, `CheckCoreStatus` for candidates
{`SceSpcPlayerCore`, `NPXS20981`, `sonybgm`, `NPXS21007`} to find the name SceMusicCoreServer accepts, then
`TriggerEventSync("Webcore", func 3 pause)`. Launch the Spotify app first so a core is running. `NPXS20981` =
`SceSpcPlayerCore` (Spotify core), `NPXS21007` = Media Player.

### Runs ccedea2 / 71415e9 (2026-12-12): transitive JsEx load is unreliable — load JsEx by name instead

With the Spotify app running, `sceSysmoduleLoadModule(0xDD) -> 0x0` but **no** music module maps into the game process
(give-up dump found zero). Without Spotify, the same load maps `libSceMusicPlayerService.sprx` (handle 579, so handles do
exceed 511) but **not** JsEx. At run 3928cf0 both 490 (PlayerService) and 492 (JsEx) were present. So whether JsEx comes in
is timing/state dependent — not reliable.

JsEx is a hard NEEDED dependency of PlayerService (SCE_DYNLIBDATA name table in IDB `93e540192638`:
`libSceMusicCoreServerClientJsEx.prx\0libkernel.prx\0libSceLibcInternal.prx`). The game eboot (`d27238600d45`) has **no**
reference to JsEx / PlayerService / MusicCoreServerClient — the game never names them, so it is not the game's own audio that
loads JsEx.

Fix: the game imports `sceKernelLoadStartModule` (eboot export `0xa441a40`), which returns the existing handle if a module is
already mapped (overlay.c relies on the same). So load JsEx by name directly and hold the handle, instead of depending on the
transitive load: `LoadStartModule("libSceMusicCoreServerClientJsEx.sprx" | "/system/common/lib/…" | "/system/priv/lib/…")`.
The full client `libSceMusicCoreServerClient` failed route A with ENOEXEC 0x80020008; JsEx is a different, smaller sprx and is
known to map into the game (it did at 3928cf0), so by-name load should succeed where the full client did not — the next test
confirms which path and handle.

### Run 7843582 (2026-12-12): route C is dead — the game process cannot open the IPMI client to SceMusicCoreServer

By-name load of JsEx is deterministic (handle 25154/41535/488), `RegistEventCallback("SceSpcPlayerCore") -> 0x0`. But after
calling `TryLoadCore()` (which runs the precheck: IPMI connect to SceMusicCoreServer + load the core), **all** CheckCoreStatus
candidates still return `0x80fd0009` (SceSpcPlayerCore, SceSpcPlayerCoreMain, SceSpcMain, sonybgm, NPXS20981, NPXS21007), and
`TriggerEventSync("Webcore", sonybgm pause) -> 0x80fd0008`. This holds whether or not the PS4 Spotify app is running, because
the connect targets the server, not the core.

Cause (decompile `c29f471b1270`): `rs_jsex_lnc_ipmi_connect` (0x400540) → `sub_403200` (0x403200) builds an `IPMI::Client`
with config name `"SceMusicCoreServer"` via `IPMI::Client::create`. Opening an IPMI client to a system service is gated by
the kernel on the process authid/capabilities; a sandboxed game title (CUSA37423) lacks it, so `IPMI::Client::create` /
`sceLncUtilInitialize` never succeed and CheckCoreStatus stays at the not-connected code `0x80fd0009`. **Observed**: the
connect never establishes. **Deduced**: IPMI ACL on the game process. No plugin-side code can grant that capability.

Conclusion: the open question "can a non-VSH game process drive the Spotify core?" is answered **no**. Routes A (dlload full
client, ENOEXEC), B (companion plugin inside Spotify), C (drive the core from the game via JsEx IPMI) are all dead.

### Decision: route D — Spotify Web API, exactly like ReSkate PC

ReSkate PC does Spotify through the **Spotify Web API** (`reference/ReSkate/Extension/Music/spotify_web.{h,cpp}`:
`accounts.spotify.com/authorize`, `api.spotify.com/v1/me/player/...`), not any local core: a registered app client id, a
one-time browser login that keeps a refresh token, then read playlists + queue (now-playing) and control playback on the
account's **active device**. The user's PS4 Spotify app is a Spotify Connect device on his account (audio comes out of the
PS4), so the Web API controls exactly the background Spotify he already runs — no PSN, no IPMI, no core driving. Needs Spotify
Premium (Spotify's rule for playback control). Port target: Web API from the PS4 side (plugin direct, or via the Go backend).
