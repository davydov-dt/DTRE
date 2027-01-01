// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "host.hpp"

#include <float.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <optional>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <type_traits>
#include <utility>

namespace openrts::dllhost {

namespace {

Host* g_host = nullptr;

// Runs `f`, catching any structured exception (access violation, FP trap,
// stack overflow) a DLL raises. Returns the exception code, 0 when fine.
// Where the last caught exception happened (for the crash report).
struct CrashInfo {
    void* address = nullptr;
    ULONG_PTR access[2]{}; // access violations: 0 read / 1 write / 8 execute, and the address
    std::uint32_t params = 0;
};
thread_local CrashInfo g_crash;

int record_crash(EXCEPTION_POINTERS* info) {
    g_crash = {};
    if (info && info->ExceptionRecord) {
        g_crash.address = info->ExceptionRecord->ExceptionAddress;
        g_crash.params = info->ExceptionRecord->NumberParameters;
        for (DWORD i = 0; i < 2 && i < info->ExceptionRecord->NumberParameters; ++i)
            g_crash.access[i] = info->ExceptionRecord->ExceptionInformation[i];
    }
    return EXCEPTION_EXECUTE_HANDLER;
}

template <class F>
DWORD guarded(F&& f) {
    __try {
        f();
        return 0;
    } __except (record_crash(GetExceptionInformation())) {
        return GetExceptionCode();
    }
}

// "module+0xRVA" for a code address.
std::wstring describe_address(const void* address) {
    HMODULE module = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            static_cast<LPCWSTR>(address), &module) || !module) {
        wchar_t b[24];
        swprintf_s(b, L"0x%p", address);
        return b;
    }
    wchar_t name[MAX_PATH];
    const DWORD n = GetModuleFileNameW(module, name, MAX_PATH);
    std::wstring file(name, n);
    if (const auto slash = file.find_last_of(L"\\/"); slash != std::wstring::npos) file.erase(0, slash + 1);
    wchar_t b[48];
    swprintf_s(b, L"+0x%X", static_cast<unsigned>(reinterpret_cast<std::uintptr_t>(address) - reinterpret_cast<std::uintptr_t>(module)));
    return file + b;
}

std::wstring from_u16(std::u16string_view s) { return {reinterpret_cast<const wchar_t*>(s.data()), s.size()}; }
std::u16string to_u16(const wchar_t* s, std::size_t n) { return {reinterpret_cast<const char16_t*>(s), n}; }

std::wstring hex(std::uint32_t v) {
    wchar_t b[16];
    swprintf_s(b, L"0x%08X", v);
    return b;
}

std::wstring last_error_text() {
    const DWORD e = GetLastError();
    wchar_t* text = nullptr;
    FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, e,
                   0, reinterpret_cast<wchar_t*>(&text), 0, nullptr);
    std::wstring r = L"error " + std::to_wstring(e);
    if (text) {
        r += L": ";
        r += text;
        LocalFree(text);
        while (!r.empty() && (r.back() == L'\n' || r.back() == L'\r' || r.back() == L' ')) r.pop_back();
    }
    return r;
}

// The codes DLLVersion answers with a struct size, compared on load.
constexpr std::uint32_t size_codes[] = {
    abi::v_switch, abi::v_display, abi::v_screen, abi::v_loco, abi::v_loco_e, abi::v_loco_d, abi::v_engine,
    abi::v_engine_e, abi::v_engine_d, abi::v_light, abi::v_cabin, abi::v_int_light, abi::v_cls_sub, abi::v_object,
    abi::v_wagon, abi::v_activator, abi::v_track_item, abi::v_track_items_item,
};

const wchar_t* version_name(std::uint32_t code) {
    static const wchar_t* names[] = {L"", L"VERSION", L"SWITCH", L"DISPLAY", L"SCREEN", L"LOCO", L"LOCOE", L"LOCOD",
                                     L"ENGINE", L"ENGINEE", L"ENGINED", L"LIGHT", L"CABIN", L"INTLIGHT", L"CLSSUB",
                                     L"OBJECT", L"WAGON", L"ACTIVATOR", L"ADAPTER_COMPLIANCE", L"STACKSIZE",
                                     L"TRACKITEM", L"TRACKITEMITEM"};
    return code < 22 ? names[code] : L"?";
}

bool same_name(const wchar_t* a, const wchar_t* b) { return a && b && lstrcmpiW(a, b) == 0; }


// A switch's node moving `distance` positions from `from` towards `target`
// (RTS 0x4B30DC). Through a point of one of its Shortcut sets it jumps to
// the set's farthest point that is not past the target, at no cost:
// upwards the first point in (at, next] (0x4B3778), downwards the last in
// (next, at] (0x4B3884), which counts the point it stands on.
float advance_switch(const float from, const float target, float distance, const std::vector<std::vector<float>>* shortcuts) {
    float at = from;
    for (int guard = 0; guard < 16 && distance > 0.0f && at != target; ++guard) {
        const bool up = target > at;
        const float next = up ? (std::min)(at + distance, target) : (std::max)(at - distance, target);
        std::optional<std::pair<float, float>> jump; // the point passed, where it lands
        if (shortcuts) {
            for (const auto& set : *shortcuts) {
                std::optional<float> hit;
                std::optional<float> land;
                if (up) {
                    for (const float v : set) {
                        if (v > at && v <= next) {
                            hit = v;
                            break;
                        }
                    }
                    if (!hit) continue;
                    for (auto v = set.rbegin(); v != set.rend() && *v > *hit; ++v) {
                        if (*v <= target) {
                            land = *v;
                            break;
                        }
                    }
                } else {
                    for (auto v = set.rbegin(); v != set.rend(); ++v) {
                        if (*v <= at && *v > next) {
                            hit = *v;
                            break;
                        }
                    }
                    if (!hit) continue;
                    for (const float v : set) {
                        if (v >= *hit) break;
                        if (v >= target) {
                            land = v;
                            break;
                        }
                    }
                }
                if (land) {
                    jump = std::pair{*hit, *land};
                    break;
                }
            }
        }
        if (!jump) return next;
        distance -= std::abs(jump->first - at);
        at = jump->second;
    }
    return at;
}

// An AuxLibrary's var + 32 (protocol AuxExchange).
std::uint32_t exchange_word(const AuxMirror& info) {
    std::uint32_t word = 0;
    if (info.var.size() > 8) std::memcpy(&word, &info.var[8], sizeof(word));
    return word;
}
// Its var + 8 (AuxExchange::flags).
std::uint32_t flags_word(const AuxMirror& info) {
    std::uint32_t word = 0;
    if (info.var.size() > 2) std::memcpy(&word, &info.var[2], sizeof(word));
    return word;
}

} // namespace

const wchar_t* keep(std::deque<std::wstring>& strings, std::u16string_view text) {
    strings.push_back(from_u16(text));
    return strings.back().c_str();
}

bool load_module(Module& module, const std::wstring& path, std::wstring* exports) {
    module.path = path;
    // LOAD_WITH_ALTERED_SEARCH_PATH needs an absolute path: the DLL's own
    // folder is then searched for its dependencies.
    wchar_t full[MAX_PATH * 2];
    const DWORD n = GetFullPathNameW(path.c_str(), static_cast<DWORD>(std::size(full)), full, nullptr);
    const std::wstring absolute = n && n < std::size(full) ? std::wstring(full, n) : path;
    module.handle = LoadLibraryExW(absolute.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!module.handle) {
        module.failed = true;
        module.error = L"LoadLibrary: " + last_error_text();
        return false;
    }
    guard_keyboard(module.handle);
    auto proc = [&](const char* name) -> void* {
        void* p = reinterpret_cast<void*>(GetProcAddress(module.handle, name));
        if (p && exports) {
            if (!exports->empty()) *exports += L' ';
            for (const char* c = name + 1; *c; ++c) *exports += static_cast<wchar_t>(*c);
        }
        return p;
    };
    module.init = proc("_Init");
    module.run = proc("_Run");
    module.change_loco = proc("_ChangeLoco");
    module.lost_master = proc("_LostMaster");
    module.can_work_with = proc("_CanWorkWith");
    module.can_switch = proc("_CanSwitch");
    module.switched = proc("_Switched");
    module.alsn = proc("_ALSN");
    module.speed_limit = proc("_SpeedLimit");
    auto* version = reinterpret_cast<abi::DLLVersionFn>(GetProcAddress(module.handle, "_DLLVersion"));
    if (!GetProcAddress(module.handle, "_InitRTSLibrary")) {
        module.failed = true;
        module.error = L"no _InitRTSLibrary export: not an RTS DLL";
        return false;
    }
    if (!version) {
        module.failed = true;
        module.error = L"no _DLLVersion export";
        return false;
    }
    for (std::uint32_t code = 1; code < 22; ++code) {
        std::uint32_t value = 0;
        const DWORD crash = guarded([&] { value = version(code); });
        if (crash) {
            module.failed = true;
            module.error = L"DLLVersion(" + std::to_wstring(code) + L") crashed: " + hex(crash);
            return false;
        }
        module.version[code] = value;
    }
    return true;
}

std::wstring layout_mismatch(const Module& module) {
    std::wstring r;
    if (module.version[abi::v_version] != abi::ts_version)
        r += L"TS_VERSION " + std::to_wstring(module.version[abi::v_version]) + L" (host 104); ";
    for (const auto code : size_codes) {
        if (module.version[code] != abi::expected_size(code))
            r += std::wstring(version_name(code)) + L" " + std::to_wstring(module.version[code]) + L" (host " +
                 std::to_wstring(abi::expected_size(code)) + L"); ";
    }
    return r;
}

std::wstring choose_adapters(Module& module) {
    const std::uint32_t version = module.version[abi::v_version];
    module.loco_variant = module.cab_variant = module.signals_variant = 0;
    if (version < 101) return L"TS_VERSION " + std::to_wstring(version) + L" is older than RTS accepts (101)";
    if (module.version[abi::v_adapter_compliance] < abi::adapter_compliance) {
        // Without adapter compliance RTS wants the current sizes exactly.
        const auto mismatch = layout_mismatch(module);
        return mismatch.empty() ? L"" : L"layout differs and the DLL is not adapter-compliant: " + mismatch;
    }
    switch (version) {
    case 104: return {};
    case 101: module.loco_variant = 1; module.cab_variant = 1; module.signals_variant = 1; return {};
    case 102: module.loco_variant = 2; module.cab_variant = 1; module.signals_variant = 1; return {};
    case 103: module.cab_variant = 1; module.signals_variant = 1; return {};
    default: return L"TS_VERSION " + std::to_wstring(version) + L" has no adapters";
    }
}

Host::Host() {
    g_host = this;
    name_check_ = GetEnvironmentVariableW(L"OPENRTS_DLLHOST_NAME_CHECK", nullptr, 0) != 0;
}

Host::~Host() {
    if (g_host == this) g_host = nullptr;
    // Modules are left loaded: unloading Borland DLLs at exit is where they
    // tend to crash, and the process ends anyway.
}

Host* Host::current() { return g_host; }

void Host::log(const std::wstring& line) {
    if (log_.size() > 16000) return;
    log_ += line;
    log_ += L'\n';
}

std::wstring Host::take_log() { return std::exchange(log_, {}) + take_shell_asked(); }

void Host::prepare_fpu() {
    // RTS (C++ Builder) runs with 64-bit precision. Exceptions stay masked
    // here so a DLL's division by zero gives inf instead of killing the host
    // (an openRTS choice, docs/reverse/train-dll.md section 9).
    unsigned int cw = 0;
    _controlfp_s(&cw, _PC_64 | _MCW_EM, _MCW_PC | _MCW_EM);
}

void Host::fail(Module& module, const wchar_t* call, std::uint32_t code) {
    module.failed = true;
    std::wstring where = L" at " + describe_address(g_crash.address);
    if (code == EXCEPTION_ACCESS_VIOLATION && g_crash.params >= 2) {
        wchar_t b[64];
        swprintf_s(b, L", %ls 0x%08X", g_crash.access[0] == 1 ? L"writing" : g_crash.access[0] == 8 ? L"executing" : L"reading",
                   static_cast<unsigned>(g_crash.access[1]));
        where += b;
    }
    log(L"DLL " + module.path + L": " + call + L" crashed (" + hex(code) + where + L"); the DLL is switched off");
}

// A library not loaded (AuxLibrarySpec::stub): no entry points, so none of
// its calls is made; its variables and SMS are the car's as for a loaded one.
Module* Host::stub_module(const std::wstring& path) {
    const std::wstring name = L"(not loaded) " + path;
    for (auto& m : modules_)
        if (m->path == name) return m.get();
    auto module = std::make_unique<Module>();
    module->path = name;
    Module* m = module.get();
    modules_.push_back(std::move(module));
    log(L"DLL " + path + L": not loaded (a stub: openRTS's devices or nothing in its place)");
    return m;
}

Module* Host::module_for(const std::wstring& path) {
    for (auto& m : modules_) {
        if (lstrcmpiW(m->path.c_str(), path.c_str()) == 0) return m->failed ? nullptr : m.get();
    }
    auto module = std::make_unique<Module>();
    Module* m = module.get();
    modules_.push_back(std::move(module));
    if (!load_module(*m, path)) {
        log(L"DLL " + path + L": " + m->error);
        return nullptr;
    }
    if (const auto refusal = choose_adapters(*m); !refusal.empty()) {
        m->failed = true;
        m->error = refusal;
        log(L"DLL " + path + L": " + m->error);
        return nullptr;
    }
    if (!init_rts_library(*m)) return nullptr;
    return m;
}

bool Host::init_rts_library(Module& module) {
    auto* fn = reinterpret_cast<abi::InitRTSLibraryFn>(GetProcAddress(module.handle, "_InitRTSLibrary"));
    bool ok = false;
    prepare_fpu();
    if (const DWORD crash = guarded([&] { ok = fn(GetModuleHandleW(nullptr), &module); })) {
        fail(module, L"InitRTSLibrary", crash);
        return false;
    }
    module.rts_library = ok;
    if (!ok) {
        module.failed = true;
        module.error = L"InitRTSLibrary returned false (host functions missing?)";
        log(L"DLL " + module.path + L": " + module.error);
    }
    return ok;
}

// --- setup -------------------------------------------------------------------

bool Host::setup(const SetupRequest& request, std::vector<ModuleReport>& modules) {
    names_changed();
    cars_.clear();
    parked_.clear();
    cables_.clear();
    by_object_.clear();
    by_cabin_.clear();
    by_aux_.clear();
    strings_.clear();
    player_ = UINT32_MAX;
    // One train: the player's.
    if (trains_.empty()) trains_.push_back(std::make_unique<TrainMirror>());
    train_count_ = 1;
    trains_[0]->object.fill(0);
    trains_[0]->type = request.train_type;
    trains_[0]->object[0] = request.train_type;
    trains_[0]->first = 0;
    trains_[0]->count = request.cars.size();
    rts_root_ = from_u16(request.rts_root);
    if (!rts_root_.empty()) SetDllDirectoryW(rts_root_.c_str()); // bass.dll, CC3260MT.DLL
    items_.clear();
    units_.clear();
    window_.clear();
    sound_tables_.clear();
    add_sound_tables(request.sound_tables);

    for (std::uint32_t i = 0; i < request.cars.size(); ++i) {
        auto car = std::make_unique<CarMirror>();
        car->spec = request.cars[i];
        car->index = i;
        build_car(*car);
        cars_.push_back(std::move(car));
    }
    link_cars();

    // Load (but do not bind) every module now, so the game learns early which
    // DLLs refuse to run. A library not to be loaded (AuxLibrarySpec::stub)
    // is not: reported as such (until 2026-11-21 it was loaded here all the
    // same, mapped into the process with nothing of it called; the testers
    // asked for Brakes.dll not in the process at all).
    for (const auto& car : cars_) {
        auto report_module = [&](const std::u16string& path, const bool stub) {
            if (path.empty()) return;
            for (const auto& r : modules)
                if (r.path == path) return;
            ModuleReport report;
            report.path = path;
            if (stub) {
                report.status = 1;
                modules.push_back(std::move(report));
                return;
            }
            const Module* m = module_for(from_u16(path));
            report.status = m ? 0 : -1;
            for (const auto& mod : modules_)
                if (lstrcmpiW(mod->path.c_str(), from_u16(path).c_str()) == 0)
                    std::memcpy(report.version, mod->version, sizeof(report.version));
            modules.push_back(std::move(report));
        };
        report_module(car->spec.module, false);
        for (const auto& aux : car->spec.aux) report_module(aux.module, aux.stub);
    }
    return true;
}

void Host::add_sound_tables(const std::vector<SoundTableSpec>& tables) {
    for (const auto& spec : tables) {
        auto table = std::make_unique<SoundTable>();
        for (const auto& name : spec.names) table->names.push_back(from_u16(name));
        table->codes = spec.codes;
        table->pair_on = spec.pair_on;
        sound_tables_.push_back(std::move(table));
    }
}

// --- coupling and cutting (0x469ED8, 0x469858) ------------------------------------

// --- a saved game (RTS 0x57194C / 0x57CD78) --------------------------------------

namespace {

constexpr std::uint32_t saved_car_magic = 0x31534C44; // "DLS1"

struct SavedBytes {
    std::vector<std::uint8_t> data;
    template <class T>
    void put(const T& value) {
        static_assert(std::is_trivially_copyable_v<T>);
        raw(&value, sizeof(T));
    }
    void raw(const void* source, const std::size_t size) {
        const auto* bytes = static_cast<const std::uint8_t*>(source);
        data.insert(data.end(), bytes, bytes + size);
    }
    void floats(const std::vector<float>& list) {
        put(static_cast<std::uint32_t>(list.size()));
        raw(list.data(), list.size() * sizeof(float));
    }
    void text(const wchar_t* value) {
        const std::size_t n = value ? std::wcslen(value) : 0;
        put(static_cast<std::uint32_t>(n));
        raw(value, n * sizeof(wchar_t));
    }
};

struct SavedReader {
    const std::vector<std::uint8_t>& data;
    std::size_t at = 0;
    bool failed = false;
    template <class T>
    T get() {
        static_assert(std::is_trivially_copyable_v<T>);
        T value{};
        raw(&value, sizeof(T));
        return value;
    }
    bool raw(void* target, const std::size_t size) {
        if (failed || size > data.size() - at) {
            failed = true;
            return false;
        }
        std::memcpy(target, data.data() + at, size);
        at += size;
        return true;
    }
    // A list of floats into `into`, as many as both have; the rest skipped.
    void floats(float* into, const std::size_t have) {
        const auto n = get<std::uint32_t>();
        if (failed || n > (data.size() - at) / sizeof(float)) {
            failed = true;
            return;
        }
        const std::size_t taken = (std::min)(static_cast<std::size_t>(n), have);
        if (taken) std::memcpy(into, data.data() + at, taken * sizeof(float));
        at += static_cast<std::size_t>(n) * sizeof(float);
    }
    std::wstring text() {
        const auto n = get<std::uint32_t>();
        if (failed || n > (data.size() - at) / sizeof(wchar_t)) {
            failed = true;
            return {};
        }
        std::wstring value(n, L'\0');
        raw(value.data(), n * sizeof(wchar_t));
        return value;
    }
};

// The Engine's own fields RTS saves, its pointers left out: Power, Force,
// BrakeForce; IndependentBrakeValue .. CurrentMilepost (the rates, UR,
// battery, flags, Reverse, Wheelslip, ThrottlePosition); not GlobalMsg, a
// queue the host drains.
constexpr std::size_t engine_a_begin = offsetof(abi::Engine, power);
constexpr std::size_t engine_a_end = offsetof(abi::Engine, engine_voltage);
constexpr std::size_t engine_b_begin = offsetof(abi::Engine, independent_brake_value);
constexpr std::size_t engine_b_end = offsetof(abi::Engine, global_msg);

} // namespace

std::vector<CarDllState> Host::save_state() {
    std::vector<CarDllState> out;
    for (std::size_t i = 0; i < cars_.size(); ++i) {
        CarMirror& car = *cars_[i];
        if (!car.is_loco()) continue;
        SavedBytes b;
        b.put(saved_car_magic);
        b.put(static_cast<std::uint8_t>(car.spec.kind));
        b.put(static_cast<std::uint8_t>(car.initialised ? 1 : 0));
        abi::Locomotive* l = car.loco();
        b.put(l->loco_flags);
        b.put(l->main_res_pressure);
        b.put(l->sand_left);
        b.put(l->last_sanding);
        b.put(l->panto_burn_timer);
        b.put(car.wagon()->panto_raised);
        const auto* engine = car.engine.data();
        b.raw(engine + engine_a_begin, engine_a_end - engine_a_begin);
        b.raw(engine + engine_b_begin, engine_b_end - engine_b_begin);
        // ElectricEngine: the pantographs, the main switch, the power drawn;
        // DieselEngine: the diesel running, fuel, rpm (not its exhaust pointer).
        const std::size_t extra_end = car.spec.kind == car_electric ? sizeof(abi::ElectricEngine) : offsetof(abi::DieselEngine, ex);
        b.raw(engine + sizeof(abi::Engine), extra_end - sizeof(abi::Engine));
        b.floats(car.engine_voltage);
        b.floats(car.engine_current);
        b.floats(car.engine_force);
        b.floats(car.var);
        b.put(static_cast<std::uint32_t>(car.aux.size()));
        for (std::size_t k = 0; k < car.aux.size(); ++k) {
            b.text(car.aux[k].name);
            b.floats(k < car.aux_info.size() ? car.aux_info[k].var : std::vector<float>{});
        }
        b.put(static_cast<std::uint32_t>(car.switches.size()));
        for (const auto& s : car.switches) {
            b.put(s.state);
            b.put(s.set_state);
            b.put(s.fixed_state);
            b.put(s.current_frame);
        }
        for (const auto* doors : {&car.doors, &car.cab_doors}) {
            b.put(static_cast<std::uint32_t>(doors->size()));
            for (const auto& d : *doors) {
                b.put(d.state);
                b.put(d.set_state);
            }
        }
        b.put(static_cast<std::uint32_t>(car.lights.size()));
        for (const auto& light : car.lights) b.put(light.flags);
        b.put(static_cast<std::uint32_t>(car.internal_lights.size()));
        for (const auto& lamp : car.internal_lights) b.put(lamp.state);
        b.put(static_cast<std::uint32_t>(car.tex_changes.size()));
        for (const auto& change : car.tex_changes) {
            b.put(change.state);
            b.put(change.set_state);
        }
        out.push_back({.car = static_cast<std::uint32_t>(i), .bytes = std::move(b.data)});
    }
    return out;
}

bool Host::restore_state(const std::vector<CarDllState>& states, StepReply& reply) {
    std::size_t restored = 0;
    for (const auto& state : states) {
        if (state.car >= cars_.size()) continue;
        CarMirror& car = *cars_[state.car];
        SavedReader r{state.bytes};
        if (r.get<std::uint32_t>() != saved_car_magic || r.failed) {
            log(L"restore: car " + std::to_wstring(state.car) + L": not a saved DLL state");
            continue;
        }
        const auto kind = r.get<std::uint8_t>();
        const bool was_initialised = r.get<std::uint8_t>() != 0;
        if (!car.is_loco() || kind != static_cast<std::uint8_t>(car.spec.kind)) {
            log(L"restore: car " + std::to_wstring(state.car) + L": another kind of car than saved");
            continue;
        }
        abi::Locomotive* l = car.loco();
        // An engine whose DLL ran where the state was saved and has not
        // started here (an engine of the player's train outside his group:
        // another player's handed over in a coupling, or a saved game's) is
        // bound and Init now, then the saved state written over it as for a
        // saved game; its DLL goes on running from there (testers
        // 2026-12-04: the engine coupled on in the net stood dead till its
        // driver's partner sat in its cab).
        if (was_initialised && !car.initialised && (l->loco_flags & 0x88u) == 0 && bind(car)) init_car(car, init_state(car, false));
        // The master bit (and direction, sanding, the burnt pantograph) as
        // saved; in the player's join, cold, the cab, the script, the cab
        // loaded and AI stay as setup and enter made them.
        const auto flags = r.get<std::uint32_t>();
        constexpr std::uint32_t kept = 0xFCu;
        l->loco_flags = (flags & ~kept) | (l->loco_flags & kept);
        l->main_res_pressure = r.get<float>();
        l->sand_left = r.get<float>();
        l->last_sanding = r.get<float>();
        l->panto_burn_timer = r.get<float>();
        car.wagon()->panto_raised = r.get<decltype(car.wagon()->panto_raised)>();
        auto* engine = car.engine.data();
        r.raw(engine + engine_a_begin, engine_a_end - engine_a_begin);
        r.raw(engine + engine_b_begin, engine_b_end - engine_b_begin);
        const std::size_t extra_end = car.spec.kind == car_electric ? sizeof(abi::ElectricEngine) : offsetof(abi::DieselEngine, ex);
        r.raw(engine + sizeof(abi::Engine), extra_end - sizeof(abi::Engine));
        r.floats(car.engine_voltage.data(), car.engine_voltage.size());
        r.floats(car.engine_current.data(), car.engine_current.size());
        r.floats(car.engine_force.data(), car.engine_force.size());
        // RTS cuts a stack longer than the DLL's StackSize now (0x57CD78).
        r.floats(car.var.data(), car.var.size());
        const auto aux_count = r.get<std::uint32_t>();
        for (std::uint32_t k = 0; k < aux_count && !r.failed; ++k) {
            const auto name = r.text();
            std::size_t found = car.aux.size();
            for (std::size_t m = 0; m < car.aux.size(); ++m)
                if (car.aux[m].name && _wcsicmp(car.aux[m].name, name.c_str()) == 0) found = m;
            if (found < car.aux_info.size()) {
                auto& var = car.aux_info[found].var;
                r.floats(var.data(), var.size());
            } else {
                r.floats(nullptr, 0);
            }
        }
        const auto switch_count = r.get<std::uint32_t>();
        for (std::uint32_t k = 0; k < switch_count && !r.failed; ++k) {
            const auto s = r.get<decltype(abi::ActSwitch::state)>();
            const auto set = r.get<decltype(abi::ActSwitch::set_state)>();
            const auto fixed = r.get<decltype(abi::ActSwitch::fixed_state)>();
            const auto frame = r.get<float>();
            if (k >= car.switches.size()) continue;
            auto& sw = car.switches[k];
            sw.state = s;
            sw.set_state = set;
            sw.fixed_state = fixed;
            sw.current_frame = frame;
        }
        for (auto* doors : {&car.doors, &car.cab_doors}) {
            const auto n = r.get<std::uint32_t>();
            for (std::uint32_t k = 0; k < n && !r.failed; ++k) {
                const auto s = r.get<decltype(abi::ActDoor::state)>();
                const auto set = r.get<decltype(abi::ActDoor::set_state)>();
                if (k < doors->size()) {
                    (*doors)[k].state = s;
                    (*doors)[k].set_state = set;
                }
            }
        }
        const auto light_count = r.get<std::uint32_t>();
        for (std::uint32_t k = 0; k < light_count && !r.failed; ++k) {
            const auto f = r.get<std::uint32_t>();
            if (k < car.lights.size()) car.lights[k].flags = f;
        }
        const auto lamp_count = r.get<std::uint32_t>();
        for (std::uint32_t k = 0; k < lamp_count && !r.failed; ++k) {
            const auto s = r.get<std::uint32_t>();
            if (k < car.internal_lights.size()) car.internal_lights[k].state = s;
        }
        const auto change_count = r.get<std::uint32_t>();
        for (std::uint32_t k = 0; k < change_count && !r.failed; ++k) {
            const auto s = r.get<std::uint16_t>();
            const auto set = r.get<std::uint16_t>();
            if (k < car.tex_changes.size()) {
                car.tex_changes[k].state = s;
                car.tex_changes[k].set_state = set;
            }
        }
        if (r.failed) log(L"restore: car " + std::to_wstring(state.car) + L": its saved state is cut short");
        if (was_initialised && !car.initialised)
            log(L"restore: car " + std::to_wstring(state.car) + L": saved with its DLL running, which has not started now");
        ++restored;
    }
    // The groups by the master bits as saved (RTS 0x4F995C).
    if (restored) regroup();
    log(L"restore: " + std::to_wstring(restored) + L" of " + std::to_wstring(states.size()) + L" cars' DLL state put back");
    collect(reply);
    collect_air(reply);
    return true;
}

bool Host::reconsist(const ReconsistRequest& request, StepReply& reply) {
    names_changed();
    add_sound_tables(request.sound_tables);
    const CarMirror* player = player_ < cars_.size() ? cars_[player_].get() : nullptr;
    auto old = std::move(cars_);
    cars_.clear();
    while (trains_.size() < request.trains.size()) trains_.push_back(std::make_unique<TrainMirror>());
    train_count_ = request.trains.size();
    for (std::size_t t = 0; t < request.trains.size(); ++t) {
        auto& train = *trains_[t];
        train.type = request.trains[t].type;
        train.start_state = request.trains[t].start_state;
        train.object[0] = train.type;
        train.first = cars_.size();
        train.count = request.trains[t].cars.size();
        for (const auto& entry : request.trains[t].cars) {
            std::unique_ptr<CarMirror> car;
            if (entry.from >= 0 && static_cast<std::size_t>(entry.from) < old.size()) {
                car = std::move(old[static_cast<std::size_t>(entry.from)]);
            } else if (entry.from == reconsist_parked) {
                if (const auto it = parked_.find(entry.spec.key); it != parked_.end() && entry.spec.key) {
                    car = std::move(it->second);
                    parked_.erase(it);
                }
            }
            if (!car) {
                // A car not seen before (or named twice): a new mirror.
                car = std::make_unique<CarMirror>();
                car->spec = entry.spec;
                build_car(*car);
            }
            car->index = static_cast<std::uint32_t>(cars_.size());
            car->train = static_cast<std::uint32_t>(t);
            cars_.push_back(std::move(car));
        }
    }
    // The cars that left keep their mirrors (and stay known to the host
    // functions: a lost slave's LostMaster names them).
    for (auto& car : old) {
        if (!car) continue;
        car->wagon()->flags &= ~4u;
        if (!car->spec.key) continue; // nothing to find it by: dropped
        const auto key = car->spec.key;
        parked_[key] = std::move(car);
    }
    player_ = UINT32_MAX;
    for (std::size_t i = 0; i < cars_.size(); ++i)
        if (cars_[i].get() == player) player_ = static_cast<std::uint32_t>(i);
    link_cars();
    write_inputs(request.inputs);
    // RTS binds the new slaves with the train's state at the time (0x5026FC:
    // bit 1 when it moves); an activity's TrainState still replaces it.
    start_running_ = request.running;
    cables_.assign(cars_.size(), 0);
    for (std::size_t i = 0; i < cars_.size(); ++i) cables_[i] = cars_[i]->wagon()->flags & 0x30000u;
    // A train put down beside the player's as RTS's PLAYER type (3, its
    // DLLs running though nobody is in it; 2026-11-22): its masters bound
    // and Init now, in its own start state (ReconsistTrain::start_state);
    // regroup then takes their groups' slaves. A part cut off was bound
    // already; a remote train (2) and STATIC ones (0) run none.
    // A train put down and never run (no engine of it bound yet): its first
    // engine with a DLL leads it (LocoFlags bit 0), as the player's does. A
    // slave cut off keeps no master bit (RTS: dll_vl10k_couple).
    for (std::size_t t = 1; t < train_count_; ++t) {
        if (trains_[t]->type != 3) continue;
        bool started = false;
        CarMirror* first = nullptr;
        for (auto& c : cars_) {
            if (c->train != t || !c->is_loco()) continue;
            if (c->initialised || (c->loco()->loco_flags & 1u)) started = true;
            if (!first && !c->spec.module.empty()) first = c.get();
        }
        if (!started && first) first->loco()->loco_flags |= 1u;
    }
    for (auto& c : cars_) {
        if (c->train == 0 || !c->is_loco() || c->initialised || train_of(*c).type != 3) continue;
        abi::Locomotive* l = c->loco();
        if ((l->loco_flags & 1u) == 0 || (l->loco_flags & 0x88u) != 0) continue;
        if (bind(*c)) init_car(*c, init_state(*c, false));
    }
    regroup();
    collect(reply);
    return true;
}

void Host::build_car(CarMirror& car) {
    names_changed();
    const auto& spec = car.spec;
    abi::Wagon* w = car.wagon();
    w->is_locomotive = spec.kind;
    w->uid = spec.uid;
    w->durability = 1.0f;
    w->mass = spec.mass;
    w->ept_value = -1.0f;
    w->obj = &car.shape_object;
    w->wag = car.wag_type.data();

    car.lights.resize(spec.lights);
    for (std::size_t k = 0; k < car.lights.size(); ++k) {
        auto& light = car.lights[k];
        light.parent = w;
        if (k >= spec.light_specs.size()) continue;
        const auto& l = spec.light_specs[k];
        light.type = l.type;
        light.colour = l.colour;
        light.radius = l.radius;
        light.fade_in = l.fade_in;
        light.fade_out = l.fade_out;
        light.spot_exp = l.spot_exponent;
        // RTS's model axes negate x.
        light.position[0] = -l.position[0];
        light.position[1] = l.position[1];
        light.position[2] = l.position[2];
    }
    w->lights = car.lights.empty() ? nullptr : car.lights.data();
    car.doors.resize(spec.doors);
    car.door_clock.assign(spec.doors, 0.0f);
    for (std::size_t k = 0; k < car.doors.size(); ++k) {
        auto& door = car.doors[k];
        door.parent = w;
        door.anim_time = k < spec.door_times.size() ? spec.door_times[k] : 1.0f;
        door.global_id = k < spec.door_groups.size() ? spec.door_groups[k] : 0u;
    }
    w->num_doors = static_cast<abi::u16>(car.doors.size());
    w->doors = car.doors.empty() ? nullptr : car.doors.data();
    car.anims.resize(spec.animations.size());
    for (std::size_t i = 0; i < car.anims.size(); ++i) {
        car.anims[i].name = const_cast<wchar_t*>(keep(strings_, spec.animations[i]));
        if (i < spec.animation_specs.size()) {
            car.anims[i].num_key_frames = spec.animation_specs[i].key_frames;
            car.anims[i].anim_time = spec.animation_specs[i].time;
            car.anims[i].flags = spec.animation_specs[i].flags;
        }
    }
    w->num_anim = static_cast<abi::u16>(car.anims.size());
    w->anims = car.anims.empty() ? nullptr : car.anims.data();
    car.sound_ext.flags = 1 | 2; // discrete triggers, on
    car.sound_ext.sms = sound_table(spec.sound_ext);
    w->sound = &car.sound_ext;

    if (!car.is_loco()) return;
    abi::Locomotive* l = car.loco();
    l->num_engines = spec.num_engines;
    l->num_axles = spec.num_axles;
    l->lib_param = spec.lib_param;
    l->stack_size = spec.stack_size;
    if (spec.kind == car_diesel) {
        car.exhaust.resize(4);
        car.diesel()->fuel_amount = 5000.0f;
    }

    // Cabin
    if (spec.cab.present) {
        const auto& cab = spec.cab;
        abi::Cabin& c = car.cabin;
        c.parent = w;
        // As many as the .sd declares (RTS 0x51CD88), and every id it uses:
        // a DLL asking for an undeclared id below the count gets a switch at
        // state 0, not "none" (the MaDaDev brakes read "none" as -1, set).
        std::uint32_t n_switches = (std::min)(cab.switch_count, 4096u);
        for (const auto& s : cab.switches) n_switches = (std::max)(n_switches, s.id + 1);
        car.switches.resize(n_switches);
        car.held_switches.assign(n_switches, 0);
        car.switch_shortcuts.assign(n_switches, {});
        for (auto& s : car.switches) {
            s.parent = w;
            s.parent_obj = -1; // RTS: -1, none (0x52586C tests >= 0)
        }
        for (const auto& s : cab.switches) {
            abi::ActSwitch& sw = car.switches[s.id];
            sw.parent_obj = s.parent;
            sw.name = const_cast<wchar_t*>(keep(strings_, s.name));
            // As RTS's loader (0x51B98C): State and SetState start at the
            // States' second value; a KEY switch gets a "key out" state 0
            // below its positions (NumStates + 1) and starts with the key
            // out; FixedState only from its own keyword.
            const bool key = (s.flags & 2) != 0;
            sw.num_states = s.num_states + (key ? 1u : 0u);
            sw.initial_state = s.initial_state;
            sw.state = sw.set_state = key ? 0u : s.initial_state;
            sw.fixed_state = s.fixed_state;
            sw.flags = s.flags;
            std::memcpy(sw.key, s.keys, 4);
            sw.anim_time = s.anim_time;
            sw.current_frame = static_cast<float>(sw.state);
            sw.prec_dx = s.precision[0];
            sw.prec_dy = s.precision[1];
            car.switch_shortcuts[s.id] = s.shortcuts;
        }
        std::uint32_t n_displays = (std::min)(cab.display_count, 4096u);
        for (const auto& d : cab.displays) n_displays = (std::max)(n_displays, d.id + 1);
        car.displays.resize(n_displays);
        for (auto& d : car.displays) d.parent = w;
        for (const auto& d : cab.displays) {
            abi::ActDisplay& dp = car.displays[d.id];
            dp.name = const_cast<wchar_t*>(keep(strings_, d.name));
            std::memcpy(dp.values_range, d.range, sizeof(d.range));
            dp.granularity = d.granularity;
            dp.flags = d.flags;
            dp.num_hints = d.num_hints;
            dp.show_hint = -1;
            dp.state = d.initial_state; // RTS 0x51CD88: InitialState goes to State
        }
        build_screens(car, cab);
        car.internal_lights.resize(cab.internal_lights);
        for (std::size_t k = 0; k < car.internal_lights.size() && k < cab.internal_light_groups.size(); ++k)
            car.internal_lights[k].global_id = cab.internal_light_groups[k];
        // The rest as RTS fills it from the .sd (0x51C364): a DLL reads and
        // changes them (the ЭП2К's switches and rheostats dim a lamp by its
        // colour, radius and cone, and move it).
        for (std::size_t k = 0; k < car.internal_lights.size() && k < cab.internal_light_specs.size(); ++k) {
            auto& lamp = car.internal_lights[k];
            const auto& spec = cab.internal_light_specs[k];
            lamp.colour = spec.colour;
            std::memcpy(lamp.position, spec.position, sizeof(spec.position));
            std::memcpy(lamp.points, spec.points_to, sizeof(spec.points_to));
            // RTS's model axes negate x (0x51C364), as for the car's lights
            // above: a DLL moving a lamp writes it so (the ЭП2К's
            // assistant's desk lamp lit the driver's desk until 2026-12-11).
            lamp.position[0] = -lamp.position[0];
            lamp.points[0] = -lamp.points[0];
            lamp.radius[0] = spec.radius[0];
            lamp.radius[1] = spec.radius[1];
            lamp.spot_exp = spec.spot_exponent;
        }
        car.tex_changes.resize(cab.tex_changes);
        for (std::size_t k = 0; k < car.tex_changes.size(); ++k) {
            if (k < cab.tex_change_images.size()) car.tex_changes[k].tex_id = cab.tex_change_images[k];
            if (k < cab.tex_change_groups.size()) car.tex_changes[k].global_id = cab.tex_change_groups[k];
        }
        car.cab_doors.resize(cab.doors);
        for (std::size_t k = 0; k < car.cab_doors.size(); ++k) {
            auto& d = car.cab_doors[k];
            d.parent = w;
            if (k < cab.door_names.size()) d.name = const_cast<wchar_t*>(keep(strings_, cab.door_names[k]));
            if (k < cab.door_groups.size()) d.global_id = cab.door_groups[k];
            // CanBeOpened is flag 4 (RTS's cab loader; without the key the
            // door opens): DLLs take it away and give it back.
            if (k >= cab.door_can_open.size() || cab.door_can_open[k] != 0) d.flags |= 4u;
        }
        car.cab_windows.resize(cab.window_names.size());
        for (std::size_t k = 0; k < car.cab_windows.size(); ++k) {
            auto& window = car.cab_windows[k];
            window.parent = w;
            window.type = static_cast<abi::u8>(abi::ot_window);
            window.name = const_cast<wchar_t*>(keep(strings_, cab.window_names[k]));
            window.can_be_opened = k < cab.window_can_open.size() && cab.window_can_open[k] != 0;
            // The rest as RTS's cab loader fills it (X turned as RTS has it):
            // DLLs step through Cabin::Windows by RTS's size and read its
            // fields; left 0, the 2TE10L's driver's armrest never went up
            // (testers 2026-12-10).
            window.parent_obj = -1;
            if (k < cab.window_specs.size()) {
                const auto& spec = cab.window_specs[k];
                window.pos[0] = -spec.position[0];
                window.pos[1] = spec.position[1];
                window.pos[2] = spec.position[2];
                window.pos[3] = spec.radius;
                window.parent_obj = spec.parent;
                window.head_out_pos[0] = -spec.head_out[0];
                window.head_out_pos[1] = spec.head_out[1];
                window.head_out_pos[2] = spec.head_out[2];
                window.anim_time = spec.anim_time;
                window.soundproof[0] = spec.sound_closed;
                window.soundproof[1] = spec.sound_open;
                window.sms_trigger[0] = static_cast<short>(spec.sms_triggers[0]);
                window.sms_trigger[1] = static_cast<short>(spec.sms_triggers[1]);
                window.state = window.set_state = spec.opened ? 1u : 0u;
            }
        }
        car.cab_anims.resize(cab.animations.size());
        // As RTS fills them from the .sd (the ЭП20's mirrors go to a key
        // frame of their NumKeyFrames).
        for (std::size_t i = 0; i < car.cab_anims.size(); ++i) {
            car.cab_anims[i].name = const_cast<wchar_t*>(keep(strings_, cab.animations[i]));
            if (i < cab.animation_specs.size()) {
                car.cab_anims[i].num_key_frames = cab.animation_specs[i].key_frames;
                car.cab_anims[i].anim_time = cab.animation_specs[i].time;
                car.cab_anims[i].flags = cab.animation_specs[i].flags;
            }
        }
        c.num_switches = static_cast<abi::u32>(car.switches.size());
        c.switches = car.switches.empty() ? nullptr : car.switches.data();
        c.num_displays = static_cast<abi::u32>(car.displays.size());
        c.displays = car.displays.empty() ? nullptr : car.displays.data();
        c.num_lights = static_cast<abi::u32>(car.internal_lights.size());
        c.light = car.internal_lights.empty() ? nullptr : car.internal_lights.data();
        c.num_tex_changes = static_cast<abi::u32>(car.tex_changes.size());
        c.tex = car.tex_changes.empty() ? nullptr : car.tex_changes.data();
        c.num_doors = static_cast<abi::u32>(car.cab_doors.size());
        c.doors = car.cab_doors.empty() ? nullptr : car.cab_doors.data();
        c.num_windows = static_cast<abi::u32>(car.cab_windows.size());
        c.windows = car.cab_windows.empty() ? nullptr : car.cab_windows.data();
        c.num_anim = static_cast<abi::u32>(car.cab_anims.size());
        c.anims = car.cab_anims.empty() ? nullptr : car.cab_anims.data();
        c.signal_num_lights = cab.signal_lights;
        c.signal_num_aspects = cab.signal_aspects;
        c.signal_scripted = cab.signal_scripted ? 1u : 0u;
        c.signal.distance = -1.0f;
        c.signal.speed_limit = -1.0f;
        l->cab = &c;
    }
    car.sound_cab.flags = 1 | 2;
    car.sound_cab.sms = sound_table(spec.sound_cab);
}

void Host::link_cars() {
    names_changed();
    for (std::size_t t = 0; t < train_count_; ++t) trains_[t]->wagons.clear();
    for (auto& car : cars_) {
        auto& train = train_of(*car);
        train.wagons.push_back(car->wagon());
        car->wagon()->train_in = train.object.data();
        by_object_[car->object.data()] = car.get();
        by_object_[car->engine.data()] = car.get();
        if (car->spec.cab.present) by_cabin_[&car->cabin] = car.get();
        for (auto& shadow : car->shadows) {
            by_object_[shadow.loco.data()] = car.get();
            by_cabin_[shadow.cab.data()] = car.get();
        }
    }
    for (std::size_t i = 0; i < cars_.size(); ++i) {
        if (!cars_[i]->is_loco()) continue;
        auto& train = train_of(*cars_[i]);
        abi::Locomotive* l = cars_[i]->loco();
        l->first_in_group = &train.wagons[i - train.first];
        l->last_in_group = &train.wagons[i - train.first];
    }
}

// --- binding and Init (0x5026FC) ----------------------------------------------

bool Host::bind(CarMirror& car) {
    if (car.has_engine) return car.module && !car.module->failed;
    if (car.spec.module.empty()) return false;
    names_changed(); // its parameters and aux libraries are made now
    Module* m = module_for(from_u16(car.spec.module));
    if (!m) return false;
    car.module = m;
    ++m->refs;
    abi::Locomotive* l = car.loco();
    // StackSize: VariableStack, raised to what the DLL asks for.
    std::uint32_t stack = car.spec.stack_size;
    stack = (std::max)(stack, m->version[abi::v_stack_size]);
    l->stack_size = stack;
    car.var.assign((std::max)(stack, 1u), 0.0f);
    car.params.resize(car.spec.parameters.size());
    for (std::size_t i = 0; i < car.params.size(); ++i) {
        const auto& p = car.spec.parameters[i];
        car.params[i].name = const_cast<wchar_t*>(keep(strings_, p.name));
        car.params[i].value = p.value;
        car.params[i].str = p.text.empty() ? nullptr : const_cast<wchar_t*>(keep(strings_, p.text));
    }
    const std::uint32_t engines = (std::max)(car.spec.num_engines, 1u);
    car.engine_voltage.assign(engines, 0.0f);
    car.engine_current.assign(engines, 0.0f);
    car.engine_force.assign(engines, 0.0f);

    abi::Engine* e = car.eng();
    std::memset(car.engine.data(), 0, car.engine.size());
    e->cab = car.spec.cab.present ? &car.cabin : nullptr;
    e->sound = &car.sound_cab;
    e->var = car.var.data();
    e->parameters = car.params.empty() ? nullptr : car.params.data();
    e->num_parameters = static_cast<abi::u16>(car.params.size());
    e->num_lights = static_cast<abi::u16>(car.lights.size());
    e->engine_voltage = car.engine_voltage.data();
    e->engine_current = car.engine_current.data();
    e->engine_force = car.engine_force.data();
    e->ept_value = -1.0f;
    l->loco_a = e;
    l->lib_module = m;
    l->can_work_with = m->can_work_with;
    l->change_loco = m->change_loco;
    l->lost_slave = m->lost_master;
    l->alsn = m->alsn;
    l->speed_limit = m->speed_limit;
    if (car.spec.kind == car_electric) {
        auto* el = car.electric();
        el->loco = car.eng_e();
        el->init = m->init;
        el->run = m->run;
        el->can_switch = m->can_switch;
        el->switched = m->switched;
    } else {
        auto* dl = car.diesel();
        dl->loco = car.eng_d();
        dl->init = m->init;
        dl->run = m->run;
        dl->can_switch = m->can_switch;
        dl->switched = m->switched;
    }

    // Auxiliary libraries (0x56DC3C, 0x56E970).
    car.aux.clear();
    car.aux_info.clear();
    car.aux.reserve(car.spec.aux.size());
    car.aux_info.reserve(car.spec.aux.size());
    for (const auto& spec : car.spec.aux) {
        Module* am = spec.stub ? stub_module(from_u16(spec.module)) : module_for(from_u16(spec.module));
        if (!am) continue;
        ++am->refs;
        AuxMirror info;
        info.module = am;
        info.calls = spec.calls;
        info.var.assign((std::max)((std::max)(spec.stack_size, am->version[abi::v_stack_size]), 1u), 0.0f);
        info.params.resize(spec.parameters.size());
        for (std::size_t i = 0; i < info.params.size(); ++i) {
            const auto& p = spec.parameters[i];
            info.params[i].name = const_cast<wchar_t*>(keep(strings_, p.name));
            info.params[i].value = p.value;
            info.params[i].str = p.text.empty() ? nullptr : const_cast<wchar_t*>(keep(strings_, p.text));
        }
        info.has_sound = spec.has_sound;
        info.sound.flags = 1 | 2;
        info.sound.sms = sound_table(spec.sound_table);
        car.aux_info.push_back(std::move(info));
        abi::AuxLibrary lib{};
        lib.lib = am;
        lib.loco = l;
        lib.name = const_cast<wchar_t*>(keep(strings_, spec.name));
        lib.change_loco = am->change_loco;
        lib.lost_master = am->lost_master;
        lib.alsn = am->alsn;
        lib.speed_limit = am->speed_limit;
        lib.init = am->init;
        lib.run = am->run;
        lib.can_switch = am->can_switch;
        lib.switched = am->switched;
        car.aux.push_back(lib);
    }
    // Pointers into aux_info only after it stopped growing.
    for (std::size_t i = 0; i < car.aux.size(); ++i) {
        auto& info = car.aux_info[i];
        car.aux[i].var = info.var.data();
        car.aux[i].stack_size = static_cast<abi::u32>(info.var.size());
        car.aux[i].num_params = static_cast<abi::u16>(info.params.size());
        car.aux[i].params = info.params.empty() ? nullptr : info.params.data();
        car.aux[i].sound = info.has_sound ? &info.sound : nullptr;
        by_aux_[&car.aux[i]] = &car;
    }
    car.aux_stack.libs = car.aux.empty() ? nullptr : car.aux.data();
    car.aux_stack.count = static_cast<abi::u32>(car.aux.size());
    l->aux_libs = car.aux.empty() ? nullptr : &car.aux_stack;
    car.has_engine = true;
    return true;
}

std::uint32_t Host::init_state(const CarMirror& car, bool player) const {
    std::uint32_t state = 0;
    // Bit 0: the train has cars (a wagon or a cold engine); bit 1: it starts running.
    for (const auto& c : cars_) {
        if (c->train == car.train && (!c->is_loco() || (c->loco()->loco_flags & 8))) state |= 1;
    }
    if (start_running_) state |= 2;
    // An activity's TrainState replaces both bits (RTS 0x5026FC: train +0x14 -> +0x48).
    if (start_state_ >= 0) state = static_cast<std::uint32_t>(start_state_) & 0xFFu;
    // A train put down cold or on beside the player's (ReconsistTrain).
    // 2: running, whatever the player's train started as.
    if (const auto own = train_of(car).start_state; own == 2) {
        state = (state & 1u) | 2u;
        for (const auto& c : cars_)
            if (c->train == car.train && (!c->is_loco() || (c->loco()->loco_flags & 8))) state |= 1u;
    } else if (own >= 0) {
        state = static_cast<std::uint32_t>(own) & 0xFFu;
    }
    if (player) state |= 0x100;
    const auto type = train_of(car).type;
    if (type == 4) state |= 0x200;
    if (type == 5) state |= 0x400;
    return state;
}

std::uint32_t Host::run_state(const CarMirror& car) const {
    std::uint32_t state = 0;
    if (const_cast<CarMirror&>(car).wagon()->flags & 4) state |= 0x100;
    const auto type = train_of(car).type;
    if (type == 4) state |= 0x200;
    if (type == 5) state |= 0x400;
    return state;
}

bool Host::init_car(CarMirror& car, std::uint32_t state) {
    abi::Locomotive* l = car.loco();
    if (l->loco_flags & 0x20) return true; // already initialised
    Module& m = *car.module;
    bool ok = true;
    prepare_fpu();
    // Running (State bit 1) is a moving train's state in RTS (0x468C74 sets
    // it from the train's speed). A train put down running stands: Init
    // sees it moving forward at 0.01 m/s and then it stands again. The
    // ЭП1's DLL picks its working cab by the sign of the speed when
    // running, and standing readied neither cab while the air and the
    // breaker were up (testers, 2026-11-18: the 367 would not go in).
    abi::Wagon* w = car.wagon();
    const float speed = w->velocity;
    const bool nudged = (state & 2u) != 0 && std::abs(speed) < 0.01f;
    if (nudged) w->velocity = 0.01f;
    if (m.init) {
        auto* fn = reinterpret_cast<abi::InitFn>(m.init);
        abi::Locomotive* v = view(car, &m);
        const DWORD crash = guarded([&] { ok = fn(car.eng(), v, state, 0.0f, air_temperature_); });
        sync();
        if (crash) {
            fail(m, L"Init", crash);
            return false;
        }
    }
    if (ok) {
        // Auxiliary Init for every library that exports it (0x56EE38).
        for (std::size_t i = 0; i < car.aux.size() && ok; ++i) {
            Module& am = *car.aux_info[i].module;
            if (am.failed || !am.init) continue;
            auto* fn = reinterpret_cast<abi::AuxInitFn>(am.init);
            abi::Locomotive* v = view(car, &am);
            const DWORD crash = guarded([&] { ok = fn(&car.aux[i], v, state, 0.0f, air_temperature_); });
            sync();
            if (crash) {
                fail(am, L"Init (aux)", crash);
                ok = true;
            }
        }
    }
    if (nudged) car.wagon()->velocity = speed;
    if (!ok) {
        log(L"DLL " + m.path + L": Init returned false for car " + std::to_wstring(car.index));
        return false;
    }
    l->loco_flags |= 0x20;
    car.initialised = true;
    if (car.spec.kind == car_electric) car.wagon()->panto_raised = car.eng_e()->panto;
    // A DLL exporting SpeedLimit makes the train compute limits for it (train flag 0x400000).
    return true;
}

// --- entering a locomotive (0x468C74) ---------------------------------------------

bool Host::enter(const EnterRequest& request, const std::vector<CarInput>& inputs, StepReply& reply) {
    if (request.car >= cars_.size() || !cars_[request.car]->is_loco()) {
        log(L"enter: car " + std::to_wstring(request.car) + L" is not a locomotive");
        return false;
    }
    start_running_ = request.running;
    start_state_ = request.state;
    write_inputs(inputs);
    CarMirror& car = *cars_[request.car];
    abi::Locomotive* l = car.loco();
    for (auto& c : cars_) {
        if (c->is_loco()) c->loco()->loco_flags &= ~4u;
        c->wagon()->flags &= ~4u;
    }
    player_ = request.car;
    car.wagon()->flags |= 4;
    l->loco_flags |= 0x10 | 0x40;
    show_turns(); // relative to the engine entered, before its Init
    if (l->loco_flags & 0x88) { // cold or AI: no DLL
        collect(reply);
        collect_air(reply);
        return true;
    }
    if (!bind(car)) {
        collect(reply);
        collect_air(reply);
        return !car.spec.module.empty() ? false : true;
    }
    if (!init_car(car, init_state(car, true))) {
        collect(reply);
        collect_air(reply);
        return false;
    }
    // RTS after Init (0x503004): the engine's control chamber (PTValue) at
    // its pipe less 0.2, not below 0.
    car.wagon()->pt_value = (std::max)(car.wagon()->train_pipe_pressure - 0.2f, 0.0f);
    // ChangeLoco: the previous master is a locomotive that had this one as a slave.
    const abi::Locomotive* previous = nullptr;
    for (auto& c : cars_) {
        if (c.get() == &car || !c->is_loco()) continue;
        abi::Locomotive* o = c->loco();
        if (!(o->loco_flags & 0x11)) continue;
        for (std::uint32_t k = 0; k < o->num_slaves; ++k)
            if (o->slaves && o->slaves[k] == l) previous = o;
    }
    aux_change_loco(car, false, previous, car.wagon()->flags);
    if (car.module->change_loco && !car.module->failed) {
        auto* fn = reinterpret_cast<abi::ChangeLocoFn>(car.module->change_loco);
        const std::uint32_t flags = car.wagon()->flags;
        prepare_fpu();
        abi::Locomotive* v = view(car, car.module);
        CarMirror* pc = previous ? car_of(previous) : nullptr;
        const abi::Locomotive* pv = pc ? view(*pc, car.module) : nullptr;
        const DWORD crash = guarded([&] { fn(v, pv, flags); });
        sync();
        if (crash) fail(*car.module, L"ChangeLoco", crash);
    }
    group(car);
    collect(reply);
        collect_air(reply);
    return true;
}

std::pair<std::size_t, std::size_t> Host::cable_span(const CarMirror& car) const {
    const auto& train = train_of(car);
    const std::size_t n = train.first + train.count;
    const std::size_t at = car.index;
    std::size_t first = at, last = at;
    // Cars joined by control cables (Flags byte 3: 0x10000 front, 0x20000 rear).
    if (const_cast<CarMirror&>(car).wagon()->flags & 0x20000) {
        for (std::size_t k = at + 1; k < n; ++k) {
            const auto f = cars_[k]->wagon()->flags;
            if (!(f & 0x10000)) break;
            last = k;
            if (!(f & 0x20000)) break;
        }
    }
    if ((const_cast<CarMirror&>(car).wagon()->flags & 0x10000) && at > train.first) {
        for (std::size_t k = at; k-- > train.first;) {
            const auto f = cars_[k]->wagon()->flags;
            if (!(f & 0x20000)) break;
            first = k;
            if (!(f & 0x10000)) break;
        }
    }
    return {first, last};
}

void Host::group(CarMirror& player, const bool players) {
    show_turns(); // the slaves' Init below sees them relative to their master
    const auto& train = train_of(player);
    const std::size_t at = player.index;
    const auto [first, last] = cable_span(player);
    abi::Locomotive* master = player.loco();
    const bool is_master = (master->loco_flags & 1) != 0;
    std::uint32_t slaves = static_cast<std::uint32_t>(last - first);
    player.slaves.clear();
    if (!(slaves && is_master)) slaves = 0;
    // The group from the player's locomotive outward, nearest first, as RTS
    // follows it both ways from him (0x468C74). ed9m.dll's Run takes the
    // other head car as Slaves[NumSlaves - 1] and the car next to the cab as
    // Slaves[0] (decompiled, 2026-11-18): only this order gives both from
    // either cab. Listed in train order, the ЭД9М's rear cab took itself for
    // the other head car: its passenger doors never opened and its lamps
    // read the far end (testers).
    std::vector<std::size_t> order;
    for (std::size_t m = at + 1; m <= last; ++m) order.push_back(m);
    for (std::size_t m = at; m-- > first;) order.push_back(m);
    if (at >= first && at <= last) order.insert(order.begin(), at);
    for (const std::size_t m : order) {
        CarMirror& c = *cars_[m];
        if (c.is_loco()) {
            c.loco()->first_in_group = const_cast<abi::Wagon**>(&train.wagons[first - train.first]);
            c.loco()->last_in_group = const_cast<abi::Wagon**>(&train.wagons[last - train.first]);
        }
        if (slaves && (!c.is_loco() || (c.loco()->loco_flags & 0x88))) {
            --slaves;
            continue;
        }
        if (!c.is_loco() || m == at) continue;
        abi::Locomotive* sl = c.loco();
        if (slaves && master->can_work_with && player.module && !player.module->failed) {
            bool works = true;
            auto* fn = reinterpret_cast<abi::CanWorkWithFn>(master->can_work_with);
            const wchar_t* series = keep(strings_, c.spec.series);
            prepare_fpu();
            if (const DWORD crash = guarded([&] { works = fn(sl, series); })) {
                fail(*player.module, L"CanWorkWith", crash);
                works = false;
            }
            if (!works) {
                --slaves;
                continue;
            }
        }
        // In the player's join only in his group (0x468C74); the regroup of a
        // train the player left loads the cabs alone (0x4F995C).
        sl->loco_flags |= players ? 0x10u | 4u : 0x10u;
        if (slaves) {
            sl->loco_flags &= ~1u;
            c.slaves.clear();
            sl->slaves = nullptr;
            sl->num_slaves = 0;
        }
        if (bind(c)) init_car(c, init_state(c, false));
        if (slaves) player.slaves.push_back(sl);
    }
    master->num_slaves = static_cast<std::uint32_t>(player.slaves.size());
    master->slaves = player.slaves.empty() ? nullptr : player.slaves.data();
    show_turns();
}

// --- each step ---------------------------------------------------------------------

void Host::write_aux(const StepRequest& request) {
    for (const auto& p : request.aux_parameters) {
        if (p.car >= cars_.size()) continue;
        auto& car = *cars_[p.car];
        if (p.library >= car.aux_info.size() || p.index >= car.aux_info[p.library].params.size()) continue;
        car.aux_info[p.library].params[p.index].value = p.value;
    }
    for (auto& car : cars_)
        for (auto& aux : car->aux_info) aux.pending_writes.clear();
    for (const auto& w : request.aux_writes) {
        if (w.car >= cars_.size()) continue;
        auto& car = *cars_[w.car];
        if (w.library >= car.aux_info.size()) continue;
        car.aux_info[w.library].pending_writes.push_back(w);
    }
}

void Host::apply_aux_writes(CarMirror& car, AuxMirror& aux, const bool after_run) {
    std::size_t kept = 0;
    for (std::size_t k = 0; k < aux.pending_writes.size(); ++k) {
        const auto w = aux.pending_writes[k];
        if ((w.after_run != 0) != after_run) {
            aux.pending_writes[kept++] = w;
            continue;
        }
        if (w.target == 1) {
            if (car.spec.cab.present) car.cabin.signal.aspect[0] = w.bits;
            continue;
        }
        if (w.target == 2) {
            if (w.offset < car.displays.size()) std::memcpy(&car.displays[w.offset].value, &w.bits, sizeof w.bits);
            continue;
        }
        if (w.offset % 4 != 0 || w.offset / 4u >= aux.var.size()) continue;
        std::uint32_t word = 0;
        std::memcpy(&word, &aux.var[w.offset / 4u], sizeof word);
        word = (word & ~w.mask) | (w.bits & w.mask);
        std::memcpy(&aux.var[w.offset / 4u], &word, sizeof word);
    }
    aux.pending_writes.resize(kept);
}

void Host::write_inputs(const std::vector<CarInput>& inputs) {
    const std::size_t n = (std::min)(inputs.size(), cars_.size());
    for (std::size_t i = 0; i < n; ++i) {
        CarMirror& car = *cars_[i];
        const CarInput& in = inputs[i];
        abi::Wagon* w = car.wagon();
        // The player bit is the host's (set on enter); the rest is the game's,
        // the turn (bit 0) as show_turns has it below.
        car.turned = (in.flags & 1u) != 0;
        w->flags = (in.flags & ~4u) | (w->flags & 4u);
        w->coupling = in.coupling;
        w->mass = in.mass;
        w->velocity = in.velocity;
        w->acceleration = in.acceleration;
        w->resistance = in.resistance;
        w->slope = in.slope;
        w->zord = in.zord;
        w->brake_force = in.brake_force;
        w->brake_cylinder_pressure = in.brake_cylinder;
        w->independent_brake_pressure = in.independent;
        w->cylinder_pressure = (std::max)(in.brake_cylinder, in.independent);
        w->auxiliary_pressure = in.auxiliary;
        w->pt_value = in.control;
        w->train_pipe_pressure = in.train_pipe;
        w->charging_pipe_pressure = in.charging_pipe;
        w->handbrake_value = in.handbrake;
        // RTS resets these before the DLLs run (0x424488).
        w->force = 0.0f;
        w->train_pipe_rate = in.train_pipe;
        w->ept_value = -1.0f;
        if (car.is_loco()) car.loco()->main_res_pressure = in.main_reservoir;
        if (car.is_loco()) car.loco()->sand_left = in.sand_left;
        if (car.spec.kind == car_diesel && in.fuel_left >= 0.0f) car.diesel()->fuel_amount = in.fuel_left;
        if (car.is_loco() && car.initialised && in.clear_engine_flags) car.eng()->engine_flags &= ~in.clear_engine_flags;
        // The slip the game found after the last step: the DLL reads it in Run.
        if (car.is_loco() && car.initialised) car.eng()->wheelslip = in.wheelslip;
        if (car.is_loco() && car.initialised && in.equalising >= 0.0f) car.eng()->ur = in.equalising;
        if (car.is_loco() && car.initialised && in.engine_flags_word >= 0) car.eng()->flags = static_cast<std::uint32_t>(in.engine_flags_word);
        if (car.is_loco() && car.initialised && in.alsn_on_word >= 0) car.eng()->alsn_on = static_cast<std::uint16_t>(in.alsn_on_word);
        if (car.is_loco() && car.initialised && !std::isnan(in.current_milepost)) car.eng()->current_milepost = in.current_milepost;
        if (car.spec.kind == car_electric) {
            // RTS 0x503CE4 sets these before Run (the current from the last
            // step's PowerConsuming); a burnt pantograph is LocoFlags 0x200.
            car.electric()->line_voltage = in.line_voltage;
            car.electric()->line_freq = in.line_frequency;
            car.electric()->line_current = in.line_current;
            if (in.line_burnt)
                car.loco()->loco_flags |= 0x200u;
            else
                car.loco()->loco_flags &= ~0x200u;
        }
    }
    show_turns();
}

// RTS turns a turned car's Engine::Force round (0x424488), and DLLs turn
// their force by their own Flags bit 0 for the sections their master leads.
// Written for RTS, where the player's train is made up from his engine and
// that engine stands the right way in it, not all of them hold when the
// engine the player drives is the turned one: such an engine pulled against
// its reverser (testers 2026-12-12: an engine coupled front to front into
// another player's train, the train taking it in turned). The DLLs here see
// a car's turn relative to the master of its group (the cars its control
// cable joins), the rest of the player's train relative to his engine, as
// in a train made up from it; the force, the speeds, signals and track
// items keep the real turn. Nothing changes while that engine is not turned.
void Host::show_turns() {
    std::vector<const CarMirror*> frame(cars_.size(), nullptr);
    const auto masters = [&](const auto& each) {
        for (const auto& c : cars_)
            if (c->is_loco() && (c->loco()->loco_flags & 1u)) each(*c);
    };
    // A master and its slaves; then the cars the control cable joins to a
    // master (the group being made up, wagons in it).
    masters([&](const CarMirror& master) {
        frame[master.index] = &master;
        for (const auto* slave : master.slaves)
            if (const CarMirror* s = car_of(slave); s && s->index < frame.size()) frame[s->index] = &master;
    });
    const auto claim = [&](const CarMirror& master) {
        const auto [first, last] = cable_span(master);
        for (std::size_t k = first; k <= last && k < frame.size(); ++k)
            if (!frame[k]) frame[k] = &master;
    };
    const CarMirror* driver = player_ < cars_.size() && cars_[player_]->is_loco() ? cars_[player_].get() : nullptr;
    if (driver) claim(*driver);
    masters(claim);
    for (std::size_t i = 0; i < cars_.size(); ++i) {
        CarMirror& car = *cars_[i];
        const CarMirror* by = frame[i];
        if (!by && driver && car.train == driver->train) by = driver;
        car.frame_turned = by && by->turned;
        abi::Wagon* w = car.wagon();
        w->flags = (w->flags & ~1u) | (car.turned != car.frame_turned ? 1u : 0u);
    }
}

void Host::regroup() {
    // RTS 0x4F995C, train by train: the player's group, and in the trains
    // he left every master (LocoFlags 0x21) of a group.
    const bool player = player_ < cars_.size() && cars_[player_]->is_loco();
    if (player) regroup(*cars_[player_], true);
    // In the player's train a master outside his group too: an engine of
    // another player's train coupled on without the control cable, handed
    // over running with its driver at its controls (openrts_handover). RTS
    // keeps such an engine's group as it was; here its cars came from the
    // other player's openRTS and get their group again (testers 2026-12-04:
    // its second section stood dead).
    const auto players = player ? cable_span(*cars_[player_]) : std::pair<std::size_t, std::size_t>{};
    for (auto& c : cars_) {
        if (!c->is_loco() || (c->loco()->loco_flags & 0x21) != 0x21) continue;
        if (c->train == 0 && (!player || c->train != cars_[player_]->train || (c->index >= players.first && c->index <= players.second))) continue;
        regroup(*c, false);
    }
}

void Host::regroup(CarMirror& player, const bool players) {
    const std::vector<abi::Locomotive*> before = player.slaves;
    group(player, players);
    abi::Locomotive* master = player.loco();
    for (auto* slave : before) {
        if (std::find(player.slaves.begin(), player.slaves.end(), slave) != player.slaves.end()) continue;
        CarMirror* lost = car_of(slave);
        if (!lost) continue;
        slave->loco_flags &= ~4u; // no longer in the player's join
        if (!lost->initialised || !lost->module || lost->module->failed) continue;
        const std::uint32_t state = lost->wagon()->flags;
        aux_change_loco(*lost, true, master, state);
        if (lost->module->lost_master) {
            auto* fn = reinterpret_cast<abi::LostMasterFn>(lost->module->lost_master);
            prepare_fpu();
            abi::Locomotive* v = view(*lost, lost->module);
            const abi::Locomotive* mv = view(player, lost->module);
            const DWORD crash = guarded([&] { fn(v, mv, state); });
            sync();
            if (crash) fail(*lost->module, L"LostMaster", crash);
        }
    }
}

bool Host::step(const StepRequest& request, StepReply& reply) {
    day_time_ = request.day_time;
    night_ = request.night != 0;
    set_game_keyboard(request.keyboard != 0);
    set_pad_keys(request.pad_keys);
    train_reversed_ = request.train_direction == 0;
    air_temperature_ = request.air_temperature;
    // The player's cab's windows as the game has them (RTS keeps their State).
    if (request.cab_windows_car < cars_.size())
        for (std::size_t k = 0; k < request.cab_windows.size() && k < cars_[request.cab_windows_car]->cab_windows.size(); ++k) {
            auto& window = cars_[request.cab_windows_car]->cab_windows[k];
            window.state = window.set_state = request.cab_windows[k] ? 1u : 0u;
        }
    set_direction_ = 0;
    items_wanted_ = 0.0f;
    // The clicks on the displays' buttons since the last step, each car's
    // own (OpenRTS_NextDisplayEvent); those not taken are dropped.
    for (auto& car : cars_) {
        car->display_events.clear();
        car->display_event_next = 0;
    }
    for (const auto& e : request.display_events) {
        if (e.car < cars_.size() && cars_[e.car]->display_events.size() < 64) cars_[e.car]->display_events.push_back(e);
    }
    tape_car_ = request.tape_car;
    want_aux_vars_ = request.want_aux_vars != 0;
    tape_set_ = tape_started_ = false;
    mark_tape();
    // The route database's signals, the track items and the player's
    // train's item list, and the SMS objects' trigger pairs.
    for (const auto& u : request.signal_units) {
        auto data = std::make_unique<abi::RTSSignalData>();
        data->tile[0] = u.tile[0];
        data->tile[1] = u.tile[1];
        std::memcpy(data->pos, u.position, sizeof(data->pos));
        data->name = u.name.empty() ? nullptr : const_cast<wchar_t*>(keep(strings_, u.name));
        units_[u.id] = std::move(data);
    }
    for (const auto& item : request.items) add_item(item);
    window_.clear();
    for (const auto& e : request.track_items) {
        const auto it = items_.find(e.item);
        if (it == items_.end()) continue;
        window_.push_back({e.distance, e.z, e.pos, reinterpret_cast<abi::TrackItem*>(it->second.get())});
    }
    for (const auto& p : request.sound_pairs) {
        if (p.car >= cars_.size()) continue;
        CarMirror& car = *cars_[p.car];
        std::array<std::uint32_t, 8>* block = nullptr;
        abi::SMSObject* sound = nullptr;
        if (p.object == sound_exterior) {
            block = &car.pairs_ext;
            sound = &car.sound_ext;
        } else if (p.object == sound_cabin) {
            block = &car.pairs_cab;
            sound = &car.sound_cab;
        } else if (p.object >= 0 && static_cast<std::size_t>(p.object) < car.aux_info.size()) {
            block = &car.aux_info[static_cast<std::size_t>(p.object)].pairs;
            sound = &car.aux_info[static_cast<std::size_t>(p.object)].sound;
        }
        if (!block) continue;
        std::memcpy(block->data(), p.on, sizeof(p.on));
        std::memcpy(block->data() + 4, p.known, sizeof(p.known));
        sound->paired_flags = block->data();
    }
    write_inputs(request.cars);
    write_aux(request);
    // A control cable connected or parted (the car menu): the multiple-unit
    // groups again (RTS 0x4F995C).
    {
        bool changed = cables_.size() != cars_.size();
        cables_.resize(cars_.size());
        for (std::size_t i = 0; i < cars_.size(); ++i) {
            const std::uint32_t bits = cars_[i]->wagon()->flags & 0x30000u;
            if (bits != cables_[i]) changed = true;
            cables_[i] = bits;
        }
        if (changed) regroup();
    }
    signals(request);
    for (auto& car : cars_) {
        // RTS 0x424488: no Run for another player's train (kind 2) or the
        // engineer's on a helper (4); their DLLs keep their state.
        const auto type = train_of(*car).type;
        if (type == 2 || type == 4) continue;
        if (car->is_loco() && car->initialised && car->module && !car->module->failed)
            run_car(*car, request.dt, request.air_temperature);
    }
    // Cab switches move towards SetState and report arriving (0x526CB0).
    for (auto& car : cars_) {
        if (!car->initialised) continue;
        for (std::uint32_t id = 0; id < car->switches.size(); ++id) {
            abi::ActSwitch& sw = car->switches[id];
            // RTS 0x52586C: a ParentObject switch takes its parent's
            // SetState, then moves there as any switch (the EP1M's blind).
            if (sw.parent_obj >= 0 && static_cast<std::uint32_t>(sw.parent_obj) < car->switches.size()
                && static_cast<std::uint32_t>(sw.parent_obj) != id) {
                sw.set_state = car->switches[static_cast<std::uint32_t>(sw.parent_obj)].set_state;
            }
            const float target = static_cast<float>(sw.set_state);
            if (id < car->held_switches.size() && car->held_switches[id]) {
                // Dragged: the frame stays where the player put it, until
                // the switch is sent elsewhere (a DLL's SetSwitch, a click).
                if (sw.state == sw.set_state) continue;
                car->held_switches[id] = 0;
            }
            if (sw.state == sw.set_state) {
                sw.current_frame = target;
                continue;
            }
            const float rate = sw.anim_time > 0.0f ? request.dt / sw.anim_time : 1e9f;
            const auto* shortcuts = id < car->switch_shortcuts.size() ? &car->switch_shortcuts[id] : nullptr;
            const float next = sw.anim_time > 0.0f ? advance_switch(sw.current_frame, target, rate, shortcuts) : target;
            if (next == target) {
                sw.current_frame = target;
                const std::uint32_t previous = sw.state;
                sw.state = sw.set_state;
                switched(*car, id, previous);
            } else {
                sw.current_frame = next;
            }
        }
    }
    // Exterior doors a DLL sends by SetState itself: State follows once the
    // door has had its AnimTime (not traced in RTS; GM_DOOR_OPEN / CLOSE set
    // State at once, below).
    for (auto& car : cars_) {
        for (std::size_t k = 0; k < car->doors.size() && k < car->door_clock.size(); ++k) {
            auto& door = car->doors[k];
            if (door.state == door.set_state) {
                car->door_clock[k] = 0.0f;
                continue;
            }
            car->door_clock[k] += request.dt;
            if (car->door_clock[k] >= door.anim_time) {
                door.state = door.set_state;
                car->door_clock[k] = 0.0f;
            }
        }
    }
    collect(reply);
    reply.set_direction = set_direction_;
    reply.items_wanted = items_wanted_;
    reply.tape_set = tape_set_ ? 1 : 0;
    reply.tape_restart = tape_started_ ? 1 : 0;
    reply.tape_car = tape_car_;
    if (name_check_ && ++name_check_steps_ % 200 == 0) report_names();
    return true;
}

namespace {

// What RTS takes of a car's engine as soon as its Run has returned, before
// the next car's (0x424488, 0x5031D8): the forces, the brakes' demands, the
// rates of the air and the fuel, the sanding. Until 2026-12-25 all was read
// after the last car's Run: where a master clears its slaves' forces in its
// own Run (each slave works its own out in its), the sections ahead of it
// pulled nothing with the rear cab driven (testers: a ВЛ80С of three
// sections).
void read_run(const CarMirror& car, EngineOutput& o) {
    const abi::Engine* e = reinterpret_cast<const abi::Engine*>(car.engine.data());
    o.force = e->force;
    o.brake_force = e->brake_force;
    o.engine_force_count = static_cast<std::uint8_t>((std::min)(car.engine_force.size(), o.engine_forces.size()));
    for (std::size_t k = 0; k < o.engine_force_count; ++k) o.engine_forces[k] = car.engine_force[k];
    o.independent_brake = e->independent_brake_value;
    o.train_pipe_rate = e->train_pipe_rate;
    o.auxiliary_rate = e->auxilary_rate;
    o.main_reservoir_rate = e->main_res_rate;
    o.charging_rate = e->charging_rate;
    o.handbrake_percent = e->handbrake_percent;
    o.ep_value = e->ept_value;
    o.systems = e->brake_systems_engaged;
    o.sanding = e->sanding;
    o.engine_flags = e->engine_flags;
    if (car.spec.kind == car_diesel) o.fuel_consuming = static_cast<const abi::DieselEngine*>(e)->fuel_consuming;
}

} // namespace

void Host::run_car(CarMirror& car, float dt, float air_temperature) {
    abi::Wagon* w = car.wagon();
    const std::uint32_t state = run_state(car);
    if (car.spec.kind == car_electric) w->panto_raised = car.eng_e()->panto;
    // The speed along the engine's own front: by its real turn.
    const bool flipped = car.turned;
    if (flipped) {
        w->velocity = -w->velocity;
        w->acceleration = -w->acceleration;
    }
    prepare_fpu();
    for (std::size_t i = 0; i < car.aux.size(); ++i) {
        // Run handlers before the main DLL (AuxCall order < 0).
        Module& am = *car.aux_info[i].module;
        if (am.failed || !am.run) continue;
        for (const auto& call : car.aux_info[i].calls) {
            if (call.event != aux_run || call.order >= 0) continue;
            car.aux_info[i].exchange_before = exchange_word(car.aux_info[i]);
            apply_aux_writes(car, car.aux_info[i], false);
            car.aux[i].lib_flags &= ~1u;
            auto* fn = reinterpret_cast<abi::AuxRunFn>(am.run);
            abi::Locomotive* v = view(car, &am);
            const DWORD crash = guarded([&] { fn(&car.aux[i], v, state, dt, air_temperature); });
            sync();
            if (crash) fail(am, L"Run (aux)", crash);
            apply_aux_writes(car, car.aux_info[i], true);
        }
    }
    if (car.module->run) {
        auto* fn = reinterpret_cast<abi::RunFn>(car.module->run);
        abi::Locomotive* v = view(car, car.module);
        const DWORD crash = guarded([&] { fn(car.eng(), v, state, dt, air_temperature); });
        sync();
        if (crash) fail(*car.module, L"Run", crash);
    }
    // The cab's aspect as Brakes.dll's Run would read it (after the train's
    // DLL), not openRTS's speed recorder's ВК write that comes after it.
    car.run_aspect = car.spec.cab.present ? car.cabin.signal.aspect[0] : 8u;
    for (std::size_t i = 0; i < car.aux.size(); ++i) {
        Module& am = *car.aux_info[i].module;
        if (am.failed || !am.run) continue;
        for (const auto& call : car.aux_info[i].calls) {
            if (call.event != aux_run || call.order < 0) continue;
            car.aux_info[i].exchange_before = exchange_word(car.aux_info[i]);
            apply_aux_writes(car, car.aux_info[i], false);
            car.aux[i].lib_flags |= 1u;
            auto* fn = reinterpret_cast<abi::AuxRunFn>(am.run);
            abi::Locomotive* v = view(car, &am);
            const DWORD crash = guarded([&] { fn(&car.aux[i], v, state, dt, air_temperature); });
            sync();
            if (crash) fail(am, L"Run (aux)", crash);
            apply_aux_writes(car, car.aux_info[i], true);
        }
    }
    // A library without a Run this step still takes its writes. One not
    // loaded (AuxLibrarySpec::stub: openRTS's devices in place of
    // Brakes.dll) has its exchange word read after the train's DLL ran and
    // its commands (0x10 .. 0x8000) cleared, as Brakes.dll's Run ends
    // (docs/reverse/brakes-dll.md 5): until 2026-11-21 the word was never
    // read there, and the ЭД9М's ЭПТ requests at low speed went nowhere.
    for (auto& aux : car.aux_info) {
        if (aux.module && !aux.module->run && aux.var.size() > 8) {
            aux.exchange_before = exchange_word(aux);
            const std::uint32_t kept = aux.exchange_before & ~0xFFF0u;
            std::memcpy(&aux.var[8], &kept, sizeof(kept));
        }
        apply_aux_writes(car, aux, false);
        apply_aux_writes(car, aux, true);
    }
    if (flipped) {
        w->velocity = -w->velocity;
        w->acceleration = -w->acceleration;
    }
    if (car.spec.kind == car_electric) w->panto_raised = car.eng_e()->panto;
    read_run(car, car.ran.emplace());
}

void Host::signals(const StepRequest& request) {
    const abi::SpeedLimitDescr route{request.route.limit, request.route.next_limit, request.route.distance};
    const abi::SpeedLimitDescr signal{request.signal.limit, request.signal.next_limit, request.signal.distance};
    const abi::SpeedLimitDescr event{request.event.limit, request.event.next_limit, request.event.distance};
    std::vector<abi::SignalsInfo> ahead(request.signals_ahead.size());
    for (std::size_t i = 0; i < ahead.size(); ++i) {
        const auto& s = request.signals_ahead[i];
        ahead[i].distance = s.distance;
        std::memcpy(ahead[i].aspect, s.aspect, sizeof(s.aspect));
        ahead[i].flags = s.flags;
        ahead[i].speed_limit = s.speed_limit;
        ahead[i].signal = unit(s.unit);
    }
    float limit = -1.0f;
    for (const float v : {route.limit, signal.limit, event.limit})
        if (v >= 0.0f && (limit < 0.0f || v < limit)) limit = v;
    // Cabin::Signal (RTS 0x508520): the leading cab gets the next signal
    // (distance, aspect, its speed limit), the cab at the other end
    // BLOCK_OBSTRUCTED (8) at 0 m; the DLLs read it, the cab's locomotive
    // signal lights show its aspect.
    if (train_count_ > 0 && trains_[0]->count > 0) {
        // The player's train: the signal pass runs for train types 1, 2 and 4.
        const auto& train = *trains_[0];
        const std::size_t leading = train_reversed_ ? train.first + train.count - 1 : train.first;
        for (std::size_t i = train.first; i < train.first + train.count; ++i) {
            CarMirror& car = *cars_[i];
            if (!car.spec.cab.present) continue;
            auto& s = car.cabin.signal;
            s = {};
            s.speed_limit = -1.0f;
            if (i == leading && !ahead.empty()) {
                s.distance = ahead.front().distance;
                std::memcpy(s.aspect, ahead.front().aspect, sizeof(s.aspect));
                s.flags = ahead.front().flags;
                s.speed_limit = ahead.front().speed_limit;
                s.signal = ahead.front().signal;
            } else if (i == leading) {
                s.aspect[0] = 0; // no signal known ahead
            } else {
                s.aspect[0] = 8;
            }
        }
    }
    prepare_fpu();
    for (auto& carp : cars_) {
        CarMirror& car = *carp;
        if (car.train != 0 || !car.is_loco() || !car.initialised || !car.module || car.module->failed) continue;
        if (car.module->speed_limit) {
            auto* fn = reinterpret_cast<abi::SpeedLimitFn>(car.module->speed_limit);
            abi::Locomotive* v = view(car, car.module);
            const DWORD crash = guarded([&] { fn(v, route, signal, event); });
            sync();
            if (crash) fail(*car.module, L"SpeedLimit", crash);
        }
        for (std::size_t i = 0; i < car.aux.size(); ++i) {
            Module& am = *car.aux_info[i].module;
            if (am.failed || !am.speed_limit) continue;
            for (const auto& call : car.aux_info[i].calls) {
                if (call.event != aux_speed_limit) continue;
                auto* fn = reinterpret_cast<abi::AuxSpeedLimitFn>(am.speed_limit);
                const DWORD crash = guarded([&] { fn(&car.aux[i], route, signal, event); });
                sync();
                if (crash) fail(am, L"SpeedLimit (aux)", crash);
                break;
            }
        }
        // ALSN only for cabs with scripted signal lights (Cabin::SignalScripted).
        if (!car.spec.cab.present || !car.cabin.signal_scripted) continue;
        // RTS 0x508520: ALSN(loco, A ahead of the front, B behind the rear,
        // C being passed, the lowest limit, the next speed post's limit and
        // its distance (floats in the two integer slots), the locomotive
        // facing against the train's direction).
        const bool reversed = car.turned != train_reversed_;
        std::int32_t x = 0, y = 0;
        std::memcpy(&x, &request.next_limit, sizeof x);
        std::memcpy(&y, &request.next_limit_distance, sizeof y);
        // Older DLLs get 28-byte SignalsInfo (no RTSSignalData pointer, adapter code 23).
        struct Array {
            std::vector<abi::SignalsInfo> info;
            std::vector<std::uint8_t> packed;
        };
        std::array<Array, 3> arrays;
        const std::vector<SignalInput>* sources[3] = {&request.alsn_ahead, &request.alsn_behind, &request.alsn_passing};
        for (std::size_t k = 0; k < 3; ++k) {
            arrays[k].info.resize(sources[k]->size());
            for (std::size_t j = 0; j < sources[k]->size(); ++j) {
                const auto& s = (*sources[k])[j];
                auto& d = arrays[k].info[j];
                d.distance = s.distance;
                std::memcpy(d.aspect, s.aspect, sizeof(s.aspect));
                d.flags = s.flags;
                d.speed_limit = s.speed_limit;
                d.signal = unit(s.unit);
            }
        }
        auto signals_for = [&](const Module& m, Array& array) -> abi::SignalsInfo* {
            if (array.info.empty()) return nullptr;
            if (!m.signals_variant) return array.info.data();
            array.packed.assign(array.info.size() * 28, 0);
            for (std::size_t k = 0; k < array.info.size(); ++k) std::memcpy(array.packed.data() + k * 28, &array.info[k], 28);
            return reinterpret_cast<abi::SignalsInfo*>(array.packed.data());
        };
        const auto na = static_cast<std::uint32_t>(arrays[0].info.size());
        const auto nb = static_cast<std::uint32_t>(arrays[1].info.size());
        const auto nc = static_cast<std::uint32_t>(arrays[2].info.size());
        if (car.module->alsn) {
            auto* fn = reinterpret_cast<abi::ALSNFn>(car.module->alsn);
            abi::Locomotive* v = view(car, car.module);
            abi::SignalsInfo* a = signals_for(*car.module, arrays[0]);
            abi::SignalsInfo* b = signals_for(*car.module, arrays[1]);
            abi::SignalsInfo* c = signals_for(*car.module, arrays[2]);
            const DWORD crash = guarded([&] { fn(v, a, na, b, nb, c, nc, limit, x, y, reversed); });
            sync();
            if (crash) fail(*car.module, L"ALSN", crash);
        }
        for (std::size_t i = 0; i < car.aux.size(); ++i) {
            Module& am = *car.aux_info[i].module;
            if (am.failed || !am.alsn) continue;
            for (const auto& call : car.aux_info[i].calls) {
                if (call.event != aux_alsn) continue;
                auto* fn = reinterpret_cast<abi::AuxALSNFn>(am.alsn);
                abi::SignalsInfo* a = signals_for(am, arrays[0]);
                abi::SignalsInfo* b = signals_for(am, arrays[1]);
                abi::SignalsInfo* c = signals_for(am, arrays[2]);
                const DWORD crash = guarded([&] { fn(&car.aux[i], a, na, b, nb, c, nc, limit, x, y, reversed); });
                sync();
                if (crash) fail(am, L"ALSN (aux)", crash);
                break;
            }
        }
    }
}

void Host::switched(CarMirror& car, std::uint32_t id, std::uint32_t previous) {
    if (!car.module || car.module->failed) return;
    if (GetEnvironmentVariableW(L"OPENRTS_DLLHOST_TRACE", nullptr, 0))
        log(L"Switched " + std::to_wstring(id) + L" from " + std::to_wstring(previous) +
            (id < car.switches.size() ? L" to " + std::to_wstring(car.switches[id].state) : std::wstring(L" (a screen object)")));
    prepare_fpu();
    aux_event(car, aux_switched, false, id, previous);
    if (car.module->switched) {
        auto* fn = reinterpret_cast<abi::SwitchedFn>(car.module->switched);
        abi::Locomotive* v = view(car, car.module);
        const DWORD crash = guarded([&] { fn(v, car.eng(), id, previous); });
        sync();
        if (crash) fail(*car.module, L"Switched", crash);
    }
    aux_event(car, aux_switched, true, id, previous);
}

bool Host::aux_event(CarMirror& car, std::uint16_t event, bool after, std::uint32_t a, std::uint32_t b) {
    bool result = true;
    for (std::size_t i = 0; i < car.aux.size(); ++i) {
        Module& am = *car.aux_info[i].module;
        if (am.failed) continue;
        for (const auto& call : car.aux_info[i].calls) {
            if (call.event != event || (call.order < 0) == after) continue;
            if (after)
                car.aux[i].lib_flags |= 1u;
            else
                car.aux[i].lib_flags &= ~1u;
            if (event == aux_switched && am.switched) {
                auto* fn = reinterpret_cast<abi::AuxSwitchedFn>(am.switched);
                abi::Locomotive* v = view(car, &am);
                const DWORD crash = guarded([&] { fn(v, &car.aux[i], a, b); });
                sync();
                if (crash) fail(am, L"Switched (aux)", crash);
            } else if (event == aux_can_switch && am.can_switch) {
                auto* fn = reinterpret_cast<abi::AuxCanSwitchFn>(am.can_switch);
                bool ok = true;
                abi::Locomotive* v = view(car, &am);
                const DWORD crash = guarded([&] { ok = fn(v, &car.aux[i], a, b); });
                sync();
                if (crash) fail(am, L"CanSwitch (aux)", crash);
                if (!ok) {
                    trace_once(L"refused" + std::to_wstring(a) + L"/" + std::to_wstring(b) + am.path,
                               L"CanSwitch " + std::to_wstring(a) + L" to " + std::to_wstring(b) + L": refused by " + am.path);
                }
                result = result && ok;
            }
        }
    }
    return result;
}

void Host::aux_change_loco(CarMirror& car, bool lost, const abi::Locomotive* other, std::uint32_t state) {
    // PROBABLE: RTS keeps ChangeLoco / LostMaster entries (events 7 / 8) for
    // libraries exporting them; there is no AuxCall keyword for these.
    for (std::size_t i = 0; i < car.aux.size(); ++i) {
        Module& am = *car.aux_info[i].module;
        void* fp = lost ? am.lost_master : am.change_loco;
        if (am.failed || !fp) continue;
        car.aux[i].lib_flags |= 1u;
        auto* fn = reinterpret_cast<abi::AuxChangeLocoFn>(fp);
        CarMirror* oc = other ? car_of(other) : nullptr;
        const abi::Locomotive* ov = oc ? view(*oc, &am) : nullptr;
        const DWORD crash = guarded([&] { fn(&car.aux[i], ov, state); });
        sync();
        if (crash) fail(am, lost ? L"LostMaster (aux)" : L"ChangeLoco (aux)", crash);
    }
}

bool Host::allows_switch(CarMirror& car, const std::uint32_t id, const std::uint32_t state) {
    // While the DLL decides, the train's other switches still on their way
    // (State behind SetState until their animation ends and Switched, RTS
    // 0x5288CC) show where they are going: interlocks read the other
    // handle's State, and the ЭД9М's (the controller only with the reverser
    // at 1 or 3, the reverser only with the controller at 0) let both go at
    // once, the reverser to 0 and the controller to traction, and then
    // neither could move again (testers 2026-11-18). openRTS's choice; RTS
    // reads State as it is (PROBABLE: the same race there).
    struct Shown {
        abi::ActSwitch* sw;
        std::uint32_t state;  // its own
        std::uint32_t target; // shown
    };
    std::vector<Shown> shown;
    for (auto& c : cars_) {
        if (c->train != car.train) continue;
        for (std::size_t k = 0; k < c->switches.size(); ++k) {
            auto& other = c->switches[k];
            if ((c.get() == &car && k == id) || other.state == other.set_state) continue;
            shown.push_back({&other, other.state, other.set_state});
            other.state = other.set_state;
        }
    }
    const auto put_back = [&] {
        for (const auto& s : shown)
            if (s.sw->state == s.target) s.sw->state = s.state; // unless the DLL set it meanwhile
    };
    bool allowed = true;
    if (car.initialised && car.module && !car.module->failed) {
        prepare_fpu();
        allowed = aux_event(car, aux_can_switch, false, id, state);
        if (allowed && car.module->can_switch) {
            auto* fn = reinterpret_cast<abi::CanSwitchFn>(car.module->can_switch);
            bool ok = true;
            abi::Locomotive* v = view(car, car.module);
            const DWORD crash = guarded([&] { ok = fn(v, car.eng(), id, state); });
            sync();
            if (crash) fail(*car.module, L"CanSwitch", crash);
            if (!ok) {
                trace_once(L"refused" + std::to_wstring(id) + L"/" + std::to_wstring(state) + car.module->path,
                           L"CanSwitch " + std::to_wstring(id) + L" to " + std::to_wstring(state) + L": refused by " + car.module->path);
            }
            allowed = ok;
        }
        if (allowed) allowed = aux_event(car, aux_can_switch, true, id, state);
    }
    put_back();
    return allowed;
}

bool Host::can_switch(const CanSwitchRequest& request, bool& allowed) {
    allowed = false;
    if (request.car >= cars_.size()) return false;
    CarMirror& car = *cars_[request.car];
    if ((request.id & screen_click_flag) != 0) {
        allowed = screen_click(car, (request.id >> 16) & 0x7FFFu, request.id & 0xFFFFu);
        return true;
    }
    if (request.id >= car.switches.size()) return false;
    abi::ActSwitch& sw = car.switches[request.id];
    // RTS 0x437AA4: SetState takes the new state before CanSwitch and a
    // refusal puts the old one back; what the DLL writes there meanwhile
    // stays. The ChS7 sends its controller from 11 straight to +1 (1) and
    // from 2 back to 0 (12); its field weakening is another switch's.
    const std::uint32_t before = sw.set_state;
    sw.set_state = request.set_state;
    allowed = allows_switch(car, request.id, request.set_state);
    if (!allowed) sw.set_state = before;
    return true;
}

// RTS 0x4121BC -> 0x43823C: a click on a screen's sub-object steps its
// state by one, down while its turn-back bit (0x10) is set; past either end
// it stops there and turns (LOOP: goes round). Note RTS lets the state reach
// the number of frames before it turns. An object with an ID asks the DLL
// (CanSwitch with that ID, then Switched at once); without one it only
// changes. A LINK (to a close-up scene) and the dragged kinds
// (CONTROLLERX / KEY) are not done: no cab uses them so far.
bool Host::screen_click(CarMirror& car, const std::uint32_t display, const std::uint32_t object) {
    constexpr std::uint32_t turn_back = 0x10, loop = 0x10000, disabled = 0x20000;
    for (auto& m : car.screens) {
        if (m.display != display) continue;
        if (object >= m.objects.size()) return false;
        auto& o = m.objects[object];
        if ((o.flags & disabled) != 0 || o.type == 2 || (o.flags & 3) != 0 || o.num_frames == 0) return false;
        const auto frames = static_cast<std::int32_t>(o.num_frames);
        std::int32_t to = o.set_state + ((o.flags & turn_back) != 0 ? -1 : 1);
        if (to < 0) {
            if ((o.flags & loop) != 0) {
                to = frames - 1;
            } else {
                to = 0;
                if ((o.flags & 7) == 0) o.flags &= ~turn_back;
            }
        }
        if (to > frames) {
            if ((o.flags & loop) != 0) {
                to = 0;
            } else {
                to = frames - 1;
                if ((o.flags & 7) == 0) o.flags |= turn_back;
            }
        }
        if (to == o.set_state) return true;
        if (o.id == 0) {
            o.set_state = to;
            return true;
        }
        if (!allows_switch(car, o.id, static_cast<std::uint32_t>(to))) return false;
        const auto before = static_cast<std::uint32_t>(o.set_state);
        o.set_state = o.state = to;
        switched(car, o.id, before);
        return true;
    }
    return false;
}

SwitchState Host::switch_state(const std::uint32_t car, const std::uint32_t id) const {
    if (car >= cars_.size() || id >= cars_[car]->switches.size()) return {};
    const auto& sw = cars_[car]->switches[id];
    return {sw.state, sw.set_state, sw.fixed_state, sw.flags, sw.current_frame};
}

// RTS 0x437E64 (a drag) and 0x527190 (let go), in states rather than the
// node's frames (the game has converted the cursor's move).
bool Host::drag_switch(const DragSwitchRequest& request, bool& moved) {
    moved = false;
    if (request.car >= cars_.size()) return false;
    CarMirror& car = *cars_[request.car];
    if (request.id >= car.switches.size()) return false;
    abi::ActSwitch& sw = car.switches[request.id];
    if (car.held_switches.size() < car.switches.size()) car.held_switches.resize(car.switches.size(), 0);
    auto& held = car.held_switches[request.id];
    constexpr std::uint32_t disabled = 0x20000, loop = 0x10000, key_flag = 2, precise = 0x40;
    if ((sw.flags & disabled) != 0) return true;
    const std::uint32_t key = (sw.flags & key_flag) != 0 ? 1u : 0u;
    // The node's positions (a KEY switch's key-out state 0 is not one).
    const std::uint32_t positions = sw.num_states > key ? sw.num_states - key : 0u;
    if (positions <= 1) return true;
    const float from = (std::max)(sw.current_frame - static_cast<float>(key), 0.0f);
    if (request.release != 0) {
        if ((sw.flags & precise) != 0) {
            // A PRECISE switch stays where it was left (0x4121BC).
            sw.set_state = sw.state;
        } else if (key == 0 || sw.set_state != 0) {
            // A controller takes the nearest position and animates there.
            sw.set_state = static_cast<std::uint32_t>(std::floor(from + 0.5f)) + key;
            held = 0;
        }
        moved = true;
        return true;
    }
    const float states = static_cast<float>(positions);
    float to = from + request.delta;
    if (to > states - 1.0f) to = (sw.flags & loop) != 0 ? to - states : states - 1.0f;
    if (to < 0.0f) to = (sw.flags & loop) != 0 ? to + states : 0.0f;
    // The state asked of the DLL: one further in the move's direction.
    auto asked = static_cast<std::uint32_t>(std::floor(to));
    if (key != 0) {
        asked += 1;
    } else if (request.delta > 0.0f && asked < sw.num_states) {
        ++asked;
    } else if (request.delta < 0.0f && asked > 0) {
        --asked;
    }
    if (!allows_switch(car, request.id, asked)) return true;
    const auto whole_from = static_cast<std::uint32_t>(std::floor(from));
    const auto whole_to = static_cast<std::uint32_t>(std::floor(to));
    sw.current_frame = to + static_cast<float>(key);
    sw.set_state = whole_to + key;
    held = 1;
    // Past a whole position: State follows and the DLL hears Switched.
    if (whole_to != whole_from && sw.state != sw.set_state) {
        const std::uint32_t previous = sw.state;
        sw.state = sw.set_state;
        switched(car, request.id, previous);
    }
    moved = true;
    return true;
}

// --- adapters (RTS 0x537718 / 0x53782C) ------------------------------------------------

namespace {

// Loco shadow: the mirror's ranges [from, to), in order, for each variant.
struct Range { std::uint32_t from, to; };

std::vector<Range> loco_ranges(std::uint32_t variant, std::uint32_t size) {
    if (variant == 1) return {{0, 384}, {388, 476}, {480, size}};
    return {{0, 384}, {388, size}}; // variant 2
}

std::uint32_t object_size(const CarMirror& car) {
    return car.spec.kind == car_electric ? sizeof(abi::ElectricLocomotive)
         : car.spec.kind == car_diesel   ? sizeof(abi::DieselLocomotive)
                                         : sizeof(abi::Wagon);
}

} // namespace

abi::Locomotive* Host::view(CarMirror& car, const Module* module) {
    const std::uint32_t variant = module ? module->loco_variant : 0;
    if (!variant || variant > 2) return car.loco();
    auto& shadow = car.shadows[variant];
    if (!shadow.loco_live) {
        std::uint32_t at = 0;
        for (const auto& r : loco_ranges(variant, object_size(car))) {
            std::memcpy(shadow.loco.data() + at, car.object.data() + r.from, r.to - r.from);
            at += r.to - r.from;
        }
        shadow.loco_live = true;
        live_shadows_.emplace_back(&car, variant);
    }
    return reinterpret_cast<abi::Locomotive*>(shadow.loco.data());
}

abi::Cabin* Host::cab_view(CarMirror& car, const Module* module) {
    if (!car.spec.cab.present) return nullptr;
    if (!module || module->cab_variant != 1) return &car.cabin;
    // The cab shadow lives in shadows[1] whatever the loco variant is.
    auto& shadow = car.shadows[1];
    if (!shadow.cab_live) {
        const auto* real = reinterpret_cast<const std::uint8_t*>(&car.cabin);
        std::memcpy(shadow.cab.data(), real, 136);
        std::memcpy(shadow.cab.data() + 136, real + 140, sizeof(abi::Cabin) - 140);
        shadow.cab_live = true;
        live_shadows_.emplace_back(&car, 0x100u);
    }
    return reinterpret_cast<abi::Cabin*>(shadow.cab.data());
}

void Host::sync() {
    for (const auto& [car, what] : live_shadows_) {
        if (what == 0x100u) {
            auto& shadow = car->shadows[1];
            if (!shadow.cab_live) continue;
            auto* real = reinterpret_cast<std::uint8_t*>(&car->cabin);
            std::memcpy(real + 12, shadow.cab.data() + 12, 136 - 12); // the adapter fields stay the mirror's
            std::memcpy(real + 140, shadow.cab.data() + 136, sizeof(abi::Cabin) - 140);
            shadow.cab_live = false;
            continue;
        }
        auto& shadow = car->shadows[what];
        if (!shadow.loco_live) continue;
        std::uint32_t at = 0;
        for (const auto& r : loco_ranges(what, object_size(*car))) {
            const std::uint32_t from = (std::max)(r.from, 12u); // keep the mirror's adapter fields
            std::memcpy(car->object.data() + from, shadow.loco.data() + at + (from - r.from), r.to - from);
            at += r.to - r.from;
        }
        shadow.loco_live = false;
    }
    live_shadows_.clear();
}

Module* Host::module_of(const void* dll) {
    for (auto& m : modules_)
        if (m.get() == dll) return m.get();
    return nullptr;
}

// --- outputs ---------------------------------------------------------------------------

void Host::collect(StepReply& reply) {
    reply.cars.resize(cars_.size());
    for (std::size_t i = 0; i < cars_.size(); ++i) collect_car(*cars_[i], reply.cars[i]);
}

void Host::collect_air(StepReply& reply) {
    reply.air.resize(cars_.size());
    for (std::size_t i = 0; i < cars_.size(); ++i) {
        auto& c = *cars_[i];
        const abi::Wagon* w = c.wagon();
        reply.air[i] = {.pipe = w->train_pipe_pressure,
                        .charging_pipe = w->charging_pipe_pressure,
                        .cylinder = w->brake_cylinder_pressure,
                        .auxiliary = w->auxiliary_pressure,
                        .control = w->pt_value,
                        .main_reservoir = c.is_loco() ? c.loco()->main_res_pressure : 0.0f};
    }
}

namespace {

void drain(abi::SMSObject& sound, std::vector<std::uint16_t>& out) {
    out.clear();
    for (std::uint32_t k = 0; k < abi::max_sound_queue; ++k) {
        const std::uint32_t idx = (sound.queue_pos + k) % abi::max_sound_queue;
        if (sound.queue[idx]) {
            out.push_back(sound.queue[idx]);
            sound.queue[idx] = 0;
        }
    }
    sound.queue_pos = 0;
}

std::u16string message_text(const wchar_t* text) {
    std::u16string r;
    guarded([&] {
        if (!text) return;
        std::size_t n = 0;
        while (n < 1024 && text[n]) ++n;
        r = to_u16(text, n);
    });
    return r;
}

} // namespace

void Host::build_screens(CarMirror& car, const CabSpec& cab) {
    car.screens.clear();
    for (const auto& d : cab.displays) {
        if (!d.has_screen || !(d.flags & 0x800) || d.id >= car.displays.size()) continue;
        CarMirror::Screen m;
        m.display = d.id;
        // RTS's model axes negate x (0x529F00 reads -x).
        const float tl[3] = {-d.corners[0], d.corners[1], d.corners[2]};
        const float tr[3] = {-d.corners[3], d.corners[4], d.corners[5]};
        const float br[3] = {-d.corners[6], d.corners[7], d.corners[8]};
        auto& s = m.screen;
        float radius2 = 0.0f, width2 = 0.0f, height2 = 0.0f;
        for (int k = 0; k < 3; ++k) {
            s.pos[k] = (tl[k] + br[k]) * 0.5f;
            radius2 += (tl[k] - s.pos[k]) * (tl[k] - s.pos[k]);
            width2 += (tl[k] - tr[k]) * (tl[k] - tr[k]);
            height2 += (tr[k] - br[k]) * (tr[k] - br[k]);
            s.pivot[k] = tl[k];
        }
        s.pos[3] = std::sqrt(radius2);
        s.width = std::sqrt(width2);
        s.height = std::sqrt(height2);
        if (s.width > 0.0f && s.height > 0.0f) {
            float right[3], up[3];
            for (int k = 0; k < 3; ++k) {
                right[k] = (tl[k] - tr[k]) / s.width;
                up[k] = (tr[k] - br[k]) / s.height;
                s.up[k] = up[k];
            }
            s.norm[0] = right[1] * up[2] - right[2] * up[1];
            s.norm[1] = right[2] * up[0] - right[0] * up[2];
            s.norm[2] = right[0] * up[1] - right[1] * up[0];
            const float n = std::sqrt(s.norm[0] * s.norm[0] + s.norm[1] * s.norm[1] + s.norm[2] * s.norm[2]);
            if (n > 0.0f)
                for (float& v : s.norm) v /= n;
        }
        m.objects.resize(d.screen.size());
        m.text.resize(d.screen.size());
        for (std::size_t k = 0; k < d.screen.size(); ++k) {
            const auto& spec = d.screen[k];
            auto& o = m.objects[k];
            o.id = spec.id; // ID ( n ) as written, 0 without (RTS +0)
            o.type = spec.type;
            o.shader = spec.shader;
            o.parent = car.wagon();
            o.flags = spec.flags;
            std::memcpy(o.area, spec.area, sizeof(o.area));
            std::memcpy(o.uv, spec.uv, sizeof(o.uv));
            std::memcpy(o.pt, spec.pt, sizeof(o.pt));
            o.anim_time = spec.anim_time;
            o.value = spec.value;
            o.fade[1] = spec.fade;
            o.fade[2] = spec.blink;
            o.state = o.set_state = spec.initial_state;
            o.colour = spec.colour;
            o.num_tex = spec.textures;
            o.num_frames = spec.frames;
            if (spec.text_size > 0) m.text[k].assign(spec.text_size, L'\0');
        }
        car.screens.push_back(std::move(m));
    }
    // Pointers once the list stopped growing.
    for (auto& m : car.screens) {
        const auto n = static_cast<abi::u32>(m.objects.size());
        m.screen.num_sub = n;
        m.screen.obj = m.objects.empty() ? nullptr : m.objects.data();
        for (std::size_t k = 0; k < m.objects.size(); ++k) {
            auto& o = m.objects[k];
            o.hint = m.text[k].empty() ? nullptr : m.text[k].data();
            o.belongs_to_list = m.screen.obj;
            o.parent_list_count = n;
        }
        for (const auto& d : cab.displays) {
            if (d.id != m.display) continue;
            for (std::size_t k = 0; k < d.screen.size() && k < m.objects.size(); ++k) {
                const auto parent = d.screen[k].parent;
                m.objects[k].parent_sub = parent >= 0 && static_cast<std::size_t>(parent) < m.objects.size()
                    ? static_cast<abi::u32>(parent + 1)
                    : 0u;
            }
            if (d.reference_screen >= 0) {
                for (auto& other : car.screens)
                    if (other.display == static_cast<std::uint32_t>(d.reference_screen)) m.screen.reference_scr = &other.screen;
            }
        }
        // RTS keeps the ActScreen pointer in the display's Granularity slot.
        // A 64-bit build's pointer does not fit the slot; where those builds
        // find their screen is not known yet (no 64-bit DLL with screens
        // seen), so the slot keeps its value there.
#if defined(_M_IX86)
        abi::ActScreen* pointer = &m.screen;
        static_assert(sizeof(pointer) == sizeof(float));
        std::memcpy(&car.displays[m.display].granularity, &pointer, sizeof(pointer));
#endif
    }
}

void Host::collect_car(CarMirror& car, CarOutput& out) {
    abi::Wagon* w = car.wagon();
    out.has_engine = car.initialised;
    out.panto_raised = w->panto_raised;
    out.coupling = w->coupling;
    out.loco_flags = car.is_loco() ? car.loco()->loco_flags : 0;
    auto vars = [](const abi::SMSObject& sms, std::array<float, 8>& to) {
        const float* from[8] = {sms.var1, sms.var2, sms.var3, sms.var4, sms.var5, sms.var6, sms.var7, sms.var8};
        for (int k = 0; k < 8; ++k) to[static_cast<std::size_t>(k)] = from[k][0];
    };
    drain(car.sound_ext, out.sound_ext);
    drain(car.sound_cab, out.sound_cab);
    // Each AuxLibrarySound is an SMS of its own (Brakes.sms, Usavp.sms):
    // its codes mean nothing to the cab's script.
    out.aux_sound.resize(car.aux_info.size());
    for (std::size_t i = 0; i < car.aux_info.size(); ++i) {
        auto& info = car.aux_info[i];
        auto& o = out.aux_sound[i];
        o.triggers.clear();
        if (!info.has_sound) continue;
        drain(info.sound, o.triggers);
        vars(info.sound, o.vars);
    }
    // Each library's var + 32 (AuxExchange).
    out.aux_exchange.resize(car.aux_info.size());
    for (std::size_t i = 0; i < car.aux_info.size(); ++i) {
        out.aux_exchange[i] = {car.aux_info[i].exchange_before, exchange_word(car.aux_info[i]), flags_word(car.aux_info[i])};
    }
    // The golden runs: each library's whole variable stack.
    out.aux_vars.clear();
    if (want_aux_vars_) {
        out.aux_vars.resize(car.aux_info.size());
        for (std::size_t i = 0; i < car.aux_info.size(); ++i) out.aux_vars[i].var = car.aux_info[i].var;
    }
    out.light_flags.resize(car.lights.size());
    for (std::size_t i = 0; i < car.lights.size(); ++i) out.light_flags[i] = car.lights[i].flags;
    out.display_variables = car.display_variables;
    out.display_canvases = std::move(car.canvases_done);
    car.canvases_done.clear();
    out.messages.clear();
    out.switches.resize(car.switches.size());
    for (std::size_t i = 0; i < car.switches.size(); ++i) {
        const auto& sw = car.switches[i];
        out.switches[i] = SwitchState{sw.state, sw.set_state, sw.fixed_state, sw.flags, sw.current_frame};
    }
    out.cab_aspect = car.spec.cab.present ? car.cabin.signal.aspect[0] : 8u;
    out.run_aspect = car.run_aspect;
    out.displays.resize(car.displays.size());
    for (std::size_t i = 0; i < car.displays.size(); ++i) {
        const auto& d = car.displays[i];
        DisplayState s;
        s.value = d.value;
        s.state = d.state;
        s.show_hint = d.show_hint;
        std::memcpy(s.fade, d.fade, sizeof(s.fade));
        out.displays[i] = s;
    }
    out.doors.resize(car.doors.size());
    for (std::size_t k = 0; k < car.doors.size(); ++k) out.doors[k] = {car.doors[k].state, car.doors[k].set_state};
    out.cab_windows_operable.resize(car.cab_windows.size());
    for (std::size_t k = 0; k < car.cab_windows.size(); ++k) out.cab_windows_operable[k] = car.cab_windows[k].can_be_opened ? 1 : 0;
    out.cab_doors_operable.resize(car.cab_doors.size());
    for (std::size_t k = 0; k < car.cab_doors.size(); ++k) out.cab_doors_operable[k] = (car.cab_doors[k].flags & 4u) != 0 ? 1 : 0;
    const auto anim_state = [&](const abi::FreeAnimation& a, const wchar_t* where) {
        const dllhost::AnimState s{a.flags, a.animate_to, a.speed, a.speed_q, a.max_speed};
        trace_once(std::wstring(L"anim ") + where + L" " + (a.name ? a.name : L"?") + L" " + std::to_wstring(s.flags) + L" "
                       + std::to_wstring(s.animate_to) + L" " + std::to_wstring(static_cast<int>(s.speed * 1000.0f)),
                   std::wstring(L"FreeAnimation ") + where + L" " + (a.name ? a.name : L"?") + L": flags " + std::to_wstring(s.flags)
                       + L", animate to " + std::to_wstring(s.animate_to) + L", speed " + std::to_wstring(s.speed) + L" ("
                       + std::to_wstring(s.speed_q) + L", max " + std::to_wstring(s.max_speed) + L")");
        return s;
    };
    out.anims.clear();
    for (const auto& a : car.anims) out.anims.push_back(anim_state(a, L"wagon"));
    out.cab_anims.clear();
    for (const auto& a : car.cab_anims) out.cab_anims.push_back(anim_state(a, L"cab"));
    out.exhausts.resize(car.exhaust.size());
    for (std::size_t k = 0; k < car.exhaust.size(); ++k) {
        const auto& e = car.exhaust[k];
        out.exhausts[k] = {e.rate, e.magnitude, e.dispersion, e.mass, e.colour};
        if (e.rate > 0.0f)
            trace_once(L"exhaust smokes " + std::to_wstring(car.index) + L" " + std::to_wstring(k),
                       L"Exhaust(" + std::to_wstring(k) + L") of car " + std::to_wstring(car.index) + L" smokes: rate "
                           + std::to_wstring(e.rate) + L", magnitude " + std::to_wstring(e.magnitude));
    }
    // Screens: RTS copies SetState to State each time it draws one (0x46B668).
    out.screens.resize(car.screens.size());
    for (std::size_t s = 0; s < car.screens.size(); ++s) {
        auto& m = car.screens[s];
        auto& o = out.screens[s];
        o.display = m.display;
        o.objects.resize(m.objects.size());
        o.texts.resize(m.objects.size());
        for (std::size_t k = 0; k < m.objects.size(); ++k) {
            auto& sub = m.objects[k];
            sub.state = sub.set_state;
            auto& st = o.objects[k];
            st.state = sub.state;
            st.value = sub.value;
            std::memcpy(st.fade, sub.fade, sizeof(st.fade));
            std::memcpy(st.area, sub.area, sizeof(st.area));
            o.texts[k].clear();
            if (!m.text[k].empty()) {
                const auto& t = m.text[k];
                std::size_t n = 0;
                while (n < t.size() && t[n]) ++n;
                o.texts[k].assign(reinterpret_cast<const char16_t*>(t.data()), n);
            }
        }
    }
    out.internal_lights.resize(car.internal_lights.size());
    for (std::size_t i = 0; i < car.internal_lights.size(); ++i) out.internal_lights[i] = car.internal_lights[i].state;
    out.internal_light_specs.resize(car.internal_lights.size());
    for (std::size_t i = 0; i < car.internal_lights.size(); ++i) {
        const auto& lamp = car.internal_lights[i];
        auto& spec = out.internal_light_specs[i];
        spec.colour = lamp.colour;
        std::memcpy(spec.position, lamp.position, sizeof(spec.position));
        std::memcpy(spec.points_to, lamp.points, sizeof(spec.points_to));
        spec.position[0] = -spec.position[0]; // back to the .sd's axes
        spec.points_to[0] = -spec.points_to[0];
        spec.radius[0] = lamp.radius[0];
        spec.radius[1] = lamp.radius[1];
        spec.spot_exponent = lamp.spot_exp;
    }
    out.tex_changes.resize(car.tex_changes.size());
    for (std::size_t i = 0; i < car.tex_changes.size(); ++i) out.tex_changes[i] = car.tex_changes[i].set_state;
    vars(car.sound_ext, out.sms_ext);
    vars(car.sound_cab, out.sms_cab);
    if (!car.initialised) {
        out.engine = {};
        return;
    }
    abi::Engine* e = car.eng();
    EngineOutput& o = out.engine;
    if (car.ran)
        o = *car.ran;
    else
        read_run(car, o); // no Run this step (Init, a regrouping, another player's train)
    car.ran.reset();
    o.power = e->power;
    o.dynamic_brake_percent = e->dynamic_brake_percent;
    o.equalising = e->ur;
    o.alsn_on = e->alsn_on;
    o.flags = e->flags;
    o.reverse = e->reverse;
    o.wheelslip = e->wheelslip;
    o.throttle = e->throttle_position;
    o.milepost = e->current_milepost;
    if (car.spec.kind == car_electric) {
        o.panto = car.eng_e()->panto;
        o.main_switch = car.eng_e()->main_switch;
        o.power_consuming = car.eng_e()->power_consuming;
    } else if (car.spec.kind == car_diesel) {
        o.diesel_on = car.eng_d()->diesel_on;
        o.rpm = car.eng_d()->rpm;
    }
    // GlobalMsg: {action, id} pairs from the front; GM_MSG_POST carries a
    // wchar_t* in the next two shorts (ts.h ShowMessage). Consumed here.
    for (std::uint32_t i = 0; i < abi::max_msg_queue * 2;) {
        const std::uint16_t action = e->global_msg[i];
        if (!action) break;
        GlobalMessage m;
        m.action = action;
        m.id = i + 1 < abi::max_msg_queue * 2 ? e->global_msg[i + 1] : 0;
        if (action == abi::gm_msg_post && i + 3 < abi::max_msg_queue * 2) {
            const wchar_t* text = nullptr;
            std::memcpy(&text, &e->global_msg[i + 2], sizeof(text));
            m.text = message_text(text);
            i += 4;
        } else {
            i += 2;
        }
        // GM_DOOR_OPEN / GM_DOOR_CLOSE id: every exterior door of the train
        // with that GlobalID (the ED9M opens its sides so: 1 right, 2 left).
        // GM_TEX_CHANGE / GM_TEX_REVERT id: the texture changes of the
        // train's cabs with that GlobalID.
        if ((action == abi::gm_tex_change || action == abi::gm_tex_revert) && m.id != 0) {
            for (auto& other : cars_) {
                for (auto& change : other->tex_changes)
                    if (change.global_id == m.id) change.set_state = action == abi::gm_tex_change ? 1 : 0;
            }
        }
        // GM_LIGHT_ON / GM_LIGHT_OFF id: the cab and salon lamps of the
        // train with that GlobalID (the ED9M's salon light, group 2).
        if ((action == abi::gm_light_on || action == abi::gm_light_off) && m.id != 0) {
            for (auto& other : cars_) {
                for (auto& lamp : other->internal_lights)
                    if (lamp.global_id == m.id) lamp.state = action == abi::gm_light_on ? 1u : 0u;
            }
        }
        // RTS (0x424488) sets the doors' State at once (and their nodes'
        // target): the door animation follows on its own. DLLs read State
        // right after: the ED9M's door lamp went back on when it stayed 0.
        if (action == abi::gm_door_open || action == abi::gm_door_close) {
            const std::uint32_t open = action == abi::gm_door_open ? 1u : 0u;
            // The sides (GlobalID 1, 2) are those of a car that is not turned:
            // a turned car (Flags bit 0) has that side's doors under the other
            // GlobalID (an ED4M's turned third car opened the far side). A DLL
            // in a turned cab sends its side so already: the ED4M's rear head
            // car sends 2 for its left doors. Taken as the sender's side, the
            // rear cabs of the ED4M and ER9P opened the far side (testers
            // 2026-11-30). Turned as the sender sees it (show_turns).
            for (auto& other : cars_) {
                const bool turned = other->turned != car.frame_turned;
                const std::uint32_t id = turned && (m.id == 1 || m.id == 2) ? 3u - m.id : m.id;
                for (std::size_t k = 0; k < other->doors.size(); ++k) {
                    auto& door = other->doors[k];
                    if (door.global_id != id || id == 0) continue;
                    door.state = door.set_state = open;
                    if (k < other->door_clock.size()) other->door_clock[k] = 0.0f;
                }
                // The same doors seen from inside: the cab's or salon's
                // InteriorDoors with that GlobalID (the ED9M's DOOR_A .. E).
                for (auto& door : other->cab_doors)
                    if (door.global_id == id && id != 0) door.state = door.set_state = open;
            }
        }
        out.messages.push_back(std::move(m));
    }
    std::memset(e->global_msg, 0, sizeof(e->global_msg));
}

// --- host function support -------------------------------------------------------------

CarMirror* Host::car_of(const void* object) {
    const auto it = by_object_.find(object);
    return it == by_object_.end() ? nullptr : it->second;
}

CarMirror* Host::car_of_cabin(const void* cabin) {
    const auto it = by_cabin_.find(cabin);
    return it == by_cabin_.end() ? nullptr : it->second;
}

abi::AuxLibrary* Host::aux_of(const void* object) {
    const auto it = by_aux_.find(object);
    return it == by_aux_.end() ? nullptr : const_cast<abi::AuxLibrary*>(static_cast<const abi::AuxLibrary*>(object));
}

CarMirror* Host::car_of_aux(const abi::AuxLibrary* aux) {
    const auto it = by_aux_.find(aux);
    return it == by_aux_.end() ? nullptr : it->second;
}

int Host::get_integer(const abi::Locomotive* loco, std::uint32_t code, int index) {
    CarMirror* car = loco ? car_of(loco) : nullptr;
    switch (code) {
    case 1: // RTS_VAR_TIME: world time, s
        return static_cast<int>(day_time_);
    case 2:   // RTS_NUM_WAG: wagons (not engines); index -1 ahead of this car, 1 behind, 0 all (PROBABLE)
    case 4: { // RTS_NUM_UNITS: all cars
        if (!car) return 0;
        int count = 0;
        for (std::size_t i = 0; i < cars_.size(); ++i) {
            if (cars_[i]->train != car->train) continue;
            if (code == 2 && cars_[i]->is_loco()) continue;
            if (index < 0 && i >= car->index) continue;
            if (index > 0 && i <= car->index) continue;
            ++count;
        }
        return count;
    }
    case 3: // RTS_ISNIGHT
        return night_ ? 1 : 0;
    case 6: { // RTS_TRAINDIR: the train's direction relative to this locomotive
        if (!car) return 0;
        return car->turned != train_reversed_ ? -1 : 1;
    }
    case 7: // RTS_TAPEROLL (0x43929C): 0 not rolling, 1 on another locomotive, 3 on this one
        if (tape_car_ < 0) return 0;
        return car && static_cast<std::int32_t>(car->index) == tape_car_ ? 3 : 1;
    default:
        trace_once(L"integer" + std::to_wstring(code), L"RTSGetInteger code " + std::to_wstring(code) + L": 0 (not answered)");
        return 0;
    }
}

namespace {

// The car of a DLL's object: its Locomotive, its library's AuxLibrary or its Cabin.
CarMirror* display_car(Host& host, const void* object) {
    if (!object) return nullptr;
    CarMirror* car = host.car_of(object);
    if (!car) car = host.car_of_aux(static_cast<const abi::AuxLibrary*>(object));
    if (!car) car = host.car_of_cabin(object);
    return car;
}

void lower_case(std::string& text) {
    for (auto& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
}

} // namespace

int Host::set_display_variable(const void* object, const int scope, std::string display, std::string variable, std::string text,
                               const double number, const std::uint8_t kind, const std::int32_t index, std::string field) {
    CarMirror* car = display_car(*this, object);
    if (!car || display.empty() || variable.empty() || display.size() > 64 || variable.size() > 64 || field.size() > 64) return 0;
    if (kind > display_list_size || index < -1 || index >= 256) return 0;
    if (kind == display_list_size && index != -1) return 0;
    if (text.size() > 4096) text.resize(4096);
    lower_case(display);
    const auto train = static_cast<std::uint8_t>(scope == 1 ? 1 : 0);
    for (auto& v : car->display_variables) {
        // A list's length is one entry, each of its items' fields another.
        const bool size_entry = v.kind == display_list_size;
        if (v.display == display && v.variable == variable && v.train == train && v.index == index && v.field == field
            && size_entry == (kind == display_list_size)) {
            v.text = std::move(text);
            v.number = number;
            v.kind = kind;
            return 1;
        }
    }
    if (car->display_variables.size() >= 1024) return 0;
    car->display_variables.push_back({.display = std::move(display), .variable = std::move(variable), .text = std::move(text),
                                      .field = std::move(field), .number = number, .kind = kind, .train = train, .index = index});
    return 1;
}

int Host::canvas_begin(const void* object, const int scope, std::string display) {
    CarMirror* car = display_car(*this, object);
    if (!car || display.empty() || display.size() > 64) return 0;
    lower_case(display);
    car->canvas_open = DisplayCanvas{.display = std::move(display), .train = static_cast<std::uint8_t>(scope == 1 ? 1 : 0)};
    return 1;
}

int Host::canvas_command(const void* object, const int op, const float* values, const int count, const char* utf8) {
    CarMirror* car = display_car(*this, object);
    if (!car || !car->canvas_open || count < 0 || (count > 0 && !values)) return 0;
    if (car->canvas_open->commands.size() >= formats::canvas_max_commands) return 0;
    formats::CanvasCommand command{.op = static_cast<formats::CanvasOp>(op), .values = std::vector<float>(values, values + count)};
    if (utf8) {
        command.text = utf8;
        if (command.text.size() > formats::canvas_max_text) command.text.resize(formats::canvas_max_text);
    }
    if (op < 1 || op > 255 || !formats::canvas_command_valid(command)) return 0;
    car->canvas_open->commands.push_back(std::move(command));
    return 1;
}

int Host::canvas_end(const void* object) {
    CarMirror* car = display_car(*this, object);
    if (!car || !car->canvas_open) return 0;
    // One drawing a display a step: a later one replaces it.
    auto& done = car->canvases_done;
    for (auto it = done.begin(); it != done.end(); ++it) {
        if (it->display == car->canvas_open->display && it->train == car->canvas_open->train) {
            done.erase(it);
            break;
        }
    }
    if (done.size() < 32) done.push_back(std::move(*car->canvas_open));
    car->canvas_open.reset();
    return 1;
}

int Host::next_display_event(const void* object, const int scope, std::string& display, std::string& event, std::string& value,
                             double& number, int& car_index) {
    CarMirror* car = display_car(*this, object);
    if (!car) return 0;
    // The DLL's own car's first, then (scope 1) its train's others'.
    const auto take = [&](CarMirror& from) {
        if (from.display_event_next >= from.display_events.size()) return false;
        const auto& e = from.display_events[from.display_event_next++];
        display = e.display;
        event = e.event;
        value = e.value;
        number = e.number;
        car_index = static_cast<int>(e.car);
        return true;
    };
    if (take(*car)) return 1;
    if (scope != 1) return 0;
    const auto& train = train_of(*car);
    for (std::size_t i = 0; i < cars_.size(); ++i) {
        if (cars_[i].get() != car && &train_of(*cars_[i]) == &train && take(*cars_[i])) return 1;
    }
    return 0;
}

int Host::set_integer(const abi::Locomotive* loco, std::uint32_t code, int value) {
    CarMirror* car = loco ? car_of(loco) : nullptr;
    if (code == 6 && car) { // set the train's direction (only a lone engine, 0x43939C)
        if (car->turned) value = -value;
        if (value && train_of(*car).count == 1) {
            set_direction_ = value;
            return 2;
        }
        return 1;
    }
    if (code == 7 && car) { // the tape (0x43939C)
        const auto self = static_cast<std::int32_t>(car->index);
        if (value == 0) {
            if (tape_car_ != self) return 0;
            tape_car_ = -1;
            tape_set_ = true;
            mark_tape();
            return 1;
        }
        if (tape_car_ >= 0) {
            if (tape_car_ == self) {
                if ((value & 4) == 0) return 2; // rolling already; 4: start it again
            } else if ((value & 2) == 0) {
                return 0; // on another locomotive; 2: take it over
            }
        }
        // The game opens the file; RTS answers 0 when it cannot, this host 1.
        tape_car_ = self;
        tape_set_ = tape_started_ = true;
        mark_tape();
        return 1;
    }
    return 0;
}

void Host::mark_tape() {
    // LocoFlags 0x10000: the locomotive the tape rolls on (0x414B40).
    for (const auto& c : cars_) {
        if (!c->is_loco()) continue;
        if (static_cast<std::int32_t>(c->index) == tape_car_) {
            c->loco()->loco_flags |= 0x10000u;
        } else {
            c->loco()->loco_flags &= ~0x10000u;
        }
    }
}

void* Host::loco_object(const Module* caller, const abi::Locomotive* loco, int code, int index, int sub) {
    (void)sub;
    CarMirror* car = loco ? car_of(loco) : nullptr;
    if (!car) return nullptr;
    const auto i = static_cast<std::uint32_t>(index);
    switch (code) {
    case abi::ot_loco:
        return view(*car, caller);
    case abi::ot_wagon:
        return car->wagon();
    case abi::ot_door:
        if (i >= car->doors.size() && GetEnvironmentVariableW(L"OPENRTS_DLLHOST_TRACE", nullptr, 0))
            log(L"Door(" + std::to_wstring(index) + L") of car " + std::to_wstring(car->index) + L": it has " + std::to_wstring(car->doors.size()));
        return i < car->doors.size() ? &car->doors[i] : nullptr;
    case abi::ot_cabin:
        return cab_view(*car, caller);
    case abi::ot_engine:
        return car->has_engine ? car->eng() : nullptr;
    case abi::ot_exhaust:
        trace_once(L"exhaust " + std::to_wstring(car->index) + L" " + std::to_wstring(index),
                   L"Exhaust(" + std::to_wstring(index) + L") of car " + std::to_wstring(car->index) + L" asked for"
                       + (car->spec.kind == car_diesel ? L"" : L": not a diesel"));
        return car->spec.kind == car_diesel && i < car->exhaust.size() ? &car->exhaust[i] : nullptr;
    case abi::ot_free_anim:
        return i < car->anims.size() ? &car->anims[i] : nullptr;
    case abi::ot_light:
        return i < car->lights.size() ? &car->lights[i] : nullptr;
    case abi::ot_sound:
        if (index == 0) return &car->sound_ext;
        if (index == 1 && car->has_engine) return &car->sound_cab;
        return nullptr;
    case abi::ot_eng_param:
        return i < car->params.size() ? &car->params[i] : nullptr;
    case abi::ot_slave_loco: {
        if (i >= car->slaves.size()) return nullptr;
        CarMirror* slave = car_of(car->slaves[i]);
        return slave ? view(*slave, caller) : car->slaves[i];
    }
    default:
        trace_once(L"loco_object" + std::to_wstring(code),
                   L"RTSGetLocoObject code " + std::to_wstring(code) + L" index " + std::to_wstring(index) + L": none (not mirrored)");
        return nullptr;
    }
}

void* Host::loco_object_by_name(const Module* caller, const abi::Locomotive* loco, int code, const wchar_t* name, int sub) {
    return named(abi::at_loco, loco, caller, code, name, sub, [&] { return scan_loco_by_name(loco, code, name); });
}

void* Host::scan_loco_by_name(const abi::Locomotive* loco, const int code, const wchar_t* name) {
    CarMirror* car = loco ? car_of(loco) : nullptr;
    if (!car || !name) return nullptr;
    switch (code) {
    case abi::ot_door:
        for (auto& d : car->doors)
            if (same_name(d.name, name)) return &d;
        return nullptr;
    case abi::ot_eng_param:
        for (auto& p : car->params)
            if (same_name(p.name, name)) return &p;
        return nullptr;
    case abi::ot_free_anim:
        for (auto& a : car->anims)
            if (same_name(a.name, name)) return &a;
        return nullptr;
    case abi::ot_aux_lib:
        for (auto& a : car->aux)
            if (same_name(a.name, name)) return &a;
        return nullptr;
    default:
        return nullptr;
    }
}

namespace {

// What a DLL gets for an object of a cab the host does not know (a stale
// cab pointer, another section's): an empty one of that kind instead of
// NULL, which some DLLs use unchecked (2026-12-01: a 2ТЭ10Ут's te10u.dll,
// reading a display's range, crashed in a network game). Its writes go
// nowhere; a switch has two states, a display a range of 0..1.
void* stand_in(const int code) {
    static wchar_t empty[1] = {0};
    static float scale[16] = {1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1};
    static float trajectory[16] = {};
    static void* no_nodes[4] = {};
    static wchar_t* no_names[4] = {empty, empty, empty, empty};
    const auto activator = [&](abi::Activator& a) {
        a.name = empty;
        a.hint = empty;
    };
    switch (code) {
    case abi::ot_switch: {
        static abi::ActSwitch s{};
        activator(s);
        s.num_states = 2;
        s.anim_scale = scale;
        return &s;
    }
    case abi::ot_display: {
        static abi::ActDisplay d{};
        activator(d);
        d.values_range[0] = 0.0f;
        d.values_range[1] = 1.0f;
        d.values_range[2] = 0.0f;
        d.values_range[3] = 1.0f;
        d.granularity = 1.0f;
        return &d;
    }
    case abi::ot_door: {
        static abi::ActDoor d{};
        activator(d);
        d.trajectory = trajectory;
        return &d;
    }
    case abi::ot_free_anim: {
        static abi::FreeAnimation a{};
        a.name = empty;
        a.nodes = no_nodes;
        a.anim_scale = scale;
        a.node_names = no_names;
        return &a;
    }
    case abi::ot_int_light: {
        static abi::InternalLight l{};
        return &l;
    }
    case abi::ot_tex_change: {
        static abi::TexChange t{};
        t.old_name = empty;
        t.name = empty;
        return &t;
    }
    default:
        return nullptr;
    }
}

} // namespace

void* Host::cab_object(const Module* caller, const abi::Cabin* cab, int code, int index, int sub) {
    void* found = cab_object_found(caller, cab, code, index, sub);
    if (found) return found;
    // Only for a cab the host does not know: in a cab it knows, NULL as RTS
    // (the DLLs ask with an index of -1, Brakes.dll's "none", or past the
    // cab's, to see whether it has one: a stand-in switch at 0 closed the
    // ВЛ10's combined valve).
    if (index < 0 || (cab && car_of_cabin(cab))) {
        if (GetEnvironmentVariableW(L"OPENRTS_DLLHOST_TRACE", nullptr, 0) && index >= 0) {
            const auto* known = car_of_cabin(cab);
            trace_once(L"cab_null" + std::to_wstring(code) + L" " + std::to_wstring(index),
                       L"RTSGetCabObject code " + std::to_wstring(code) + L" index " + std::to_wstring(index) + L" of car " +
                           std::to_wstring(known ? known->index : 0) + L"'s cab: NULL (" + std::to_wstring(known ? known->displays.size() : 0) +
                           L" displays, " + std::to_wstring(known ? known->switches.size() : 0) + L" switches)");
        }
        return nullptr;
    }
    found = stand_in(code);
    if (found)
        trace_once(L"cab_stand_in" + std::to_wstring(code),
                   L"RTSGetCabObject code " + std::to_wstring(code) + L" index " + std::to_wstring(index) +
                       L": a cab the host does not know, an empty one given (not NULL)");
    return found;
}

void* Host::cab_object_found(const Module* caller, const abi::Cabin* cab, int code, int index, int sub) {
    CarMirror* car = cab ? car_of_cabin(cab) : nullptr;
    if (!car) return nullptr;
    const auto i = static_cast<std::uint32_t>(index);
    switch (code) {
    case abi::ot_scr:
    case abi::ot_scr_sub: {
        // RTS 0x536B14: the display at `index` when it is a screen; its
        // sub-object at position `sub`.
        for (auto& s : car->screens) {
            if (s.display != i) continue;
            if (code == abi::ot_scr) return &s.screen;
            const auto k = static_cast<std::uint32_t>(sub);
            return k < s.objects.size() ? &s.objects[k] : nullptr;
        }
        return nullptr;
    }
    case abi::ot_switch:
        return i < car->switches.size() ? &car->switches[i] : nullptr;
    case abi::ot_display:
        return i < car->displays.size() ? &car->displays[i] : nullptr;
    case abi::ot_door:
        return i < car->cab_doors.size() ? &car->cab_doors[i] : nullptr;
    case abi::ot_window:
        return i < car->cab_windows.size() ? &car->cab_windows[i] : nullptr;
    case abi::ot_cabin:
        return cab_view(*car, caller);
    case abi::ot_free_anim:
        return i < car->cab_anims.size() ? &car->cab_anims[i] : nullptr;
    case abi::ot_int_light:
        return i < car->internal_lights.size() ? &car->internal_lights[i] : nullptr;
    case abi::ot_tex_change:
        return i < car->tex_changes.size() ? &car->tex_changes[i] : nullptr;
    default: // close-up scenes, screens, areas, chairs, seats: none yet
        trace_once(L"cab_object" + std::to_wstring(code),
                   L"RTSGetCabObject code " + std::to_wstring(code) + L" index " + std::to_wstring(index) + L": none (not mirrored)");
        return nullptr;
    }
}

void* Host::cab_object_by_name(const Module* caller, const abi::Cabin* cab, int code, const wchar_t* name, int sub) {
    return named(abi::at_cabin, cab, caller, code, name, sub, [&] { return scan_cab_by_name(cab, code, name); });
}

void* Host::scan_cab_by_name(const abi::Cabin* cab, const int code, const wchar_t* name) {
    CarMirror* car = cab ? car_of_cabin(cab) : nullptr;
    if (!car || !name) return nullptr;
    switch (code) {
    case abi::ot_switch:
        for (auto& s : car->switches)
            if (same_name(s.name, name)) return &s;
        return nullptr;
    case abi::ot_display:
        for (auto& d : car->displays)
            if (same_name(d.name, name)) return &d;
        return nullptr;
    case abi::ot_door:
        for (auto& d : car->cab_doors)
            if (same_name(d.name, name)) return &d;
        return nullptr;
    case abi::ot_window:
        for (auto& window : car->cab_windows)
            if (same_name(window.name, name)) return &window;
        return nullptr;
    case abi::ot_free_anim:
        for (auto& a : car->cab_anims)
            if (same_name(a.name, name)) return &a;
        return nullptr;
    default:
        return nullptr;
    }
}

void* Host::aux_object(const abi::AuxLibrary* aux, int code, int index, int sub) {
    (void)index;
    (void)sub;
    if (!aux || !car_of_aux(aux)) return nullptr;
    switch (code) {
    case abi::ot_sound:
        return aux->sound;
    case abi::ot_loco:
        return aux->loco;
    default:
        return nullptr;
    }
}

void* Host::aux_object_by_name(const abi::AuxLibrary* aux, int code, const wchar_t* name, int sub) {
    return named(abi::at_auxlib, aux, nullptr, code, name, sub, [&] { return scan_aux_by_name(aux, code, name); });
}

void* Host::scan_aux_by_name(const abi::AuxLibrary* aux, const int code, const wchar_t* name) {
    if (!aux || !name || !car_of_aux(aux)) return nullptr;
    if (code == abi::ot_eng_param) {
        for (std::uint32_t i = 0; i < aux->num_params; ++i)
            if (same_name(aux->params[i].name, name)) return &aux->params[i];
    }
    return nullptr;
}

// --- the by-name lookups' cache (host.hpp) -------------------------------------------

std::size_t Host::NameKeyHash::operator()(const NameKey& key) const noexcept {
    std::size_t h = std::hash<std::wstring>{}(key.name);
    const auto mix = [&h](const std::size_t v) { h ^= v + 0x9E3779B9u + (h << 6) + (h >> 2); };
    mix(reinterpret_cast<std::size_t>(key.owner));
    mix(reinterpret_cast<std::size_t>(key.caller));
    mix(static_cast<std::size_t>(key.where) * 64u + static_cast<std::size_t>(key.code));
    mix(static_cast<std::size_t>(key.sub));
    return h;
}

void Host::names_changed() {
    if (names_.empty()) return;
    names_.clear();
    ++name_stats_.cleared;
}

template <class Scan>
void* Host::named(const std::int32_t where, const void* owner, const Module* caller, const int code, const wchar_t* name, const int sub,
                  Scan&& scan) {
    // No name: nothing to keep (the scan answers none).
    if (!name) return scan();
    name_probe_.owner = owner;
    name_probe_.caller = caller;
    name_probe_.where = where;
    name_probe_.code = code;
    name_probe_.sub = sub;
    name_probe_.name.assign(name);
    if (const auto it = names_.find(name_probe_); it != names_.end()) {
        ++name_stats_.hits;
        if (name_check_) {
            ++name_stats_.checked;
            void* const scanned = scan();
            if (scanned != it->second && ++name_stats_.differed <= 5) {
                wchar_t b[96];
                swprintf_s(b, L"name cache: %d/%d '%ls' of %p: kept %p, the scan %p", where, code, name, owner, it->second, scanned);
                log(b);
            }
        }
        return it->second;
    }
    ++name_stats_.misses;
    void* const found = scan();
    names_.emplace(name_probe_, found);
    return found;
}

// OPENRTS_DLLHOST_NAME_CHECK: the counts, and whether names asked by several
// owners (the same parameter in each car) resolved to objects of their own.
void Host::report_names() {
    struct Shared {
        std::vector<const void*> owners;
        std::vector<void*> found;
    };
    std::unordered_map<std::wstring, Shared> by_name;
    for (const auto& [key, found] : names_) {
        auto& s = by_name[std::to_wstring(key.where) + L"/" + std::to_wstring(key.code) + L"/" + key.name];
        s.owners.push_back(key.owner);
        if (found) s.found.push_back(found);
    }
    std::size_t shared = 0, most = 0, own = 0;
    for (auto& [_, s] : by_name) {
        if (s.owners.size() < 2) continue;
        ++shared;
        most = (std::max)(most, s.owners.size());
        std::sort(s.found.begin(), s.found.end());
        if (std::adjacent_find(s.found.begin(), s.found.end()) == s.found.end()) ++own;
    }
    const auto& st = name_stats_;
    log(L"name cache: " + std::to_wstring(st.hits) + L" hits, " + std::to_wstring(st.misses) + L" misses, " + std::to_wstring(names_.size()) +
        L" entries, emptied " + std::to_wstring(st.cleared) + L" times; checked " + std::to_wstring(st.checked) + L", " +
        std::to_wstring(st.differed) + L" differed; " + std::to_wstring(shared) + L" names asked by several owners (up to " +
        std::to_wstring(most) + L"), " + std::to_wstring(own) + L" of them an object of its own for each");
}

void Host::trace_once(const std::wstring& key, const std::wstring& line) const {
    if (!GetEnvironmentVariableW(L"OPENRTS_DLLHOST_TRACE", nullptr, 0)) return;
    for (const auto& k : traced_)
        if (k == key) return;
    traced_.push_back(key);
    const_cast<Host*>(this)->log(line);
}

void* Host::sound_table(const std::int32_t index) const {
    return index >= 0 && static_cast<std::size_t>(index) < sound_tables_.size() ? sound_tables_[static_cast<std::size_t>(index)].get()
                                                                                 : nullptr;
}

abi::RTSSignalData* Host::unit(const std::int32_t id) const {
    if (id < 0) return nullptr;
    const auto it = units_.find(id);
    return it == units_.end() ? nullptr : it->second.get();
}

// RTS 0x482680: TrackItem (44 bytes) and its kind's fields after it.
void Host::add_item(const TrackItemSpec& s) {
    if (items_.contains(s.id)) return;
    // The 32-bit sizes; a 64-bit build's names (PlatformItem's two,
    // SidingItem's one) are 8 bytes, the fields after them further on.
    constexpr std::uint32_t wide = sizeof(void*) - 4;
    static constexpr std::uint32_t sizes[] = {44, 128, 64, 76 + 2 * wide, 76 + wide, 52, 52, 56, 48};
    const std::uint32_t bytes = s.type < 9 ? sizes[s.type] : 44;
    auto block = std::make_unique<std::uint32_t[]>(bytes / 4);
    std::memset(block.get(), 0, bytes);
    auto* item = reinterpret_cast<abi::TrackItem*>(block.get());
    item->type = s.type;
    item->id = s.id;
    item->s_node_off = s.node_offset;
    item->s_data_flags = s.data_flags;
    item->p_data_x = s.pdata[0];
    item->p_data_z = s.pdata[1];
    item->p_data_tile_x = s.ptile[0];
    item->p_data_tile_z = s.ptile[1];
    item->r_data_x = s.rdata[0];
    item->r_data_y = s.rdata[1];
    item->r_data_z = s.rdata[2];
    item->r_tile_x = s.rtile[0];
    item->r_tile_z = s.rtile[1];
    auto* extra = reinterpret_cast<std::uint8_t*>(block.get()) + 44;
    const auto u32 = [&](std::size_t at, std::uint32_t v) { std::memcpy(extra + at, &v, 4); };
    const auto f32 = [&](std::size_t at, float v) { std::memcpy(extra + at, &v, 4); };
    const auto text = [&](std::size_t at, const std::u16string& t) {
        const wchar_t* p = t.empty() ? nullptr : keep(strings_, t);
        std::memcpy(extra + at, &p, sizeof(p));
    };
    switch (s.type) {
    case 2: // SpeedPostItem: Flags, Value, Off, KM, Number
        u32(0, s.flags);
        f32(4, s.value);
        f32(8, s.off);
        f32(12, s.km);
        u32(16, static_cast<std::uint32_t>(s.number));
        break;
    case 3: // PlatformItem: TrItemFlags, TrItemConj, PlatformName, StationName, MinWaitTime, Passengers, pl, at
        u32(0, s.flags);
        u32(4, s.link);
        text(8, s.name);
        text(8 + sizeof(void*), s.station);
        u32(8 + 2 * sizeof(void*), s.min_wait);
        u32(12 + 2 * sizeof(void*), s.passengers);
        break;
    case 4: // SidingItem: flags, conj, SidingName
        u32(0, s.flags);
        u32(4, s.link);
        text(8, s.name);
        break;
    case 6: // CrossoverItem: Conj, SectionIDX
        u32(0, s.link);
        u32(4, s.section);
        break;
    case 7: // PickupItem: Amount, PickupFlags, at
        f32(0, s.value);
        u32(4, s.flags);
        break;
    default:
        break;
    }
    items_[s.id] = std::move(block);
}

// RTS 0x4805D8: the player's train's items (gathered from its rear,
// 0x4808DC) the DLL asks for: ahead (code 1) / behind (2) within
// `distance` (<= 0: 5000 m), under the train (4) always; signals left out
// (ALSN gives them). A locomotive facing the train's rear has ahead and
// behind swapped and Z negated, in its request and in what it gets.
int Host::track_items(const abi::Locomotive* loco, std::uint32_t code, float distance, abi::TrackItemsItem*& items,
                      std::uint32_t& count) {
    count = 0;
    const CarMirror* car = loco ? car_of(loco) : nullptr;
    if (!car) {
        items = nullptr;
        return 0;
    }
    if (distance <= 0.0f) distance = 5000.0f;
    if (car->train != 0) {
        // Only the player's train has its list here (RTS keeps one per train, +392).
        items = nullptr;
        return 0;
    }
    items_wanted_ = (std::max)(items_wanted_, distance);
    trace_once(L"items" + std::to_wstring(code), L"RTSGetTrackItems code " + std::to_wstring(code) + L" distance "
                                                     + std::to_wstring(static_cast<int>(distance)) + L", "
                                                     + std::to_wstring(window_.size()) + L" items in the list");
    const bool flipped = car->turned;
    std::uint32_t want = code & 0xFFFFu;
    if (flipped) {
        if ((want & 1) && !(want & 2)) want = (want & ~3u) | 2u;
        else if ((want & 2) && !(want & 1)) want = (want & ~3u) | 1u;
    }
    track_items_.clear();
    for (const auto& e : window_) {
        if (!(want & e.pos)) continue;
        if (e.pos != item_under && e.distance > distance) continue;
        if (!e.obj || e.obj->type == 1) continue;
        abi::TrackItemsItem out = e;
        if (flipped) {
            if (out.pos == item_ahead) out.pos = item_behind;
            else if (out.pos == item_behind) out.pos = item_ahead;
            if (out.pos != item_under) out.z = -out.z;
        }
        track_items_.push_back(out);
    }
    if (track_items_.empty()) return 0;
    items = track_items_.data();
    count = static_cast<std::uint32_t>(track_items_.size());
    return static_cast<int>(count);
}

int Host::named_integer(const void* table, const wchar_t* name) const {
    if (!name) return 0;
    int found = 0;
    for (const auto& t : sound_tables_) {
        if (!table || t.get() != table) continue;
        for (std::size_t i = 0; i < t->names.size() && i < t->codes.size(); ++i) {
            if (lstrcmpiW(t->names[i].c_str(), name) == 0) {
                found = t->codes[i];
                break;
            }
        }
        break;
    }
    trace_once(L"named", L"RTSGetNamedInteger \"" + std::wstring(name) + L"\" = " + std::to_wstring(found)
                             + (table ? L"" : L" (no script)"));
    return found;
}

// 0x439548: -3 without a script or pairs, -2 before any pair code (no
// PairedFlags), the pair's state for one of its On codes (0x4A8A58: -1 while
// it is not known), -4 for any other code.
int Host::trigger_on(const abi::SMSObject* sound, const std::uint16_t code) const {
    trace_once(L"trigger_on", L"RTSIsSMSTriggerOn " + std::to_wstring(code));
    if (!sound || !sound->sms) return -3;
    const SoundTable* table = nullptr;
    for (const auto& t : sound_tables_)
        if (t.get() == sound->sms) table = t.get();
    if (!table || table->pair_on.empty()) return -3;
    if (!sound->paired_flags) return -2;
    const auto* flags = static_cast<const std::uint32_t*>(sound->paired_flags);
    for (std::size_t i = 0; i < table->pair_on.size(); ++i) {
        for (const auto c : table->pair_on[i]) {
            if (c != code) continue;
            const std::size_t word = i >> 5;
            const std::uint32_t bit = 1u << (i & 31);
            if (word > 3) return -1;
            if (!(flags[4 + word] & bit)) return -1;
            return (flags[word] & bit) != 0 ? 1 : 0;
        }
    }
    return -4;
}

} // namespace openrts::dllhost
