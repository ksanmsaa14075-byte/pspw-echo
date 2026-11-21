<img src="assets/orbiskate_banner.png" alt="OrbiSkate" width="100%">

<h1 align="center">OrbiSkate</h1>

<p align="center"><b>Play skate. on a jailbroken PS4 without EA's servers, alone or online with friends.</b></p>

<p align="center">
  <a href="https://git.lbxmb.fr/interverti/orbiskate/actions"><img src="https://img.shields.io/badge/build-Forgejo%20CI-609926?logo=forgejo&logoColor=white" alt="Build"></a>
  <img src="https://img.shields.io/badge/platform-PS4%20%7C%20GoldHEN-0070d1?logo=playstation&logoColor=white" alt="Platform">
  <img src="https://img.shields.io/badge/game-1.29-0a8aff" alt="Game update">
  <a href="https://git.lbxmb.fr/interverti/orbiskate/src/branch/main/LICENSE"><img src="https://img.shields.io/badge/license-GPL--3.0-blue" alt="License"></a>
  <img src="https://img.shields.io/badge/status-open%20beta-orange" alt="Status">
</p>

<p align="center">
  <a href="#roadmap">Roadmap</a> ·
  <a href="#requirements">Requirements</a> ·
  <a href="#installation">Installation</a> ·
  <a href="#playing">Playing</a> ·
  <a href="#building">Building</a> ·
  <a href="https://git.lbxmb.fr/interverti/orbiskate/src/branch/main/docs/readme/fr/readme.md">🇫🇷 Français</a>
</p>

OrbiSkate is a GoldHEN plugin (`.prx`) that ports the features of
[ReSkate](https://github.com/Dingo-Shenanigans/ReSkate), the PC project, to skate. on PS4.

> [!WARNING]
> **Open beta.** OrbiSkate is an experimental plugin in open beta and is looking for active contributors: expect
> crashes, and back up your saves. It is a fan project, not affiliated with Electronic Arts or Full Circle.

## Roadmap

Phase 1 works on a console; phases 2 to 4 now move forward side by side.

| Phase | Goal | Status |
|---|---|---|
| 1. Offline | The game boots and plays without EA's servers. Profile, skater and progression are saved locally in `/data/OrbiSkate/`. | ✅ Done |
| 2. Online | Our own backend ([`backend/`](backend/README.md)) replaces ReSkateServer and Steam: accounts, console linking, game sessions and a UDP relay that carries the players' skaters. | 🚧 In progress |
| 3. Mods | Load modified files through file redirection. The launcher downloads the mods, the plugin merges them on the console. | 🚧 In progress |
| 4. Custom maps | Load and share maps that are not in the game. | 🚧 In progress |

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
| Text chat and session log (bottom-right corner, the touchpad types) | ✅ Works on console |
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

- A PS4 running GoldHEN or PS5 running NexHEN or any HEN who supports PS4 prx.
- skate. `CUSA37423` (US). Supported game updates:
  - **1.29**: the only stable, well-supported version. [Download](https://files.lbxmb.fr/public/api/resources/download?hash=cgMdEQ6gYrbmtOO5GDrusQ) **(merged game base and 1.29 update, you only need this pkg for the game itself, backported to 9.00, wont work on a lower firmware)**
  - **1.30**: broken.
  - **1.25**: no longer developed, may be unstable.

  The plugin checks the game's bytes before every patch and turns a feature off if they do not match.
- Keep the console disconnected from PSN while testing. The plugin never contacts EA or PSN servers.

## PS4 Installation using GoldHEN

1. Download the `orbiskate.prx` on the
   [Releases page](https://git.lbxmb.fr/interverti/orbiskate/releases).
2. Copy `orbiskate.prx` to `/data/GoldHEN/plugins/` on the console (GoldHEN FTP, port `2121`).
3. Declare it in `/data/GoldHEN/plugins.ini`:

   ```ini
   [CUSA37423]
   /data/GoldHEN/plugins/orbiskate.prx
   ```

4. Start the game. No configuration is needed.

## Playing

### The menu

Press **L3 + R3** in game (changeable in Settings > Controls: L2 + D-pad right or your own button combo) to open the OrbiSkate menu (a notification reminds you at start-up). It holds the skater tools (freecam,
first person, noclip and more), the map, time and weather, and the **ONLINE** page.

### Online

1. On the **ONLINE** page, turn **Online** on.
2. The first time, the console shows a 6-character code (in a notification and in the menu).
   Open the OrbiSkate web page, create an account or log in, and type the code under "Link a console". The console stays linked.
3. Host a session (it takes the map you are on) or join one from the session browser.

The session's log and the other players' messages show in the bottom-right corner; **touchpad** opens the system keyboard to
say something. Hold **L1+R1** and press **D-pad up / down** to scroll back through the last 100 lines (the game gets no input meanwhile). Voice chat needs a headset with a microphone: turn it on with **Voice chat** on the **ONLINE** page. In a session, press **INVITE** next to a friend on the **ONLINE** page (STATUS > FRIENDS): they get a notification and a **JOIN** button on SESSION > INVITES.
Players collide only if both have party collision on (**SETTINGS > GAMEPLAY > Skater collision** in the OrbiSkate menu).

### Discord status

Like ReSkate, your Discord profile can show where you skate ("On San Vansterdam") and whether you are solo or in a session,
with its player count. It does not need **Online**, only an internet connection.

1. On the **ONLINE** page, in the **DISCORD** card, press **Link Discord**.
2. Open **discord.com/activate** while logged in to your Discord account and type the code shown (notification and menu).
   The console stays linked to that account; **Unlink Discord** forgets it.

**Discord status** turns it off without unlinking. To quit, use **QUIT GAME** on the menu's home page (press it twice): it
clears your Discord status at once, then closes the game. Closed any other way (PS button, rest mode), the PS4 gives the
plugin no chance to clear it, and Discord drops it only 20 minutes later.

### Settings

Every feature has a built-in default, listed in `RS_CONFIG` in [`src/core/config.c`](src/core/config.c): the plugin works without any
config file. Options changed in the menu are kept in `/data/OrbiSkate/menu.ini`.

The plugin writes its log to `/data/OrbiSkate/orbiskate.log` and to the GoldHEN klog.

### Updates

At every start of the game, then every six hours, the plugin reads the `updates.txt` asset of the
[update channel release](https://git.lbxmb.fr/interverti/orbiskate/releases/tag/update) and compares the version there with
its own. When a newer build is published for the same game update, it downloads it from that version's own release,
verifies its SHA-256 and installs it right away: the copy this session already loaded stays alive, so **the next start of
the game runs the new build**. The previous build is kept as `/data/GoldHEN/plugins/orbiskate.prx.bak`: if a
new build does not boot, copy that file back over `orbiskate.prx` with FTP.

The notifications after loading say which build is running, how to open the menu, then the result of the check:
`version 0.1.0 - already up to date`, or `version 0.2.0 - updating` and `Relaunch your game to apply the update`.

The HOME page shows the version and the state of the check; **Cross** checks again right away. `update_check=0` turns the
check off and `auto_update=0` only announces a new build (see `RS_CONFIG` below). Only a plugin installed under
`/data/GoldHEN/plugins/orbiskate.prx` is updated by itself: under another name, the update is skipped.

## Building

The reference build is the Forgejo CI ([`.forgejo/workflows/build.yml`](.forgejo/workflows/build.yml)), on every push and pull request to `main`.

To build locally (Linux, `clang-18` and `ld.lld`):

```bash
bash scripts/ci/setup-toolchain.sh   # pinned OpenOrbis toolchain and GoldHEN SDK, installed into tools/
make                                 # produces build/1.29/orbiskate.prx (GAME_VER=1.25|1.29|1.30, default 1.29)
```

The backend is a single Go program; see [`backend/README.md`](backend/README.md) to build and host it.

### Releasing

The version lives in [`src/core/version.h`](src/core/version.h): bump `RS_VERSION` and `RS_VERSION_HEX`, commit, then push the
tag `v<version>`. The [release workflow](.forgejo/workflows/release.yml) builds game update 1.29, refuses a tag that does not
match the version, publishes the release `v<version>` with `orbiskate.prx` and `updates.txt` attached, then replaces
the assets of the `update` channel release. Both the manifest a console reads and the build it names are release assets;
nothing is committed to the tree, and no other repository has to be pushed to.

The workflow needs a `ORBISKATE_TOKEN` secret: a personal access token (`write:repository`) created on
`Settings → Applications`. Whoever owns the token is the author of the release, so a personal one puts a real name on it
where the automatic Actions token would show `Ghost`. Without it the workflow stops before creating anything.

The backend is released on its own: `make -C backend dist`, publish the binary to the assets repository, then reinstall the
server from the panel (its egg downloads the binary on install).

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
- Reverse-engineering notes live in [`notes/re/`](https://git.lbxmb.fr/interverti/orbiskate/src/branch/main/notes/re/); the working method is described in [`CLAUDE.md`](https://git.lbxmb.fr/interverti/orbiskate/src/branch/main/CLAUDE.md).

## Credits and license

OrbiSkate is derived from [ReSkate](https://github.com/Dingo-Shenanigans/ReSkate) by Dingo Shenanigans and is released
under the [GPL-3.0](https://git.lbxmb.fr/interverti/orbiskate/src/branch/main/LICENSE). Built with the [OpenOrbis PS4 Toolchain](https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain),
the [GoldHEN Plugins SDK](https://github.com/GoldHEN/GoldHEN_Plugins_SDK) and [Dear ImGui](https://github.com/ocornut/imgui).

### People

- [interverti](https://git.lbxmb.fr/interverti)
- [Ex](https://git.lbxmb.fr/Exxx)
- [wra111th](https://git.lbxmb.fr/WRA111TH) — fixed shadPS4 so skate. runs.
- [Pooka](https://git.lbxmb.fr/pooka) — made an optimized initfs.

skate. is a trademark of Electronic Arts.

---

This project was made using AI Agents (Mainly Claude, Local AI, Big Pickle (Open Code)).
