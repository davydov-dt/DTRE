// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "steam.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cwctype>
#include <fstream>
#include <iterator>
#include <system_error>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

namespace openrts::zds {
namespace {

namespace fs = std::filesystem;

[[nodiscard]] std::string read_file(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return in ? std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>()) : std::string();
}

// The quoted strings of a Valve KeyValues text, in order ("key" "value" ...).
[[nodiscard]] std::vector<std::string> vdf_strings(const std::string& text) {
    std::vector<std::string> out;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] != '"') continue;
        std::string s;
        for (++i; i < text.size() && text[i] != '"'; ++i) {
            if (text[i] == '\\' && i + 1 < text.size()) ++i; // \\ and \" as one character
            s.push_back(text[i]);
        }
        out.push_back(std::move(s));
    }
    return out;
}

[[nodiscard]] std::string value_after(const std::vector<std::string>& strings, const std::string_view key) {
    for (std::size_t i = 0; i + 1 < strings.size(); ++i) {
        std::string k = strings[i];
        std::transform(k.begin(), k.end(), k.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (k == key) return strings[i + 1];
    }
    return {};
}

[[nodiscard]] fs::path utf8_path(const std::string& text) { return fs::path(std::u8string(text.begin(), text.end())); }

[[nodiscard]] std::vector<fs::path> steam_folders() {
    std::vector<fs::path> out;
#ifdef _WIN32
    wchar_t value[1024];
    DWORD size = sizeof value;
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath", RRF_RT_REG_SZ, nullptr, value, &size) == ERROR_SUCCESS) {
        out.emplace_back(value);
    }
    size = sizeof value;
    if (RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\WOW6432Node\\Valve\\Steam", L"InstallPath", RRF_RT_REG_SZ, nullptr, value, &size) == ERROR_SUCCESS) {
        out.emplace_back(value);
    }
    out.emplace_back(L"C:\\Program Files (x86)\\Steam");
#else
    if (const char* home = std::getenv("HOME")) {
        out.emplace_back(fs::path(home) / ".steam/steam");
        out.emplace_back(fs::path(home) / ".local/share/Steam");
    }
#endif
    return out;
}

[[nodiscard]] bool within(const fs::path& inner, const fs::path& outer) {
    std::error_code ec;
    const auto a = fs::weakly_canonical(inner, ec);
    if (ec) return false;
    const auto b = fs::weakly_canonical(outer, ec);
    if (ec) return false;
    auto ia = a.begin();
    for (auto ib = b.begin(); ib != b.end(); ++ib, ++ia) {
        if (ia == a.end()) return false;
        std::wstring x = ia->wstring(), y = ib->wstring();
        std::transform(x.begin(), x.end(), x.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
        std::transform(y.begin(), y.end(), y.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
        if (x != y) return false;
    }
    return true;
}

// The folders below `root` (to `depth` levels) holding a route1.trk.
void route_folders(const fs::path& root, const int depth, std::vector<fs::path>& out) {
    std::error_code ec;
    if (fs::exists(root / "route1.trk", ec)) {
        out.push_back(root);
        return;
    }
    if (depth <= 0) return;
    for (const auto& entry : fs::directory_iterator(root, ec)) {
        if (entry.is_directory(ec)) route_folders(entry.path(), depth - 1, out);
    }
}

} // namespace

std::optional<SteamInstall> find_zds(std::string& why, SteamProblem* problem) {
    std::error_code ec;
    bool steam_found = false;
    SteamProblem found_problem;
    const auto fail = [&](const SteamProblem::Kind kind, std::string detail, std::string text) {
        found_problem.kind = kind;
        found_problem.detail = std::move(detail);
        if (problem) *problem = std::move(found_problem);
        why = std::move(text);
        return std::nullopt;
    };
    for (const auto& steam : steam_folders()) {
        const auto libraries_file = steam / "steamapps" / "libraryfolders.vdf";
        if (!fs::exists(libraries_file, ec)) continue;
        steam_found = true;
        std::vector<fs::path> libraries{steam};
        const auto strings = vdf_strings(read_file(libraries_file));
        for (std::size_t i = 0; i + 1 < strings.size(); ++i) {
            if (strings[i] == "path") libraries.push_back(utf8_path(strings[i + 1]));
        }
        for (const auto& library : libraries) {
            // Each library once (Steam's own folder is its first library too).
            const bool seen = std::any_of(found_problem.libraries.begin(), found_problem.libraries.end(),
                                          [&](const fs::path& p) { return fs::equivalent(p, library, ec) || p == library; });
            if (seen) continue;
            found_problem.libraries.push_back(library);
            const auto manifest = library / "steamapps" / ("appmanifest_" + std::string(zds_app_id) + ".acf");
            if (!fs::exists(manifest, ec)) continue;
            const auto values = vdf_strings(read_file(manifest));
            const auto installdir = value_after(values, "installdir");
            const auto state = std::atoi(value_after(values, "stateflags").c_str());
            if (installdir.empty()) continue;
            SteamInstall install{.steam = steam,
                                 .library = library,
                                 .game = library / "steamapps" / "common" / utf8_path(installdir),
                                 .workshop = library / "steamapps" / "workshop" / "content" / zds_app_id,
                                 .build_id = value_after(values, "buildid")};
            for (std::size_t i = 0; i + 1 < values.size(); ++i) {
                if (values[i] == "dlcappid") install.dlc.push_back(values[i + 1]);
            }
            if (!(state & 4)) {
                return fail(SteamProblem::Kind::not_fully_installed, std::to_string(state),
                            "ZDSimulator is not fully installed in Steam (StateFlags " + std::to_string(state) + ")");
            }
            if (!fs::exists(install.game, ec)) {
                const auto folder = std::string(reinterpret_cast<const char*>(library.u8string().c_str()));
                return fail(SteamProblem::Kind::folder_missing, folder, "Steam lists ZDSimulator in " + folder + ", but its folder is not there");
            }
            return install;
        }
    }
    if (!steam_found) return fail(SteamProblem::Kind::no_steam, {}, "Steam is not installed on this computer");
    std::string looked;
    for (const auto& library : found_problem.libraries) {
        if (!looked.empty()) looked += ", ";
        looked += reinterpret_cast<const char*>(library.u8string().c_str());
    }
    return fail(SteamProblem::Kind::not_installed, {},
                "ZDSimulator is not installed from Steam on this computer (no appmanifest_" + std::string(zds_app_id) +
                    ".acf in the Steam libraries " + looked + ")");
}

std::vector<RouteSource> zds_routes(const SteamInstall& install) {
    std::vector<RouteSource> out;
    std::vector<fs::path> folders;
    route_folders(install.game / "routes", 1, folders);
    for (const auto& folder : folders) out.push_back({.name = folder.filename().string(), .folder = folder});
    std::error_code ec;
    for (const auto& item : fs::directory_iterator(install.workshop, ec)) {
        if (!item.is_directory(ec)) continue;
        std::vector<fs::path> routes;
        route_folders(item.path(), 4, routes);
        for (const auto& folder : routes) {
            out.push_back({.name = folder.filename().string(), .folder = folder, .workshop_item = item.path().filename().string()});
        }
    }
    std::sort(out.begin(), out.end(), [](const RouteSource& a, const RouteSource& b) {
        return a.workshop_item != b.workshop_item ? a.workshop_item < b.workshop_item : a.name < b.name;
    });
    return out;
}

std::optional<RouteSource> accepted_route(const SteamInstall& install, const fs::path& folder, std::string& why) {
    std::error_code ec;
    if (!fs::exists(folder / "route1.trk", ec)) {
        why = folder.string() + " is not a ZDSimulator route (no route1.trk)";
        return std::nullopt;
    }
    if (within(folder, install.game / "routes")) return RouteSource{.name = folder.filename().string(), .folder = folder};
    if (within(folder, install.workshop)) {
        const auto relative = fs::weakly_canonical(folder, ec).lexically_relative(fs::weakly_canonical(install.workshop, ec));
        const auto item = relative.empty() ? std::string() : relative.begin()->string();
        return RouteSource{.name = folder.filename().string(), .folder = folder, .workshop_item = item};
    }
    why = folder.string() + " is neither in ZDSimulator's routes (" + (install.game / "routes").string() +
          ") nor in its Workshop items: the converter reads only routes Steam installed for this account";
    return std::nullopt;
}

} // namespace openrts::zds
