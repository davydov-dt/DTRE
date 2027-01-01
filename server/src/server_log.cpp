// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/server/server_log.hpp>

#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <iostream>
#include <mutex>
#include <system_error>

#include <openrts/core/crash_report.hpp>
#include <openrts/net/packages.hpp>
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
#include <psapi.h>
#include <tlhelp32.h>
#endif

namespace openrts::server {
namespace {

namespace fs = std::filesystem;

struct Journal {
    std::mutex mutex;
    fs::path path;
    bool open = false;
#ifdef _WIN32
    HANDLE file = INVALID_HANDLE_VALUE;
#else
    std::FILE* file = nullptr;
#endif
};

// Never destroyed: lines may still come while the process ends.
Journal& journal() {
    static auto* j = new Journal();
    return *j;
}

std::int64_t now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

// "2026-12-12 14:03:22.123"
void time_text(const std::int64_t ms, char* out, const std::size_t size) {
    const std::time_t seconds = static_cast<std::time_t>(ms / 1000);
    std::tm local{};
#ifdef _WIN32
    localtime_s(&local, &seconds);
#else
    localtime_r(&seconds, &local);
#endif
    const std::size_t length = std::strftime(out, size, "%Y-%m-%d %H:%M:%S", &local);
    std::snprintf(out + length, size - length, ".%03d", static_cast<int>(ms % 1000));
}

void write_raw(Journal& j, const std::string& text) {
#ifdef _WIN32
    DWORD written = 0;
    WriteFile(j.file, text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
#else
    std::fwrite(text.data(), 1, text.size(), j.file);
    std::fflush(j.file);
#endif
}

// The game thread's network events and what it does now, for a crash report.
struct Event {
    std::int64_t at = 0;
    std::uint32_t connection = 0;
    std::uint32_t size = 0;
    std::uint16_t package = 0;
    ServerActivity activity = ServerActivity::idle;
};
constexpr std::size_t ring_size = 256;
std::array<Event, ring_size> ring{};
std::atomic<std::uint64_t> ring_next{0};
Event current{};

void describe(const Event& e, char* out, const std::size_t size) {
    char when[40];
    time_text(e.at, when, sizeof when);
    switch (e.activity) {
    case ServerActivity::idle: std::snprintf(out, size, "%s between steps", when); break;
    case ServerActivity::connected: std::snprintf(out, size, "%s connection %u opened", when, e.connection); break;
    case ServerActivity::package: {
        const auto name = net::package_name(e.package);
        std::snprintf(out, size, "%s package 0x%04X %.*s (%u bytes) from connection %u", when, static_cast<unsigned>(e.package),
                      static_cast<int>(name.size()), name.data(), e.size, e.connection);
        break;
    }
    case ServerActivity::closed: std::snprintf(out, size, "%s connection %u closed", when, e.connection); break;
    case ServerActivity::step: std::snprintf(out, size, "%s the game's step", when); break;
    case ServerActivity::command: std::snprintf(out, size, "%s a console command", when); break;
    case ServerActivity::saving: std::snprintf(out, size, "%s saving (the placement's autosave, the industry)", when); break;
    }
}

void crash_notes(void (*line)(const char*)) {
    char text[512];
    char described[400];
    if (current.at == 0) {
        line("the game's thread had not begun yet");
    } else {
        describe(current, described, sizeof described);
        std::snprintf(text, sizeof text, "the game's thread last began: %s", described);
        line(text);
    }
    const auto count = ring_next.load();
    const auto first = count > ring_size ? count - ring_size : 0;
    std::snprintf(text, sizeof text, "the last %llu network events, the oldest first:", static_cast<unsigned long long>(count - first));
    line(text);
    for (auto i = first; i < count; ++i) {
        describe(ring[i % ring_size], described, sizeof described);
        line(described);
    }
}

} // namespace

bool open_server_log(const fs::path& data) {
    auto& j = journal();
    {
        std::lock_guard lock(j.mutex);
        if (j.open) return true;
        std::error_code error;
        const auto folder = data / "server_logs";
        fs::create_directories(folder, error);
        const auto now = now_ms();
        const std::time_t seconds = static_cast<std::time_t>(now / 1000);
        std::tm local{};
#ifdef _WIN32
        localtime_s(&local, &seconds);
#else
        localtime_r(&seconds, &local);
#endif
        char name[64];
        std::strftime(name, sizeof name, "server_%Y-%m-%d_%H-%M-%S.log", &local);
        const auto path = folder / name;
#ifdef _WIN32
        j.file = CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_ALWAYS,
                             FILE_ATTRIBUTE_NORMAL, nullptr);
        j.open = j.file != INVALID_HANDLE_VALUE;
#else
        j.file = std::fopen(path.c_str(), "ab");
        j.open = j.file != nullptr;
#endif
        if (j.open) j.path = path;
    }
    // The crash report goes into the journal, its minidump beside it; the
    // server ends at once after it (no error dialog holding its port).
    core::install_crash_report({.program = "openRTS server",
                                .log_file = j.open ? j.path : fs::path(),
                                .dump_folder = j.open ? j.path.parent_path() : fs::path(),
                                .end_process = true});
    core::set_crash_notes(crash_notes);
    return j.open;
}

fs::path server_log_path() {
    auto& j = journal();
    std::lock_guard lock(j.mutex);
    return j.path;
}

void server_log(const std::string_view line) {
    auto& j = journal();
    char stamp[40];
    time_text(now_ms(), stamp, sizeof stamp);
    std::string text;
    text.reserve(line.size() + 32);
    std::size_t start = 0;
    while (start < line.size()) {
        auto end = line.find('\n', start);
        if (end == std::string_view::npos) end = line.size();
        auto piece = line.substr(start, end - start);
        if (!piece.empty() && piece.back() == '\r') piece.remove_suffix(1);
        text += stamp;
        text += ' ';
        text += piece;
        text += '\n';
        start = end + 1;
    }
    if (line.empty()) (text += stamp) += '\n';
    std::lock_guard lock(j.mutex);
    if (!j.open) return;
    write_raw(j, text);
}

void log_power_throttling() {
    const auto line = platform::never_throttle_line();
    if (line.empty()) return;
    std::cout << line << std::endl;
    server_log(line);
}

void server_activity(const ServerActivity activity, const std::uint32_t connection, const std::uint16_t package, const std::uint32_t size) {
    const Event e{.at = now_ms(), .connection = connection, .size = size, .package = package, .activity = activity};
    current = e;
    if (activity == ServerActivity::connected || activity == ServerActivity::package || activity == ServerActivity::closed) {
        const auto at = ring_next.load(std::memory_order_relaxed);
        ring[at % ring_size] = e;
        ring_next.store(at + 1, std::memory_order_release);
    }
}

std::string process_status() {
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS_EX counters{};
    counters.cb = sizeof counters;
    double own = 0.0, working = 0.0;
    if (GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters), sizeof counters)) {
        own = counters.PrivateUsage / 1048576.0;
        working = counters.WorkingSetSize / 1048576.0;
    }
    DWORD handles = 0;
    GetProcessHandleCount(GetCurrentProcess(), &handles);
    int threads = 0;
    if (const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0); snapshot != INVALID_HANDLE_VALUE) {
        THREADENTRY32 entry{};
        entry.dwSize = sizeof entry;
        const DWORD self = GetCurrentProcessId();
        for (BOOL more = Thread32First(snapshot, &entry); more; more = Thread32Next(snapshot, &entry))
            if (entry.th32OwnerProcessID == self) ++threads;
        CloseHandle(snapshot);
    }
    MEMORYSTATUSEX system{};
    system.dwLength = sizeof system;
    GlobalMemoryStatusEx(&system);
    return ui::trf("%.0f MB (working set %.0f MB), %lu handles, %d threads; the computer's memory %lu%% of %.0f MB in use", own, working,
                   static_cast<unsigned long>(handles), threads, static_cast<unsigned long>(system.dwMemoryLoad), system.ullTotalPhys / 1048576.0);
#else
    return {};
#endif
}

std::string shown_command_line(const std::vector<std::string>& arguments) {
    std::string out = "openrts-server";
    bool hide = false;
    for (const auto& a : arguments) {
        out += ' ';
        const std::string shown = hide ? std::string("***") : a;
        hide = a == "--dispatcher-password";
        if (shown.find(' ') != std::string::npos || shown.empty()) {
            out += '"' + shown + '"';
        } else {
            out += shown;
        }
    }
    return out;
}

} // namespace openrts::server
