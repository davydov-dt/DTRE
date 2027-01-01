// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/platform/event_pump.hpp>

#include <exception>
#include <utility>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
// After windows.h.
#include <commctrl.h>
#endif

namespace openrts::platform {

#ifdef _WIN32

struct EventPump::Impl {
    HWND window = nullptr;
    void* frames = nullptr; // the fiber the frames run on: the thread itself
    void* asking = nullptr; // the one the messages are asked for on
    bool converted = false; // the thread was made a fiber here
    void (*ask)() = nullptr;
    bool in_ask = false; // `ask` begun and not come back
    std::exception_ptr error;

    static constexpr UINT_PTR subclass_id = 0x6F525453; // "oRTS"
    static constexpr UINT_PTR timer_id = 0x6F525453;

    static void CALLBACK asking_loop(void* self_pointer) {
        auto& self = *static_cast<Impl*>(self_pointer);
        for (;;) {
            try {
                self.ask();
            } catch (...) {
                self.error = std::current_exception();
            }
            self.in_ask = false;
            SwitchToFiber(self.frames);
        }
    }

    // In Windows' own loop: back to the frame. (Elsewhere, in the loop of a
    // message box a frame opened, there is nowhere to go back to.)
    static void CALLBACK tick(HWND window, UINT, const UINT_PTR id, DWORD) {
        DWORD_PTR self_pointer = 0;
        if (id != timer_id || !GetWindowSubclass(window, procedure, subclass_id, &self_pointer)) return;
        auto& self = *reinterpret_cast<Impl*>(self_pointer);
        if (GetCurrentFiber() == self.asking) SwitchToFiber(self.frames);
    }

    static LRESULT CALLBACK procedure(HWND window, const UINT message, const WPARAM wparam, const LPARAM lparam, UINT_PTR, DWORD_PTR) {
        switch (message) {
        case WM_ENTERSIZEMOVE:
        case WM_ENTERMENULOOP:
            SetTimer(window, timer_id, USER_TIMER_MINIMUM, tick);
            break;
        case WM_EXITSIZEMOVE:
        case WM_EXITMENULOOP:
            KillTimer(window, timer_id);
            break;
        case WM_NCLBUTTONDOWN:
            // The title pressed and the mouse not moved: Windows waits half
            // a second for a move before its loop begins, and no timer goes
            // by meanwhile. A move in the queue, to where the mouse is, ends
            // that wait.
            if (wparam == HTCAPTION) {
                POINT at{static_cast<short>(LOWORD(lparam)), static_cast<short>(HIWORD(lparam))};
                ScreenToClient(window, &at);
                PostMessageW(window, WM_MOUSEMOVE, 0, MAKELPARAM(at.x, at.y));
            }
            break;
        default: break;
        }
        return DefSubclassProc(window, message, wparam, lparam);
    }

    void go_on() {
        SwitchToFiber(asking);
        if (error) std::rethrow_exception(std::exchange(error, nullptr));
    }
};

EventPump::EventPump(void* window) : impl_(std::make_unique<Impl>()) {
    if (!window) return;
    impl_->window = static_cast<HWND>(window);
    impl_->converted = IsThreadAFiber() == FALSE;
    impl_->frames = impl_->converted ? ConvertThreadToFiberEx(nullptr, FIBER_FLAG_FLOAT_SWITCH) : GetCurrentFiber();
    if (!impl_->frames) return;
    constexpr SIZE_T committed = 64 * 1024, reserved = 4 * 1024 * 1024; // the callbacks' stack
    impl_->asking = CreateFiberEx(committed, reserved, FIBER_FLAG_FLOAT_SWITCH, Impl::asking_loop, impl_.get());
    if (impl_->asking && !SetWindowSubclass(impl_->window, Impl::procedure, Impl::subclass_id, reinterpret_cast<DWORD_PTR>(impl_.get()))) {
        DeleteFiber(impl_->asking);
        impl_->asking = nullptr; // asked for as ever
    }
}

EventPump::~EventPump() {
    if (impl_->asking) {
        // Let go in the middle of a drag (the game ends): Windows' loop is
        // ended first, its stack is on the fiber.
        for (int step = 0; impl_->in_ask && step < 200; ++step) {
            SendMessageW(impl_->window, WM_CANCELMODE, 0, 0);
            SwitchToFiber(impl_->asking);
        }
        KillTimer(impl_->window, Impl::timer_id);
        RemoveWindowSubclass(impl_->window, Impl::procedure, Impl::subclass_id);
        if (impl_->in_ask) {
            // It would not end: left as it is, its stack is in use.
            static_cast<void>(impl_.release());
            return;
        }
        DeleteFiber(impl_->asking);
    }
    if (impl_->converted && impl_->frames) ConvertFiberToThread();
}

void EventPump::poll(void (*ask)()) {
    if (!impl_->asking || GetCurrentFiber() != impl_->frames) {
        ask();
        return;
    }
    if (!impl_->in_ask) {
        impl_->ask = ask;
        impl_->in_ask = true;
    }
    impl_->go_on();
}

bool EventPump::held() const noexcept { return impl_->in_ask; }

#else

struct EventPump::Impl {};

EventPump::EventPump(void*) {}
EventPump::~EventPump() = default;
void EventPump::poll(void (*ask)()) { ask(); }
bool EventPump::held() const noexcept { return false; }

#endif

} // namespace openrts::platform
