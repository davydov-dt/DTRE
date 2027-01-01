// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <filesystem>
#include <initializer_list>
#include <optional>
#include <string>
#include <vector>

// The system's font files (openrts_core): the interface, the trains'
// displays and the АРМ take theirs from here, not from a fixed
// C:\Windows\Fonts\consola.ttf. A tester's Windows 11 (2026-12-15) was on
// drive V:, no C:\Windows\Fonts at all: ImGui's Latin-only font, every
// Russian name a row of question marks.
namespace openrts::core {

// Where to look for a file name: Windows's own font folder
// (GetWindowsDirectory: not always on C:), the fonts installed for this user
// alone, then C:\Windows\Fonts; elsewhere the usual DejaVu folders.
[[nodiscard]] const std::vector<std::filesystem::path>& system_font_folders();

// Each of `names` that is there, in their order, as UTF-8 paths (no path
// twice). A name ending in .ttf/.ttc is a file name looked for in those
// folders ("consola.ttf"); any other is a family as Windows's font list
// names it ("Consolas", "Segoe UI Semibold"), found under whatever file name
// and wherever it was installed (for all users or one).
[[nodiscard]] std::vector<std::string> system_font_files(std::initializer_list<const char*> names);

// The first of those; nullopt when none is there.
[[nodiscard]] std::optional<std::string> system_font_file(std::initializer_list<const char*> names);

} // namespace openrts::core
