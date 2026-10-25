<img src="assets/orbiskate_banner.png" alt="OrbiSkate" width="100%">

<h1 align="center">OrbiSkate</h1>

<p align="center"><b>Play skate. on a jailbroken PS4 without EA's servers, alone or online with friends.</b></p>

<p align="center">
  <a href="https://git.lbxmb.fr/interverti/orbiskate/actions"><img src="https://img.shields.io/badge/build-Forgejo%20CI-609926?logo=forgejo&logoColor=white" alt="Build"></a>
  <img src="https://img.shields.io/badge/platform-PS4%20%7C%20GoldHEN-0070d1?logo=playstation&logoColor=white" alt="Platform">
  <img src="https://img.shields.io/badge/game-1.29-0a8aff" alt="Game update">
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-GPL--3.0-blue" alt="License"></a>
  <img src="https://img.shields.io/badge/status-open%20beta-orange" alt="Status">
</p>

<p align="center">
  <a href="#roadmap">Roadmap</a> ·
  <a href="#requirements">Requirements</a> ·
  <a href="#installation">Installation</a> ·
  <a href="#playing">Playing</a> ·
  <a href="#building">Building</a> ·
  <a href="docs/readme/fr/readme.md">🇫🇷 Français</a>
</p>

OrbiSkate is a GoldHEN plugin (`.prx`) that ports the features of
[ReSkate](https://github.com/Dingo-Shenanigans/ReSkate), the PC project, to skate. on PS4.

> [!WARNING]
> **Open beta.** OrbiSkate is an experimental plugin in open beta and is looking for active contributors: expect
> crashes, and back up your saves. It is a fan project, not affiliated with Electronic Arts or Full Circle.

## Roadmap

Each phase starts only once the previous one works on a console.

| Phase | Goal | Status |
|---|---|---|
| 1. Offline | The game boots and plays without EA's servers. Profile, skater and progression are saved locally in `/data/OrbiSkate/`. | ✅ Done |
| 2. Online | Our own backend ([`backend/`](backend/README.md)) replaces ReSkateServer and Steam: accounts, console linking, game sessions and a UDP relay that carries the players' skaters. | 🚧 In progress |
| 3. Mods | Load modified files through file redirection. Mods are merged on PC, the console only loads the result. | Planned |
| 4. Custom maps | Load and share maps that are not in the game. | Planned |

### Phase 2 in detail

| Feature | Status |
|---|---|
| Account and console linking (short code typed on the web page) | ✅ Works on console |
| Sessions: browser, hosting (name, player count, password), joining, kick and close | ✅ Works on console |
| UDP relay | ✅ Works on console |
| Other players' skaters, animated, at 20 poses a second | ✅ Works on console |
| Their outfits | ✅ Works on console |
| Their skateboards | ✅ Works on console |
| Objects placed in a session, shared by everyone | ✅ Works on console |
| Nametags (name and distance over each player) | ✅ Works on console |
| Text chat and session log (bottom-right corner, the touchpad types) | 🧪 Written, not tested yet |
| PLAYERS card in the menu | ✅ Works on console |
| Their skateboards' design and the deck's movement (16 bones) | ✅ Works on console |
| Everyone on the host's map | ✅ Works on console |
| Spectating a player | ✅ Works on console |
| Proximity voice chat (headset microphone) | 🧪 Written, not tested yet (microphone and audio port open on console) |
| Players colliding with each other | ✅ Works on console |
| Other players' skater sounds | 🔍 Reverse engineering started |
| Their visual effects | ⏳ Not started |
| Lighter far-away players (performance) | ⏳ Not started |

## Requirements

- A PS4 running GoldHEN (developed on firmware 11.50).
- skate. `CUSA37423` (US). Supported game updates:
  - **1.29**: the only stable, well-supported version.
  - **1.30**: broken.
  - **1.25**: no longer developed, may be unstable.

  The plugin checks the game's bytes before every patch and turns a feature off if they do not match.
- The console disconnected from PSN while testing. The plugin never contacts EA or PSN servers.

## Installation

1. Download the `orbiskate-<version>` artifact matching your game update (e.g. `orbiskate-1.29`) from the latest successful run on the
   [Actions page](https://git.lbxmb.fr/interverti/orbiskate/actions).
2. Copy `orbiskate.prx` to `/data/GoldHEN/plugins/` on the console (GoldHEN FTP, port `2121`).
3. Declare it in `/data/GoldHEN/plugins.ini`:

   ```ini
   [CUSA37423]
   /data/GoldHEN/plugins/orbiskate.prx
   ```

4. Start the game. No configuration is needed.

## Playing

### The menu

Press **L3 + R3** in game to open the OrbiSkate menu (a notification reminds you at start-up). It holds the skater tools (freecam,
first person, noclip and more), the map, time and weather, and the **ONLINE** page.

### Online

1. On the **ONLINE** page, turn **Online** on.
2. The first time, the console shows a 6-character code (in a notification and in the menu).
   Open the OrbiSkate web page, create an account or log in, and type the code under "Link a console". The console stays linked.
3. Host a session (it takes the map you are on) or join one from the session browser.

The session's log and the other players' messages show in the bottom-right corner; **touchpad** opens the system keyboard to
say something. Voice chat needs a headset with a microphone: turn it on with **Voice chat** on the **ONLINE** page.
Players collide only if both have party collision on (**SETTINGS > GAMEPLAY > Skater collision** in the OrbiSkate menu).

### 60 fps (replay editor disabled)

60 fps comes from an optimized `initfs_Gen4b` made by [Pooka](https://git.lbxmb.fr/pooka), not from the plugin. It is game data, so
it is not shipped here: install it on the console with the GoldHEN **AFR** plugin (Application File Redirector). Create the game's
folder under `/data/GoldHEN/AFR/` (`CUSA37423`) and put `initfs_Gen4b` there, at the path the game loads it from; AFR then serves
that file instead of the one in the game data. The FRAME RATE card in the menu only reports it.

This initfs keeps the game much closer to 60 fps, but it **disables the replay editor**: opening it crashes the game and locks it
at 30 fps. Pooka is looking into it; until then, stay out of the replay editor.

### Settings

Every feature has a built-in default, listed in `RS_CONFIG` in [`src/core/config.c`](src/core/config.c): the plugin works without any
config file. Options changed in the menu are kept in `/data/OrbiSkate/menu.ini`.

The plugin writes its log to `/data/OrbiSkate/orbiskate.log` and to the GoldHEN klog.

## Building

The reference build is the Forgejo CI ([`.forgejo/workflows/build.yml`](.forgejo/workflows/build.yml)), on every push and pull request to `main`.

To build locally (Linux, `clang-18` and `ld.lld`):

```bash
bash scripts/ci/setup-toolchain.sh   # pinned OpenOrbis toolchain and GoldHEN SDK, installed into tools/
make                                 # produces build/1.29/orbiskate.prx (GAME_VER=1.25|1.29|1.30, default 1.29)
```

The backend is a single Go program; see [`backend/README.md`](backend/README.md) to build and host it.

## Repository layout

<details>
<summary>Show the tree</summary>

```
src/plugin/                GoldHEN plugin entry point (plugin_load, init order)
src/core/                  log, RS_CONFIG options, guarded memory reads, address sites, patches and hooks
src/runtime/               client tick, level requests, menu (session join), expression hooks, diagnostics
src/features/boot/         offline boot: OnlineEnabled patches, character readiness, PlayGo chunks
src/features/profile/      local profile: save database (one file per table), settings, outfits, onboarding, news
src/features/progression/  challenges, missions, entitlement triggers, neighborhoods, travel
src/features/online/       backend client: linking, sessions, relay, host's map
src/features/multiplayer/  other players: skaters, boards, outfits, objects, nametags, spectate, voice, collision
src/features/skater/       freecam, first person, noclip, no bail and other skater tools
src/features/world/        time of day, fog, crowds
src/features/debug_ui/     the in-game menu (Dear ImGui)
src/build/ps4-<ver>/       every address and signature tied to an eboot (1.25, 1.29, 1.30)
backend/                   online backend (Go): accounts, console linking, sessions, UDP relay
pc/catalog/                PC tools: challenge, cosmetic and travel catalogs from the ReSkate content cache
notes/re/                  reverse-engineering notes, one per identified function
reference/ReSkate/         the PC project, as a read-only git submodule
scripts/                   CI toolchain setup, deployment to the console
```

</details>

## Contributing

OrbiSkate is in **open beta** and actively looking for contributors. You do not need a jailbroken PS4 to help: reverse
engineering, the Go backend, the PC mod tools, the documentation and bug reports are just as useful.

- Repository and issue tracker: <https://git.lbxmb.fr/interverti/orbiskate/issues>
- Open an issue before a large change; keep pull requests to one feature at a time and say what you tested on console.
- Reverse-engineering notes live in [`notes/re/`](notes/re/); the working method is described in [`CLAUDE.md`](CLAUDE.md).

## Credits and license

OrbiSkate is derived from [ReSkate](https://github.com/Dingo-Shenanigans/ReSkate) by Dingo Shenanigans and is released
under the [GPL-3.0](LICENSE). Built with the [OpenOrbis PS4 Toolchain](https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain),
the [GoldHEN Plugins SDK](https://github.com/GoldHEN/GoldHEN_Plugins_SDK) and [Dear ImGui](https://github.com/ocornut/imgui).

### People

- [interverti](https://git.lbxmb.fr/interverti)
- [Ex](https://git.lbxmb.fr/Exxx)
- [wra111th](https://git.lbxmb.fr/WRA111TH) — fixed shadPS4 so skate. runs.
- [Pooka](https://git.lbxmb.fr/pooka) — made an optimized initfs.

skate. is a trademark of Electronic Arts.

---

This project was made using AI Agents (Mainly Claude, Local AI, Big Pickle (Open Code)).
