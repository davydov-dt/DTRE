// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "gpu_busy.hpp"

#include "ui_text.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <map>
#include <mutex>
#include <thread>
#include <unordered_map>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <pdh.h>
#include <pdhmsg.h>
#include <tlhelp32.h>
#endif

namespace openrts::viewer {
namespace {

[[nodiscard]] std::string lower(std::string_view text) {
    std::string out(text);
    for (auto& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

// The programs' list kept short: the busiest first, at most `most`, those
// below `least` dropped.
void keep_busiest(std::vector<GpuProgramLoad>& programs, const std::size_t most, const double least) {
    std::erase_if(programs, [&](const GpuProgramLoad& p) { return p.percent < least; });
    std::stable_sort(programs.begin(), programs.end(), [](const GpuProgramLoad& a, const GpuProgramLoad& b) { return a.percent > b.percent; });
    if (programs.size() > most) programs.resize(most);
}

} // namespace

double gpu_busy_limit() {
    static const double limit = [] {
        const char* given = std::getenv("OPENRTS_GPU_BUSY_THRESHOLD");
        if (!given || !*given) return gpu_busy_threshold;
        char* end = nullptr;
        const double value = std::strtod(given, &end);
        return end != given && std::isfinite(value) ? std::clamp(value, 0.0, 100.0) : gpu_busy_threshold;
    }();
    return limit;
}

std::optional<GpuEngineInstance> parse_gpu_engine_instance(const std::string_view name) {
    constexpr std::string_view pid_mark = "pid_", type_mark = "_engtype_";
    if (!name.starts_with(pid_mark)) return std::nullopt;
    const auto digits_end = name.find('_', pid_mark.size());
    const auto type_at = name.find(type_mark);
    if (digits_end == std::string_view::npos || digits_end == pid_mark.size() || type_at == std::string_view::npos || type_at < digits_end)
        return std::nullopt;
    GpuEngineInstance instance;
    std::uint64_t pid = 0;
    for (std::size_t i = pid_mark.size(); i < digits_end; ++i) {
        if (name[i] < '0' || name[i] > '9') return std::nullopt;
        pid = pid * 10 + static_cast<std::uint64_t>(name[i] - '0');
        if (pid > 0xffffffffull) return std::nullopt;
    }
    instance.pid = static_cast<std::uint32_t>(pid);
    instance.engine = std::string(name.substr(digits_end + 1, type_at - digits_end - 1));
    instance.type = std::string(name.substr(type_at + type_mark.size()));
    return instance;
}

bool gpu_engine_counted(const std::string_view type) {
    const auto t = lower(type);
    return t.find("3d") != std::string::npos || t.find("compute") != std::string::npos || t.find("graphics") != std::string::npos ||
           t.find("cuda") != std::string::npos;
}

GpuLoadSample gpu_load_from_readings(const std::span<const GpuEngineReading> readings, const std::span<const std::uint32_t> own,
                                     const std::function<std::string(std::uint32_t)>& name_of) {
    GpuLoadSample sample;
    sample.ok = true;
    // By engine, the others' sum; by process and engine, its own.
    std::map<std::string, double> engines;
    std::map<std::uint32_t, std::map<std::string, double>> by_process;
    std::unordered_map<std::uint32_t, std::string> names;
    for (const auto& reading : readings) {
        if (!(reading.percent > 0.0) || !std::isfinite(reading.percent)) continue;
        const auto instance = parse_gpu_engine_instance(reading.instance);
        if (!instance || !gpu_engine_counted(instance->type)) continue;
        if (std::find(own.begin(), own.end(), instance->pid) != own.end()) continue;
        auto named = names.find(instance->pid);
        if (named == names.end()) named = names.emplace(instance->pid, name_of ? name_of(instance->pid) : std::string{}).first;
        if (lower(named->second) == "dwm.exe") continue;
        engines[instance->engine] += reading.percent;
        by_process[instance->pid][instance->engine] += reading.percent;
    }
    for (const auto& [engine, percent] : engines) sample.others = (std::max)(sample.others, percent);
    sample.others = std::clamp(sample.others, 0.0, 100.0);
    for (const auto& [pid, engines_of] : by_process) {
        double busiest = 0.0;
        for (const auto& [engine, percent] : engines_of) busiest = (std::max)(busiest, percent);
        busiest = (std::min)(busiest, 100.0);
        const auto& name = names[pid];
        sample.programs.push_back({.pid = pid, .name = name.empty() ? "PID " + std::to_string(pid) : name, .percent = busiest, .most = busiest});
    }
    keep_busiest(sample.programs, 16, 0.5);
    return sample;
}

GpuBusyCheck judge_gpu_busy(const std::span<const GpuLoadSample> samples, const double threshold) {
    GpuBusyCheck check;
    std::size_t read = 0;
    std::map<std::uint32_t, GpuProgramLoad> programs;
    for (const auto& sample : samples) {
        if (!sample.ok) continue;
        ++read;
        check.others += sample.others;
        for (const auto& program : sample.programs) {
            auto& p = programs[program.pid];
            p.pid = program.pid;
            p.name = program.name;
            p.percent += program.percent; // summed; divided below
            p.most = (std::max)(p.most, program.percent);
        }
    }
    if (read == 0) return check;
    check.checked = true;
    check.others /= static_cast<double>(read);
    for (auto& [pid, program] : programs) {
        program.percent /= static_cast<double>(read);
        check.programs.push_back(program);
    }
    keep_busiest(check.programs, 3, 1.0);
    check.busy = check.others > threshold;
    return check;
}

std::string gpu_programs_text(const std::span<const GpuProgramLoad> programs) {
    std::string text;
    for (const auto& program : programs) {
        char percent[32];
        std::snprintf(percent, sizeof percent, " %.0f %%", program.percent);
        text += (text.empty() ? "" : ", ") + program.name + percent;
    }
    return text;
}

std::string gpu_busy_text(const GpuBusyCheck& check) {
    if (check.programs.empty())
        return trf("Other programs are using the video card now: %.0f %% of it over 2 s. Measured with them, the numbers will be off: "
                   "close them, or start anyway.",
                   check.others);
    return trf("Other programs are using the video card now: %s (%.0f %% of it in all over 2 s). Measured with them, the numbers will be "
               "off: close them, or start anyway.",
               gpu_programs_text(check.programs).c_str(), check.others);
}

void add_gpu_load(ForeignGpuLoad& load, const GpuLoadSample& sample, const double seconds) {
    if (!sample.ok || !(seconds > 0.0)) return;
    const double before = load.seconds;
    const double after = before + seconds;
    load.measured = true;
    ++load.samples;
    load.mean = (load.mean * before + sample.others * seconds) / after;
    load.most = (std::max)(load.most, sample.others);
    if (sample.others > load.threshold) load.seconds_over += seconds;
    // Each program's mean over the time (absent from a reading: 0 in it).
    for (auto& program : load.programs) program.percent = program.percent * before / after;
    for (const auto& program : sample.programs) {
        auto it = std::find_if(load.programs.begin(), load.programs.end(), [&](const GpuProgramLoad& p) { return p.pid == program.pid; });
        if (it == load.programs.end()) {
            load.programs.push_back({.pid = program.pid, .name = program.name, .percent = 0.0, .most = 0.0});
            it = std::prev(load.programs.end());
        }
        it->percent += program.percent * seconds / after;
        it->most = (std::max)(it->most, program.percent);
    }
    load.seconds = after;
    // A few more than shown, so that one growing later is still there.
    std::stable_sort(load.programs.begin(), load.programs.end(), [](const GpuProgramLoad& a, const GpuProgramLoad& b) { return a.percent > b.percent; });
    if (load.programs.size() > 8) load.programs.resize(8);
}

bool foreign_load_distorts(const ForeignGpuLoad& load) {
    return load.measured && (load.seconds_over >= gpu_busy_marked_seconds || load.mean > load.threshold);
}

std::string foreign_load_numbers_note(const ForeignGpuLoad& load) {
    char text[200];
    std::snprintf(text, sizeof text, "Other programs on the video card: %.0f %% on average, %.0f %% at most, %.0f s of %.0f above %.0f %%.", load.mean,
                  load.most, load.seconds_over, load.seconds, load.threshold);
    return text;
}

std::string foreign_load_text(const ForeignGpuLoad& load, const bool with_names) {
    std::string text = trf("Other programs on the video card: %.0f %% on average, %.0f %% at most, %.0f s of %.0f above %.0f %%.", load.mean, load.most,
                           load.seconds_over, load.seconds, load.threshold);
    if (with_names) {
        std::vector<GpuProgramLoad> shown;
        for (const auto& program : load.programs)
            if (program.percent >= 1.0 && shown.size() < 3) shown.push_back(program);
        if (!shown.empty()) text += " " + trf("Busiest: %s.", gpu_programs_text(shown).c_str());
    }
    return text;
}

// The counters.
struct GpuLoadReader::Impl {
#ifdef _WIN32
    PDH_HQUERY query = nullptr;
    PDH_HCOUNTER counter = nullptr;
    bool primed = false;
#endif
    std::vector<std::uint32_t> own;
    std::unordered_map<std::uint32_t, std::string> names;
};

#ifdef _WIN32
namespace {

[[nodiscard]] std::string narrow(const wchar_t* wide) {
    if (!wide || !*wide) return {};
    const int bytes = WideCharToMultiByte(CP_UTF8, 0, wide, -1, nullptr, 0, nullptr, nullptr);
    if (bytes <= 1) return {};
    std::string out(static_cast<std::size_t>(bytes - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide, -1, out.data(), bytes, nullptr, nullptr);
    return out;
}

// This process and those that started it (the launcher; the A/B run's
// first start for its second), three up.
[[nodiscard]] std::vector<std::uint32_t> own_processes() {
    std::vector<std::uint32_t> own{GetCurrentProcessId()};
    const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return own;
    std::unordered_map<DWORD, DWORD> parents;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof entry;
    for (BOOL more = Process32FirstW(snapshot, &entry); more; more = Process32NextW(snapshot, &entry))
        parents[entry.th32ProcessID] = entry.th32ParentProcessID;
    CloseHandle(snapshot);
    DWORD at = GetCurrentProcessId();
    for (int up = 0; up < 3; ++up) {
        const auto parent = parents.find(at);
        if (parent == parents.end() || parent->second == 0 || std::find(own.begin(), own.end(), parent->second) != own.end()) break;
        own.push_back(parent->second);
        at = parent->second;
    }
    return own;
}

[[nodiscard]] std::string process_name(const std::uint32_t pid) {
    const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) return {};
    wchar_t path[MAX_PATH * 2]{};
    DWORD length = static_cast<DWORD>(std::size(path));
    std::string name;
    if (QueryFullProcessImageNameW(process, 0, path, &length)) {
        const wchar_t* file = path;
        for (const wchar_t* c = path; *c; ++c)
            if (*c == L'\\' || *c == L'/') file = c + 1;
        name = narrow(file);
    }
    CloseHandle(process);
    return name;
}

} // namespace
#endif

GpuLoadReader::GpuLoadReader() : impl_(std::make_unique<Impl>()) {
#ifdef _WIN32
    impl_->own = own_processes();
    if (PdhOpenQueryW(nullptr, 0, &impl_->query) != ERROR_SUCCESS) {
        impl_->query = nullptr;
        return;
    }
    if (PdhAddEnglishCounterW(impl_->query, L"\\GPU Engine(*)\\Utilization Percentage", 0, &impl_->counter) != ERROR_SUCCESS) {
        PdhCloseQuery(impl_->query);
        impl_->query = nullptr;
        impl_->counter = nullptr;
    }
#endif
}

GpuLoadReader::~GpuLoadReader() {
#ifdef _WIN32
    if (impl_->query) PdhCloseQuery(impl_->query);
#endif
}

bool GpuLoadReader::available() const noexcept {
#ifdef _WIN32
    return impl_->query != nullptr;
#else
    return false;
#endif
}

GpuLoadSample GpuLoadReader::read() {
#ifdef _WIN32
    if (!impl_->query) return {};
    if (PdhCollectQueryData(impl_->query) != ERROR_SUCCESS) return {};
    if (!impl_->primed) {
        impl_->primed = true;
        return {};
    }
    DWORD bytes = 0, count = 0;
    PDH_STATUS status = PdhGetFormattedCounterArrayW(impl_->counter, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100, &bytes, &count, nullptr);
    std::vector<GpuEngineReading> readings;
    if (status == static_cast<PDH_STATUS>(PDH_MORE_DATA) && bytes > 0) {
        std::vector<std::byte> buffer(bytes);
        auto* items = reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W*>(buffer.data());
        status = PdhGetFormattedCounterArrayW(impl_->counter, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100, &bytes, &count, items);
        if (status != ERROR_SUCCESS) return {};
        readings.reserve(count);
        for (DWORD i = 0; i < count; ++i) {
            const auto& value = items[i].FmtValue;
            if (value.CStatus != PDH_CSTATUS_VALID_DATA && value.CStatus != PDH_CSTATUS_NEW_DATA) continue;
            readings.push_back({narrow(items[i].szName), value.doubleValue});
        }
    } else if (status != ERROR_SUCCESS && status != static_cast<PDH_STATUS>(PDH_NO_DATA)) {
        return {};
    }
    auto& names = impl_->names;
    return gpu_load_from_readings(readings, impl_->own, [&names](const std::uint32_t pid) {
        auto it = names.find(pid);
        if (it == names.end()) it = names.emplace(pid, process_name(pid)).first;
        return it->second;
    });
#else
    return {};
#endif
}

GpuBusyCheck check_gpu_busy(const double seconds) {
    GpuLoadReader reader;
    if (!reader.available()) return {};
    (void)reader.read();
    std::vector<GpuLoadSample> samples;
    const int count = (std::max)(1, static_cast<int>(std::lround(seconds / 0.5)));
    for (int i = 0; i < count; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
        samples.push_back(reader.read());
    }
    return judge_gpu_busy(samples, gpu_busy_limit());
}

struct GpuLoadWatch::Impl {
    std::mutex mutex;
    std::condition_variable wake;
    bool stop = false;
    bool in_part = false;
    std::chrono::steady_clock::time_point part_start{}, last_read{};
    ForeignGpuLoad part;
    bool available = false;
    std::thread thread;
};

GpuLoadWatch::GpuLoadWatch() : impl_(std::make_unique<Impl>()) {
    Impl* raw = impl_.get();
    raw->thread = std::thread([raw] {
        GpuLoadReader reader;
        {
            const std::lock_guard lock(raw->mutex);
            raw->available = reader.available();
            raw->part.measured = raw->in_part && raw->available;
        }
        if (!reader.available()) return;
        (void)reader.read();
        auto last = std::chrono::steady_clock::now();
        std::unique_lock lock(raw->mutex);
        raw->last_read = last;
        while (!raw->stop) {
            raw->wake.wait_for(lock, std::chrono::duration<double>(gpu_busy_sample_seconds), [raw] { return raw->stop; });
            if (raw->stop) break;
            lock.unlock();
            const auto sample = reader.read();
            const auto now = std::chrono::steady_clock::now();
            lock.lock();
            if (raw->in_part) {
                // The reading's time inside the part.
                const auto from = (std::max)(last, raw->part_start);
                const double seconds = std::chrono::duration<double>(now - from).count();
                add_gpu_load(raw->part, sample, seconds);
            }
            last = now;
            raw->last_read = now;
        }
    });
}

GpuLoadWatch::~GpuLoadWatch() {
    {
        const std::lock_guard lock(impl_->mutex);
        impl_->stop = true;
    }
    impl_->wake.notify_all();
    if (impl_->thread.joinable()) impl_->thread.join();
}

void GpuLoadWatch::begin_part() {
    const std::lock_guard lock(impl_->mutex);
    impl_->part = {};
    impl_->part.measured = impl_->available;
    impl_->part.threshold = gpu_busy_limit();
    impl_->part_start = std::chrono::steady_clock::now();
    impl_->in_part = true;
}

ForeignGpuLoad GpuLoadWatch::end_part() {
    const std::lock_guard lock(impl_->mutex);
    impl_->in_part = false;
    auto part = std::move(impl_->part);
    impl_->part = {};
    if (part.programs.size() > 3) part.programs.resize(3);
    std::erase_if(part.programs, [](const GpuProgramLoad& p) { return p.percent < 0.5 && p.most < 1.0; });
    // Not one reading in the part (a part shorter than a second): not measured.
    if (part.samples == 0) part.measured = false;
    return part;
}

} // namespace openrts::viewer
