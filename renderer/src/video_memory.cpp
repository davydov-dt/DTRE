// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/renderer/video_memory.hpp>

#include <openrts/ui/text.hpp>

#include <array>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <iostream>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <dxgi1_4.h>
#include <windows.h>
#endif

namespace openrts::renderer {

struct VideoMemoryProbe::Impl {
#ifdef _WIN32
    IDXGIAdapter3* adapter = nullptr;
    std::uint64_t total = 0;
    std::uint64_t shared_total = 0;
    std::string driver; // the user-mode driver's version, "31.0.101.5186"
    ~Impl() {
        if (adapter) adapter->Release();
    }
#endif
};

VideoMemoryProbe::VideoMemoryProbe(const std::uint32_t vendor_id, const std::uint32_t device_id) : impl_(std::make_unique<Impl>()) {
#ifdef _WIN32
    IDXGIFactory1* factory = nullptr;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&factory))) || !factory) return;
    // The adapter with these ids; failing that the first hardware one.
    IDXGIAdapter1* chosen = nullptr;
    IDXGIAdapter1* first = nullptr;
    for (UINT i = 0;; ++i) {
        IDXGIAdapter1* adapter = nullptr;
        if (factory->EnumAdapters1(i, &adapter) == DXGI_ERROR_NOT_FOUND || !adapter) break;
        DXGI_ADAPTER_DESC1 desc{};
        adapter->GetDesc1(&desc);
        const bool software = (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0;
        if (!software && !chosen && desc.VendorId == vendor_id && desc.DeviceId == device_id) {
            chosen = adapter;
            impl_->total = desc.DedicatedVideoMemory;
            impl_->shared_total = desc.SharedSystemMemory;
            continue;
        }
        if (!software && !first) {
            first = adapter;
            continue;
        }
        adapter->Release();
    }
    if (!chosen && first) {
        DXGI_ADAPTER_DESC1 desc{};
        first->GetDesc1(&desc);
        impl_->total = desc.DedicatedVideoMemory;
        impl_->shared_total = desc.SharedSystemMemory;
        chosen = first;
        first = nullptr;
    }
    if (first) first->Release();
    if (chosen) {
        // The driver's version: DXGI gives it for the IDXGIDevice interface
        // (its four parts in the 64 bits), whichever API draws.
        LARGE_INTEGER version{};
        if (SUCCEEDED(chosen->CheckInterfaceSupport(__uuidof(IDXGIDevice), &version))) {
            char text[48];
            std::snprintf(text, sizeof text, "%u.%u.%u.%u", static_cast<unsigned>(HIWORD(version.HighPart)),
                          static_cast<unsigned>(LOWORD(version.HighPart)), static_cast<unsigned>(HIWORD(version.LowPart)),
                          static_cast<unsigned>(LOWORD(version.LowPart)));
            impl_->driver = text;
        }
        chosen->QueryInterface(__uuidof(IDXGIAdapter3), reinterpret_cast<void**>(&impl_->adapter));
        chosen->Release();
    }
    factory->Release();
#else
    (void)vendor_id;
    (void)device_id;
#endif
}

VideoMemoryProbe::~VideoMemoryProbe() = default;

VideoMemory VideoMemoryProbe::query() const {
    VideoMemory out;
#ifdef _WIN32
    if (!impl_->adapter) return out;
    DXGI_QUERY_VIDEO_MEMORY_INFO local{};
    DXGI_QUERY_VIDEO_MEMORY_INFO shared{};
    if (FAILED(impl_->adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &local))) return out;
    impl_->adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL, &shared);
    out = {.known = true,
           .usage = local.CurrentUsage,
           .budget = local.Budget,
           .shared_usage = shared.CurrentUsage,
           .total = impl_->total,
           .shared_total = impl_->shared_total};
#endif
    return out;
}

std::string VideoMemoryProbe::driver_version() const {
#ifdef _WIN32
    return impl_->driver;
#else
    return {};
#endif
}

std::string shown_driver_version(const std::string& api_text, const std::string& windows_version) {
    for (const char c : api_text)
        if (std::isdigit(static_cast<unsigned char>(c))) return api_text;
    return windows_version.empty() ? api_text : windows_version;
}

bool automatic_prefers_d3d12(const std::uint32_t vendor_id, const bool integrated) noexcept {
    return vendor_id == 0x8086 && integrated;
}

double texture_step_fill(const std::uint64_t budget) noexcept {
    return budget > 0 && budget <= 4608ull * 1048576ull ? 0.88 : 0.95;
}

TextureStepDecision texture_step(const TextureStepInput& in) noexcept {
    if (in.level >= 3 || in.reloading || in.since_step < 10.0) return {};
    const auto& memory = in.memory;
    TextureStepReason reason = TextureStepReason::none;
    if (in.ran_out) {
        reason = TextureStepReason::ran_out;
    } else if (memory.known && memory.budget > 0) {
        const double budget = static_cast<double>(memory.budget);
        const double usage = static_cast<double>(memory.usage);
        const double fill = texture_step_fill(memory.budget);
        if (usage > budget) {
            reason = TextureStepReason::over_budget;
        } else if (usage > budget * fill) {
            reason = TextureStepReason::nearly_full;
        } else if (fill < 0.95 && usage > budget * texture_step_rising_from && in.usage_second_ago > 0 && memory.usage > in.usage_second_ago
                   && usage + 3.0 * (usage - static_cast<double>(in.usage_second_ago)) > budget * fill) {
            // A small card's budget filled by a loading's burst: stepped
            // before it is full, not after the errors; not while most of it
            // is free (a burst at the start may settle well under it).
            reason = TextureStepReason::filling_fast;
        }
    }
    if (reason == TextureStepReason::none) return {};
    // Short, but the models' textures a small part of it: a step would blur
    // them for little (testers 2026-12-10). A texture not made steps anyway.
    if (reason != TextureStepReason::ran_out && in.model_textures < memory.usage / 4) return {.step = false, .reason = TextureStepReason::textures_small};
    return {.step = true, .reason = reason};
}

namespace {

std::atomic<bool> memory_short_seen{false};
std::array<std::atomic<std::uint64_t>, 4> memory_lines{};

} // namespace

MemoryLineVerdict memory_line_verdict(const std::uint64_t nth) noexcept {
    if (nth <= memory_line_first) return MemoryLineVerdict::print;
    return nth % memory_line_count_every == 0 ? MemoryLineVerdict::count : MemoryLineVerdict::quiet;
}

void mark_video_memory_short() noexcept {
    memory_short_seen = true;
}

bool video_memory_short_seen() noexcept {
    return memory_short_seen.load();
}

bool memory_line_wanted(const MemoryLine kind) {
    if (!video_memory_short_seen()) return true;
    const auto nth = ++memory_lines[static_cast<std::size_t>(kind)];
    const auto verdict = memory_line_verdict(nth);
    if (verdict == MemoryLineVerdict::count) {
        const auto n = static_cast<unsigned long long>(nth);
        const auto line = kind == MemoryLine::gpu_error         ? ui::trf("video memory short: %llu out-of-memory errors so far", n)
                          : kind == MemoryLine::model_not_made   ? ui::trf("video memory short: %llu models not made so far", n)
                          : kind == MemoryLine::texture_not_loaded ? ui::trf("video memory short: %llu textures not loaded so far", n)
                                                                   : ui::trf("video memory short: %llu models kept at their old version so far", n);
        std::cout << line << std::endl;
    }
    return verdict == MemoryLineVerdict::print;
}

} // namespace openrts::renderer
