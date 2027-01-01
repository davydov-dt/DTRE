// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The files the interlocking's watchers on the server write: beside its
// step, named by the moment.

#include <atomic>
#include <condition_variable>
#include <ctime>
#include <deque>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include <utility>

namespace openrts::server {

// The files are written beside the server's step: a disk that thinks (a virus scanner at a new file)
// holds up nobody's train.
class FileWriter {
public:
    FileWriter() : thread_([this] { run(); }) {}
    ~FileWriter() { close(); }
    FileWriter(const FileWriter&) = delete;
    FileWriter& operator=(const FileWriter&) = delete;
    void write(std::filesystem::path file, std::string text, const bool on) {
        {
            const std::scoped_lock lock(mutex_);
            jobs_.push_back({std::move(file), std::move(text), on});
        }
        wake_.notify_one();
    }
    // Everything given is on the disk after it.
    void close() {
        if (!thread_.joinable()) return;
        {
            const std::scoped_lock lock(mutex_);
            stop_ = true;
        }
        wake_.notify_one();
        thread_.join();
    }
    [[nodiscard]] bool failed() const { return failed_; }

private:
    struct Job {
        std::filesystem::path file;
        std::string text;
        bool on = false; // at the file's end
    };
    void run() {
        std::unique_lock lock(mutex_);
        for (;;) {
            wake_.wait(lock, [this] { return stop_ || !jobs_.empty(); });
            if (jobs_.empty()) return;
            auto jobs = std::exchange(jobs_, {});
            lock.unlock();
            for (std::size_t i = 0; i < jobs.size() && !failed_; ++i) {
                std::error_code ec;
                std::filesystem::create_directories(jobs[i].file.parent_path(), ec);
                std::ofstream out(jobs[i].file, jobs[i].on ? std::ios::binary | std::ios::app : std::ios::binary);
                out << jobs[i].text;
                while (jobs[i].on && i + 1 < jobs.size() && jobs[i + 1].on && jobs[i + 1].file == jobs[i].file) out << jobs[++i].text;
                out.flush();
                if (!out) failed_ = true;
            }
            lock.lock();
        }
    }
    std::mutex mutex_;
    std::condition_variable wake_;
    std::deque<Job> jobs_;
    bool stop_ = false;
    std::atomic<bool> failed_{false};
    std::thread thread_; // the last: it uses the others
};

[[nodiscard]] inline std::string file_time() {
    const std::time_t at = std::time(nullptr);
    std::tm local{};
#ifdef _WIN32
    localtime_s(&local, &at);
#else
    localtime_r(&at, &local);
#endif
    char name[32];
    std::strftime(name, sizeof name, "%Y%m%d-%H%M%S", &local);
    return name;
}

} // namespace openrts::server
