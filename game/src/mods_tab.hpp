// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The start menu's Mods tab: what lies in MODS_OPENRTS, each mod switched on
// or off and moved in the load order; written to openrts.ini's [Mods]
// (core/mod_list.hpp). An ImGui panel without the menu's State, so its test
// (tests/mods_tab_test.cpp) presses its buttons.

#include <chrono>
#include <filesystem>
#include <string>
#include <vector>

#include <openrts/core/mod_list.hpp>
#include <openrts/mods/catalog.hpp>

namespace openrts::game {

class ModsTab {
public:
    // Draws the panel for the installation at `root`. True: openrts.ini was
    // changed just now (the menu's routes and consists are to be read again).
    [[nodiscard]] bool draw(const std::filesystem::path& root, float height);
    [[nodiscard]] const std::vector<mods::InstalledMod>& mods() const noexcept { return mods_; }

private:
    void read(const std::filesystem::path& root);

    std::filesystem::path root_;
    std::vector<mods::InstalledMod> mods_;
    // What MODS_OPENRTS and openrts.ini were when read: looked at every two
    // seconds, so a mod put there with the menu open shows up.
    std::string seen_;
    std::chrono::steady_clock::time_point next_look_{};
    core::ModListResult result_ = core::ModListResult::done;
};

} // namespace openrts::game
