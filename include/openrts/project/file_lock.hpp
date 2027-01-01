// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// A file one program at a time holds: the move of a project's files
// (move.hpp), an editor's copy of what is not saved (autosave.hpp).

#include <cstdint>
#include <filesystem>

namespace openrts::project {

// The file is held open by the system and let go with the program, however
// that ends: one left on the disk holds nobody.
class FileLock {
public:
    // Made with its folder, and held till it is destroyed. Another program
    // (an indexer) may look into it for a moment: tried again a few times.
    explicit FileLock(std::filesystem::path file);
    ~FileLock();
    FileLock(const FileLock&) = delete;
    FileLock& operator=(const FileLock&) = delete;

    [[nodiscard]] bool held() const noexcept;
    // Not held: another program has it (else it cannot be written).
    [[nodiscard]] bool busy() const noexcept { return busy_; }
    [[nodiscard]] const std::filesystem::path& file() const noexcept { return file_; }

private:
    std::filesystem::path file_;
    bool busy_ = false;
    std::intptr_t handle_ = -1; // a HANDLE, a file descriptor; -1: none
};

} // namespace openrts::project
