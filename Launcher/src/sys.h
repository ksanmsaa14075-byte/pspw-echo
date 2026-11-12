// SPDX-License-Identifier: GPL-3.0-or-later
// Console services: GoldHEN jailbreak, game detection (CUSA), launch and .pkg install.
// Launch and install follow Itemzflow (GPL-3.0, github.com/LightningMods/Itemzflow: utils.cpp Launch_App,
// installpkg.cpp pkginstall).
#pragma once
#include "progress.h"
#include <string>

namespace sys {
bool init(std::string &err);               // jailbreak + system modules + AppInstUtil; call once, first
bool app_installed(const char *title_id);
bool launch(const char *title_id, std::string &err);
// `hdr`: the first bytes of the package at `url`. Checks it is `title_id`, then hands the URL to BGFT, which downloads
// and installs at once (Remote PKG Installer), and follows it until every byte is in and the app exists, or it fails.
bool install_pkg(const std::string &url, const std::string &hdr, const char *title_id, const Progress &prog, const Cancel &cancel,
                 std::string &err);
void quit();
} // namespace sys
