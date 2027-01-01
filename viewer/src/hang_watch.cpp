// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "hang_watch.hpp"

#include "file_dialog.hpp"

#include <openrts/ui/text.hpp>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string_view>
#include <utility>

#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

namespace openrts::viewer {
namespace {

std::int64_t now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// The steps logged and the window allowed until this many frames are shown.
constexpr int first_frames = 3;

#ifdef _WIN32
std::wstring wide_of(const std::string& text) {
    const int n = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, nullptr, 0);
    if (n <= 0) return {};
    std::wstring wide(static_cast<std::size_t>(n), L' ');
    MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, wide.data(), n);
    return wide;
}
#endif

} // namespace

HangWatch::HangWatch(std::string graphics, const bool may_show_window)
    : graphics_(std::move(graphics)), may_show_window_(may_show_window) {
    if (const char* value = std::getenv("OPENRTS_HANG_WATCH")) {
        const std::string_view setting{value};
        if (setting == "off") on_ = false;
        if (setting == "log") may_show_window_ = false;
    }
    since_ms_ = now_ms();
    if (on_) thread_ = std::thread([this] { run(); });
}

HangWatch::~HangWatch() {
    {
        const std::lock_guard lock(mutex_);
        stop_ = true;
    }
    wake_.notify_all();
    if (thread_.joinable()) thread_.join();
}

void HangWatch::beat(const char* const step, const int limit_seconds) {
    if (!on_) return;
    step_ = step;
    limit_seconds_ = limit_seconds;
    since_ms_ = now_ms();
    ++beats_;
    if (frames_shown_.load() < first_frames) {
        std::fprintf(stdout, "%s%c", ui::trf("step: %s", ui::tr(step)).c_str(), 10);
        std::fflush(stdout);
    }
}

void HangWatch::frame_step(const char* const step) {
    beat(step, frames_shown_.load() < first_frames ? 60 : 30);
}

void HangWatch::frame_shown() {
    if (frames_shown_.load() < first_frames) ++frames_shown_;
}

void HangWatch::run() {
    std::uint64_t reported = 0;
    bool reported_any = false;
    const char* reported_step = nullptr;
    std::int64_t reported_since = 0;
    bool window_shown = false;
    std::int64_t last_wake = now_ms();
    bool dialog = false;
    std::unique_lock lock(mutex_);
    while (!stop_) {
        wake_.wait_for(lock, std::chrono::milliseconds(500));
        if (stop_) break;
        const std::int64_t now = now_ms();
        // The PC asleep or the process paused (a debugger): the step's time
        // starts again, it did not hang.
        if (now - last_wake > 5000) since_ms_ = now;
        last_wake = now;
        // The system's file dialog is the player's to close.
        if (system_dialog_open()) since_ms_ = now;
        if (dialog != system_dialog_open()) {
            dialog = !dialog;
            std::fprintf(stdout, "%s%c", dialog ? ui::tr("the system's file dialog opened") : ui::tr("the system's file dialog closed"), 10);
            std::fflush(stdout);
        }
        const std::uint64_t beat = beats_.load();
        if (reported_any && beat != reported) {
            // The main thread came back: the step was slow, not stuck.
            std::fprintf(stdout, "%s%c",
                         ui::trf("hang watch: \"%s\" ended after %lld s", ui::tr(reported_step),
                                 static_cast<long long>((now - reported_since) / 1000))
                             .c_str(),
                         10);
            std::fflush(stdout);
            reported_any = false;
        }
        const char* step = step_.load();
        const std::int64_t since = since_ms_.load();
        const int limit = limit_seconds_.load();
        if (step == nullptr || (reported_any && beat == reported) || now - since < static_cast<std::int64_t>(limit) * 1000) continue;
        reported = beat;
        reported_any = true;
        reported_step = step;
        reported_since = since;
        const auto waited = static_cast<long long>((now - since) / 1000);
        std::fprintf(stdout, "%s%c",
                     ui::trf("hang watch: no answer for %lld s at: %s (%s, limit %d s); the main thread waits there, most likely "
                             "on the video card's driver",
                             waited, ui::tr(step), graphics_.c_str(), limit)
                         .c_str(),
                     10);
        std::fflush(stdout);
        if (!may_show_window_ || window_shown || frames_shown_.load() >= first_frames) continue;
        window_shown = true;
#ifdef _WIN32
        // On a thread of its own: the watch goes on, and says when the step ends.
        std::string title = ui::tr("openRTS does not answer");
        std::string text = ui::trf(
            "openRTS has waited %lld s at: %s.\n\nThe video card's driver (%s) has most likely stopped there. Try another "
            "graphics API: the launcher, Settings, Graphics, Graphics API. Updating the video card's driver may help too.\n\n"
            "The game keeps waiting; if nothing changes, close it in the Task Manager and send the game's log to the "
            "developers.",
            waited, ui::tr(step), graphics_.c_str());
        std::thread([title = std::move(title), text = std::move(text)] {
            MessageBoxW(nullptr, wide_of(text).c_str(), wide_of(title).c_str(),
                        MB_OK | MB_ICONWARNING | MB_TOPMOST | MB_SETFOREGROUND);
        }).detach();
#endif
    }
}

} // namespace openrts::viewer
