// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace openrts::viewer {

// The system's "Open" dialog (Windows: the Explorer one; elsewhere nothing),
// starting in `folder`, showing files that match `pattern` (e.g. "*.con")
// under `description`. Blocks until it closes; nothing when cancelled. The
// working directory is left as it was.
[[nodiscard]] std::optional<std::filesystem::path> open_file_dialog(const std::filesystem::path& folder,
                                                                     std::wstring_view description, std::wstring_view pattern);

// The same for several files; none when cancelled. `folder` empty: where the
// last one was taken from.
[[nodiscard]] std::vector<std::filesystem::path> open_files_dialog(const std::filesystem::path& folder, std::wstring_view description,
                                                                   std::wstring_view pattern);

// The system's folder picker (Windows: the Explorer one; elsewhere nothing),
// starting in `folder`, titled `title`. Blocks until it closes; nothing when
// cancelled.
[[nodiscard]] std::optional<std::filesystem::path> open_folder_dialog(const std::filesystem::path& folder, std::wstring_view title);

// One of the dialogs above is open: the frames wait for the player, they do not hang. From any thread.
[[nodiscard]] bool system_dialog_open() noexcept;

} // namespace openrts::viewer
