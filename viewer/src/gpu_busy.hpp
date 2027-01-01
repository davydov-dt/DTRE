// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Other programs' load on the video card (docs/benchmark.md, "Other
// programs on the video card"): checked for 2 s before a benchmark starts
// (the launcher asks whether to start anyway; a start from the command line
// refuses without --benchmark-ignore-busy), and read every second through
// its measure, each part keeping the others' mean, most and seconds above
// the threshold. Read from Windows's "GPU Engine" counters (PDH), which
// every video card's driver fills, per process: a program's load is its
// busiest engine's share, as Task Manager's GPU column shows it. The
// programs' names stay on this computer (the result's files, the
// launcher); the site and the message for Discord get the numbers alone.

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace openrts::viewer {

// Above it the benchmark asks before it starts, and a second of the measure
// counts as loaded, %.
inline constexpr double gpu_busy_threshold = 10.0;
// The threshold used: gpu_busy_threshold, or OPENRTS_GPU_BUSY_THRESHOLD
// (0-100, for checks: 0 makes any other program's load "busy").
[[nodiscard]] double gpu_busy_limit();
// The check before the start, and the readings' spacing through a measure.
inline constexpr double gpu_busy_check_seconds = 2.0;
inline constexpr double gpu_busy_sample_seconds = 1.0;
// A part is marked (foreign_load_distorts) with this much above the
// threshold, or with the mean above it.
inline constexpr double gpu_busy_marked_seconds = 2.0;

// A program on the video card: its process, its file's name ("game.exe";
// "PID 1234" when it cannot be read), its share, % (in a reading its
// busiest engine's; over a part its mean, `most` its highest reading).
struct GpuProgramLoad {
    std::uint32_t pid = 0;
    std::string name;
    double percent = 0.0;
    double most = 0.0;
};

// One reading: the other programs' load (their sum on the busiest engine)
// and each program's, the busiest first (those from 0.5 %).
struct GpuLoadSample {
    bool ok = false; // the counters were read
    double others = 0.0;
    std::vector<GpuProgramLoad> programs;
};

// A "GPU Engine" counter's instance, "pid_1234_luid_0x00000000_0x0000D1F2_
// phys_0_eng_0_engtype_3D": its process, its engine (the text between the
// pid and the type: the card's and the engine's), its type ("3D").
struct GpuEngineInstance {
    std::uint32_t pid = 0;
    std::string engine;
    std::string type;
};
[[nodiscard]] std::optional<GpuEngineInstance> parse_gpu_engine_instance(std::string_view name);
// The engines counted: 3D, compute, graphics and CUDA, which take the
// frames' time; not copy, video decode and encode (a video played in a
// browser) and the like.
[[nodiscard]] bool gpu_engine_counted(std::string_view type);
// A counter's value as read: its instance's name and its %.
struct GpuEngineReading {
    std::string instance;
    double percent = 0.0;
};
// The readings put together: every process but `own` (the game and the
// programs that started it), the desktop's compositor (dwm.exe: it draws
// the game's window too) left out; `name_of` a process's file name.
[[nodiscard]] GpuLoadSample gpu_load_from_readings(std::span<const GpuEngineReading> readings, std::span<const std::uint32_t> own,
                                                   const std::function<std::string(std::uint32_t)>& name_of);

// The check before a start: its readings judged.
struct GpuBusyCheck {
    bool checked = false; // the counters could be read (else not busy)
    bool busy = false;    // the others' mean above the threshold
    double others = 0.0;  // their mean, %
    std::vector<GpuProgramLoad> programs; // each one's mean, the busiest first (at most 3, from 1 %)
};
[[nodiscard]] GpuBusyCheck judge_gpu_busy(std::span<const GpuLoadSample> samples, double threshold = gpu_busy_threshold);
// The programs as the player reads them: "Game.exe 45 %, other.exe 3 %".
[[nodiscard]] std::string gpu_programs_text(std::span<const GpuProgramLoad> programs);
// What the launcher says and the command line prints when it is busy: which
// programs, how much (the menu's language).
[[nodiscard]] std::string gpu_busy_text(const GpuBusyCheck& check);

// Through a part's measure: the others' load over its readings.
struct ForeignGpuLoad {
    bool measured = false; // read through the measure
    int samples = 0;
    double seconds = 0.0;      // the time the readings cover
    double mean = 0.0;         // %, over that time
    double most = 0.0;         // %, the highest reading
    double seconds_over = 0.0; // of it above the threshold
    double threshold = gpu_busy_threshold;
    // Each program's mean and highest, the busiest first (at most 3; the
    // names stay on this computer).
    std::vector<GpuProgramLoad> programs;
};
// A reading added, covering `seconds` of the part.
void add_gpu_load(ForeignGpuLoad& load, const GpuLoadSample& sample, double seconds);
// Whether the part is marked "may have been distorted": at least
// gpu_busy_marked_seconds above the threshold, or the mean above it.
[[nodiscard]] bool foreign_load_distorts(const ForeignGpuLoad& load);
// The mark: a part's note (an English key for tr(), as the others).
inline constexpr const char* foreign_load_note = "The measure may have been distorted by other programs' load on the video card.";
// The numbers in a line, without the names: the result's site note (in
// English) and the launcher's and Discord's line (tr()).
[[nodiscard]] std::string foreign_load_numbers_note(const ForeignGpuLoad& load);
[[nodiscard]] std::string foreign_load_text(const ForeignGpuLoad& load, bool with_names);

// The counters (Windows; elsewhere nothing is read). The first read primes
// them (a rate needs two); each read after it covers the time since the
// one before. Not thread-safe: one thread reads.
class GpuLoadReader {
public:
    GpuLoadReader();
    ~GpuLoadReader();
    GpuLoadReader(const GpuLoadReader&) = delete;
    GpuLoadReader& operator=(const GpuLoadReader&) = delete;
    [[nodiscard]] bool available() const noexcept;
    [[nodiscard]] GpuLoadSample read();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// The check: `seconds` of readings (half a second apart), blocking.
[[nodiscard]] GpuBusyCheck check_gpu_busy(double seconds = gpu_busy_check_seconds);

// The measure's readings: a thread of its own reading every second; a
// part's readings are those between begin_part and end_part.
class GpuLoadWatch {
public:
    GpuLoadWatch();
    ~GpuLoadWatch();
    GpuLoadWatch(const GpuLoadWatch&) = delete;
    GpuLoadWatch& operator=(const GpuLoadWatch&) = delete;
    void begin_part();
    [[nodiscard]] ForeignGpuLoad end_part();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace openrts::viewer
