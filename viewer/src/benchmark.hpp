#pragma once

// The benchmark (docs/benchmark.md): a fixed scene flown through, its
// frames measured, the result kept as a file in user_data_directory()'s
// benchmarks/ and given as a message the player pastes in Discord. The
// launcher's Benchmark tab starts the game for it (openrts_viewer --view
// <the scene's view> --benchmark <the result's file>) and shows what came
// back; nothing is sent anywhere by the game itself.

#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace openrts::viewer {

struct DebugView;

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
};
[[nodiscard]] std::span<const BenchmarkScene> benchmark_scenes();
[[nodiscard]] const BenchmarkScene* benchmark_scene(std::string_view key);
// The scene's view (debug_view.hpp) for --view: the route, the camera, the
// time, the season and the weather.
[[nodiscard]] DebugView benchmark_view(const BenchmarkScene& scene, const std::string& root, bool experimental);

// Warm-up after the loading: the first frames' streaming and the GPU's
// clocks settle before the measure starts.
inline constexpr double benchmark_warm_up_seconds = 3.0;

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

struct BenchmarkResult {
    int format = 1;
    std::string scene;   // BenchmarkScene::key
    std::string version; // openRTS's
    std::string date;    // local, "2026-12-15 14:05"
    // The computer.
    std::string cpu;
    int processors = 0;  // logical ones the game may use
    std::uint64_t ram_mb = 0;
    std::string os;
    std::string gpu, api, driver;
    std::uint64_t vram_mb = 0; // the card's own (0: not known)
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
    double wait_ms = 0.0;    // the wait for the window's image (the video card behind), mean
    double gpu_ms = 0.0;     // the GPU's frame, mean (0: not measured)
    double load_seconds = 0.0;       // from the game's start to the loading's end
    double background_seconds = 0.0; // of the measure, the window not in front
    std::uint64_t peak_commit_mb = 0, peak_working_set_mb = 0;
    std::uint64_t vram_peak_mb = 0, vram_budget_mb = 0;
};

// key = value lines, UTF-8; written through a .tmp beside it.
bool write_benchmark(const std::filesystem::path& file, const BenchmarkResult& result);
[[nodiscard]] std::optional<BenchmarkResult> read_benchmark(const std::filesystem::path& file);
// benchmarks/ in user_data_directory().
[[nodiscard]] std::filesystem::path benchmark_folder();
// The results kept there, the newest first.
[[nodiscard]] std::vector<std::filesystem::path> benchmark_files();
// A new result's file there: bench-YYYYMMDD-HHMMSS.txt.
[[nodiscard]] std::filesystem::path new_benchmark_file();

// What the frame waited on, by the means: the video card or the processor.
enum class BenchmarkBound { unknown, gpu, cpu };
[[nodiscard]] BenchmarkBound benchmark_bound(const BenchmarkResult& result);

// The message for Discord (well under its 2000 characters) in the menu's
// language; its last line the numbers in one line a program can read.
[[nodiscard]] std::string benchmark_discord_text(const BenchmarkResult& result);

// The computer's: the processor's name and logical processors, the memory,
// Windows's version.
struct ComputerInfo {
    std::string cpu;
    int processors = 0;
    std::uint64_t ram_mb = 0;
    std::string os;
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
    bool background = false; // the window not in front
    std::uint64_t vram_mb = 0; // the card's memory in use now
};

// The measure's course: the loading, the warm-up, the frames for the
// scene's seconds, then done.
class BenchmarkRecorder {
public:
    enum class Phase { loading, warming, measuring, done };
    explicit BenchmarkRecorder(int seconds) : seconds_(seconds) {}
    // One frame shown; true on the frame the measure ends.
    bool frame(const BenchmarkFrame& frame);
    [[nodiscard]] Phase phase() const noexcept { return phase_; }
    // 0..1 of the measure.
    [[nodiscard]] double progress(double now) const noexcept;
    [[nodiscard]] int seconds() const noexcept { return seconds_; }
    // The frames, the means, the peaks and the loading's time into `result`.
    void fill(BenchmarkResult& result) const;

private:
    int seconds_;
    Phase phase_ = Phase::loading;
    double load_seconds_ = 0.0, warm_until_ = 0.0, start_ = 0.0;
    std::vector<float> frames_;
    double cpu_ = 0.0, update_ = 0.0, wait_ = 0.0, gpu_ = 0.0, background_ = 0.0;
    std::size_t gpu_frames_ = 0;
    std::uint64_t vram_peak_ = 0;
};

} // namespace openrts::viewer
