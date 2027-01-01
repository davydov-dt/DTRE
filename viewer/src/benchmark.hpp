// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The benchmark (docs/benchmark.md): a fixed scene flown through, its
// frames measured, the result kept as files in user_data_directory()'s
// benchmarks/ (a summary as text, everything as JSON, every frame as CSV,
// the frame times as a graph) and given as a message the player pastes in
// Discord. The launcher's Benchmark tab starts the game for it
// (openrts_viewer --view <the scene's view> --benchmark <the result's file>
// [--benchmark-full]) and shows what came back; nothing is sent anywhere by
// the game itself.
//
// The full benchmark (--benchmark-full): one start and one loading, then
// parts over the same flight: the RTS renderer, then the new renderer at
// each preset from the lowest to the highest. Each part takes the camera
// back to the flight's start, waits there until the loading and the
// pipelines' compiling after the switch have settled, then measures.
//
// The A/B run (--benchmark-ab): the same course on the new renderer at
// "High", each part one change from it (no grass, no MSAA, a simple pixel
// shader, no texturing, no shadows, no depth pre-pass, a fixed render
// size): where a frame's time goes on this computer.

#include "gpu_busy.hpp"

#include <openrts/renderer/gpu_work.hpp>

#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace openrts::viewer {

struct DebugView;
struct GraphicsSettings;

// A scene to measure: a route's place the free camera flies from, straight
// on at a speed (--fly-test), measured for some seconds once the loading
// is over and a short warm-up has passed.
struct BenchmarkScene {
    const char* key;   // in the result's file and the Discord line: "uspensk-flight"
    const char* name;  // shown, an English key for tr()
    const char* route; // the ROUTES folder it needs
    std::int32_t tile_x, tile_z;
    double x, y, z;    // the camera's eye in the tile
    double target_x, target_y, target_z;
    float yaw, pitch;
    std::int32_t time_of_day; // s
    std::int32_t season, weather;
    float speed;       // m/s, straight on
    int seconds;       // measured
    // The full benchmark's flight starts this many seconds of flight further
    // on (its shorter parts over the scene's busiest stretch).
    int full_start_seconds;
    // The launcher's line on it, an English key for trf() with the name
    // (%s), the seconds (%d) and the speed in km/h (%.0f), in this order.
    const char* about;
};
[[nodiscard]] std::span<const BenchmarkScene> benchmark_scenes();
[[nodiscard]] const BenchmarkScene* benchmark_scene(std::string_view key);
// The scene's view (debug_view.hpp) for --view: the route, the camera, the
// time, the season and the weather; `full`: the full benchmark's start.
[[nodiscard]] DebugView benchmark_view(const BenchmarkScene& scene, const std::string& root, bool experimental, bool full = false);
// The route's version as measured, the result's `route_version`: 12 hex
// digits of a hash of its .trk and .tdb files (as the game reads them, a
// mod's over the folder's) and its world files' count and sizes. Two results
// of one scene compare only with the same one (testers 2026-12-21: routes
// are updated, a station rebuilt changes the numbers). Empty: no such route.
struct RouteFile {
    std::string name;    // the file's name, lower case
    std::string content; // .trk and .tdb: the bytes; a world file: empty
    std::uint64_t size = 0;
};
[[nodiscard]] std::string route_version_of(std::vector<RouteFile> files);

// Warm-up after the loading: the first frames' streaming and the GPU's
// clocks settle before the measure starts.
inline constexpr double benchmark_warm_up_seconds = 3.0;

// The full benchmark: each part's measure, and its wait before it at the
// flight's start: at least the warm-up, until nothing was uploaded,
// compiled or loaded for the quiet seconds, at most the longest (the result
// says when it was cut there).
inline constexpr int full_benchmark_seconds = 40;
inline constexpr double benchmark_settle_quiet_seconds = 2.0;
inline constexpr double benchmark_settle_max_seconds = 20.0;

// A part of the full benchmark.
struct BenchmarkSegmentPlan {
    const char* key;   // "rts", "new-low" ... "new-watt_burning"
    bool new_renderer;
    int preset;        // GraphicsPreset, -1: none (the RTS renderer)
};
// The RTS renderer, then the new one at each preset from the lowest; the
// RTS renderer alone where the new one cannot draw (OpenGL).
[[nodiscard]] std::vector<BenchmarkSegmentPlan> full_benchmark_plan(bool new_renderer_possible = true);
// The part's settings: the game's defaults with the part's preset, the same
// on every computer; the player's own texture loading kept (texture size,
// compression: they apply as textures load); no temporal AA, no DLSS.
[[nodiscard]] GraphicsSettings full_benchmark_settings(const BenchmarkSegmentPlan& part, const GraphicsSettings& player);
// The whole run's time, the loading included (the button says it).
[[nodiscard]] int full_benchmark_minutes(int seconds = full_benchmark_seconds, std::size_t parts = 6);

// The A/B run: its parts' measure (shorter than the full one's: more parts).
inline constexpr int ab_benchmark_seconds = 30;
// What an A/B part changes from the baseline (the new renderer at High,
// the full benchmark's same settings).
enum class AbChange {
    none,          // the baseline
    no_grass,      // the grass off
    no_msaa,       // MSAA off (a second start: MSAA is fixed when the pipelines are made)
    flat_pixels,   // the models', the ground's and the grass's pixels their base colour after the alpha test: no light, no maps, no shadows' reads
    no_textures,   // every texture read at its smallest mip (1 x 1 for most): the same shaders, almost no texture memory read
    no_shadows,    // the sun's, the cab's, the lamps' and the clouds' shadows off
    no_prepass,    // the camera's depth pre-pass off (the ambient occlusion with it, the bloom's lamps not drawn into it)
    render_height, // drawn at a fixed size (render_height lines, the window's shape), shown stretched to the window
    // The study of the cut-outs (--benchmark-ab-study, ab_study_plan):
    cutouts_opaque,     // the cut-outs whose texture never goes below the cut-off drawn as opaque: no alpha test
    early_alpha,        // the alpha test right after the texture's read, before the relief, the snow, the mask
    cutout_prepass,     // the cut-outs' depth first with the alpha test, then shaded with the depth EQUAL, no discard
    no_gtao,            // the ambient occlusion off (the depth pre-pass still drawn for the bloom and the light shafts)
    no_gtao_no_prepass, // the ambient occlusion and the depth pre-pass off
};
struct AbPartPlan {
    const char* key;       // "high", "no-grass" ... "720p"
    AbChange change;
    int render_height = 0; // AbChange::render_height: 720, 1080, 1440
};
// The baseline, the changes, the three sizes; without MSAA last (`msaa_part`:
// it there, in its own start).
[[nodiscard]] std::vector<AbPartPlan> ab_benchmark_plan(bool msaa_part = true);
// The study of the cut-outs (docs/benchmark.md): the baseline, each of the
// experiments, the ambient occlusion off with and without the depth
// pre-pass, the baseline again (the drift over the run).
[[nodiscard]] std::vector<AbPartPlan> ab_study_plan();
// The A/B run's and the study's first lap in each start: the course once,
// its result not kept (the flight's far models still being made through the
// first lap made it a few per cent faster than the same part later).
inline constexpr const char* ab_warm_up_key = "warm-up";
[[nodiscard]] const AbPartPlan* ab_part(std::string_view key);
// The part's settings: the full benchmark's at High with its change (the
// changes the settings do not hold, the window applies: the texture bias,
// the pre-pass, the render size).
[[nodiscard]] GraphicsSettings ab_benchmark_settings(const AbPartPlan& part, const GraphicsSettings& player);
// The whole run's time, both starts' loading included.
[[nodiscard]] int ab_benchmark_minutes(int seconds = ab_benchmark_seconds, std::size_t parts = 10);

// Frame times summarised as benchmarks give them.
struct FrameSummary {
    std::size_t frames = 0;
    double seconds = 0.0;
    double fps = 0.0;   // the frames over their time
    double low1 = 0.0;  // "1% low": the FPS of the slowest 1% of the frames (their mean time)
    double low01 = 0.0; // "0.1% low": the same of the slowest 0.1%
    double p50 = 0.0, p95 = 0.0, p99 = 0.0, worst = 0.0; // frame ms
};
[[nodiscard]] FrameSummary summarise_frames(std::vector<float> frame_ms);

// A pass's GPU time (renderer::GpuPassTimer) over the measured frames its
// timers were read in (0 in a frame it was not drawn in: a pass drawn every
// other frame counts at its share).
struct BenchmarkPass {
    std::string name;      // English (renderer::gpu_pass_name), shown through tr()
    double mean_ms = 0.0;
    double p95_ms = 0.0;   // nearest rank
};

// The draw calls and compute dispatches a frame (renderer/gpu_work.hpp).
struct BenchmarkDraws {
    double draws = 0.0;    // mean
    std::uint64_t draws_max = 0;
    double dispatches = 0.0;
    std::uint64_t dispatches_max = 0;
};

// What was uploaded and compiled during the measure, and in how many of its
// frames (a hitch's likely cause).
struct BenchmarkLoading {
    std::uint64_t textures = 0, texture_bytes = 0;
    std::uint64_t models = 0, model_bytes = 0;
    std::uint64_t pipelines = 0, shaders = 0;
    double compile_ms = 0.0, compile_longest_ms = 0.0;
    std::size_t frames = 0;
};

// Every measured frame.
struct BenchmarkSeries {
    std::vector<float> frame_ms;
    std::vector<float> cpu_ms;  // the CPU's stages but the wait for the window's image
    std::vector<float> gpu_ms;  // below 0: not read in that frame
    std::vector<std::uint32_t> draws, dispatches;
    std::vector<std::size_t> loading_frames; // the frames' numbers with an upload or a compile
    std::vector<std::size_t> behind_frames;  // the frames' numbers with the window out of focus (behind another, minimised)
};

struct BenchmarkResult {
    int format = 2;
    std::string scene;   // BenchmarkScene::key
    std::string version; // openRTS's
    std::string date;    // local, "2026-12-15 14:05"
    // The full benchmark's part (BenchmarkSegmentPlan::key); empty: the
    // ordinary benchmark, with the player's settings.
    std::string segment;
    // The computer.
    std::string cpu;
    int processors = 0;  // logical ones the game may use
    std::uint64_t ram_mb = 0;
    std::string os;
    std::string gpu, api, driver;
    std::uint64_t vram_mb = 0; // the card's own (0: not known)
    // An integrated card (Intel UHD, Iris, AMD's APUs): its own memory a
    // mere 128 MB or so, the computer's shared with it (`shared_mb`, DXGI's
    // SharedSystemMemory) its real room (testers 2026-12-21: "video memory
    // 1.0 of 0.1 GB").
    bool gpu_integrated = false;
    std::uint64_t shared_mb = 0;
    // A laptop's power: "ac" plugged in, "battery"; empty: no battery (a
    // desktop) or not known. A laptop on battery is slowed by Windows.
    std::string power;
    // The refresh rate of the monitor the window was on, Hz (0: not known;
    // vsync_capped).
    int refresh_hz = 0;
    // The processor as it reports itself (CPUID): its vendor ("AuthenticAMD",
    // "GenuineIntel"), family, model and stepping (empty, 0: not known).
    std::string cpu_vendor;
    int cpu_family = 0, cpu_model = 0, cpu_stepping = 0;
    // The video card's PCI vendor and device ids (0x10DE NVIDIA, 0x1002 AMD,
    // 0x8086 Intel; 0: not known).
    std::uint32_t gpu_vendor_id = 0, gpu_device_id = 0;
    // The route as measured (route_version_of); empty: not known.
    std::string route_version;
    // The settings.
    int width = 0, height = 0;
    std::string window;   // windowed, borderless, fullscreen (window_mode_key)
    std::string renderer; // rts, new
    std::string preset;   // low ... watt_burning, custom
    std::string aa;       // msaa-4, taa, taau-67, dlaa, dlss-quality ...
    bool hdr = false;
    bool grass = false;
    int draw_distance = 0; // m
    // The measure.
    FrameSummary frames;
    double cpu_ms = 0.0;     // the CPU's frame, mean (its stages but the wait for the window's image)
    double update_ms = 0.0;  // of it the scene's update, mean
    // The CPU's frame by its stages (the viewer's: update, panel, wait,
    // begin ... submit), each one's mean in ms, in their order; empty: not
    // measured (results of before 2026-12-23).
    std::vector<std::pair<std::string, double>> cpu_stages;
    double wait_ms = 0.0;    // the wait for the window's image (the video card behind), mean
    double gpu_ms = 0.0;     // the GPU's frame, mean (0: not measured)
    double load_seconds = 0.0;       // from the game's start to the loading's end
    double background_seconds = 0.0; // of the measure, the window not in front
    // The measure paused with the window out of focus (BenchmarkRecorder):
    // not measured, the measure longer by it; 0 in results of before.
    double paused_seconds = 0.0;
    std::uint64_t behind_frames = 0;  // its frames with the window out of focus (behind_distorts)
    std::uint64_t peak_commit_mb = 0, peak_working_set_mb = 0;
    std::uint64_t vram_peak_mb = 0, vram_budget_mb = 0;
    // The GPU's passes (format 2): its timers ran (false: OpenGL, or a card
    // without timestamp queries), the passes the costliest first.
    bool gpu_timers = false;
    std::vector<BenchmarkPass> passes;
    BenchmarkDraws draws;
    BenchmarkLoading loading;
    // The full benchmark's wait before the measure, and whether it was cut
    // at benchmark_settle_max_seconds with the loading still going.
    double settle_seconds = 0.0;
    bool settle_timed_out = false;
    // What the part could not use, English keys for tr() ("rays").
    std::vector<std::string> notes;
    // Other programs' load on the video card through the measure
    // (gpu_busy.hpp): its numbers, and the programs' names, which stay on
    // this computer (the upload gets the numbers alone).
    ForeignGpuLoad foreign_gpu;
    // The study of the cut-outs (--benchmark-ab-study): the fragments the
    // main pass shaded a frame per pixel of the drawn size, in all ("main
    // pass") and by its groups ("main pass - terrain" ...); empty: not
    // counted. In the JSON alone, not in the upload.
    std::vector<std::pair<std::string, double>> fragments;
    // Every frame (the JSON and the CSV; not in the text file).
    BenchmarkSeries series;
};

// The window out of focus through a part's measure (behind another window,
// or minimised): Windows may slow a program whose window is in the
// background (2026-12-20: about 160 FPS in front, 145 behind, the game
// changing nothing). A part is marked with this many seconds of it: its
// note, " !" on its line in the message, the numbers in the upload's note.
inline constexpr double benchmark_behind_marked_seconds = 1.0;
[[nodiscard]] bool behind_distorts(const BenchmarkResult& r);

// The frames held to the monitor (2026-12-23): the benchmark asks for no
// vertical sync and no FPS limit (--no-vsync --fps-limit 0), but the video
// card's settings win over the game (NVIDIA's "Vertical sync: On", AMD's
// "Wait for vertical refresh: Always on", a driver's frame cap). A part is
// marked when its FPS, its mean and its median frame both, sit at the
// monitor's refresh rate or a whole part of it (with a variable refresh the
// cap a little below it: down to 0.9 of it) while neither the processor nor
// the video card was busy for more than this share of the frame: frames that
// could have come faster waited. Not without the video card's timers (a
// slow card's own time would look like the wait).
inline constexpr double benchmark_vsync_busy_share = 0.8;
[[nodiscard]] bool vsync_capped(const BenchmarkResult& r);
// Its mark: the part's note (an English key for tr(), sent to the site as
// it is).
inline constexpr const char* vsync_note = "The FPS was held at the monitor's refresh rate: vertical sync or a frame cap is on in the video card's settings (NVIDIA, AMD). Turn them off there for the benchmark.";
// The mark: a part's note (an English key for tr(), as the others).
inline constexpr const char* behind_note = "The window was out of focus in part of the measure: Windows may slow a window in the background.";
// The numbers: the upload's note (English, the site translates it) and the
// launcher's and Discord's line (tr()).
[[nodiscard]] std::string behind_numbers_note(const BenchmarkResult& r);
[[nodiscard]] std::string behind_text(const BenchmarkResult& r);

// The window out of focus through the measure (testers 2026-12-21: 81 s of
// 90 behind another window still gave a line for the channel): the measure
// pauses then, the camera held, for at most this share of the measure (9 s
// of 90) in all; past it the frames are measured as before, and the result
// is not for the channel or the site: its message says to measure again
// without switching to other windows. A result of before the pause (no
// paused seconds) keeps its mark (behind_distorts).
inline constexpr double benchmark_pause_share = 0.10;
[[nodiscard]] bool focus_unfit(const BenchmarkResult& r);
struct BenchmarkRun;
[[nodiscard]] bool focus_unfit(const BenchmarkRun& run);
// The out-of-focus seconds of the run's worst part and its measure.
[[nodiscard]] std::string focus_unfit_text(const BenchmarkRun& run);

// A run: the ordinary benchmark's one result, or the full one's parts (the
// A/B run's too: `full` and `ab`).
struct BenchmarkRun {
    bool full = false;
    bool ab = false;
    int seconds = 0; // each part's measure
    std::vector<BenchmarkResult> segments;
    // A full or A/B run left before its end (the game's menu "Stop the
    // benchmark", the window closed): the parts measured so far of
    // `planned`; never sent to the site.
    bool interrupted = false;
    int planned = 0;
};

// What the start menu says when a benchmark's game has ended (launcher.cpp):
// the run read from its file (`written`: the file is there), the game's exit
// code, `close_after` for --run-benchmark. A benchmark's game never closes
// the menu by itself, its menu's "Quit the game" included (an early exit
// is a plain "the run was stopped").
struct BenchmarkEnd {
    std::string status;
    bool quit = false; // the start menu closes after it
};
[[nodiscard]] BenchmarkEnd benchmark_end(const std::optional<BenchmarkRun>& run, bool written, unsigned long code, bool close_after,
                                         const std::string& log_folder);

// The files of a result, beside its text file (bench-....txt): the JSON
// (".json"), the frames ("-frames.csv"), the graph ("-graph.png").
[[nodiscard]] std::filesystem::path benchmark_sibling(const std::filesystem::path& text_file, std::string_view suffix);

// key = value lines, UTF-8; written through a .tmp beside it. The text file
// is the summary (the frames are in the JSON and the CSV).
bool write_benchmark(const std::filesystem::path& file, const BenchmarkResult& result);
bool write_benchmark(const std::filesystem::path& file, const BenchmarkRun& run);
// An ordinary benchmark's text file (a full one's: none).
[[nodiscard]] std::optional<BenchmarkResult> read_benchmark(const std::filesystem::path& file);
// Either kind's text file, without the frames.
[[nodiscard]] std::optional<BenchmarkRun> read_benchmark_summary(const std::filesystem::path& file);
// The JSON ("openrts-bench/2"): the computer, the settings, the summary,
// the passes, the draws, the loading and every frame of each part.
inline constexpr std::string_view benchmark_json_format = "openrts-bench/2";
[[nodiscard]] std::string benchmark_json(const BenchmarkRun& run);
[[nodiscard]] std::optional<BenchmarkRun> parse_benchmark_json(std::string_view text);
bool write_benchmark_json(const std::filesystem::path& file, const BenchmarkRun& run);
[[nodiscard]] std::optional<BenchmarkRun> read_benchmark_json(const std::filesystem::path& file);
// Every frame as CSV: segment, frame, t_s, frame_ms, cpu_ms, gpu_ms (blank:
// not read), draws, dispatches, loading (1: an upload or a compile).
bool write_benchmark_csv(const std::filesystem::path& file, const BenchmarkRun& run);
// All of them but the graph (benchmark_graph.hpp) beside the text file.
bool write_benchmark_files(const std::filesystem::path& text_file, const BenchmarkRun& run);

// benchmarks/ in user_data_directory().
[[nodiscard]] std::filesystem::path benchmark_folder();
// The results kept there (their text files), the newest first.
[[nodiscard]] std::vector<std::filesystem::path> benchmark_files();
// A new result's file there: bench-YYYYMMDD-HHMMSS.txt (the full one's
// bench-YYYYMMDD-HHMMSS-full.txt, the A/B run's -ab.txt).
[[nodiscard]] std::filesystem::path new_benchmark_file(bool full = false, bool ab = false);

// What the frame waited on, by the means: the video card or the processor.
enum class BenchmarkBound { unknown, gpu, cpu };
[[nodiscard]] BenchmarkBound benchmark_bound(const BenchmarkResult& result);

// The message for Discord (well under its 2000 characters) in the menu's
// language; its last line the numbers in one line a program can read.
// `site_url`: the result's page on the benchmark's site (benchmark_site.hpp),
// a line of its own before the last one when it was sent there.
[[nodiscard]] std::string benchmark_discord_text(const BenchmarkResult& result, std::string_view site_url = {});
// A run's: the ordinary one's as above; the full one's a line a part, the
// computer, and the line a program reads.
[[nodiscard]] std::string benchmark_discord_text(const BenchmarkRun& run, std::string_view site_url = {});
// A part's name as shown: "The RTS renderer", "The new renderer, preset
// "High""; shorter in the message and the launcher's table: "RTS renderer",
// "new renderer, High".
[[nodiscard]] std::string benchmark_segment_label(const BenchmarkResult& result);
[[nodiscard]] std::string benchmark_segment_short(const BenchmarkResult& result);
// A pass's key in the line a program reads ("sun shadows' cache": "sun_shadows_cache").
[[nodiscard]] std::string benchmark_pass_key(std::string_view name);
// One of the main pass's groups among the passes (renderer::GpuGroup:
// "main pass - terrain" ...), not a pass of its own.
[[nodiscard]] bool benchmark_pass_is_group(std::string_view name);
// A part's main pass ("main pass"), its groups the costliest first, and
// whether it was split; the costliest passes without the groups.
[[nodiscard]] const BenchmarkPass* benchmark_main_pass(const BenchmarkResult& result);
[[nodiscard]] std::vector<const BenchmarkPass*> benchmark_main_groups(const BenchmarkResult& result);
[[nodiscard]] std::vector<const BenchmarkPass*> benchmark_top_passes(const BenchmarkResult& result, std::size_t most);
// A group's name shown: "terrain" (the name without "main pass - ", through tr()).
[[nodiscard]] std::string benchmark_group_shown(std::string_view name);

// The computer's: the processor's name and logical processors, the memory,
// Windows's version.
struct ComputerInfo {
    std::string cpu; // CPUID's brand string; else Windows's name for it
    std::string cpu_vendor; // BenchmarkResult::cpu_vendor ...
    int cpu_family = 0, cpu_model = 0, cpu_stepping = 0;
    int processors = 0;
    std::uint64_t ram_mb = 0;
    std::string os;
    std::string power; // BenchmarkResult::power
};
[[nodiscard]] ComputerInfo computer_info();
// The process's peak commit (its private memory) and working set, MB.
struct ProcessPeaks {
    std::uint64_t commit_mb = 0, working_set_mb = 0;
};
[[nodiscard]] ProcessPeaks process_peaks();
// Seconds since the process started (the loading's time from the launch).
[[nodiscard]] double process_seconds();

// A frame as the benchmark takes it.
struct BenchmarkFrame {
    double now = 0.0;       // s, the window's clock
    bool loaded = false;    // the start's loading over
    float frame_ms = 0.0f;  // since the frame before
    double cpu_ms = 0.0;    // the CPU's stages but the wait
    double update_ms = 0.0; // of them the scene's update
    double wait_ms = 0.0;   // the wait for the window's image
    double gpu_ms = -1.0;   // the GPU's frame, below 0: not read this frame
    // The CPU's stages this frame, ms, in the order of the recorder's stage
    // names (empty: not measured).
    std::span<const double> stage_ms;
    bool background = false; // the window not in front
    std::uint64_t vram_mb = 0; // the card's memory in use now
    // The GPU's passes read this frame (empty: none read), in the order of
    // the recorder's pass names; below 0: not drawn.
    std::span<const double> pass_ms;
    renderer::GpuWork work; // drawn, dispatched, uploaded, compiled
    bool loading_busy = false; // the loading threads at work (core::load_budget)
};

// The measure's course. The ordinary benchmark: the loading, the warm-up
// (the camera flying), the frames for the scene's seconds, then done. The
// full one: after the loading, for each part its settle (the camera held at
// the flight's start), then its measure (the flight from the start).
class BenchmarkRecorder {
public:
    enum class Phase { loading, warming, settling, measuring, done };
    // What the frame's caller does now.
    enum class Event {
        none,
        settle,  // a part's wait begins (the first's: after the loading): its settings put in place, the camera taken back and held
        measure, // the measure begins: the camera flies from the start
        next,    // a part was measured (fill it) and the next one's wait begins (its settings, the camera back)
        done,    // the last one measured: fill it, write the result
    };
    explicit BenchmarkRecorder(int seconds, std::size_t segments = 1, bool full = false);
    void set_pass_names(std::vector<std::string> names) { pass_names_ = std::move(names); }
    void set_stage_names(std::vector<std::string> names) { stage_names_ = std::move(names); }
    Event frame(const BenchmarkFrame& frame);
    [[nodiscard]] Phase phase() const noexcept { return phase_; }
    [[nodiscard]] bool full() const noexcept { return full_; }
    // The part now (the one settling or measuring; after `next`, the new one).
    [[nodiscard]] std::size_t segment() const noexcept { return segment_; }
    [[nodiscard]] std::size_t segments() const noexcept { return parts_.size(); }
    // 0..1 of the measure.
    [[nodiscard]] double progress(double now) const noexcept;
    // The last frame paused the measure (the window out of focus): the
    // camera held; and the part's pause used up (measured out of focus
    // from then on: focus_unfit).
    [[nodiscard]] bool paused() const noexcept { return paused_; }
    [[nodiscard]] bool pause_spent() const noexcept { return parts_[segment_].pause_spent; }
    // Seconds of the wait so far.
    [[nodiscard]] double settling_for(double now) const noexcept;
    // The part's wait as it ended (from `measure` on), and whether it was cut
    // at benchmark_settle_max_seconds.
    [[nodiscard]] double settled_for() const noexcept { return parts_[segment_].settle_seconds; }
    [[nodiscard]] bool settle_cut() const noexcept { return parts_[segment_].settle_timed_out; }
    [[nodiscard]] int seconds() const noexcept { return seconds_; }
    // A part's frames, means, passes, draws, loading, peaks, its wait and
    // the loading's time into `result`.
    void fill(BenchmarkResult& result, std::size_t segment) const;
    // The ordinary benchmark's (its one part).
    void fill(BenchmarkResult& result) const { fill(result, 0); }

private:
    struct Part {
        std::vector<float> frames;
        double cpu = 0.0, update = 0.0, wait = 0.0, gpu = 0.0, background = 0.0;
        std::vector<double> stages; // the CPU's stages' sums, by stage name
        std::size_t gpu_frames = 0;   // frames with the GPU's frame read
        std::size_t pass_frames = 0;  // frames with its passes read
        std::vector<std::vector<float>> passes; // by pass name; filled up with 0 from the first seen
        std::uint64_t vram_peak = 0;
        double draws = 0.0, dispatches = 0.0;
        std::uint64_t draws_max = 0, dispatches_max = 0;
        BenchmarkLoading loading;
        BenchmarkSeries series;
        double settle_seconds = 0.0;
        bool settle_timed_out = false;
        double paused = 0.0;      // s, the window out of focus, not measured
        bool pause_spent = false; // its share used up
    };
    void record(Part& part, const BenchmarkFrame& frame);

    int seconds_;
    bool full_;
    Phase phase_ = Phase::loading;
    std::vector<Part> parts_;
    std::vector<std::string> pass_names_;
    std::vector<std::string> stage_names_;
    std::size_t segment_ = 0;
    double load_seconds_ = 0.0, warm_until_ = 0.0, start_ = 0.0;
    double settle_start_ = 0.0, last_busy_ = 0.0;
    bool paused_ = false;
};

} // namespace openrts::viewer
