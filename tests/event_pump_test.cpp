// The frames going on while Windows holds a window in a loop of its own
// (platform/event_pump.hpp): a hidden window whose procedure runs such a
// loop as a drag does (WM_ENTERSIZEMOVE, its own GetMessage, then
// WM_EXITSIZEMOVE). Then a loop of Windows' own, in its kernel as a drag's
// is: a window's menu, opened on a desktop of the test's own, where neither
// the user's screen nor the mouse is touched.
#include <iostream>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <chrono>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>

#include <openrts/platform/event_pump.hpp>

namespace {

using openrts::platform::EventPump;

int failures = 0;
void check(const bool condition, const std::string& what) {
    if (condition) return;
    ++failures;
    std::cout << "FAIL: " << what << '\n';
}

using Clock = std::chrono::steady_clock;
double ms_since(const Clock::time_point from) { return std::chrono::duration<double, std::milli>(Clock::now() - from).count(); }

constexpr UINT hold_message = WM_APP + 1; // wparam: for so many ms, 0: till cancelled
constexpr UINT count_message = WM_APP + 2;
constexpr UINT throw_message = WM_APP + 3;
constexpr UINT menu_message = WM_APP + 4;
bool holding = false, cancelled = false, thrown = false, menu_opened = false;
int counted = 0, asked = 0;

// The loop of a drag.
void hold(const HWND window, const double for_ms) {
    holding = true;
    cancelled = false;
    SendMessageW(window, WM_ENTERSIZEMOVE, 0, 0);
    const auto from = Clock::now();
    MSG message;
    while (!cancelled && (for_ms <= 0.0 || ms_since(from) < for_ms) && GetMessageW(&message, nullptr, 0, 0) > 0) DispatchMessageW(&message);
    SendMessageW(window, WM_EXITSIZEMOVE, 0, 0);
    holding = false;
}

LRESULT CALLBACK procedure(HWND window, const UINT message, const WPARAM wparam, const LPARAM lparam) {
    switch (message) {
    case hold_message: hold(window, static_cast<double>(wparam)); return 0;
    case count_message: ++counted; return 0;
    case throw_message: thrown = true; return 0;
    case menu_message: {
        holding = true;
        const HMENU menu = CreatePopupMenu();
        AppendMenuW(menu, MF_STRING, 1, L"1");
        menu_opened = TrackPopupMenu(menu, TPM_LEFTALIGN, 10, 10, 0, window, nullptr) != FALSE;
        DestroyMenu(menu);
        holding = false;
        return 0;
    }
    case WM_CANCELMODE: cancelled = true; return 0;
    default: return DefWindowProcW(window, message, wparam, lparam);
    }
}

void ask() {
    ++asked;
    MSG message;
    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    if (thrown) {
        thrown = false;
        throw std::runtime_error("from a callback");
    }
}

// On a thread and a desktop of its own: Windows' menu loop.
void windows_own_loop(const HINSTANCE instance, const wchar_t* class_name) {
    const HDESK desktop = CreateDesktopW(L"openrts_event_pump_test", nullptr, nullptr, 0, GENERIC_ALL, nullptr);
    if (!desktop || !SetThreadDesktop(desktop)) {
        std::cout << "Windows' own loop: not checked, no desktop of its own (error " << GetLastError() << ")\n";
        if (desktop) CloseDesktop(desktop);
        return;
    }
    const HWND window = CreateWindowW(class_name, L"", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 0, 0, 200, 200, nullptr, nullptr, instance, nullptr);
    check(window != nullptr, "a window on the test's desktop");
    if (window) {
        EventPump pump(window);
        for (int k = 0; k < 20; ++k) pump.poll(ask); // the window's first messages
        PostMessageW(window, menu_message, 0, 0);
        int frames = 0;
        counted = 0;
        double longest = 0.0;
        const auto from = Clock::now();
        do {
            const auto began = Clock::now();
            pump.poll(ask);
            longest = (std::max)(longest, ms_since(began));
            if (!pump.held()) break;
            ++frames;
            // What a frame does meanwhile: calls into Windows that call the window back.
            SendMessageW(window, count_message, 0, 0);
            SetWindowPos(window, nullptr, 0, 0, 200 + frames % 7, 200, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
            if (ms_since(from) > 600.0) EndMenu();
        } while (ms_since(from) < 5000.0);
        std::cout << "Windows' own loop for 600 ms: " << frames << " frames, the longest wait " << longest << " ms\n";
        check(!pump.held() && !holding, "Windows' own loop ended");
        check(menu_opened, "the menu was opened");
        check(frames >= 12, "frames in Windows' own loop: " + std::to_string(frames));
        check(counted == frames, "the window called back in it: " + std::to_string(counted) + " of " + std::to_string(frames));
        const int before = asked;
        pump.poll(ask);
        check(asked == before + 1 && !pump.held(), "asked after Windows' own loop");
    }
    if (window) DestroyWindow(window);
    CloseDesktop(desktop);
}

} // namespace

int main() {
    WNDCLASSW kind{};
    kind.lpfnWndProc = procedure;
    kind.hInstance = GetModuleHandleW(nullptr);
    kind.lpszClassName = L"openrts_event_pump_test";
    RegisterClassW(&kind);
    const HWND window = CreateWindowW(kind.lpszClassName, L"", WS_OVERLAPPEDWINDOW, 0, 0, 200, 200, nullptr, nullptr, kind.hInstance, nullptr);
    check(window != nullptr, "a window");
    if (!window) return 1;
    {
        EventPump pump(window);
        // By itself: every poll asks once, to its end.
        for (int k = 0; k < 1000; ++k) {
            PostMessageW(window, count_message, 0, 0);
            pump.poll(ask);
            if (pump.held()) break;
        }
        check(asked == 1000 && counted == 1000 && !pump.held(), "1000 polls: " + std::to_string(asked) + " asked, " + std::to_string(counted) + " messages");

        // Held for 600 ms: the frames go on, and the messages with them.
        PostMessageW(window, hold_message, 600, 0);
        int frames = 0;
        double longest = 0.0;
        counted = 0;
        const auto from = Clock::now();
        do {
            const auto began = Clock::now();
            pump.poll(ask);
            longest = (std::max)(longest, ms_since(began));
            if (pump.held()) {
                ++frames;
                PostMessageW(window, count_message, 0, 0);
            }
        } while (pump.held() && ms_since(from) < 5000.0);
        check(!holding && !pump.held(), "the drag ended");
        check(frames >= 12, "frames while held for 600 ms: " + std::to_string(frames));
        check(counted >= frames - 1, "messages while held: " + std::to_string(counted) + " of " + std::to_string(frames));
        check(longest < 200.0, "the longest wait " + std::to_string(longest) + " ms");
        std::cout << "held for 600 ms: " << frames << " frames, the longest wait " << longest << " ms\n";

        // A callback's exception comes to the frame, and the next poll asks again.
        PostMessageW(window, throw_message, 0, 0);
        bool caught = false;
        try {
            pump.poll(ask);
        } catch (const std::runtime_error&) {
            caught = true;
        }
        check(caught && !pump.held(), "an exception of a callback");
        const int before = asked;
        pump.poll(ask);
        check(asked == before + 1, "asked after it");

        // A loop a frame itself opened (a message box): nothing to go back to.
        hold(window, 60.0);
        check(!holding && !pump.held(), "a loop on the frame's own fiber");
    }
    {
        // Let go in the middle of a drag: Windows' loop is ended.
        std::optional<EventPump> pump(std::in_place, window);
        PostMessageW(window, hold_message, 0, 0);
        for (int k = 0; k < 3; ++k) pump->poll(ask);
        check(pump->held() && holding, "held without an end");
        pump.reset();
        check(!holding, "ended with the pump");
        check(IsThreadAFiber() == FALSE, "the thread is no fiber after it");
    }
    {
        // No window: asks, no more.
        EventPump pump(nullptr);
        const int before = asked;
        pump.poll(ask);
        check(asked == before + 1 && !pump.held(), "no window");
    }
    DestroyWindow(window);
    std::thread(windows_own_loop, kind.hInstance, kind.lpszClassName).join();
    if (failures == 0) std::cout << "event pump: ok\n";
    return failures == 0 ? 0 : 1;
}

#else

int main() {
    std::cout << "event pump: Windows only\n";
    return 0;
}

#endif
