// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/project/file_lock.hpp>

#include <chrono>
#include <system_error>
#include <thread>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

namespace openrts::project {

FileLock::FileLock(std::filesystem::path file) : file_(std::move(file)) {
    for (int attempt = 0; attempt < 10; ++attempt) {
        if (attempt > 0) std::this_thread::sleep_for(std::chrono::milliseconds(30));
        std::error_code ec;
        std::filesystem::create_directories(file_.parent_path(), ec);
#ifdef _WIN32
        const HANDLE handle = CreateFileW(file_.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
        if (handle != INVALID_HANDLE_VALUE) {
            handle_ = reinterpret_cast<std::intptr_t>(handle);
            return;
        }
        busy_ = GetLastError() == ERROR_SHARING_VIOLATION;
#else
        const int handle = open(file_.c_str(), O_CREAT | O_RDWR | O_CLOEXEC, 0644);
        if (handle < 0) continue;
        if (flock(handle, LOCK_EX | LOCK_NB) == 0) {
            handle_ = handle;
            return;
        }
        busy_ = true;
        close(handle);
#endif
    }
}

FileLock::~FileLock() {
    if (!held()) return;
#ifdef _WIN32
    CloseHandle(reinterpret_cast<HANDLE>(handle_));
#else
    close(static_cast<int>(handle_));
#endif
}

bool FileLock::held() const noexcept { return handle_ != -1; }

} // namespace openrts::project
