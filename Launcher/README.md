# OrbiSkate Launcher

PS4 homebrew (OpenOrbis, GPL-3.0) for skate. (`CUSA37423`): launches the game, installs it from a `.pkg` when missing,
updates the OrbiSkate plugin, and manages Thunderstore mods (`/data/OrbiSkate/mods/<Namespace-Name>/`, `.disabled` marker = off).

Launch and install follow [Itemzflow](https://github.com/LightningMods/Itemzflow) (GPL-3.0).

## Build

    bash Launcher/scripts/fetch-deps.sh   # miniz + OpenSSL 1.1 (for PkgTool.Core), sha256-pinned
    bash scripts/ci/setup-toolchain.sh    # OpenOrbis
    make -C Launcher                      # build/IV0000-ORBI00001_00-ORBISKATELAUNCH0.pkg

CI: `.forgejo/workflows/launcher.yml`. The PKG is uploaded only on a manual run with `artifact` ticked.

## Game package

URL: `/data/OrbiSkate/game_pkg_url.txt` if present, else the one built in (`src/config.h`, `make GAME_PKG_URL=https://...`).
Like Remote PKG Installer, the launcher reads the PKG header (HTTP range), then hands the URL to BGFT, which downloads
and installs at the same time (the task shows in the system Downloads list). The server must accept range requests.
