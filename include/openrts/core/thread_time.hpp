// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The processor's time the calling thread has run: what scripts are charged
// for the load they put on the computer (docs/mods-api.md §1.6,
// docs/scripting.md). Unlike real time it does not count the time the
// system gave the processor to other threads and programs.
//
// Windows: the thread's cycle count (QueryThreadCycleTime) divided by the
// cycles a millisecond takes, measured once when first asked (a few
// milliseconds). Microsoft warns that cycles are not time: the count
// depends on the processor and on how it keeps its frequency, so this is
// an estimate, good to a few percent on today's processors (their cycle
// counter runs at a constant rate). GetThreadTimes is exact in its unit
// but moves in steps of 15.6 ms (measured 2026-12-19: 2000 calls of
// 0.05 ms gave 6 non-zero readings), useless for calls of microseconds.
// Elsewhere: the thread's clock (CLOCK_THREAD_CPUTIME_ID).
//
// A load guard only: nothing a simulation decides may depend on it.

namespace openrts::core {

// Milliseconds, counted from some moment before the first call; only
// differences mean something. About 0.1 µs a call on Windows.
[[nodiscard]] double thread_cpu_ms() noexcept;

} // namespace openrts::core
