#pragma once

#include <filesystem>
#include <optional>
#include <string>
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

// Mounts an installation in the order of docs/vfs.md: openRTS's own packs
// (the ZIPs in PACKS beside the program, own_packs_directory()), PACKS/base,
// content folders, PACKS/patch, then the mods in load order; builds the index.
void mount_installation(Vfs& vfs, const std::filesystem::path& root, const InstallationConfig& config);
// The routes built into ROUTES_OPENRTS since `vfs` was mounted (a project
// built while the launcher or the game ran): mounted as mount_installation
// does, the index rebuilt when there were any. Returns how many.
std::size_t mount_new_built_routes(Vfs& vfs, const std::filesystem::path& root);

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

// MVer = 1 (a DWORD) in the same key, beside Path and EXEPath: without it
// traction motors trip on some trains (testers 2026-12-06). True: it is 1;
// false: not; nullopt: no key (or not Windows).
[[nodiscard]] std::optional<bool> registry_mver();
// Sets MVer = 1 in the key, if it is there: the machine's key, so with an
// administrator's rights only (else false; the launcher's Settings ask
// Windows for them).
bool set_registry_mver();

} // namespace openrts::core
