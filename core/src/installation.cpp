// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/core/installation.hpp>

#include <algorithm>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <string_view>
#include <system_error>

#include <openrts/core/cp1251.hpp>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

// RegGetValue's registry views; MinGW's winreg.h does not name them.
#ifndef RRF_SUBKEY_WOW6464KEY
#define RRF_SUBKEY_WOW6464KEY 0x00010000
#endif
#ifndef RRF_SUBKEY_WOW6432KEY
#define RRF_SUBKEY_WOW6432KEY 0x00020000
#endif
#endif

namespace openrts::core {
namespace fs = std::filesystem;
namespace {

[[nodiscard]] std::string_view trim(std::string_view text) {
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t' || text.front() == '\r')) text.remove_prefix(1);
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t' || text.back() == '\r')) text.remove_suffix(1);
    return text;
}

[[nodiscard]] std::vector<std::string> split_list(const std::string_view text) {
    std::vector<std::string> result;
    std::size_t at = 0;
    while (at <= text.size()) {
        auto end = text.find(',', at);
        if (end == std::string_view::npos) end = text.size();
        if (const auto item = trim(text.substr(at, end - at)); !item.empty()) result.emplace_back(item);
        at = end + 1;
    }
    return result;
}

[[nodiscard]] bool is_true(const std::string_view value) {
    const auto folded = fold_case(trim(value));
    return folded == "1" || folded == "true" || folded == "yes" || folded == "on";
}

// Finds `name` in `directory` ignoring case (content written on Windows).
[[nodiscard]] std::optional<fs::path> find_child(const fs::path& directory, const std::string_view name) {
    const auto direct = directory / fs::path(std::u8string(name.begin(), name.end()));
    std::error_code error;
    if (fs::exists(direct, error)) return direct;
    const auto wanted = fold_case(name);
    for (fs::directory_iterator it(directory, error), end; !error && it != end; it.increment(error)) {
        const auto spelled = it->path().filename().u8string();
        if (fold_case(std::string_view(reinterpret_cast<const char*>(spelled.data()), spelled.size())) == wanted) {
            return it->path();
        }
    }
    return std::nullopt;
}

} // namespace

InstallationConfig load_installation_config(const fs::path& root) {
    std::ifstream input(root / "openrts.ini", std::ios::binary);
    if (!input) return {};
    return parse_installation_config(installation_text(std::string(std::istreambuf_iterator<char>(input), {})));
}

std::string installation_text(std::string bytes) {
    if (bytes.starts_with("\xFF\xFE") || bytes.starts_with("\xFE\xFF") || valid_utf8(bytes)) return bytes;
    return cp1251_to_utf8(bytes);
}

InstallationConfig parse_installation_config(const std::string_view file) {
    InstallationConfig config;
    std::string section;
    std::map<int, std::string> ordered_mods;
    int unnumbered = 1'000'000;
    bool first = true;
    for (std::size_t at = 0; at < file.size();) {
        const auto end = (std::min)(file.find('\n', at), file.size());
        auto text = file.substr(at, end - at);
        at = end + 1;
        if (first && text.starts_with("\xEF\xBB\xBF")) text.remove_prefix(3);
        first = false;
        if (const auto comment = text.find(';'); comment != std::string_view::npos) text = text.substr(0, comment);
        text = trim(text);
        if (text.empty()) continue;
        if (text.front() == '[' && text.back() == ']') {
            section = fold_case(trim(text.substr(1, text.size() - 2)));
            continue;
        }
        const auto equals = text.find('=');
        if (equals == std::string_view::npos) {
            if (section == "mods") ordered_mods[unnumbered++] = std::string(text);
            continue;
        }
        const auto key = fold_case(trim(text.substr(0, equals)));
        const auto value = trim(text.substr(equals + 1));
        if (section == "vfs") {
            if (key == "folders") config.folders = split_list(value);
            if (key == "hotreload") config.hot_reload = is_true(value);
            if (key == "reconcileseconds") {
                try {
                    config.reconcile_seconds = std::stoi(std::string(value));
                } catch (...) {
                }
            }
        } else if (section == "mods" && !value.empty()) {
            int order = unnumbered++;
            try {
                order = std::stoi(std::string(key));
            } catch (...) {
            }
            ordered_mods[order] = std::string(value);
        }
    }
    for (const auto& [_, mod] : ordered_mods) config.mods.push_back(mod);
    return config;
}

fs::path program_directory() {
#ifdef _WIN32
    std::wstring buffer(MAX_PATH, L'\0');
    for (;;) {
        const DWORD length = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
        if (length == 0) break;
        if (length < buffer.size()) return fs::path(buffer.substr(0, length)).parent_path();
        buffer.resize(buffer.size() * 2);
    }
#else
    std::error_code error;
    if (const auto self = fs::read_symlink("/proc/self/exe", error); !error) return self.parent_path();
#endif
    std::error_code error;
    return fs::current_path(error);
}

fs::path own_packs_directory() {
    const auto here = program_directory();
    // The release's tools (tools/*.exe) use the programs' PACKS (the stock
    // rules, openrts-train-check as the game sees the cars).
    const auto folder = here.filename().u8string();
    if (std::error_code error; !fs::is_directory(here / "PACKS", error) &&
                               fold_case(std::string_view(reinterpret_cast<const char*>(folder.data()), folder.size())) == "tools") {
        return here.parent_path() / "PACKS";
    }
    return here / "PACKS";
}

namespace {

// Routes built from openRTS projects (docs/editor.md, 2.3): each folder or
// <id>.zip of ROUTES_OPENRTS as ROUTES/<id>, never over an installed route of
// that name. Those whose location is in `mounted` are left. Returns how many
// were mounted.
std::size_t mount_built_routes(Vfs& vfs, const fs::path& root, const std::set<fs::path>& mounted) {
    std::size_t count = 0;
    const auto built = find_child(root, "ROUTES_OPENRTS");
    if (!built) return count;
    std::error_code error;
    const auto routes = find_child(root, "ROUTES");
    std::vector<fs::path> found;
    for (const auto& entry : fs::directory_iterator(*built, error)) found.push_back(entry.path());
    std::sort(found.begin(), found.end());
    for (const auto& path : found) {
        const bool folder = fs::is_directory(path, error);
        auto name = path.filename();
        if (!folder) {
            if (path.extension() != ".zip" && path.extension() != ".ZIP") continue;
            name = path.stem();
            // A packed route beside its folder: the folder wins.
            if (fs::is_directory(path.parent_path() / name, error)) continue;
        }
        if (routes && fs::exists(*routes / name, error)) continue;
        if (mounted.contains(path.lexically_normal())) continue;
        const auto spelled = (fs::path("ROUTES") / name).generic_u8string();
        const auto point = VirtualPath::parse(std::string_view(reinterpret_cast<const char*>(spelled.data()), spelled.size()));
        if (!point) continue;
        const VfsMountOptions options{.layer = VfsLayer::folder, .mount_point = *point};
        if (folder) vfs.mount_directory(path, options);
        else vfs.mount_zip(path, options);
        ++count;
    }
    return count;
}

} // namespace

void mount_installation(Vfs& vfs, const fs::path& root, const InstallationConfig& config) {
    // openRTS's own packs first: the installation's packs, folders and mods
    // win over them (a mod may replace the thunder).
    if (std::error_code error; fs::is_directory(own_packs_directory(), error)) {
        vfs.mount_pack_directory(own_packs_directory(), VfsLayer::base_pack);
    }
    if (const auto packs = find_child(root, "PACKS")) {
        if (const auto base = find_child(*packs, "base")) vfs.mount_pack_directory(*base, VfsLayer::base_pack);
    }
    for (const auto& folder : config.folders) {
        const auto directory = find_child(root, folder);
        if (!directory) continue;
        const auto spelled = directory->filename().u8string();
        const auto point = VirtualPath::parse(std::string_view(reinterpret_cast<const char*>(spelled.data()), spelled.size()));
        vfs.mount_directory(*directory, {.layer = VfsLayer::folder, .mount_point = point.value_or(VirtualPath{})});
    }
    mount_built_routes(vfs, root, {});
    if (const auto packs = find_child(root, "PACKS")) {
        if (const auto patch = find_child(*packs, "patch")) vfs.mount_pack_directory(*patch, VfsLayer::patch_pack);
    }
    if (const auto mods = find_child(root, "MODS_OPENRTS")) {
        int order = 0;
        for (const auto& name : config.mods) {
            const auto location = find_child(*mods, name);
            ++order;
            if (!location) continue;
            std::error_code error;
            const VfsMountOptions options{.layer = VfsLayer::mod, .priority = order, .name = name};
            if (fs::is_directory(*location, error)) {
                vfs.mount_directory(*location, options);
            } else {
                vfs.mount_zip(*location, options);
            }
        }
    }
    vfs.build_index();
}

std::vector<std::string> unlisted_mods(const fs::path& root, const InstallationConfig& config) {
    std::vector<std::string> out;
    const auto mods = find_child(root, "MODS_OPENRTS");
    if (!mods) return out;
    std::set<std::string> listed;
    for (const auto& name : config.mods) listed.insert(fold_case(trim(name)));
    std::error_code error;
    for (const auto& entry : fs::directory_iterator(*mods, error)) {
        const auto spelled = entry.path().filename().u8string();
        const std::string name(reinterpret_cast<const char*>(spelled.data()), spelled.size());
        if (name.empty() || name.front() == '.') continue;
        std::error_code e;
        const bool zip = fold_case(name).ends_with(".zip") && entry.is_regular_file(e);
        if (!entry.is_directory(e) && !zip) continue;
        if (!listed.contains(fold_case(name))) out.push_back(name);
    }
    std::sort(out.begin(), out.end());
    return out;
}

std::size_t mount_new_built_routes(Vfs& vfs, const fs::path& root) {
    std::set<fs::path> mounted;
    for (const auto& source : vfs.sources()) mounted.insert(source.location.lexically_normal());
    const auto count = mount_built_routes(vfs, root, mounted);
    if (count > 0) vfs.build_index();
    return count;
}

bool reread_built_routes(Vfs& vfs, const fs::path& root) {
    const auto built = find_child(root, "ROUTES_OPENRTS");
    return built && !vfs.rescan_in(*built).empty();
}

std::vector<std::string> installation_routes(const Vfs& vfs, const std::string_view extension) {
    const auto ascii_lower = [](std::string text) {
        for (auto& c : text) {
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        }
        return text;
    };
    const auto wanted = ascii_lower(std::string(extension));
    std::vector<std::string> names;
    const auto folder = VirtualPath::parse("ROUTES");
    if (!folder) return names;
    for (const auto& entry : vfs.list(*folder)) {
        if (!entry.directory) continue;
        bool found = false;
        for (const auto& file : vfs.list(entry.path)) {
            if (!file.directory && ascii_lower(std::string(file.path.filename())).ends_with(wanted)) {
                found = true;
                break;
            }
        }
        if (found) names.emplace_back(entry.path.filename());
    }
    std::sort(names.begin(), names.end());
    names.erase(std::unique(names.begin(), names.end()), names.end());
    return names;
}

std::vector<std::string> installation_routes(const fs::path& root, const std::string_view extension) {
    Vfs vfs;
    mount_installation(vfs, root, load_installation_config(root));
    return installation_routes(vfs, extension);
}

void tell_routes_apart(std::vector<std::string>& names, const std::vector<std::string>& folders) {
    std::map<std::string, int> count;
    for (const auto& name : names) ++count[fold_case(trim(name))];
    for (std::size_t i = 0; i < names.size() && i < folders.size(); ++i) {
        if (count[fold_case(trim(names[i]))] > 1) names[i] = std::string(trim(names[i])) + " (" + folders[i] + ")";
    }
}

std::optional<fs::path> registered_installation() {
#ifdef _WIN32
    constexpr const wchar_t* key = L"SOFTWARE\\Microsoft\\Microsoft Games\\Train Simulator\\1.0";
    // rts1.exe reads Path, then EXEPath; MDD Launcher writes "EXE Path" too.
    for (const wchar_t* name : {L"Path", L"EXEPath", L"EXE Path"}) {
        for (const DWORD view : {static_cast<DWORD>(RRF_SUBKEY_WOW6432KEY), static_cast<DWORD>(RRF_SUBKEY_WOW6464KEY)}) {
            wchar_t value[1024]{};
            DWORD size = sizeof value;
            if (RegGetValueW(HKEY_LOCAL_MACHINE, key, name, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | view, nullptr, value, &size) != ERROR_SUCCESS) {
                continue;
            }
            const fs::path folder(value);
            std::error_code error;
            if (!folder.empty() && fs::is_directory(folder / "ROUTES", error)) return folder;
        }
    }
#endif
    return std::nullopt;
}

#ifdef _WIN32
namespace {
constexpr const wchar_t* train_simulator_key = L"SOFTWARE\\Microsoft\\Microsoft Games\\Train Simulator\\1.0";
} // namespace
#endif

std::optional<bool> registry_mver() {
#ifdef _WIN32
    // The 32-bit view, as rts1.exe and the DLLs (32-bit) read it.
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, train_simulator_key, 0, KEY_QUERY_VALUE | KEY_WOW64_32KEY, &key) != ERROR_SUCCESS) return std::nullopt;
    DWORD value = 0;
    DWORD size = sizeof value;
    DWORD type = 0;
    const bool read = RegQueryValueExW(key, L"MVer", nullptr, &type, reinterpret_cast<BYTE*>(&value), &size) == ERROR_SUCCESS;
    RegCloseKey(key);
    return read && type == REG_DWORD && value == 1;
#else
    return std::nullopt;
#endif
}

std::optional<fs::path> find_installation_root(const fs::path& inside) {
    std::error_code error;
    auto current = fs::weakly_canonical(fs::absolute(inside, error), error);
    if (error) current = inside;
    while (!current.empty()) {
        for (const auto* marker : {"ROUTES", "TRAINS", "GLOBAL", "PACKS"}) {
            if (fs::is_directory(current / marker, error)) return current;
        }
        if (current == current.parent_path()) break;
        current = current.parent_path();
    }
    return std::nullopt;
}

} // namespace openrts::core
