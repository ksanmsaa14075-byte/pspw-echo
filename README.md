<img src="assets/orbiskate_banner.png" alt="OrbiSkate" width="100%">

<h1 align="center">OrbiSkate</h1>

<p align="center"><b>Play skate. on a jailbroken PS4 without EA's servers.</b></p>

<p align="center">
  <a href="https://git.lbxmb.fr/interverti/orbiskate/actions"><img src="https://img.shields.io/badge/build-Forgejo%20CI-609926?logo=forgejo&logoColor=white" alt="Build"></a>
  <img src="https://img.shields.io/badge/platform-PS4%20%7C%20GoldHEN-0070d1?logo=playstation&logoColor=white" alt="Platform">
  <img src="https://img.shields.io/badge/game-1.29-0a8aff" alt="Game update">
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-GPL--3.0-blue" alt="License"></a>
  <img src="https://img.shields.io/badge/status-work%20in%20progress-orange" alt="Status">
</p>

<p align="center">
  <a href="#roadmap">Roadmap</a> ·
  <a href="#requirements">Requirements</a> ·
  <a href="#installation">Installation</a> ·
  <a href="#building">Building</a> ·
  <a href="docs/readme/fr/readme.md">🇫🇷 Français</a>
</p>

OrbiSkate is a GoldHEN plugin (`.prx`) that ports the features of
[ReSkate](https://github.com/Dingo-Shenanigans/ReSkate), the PC project, to skate. on PS4.

> [!WARNING]
> Work in progress. OrbiSkate is an early, experimental plugin: expect crashes, and back up your saves.
> It is a fan project, not affiliated with Electronic Arts or Full Circle.

## Roadmap

Each phase starts only once the previous one works on a console.

| Phase | Goal | Status |
|---|---|---|
| 1. Offline | The game boots and plays without EA's servers. Profile, skater and progression are saved locally in `/data/OrbiSkate/`. | In progress |
| 2. Custom server | Our own backend (`backend/`) replaces ReSkateServer and Steam: accounts (a console is linked to an account with a short code entered on a web page), game sessions and a UDP relay. The plugin side (login, relay transport) is being written; carrying players' skaters through the relay is not done yet. | In progress |
| 3. Mods | Load modified files through file redirection. Mods are merged on PC, the console only loads the result. | Planned |
| 4. Custom maps | | Planned |

## Requirements

- A PS4 running GoldHEN (developed on firmware 11.50).
- skate. `CUSA37423` (US). Supported game updates:
  - **1.29**: the only stable, well-supported version.
  - **1.30**: broken.
  - **1.25**: no longer developed, may be unstable.

  The plugin checks the game's bytes and disables itself if they do not match.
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

## Configuration

Every feature has a built-in default: the plugin works without any config file.
The keys and their defaults are listed in `RS_CONFIG` in [`src/core/config.c`](src/core/config.c). They change often while phase 1 is in progress.

To override a default, for testing, create `/data/OrbiSkate/config.ini` with one `key=1` (on) or `key=0` (off) per line.
`#` starts a comment. Keys not in the file keep their default.

The plugin writes its log to `/data/OrbiSkate/orbiskate.log` and to the GoldHEN klog.

## Building

The reference build is the Forgejo CI ([`.forgejo/workflows/build.yml`](.forgejo/workflows/build.yml)), on every push and pull request to `main`.

To build locally (Linux, `clang-18` and `ld.lld`):

```bash
bash scripts/ci/setup-toolchain.sh   # pinned OpenOrbis toolchain and GoldHEN SDK, installed into tools/
make                                 # produces build/1.29/orbiskate.prx (GAME_VER=1.25|1.29|1.30, default 1.29)
```

## Repository layout

<details>
<summary>Show the tree</summary>

```
src/plugin/            GoldHEN plugin entry point (plugin_load, init order)
src/core/              log, RS_CONFIG options, guarded memory reads, address sites, patches and hooks
src/runtime/           client tick, level requests, menu (session join), expression hooks, diagnostics
src/features/boot/     offline boot: OnlineEnabled patches, character readiness, PlayGo chunks
src/features/profile/  local profile: save database (one file per table), settings, outfits, onboarding, news
src/features/progression/  challenges, missions, entitlement triggers, neighborhoods
src/build/ps4-<ver>/   every address and signature tied to an eboot (1.25, 1.29, 1.30)
pc/catalog/            PC tool: challenge catalog (challenges.json) from the ReSkate content cache
notes/re/              reverse-engineering notes, one per identified function
reference/ReSkate/     the PC project, as a read-only git submodule
scripts/ci/            toolchain setup shared by the CI and local builds
```

</details>

## Credits and license

OrbiSkate is derived from [ReSkate](https://github.com/Dingo-Shenanigans/ReSkate) by Dingo Shenanigans and is released
under the [GPL-3.0](LICENSE). Built with the [OpenOrbis PS4 Toolchain](https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain)
and the [GoldHEN Plugins SDK](https://github.com/GoldHEN/GoldHEN_Plugins_SDK).

skate. is a trademark of Electronic Arts. No game file is distributed with this project.
