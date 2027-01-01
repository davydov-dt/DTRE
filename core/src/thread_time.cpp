// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The calling thread's processor time (thread_time.hpp).

#include <openrts/core/thread_time.hpp>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <chrono>
#else
#include <ctime>
#endif

namespace openrts::core {

#ifdef _WIN32

namespace {

// Cycles the thread's counter makes in a millisecond it runs: over 1 ms of
// spinning, the best of five (a spin the system cut into has fewer).
double measure_cycles_per_ms() noexcept {
    using Clock = std::chrono::steady_clock;
    const HANDLE thread = GetCurrentThread();
    double best = 0.0;
    for (int i = 0; i < 5; ++i) {
        ULONG64 before = 0, after = 0;
        QueryThreadCycleTime(thread, &before);
        const auto start = Clock::now();
        double ms = 0.0;
        while ((ms = std::chrono::duration<double, std::milli>(Clock::now() - start).count()) < 1.0) {}
        QueryThreadCycleTime(thread, &after);
        if (ms > 0.0 && static_cast<double>(after - before) / ms > best) best = static_cast<double>(after - before) / ms;
    }
    return best > 0.0 ? best : 3.0e6;
}

} // namespace

double thread_cpu_ms() noexcept {
    static const double cycles_per_ms = measure_cycles_per_ms();
    ULONG64 cycles = 0;
    QueryThreadCycleTime(GetCurrentThread(), &cycles);
    return static_cast<double>(cycles) / cycles_per_ms;
}

#else

double thread_cpu_ms() noexcept {
    timespec time{};
    if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &time) != 0) return 0.0;
    return static_cast<double>(time.tv_sec) * 1000.0 + static_cast<double>(time.tv_nsec) / 1.0e6;
}

#endif

} // namespace openrts::core
