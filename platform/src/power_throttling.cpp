// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// Windows' power throttling off for this process (power_throttling.hpp).
// Nothing of openRTS but its header: the DLL hosts (dllhost/, a project of
// their own, 32 and 64 bits) build this file as it is.
#include <openrts/platform/power_throttling.hpp>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace openrts::platform {

#ifdef _WIN32
namespace {

// The SDK's PROCESS_POWER_THROTTLING_STATE and its constants, our own: an
// older SDK lacks the timers' one (Windows 11), and the functions are looked
// up at run time (SetProcessInformation is Windows 8's: a direct import would
// stop the program from starting on an older Windows).
struct ThrottlingState {
    ULONG version;
    ULONG control_mask;
    ULONG state_mask;
};
constexpr ULONG throttling_version = 1;      // PROCESS_POWER_THROTTLING_CURRENT_VERSION
constexpr ULONG execution_speed = 0x1;       // PROCESS_POWER_THROTTLING_EXECUTION_SPEED
constexpr ULONG timer_resolution = 0x4;      // PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION
constexpr int process_power_throttling = 4;  // PROCESS_INFORMATION_CLASS ProcessPowerThrottling

using ProcessInformationCall = BOOL(WINAPI*)(HANDLE, int, LPVOID, DWORD);

ProcessInformationCall kernel_call(const char* name) noexcept {
    const HMODULE kernel = ::GetModuleHandleW(L"kernel32.dll");
    return kernel ? reinterpret_cast<ProcessInformationCall>(reinterpret_cast<void*>(::GetProcAddress(kernel, name))) : nullptr;
}

} // namespace
#endif

PowerThrottlingResult never_throttle() noexcept {
    PowerThrottlingResult result;
#ifdef _WIN32
    const auto set = kernel_call("SetProcessInformation");
    if (!set) return result; // before Windows 8
    // Both under the process's control, neither throttled (state 0).
    ThrottlingState state{throttling_version, execution_speed | timer_resolution, 0};
    if (set(::GetCurrentProcess(), process_power_throttling, &state, sizeof state)) {
        result.state = PowerThrottling::never;
        return result;
    }
    // Windows 10 knows the speed's only: the timers' bit is refused.
    state.control_mask = execution_speed;
    if (set(::GetCurrentProcess(), process_power_throttling, &state, sizeof state)) {
        result.state = PowerThrottling::speed_only;
        return result;
    }
    const DWORD error = ::GetLastError();
    // Before Windows 10 1709 the class itself is unknown.
    if (error == ERROR_INVALID_PARAMETER || error == ERROR_NOT_SUPPORTED) return result;
    result.state = PowerThrottling::failed;
    result.error = error;
#endif
    return result;
}

bool read_power_throttling(PowerThrottlingState& out) noexcept {
#ifdef _WIN32
    const auto get = kernel_call("GetProcessInformation");
    if (!get) return false;
    ThrottlingState state{throttling_version, 0, 0};
    if (!get(::GetCurrentProcess(), process_power_throttling, &state, sizeof state)) return false;
    out.controlled = state.control_mask;
    out.throttled = state.state_mask;
    return true;
#else
    static_cast<void>(out);
    return false;
#endif
}

} // namespace openrts::platform
