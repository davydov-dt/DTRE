// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/simulation/job_pool.hpp>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <exception>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

namespace openrts::simulation {

struct JobPool::Impl {
    unsigned workers = 1;
    std::vector<std::thread> threads;
    std::mutex mutex;
    std::condition_variable wake, idle;
    // The batch, set under the lock while nobody works one.
    const std::function<void(std::size_t)>* job = nullptr;
    std::span<const std::size_t> order;
    std::size_t count = 0;
    std::atomic<std::size_t> next{0};
    std::uint64_t batch = 0; // its number: a worker takes each once
    std::size_t busy = 0;    // the pool's threads inside a batch
    bool stop = false;
    // The failed job of the lowest index.
    std::size_t failed = SIZE_MAX;
    std::exception_ptr error;

    // Takes jobs until none is left. The batch as it was read under the
    // lock: a thread waking after its batch ended finds no index left and
    // never touches the job.
    void work(const std::function<void(std::size_t)>* const run, const std::span<const std::size_t> in_order, const std::size_t jobs) {
        for (;;) {
            const std::size_t k = next.fetch_add(1, std::memory_order_relaxed);
            if (k >= jobs) return;
            const std::size_t index = in_order.empty() ? k : in_order[k];
            try {
                (*run)(index);
            } catch (...) {
                const std::lock_guard lock(mutex);
                if (index < failed) {
                    failed = index;
                    error = std::current_exception();
                }
            }
        }
    }

    void loop() {
        std::unique_lock lock(mutex);
        std::uint64_t seen = 0;
        for (;;) {
            wake.wait(lock, [&] { return stop || batch != seen; });
            if (stop) return;
            seen = batch;
            const auto* const run = job;
            const auto in_order = order;
            const auto jobs = count;
            ++busy;
            lock.unlock();
            work(run, in_order, jobs);
            lock.lock();
            if (--busy == 0) idle.notify_all();
        }
    }
};

JobPool::JobPool(const unsigned workers) : impl_(std::make_unique<Impl>()) {
    impl_->workers = (std::max)(workers, 1u);
    for (unsigned i = 1; i < impl_->workers; ++i) impl_->threads.emplace_back([impl = impl_.get()] { impl->loop(); });
}

JobPool::~JobPool() {
    {
        const std::lock_guard lock(impl_->mutex);
        impl_->stop = true;
    }
    impl_->wake.notify_all();
    for (auto& thread : impl_->threads) thread.join();
}

unsigned JobPool::workers() const noexcept { return impl_->workers; }

void JobPool::run(const std::size_t count, const std::function<void(std::size_t)>& job, std::span<const std::size_t> order) {
    if (count == 0) return;
    // An order that does not name each job once: as counted.
    if (!order.empty()) {
        bool valid = order.size() == count;
        std::vector<std::uint8_t> seen(valid ? count : 0, 0);
        for (std::size_t k = 0; valid && k < count; ++k) {
            if (order[k] >= count || seen[order[k]]) valid = false;
            else seen[order[k]] = 1;
        }
        if (!valid) order = {};
    }
    auto& impl = *impl_;
    if (impl.threads.empty() || count == 1) {
        for (std::size_t k = 0; k < count; ++k) job(order.empty() ? k : order[k]);
        return;
    }
    {
        std::unique_lock lock(impl.mutex);
        // A thread that woke late for the last batch is let out first.
        impl.idle.wait(lock, [&] { return impl.busy == 0; });
        impl.job = &job;
        impl.order = order;
        impl.count = count;
        impl.next.store(0, std::memory_order_relaxed);
        impl.failed = SIZE_MAX;
        impl.error = nullptr;
        ++impl.batch;
    }
    impl.wake.notify_all();
    impl.work(&job, order, count);
    std::exception_ptr error;
    {
        std::unique_lock lock(impl.mutex);
        impl.idle.wait(lock, [&] { return impl.busy == 0; });
        error = std::exchange(impl.error, nullptr);
        impl.job = nullptr;
        impl.order = {};
        impl.count = 0;
    }
    if (error) std::rethrow_exception(error);
}

unsigned JobPool::default_workers() noexcept {
    const unsigned cores = std::thread::hardware_concurrency();
    return cores > 1 ? cores - 1 : 1;
}

std::uint64_t island_random(const std::uint64_t seed, const std::uint64_t tick, const std::uint64_t wagon, const std::uint32_t draw) noexcept {
    // splitmix64's finisher over the four, each folded in by its own odd
    // constant: every bit of each changes about half the result's.
    const auto mix = [](std::uint64_t z) {
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        return z ^ (z >> 31);
    };
    std::uint64_t z = mix(seed + 0x9E3779B97F4A7C15ull);
    z = mix(z ^ (tick * 0xD6E8FEB86659FD93ull + 0x2545F4914F6CDD1Dull));
    z = mix(z ^ (wagon * 0xA24BAED4963EE407ull + 0x9FB21C651E98DF25ull));
    return mix(z ^ (static_cast<std::uint64_t>(draw) + 1) * 0xC2B2AE3D27D4EB4Full);
}

} // namespace openrts::simulation
