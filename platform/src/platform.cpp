#include <openrts/platform/platform.hpp>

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

} // namespace openrts::platform
