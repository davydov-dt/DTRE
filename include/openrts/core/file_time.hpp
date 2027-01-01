// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <chrono>
#include <ctime>
#include <filesystem>

namespace openrts::core {

// A file's time on the system clock, without std::chrono::clock_cast: MSVC's
// goes through utc_clock and the time zone database, which loads Windows's
// icu.dll and throws std::system_error ("The specified module could not be
// found") where there is none (testers 2026-12-15: joining a network game
// ended so on such a Windows; a single player game did not list the kept
// states). Both clocks read the same system time, so the difference of
// their now() moves one to the other (microseconds off at most).
[[nodiscard]] inline std::chrono::system_clock::time_point file_time_to_system(const std::filesystem::file_time_type time) {
    using namespace std::chrono;
    return time_point_cast<system_clock::duration>(time - file_clock::now() + system_clock::now());
}

[[nodiscard]] inline std::time_t file_time_to_time_t(const std::filesystem::file_time_type time) {
    return std::chrono::system_clock::to_time_t(file_time_to_system(time));
}

} // namespace openrts::core
