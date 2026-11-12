// SPDX-License-Identifier: GPL-3.0-or-later
// Mod profiles (port of ReSkate Launcher/mod_profiles.*): named sets of mods (which are on, in what order, at what
// version), saved in MODS_DIR/profiles.json. A profile travels as r2modman does it: export.r2x (YAML) in a zip, and a
// code naming that zip on Thunderstore's profile service. Pure logic, no UI, no network (see mods_panel.cpp).
#pragma once
#include <string>
#include <string_view>
#include <vector>

namespace profiles {

struct ProfileMod {
    std::string name;    // mod folder: Namespace-Name
    std::string version; // Major.Minor.Patch
    bool enabled = true;
};

struct Profile {
    std::string name;
    std::vector<ProfileMod> mods; // highest priority first
};

struct Store {
    std::string active; // last profile loaded or saved
    bool keep_others = false; // loading leaves the mods a profile does not name as they are
    std::vector<Profile> list;
    Profile *find(std::string_view name);
    std::string free_name(std::string_view wanted) const; // `wanted`, `wanted (2)`...
};

constexpr size_t kMaxProfiles = 64, kMaxMods = 2000, kMaxName = 48;
bool valid_name(std::string_view name);
std::string clean_name(std::string_view name); // refused characters dropped, cut to length, "Profile" if empty

Store load();                 // missing or unreadable file = no profiles
bool save(const Store &s);

struct Applied {
    std::vector<ProfileMod> order;   // every installed mod, new load order and switches
    std::vector<ProfileMod> missing; // enabled in the profile but not installed
};
Applied apply(const Profile &p, const std::vector<ProfileMod> &installed, bool keep_others);
// Loading `p` would change nothing.
bool in_use(const Profile &p, const std::vector<ProfileMod> &installed, bool keep_others);

// Thunderstore profile service: POST create_url() with code_payload(), answer {"key":"<code>"}; GET get_url(code).
const char *create_url();
std::string get_url(const std::string &code);
std::string code_payload(const Profile &p);
bool parse_code_payload(const std::string &payload, Profile &out, std::string &err);
bool parse_created_code(const std::string &json, std::string &code, std::string &err);
bool valid_code(std::string_view code);
// Self-check of the YAML/zip/base64 round trip (used by nothing at run time; see tests/ if built on a host).
bool roundtrip_ok();

} // namespace profiles
