// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <filesystem>
#include <string>

// A report when the program crashes (Windows; nothing elsewhere): the
// exception and the module it was in, a C++ exception's type and what(), the
// crashed thread's stack (function names where the .pdb is beside the
// program, else module+offset to look up in the release's .pdb), the
// process's memory, then lines the program adds (set_crash_notes). It goes
// to stderr and, when given, is appended to a log file; a minidump of the
// process can go beside it.
//
// It is written on a thread of its own, started at install, so a stack
// overflow is reported too. std::terminate (an exception nobody caught,
// also a thread's), abort(), a pure virtual call, an invalid CRT parameter
// and a corrupted heap are reported as crashes.
namespace openrts::core {

struct CrashReportOptions {
    std::string program = "openRTS";    // the first line: "<program> crashed: ..."
    std::filesystem::path log_file;     // the report appended to it as well (empty: stderr alone)
    std::filesystem::path dump_folder;  // crash_<date>_<time>.dmp there (empty: none); the newest 10 are kept
    // End the process at once after the report: no Windows error dialog
    // holds a server (its port) until someone clicks it.
    bool end_process = false;
};

void install_crash_report(CrashReportOptions options);

// More lines for the report, called on the report's thread after the stack.
// They must not wait for locks the crashed thread may hold. `line` takes one
// line (without its end).
using CrashNotes = void (*)(void (*line)(const char* text));
void set_crash_notes(CrashNotes notes);

// The calling thread's name in the report (and in a debugger), e.g.
// "network reader 12".
void name_this_thread(const char* name);

} // namespace openrts::core
