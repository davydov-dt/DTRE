// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The script mods' panel (ImGui), shared by the game's "Scripts (mods)"
// window and the server window's «Моды» tab (docs/mods-api.md §1.8, §9.3):
// each mod's state and why, its time, memory, timers, handlers, errors,
// util.Debug's values, its last lines; buttons to pause, resume and reload
// it; its settings' window: mod.json5's settings with their labels, set by
// the admin (the server) or the player (the game).

#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

#include <openrts/core/json5.hpp>
#include <openrts/mods/host.hpp>

namespace openrts::mods {

// What the panel's buttons and fields do: the embedder's (the server's
// session, the game's one or two sides).
struct PanelActions {
    std::function<void(const std::string& id)> pause;
    std::function<void(const std::string& id)> resume;
    std::function<void(const std::string& id)> reload;
    // False: the value does not fit the setting (the panel says so).
    std::function<bool(const std::string& id, const std::string& setting, const core::json5::Value& value)> set_setting;
    // Stage 6, the debugger: "" set, else why not; and clearing one.
    std::function<std::string(const std::string& id, const std::string& file, int line)> set_breakpoint;
    std::function<void(const std::string& id, const std::string& file, int line)> clear_breakpoint;
};

struct PanelOptions {
    bool frames = false;                // its time a frame (the game), else a tick (the server)
    const char* settings_by = nullptr;  // whose settings these are, shown above them (tr()'d by the caller)
    bool settings = true;               // the settings shown and set here
};

// What is being typed into a text or number field, by "mod/setting"; the
// settings' windows open, by mod.
struct PanelState {
    std::map<std::string, std::string> typing;
    std::map<std::string, std::string> refused; // a value that did not fit, by "mod/setting": why
    std::set<std::string> settings_open;
    bool open_all_settings = false; // each mod's with settings opened at the next draw (a check's capture)
    std::string native_asking;      // the native module's file (its hash) whose confirmation is asked now
};

// The mods of one side; `mods` as ModHost::status() gives them.
void draw_mods_panel(const std::vector<ModStatus>& mods, const PanelOptions& options, const PanelActions& actions, PanelState& state);

// The mods' native modules ("Native modules"): the setting, each module the
// mods name with its file, its SHA-256 and its state; a file not confirmed
// yet is confirmed here in two steps. `modules` as ModHost::native_modules()
// gives them (several hosts' lists joined by the caller).
struct NativePanelActions {
    std::function<void(bool on)> enable;                       // the setting switched
    std::function<void(const ModHost::NativeModule&)> confirm; // this file confirmed
};
void draw_native_panel(const std::vector<ModHost::NativeModule>& modules, bool enabled, const NativePanelActions& actions, PanelState& state);

} // namespace openrts::mods
