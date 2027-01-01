// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <string>

// Windows' power throttling ("EcoQoS", the efficiency mode): Windows may run
// a program whose window is not in front on lower clocks and coarser timers
// (2026-12-20: about 160 FPS with the game's window in front, 145 behind
// another, the game itself changing nothing but reading the keys). Every
// openRTS program asks at its start never to be throttled: the game, the
// start menu, the server, the dispatchers' workstation, the DLL hosts.
//
// power_throttling.cpp needs nothing but Windows (the DLL hosts build it as
// it is); the line about it (never_throttle_line) is in platform.cpp.
namespace openrts::platform {

enum class PowerThrottling {
    never,       // set: never throttled, its timers' resolution kept too
    speed_only,  // set for the speed; this Windows has no timers' rule (before Windows 11)
    unsupported, // this Windows has no power throttling for programs (before Windows 10 1709), or not Windows
    failed,      // Windows refused (`error`)
};

struct PowerThrottlingResult {
    PowerThrottling state = PowerThrottling::unsupported;
    unsigned long error = 0; // GetLastError() when failed
};

// Asks Windows never to throttle this process (SetProcessInformation,
// ProcessPowerThrottling: the speed and the timers' resolution taken under
// the process's own control, throttling off for both). Off Windows:
// unsupported, nothing done.
PowerThrottlingResult never_throttle() noexcept;

// What Windows says now (GetProcessInformation): `controlled` the parts the
// process controls (1: the speed, 4: the timers' resolution), `throttled`
// those of them throttled. False when Windows does not say.
struct PowerThrottlingState {
    unsigned long controlled = 0;
    unsigned long throttled = 0;
};
[[nodiscard]] bool read_power_throttling(PowerThrottlingState& state) noexcept;

// never_throttle(), then its log line in the interface's language (tr):
// done, or not on this Windows, or the error. Empty off Windows.
[[nodiscard]] std::string never_throttle_line();

} // namespace openrts::platform
