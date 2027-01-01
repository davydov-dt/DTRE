// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The benchmark's A/B run (docs/benchmark.md, viewer/src/benchmark.hpp):
// changes from the settings no player setting makes, set by the window for
// one part and read each frame. Off by default.

namespace openrts::renderer {

// Added to every texture read's LOD bias (the models' textures and maps,
// the ground's): 16 reads each texture's smallest mip, 1 x 1 for most (the
// A/B part "without texturing": the same shaders, almost no texture memory
// read). Each read's bias is clamped as WGSL clamps it (15.99).
inline float& benchmark_texture_bias() {
    static float bias = 0.0f;
    return bias;
}

// The camera's depth pre-pass not drawn (SceneEffects), and with it the
// ambient occlusion made from it; the bloom's lamps are not drawn into its
// sources (the A/B part "without the depth pre-pass").
inline bool& benchmark_no_camera_depth() {
    static bool off = false;
    return off;
}

// The study of the cut-outs (docs/benchmark.md, "The cut-outs' study";
// --benchmark-ab-study): set before the models load, it has each alpha-tested
// primitive's texture looked at (ModelRenderer::cutout_stats) and the
// switches below read. Experiments, off by default; nothing a player sets.
inline bool& benchmark_cutout_study() {
    static bool on = false;
    return on;
}
// The cut-outs whose texture never goes below the cut-off at any mip (with
// the alpha-to-coverage's edge: every texel at 1.25 times the cut-off or
// more) drawn as opaque ones: no alpha test, no discard.
inline bool& benchmark_cutouts_as_opaque() {
    static bool on = false;
    return on;
}
// The alpha test right after the texture's read in the models' fragment
// shader (before the relief, the snow, the mask layers), not after them.
inline bool& benchmark_early_alpha_test() {
    static bool on = false;
    return on;
}
// The cut-outs drawn twice in the main pass: first their depth alone with
// the alpha test, then shaded with the depth test EQUAL, no alpha test and
// no depth writes (the classic depth pre-pass for alpha-tested surfaces).
// The new renderer's way since 2026-12-23 (the cut-outs' study,
// docs/benchmark.md: a quarter of the video card's frame): not a benchmark
// switch but the renderer's own, on. The study's parts set it off but in
// its own part; OPENRTS_CUTOUT_DEPTH_FIRST=off for a whole run.
inline bool& cutout_depth_first() {
    static bool on = true;
    return on;
}
// The cab's (RTS's last pass) opaque and alpha-tested primitives' depth
// drawn first in the main pass, before the sky and the ground
// (ModelRenderer::render_cab_depth): the world behind the cab and the
// cab's own hidden layers then not shaded; its alpha-tested ones shaded
// with the depth test EQUAL as the cut-outs above. The new renderer's way
// since 2026-12-24 (players: the cab 2-3 times slower than outside on
// Radeon RX 580, docs/benchmark.md), on; OPENRTS_CAB_DEPTH_FIRST=off for a
// whole run.
inline bool& cab_depth_first() {
    static bool on = true;
    return on;
}
// The ground drawn after the solid models and the cut-outs' depth in the main
// pass, not before them (ModelRenderer::render, `after_solids`): what they
// hide of it is not shaded; the picture is the same. The new renderer's way
// since 2026-12-25 (docs/profiling.md), on; OPENRTS_GROUND_AFTER_MODELS=off
// for a whole run.
inline bool& ground_after_models() {
    static bool on = true;
    return on;
}
// The models' short shader (`plain` in shaders/model/interface.wgsl) for the
// primitives without openRTS's material maps in an ordinary frame
// (ModelRenderer): the new renderer's way since 2026-12-25 (testers: the cab
// 2.4 times slower than in v0.75.1 on Radeon RX 580, docs/benchmark.md), on;
// OPENRTS_PLAIN_SHADERS=off for a whole run. Read when the renderer is made.
inline bool& plain_shaders() {
    static bool on = true;
    return on;
}
// The fragments the main pass shades counted by its groups (pipeline
// statistics queries; set before the device is made: the feature is asked
// for then).
inline bool& benchmark_count_fragments() {
    static bool on = false;
    return on;
}

} // namespace openrts::renderer
