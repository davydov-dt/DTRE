#include "benchmark.hpp"

#include "debug_view.hpp"
#include "ui_text.hpp"
#include "viewer_state.hpp"

#include <openrts/core/core.hpp>
#include <openrts/core/load_budget.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <iterator>
#include <map>
#include <numeric>
#include <sstream>

#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <psapi.h>
#endif

namespace openrts::viewer {
namespace {

// The scenes. Uspensk: the free camera 7 m over the line, flying at 25 m/s
// (90 km/h) along the station's straight from 1.5 km before it, over a
// tile's edge after about a minute (the optimisation bench's run,
// docs/profiling.md, cut to 90 s).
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
    },
};

[[nodiscard]] std::string one_line(std::string text) {
    std::replace(text.begin(), text.end(), '\r', ' ');
    std::replace(text.begin(), text.end(), '\n', ' ');
    const auto first = text.find_first_not_of(' ');
    const auto last = text.find_last_not_of(' ');
    return first == std::string::npos ? std::string{} : text.substr(first, last - first + 1);
}

[[nodiscard]] std::string number(const double value, const int digits) {
    char text[64];
    std::snprintf(text, sizeof text, "%.*f", digits, value);
    return text;
}

[[nodiscard]] double gigabytes(const std::uint64_t mb) { return static_cast<double>(mb) / 1024.0; }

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

[[nodiscard]] std::string preset_shown(const std::string& preset) {
    if (preset == "low") return trf("preset \"%s\"", tr("Low"));
    if (preset == "medium") return trf("preset \"%s\"", tr("Medium"));
    if (preset == "high") return trf("preset \"%s\"", tr("High"));
    if (preset == "ultra") return trf("preset \"%s\"", tr("Ultra"));
    if (preset == "watt_burning") return trf("preset \"%s\"", tr("Watt-burning"));
    return tr("own settings");
}

[[nodiscard]] const char* window_shown(const std::string& window) {
    if (window == "fullscreen") return tr("full screen");
    if (window == "borderless") return tr("borderless window");
    return tr("in a window");
}

} // namespace

std::span<const BenchmarkScene> benchmark_scenes() { return scenes; }

const BenchmarkScene* benchmark_scene(const std::string_view key) {
    for (const auto& scene : scenes)
        if (key == scene.key) return &scene;
    return nullptr;
}

DebugView benchmark_view(const BenchmarkScene& scene, const std::string& root, const bool experimental) {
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
    return view;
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

bool write_benchmark(const std::filesystem::path& file, const BenchmarkResult& r) {
    std::error_code error;
    std::filesystem::create_directories(file.parent_path(), error);
    std::ostringstream out;
    const auto line = [&](const char* key, const std::string& value) { out << key << " = " << one_line(value) << '\n'; };
    out << "# openRTS benchmark (docs/benchmark.md)\n";
    line("format", std::to_string(r.format));
    line("scene", r.scene);
    line("version", r.version);
    line("date", r.date);
    line("cpu", r.cpu);
    line("processors", std::to_string(r.processors));
    line("ram_mb", std::to_string(r.ram_mb));
    line("os", r.os);
    line("gpu", r.gpu);
    line("api", r.api);
    line("driver", r.driver);
    line("vram_mb", std::to_string(r.vram_mb));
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
    line("peak_commit_mb", std::to_string(r.peak_commit_mb));
    line("peak_working_set_mb", std::to_string(r.peak_working_set_mb));
    line("vram_peak_mb", std::to_string(r.vram_peak_mb));
    line("vram_budget_mb", std::to_string(r.vram_budget_mb));
    auto temporary = file;
    temporary += ".tmp";
    {
        std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
        output << out.str();
        if (!output) return false;
    }
    std::filesystem::rename(temporary, file, error);
    return !error;
}

std::optional<BenchmarkResult> read_benchmark(const std::filesystem::path& file) {
    std::ifstream input(file, std::ios::binary);
    if (!input) return std::nullopt;
    std::map<std::string, std::string, std::less<>> values;
    for (std::string line; std::getline(input, line);) {
        if (line.empty() || line[0] == '#') continue;
        const auto equals = line.find('=');
        if (equals == std::string::npos) continue;
        values[one_line(line.substr(0, equals))] = one_line(line.substr(equals + 1));
    }
    if (!values.contains("scene") || !values.contains("fps")) return std::nullopt;
    const auto text = [&](const char* key) { return values.contains(key) ? values[key] : std::string{}; };
    const auto real = [&](const char* key) {
        try {
            return values.contains(key) ? std::stod(values[key]) : 0.0;
        } catch (...) {
            return 0.0;
        }
    };
    const auto whole = [&](const char* key) { return static_cast<std::uint64_t>((std::max)(real(key), 0.0)); };
    BenchmarkResult r;
    r.format = static_cast<int>(real("format"));
    r.scene = text("scene");
    r.version = text("version");
    r.date = text("date");
    r.cpu = text("cpu");
    r.processors = static_cast<int>(real("processors"));
    r.ram_mb = whole("ram_mb");
    r.os = text("os");
    r.gpu = text("gpu");
    r.api = text("api");
    r.driver = text("driver");
    r.vram_mb = whole("vram_mb");
    r.width = static_cast<int>(real("width"));
    r.height = static_cast<int>(real("height"));
    r.window = text("window");
    r.renderer = text("renderer");
    r.preset = text("preset");
    r.aa = text("aa");
    r.hdr = real("hdr") != 0.0;
    r.grass = real("grass") != 0.0;
    r.draw_distance = static_cast<int>(real("draw_distance"));
    r.frames.frames = static_cast<std::size_t>(whole("frames"));
    r.frames.seconds = real("seconds");
    r.frames.fps = real("fps");
    r.frames.low1 = real("low1");
    r.frames.low01 = real("low01");
    r.frames.p50 = real("p50_ms");
    r.frames.p95 = real("p95_ms");
    r.frames.p99 = real("p99_ms");
    r.frames.worst = real("worst_ms");
    r.cpu_ms = real("cpu_ms");
    r.update_ms = real("update_ms");
    r.wait_ms = real("wait_ms");
    r.gpu_ms = real("gpu_ms");
    r.load_seconds = real("load_s");
    r.background_seconds = real("background_s");
    r.peak_commit_mb = whole("peak_commit_mb");
    r.peak_working_set_mb = whole("peak_working_set_mb");
    r.vram_peak_mb = whole("vram_peak_mb");
    r.vram_budget_mb = whole("vram_budget_mb");
    return r;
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

std::filesystem::path new_benchmark_file() {
    const std::time_t now = std::time(nullptr);
    std::tm local{};
#ifdef _WIN32
    localtime_s(&local, &now);
#else
    localtime_r(&now, &local);
#endif
    char name[64];
    std::strftime(name, sizeof name, "bench-%Y%m%d-%H%M%S.txt", &local);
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

std::string benchmark_discord_text(const BenchmarkResult& r) {
    const auto* scene = benchmark_scene(r.scene);
    const std::string scene_name = scene ? tr(scene->name) : r.scene;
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
    add(r.vram_mb > 0 ? trf("Loading %.1f s · memory at most %.1f GB · video memory %.1f of %.1f GB", r.load_seconds, gigabytes(r.peak_commit_mb),
                            gigabytes(r.vram_peak_mb), gigabytes(r.vram_mb))
                      : trf("Loading %.1f s · memory at most %.1f GB", r.load_seconds, gigabytes(r.peak_commit_mb)));
    add(trf("Processor: %s (%d threads) · RAM %.0f GB · %s", r.cpu.c_str(), r.processors, gigabytes(r.ram_mb), r.os.c_str()));
    add(r.driver.empty() ? trf("Video card: %s · %s", r.gpu.c_str(), r.api.c_str())
                         : trf("Video card: %s · %s · driver %s", r.gpu.c_str(), r.api.c_str(), r.driver.c_str()));
    std::string settings = std::to_string(r.width) + "x" + std::to_string(r.height) + " " + window_shown(r.window);
    settings += std::string(" · ") + (r.renderer == "new" ? tr("new renderer") : tr("RTS renderer"));
    settings += " · " + preset_shown(r.preset);
    settings += " · " + aa_shown(r.aa);
    if (r.hdr) settings += " · HDR";
    if (r.grass) settings += std::string(" · ") + tr("grass");
    settings += " · " + trf("draw distance %d m", r.draw_distance);
    add(trf("Settings: %s", settings.c_str()));
    if (r.background_seconds >= 1.0)
        add(trf("The window was behind another for %.0f s of the measure: the numbers may be lower.", r.background_seconds));
    // One line for a program that gathers the results (English, no spaces in the values).
    std::string api = r.api;
    std::transform(api.begin(), api.end(), api.begin(), [](const unsigned char c) { return static_cast<char>(std::tolower(c)); });
    text += "`openrts-bench 1 " + r.scene + " " + r.version + " " + api + " " + (r.renderer.empty() ? "rts" : r.renderer) + " " +
            std::to_string(r.width) + "x" + std::to_string(r.height) + " preset=" + (r.preset.empty() ? "custom" : r.preset) + " aa=" + r.aa +
            " fps=" + number(r.frames.fps, 1) + " low1=" + number(r.frames.low1, 1) + " low01=" + number(r.frames.low01, 1) +
            " p50=" + number(r.frames.p50, 2) + " p95=" + number(r.frames.p95, 2) + " p99=" + number(r.frames.p99, 2) + " cpu=" +
            number(r.cpu_ms, 2) + " gpu=" + number(r.gpu_ms, 2) + " load=" + number(r.load_seconds, 1) + " ram=" +
            std::to_string(r.peak_commit_mb) + " vram=" + std::to_string(r.vram_peak_mb) + " threads=" + std::to_string(r.processors) + "`";
    return text;
}

ComputerInfo computer_info() {
    ComputerInfo info;
    info.processors = static_cast<int>(core::available_processors());
#ifdef _WIN32
    info.cpu = one_line(registry_text(L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", L"ProcessorNameString"));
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

bool BenchmarkRecorder::frame(const BenchmarkFrame& f) {
    switch (phase_) {
    case Phase::done: return false;
    case Phase::loading:
        if (!f.loaded) return false;
        load_seconds_ = process_seconds();
        warm_until_ = f.now + benchmark_warm_up_seconds;
        phase_ = Phase::warming;
        return false;
    case Phase::warming:
        if (f.now < warm_until_) return false;
        // This frame began in the warm-up: the measure from its end on.
        start_ = f.now;
        phase_ = Phase::measuring;
        return false;
    case Phase::measuring: break;
    }
    frames_.push_back(f.frame_ms);
    cpu_ += f.cpu_ms;
    update_ += f.update_ms;
    wait_ += f.wait_ms;
    if (f.gpu_ms >= 0.0) {
        gpu_ += f.gpu_ms;
        ++gpu_frames_;
    }
    if (f.background) background_ += f.frame_ms / 1000.0;
    vram_peak_ = (std::max)(vram_peak_, f.vram_mb);
    if (f.now - start_ < seconds_) return false;
    phase_ = Phase::done;
    return true;
}

double BenchmarkRecorder::progress(const double now) const noexcept {
    switch (phase_) {
    case Phase::loading:
    case Phase::warming: return 0.0;
    case Phase::measuring: return std::clamp((now - start_) / seconds_, 0.0, 1.0);
    case Phase::done: break;
    }
    return 1.0;
}

void BenchmarkRecorder::fill(BenchmarkResult& r) const {
    r.frames = summarise_frames(frames_);
    const double n = (std::max)(static_cast<double>(frames_.size()), 1.0);
    r.cpu_ms = cpu_ / n;
    r.update_ms = update_ / n;
    r.wait_ms = wait_ / n;
    r.gpu_ms = gpu_frames_ > 0 ? gpu_ / static_cast<double>(gpu_frames_) : 0.0;
    r.background_seconds = background_;
    r.load_seconds = load_seconds_;
    r.vram_peak_mb = vram_peak_;
}

} // namespace openrts::viewer
