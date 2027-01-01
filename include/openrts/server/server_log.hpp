// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

// The server's journal file (docs/server.md, "The journal and crash
// reports"): <data>/server_logs/server_<date>_<time>.log. Each line goes
// straight to the file as it happens (no buffer of the program's own, so a
// crash loses nothing written before it), with the date and the time to the
// millisecond: what the game notes, the console's commands and answers, the
// connections and why they closed, a status line a minute (players, step
// times, traffic, what waits to be sent, memory). A crash appends its report
// (core/crash_report.hpp) with the server's last network events, and leaves
// a minidump beside the journal.
namespace openrts::server {

// Opens this run's journal in <data>/server_logs and puts the crash report
// there (once: later calls keep the first); false when it cannot be written.
bool open_server_log(const std::filesystem::path& data);
[[nodiscard]] std::filesystem::path server_log_path();
// A line (several when it has '\n') into the journal; nothing when it is not
// open (tests). Any thread.
void server_log(std::string_view line);
// Windows' power throttling off for the server (platform/power_throttling.hpp),
// its line in the console and the journal.
void log_power_throttling();

// What the game's thread does now, for a crash report: the network event it
// handles (its connection, package id and size) or the step. The events go
// into a ring of the last few hundred, the report lists them.
enum class ServerActivity : std::uint8_t { idle, connected, package, closed, step, command, saving };
void server_activity(ServerActivity activity, std::uint32_t connection = 0, std::uint16_t package = 0, std::uint32_t size = 0);

// "memory 512 MB (working set 480 MB), 1520 handles, 97 threads" (Windows;
// empty elsewhere).
[[nodiscard]] std::string process_status();

// The command line for the journal, the dispatcher password hidden.
[[nodiscard]] std::string shown_command_line(const std::vector<std::string>& arguments);

} // namespace openrts::server
