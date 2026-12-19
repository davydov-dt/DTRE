// The benchmark (viewer/src/benchmark): the frames summarised (FPS, the 1%
// and 0.1% lows, the quantiles), the course of a run (loading, warm-up, the
// measure's seconds), the result's file written and read back, its message
// for Discord under Discord's 2000 characters with the line a program reads.
#include <cmath>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

#include "../viewer/src/benchmark.hpp"
#include "../viewer/src/debug_view.hpp"

namespace {

using namespace openrts::viewer;

int failures = 0;

void check(const bool condition, const std::string& what) {
    if (!condition) {
        ++failures;
        std::cerr << "FAILED: " << what << '\n';
    }
}

bool near(const double a, const double b, const double tolerance = 1e-6) { return std::abs(a - b) <= tolerance; }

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
    // Loading: nothing counted.
    for (int i = 0; i < 50; ++i) {
        f.now = i * 0.02;
        check(!recorder.frame(f), "no end while loading");
    }
    check(recorder.phase() == BenchmarkRecorder::Phase::loading, "loading until the loading's end");
    double t = 1.0;
    f.loaded = true;
    f.now = t;
    recorder.frame(f);
    check(recorder.phase() == BenchmarkRecorder::Phase::warming, "the warm-up after the loading");
    bool ended = false;
    int measured = 0;
    while (!ended && t < 100.0) {
        t += 0.02;
        f.now = t;
        f.vram_mb = recorder.phase() == BenchmarkRecorder::Phase::measuring && measured == 100 ? 1500 : 1000;
        f.background = recorder.phase() == BenchmarkRecorder::Phase::measuring && measured < 50; // 1 s behind another window
        if (recorder.phase() == BenchmarkRecorder::Phase::measuring) ++measured;
        ended = recorder.frame(f);
    }
    check(ended && recorder.phase() == BenchmarkRecorder::Phase::done, "done after the measure's seconds");
    check(t > 1.0 + benchmark_warm_up_seconds + 10.0 - 0.05 && t < 1.0 + benchmark_warm_up_seconds + 10.0 + 0.1,
          "the measure 10 s after the warm-up");
    check(!recorder.frame(f), "nothing after the end");
    BenchmarkResult r;
    recorder.fill(r);
    check(r.frames.frames >= 499 && r.frames.frames <= 502, "about 500 frames of 20 ms in 10 s");
    check(near(r.frames.fps, 50.0, 0.01), "50 FPS");
    check(near(r.cpu_ms, 4.0) && near(r.update_ms, 1.0) && near(r.wait_ms, 15.0), "the stages' means");
    check(r.gpu_ms == 0.0, "no GPU time: none read");
    check(near(r.background_seconds, 1.0, 0.03), "the time behind another window");
    check(r.vram_peak_mb == 1500, "the video memory's peak");
    check(benchmark_bound(r) == BenchmarkBound::gpu, "waiting for the image most of the frame: the video card");
    r.wait_ms = 1.0;
    check(benchmark_bound(r) == BenchmarkBound::cpu, "little waiting: the processor");
    r.gpu_ms = 25.0;
    check(benchmark_bound(r) == BenchmarkBound::gpu, "the GPU's own time longer than the CPU's");
}

void file_and_message() {
    check(!benchmark_scenes().empty(), "a scene at least");
    const auto* scene = benchmark_scene("uspensk-flight");
    check(scene != nullptr && std::string(scene->route) == "Uspensk_RTS", "the Uspensk scene");
    check(benchmark_scene("nowhere") == nullptr, "no such scene");
    if (scene) {
        const auto view = benchmark_view(*scene, "E:/RTS", true);
        check(view.mode == "route" && view.content == "ROUTES/Uspensk_RTS" && view.fly && view.experimental && view.tile_x == scene->tile_x,
              "the scene's view");
    }
    BenchmarkResult r;
    r.scene = "uspensk-flight";
    r.version = "0.74.0";
    r.date = "2026-12-15 14:05";
    r.cpu = "AMD FX(tm)-8370 Eight-Core Processor\r\n";
    r.processors = 8;
    r.ram_mb = 16 * 1024;
    r.os = "Windows 10 22H2 (19045)";
    r.gpu = "NVIDIA GeForce GTX 750 Ti";
    r.api = "Vulkan";
    r.driver = "474.44";
    r.vram_mb = 2048;
    r.width = 1920;
    r.height = 1080;
    r.window = "fullscreen";
    r.renderer = "rts";
    r.preset = "medium";
    r.aa = "msaa-4";
    r.draw_distance = 1800;
    r.frames = summarise_frames(std::vector<float>(3000, 16.0f));
    r.cpu_ms = 12.5;
    r.update_ms = 3.25;
    r.wait_ms = 2.0;
    r.load_seconds = 41.5;
    r.peak_commit_mb = 5300;
    r.peak_working_set_mb = 4100;
    r.vram_peak_mb = 1800;
    r.vram_budget_mb = 1900;
    const auto folder = std::filesystem::temp_directory_path() / "openrts_benchmark_test";
    std::filesystem::create_directories(folder);
    const auto file = folder / "bench-20261215-140500.txt";
    check(write_benchmark(file, r), "the result written");
    const auto back = read_benchmark(file);
    check(back.has_value(), "the result read back");
    if (back) {
        check(back->cpu == "AMD FX(tm)-8370 Eight-Core Processor", "a name's line ends dropped");
        check(back->scene == r.scene && back->api == "Vulkan" && back->driver == "474.44" && back->window == "fullscreen", "the names");
        check(back->processors == 8 && back->ram_mb == r.ram_mb && back->vram_mb == 2048 && back->width == 1920, "the numbers");
        check(near(back->frames.fps, 62.5, 0.01) && near(back->frames.p99, 16.0, 0.001) && back->frames.frames == 3000, "the frames");
        check(near(back->cpu_ms, 12.5) && near(back->update_ms, 3.25) && near(back->load_seconds, 41.5), "the means");
        check(back->peak_commit_mb == 5300 && back->vram_peak_mb == 1800, "the peaks");
        const auto message = benchmark_discord_text(*back);
        check(message.size() < 2000, "under Discord's 2000 characters");
        check(message.find("NVIDIA GeForce GTX 750 Ti") != std::string::npos, "the card in the message");
        check(message.find("AMD FX(tm)-8370") != std::string::npos, "the processor in the message");
        check(message.find("`openrts-bench 1 uspensk-flight 0.74.0 vulkan rts 1920x1080 preset=medium aa=msaa-4 fps=62.5") != std::string::npos,
              "the line a program reads");
        check(message.find("1920x1080") != std::string::npos, "the resolution");
    }
    std::error_code error;
    std::filesystem::remove_all(folder, error);
}

} // namespace

int main() {
    frames_summarised();
    course();
    file_and_message();
    if (failures > 0) {
        std::cerr << failures << " benchmark check(s) failed\n";
        return 1;
    }
    std::cout << "benchmark: all checks passed\n";
    return 0;
}
