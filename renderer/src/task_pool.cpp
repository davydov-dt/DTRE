// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/renderer/task_pool.hpp>

#include <openrts/core/profile.hpp>

#include <algorithm>
#include <string>

namespace openrts::renderer {

TaskPool::TaskPool(const std::size_t threads) {
    const auto count = (std::max)(threads, std::size_t{1});
    workers_.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        workers_.emplace_back([this, i] {
            const auto name = "worker " + std::to_string(i + 1);
            OPENRTS_THREAD_NAME(name.c_str());
            work();
        });
    }
}

TaskPool::~TaskPool() {
    {
        std::lock_guard lock(mutex_);
        stopping_ = true;
    }
    wake_.notify_all();
    for (auto& worker : workers_) worker.join();
}

void TaskPool::start(std::vector<std::function<void()>> tasks) {
    {
        std::lock_guard lock(mutex_);
        tasks_ = std::move(tasks);
        next_ = 0;
        running_ = 0;
    }
    wake_.notify_all();
}

void TaskPool::wait() {
    std::unique_lock lock(mutex_);
    while (run_next(lock)) {}
    done_.wait(lock, [this] { return next_ >= tasks_.size() && running_ == 0; });
    tasks_.clear();
    next_ = 0;
}

bool TaskPool::run_next(std::unique_lock<std::mutex>& lock) {
    if (next_ >= tasks_.size()) return false;
    // In its place: the list stays till every task of it has run (wait()).
    const auto& task = tasks_[next_++];
    ++running_;
    lock.unlock();
    task();
    lock.lock();
    --running_;
    if (next_ >= tasks_.size() && running_ == 0) done_.notify_all();
    return true;
}

void TaskPool::work() {
    std::unique_lock lock(mutex_);
    for (;;) {
        wake_.wait(lock, [this] { return stopping_ || next_ < tasks_.size(); });
        if (stopping_) return;
        run_next(lock);
    }
}

} // namespace openrts::renderer
