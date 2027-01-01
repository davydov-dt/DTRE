// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/core/system_fonts.hpp>

#include <openrts/core/core.hpp>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <string_view>
#include <system_error>
#include <unordered_map>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace openrts::core {

namespace {

[[nodiscard]] std::string lowered(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(), [](const unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

[[nodiscard]] bool font_file_name(const std::string_view name) {
    const auto low = lowered(std::string(name));
    return low.ends_with(".ttf") || low.ends_with(".ttc");
}

#ifdef _WIN32
// The installed fonts by family, lowercased ("consolas", "segoe ui
// semibold"), from Windows's font lists: the machine's (file names in the
// font folder) and this user's (full paths). Only TrueType files: ImGui and
// RmlUi read those; an OpenType font with CFF outlines they cannot.
[[nodiscard]] const std::unordered_map<std::string, std::filesystem::path>& installed_families() {
    static const auto families = [] {
        std::unordered_map<std::string, std::filesystem::path> out;
        const auto folder = system_font_folders().front();
        for (const HKEY root : {HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE}) {
            HKEY key = nullptr;
            if (RegOpenKeyExW(root, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Fonts", 0, KEY_READ, &key) != ERROR_SUCCESS) continue;
            for (DWORD i = 0;; ++i) {
                wchar_t value_name[512];
                DWORD name_length = 512;
                wchar_t data[1024];
                DWORD data_bytes = sizeof(data) - sizeof(wchar_t);
                DWORD type = 0;
                const auto status =
                    RegEnumValueW(key, i, value_name, &name_length, nullptr, &type, reinterpret_cast<BYTE*>(data), &data_bytes);
                if (status == ERROR_NO_MORE_ITEMS) break;
                if (status != ERROR_SUCCESS || (type != REG_SZ && type != REG_EXPAND_SZ)) continue;
                data[data_bytes / sizeof(wchar_t)] = L'\0';
                std::filesystem::path file(data);
                if (file.is_relative()) file = folder / file;
                if (!font_file_name(path_text(file.filename()))) continue;
                // "Consolas Bold (TrueType)", "Cambria & Cambria Math (TrueType)".
                auto name = lowered(path_text(std::filesystem::path(std::wstring(value_name, name_length))));
                if (const auto paren = name.rfind(" ("); paren != std::string::npos) name.resize(paren);
                std::size_t start = 0;
                while (start <= name.size()) {
                    const auto amp = name.find(" & ", start);
                    const auto family = name.substr(start, amp == std::string::npos ? std::string::npos : amp - start);
                    if (!family.empty()) out.emplace(family, file); // this user's first
                    if (amp == std::string::npos) break;
                    start = amp + 3;
                }
            }
            RegCloseKey(key);
        }
        return out;
    }();
    return families;
}
#endif

} // namespace

const std::vector<std::filesystem::path>& system_font_folders() {
    static const std::vector<std::filesystem::path> folders = [] {
        std::vector<std::filesystem::path> out;
#ifdef _WIN32
        wchar_t windows[MAX_PATH]{};
        if (const auto n = GetWindowsDirectoryW(windows, MAX_PATH); n > 0 && n < MAX_PATH)
            out.push_back(std::filesystem::path(windows) / L"Fonts");
        if (const wchar_t* local = _wgetenv(L"LOCALAPPDATA"); local && *local)
            out.push_back(std::filesystem::path(local) / L"Microsoft" / L"Windows" / L"Fonts");
        out.emplace_back(L"C:\\Windows\\Fonts");
#else
        out.emplace_back("/usr/share/fonts/truetype/dejavu");
        out.emplace_back("/usr/share/fonts/TTF");
#endif
        return out;
    }();
    return folders;
}

std::vector<std::string> system_font_files(const std::initializer_list<const char*> names) {
    std::vector<std::string> out;
    const auto add = [&](const std::filesystem::path& file) {
        std::error_code ec;
        if (!std::filesystem::is_regular_file(file, ec)) return false;
        auto text = path_text(file);
        if (std::find(out.begin(), out.end(), text) == out.end()) out.push_back(std::move(text));
        return true;
    };
    for (const char* name : names) {
        if (font_file_name(name)) {
            for (const auto& folder : system_font_folders())
                if (add(folder / std::filesystem::u8path(name))) break;
            continue;
        }
#ifdef _WIN32
        const auto& families = installed_families();
        if (const auto it = families.find(lowered(name)); it != families.end()) add(it->second);
#endif
    }
    return out;
}

std::optional<std::string> system_font_file(const std::initializer_list<const char*> names) {
    auto files = system_font_files(names);
    if (files.empty()) return std::nullopt;
    return std::move(files.front());
}

} // namespace openrts::core
