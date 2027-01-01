// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <openrts/core/vfs.hpp>

namespace openrts::core {

// Settings from `<installation>/openrts.ini` (all optional):
//
//   [Vfs]
//   Folders = ROUTES, TRAINS, GLOBAL, SOUND, GUI   ; content folders on disk
//   HotReload = 1
//   ReconcileSeconds = 180
//   [Mods]
//   1 = HD_Kuban_Textures        ; MODS_OPENRTS/HD_Kuban_Textures/
//   2 = VL80k_Sounds.zip         ; MODS_OPENRTS/VL80k_Sounds.zip
struct InstallationConfig {
    std::vector<std::string> folders{"ROUTES", "TRAINS", "GLOBAL", "SOUND", "GUI"};
    std::vector<std::string> mods; // load order, later wins
    std::optional<bool> hot_reload;
    int reconcile_seconds = 180;
};

[[nodiscard]] InstallationConfig load_installation_config(const std::filesystem::path& root);
// The same from the file's text (mod_list.hpp changes its [Mods]).
[[nodiscard]] InstallationConfig parse_installation_config(std::string_view text);

// Mounts an installation in the order of docs/vfs.md: openRTS's own packs
// (the ZIPs in PACKS beside the program, own_packs_directory()), PACKS/base,
// content folders, PACKS/patch, then the mods in load order; builds the index.
void mount_installation(Vfs& vfs, const std::filesystem::path& root, const InstallationConfig& config);
// The folders and ZIPs in `<root>/MODS_OPENRTS` that the [Mods] list does
// not name: lying there unused (testers 2026-12-21: a mod's САВПЭ voices put
// there were never read and nothing told why). Sorted.
[[nodiscard]] std::vector<std::string> unlisted_mods(const std::filesystem::path& root, const InstallationConfig& config);
// The routes built into ROUTES_OPENRTS since `vfs` was mounted (a project
// built while the launcher or the game ran): mounted as mount_installation
// does, the index rebuilt when there were any. Returns how many.
std::size_t mount_new_built_routes(Vfs& vfs, const std::filesystem::path& root);
// The routes mounted from ROUTES_OPENRTS as they are now (built again
// since; for a VFS that does not watch its files). True: some changed.
bool reread_built_routes(Vfs& vfs, const std::filesystem::path& root);

// The routes an installation offers, as the game's start menu finds them:
// the ROUTES folders the VFS shows (on disk, in PACKS, in the mods of
// openrts.ini, built into ROUTES_OPENRTS) that hold a file ending in
// `extension` (".trk": a route; ".tdb": its track), sorted. The server's
// start form and the ДСП console list these, not the ROUTES folder on disk
// alone: a route that comes in a pack would be missing there.
[[nodiscard]] std::vector<std::string> installation_routes(const Vfs& vfs, std::string_view extension = ".trk");
// The same, with the installation mounted for it.
[[nodiscard]] std::vector<std::string> installation_routes(const std::filesystem::path& root, std::string_view extension = ".trk");

// The routes' names as a list shows them: a name two routes have (Novokuznetsk
// installed twice) gets its route's folder, "Novokuznetsk (Novokuznetsk_2)".
// `folders`: the routes' folders, in the same order.
void tell_routes_apart(std::vector<std::string>& names, const std::vector<std::string>& folders);

// openrts.ini's bytes as UTF-8: one Notepad saved as ANSI is cp1251 (a
// Cyrillic mod's name in it was not found). UTF-16 stays as it is, unread.
[[nodiscard]] std::string installation_text(std::string bytes);

// The folder the running program is in.
[[nodiscard]] std::filesystem::path program_directory();
// openRTS's own packs: PACKS beside the program (the release's thunder,
// openrts-thunder.zip), mounted below every layer of the installation.
[[nodiscard]] std::filesystem::path own_packs_directory();

// The installation a file or folder belongs to: the nearest ancestor holding
// ROUTES, TRAINS, GLOBAL or PACKS.
[[nodiscard]] std::optional<std::filesystem::path> find_installation_root(const std::filesystem::path& inside);

// The installation Windows knows of. rts1.exe finds itself as MSTS did:
// HKLM\SOFTWARE\Microsoft\Microsoft Games\Train Simulator\1.0, value Path,
// else EXEPath ("MSTS not installed" without them), in the 32-bit view
// (WOW6432Node); RTS's installers and MDD Launcher write it. The folder
// holding ROUTES, or nullopt (none, or not Windows).
[[nodiscard]] std::optional<std::filesystem::path> registered_installation();

// MVer = 1 (a DWORD) in the same key, beside Path and EXEPath: some trains'
// DLLs check it and, without it, cut traction or stop (testers 2026-12-06).
// openRTS only reads it, to tell the player. True: it is 1; false: not;
// nullopt: no key (or not Windows).
[[nodiscard]] std::optional<bool> registry_mver();

} // namespace openrts::core
