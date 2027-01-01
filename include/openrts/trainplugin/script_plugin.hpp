// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Train plugins in Luau (docs/mods-api.md §7, stage 5 of the mods' API): a
// locomotive's logic named in its .eng as a native plugin is,
//     EngExtended ( DTRETrainPlugin ( "logic.luau" ) )
// chosen by the extension and read through the VFS. It runs behind the
// native plugins' C ABI (include/openrts/plugin/train_plugin.h) in a Luau
// VM of its own: NativeLocomotive::load_script makes one. Its globals are
// the Cab / Engine / Loco context in the style of the locomotive DLLs'
// ts.h; its limits are below (§1.6).

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace openrts::trainplugin {

// A Luau train plugin's limits (docs/mods-api.md §1.6).
struct ScriptLimits {
    std::size_t memory = 8u << 20;         // bytes of its VM: an allocation past them fails, and the plugin with it
    // Its three budgets (docs/scripting.md), each for its own purpose.
    //
    // 1. Operations: the safe points Luau passes in its code (a call, a
    // return, a loop's round), counted, not timed. The count is the same on
    // any computer at any load, so it alone decides what the plugin does in
    // the simulation: a step skipped, a call stopped.
    double step_average_ops = 10000.0;     // its steps' average: over it the next steps are skipped
    std::uint64_t call_ops = 1'000'000;    // one call (OnStep, OnSwitchRequest, OnSwitched): past it the plugin fails
    std::uint64_t start_ops = 50'000'000;  // its file, its require()s, OnInit, OnLoad
    // 2. The processor's time of the game's thread in its steps
    // (core/thread_time.hpp): the load it puts on the computer. Over
    // step_cpu_ms on average a warning in its journal; over
    // step_cpu_most_ms the plugin is stopped. A guard: a plugin within its
    // operations does not come near it on a computer the game runs on.
    double step_cpu_ms = 0.2;
    double step_cpu_most_ms = 5.0;
    // 3. Real time: one call that hangs (a watchdog, apart from both).
    std::chrono::milliseconds hang{2000};
    std::size_t sounds_a_step = 64;        // Sound:Post a step: the rest are dropped
    double messages_a_second = 5.0;        // ShowMessage: the rest are dropped (10 at once)
    double lines_a_second = 50.0;          // print() to the journal, 200 at once: the rest are counted
    double status_s = 0.25;                // how often the "Scripts" window's copy is refreshed (0: every step)
};
// For every plugin made from then on (tests).
void set_script_limits(const ScriptLimits& limits);
[[nodiscard]] ScriptLimits script_limits();
// Where the plugins' journal lines go: stderr, or the sink given here (tests).
void set_script_log(std::function<void(const std::string&)> sink);

// A plugin as the "Scripts" window shows it.
struct ScriptPluginStatus {
    std::string file;      // its path in the VFS
    std::string engine;    // the locomotive's Name
    bool failed = false;   // its car's default module drives it now
    bool skipping = false; // over its operations: steps skipped
    std::string error;     // why it failed, or why its new file was not taken
    double step_ops{};     // its steps' average, operations
    double step_ops_limit{};
    double step_ms{};      // its steps' average, the processor's ms
    double step_limit_ms{};
    std::size_t memory{};  // bytes of its VM
    std::size_t memory_limit{};
    std::uint64_t steps{}, skipped{}, reloads{};
    std::vector<std::pair<std::string, std::string>> values; // Debug(name, value)
    std::vector<std::string> lines;                          // its last print()s
};
// Every Luau train plugin alive in this process.
[[nodiscard]] std::vector<ScriptPluginStatus> script_plugins();

} // namespace openrts::trainplugin
