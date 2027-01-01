// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The files under a folder of the project. What could not be read is told
// (a path longer than Windows opens, a folder nobody lets in): whoever goes
// by the list must know that it is not whole.

#include <atomic>
#include <filesystem>
#include <optional>
#include <string>
#include <system_error>
#include <vector>

namespace openrts::project {

struct WalkedFile {
    std::string path; // from the folder walked, '/'
    std::filesystem::directory_entry entry;
};

struct UnreadFolder {
    std::string path;   // from the folder walked ("" itself)
    std::string why;    // translated
    bool folder = true; // false: one file, whose name is not a text; the others beside it are known
    bool operator==(const UnreadFolder&) const = default;
};

struct Walk {
    std::vector<WalkedFile> files;    // in no order
    std::vector<UnreadFolder> unread; // their files are not known, or not all of them
    std::vector<std::string> links;   // folders and files that are links to another place: such a folder is not gone into
};

// Every file under `root` but the temporary ones (".tmp-"). A `root` that is
// not there has none. Cancelled: what it had till then.
[[nodiscard]] Walk walk_files(const std::filesystem::path& root, const std::atomic<bool>* cancel = nullptr);

// A symbolic link or a junction itself, not what it leads to.
[[nodiscard]] bool is_link(const std::filesystem::path& path);

// A file's bytes, all of them or none. One that is there and does not open
// (another program holds it) is tried again, `attempts` times in all, some
// 30 ms apart; `there`: whether nullopt is of such a one, or of no file.
[[nodiscard]] std::optional<std::string> read_whole(const std::filesystem::path& file, bool* there = nullptr, int attempts = 10);

// What the system says of an error, in UTF-8.
[[nodiscard]] std::string system_text(const std::error_code& error);

} // namespace openrts::project
