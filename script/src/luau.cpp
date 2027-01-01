// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/script/luau.hpp>

#include <array>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <string_view>

#include <Luau/CodeGen.h>
#include <lua.h>
#include <luacode.h>
#include <lualib.h>

namespace openrts::script {
namespace {

using Clock = std::chrono::steady_clock;

struct Limit {
    Clock::time_point deadline = Clock::time_point::max();
    std::uint64_t operations = 0;
    std::uint64_t most = ~std::uint64_t{0};
    Stop stop = Stop::none;
};

// Luau calls this at every call, return and loop round (gc < 0) and at GC
// steps: an operation each. Their count decides (the same on every
// computer); the clock is the watchdog only, read every 64th time (a clock
// read costs more than such a round).
void interrupt(lua_State* state, const int gc) {
    if (gc >= 0) return;
    auto* limit = static_cast<Limit*>(lua_callbacks(state)->userdata);
    if (!limit) return;
    const auto operations = ++limit->operations;
    if (operations > limit->most) {
        limit->most = ~std::uint64_t{0}; // once: the error unwinds the call
        limit->stop = Stop::operations;
        luaL_error(state, "the script ran past its operations limit");
    }
    if ((operations & 63u) != 0 || Clock::now() <= limit->deadline) return;
    limit->deadline = Clock::time_point::max();
    limit->stop = Stop::watchdog;
    luaL_error(state, "the script hung: it ran past its real time limit");
}

// The budgets by kind (docs/scripting.md, "Budgets"): read as a run or a call starts.
struct BudgetCell {
    std::atomic<std::uint64_t> load, call;
    std::atomic<std::int64_t> watchdog_ms;
};
std::array<BudgetCell, 5>& budgets() {
    static std::array<BudgetCell, 5> table{{
        {10'000'000, 10'000'000, 2000}, // other
        {1'000'000, 20'000, 2000},      // distributor: a step is some hundreds
        {1'000'000, 100'000, 2000},     // stock rules
        {1'000'000, 200'000, 250},      // display: a frame's drawing in loops
        {1'000'000, 1'000'000, 2000},   // track formula: one value at a point
    }};
    return table;
}

// -1: not read yet from OPENRTS_LUAU_NATIVE; else a NativeMode.
std::atomic<int> native_choice{-1};

NativeMode native_from_environment() noexcept {
    const char* value = std::getenv("OPENRTS_LUAU_NATIVE");
    if (!value) return NativeMode::worth_it;
    const std::string_view v(value);
    if (v == "0" || v == "off") return NativeMode::off;
    if (v == "all") return NativeMode::all;
    return NativeMode::worth_it;
}

// One code memory for every state of the process (Luau's shared context
// takes its own lock); never freed, so no state can outlive it.
Luau::CodeGen::SharedCodeGenContext* native_context() {
    static Luau::CodeGen::SharedCodeGenContext* const context = Luau::CodeGen::createSharedCodeGenContext().release();
    return context;
}

} // namespace

bool native_supported() noexcept {
    static const bool supported = Luau::CodeGen::isSupported();
    return supported;
}

NativeMode native_mode() noexcept {
    int choice = native_choice.load(std::memory_order_relaxed);
    if (choice < 0) {
        choice = static_cast<int>(native_from_environment());
        native_choice.store(choice, std::memory_order_relaxed);
    }
    return native_supported() ? static_cast<NativeMode>(choice) : NativeMode::off;
}

void set_native_mode(const NativeMode mode) noexcept {
    native_choice.store(static_cast<int>(mode), std::memory_order_relaxed);
}

void prepare_native(lua_State* main) noexcept {
    if (main && native_mode() != NativeMode::off) Luau::CodeGen::create(main, native_context());
}

int compile_native(lua_State* l, const int index) noexcept {
    const NativeMode mode = native_mode();
    if (!l || mode == NativeMode::off || !lua_isLfunction(l, index) || !Luau::CodeGen::isNativeExecutionEnabled(l)) return 0;
    const unsigned flags = mode == NativeMode::all ? Luau::CodeGen::CodeGen_ColdFunctions : 0u;
    Luau::CodeGen::CompilationStats stats;
    const auto result = Luau::CodeGen::compile(l, index, flags, &stats);
    return result.result == Luau::CodeGen::CodeGenCompilationResult::Success ? static_cast<int>(stats.functionsCompiled) : 0;
}

std::optional<Chunk> compile(const std::string_view source, std::string name, std::string& error) {
    return compile(source, std::move(name), error, nullptr);
}

std::optional<Chunk> compile(const std::string_view source, std::string name, std::string& error, const char* const* mutable_globals,
                             const int debug_level) {
    lua_CompileOptions options{};
    options.mutableGlobals = mutable_globals;
    options.optimizationLevel = 1;
    options.debugLevel = debug_level; // 1: line numbers in messages; 2: the locals too
    std::size_t size = 0;
    char* bytes = luau_compile(source.data(), source.size(), &options, &size);
    if (!bytes) {
        error = name + ": the Luau compiler failed";
        return std::nullopt;
    }
    std::string code(bytes, size);
    std::free(bytes);
    // An error comes back as a zero byte and the message (":line: what").
    if (code.empty() || code[0] == 0) {
        error = name + (code.size() > 1 ? code.substr(1) : std::string(": cannot be compiled"));
        return std::nullopt;
    }
    return Chunk{.name = std::move(name), .bytecode = std::move(code)};
}

Budget budget(const Kind kind) noexcept {
    const auto& cell = budgets()[static_cast<std::size_t>(kind)];
    return {.load_operations = cell.load.load(), .call_operations = cell.call.load(), .watchdog = std::chrono::milliseconds(cell.watchdog_ms.load())};
}

void set_budget(const Kind kind, const Budget& budget) noexcept {
    auto& cell = budgets()[static_cast<std::size_t>(kind)];
    cell.load = budget.load_operations;
    cell.call = budget.call_operations;
    cell.watchdog_ms = budget.watchdog.count();
}

struct Vm::Impl {
    lua_State* main = nullptr;
    lua_State* thread = nullptr;
    int thread_ref = 0;
    Limit limit;
    Kind kind = Kind::other;
    std::chrono::milliseconds time_limit{0}; // its own watchdog; 0: its kind's
    bool loading = false;                    // run(): the chunk's own budget

    bool call(const int arguments, const int results, std::string& error) {
        const auto allowed = budget(kind);
        const auto most = loading ? allowed.load_operations : allowed.call_operations;
        limit.operations = 0;
        limit.most = most == 0 ? ~std::uint64_t{0} : most;
        limit.stop = Stop::none;
        limit.deadline = Clock::now() + (time_limit.count() > 0 ? time_limit : allowed.watchdog);
        const int status = lua_pcall(thread, arguments, results, 0);
        limit.deadline = Clock::time_point::max();
        limit.most = ~std::uint64_t{0};
        if (status == LUA_OK) return true;
        if (limit.stop == Stop::none) limit.stop = Stop::error;
        const char* message = lua_tostring(thread, -1);
        error = message ? message : "a Luau error";
        lua_pop(thread, 1);
        return false;
    }
};

Vm::Vm(const Kind kind) : impl_(std::make_unique<Impl>()) {
    auto& i = *impl_;
    i.kind = kind;
    i.main = luaL_newstate();
    if (!i.main) return;
    prepare_native(i.main);
    luaL_openlibs(i.main);
    luaL_sandbox(i.main);
    lua_callbacks(i.main)->interrupt = interrupt;
    lua_callbacks(i.main)->userdata = &i.limit;
    i.thread = lua_newthread(i.main);
    i.thread_ref = lua_ref(i.main, -1);
    lua_pop(i.main, 1);
    luaL_sandboxthread(i.thread);
}

Vm::~Vm() {
    if (impl_ && impl_->main) lua_close(impl_->main);
}

bool Vm::ok() const noexcept { return impl_->main && impl_->thread; }

lua_State* Vm::thread() const noexcept { return impl_->thread; }

void Vm::set_time_limit(const std::chrono::milliseconds limit) noexcept { impl_->time_limit = limit; }

bool Vm::run(const Chunk& chunk, std::string& error) {
    if (!ok()) {
        error = chunk.name + ": no Luau state";
        return false;
    }
    const std::string name = "=" + chunk.name;
    if (luau_load(impl_->thread, name.c_str(), chunk.bytecode.data(), chunk.bytecode.size(), 0) != 0) {
        const char* message = lua_tostring(impl_->thread, -1);
        error = message ? message : chunk.name + ": cannot be loaded";
        lua_pop(impl_->thread, 1);
        return false;
    }
    (void)compile_native(impl_->thread);
    impl_->loading = true;
    const bool ran = impl_->call(0, 0, error);
    impl_->loading = false;
    return ran;
}

bool Vm::call(const int arguments, const int results, std::string& error) {
    return impl_->call(arguments, results, error);
}

std::uint64_t Vm::last_operations() const noexcept { return impl_->limit.operations; }

Stop Vm::last_stop() const noexcept { return impl_->limit.stop; }

} // namespace openrts::script
