# music: Spotify / Jellyfin / Plex on the PS4 — feasibility study and design (1.29)

Status: study only, nothing implemented, nothing tested. Confidence of every claim about Spotify's current policies or the PS4
Spotify app: `à vérifier` (not checked against live sources; no IDA, no console in this study). Claims about ReSkate and about
this repo were read in the sources.

Context: the player has the official Spotify PS4 package installed on the console and wants OrbiSkate's music to use Spotify,
including the game's native music screen (`music_ui.md`, `src/features/music/music_ui.c`). YouTube is not possible directly;
Plex/Jellyfin could work through a small PC client.

## 1. How ReSkate's Spotify works (reference/ReSkate)

Three separate mechanisms, all PC-only:

1. **`SpotifyHelper/` = a Spotify Connect device built on librespot 0.8** (Rust, tokio, rustls, libmdns), linked into
   `ReSkate.dll` (`spotify_device.cpp`). It appears in the player's Spotify app as a device named "ReSkate" (Zeroconf/mDNS
   discovery; picking it in the app hands the account credentials to the helper, which caches them). The helper then speaks
   Spotify's own protocol (access point, audio keys, encrypted CDN chunks), **decrypts and decodes the stream itself** and
   pushes 32-bit float PCM, stereo 44.1 kHz, to the game through the `sound` callback (blocking call = back-pressure that keeps
   Spotify at the game's speed). Events go back as text lines (`TRACK uri artist title cover ms`, `STATE`, `CONNECTED`...),
   commands as lines (`play pause next prev load shuffle tracks activate`). Needs **Spotify Premium** (librespot ends the
   program otherwise; `music_inject.cpp` hooks `ExitProcess` to survive it).
2. **Fallback without the helper**: the Spotify desktop app plays, ReSkate controls it through Windows' media session
   (`external_player.cpp`) and the Web API (`spotify_web.cpp`: the player's own client id and PKCE sign-in in the browser,
   redirect `http://127.0.0.1:47824/callback`, playlists list, "start playlist X in the app", Premium needed), and **captures the
   app's output** with WASAPI process loopback (`app_audio_capture.cpp`), muting the app's own output meanwhile.
3. **Injection into the game's player** (`music_inject.cpp`, `addr::audio_core`): hooks `SndPlayer1` process/command (EA::Audio
   Core). A Spotify playlist tile in the native music screen is given a "carrier" song of the game's (`spotify_rows.cpp`,
   `spotify_station.cpp`: the game only accepts a playlist that has a registered song). When the game plays the carrier (>= 60 s
   songs, or the station's own file), `process_hook` overwrites the mixer's output block with the external PCM (resampled to the
   mixer rate). So the audio is **replaced in the game's own mix**, which gives the game's volume, pausing and ducking for free.
   Same machinery plays YouTube Music (`yt-dlp` spawned by the DLL, `SpotifyHelper/src/stream.rs` decodes with symphonia),
   local files and internet radio. Plex (`plex_web.cpp`) is only **now-playing metadata + transport control** of a Plex player
   found through plex.tv; it does not stream Plex audio.

What matters for the PS4: mechanism 1 and the audio half of 2 and 3 are Windows-specific or rely on decrypting Spotify's audio;
the **Web API half of 2 (sign-in, playlists, start/next/pause, now playing)** is plain HTTPS+JSON and portable.

## 2. What the PS4 offers

- The plugin already has a TLS-capable HTTP client: `rs_http()` (`src/core/download.c`: SceNet pool + `sceSslInit` +
  `sceHttpInit`, GET/POST/DELETE, `Authorization: Bearer`, reply in a caller buffer, off the game thread) and a naive `json_str`
  in `features/online/online.c`. Streaming reads are possible with `sceHttpReadData` (as `rs_download`).
- The plugin already has its own audio output: `music.c` (OggVorbis through stb_vorbis + 16-bit WAV, 48 kHz stereo,
  `sceAudioOut` MAIN port, own thread), plus the native MUSIQUE screen filled by `music_ui.c` (rows of local files, the
  `rs_music_request_song` hook routes a picked local row to `music_play`, the game is not called).
- The game's own audio path (`audio_core`, SndPlayer1 process/command) is **not reversed on PS4** (`00_gap_inventory.md` #7;
  `multiplayer_remote_audio.md` is a different part of the engine). Only needed for option 5 below.
- The official Spotify PS4 app (to verify on this console, jailbroken, 11.50, PSN disconnected): it signs in with its own
  Spotify account, shows up as a **Spotify Connect device** in any Spotify client, and the PS4 lets music apps keep playing in
  the background while a game runs (system mix). Open questions for the console: does it start and play with the PSN
  disconnected; does it survive launching the game; does the game's music need to be turned down (in-game music volume, or the
  game opens its music on a `BGM`-type port which the system mutes for background music: not checked, `sceAudioOutOpen` callers
  of the eboot would tell). A plugin cannot reliably launch another app from inside the game; the player starts Spotify first.

### Rule check ("the plugin never contacts EA or PSN")
Spotify is neither: `api.spotify.com` / `accounts.spotify.com` are Spotify's hosts. The rule is not violated, but this is the
first feature that contacts a **third party that is not the project's own server/assets host**. It should be opt-in
(`spotify` config key, off by default; RS_CONFIG as for every option), only run after a refresh token exists, never at
`plugin_load`, logged once. The tests-offline rule (console disconnected from the PSN) is separate: Spotify needs the internet
but not the PSN; whether the Spotify app itself accepts being PSN-signed-out is a console question.

## 3. Legal / DRM limits (be realistic)

- Spotify audio is DRM-encrypted (per-file AES key, delivered only to licensed clients). The legitimate ways to play it:
  Spotify's own apps, the Connect protocol through licensed SDKs, the Web Playback SDK in a browser (Widevine), and
  **remote control through the Web API** (control + metadata, no audio access).
- librespot (ReSkate's helper) is a reverse-engineered client: it decrypts the stream. It works, but it is against Spotify's
  terms, Spotify can break or ban it at any time, and capturing/decrypting DRM audio to feed it into a game is the part a
  fan project should not put in a public repo or a PS4 plugin. Spotify's developer terms also restrict using its content in
  visual media/games and need an app registered by someone (development mode, small allow-list; current quotas and the owner's
  Premium requirement: `à vérifier` at developer.spotify.com before any code).
- Capturing the PS4 Spotify app's output from the game's process: not possible without going into another process/system
  audio (kernel-level, not what GoldHEN plugins do) and pointless: the app already plays.
- Realistic and clean: **Spotify plays itself (official app, on the console, or any Connect device); OrbiSkate only shows
  what plays and sends play/pause/next/pick-a-playlist.** Control endpoints need Premium (Spotify's rule).
- Jellyfin / Plex / local files have no DRM: the user's own content, streamed from the user's own server.
- YouTube: yt-dlp use is against YouTube's terms and breaks regularly; ReSkate ships it as a user-fetched tool. Not
  recommended here, even through a PC client (it would be the PC client's, not the plugin's, problem, but the project would be
  documenting it).

## 4. Options, ranked

| # | Option | What the player gets | Effort | Risk | Verdict |
|---|--------|----------------------|--------|------|---------|
| 0 | Nothing in code: start the Spotify app, then the game; game music volume to 0 | Spotify audio in the background | none | needs the console check above (mix, PSN-off, BGM) | **do first, it decides everything** |
| 1 | **Web API remote control + now playing + playlists in the native MUSIQUE screen**; audio stays in the Spotify PS4 app | Pick a Spotify playlist/track in the game's music screen, see title/artist, next/pause in ADDONS > MUSIC | M (about 700-1000 lines of C, 2-3 sessions + console tests) | TLS roots of the console for Spotify's hosts, Spotify dev-app quotas, no browser on the console for sign-in | **recommended** |
| 2 | PC media bridge (Jellyfin, Plex, local PC folders) streaming PCM to the plugin's own `sceAudioOut` port | Own library streamed over the LAN, shown in the same screen | M-L (Go bridge about 500 lines + plugin stream source about 250) | LAN only, needs the PC on | good second step, section 6 |
| 3 | librespot-style Spotify Connect device inside the plugin (ReSkate's helper ported) | Console as a device, audio in `music.c` | XL (Shannon/AP protocol, audio keys, mDNS, Ogg decode; Rust or C on Orbis) | DRM circumvention + ToS, breaks when Spotify changes, plugin size | **not recommended** |
| 4 | Capture the Spotify app's audio | n/a | not feasible | | **no** |
| 5 | Inject any external audio in the game's own player (`audio_core` hook as ReSkate) | Game's volume/pause/ducking apply, replaces the music screen's carrier songs | L (reverse SndPlayer1 on PS4 first) | needs a PS4 equivalent of the carrier trick | later, only if options 0-2 are not enough; not needed for any of them |

So the existing own-port player (`music.c`) is the right place for audio that the plugin itself decodes (option 2), and
nothing needs `audio_core` for the Spotify route, because the Spotify app is the one making the sound.

## 5. Recommendation and plan for option 1

Step 0 (no code, 10 minutes on the console): run the Spotify PS4 app first, start the game, check (a) Spotify keeps playing
over the game, (b) how to silence the game's own music, (c) the app plays with the PSN disconnected, (d) the console shows up
as a device in the phone's Spotify (Connect). Report the log of what the game does; if (a) fails the whole route is dead and
option 2 is the only one left.

Step 1, plumbing test (trivial, safe, not done in this study): a one-shot `rs_http(GET, "https://api.spotify.com/v1/me", ...)` from
the plugin's own thread, config-gated, logging the status (401 means TLS + network work and a token is missing). The same for
`https://accounts.spotify.com/api/token`. If the console's CA store rejects Spotify's chain, route everything through the PC
bridge of section 6 (plain HTTP on the LAN) instead of disabling certificate checks while sending a bearer token.

Step 2, sign-in (the console has no browser). Candidates, cheapest first:
  a. A tiny PC tool (Go, `pc/spotify-login/`, same loopback-redirect PKCE as `reference/.../spotify_web.cpp`, client id of the
     project's own Spotify dev app, PKCE needs no secret) that writes `spotify.json` (refresh token); the player copies it to
     `/data/OrbiSkate/spotify.json` by FTP (already used for the plugin). The plugin only refreshes the 1 h access token
     (`POST accounts.spotify.com/api/token`, `grant_type=refresh_token`, no secret). No backend needed, fits phase 1 (offline-first).
  b. Later, with phase 2: the backend's existing device pairing (`backend/device.go`: console shows a 6-char code, the player
     approves it on a web page) extended with a Spotify authorize step on the page and a token hand-over to the console.
     Costs a Spotify redirect URI on the backend, and the backend would see the refresh token (state it, or use PKCE verifier
     generated by the console so the backend never keeps it).

Step 3, plugin (`src/features/music/spotify.c`, same style as `music.c`: own thread, atomics, no game calls):
  - poll `GET /v1/me/player` every 3-5 s while the music screen/tab is open (30 s otherwise): device id of the PS4 app, track,
    artist, progress, `is_playing`. Use `fields=` to keep the reply small (the `rs_http` buffer is the caller's).
  - commands: `PUT /v1/me/player/play` (`device_id`, `context_uri` or `uris`, optional `offset`), `/pause`, `POST /next`, `/previous`,
    `PUT /volume`. Target = the device whose name matches the console's Spotify app; if none is active, say it in the status
    string (the app must be running, step 0).
  - playlists: `GET /v1/me/playlists` + first tracks, published to the native screen through the existing `music_ui.c` pipeline
    (DTO builder `make_dto`, `register_row`; local rows are already routed in `request_hook`, a Spotify row would map to
    `play uri`). ReSkate's carrier-song trick (`spotify_station.h`: the game only accepts playlists with a registered song) is
    visible in how `music_ui.c` already registers rows; confirm on console that a row with a foreign "artist - title" is accepted
    (`music_ui.md`, `Local file rows`: still "à vérifier").
  - config: `spotify` on/off in RS_CONFIG; no UI to type secrets.
Step 4 (optional): hook the music screen's native NOW PLAYING/queue widgets with the same strings as the local player.

Not in scope of this step: any audio decoding of Spotify, any change to `reference/`, any address in `src/build/` (nothing here
needs a new eboot address: the screen hooks exist, the rest is network + own thread).

## 6. Jellyfin / Plex / PC folders: PC bridge design ("orbiskate-bridge")

Why a bridge rather than the plugin talking to Jellyfin/Plex directly: no TLS/CA problems on the console (plain HTTP on the
LAN), credentials and server discovery stay on the PC, transcoding to one fixed format, the plugin stays small, and one client
serves all sources.

- **Where**: a Go program in `pc/bridge/` (Go is already the project's backend language and in `tools/go-dl/`), Linux/Windows,
  run by the player on a PC on the same network. Listens on `0.0.0.0:47830` (port to choose), pairing by a shared token printed
  once and written to `/data/OrbiSkate/bridge.json` (or by the PC address in RS_CONFIG; LAN discovery with a UDP broadcast
  `ORBISKATE?` is a nice-to-have).
- **Sources** (plugin interface = one JSON schema, each source behind it):
  - Jellyfin: `POST /Users/AuthenticateByName` once (user/password typed on the PC, token stored on the PC), library via
    `GET /Items?IncludeItemTypes=Audio,MusicAlbum,Playlist`, audio via `GET /Audio/{id}/stream` or `/universal` with a
    transcoding profile (Jellyfin converts to what is asked); cover via `/Items/{id}/Images/Primary`.
  - Plex: PIN sign-in on plex.tv as in `reference/.../plex_web.cpp` (browser on the PC), server found through plex.tv,
    `/library/sections/.../all`, `/playlists`, audio from the part `key` (`/library/parts/...`) or its `music/:/transcode`;
    covers via `/photo/:/transcode`. (ReSkate itself only reads `/status/sessions`; streaming the library is new work.)
  - PC folders: the same scan as `music.c` but for MP3/FLAC/AAC/Opus the plugin cannot decode today.
- **Plugin-facing protocol** (HTTP/1.1, JSON, bearer = pairing token):
  - `GET /v1/playlists` -> `[{id, name, artwork_url?}]`; `GET /v1/playlists/{id}/tracks` -> `[{id, artist, title, ms}]`.
  - `GET /v1/stream/{trackid}` -> **raw PCM s16le 48 kHz stereo**, chunked (about 1.5 Mbit/s, trivial on a LAN, nothing to decode
    in the plugin, no new library; the bridge runs ffmpeg or a Go decoder). Optional `?start=ms` for seeking.
  - `GET /v1/art/{id}` -> JPEG/PNG for the cover if the screen ever shows one.
- **Plugin side**: a third track source in `music.c` next to `ogg`/`wav` (`track.stream`: `sceHttpReadData` into the existing
  `track_frame` pipeline, 48 kHz so no resampling; a small ring buffer to absorb jitter; `g_len` from the list, `g_pos` from
  frames played). Playlists are published to the native screen exactly like local files (`music_ui.c add_local_tracks` analogue).
  Everything stays on the plugin thread; no game function is called; `plugin_load` does no network.
- Failure modes to handle from day one: bridge off (status string), stream stall (underrun = silence, log once), track end
  (next), PC sleeping. Never block the game thread (all calls in the music thread).
- Effort: bridge about 500 lines Go + a Plex/Jellyfin adapter each (about 150 lines each) + plugin about 250 lines + one
  console test round. Can be done before or after option 1; both feed the same screen, so build the screen's "source" notion
  (local / spotify / bridge) once.

## 7. Summary of the answer

Spotify directly on the PS4 is realistic **only as remote control of the installed Spotify app** (Web API, Premium, own dev app,
refresh token provided from a PC once): playlists in the native music screen, now playing, transport. Real audio from Spotify
inside OrbiSkate (librespot-style) is technically possible but DRM/ToS-problematic and very expensive, so no. YouTube: no.
Jellyfin/Plex: yes, with a small LAN bridge feeding the plugin's own audio port, no DRM issue. The game's native audio path
(`audio_core`) is not needed for any recommended option.
