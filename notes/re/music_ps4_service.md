# music: the PS4 system music service and the Spotify PS4 app (1.29)

Goal asked: drive the OFFICIAL Spotify PS4 app (background) from the plugin, with no Web API, no PC login tool, no token,
and show it in the game's music screen. Complements `music_spotify_plan.md` (which assumed the Web API).

Method and limits of this study:
- Sources read: OpenOrbis 0.5.4 headers and stub `.so` (`tools/openorbis-0.5.4/.../include/orbis/`, `lib/`), GoldHEN plugins SDK
  (`tools/goldhen-plugins-sdk`), strings of the **1.30** `1.30/eboot.bin` (read-only `grep -a`), this repo's sources.
- **IDA was not used**: the MCP call was refused twice (auto-mode classifier: a hook changes the call's input), so per the rules
  the IDA part is `à vérifier`. In particular the 1.29 eboot's imports and its `sceAudioOutOpen` calls are NOT checked.
- No console test. Nothing below is `validé console`.

## 1. What exists (proven by the toolchain files)

All of these are **names only**: the OpenOrbis headers declare every function as `void f();` ("Empty Comment"), the stubs
contain the export names. No signature, no struct, no error code, no event ID is documented anywhere in the toolchain.

| Library (sysmodule id in `_types/sysmodule.h`) | Exports (from the stub `.so`) |
|---|---|
| `libSceMusicPlayerService` (0x00DD `MUSIC_PLAYER_SERVICE`) | Initialize/2/3, Terminate, Play, Pause, Unpause, Stop, NextTrack, PreviousTrack, Seek, PlayStartByTime, GetCurrentPlayStatus, GetPlayStatusExtension, GetTrackInfo, GetPlaybackResults, ReceiveEvent, Get/SetAudioVolume, SetRepeatMode, SetShuffle, Create/Set(2)/Remove TrackList, Insert/RemoveTrackEntry, Begin/EndTransaction, GetTrackListVersion, SetUsbStorageDeviceInfo, RemoveAllData |
| `libSceMusicCoreServerClient` (no sysmodule id in the header) | Initialize, Terminate, GetPlayStatus, PlayControl, GetEvent, GetTrackInfo, GetStatusOfTracks, SetTrackList, SetAudioVolume, SetRepeatMode, SetShuffle, GetCoreInfo, GetTitleId, GetPlayStartCondition, Kill/ForceKillCurrentCore, LaunchUsbMusicCore, **LaunchSpCore, PlaySpUri, GetSpTrackInfo, Get/SetSpWakeupAuthorityList** |
| `libSceMusicCoreServerClientJsEx` | RegistEventCallback, UnregistEventCallback, TriggerEvent |
| `libSceCustomMusicCore` (0x00E6) | BgmOpen/Open2/Close/Start/Stop/Output/SetAudioVolume, GetBgmAuthorityStatus, GetSystemAudioVolume, SetSystemAudioVolume, GetHdcpStatus, Send/Post/MulticastEvent, SendSpMessage, Start/StopOperation(2) |
| `libSceCustomMusicService` (0x00F8) | Initialize, Terminate, SendRequest |
| `libSceSystemService` | `sceSystemServiceDisableMusicPlayer`, `sceSystemServiceReenableMusicPlayer` (names only; they exist in `SystemService.h`) |

Reading of the names (inference, `probable`, not proven): "Sp" = Spotify. The system Music player of the PS4 is the front end of
Spotify, and `MusicCoreServer` is the system service that hosts the "core" that plays (a USB music core, an Sp core).
`PlaySpUri` would take a Spotify URI (`spotify:playlist:...`), `GetSpTrackInfo` would return title/artist/album, `PlayControl`
play/pause/next/previous. `CustomMusicCore` `Bgm*` looks like the third-party-music-app side (open a BGM audio port, push
PCM, a "BGM authority"), `SendSpMessage` is the Spotify app's message channel. This is the API the Spotify app itself
and the Quick Menu music controls use, **not** a documented API for games.

## 2. What is not known (and so not usable yet)

- Argument lists, structs and the event format of every function above: nowhere in the toolchain or the GoldHEN SDK (grep of
  `tools/goldhen-plugins-sdk` for MusicPlayer/MusicCore/CustomMusic/BgmOpen: no hit). Calling them blindly with invented
  arguments is forbidden by the project rules and unsafe. `à vérifier`: needs reverse of a **caller** (the SceShellUI /
  Spotify / Music app modules), which are not in the repo (no dump of the console's system modules).
- Whether a retail **game process** may use them: the sysmodule ids exist, but a system IPC client (MusicCoreServer, via the
  system service) can refuse an unknown title or need a privileged AuthId/sandbox path. GoldHEN raises the game process's
  privileges only as far as its own patches go. `à vérifier` on console. This is exactly what the probe (section 5) tells.
- Whether `Sp*` really drive the PS4 Spotify app, whether PlaySpUri needs the app running or launches it
  (`LaunchSpCore` suggests it can launch the core), and whether a playlist list can be obtained at all. Nothing in the
  export names gives a "list playlists" call: `GetSpTrackInfo` / `GetTrackInfo` / `GetStatusOfTracks` are about tracks.
  A playlist browser has no visible API; with `PlaySpUri` you would still need the URIs from somewhere (config, the PC, the
  Web API). `à vérifier`.
- Whether the service works with the PSN disconnected and a Spotify account signed in on the console. `à vérifier`.

## 3. Does Skate (the game) already call any of it?

Evidence, 1.30 eboot (`1.30/eboot.bin`, `grep -a`, **not** the 1.29 eboot): the module names present are
`libSceAudioOut`, `libSceSysmodule`, `libSceSystemService`, `libSceAppContent`. **No** `libSceMusicPlayerService`,
`libSceMusicCoreServerClient*`, `libSceCustomMusic*` and no `sceMusic*` / `sceCustomMusic*` / `Spotify` string at all.
So the game does not import the system music service by name. The native MUSIQUE screen ("licensed stations") is the
game's own EA::Audio player (`SndPlayer1`, `audio_core`), fed by the game's data (see `music_ui.md`, ReSkate
`music_inject.cpp`). 1.29 not checked (`à vérifier`, same expected: IDA import list). Note the game imports `libSceSystemService`
(used by the plugin for `sceSystemServiceLoadExec` too) but that proves nothing about music calls.

What the game's audio does when a background app plays: `à vérifier`. Not determined (needs IDA: the `sceAudioOutOpen` callers
and their port type; `ORBIS_AUDIO_OUT_PORT_TYPE_MAIN` vs `BGM` in the headers' `AudioOut.h`). The plugin's own `music.c` and
`voice.c` open a MAIN port and work next to the game's audio (that side is console-proven for the voice chat only if the
voice notes say so; not re-verified here). Mixing of a background music app with game audio is a system feature (BGM
port, system volume `sceCustomMusicCoreGetSystemAudioVolume`), not something the game code has to do: `probable`.

## 4. Options, ranked

| # | Option | Gives | Effort | Status |
|---|---|---|---|---|
| A | Probe (section 5): load the modules, resolve the exports, from the game process. Log only | Settles "can a game process even reach the service" | done, 80 lines | **implemented, off by default, to run on console** |
| B | If A resolves `sceMusicCoreServer*`: reverse the **signature** of `GetPlayStatus`, `GetSpTrackInfo`, `PlayControl`, `PlaySpUri` from a caller (a system module dump or the Quick Menu/Music app, or by observing a call made by the console's own UI with a GoldHEN hook in the shell process) | Now playing + transport of the PS4 Spotify app, no token | M-L: needs system module dumps not in the repo; unknown struct layouts and events | blocked on A and on a dump |
| C | `sceMusicCoreServerPlaySpUri` with playlist URIs the player puts in a file | "Play playlist X" without the Web API | S after B | needs B; playlist **names**/list of the account still absent |
| D | Web API remote control (plan option 1 of `music_spotify_plan.md`) | Playlists, now playing, transport | M (700-1000 lines + PC sign-in tool) | works with known APIs but needs the PC login tool the user does not want |
| E | Own audio (local files / LAN bridge) on the plugin's port | Music in the native screen | M | independent of Spotify |
| F | System-wide: hook the game's `sceAudioOut*` to duck the game music | n/a | n/a | not needed; unproven |

Impossible or excluded: reading the Spotify app's audio (other process, DRM; `music_spotify_plan.md` section 3); listing the
account's playlists with the system API alone (no such export name; `à vérifier` at the signature level); any use of an export
before its signature is reversed.

## 5. The probe (implemented)

`src/features/music/service_probe.c`, config key `music_service_probe` (default 0, `src/core/config.c`), started from
`do_plugin_init` on its own thread `rs_music_probe` (never the game thread, nothing called on the game). It does:
1. `sceSysmoduleLoadModule` for `MUSIC_PLAYER_SERVICE`, `CUSTOM_MUSIC_CORE`, `CUSTOM_MUSIC_SERVICE` (ids from the toolchain
   header), logs each return code.
2. Lists the loaded modules whose name contains `Music`, and `sceKernelDlsym`s 11 export names (the ones in section 1) in each
   (same module-list technique as `overlay.c find_gnm_symbol`).
3. `sceKernelLoadStartModule("libSceMusicCoreServerClient.sprx")` (name guessed from the stub name, the same form overlay.c
   uses for GnmDriver; `MusicCoreServerClient` has no sysmodule id) and the same dlsyms.
It **calls no music function**. Log lines start with `OrbiSkate: music service:`. The build compiles (`service_probe.o`,
`main.o`, `config.o` built with clang; the full link was not run in the worktree: `bcdec.h` is missing there, unrelated).
How to read the result: a negative `sceSysmoduleLoadModule` code (or no module with `Music` in its name) = the game process
cannot reach the service the plain way, so options B-C are dead and D is the only Spotify route; a resolved
`sceMusicCoreServer*` address = go to B. Loading the system modules is not free of side effects (their start routines run):
that is why it is off by default; the risk is a failed load or, at worst, a crash on the probe thread, to be reported.

## 6. Recommendation

1. Run the probe once on the console (`music_service_probe=1` in `RS_CONFIG`, as is the project's habit: change the default
   at build time) and paste the `music service:` lines. It is the only thing that decides between "system API" and "Web API".
2. In parallel, if IDA can be reached again: list the 1.29 eboot's imports/strings for `MusicPlayer|MusicCore|CustomMusic|
   Spotify` and the `sceAudioOutOpen` port types (to confirm section 3), and, if a dump of the console's `SceShellUI` or of
   the Spotify app exists, find the callers of `sceMusicCoreServerPlaySpUri` / `GetSpTrackInfo` for the signatures.
3. If the probe fails or the signatures cannot be had, the honest answer is: no token-free control of the Spotify app from a game
   exists in what is public; option D (Web API + PC sign-in once) stays the realistic route, as in `music_spotify_plan.md`.
