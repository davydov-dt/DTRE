// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/renderer/gpu_work.hpp>

// gpu_work_hooks.hpp, included before this file too, turned the functions
// below into its wrappers: here they are the real ones again (and stay so
// where it was not included before: OPENRTS_GPU_WORK_SELF).
#define OPENRTS_GPU_WORK_SELF
#undef wgpuDeviceCreateRenderPipeline
#undef wgpuDeviceCreateComputePipeline
#undef wgpuDeviceCreateShaderModule

#include <openrts/renderer/gpu_work_hooks.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <deque>
#include <mutex>
#include <vector>

namespace openrts::renderer {
namespace {

// A thread's own counters: written by that thread alone (a load and a store,
// no locked add), summed by take_gpu_work under the registry's lock. A
// thread's block goes back to the registry when the thread ends and is taken
// by the next one, its counts kept (the sums only grow).
struct ThreadCounts {
    std::atomic<std::uint64_t> draws{0};
    std::atomic<std::uint64_t> dispatches{0};
};

struct Registry {
    std::mutex mutex;
    std::deque<ThreadCounts> blocks; // stable addresses
    std::vector<ThreadCounts*> free;
    std::uint64_t draws_taken = 0, dispatches_taken = 0;
};

// Never destroyed: threads may end after the program's statics are gone.
Registry& registry() {
    static auto* made = new Registry;
    return *made;
}

struct ThreadBlock {
    ThreadCounts* counts = nullptr;
    ThreadBlock() {
        auto& r = registry();
        const std::lock_guard lock(r.mutex);
        if (!r.free.empty()) {
            counts = r.free.back();
            r.free.pop_back();
        } else {
            counts = &r.blocks.emplace_back();
        }
    }
    ~ThreadBlock() {
        auto& r = registry();
        const std::lock_guard lock(r.mutex);
        r.free.push_back(counts);
    }
    ThreadBlock(const ThreadBlock&) = delete;
    ThreadBlock& operator=(const ThreadBlock&) = delete;
};

ThreadCounts& thread_counts() {
    thread_local ThreadBlock block;
    return *block.counts;
}

void add(std::atomic<std::uint64_t>& counter, const std::uint64_t count) {
    counter.store(counter.load(std::memory_order_relaxed) + count, std::memory_order_relaxed);
}

// The rest are rare (loading): shared atomics.
std::atomic<std::uint64_t> textures{0}, texture_bytes{0}, models{0}, model_bytes{0}, pipelines{0}, shaders{0};
std::atomic<std::uint64_t> compile_ns{0}, longest_ns{0};

void compiled(const std::chrono::steady_clock::time_point since, std::atomic<std::uint64_t>& kind) {
    const auto ns = static_cast<std::uint64_t>(
        (std::max)(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - since).count(), std::int64_t{0}));
    kind.fetch_add(1, std::memory_order_relaxed);
    compile_ns.fetch_add(ns, std::memory_order_relaxed);
    auto longest = longest_ns.load(std::memory_order_relaxed);
    while (ns > longest && !longest_ns.compare_exchange_weak(longest, ns, std::memory_order_relaxed)) {
    }
}

} // namespace

GpuWork take_gpu_work() noexcept {
    GpuWork work;
    {
        auto& r = registry();
        const std::lock_guard lock(r.mutex);
        std::uint64_t draws = 0, dispatches = 0;
        for (const auto& block : r.blocks) {
            draws += block.draws.load(std::memory_order_relaxed);
            dispatches += block.dispatches.load(std::memory_order_relaxed);
        }
        work.draws = draws - r.draws_taken;
        work.dispatches = dispatches - r.dispatches_taken;
        r.draws_taken = draws;
        r.dispatches_taken = dispatches;
    }
    work.textures = textures.exchange(0, std::memory_order_relaxed);
    work.texture_bytes = texture_bytes.exchange(0, std::memory_order_relaxed);
    work.models = models.exchange(0, std::memory_order_relaxed);
    work.model_bytes = model_bytes.exchange(0, std::memory_order_relaxed);
    work.pipelines = pipelines.exchange(0, std::memory_order_relaxed);
    work.shaders = shaders.exchange(0, std::memory_order_relaxed);
    work.compile_ms = static_cast<double>(compile_ns.exchange(0, std::memory_order_relaxed)) / 1.0e6;
    work.compile_longest_ms = static_cast<double>(longest_ns.exchange(0, std::memory_order_relaxed)) / 1.0e6;
    return work;
}

void count_texture_upload(const std::uint64_t bytes) noexcept {
    textures.fetch_add(1, std::memory_order_relaxed);
    texture_bytes.fetch_add(bytes, std::memory_order_relaxed);
}

void count_model_upload(const std::uint64_t bytes) noexcept {
    models.fetch_add(1, std::memory_order_relaxed);
    model_bytes.fetch_add(bytes, std::memory_order_relaxed);
}

namespace work {

void add_draws(const std::uint32_t count) noexcept { add(thread_counts().draws, count); }

void add_dispatches(const std::uint32_t count) noexcept { add(thread_counts().dispatches, count); }

WGPURenderPipeline create_render_pipeline(const WGPUDevice device, const WGPURenderPipelineDescriptor* const descriptor) {
    const auto since = std::chrono::steady_clock::now();
    const auto made = wgpuDeviceCreateRenderPipeline(device, descriptor);
    compiled(since, pipelines);
    return made;
}

WGPUComputePipeline create_compute_pipeline(const WGPUDevice device, const WGPUComputePipelineDescriptor* const descriptor) {
    const auto since = std::chrono::steady_clock::now();
    const auto made = wgpuDeviceCreateComputePipeline(device, descriptor);
    compiled(since, pipelines);
    return made;
}

WGPUShaderModule create_shader_module(const WGPUDevice device, const WGPUShaderModuleDescriptor* const descriptor) {
    const auto since = std::chrono::steady_clock::now();
    const auto made = wgpuDeviceCreateShaderModule(device, descriptor);
    compiled(since, shaders);
    return made;
}

} // namespace work

} // namespace openrts::renderer
