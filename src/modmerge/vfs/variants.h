// SPDX-License-Identifier: GPL-3.0-or-later
// Mods with variants, port of ReSkate Engine/Vfs/mod_list.h Variants and mod_catalog.cpp (variants_inside, the choice
// file, the expansion of the load list). reskate-plugin.json:
//   "variants": {"folder": "decks", "order": ["standard", "wide"], "displaces": ["..._bundlereftable"]}
// Each <folder>/<name>/ with a layout.toc is the variant <name>, laid out like a mod folder. One variant of each mod
// loads, above every other mod; the mod's other variants, and every mod whose layout lists a bundle in "displaces" (the
// mod's own too), are set aside for the run. Not ported: "variant_additions" (native admission check) and the
// disabled-mod archive placement ReSkate uses to switch variants without a restart.
#pragma once
#include <optional>
#include <string>
#include <utility>
#include <vector>

// The choices, {"<mod folder, lower case>": "<variant>"}, beside the mods folder (ReSkate: %LOCALAPPDATA%/ReSkate).
#ifndef RS_VARIANTS_FILE // a host test points it elsewhere
#define RS_VARIANTS_FILE "/data/OrbiSkate/variants.json"
#endif

namespace mm::vfs {
struct Variants {
    std::string folder;
    std::vector<std::string> order, displaces;
};

// The mod's declaration in <mod>/reskate-plugin.json; none when it has none or it is malformed (`issue` says why).
std::optional<Variants> declared_variants(const std::string &mod, std::string *issue = nullptr);
// The variants in the mod's folder: lower-case name and folder path, "order" first, then the others by name.
std::vector<std::pair<std::string, std::string>> variants_inside(const std::string &mod, const Variants &declared);
std::string chosen_variant(const std::string &mod_name); // "" when none was chosen
bool save_variant(const std::string &mod_name, const std::string &variant);
std::string variant_in_play(const std::string &mod_name); // what the last with_variants gave the merge, "" if none

// The merge's load list from mods.json's enabled folders (highest priority first): each enabled mod's chosen variant
// (else the first of "order", else any) as "<mod>/<folder>/<variant>", first of all, and what it sets aside left out.
std::vector<std::string> with_variants(const std::string &mods, std::vector<std::string> enabled);
} // namespace mm::vfs
