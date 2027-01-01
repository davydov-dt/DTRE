// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/platform/platform.hpp>
#include <openrts/platform/power_throttling.hpp>
#include <openrts/ui/text.hpp>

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

std::string_view module_name() noexcept {
    return "openrts_platform";
}

bool app_in_front() noexcept {
#ifdef _WIN32
    const HWND front = ::GetForegroundWindow();
    if (!front) return false;
    DWORD process = 0;
    ::GetWindowThreadProcessId(front, &process);
    return process == ::GetCurrentProcessId();
#else
    return true;
#endif
}

bool held_anywhere(const HeldKey key) noexcept {
#ifdef _WIN32
    int code = 0;
    switch (key) {
    case HeldKey::mouse_forward: code = VK_XBUTTON2; break;
    case HeldKey::backspace: code = VK_BACK; break;
    case HeldKey::right_ctrl: code = VK_RCONTROL; break;
    }
    return code != 0 && (::GetAsyncKeyState(code) & 0x8000) != 0;
#else
    (void)key;
    return false;
#endif
}

std::string never_throttle_line() {
#ifdef _WIN32
    using ui::tr;
    const auto result = never_throttle();
    switch (result.state) {
    case PowerThrottling::never:
        return tr("Windows power saving is off for this program: it runs at full speed with its window in the background too.");
    case PowerThrottling::speed_only:
        return tr("Windows power saving is off for this program's speed; this Windows has no rule for its timers.");
    case PowerThrottling::unsupported: return tr("Windows power saving: this Windows has none for programs, nothing to turn off.");
    case PowerThrottling::failed: return ui::trf("Windows power saving could not be turned off for this program (error %lu).", result.error);
    }
#endif
    return {};
}

} // namespace openrts::platform
