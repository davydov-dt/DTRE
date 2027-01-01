// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// Opening what a locomotive DLL asked for (its ShellExecute, which the DLL
// host never runs; TrainView::draw_shell_asks decides).
#include <string>

#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#include <shellapi.h>
#endif

namespace openrts::viewer {

void shell_open(const std::string& what) {
#ifdef _WIN32
    const int n = MultiByteToWideChar(CP_UTF8, 0, what.c_str(), -1, nullptr, 0);
    if (n <= 0) return;
    std::wstring wide(static_cast<std::size_t>(n), L' ');
    MultiByteToWideChar(CP_UTF8, 0, what.c_str(), -1, wide.data(), n);
    ShellExecuteW(nullptr, L"open", wide.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
#else
    (void)what;
#endif
}

} // namespace openrts::viewer
