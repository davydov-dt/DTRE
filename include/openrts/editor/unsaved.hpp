// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// What an editor has that is not saved yet, for the autosave (docs/editor.md,
// "Autosave"): the World, the ground, the trees, the cars' data and the
// consist each say what a save of theirs would write, piece by piece.

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <string>

#include <openrts/core/json5.hpp>
#include <openrts/project/autosave.hpp>

namespace openrts::editor {

struct UnsavedPart {
    project::AutosaveUnit unit;
    // Another number whenever what is to be written is something else.
    std::uint64_t version = 0;
    core::json5::Value note; // what its editor needs to put it back besides its files
};

// A shape changed in the Model window and not saved, as the file in the mod
// its buttons would write.
struct ModelEdit {
    std::string shape;    // its file (VFS)
    bool material = false; // its materials (.material.json5), else its .openrts
    std::filesystem::path file;
    std::string bytes;    // empty: the file goes
};

// Making a part's text may take longer than a frame has: as much as fits
// before `Until`, the rest when asked again.
using Until = std::chrono::steady_clock::time_point;

} // namespace openrts::editor
