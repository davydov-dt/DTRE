// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

// The tapes on the disk (docs/tape.md): RTS_TAPES of openRTS's folder and of
// the RTS installation.
namespace openrts::tape {

inline constexpr const char* tape_suffix = "_trainlog_rts.txt";

struct TapeEntry {
    std::filesystem::path path;
    std::string label;        // "2026.11.11 22:07:09  vl10k"
    bool rts = false;         // in the RTS installation's RTS_TAPES
    bool journal = false;     // its brake journal lies beside it
};

// "2026.11.11_22_07_09_vl10k_trainlog_rts.txt": "2026.11.11 22:07:09  vl10k".
[[nodiscard]] std::string tape_label(std::string file_name);

// The tapes of `own` (openRTS's RTS_TAPES) and of `rts_root`/RTS_TAPES
// (when given and another folder), the newest first (the names start with
// the date).
[[nodiscard]] std::vector<TapeEntry> list_tapes(const std::filesystem::path& own, const std::filesystem::path& rts_root);

// The RTS installation as the game finds it (game/src/launcher.cpp): the
// one it remembers (viewer_state.ini's root, read only), else a folder
// above the program or the working directory holding ROUTES, else the one
// Windows knows of. Empty when none: the tapes are then openRTS's only.
[[nodiscard]] std::filesystem::path find_rts_installation(const std::filesystem::path& user_folder);

[[nodiscard]] std::string utf8(const std::filesystem::path& path);
[[nodiscard]] std::filesystem::path from_utf8(const std::string& text);

} // namespace openrts::tape
