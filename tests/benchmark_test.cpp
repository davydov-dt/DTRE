// The benchmark (viewer/src/benchmark): the frames summarised (FPS, the 1%
// and 0.1% lows, the quantiles), the course of a run (loading, warm-up, the
// measure's seconds) and of the full one (each part's wait and measure), the
// passes, draws and loading summed up, the result's files written and read
// back (the text summary, the JSON, the CSV, the graph's picture), its
// message for Discord under Discord's 2000 characters with the line a
// program reads, the player's settings untouched by the full one; for the
// site (benchmark_site): the upload (the frames in bins, its size), the gzip
// sent, the nick cleaned, the site's link and key kept in the text file, the
// link in the message; the main pass split into its groups (their sum the
// pass's time), the A/B run's parts and settings, its files and message;
// other programs on the video card (gpu_busy): the counters' names read, the
// engines counted, the game's own processes and the compositor left out,
// the check before a start judged, a part's load summed up and marked, kept
// in the files, its names left out of the upload, the numbers in it; the
// window out of focus (2026-12-21): the measure paused up to a tenth of it,
// past that no line for the channel; an integrated card's shared memory, a
// laptop's power, the driver's version, the route's version, the second
// scene (Novokuznetsk at night).
#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <thread>
#include <vector>

#include "../viewer/src/benchmark.hpp"
#include "../viewer/src/benchmark_graph.hpp"
#include "../viewer/src/benchmark_site.hpp"
#include "../viewer/src/debug_view.hpp"
#include "../viewer/src/exit_codes.hpp"
#include "../viewer/src/graphics_settings.hpp"
#include "../viewer/src/ui_text.hpp"
#include "../viewer/src/viewer_state.hpp"

#include <openrts/core/json5.hpp>
#include <openrts/core/zip_archive.hpp>
#include <openrts/formats/png_file.hpp>
#include <openrts/renderer/gpu_pass_timer.hpp>
#include <openrts/renderer/gpu_work.hpp>
#include <openrts/renderer/gpu_work_hooks.hpp>

#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#undef near
#undef far
#endif

namespace {

using namespace openrts::viewer;
namespace fs = std::filesystem;

int failures = 0;

void check(const bool condition, const std::string& what) {
    if (!condition) {
        ++failures;
        std::cerr << "FAILED: " << what << '\n';
    }
}

bool near(const double a, const double b, const double tolerance = 1e-6) { return std::abs(a - b) <= tolerance; }

// Characters as Discord counts them (UTF-8's lead bytes).
std::size_t characters(const std::string& text) {
    return static_cast<std::size_t>(std::count_if(text.begin(), text.end(), [](const char c) { return (static_cast<unsigned char>(c) & 0xC0) != 0x80; }));
}

std::string file_text(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

void frames_summarised() {
    // 1000 frames: 990 of 10 ms, 9 of 20 ms, one of 100 ms.
    std::vector<float> frames(990, 10.0f);
    frames.insert(frames.end(), 9, 20.0f);
    frames.push_back(100.0f);
    const auto s = summarise_frames(frames);
    check(s.frames == 1000, "all the frames counted");
    check(near(s.seconds, (9900.0 + 180.0 + 100.0) / 1000.0), "their time summed");
    check(near(s.fps, 1000.0 / s.seconds), "FPS: the frames over their time");
    // The slowest 10 (1%): 9 x 20 + 100 = 280 ms, a mean of 28 ms.
    check(near(s.low1, 1000.0 / 28.0), "1% low: the slowest tenth of a hundredth's mean");
    // The slowest one (0.1%): 100 ms.
    check(near(s.low01, 10.0), "0.1% low: the slowest frame");
    check(near(s.p50, 10.0) && near(s.p95, 10.0), "the median and P95");
    check(near(s.p99, 20.0), "P99 among the slow ones");
    check(near(s.worst, 100.0), "the worst frame");
    // Nothing, or no time at all: nothing.
    check(summarise_frames({}).frames == 0, "no frames");
    check(summarise_frames({0.0f, -1.0f}).frames == 0, "frames of no time left out");
}

void course() {
    BenchmarkRecorder recorder(10);
    BenchmarkFrame f;
    f.frame_ms = 20.0f;
    f.cpu_ms = 4.0;
    f.update_ms = 1.0;
    f.wait_ms = 15.0;
    f.vram_mb = 1000;
    using Event = BenchmarkRecorder::Event;
    // Loading: nothing counted.
    for (int i = 0; i < 50; ++i) {
        f.now = i * 0.02;
        check(recorder.frame(f) == Event::none, "no end while loading");
    }
    check(recorder.phase() == BenchmarkRecorder::Phase::loading, "loading until the loading's end");
    double t = 1.0;
    f.loaded = true;
    f.now = t;
    recorder.frame(f);
    check(recorder.phase() == BenchmarkRecorder::Phase::warming, "the warm-up after the loading");
    bool ended = false, started = false;
    int measured = 0;
    while (!ended && t < 100.0) {
        t += 0.02;
        f.now = t;
        f.vram_mb = recorder.phase() == BenchmarkRecorder::Phase::measuring && measured == 100 ? 1500 : 1000;
        // Half a second behind another window: the measure paused, not measured.
        f.background = recorder.phase() == BenchmarkRecorder::Phase::measuring && measured < 25;
        if (recorder.phase() == BenchmarkRecorder::Phase::measuring) ++measured;
        const auto event = recorder.frame(f);
        started = started || event == Event::measure;
        check(event != Event::settle && event != Event::next, "no parts' waits in the ordinary one");
        ended = event == Event::done;
    }
    check(started, "the measure's start said");
    check(ended && recorder.phase() == BenchmarkRecorder::Phase::done, "done after the measure's seconds");
    check(t > 1.0 + benchmark_warm_up_seconds + 10.5 - 0.05 && t < 1.0 + benchmark_warm_up_seconds + 10.5 + 0.1,
          "the measure 10 s after the warm-up, and the half second paused");
    check(recorder.frame(f) == Event::none, "nothing after the end");
    BenchmarkResult r;
    recorder.fill(r);
    check(r.frames.frames >= 499 && r.frames.frames <= 502, "about 500 frames of 20 ms in 10 s");
    check(near(r.frames.fps, 50.0, 0.01), "50 FPS");
    check(near(r.cpu_ms, 4.0) && near(r.update_ms, 1.0) && near(r.wait_ms, 15.0), "the stages' means");
    check(r.gpu_ms == 0.0 && !r.gpu_timers && r.passes.empty(), "no GPU time: none read");
    check(near(r.paused_seconds, 0.5, 0.03), "the time paused behind another window");
    check(r.background_seconds == 0.0 && r.behind_frames == 0 && r.series.behind_frames.empty(), "no frame measured out of focus");
    check(!focus_unfit(r), "half a second of ten: fit for the channel");
    check(r.vram_peak_mb == 1500, "the video memory's peak");
    check(r.series.frame_ms.size() == r.frames.frames && r.series.cpu_ms.size() == r.frames.frames, "every frame kept");
    check(std::all_of(r.series.gpu_ms.begin(), r.series.gpu_ms.end(), [](const float ms) { return ms < 0.0f; }), "no GPU frame read in any");
    check(benchmark_bound(r) == BenchmarkBound::gpu, "waiting for the image most of the frame: the video card");
    r.wait_ms = 1.0;
    check(benchmark_bound(r) == BenchmarkBound::cpu, "little waiting: the processor");
    r.gpu_ms = 25.0;
    check(benchmark_bound(r) == BenchmarkBound::gpu, "the GPU's own time longer than the CPU's");
}

// The passes (a mean over the frames read, P95), the draws and the loading
// during the measure, over a full benchmark's three parts: the first waits
// out its uploads, the second is cut at the longest wait, the third quiet.
void full_course() {
    using Event = BenchmarkRecorder::Event;
    BenchmarkRecorder recorder(5, 3, true);
    recorder.set_pass_names({"main pass", "sun shadows", "never drawn"});
    BenchmarkFrame f;
    f.frame_ms = 10.0f;
    f.cpu_ms = 3.0;
    f.loaded = false;
    double t = 0.0;
    const auto step = [&] {
        t += 0.01;
        f.now = t;
        return recorder.frame(f);
    };
    for (int i = 0; i < 20; ++i) check(step() == Event::none, "loading");
    f.loaded = true;
    check(step() == Event::settle, "the first part's wait after the loading");
    check(recorder.phase() == BenchmarkRecorder::Phase::settling && recorder.segment() == 0, "waiting for the first part");
    // 4 s of uploads, then quiet: measured 2 s after the last.
    std::vector<Event> events;
    std::array<double, 3> passes{};
    std::size_t frame = 0;
    std::size_t first_measured = 0;
    double part_start = t;
    double settled[3] = {0, 0, 0};
    while (t < 200.0) {
        const auto seg = recorder.segment();
        const bool waiting = recorder.phase() == BenchmarkRecorder::Phase::settling;
        f.work = {};
        f.loading_busy = false;
        if (waiting && seg == 0 && t - part_start < 4.0) f.work.textures = 1;
        if (waiting && seg == 1) f.loading_busy = true; // never settles: cut at the longest wait
        if (!waiting) {
            // Measured: a draw count of 100 or 300, 5 dispatches; one frame
            // of the first part uploads 2 textures (2 MB) and compiles a
            // pipeline of 12 ms.
            f.work.draws = frame % 2 == 0 ? 100 : 300;
            f.work.dispatches = 5;
            if (seg == 0 && frame == first_measured + 10) {
                f.work.textures = 2;
                f.work.texture_bytes = 2u << 20;
                f.work.pipelines = 1;
                f.work.compile_ms = 12.0;
                f.work.compile_longest_ms = 12.0;
            }
            // The main pass 2 ms every frame, the shadows 1 ms every other.
            passes = {2.0, frame % 2 == 0 ? 1.0 : 0.0, 0.0};
            f.pass_ms = passes;
            f.gpu_ms = 3.0;
        } else {
            f.pass_ms = {};
            f.gpu_ms = -1.0;
        }
        ++frame;
        const auto event = step();
        if (event == Event::none) continue;
        events.push_back(event);
        if (event == Event::measure) {
            settled[seg] = recorder.settled_for();
            first_measured = frame;
        }
        if (event == Event::next) part_start = t;
        if (event == Event::done) break;
    }
    const std::vector<Event> wanted{Event::measure, Event::next, Event::measure, Event::next, Event::measure, Event::done};
    check(events == wanted, "each part waited for, then measured; the last one done");
    check(near(settled[0], 6.0, 0.05), "the first part measured 2 s after its uploads ended");
    check(near(settled[1], benchmark_settle_max_seconds, 0.05), "the second cut at the longest wait");
    check(near(settled[2], benchmark_warm_up_seconds, 0.05), "a quiet one waits the warm-up alone");
    BenchmarkResult a, b, c;
    recorder.fill(a, 0);
    recorder.fill(b, 1);
    recorder.fill(c, 2);
    check(!a.settle_timed_out && b.settle_timed_out && !c.settle_timed_out, "the cut wait said");
    check(a.frames.frames >= 499 && a.frames.frames <= 502 && b.frames.frames >= 499, "each part's 5 s measured");
    check(a.gpu_timers && near(a.gpu_ms, 3.0), "the video card's frame");
    check(a.passes.size() == 2, "the passes drawn, the one never drawn left out");
    if (a.passes.size() == 2) {
        check(a.passes[0].name == "main pass" && near(a.passes[0].mean_ms, 2.0, 1e-4) && near(a.passes[0].p95_ms, 2.0, 1e-4),
              "the costliest first: its mean and P95");
        check(a.passes[1].name == "sun shadows" && near(a.passes[1].mean_ms, 0.5, 0.01) && near(a.passes[1].p95_ms, 1.0, 1e-4),
              "a pass every other frame: half its time as the mean, its time as P95");
    }
    check(near(a.draws.draws, 200.0, 1.0) && a.draws.draws_max == 300, "draws a frame: the mean and the most");
    check(near(a.draws.dispatches, 5.0) && a.draws.dispatches_max == 5, "the dispatches");
    check(a.loading.frames == 1 && a.loading.textures == 2 && a.loading.texture_bytes == (2u << 20) && a.loading.pipelines == 1 &&
              near(a.loading.compile_ms, 12.0) && near(a.loading.compile_longest_ms, 12.0),
          "the loading during the measure: its frame, its uploads and compiles");
    check(a.series.loading_frames.size() == 1 && a.series.loading_frames[0] == 10, "the loading's frame kept for the graph");
    check(b.loading.frames == 0 && b.loading.textures == 0, "the wait's uploads not in the measure");
    check(recorder.frame(f) == Event::none, "nothing after the end");
}

BenchmarkResult sample_result(const std::string& segment, const double fps) {
    BenchmarkResult r;
    r.scene = "uspensk-flight";
    r.version = "0.75.0";
    r.date = "2026-12-20 14:05";
    r.segment = segment;
    r.cpu = "AMD Ryzen 7 9800X3D 8-Core Processor \"X3D\" \\ test";
    r.processors = 16;
    r.ram_mb = 64 * 1024;
    r.os = "Windows 11 25H2 (26200)";
    r.gpu = "NVIDIA GeForce RTX 4070 Ti SUPER";
    r.api = "Vulkan";
    r.driver = "591.44";
    r.vram_mb = 16376;
    r.vram_budget_mb = 15000;
    r.width = 2560;
    r.height = 1440;
    r.window = "borderless";
    r.renderer = segment == "rts" ? "rts" : "new";
    r.preset = segment.starts_with("new-") ? segment.substr(4) : "custom";
    r.aa = "msaa-4";
    r.hdr = true;
    r.grass = r.renderer == "new";
    r.draw_distance = 2500;
    std::vector<float> frames(400, static_cast<float>(1000.0 / fps));
    frames[100] = 40.0f;
    r.frames = summarise_frames(frames);
    r.cpu_ms = 3.5;
    r.update_ms = 1.25;
    r.wait_ms = 0.5;
    r.gpu_ms = 1000.0 / fps - 0.5;
    r.load_seconds = 31.0;
    r.peak_commit_mb = 7000;
    r.peak_working_set_mb = 6000;
    r.vram_peak_mb = 5200;
    r.gpu_timers = true;
    r.passes = {{"main pass", 3.25, 4.5}, {"sun shadows' cache", 1.5, 2.0}, {"TAA", 0.25, 0.5}, {"tone mapping", 0.125, 0.25}};
    r.draws = {.draws = 4321.25, .draws_max = 6000, .dispatches = 12.0, .dispatches_max = 20};
    r.loading = {.textures = 3, .texture_bytes = 3u << 20, .models = 1, .model_bytes = 1u << 20, .pipelines = 2, .shaders = 2,
                 .compile_ms = 30.75, .compile_longest_ms = 20.25, .frames = 2};
    r.settle_seconds = segment == "new-ultra" ? 20.0 : 4.5;
    r.settle_timed_out = segment == "new-ultra";
    if (segment == "new-watt_burning") r.notes = {"This video card has no ray tracing here: the preset's ray effects were not drawn."};
    r.series.frame_ms = frames;
    r.series.cpu_ms.assign(frames.size(), 3.5f);
    r.series.gpu_ms.assign(frames.size(), static_cast<float>(r.gpu_ms));
    r.series.gpu_ms[3] = -1.0f; // not read
    r.series.draws.assign(frames.size(), 4321);
    r.series.dispatches.assign(frames.size(), 12);
    r.series.loading_frames = {100, 101};
    return r;
}

BenchmarkRun full_run() {
    BenchmarkRun run{.full = true, .seconds = 40};
    double fps = 400.0;
    for (const auto& part : full_benchmark_plan()) {
        run.segments.push_back(sample_result(part.key, fps));
        fps *= 0.7;
    }
    return run;
}

void file_and_message(const fs::path& folder) {
    check(!benchmark_scenes().empty(), "a scene at least");
    const auto* scene = benchmark_scene("uspensk-flight");
    check(scene != nullptr && std::string(scene->route) == "Uspensk_RTS", "the Uspensk scene");
    check(benchmark_scene("nowhere") == nullptr, "no such scene");
    if (scene) {
        const auto view = benchmark_view(*scene, "E:/RTS", true);
        check(view.mode == "route" && view.content == "ROUTES/Uspensk_RTS" && view.fly && view.experimental && view.tile_x == scene->tile_x,
              "the scene's view");
        // The full one: further on along the flight, the same height.
        const auto full = benchmark_view(*scene, "E:/RTS", false, true);
        const double dx = (full.tile_x - view.tile_x) * 2048.0 + full.x - view.x;
        const double dz = (full.tile_z - view.tile_z) * 2048.0 + full.z - view.z;
        check(near(std::hypot(dx, dz), scene->speed * scene->full_start_seconds, 0.01) && full.y == view.y && !full.experimental,
              "the full one's start further on");
        check(full.x >= -1024.0 && full.x <= 1024.0 && full.z >= -1024.0 && full.z <= 1024.0, "in its tile");
    }
    // An older result (format 1, no passes) still read, its line as before.
    {
        const auto old = folder / "bench-20261215-140500.txt";
        std::ofstream(old, std::ios::binary) << "format = 1\nscene = uspensk-flight\nversion = 0.74.0\ndate = 2026-12-15 14:05\n"
                                                "cpu = AMD FX(tm)-8370 Eight-Core Processor\nprocessors = 8\nram_mb = 16384\napi = Vulkan\n"
                                                "gpu = NVIDIA GeForce GTX 750 Ti\nwidth = 1920\nheight = 1080\nwindow = fullscreen\n"
                                                "renderer = rts\npreset = medium\naa = msaa-4\nframes = 3000\nseconds = 48\nfps = 62.5\n";
        const auto back = read_benchmark(old);
        check(back && back->format == 1 && near(back->frames.fps, 62.5) && back->passes.empty(), "a format 1 result read");
        if (back) {
            const auto message = benchmark_discord_text(*back);
            check(message.find("`openrts-bench 1 uspensk-flight 0.74.0 vulkan rts 1920x1080 preset=medium aa=msaa-4 fps=62.5") != std::string::npos,
                  "a format 1 result's line as before");
            check(message.find("draws=") == std::string::npos, "no draws in a format 1 line");
        }
    }
    // Format 2: everything in the text file, the JSON, the CSV.
    const auto r = sample_result("", 120.0);
    const auto file = folder / "bench-20261220-140500.txt";
    const BenchmarkRun normal{.full = false, .seconds = 90, .segments = {r}};
    check(write_benchmark_files(file, normal), "the result's files written");
    check(fs::is_regular_file(benchmark_sibling(file, ".json")) && fs::is_regular_file(benchmark_sibling(file, "-frames.csv")),
          "the JSON and the CSV beside it");
    const auto back = read_benchmark(file);
    check(back.has_value(), "the result read back");
    if (back) {
        check(back->cpu == r.cpu && back->scene == r.scene && back->api == "Vulkan" && back->driver == "591.44" && back->window == "borderless",
              "the names");
        check(back->processors == 16 && back->ram_mb == r.ram_mb && back->vram_mb == 16376 && back->width == 2560, "the numbers");
        check(near(back->frames.fps, r.frames.fps, 0.01) && near(back->frames.p99, r.frames.p99, 0.001) && back->frames.frames == 400, "the frames");
        check(back->gpu_timers && back->passes.size() == 4 && back->passes[1].name == "sun shadows' cache" && near(back->passes[1].mean_ms, 1.5) &&
                  near(back->passes[0].p95_ms, 4.5),
              "the passes in the text file");
        check(near(back->draws.draws, 4321.25, 0.1) && back->draws.draws_max == 6000 && back->draws.dispatches_max == 20, "the draws");
        check(back->loading.textures == 3 && back->loading.texture_bytes == (3u << 20) && back->loading.frames == 2 &&
                  near(back->loading.compile_longest_ms, 20.25),
              "the loading");
        const auto message = benchmark_discord_text(*back);
        check(characters(message) < 2000, "under Discord's 2000 characters");
        check(message.find("NVIDIA GeForce RTX 4070 Ti SUPER") != std::string::npos, "the card in the message");
        check(message.find("`openrts-bench 2 uspensk-flight 0.75.0 vulkan new 2560x1440 preset=custom aa=msaa-4 fps=") != std::string::npos,
              "the line a program reads");
        check(message.find(" draws=4321 dispatches=12 top=main_pass:3.25,sun_shadows_cache:1.50,taa:0.25 uploads=4 compiles=4 compile_ms=31 "
                           "loading_frames=2`") != std::string::npos,
              "its new keys");
        std::cout << "--- the message (normal) ---\n" << message << "\n";
    }
    const auto csv = file_text(benchmark_sibling(file, "-frames.csv"));
    check(std::count(csv.begin(), csv.end(), '\n') == 401, "a CSV line a frame and the header");
    check(csv.find("normal,3,") != std::string::npos && csv.find(",,4321,12,0,1\n") != std::string::npos, "a frame without the GPU's time blank");
    check(csv.find("normal,100,") != std::string::npos && csv.find(",4321,12,1,1\n") != std::string::npos, "the loading's frames marked");
}

void json_round_trip(const fs::path& folder) {
    const auto run = full_run();
    const auto file = folder / "bench-20261220-150000-full.txt";
    check(write_benchmark_files(file, run), "the full run's files written");
    const auto json = read_benchmark_json(benchmark_sibling(file, ".json"));
    check(json.has_value(), "the JSON read back");
    if (json) {
        check(json->full && json->seconds == 40 && json->segments.size() == run.segments.size(), "the run");
        for (std::size_t i = 0; i < json->segments.size() && i < run.segments.size(); ++i) {
            const auto& a = run.segments[i];
            const auto& b = json->segments[i];
            const std::string part = " (" + a.segment + ")";
            check(b.segment == a.segment && b.cpu == a.cpu && b.gpu == a.gpu && b.os == a.os && b.driver == a.driver, "names" + part);
            check(b.width == a.width && b.renderer == a.renderer && b.preset == a.preset && b.aa == a.aa && b.hdr && b.window == a.window,
                  "settings" + part);
            check(b.frames.frames == a.frames.frames && near(b.frames.fps, a.frames.fps, 1e-3) && near(b.frames.low1, a.frames.low1, 1e-3) &&
                      near(b.frames.p99, a.frames.p99, 1e-3),
                  "summary" + part);
            check(near(b.cpu_ms, a.cpu_ms, 1e-3) && near(b.gpu_ms, a.gpu_ms, 1e-3) && b.vram_peak_mb == a.vram_peak_mb && b.vram_mb == a.vram_mb,
                  "means" + part);
            check(b.passes.size() == a.passes.size() && b.passes[0].name == a.passes[0].name && near(b.passes[1].p95_ms, a.passes[1].p95_ms, 1e-3),
                  "passes" + part);
            check(near(b.draws.draws, a.draws.draws, 0.01) && b.draws.draws_max == a.draws.draws_max, "draws" + part);
            check(b.loading.texture_bytes == a.loading.texture_bytes && b.loading.shaders == a.loading.shaders &&
                      near(b.loading.compile_ms, a.loading.compile_ms, 1e-2),
                  "loading" + part);
            check(b.settle_timed_out == a.settle_timed_out && near(b.settle_seconds, a.settle_seconds, 0.01) && b.notes == a.notes, "settle" + part);
            check(b.series.frame_ms.size() == a.series.frame_ms.size() && near(b.series.frame_ms[100], 40.0, 1e-3) &&
                      near(b.series.frame_ms[5], a.series.frame_ms[5], 1e-3),
                  "frames" + part);
            check(b.series.gpu_ms.size() == a.series.gpu_ms.size() && b.series.gpu_ms[3] < 0.0f && b.series.gpu_ms[4] > 0.0f,
                  "a frame's GPU time not read: null and back" + part);
            check(b.series.draws == a.series.draws && b.series.loading_frames == a.series.loading_frames, "draws and loading frames" + part);
        }
    }
    // The text summary of a full one: its parts, no frames.
    const auto summary = read_benchmark_summary(file);
    check(summary && summary->full && summary->segments.size() == run.segments.size(), "the full run's summary read back");
    if (summary && summary->segments.size() == run.segments.size()) {
        check(summary->segments[4].segment == "new-ultra" && summary->segments[4].settle_timed_out && summary->segments[4].cpu == run.segments[0].cpu,
              "a part's keys and the computer's");
        check(summary->segments[5].notes == run.segments[5].notes, "a part's notes");
        check(summary->segments[0].series.frame_ms.empty(), "no frames in the text file");
    }
    check(!read_benchmark(file).has_value(), "a full one is no ordinary result");
    check(!parse_benchmark_json("{\"format\":\"openrts-bench/9\",\"segments\":[]}").has_value(), "another format refused");
    check(!parse_benchmark_json("not json").has_value(), "not JSON refused");
}

void full_message() {
    auto run = full_run();
    // The longest names a computer may give.
    for (auto& part : run.segments) {
        part.cpu = std::string(120, 'C');
        part.gpu = std::string(120, 'G');
        part.os = std::string(60, 'W');
        part.driver = std::string(40, 'D');
        part.notes.push_back("The new renderer does not draw with OpenGL: the RTS renderer alone was measured.");
        part.notes.push_back("The RTS renderer's video memory includes the new renderer's textures, loaded for the parts after it.");
        part.settle_timed_out = true;
        part.background_seconds = 3.0;
    }
    // In either language (Russian's words are the longer).
    set_ui_language(openrts::ui::UiLanguage::english);
    const auto english = benchmark_discord_text(run);
    check(characters(english) < 2000, "the full one's message in English under 2000 characters (" + std::to_string(characters(english)) + ")");
    set_ui_language(openrts::ui::UiLanguage::russian);
    const auto message = benchmark_discord_text(run);
    check(characters(message) < 2000, "the full one's message under Discord's 2000 characters with every part (" + std::to_string(characters(message)) + ")");
    check(std::count(message.begin(), message.end(), '\n') >= static_cast<long long>(run.segments.size()) + 3, "a line a part");
    check(message.find("`openrts-bench-full 2 uspensk-flight 0.75.0 vulkan 2560x1440 aa=msaa-4 s=40 rts=") != std::string::npos,
          "the full one's line a program reads");
    check(message.find(" new-watt_burning=") != std::string::npos && message.find(" threads=16 ram=65536`") != std::string::npos, "every part in it");
    std::cout << "--- the message (full, longest names) " << characters(message) << " characters ---\n";
    std::cout << benchmark_discord_text(full_run()) << "\n";
    check(full_benchmark_plan().size() == 6 && std::string(full_benchmark_plan()[0].key) == "rts" && full_benchmark_plan(false).size() == 1,
          "the parts: RTS, then the five presets; RTS alone on OpenGL");
    check(full_benchmark_minutes() >= 4 && full_benchmark_minutes() <= 7, "about 5-7 minutes");
    // With the site's link (the longest a page's may be): still under 2000.
    const std::string link = "https://bench.openrts.dev/r/2026-12-20-k7x2q";
    const auto linked = benchmark_discord_text(run, link);
    check(characters(linked) < 2000, "the full one's message with the site's link under 2000 characters (" + std::to_string(characters(linked)) + ")");
    check(linked.find("На сайте: " + link) != std::string::npos, "the link in the full one's message");
    check(linked.rfind("`openrts-bench-full 2 ") > linked.find(link), "the line a program reads still the last");
}

void graph(const fs::path& folder) {
    BenchmarkSeries s;
    s.frame_ms.assign(1000, 10.0f);
    s.frame_ms[500] = 50.0f;
    s.cpu_ms.assign(1000, 4.0f);
    s.gpu_ms.assign(1000, -1.0f);
    s.gpu_ms[10] = 8.0f;
    s.loading_frames = {700};
    const auto g = benchmark_graph(s, 100);
    check(g.frame_ms.size() == 100 && near(g.seconds, (999 * 10.0 + 50.0) / 1000.0, 1e-3), "a column a pixel, the measure's time");
    check(*std::max_element(g.frame_ms.begin(), g.frame_ms.end()) == 50.0f, "a spike kept in its column");
    check(std::count(g.loading.begin(), g.loading.end(), 1) == 1, "the loading's frame marked");
    check(std::count_if(g.gpu_ms.begin(), g.gpu_ms.end(), [](const float ms) { return !std::isnan(ms); }) == 1, "the GPU's times where read");
    check(g.top_ms >= 13.0f && g.step_ms > 0.0f, "the scale over the frames");
    const auto png = folder / "bench-20261220-150000-full-graph.png";
    check(write_benchmark_graph(png, full_run()), "the graph's picture written");
    const auto image = openrts::formats::decode_png_path(png);
    check(image.ok() && image.image->width == 1200 && image.image->height > 6 * 200, "a PNG, a graph a part");
}

// The draws counted on any thread, taken once.
void gpu_work() {
    static_cast<void>(openrts::renderer::take_gpu_work());
    std::vector<std::thread> threads;
    for (int i = 0; i < 4; ++i)
        threads.emplace_back([] {
            for (int k = 0; k < 1000; ++k) openrts::renderer::work::add_draws(1);
            openrts::renderer::work::add_dispatches(3);
        });
    for (auto& thread : threads) thread.join();
    openrts::renderer::count_texture_upload(1024);
    openrts::renderer::count_model_upload(2048);
    const auto work = openrts::renderer::take_gpu_work();
    check(work.draws == 4000 && work.dispatches == 12, "the draws of every thread, those of threads ended too");
    check(work.textures == 1 && work.texture_bytes == 1024 && work.models == 1 && work.model_bytes == 2048 && work.loading(), "the uploads");
    const auto again = openrts::renderer::take_gpu_work();
    check(again.draws == 0 && again.textures == 0 && !again.loading(), "taken once");
}

// The full benchmark's settings: the game's defaults and the part's preset,
// the player's texture loading; the player's file untouched while frozen.
void settings_kept(const fs::path& folder) {
    GraphicsSettings player;
    player.msaa = 8;
    player.hdr = false;
    player.experimental = false;
    player.effects.temporal_aa = true;
    player.texture_size = 1024;
    player.compress_textures = 0;
    player.smooth_train_textures = true;
    const auto kept = player;
    const auto plan = full_benchmark_plan();
    const auto ultra = full_benchmark_settings(plan[4], player);
    check(ultra.experimental && ultra.msaa == 4 && ultra.hdr && !ultra.hdr_output && !ultra.effects.temporal_aa, "the same rule for every computer");
    check(ultra.texture_size == 1024 && ultra.compress_textures == 0 && ultra.smooth_train_textures, "the player's texture loading");
    check(matching_graphics_preset(ultra) == GraphicsPreset::ultra, "the part's preset");
    const auto rts = full_benchmark_settings(plan[0], player);
    check(!rts.experimental && rts.msaa == 4 && rts.hdr, "the RTS part");
    check(player.msaa == kept.msaa && player.effects.temporal_aa && player.texture_size == 1024, "the player's settings object untouched");
    // The state: written before, frozen from here on (the process's rest).
    check(user_data_directory() == folder / "openRTS", "a scratch user folder");
    remember("benchmark_test", "before");
    remember("experimental", "0");
    const auto state = user_data_directory() / "viewer_state.ini";
    const auto before = file_text(state);
    check(before.find("benchmark_test=before") != std::string::npos, "written while not frozen");
    freeze_remembered();
    check(remembered_frozen(), "frozen");
    remember("benchmark_test", "after");
    remember("experimental", "1");
    auto settings = load_graphics_settings();
    auto changed = settings;
    changed.world_draw_distance = 3210.0f;
    save_graphics_settings(changed, settings);
    apply_settings_defaults();
    check(remembered("benchmark_test") == "after" && remembered("experimental") == "1", "this run reads what it remembered");
    check(load_graphics_settings().world_draw_distance == 3210.0f, "the settings as switched, in this run");
    check(file_text(state) == before, "the file byte for byte as before");
}


// The main pass by its groups: the timestamps' split sums to the pass, and
// the recorder keeps the groups as passes of their own, apart from the
// costliest passes.
void main_pass_split() {
    using openrts::renderer::GpuGroup;
    using openrts::renderer::gpu_group_count;
    std::array<double, gpu_group_count> ms{};
    std::array<bool, gpu_group_count> seen{};
    // A pass of 1000 to 3000 ticks (1 ns each): the sky from 1100, the
    // terrain from 1300, a mark not written, the trains from 2000, the end
    // part (the rest) from 2900; a mark past the end clamped.
    const std::array<std::uint64_t, 6> ticks{1100, 1300, 0, 2000, 2900, 3500};
    const std::array<GpuGroup, 6> groups{GpuGroup::sky, GpuGroup::terrain, GpuGroup::water, GpuGroup::trains, GpuGroup::rest, GpuGroup::cab};
    openrts::renderer::add_group_times(1000, 3000, ticks, groups, 1.0, ms, seen);
    const auto at = [](const GpuGroup g) { return static_cast<std::size_t>(g); };
    double sum = 0.0;
    for (const double v : ms) sum += v;
    check(near(sum, 2000.0 / 1e6, 1e-12), "the groups sum to the pass's time");
    check(near(ms[at(GpuGroup::rest)], 200.0 / 1e6, 1e-12), "the start to the first mark and the end part: the rest");
    check(near(ms[at(GpuGroup::sky)], 200.0 / 1e6, 1e-12) && near(ms[at(GpuGroup::terrain)], 700.0 / 1e6, 1e-12) &&
              near(ms[at(GpuGroup::trains)], 900.0 / 1e6, 1e-12),
          "each mark to the next");
    check(!seen[at(GpuGroup::water)] && seen[at(GpuGroup::cab)] && ms[at(GpuGroup::cab)] == 0.0, "a mark not written skipped, one past the end clamped");
    ms = {};
    seen = {};
    openrts::renderer::add_group_times(1000, 1000, ticks, groups, 1.0, ms, seen);
    check(std::none_of(seen.begin(), seen.end(), [](const bool s) { return s; }), "a pass not timed: no groups");

    // The recorder: the main pass and its groups as the window gives them.
    std::vector<std::string> names{"main pass", "sun shadows"};
    for (std::size_t i = 0; i < gpu_group_count; ++i) names.emplace_back(openrts::renderer::gpu_group_name(static_cast<GpuGroup>(i)));
    BenchmarkRecorder recorder(2, 1, true);
    recorder.set_pass_names(names);
    std::vector<double> pass_ms(names.size(), 0.0);
    pass_ms[0] = 2.0;
    pass_ms[1] = 1.5;
    pass_ms[2 + at(GpuGroup::terrain)] = 0.75;
    pass_ms[2 + at(GpuGroup::models)] = 0.5;
    pass_ms[2 + at(GpuGroup::trains)] = 0.5;
    pass_ms[2 + at(GpuGroup::rest)] = 0.25;
    BenchmarkFrame f;
    f.frame_ms = 5.0f;
    f.loaded = true;
    f.gpu_ms = 4.0;
    f.pass_ms = pass_ms;
    double t = 0.0;
    for (int i = 0; i < 2000; ++i) {
        t += 0.005;
        f.now = t;
        if (recorder.frame(f) == BenchmarkRecorder::Event::done) break;
    }
    BenchmarkResult r;
    recorder.fill(r, 0);
    const auto* main = benchmark_main_pass(r);
    const auto parts = benchmark_main_groups(r);
    double groups_sum = 0.0;
    for (const auto* g : parts) groups_sum += g->mean_ms;
    check(main && near(main->mean_ms, 2.0, 1e-4), "the main pass");
    check(parts.size() == 4 && parts.front()->name == "main pass - terrain", "its groups, the costliest first");
    check(main && near(groups_sum, main->mean_ms, 1e-3), "the groups' sum the main pass");
    const auto top = benchmark_top_passes(r, 3);
    check(top.size() == 2 && top[0]->name == "main pass" && top[1]->name == "sun shadows", "the costliest passes without the groups");
    set_ui_language(openrts::ui::UiLanguage::russian);
    check(benchmark_group_shown("main pass - terrain") == "земля", "a group's short name in Russian");
    check(std::string(tr("main pass - trains")) == "основной проход - поезда", "a group's full name in Russian");
    r.scene = "uspensk-flight";
    r.version = "0.75.0";
    r.format = 2;
    const auto message = benchmark_discord_text(r);
    check(message.find("Из основного прохода, мс: земля 0.75") != std::string::npos, "the groups' line in the message");
    check(message.find(" main=terrain:0.75,") != std::string::npos, "the groups in the line a program reads");
    check(message.find("основной проход - земля") == std::string::npos, "no group among the costliest passes");
    set_ui_language(openrts::ui::UiLanguage::english);
}

// The A/B run: High, then one change a part; the same course as the full
// one; its settings from the player's untouched; its files and message.
BenchmarkRun ab_run() {
    BenchmarkRun run{.full = true, .ab = true, .seconds = 30};
    double fps = 300.0;
    for (const auto& part : ab_benchmark_plan()) {
        auto r = sample_result(part.key, fps);
        r.renderer = "new";
        r.preset = "high";
        r.passes = {{"main pass", 2.5, 3.0},
                    {"main pass - terrain", 0.75, 1.0},
                    {"main pass - opaque models", 0.5, 0.75},
                    {"main pass - grass", part.change == AbChange::no_grass ? 0.0 : 0.5, 0.5},
                    {"sun shadows", 0.75, 1.0}};
        std::erase_if(r.passes, [](const BenchmarkPass& p) { return p.mean_ms <= 0.0; });
        run.segments.push_back(std::move(r));
        fps += 10.0;
    }
    return run;
}

void ab_course(const fs::path& folder) {
    const auto plan = ab_benchmark_plan();
    check(plan.size() == 10 && std::string(plan.front().key) == "high" && plan.front().change == AbChange::none, "the baseline first");
    check(plan.back().change == AbChange::no_msaa && ab_benchmark_plan(false).size() == 9, "without MSAA last (its own start), left out of the first");
    int sizes = 0;
    for (const auto& part : plan) sizes += part.change == AbChange::render_height ? part.render_height : 0;
    check(sizes == 720 + 1080 + 1440, "the three render sizes");
    check(ab_part("no-prepass") && ab_part("no-prepass")->change == AbChange::no_prepass && !ab_part("nothing"), "a part by its key");
    check(ab_benchmark_minutes() >= 7 && ab_benchmark_minutes() <= 10, "about 7-10 minutes with 30 s parts and two warm-up laps");
    // Its settings: High as the full one's, one change each; the player's kept.
    GraphicsSettings player;
    player.msaa = 2;
    player.effects.temporal_aa = true;
    player.texture_size = 2048;
    player.grass = false;
    const auto kept = player;
    const auto base = ab_benchmark_settings(plan.front(), player);
    check(base.experimental && base.msaa == 4 && base.hdr && !base.effects.temporal_aa && matching_graphics_preset(base) == GraphicsPreset::high,
          "the baseline: High, MSAA 4x, HDR, no TAA");
    check(base.texture_size == 2048, "the player's texture loading");
    for (const auto& part : plan) {
        const auto s = ab_benchmark_settings(part, player);
        int differences = 0;
        differences += s.grass != base.grass;
        differences += s.msaa != base.msaa;
        differences += s.effects.material_view != base.effects.material_view;
        differences += s.effects.shadows != base.effects.shadows;
        const bool window_part = part.change == AbChange::none || part.change == AbChange::no_textures || part.change == AbChange::no_prepass ||
                                 part.change == AbChange::render_height;
        check(window_part ? differences == 0 : differences == 1, std::string("one change in the settings: ") + part.key);
    }
    check(!ab_benchmark_settings(*ab_part("no-grass"), player).grass && ab_benchmark_settings(*ab_part("no-msaa"), player).msaa == 1 &&
              ab_benchmark_settings(*ab_part("flat-pixels"), player).effects.material_view == 1,
          "the changes themselves");
    const auto shadows = ab_benchmark_settings(*ab_part("no-shadows"), player);
    check(!shadows.effects.shadows && !shadows.effects.cab_shadows && shadows.effects.lamp_shadows == 0 && !shadows.cloud_shadows, "no shadows of any kind");
    check(player.msaa == kept.msaa && player.effects.temporal_aa && !player.grass, "the player's settings object untouched");

    // The course: the full one's (a wait, then the measure, each part).
    using Event = BenchmarkRecorder::Event;
    BenchmarkRecorder recorder(1, plan.size() - 1, true);
    BenchmarkFrame f;
    f.frame_ms = 10.0f;
    f.loaded = true;
    std::vector<Event> events;
    for (double t = 0.01; t < 200.0; t += 0.01) {
        f.now = t;
        const auto event = recorder.frame(f);
        if (event != Event::none) events.push_back(event);
        if (event == Event::done) break;
    }
    check(events.size() == 2 * (plan.size() - 1) + 1 && events.front() == Event::settle && events.back() == Event::done,
          "a wait and a measure a part (" + std::to_string(events.size()) + " events)");

    // Its files: kind ab in the text, the JSON, the summary; the graph.
    const auto run = ab_run();
    const auto file = folder / "bench-20261220-160000-ab.txt";
    check(write_benchmark_files(file, run), "the A/B run's files written");
    const auto summary = read_benchmark_summary(file);
    check(summary && summary->full && summary->ab && summary->segments.size() == plan.size(), "the text summary: an A/B run");
    const auto json = read_benchmark_json(benchmark_sibling(file, ".json"));
    check(json && json->ab && json->full && json->segments.size() == plan.size() && json->segments.back().segment == "no-msaa", "the JSON: an A/B run");
    check(json && benchmark_main_groups(json->segments.front()).size() == 3, "the groups kept as passes in the JSON");
    check(benchmark_json(run).find("\"kind\":\"ab\"") != std::string::npos, "kind ab");
    check(new_benchmark_file(true, true).filename().string().ends_with("-ab.txt"), "its file's name");
    check(write_benchmark_graph(benchmark_sibling(file, "-graph.png"), run), "the A/B run's graph");
    // The second start's part added to the first's (window_viewer.cpp).
    auto first = *json;
    first.segments.pop_back();
    check(write_benchmark_files(file, first) && read_benchmark_json(benchmark_sibling(file, ".json"))->segments.size() == plan.size() - 1,
          "the first start's parts");
    // The site does not take an A/B run.
    std::string why;
    check(!benchmark_upload_json(benchmark_json(run), &why) && !why.empty(), "not sent to the site");

    // Its message: a line a part with its difference, under 2000 characters.
    for (const auto language : {openrts::ui::UiLanguage::english, openrts::ui::UiLanguage::russian}) {
        set_ui_language(language);
        auto longest = run;
        for (auto& part : longest.segments) {
            part.cpu = std::string(120, 'C');
            part.gpu = std::string(120, 'G');
            part.settle_timed_out = true;
        }
        const auto message = benchmark_discord_text(longest);
        check(characters(message) < 2000, "the A/B message under 2000 characters (" + std::to_string(characters(message)) + ")");
        check(message.find("`openrts-bench-ab 2 uspensk-flight 0.75.0 vulkan 2560x1440 s=30 high=") != std::string::npos &&
                  message.find(" no-msaa=") != std::string::npos,
              "the A/B line a program reads, every part");
    }
    set_ui_language(openrts::ui::UiLanguage::russian);
    const auto message = benchmark_discord_text(run);
    {
        // Faster than the baseline: a difference below 0, in ms and %.
        const auto at = message.find("без травы: FPS **");
        const auto line = at == std::string::npos ? std::string{} : message.substr(at, message.find('\n', at) - at);
        check(line.find(" мс (-0.") != std::string::npos && line.find(" %)") != std::string::npos, "a part's difference from the baseline: " + line);
    }
    check(message.find("Основной проход базы, мс: земля 0.75") != std::string::npos, "the baseline's main pass by its groups");
    std::cout << "--- the A/B message " << characters(message) << " characters ---\n" << message << "\n";
    set_ui_language(openrts::ui::UiLanguage::english);
}

// The upload (benchmark_upload_json): a full run as the real one, 40 s
// parts at up to 600 FPS, sent as bins of a quarter second.
void upload_document(const fs::path& folder) {
    using openrts::core::json5::Value;
    auto run = full_run();
    double fps = 600.0;
    std::size_t total = 0;
    for (auto& part : run.segments) {
        const auto n = static_cast<std::size_t>(fps * 40.0);
        std::vector<float> frames(n, static_cast<float>(1000.0 / fps));
        frames[n / 2] = 45.0f;
        part.frames = summarise_frames(frames);
        part.series.frame_ms = frames;
        part.series.cpu_ms.assign(n, 1.25f);
        part.series.gpu_ms.assign(n, static_cast<float>(800.0 / fps));
        part.series.gpu_ms[0] = -1.0f; // not read
        part.series.draws.assign(n, 4000);
        part.series.dispatches.assign(n, 12);
        part.series.loading_frames = {n / 2, n / 2 + 1};
        part.loading.frames = 2;
        total += n;
        fps *= 0.75;
    }
    const auto file = folder / "bench-20261220-170000-full.txt";
    check(write_benchmark_files(file, run), "the big full run's files written");
    const auto source = file_text(benchmark_sibling(file, ".json"));
    std::string why;
    const auto upload = benchmark_upload_json(source, &why);
    check(upload.has_value(), "the upload made (" + why + ")");
    if (!upload) return;
    std::cout << "--- the upload: " << total << " frames, the result's JSON " << source.size() << " bytes, the upload " << upload->size()
              << " bytes, gzip " << gzip_bytes(*upload).size() << " ---\n";
    check(upload->size() < 80000 && upload->size() * 20 < source.size(), "the upload is small: the bins, not the frames");
    check(upload->size() <= benchmark_site_most_bytes, "under the site's cap");
    const auto parsed = openrts::core::json5::parse(*upload);
    check(parsed.ok() && parsed.value->is_object(), "the upload is JSON");
    if (!parsed.ok()) return;
    const auto& root = *parsed.value;
    check(root.find("format") && root.find("format")->string == benchmark_upload_format, "its format");
    check(root.members.size() == 8 && root.members[7].first == "segments", "the result's keys, in their order");
    const auto* parts = root.find("segments");
    check(parts && parts->items.size() == run.segments.size(), "every part");
    if (!parts) return;
    for (std::size_t i = 0; i < parts->items.size(); ++i) {
        const auto& part = parts->items[i];
        const auto& source_part = run.segments[i];
        const std::string at = "part " + std::to_string(i) + ": ";
        check(!part.find("frames") && part.find("series") && part.members.back().first == "series", at + "the frames replaced by the series, in their place");
        const auto* se = part.find("series");
        if (!se) continue;
        const auto& n = se->find("frames")->items;
        check(se->find("bin_s")->number == 0.25 && (n.size() == 160 || n.size() == 161), at + "40 s in quarter seconds (" + std::to_string(n.size()) + " bins)");
        std::size_t frames = 0, loading = 0, gpu = 0;
        bool ordered = true, long_one = false;
        for (std::size_t c = 0; c < n.size(); ++c) {
            frames += static_cast<std::size_t>(n[c].number);
            loading += static_cast<std::size_t>(se->find("loading")->items[c].number);
            gpu += static_cast<std::size_t>(se->find("gpu_frames")->items[c].number);
            if (n[c].number == 0) continue;
            const double lo = se->find("min_ms")->items[c].number, hi = se->find("max_ms")->items[c].number;
            const double mean = se->find("mean_ms")->items[c].number;
            ordered = ordered && lo <= mean + 0.011 && mean <= hi + 0.011;
            long_one = long_one || hi == 45.0;
        }
        check(frames == source_part.frames.frames, at + "the bins hold every frame");
        check(loading == 2 && gpu == source_part.series.frame_ms.size() - 1, at + "the loading frames and the frames with the video card's time");
        check(ordered && long_one, at + "each bin's mean between its fastest and slowest; the long frame kept as a bin's slowest");
        check(se->find("gpu_ms")->items[0].is_number() && se->find("cpu_ms")->items[1].number == 1.25, at + "the means");
    }
    check(!benchmark_upload_json(R"({"format":"openrts-bench/1","segments":[]})"), "another format is not sent");
    check(!benchmark_upload_json("not json"), "a broken file is not sent");
}

// The benchmark's site (benchmark_site.cpp): what the game sends and keeps.
void site(const fs::path& folder) {
    // The gzip sent: read back the same by an ordinary gzip reader (the
    // site's DecompressionStream): the header, the deflate, the CRC, the size.
    std::string json = "{\"format\":\"openrts-bench/2\",\"frames\":[";
    for (int i = 0; i < 20000; ++i) json += std::to_string(4.0 + (i % 7) * 0.125) + ",";
    json += "0]}";
    const auto packed = gzip_bytes(json);
    check(packed.size() > 18 && static_cast<unsigned char>(packed[0]) == 0x1f && static_cast<unsigned char>(packed[1]) == 0x8b && packed[2] == 8,
          "gzip's header");
    check(packed.size() < json.size() / 3, "gzip packs the frames (" + std::to_string(packed.size()) + " of " + std::to_string(json.size()) + ")");
    if (packed.size() > 18) {
        const auto tail = [&](const std::size_t at) {
            std::uint32_t v = 0;
            for (int k = 3; k >= 0; --k) v = (v << 8) | static_cast<unsigned char>(packed[packed.size() - at + static_cast<std::size_t>(k)]);
            return v;
        };
        check(tail(8) == openrts::core::crc32_of(json) && tail(4) == static_cast<std::uint32_t>(json.size()), "gzip's CRC and size");
        std::string error;
        const auto body = std::string_view(packed).substr(10, packed.size() - 18);
        const auto back = openrts::core::decompress_bytes(body, openrts::core::ZipMethod::deflate, json.size(), error);
        check(back && *back == json, "gzip's deflate read back the same");
    }
    check(!gzip_bytes("").empty(), "an empty text packs too");

    // The nick: no markdown, no mentions, no links; at most 32 characters.
    check(benchmark_site_nick("  Vlad_test  ") == "Vlad_test", "a plain nick kept, the spaces round it dropped");
    check(benchmark_site_nick("@everyone **bold** [x](http://e.x)") == "everyone bold xhttpex", "no @, markdown or link's punctuation");
    check(benchmark_site_nick("Машинист   ЧС7-221") == "Машинист ЧС7-221", "Cyrillic kept, runs of spaces as one");
    check(benchmark_site_nick(std::string(40, 'a')) == std::string(32, 'a'), "at most 32 characters");
    check(benchmark_site_nick(std::string("\xff\xfe") + "ok") == "ok", "broken UTF-8 dropped");
    check(benchmark_site_nick("`code` <b>") == "code b", "no backticks or tags");

    // The address: the default, a given one, a local one; a slash at the end dropped.
    check(benchmark_site_address("ftp://bench.openrts.dev") == benchmark_site_default, "not https: the default address");
    check(benchmark_site_address("http://127.0.0.1:8787/") == "http://127.0.0.1:8787", "a local address for tests");
    check(benchmark_site_address("http://example.com") == benchmark_site_default, "plain http elsewhere: the default");
    check(benchmark_site_host("https://bench.openrts.dev") == "bench.openrts.dev" && benchmark_site_host("http://127.0.0.1:8787") == "127.0.0.1:8787",
          "the host on the button");

    // The link kept in the result's text file, the key apart in the keys
    // folder (result files get sent around; the key deletes the result).
    const auto file = folder / "bench-20261220-160000.txt";
    const auto keys = folder / "site_keys";
    const std::string plain = "format = openrts-bench/2\nfps = 250.0\n";
    {
        std::ofstream out(file, std::ios::binary);
        out << plain;
    }
    BenchmarkUpload upload{"https://bench.openrts.dev", "2026-12-20-k7x2q", "https://bench.openrts.dev/r/2026-12-20-k7x2q",
                           "Abcdefghijklmnopqrstuvwxyz0123456789_-ABCDEFG"};
    check(!read_benchmark_upload(file, keys).has_value(), "nothing sent yet");
    check(write_benchmark_upload(file, upload, keys), "the upload written");
    check(file_text(file).find(upload.delete_token) == std::string::npos && file_text(file).find("site_delete_token") == std::string::npos,
          "the key not in the result's file");
    const auto key_path = keys / "bench.openrts.dev_2026-12-20-k7x2q.key";
    check(fs::exists(key_path) && file_text(key_path).find(upload.delete_token) != std::string::npos, "the key in its own file");
    const auto back = read_benchmark_upload(file, keys);
    check(back && back->id == upload.id && back->url == upload.url && back->delete_token == upload.delete_token && back->site == upload.site,
          "the upload read back with its key");
    check(write_benchmark_upload(file, upload, keys), "written again");
    const auto twice = file_text(file);
    check(std::count(twice.begin(), twice.end(), '\n') == 5, "written again: not twice");
    check(file_text(file).find("fps = 250.0\n") != std::string::npos, "the result's lines kept");
    // The result's file on another computer (no key there): the link, no key.
    const auto elsewhere = read_benchmark_upload(file, folder / "other_keys");
    check(elsewhere && elsewhere->url == upload.url && elsewhere->delete_token.empty(), "another computer: the link without the key");
    // A test site's result of the same id: a key of its own.
    auto local = upload;
    local.site = "http://127.0.0.1:8787";
    local.url = local.site + "/r/" + local.id;
    local.delete_token = "Zyxwvutsrqponmlkjihgfedcba9876543210_-ZYXWV";
    const auto local_file = folder / "bench-20261220-160500.txt";
    {
        std::ofstream out(local_file, std::ios::binary);
        out << plain;
    }
    check(write_benchmark_upload(local_file, local, keys) && fs::exists(keys / "127.0.0.1_8787_2026-12-20-k7x2q.key"), "a test site's key apart");
    const auto both = read_benchmark_upload(file, keys);
    check(both && both->delete_token == upload.delete_token, "the real site's key untouched by the test site's");
    check(clear_benchmark_upload(local_file, keys) && !fs::exists(keys / "127.0.0.1_8787_2026-12-20-k7x2q.key"), "the test site's cleared");
    check(clear_benchmark_upload(file, keys) && !read_benchmark_upload(file, keys) && file_text(file) == plain && !fs::exists(key_path),
          "cleared after the delete: the file as it was, the key's file gone");
    // An older game's file with the key in it: the key moves out.
    {
        std::ofstream out(file, std::ios::binary);
        out << plain << "site = " << upload.site << "\nsite_id = " << upload.id << "\nsite_url = " << upload.url
            << "\nsite_delete_token = " << upload.delete_token << "\n";
    }
    const auto moved = read_benchmark_upload(file, keys);
    check(moved && moved->delete_token == upload.delete_token, "an older file: its key read");
    check(file_text(file).find("site_delete_token") == std::string::npos && file_text(file).find("site_url = ") != std::string::npos &&
              fs::exists(key_path),
          "an older file: the key moved to the keys folder, the link stays");
    clear_benchmark_upload(file, keys);
    // A link that is not the site's page is not kept (nor opened).
    auto wrong = upload;
    wrong.url = "https://evil.example/r/2026-12-20-k7x2q";
    check(write_benchmark_upload(file, wrong, keys) && !read_benchmark_upload(file, keys), "a link elsewhere not taken");
    check(clear_benchmark_upload(file, keys) && !fs::exists(key_path), "cleared: its key's file gone too");

    // The errors in plain words.
    set_ui_language(openrts::ui::UiLanguage::russian);
    BenchmarkSiteAnswer answer;
    answer.error = "rate_limited";
    answer.status = 429;
    check(benchmark_site_error_text(answer, false).find("подождите минуту") != std::string::npos, "too many sendings: in Russian");
    answer.error = "network";
    answer.status = 0;
    answer.detail = "12029";
    check(benchmark_site_error_text(answer, true).rfind("Не удалено: Нет связи с сайтом", 0) == 0, "no connection, when deleting");
    // Nothing listens on port 9: the error comes back, not a hang.
    const auto none = upload_benchmark("http://127.0.0.1:9", folder / "bench-20261220-170000-full.json", "");
    check(!none.ok && none.error == "network", "no site: a network error (" + none.error + ")");
    const auto unreadable = upload_benchmark("http://127.0.0.1:9", file, "");
    check(!unreadable.ok && unreadable.error == "bad_file", "not a result's JSON: not sent (" + unreadable.error + ")");
}
// Other programs on the video card (gpu_busy.hpp): the decision's logic.
void foreign_gpu(const fs::path& folder) {
    // The counters' instance names.
    const auto instance = parse_gpu_engine_instance("pid_1234_luid_0x00000000_0x0000D1F2_phys_0_eng_3_engtype_3D");
    check(instance && instance->pid == 1234 && instance->engine == "luid_0x00000000_0x0000D1F2_phys_0_eng_3" && instance->type == "3D",
          "a GPU Engine instance read");
    check(!parse_gpu_engine_instance("_Total") && !parse_gpu_engine_instance("pid_x_luid_engtype_3D") &&
              !parse_gpu_engine_instance("pid_12_luid_0x0_phys_0_eng_0"),
          "other names refused");
    check(gpu_engine_counted("3D") && gpu_engine_counted("Compute_0") && gpu_engine_counted("Graphics_1") && gpu_engine_counted("Cuda"),
          "3D, compute, graphics, CUDA counted");
    check(!gpu_engine_counted("Copy") && !gpu_engine_counted("VideoDecode") && !gpu_engine_counted("VideoEncode") && !gpu_engine_counted("Security"),
          "copy and video not counted");

    // A reading: the game (pid 10) and its launcher (11) left out, the
    // compositor too; a program on two 3D engines' instances of one engine
    // summed; another's video decode not counted; the busiest engine's sum.
    const auto names = [](const std::uint32_t pid) -> std::string {
        switch (pid) {
        case 20: return "Game.exe";
        case 30: return "dwm.exe";
        case 40: return "browser.exe";
        default: return {};
        }
    };
    const std::vector<GpuEngineReading> readings{
        {"pid_10_luid_0x0_0x1_phys_0_eng_0_engtype_3D", 90.0},
        {"pid_11_luid_0x0_0x1_phys_0_eng_0_engtype_3D", 3.0},
        {"pid_20_luid_0x0_0x1_phys_0_eng_0_engtype_3D", 30.0},
        {"pid_20_luid_0x0_0x1_phys_0_eng_0_engtype_3D", 15.0},
        {"pid_20_luid_0x0_0x1_phys_0_eng_5_engtype_Compute_0", 20.0},
        {"pid_30_luid_0x0_0x1_phys_0_eng_0_engtype_3D", 8.0},
        {"pid_40_luid_0x0_0x1_phys_0_eng_0_engtype_3D", 4.0},
        {"pid_40_luid_0x0_0x1_phys_0_eng_7_engtype_VideoDecode", 60.0},
        {"pid_50_luid_0x0_0x1_phys_0_eng_0_engtype_3D", 0.2},
        {"_Total", 50.0},
    };
    const std::array<std::uint32_t, 2> own{10, 11};
    const auto sample = gpu_load_from_readings(readings, own, names);
    check(sample.ok && near(sample.others, 49.2), "the others' load: the busiest engine's sum without the game and dwm (" + std::to_string(sample.others) + ")");
    check(sample.programs.size() == 2 && sample.programs[0].name == "Game.exe" && near(sample.programs[0].percent, 45.0) &&
              sample.programs[1].name == "browser.exe" && near(sample.programs[1].percent, 4.0),
          "each program's busiest engine, the busiest first, the tiny one left out");

    // The check: the mean over its readings against the threshold.
    const GpuLoadSample busy{.ok = true, .others = 45.0, .programs = {{.pid = 20, .name = "Game.exe", .percent = 45.0, .most = 45.0}}};
    const GpuLoadSample idle{.ok = true, .others = 2.0, .programs = {{.pid = 40, .name = "browser.exe", .percent = 2.0, .most = 2.0}}};
    const std::vector<GpuLoadSample> loaded{busy, busy, busy, idle};
    const auto judged = judge_gpu_busy(loaded);
    check(judged.checked && judged.busy && near(judged.others, 34.25) && !judged.programs.empty() && judged.programs.front().name == "Game.exe" &&
              near(judged.programs.front().percent, 33.75),
          "a busy card: the mean above 10 %, the program and its mean");
    const std::vector<GpuLoadSample> spike{busy, idle, idle, idle, idle, idle};
    check(!judge_gpu_busy(spike).busy, "one short spike: not busy (" + std::to_string(judge_gpu_busy(spike).others) + ")");
    const std::vector<GpuLoadSample> unread{GpuLoadSample{}, GpuLoadSample{}};
    check(!judge_gpu_busy(unread).checked && !judge_gpu_busy(unread).busy, "no counters: not checked, not busy");
    check(!judge_gpu_busy(std::vector<GpuLoadSample>{idle, idle}).busy, "an idle card: started");
    set_ui_language(UiLanguage::russian);
    const auto said = gpu_busy_text(judged);
    check(said.find("Game.exe") != std::string::npos && said.find("34 %") != std::string::npos && said.find("Видеокарту") != std::string::npos,
          "the player told which program and how much, in Russian: " + said);
    set_ui_language(UiLanguage::english);

    // Through a measure: the mean over the time, the most, the seconds above.
    ForeignGpuLoad load;
    for (int i = 0; i < 6; ++i) add_gpu_load(load, idle, 1.0);
    check(load.measured && load.samples == 6 && near(load.mean, 2.0) && near(load.seconds_over, 0.0) && !foreign_load_distorts(load),
          "an idle measure: not marked");
    add_gpu_load(load, busy, 1.0);
    check(near(load.most, 45.0) && near(load.seconds_over, 1.0) && !foreign_load_distorts(load), "a second's spike: not marked");
    add_gpu_load(load, busy, 1.5);
    check(near(load.seconds_over, 2.5) && foreign_load_distorts(load), "2 s and more above 10 %: marked");
    check(near(load.seconds, 8.5) && near(load.mean, (12.0 + 45.0 * 2.5) / 8.5), "the mean weighted by the time");
    const auto game = std::find_if(load.programs.begin(), load.programs.end(), [](const GpuProgramLoad& p) { return p.name == "Game.exe"; });
    check(game != load.programs.end() && near(game->percent, 45.0 * 2.5 / 8.5) && near(game->most, 45.0), "a program's mean over the whole time");
    add_gpu_load(load, GpuLoadSample{}, 1.0);
    check(load.samples == 8, "an unread reading not counted");
    ForeignGpuLoad steady;
    for (int i = 0; i < 3; ++i) add_gpu_load(steady, GpuLoadSample{.ok = true, .others = 12.0}, 0.5);
    check(near(steady.seconds_over, 1.5) && foreign_load_distorts(steady), "the mean above the threshold: marked, however short");

    // Kept in the files; the names left out of the upload, the numbers in it.
    auto run = full_run();
    for (auto& part : run.segments) {
        const auto n = std::size_t{600};
        std::vector<float> frames(n, 4.0f);
        part.frames = summarise_frames(frames);
        part.series.frame_ms = frames;
        part.series.cpu_ms.assign(n, 1.0f);
        part.series.gpu_ms.assign(n, 3.0f);
        part.series.draws.assign(n, 100);
        part.series.dispatches.assign(n, 1);
    }
    run.segments[1].foreign_gpu = load;
    run.segments[1].notes.emplace_back(foreign_load_note);
    ForeignGpuLoad quiet;
    add_gpu_load(quiet, idle, 2.0);
    run.segments[2].foreign_gpu = quiet;
    const auto file = folder / "bench-20261220-210000-full.txt";
    check(write_benchmark_files(file, run), "a run with other programs' load written");
    const auto back = read_benchmark_json(benchmark_sibling(file, ".json"));
    check(back && back->segments.size() == run.segments.size() && back->segments[1].foreign_gpu.measured &&
              near(back->segments[1].foreign_gpu.mean, load.mean, 0.01) && near(back->segments[1].foreign_gpu.seconds_over, 2.5, 0.01) &&
              !back->segments[1].foreign_gpu.programs.empty() && back->segments[1].foreign_gpu.programs.front().name == "Game.exe" &&
              !back->segments[0].foreign_gpu.measured,
          "the load and the names kept in the JSON");
    const auto summary = read_benchmark_summary(file);
    check(summary && summary->segments.size() == run.segments.size() && near(summary->segments[1].foreign_gpu.most, 45.0, 0.05) &&
              !summary->segments[1].foreign_gpu.programs.empty() && summary->segments[1].foreign_gpu.programs.front().name == "Game.exe",
          "and in the text file");
    const auto source = file_text(benchmark_sibling(file, ".json"));
    check(source.find("Game.exe") != std::string::npos, "the names in the result's own file");
    const auto upload = benchmark_upload_json(source);
    check(upload && upload->find("Game.exe") == std::string::npos && upload->find("browser.exe") == std::string::npos &&
              upload->find("foreign_gpu") == std::string::npos,
          "no names and no field of its own in the upload");
    check(upload && upload->find(foreign_load_numbers_note(load)) != std::string::npos && upload->find(foreign_load_note) != std::string::npos,
          "the marked part's numbers in a note of the upload");
    check(upload && upload->find(foreign_load_numbers_note(quiet)) == std::string::npos, "a quiet part's not");
    // The messages: the numbers (no names), the mark on the part's line.
    const auto full_text = benchmark_discord_text(*back);
    check(full_text.find(" !\n") != std::string::npos && full_text.find("Game.exe") == std::string::npos, "the full run's message marks the part, no names");
    auto single = back->segments[1];
    single.segment.clear();
    BenchmarkRun one{.full = false, .ab = false, .seconds = 10, .segments = {single}};
    const auto one_text = benchmark_discord_text(one);
    check(one_text.find(foreign_load_text(load, false)) != std::string::npos && one_text.find("Game.exe") == std::string::npos,
          "the ordinary message: the numbers, no names");
    check(foreign_load_text(load, true).find("Game.exe") != std::string::npos, "the launcher's line names the program");
}

} // namespace

// The window out of focus through a part (2026-12-20: about 160 FPS in front,
// 145 behind another window): each frame's mark in the CSV and the JSON, the
// part's note and its " !" in the message, the numbers in the upload's note.
void focus_marks(const fs::path& folder) {
    set_ui_language(openrts::ui::UiLanguage::english);
    auto r = sample_result("", 120.0);
    check(!behind_distorts(r), "in focus: no mark");
    r.background_seconds = 0.5;
    check(!behind_distorts(r), "half a second: no mark");
    r.background_seconds = 2.0;
    r.series.frame_ms.assign(400, 8.0f);
    r.series.cpu_ms.assign(400, 3.0f);
    r.series.gpu_ms.assign(400, 5.0f);
    r.series.draws.assign(400, 100u);
    r.series.dispatches.assign(400, 2u);
    for (std::size_t i = 50; i < 300; ++i) r.series.behind_frames.push_back(i);
    r.behind_frames = r.series.behind_frames.size();
    r.notes.emplace_back(behind_note);
    check(behind_distorts(r), "2 s: marked");
    check(behind_numbers_note(r) == "The window was out of focus for 2 s of 3 (250 frames).", "the upload's note: " + behind_numbers_note(r));
    const BenchmarkRun normal{.full = false, .ab = false, .seconds = 3, .segments = {r}};
    const auto file = folder / "bench-20261220-230000.txt";
    check(write_benchmark_files(file, normal), "a result out of focus written");
    // The CSV: a column, 0 for the frames out of focus.
    {
        std::ifstream in(benchmark_sibling(file, "-frames.csv"));
        std::string header, line;
        std::getline(in, header);
        check(header.ends_with(",loading,focused"), "the CSV's focused column: " + header);
        std::vector<std::string> lines;
        while (std::getline(in, line)) lines.push_back(line);
        check(lines.size() == 400 && lines[0].ends_with(",1") && lines[50].ends_with(",0") && lines[299].ends_with(",0") && lines[300].ends_with(",1"),
              "each frame's focus in the CSV");
    }
    const auto json = read_benchmark_json(benchmark_sibling(file, ".json"));
    check(json && json->segments.front().behind_frames == 250 && json->segments.front().series.behind_frames == r.series.behind_frames,
          "the frames out of focus in the JSON");
    const auto summary = read_benchmark_summary(file);
    check(summary && summary->segments.front().behind_frames == 250, "their count in the text file");
    // The message: the note with its numbers, in either language.
    const auto english = benchmark_discord_text(normal);
    check(english.find("Windows may slow a window in the background. Out of focus 2 s of 3 (250 frames).") != std::string::npos, "the ordinary message's note");
    set_ui_language(openrts::ui::UiLanguage::russian);
    const auto russian = benchmark_discord_text(normal);
    check(russian.find("Часть замера окно было без фокуса") != std::string::npos && russian.find("кадров: 250") != std::string::npos, "in Russian");
    set_ui_language(openrts::ui::UiLanguage::english);
    // The upload: the numbers as a note, no field of their own.
    const auto upload = benchmark_upload_json(benchmark_json(normal));
    check(upload && upload->find("The window was out of focus for 2 s of 3 (250 frames).") != std::string::npos, "the upload's numbers note");
    check(upload && upload->find("behind_frames") == std::string::npos, "no new field in the upload");
    // The full run: " !" on the part's line, the footnote; with other
    // programs' load in another part, the footnote names both.
    auto full = full_run();
    full.segments[1].background_seconds = 5.0;
    full.segments[1].behind_frames = 600;
    const auto marked = benchmark_discord_text(full);
    check(marked.find("!: the window was out of focus in this part") != std::string::npos, "the full one's footnote");
    check(std::count(marked.begin(), marked.end(), '!') == 2, "one part marked, one footnote");
    full.segments[2].foreign_gpu = {.measured = true, .samples = 40, .seconds = 40.0, .mean = 50.0, .most = 90.0, .seconds_over = 30.0};
    const auto both = benchmark_discord_text(full);
    check(both.find("other programs loaded the video card in this part, or its window was out of focus") != std::string::npos, "both reasons in one footnote");
    auto ab = ab_run();
    ab.segments[3].background_seconds = 4.0;
    check(benchmark_discord_text(ab).find("!: the window was out of focus in this part") != std::string::npos, "the A/B run's footnote");
}

// The window out of focus (testers 2026-12-21: 81 s of 90 behind another
// window still gave a line for the channel): the measure paused, the camera
// held, up to a tenth of it; past that measured, marked, and the result not
// for the channel nor the site.
void focus_pause(const fs::path& folder) {
    set_ui_language(openrts::ui::UiLanguage::english);
    using Event = BenchmarkRecorder::Event;
    BenchmarkRecorder recorder(10);
    BenchmarkFrame f;
    f.frame_ms = 20.0f;
    f.loaded = true;
    double t = 0.0;
    const auto step = [&](const bool background) {
        t += 0.02;
        f.now = t;
        f.background = background;
        return recorder.frame(f);
    };
    while (recorder.phase() != BenchmarkRecorder::Phase::measuring) step(false);
    // 2 s in front, then 3 s behind: 1 s of it paused (a tenth of 10 s),
    // the rest measured out of focus.
    for (int i = 0; i < 100; ++i) step(false);
    check(!recorder.paused(), "in front: measured");
    bool paused_seen = false;
    for (int i = 0; i < 150; ++i) {
        step(true);
        paused_seen = paused_seen || recorder.paused();
    }
    check(paused_seen && !recorder.paused() && recorder.pause_spent(), "paused, then the pause used up");
    bool done = false;
    while (!done && t < 60.0) done = step(false) == Event::done;
    check(done, "the measure ends");
    BenchmarkResult r = sample_result("", 60.0);
    recorder.fill(r);
    check(near(r.paused_seconds, 1.0, 0.03), "a tenth of the measure paused");
    check(near(r.background_seconds, 2.0, 0.05), "the rest measured out of focus");
    check(focus_unfit(r), "3 s of 10 out of focus: not for the channel");
    const BenchmarkRun run{.full = false, .ab = false, .seconds = 10, .segments = {r}};
    check(focus_unfit(run), "the run too");
    const auto message = benchmark_discord_text(run);
    check(message.find("Not for the channel") != std::string::npos && message.find("do not switch to other windows") != std::string::npos,
          "the message says why and what to do: " + message);
    check(message.find("openrts-bench") == std::string::npos && message.find("FPS") == std::string::npos, "no numbers, no line for a program");
    check(benchmark_discord_text(r).find("openrts-bench") == std::string::npos, "the result's own message the same");
    std::string why;
    check(!benchmark_upload_json(benchmark_json(run), &why) && why.find("out of focus") != std::string::npos, "not sent to the site: " + why);
    const auto end = benchmark_end(run, true, 0, false, "");
    check(end.status.find("out of focus") != std::string::npos, "the menu says so: " + end.status);
    // Written and read back: the pause kept.
    const auto file = folder / "bench-20261221-120000.txt";
    check(write_benchmark_files(file, run), "written");
    const auto summary = read_benchmark_summary(file);
    check(summary && near(summary->segments.front().paused_seconds, r.paused_seconds, 0.01) && focus_unfit(*summary), "the text file keeps the pause");
    const auto json = read_benchmark_json(benchmark_sibling(file, ".json"));
    check(json && near(json->segments.front().paused_seconds, r.paused_seconds, 0.01) && focus_unfit(*json), "the JSON keeps the pause");
    set_ui_language(openrts::ui::UiLanguage::russian);
    check(benchmark_discord_text(run).find("не переключайтесь на другие окна") != std::string::npos, "in Russian");
    set_ui_language(openrts::ui::UiLanguage::english);

    // Two short spells behind, 0.4 s each: both paused, the measure fit.
    BenchmarkRecorder brief(10);
    f = {};
    f.frame_ms = 20.0f;
    f.loaded = true;
    t = 0.0;
    while (brief.phase() != BenchmarkRecorder::Phase::measuring) {
        t += 0.02;
        f.now = t;
        brief.frame(f);
    }
    for (int i = 0; i < 700 && brief.phase() == BenchmarkRecorder::Phase::measuring; ++i) {
        t += 0.02;
        f.now = t;
        f.background = (i >= 100 && i < 120) || (i >= 300 && i < 320);
        brief.frame(f);
    }
    check(brief.phase() == BenchmarkRecorder::Phase::done, "the short spells' measure ends");
    BenchmarkResult ok = sample_result("", 60.0);
    brief.fill(ok);
    check(near(ok.paused_seconds, 0.8, 0.03) && ok.background_seconds == 0.0 && !brief.pause_spent(), "both spells paused, nothing measured behind");
    check(!focus_unfit(ok), "0.8 s of 10: fit");
    const BenchmarkRun ok_run{.full = false, .ab = false, .seconds = 10, .segments = {ok}};
    check(benchmark_upload_json(benchmark_json(ok_run)).has_value(), "a fit one is sent");
    BenchmarkResult fit = sample_result("", 60.0);
    fit.paused_seconds = 2.0;
    fit.frames.seconds = 90.0;
    check(!focus_unfit(fit), "2 s paused of 90: fit");
    const BenchmarkRun fit_run{.full = false, .ab = false, .seconds = 90, .segments = {fit}};
    check(benchmark_discord_text(fit_run).find("paused=2.0") != std::string::npos, "the pause in the line for a program");
    // A result of before the pause (no paused seconds): marked as before.
    BenchmarkResult old = sample_result("", 60.0);
    old.background_seconds = 5.0;
    check(!focus_unfit(old) && behind_distorts(old), "a result of before: marked, not refused");
}

// The computer's new facts (testers 2026-12-21): an integrated card's shared
// memory instead of "video memory 1.0 of 0.1 GB", a laptop's power, the
// driver's version, the route's version; kept in the files, in the line for
// a program, out of the upload (notes there).
// The frames held to the monitor by the video card's settings (2026-12-23):
// the FPS at its refresh rate or a whole part of it, the processor and the
// video card idle for much of the frame.
void vsync_marks(const fs::path& folder) {
    set_ui_language(openrts::ui::UiLanguage::english);
    const auto held = [](const double fps, const double busy_ms, const int hz) {
        auto r = sample_result("", fps);
        r.refresh_hz = hz;
        r.cpu_ms = busy_ms * 0.8;
        r.gpu_ms = busy_ms;
        return r;
    };
    check(!vsync_capped(sample_result("", 240.0)), "the monitor not known: no mark");
    check(!vsync_capped(held(240.0, 3.9, 240)), "busy for most of the frame: the card's own pace, no mark");
    check(vsync_capped(held(240.0, 1.5, 240)), "at the refresh rate, idle: marked");
    check(vsync_capped(held(225.0, 1.5, 240)), "a variable refresh's cap a little below: marked");
    check(vsync_capped(held(120.0, 3.0, 240)), "half the refresh rate: marked");
    check(!vsync_capped(held(300.0, 1.5, 240)), "faster than the monitor: no mark");
    check(!vsync_capped(held(190.0, 1.5, 240)), "between: no mark");
    auto no_timers = held(240.0, 1.5, 240);
    no_timers.gpu_ms = 0.0;
    check(!vsync_capped(no_timers), "without the card's timers: no mark");
    auto r = held(240.0, 1.5, 240);
    r.notes.emplace_back(vsync_note);
    const BenchmarkRun run{.full = false, .ab = false, .seconds = 90, .segments = {r}};
    const auto message = benchmark_discord_text(run);
    check(message.find("vertical sync") != std::string::npos && message.find("The monitor: 240 Hz.") != std::string::npos, "said: " + message);
    set_ui_language(openrts::ui::UiLanguage::russian);
    check(benchmark_discord_text(run).find("Монитор: 240 Гц.") != std::string::npos, "in Russian");
    set_ui_language(openrts::ui::UiLanguage::english);
    BenchmarkRun full = full_run();
    full.segments.front().refresh_hz = 144;
    full.segments.front().gpu_ms = 1.0;
    full.segments.front().cpu_ms = 1.0;
    std::vector<float> frames(400, static_cast<float>(1000.0 / 144.0));
    full.segments.front().frames = summarise_frames(frames);
    check(benchmark_discord_text(full).find("held at 144 Hz") != std::string::npos, "the full one's part marked");
    // Kept in the files and sent, with its note.
    const auto file = folder / "bench-20261223-200000.txt";
    check(write_benchmark_files(file, run), "written");
    const auto summary = read_benchmark_summary(file);
    check(summary && summary->segments.front().refresh_hz == 240 && vsync_capped(summary->segments.front()), "the text file keeps it");
    const auto json = read_benchmark_json(benchmark_sibling(file, ".json"));
    check(json && json->segments.front().refresh_hz == 240, "the JSON keeps it");
    const auto upload = benchmark_upload_json(benchmark_json(run));
    check(upload && upload->find("\"refresh_hz\": 240") != std::string::npos && upload->find(vsync_note) != std::string::npos, "the upload: the rate, the note");
}

// The processor as it reports itself (CPUID) and the video card's PCI ids:
// kept in the files and sent.
void hardware_ids(const fs::path& folder) {
#if defined(_M_X64) || defined(_M_IX86) || defined(__x86_64__) || defined(__i386__)
    const auto here = computer_info();
    check(!here.cpu.empty() && !here.cpu_vendor.empty() && here.cpu_family > 0, "this processor's CPUID: " + here.cpu_vendor + " " + here.cpu);
    check(here.cpu.front() != ' ' && here.cpu.back() != ' ', "its name without padding");
#endif
    auto r = sample_result("", 120.0);
    r.cpu_vendor = "AuthenticAMD";
    r.cpu_family = 25;
    r.cpu_model = 33;
    r.cpu_stepping = 2;
    r.gpu_vendor_id = 0x10DE;
    r.gpu_device_id = 0x2882;
    const BenchmarkRun run{.full = false, .ab = false, .seconds = 90, .segments = {r}};
    const auto file = folder / "bench-20261223-210000.txt";
    check(write_benchmark_files(file, run), "written");
    const auto same = [](const BenchmarkResult& got) {
        return got.cpu_vendor == "AuthenticAMD" && got.cpu_family == 25 && got.cpu_model == 33 && got.cpu_stepping == 2 && got.gpu_vendor_id == 0x10DE &&
               got.gpu_device_id == 0x2882;
    };
    const auto summary = read_benchmark_summary(file);
    check(summary && same(summary->segments.front()), "the text file keeps them");
    const auto json = read_benchmark_json(benchmark_sibling(file, ".json"));
    check(json && same(json->segments.front()), "the JSON keeps them");
    const auto upload = benchmark_upload_json(benchmark_json(run));
    check(upload && upload->find("\"cpu_vendor\": \"AuthenticAMD\"") != std::string::npos && upload->find("\"gpu_device_id\": 10370") != std::string::npos,
          "in the upload");
}

// The CPU's frame by its stages: each one's mean over the measure, kept in
// the files and sent.
void cpu_stages(const fs::path& folder) {
    BenchmarkRecorder recorder(1);
    recorder.set_stage_names({"update", "prepare", "submit"});
    const std::array<double, 3> first{0.5, 2.0, 1.0}, second{1.5, 4.0, 3.0};
    double now = 0.0;
    recorder.frame({.now = now, .loaded = true, .frame_ms = 10.0f});
    for (int i = 0; i < 400 && recorder.phase() != BenchmarkRecorder::Phase::done; ++i) {
        now += 0.01;
        const bool measuring = recorder.phase() == BenchmarkRecorder::Phase::measuring;
        recorder.frame({.now = now, .loaded = true, .frame_ms = 10.0f, .cpu_ms = 4.0, .stage_ms = measuring && (i % 2) ? std::span<const double>(second)
                                                                                                                             : std::span<const double>(first)});
    }
    BenchmarkResult r = sample_result("", 100.0);
    recorder.fill(r, 0);
    check(r.cpu_stages.size() == 3 && r.cpu_stages[1].first == "prepare" && r.cpu_stages[1].second > 2.0 && r.cpu_stages[1].second < 4.0,
          "the stages' means over the measure");
    const BenchmarkRun run{.full = false, .ab = false, .seconds = 1, .segments = {r}};
    const auto file = folder / "bench-20261223-220000.txt";
    check(write_benchmark_files(file, run), "written");
    const auto same = [&](const BenchmarkResult& got) {
        return got.cpu_stages.size() == 3 && got.cpu_stages[2].first == "submit" && std::abs(got.cpu_stages[2].second - r.cpu_stages[2].second) < 0.001;
    };
    const auto summary = read_benchmark_summary(file);
    check(summary && same(summary->segments.front()), "the text file keeps them");
    const auto json = read_benchmark_json(benchmark_sibling(file, ".json"));
    check(json && same(json->segments.front()), "the JSON keeps them");
    const auto upload = benchmark_upload_json(benchmark_json(run));
    check(upload && upload->find("\"cpu_stages\": { \"update\": ") != std::string::npos, "sent");
}

void computer_facts(const fs::path& folder) {
    set_ui_language(openrts::ui::UiLanguage::english);
    auto r = sample_result("", 6.2);
    r.gpu = "Intel(R) UHD Graphics";
    r.api = "Vulkan";
    r.driver = "31.0.101.2111";
    r.vram_mb = 128;
    r.vram_peak_mb = 1024;
    r.gpu_integrated = true;
    r.shared_mb = 3968;
    r.power = "battery";
    r.version = "0.75.0 (nightly f1a6b90)"; // a build with a label
    r.route_version = "0123456789ab";
    const BenchmarkRun run{.full = false, .ab = false, .seconds = 90, .segments = {r}};
    const auto message = benchmark_discord_text(run);
    check(message.find("of 0.1 GB") == std::string::npos, "no \"of 0.1 GB\" for an integrated card");
    check(message.find("integrated card: the computer's memory, up to 3.9 GB") != std::string::npos, "the shared memory said: " + message);
    check(message.find("Intel(R) UHD Graphics (integrated card)") != std::string::npos && message.find("driver 31.0.101.2111") != std::string::npos,
          "the card integrated, its driver's version");
    check(message.find("· on battery") != std::string::npos, "on battery");
    check(message.find(" igpu=1 shared=3968 power=battery route=0123456789ab") != std::string::npos, "the line for a program");
    set_ui_language(openrts::ui::UiLanguage::russian);
    const auto russian = benchmark_discord_text(run);
    check(russian.find("от батареи") != std::string::npos && russian.find("встроенная") != std::string::npos, "in Russian");
    set_ui_language(openrts::ui::UiLanguage::english);
    auto plugged = r;
    plugged.power = "ac";
    plugged.shared_mb = 0;
    const auto plugged_text = benchmark_discord_text(plugged);
    check(plugged_text.find("· plugged in") != std::string::npos && plugged_text.find("(integrated card: the computer's memory)") != std::string::npos,
          "plugged in; the shared memory not known");
    // Kept in the files.
    const auto file = folder / "bench-20261221-130000.txt";
    check(write_benchmark_files(file, run), "written");
    const auto summary = read_benchmark_summary(file);
    check(summary && summary->segments.front().gpu_integrated && summary->segments.front().shared_mb == 3968 &&
              summary->segments.front().power == "battery" && summary->segments.front().route_version == "0123456789ab",
          "the text file keeps them");
    const auto json = read_benchmark_json(benchmark_sibling(file, ".json"));
    check(json && json->segments.front().gpu_integrated && json->segments.front().shared_mb == 3968 && json->segments.front().power == "battery" &&
              json->segments.front().route_version == "0123456789ab",
          "the JSON keeps them");
    // The upload: no new fields (the site refuses unknown ones), notes instead.
    const auto upload = benchmark_upload_json(benchmark_json(run));
    check(upload.has_value(), "sent");
    if (upload) {
        check(upload->find("nightly") == std::string::npos && upload->find("\"0.75.0\"") != std::string::npos, "the version sent without the build's label");
        check(upload->find("route_version") == std::string::npos && upload->find("shared_mb") == std::string::npos &&
                  upload->find("\"integrated\"") == std::string::npos && upload->find("\"power\"") == std::string::npos,
              "no new field in the upload");
        check(upload->find("An integrated video card: it draws in the computer's memory, up to 3.9 GB of it.") != std::string::npos &&
                  upload->find("Measured on battery") != std::string::npos,
              "their notes");
    }
    // A desktop (no battery) and a discrete card: nothing new in the message's line.
    const auto plain = benchmark_discord_text(sample_result("", 120.0));
    check(plain.find("igpu=") == std::string::npos && plain.find("power=") == std::string::npos && plain.find("route=") == std::string::npos,
          "a discrete card on a desktop: as before");
}

// The second scene and the route's version.
void scenes_and_route() {
    const auto* night = benchmark_scene("novokuznetsk-night");
    check(night != nullptr, "Novokuznetsk at night is a scene");
    if (night) {
        check(std::string(night->route) == "Novokuznetsk" && night->time_of_day >= 20 * 3600, "its route, at night");
        check(night->about && std::string(night->about).starts_with("%s: %d s of flight at %.0f km/h"), "its line takes the name, the seconds and the speed");
        set_ui_language(openrts::ui::UiLanguage::russian);
        check(std::string(tr(night->name)) == "Новокузнецк: большая станция ночью", "its name in Russian");
        check(std::string(tr(night->about)).find("ночь") != std::string::npos, "its line in Russian");
        set_ui_language(openrts::ui::UiLanguage::english);
    }
    for (const auto& scene : benchmark_scenes()) check(scene.about != nullptr, std::string("a line for ") + scene.key);
    // The route's version: stable, in any order, changed by any file.
    const std::vector<RouteFile> files{{.name = "novokuznetsk.trk", .content = "trk", .size = 3},
                                       {.name = "novokuznetsk.tdb", .content = "tdb", .size = 3},
                                       {.name = "world/w-002973+015038.w", .content = {}, .size = 1000}};
    const auto version = route_version_of(files);
    check(version.size() == 12 && version.find_first_not_of("0123456789abcdef") == std::string::npos, "12 hex digits: " + version);
    auto reversed = files;
    std::reverse(reversed.begin(), reversed.end());
    check(route_version_of(reversed) == version, "the files' order does not matter");
    auto changed = files;
    changed[1].content = "tdB";
    check(route_version_of(changed) != version, "a changed TDB: another version");
    changed = files;
    changed[2].size = 1001;
    check(route_version_of(changed) != version, "a world file changed in size: another version");
    changed = files;
    changed.pop_back();
    check(route_version_of(changed) != version, "a world file less: another version");
    check(route_version_of({}).empty(), "no files: no version");
}

// A run left before its end (the developer 2026-12-20: an A/B run left in
// its sixth part closed the start menu): the start menu stays and says
// "the run was stopped"; a full or A/B run keeps the parts measured, marked
// stopped and not sent to the site.
void stopped_runs(const fs::path& folder) {
    set_ui_language(openrts::ui::UiLanguage::english);
    const auto quit_code = static_cast<unsigned long>(exit_code::quit_game);
    // Nothing written: the menu's "Quit the game", the window closed, a crash.
    for (const unsigned long code : {0ul, quit_code}) {
        const auto end = benchmark_end(std::nullopt, false, code, false, "C:/folder");
        check(!end.quit && end.status.find("stopped") != std::string::npos, "nothing written, code " + std::to_string(code) + ": stopped, the menu stays");
    }
    const auto crashed = benchmark_end(std::nullopt, false, 3, false, "C:/folder");
    check(!crashed.quit && crashed.status.find("code 3") != std::string::npos && crashed.status.find("C:/folder") != std::string::npos,
          "a failed game: its code and the log's folder");
    check(benchmark_end(std::nullopt, false, quit_code, true, "").quit, "--run-benchmark closes the menu after it, as before");
    check(!benchmark_end(std::nullopt, true, 0, false, "").quit && benchmark_end(std::nullopt, true, 0, false, "").status.find("could not be read") !=
                                                                         std::string::npos,
          "a file not read");

    // The parts measured: six of the ten (the warm-up lap is not one).
    const auto whole = ab_run();
    BenchmarkRun stopped = whole;
    stopped.segments.resize(6);
    stopped.interrupted = true;
    stopped.planned = static_cast<int>(whole.segments.size());
    const auto file = folder / "bench-20261220-220700-ab.txt";
    check(write_benchmark_files(file, stopped), "a stopped A/B run's files written");
    const auto summary = read_benchmark_summary(file);
    check(summary && summary->ab && summary->interrupted && summary->planned == 10 && summary->segments.size() == 6, "the text summary: stopped, 6 of 10");
    const auto json = read_benchmark_json(benchmark_sibling(file, ".json"));
    check(json && json->ab && json->interrupted && json->planned == 10 && json->segments.size() == 6, "the JSON: stopped, 6 of 10");
    const auto shown = benchmark_end(json, true, quit_code, false, "");
    check(!shown.quit && shown.status.find("6 of 10") != std::string::npos, "the menu says 6 of 10 kept: " + shown.status);
    check(benchmark_discord_text(*json, "").find("6 of 10") != std::string::npos, "its message says so");
    check(write_benchmark_graph(benchmark_sibling(file, "-graph.png"), *json), "its graph");
    // No baseline (stopped in its first part's wait is not written at all,
    // but a run of other parts must still be drawn and told).
    auto headless = stopped;
    headless.segments.erase(headless.segments.begin());
    check(!benchmark_discord_text(headless, "").empty(), "a message without the baseline");
    // A stopped full run: kept, not sent to the site.
    auto full = full_run();
    full.segments.resize(2);
    full.interrupted = true;
    full.planned = static_cast<int>(full_run().segments.size());
    std::string why;
    check(!benchmark_upload_json(benchmark_json(full), &why) && why.find("stopped") != std::string::npos, "a stopped full run is not sent to the site");
    check(benchmark_upload_json(benchmark_json(full_run())).has_value(), "a whole full run still is");
    check(benchmark_json(full_run()).find("interrupted") == std::string::npos, "a whole run's JSON as before");
    set_ui_language(openrts::ui::UiLanguage::russian);
    check(benchmark_end(std::nullopt, false, quit_code, false, "").status.find("Прогон прерван") != std::string::npos, "in Russian: «Прогон прерван»");
    set_ui_language(openrts::ui::UiLanguage::english);
}

int main() {
    // Everything in a scratch folder: never the player's viewer_state.ini.
    const auto folder = fs::temp_directory_path() / "openrts_benchmark_test";
    std::error_code error;
    fs::remove_all(folder, error);
    fs::create_directories(folder);
#ifdef _WIN32
    SetEnvironmentVariableW(L"LOCALAPPDATA", folder.c_str());
#else
    setenv("XDG_DATA_HOME", folder.string().c_str(), 1);
#endif
    frames_summarised();
    course();
    full_course();
    file_and_message(folder);
    json_round_trip(folder);
    full_message();
    graph(folder);
    upload_document(folder);
    site(folder);
    gpu_work();
    main_pass_split();
    ab_course(folder);
    stopped_runs(folder);
    focus_marks(folder);
    focus_pause(folder);
    computer_facts(folder);
    vsync_marks(folder);
    hardware_ids(folder);
    cpu_stages(folder);
    scenes_and_route();
    foreign_gpu(folder);
    settings_kept(folder);
    fs::remove_all(folder, error);
    if (failures > 0) {
        std::cerr << failures << " benchmark check(s) failed\n";
        return 1;
    }
    std::cout << "benchmark: all checks passed\n";
    return 0;
}
