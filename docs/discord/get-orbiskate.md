# #get-orbiskate

Four messages, in order — one per `---` block, each under Discord's 2000-character limit.
Paste them one by one, then pin the first.

---

# 🛹 Get OrbiSkate

OrbiSkate is a **GoldHEN plugin (`.prx`)** that ports [ReSkate](https://github.com/Dingo-Shenanigans/ReSkate) to **skate. on PS4**: play without EA's servers, keep your profile, skater and progression saved locally in `/data/OrbiSkate/`, and join friends in online sessions. Fan project, GPL-3.0, **not affiliated** with Electronic Arts or Full Circle.

> **Open beta.** Expect crashes and **back up your saves** before you start.

## You need

- A PS4 jailbroken with **GoldHEN** (developed on firmware 11.50).
- **skate. `CUSA37423`** (US) on **game update 1.29** — the only stable, well-supported version. **1.30** is broken, **1.25** is no longer developed.
  - The launcher installs it for you. Manual download (PKG): <https://files.lbxmb.fr/public/api/resources/download?hash=cgMdEQ6gYrbmtOO5GDrusQ>
- About **3.5 MB** of space for the plugin.
- The console **disconnected from PSN** — the plugin never contacts EA or PSN servers.

**Launcher and plugin download →** <https://git.lbxmb.fr/interverti/orbiskate/releases>
That is the **only official download**. Don't trust re-uploads or links sent to you in DMs.

The three parts follow below: **Install**, **In game**, **Updates**, **Contributing**.

---

## Install

Before anything: in GoldHEN **Plugin Settings**, enable **Enable Plugins Loader** and **Enable Game Patch Plugin**. If you can't enable **Enable Game Patch Plugin**, download <https://lbxmb.fr/ressources/goldhen-gamepatch-prx> and upload it to `/data/GoldHEN/plugins/`.

### Main method — the OrbiSkate Launcher *(recommended)*

1. Download `orbiskate-launcher.pkg` from the Releases page.
2. Install it with GoldHEN's **Package Installer** (from a USB stick, or put it in `/data/pkg/` over FTP).
3. Open **OrbiSkate Launcher** from the home screen.
4. No game yet? **INSTALL GAME** downloads and installs skate. 1.29 (~15 GB).
5. **PLAY**: the launcher installs the plugin, declares it in `plugins.ini`, and starts the game.

A notification at boot names the loaded build. The **UPDATE** tile fetches the newest plugin.

### Manual method — FTP

1. Download `orbiskate.prx` from the Releases page.
2. Load GoldHEN; connect FileZilla, WinSCP or a phone FTP app: host = your PS4's IP, port `2121`, anonymous.
3. Upload `orbiskate.prx` into `/data/GoldHEN/plugins/`.
4. Append this to `/data/GoldHEN/plugins.ini`, **at the end, overwrite nothing** (create it if missing):

```ini
[CUSA37423]
/data/GoldHEN/plugins/orbiskate.prx
```

Your PS4's IP: Settings > Network > View Connection Status.

**Whatever the method:** the plugin checks the game's bytes before every patch, so a wrong game update turns that feature off instead of crashing. No config file is needed.

---

## In game

- **Menu** — press **L3 + R3**: skater tools (freecam, first person, noclip…), the map, time & weather, and the **ONLINE** page. Menu options are kept in `/data/OrbiSkate/menu.ini`.
- **Online** — turn **Online** on the ONLINE page. The first time, the console shows a **6-character code**: open the OrbiSkate web page, create an account or log in and type the code under "Link a console" (the console stays linked). Then host a session — it takes the map you are on — or join one from the session browser. The session log and the other players' messages show **bottom-right**; the **touchpad** opens the system keyboard; voice chat needs a headset microphone (enable **Voice chat** on the ONLINE page). Players only collide when both have party collision on: `SETTINGS > GAMEPLAY > Skater collision`.
- **Something broken?** The log is `/data/OrbiSkate/orbiskate.log` and GoldHEN's klog. Post it in #help with your game update (1.29 / 1.30 / 1.25) and your plugin version.

---

## Updates

At every start of the game, then every six hours, the plugin reads the `updates.txt` of the [update channel release](https://git.lbxmb.fr/interverti/orbiskate/releases/tag/update): if a newer build exists for your game update, it downloads it from that version's own release, verifies the **SHA-256** and installs it right away — **the next start of the game runs the new build**. The previous build is kept as `/data/GoldHEN/plugins/orbiskate.prx.bak`: if a new one does not boot, copy it back over `orbiskate.prx` with FTP. Updates only apply to a plugin installed as `/data/GoldHEN/plugins/orbiskate.prx`.

The launcher does not update itself: when a newer one is announced, its home screen says so. Install the new `orbiskate-launcher.pkg` from the Releases page over the old one.

**60 fps:** they come from an optimized `initfs_Gen4b` made by Pooka, not from the plugin — install it with GoldHEN's **AFR** plugin (folder `/data/GoldHEN/AFR/CUSA37423`, at the path the game loads that file from). With it, opening the replay editor **crashes the game**, so don't.

## Contributing

Open beta, always looking for contributors — **no jailbroken PS4 needed**: reverse engineering, the Go backend, the PC mod tools, documentation and bug reports are all just as useful. Issues: <https://git.lbxmb.fr/interverti/orbiskate/issues>

**Stuck? Check #faq, then post in #help.**
