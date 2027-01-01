// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#ifdef OPENRTS_HAS_WGPU
#include <openrts/renderer/gpu_pass_timer.hpp>
#include <openrts/renderer/benchmark_overrides.hpp>
#include <openrts/renderer/webgpu_context.hpp>
#include <openrts/renderer/renderer_capabilities.hpp>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <string_view>
#include <limits>
#include <vector>

#include <webgpu/wgpu.h>

namespace openrts::renderer {

const char* gpu_pass_name(const GpuPass pass) noexcept {
    switch (pass) {
    case GpuPass::sun_shadows: return "sun shadows";
    case GpuPass::cab_shadow: return "cab shadow map";
    case GpuPass::lamp_shadows: return "lamp shadows";
    case GpuPass::depth_prepass: return "depth pre-pass";
    case GpuPass::occlusion: return "GTAO";
    case GpuPass::occlusion_blur: return "GTAO blur";
    case GpuPass::light_clusters: return "light clusters";
    case GpuPass::clouds: return "clouds";
    case GpuPass::cloud_shadows: return "cloud shadows";
    case GpuPass::sky_table: return "sky table";
    case GpuPass::main: return "main pass";
    case GpuPass::depth_copy: return "depth copy";
    case GpuPass::bloom_sources: return "bloom lights";
    case GpuPass::bloom: return "bloom";
    case GpuPass::light_shafts: return "light shafts";
    case GpuPass::tone: return "tone curve";
    case GpuPass::overlay: return "interface";
    case GpuPass::reflection_probe: return "sky probe";
    case GpuPass::sky_light: return "sky light";
    case GpuPass::exposure: return "auto exposure";
    case GpuPass::sun_shadow_cache: return "sun shadows' cache";
    case GpuPass::ray_shadows: return "ray shadows";
    case GpuPass::ray_sky: return "sky by rays";
    case GpuPass::ray_sky_denoise: return "rays' denoiser";
    case GpuPass::light_kept: return "light kept for rays";
    case GpuPass::light_cache: return "light kept in the world";
    case GpuPass::snow_eddies: return "snow in the wind's eddies";
    case GpuPass::snow_cover: return "the snow's shelters";
    case GpuPass::wind_volume: return "the air round the eye";
    case GpuPass::ray_reflect: return "reflections by rays";
    case GpuPass::snow_light: return "rain and snow lit";
    case GpuPass::lamp_air: return "lamps' light in the air";
    case GpuPass::ground_mist: return "mist on the ground";
    case GpuPass::ground_mist_over: return "mist over the frame";
    case GpuPass::mist_bare: return "exposure without the mist";
    case GpuPass::wet_cover: return "the rain's shelters";
    case GpuPass::wet_places: return "wet surfaces";
    case GpuPass::side_mirrors: return "side mirrors";
    case GpuPass::count: break;
    }
    return "";
}

const char* gpu_group_name(const GpuGroup group) noexcept {
    switch (group) {
    case GpuGroup::sky: return "main pass - sky";
    case GpuGroup::terrain: return "main pass - terrain";
    case GpuGroup::grass: return "main pass - grass";
    case GpuGroup::models: return "main pass - opaque models";
    case GpuGroup::cutouts: return "main pass - cut-out models (trees, fences)";
    case GpuGroup::forests: return "main pass - forests";
    case GpuGroup::trains: return "main pass - trains";
    case GpuGroup::water: return "main pass - water";
    case GpuGroup::lines: return "main pass - signals' lamps, track lines";
    case GpuGroup::transparent: return "main pass - transparent (glass, smoke, rain)";
    case GpuGroup::cab: return "main pass - the cab and its screens";
    case GpuGroup::cutout_depth: return "main pass - the cut-outs' depth first";
    case GpuGroup::rest: return "main pass - start and end (clear, MSAA resolve)";
    case GpuGroup::count: break;
    }
    return "";
}

GpuPassTimer::GpuPassTimer(const WGPUDevice device, const WGPUQueue queue) : device_(device) {
    if (!wgpuDeviceHasFeature(device, WGPUFeatureName_TimestampQuery)) return;
    inside_passes_ = wgpuDeviceHasFeature(device, static_cast<WGPUFeatureName>(WGPUNativeFeature_TimestampQueryInsidePasses));
    const WGPUQuerySetDescriptor query{.type = WGPUQueryType_Timestamp, .count = max_pairs * 2 + max_marks};
    query_set_ = wgpuDeviceCreateQuerySet(device, &query);
    if (!query_set_) return;
    // The fragments' counts (the benchmark's study of the cut-outs).
    if (benchmark_count_fragments() && wgpuDeviceHasFeature(device, static_cast<WGPUFeatureName>(WGPUNativeFeature_PipelineStatisticsQuery))) {
        const WGPUPipelineStatisticName names[] = {WGPUPipelineStatisticName_FragmentShaderInvocations};
        WGPUQuerySetDescriptorExtras extras{};
        extras.chain.sType = static_cast<WGPUSType>(WGPUSType_QuerySetDescriptorExtras);
        extras.pipelineStatistics = names;
        extras.pipelineStatisticCount = 1;
        WGPUQuerySetDescriptor stats{};
        stats.nextInChain = &extras.chain;
        stats.type = static_cast<WGPUQueryType>(WGPUNativeQueryType_PipelineStatistics);
        stats.count = max_stats;
        stats_set_ = wgpuDeviceCreateQuerySet(device, &stats);
    }
    // The pairs' queries, then the marks', then the fragments' (resolved to
    // 256-byte offsets).
    static_assert(max_pairs * 2 * sizeof(std::uint64_t) % 256 == 0);
    static_assert((max_pairs * 2 + max_marks) * sizeof(std::uint64_t) % 256 == 0);
    constexpr std::uint64_t bytes = (max_pairs * 2 + max_marks + max_stats) * sizeof(std::uint64_t);
    const WGPUBufferDescriptor resolve{.usage = WGPUBufferUsage_QueryResolve | WGPUBufferUsage_CopySrc, .size = bytes};
    resolve_ = wgpuDeviceCreateBuffer(device, &resolve);
    for (auto& slot : slots_) {
        const WGPUBufferDescriptor readback{.usage = WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst, .size = bytes};
        slot.owner = this;
        slot.buffer = wgpuDeviceCreateBuffer(device, &readback);
    }
    // Timestamps are in ticks of this many nanoseconds.
    period_ns_ = wgpuQueueGetTimestampPeriod(queue);
    if (resolve_ && period_ns_ > 0.0f) mark_capability_verified(Capability::timestamp_query, "the passes' timer made");
}

GpuPassTimer::~GpuPassTimer() {
    if (gpu_pass_timer() == this) gpu_pass_timer() = nullptr;
    // Pending map callbacks point at the slots: let them finish first.
    bool pending = false;
    for (const auto& slot : slots_) pending = pending || slot.busy;
    if (pending) finish_reads(device_);
    for (auto& slot : slots_)
        if (slot.buffer) wgpuBufferRelease(slot.buffer);
    if (resolve_) wgpuBufferRelease(resolve_);
    if (query_set_) wgpuQuerySetRelease(query_set_);
    if (stats_set_) wgpuQuerySetRelease(stats_set_);
}

void GpuPassTimer::begin_frame() {
    current_ = nullptr;
    used_ = 0;
    resolved_ = false;
    marks_ = 0;
    stats_ = 0;
    stats_open_ = false;
    group_pass_ = nullptr;
    group_now_.reset();
    last_main_pair_ = max_pairs;
    if (!available()) return;
    for (auto& slot : slots_) {
        if (!slot.busy) {
            current_ = &slot;
            return;
        }
    }
}

std::optional<std::uint32_t> GpuPassTimer::next_pair(const GpuPass pass) {
    if (!current_ || resolved_) return std::nullopt;
    const auto pair = used_.fetch_add(1);
    if (pair >= max_pairs) return std::nullopt;
    // Each pair its own element: the workers write different ones.
    passes_[pair] = pass;
    if (pass == GpuPass::main) last_main_pair_ = pair; // the main pass is recorded on the window's thread
    return pair;
}

void GpuPassTimer::set_split(const bool on) noexcept {
    static const bool kept_off = [] {
        const char* value = std::getenv("OPENRTS_GPU_SPLIT");
        return value && (std::string_view(value) == "off" || std::string_view(value) == "0");
    }();
    groups_on_ = on && !kept_off;
}

void GpuPassTimer::begin_groups(const WGPURenderPassEncoder pass) {
    group_pass_ = nullptr;
    group_now_.reset();
    if (!current_ || resolved_ || !splits_passes() || last_main_pair_ >= max_pairs || !pass) return;
    group_pass_ = pass;
    group_pair_ = last_main_pair_;
    if (stats_set_) {
        stats_ = 1;
        stats_list_[0] = GpuGroup::rest;
        wgpuRenderPassEncoderBeginPipelineStatisticsQuery(pass, stats_set_, 0);
        stats_open_ = true;
    }
}

void GpuPassTimer::mark(const WGPURenderPassEncoder pass, const GpuGroup group) {
    if (!group_pass_ || pass != group_pass_ || group_now_ == group || marks_ >= max_marks) return;
    const auto index = marks_++;
    wgpuRenderPassEncoderWriteTimestamp(pass, query_set_, max_pairs * 2 + index);
    mark_list_[index] = {group_pair_, group};
    group_now_ = group;
    if (stats_open_) {
        wgpuRenderPassEncoderEndPipelineStatisticsQuery(pass);
        stats_open_ = stats_ < max_stats;
        if (stats_open_) {
            stats_list_[stats_] = group;
            wgpuRenderPassEncoderBeginPipelineStatisticsQuery(pass, stats_set_, stats_++);
        }
    }
}

void GpuPassTimer::end_groups(const WGPURenderPassEncoder pass) {
    if (!group_pass_ || pass != group_pass_) return;
    mark(pass, GpuGroup::rest);
    if (stats_open_) wgpuRenderPassEncoderEndPipelineStatisticsQuery(pass);
    stats_open_ = false;
    group_pass_ = nullptr;
    group_now_.reset();
}

std::optional<WGPURenderPassTimestampWrites> GpuPassTimer::render_pass(const GpuPass pass) {
    const auto pair = next_pair(pass);
    if (!pair) return std::nullopt;
    return WGPURenderPassTimestampWrites{.querySet = query_set_, .beginningOfPassWriteIndex = *pair * 2, .endOfPassWriteIndex = *pair * 2 + 1};
}

std::optional<WGPUComputePassTimestampWrites> GpuPassTimer::compute_pass(const GpuPass pass) {
    const auto pair = next_pair(pass);
    if (!pair) return std::nullopt;
    return WGPUComputePassTimestampWrites{.querySet = query_set_, .beginningOfPassWriteIndex = *pair * 2, .endOfPassWriteIndex = *pair * 2 + 1};
}

WGPUCommandBuffer GpuPassTimer::finish() {
    resolved_ = true;
    if (!current_) return nullptr;
    const auto pairs = (std::min)(used_.load(), max_pairs);
    if (pairs == 0) {
        current_ = nullptr;
        return nullptr;
    }
    current_->pairs = pairs;
    std::copy_n(passes_.begin(), pairs, current_->passes.begin());
    current_->marks = marks_;
    std::copy_n(mark_list_.begin(), marks_, current_->mark_list.begin());
    current_->stats = stats_;
    std::copy_n(stats_list_.begin(), stats_, current_->stats_groups.begin());
    group_pass_ = nullptr;
    const auto encoder = wgpuDeviceCreateCommandEncoder(device_, nullptr);
    wgpuCommandEncoderResolveQuerySet(encoder, query_set_, 0, pairs * 2, resolve_, 0);
    wgpuCommandEncoderCopyBufferToBuffer(encoder, resolve_, 0, current_->buffer, 0, pairs * 2 * sizeof(std::uint64_t));
    if (marks_ > 0) {
        constexpr std::uint64_t at = max_pairs * 2 * sizeof(std::uint64_t);
        wgpuCommandEncoderResolveQuerySet(encoder, query_set_, max_pairs * 2, marks_, resolve_, at);
        wgpuCommandEncoderCopyBufferToBuffer(encoder, resolve_, at, current_->buffer, at, marks_ * sizeof(std::uint64_t));
    }
    if (stats_ > 0) {
        constexpr std::uint64_t at = (max_pairs * 2 + max_marks) * sizeof(std::uint64_t);
        wgpuCommandEncoderResolveQuerySet(encoder, stats_set_, 0, stats_, resolve_, at);
        wgpuCommandEncoderCopyBufferToBuffer(encoder, resolve_, at, current_->buffer, at, stats_ * sizeof(std::uint64_t));
    }
    const auto commands = finish_commands(encoder);
    wgpuCommandEncoderRelease(encoder);
    return commands;
}

void GpuPassTimer::submitted() {
    if (!current_ || current_->pairs == 0) {
        current_ = nullptr;
        return;
    }
    current_->busy = true;
    const WGPUBufferMapCallbackInfo callback{
        .mode = WGPUCallbackMode_AllowProcessEvents,
        .callback = on_mapped,
        .userdata1 = current_,
    };
    const std::uint64_t mapped = current_->stats > 0   ? (max_pairs * 2 + max_marks + current_->stats) * sizeof(std::uint64_t)
                                 : current_->marks > 0 ? (max_pairs * 2 + current_->marks) * sizeof(std::uint64_t)
                                                       : current_->pairs * 2 * sizeof(std::uint64_t);
    wgpuBufferMapAsync(current_->buffer, WGPUMapMode_Read, 0, mapped, callback);
    current_ = nullptr;
}

void GpuPassTimer::on_mapped(const WGPUMapAsyncStatus status, WGPUStringView, void* const slot_pointer, void*) {
    auto& slot = *static_cast<Slot*>(slot_pointer);
    slot.busy = false;
    if (status != WGPUMapAsyncStatus_Success) return;
    std::vector<std::uint64_t> ticks(slot.pairs * 2);
    std::vector<std::uint64_t> mark_ticks(slot.marks);
    std::vector<std::uint64_t> fragments(slot.stats);
    const auto bytes = ticks.size() * sizeof(std::uint64_t);
    const std::uint64_t mapped = slot.stats > 0   ? (max_pairs * 2 + max_marks + slot.stats) * sizeof(std::uint64_t)
                                 : slot.marks > 0 ? (max_pairs * 2 + slot.marks) * sizeof(std::uint64_t)
                                                  : bytes;
    if (const auto* data = static_cast<const std::uint8_t*>(mapped_bytes(slot.buffer, 0, mapped))) {
        std::memcpy(ticks.data(), data, bytes);
        if (slot.marks > 0) std::memcpy(mark_ticks.data(), data + max_pairs * 2 * sizeof(std::uint64_t), slot.marks * sizeof(std::uint64_t));
        if (slot.stats > 0)
            std::memcpy(fragments.data(), data + (max_pairs * 2 + max_marks) * sizeof(std::uint64_t), slot.stats * sizeof(std::uint64_t));
    }
    wgpuBufferUnmap(slot.buffer);
    auto& read = slot.owner->read_;
    const double period = slot.owner->period_ns_;
    std::uint64_t first = std::numeric_limits<std::uint64_t>::max();
    std::uint64_t last = 0;
    bool any = false;
    for (std::uint32_t i = 0; i < slot.pairs; ++i) {
        const auto begin = ticks[i * 2];
        const auto end = ticks[i * 2 + 1];
        if (begin == 0 || end <= begin) continue;
        const auto pass = static_cast<std::size_t>(slot.passes[i]);
        read.ms[pass] += static_cast<double>(end - begin) * period / 1.0e6;
        read.seen[pass] = true;
        first = (std::min)(first, begin);
        last = (std::max)(last, end);
        any = true;
    }
    if (!any) return;
    read.frame_ms += static_cast<double>(last - first) * period / 1.0e6;
    ++read.frames;
    if (slot.stats > 0) {
        for (std::uint32_t i = 0; i < slot.stats; ++i) read.group_fragments[static_cast<std::size_t>(slot.stats_groups[i])] += static_cast<double>(fragments[i]);
        ++read.fragment_frames;
    }
    // The main pass's groups: each mark to the next of its pass, the last
    // to the pass's end; its start to the first mark the rest's.
    std::uint32_t k = 0;
    std::vector<GpuGroup> groups;
    while (k < slot.marks) {
        const auto pair = slot.mark_list[k].pair;
        std::uint32_t end_mark = k;
        while (end_mark < slot.marks && slot.mark_list[end_mark].pair == pair) ++end_mark;
        if (pair < slot.pairs) {
            groups.clear();
            for (std::uint32_t m = k; m < end_mark; ++m) groups.push_back(slot.mark_list[m].group);
            add_group_times(ticks[pair * 2], ticks[pair * 2 + 1], std::span(mark_ticks).subspan(k, end_mark - k), groups, period, read.group_ms,
                            read.group_seen);
        }
        k = end_mark;
    }
}

void add_group_times(const std::uint64_t begin, const std::uint64_t end, const std::span<const std::uint64_t> mark_ticks,
                     const std::span<const GpuGroup> mark_groups, const double period_ns, std::array<double, gpu_group_count>& ms,
                     std::array<bool, gpu_group_count>& seen) {
    if (begin == 0 || end <= begin) return;
    auto at = begin;
    auto group = GpuGroup::rest;
    const auto add = [&](const std::uint64_t until) {
        const auto to = std::clamp(until, at, end);
        const auto g = static_cast<std::size_t>(group);
        ms[g] += static_cast<double>(to - at) * period_ns / 1.0e6;
        seen[g] = true;
        at = to;
    };
    for (std::size_t m = 0; m < mark_ticks.size() && m < mark_groups.size(); ++m) {
        if (mark_ticks[m] == 0) continue;
        add(mark_ticks[m]);
        group = mark_groups[m];
    }
    add(end);
}

GpuPassTimes GpuPassTimer::take() {
    auto taken = read_;
    read_ = {};
    return taken;
}

GpuPassTimer*& gpu_pass_timer() noexcept {
    static GpuPassTimer* timer = nullptr;
    return timer;
}

std::optional<WGPURenderPassTimestampWrites> render_pass_timestamps(const GpuPass pass) {
    auto* timer = gpu_pass_timer();
    return timer ? timer->render_pass(pass) : std::nullopt;
}

std::optional<WGPUComputePassTimestampWrites> compute_pass_timestamps(const GpuPass pass) {
    auto* timer = gpu_pass_timer();
    return timer ? timer->compute_pass(pass) : std::nullopt;
}

void gpu_group_mark(const WGPURenderPassEncoder pass, const GpuGroup group) {
    if (auto* timer = gpu_pass_timer()) timer->mark(pass, group);
}

} // namespace openrts::renderer
#endif
