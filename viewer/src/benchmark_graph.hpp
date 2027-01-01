// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The benchmark's frame times as a graph (docs/benchmark.md): every measured
// frame's time, its processor's and its video card's, the frames that
// uploaded or compiled something marked below. Drawn in the launcher's
// result view (ImGui) and written as a PNG beside the result, for posting.

#include "benchmark.hpp"

#include <cstdint>
#include <filesystem>
#include <vector>

namespace openrts::viewer {

// A graph `columns` wide: each column the frames its share of the measure's
// time covers: their longest and shortest frame (a band: a spike stays
// seen) and their mean, the processor's and the video card's mean time, and
// whether one of them loaded something. NaN: no frame there (the video
// card's: none read).
struct BenchmarkGraph {
    std::vector<float> frame_ms, frame_low, frame_mean, cpu_ms, gpu_ms;
    std::vector<std::uint8_t> loading;
    double seconds = 0.0; // the measure's
    float top_ms = 0.0f;  // the scale's top: a round number over the frames' 99th percentile
    float step_ms = 0.0f; // its lines
};
[[nodiscard]] BenchmarkGraph benchmark_graph(const BenchmarkSeries& series, int columns);

// The graph's colours (RGB): the frame, the processor, the video card, the
// loading's marks, the grid, the text, the faint text, the background.
struct BenchmarkGraphColours {
    static constexpr std::uint32_t frame = 0x338ced, cpu = 0xe76624, gpu = 0x00a888, loading = 0x9c9c9c, grid = 0x3a3a3a, text = 0xefefef,
                                   faint = 0x9c9c9c, surface = 0x191919;
};

// The run's graphs (a part's under the one before), the computer and each
// part's numbers written over them, as a PNG. The text needs a system font
// (Segoe UI, Arial, DejaVu Sans); without one the graphs alone.
bool write_benchmark_graph(const std::filesystem::path& file, const BenchmarkRun& run);

#ifdef OPENRTS_HAS_IMGUI
// A part's graph at the cursor, `width` x `height` with its scale and its
// legend (ImGui). `cache`: the graph worked out for this width, kept between
// frames (worked out again when its columns differ; empty it for another
// result).
void draw_benchmark_graph(const BenchmarkResult& result, float width, float height, BenchmarkGraph& cache);
#endif

} // namespace openrts::viewer
