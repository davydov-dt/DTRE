// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The GPU time of each of the frame's passes, from timestamp queries: what a
// frame costs the video card, pass by pass (the panel's Performance, the
// log's "perf:" line).
//
// A pass asks for its timestamp writes as it begins (any thread: the shadow
// cascades are recorded on workers). When every pass of the frame is
// recorded, finish() makes a command buffer of its own that resolves them,
// submitted after the frame's others; the results come a few frames later
// through mapped readback buffers (a frame is not measured while all of
// them are still in flight). Nothing when the device has no TimestampQuery.
//
// The main pass split into what it draws (GpuGroup): timestamps written
// inside it between the groups (a group's time: its first draw's start to
// the next group's, each written after the work before it has finished),
// where the device can write them there (wgpu's
// TimestampQueryInsidePasses: Vulkan, Direct3D 12; not Metal on Apple's
// GPUs, not OpenGL). The pass's start and end (its clears, the MSAA
// resolve) are GpuGroup::rest.
//
// The benchmark's study of the cut-outs (benchmark_count_fragments) also
// counts the fragments each group shades: a pipeline statistics query a
// group (wgpu's PipelineStatisticsQuery, FragmentShaderInvocations), begun
// and ended at the same marks.

#ifdef OPENRTS_HAS_WGPU
#include <array>
#include <atomic>
#include <cstdint>
#include <optional>
#include <span>

#include <webgpu/webgpu.h>

namespace openrts::renderer {

enum class GpuPass : std::uint8_t {
    sun_shadows,     // the cascades
    cab_shadow,      // the focus map around the cab
    lamp_shadows,
    depth_prepass,   // the camera's depth, for the ambient occlusion
    occlusion,       // GTAO
    occlusion_blur,
    light_clusters,
    clouds,          // openRTS's sky: the clouds marched
    cloud_shadows,
    sky_table,       // its atmosphere's table
    main,            // the scene
    depth_copy,      // for ReShade
    bloom_sources,   // the lights drawn for the bloom
    bloom,           // its first step down (the costliest of its passes)
    light_shafts,    // the sun's beams marched (LightShaftRenderer)
    tone,            // HDR to the screen
    overlay,         // the panels over HDR
    reflection_probe, // the sky's probe (the water's reflection, the sky's light): a face a frame
    sky_light,        // the sky's light from the probe: SH9, the prefiltered cube (SkyLight)
    exposure,         // auto exposure: the frame's light measured and adapted (AutoExposure)
    sun_shadow_cache, // the sun's shadow cache: what came into the cascades (SceneEffects)
    ray_shadows,      // the sun's shadows by rays: a ray a pixel into the mask (ray_scene.hpp)
    ray_sky,          // the sky seen by rays, its blur and its frames averaged (effects/ray_sky, ray_sky_keep)
    ray_sky_denoise,  // their denoiser's filter: five passes (effects/ray_sky_denoise)
    light_kept,       // the frame's light kept for the next's light thrown back (effects/radiance_keep)
    light_cache,      // the light kept in the world kept up: its cells' pixels and rays (effects/radiance_cache)
    snow_eddies,      // the flakes moved by the wind's eddies (WeatherParticleRenderer::update)
    snow_cover,       // the snow's shelters drawn from above and opened (snow_wind.hpp)
    wind_volume,      // the air round the eye solved (snow_wind.hpp)
    ray_reflect,      // the reflections by rays: traced, averaged over the frames, filtered (effects/ray_reflect)
    snow_light,       // the falling rain and snow lit once each, before the scene (WeatherParticleRenderer::light)
    lamp_air,         // the lamps' and the signals' light in the air (LightShaftRenderer, lamp_air.hpp)
    ground_mist,      // the morning's mist on the ground, marched at half the size (ground_mist.hpp)
    ground_mist_over, // laid over the frame
    mist_bare,        // the frame without the mist, for the auto exposure
    wet_cover,        // the rain's shelters drawn from above and opened (wet_places.hpp)
    wet_places,       // how wet each pixel's place is
    side_mirrors,     // the scene in the trains' side mirrors (side_mirrors.hpp)
    count
};
inline constexpr std::size_t gpu_pass_count = static_cast<std::size_t>(GpuPass::count);
// English, for tr().
[[nodiscard]] const char* gpu_pass_name(GpuPass pass) noexcept;

// What the main pass draws, in the order it draws it (a group may come back
// later in the pass: its times are summed).
enum class GpuGroup : std::uint8_t {
    sky,         // the sky: RTS's dome, openRTS's sky after the opaque models, the lightning
    terrain,     // the ground
    grass,       // openRTS's grass
    models,      // the scenery's opaque models (track, buildings, masts)
    cutouts,     // the scenery's alpha-tested models (trees as shapes, fences, foliage)
    forests,     // the Forest objects (trees RTS builds)
    trains,      // the trains (opaque and alpha-tested; the cab is `cab`)
    water,       // openRTS's water
    lines,       // the signals' lamps, the track lines, the labels' tests
    transparent, // the blended models (glass) back to front, the smoke, the rain and snow, the glows
    cab,         // the cab (RTS's last pass), its depth drawn first, its screens, the posts' digits
    cutout_depth, // the cut-outs' depth drawn first (cutout_depth_first)
    rest,        // the pass's start and end: its clears, the MSAA resolve
    count
};
inline constexpr std::size_t gpu_group_count = static_cast<std::size_t>(GpuGroup::count);
// English, for tr(): "main pass - terrain" ...
[[nodiscard]] const char* gpu_group_name(GpuGroup group) noexcept;

struct GpuPassTimes {
    std::array<double, gpu_pass_count> ms{}; // summed over `frames`
    std::array<bool, gpu_pass_count> seen{};
    double frame_ms = 0.0; // the first pass's start to the last one's end, summed
    int frames = 0;
    // The main pass's groups, summed over `frames` (none seen: not split).
    std::array<double, gpu_group_count> group_ms{};
    std::array<bool, gpu_group_count> group_seen{};
    // The fragments shaded by the groups, summed over `fragment_frames`
    // (none: not counted).
    std::array<double, gpu_group_count> group_fragments{};
    int fragment_frames = 0;
};

class GpuPassTimer {
public:
    GpuPassTimer(WGPUDevice device, WGPUQueue queue);
    ~GpuPassTimer();
    GpuPassTimer(const GpuPassTimer&) = delete;
    GpuPassTimer& operator=(const GpuPassTimer&) = delete;

    [[nodiscard]] bool available() const noexcept { return query_set_ != nullptr; }
    // Timestamps inside passes: the main pass split into its groups.
    [[nodiscard]] bool splits_passes() const noexcept { return inside_passes_ && groups_on_; }
    [[nodiscard]] bool can_split_passes() const noexcept { return inside_passes_; }
    // The groups' fragments counted (benchmark_count_fragments, the feature there).
    [[nodiscard]] bool counts_fragments() const noexcept { return stats_set_ != nullptr; }
    // The split on or off (the benchmark's; off: no timestamps inside the
    // pass). OPENRTS_GPU_SPLIT=off keeps it off (a check of what the split
    // itself costs: the group order and the timestamps).
    void set_split(bool on) noexcept;

    // A new frame: measured when a readback buffer is free.
    void begin_frame();
    // The writes for a pass beginning now; none when the frame is not
    // measured or has no queries left.
    [[nodiscard]] std::optional<WGPURenderPassTimestampWrites> render_pass(GpuPass pass);
    [[nodiscard]] std::optional<WGPUComputePassTimestampWrites> compute_pass(GpuPass pass);
    // After every pass of the frame is recorded (the workers' too): the
    // resolve, to be submitted after the frame's other buffers; null when
    // nothing was measured.
    [[nodiscard]] WGPUCommandBuffer finish();
    // The main pass begun (`pass`, after render_pass(GpuPass::main)): its
    // groups' marks from here; ended: the marks stop (call it before
    // wgpuRenderPassEncoderEnd). A mark: the group drawn from now on in
    // `pass` (nothing when it is the group already, or another pass).
    void begin_groups(WGPURenderPassEncoder pass);
    void mark(WGPURenderPassEncoder pass, GpuGroup group);
    void end_groups(WGPURenderPassEncoder pass);
    // After the submit.
    void submitted();
    // What was read since the last call.
    [[nodiscard]] GpuPassTimes take();

private:
    static constexpr std::uint32_t max_pairs = 64;
    // The groups' marks a frame, their queries after the pairs'.
    static constexpr std::uint32_t max_marks = 96;
    // The fragments' queries: one from the pass's start, one a mark.
    static constexpr std::uint32_t max_stats = max_marks + 1;
    struct Mark {
        std::uint32_t pair = 0; // the main pass's pair
        GpuGroup group = GpuGroup::rest;
    };
    struct Slot {
        GpuPassTimer* owner = nullptr;
        WGPUBuffer buffer = nullptr;
        bool busy = false;
        std::uint32_t pairs = 0;
        std::array<GpuPass, max_pairs> passes{};
        std::uint32_t marks = 0;
        std::array<Mark, max_marks> mark_list{};
        std::uint32_t stats = 0;
        std::array<GpuGroup, max_stats> stats_groups{};
    };
    [[nodiscard]] std::optional<std::uint32_t> next_pair(GpuPass pass);
    static void on_mapped(WGPUMapAsyncStatus status, WGPUStringView message, void* slot, void* unused);

    static constexpr std::size_t slot_count = 3;
    WGPUDevice device_ = nullptr;
    WGPUQuerySet query_set_ = nullptr;
    WGPUBuffer resolve_ = nullptr;
    std::array<Slot, slot_count> slots_{};
    Slot* current_ = nullptr;   // this frame's readback, null: not measured
    std::atomic<std::uint32_t> used_{0}; // pairs asked for this frame
    std::array<GpuPass, max_pairs> passes_{};
    // The groups: the feature, wanted, the main pass marked now (its pair),
    // its group now, this frame's marks.
    bool inside_passes_ = false;
    bool groups_on_ = false;
    WGPURenderPassEncoder group_pass_ = nullptr;
    std::uint32_t group_pair_ = 0;
    std::optional<GpuGroup> group_now_;
    std::uint32_t last_main_pair_ = max_pairs;
    std::uint32_t marks_ = 0;
    std::array<Mark, max_marks> mark_list_{};
    // The fragments' queries (null: not counted), this frame's, one open.
    WGPUQuerySet stats_set_ = nullptr;
    std::uint32_t stats_ = 0;
    std::array<GpuGroup, max_stats> stats_list_{};
    bool stats_open_ = false;
    bool resolved_ = false;
    double period_ns_ = 1.0;
    GpuPassTimes read_{};
};

// A pass's time by its groups' marks (GpuPassTimer's split): each mark's
// group from it to the next mark, the last one's to the pass's end, the
// pass's start to the first mark GpuGroup::rest's; marks of 0 (not written)
// skipped, each clamped into the pass. Added to `ms` (and `seen`), the
// ticks' period `period_ns`; the groups sum to the pass's time.
void add_group_times(std::uint64_t begin, std::uint64_t end, std::span<const std::uint64_t> mark_ticks, std::span<const GpuGroup> mark_groups,
                     double period_ns, std::array<double, gpu_group_count>& ms, std::array<bool, gpu_group_count>& seen);

// The timer the frame's passes write into (the window's; null: none).
[[nodiscard]] GpuPassTimer*& gpu_pass_timer() noexcept;
// A pass's writes from that timer, if any (for the descriptors' timestampWrites).
[[nodiscard]] std::optional<WGPURenderPassTimestampWrites> render_pass_timestamps(GpuPass pass);
[[nodiscard]] std::optional<WGPUComputePassTimestampWrites> compute_pass_timestamps(GpuPass pass);
// The main pass's group drawn from now on (the timer's mark; nothing without one).
void gpu_group_mark(WGPURenderPassEncoder pass, GpuGroup group);

} // namespace openrts::renderer
#endif
