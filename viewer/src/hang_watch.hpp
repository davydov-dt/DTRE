// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The main thread's last sign of life, watched from a thread of its own. A
// step that does not end in its time is said in the log with where it
// stopped: a frame waiting on the video card's driver (testers 2026-12-15:
// a Radeon HD 7520G on OpenGL stayed on «Подготовка сцены», its log ending
// with the first frame begun). Before the game's first frames are shown it
// is said in a window too, with what to try: the player sees only the
// loading picture standing still. The watch does nothing to the main thread.
// OPENRTS_HANG_WATCH=off: no watch; =log: the log only, no window.

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>

namespace openrts::viewer {

class HangWatch {
public:
    // `graphics`: the API and the video card, for the log and the window.
    // `may_show_window`: false for automated runs (a capture).
    HangWatch(std::string graphics, bool may_show_window);
    ~HangWatch();
    HangWatch(const HangWatch&) = delete;
    HangWatch& operator=(const HangWatch&) = delete;

    // The main thread is now at `step` (English, as tr() takes it; a string
    // literal, kept by its pointer), to end within `limit_seconds`. Until
    // the first frames are shown each step is said in the log as well.
    void beat(const char* step, int limit_seconds);
    // A step of a frame: a minute while the first frames are made (the
    // pipelines made on first use), then 30 s.
    void frame_step(const char* step);
    // A frame shown on the screen: after the first few, steps are no longer
    // logged and a hang no longer opens a window.
    void frame_shown();

private:
    void run();

    std::string graphics_;
    bool may_show_window_ = false;
    bool on_ = true;
    std::atomic<const char*> step_{nullptr};
    std::atomic<std::int64_t> since_ms_{0};
    std::atomic<int> limit_seconds_{60};
    std::atomic<std::uint64_t> beats_{0};
    std::atomic<int> frames_shown_{0};
    std::mutex mutex_;
    std::condition_variable wake_;
    bool stop_ = false;
    std::thread thread_;
};

} // namespace openrts::viewer
