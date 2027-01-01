// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <cstdint>
#include <memory>
#include <string>

namespace openrts::renderer {

// The video card's memory as Windows counts it for this process (DXGI's
// QueryVideoMemoryInfo; WDDM counts every API's allocations, Vulkan's too):
// what is in the card's own memory, what Windows lets the process keep there
// (its budget: the card's memory less what other programs and the desktop
// hold), and what spilled to the shared system memory. Past the budget
// Windows moves the process's allocations out to system memory, read over
// PCIe: passes over big render targets then take tens of times longer
// (testers, 2026-11-17: an RTX 4060 with 8 GB at Ultra, the tone curve 6 ms
// instead of 0.1). Not known elsewhere (known false).
struct VideoMemory {
    bool known = false;
    std::uint64_t usage = 0;        // bytes in the card's memory
    std::uint64_t budget = 0;       // bytes Windows lets the process keep there
    std::uint64_t shared_usage = 0; // bytes in the shared system memory
    std::uint64_t total = 0;        // the card's own memory
    // The system memory the card may share (DXGI's SharedSystemMemory): an
    // integrated card's real room, its own (`total`) a mere 128 MB or so
    // (testers 2026-12-21: an Intel UHD's benchmark said "video memory 1.0
    // of 0.1 GB").
    std::uint64_t shared_total = 0;
    [[nodiscard]] bool over_budget() const noexcept { return known && budget > 0 && usage > budget; }
};

class VideoMemoryProbe {
public:
    // The adapter by its PCI vendor and device ids (WGPUAdapterInfo's).
    VideoMemoryProbe(std::uint32_t vendor_id, std::uint32_t device_id);
    ~VideoMemoryProbe();
    VideoMemoryProbe(const VideoMemoryProbe&) = delete;
    VideoMemoryProbe& operator=(const VideoMemoryProbe&) = delete;

    [[nodiscard]] VideoMemory query() const;
    // The driver's version as Windows gives it (its user-mode driver:
    // "31.0.101.5186"; empty where not known). Vulkan's own text for it is
    // a bare "Intel driver" on Intel's cards, Direct3D 12's none at all
    // (testers 2026-12-21).
    [[nodiscard]] std::string driver_version() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// The driver's version to show: the graphics API's own text where it holds
// a number (NVIDIA's Vulkan "616.56"), else Windows's (`windows_version`),
// else the API's text as it is.
[[nodiscard]] std::string shown_driver_version(const std::string& api_text, const std::string& windows_version);

// The automatic graphics API (renderer::GraphicsBackend::automatic): Direct3D
// 12 before Vulkan on Intel's integrated graphics (vendor 0x8086, an
// integrated adapter: UHD, Iris Xe, the Arc of the Core Ultra processors).
// On an Intel UHD laptop with the same settings Vulkan gave 6.2 FPS (the
// video card 159 ms a frame), Direct3D 12 46.2 FPS (20.3 ms; testers
// 2026-12-21). Intel's discrete Arc cards keep Vulkan: nothing measured
// says otherwise.
[[nodiscard]] bool automatic_prefers_d3d12(std::uint32_t vendor_id, bool integrated) noexcept;

// The models' textures a size down for want of video memory (the viewer's
// texture_size: 0 as the files, 1: 1024, 2: 512, 3: 256 texels a side).
// Small cards step earlier: their budget is filled by a loading's burst in
// a second or two (testers 2026-12-21: a 4 GB laptop card went from 0.9 to
// 3.2 GB in ten seconds on Novokuznetsk, then 900 out-of-memory errors).
enum class TextureStepReason : std::uint8_t {
    none,
    ran_out,        // a texture or buffer was not made for want of memory
    over_budget,    // more in use than Windows's budget
    nearly_full,    // past texture_step_fill() of the budget
    filling_fast,   // past texture_step_rising_from of it and, at this second's rise, past the fill within 3 s
    textures_small, // short, but the models' textures under a quarter of the use: no step (it would blur them for little)
};
struct TextureStepInput {
    VideoMemory memory;                 // now
    std::uint64_t usage_second_ago = 0; // a second before (0: not known)
    bool ran_out = false;               // renderer::video_memory_ran_out() since the last look
    std::uint64_t model_textures = 0;   // the models' textures' bytes: what a step makes smaller
    int level = 0;                      // the texture size now (0 ... 3)
    bool reloading = false;             // models still reloaded at the last size (the old and the new on the card)
    double since_step = 1.0e9;          // seconds since the last step, or since the last reload's end
};
struct TextureStepDecision {
    bool step = false;
    TextureStepReason reason = TextureStepReason::none;
};
// The share of the budget past which the textures step down: 88 % for a
// budget of 4.5 GB or less, 95 % above.
[[nodiscard]] double texture_step_fill(std::uint64_t budget) noexcept;
// A fast rise steps ahead only past this share of a small budget.
inline constexpr double texture_step_rising_from = 0.70;
// At most a step every 10 s, none while the last one's reload goes on (the
// memory looks shorter than it is then), none below 256.
[[nodiscard]] TextureStepDecision texture_step(const TextureStepInput& input) noexcept;

// The lines a want of video memory brings by the hundred (a model or a
// texture not made, an out-of-memory error, a model kept at its old
// version): every one until the memory first ran short in this run, then
// the first few of each kind and a count every `memory_line_count_every`
// (testers 2026-12-21: a 4 GB card's log had 900 out-of-memory errors and
// 300 lines of models and textures not made).
enum class MemoryLine : std::uint8_t { gpu_error, model_not_made, texture_not_loaded, reload_kept_old };
inline constexpr std::uint64_t memory_line_first = 3;
inline constexpr std::uint64_t memory_line_count_every = 200;
enum class MemoryLineVerdict : std::uint8_t { print, count, quiet };
// The `nth` line of a kind since the memory ran short (1 the first).
[[nodiscard]] MemoryLineVerdict memory_line_verdict(std::uint64_t nth) noexcept;
// The memory ran short in this run (renderer/wgpu_context.cpp marks it).
void mark_video_memory_short() noexcept;
[[nodiscard]] bool video_memory_short_seen() noexcept;
// Whether to print this line now; a count line is printed in its place
// when it is due ("video memory short: 200 models not made so far ...").
[[nodiscard]] bool memory_line_wanted(MemoryLine kind);

} // namespace openrts::renderer
