// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// openrts.ini's [Mods] as the start menu edits it (docs/vfs.md): a mod
// switched on or off, its place in the load order. Only the mods' own lines
// change; every other line, comment and line ending of the file stays.

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace openrts::core {

enum class ModListResult {
    done,        // written, or nothing to change
    not_read,
    not_written, // the folder or the file is not to be written to
    not_text,    // openrts.ini is not UTF-8 text
    bad_name,    // a name the file has no way to hold (with a ";")
};

// `text` (openrts.ini's) with [Mods] naming exactly `mods`, in that load
// order. A line keeps its comment, and its number while the order allows; a
// mod taken off leaves the file, its line commented out when it has a
// comment of its own. Nullopt, and `why`, when it cannot be.
[[nodiscard]] std::optional<std::string> with_mod_list(std::string_view text, const std::vector<std::string>& mods, ModListResult* why = nullptr);

// The mods of [Mods] in load order, each once (a mod named twice: where the
// later line has it, as the VFS mounts it).
[[nodiscard]] std::vector<std::string> listed_mods(const std::filesystem::path& root);

// openrts.ini as it is now, changed and written.
// On: after the others (it wins over them); a mod listed already stays put.
ModListResult set_mod_listed(const std::filesystem::path& root, const std::string& mod, bool listed);
// `by` places later (more than 0) or earlier in the load order.
ModListResult move_listed_mod(const std::filesystem::path& root, const std::string& mod, int by);

} // namespace openrts::core
