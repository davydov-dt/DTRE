// The video memory and the graphics API (renderer/video_memory.hpp; testers
// 2026-12-21): the automatic API's Direct3D 12 on Intel's integrated
// graphics, the driver's version shown, the textures' step down for want of
// video memory (a small card earlier, a fast rise ahead of time, not while
// reloading, not when the models' textures are a small part), and the
// floods of lines counted after the memory first ran short.
#include <cstdint>
#include <iostream>
#include <string>

#include <openrts/renderer/video_memory.hpp>

namespace {

using namespace openrts::renderer;

int failures = 0;

void check(const bool condition, const std::string& what) {
    if (!condition) {
        ++failures;
        std::cerr << "FAILED: " << what << '\n';
    }
}

constexpr std::uint64_t mb = 1048576;

void automatic_api() {
    check(automatic_prefers_d3d12(0x8086, true), "Intel's integrated graphics: Direct3D 12 first");
    check(!automatic_prefers_d3d12(0x8086, false), "an Intel Arc card (discrete): Vulkan as before");
    check(!automatic_prefers_d3d12(0x10de, false), "NVIDIA: Vulkan as before");
    check(!automatic_prefers_d3d12(0x1002, true), "AMD's integrated graphics: Vulkan as before (nothing measured says otherwise)");
}

void driver_version() {
    check(shown_driver_version("616.56", "32.0.15.6156") == "616.56", "the API's own version where it has one (NVIDIA's Vulkan)");
    check(shown_driver_version("Intel driver", "31.0.101.5186") == "31.0.101.5186", "Intel's Vulkan \"Intel driver\": Windows's version");
    check(shown_driver_version("", "31.0.101.5186") == "31.0.101.5186", "Direct3D 12's none: Windows's version");
    check(shown_driver_version("Intel driver", "") == "Intel driver", "neither: the API's text as it is");
    check(shown_driver_version("", "").empty(), "nothing known: nothing");
}

VideoMemory memory(const std::uint64_t usage_mb, const std::uint64_t budget_mb) {
    return {.known = true, .usage = usage_mb * mb, .budget = budget_mb * mb, .total = budget_mb * mb};
}

void texture_steps() {
    check(texture_step_fill(3367 * mb) < texture_step_fill(15293 * mb), "a small budget steps at a lower share");
    check(texture_step_fill(4608 * mb) == 0.88 && texture_step_fill(4609 * mb) == 0.95, "4.5 GB the line");

    // A 4 GB laptop card (budget 3367 MB), the models' textures most of the use.
    TextureStepInput in{.memory = memory(2800, 3367), .usage_second_ago = 2800 * mb, .model_textures = 1500 * mb};
    check(!texture_step(in).step && texture_step(in).reason == TextureStepReason::none, "83 % and steady: no step");
    in.memory = memory(3000, 3367);
    in.usage_second_ago = 3000 * mb;
    check(texture_step(in).step && texture_step(in).reason == TextureStepReason::nearly_full, "89 % of a small budget: a step");
    // The same share on a 16 GB card: none (95 % there).
    TextureStepInput big{.memory = memory(13600, 15293), .usage_second_ago = 13600 * mb, .model_textures = 8000 * mb};
    check(!texture_step(big).step, "89 % of a big budget: no step");
    big.memory = memory(14600, 15293);
    check(texture_step(big).step && texture_step(big).reason == TextureStepReason::nearly_full, "95 % of a big budget: a step");

    // Filling fast while loading: 2.5 GB now, 2.2 a second ago: past 88 %
    // within 3 s (2.5 + 3 x 0.3 = 3.4 GB > 2.96).
    in.memory = memory(2500, 3367);
    in.usage_second_ago = 2200 * mb;
    in.model_textures = 1200 * mb;
    check(texture_step(in).step && texture_step(in).reason == TextureStepReason::filling_fast, "a fast rise on a small card: a step ahead");
    // The same rise with most of it free (a start's burst): none.
    in.memory = memory(1800, 3367);
    in.usage_second_ago = 1500 * mb;
    check(!texture_step(in).step, "a fast rise under 70 %: none");
    in.memory = memory(2500, 3367);
    in.usage_second_ago = 2480 * mb;
    check(!texture_step(in).step, "a slow rise: none");
    in.usage_second_ago = 0;
    check(!texture_step(in).step, "no use a second ago known: none");
    // A big card's burst is not stepped ahead.
    big.memory = memory(10000, 15293);
    big.usage_second_ago = 8500 * mb;
    check(!texture_step(big).step, "a fast rise on a big card: none");

    // Over the budget, a texture not made.
    in.memory = memory(3500, 3367);
    in.usage_second_ago = 3500 * mb;
    in.model_textures = 1500 * mb;
    check(texture_step(in).step && texture_step(in).reason == TextureStepReason::over_budget, "over the budget: a step");
    TextureStepInput ran{.memory = memory(1000, 3367), .ran_out = true, .model_textures = 10 * mb};
    check(texture_step(ran).step && texture_step(ran).reason == TextureStepReason::ran_out, "a texture not made: a step, small textures or not");

    // The models' textures a small part of the use: no step (testers 2026-12-10).
    in.model_textures = 300 * mb;
    check(!texture_step(in).step && texture_step(in).reason == TextureStepReason::textures_small, "the models' textures under a quarter: no step");

    // Not while reloading, not within 10 s of the last, not below 256.
    in.model_textures = 1500 * mb;
    in.reloading = true;
    check(!texture_step(in).step && texture_step(in).reason == TextureStepReason::none, "the last step still reloading: none");
    in.reloading = false;
    in.since_step = 4.0;
    check(!texture_step(in).step, "4 s after the last: none");
    in.since_step = 11.0;
    in.level = 3;
    check(!texture_step(in).step, "already 256: none");
    in.level = 2;
    check(texture_step(in).step, "512 and short: to 256");
    TextureStepInput unknown{.memory = {}, .model_textures = 1500 * mb};
    check(!texture_step(unknown).step, "the memory not known (not Windows): none");
}

void memory_lines() {
    check(memory_line_verdict(1) == MemoryLineVerdict::print && memory_line_verdict(memory_line_first) == MemoryLineVerdict::print,
          "the first few printed");
    check(memory_line_verdict(memory_line_first + 1) == MemoryLineVerdict::quiet, "then quiet");
    check(memory_line_verdict(memory_line_count_every) == MemoryLineVerdict::count && memory_line_verdict(2 * memory_line_count_every) == MemoryLineVerdict::count,
          "a count every so many");
    // Before the memory ran short every line goes out (a model without
    // geometry says so as before); after it, the first few and a count.
    check(!video_memory_short_seen(), "not short at the start");
    int printed = 0;
    for (int i = 0; i < 10; ++i) printed += memory_line_wanted(MemoryLine::model_not_made) ? 1 : 0;
    check(printed == 10, "all ten before the memory ran short");
    mark_video_memory_short();
    check(video_memory_short_seen(), "short once marked");
    printed = 0;
    for (int i = 0; i < 500; ++i) printed += memory_line_wanted(MemoryLine::model_not_made) ? 1 : 0;
    check(printed == static_cast<int>(memory_line_first), "500 after it: the first few");
    printed = 0;
    for (int i = 0; i < 5; ++i) printed += memory_line_wanted(MemoryLine::gpu_error) ? 1 : 0;
    check(printed == static_cast<int>(memory_line_first), "each kind counted on its own");
}

} // namespace

int main() {
    automatic_api();
    driver_version();
    texture_steps();
    memory_lines();
    if (failures > 0) {
        std::cerr << failures << " graphics memory check(s) failed\n";
        return 1;
    }
    std::cout << "graphics memory: all checks passed\n";
    return 0;
}
