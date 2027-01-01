// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// ZDSimulator as Steam installed it: the converter takes routes only from
// the game's own folder and from its Workshop items. Steam keeps a game's
// files and its DLC's only for
// an account that owns them, so a route there is one its user may play.
// An open program can always be changed to skip this; it keeps an honest
// user honest, and that is all it is meant to do.

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace openrts::zds {

inline constexpr const char* zds_app_id = "3381120";

struct SteamInstall {
    std::filesystem::path steam;   // Steam's own folder
    std::filesystem::path library; // the library holding ZDSimulator
    std::filesystem::path game;    // steamapps/common/<installdir>
    std::filesystem::path workshop; // steamapps/workshop/content/3381120 (may be absent)
    std::string build_id;
    std::vector<std::string> dlc; // the DLC app ids of the depots Steam installed
};

struct RouteSource {
    std::string name;
    std::filesystem::path folder;
    std::string workshop_item; // empty: the game's own (base game or DLC)
};

// Why ZDSimulator was not found, for the window to say in the player's
// language, with the Steam libraries looked in (testers 2026-12-10: a
// bought ZDSimulator not found, the English why alone did not tell whether
// it was a copy from outside Steam or a library not looked in).
struct SteamProblem {
    enum class Kind { no_steam, not_installed, not_fully_installed, folder_missing };
    Kind kind = Kind::no_steam;
    std::string detail;                            // StateFlags, or the library Steam lists the game in
    std::vector<std::filesystem::path> libraries;  // the Steam libraries looked in
};

// Steam's folder (the registry, else the usual places), its libraries and
// ZDSimulator's manifest in one of them; why not, when not found (in
// English, for the log), and the same as a SteamProblem when asked.
[[nodiscard]] std::optional<SteamInstall> find_zds(std::string& why, SteamProblem* problem = nullptr);

// The routes in the game's folder and in its Workshop items.
[[nodiscard]] std::vector<RouteSource> zds_routes(const SteamInstall& install);

// A folder from the user: accepted only inside the game's routes or its
// Workshop items; why not otherwise.
[[nodiscard]] std::optional<RouteSource> accepted_route(const SteamInstall& install, const std::filesystem::path& folder, std::string& why);

} // namespace openrts::zds
