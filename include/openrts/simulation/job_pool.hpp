// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The worker threads of the threaded tick (docs/net-protocol-v2.md, step 4):
// the trains' islands are jobs on a pool, never a thread a train. A batch of
// jobs that do not depend on each other is run by the pool's threads and the
// caller's together; which thread takes which job, and in what order they
// end, is not fixed, so nothing a batch leaves behind may depend on it: each
// job writes only its own slot, and the caller puts the slots together in an
// order of its own after the batch.

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>

namespace openrts::simulation {

class JobPool {
public:
    // `workers` threads work a batch, the caller's among them (workers - 1
    // are started). 0 or 1: none started, a batch runs on the caller's
    // thread, its jobs in the order given: as without a pool.
    explicit JobPool(unsigned workers);
    ~JobPool();
    JobPool(const JobPool&) = delete;
    JobPool& operator=(const JobPool&) = delete;

    [[nodiscard]] unsigned workers() const noexcept;
    // job(i) for every i below `count`, each once; back when every one has
    // returned. Handed out in `order` (each index once; empty or not so: as
    // counted). A job's exception: the one of the lowest index is thrown
    // here after all have ended.
    void run(std::size_t count, const std::function<void(std::size_t)>& job, std::span<const std::size_t> order = {});

    // The usual number: the computer's cores less one (the network and the
    // window keep one), at least 1.
    [[nodiscard]] static unsigned default_workers() noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// A random number of an island's own (docs/net-protocol-v2.md, step 4): from
// the world's seed, the tick and the car's lasting number (WagonId) alone,
// so a draw does not depend on which thread makes it or on what the other
// islands drew. `draw`: the car's draws within one tick, from 0.
[[nodiscard]] std::uint64_t island_random(std::uint64_t seed, std::uint64_t tick, std::uint64_t wagon, std::uint32_t draw = 0) noexcept;

} // namespace openrts::simulation
