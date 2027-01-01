// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// A window's messages asked for without the frames waiting on them. While a
// window is dragged by its title or its edge, or its system menu is open,
// Windows runs a loop of its own inside the call that asks for the messages
// (glfwPollEvents) and comes back only when the mouse is let go: the
// picture stood still, and with it the whole game, its sound and its place
// on the server (the user, 2026-12-25).
//
// Here the messages are asked for on a fiber of the same thread. In Windows'
// loop a timer switches back to the frame, and the next poll() goes on with
// the loop where it was: some 60 to 100 frames a second go by meanwhile.
// Everything stays on one thread and nothing runs inside anything else, so
// a frame and the messages' callbacks need no locks, as before.
//
// Off Windows poll() asks, no more.

#include <memory>

namespace openrts::platform {

class EventPump {
public:
    // `window`: the HWND (null: poll() asks, no more). Made and used on the
    // window's thread, let go before the window.
    explicit EventPump(void* window);
    ~EventPump();
    EventPump(const EventPump&) = delete;
    EventPump& operator=(const EventPump&) = delete;

    // `ask` (glfwPollEvents, or a wait for the events) run to its end, or,
    // while Windows holds the window in its own loop, a step of that loop:
    // `ask` is then the one begun before.
    void poll(void (*ask)());
    // Windows holds the window now: `ask` has not come back.
    [[nodiscard]] bool held() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace openrts::platform
