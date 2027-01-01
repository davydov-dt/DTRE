// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

struct lua_State;

// Luau, the scripting language of openRTS's own modules (docs/scripting.md).
namespace openrts::script {

// A chunk compiled to Luau bytecode, shared by every VM that runs it.
struct Chunk {
    std::string name;     // the file, for messages ("vr292.lua:12: ...")
    std::string bytecode;
};

// Compiles `source`; nullopt and the message ("name:line: what") on an error.
[[nodiscard]] std::optional<Chunk> compile(std::string_view source, std::string name, std::string& error);
// The same with globals whose fields change while the chunk runs (a train
// plugin's Loco and Engine): Luau then reads `Loco.Speed` every time instead
// of once when the chunk loads (its import optimization); null-terminated.
// `debug_level` 2 keeps the locals' names too (the mods' debugger).
[[nodiscard]] std::optional<Chunk> compile(std::string_view source, std::string name, std::string& error, const char* const* mutable_globals,
                                           int debug_level = 1);

// Luau's native code (Luau.CodeGen: machine code made from the bytecode when
// a chunk loads). On where the CPU supports it; OPENRTS_LUAU_NATIVE=0 turns
// it off for the process, =all makes even the functions Luau thinks not
// worth it native. Native code keeps the interrupt (the time limits); a
// function given a breakpoint goes back to the interpreter.
enum class NativeMode { off, worth_it, all };
[[nodiscard]] bool native_supported() noexcept;
[[nodiscard]] NativeMode native_mode() noexcept;
// For states made and chunks loaded from now on (tests, benchmarks).
void set_native_mode(NativeMode mode) noexcept;
// Right after a state is made: its native code shares one code memory with
// every other state of the process.
void prepare_native(lua_State* main) noexcept;
// After luau_load put a chunk's function at `index`: its native code, if
// native code is on and the state was prepared. How many of the chunk's
// functions got native code (0 when off).
int compile_native(lua_State* l, int index = -1) noexcept;

// Whose script a state runs: each kind has a budget of its own, for what
// they do differs (docs/scripting.md, "Budgets").
enum class Kind : std::uint8_t {
    other,         // a tool's, a test's
    distributor,   // an air distributor's step(c, dt): once a car a brake step
    stock_rules,   // the stock rules' car(c): once a car as it is loaded
    display,       // a train display's Draw and Event: once a frame, drawing in loops
    track_formula, // a track formula's value at a point: thousands of times a stretch
};

// A script's budget. Operations are what decides: Luau's calls, returns and
// loop rounds counted, the same on every computer, so a script is stopped at
// the same place on a fast processor and on a slow one, and what the game
// computes does not depend on the processor's speed. The real time is only
// the emergency watchdog of a script that hangs all the same (a long call
// into a library counts no operations).
struct Budget {
    std::uint64_t load_operations{}; // running the chunk itself (its top level); 0: not limited
    std::uint64_t call_operations{}; // one call: a step, a Draw, a formula's value; 0: not limited
    std::chrono::milliseconds watchdog{2000};
};
[[nodiscard]] Budget budget(Kind kind) noexcept;
// For the states' runs and calls from now on (tests, tools).
void set_budget(Kind kind, const Budget& budget) noexcept;

// Why the last run or call stopped.
enum class Stop : std::uint8_t { none, error, operations, watchdog };

// One sandboxed Luau state running one chunk:
// - Luau's own safe libraries only (no files, no processes; `os` has only
//   the clock), their globals frozen (luaL_sandbox);
// - the script's globals in a table of its own (luaL_sandboxthread);
// - every run and call under its kind's budget of operations, and under
//   the watchdog: a script that loops for ever is stopped with an error
//   instead of hanging the game.
class Vm {
public:
    explicit Vm(Kind kind = Kind::other);
    ~Vm();
    Vm(const Vm&) = delete;
    Vm& operator=(const Vm&) = delete;

    [[nodiscard]] bool ok() const noexcept;
    // Runs the chunk (it defines its functions); false and the message.
    bool run(const Chunk& chunk, std::string& error);
    // The script's thread: push a function and its arguments with lua.h,
    // then call().
    [[nodiscard]] lua_State* thread() const noexcept;
    // Calls the function under the arguments pushed on thread(); false and
    // the message on an error or a timeout (nothing left on the stack then).
    bool call(int arguments, int results, std::string& error);
    // This state's own watchdog instead of its kind's.
    void set_time_limit(std::chrono::milliseconds limit) noexcept;
    // The operations of the last run or call, and why it stopped.
    [[nodiscard]] std::uint64_t last_operations() const noexcept;
    [[nodiscard]] Stop last_stop() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace openrts::script
