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
  - **Download update 1.29 (PKG):** <https://files.lbxmb.fr/public/api/resources/download?hash=cgMdEQ6gYrbmtOO5GDrusQ>
- About **3.5 MB** of space for the plugin.
- The console **disconnected from PSN** — the plugin never contacts EA or PSN servers.

**Plugin download →** <https://git.lbxmb.fr/interverti/orbiskate/releases>
That is the **only official download**. Don't trust re-uploads or links sent to you in DMs.

The three parts follow below: **Install**, **In game**, **Updates**, **Contributing**.

---

## Install

The `.prx` is tiny; the whole job is getting it into `/data/GoldHEN/plugins/` and declaring it. Pick the path that suits you.

### Method 1 — FTP from a PC *(recommended)*

1. Download `orbiskate.prx` from the Releases page.
2. Load **GoldHEN** on the console: its FTP server listens on port `2121`.
3. In FileZilla or WinSCP: host = your PS4's IP, port `2121`, user and password empty, connect.
4. Upload `orbiskate.prx` into `/data/GoldHEN/plugins/`.
5. Append this to `/data/GoldHEN/plugins.ini` — **add it at the end, overwrite nothing**, create the file if it is missing:

```ini
[CUSA37423]
/data/GoldHEN/plugins/orbiskate.prx
```

6. Start the game. A notification at boot names the loaded build.

Your PS4's IP: Settings > Network > View Connection Status.

### Method 2 — FTP from your phone

No PC needed: in any FTP client (Material Files, Solid Explorer, an iOS FTP client…) add a server — host = your PS4's IP, port `2121`, anonymous, plain FTP — upload the `.prx` into `/data/GoldHEN/plugins/`, then edit `plugins.ini` with the app's text editor. Phone and console must be on the same Wi-Fi network.

### Method 3 — USB stick + a file manager

Put `orbiskate.prx` at the root of a FAT32/exFAT stick, plug it into the PS4, copy it from `/mnt/usb0` into `/data/GoldHEN/plugins/` with a homebrew file manager (Lapy's PS4 Xplorer, Itemzflow…), then edit `plugins.ini` from the same app. No network needed.

**Whatever the method:** the plugin checks the game's bytes before every patch, so a wrong game update turns that feature off instead of crashing. And no config file is needed — every feature has a built-in default.

---

## In game

- **Menu** — press **L3 + R3**: skater tools (freecam, first person, noclip…), the map, time & weather, and the **ONLINE** page. Menu options are kept in `/data/OrbiSkate/menu.ini`.
- **Online** — turn **Online** on the ONLINE page. The first time, the console shows a **6-character code**: open the OrbiSkate web page, create an account or log in and type the code under "Link a console" (the console stays linked). Then host a session — it takes the map you are on — or join one from the session browser. The session log and the other players' messages show **bottom-right**; the **touchpad** opens the system keyboard; voice chat needs a headset microphone (enable **Voice chat** on the ONLINE page). Players only collide when both have party collision on: `SETTINGS > GAMEPLAY > Skater collision`.
- **Something broken?** The log is `/data/OrbiSkate/orbiskate.log` and GoldHEN's klog. Post it in #help with your game update (1.29 / 1.30 / 1.25) and your plugin version.

---

## Updates

At every start of the game, then every six hours, the plugin reads the `updates.txt` of the [update channel release](https://git.lbxmb.fr/interverti/orbiskate/releases/tag/update): if a newer build exists for your game update, it downloads it from that version's own release, verifies the **SHA-256** and installs it right away — **the next start of the game runs the new build**. The previous build is kept as `/data/GoldHEN/plugins/orbiskate.prx.bak`: if a new one does not boot, copy it back over `orbiskate.prx` with FTP. Updates only apply to a plugin installed as `/data/GoldHEN/plugins/orbiskate.prx`.

**60 fps:** they come from an optimized `initfs_Gen4b` made by Pooka, not from the plugin — install it with GoldHEN's **AFR** plugin (folder `/data/GoldHEN/AFR/CUSA37423`, at the path the game loads that file from). With it, opening the replay editor **crashes the game**, so don't.

## Contributing

Open beta, always looking for contributors — **no jailbroken PS4 needed**: reverse engineering, the Go backend, the PC mod tools, documentation and bug reports are all just as useful. Issues: <https://git.lbxmb.fr/interverti/orbiskate/issues>

**Stuck? Check #faq, then post in #help.**
