// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/tape/files.hpp>

#include <openrts/core/installation.hpp>
#include <openrts/tape/journal.hpp>

#include <algorithm>
#include <fstream>
#include <system_error>

namespace openrts::tape {
namespace {

namespace fs = std::filesystem;

[[nodiscard]] bool is_installation(const fs::path& path) {
    std::error_code error;
    return !path.empty() && fs::is_directory(path / "ROUTES", error);
}

} // namespace

std::string utf8(const fs::path& path) {
    const auto text = path.u8string();
    return {text.begin(), text.end()};
}

fs::path from_utf8(const std::string& text) { return fs::path(std::u8string(text.begin(), text.end())); }

std::string tape_label(std::string name) {
    const std::string_view suffix = tape_suffix;
    if (name.size() > suffix.size() && name.ends_with(suffix)) name.resize(name.size() - suffix.size());
    if (name.size() > 20 && name[10] == '_' && name[13] == '_' && name[16] == '_' && name[19] == '_') {
        return name.substr(0, 10) + " " + name.substr(11, 2) + ":" + name.substr(14, 2) + ":" + name.substr(17, 2) + "  " +
               name.substr(20);
    }
    return name;
}

std::vector<TapeEntry> list_tapes(const fs::path& own, const fs::path& rts_root) {
    std::vector<TapeEntry> entries;
    const auto list = [&](const fs::path& folder, const bool rts) {
        std::error_code error;
        for (fs::directory_iterator it(folder, error), end; !error && it != end; it.increment(error)) {
            std::error_code kind;
            if (!it->is_regular_file(kind)) continue;
            const std::string name = utf8(it->path().filename());
            if (!name.ends_with(tape_suffix)) continue;
            std::error_code there;
            entries.push_back({it->path(), tape_label(name), rts, fs::exists(journal_path(it->path()), there)});
        }
    };
    if (!own.empty()) list(own, false);
    if (!rts_root.empty()) {
        std::error_code error;
        const fs::path theirs = rts_root / "RTS_TAPES";
        if (own.empty() || !fs::equivalent(theirs, own, error)) list(theirs, true);
    }
    std::stable_sort(entries.begin(), entries.end(),
                     [](const TapeEntry& a, const TapeEntry& b) { return utf8(a.path.filename()) > utf8(b.path.filename()); });
    return entries;
}

fs::path find_rts_installation(const fs::path& user_folder) {
    // The one the game remembers (viewer_state.ini's root=), read only.
    if (!user_folder.empty()) {
        std::ifstream in(user_folder / "viewer_state.ini", std::ios::binary);
        std::string line;
        while (std::getline(in, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (!line.starts_with("root=")) continue;
            const auto folder = from_utf8(line.substr(5));
            if (is_installation(folder)) return folder;
        }
    }
    // A folder above the program or the working directory.
    std::error_code error;
    for (auto from : {fs::current_path(error), core::program_directory()}) {
        for (int up = 0; up < 6 && !from.empty(); ++up) {
            if (is_installation(from)) return from;
            const auto parent = from.parent_path();
            if (parent == from) break;
            from = parent;
        }
    }
    if (const auto registered = core::registered_installation()) return *registered;
    return {};
}

} // namespace openrts::tape
