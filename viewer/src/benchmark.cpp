// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "benchmark.hpp"

#include "debug_view.hpp"
#include "exit_codes.hpp"
#include "graphics_settings.hpp"
#include "ui_text.hpp"
#include "viewer_state.hpp"

#include <openrts/core/core.hpp>
#include <openrts/core/hash.hpp>
#include <openrts/core/json5.hpp>
#include <openrts/core/load_budget.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <iterator>
#include <map>
#include <numeric>
#include <set>
#include <sstream>

#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <psapi.h>
#endif
#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))
#include <intrin.h>
#define OPENRTS_CPUID 1
#elif defined(__x86_64__) || defined(__i386__)
#include <cpuid.h>
#define OPENRTS_CPUID 1
#endif
#include <cstring>

namespace openrts::viewer {
namespace {

// The scenes. Uspensk: the free camera 7 m over the line, flying at 25 m/s
// (90 km/h) along the station's straight from 1.5 km before it, over a
// tile's edge after about a minute (the optimisation bench's run,
// docs/profiling.md, cut to 90 s). The full benchmark's 40 s parts start
// 45 s of flight further on: 375 m before the station, over the tile's
// edge after 15 s, then over the station.
constexpr std::array scenes{
    BenchmarkScene{
        .key = "uspensk-flight",
        .name = "Uspensk: a flight over the station",
        .route = "Uspensk_RTS",
        .tile_x = -4679,
        .tile_z = 15558,
        .x = 532.0,
        .y = 10.0,
        .z = -402.0,
        .target_x = 435.0,
        .target_y = 5.0,
        .target_z = -376.0,
        .yaw = 1.833f,
        .pitch = 0.05f,
        .time_of_day = 12 * 3600,
        .season = 1,
        .weather = 0,
        .speed = 25.0f,
        .seconds = 90,
        .full_start_seconds = 45,
        .about = "%s: %d s of flight at %.0f km/h, 7 m over the line, over a tile's edge; noon, summer, clear.",
    },
    // Novokuznetsk at night (testers 2026-12-21: a big station's lamps,
    // many tracks and buildings, where the players' frames drop): the free
    // camera 15 m over the platforms of Novokuznetsk-Passazhirsky at 10 m/s
    // (36 km/h) along the station, from 100 m before its platforms over
    // nearly all of their 950 m and a tile's corner; 22:00, winter, clear.
    // The full benchmark's 40 s parts start 30 s further on: 400 m over the
    // station's busiest, best lit stretch.
    BenchmarkScene{
        .key = "novokuznetsk-night",
        .name = "Novokuznetsk: a big station at night",
        .route = "Novokuznetsk",
        .tile_x = -2973,
        .tile_z = 15038,
        .x = 402.0,
        .y = 225.0,
        .z = -666.7,
        .target_x = 494.2,
        .target_y = 217.0,
        .target_z = -705.4,
        .yaw = -1.173f,
        .pitch = 0.08f,
        .time_of_day = 22 * 3600,
        .season = 3,
        .weather = 0,
        .speed = 10.0f,
        .seconds = 90,
        .full_start_seconds = 30,
        .about = "%s: %d s of flight at %.0f km/h, 15 m over the platforms along the station, its lamps lit; night, winter, clear.",
    },
};

// The full benchmark's parts after the RTS renderer: the new one at each
// preset (GraphicsPreset's order).
constexpr const char* new_segment_keys[] = {"new-low", "new-medium", "new-high", "new-ultra", "new-watt_burning"};
constexpr const char* preset_keys[] = {"low", "medium", "high", "ultra", "watt_burning"};

// The A/B run's parts: the baseline, the changes, the three render sizes,
// without MSAA last (its own start).
constexpr AbPartPlan ab_parts[] = {
    {"high", AbChange::none},
    {"no-grass", AbChange::no_grass},
    {"flat-pixels", AbChange::flat_pixels},
    {"no-textures", AbChange::no_textures},
    {"no-shadows", AbChange::no_shadows},
    {"no-prepass", AbChange::no_prepass},
    {"720p", AbChange::render_height, 720},
    {"1080p", AbChange::render_height, 1080},
    {"1440p", AbChange::render_height, 1440},
    {"no-msaa", AbChange::no_msaa},
};

// The study of the cut-outs' parts (ab_study_plan).
constexpr AbPartPlan ab_study_parts[] = {
    {"high", AbChange::none},
    {"cutouts-opaque", AbChange::cutouts_opaque},
    {"early-alpha", AbChange::early_alpha},
    {"cutout-prepass", AbChange::cutout_prepass},
    {"no-gtao", AbChange::no_gtao},
    {"no-gtao-no-prepass", AbChange::no_gtao_no_prepass},
    {"high-again", AbChange::none},
};

// An A/B part's change in words: long (the screen, the graph), short (the
// message, the tables). English keys for tr().
[[nodiscard]] const char* ab_label(const std::string& key, const bool short_one) {
    if (key == "high") return short_one ? "High, the baseline" : "High: the baseline";
    if (key == "no-grass") return short_one ? "no grass" : "High without the grass";
    if (key == "no-msaa") return short_one ? "no MSAA" : "High without MSAA";
    if (key == "flat-pixels") return short_one ? "simple pixel shader" : "High with a simple pixel shader: the base colour only";
    if (key == "no-textures") return short_one ? "no texturing" : "High without texturing: every texture's smallest mip";
    if (key == "no-shadows") return short_one ? "no shadows" : "High without shadows";
    if (key == "no-prepass") return short_one ? "no depth pre-pass" : "High without the depth pre-pass";
    if (key == "720p") return short_one ? "720p" : "High drawn at 720p";
    if (key == "1080p") return short_one ? "1080p" : "High drawn at 1080p";
    if (key == "1440p") return short_one ? "1440p" : "High drawn at 1440p";
    if (key == "cutouts-opaque") return short_one ? "never-cut cut-outs as opaque" : "High with the cut-outs that never cut drawn as opaque";
    if (key == "early-alpha") return short_one ? "alpha test first" : "High with the alpha test right after the texture's read";
    if (key == "cutout-prepass") return short_one ? "cut-outs' depth first" : "High with the cut-outs' depth first, then shaded with depth EQUAL";
    if (key == "no-gtao") return short_one ? "no GTAO" : "High without the ambient occlusion";
    if (key == "no-gtao-no-prepass") return short_one ? "no GTAO, no depth pre-pass" : "High without the ambient occlusion and the depth pre-pass";
    if (key == "high-again") return short_one ? "High again" : "High again: the baseline at the end";
    if (key == ab_warm_up_key) return short_one ? "warm-up lap" : "Warm-up lap: the course once, not counted";
    return nullptr;
}

// The main pass's groups' short names (renderer::gpu_group_name's, without
// "main pass - "), English keys for tr().
constexpr std::string_view group_prefix = "main pass - ";

[[nodiscard]] std::string one_line(std::string text) {
    std::replace(text.begin(), text.end(), '\r', ' ');
    std::replace(text.begin(), text.end(), '\n', ' ');
    const auto first = text.find_first_not_of(' ');
    const auto last = text.find_last_not_of(' ');
    return first == std::string::npos ? std::string{} : text.substr(first, last - first + 1);
}

[[nodiscard]] std::string number(const double value, const int digits) {
    if (!std::isfinite(value)) return "0";
    char text[64];
    std::snprintf(text, sizeof text, "%.*f", digits, value);
    return text;
}

[[nodiscard]] double gigabytes(const std::uint64_t mb) { return static_cast<double>(mb) / 1024.0; }
[[nodiscard]] double megabytes(const std::uint64_t bytes) { return static_cast<double>(bytes) / 1048576.0; }

#ifdef _WIN32
[[nodiscard]] std::string utf8_of(const std::wstring& text) {
    if (text.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<std::size_t>((std::max)(n, 0)), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), out.data(), n, nullptr, nullptr);
    return out;
}

[[nodiscard]] std::string registry_text(const wchar_t* key, const wchar_t* value) {
    wchar_t buffer[256]{};
    DWORD size = sizeof buffer;
    if (RegGetValueW(HKEY_LOCAL_MACHINE, key, value, RRF_RT_REG_SZ, nullptr, buffer, &size) != ERROR_SUCCESS) return {};
    return utf8_of(buffer);
}
#endif

// The anti-aliasing's words as the file keeps them, shown.
[[nodiscard]] std::string aa_shown(const std::string& aa) {
    if (aa.starts_with("msaa-")) return aa == "msaa-1" ? std::string(tr("no anti-aliasing")) : "MSAA " + aa.substr(5) + "x";
    if (aa == "taa") return "TAA";
    if (aa.starts_with("taau-")) return "TAAU " + aa.substr(5) + " %";
    if (aa == "dlaa") return "DLAA";
    if (aa == "dlss-quality") return "DLSS Quality";
    if (aa == "dlss-balanced") return "DLSS Balanced";
    if (aa == "dlss-performance") return "DLSS Performance";
    if (aa == "dlss-ultra-performance") return "DLSS Ultra Performance";
    return aa;
}

[[nodiscard]] const char* preset_name_of(const std::string& preset) {
    if (preset == "low") return tr("Low");
    if (preset == "medium") return tr("Medium");
    if (preset == "high") return tr("High");
    if (preset == "ultra") return tr("Ultra");
    if (preset == "watt_burning") return tr("Watt-burning");
    return nullptr;
}

[[nodiscard]] std::string preset_shown(const std::string& preset) {
    if (const char* name = preset_name_of(preset)) return trf("preset \"%s\"", name);
    return tr("own settings");
}

[[nodiscard]] const char* window_shown(const std::string& window) {
    if (window == "fullscreen") return tr("full screen");
    if (window == "borderless") return tr("borderless window");
    return tr("in a window");
}

// A value read back: text, a number, a whole one.
using Values = std::map<std::string, std::string, std::less<>>;

[[nodiscard]] std::string text_of(const Values& values, const std::string& key) {
    const auto it = values.find(key);
    return it == values.end() ? std::string{} : it->second;
}

[[nodiscard]] double real_of(const Values& values, const std::string& key) {
    const auto it = values.find(key);
    if (it == values.end()) return 0.0;
    try {
        return std::stod(it->second);
    } catch (...) {
        return 0.0;
    }
}

[[nodiscard]] std::uint64_t whole_of(const Values& values, const std::string& key) {
    return static_cast<std::uint64_t>((std::max)(real_of(values, key), 0.0));
}

// "a; b; c" into its parts.
[[nodiscard]] std::vector<std::string> split(const std::string& text, const char by) {
    std::vector<std::string> parts;
    std::size_t from = 0;
    while (from <= text.size()) {
        const auto to = text.find(by, from);
        auto part = one_line(text.substr(from, to == std::string::npos ? std::string::npos : to - from));
        if (!part.empty()) parts.push_back(std::move(part));
        if (to == std::string::npos) break;
        from = to + 1;
    }
    return parts;
}

// The computer's keys (a run's, once).
void write_computer(std::ostringstream& out, const BenchmarkResult& r) {
    const auto line = [&](const char* key, const std::string& value) { out << key << " = " << one_line(value) << '\n'; };
    line("cpu", r.cpu);
    line("processors", std::to_string(r.processors));
    line("ram_mb", std::to_string(r.ram_mb));
    line("os", r.os);
    line("gpu", r.gpu);
    line("api", r.api);
    line("driver", r.driver);
    line("vram_mb", std::to_string(r.vram_mb));
    line("vram_budget_mb", std::to_string(r.vram_budget_mb));
    if (r.gpu_integrated) {
        line("gpu_integrated", "1");
        line("shared_mb", std::to_string(r.shared_mb));
    }
    if (!r.power.empty()) line("power", r.power);
    if (r.refresh_hz > 0) line("refresh_hz", std::to_string(r.refresh_hz));
    if (!r.cpu_vendor.empty()) {
        line("cpu_vendor", r.cpu_vendor);
        line("cpu_family", std::to_string(r.cpu_family));
        line("cpu_model", std::to_string(r.cpu_model));
        line("cpu_stepping", std::to_string(r.cpu_stepping));
    }
    if (r.gpu_vendor_id != 0) {
        line("gpu_vendor_id", std::to_string(r.gpu_vendor_id));
        line("gpu_device_id", std::to_string(r.gpu_device_id));
    }
}

// A part's keys, each with `prefix` ("" for the ordinary benchmark, "s2." for
// the full one's second part).
void write_part(std::ostringstream& out, const BenchmarkResult& r, const std::string& prefix) {
    const auto line = [&](const char* key, const std::string& value) { out << prefix << key << " = " << one_line(value) << '\n'; };
    if (!r.segment.empty()) line("segment", r.segment);
    line("width", std::to_string(r.width));
    line("height", std::to_string(r.height));
    line("window", r.window);
    line("renderer", r.renderer);
    line("preset", r.preset);
    line("aa", r.aa);
    line("hdr", r.hdr ? "1" : "0");
    line("grass", r.grass ? "1" : "0");
    line("draw_distance", std::to_string(r.draw_distance));
    line("frames", std::to_string(r.frames.frames));
    line("seconds", number(r.frames.seconds, 2));
    line("fps", number(r.frames.fps, 2));
    line("low1", number(r.frames.low1, 2));
    line("low01", number(r.frames.low01, 2));
    line("p50_ms", number(r.frames.p50, 3));
    line("p95_ms", number(r.frames.p95, 3));
    line("p99_ms", number(r.frames.p99, 3));
    line("worst_ms", number(r.frames.worst, 3));
    line("cpu_ms", number(r.cpu_ms, 3));
    line("update_ms", number(r.update_ms, 3));
    line("wait_ms", number(r.wait_ms, 3));
    line("gpu_ms", number(r.gpu_ms, 3));
    line("load_s", number(r.load_seconds, 1));
    line("background_s", number(r.background_seconds, 1));
    line("behind_frames", std::to_string(r.behind_frames));
    if (r.paused_seconds > 0.0) line("paused_s", number(r.paused_seconds, 2));
    line("peak_commit_mb", std::to_string(r.peak_commit_mb));
    line("peak_working_set_mb", std::to_string(r.peak_working_set_mb));
    line("vram_peak_mb", std::to_string(r.vram_peak_mb));
    // Format 2: the passes, the draws, the loading during the measure.
    line("gpu_timers", r.gpu_timers ? "1" : "0");
    std::string passes;
    for (const auto& pass : r.passes) passes += (passes.empty() ? "" : "; ") + pass.name + ":" + number(pass.mean_ms, 3) + ":" + number(pass.p95_ms, 3);
    line("passes", passes);
    if (!r.cpu_stages.empty()) {
        std::string stages;
        for (const auto& [name, ms] : r.cpu_stages) stages += (stages.empty() ? "" : "; ") + name + ":" + number(ms, 3);
        line("cpu_stages", stages);
    }
    line("draws", number(r.draws.draws, 1));
    line("draws_max", std::to_string(r.draws.draws_max));
    line("dispatches", number(r.draws.dispatches, 1));
    line("dispatches_max", std::to_string(r.draws.dispatches_max));
    line("loaded_textures", std::to_string(r.loading.textures));
    line("loaded_texture_mb", number(megabytes(r.loading.texture_bytes), 2));
    line("loaded_models", std::to_string(r.loading.models));
    line("loaded_model_mb", number(megabytes(r.loading.model_bytes), 2));
    line("compiled_pipelines", std::to_string(r.loading.pipelines));
    line("compiled_shaders", std::to_string(r.loading.shaders));
    line("compile_ms", number(r.loading.compile_ms, 2));
    line("compile_longest_ms", number(r.loading.compile_longest_ms, 2));
    line("loading_frames", std::to_string(r.loading.frames));
    if (!r.segment.empty()) {
        line("settle_s", number(r.settle_seconds, 1));
        line("settle_timed_out", r.settle_timed_out ? "1" : "0");
    }
    std::string notes;
    for (const auto& note : r.notes) notes += (notes.empty() ? "" : "; ") + note;
    if (!notes.empty()) line("notes", notes);
    // Other programs on the video card (gpu_busy.hpp), when read.
    if (const auto& f = r.foreign_gpu; f.measured) {
        line("foreign_gpu_mean", number(f.mean, 1));
        line("foreign_gpu_max", number(f.most, 1));
        line("foreign_gpu_seconds_over", number(f.seconds_over, 1));
        line("foreign_gpu_seconds", number(f.seconds, 1));
        line("foreign_gpu_samples", std::to_string(f.samples));
        line("foreign_gpu_threshold", number(f.threshold, 1));
        std::string programs;
        for (const auto& program : f.programs)
            programs += (programs.empty() ? "" : "; ") + program.name + ":" + number(program.percent, 1) + ":" + number(program.most, 1);
        if (!programs.empty()) line("foreign_gpu_programs", programs);
    }
}

void read_computer(const Values& v, BenchmarkResult& r) {
    r.cpu = text_of(v, "cpu");
    r.processors = static_cast<int>(real_of(v, "processors"));
    r.ram_mb = whole_of(v, "ram_mb");
    r.os = text_of(v, "os");
    r.gpu = text_of(v, "gpu");
    r.api = text_of(v, "api");
    r.driver = text_of(v, "driver");
    r.vram_mb = whole_of(v, "vram_mb");
    r.vram_budget_mb = whole_of(v, "vram_budget_mb");
    r.gpu_integrated = real_of(v, "gpu_integrated") != 0.0;
    r.shared_mb = whole_of(v, "shared_mb");
    r.power = text_of(v, "power");
    r.refresh_hz = static_cast<int>(real_of(v, "refresh_hz"));
    r.cpu_vendor = text_of(v, "cpu_vendor");
    r.cpu_family = static_cast<int>(real_of(v, "cpu_family"));
    r.cpu_model = static_cast<int>(real_of(v, "cpu_model"));
    r.cpu_stepping = static_cast<int>(real_of(v, "cpu_stepping"));
    r.gpu_vendor_id = static_cast<std::uint32_t>(whole_of(v, "gpu_vendor_id"));
    r.gpu_device_id = static_cast<std::uint32_t>(whole_of(v, "gpu_device_id"));
}

void read_part(const Values& v, const std::string& p, BenchmarkResult& r) {
    r.segment = text_of(v, p + "segment");
    r.width = static_cast<int>(real_of(v, p + "width"));
    r.height = static_cast<int>(real_of(v, p + "height"));
    r.window = text_of(v, p + "window");
    r.renderer = text_of(v, p + "renderer");
    r.preset = text_of(v, p + "preset");
    r.aa = text_of(v, p + "aa");
    r.hdr = real_of(v, p + "hdr") != 0.0;
    r.grass = real_of(v, p + "grass") != 0.0;
    r.draw_distance = static_cast<int>(real_of(v, p + "draw_distance"));
    r.frames.frames = static_cast<std::size_t>(whole_of(v, p + "frames"));
    r.frames.seconds = real_of(v, p + "seconds");
    r.frames.fps = real_of(v, p + "fps");
    r.frames.low1 = real_of(v, p + "low1");
    r.frames.low01 = real_of(v, p + "low01");
    r.frames.p50 = real_of(v, p + "p50_ms");
    r.frames.p95 = real_of(v, p + "p95_ms");
    r.frames.p99 = real_of(v, p + "p99_ms");
    r.frames.worst = real_of(v, p + "worst_ms");
    r.cpu_ms = real_of(v, p + "cpu_ms");
    r.update_ms = real_of(v, p + "update_ms");
    r.wait_ms = real_of(v, p + "wait_ms");
    r.gpu_ms = real_of(v, p + "gpu_ms");
    r.load_seconds = real_of(v, p + "load_s");
    r.background_seconds = real_of(v, p + "background_s");
    r.behind_frames = whole_of(v, p + "behind_frames");
    r.paused_seconds = real_of(v, p + "paused_s");
    r.peak_commit_mb = whole_of(v, p + "peak_commit_mb");
    r.peak_working_set_mb = whole_of(v, p + "peak_working_set_mb");
    r.vram_peak_mb = whole_of(v, p + "vram_peak_mb");
    r.gpu_timers = real_of(v, p + "gpu_timers") != 0.0;
    for (const auto& entry : split(text_of(v, p + "passes"), ';')) {
        // name:mean:p95, the name without colons.
        const auto second = entry.rfind(':');
        const auto first = second == std::string::npos || second == 0 ? std::string::npos : entry.rfind(':', second - 1);
        if (first == std::string::npos) continue;
        BenchmarkPass pass;
        pass.name = entry.substr(0, first);
        try {
            pass.mean_ms = std::stod(entry.substr(first + 1, second - first - 1));
            pass.p95_ms = std::stod(entry.substr(second + 1));
        } catch (...) {
            continue;
        }
        r.passes.push_back(std::move(pass));
    }
    r.draws.draws = real_of(v, p + "draws");
    r.draws.draws_max = whole_of(v, p + "draws_max");
    r.draws.dispatches = real_of(v, p + "dispatches");
    r.draws.dispatches_max = whole_of(v, p + "dispatches_max");
    r.loading.textures = whole_of(v, p + "loaded_textures");
    r.loading.texture_bytes = static_cast<std::uint64_t>(std::llround(real_of(v, p + "loaded_texture_mb") * 1048576.0));
    r.loading.models = whole_of(v, p + "loaded_models");
    r.loading.model_bytes = static_cast<std::uint64_t>(std::llround(real_of(v, p + "loaded_model_mb") * 1048576.0));
    r.loading.pipelines = whole_of(v, p + "compiled_pipelines");
    r.loading.shaders = whole_of(v, p + "compiled_shaders");
    r.loading.compile_ms = real_of(v, p + "compile_ms");
    r.loading.compile_longest_ms = real_of(v, p + "compile_longest_ms");
    r.loading.frames = static_cast<std::size_t>(whole_of(v, p + "loading_frames"));
    r.settle_seconds = real_of(v, p + "settle_s");
    r.settle_timed_out = real_of(v, p + "settle_timed_out") != 0.0;
    r.notes = split(text_of(v, p + "notes"), ';');
    r.cpu_stages.clear();
    for (const auto& entry : split(text_of(v, p + "cpu_stages"), ';')) {
        const auto colon = entry.rfind(':');
        if (colon == std::string::npos || colon == 0) continue;
        auto name = entry.substr(0, colon);
        name.erase(0, name.find_first_not_of(' '));
        r.cpu_stages.emplace_back(name, std::atof(entry.c_str() + colon + 1));
    }
    if (v.count(p + "foreign_gpu_mean") != 0) {
        auto& f = r.foreign_gpu;
        f.measured = true;
        f.mean = real_of(v, p + "foreign_gpu_mean");
        f.most = real_of(v, p + "foreign_gpu_max");
        f.seconds_over = real_of(v, p + "foreign_gpu_seconds_over");
        f.seconds = real_of(v, p + "foreign_gpu_seconds");
        f.samples = static_cast<int>(real_of(v, p + "foreign_gpu_samples"));
        if (v.count(p + "foreign_gpu_threshold") != 0) f.threshold = real_of(v, p + "foreign_gpu_threshold");
        for (const auto& entry : split(text_of(v, p + "foreign_gpu_programs"), ';')) {
            // name:mean:most, the name without colons.
            const auto second = entry.rfind(':');
            const auto first = second == std::string::npos || second == 0 ? std::string::npos : entry.rfind(':', second - 1);
            if (first == std::string::npos) continue;
            try {
                f.programs.push_back({.name = entry.substr(0, first),
                                      .percent = std::stod(entry.substr(first + 1, second - first - 1)),
                                      .most = std::stod(entry.substr(second + 1))});
            } catch (...) {
            }
        }
    }
}

bool write_text_file(const std::filesystem::path& file, const std::string& text) {
    std::error_code error;
    std::filesystem::create_directories(file.parent_path(), error);
    auto temporary = file;
    temporary += ".tmp";
    {
        std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
        output << text;
        if (!output) return false;
    }
    std::filesystem::rename(temporary, file, error);
    return !error;
}

[[nodiscard]] std::optional<Values> read_values(const std::filesystem::path& file) {
    std::ifstream input(file, std::ios::binary);
    if (!input) return std::nullopt;
    Values values;
    for (std::string line; std::getline(input, line);) {
        if (line.empty() || line[0] == '#') continue;
        const auto equals = line.find('=');
        if (equals == std::string::npos) continue;
        values[one_line(line.substr(0, equals))] = one_line(line.substr(equals + 1));
    }
    return values;
}

// JSON: numbers as written (NaN and the infinities as 0), strings quoted.
[[nodiscard]] std::string json_text(const std::string& text) { return core::json5::quote(text); }

void json_floats(std::string& out, const std::vector<float>& values, const bool negative_null) {
    out += '[';
    char text[32];
    for (std::size_t i = 0; i < values.size(); ++i) {
        if (i > 0) out += ',';
        const float v = values[i];
        if ((negative_null && v < 0.0f) || !std::isfinite(v)) {
            out += "null";
            continue;
        }
        std::snprintf(text, sizeof text, "%.3f", static_cast<double>(v));
        // 16.500 as 16.5: the frames' arrays are most of the file.
        std::string_view shown(text);
        if (shown.find('.') != std::string_view::npos) {
            while (shown.ends_with('0')) shown.remove_suffix(1);
            if (shown.ends_with('.')) shown.remove_suffix(1);
        }
        out += shown;
    }
    out += ']';
}

template <typename Whole> void json_wholes(std::string& out, const std::vector<Whole>& values) {
    out += '[';
    for (std::size_t i = 0; i < values.size(); ++i) {
        if (i > 0) out += ',';
        out += std::to_string(values[i]);
    }
    out += ']';
}

// A parsed JSON's member as a number, a string, a truth (absent: 0, "", false).
using core::json5::Value;
[[nodiscard]] double json_number(const Value* object, const std::string_view key) {
    const Value* v = object ? object->find(key) : nullptr;
    return v && v->is_number() && std::isfinite(v->number) ? v->number : 0.0;
}
[[nodiscard]] std::string json_string(const Value* object, const std::string_view key) {
    const Value* v = object ? object->find(key) : nullptr;
    return v && v->is_string() ? v->string : std::string{};
}
[[nodiscard]] bool json_bool(const Value* object, const std::string_view key) {
    const Value* v = object ? object->find(key) : nullptr;
    return v && ((v->is_boolean() && v->boolean) || (v->is_number() && v->number != 0.0));
}
[[nodiscard]] std::uint64_t json_whole(const Value* object, const std::string_view key) {
    return static_cast<std::uint64_t>((std::max)(json_number(object, key), 0.0));
}
[[nodiscard]] std::vector<float> json_floats_of(const Value* object, const std::string_view key, const float missing) {
    std::vector<float> out;
    const Value* v = object ? object->find(key) : nullptr;
    if (!v || !v->is_array()) return out;
    out.reserve(v->items.size());
    for (const auto& item : v->items) out.push_back(item.is_number() ? static_cast<float>(item.number) : missing);
    return out;
}
template <typename Whole> [[nodiscard]] std::vector<Whole> json_wholes_of(const Value* object, const std::string_view key) {
    std::vector<Whole> out;
    const Value* v = object ? object->find(key) : nullptr;
    if (!v || !v->is_array()) return out;
    out.reserve(v->items.size());
    for (const auto& item : v->items) out.push_back(item.is_number() ? static_cast<Whole>((std::max)(item.number, 0.0)) : Whole{});
    return out;
}

// At most `most` characters (UTF-8 kept whole), "…" where cut: a name as
// long as a computer may give it keeps the message under Discord's limit.
[[nodiscard]] std::string clipped(const std::string& text, const std::size_t most) {
    std::size_t count = 0;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if ((static_cast<unsigned char>(text[i]) & 0xC0) == 0x80) continue;
        if (count++ == most) return text.substr(0, i) + "…";
    }
    return text;
}

// The computer's lines (both messages): the names clipped.
[[nodiscard]] std::string processor_line(const BenchmarkResult& r) {
    auto line = trf("Processor: %s (%d threads) · RAM %.0f GB · %s", clipped(r.cpu, 64).c_str(), r.processors, gigabytes(r.ram_mb), clipped(r.os, 48).c_str());
    // A laptop's power: on battery Windows slows it (testers 2026-12-21).
    if (r.power == "battery") line += std::string(" · ") + tr("on battery");
    else if (r.power == "ac") line += std::string(" · ") + tr("plugged in");
    return line;
}
[[nodiscard]] std::string card_line(const BenchmarkResult& r) {
    auto name = clipped(r.gpu, 64);
    if (r.gpu_integrated) name += std::string(" (") + tr("integrated card") + ")";
    return r.driver.empty() ? trf("Video card: %s · %s", name.c_str(), clipped(r.api, 24).c_str())
                            : trf("Video card: %s · %s · driver %s", name.c_str(), clipped(r.api, 24).c_str(), clipped(r.driver, 32).c_str());
}
// The memory's line: an integrated card's own memory is no measure of its
// room (testers 2026-12-21: "video memory 1.0 of 0.1 GB"), the shared one is.
[[nodiscard]] std::string memory_line(const BenchmarkResult& r) {
    if (r.gpu_integrated)
        return r.shared_mb > 0 ? trf("Loading %.1f s · memory at most %.1f GB · video memory %.1f GB in use (integrated card: the computer's memory, up to %.1f GB of it)",
                                     r.load_seconds, gigabytes(r.peak_commit_mb), gigabytes(r.vram_peak_mb), gigabytes(r.shared_mb))
                               : trf("Loading %.1f s · memory at most %.1f GB · video memory %.1f GB in use (integrated card: the computer's memory)",
                                     r.load_seconds, gigabytes(r.peak_commit_mb), gigabytes(r.vram_peak_mb));
    return r.vram_mb > 0 ? trf("Loading %.1f s · memory at most %.1f GB · video memory %.1f of %.1f GB", r.load_seconds, gigabytes(r.peak_commit_mb),
                               gigabytes(r.vram_peak_mb), gigabytes(r.vram_mb))
                         : trf("Loading %.1f s · memory at most %.1f GB", r.load_seconds, gigabytes(r.peak_commit_mb));
}
// The machine line's computer and route keys after threads= (no spaces in
// the values).
[[nodiscard]] std::string machine_extras(const BenchmarkResult& r) {
    std::string text;
    if (r.gpu_integrated) text += " igpu=1 shared=" + std::to_string(r.shared_mb);
    if (!r.power.empty()) text += " power=" + r.power;
    if (!r.route_version.empty()) text += " route=" + r.route_version;
    return text;
}
// The message of a run measured out of focus too long (focus_unfit): what
// happened and what to do, no numbers and no line for a program.
[[nodiscard]] std::string focus_unfit_message(const BenchmarkRun& run, const std::string& heading) {
    std::string text = heading + '\n';
    text += focus_unfit_text(run) + '\n';
    text += tr("Restart the measure and do not switch to other windows until it ends.");
    return text;
}

// Characters as Discord counts them (UTF-8's lead bytes).
[[nodiscard]] std::size_t characters(const std::string& text) {
    return static_cast<std::size_t>(std::count_if(text.begin(), text.end(), [](const char c) { return (static_cast<unsigned char>(c) & 0xC0) != 0x80; }));
}

[[nodiscard]] std::string lower_api(std::string api) {
    std::transform(api.begin(), api.end(), api.begin(), [](const unsigned char c) { return static_cast<char>(std::tolower(c)); });
    std::replace(api.begin(), api.end(), ' ', '-');
    return api;
}

} // namespace

std::span<const BenchmarkScene> benchmark_scenes() { return scenes; }

const BenchmarkScene* benchmark_scene(const std::string_view key) {
    for (const auto& scene : scenes)
        if (key == scene.key) return &scene;
    return nullptr;
}

DebugView benchmark_view(const BenchmarkScene& scene, const std::string& root, const bool experimental, const bool full) {
    DebugView view;
    view.root = root;
    view.mode = "route";
    view.content = std::string("ROUTES/") + scene.route;
    view.tile_x = scene.tile_x;
    view.tile_z = scene.tile_z;
    view.x = scene.x;
    view.y = scene.y;
    view.z = scene.z;
    view.target_x = scene.target_x;
    view.target_y = scene.target_y;
    view.target_z = scene.target_z;
    view.yaw = scene.yaw;
    view.pitch = scene.pitch;
    view.distance = 100.0f;
    view.fly = true;
    view.time_of_day = scene.time_of_day;
    view.season = scene.season;
    view.weather = scene.weather;
    view.experimental = experimental;
    if (full && scene.full_start_seconds > 0) {
        // Further on along the flight (the free camera flies level, ahead by
        // its yaw: -sin, -cos), into the next tile when it crosses one.
        const double ahead = static_cast<double>(scene.speed) * scene.full_start_seconds;
        const double dx = -std::sin(static_cast<double>(scene.yaw)) * ahead;
        const double dz = -std::cos(static_cast<double>(scene.yaw)) * ahead;
        view.x += dx;
        view.z += dz;
        view.target_x += dx;
        view.target_z += dz;
        constexpr double tile = 2048.0, half = tile / 2.0;
        while (view.x < -half) view.x += tile, view.target_x += tile, --view.tile_x;
        while (view.x > half) view.x -= tile, view.target_x -= tile, ++view.tile_x;
        while (view.z < -half) view.z += tile, view.target_z += tile, --view.tile_z;
        while (view.z > half) view.z -= tile, view.target_z -= tile, ++view.tile_z;
    }
    return view;
}

std::vector<BenchmarkSegmentPlan> full_benchmark_plan(const bool new_renderer_possible) {
    std::vector<BenchmarkSegmentPlan> plan{{"rts", false, -1}};
    if (new_renderer_possible) {
        for (int i = 0; i < graphics_preset_count; ++i) plan.push_back({new_segment_keys[i], true, i});
    }
    return plan;
}

GraphicsSettings full_benchmark_settings(const BenchmarkSegmentPlan& part, const GraphicsSettings& player) {
    GraphicsSettings s; // the game's defaults
    if (part.preset >= 0 && part.preset < graphics_preset_count) apply_graphics_preset(s, static_cast<GraphicsPreset>(part.preset));
    s.experimental = part.new_renderer;
    // The same on every computer: MSAA 4x, HDR (the new renderer's tone
    // curve), no temporal AA (and so no TAAU, no DLSS), no HDR output.
    s.msaa = 4;
    s.hdr = true;
    s.hdr_output = false;
    s.effects.temporal_aa = false;
    // The textures as the player's game loads them (applied as they load:
    // switched here, everything would load again).
    s.texture_size = player.texture_size;
    // The platforms empty and the side mirrors off, as in the runs before
    // there were any: the results compare.
    s.platform_people = 0;
    s.side_mirrors = 0;
    s.compress_textures = player.compress_textures;
    s.smooth_train_textures = player.smooth_train_textures;
    return s;
}

std::vector<AbPartPlan> ab_benchmark_plan(const bool msaa_part) {
    std::vector<AbPartPlan> plan;
    for (const auto& part : ab_parts)
        if (msaa_part || part.change != AbChange::no_msaa) plan.push_back(part);
    return plan;
}

std::vector<AbPartPlan> ab_study_plan() { return {std::begin(ab_study_parts), std::end(ab_study_parts)}; }

const AbPartPlan* ab_part(const std::string_view key) {
    for (const auto& part : ab_parts)
        if (key == part.key) return &part;
    for (const auto& part : ab_study_parts)
        if (key == part.key) return &part;
    return nullptr;
}

GraphicsSettings ab_benchmark_settings(const AbPartPlan& part, const GraphicsSettings& player) {
    auto s = full_benchmark_settings({"new-high", true, static_cast<int>(GraphicsPreset::high)}, player);
    switch (part.change) {
    case AbChange::no_grass: s.grass = false; break;
    case AbChange::no_msaa: s.msaa = 1; break;
    case AbChange::flat_pixels: s.effects.material_view = 1; break; // "base colour": the models' pixels return it after the alpha test
    case AbChange::no_shadows:
        s.effects.shadows = false;
        s.effects.cab_shadows = false;
        s.effects.lamp_shadows = 0;
        s.cloud_shadows = false;
        break;
    case AbChange::no_gtao:
    case AbChange::no_gtao_no_prepass: s.effects.ambient_occlusion = false; break;
    case AbChange::none:
    case AbChange::no_textures:
    case AbChange::no_prepass:
    case AbChange::render_height:
    case AbChange::cutouts_opaque:
    case AbChange::early_alpha:
    case AbChange::cutout_prepass: break; // the window's (benchmark overrides, the render size)
    }
    return s;
}

int ab_benchmark_minutes(const int seconds, const std::size_t parts) {
    // A part: its measure and a wait of about 6 s; two loadings (the second
    // start's, without MSAA) of about a minute, a warm-up lap in each.
    const double total = static_cast<double>(parts + 2) * (seconds + 6.0) + 120.0;
    return (std::max)(1, static_cast<int>(std::lround(total / 60.0)));
}

int full_benchmark_minutes(const int seconds, const std::size_t parts) {
    // A part: its measure and a wait of about 8 s; the loading about a minute.
    const double total = static_cast<double>(parts) * (seconds + 8.0) + 60.0;
    return (std::max)(1, static_cast<int>(std::lround(total / 60.0)));
}

FrameSummary summarise_frames(std::vector<float> frame_ms) {
    FrameSummary summary;
    std::erase_if(frame_ms, [](const float ms) { return !(ms > 0.0f); });
    if (frame_ms.empty()) return summary;
    summary.frames = frame_ms.size();
    summary.seconds = std::accumulate(frame_ms.begin(), frame_ms.end(), 0.0) / 1000.0;
    summary.fps = static_cast<double>(summary.frames) / summary.seconds;
    std::sort(frame_ms.begin(), frame_ms.end());
    const auto n = frame_ms.size();
    // A quantile by the nearest rank.
    const auto at = [&](const double q) {
        const auto rank = static_cast<std::size_t>(q * static_cast<double>(n));
        return static_cast<double>(frame_ms[(std::min)(rank, n - 1)]);
    };
    summary.p50 = at(0.50);
    summary.p95 = at(0.95);
    summary.p99 = at(0.99);
    summary.worst = frame_ms.back();
    // The slowest share's mean time, as FPS.
    const auto low = [&](const std::size_t count) {
        const auto first = frame_ms.end() - static_cast<std::ptrdiff_t>((std::max)(count, std::size_t{1}));
        const double mean = std::accumulate(first, frame_ms.end(), 0.0) / static_cast<double>(frame_ms.end() - first);
        return mean > 0.0 ? 1000.0 / mean : 0.0;
    };
    summary.low1 = low(n / 100);
    summary.low01 = low(n / 1000);
    return summary;
}

std::filesystem::path benchmark_sibling(const std::filesystem::path& text_file, const std::string_view suffix) {
    auto stem = text_file.stem().u8string();
    const std::u8string tail(suffix.begin(), suffix.end());
    return text_file.parent_path() / std::filesystem::path(stem + tail);
}

bool write_benchmark(const std::filesystem::path& file, const BenchmarkResult& r) {
    std::ostringstream out;
    out << "# openRTS benchmark (docs/benchmark.md)\n";
    out << "format = " << r.format << '\n';
    out << "kind = normal\n";
    out << "scene = " << one_line(r.scene) << '\n';
    out << "version = " << one_line(r.version) << '\n';
    out << "date = " << one_line(r.date) << '\n';
    if (!r.route_version.empty()) out << "route_version = " << one_line(r.route_version) << '\n';
    write_computer(out, r);
    write_part(out, r, "");
    return write_text_file(file, out.str());
}

bool write_benchmark(const std::filesystem::path& file, const BenchmarkRun& run) {
    if (run.segments.empty()) return false;
    if (!run.full) return write_benchmark(file, run.segments.front());
    const auto& first = run.segments.front();
    std::ostringstream out;
    out << (run.ab ? "# openRTS A/B run (docs/benchmark.md): the parts' keys after s1., s2. ...\n"
                   : "# openRTS full benchmark (docs/benchmark.md): the parts' keys after s1., s2. ...\n");
    out << "format = " << first.format << '\n';
    out << (run.ab ? "kind = ab\n" : "kind = full\n");
    out << "scene = " << one_line(first.scene) << '\n';
    out << "version = " << one_line(first.version) << '\n';
    out << "date = " << one_line(first.date) << '\n';
    if (!first.route_version.empty()) out << "route_version = " << one_line(first.route_version) << '\n';
    out << "measure_s = " << run.seconds << '\n';
    if (run.interrupted) out << "interrupted = 1\nplanned = " << run.planned << '\n';
    write_computer(out, first);
    out << "segments = " << run.segments.size() << '\n';
    for (std::size_t i = 0; i < run.segments.size(); ++i) write_part(out, run.segments[i], "s" + std::to_string(i + 1) + ".");
    return write_text_file(file, out.str());
}

std::optional<BenchmarkRun> read_benchmark_summary(const std::filesystem::path& file) {
    const auto values = read_values(file);
    if (!values || !values->contains("scene")) return std::nullopt;
    const auto& v = *values;
    BenchmarkResult base;
    base.format = static_cast<int>(real_of(v, "format"));
    base.scene = text_of(v, "scene");
    base.version = text_of(v, "version");
    base.date = text_of(v, "date");
    base.route_version = text_of(v, "route_version");
    read_computer(v, base);
    BenchmarkRun run;
    if (text_of(v, "kind") == "full" || text_of(v, "kind") == "ab") {
        run.full = true;
        run.ab = text_of(v, "kind") == "ab";
        run.seconds = static_cast<int>(real_of(v, "measure_s"));
        run.interrupted = whole_of(v, "interrupted") != 0;
        run.planned = static_cast<int>((std::min)(whole_of(v, "planned"), std::uint64_t{64}));
        const auto count = (std::min)(whole_of(v, "segments"), std::uint64_t{64});
        for (std::uint64_t i = 1; i <= count; ++i) {
            auto part = base;
            read_part(v, "s" + std::to_string(i) + ".", part);
            run.segments.push_back(std::move(part));
        }
        if (run.segments.empty()) return std::nullopt;
        return run;
    }
    if (!v.contains("fps")) return std::nullopt;
    read_part(v, "", base);
    run.seconds = static_cast<int>(std::lround(base.frames.seconds));
    run.segments.push_back(std::move(base));
    return run;
}

std::optional<BenchmarkResult> read_benchmark(const std::filesystem::path& file) {
    auto run = read_benchmark_summary(file);
    if (!run || run->full) return std::nullopt;
    return std::move(run->segments.front());
}

std::string benchmark_json(const BenchmarkRun& run) {
    std::string out;
    if (run.segments.empty()) return "{}";
    const auto& first = run.segments.front();
    const auto field = [&](const char* key, const std::string& value) { out += json_text(key) + ":" + value; };
    const auto str = [&](const std::string& text) { return json_text(text); };
    out += "{\n";
    field("format", str(std::string(benchmark_json_format)));
    out += ",\n";
    field("kind", str(run.ab ? "ab" : run.full ? "full" : "normal"));
    out += ",\n";
    field("scene", str(first.scene));
    out += ",\n";
    field("version", str(first.version));
    out += ",\n";
    field("date", str(first.date));
    out += ",\n";
    if (!first.route_version.empty()) {
        field("route_version", str(first.route_version));
        out += ",\n";
    }
    field("measure_s", std::to_string(run.seconds));
    out += ",\n";
    if (run.interrupted) {
        field("interrupted", "true");
        out += ",\n";
        field("planned", std::to_string(run.planned));
        out += ",\n";
    }
    field("computer", "{" + str("cpu") + ":" + str(first.cpu) + "," + str("processors") + ":" + std::to_string(first.processors) + "," +
                          str("ram_mb") + ":" + std::to_string(first.ram_mb) + "," + str("os") + ":" + str(first.os) + "," + str("gpu") + ":" +
                          str(first.gpu) + "," + str("api") + ":" + str(first.api) + "," + str("driver") + ":" + str(first.driver) + "," +
                          str("vram_mb") + ":" + std::to_string(first.vram_mb) + "," + str("vram_budget_mb") + ":" +
                          std::to_string(first.vram_budget_mb) +
                          (first.gpu_integrated ? "," + str("integrated") + ":true," + str("shared_mb") + ":" + std::to_string(first.shared_mb)
                                                : std::string()) +
                          (first.power.empty() ? std::string() : "," + str("power") + ":" + str(first.power)) +
                          (first.refresh_hz > 0 ? "," + str("refresh_hz") + ":" + std::to_string(first.refresh_hz) : std::string()) +
                          (first.cpu_vendor.empty() ? std::string()
                                                    : "," + str("cpu_vendor") + ":" + str(first.cpu_vendor) + "," + str("cpu_family") + ":" +
                                                          std::to_string(first.cpu_family) + "," + str("cpu_model") + ":" +
                                                          std::to_string(first.cpu_model) + "," + str("cpu_stepping") + ":" +
                                                          std::to_string(first.cpu_stepping)) +
                          (first.gpu_vendor_id == 0 ? std::string()
                                                    : "," + str("gpu_vendor_id") + ":" + std::to_string(first.gpu_vendor_id) + "," +
                                                          str("gpu_device_id") + ":" + std::to_string(first.gpu_device_id)) +
                          "}");
    out += ",\n";
    out += str("segments") + ":[";
    for (std::size_t s = 0; s < run.segments.size(); ++s) {
        const auto& r = run.segments[s];
        out += s == 0 ? "\n{" : ",\n{";
        out += str("segment") + ":" + str(r.segment) + ",\n";
        out += str("settings") + ":{" + str("width") + ":" + std::to_string(r.width) + "," + str("height") + ":" + std::to_string(r.height) + "," +
               str("window") + ":" + str(r.window) + "," + str("renderer") + ":" + str(r.renderer) + "," + str("preset") + ":" + str(r.preset) +
               "," + str("aa") + ":" + str(r.aa) + "," + str("hdr") + ":" + (r.hdr ? "true" : "false") + "," + str("grass") + ":" +
               (r.grass ? "true" : "false") + "," + str("draw_distance") + ":" + std::to_string(r.draw_distance) + "},\n";
        out += str("settle") + ":{" + str("seconds") + ":" + number(r.settle_seconds, 2) + "," + str("timed_out") + ":" +
               (r.settle_timed_out ? "true" : "false") + "},\n";
        out += str("notes") + ":[";
        for (std::size_t i = 0; i < r.notes.size(); ++i) out += (i ? "," : "") + str(r.notes[i]);
        out += "],\n";
        // Other programs on the video card (gpu_busy.hpp): on this computer
        // only (benchmark_upload_json leaves it out, the names with it).
        if (const auto& f = r.foreign_gpu; f.measured) {
            out += str("foreign_gpu") + ":{" + str("threshold") + ":" + number(f.threshold, 1) + "," + str("samples") + ":" +
                   std::to_string(f.samples) + "," + str("seconds") + ":" + number(f.seconds, 2) + "," + str("mean") + ":" + number(f.mean, 2) +
                   "," + str("max") + ":" + number(f.most, 2) + "," + str("seconds_over") + ":" + number(f.seconds_over, 2) + "," +
                   str("programs") + ":[";
            for (std::size_t i = 0; i < f.programs.size(); ++i)
                out += (i ? "," : "") + std::string("{") + str("name") + ":" + str(f.programs[i].name) + "," + str("mean") + ":" +
                       number(f.programs[i].percent, 2) + "," + str("max") + ":" + number(f.programs[i].most, 2) + "}";
            out += "]},\n";
        }
        // The CPU's frame by its stages (each one's mean, ms).
        if (!r.cpu_stages.empty()) {
            out += str("cpu_stages") + ":{";
            for (std::size_t i = 0; i < r.cpu_stages.size(); ++i)
                out += (i ? "," : "") + str(r.cpu_stages[i].first) + ":" + number(r.cpu_stages[i].second, 3);
            out += "},\n";
        }
        // The study's fragments per pixel: on this computer only too.
        if (!r.fragments.empty()) {
            out += str("fragments") + ":{";
            for (std::size_t i = 0; i < r.fragments.size(); ++i)
                out += (i ? "," : "") + str(r.fragments[i].first) + ":" + number(r.fragments[i].second, 3);
            out += "},\n";
        }
        out += str("summary") + ":{" + str("frames") + ":" + std::to_string(r.frames.frames) + "," + str("seconds") + ":" +
               number(r.frames.seconds, 3) + "," + str("fps") + ":" + number(r.frames.fps, 3) + "," + str("low1") + ":" + number(r.frames.low1, 3) +
               "," + str("low01") + ":" + number(r.frames.low01, 3) + "," + str("p50_ms") + ":" + number(r.frames.p50, 3) + "," + str("p95_ms") +
               ":" + number(r.frames.p95, 3) + "," + str("p99_ms") + ":" + number(r.frames.p99, 3) + "," + str("worst_ms") + ":" +
               number(r.frames.worst, 3) + "," + str("cpu_ms") + ":" + number(r.cpu_ms, 3) + "," + str("update_ms") + ":" + number(r.update_ms, 3) +
               "," + str("wait_ms") + ":" + number(r.wait_ms, 3) + "," + str("gpu_ms") + ":" + number(r.gpu_ms, 3) + "," + str("load_s") + ":" +
               number(r.load_seconds, 2) + "," + str("background_s") + ":" + number(r.background_seconds, 2) + "," +
               (r.paused_seconds > 0.0 ? str("paused_s") + ":" + number(r.paused_seconds, 2) + "," : std::string()) + str("peak_commit_mb") + ":" +
               std::to_string(r.peak_commit_mb) + "," + str("peak_working_set_mb") + ":" + std::to_string(r.peak_working_set_mb) + "," +
               str("vram_peak_mb") + ":" + std::to_string(r.vram_peak_mb) + "},\n";
        out += str("gpu_timers") + ":" + (r.gpu_timers ? "true" : "false") + ",\n";
        out += str("passes") + ":[";
        for (std::size_t i = 0; i < r.passes.size(); ++i) {
            const auto& pass = r.passes[i];
            out += (i ? "," : "") + std::string("{") + str("name") + ":" + str(pass.name) + "," + str("key") + ":" +
                   str(benchmark_pass_key(pass.name)) + "," + str("mean_ms") + ":" + number(pass.mean_ms, 3) + "," + str("p95_ms") + ":" +
                   number(pass.p95_ms, 3) + "}";
        }
        out += "],\n";
        out += str("draws") + ":{" + str("draws") + ":" + number(r.draws.draws, 2) + "," + str("draws_max") + ":" +
               std::to_string(r.draws.draws_max) + "," + str("dispatches") + ":" + number(r.draws.dispatches, 2) + "," + str("dispatches_max") +
               ":" + std::to_string(r.draws.dispatches_max) + "},\n";
        out += str("loading") + ":{" + str("textures") + ":" + std::to_string(r.loading.textures) + "," + str("texture_bytes") + ":" +
               std::to_string(r.loading.texture_bytes) + "," + str("models") + ":" + std::to_string(r.loading.models) + "," + str("model_bytes") +
               ":" + std::to_string(r.loading.model_bytes) + "," + str("pipelines") + ":" + std::to_string(r.loading.pipelines) + "," +
               str("shaders") + ":" + std::to_string(r.loading.shaders) + "," + str("compile_ms") + ":" + number(r.loading.compile_ms, 3) + "," +
               str("compile_longest_ms") + ":" + number(r.loading.compile_longest_ms, 3) + "," + str("frames") + ":" +
               std::to_string(r.loading.frames) + "},\n";
        out += str("frames") + ":{\n" + str("frame_ms") + ":";
        json_floats(out, r.series.frame_ms, false);
        out += ",\n" + str("cpu_ms") + ":";
        json_floats(out, r.series.cpu_ms, false);
        out += ",\n" + str("gpu_ms") + ":";
        json_floats(out, r.series.gpu_ms, true);
        out += ",\n" + str("draws") + ":";
        json_wholes(out, r.series.draws);
        out += ",\n" + str("dispatches") + ":";
        json_wholes(out, r.series.dispatches);
        out += ",\n" + str("loading_frames") + ":";
        json_wholes(out, r.series.loading_frames);
        out += ",\n" + str("behind_frames") + ":";
        json_wholes(out, r.series.behind_frames);
        out += "\n}}";
    }
    out += "\n]\n}\n";
    return out;
}

std::optional<BenchmarkRun> parse_benchmark_json(const std::string_view text) {
    const auto parsed = core::json5::parse(text);
    if (!parsed.ok() || !parsed.value->is_object()) return std::nullopt;
    const Value& root = *parsed.value;
    if (json_string(&root, "format") != benchmark_json_format) return std::nullopt;
    BenchmarkRun run;
    run.ab = json_string(&root, "kind") == "ab";
    run.full = run.ab || json_string(&root, "kind") == "full";
    run.seconds = static_cast<int>(json_number(&root, "measure_s"));
    run.interrupted = json_bool(&root, "interrupted");
    run.planned = static_cast<int>(std::clamp(json_number(&root, "planned"), 0.0, 64.0));
    BenchmarkResult base;
    base.format = 2;
    base.scene = json_string(&root, "scene");
    base.version = json_string(&root, "version");
    base.date = json_string(&root, "date");
    base.route_version = json_string(&root, "route_version");
    if (const Value* c = root.find("computer")) {
        base.cpu = json_string(c, "cpu");
        base.processors = static_cast<int>(json_number(c, "processors"));
        base.ram_mb = json_whole(c, "ram_mb");
        base.os = json_string(c, "os");
        base.gpu = json_string(c, "gpu");
        base.api = json_string(c, "api");
        base.driver = json_string(c, "driver");
        base.vram_mb = json_whole(c, "vram_mb");
        base.vram_budget_mb = json_whole(c, "vram_budget_mb");
        base.gpu_integrated = json_bool(c, "integrated");
        base.shared_mb = json_whole(c, "shared_mb");
        base.power = json_string(c, "power");
        base.refresh_hz = static_cast<int>(json_whole(c, "refresh_hz"));
        base.cpu_vendor = json_string(c, "cpu_vendor");
        base.cpu_family = static_cast<int>(json_whole(c, "cpu_family"));
        base.cpu_model = static_cast<int>(json_whole(c, "cpu_model"));
        base.cpu_stepping = static_cast<int>(json_whole(c, "cpu_stepping"));
        base.gpu_vendor_id = static_cast<std::uint32_t>(json_whole(c, "gpu_vendor_id"));
        base.gpu_device_id = static_cast<std::uint32_t>(json_whole(c, "gpu_device_id"));
    }
    const Value* segments = root.find("segments");
    if (!segments || !segments->is_array()) return std::nullopt;
    for (const auto& s : segments->items) {
        if (!s.is_object()) continue;
        auto r = base;
        r.segment = json_string(&s, "segment");
        const Value* settings = s.find("settings");
        r.width = static_cast<int>(json_number(settings, "width"));
        r.height = static_cast<int>(json_number(settings, "height"));
        r.window = json_string(settings, "window");
        r.renderer = json_string(settings, "renderer");
        r.preset = json_string(settings, "preset");
        r.aa = json_string(settings, "aa");
        r.hdr = json_bool(settings, "hdr");
        r.grass = json_bool(settings, "grass");
        r.draw_distance = static_cast<int>(json_number(settings, "draw_distance"));
        const Value* settle = s.find("settle");
        r.settle_seconds = json_number(settle, "seconds");
        r.settle_timed_out = json_bool(settle, "timed_out");
        if (const Value* notes = s.find("notes"); notes && notes->is_array())
            for (const auto& note : notes->items)
                if (note.is_string()) r.notes.push_back(note.string);
        if (const Value* f = s.find("foreign_gpu"); f && f->is_object()) {
            auto& load = r.foreign_gpu;
            load.measured = true;
            load.threshold = json_number(f, "threshold");
            load.samples = static_cast<int>(json_number(f, "samples"));
            load.seconds = json_number(f, "seconds");
            load.mean = json_number(f, "mean");
            load.most = json_number(f, "max");
            load.seconds_over = json_number(f, "seconds_over");
            if (const Value* programs = f->find("programs"); programs && programs->is_array())
                for (const auto& p : programs->items)
                    if (p.is_object())
                        load.programs.push_back({.name = json_string(&p, "name"), .percent = json_number(&p, "mean"), .most = json_number(&p, "max")});
        }
        if (const Value* stages = s.find("cpu_stages"); stages && stages->is_object())
            for (const auto& [name, value] : stages->members)
                if (value.is_number()) r.cpu_stages.emplace_back(name, value.number);
        if (const Value* f = s.find("fragments"); f && f->is_object())
            for (const auto& [name, value] : f->members)
                if (value.is_number()) r.fragments.emplace_back(name, value.number);
        const Value* summary = s.find("summary");
        r.frames.frames = static_cast<std::size_t>(json_whole(summary, "frames"));
        r.frames.seconds = json_number(summary, "seconds");
        r.frames.fps = json_number(summary, "fps");
        r.frames.low1 = json_number(summary, "low1");
        r.frames.low01 = json_number(summary, "low01");
        r.frames.p50 = json_number(summary, "p50_ms");
        r.frames.p95 = json_number(summary, "p95_ms");
        r.frames.p99 = json_number(summary, "p99_ms");
        r.frames.worst = json_number(summary, "worst_ms");
        r.cpu_ms = json_number(summary, "cpu_ms");
        r.update_ms = json_number(summary, "update_ms");
        r.wait_ms = json_number(summary, "wait_ms");
        r.gpu_ms = json_number(summary, "gpu_ms");
        r.load_seconds = json_number(summary, "load_s");
        r.background_seconds = json_number(summary, "background_s");
        r.paused_seconds = json_number(summary, "paused_s");
        r.peak_commit_mb = json_whole(summary, "peak_commit_mb");
        r.peak_working_set_mb = json_whole(summary, "peak_working_set_mb");
        r.vram_peak_mb = json_whole(summary, "vram_peak_mb");
        r.gpu_timers = json_bool(&s, "gpu_timers");
        if (const Value* passes = s.find("passes"); passes && passes->is_array()) {
            for (const auto& p : passes->items) {
                if (!p.is_object()) continue;
                r.passes.push_back({.name = json_string(&p, "name"), .mean_ms = json_number(&p, "mean_ms"), .p95_ms = json_number(&p, "p95_ms")});
            }
        }
        const Value* draws = s.find("draws");
        r.draws.draws = json_number(draws, "draws");
        r.draws.draws_max = json_whole(draws, "draws_max");
        r.draws.dispatches = json_number(draws, "dispatches");
        r.draws.dispatches_max = json_whole(draws, "dispatches_max");
        const Value* loading = s.find("loading");
        r.loading.textures = json_whole(loading, "textures");
        r.loading.texture_bytes = json_whole(loading, "texture_bytes");
        r.loading.models = json_whole(loading, "models");
        r.loading.model_bytes = json_whole(loading, "model_bytes");
        r.loading.pipelines = json_whole(loading, "pipelines");
        r.loading.shaders = json_whole(loading, "shaders");
        r.loading.compile_ms = json_number(loading, "compile_ms");
        r.loading.compile_longest_ms = json_number(loading, "compile_longest_ms");
        r.loading.frames = static_cast<std::size_t>(json_whole(loading, "frames"));
        const Value* frames = s.find("frames");
        r.series.frame_ms = json_floats_of(frames, "frame_ms", 0.0f);
        r.series.cpu_ms = json_floats_of(frames, "cpu_ms", 0.0f);
        r.series.gpu_ms = json_floats_of(frames, "gpu_ms", -1.0f);
        r.series.draws = json_wholes_of<std::uint32_t>(frames, "draws");
        r.series.dispatches = json_wholes_of<std::uint32_t>(frames, "dispatches");
        r.series.loading_frames = json_wholes_of<std::size_t>(frames, "loading_frames");
        r.series.behind_frames = json_wholes_of<std::size_t>(frames, "behind_frames");
        r.behind_frames = r.series.behind_frames.size();
        run.segments.push_back(std::move(r));
    }
    if (run.segments.empty()) return std::nullopt;
    return run;
}

bool write_benchmark_json(const std::filesystem::path& file, const BenchmarkRun& run) { return write_text_file(file, benchmark_json(run)); }

std::optional<BenchmarkRun> read_benchmark_json(const std::filesystem::path& file) {
    std::ifstream input(file, std::ios::binary);
    if (!input) return std::nullopt;
    const std::string text((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    return parse_benchmark_json(text);
}

bool write_benchmark_csv(const std::filesystem::path& file, const BenchmarkRun& run) {
    std::string out = "segment,frame,t_s,frame_ms,cpu_ms,gpu_ms,draws,dispatches,loading,focused\n";
    char line[256];
    for (const auto& r : run.segments) {
        const auto& s = r.series;
        const std::string segment = r.segment.empty() ? std::string("normal") : r.segment;
        std::set<std::size_t> loading(s.loading_frames.begin(), s.loading_frames.end());
        std::set<std::size_t> behind(s.behind_frames.begin(), s.behind_frames.end());
        double t = 0.0;
        for (std::size_t i = 0; i < s.frame_ms.size(); ++i) {
            t += s.frame_ms[i] / 1000.0;
            const double cpu = i < s.cpu_ms.size() ? s.cpu_ms[i] : 0.0;
            const double gpu = i < s.gpu_ms.size() ? s.gpu_ms[i] : -1.0;
            char gpu_text[32] = "";
            if (gpu >= 0.0) std::snprintf(gpu_text, sizeof gpu_text, "%.3f", gpu);
            std::snprintf(line, sizeof line, "%s,%zu,%.4f,%.3f,%.3f,%s,%u,%u,%d,%d\n", segment.c_str(), i, t, static_cast<double>(s.frame_ms[i]), cpu,
                          gpu_text, i < s.draws.size() ? s.draws[i] : 0u, i < s.dispatches.size() ? s.dispatches[i] : 0u,
                          loading.contains(i) ? 1 : 0, behind.contains(i) ? 0 : 1);
            out += line;
        }
    }
    return write_text_file(file, out);
}

bool write_benchmark_files(const std::filesystem::path& text_file, const BenchmarkRun& run) {
    bool ok = write_benchmark(text_file, run);
    ok = write_benchmark_json(benchmark_sibling(text_file, ".json"), run) && ok;
    ok = write_benchmark_csv(benchmark_sibling(text_file, "-frames.csv"), run) && ok;
    return ok;
}

std::filesystem::path benchmark_folder() { return user_data_directory() / "benchmarks"; }

std::vector<std::filesystem::path> benchmark_files() {
    std::vector<std::filesystem::path> files;
    std::error_code error;
    for (const auto& entry : std::filesystem::directory_iterator(benchmark_folder(), error)) {
        const auto name = entry.path().filename().string();
        if (entry.is_regular_file(error) && name.starts_with("bench-") && name.ends_with(".txt")) files.push_back(entry.path());
    }
    // The name holds the time: the newest last by name.
    std::sort(files.begin(), files.end(), [](const auto& a, const auto& b) { return a.filename() > b.filename(); });
    return files;
}

std::filesystem::path new_benchmark_file(const bool full, const bool ab) {
    const std::time_t now = std::time(nullptr);
    std::tm local{};
#ifdef _WIN32
    localtime_s(&local, &now);
#else
    localtime_r(&now, &local);
#endif
    char name[64];
    std::strftime(name, sizeof name, ab ? "bench-%Y%m%d-%H%M%S-ab.txt" : full ? "bench-%Y%m%d-%H%M%S-full.txt" : "bench-%Y%m%d-%H%M%S.txt", &local);
    return benchmark_folder() / name;
}

BenchmarkBound benchmark_bound(const BenchmarkResult& r) {
    if (r.frames.fps <= 0.0) return BenchmarkBound::unknown;
    // The GPU's own time, when its timers ran: the longer of the two.
    if (r.gpu_ms > 0.0) return r.gpu_ms >= r.cpu_ms ? BenchmarkBound::gpu : BenchmarkBound::cpu;
    // Else the CPU waiting for the window's image a good part of the frame.
    const double frame = 1000.0 / r.frames.fps;
    return r.wait_ms > 0.25 * frame ? BenchmarkBound::gpu : BenchmarkBound::cpu;
}

std::string benchmark_pass_key(const std::string_view name) {
    std::string key;
    for (const char c : name) {
        const auto u = static_cast<unsigned char>(c);
        if (std::isalnum(u)) {
            key += static_cast<char>(std::tolower(u));
        } else if (c == '\'') {
            continue;
        } else if (!key.empty() && key.back() != '_') {
            key += '_';
        }
    }
    while (!key.empty() && key.back() == '_') key.pop_back();
    return key;
}

bool benchmark_pass_is_group(const std::string_view name) { return name.starts_with(group_prefix); }

const BenchmarkPass* benchmark_main_pass(const BenchmarkResult& r) {
    for (const auto& pass : r.passes)
        if (pass.name == "main pass") return &pass;
    return nullptr;
}

std::vector<const BenchmarkPass*> benchmark_main_groups(const BenchmarkResult& r) {
    std::vector<const BenchmarkPass*> groups;
    for (const auto& pass : r.passes)
        if (benchmark_pass_is_group(pass.name)) groups.push_back(&pass);
    std::stable_sort(groups.begin(), groups.end(), [](const auto* a, const auto* b) { return a->mean_ms > b->mean_ms; });
    return groups;
}

std::vector<const BenchmarkPass*> benchmark_top_passes(const BenchmarkResult& r, const std::size_t most) {
    std::vector<const BenchmarkPass*> top;
    for (const auto& pass : r.passes) {
        if (top.size() >= most) break;
        if (!benchmark_pass_is_group(pass.name)) top.push_back(&pass);
    }
    return top;
}

std::string benchmark_group_shown(const std::string_view name) {
    const std::string bare(benchmark_pass_is_group(name) ? name.substr(group_prefix.size()) : name);
    return tr(bare.c_str());
}

std::string benchmark_segment_label(const BenchmarkResult& r) {
    if (const char* ab = ab_label(r.segment, false)) return tr(ab);
    if (r.renderer != "new") return tr("The RTS renderer");
    if (const char* name = preset_name_of(r.preset)) return trf("The new renderer, preset \"%s\"", name);
    return tr("The new renderer");
}

std::string benchmark_segment_short(const BenchmarkResult& r) {
    if (const char* ab = ab_label(r.segment, true)) return tr(ab);
    if (r.renderer != "new") return tr("RTS renderer");
    if (const char* name = preset_name_of(r.preset)) return trf("new renderer, %s", name);
    return tr("new renderer");
}

std::string benchmark_discord_text(const BenchmarkResult& r, const std::string_view site_url) {
    const auto* scene = benchmark_scene(r.scene);
    const std::string scene_name = scene ? tr(scene->name) : r.scene;
    if (focus_unfit(r)) {
        BenchmarkRun run;
        run.segments.push_back(r);
        return focus_unfit_message(run, trf("**openRTS %s · benchmark \"%s\"**", r.version.c_str(), scene_name.c_str()));
    }
    std::string text;
    const auto add = [&](const std::string& line) { text += line + '\n'; };
    add(trf("**openRTS %s · benchmark \"%s\"**", r.version.c_str(), scene_name.c_str()));
    add(trf("FPS **%.0f** · 1%% low **%.0f** · 0.1%% low **%.0f** (%.0f s, %llu frames)", r.frames.fps, r.frames.low1, r.frames.low01,
            r.frames.seconds, static_cast<unsigned long long>(r.frames.frames)));
    add(trf("Frame: median %.1f ms · P95 %.1f · P99 %.1f · worst %.1f", r.frames.p50, r.frames.p95, r.frames.p99, r.frames.worst));
    std::string times = r.gpu_ms > 0.0 ? trf("Frame time: processor %.1f ms (the scene's update %.1f) · video card %.1f ms", r.cpu_ms, r.update_ms, r.gpu_ms)
                                       : trf("Frame time: processor %.1f ms (the scene's update %.1f) · waiting for the video card %.1f ms", r.cpu_ms,
                                             r.update_ms, r.wait_ms);
    switch (benchmark_bound(r)) {
    case BenchmarkBound::gpu: times += std::string(" → ") + tr("most likely held back by the video card"); break;
    case BenchmarkBound::cpu: times += std::string(" → ") + tr("most likely held back by the processor"); break;
    case BenchmarkBound::unknown: break;
    }
    add(times);
    if (r.format >= 2) {
        // The video card's three costliest passes and the draws.
        std::string draws = trf("draw calls %.0f a frame (at most %llu)", r.draws.draws, static_cast<unsigned long long>(r.draws.draws_max));
        if (r.draws.dispatches >= 0.5) draws += " · " + trf("compute dispatches %.0f", r.draws.dispatches);
        if (r.gpu_timers && !r.passes.empty()) {
            std::string passes;
            const auto top = benchmark_top_passes(r, 3);
            for (std::size_t i = 0; i < top.size(); ++i) passes += (i ? " · " : "") + trf("%s %.1f ms", tr(top[i]->name.c_str()), top[i]->mean_ms);
            add(trf("The video card's costliest passes: %s · %s", passes.c_str(), draws.c_str()));
            // The main pass's groups, the costliest five.
            if (const auto groups = benchmark_main_groups(r); !groups.empty()) {
                std::string parts;
                for (std::size_t i = 0; i < groups.size() && i < 5; ++i)
                    parts += (i ? " · " : "") + trf("%s %.2f", benchmark_group_shown(groups[i]->name).c_str(), groups[i]->mean_ms);
                add(trf("Of the main pass, ms: %s", parts.c_str()));
            }
        } else {
            add(trf("The video card's passes not timed (no timers with this graphics API) · %s", draws.c_str()));
        }
        if (r.loading.frames > 0)
            add(trf("During the measure: %llu textures (%.0f MB) and %llu models (%.0f MB) uploaded, %llu pipelines and shaders compiled "
                    "(%.0f ms, the longest %.0f ms), in %llu frames",
                    static_cast<unsigned long long>(r.loading.textures), megabytes(r.loading.texture_bytes),
                    static_cast<unsigned long long>(r.loading.models), megabytes(r.loading.model_bytes),
                    static_cast<unsigned long long>(r.loading.pipelines + r.loading.shaders), r.loading.compile_ms, r.loading.compile_longest_ms,
                    static_cast<unsigned long long>(r.loading.frames)));
    }
    add(memory_line(r));
    add(processor_line(r));
    add(card_line(r));
    std::string settings = std::to_string(r.width) + "x" + std::to_string(r.height) + " " + window_shown(r.window);
    settings += std::string(" · ") + (r.renderer == "new" ? tr("new renderer") : tr("RTS renderer"));
    settings += " · " + preset_shown(r.preset);
    settings += " · " + aa_shown(r.aa);
    if (r.hdr) settings += " · HDR";
    if (r.grass) settings += std::string(" · ") + tr("grass");
    settings += " · " + trf("draw distance %d m", r.draw_distance);
    add(trf("Settings: %s", settings.c_str()));
    // The window out of focus: Windows may have slowed it.
    if (behind_distorts(r)) add(std::string(tr(behind_note)) + " " + behind_text(r));
    // Other programs on the video card (gpu_busy.hpp): the numbers, not the names.
    if (foreign_load_distorts(r.foreign_gpu)) add(std::string(tr(foreign_load_note)) + " " + foreign_load_text(r.foreign_gpu, false));
    // The frames held to the monitor by the video card's settings.
    if (vsync_capped(r)) add(std::string(tr(vsync_note)) + " " + trf("The monitor: %d Hz.", r.refresh_hz));
    if (!site_url.empty()) add(trf("On the site: %s", std::string(site_url).c_str()));
    // One line for a program that gathers the results (English, no spaces in the values).
    text += "`openrts-bench " + std::to_string(r.format >= 2 ? 2 : 1) + " " + r.scene + " " + r.version + " " + lower_api(r.api) + " " +
            (r.renderer.empty() ? "rts" : r.renderer) + " " + std::to_string(r.width) + "x" + std::to_string(r.height) +
            " preset=" + (r.preset.empty() ? "custom" : r.preset) + " aa=" + r.aa + " fps=" + number(r.frames.fps, 1) +
            " low1=" + number(r.frames.low1, 1) + " low01=" + number(r.frames.low01, 1) + " p50=" + number(r.frames.p50, 2) +
            " p95=" + number(r.frames.p95, 2) + " p99=" + number(r.frames.p99, 2) + " cpu=" + number(r.cpu_ms, 2) + " gpu=" +
            number(r.gpu_ms, 2) + " load=" + number(r.load_seconds, 1) + " ram=" + std::to_string(r.peak_commit_mb) +
            " vram=" + std::to_string(r.vram_peak_mb) + " threads=" + std::to_string(r.processors) + machine_extras(r);
    if (r.paused_seconds > 0.0) text += " paused=" + number(r.paused_seconds, 1);
    if (r.format >= 2) {
        text += " draws=" + number(r.draws.draws, 0) + " dispatches=" + number(r.draws.dispatches, 0);
        if (r.gpu_timers && !r.passes.empty()) {
            text += " top=";
            const auto top = benchmark_top_passes(r, 3);
            for (std::size_t i = 0; i < top.size(); ++i) text += (i ? "," : "") + benchmark_pass_key(top[i]->name) + ":" + number(top[i]->mean_ms, 2);
            if (const auto groups = benchmark_main_groups(r); !groups.empty()) {
                text += " main=";
                for (std::size_t i = 0; i < groups.size() && i < 5; ++i)
                    text += (i ? "," : "") + benchmark_pass_key(groups[i]->name.substr(group_prefix.size())) + ":" + number(groups[i]->mean_ms, 2);
            }
        }
        text += " uploads=" + std::to_string(r.loading.textures + r.loading.models) + " compiles=" +
                std::to_string(r.loading.pipelines + r.loading.shaders) + " compile_ms=" + number(r.loading.compile_ms, 0) +
                " loading_frames=" + std::to_string(r.loading.frames);
    }
    text += "`";
    return text;
}

namespace {

// The A/B run's message: a line a part with its difference from the
// baseline (the frame's time, ms and %), the video card's and the main
// pass's times; the baseline's main pass by its groups; the computer.
// The " !" mark's footnote: other programs on the video card, the window
// out of focus, or both in the run; null: neither.
const char* distorted_footnote(const bool loaded, const bool behind) {
    if (loaded && behind)
        return tr("!: other programs loaded the video card in this part, or its window was out of focus: the measure may have been distorted.");
    if (loaded) return tr("!: other programs loaded the video card in this part: the measure may have been distorted.");
    if (behind) return tr("!: the window was out of focus in this part: Windows may slow a window in the background.");
    return nullptr;
}

std::string ab_discord_text(const BenchmarkRun& run) {
    const auto& first = run.segments.front();
    const auto* scene = benchmark_scene(first.scene);
    const std::string scene_name = scene ? tr(scene->name) : first.scene;
    const BenchmarkResult* base = nullptr;
    for (const auto& r : run.segments)
        if (r.segment == "high") base = &r;
    const auto frame_ms = [](const BenchmarkResult& r) { return r.frames.fps > 0.0 ? 1000.0 / r.frames.fps : 0.0; };
    const auto main_ms = [](const BenchmarkResult& r) {
        const auto* main = benchmark_main_pass(r);
        return main ? main->mean_ms : 0.0;
    };
    const bool cut = std::any_of(run.segments.begin(), run.segments.end(), [](const BenchmarkResult& r) { return r.settle_timed_out; });
    const bool loaded = std::any_of(run.segments.begin(), run.segments.end(), [](const BenchmarkResult& r) { return foreign_load_distorts(r.foreign_gpu); });
    const bool behind = std::any_of(run.segments.begin(), run.segments.end(), [](const BenchmarkResult& r) { return behind_distorts(r); });
    // `compact`: without the main pass in the parts' lines (it is in the
    // last line), where very long names would take it over 2000 characters.
    const auto message = [&](const bool compact) {
        std::string text;
        const auto add = [&](const std::string& line) { text += line + '\n'; };
        add(trf("**openRTS %s · A/B run on \"High\" \"%s\"**", first.version.c_str(), scene_name.c_str()));
        if (run.interrupted)
            add(trf("Stopped before its end: %d of %d parts measured.", static_cast<int>(run.segments.size()), run.planned));
        add(trf("%d parts of %d s · %dx%d %s · each one change from High (MSAA 4x, HDR, no TAA or DLSS) · for finding where the time goes",
                static_cast<int>(run.segments.size()), run.seconds, first.width, first.height, window_shown(first.window)));
        for (const auto& r : run.segments) {
            std::string line = trf("%s: FPS **%.0f** · frame %.2f ms", benchmark_segment_short(r).c_str(), r.frames.fps, frame_ms(r));
            if (base && &r != base && frame_ms(*base) > 0.0) {
                const double delta = frame_ms(r) - frame_ms(*base);
                line += " " + trf("(%+.2f ms, %+.0f %%)", delta, 100.0 * delta / frame_ms(*base));
            }
            line += " · " + (r.gpu_ms > 0.0 ? trf("video card %.2f ms", r.gpu_ms) : trf("waiting for the video card %.1f ms", r.wait_ms));
            if (const double main = main_ms(r); main > 0.0 && !compact) line += " · " + trf("main pass %.2f ms", main);
            if (r.settle_timed_out) line += " *";
            if (vsync_capped(r)) line += " · " + trf("held at %d Hz", r.refresh_hz);
            if (foreign_load_distorts(r.foreign_gpu) || behind_distorts(r)) line += " !";
            add(line);
        }
        if (cut) add(tr("*: measured while still loading (the wait at its start ran out)."));
        if (const char* footnote = distorted_footnote(loaded, behind)) add(tr(footnote));
        if (base) {
            if (const auto groups = benchmark_main_groups(*base); !groups.empty()) {
                std::string parts;
                for (std::size_t i = 0; i < groups.size() && i < 6; ++i)
                    parts += (i ? " · " : "") + trf("%s %.2f", benchmark_group_shown(groups[i]->name).c_str(), groups[i]->mean_ms);
                add(trf("The baseline's main pass, ms: %s", parts.c_str()));
            }
        }
        add(processor_line(first));
        add(card_line(first));
        // One line for a program: a part's key=fps/frame ms/GPU ms/main pass ms.
        text += "`openrts-bench-ab 2 " + first.scene + " " + first.version + " " + lower_api(first.api) + " " + std::to_string(first.width) + "x" +
                std::to_string(first.height) + " s=" + std::to_string(run.seconds);
        for (const auto& r : run.segments)
            text += " " + (r.segment.empty() ? std::string("part") : r.segment) + "=" + number(r.frames.fps, 1) + "/" + number(frame_ms(r), 2) + "/" +
                    number(r.gpu_ms, 2) + "/" + number(main_ms(r), 2);
        text += " threads=" + std::to_string(first.processors) + machine_extras(first) + "`";
        return text;
    };
    auto text = message(false);
    if (characters(text) >= 2000) text = message(true);
    return text;
}

} // namespace

bool behind_distorts(const BenchmarkResult& r) { return r.background_seconds >= benchmark_behind_marked_seconds; }

bool vsync_capped(const BenchmarkResult& r) {
    if (r.refresh_hz <= 0 || r.frames.fps <= 0.0 || r.frames.p50 <= 0.0 || r.gpu_ms <= 0.0) return false;
    const double frame = 1000.0 / r.frames.fps;
    if ((std::max)(r.cpu_ms, r.gpu_ms) > benchmark_vsync_busy_share * frame) return false;
    const double median_fps = 1000.0 / r.frames.p50;
    for (int part = 1; part <= 4; ++part) {
        const double held = static_cast<double>(r.refresh_hz) / part;
        const auto at = [&](const double fps) { return fps >= 0.9 * held && fps <= 1.02 * held; };
        if (at(r.frames.fps) && at(median_fps)) return true;
    }
    return false;
}

bool focus_unfit(const BenchmarkResult& r) {
    return r.paused_seconds > 0.0 && r.paused_seconds + r.background_seconds > benchmark_pause_share * r.frames.seconds + 1e-6;
}

bool focus_unfit(const BenchmarkRun& run) {
    return std::any_of(run.segments.begin(), run.segments.end(), [](const BenchmarkResult& r) { return focus_unfit(r); });
}

std::string focus_unfit_text(const BenchmarkRun& run) {
    const BenchmarkResult* worst = nullptr;
    for (const auto& r : run.segments)
        if (focus_unfit(r) && (!worst || r.paused_seconds + r.background_seconds > worst->paused_seconds + worst->background_seconds)) worst = &r;
    if (!worst) return {};
    return trf("Not for the channel: the window was out of focus for %.0f s of the %.0f s measure, more than a tenth of it; such numbers are not fair.",
               worst->paused_seconds + worst->background_seconds, worst->frames.seconds);
}

std::string route_version_of(std::vector<RouteFile> files) {
    if (files.empty()) return {};
    std::sort(files.begin(), files.end(), [](const RouteFile& a, const RouteFile& b) { return a.name < b.name; });
    core::HashBuilder hash;
    hash.add(std::uint64_t{files.size()});
    for (const auto& file : files) {
        hash.add(file.name);
        hash.add(file.size);
        hash.add(core::hash64(file.content));
    }
    const auto digest = hash.digest();
    char text[24];
    std::snprintf(text, sizeof text, "%012llx", static_cast<unsigned long long>(digest[0] & 0xffffffffffffull));
    return text;
}

std::string behind_numbers_note(const BenchmarkResult& r) {
    char text[160];
    std::snprintf(text, sizeof text, "The window was out of focus for %.0f s of %.0f (%llu frames).", r.background_seconds, r.frames.seconds,
                  static_cast<unsigned long long>(r.behind_frames));
    return text;
}

std::string behind_text(const BenchmarkResult& r) {
    return trf("Out of focus %.0f s of %.0f (%llu frames).", r.background_seconds, r.frames.seconds, static_cast<unsigned long long>(r.behind_frames));
}

BenchmarkEnd benchmark_end(const std::optional<BenchmarkRun>& run, const bool written, const unsigned long code, const bool close_after,
                           const std::string& log_folder) {
    BenchmarkEnd end;
    end.quit = close_after;
    if (written) {
        if (!run || run->segments.empty()) {
            end.status = tr("The benchmark is done, but its result could not be read.");
        } else if (run->interrupted) {
            end.status = trf("The run was stopped: %d of %d parts measured, kept here (not sent to the site).", static_cast<int>(run->segments.size()),
                             run->planned);
        } else if (focus_unfit(*run)) {
            end.status = tr("The benchmark is done, but its window was out of focus for more than a tenth of the measure: the result is not for the "
                            "channel. Restart it and do not switch to other windows.");
        } else if (run->ab) {
            end.status = trf("The A/B run is done: %d parts. Its table is on the right.", static_cast<int>(run->segments.size()));
        } else if (run->full) {
            end.status = trf("The full benchmark is done: %d parts. Copy the result for Discord below.", static_cast<int>(run->segments.size()));
        } else {
            end.status = trf("The benchmark is done: %.0f FPS, 1%% low %.0f. Copy the result for Discord below.", run->segments.front().frames.fps,
                             run->segments.front().frames.low1);
        }
    } else if (code == 0 || code == static_cast<unsigned long>(exit_code::quit_game)) {
        end.status = tr("The run was stopped: the game was closed before the measure's end, nothing is kept.");
    } else {
        end.status = trf("The benchmark did not finish: the game ended with code %lu (see openrts.log in %s).", code, log_folder.c_str());
    }
    return end;
}

std::string benchmark_discord_text(const BenchmarkRun& run, const std::string_view site_url) {
    if (run.segments.empty()) return {};
    if (focus_unfit(run)) {
        const auto& first = run.segments.front();
        const auto* scene = benchmark_scene(first.scene);
        const std::string scene_name = scene ? tr(scene->name) : first.scene;
        const auto heading = run.ab     ? trf("**openRTS %s · A/B run on \"High\" \"%s\"**", first.version.c_str(), scene_name.c_str())
                             : run.full ? trf("**openRTS %s · full benchmark \"%s\"**", first.version.c_str(), scene_name.c_str())
                                        : trf("**openRTS %s · benchmark \"%s\"**", first.version.c_str(), scene_name.c_str());
        return focus_unfit_message(run, heading);
    }
    if (!run.full) return benchmark_discord_text(run.segments.front(), site_url);
    if (run.ab) return ab_discord_text(run);
    const auto& first = run.segments.front();
    const auto* scene = benchmark_scene(first.scene);
    const std::string scene_name = scene ? tr(scene->name) : first.scene;
    std::vector<std::string> notes;
    // Other programs on the video card, the window out of focus: a mark on
    // the part's line instead of the note.
    bool loaded = false, behind = false;
    for (const auto& r : run.segments) {
        loaded = loaded || foreign_load_distorts(r.foreign_gpu);
        behind = behind || behind_distorts(r);
        for (const auto& note : r.notes)
            if (note != foreign_load_note && note != behind_note && std::find(notes.begin(), notes.end(), note) == notes.end()) notes.push_back(note);
    }
    // The message; `with_notes` false where the computer's names and the
    // notes would take it over Discord's 2000 characters (the notes are in
    // the result's files all the same).
    const auto message = [&](const bool with_notes) {
        std::string text;
        const auto add = [&](const std::string& line) { text += line + '\n'; };
        add(trf("**openRTS %s · full benchmark \"%s\"**", first.version.c_str(), scene_name.c_str()));
        if (run.interrupted)
            add(trf("Stopped before its end: %d of %d parts measured.", static_cast<int>(run.segments.size()), run.planned));
        add(trf("%d parts of %d s · %dx%d %s · %s, HDR, no TAA or DLSS, the same settings on every computer", static_cast<int>(run.segments.size()),
                run.seconds, first.width, first.height, window_shown(first.window), aa_shown(first.aa).c_str()));
        for (const auto& r : run.segments) {
            const std::string label = benchmark_segment_short(r);
            std::string line = trf("%s: FPS **%.0f** · 1%% low **%.0f** · processor %.1f ms", label.c_str(), r.frames.fps, r.frames.low1, r.cpu_ms);
            line += " · " + (r.gpu_ms > 0.0 ? trf("video card %.1f ms", r.gpu_ms) : trf("waiting for the video card %.1f ms", r.wait_ms));
            if (r.vram_peak_mb > 0) line += " · " + trf("video memory %.1f GB", gigabytes(r.vram_peak_mb));
            if (r.settle_timed_out) line += " " + trf("(still loading after %.0f s)", r.settle_seconds);
            if (vsync_capped(r)) line += " · " + trf("held at %d Hz", r.refresh_hz);
            if (foreign_load_distorts(r.foreign_gpu) || behind_distorts(r)) line += " !";
            add(line);
        }
        if (const char* footnote = distorted_footnote(loaded, behind)) add(tr(footnote));
        add(processor_line(first));
        add(card_line(first));
        if (with_notes)
            for (const auto& note : notes) add(tr(note.c_str()));
        if (!site_url.empty()) add(trf("On the site: %s", std::string(site_url).c_str()));
        // One line for a program: a part's key=fps/1% low/CPU ms/GPU ms/video memory MB.
        text += "`openrts-bench-full 2 " + first.scene + " " + first.version + " " + lower_api(first.api) + " " + std::to_string(first.width) + "x" +
                std::to_string(first.height) + " aa=" + first.aa + " s=" + std::to_string(run.seconds);
        for (const auto& r : run.segments)
            text += " " + (r.segment.empty() ? std::string("part") : r.segment) + "=" + number(r.frames.fps, 1) + "/" + number(r.frames.low1, 1) + "/" +
                    number(r.cpu_ms, 2) + "/" + number(r.gpu_ms, 2) + "/" + std::to_string(r.vram_peak_mb);
        text += " threads=" + std::to_string(first.processors) + " ram=" + std::to_string(first.ram_mb) + machine_extras(first) + "`";
        return text;
    };
    auto text = message(true);
    if (characters(text) >= 1990) text = message(false);
    return text;
}

namespace {

// The processor as it reports itself (CPUID, x86): its vendor, its family,
// model and stepping as Intel's and AMD's manuals reckon them (the extended
// fields added for family 15, and for 6 and 15 the model's), its brand
// string. Empty on other processors.
struct CpuIdentity {
    std::string vendor, brand;
    int family = 0, model = 0, stepping = 0;
};

CpuIdentity cpu_identity() {
    CpuIdentity id;
#ifdef OPENRTS_CPUID
    const auto cpuid = [](const unsigned leaf, unsigned (&r)[4]) {
#ifdef _MSC_VER
        int regs[4]{};
        __cpuid(regs, static_cast<int>(leaf));
        for (int i = 0; i < 4; ++i) r[i] = static_cast<unsigned>(regs[i]);
#else
        __cpuid(leaf, r[0], r[1], r[2], r[3]);
#endif
    };
    // Printable ASCII alone, without the padding round it.
    const auto printable = [](const char* text, const std::size_t size) {
        std::string out;
        for (std::size_t i = 0; i < size && text[i] != '\0'; ++i)
            if (text[i] >= 0x20 && text[i] < 0x7F) out += text[i];
        const auto first = out.find_first_not_of(' ');
        if (first == std::string::npos) return std::string();
        out = out.substr(first, out.find_last_not_of(' ') - first + 1);
        out.erase(std::unique(out.begin(), out.end(), [](const char a, const char b) { return a == ' ' && b == ' '; }), out.end());
        return out;
    };
    unsigned r[4]{};
    cpuid(0, r);
    const unsigned top = r[0];
    char vendor[12]{};
    std::memcpy(vendor, &r[1], 4);
    std::memcpy(vendor + 4, &r[3], 4);
    std::memcpy(vendor + 8, &r[2], 4);
    id.vendor = printable(vendor, sizeof vendor);
    if (top >= 1) {
        cpuid(1, r);
        const unsigned base_family = (r[0] >> 8) & 0xFu, base_model = (r[0] >> 4) & 0xFu;
        id.stepping = static_cast<int>(r[0] & 0xFu);
        id.family = static_cast<int>(base_family == 0xFu ? base_family + ((r[0] >> 20) & 0xFFu) : base_family);
        id.model = static_cast<int>(base_family == 0x6u || base_family == 0xFu ? (((r[0] >> 16) & 0xFu) << 4) + base_model : base_model);
    }
    cpuid(0x80000000u, r);
    if (r[0] >= 0x80000004u) {
        char brand[48]{};
        for (unsigned k = 0; k < 3; ++k) {
            cpuid(0x80000002u + k, r);
            std::memcpy(brand + 16 * k, r, 16);
        }
        id.brand = printable(brand, sizeof brand);
    }
#endif
    return id;
}

} // namespace

ComputerInfo computer_info() {
    ComputerInfo info;
    info.processors = static_cast<int>(core::available_processors());
    // The processor's name as it gives it (CPUID); Windows's where it has none.
    const auto identity = cpu_identity();
    info.cpu = identity.brand;
    info.cpu_vendor = identity.vendor;
    info.cpu_family = identity.family;
    info.cpu_model = identity.model;
    info.cpu_stepping = identity.stepping;
#ifdef _WIN32
    if (info.cpu.empty()) info.cpu = one_line(registry_text(L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", L"ProcessorNameString"));
    // Runs of spaces some processors' names carry ("Intel(R) Core(TM)  i5").
    info.cpu.erase(std::unique(info.cpu.begin(), info.cpu.end(), [](const char a, const char b) { return a == ' ' && b == ' '; }),
                   info.cpu.end());
    MEMORYSTATUSEX memory{};
    memory.dwLength = sizeof memory;
    if (GlobalMemoryStatusEx(&memory)) info.ram_mb = memory.ullTotalPhys / 1048576;
    // Windows's own version (GetVersionEx answers what the manifest says).
    using RtlGetVersion = LONG(WINAPI*)(OSVERSIONINFOW*);
    OSVERSIONINFOW version{};
    version.dwOSVersionInfoSize = sizeof version;
    if (const auto ntdll = GetModuleHandleW(L"ntdll.dll")) {
        if (const auto get = reinterpret_cast<RtlGetVersion>(reinterpret_cast<void*>(GetProcAddress(ntdll, "RtlGetVersion")))) get(&version);
    }
    if (version.dwMajorVersion >= 10) {
        info.os = version.dwBuildNumber >= 22000 ? "Windows 11" : "Windows 10";
    } else if (version.dwMajorVersion == 6 && version.dwMinorVersion == 3) {
        info.os = "Windows 8.1";
    } else if (version.dwMajorVersion == 6 && version.dwMinorVersion == 2) {
        info.os = "Windows 8";
    } else if (version.dwMajorVersion == 6 && version.dwMinorVersion == 1) {
        info.os = "Windows 7";
    } else if (version.dwMajorVersion > 0) {
        info.os = "Windows " + std::to_string(version.dwMajorVersion) + "." + std::to_string(version.dwMinorVersion);
    } else {
        info.os = "Windows";
    }
    if (const auto shown = registry_text(L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", L"DisplayVersion"); !shown.empty())
        info.os += " " + shown;
    if (version.dwBuildNumber > 0) info.os += " (" + std::to_string(version.dwBuildNumber) + ")";
    // A laptop's power (a desktop: no battery, nothing said).
    if (SYSTEM_POWER_STATUS power{}; GetSystemPowerStatus(&power) && power.BatteryFlag != 128 && power.BatteryFlag != 255) {
        if (power.ACLineStatus == 0) info.power = "battery";
        else if (power.ACLineStatus == 1) info.power = "ac";
    }
#else
    info.os = "not Windows";
#endif
    return info;
}

ProcessPeaks process_peaks() {
    ProcessPeaks peaks;
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS_EX counters{};
    counters.cb = sizeof counters;
    if (GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters), sizeof counters)) {
        peaks.commit_mb = counters.PeakPagefileUsage / 1048576;
        peaks.working_set_mb = counters.PeakWorkingSetSize / 1048576;
    }
#endif
    return peaks;
}

double process_seconds() {
#ifdef _WIN32
    FILETIME created{}, ended{}, kernel{}, user{};
    if (!GetProcessTimes(GetCurrentProcess(), &created, &ended, &kernel, &user)) return 0.0;
    FILETIME now{};
    GetSystemTimeAsFileTime(&now);
    const auto ticks = [](const FILETIME& time) { return (static_cast<std::uint64_t>(time.dwHighDateTime) << 32) | time.dwLowDateTime; };
    const auto from = ticks(created), to = ticks(now);
    return to > from ? static_cast<double>(to - from) / 1e7 : 0.0;
#else
    return 0.0;
#endif
}

BenchmarkRecorder::BenchmarkRecorder(const int seconds, const std::size_t segments, const bool full)
    : seconds_((std::max)(seconds, 1)), full_(full), parts_((std::max)(segments, std::size_t{1})) {}

BenchmarkRecorder::Event BenchmarkRecorder::frame(const BenchmarkFrame& f) {
    const auto settle = [&] {
        phase_ = Phase::settling;
        settle_start_ = f.now;
        last_busy_ = f.now; // the switch itself: work to come
    };
    switch (phase_) {
    case Phase::done: return Event::none;
    case Phase::loading:
        if (!f.loaded) return Event::none;
        load_seconds_ = process_seconds();
        if (full_) {
            settle();
            return Event::settle;
        }
        warm_until_ = f.now + benchmark_warm_up_seconds;
        phase_ = Phase::warming;
        return Event::none;
    case Phase::warming:
        if (f.now < warm_until_) return Event::none;
        // This frame began in the warm-up: the measure from its end on.
        start_ = f.now;
        phase_ = Phase::measuring;
        return Event::measure;
    case Phase::settling: {
        if (f.loading_busy || f.work.loading()) last_busy_ = f.now;
        const double waited = f.now - settle_start_;
        const bool quiet = waited >= benchmark_warm_up_seconds && f.now - last_busy_ >= benchmark_settle_quiet_seconds;
        if (!quiet && waited < benchmark_settle_max_seconds) return Event::none;
        auto& part = parts_[segment_];
        part.settle_seconds = waited;
        part.settle_timed_out = !quiet;
        start_ = f.now;
        phase_ = Phase::measuring;
        return Event::measure;
    }
    case Phase::measuring: break;
    }
    // The window out of focus (behind another window, minimised): the
    // measure paused, its end moved on by the frame, the camera held (the
    // caller: paused()), up to benchmark_pause_share of it; past that the
    // frames measured and marked as before, and the result not for the
    // channel (focus_unfit; testers 2026-12-21).
    paused_ = false;
    if (f.background) {
        auto& part = parts_[segment_];
        const double frame_seconds = (std::max)(static_cast<double>(f.frame_ms), 0.0) / 1000.0;
        if (!part.pause_spent && part.paused + frame_seconds <= benchmark_pause_share * seconds_) {
            part.paused += frame_seconds;
            start_ += frame_seconds;
            paused_ = true;
            return Event::none;
        }
        part.pause_spent = true;
    }
    record(parts_[segment_], f);
    if (f.now - start_ < seconds_) return Event::none;
    if (segment_ + 1 < parts_.size()) {
        ++segment_;
        settle();
        return Event::next;
    }
    phase_ = Phase::done;
    return Event::done;
}

void BenchmarkRecorder::record(Part& part, const BenchmarkFrame& f) {
    const std::size_t index = part.frames.size();
    part.frames.push_back(f.frame_ms);
    part.cpu += f.cpu_ms;
    part.update += f.update_ms;
    part.wait += f.wait_ms;
    if (part.stages.size() < f.stage_ms.size()) part.stages.resize(f.stage_ms.size());
    for (std::size_t i = 0; i < f.stage_ms.size(); ++i) part.stages[i] += f.stage_ms[i];
    if (f.gpu_ms >= 0.0) {
        part.gpu += f.gpu_ms;
        ++part.gpu_frames;
    }
    if (f.background) {
        part.background += f.frame_ms / 1000.0;
        part.series.behind_frames.push_back(index);
    }
    part.vram_peak = (std::max)(part.vram_peak, f.vram_mb);
    // Every frame for the graph, the JSON and the CSV.
    auto& s = part.series;
    s.frame_ms.push_back(f.frame_ms);
    s.cpu_ms.push_back(static_cast<float>(f.cpu_ms));
    s.gpu_ms.push_back(f.gpu_ms >= 0.0 ? static_cast<float>(f.gpu_ms) : -1.0f);
    const auto clamp32 = [](const std::uint64_t n) { return static_cast<std::uint32_t>((std::min)(n, std::uint64_t{0xffffffffu})); };
    s.draws.push_back(clamp32(f.work.draws));
    s.dispatches.push_back(clamp32(f.work.dispatches));
    part.draws += static_cast<double>(f.work.draws);
    part.dispatches += static_cast<double>(f.work.dispatches);
    part.draws_max = (std::max)(part.draws_max, f.work.draws);
    part.dispatches_max = (std::max)(part.dispatches_max, f.work.dispatches);
    if (f.work.loading()) {
        auto& l = part.loading;
        ++l.frames;
        l.textures += f.work.textures;
        l.texture_bytes += f.work.texture_bytes;
        l.models += f.work.models;
        l.model_bytes += f.work.model_bytes;
        l.pipelines += f.work.pipelines;
        l.shaders += f.work.shaders;
        l.compile_ms += f.work.compile_ms;
        l.compile_longest_ms = (std::max)(l.compile_longest_ms, f.work.compile_longest_ms);
        s.loading_frames.push_back(index);
    }
    // The passes read this frame: each one's time, 0 where not drawn (from
    // the first frame it was seen in: the frames before filled with 0 then).
    if (!f.pass_ms.empty()) {
        if (part.passes.size() < pass_names_.size()) part.passes.resize(pass_names_.size());
        for (std::size_t i = 0; i < part.passes.size() && i < f.pass_ms.size(); ++i) {
            const double ms = f.pass_ms[i] > 0.0 ? f.pass_ms[i] : 0.0;
            auto& values = part.passes[i];
            if (ms <= 0.0 && values.empty()) continue;
            if (values.size() < part.pass_frames) values.resize(part.pass_frames, 0.0f);
            values.push_back(static_cast<float>(ms));
        }
        ++part.pass_frames;
    }
}

double BenchmarkRecorder::progress(const double now) const noexcept {
    switch (phase_) {
    case Phase::loading:
    case Phase::warming:
    case Phase::settling: return 0.0;
    case Phase::measuring: return std::clamp((now - start_) / seconds_, 0.0, 1.0);
    case Phase::done: break;
    }
    return 1.0;
}

double BenchmarkRecorder::settling_for(const double now) const noexcept { return phase_ == Phase::settling ? now - settle_start_ : 0.0; }

void BenchmarkRecorder::fill(BenchmarkResult& r, const std::size_t segment) const {
    const auto& p = parts_[(std::min)(segment, parts_.size() - 1)];
    r.frames = summarise_frames(p.frames);
    const double n = (std::max)(static_cast<double>(p.frames.size()), 1.0);
    r.cpu_ms = p.cpu / n;
    r.update_ms = p.update / n;
    r.wait_ms = p.wait / n;
    r.cpu_stages.clear();
    for (std::size_t i = 0; i < p.stages.size(); ++i)
        r.cpu_stages.emplace_back(i < stage_names_.size() ? stage_names_[i] : "stage " + std::to_string(i), p.stages[i] / n);
    r.gpu_ms = p.gpu_frames > 0 ? p.gpu / static_cast<double>(p.gpu_frames) : 0.0;
    r.background_seconds = p.background;
    r.paused_seconds = p.paused;
    r.behind_frames = p.series.behind_frames.size();
    r.load_seconds = load_seconds_;
    r.vram_peak_mb = p.vram_peak;
    r.gpu_timers = p.gpu_frames > 0 || p.pass_frames > 0;
    r.passes.clear();
    if (p.pass_frames > 0) {
        for (std::size_t i = 0; i < p.passes.size(); ++i) {
            auto values = p.passes[i];
            if (values.empty()) continue;
            values.resize(p.pass_frames, 0.0f);
            const double mean = std::accumulate(values.begin(), values.end(), 0.0) / static_cast<double>(values.size());
            if (mean <= 0.0) continue;
            std::sort(values.begin(), values.end());
            const auto rank = (std::min)(static_cast<std::size_t>(0.95 * static_cast<double>(values.size())), values.size() - 1);
            r.passes.push_back({.name = i < pass_names_.size() ? pass_names_[i] : "pass " + std::to_string(i),
                                .mean_ms = mean,
                                .p95_ms = static_cast<double>(values[rank])});
        }
        std::stable_sort(r.passes.begin(), r.passes.end(), [](const BenchmarkPass& a, const BenchmarkPass& b) { return a.mean_ms > b.mean_ms; });
    }
    r.draws = {.draws = p.draws / n, .draws_max = p.draws_max, .dispatches = p.dispatches / n, .dispatches_max = p.dispatches_max};
    r.loading = p.loading;
    r.series = p.series;
    r.settle_seconds = p.settle_seconds;
    r.settle_timed_out = p.settle_timed_out;
}

} // namespace openrts::viewer
