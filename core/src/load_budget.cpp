// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/core/load_budget.hpp>

#include <algorithm>
#include <bit>
#include <condition_variable>
#include <cstdlib>
#include <limits>
#include <mutex>
#include <string_view>
#include <thread>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace openrts::core {
namespace {

enum class Mode { automatic, fixed, legacy };

struct Budget {
    std::mutex mutex;
    std::condition_variable freed;
    std::size_t busy = 0;
    std::size_t waiting = 0;
    bool playing = false;
    Mode mode = Mode::automatic;
    std::size_t fixed = 0;
    std::size_t processors = 1;

    Budget() {
        processors = available_processors();
        // OPENRTS_LOAD_THREADS: a number of slots, or "legacy".
        if (const char* value = std::getenv("OPENRTS_LOAD_THREADS")) {
            const std::string_view text{value};
            if (text == "legacy") {
                mode = Mode::legacy;
            } else if (const long n = std::strtol(value, nullptr, 10); n > 0) {
                mode = Mode::fixed;
                fixed = static_cast<std::size_t>(n);
            }
        }
    }

    // Jobs at once (the lock held): now, or `in_game` or not.
    [[nodiscard]] std::size_t slots_when(const bool in_game) const noexcept {
        switch (mode) {
        case Mode::legacy: return (std::numeric_limits<std::size_t>::max)();
        case Mode::fixed: return fixed;
        case Mode::automatic: break;
        }
        if (in_game) return std::clamp<std::size_t>(processors / 4, 1, 4);
        return (std::max)(processors - 1, std::size_t{2});
    }
    [[nodiscard]] std::size_t slots() const noexcept { return slots_when(playing); }
    // In the game's slots below normal priority: only with a processor to
    // spare. Two or three of them are the frame's and the driver's, all
    // taken on a weak CPU, and a lowered thread got one only when Windows
    // lifted a starved thread, a moment every few seconds: on an FX held to
    // two cores the rails left at the loading's limit never came (testers'
    // bench, 2026-12-15).
    [[nodiscard]] bool lowered() const noexcept { return mode != Mode::legacy && playing && processors >= 4; }
};

Budget& budget() {
    static Budget instance;
    return instance;
}

// Slots this thread holds (a nested LoadSlot takes none).
thread_local int slot_depth = 0;

} // namespace

std::size_t available_processors() noexcept {
#ifdef _WIN32
    DWORD_PTR process = 0, system = 0;
    if (GetProcessAffinityMask(GetCurrentProcess(), &process, &system) && process != 0)
        return static_cast<std::size_t>(std::popcount(static_cast<unsigned long long>(process)));
#endif
    return (std::max)(std::thread::hardware_concurrency(), 1u);
}

void set_load_playing(const bool playing) noexcept {
    auto& b = budget();
    {
        const std::scoped_lock lock(b.mutex);
        if (b.playing == playing) return;
        b.playing = playing;
    }
    b.freed.notify_all();
}

LoadBudgetState load_budget() noexcept {
    auto& b = budget();
    const std::scoped_lock lock(b.mutex);
    const bool legacy = b.mode == Mode::legacy;
    return {.processors = b.processors,
            .slots = legacy ? 0 : b.slots(),
            .loading_slots = legacy ? 0 : b.slots_when(false),
            .game_slots = legacy ? 0 : b.slots_when(true),
            .busy = b.busy,
            .waiting = b.waiting,
            .playing = b.playing,
            .legacy = legacy,
            .low_priority = b.lowered(),
            .game_low_priority = !legacy && b.processors >= 4};
}

bool load_budget_legacy() noexcept {
    return budget().mode == Mode::legacy;
}

LoadSlot::LoadSlot(const Work work) {
    auto& b = budget();
    if (b.mode == Mode::legacy) return;
    if (++slot_depth > 1) return;
    bool lower = false;
    {
        std::unique_lock lock(b.mutex);
        ++b.waiting;
        b.freed.wait(lock, [&] { return b.busy < b.slots(); });
        --b.waiting;
        ++b.busy;
        lower = b.lowered() && work == Work::cpu;
    }
    held_ = true;
#ifdef _WIN32
    if (lower) {
        const HANDLE self = GetCurrentThread();
        priority_ = GetThreadPriority(self);
        if (priority_ != THREAD_PRIORITY_ERROR_RETURN && priority_ > THREAD_PRIORITY_BELOW_NORMAL)
            lowered_ = SetThreadPriority(self, THREAD_PRIORITY_BELOW_NORMAL) != 0;
    }
#else
    (void)lower;
#endif
}

LoadSlot::~LoadSlot() {
    auto& b = budget();
    if (b.mode == Mode::legacy) return;
    --slot_depth;
    if (!held_) return;
#ifdef _WIN32
    // The thread goes back to its pool as it came.
    if (lowered_) SetThreadPriority(GetCurrentThread(), priority_);
#endif
    {
        const std::scoped_lock lock(b.mutex);
        --b.busy;
    }
    b.freed.notify_one();
}

LoadHelpers::LoadHelpers(const unsigned wanted) {
    auto& b = budget();
    if (b.mode == Mode::legacy) {
        threads_ = wanted != 0 ? wanted : (std::max)(std::thread::hardware_concurrency(), 1u);
        return;
    }
    const std::size_t asked = wanted != 0 ? wanted : b.processors;
    const std::scoped_lock lock(b.mutex);
    const std::size_t slots = b.slots();
    const std::size_t free = b.busy < slots ? slots - b.busy : 0;
    taken_ = (std::min)(asked > 0 ? asked - 1 : 0, free);
    b.busy += taken_;
    threads_ = static_cast<unsigned>(1 + taken_);
}

LoadHelpers::~LoadHelpers() {
    if (taken_ == 0) return;
    auto& b = budget();
    {
        const std::scoped_lock lock(b.mutex);
        b.busy -= taken_;
    }
    b.freed.notify_all();
}

} // namespace openrts::core
