// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace openrts::project {

// A file of the project as read. One that is there and cannot be read (another
// program holds it, a cloud folder is offline) is told from one that is not:
// taken for a missing one, what is made anew in its place would be saved over
// it.
struct FileText {
    std::optional<std::string> text; // its bytes; none: not there, or not read
    bool there = false;
    [[nodiscard]] bool unreadable() const noexcept { return there && !text; }
};

// Read whole. Another program that holds the file for a moment (a virus
// scanner, a backup) is waited for, 0.2 s at most.
[[nodiscard]] FileText read_file_text(const std::filesystem::path& file);
// Written (write_file_atomically, project/build.hpp) and deleted with the same
// wait: the editor's own threads read the project's files too (its
// references, a build). False: it stays as it was.
[[nodiscard]] bool write_file_text(const std::filesystem::path& file, std::string_view text);
bool remove_file(const std::filesystem::path& file);

} // namespace openrts::project
