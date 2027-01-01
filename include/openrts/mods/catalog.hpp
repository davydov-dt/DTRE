// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Where script mods come from (docs/mods-api.md §1.4) and their load order
// (§2.5): a folder or ZIP with a mod.json5 at its root.

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include <openrts/core/installation.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/mods/manifest.hpp>

namespace openrts::mods {

// One script mod found: its manifest and its own files. Its script folders
// are read from the mod itself (another layer never replaces them), so it
// has a VFS of its own with the mod's root at the VFS's root; its other
// paths (TRAINS/, ROUTES/ ...) join the game's VFS as any mod's do.
struct ModSource {
    Manifest manifest;
    std::filesystem::path location; // the folder or the .zip
    bool archive = false;
    std::string from;               // "MODS_OPENRTS", "PACKS/base", "PACKS/patch", "openRTS"
    std::shared_ptr<const core::Vfs> files;
};

struct Catalog {
    std::vector<ModSource> mods;
    // What was left out and why, in the interface language.
    std::vector<std::string> problems;
};

// A folder or ZIP as a script mod: nullopt when it has no mod.json5 at its
// root (a plain VFS mod); a problem (and nullopt) when its manifest is wrong
// or names another id than `expected_id` (the folder's or the archive's
// name; empty: any, as a pack's).
[[nodiscard]] std::optional<ModSource> open_mod(const std::filesystem::path& location, const std::string& expected_id,
                                                std::string from, std::vector<std::string>& problems);

// The player's script mods: those of openrts.ini's [Mods] with a mod.json5
// (MODS_OPENRTS/<mod>/ or <mod>.zip), in that order, then the packs with a
// mod.json5 at their root (openRTS's own beside the program, PACKS/base,
// PACKS/patch), by name.
[[nodiscard]] Catalog player_mods(const std::filesystem::path& root, const core::InstallationConfig& config);

// Every mod an installation has, plain and script ones, as the start menu's
// Mods tab lists them: what lies in MODS_OPENRTS and what [Mods] names.
struct InstalledMod {
    std::string file;    // the folder's or the .zip's name, as [Mods] has it
    std::string name;    // mod.json5's or openrts-pack.ini's (empty: neither)
    std::string version; // the same
    bool on = false;     // named in [Mods]
    bool there = true;   // false: named there, but not in MODS_OPENRTS
    bool script = false; // has a mod.json5
    std::string problem; // why the game would leave it out, in the interface language
};

// The mods switched on in their load order, then the rest by name.
[[nodiscard]] std::vector<InstalledMod> installed_mods(const std::filesystem::path& root);

// The server's own list (--mod <id>): each id from MODS_OPENRTS (a folder or
// a .zip of that name) or a pack whose mod.json5 has that id; in the list's order.
[[nodiscard]] Catalog server_mods(const std::filesystem::path& root, const std::vector<std::string>& ids);

// The load order (§2.5): a mod after every mod it depends on, else the
// list's order; a mod whose dependency is missing, too old or in a cycle
// with it is left out (the problem names it); an id given twice is taken
// once (the first); a mod written for another API version is left out.
[[nodiscard]] Catalog load_order(Catalog catalog);

// What a mod's script files are now (mod.json5, locale/, shared/, server/,
// client/, components/; an archive's file as a whole): their names, sizes
// and times as one number, another when any of them changes (the reload's
// watch). 0: the mod is gone.
[[nodiscard]] std::uint64_t script_stamp(const ModSource& mod);

// The settings' values the admin or the player chose (the settings'
// window, docs/mods-api.md §1.2): a JSON5 object { name: value } in
// `<folder>/<mod id>.json5`. The server keeps its admin's in
// <data>/server/mod_settings, the game the player's in <user
// data>/mod_settings: never among a mod's own files (storage.Server).
// Applied over mod.json5's defaults where each still fits its setting (its
// kind, its min and max); the rest are told in `problems` and left.
void apply_saved_settings(Manifest& manifest, const std::filesystem::path& folder, std::vector<std::string>& problems);
// Writes mod `id`'s values that differ from mod.json5's defaults; none:
// the file removed. False and `error` when not written.
bool save_settings(const std::string& id, const std::vector<Setting>& settings, const std::filesystem::path& folder, std::string& error);

} // namespace openrts::mods
