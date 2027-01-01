// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <cstddef>

namespace openrts::core {

// The logical processors this process may run on: its affinity mask
// (std::thread::hardware_concurrency counts the machine's, a process held
// to two of them by the user or a launcher included).
[[nodiscard]] std::size_t available_processors() noexcept;

// The loading threads' shared budget (docs/profiling.md, "Loading
// threads"): every background load (world tiles, models, textures, terrain,
// trains, signals, cargo, road traffic) runs in a slot of it, however many
// of the loaders ask at once; a job splitting its own work (a texture's
// blocks) takes the free slots beside its own for that. The slots follow the
// processors:
//  - behind the loading screen (nobody plays yet, or the window is in the
//    background): all but one of them, at least two;
//  - in the game: a quarter of them, one to four; below normal priority
//    with four processors or more, so a weak CPU's frame and simulation
//    come first (testers' FX-8370 and two-thread machines: loading took the
//    time the frame needed). With fewer the frame and the driver take them
//    all and a lowered job is starved: normal priority there.
// The scene keeps the loading's slots while the world around the camera
// stays behind (set_load_playing(false): the loading given up at its
// limit, or a backlog kept for seconds).
// OPENRTS_LOAD_THREADS=N: N slots always (benchmarks, tests); =legacy: no
// budget, each loader as before it (the pools' own limits, a texture's
// blocks on all the machine's threads).
struct LoadBudgetState {
    std::size_t processors{};
    std::size_t slots{};   // jobs at once now
    std::size_t loading_slots{}; // behind the loading screen
    std::size_t game_slots{};    // in the game
    std::size_t busy{};    // slots taken (jobs and their helpers)
    std::size_t waiting{}; // jobs waiting for one
    bool playing = false;
    bool legacy = false;
    bool low_priority = false; // jobs run below normal priority now
    bool game_low_priority = false; // in the game they will (four processors or more)
};

// The game shown (the loading screen gone, the window in front): the
// budget's in-game slots and priority.
void set_load_playing(bool playing) noexcept;
[[nodiscard]] LoadBudgetState load_budget() noexcept;
// OPENRTS_LOAD_THREADS=legacy: the loaders keep their old limits.
[[nodiscard]] bool load_budget_legacy() noexcept;

// A slot held for a job's life: waits for a free one. Taken once on a
// thread (a nested one is free). Gpu work (models made with their buffers
// and textures) keeps its thread's priority: wgpu's locks it holds must not
// wait for the lowered thread to be given a processor.
class LoadSlot {
public:
    enum class Work { cpu, gpu };
    explicit LoadSlot(Work work = Work::cpu);
    ~LoadSlot();
    LoadSlot(const LoadSlot&) = delete;
    LoadSlot& operator=(const LoadSlot&) = delete;

private:
    bool held_ = false;
    bool lowered_ = false;
    int priority_ = 0;
};

// Helper threads for one job's own work: up to `wanted` threads, the job's
// own one and the free slots beside it, taken without waiting and given
// back when this goes. Legacy: `wanted` as asked (0: the machine's).
class LoadHelpers {
public:
    explicit LoadHelpers(unsigned wanted);
    ~LoadHelpers();
    LoadHelpers(const LoadHelpers&) = delete;
    LoadHelpers& operator=(const LoadHelpers&) = delete;
    [[nodiscard]] unsigned threads() const noexcept { return threads_; }

private:
    unsigned threads_ = 1;
    std::size_t taken_ = 0;
};

} // namespace openrts::core
