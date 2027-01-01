// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <chrono>
#include <ctime>
#include <cctype>
#include <openrts/trainplugin/legacy_consist.hpp>

#include <openrts/core/profile.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <map>
#include <optional>
#include <span>
#include <type_traits>

#include <openrts/formats/cab_description.hpp>
#include <openrts/formats/sound.hpp>
#include <openrts/simulation/distributor.hpp>
#include <openrts/simulation/driver_valve.hpp>
#include <openrts/simulation/electrification.hpp>
#include <openrts/simulation/klub_screen.hpp>
#include <openrts/simulation/savpe_panel.hpp>
#include <openrts/simulation/signal_reading.hpp>
#include <openrts/simulation/speed_limits.hpp>
#include <openrts/assets/model_loader.hpp>
#include <openrts/formats/shape_binary.hpp>
#include <openrts/formats/shape_file.hpp>
#include <openrts/ui/text.hpp>

namespace openrts::trainplugin {

namespace {

// VkKeyScanW's low byte on the US layout for a key's character.
std::uint8_t virtual_key(const char c) {
    const auto u = static_cast<unsigned char>(c);
    if (u >= 'a' && u <= 'z') return static_cast<std::uint8_t>(u - 'a' + 'A');
    if ((u >= 'A' && u <= 'Z') || (u >= '0' && u <= '9')) return u;
    switch (c) {
    case ';': case ':': return 0xBA;
    case '=': case '+': return 0xBB;
    case ',': case '<': return 0xBC;
    case '-': case '_': return 0xBD;
    case '.': case '>': return 0xBE;
    case '/': case '?': return 0xBF;
    case '`': case '~': return 0xC0;
    case '[': case '{': return 0xDB;
    case '\\': case '|': return 0xDC;
    case ']': case '}': return 0xDD;
    case '\'': case '"': return 0xDE;
    case '!': return '1';
    case '@': return '2';
    case '#': return '3';
    case '$': return '4';
    case '%': return '5';
    case '^': return '6';
    case '&': return '7';
    case '*': return '8';
    case '(': return '9';
    case ')': return '0';
    default: return u;
    }
}

} // namespace

void switch_key_bytes(const std::vector<std::string>& keys, std::uint8_t (&out)[4]) {
    out[0] = out[1] = out[2] = out[3] = 0;
    for (std::size_t k = 0; k < keys.size() && k < 2; ++k) {
        std::uint8_t key = 0;
        std::uint8_t modifiers = 0;
        const std::string_view text = keys[k];
        std::size_t start = 0;
        for (;;) {
            const auto plus = text.find('+', start);
            auto part = text.substr(start, plus == std::string_view::npos ? std::string_view::npos : plus - start);
            while (!part.empty() && static_cast<unsigned char>(part.front()) <= 0x20) part.remove_prefix(1);
            while (!part.empty() && static_cast<unsigned char>(part.back()) <= 0x20) part.remove_suffix(1);
            std::string lower(part);
            for (auto& c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            if (lower == "shift") {
                modifiers |= 1;
            } else if (lower == "ctrl" || lower == "control") {
                modifiers |= 2;
            } else if (lower == "alt") {
                modifiers |= 4;
            } else if (lower == "space") {
                key = 0x20;
            } else if (!part.empty()) {
                key = virtual_key(part.front());
            }
            if (plus == std::string_view::npos) break;
            start = plus + 1;
        }
        out[2 * k] = key;
        out[2 * k + 1] = modifiers;
    }
}

using namespace dllhost;

// openRTS's КЛУБ on a car (LegacyConsist::set_own_klub).
struct LegacyConsist::KlubCar {
    KlubParameters parameters;
    bool on = false;      // working: Brakes.dll's КЛУБ switched off
    bool resume = false;  // a saved state put back: no fresh start
    simulation::KlubState state;
    simulation::KlubOutput out;
    std::vector<simulation::KlubScreen> screens; // a cab's each (its KLUB_*<n>)
    // САУТ's displays as its steps left them, a cab's each: a step redraws
    // them every 0.3 s and sets nothing between, and the cab keeps what was
    // drawn (as the КЛУБ's screens above). Until 2026-11-20 only the step's
    // own were put over the outputs: between its redraws the cab showed the
    // outputs' stale values, САУТ's speed blinking 45 / 120 and the speed
    // 0 / the train's (testers, the ЭД9М at Тимашевская).
    std::vector<simulation::SautScreen> saut_screens;
    std::vector<simulation::KlubPress> keys;     // pressed since the last step
    std::vector<simulation::SautKey> saut_keys;  // САУТ's, pressed since the last step
    std::vector<SwitchState> switches;           // the cab's after the last step
    // Engine::ALSNOn: the ЭПК key last turned, of any cab (Brakes.dll's Switched).
    bool alsn_on = false;
    float last_ur = 0.0f, last_pipe = 0.0f;      // the last step's (the КЛУБ draws before the brakes)
    float last_gauge = 0.0f;                     // the ТМ gauge's, Brakes.dll's var + 28, the last step's
    simulation::EkState ek;                      // openRTS's map for its entered track (LegacyWorld::electronic_map)
    std::uint32_t ek_entries = 0;                // KlubState::track_entries it is for (a new entry: afresh)
    std::uint32_t ek_branch_entries = 0;         // KlubState::branch_entries given to the map (К1)
    // What the log last said of it: the track, the ЭК or not, the target.
    std::uint32_t ek_logged_track = 0;
    int ek_logged_mode = -1;
    std::uint32_t ek_logged_object = ~0u;
    float ek_turn_hold = 0.0f;   // m: the head over a switch the map's way takes off the straight
    float ek_turn_speed = 0.0f;  // m/s: that switch's (switch_speed)
    // The permitted speed's reason last logged (KlubState::why, its speed).
    std::uint8_t logged_why = 0xFF;
    int logged_why_speed = -1;
    // The log: the ALSN frequency and whether its codes are lost, last said.
    std::uint32_t logged_frequency = 0;
    bool logged_codes_lost = false;
    // The log: К282 and К280 in force, last said (testers 2026-12-21).
    bool logged_k282 = false, logged_k280 = false;
};

namespace {
// LegacyConsist::set_without_brakes_dll's: for the consists made next.
std::atomic<bool> without_brakes_dll_choice{false};
} // namespace

struct LegacyConsist::RecorderCar {
    RecorderParameters parameters;
    bool on = false;
    bool started = false;
    bool resume = false; // a saved state put back: no fresh start
    simulation::RecorderState state;
    simulation::RecorderOutput out;
    std::vector<SwitchState> switches;  // the cab's after the last step
    // САУТ's power switches (SAUT_PIT1 .. SAUT_PIT<SAUT_PCOUNT>; -1 a missing
    // one, on): with PB_SETUP 16 its vigilance waits for them.
    std::vector<std::int32_t> saut_power;
    std::uint32_t last_var4 = 0;        // as the step before left them (read first)
    float last_ep = 0.0f;
    std::uint32_t random = 1;           // the needle's error: an LCG as the C library's rand
    // The cab objects it set, as last set: Brakes.dll sets the needle once
    // a second and the cab keeps it (RTS); the host's displays here are the
    // DLLs' own, 0 for the needle with Brakes.dll's recorder off, so every
    // step shows what was last set (testers: the ВЛ80т's and ЭР2Т's needle
    // at 0 but for a flick each second).
    std::map<std::int32_t, float> held_values;
    std::map<std::int32_t, std::uint32_t> held_states;
    std::map<std::int32_t, float> held_blinks;            // the КПД-3's lamps' blink
    std::map<std::int32_t, std::uint16_t> held_textures;  // its light's texture change
    std::map<std::pair<std::int32_t, std::uint32_t>, simulation::RecorderOutput::ScreenPart> held_parts; // its screens' parts
    // Brakes.dll not loaded: its ALSN delay (ALSN_DELAY) is openRTS's
    // (as the installed КЛУБ has it): a new aspect
    // taken once it has stood that long; Б after КЖ shown as К.
    float alsn_delay = 0.0f;
    std::uint32_t accepted_aspect = 8, previous_aspect = 8;
    float delay_timer = 0.0f;
    // Brakes.dll's _ALSN (its BRAKES library has an "ALSN" AuxCall): no code
    // is Б unless the last code was КЖ (alsn_after_kzh, var + 4 0x100000).
    bool takes_alsn = false;
    bool alsn_after_kzh = false;
    // The train came in the train order: a З or Ж taken since the ЭПК key was
    // turned on (KlubState::train_order, the same rule).
    bool train_order = false;
    // What the cab shows without Brakes.dll: the accepted aspect (8: none yet).
    std::uint32_t shown_aspect = 8;

    // Brakes.dll's _ALSN on the cab's aspect (before its Run, whatever its
    // PB_SETUP): no code (0, 8) is
    // Б, unless the last code was КЖ, then the red stays. Without it a cab
    // with the speed recorder alone showed К and whistled where RTS shows Б
    // (a depot with no signal ahead; testers 2026-12-12).
    // `coded`: the aspect is of the code in the rails, not of a signal.
    std::uint32_t alsn(const std::uint32_t aspect, const bool coded) {
        if (!takes_alsn && !coded) return aspect;
        if (aspect == 1) {
            alsn_after_kzh = true;
        } else if (aspect != 0 && aspect != 8) {
            alsn_after_kzh = false;
        } else if (!alsn_after_kzh) {
            return 2;
        }
        return aspect;
    }
};

namespace {

std::u16string u16(std::string_view s) { return utf8_to_utf16(s); }

// A screen sub-object for the host: RTS CloseUpSubObject's Pt by type (0x519B8C).
dllhost::ScreenObjectSpec screen_object_spec(const formats::ScreenObject& o) {
    dllhost::ScreenObjectSpec s;
    s.id = static_cast<std::uint32_t>(o.id);
    s.type = static_cast<std::uint32_t>(o.type);
    s.flags = o.flags;
    s.initial_state = o.initial_state;
    s.parent = o.parent;
    s.frames = static_cast<std::uint32_t>(o.frames.size());
    s.textures = static_cast<std::uint32_t>(o.textures.size());
    s.shader = o.shader;
    s.colour = o.colour;
    for (int k = 0; k < 4; ++k) {
        s.area[k] = o.area[k];
        s.uv[k] = o.uv[k];
    }
    s.anim_time = o.anim_time;
    s.fade = o.fade;
    s.blink = o.blink;
    using T = formats::ScreenObjectType;
    switch (o.type) {
    case T::arrow:
        s.pt[0] = o.center[0];
        s.pt[1] = o.center[1];
        for (int k = 0; k < 4; ++k) s.pt[2 + k] = o.range[k];
        break;
    case T::link:
        s.pt[0] = static_cast<float>(o.link);
        break;
    case T::label:
        if (o.char_width[1] > 0.0f && o.max_length > 0) {
            s.text_size = o.max_length + 1u;
            s.pt[1] = static_cast<float>(s.text_size);
        }
        break;
    case T::bar:
        s.pt[0] = static_cast<float>(o.bar_style);
        for (int k = 0; k < 4; ++k) s.pt[2 + k] = o.range[k];
        break;
    case T::grid:
        s.pt[0] = static_cast<float>(o.grid_rows[0]);
        s.pt[1] = static_cast<float>(o.grid_rows[1]);
        s.pt[2] = static_cast<float>(o.grid_columns[0]);
        s.pt[3] = static_cast<float>(o.grid_columns[1]);
        break;
    case T::sector:
        for (int k = 0; k < 4; ++k) s.pt[2 + k] = o.range[k];
        s.pt[6] = static_cast<float>(o.sector_shape + 10u * o.sector_fill);
        s.pt[7] = o.sector_granularity;
        break;
    case T::frame:
        break;
    }
    // RTS: a value above the range's minimum starts at the minimum.
    if (o.type == T::arrow || o.type == T::bar || o.type == T::sector) s.value = (std::min)(0.0f, o.range[0]);
    return s;
}

std::vector<Parameter> parameters(const std::vector<formats::EngineParameter>& list) {
    std::vector<Parameter> out;
    for (const auto& p : list) out.push_back({u16(p.name), p.value, u16(p.text)});
    return out;
}

std::uint16_t aux_event(const std::string& name) {
    if (name == "run") return aux_run;
    if (name == "alsn") return aux_alsn;
    if (name == "speedlimit") return aux_speed_limit;
    if (name == "switched") return aux_switched;
    if (name == "canswitch") return aux_can_switch;
    return 0;
}

// The host runs in another folder (dll_working_folder): an installation
// given by a relative path would not be found from there.
std::u16string absolute_text(const std::filesystem::path& path) {
    if (path.empty() || path.is_absolute()) return path.u16string();
    std::error_code ec;
    const auto full = std::filesystem::absolute(path, ec);
    return (ec ? path : full).u16string();
}

// A DLL named in an .eng, as RTS looks for it (0x56D9C8): next to the .eng,
// then under TRAINS/TRAINSET and GLOBAL/LIB. Returns the real file.
std::optional<std::filesystem::path> find_module(const core::Vfs& vfs, const std::filesystem::path& cache_root,
                                                 const core::VirtualPath& file, const std::string& module) {
    std::vector<std::optional<core::VirtualPath>> candidates{
        file.parent().resolve(module),
        core::VirtualPath::parse("TRAINS/TRAINSET/" + module),
        core::VirtualPath::parse("GLOBAL/LIB/" + module),
    };
    for (const auto& c : candidates) {
        if (c && vfs.exists(*c)) return vfs.real_path(*c, cache_root);
    }
    return std::nullopt;
}

constexpr std::uint16_t machine_x86 = 0x014C;
constexpr std::uint16_t machine_x64 = 0x8664;

// The machine a PE file is built for (its COFF header), 0 when it is none.
std::uint16_t pe_machine(const std::filesystem::path& path) {
    std::FILE* f = nullptr;
#ifdef _WIN32
    if (_wfopen_s(&f, path.c_str(), L"rb") != 0) f = nullptr;
#else
    f = std::fopen(path.c_str(), "rb");
#endif
    if (!f) return 0;
    std::uint8_t dos[64]{};
    std::uint16_t machine = 0;
    if (std::fread(dos, 1, sizeof(dos), f) == sizeof(dos) && dos[0] == 'M' && dos[1] == 'Z') {
        const long pe = static_cast<long>(dos[60] | dos[61] << 8 | dos[62] << 16 | static_cast<std::uint32_t>(dos[63]) << 24);
        std::uint8_t head[6]{};
        if (std::fseek(f, pe, SEEK_SET) == 0 && std::fread(head, 1, sizeof(head), f) == sizeof(head) && head[0] == 'P' &&
            head[1] == 'E' && head[2] == 0 && head[3] == 0)
            machine = static_cast<std::uint16_t>(head[4] | head[5] << 8);
    }
    std::fclose(f);
    return machine;
}

// The 64-bit build of a DLL an .eng names: the module itself when it is
// one, else name_64.dll looked up the same way (how such builds are shipped
// beside the 32-bit ones).
std::optional<std::filesystem::path> find_module64(const core::Vfs& vfs, const std::filesystem::path& cache_root,
                                                   const core::VirtualPath& file, const std::string& module) {
    if (const auto own = find_module(vfs, cache_root, file, module); own && pe_machine(*own) == machine_x64) return own;
    const auto dot = module.find_last_of('.');
    const auto slash = module.find_last_of("/\\");
    const bool has_extension = dot != std::string::npos && (slash == std::string::npos || dot > slash);
    const std::string name = has_extension ? module.substr(0, dot) + "_64" + module.substr(dot) : module + "_64";
    if (const auto build = find_module(vfs, cache_root, file, name); build && pe_machine(*build) == machine_x64) return build;
    return std::nullopt;
}

std::atomic<bool> prefer_64bit_dlls_choice{false};
std::atomic<bool> own_savpe_choice{false};

using formats::shape_description;

// The Shortcut frames of a cab's animation nodes as positions of the
// switches with those names. RTS (0x4B30DC): a position's frame is the
// node's first key frame + position x (its key span / (States - 1)), whole
// frames per position.
void add_shortcuts(const core::Vfs& vfs, const core::VirtualPath& cabin, const formats::CabDescription& cab,
                   std::vector<SwitchSpec>& switches) {
    if (cab.animation_nodes.empty()) return;
    core::VirtualPath shape = cabin;
    if (core::fold_case(cabin.extension()) == ".repaint") {
        const auto repaint = formats::load_repaint(vfs, cabin);
        const auto target = repaint.ok() ? cabin.parent().resolve(repaint.shape) : std::nullopt;
        if (!target) return;
        shape = *target;
    }
    const auto model = assets::load_msts_shape(vfs, shape).model;
    if (!model.ok() || model.animations.empty()) return;
    for (const auto& node : cab.animation_nodes) {
        // The node's keys: first frame and span.
        std::optional<std::uint32_t> first, last;
        for (const auto& animation : model.animations) {
            for (const auto& track : animation.nodes) {
                if (core::fold_case(track.name) != core::fold_case(node.name)) continue;
                const auto see = [&](const std::uint32_t frame) {
                    first = first ? (std::min)(*first, frame) : frame;
                    last = last ? (std::max)(*last, frame) : frame;
                };
                for (const auto& key : track.positions) see(key.frame);
                for (const auto& key : track.rotations) see(key.frame);
            }
        }
        if (!first || !last) continue;
        for (auto& sw : switches) {
            if (core::fold_case(utf16_to_utf8(sw.name)) != core::fold_case(node.name) || sw.num_states < 2) continue;
            const std::uint32_t per_position = (*last - *first) / (sw.num_states - 1);
            if (per_position == 0) continue;
            const float key_out = (sw.flags & 2) != 0 ? 1.0f : 0.0f;
            for (const auto& frames : node.shortcuts) {
                std::vector<float> set;
                for (const auto frame : frames) {
                    set.push_back((static_cast<float>(frame) - static_cast<float>(*first)) / static_cast<float>(per_position) + key_out);
                }
                sw.shortcuts.push_back(std::move(set));
            }
        }
    }
}

class LegacyController final : public simulation::CarModule {
public:
    LegacyController(std::weak_ptr<const LegacyConsist::Outputs> outputs, std::size_t car, std::shared_ptr<const DllAirSetting> air,
                     BrakeCabControls cab, BrakesParameters brakes = {}, int brakes_library = -1, std::uint32_t wagons = 0,
                     LegacyConsist::CompressorCodes compressor = {})
        : outputs_(std::move(outputs)), car_(car), air_(std::move(air)), cab_(std::move(cab)), brakes_(std::move(brakes)),
          brakes_library_(brakes_library), wagons_(wagons), compressor_codes_(std::move(compressor)) {}
    void step(double dt, const simulation::EngineInputs& inputs, simulation::EngineDemands& demands) override {
        const auto outputs = outputs_.lock();
        if (!outputs || !outputs->valid || car_ >= outputs->cars.size() || !outputs->cars[car_].has_engine) {
            demands = {};
            return;
        }
        const auto& out = outputs->cars[car_];
        apply_engine_output(out.engine, demands);
        // DEFBRAKE.json: the content keeps Brakes.dll's/RTS's brakes.
        const bool default_brakes = inputs.definition && inputs.definition->engine && inputs.definition->engine->default_brakes;
        const auto mode = air_mode(default_brakes);
        if (mode == DllAir::rts) {
            valve_started_ = false;
            brakes_started_ = false;
            dll_ur_known_ = false;
            return;
        }
        // The main reservoir is the model's: the DLLs keep RTS's (its huge
        // volume never drains, their compressors may never run, and they
        // take their own air from it), so openRTS runs the compressors, by
        // the .eng's governor; started cold, not before the train has power.
        // A DLL with a governor of its own says so by the sound codes 12 /
        // 13 (MSTS's compressor on / off), or the codes its scripts start
        // and stop their compressor's loop by (the ЭП1М's 101 / 102,
        // CompressorCodes; then by those only: its 12 / 13 mean something
        // else, the ЧС2's 12 a hiss, its compressor's 103 / 104): from its
        // on code openRTS's compressor runs on to its off code, past the
        // .eng's cut-out (the ВЛ10's DLL: 12 at 7.5 atm, 13 above the .eng's
        // 8.7, where its KT-6 sounded for good; testers 2026-11-22), up to
        // the main reservoir's safety valve (`limit`, below).
        for (const auto* codes : {&out.sound_ext, &out.sound_cab})
            for (const auto code : *codes) {
                const auto listed = [code](const std::vector<std::uint32_t>& list) {
                    return std::find(list.begin(), list.end(), code) != list.end();
                };
                if (listed(compressor_codes_.on) || (code == 12 && compressor_codes_.on.empty())) dll_compressor_ = true;
                if (listed(compressor_codes_.off) || (code == 13 && compressor_codes_.off.empty())) dll_compressor_ = false;
                if (code == 8 || code == 9) horn_ = code == 8;
                if (code == 10 || code == 11) whistle_ = code == 10;
            }
        // An electric engine's compressor motor runs on the line: under a
        // line it does not work on (its WorksOnLineVoltages; testers
        // 2026-11-23: the ВЛ10, DC, charged its main reservoir under 25 kV
        // AC) it stands.
        const auto* engine_definition = inputs.definition && inputs.definition->engine ? &*inputs.definition->engine : nullptr;
        const bool wrong_line = engine_definition && engine_definition->kind == formats::EngineKind::electric && inputs.line_voltage > 0.0f &&
                                !simulation::Electrification::works_on(*engine_definition, {inputs.line_voltage, inputs.line_frequency});
        // An electric engine's (a motor car's) compressor is fed after its
        // main switch (ГВ, ВВ, ВУ) from the line its pantographs take
        // (testers 2026-11-30: on every electric engine the main reservoir
        // charged from the pantograph's raising to full, lowering it or the
        // batteries off did not stop it): none under the pantographs (all
        // down, a modelled line), or the DLL's main switch off, it stands.
        // The switch only on a DLL that ever sets it (some never do).
        const bool electric = engine_definition && engine_definition->kind == formats::EngineKind::electric;
        if (electric && out.engine.main_switch != 0) main_switch_seen_ = true;
        // A pair of rates between the sections of one engine moves air from
        // one to the other (the ВЛ10's vl10.dll after a hot start: -0.505 /
        // +0.495, its compressor off): a car charges by its DLL only while
        // the sum over it and its cars with the same DLL is above 0
        // (2026-12-05: the ВЛ10 charged silently to the limit).
        float unit_rate = out.engine.main_reservoir_rate;
        for (const auto k : compressor_codes_.peers)
            if (k < outputs->cars.size() && outputs->cars[k].has_engine) unit_rate += outputs->cars[k].engine.main_reservoir_rate;
        const bool dll_pumps = out.engine.main_reservoir_rate > 0.01f && unit_rate > 0.01f;
        if (dll_pumps) dll_pumps_seen_ = true;
        // openRTS's cab brake devices in place of Brakes.dll's
        // (DllAirSetting::own_brakes, below). The marker is ignored without
        // Brakes.dll: there is nothing to keep.
        const bool own_brakes = !(default_brakes && brakes_.present) && air_->own_brakes && brakes_.understood();
        // A DLL alone in its train that charges its main reservoir itself
        // (MainResRate > 0) charges it at its own rate under openRTS's cab
        // brake devices, as RTS adds it (MainResPressure += MainResRate ·
        // dt): its compressors as its switches have them. Testers
        // 2026-12-07: the ЧС2 in RTS from 0 to 9 atm in some 50 s with both
        // compressors, 90 s with one (its DLL's rate halves); openRTS took
        // the .eng's capacity whatever the switches. Brakes.dll's devices
        // take the pipe's charging off that rate (the realistic air takes it
        // itself), and the DLLs of several cars move air between them by
        // pairs of rates (the ВЛ10's sections, ±0.5 atm/s): there the
        // .eng's capacity as before.
        const bool own_rate = own_brakes && dll_pumps && compressor_codes_.peers.empty();
        const auto delivery = [&] { return own_rate ? out.engine.main_reservoir_rate : simulation::compressor_delivery(inputs); };
        bool unfed = electric && ((inputs.line_voltage >= 0.0f && inputs.line_voltage < 1.0f) ||
                                  (main_switch_seen_ && out.engine.main_switch == 0));
        // A multiple unit's (a motor car with seats) compressors start some
        // 5 s after its main switch (ВУ on DC, ВВ on AC) comes on (testers
        // 2026-12-01).
        if (unfed) fed_time_ = 0.0f;
        else fed_time_ += static_cast<float>(dt);
        if (electric && main_switch_seen_ && inputs.definition && inputs.definition->passenger_capacity > 0.0f && fed_time_ < 5.0f) unfed = true;
        // The main reservoir's safety valve over a DLL's compressor (RTS has
        // none: MainResPressure += MainResRate · dt, the DLL's governor stops
        // it). One whose scripts sound its compressor by codes of their own
        // is followed to its off code up to 10.5 atm, or 1 atm over the
        // .eng's cut-out if that is higher (2026-12-05: the ЧС4з's DLL stops
        // its compressor at 10.0 atm; held at its .eng's 8.71 + 1, it
        // sounded for good); one without them (its 12 may mean something
        // else) at most 1 atm over the .eng's cut-out and 10 atm.
        const float cut_out = simulation::compressor_range(engine_definition).off;
        const float limit = compressor_codes_.on.empty() ? (std::min)(10.0f, cut_out + 1.0f) : (std::max)(10.5f, cut_out + 1.0f);
        if (outputs->cold || wrong_line || unfed) {
            demands.main_reservoir_rate = 0.0f;
            if (wrong_line || unfed) compressor_ = false;
        } else if (dll_compressor_ && inputs.main_reservoir < limit) {
            compressor_ = true;
            demands.main_reservoir_rate = delivery();
        } else if (!compressor_codes_.on.empty() || compressor_codes_.elsewhere || dll_pumps_seen_) {
            // A DLL runs its compressor itself, behind its main switch and
            // its compressor switch, when
            // - its sound scripts start and stop a compressor's loop by codes
            //   (12 / 13, the ЭП1's and the ЭП1М's 101 / 102): testers
            //   2026-12-04, the ЭП1's main reservoir filled with the
            //   pantograph up and the main switch off;
            // - another car of its train with the same DLL sounds the
            //   compressor (`elsewhere`: a multiple unit's motor car, its
            //   compressors on the head and trailer cars): testers
            //   2026-12-04, the ЭР2Р's, ЭР2Т's, ЭД2Т's, ЭД4М's motor cars
            //   charged as soon as the pantograph rose, their ВУ off, the
            //   compressor silent;
            // - it has charged its main reservoir itself (MainResRate > 0:
            //   RTS adds MainResRate · dt and runs no compressor of its own;
            //   the ЧС2's): testers 2026-12-04, the compressor charged without
            //   its switch or converter on.
            // openRTS's compressor then charges only while the DLL's does
            // (its MainResRate; or its sound, above), not by the .eng's
            // governor: the ЭД4М's DLL charges by MainResRate in its cab car
            // with the ВУ on, its 12 never sounding. A multiple unit's
            // compressor cars (a car with seats whose scripts sound one) run
            // together, as its governor's train wire has them: while the DLL
            // of any car of its train charges (the ЭД4М's head and trailer
            // cars with its cab car's; as fast as its motor cars' stand-ins
            // charged before).
            bool peer_pumps = false;
            if (!compressor_codes_.on.empty() && inputs.definition && inputs.definition->passenger_capacity > 0.0f)
                for (const auto k : compressor_codes_.peers)
                    if (k < outputs->cars.size() && outputs->cars[k].has_engine && outputs->cars[k].engine.main_reservoir_rate > 0.01f) peer_pumps = true;
            compressor_ = (dll_pumps || peer_pumps) && inputs.main_reservoir < limit;
            demands.main_reservoir_rate = compressor_ ? delivery() : 0.0f;
        } else {
            demands.main_reservoir_rate = simulation::compressor_rate(compressor_, inputs);
        }
        // The horn (8 / 9 from its DLL), the whistle (10 / 11) and the
        // blowdown buttons held blow from the main reservoir of the car
        // driven (LocoFlags 1; a DLL may sound them in every section). The
        // DLLs tell their use by MainResRate, which RTS adds and the
        // realistic air does not take (above): until 2026-12-05 they took no
        // air (testers: the ВЛ10's, the main reservoir standing through a
        // long blowdown, the compressor never starting).
        float air_use = 0.0f;
        if ((out.loco_flags & 1u) != 0) {
            simulation::AirUse use{horn_, whistle_, 0};
            for (const auto id : cab_.blowdowns)
                if (id < out.switches.size() && out.switches[id].set_state != out.switches[id].fixed_state) ++use.blowdowns;
            air_use = simulation::air_use_rate(use, inputs);
            demands.main_reservoir_rate -= air_use;
        }
        // OPENRTS_AIR_TRACE=1 (automated runs): the compressor once a second.
        if (static const bool trace = std::getenv("OPENRTS_AIR_TRACE") != nullptr; trace) {
            air_trace_time_ += static_cast<float>(dt);
            std::string codes;
            for (const auto* list : {&out.sound_ext, &out.sound_cab})
                for (const auto code : *list) codes += " " + std::to_string(code);
            if (!codes.empty() || air_trace_time_ >= 1.0f) {
                air_trace_time_ = 0.0f;
                std::cout << "air trace: MR " << inputs.main_reservoir << " compressor " << compressor_ << " dll's " << dll_compressor_
                          << " rate " << demands.main_reservoir_rate << " dll MainResRate " << out.engine.main_reservoir_rate
                          << " panto " << static_cast<int>(out.engine.panto)
                          << " main switch " << static_cast<int>(out.engine.main_switch) << " air use " << air_use << " codes" << codes
                          << std::endl;
            }
        }
        // The realistic air works the pipe. The DLL's TrainPipeRate counts
        // only as a direct vent (its VI, the ЭПК, a stop valve): faster than
        // 0.6 atm/s and faster than its own valve would vent, which follows
        // the pipe's excess over the DLL's УР about one to one (the ЭД9М's
        // Brakes.dll: V -0.23 atm/s; with openRTS's valve over it, its УР
        // below the pipe after an overcharge, -0.54 at 0.54 apart); or its
        // УР falling faster than 0.6 atm/s (its VI). The ЭПК: about -0.9
        // with its УР standing at the pipe.
        const float dll_ur = out.engine.equalising;
        const float ur_rate = dll_ur_known_ && dt > 0.0 ? (dll_ur - last_dll_ur_) / static_cast<float>(dt) : 0.0f;
        last_dll_ur_ = dll_ur;
        dll_ur_known_ = true;
        const float excess = (std::max)(inputs.train_pipe - dll_ur, 0.0f);
        const float rate = out.engine.train_pipe_rate;
        // A driven cab whose DLL valve stands cut off (its УР about 0: the
        // 367 off, a cold start) vents nothing by its valve: a fall then is
        // its ЭПК (the ВЛ80С-1886 from cold, 2026-11-13: -1.2 at УР 0).
        const bool cut_off = (out.loco_flags & 1u) != 0 && dll_ur < 0.5f;
        // openRTS's КЛУБ in place of Brakes.dll's (set_own_klub): its ЭПК and
        // КОН; Brakes.dll's КЛУБ vents nothing then.
        const bool klub = car_ < outputs->klub_vent.size() && outputs->klub_vent[car_] != 0;
        const bool any_vent = rate <= -0.6f && (rate < -(excess + 0.3f) || ur_rate < -0.6f || cut_off);
        // The ЭПК tripped (Brakes.dll's var + 8 0x01000000, openRTS's КЛУБ's
        // too, its КОН, the УКБМ) opens its exhaust, the valve feeding on
        // (testers 2026-12-10: in I, II, IV the pipe held at 2.0-2.5, in
        // III, V, VI it went to nothing); the DLL's vent then is that
        // ЭПК's. Its other vents (VI, ЭТ, a stop valve) as VI.
        const bool dll_epk = brakes_library_ >= 0 && static_cast<std::size_t>(brakes_library_) < out.aux_exchange.size() &&
                             (out.aux_exchange[static_cast<std::size_t>(brakes_library_)].flags & 0x01000000u) != 0;
        const bool dll_vent = any_vent && !dll_epk;
        const bool epk = klub || (any_vent && dll_epk);
        const bool vent = dll_vent || epk;
        demands.emergency = dll_vent;
        demands.epk_vent = epk;
        // openRTS's cab brake devices in place of Brakes.dll's
        // (DllAirSetting::own_brakes): Brakes.dll's brake outputs are not
        // used on any car it runs on. A car not driven (a multiple unit's
        // other cars, BR_MODE 1, take the ЭПТ in their independent brake
        // from the head car's Brakes.dll) gets the driven cab's ЭПТ through
        // the line and no brake of its own; a multiple unit's car its train
        // DLL's requests on its own BRAKES on top (each car's Brakes.dll
        // builds its own EP pressure by them: an ЭП2Д's head car asks for
        // the ЭПТ on its trailer cars, not on its motor cars).
        if (!own_brakes) brakes_started_ = false;
        if (own_brakes && (out.loco_flags & 1u) == 0) {
            demands.independent_brake = 0.0f;
            demands.ep_value = -1.0f;
            demands.systems = static_cast<std::uint16_t>(demands.systems & ~2u);
            demands.release_train_brake = demands.release_independent_brake = false;
            if (brakes_.multiple_unit && brakes_library_ >= 0 && static_cast<std::size_t>(brakes_library_) < out.aux_exchange.size()) {
                const auto asked = out.aux_exchange[static_cast<std::size_t>(brakes_library_)].before;
                demands.ep_hold_own = (asked & 0x10u) != 0;
                demands.ep_apply_own = (asked & 0x20u) != 0;
            }
            brakes_started_ = false;
            // A locomotive's other section: the driven cab's 254 (its
            // independent brake and its I) through the sections' lines.
            if (car_ < outputs->section_master.size()) {
                const auto master = outputs->section_master[car_];
                if (master >= 0 && static_cast<std::size_t>(master) < outputs->section_brake.size()) {
                    const auto& b = outputs->section_brake[static_cast<std::size_t>(master)];
                    if (b.set) {
                        demands.independent_brake = b.independent;
                        demands.release_train_brake = b.release_train;
                    }
                }
            }
            return;
        }
        // Only the cab driven (LocoFlags 1) works the pipe: the DLLs of the
        // other cars of a multiple unit keep a УР of their own.
        if ((out.loco_flags & 1u) == 0) return;
        const auto* engine = inputs.definition && inputs.definition->engine ? &*inputs.definition->engine : nullptr;
        // The cab the driver works (several in one car: the one whose 367 is
        // on, as Brakes.dll finds it). Until 2026-11-18 the first cab's
        // handle was read: from the ЭП20's second cab openRTS's valve took
        // the first's, standing in VI, and the УР and pipe stayed at 0
        // (testers).
        const std::size_t cab = engine ? working_cab(engine->brakes_library, out.switches) : 0;
        const auto ids = engine ? (cab == 0 ? engine->brakes_library : engine->brakes_library.for_cab(cab))
                                : formats::EngineDefinition::BrakesLibrary{};
        if (cab != last_cab_) {
            last_cab_ = cab;
            valve_started_ = false; // the other cab's valve, from where the pipe stands
        }
        if (own_brakes) {
            step_own_brakes(dt, inputs, demands, out, ids, cab, dll_vent, epk);
            // OPENRTS_OWN_BRAKES_TRACE=1: the driven car's cab brakes, once a
            // second and when the vent changes, with what the vent comes
            // from (the DLL's TrainPipeRate and УР, the КЛУБ).
            if (static const bool trace = std::getenv("OPENRTS_OWN_BRAKES_TRACE") != nullptr; trace) {
                trace_clock_ += dt;
                if (trace_clock_ >= 1.0 || vent != trace_vent_) {
                    trace_clock_ = 0.0;
                    trace_vent_ = vent;
                    std::fprintf(stderr,
                                 "own brakes: car %zu cab %zu valve id %d state %d position %d pipe %.2f ur %.2f demand ur %.2f emergency %d vent %d"
                                 " (dll rate %.2f, dll ur %.2f, its rate %.2f, excess %.2f, cut off %d, klub %d, speed %.2f)\n",
                                 car_ + 1, cab, ids.valve,
                                 ids.valve >= 0 && static_cast<std::size_t>(ids.valve) < out.switches.size()
                                     ? static_cast<int>(out.switches[static_cast<std::size_t>(ids.valve)].state)
                                     : -1,
                                 controls_.position, inputs.train_pipe, brakes_state_.valve.equalising, demands.equalising,
                                 demands.emergency ? 1 : 0, vent ? 1 : 0, rate, dll_ur, ur_rate, excess, cut_off ? 1 : 0, klub ? 1 : 0,
                                 inputs.speed);
                }
            }
            return;
        }
        const auto valve = ids.valve;
        if (mode == DllAir::own_valve && valve >= 0 && static_cast<std::size_t>(valve) < out.switches.size()) {
            // openRTS's 395 on Brakes.dll's handle, its states as the cab
            // names them (valve_states; VЭ as Va without the ЭПТ); a state
            // not known keeps the last position. Its ЭПТ demand stays the DLL's.
            // The charging pressure: the cab's reducer (BR_REDID1), else
            // BR_ZARPRESS, else 5.0.
            controls_ = cab_.of_cab(cab).read(ids, out.switches, controls_);
            if (controls_.position < 0) controls_.position = static_cast<int>(simulation::ValvePosition::running);
            const auto position = static_cast<simulation::ValvePosition>(controls_.position);
            const float charging = controls_.charging > 0.0f                    ? controls_.charging
                                   : engine->brakes_library.charging > 0.0f ? engine->brakes_library.charging
                                                                             : 5.0f;
            if (!valve_started_) {
                // From where the DLL's valve stood.
                state_.equalising = out.engine.equalising > 0.5f ? out.engine.equalising : (std::min)(inputs.train_pipe, charging);
                valve_started_ = true;
            }
            const simulation::ValveInputs in{
                .pipe = inputs.train_pipe,
                .main_reservoir = inputs.main_reservoir,
                .cylinder = inputs.cylinder,
                .charging_pressure = charging,
                .realistic = true,
                .ep_on = (out.engine.systems & 2u) != 0,
                .slow_service = true,
            };
            // The air of parts' 395 keeps the УР by its own channels.
            const bool of_parts = inputs.equalising >= 0.0f;
            if (of_parts) state_.equalising = inputs.equalising;
            const float ur_before = state_.equalising;
            auto valve_out = simulation::step_valve_395(state_, position, in, static_cast<float>(dt));
            if (of_parts) valve_out.equalising = state_.equalising = ur_before;
            // The 367 shut cuts the valve off its feed too (the main
            // reservoir's line): nothing raises its УР (testers 2026-11-23:
            // the ВЛ10's УР charged in I / II, the 367 shut).
            if (controls_.blocked) valve_out.equalising = state_.equalising = (std::min)(state_.equalising, ur_before);
            // The combined valve: double traction cuts the valve off the pipe
            // (its УР goes on), emergency vents the pipe. The 367 out of its
            // operating state cuts it off too.
            // The separating cock (Кран тормозной магистрали) shut cuts it off too:
            // until 2026-11-18 openRTS's valve charged the pipe through a shut
            // cock (testers: shut, the pipe charged; open, Brakes.dll's own valve
            // vented it).
            const bool connected = controls_.combined != 1 && !controls_.blocked && !controls_.separated;
            if (connected) {
                demands.equalising = valve_out.equalising;
                demands.valve_395 = static_cast<int>(valve_out.handle);
                demands.valve_395_charging = charging;
                demands.valve_395_reservoir = state_.equalising;
            }
            // Its gauge shows that УР all the same: until 2026-11-18 a valve
            // cut off showed the УР the DLL kept for itself (testers: after
            // an emergency, the main reservoir pipe's cock closed, the УР
            // leapt from 0 to the DLL's 1.71).
            demands.equalising_kept = valve_out.equalising;
            demands.emergency = (connected && valve_out.emergency) || controls_.combined == 2 || dll_vent;
            demands.pipe_feed = valve_out.feed;
            demands.pipe_direct = connected && valve_out.direct;
            demands.pipe_running = demands.pipe_direct ? valve_out.running : -1.0f;
            return;
        }
        // The DLL's valve: its УР, through the cab's cocks as openRTS's valve
        // goes: until 2026-11-18 the pipe followed it with the separating
        // cock and the 367 shut (testers: a cab changed, both cocks shut, the
        // pipe charged as the handle went to II).
        if (out.engine.equalising > 0.5f) {
            if (engine) controls_ = cab_.of_cab(cab).read(ids, out.switches, controls_);
            const bool connected = controls_.combined != 1 && !controls_.blocked && !controls_.separated;
            if (connected) demands.equalising = out.engine.equalising;
            demands.equalising_kept = out.engine.equalising;
        }
    }
    [[nodiscard]] std::string_view name() const override { return "dll"; }
    // The air this car's brakes run on: RTS's where the content asks for
    // Brakes.dll (DEFBRAKE.json), or where its Brakes.dll has a device
    // openRTS does not know: that device stays Brakes.dll's and works RTS's
    // air only. On the realistic air Brakes.dll's 334 let the ЭР9П's pipe
    // leak away (testers 2026-11-24); openRTS's 334 since.
    [[nodiscard]] DllAir air_mode(const bool default_brakes) const noexcept {
        if (!air_) return DllAir::rts;
        if (default_brakes && brakes_.present) return DllAir::rts;
        if (brakes_.present && !brakes_.unknown.empty()) return DllAir::rts;
        return air_->mode;
    }
    // A saved game: openRTS's valve over the DLL (its УР, its ЭПТ demand),
    // the compressor's governor and the DLL УР last seen. The DLL's own
    // state goes with LegacyConsist::save_state.
    void save(simulation::StateWriter& out, const std::string_view prefix) const override {
        const std::string p(prefix);
        out.put(p + "valve", state_.equalising, state_.ep_target, valve_started_, compressor_, last_dll_ur_, dll_ur_known_);
        // Its DLL's compressor sound and main switch as seen (a DLL put back
        // with its compressor running sends no new code; since 2026-12-04).
        out.put(p + "dll_compressor", dll_compressor_, main_switch_seen_, dll_pumps_seen_);
        const auto& b = brakes_state_;
        out.put(p + "cab_brakes", brakes_started_, b.valve.equalising, b.valve.ep_target, b.independent, b.cylinder_needle,
                b.pipe_needle, b.sensor418_time, b.sensor418, b.last_pipe, b.started);
        out.put(p + "cab_brakes_ep_own", b.ep_own);
    }
    void restore(const simulation::StateReader& in, const std::string_view prefix) override {
        const std::string p(prefix);
        in.get(p + "valve", state_.equalising, state_.ep_target, valve_started_, compressor_, last_dll_ur_, dll_ur_known_);
        in.get(p + "dll_compressor", dll_compressor_, main_switch_seen_, dll_pumps_seen_);
        auto& b = brakes_state_;
        in.get(p + "cab_brakes", brakes_started_, b.valve.equalising, b.valve.ep_target, b.independent, b.cylinder_needle,
               b.pipe_needle, b.sensor418_time, b.sensor418, b.last_pipe, b.started);
        // BR_MODE 1: its own ЭПТ's level (since 2026-12-12; before, the line's).
        if (!in.get(p + "cab_brakes_ep_own", b.ep_own)) b.ep_own = b.valve.ep_target;
    }

private:
    // openRTS's cab brake devices (simulation/cab_brakes.hpp) on the
    // working cab's handles: they work the realistic air instead of
    // Brakes.dll's valve, its ЭПТ and its independent brake. Brakes.dll's
    // ЭПК trip (var + 32 bit 1), its direct vents and the train's DLL's
    // requests (var + 32 before its Run) reach them.
    void step_own_brakes(const double dt, const simulation::EngineInputs& inputs, simulation::EngineDemands& demands,
                         const dllhost::CarOutput& out, const formats::EngineDefinition::BrakesLibrary& ids, const std::size_t cab,
                         const bool vent, const bool epk) {
        const auto& table = cab_.of_cab(cab);
        controls_ = table.read(ids, out.switches, controls_);
        CabBrakes valve = controls_;
        // Without the cab's names for the handle's states, BR_FLIPCABS numbers them.
        if (table.valve.empty() && table.controller.empty()) valve.position = -1;
        const auto exchange = brakes_library_ >= 0 && static_cast<std::size_t>(brakes_library_) < out.aux_exchange.size()
                                  ? out.aux_exchange[static_cast<std::size_t>(brakes_library_)]
                                  : dllhost::AuxExchange{};
        auto controls = cab_brake_controls(brakes_, cab, out.switches, valve, exchange, out.engine.systems);
        // A direct vent the DLL makes opens the pipe as the emergency valves
        // do; openRTS's ЭПК its exhaust (EngineDemands::epk_vent): the ЭПТ's
        // demand gone, the air sound, either way.
        controls.emergency = controls.emergency || vent;
        controls.epk = controls.epk || epk;
        controls.wagons = wagons_;
        const auto o = outputs_.lock();
        if (o && !o->smooth_switches.empty() && controls.independent && cab < brakes_.cabs.size()) {
            // The player's own control desk holds the 254 between two steps.
            const auto id = brakes_.cabs[cab].independent;
            if (id >= 0 && static_cast<std::size_t>(id) < out.switches.size()
                && std::find(o->smooth_switches.begin(), o->smooth_switches.end(), std::pair{car_, static_cast<std::uint32_t>(id)})
                       != o->smooth_switches.end()) {
                const float frame = out.switches[static_cast<std::size_t>(id)].current_frame;
                simulation::set_independent_between(controls, brakes_.flipped ? frame : 5.0f - frame);
            }
        }
        // openRTS's САУТ braking (below): the air goes out through the
        // valve's exhaust as in V while it takes the УР down and the pipe
        // follows (testers, the 2026-11-28 event: the САУТ braked silently).
        {
            const float asked = o && car_ < o->klub_saut_service.size() ? o->klub_saut_service[car_] : 0.0f;
            controls.saut_venting = asked > 0.0f && saut_ur_ > 0.0f &&
                                    (saut_ur_ > controls.charging - asked + 0.01f || inputs.train_pipe > saut_ur_ + 0.05f);
        }
        std::vector<std::uint16_t>* sounds = nullptr;
        if (o) {
            if (o->own_air.size() <= car_) {
                o->own_air.resize(car_ + 1, 0);
                o->own_air_sounds.resize(car_ + 1);
            }
            o->own_air[car_] = 1;
            sounds = &o->own_air_sounds[car_];
        }
        if (!brakes_started_) {
            // From where the DLL's valve stood.
            brakes_state_ = {};
            brakes_state_.valve.equalising = out.engine.equalising > 0.5f ? out.engine.equalising
                                                                          : (std::min)(inputs.train_pipe, controls.charging);
            brakes_started_ = true;
            // Brakes.dll's air sounds stop (theirs are left out from now on):
            // every pair's off.
            if (sounds) {
                for (const std::uint16_t off : {std::uint16_t{125}, std::uint16_t{127}, std::uint16_t{129}, std::uint16_t{131},
                                                std::uint16_t{133}, std::uint16_t{135}, std::uint16_t{137}, std::uint16_t{123}})
                    sounds->push_back(static_cast<std::uint16_t>(brakes_.sounds_130 ? off + 3000 : off));
                sounds->push_back(static_cast<std::uint16_t>(brakes_.sounds_224 ? 3121 : 121));
            }
        }
        const simulation::CabBrakeAir air{
            .pipe = inputs.train_pipe,
            .main_reservoir = inputs.main_reservoir,
            .cylinder = inputs.cylinder,
            .independent = inputs.independent,
            .ep_chamber = inputs.ep_chamber,
            .valve_feed = inputs.valve_feed,
            .distributor_known = true,
            .sensor418_fitted = inputs.definition && simulation::sensor418_fitted(*inputs.definition),
            .distributor_channel = inputs.distributor_channel,
            .distributor_discharge = inputs.distributor_discharge,
            .other_sections_418 = inputs.other_sections_418,
            .ep_fitted = !inputs.definition || (inputs.definition->brakes.system & 2u) != 0,
            .equalising_leak = inputs.equalising_leak,
            .equalising = inputs.equalising,
            .epk_seated = inputs.epk_seated,
        };
        const auto numbers = air_->book_numbers ? simulation::CabBrakeNumbers::openrts() : simulation::CabBrakeNumbers::brakes_dll();
        const auto r = simulation::step_cab_brakes(brakes_state_, controls, air, numbers, static_cast<float>(dt));
        if (sounds) sounds->insert(sounds->end(), r.sounds.begin(), r.sounds.end());
        if (o) {
            if (o->own_gauges.size() <= car_) o->own_gauges.resize(car_ + 1);
            o->own_gauges[car_] = cab_brake_gauges(brakes_, cab, r);
        }
        demands.equalising = r.equalising;
        demands.equalising_kept = r.equalising_kept;
        demands.valve_395 = r.valve_395;
        demands.valve_395_charging = r.valve_395_charging;
        demands.valve_395_reservoir = r.valve_395_reservoir;
        demands.sensor418_off = !controls.sensor418;
        // openRTS's САУТ's service braking: the УР taken down to the charging
        // pressure less its reduction, at a service rate (0.3 atm/s), as the
        // valve's lap holds it; let go, the valve's own УР again.
        {
            const float asked = o && car_ < o->klub_saut_service.size() ? o->klub_saut_service[car_] : 0.0f;
            if (asked > 0.0f) {
                const float target = controls.charging - asked;
                if (saut_ur_ <= 0.0f) saut_ur_ = r.equalising;
                saut_ur_ = (std::max)(saut_ur_ - 0.3f * static_cast<float>(dt), target);
                if (saut_ur_ < demands.equalising) {
                    demands.equalising = saut_ur_;
                    demands.valve_395 = -1; // the САУТ's УР, not the handle's
                    brakes_state_.valve.equalising = (std::min)(brakes_state_.valve.equalising, saut_ur_);
                }
            } else {
                saut_ur_ = 0.0f;
            }
        }
        demands.emergency = r.emergency || vent;
        demands.epk_vent = r.epk || epk;
        demands.pipe_feed = r.feed;
        demands.pipe_direct = r.direct;
        demands.pipe_running = r.running;
        demands.ep_value = r.ep_value;
        demands.ep_command = r.ep_command;
        // A multiple unit (BR_MODE 1): the line's command is the devices'
        // alone, this car's own ЭПТ (its train DLL's requests too) on itself.
        if (controls.multiple_unit) {
            demands.ep_apply_own = r.ep_own_command == simulation::EpCommand::apply;
            demands.ep_hold_own = r.ep_own_command == simulation::EpCommand::hold;
        }
        demands.systems = static_cast<std::uint16_t>((demands.systems & 4u) | r.systems);
        demands.independent_brake = r.independent_brake;
        // The train's DLL's own release requests (Engine::EngineFlags 1, 2:
        // the ЭП20's "Отпуск тормозов" button) beside the devices': until
        // 2026-11-21 the devices' replaced them (the testers: the button did
        // nothing on openRTS's brakes).
        const bool dll_release = (out.engine.engine_flags & 1u) != 0;
        demands.release_train_brake = r.release_train_brake || dll_release;
        demands.release_independent_brake = (out.engine.engine_flags & 2u) != 0;
        demands.cab_brakes = r;
        // For its other sections (Outputs::section_brake).
        if (o) {
            if (o->section_brake.size() <= car_) o->section_brake.resize(car_ + 1);
            o->section_brake[car_] = controls.multiple_unit ? LegacyConsist::Outputs::SectionBrake{}
                                                            : LegacyConsist::Outputs::SectionBrake{true, r.independent_brake,
                                                                                                   r.release_train_brake || dll_release};
        }
    }

    std::weak_ptr<const LegacyConsist::Outputs> outputs_;
    std::size_t car_;
    std::shared_ptr<const DllAirSetting> air_;
    BrakeCabControls cab_;
    CabBrakes controls_;
    simulation::ValveState state_;
    bool valve_started_ = false;
    std::size_t last_cab_ = 0; // the working cab at the last step
    bool compressor_ = false;
    bool dll_compressor_ = false; // its DLL's compressor sound on (12, not yet 13)
    bool horn_ = false;           // its DLL's horn sounding (8, not yet 9)
    bool whistle_ = false;        // its DLL's whistle sounding (10, not yet 11)
    bool main_switch_seen_ = false; // its DLL has set its main switch on (ElectricEngine::MainSwitch)
    bool dll_pumps_seen_ = false;   // its DLL has charged its main reservoir itself (MainResRate > 0)
    float fed_time_ = 0.0f;         // s its main switch and line have fed it
    float air_trace_time_ = 0.0f;  // OPENRTS_AIR_TRACE: since the last line
    LegacyConsist::CompressorCodes compressor_codes_; // its scripts' compressor loop codes
    float last_dll_ur_{};      // the DLL's УР at the last step
    bool dll_ur_known_ = false;
    BrakesParameters brakes_;      // its Brakes.dll's (own_brakes)
    int brakes_library_ = -1;      // that library in the host
    std::uint32_t wagons_ = 0;     // its train's wagons, not engines (RTSGetInteger 2: the ТМ needle)
    simulation::CabBrakeState brakes_state_;
    float saut_ur_ = 0.0f; // the УР openRTS's САУТ has taken down to (0: none)
    bool brakes_started_ = false;
    double trace_clock_ = 0.0;
    bool trace_vent_ = false; // the vent the trace last printed
};

} // namespace

void apply_engine_output(const EngineOutput& out, simulation::EngineDemands& demands) {
    demands.force = out.force;
    demands.brake_force = out.brake_force;
    demands.train_pipe_rate = out.train_pipe_rate;
    demands.independent_brake = out.independent_brake;
    demands.main_reservoir_rate = out.main_reservoir_rate;
    demands.charging_rate = out.charging_rate;
    demands.ep_value = out.ep_value;
    demands.handbrake = out.handbrake_percent;
    demands.sets_handbrake = true; // RTS: HandbrakeValue = HandbrakePercent / 100, negative 0
    demands.systems = out.systems;
    demands.release_train_brake = (out.engine_flags & 1) != 0;
    demands.release_independent_brake = (out.engine_flags & 2) != 0;
    demands.sanding = out.sanding != 0;
    demands.engine_force_count = out.engine_force_count;
    demands.engine_forces = out.engine_forces;
    // RTS 0x503CE4: the line current comes from ElectricEngine::PowerConsuming.
    demands.power = out.power_consuming;
    // RTS 0x424488: a diesel's FuelAmount -= FuelConsuming * dt.
    demands.fuel_rate = out.fuel_consuming > 0.0f ? out.fuel_consuming : 0.0f;
}

bool compressor_sound_file(std::string_view file) {
    std::string name(file);
    for (auto& ch : name) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    if (const auto slash = name.find_last_of("/\\"); slash != std::string::npos) name.erase(0, slash + 1);
    if (name.find("kompr") != std::string::npos || name.find("compr") != std::string::npos || name.find("компр") != std::string::npos)
        return true;
    if (name.size() >= 3 && name.compare(0, 2, "mk") == 0 && (name[2] == '.' || name[2] == '_' || std::isdigit(static_cast<unsigned char>(name[2]))))
        return true;
    // A word of its name (letters and digits between other characters) MK,
    // komp or comp, a number after it or not: mdd_CHS2_MK.wav,
    // mdd_CHS2_x-MK.wav, chs2t_komp.wav, tsrsound_chs4-x_komp2.wav,
    // comp.wav (testers 2026-12-05: the ЧС2's mdd_CHS2_MK.wav was taken for
    // no compressor's, so openRTS ran one by the .eng's governor, silent,
    // with the pantograph up and the compressor switch off).
    if (const auto dot = name.find_last_of('.'); dot != std::string::npos) name.erase(dot);
    const auto alnum = [](const char ch) { return std::isalnum(static_cast<unsigned char>(ch)) != 0; };
    for (std::size_t i = 0; i < name.size();) {
        if (!alnum(name[i])) {
            ++i;
            continue;
        }
        std::size_t end = i;
        while (end < name.size() && alnum(name[end])) ++end;
        const std::string_view word(name.data() + i, end - i);
        for (const std::string_view stem : {"mk", "komp", "comp"}) {
            if (word.size() < stem.size() || word.substr(0, stem.size()) != stem) continue;
            const auto rest = word.substr(stem.size());
            if (std::all_of(rest.begin(), rest.end(), [](const char ch) { return std::isdigit(static_cast<unsigned char>(ch)) != 0; }))
                return true;
        }
        // Or the compressor's make with its number: КТ-6, КТ-7, ПК-3,5
        // (x-vl10-kt6.wav, r_pk35.wav; testers 2026-12-09: the ВЛ10У's
        // main reservoir charged as soon as the pantograph rose, its
        // compressors off, until they had once been on).
        for (const std::string_view stem : {"kt", "pk"}) {
            if (word.size() <= stem.size() || word.substr(0, stem.size()) != stem) continue;
            const auto rest = word.substr(stem.size());
            if (std::all_of(rest.begin(), rest.end(), [](const char ch) { return std::isdigit(static_cast<unsigned char>(ch)) != 0; }))
                return true;
        }
        i = end;
    }
    return false;
}

namespace {

// The discrete codes a script starts and stops a compressor's loop by.
LegacyConsist::CompressorCodes compressor_codes(const formats::SoundScript& script) {
    using Kind = formats::SoundActionKind;
    LegacyConsist::CompressorCodes out;
    for (const auto& group : script.groups)
        for (const auto& stream : group.streams) {
            bool compressor = false;
            for (const auto& trigger : stream.triggers)
                for (const auto& action : trigger.actions)
                    if (action.kind == Kind::start_loop || action.kind == Kind::start_loop_release)
                        for (const auto& file : action.files) compressor = compressor || compressor_sound_file(file.name);
            if (!compressor) continue;
            // A trigger that starts the loop is an on code; one that leaves
            // it or halts the stream (TriggerActions ( HaltPlayback ( )
            // PlayOneShot ( …compr_end… ) ), the ЭП2К's 111: testers
            // 2026-12-07, its off code not known, openRTS's compressor ran
            // on from its DLL's 110 at the start, silent, to 10.5 atm) an
            // off code.
            for (const auto& trigger : stream.triggers) {
                if (trigger.kind != formats::SoundTriggerKind::discrete) continue;
                bool starts = false;
                bool stops = false;
                for (const auto& action : trigger.actions) {
                    starts = starts || action.kind == Kind::start_loop || action.kind == Kind::start_loop_release;
                    stops = stops || action.kind == Kind::release_loop_release || action.kind == Kind::release_loop_release_with_jump ||
                            action.kind == Kind::halt_playback;
                }
                if (!starts && !stops) continue;
                auto& codes = starts ? out.on : out.off;
                if (std::find(codes.begin(), codes.end(), trigger.code) == codes.end()) codes.push_back(trigger.code);
            }
        }
    return out;
}

// The sound scripts' tables for the host (SoundTableSpec): NamedTriggersTable
// and the On codes of the trigger pairs of the group the player's train
// plays (group 7, else the first). One per file.
struct SoundTables {
    std::vector<SoundTableSpec>& out;
    std::map<std::string, std::int32_t>& by_path; // kept by the consist across couplings
    std::map<std::string, LegacyConsist::CompressorCodes>& compressors; // the scripts' compressor codes, by path
    std::int32_t base = 0;                        // tables the host has already

    // `codes`: the script's compressor codes added to it.
    std::int32_t add(const core::Vfs& vfs, const std::vector<std::optional<core::VirtualPath>>& candidates,
                     LegacyConsist::CompressorCodes* codes = nullptr) {
        const auto merge = [codes](const LegacyConsist::CompressorCodes& found) {
            if (!codes) return;
            for (const auto c : found.on)
                if (std::find(codes->on.begin(), codes->on.end(), c) == codes->on.end()) codes->on.push_back(c);
            for (const auto c : found.off)
                if (std::find(codes->off.begin(), codes->off.end(), c) == codes->off.end()) codes->off.push_back(c);
        };
        for (const auto& path : candidates) {
            if (!path || !vfs.exists(*path)) continue;
            const std::string key(path->str());
            if (const auto it = by_path.find(key); it != by_path.end()) {
                if (const auto found = compressors.find(key); found != compressors.end()) merge(found->second);
                return it->second;
            }
            const auto script = formats::load_sound_script(vfs, *path);
            if (script.ok()) {
                compressors[key] = compressor_codes(script);
                merge(compressors[key]);
            }
            SoundTableSpec t;
            if (script.ok()) {
                for (const auto& [name, code] : script.named_triggers) {
                    t.names.push_back(u16(name));
                    t.codes.push_back(static_cast<std::uint16_t>(code));
                }
                if (const auto* group = script.select_group(formats::SoundOwner::player_train)) {
                    for (const auto& pair : group->trigger_pairs) {
                        std::vector<std::uint16_t> on;
                        for (const auto c : pair.on) on.push_back(static_cast<std::uint16_t>(c));
                        t.pair_on.push_back(std::move(on));
                    }
                }
            }
            if (t.names.empty() && t.pair_on.empty()) return by_path[key] = -1;
            out.push_back(std::move(t));
            return by_path[key] = base + static_cast<std::int32_t>(out.size() - 1);
        }
        return -1;
    }
};

struct BuiltCar {
    CarSpec spec;
    formats::CabDescription cab;
    LegacyConsist::CompressorCodes compressor; // its scripts' compressor codes
    bool dll = false;
    bool stubbed = false; // its Brakes.dll not loaded (AuxLibrarySpec::stub)
    std::vector<std::int16_t> aux_index; // each AuxLibrary of the .eng as the host numbers them, -1 missing
};

std::optional<core::VirtualPath> in(const core::VirtualPath& folder, const std::string& file) {
    if (file.empty()) return std::nullopt;
    return folder.resolve(file);
}

// RTS's TrackItem and its kind's fields (0x482680) from the TDB item.
TrackItemSpec item_spec(const formats::TrackItem& item, const float route_speed_limit, const bool without_tolerance) {
    using formats::TrackItemKind;
    TrackItemSpec s;
    s.id = item.id;
    switch (item.kind) {
    case TrackItemKind::signal: s.type = 1; break;
    case TrackItemKind::speed_post: s.type = 2; break;
    case TrackItemKind::platform: s.type = 3; break;
    case TrackItemKind::siding: s.type = 4; break;
    case TrackItemKind::level_crossing: s.type = 5; break;
    case TrackItemKind::crossover: s.type = 6; break;
    case TrackItemKind::pickup: s.type = 7; break;
    case TrackItemKind::car_spawner: s.type = 8; break;
    default: s.type = 0; break;
    }
    s.node_offset = item.distance;
    s.data_flags = item.data_flags;
    // RTS axes: x negated.
    if (item.has_pdata) {
        s.pdata[0] = -item.pdata[0];
        s.pdata[1] = item.pdata[1];
        s.ptile[0] = static_cast<std::int16_t>(item.pdata_tile[0]);
        s.ptile[1] = static_cast<std::int16_t>(item.pdata_tile[1]);
    }
    if (item.has_rdata) {
        s.rdata[0] = -item.rdata[0];
        s.rdata[1] = item.rdata[1];
        s.rdata[2] = item.rdata[2];
        s.rtile[0] = static_cast<std::int16_t>(item.rdata_tile[0]);
        s.rtile[1] = static_cast<std::int16_t>(item.rdata_tile[1]);
    }
    switch (s.type) {
    case 2: {
        // SpeedpostTrItemData as 0x482680 reads it: flags; with flag 2 the
        // limit (flag 1: the route's, as it is) and with 0x10 a number;
        // without it a speed with flag 8, then the post's number (KM); the
        // sign's rotation (Off) last. km/h, mph with 0x100, to m/s unless
        // flag 1.
        const auto& v = item.speed_post_data;
        std::size_t i = 0;
        const auto next = [&] { return i < v.size() ? v[i++] : 0.0f; };
        const auto flags = static_cast<std::uint32_t>(static_cast<std::int32_t>(next()));
        s.flags = flags;
        if (flags & 2u) {
            s.value = (flags & 1u) ? route_speed_limit : next();
            if (flags & 0x10u) s.number = static_cast<std::int32_t>(next());
        } else {
            if (flags & 8u) s.value = next();
            s.km = next();
        }
        s.off = next();
        s.value = std::abs(s.value);
        if (!(flags & 1u)) {
            s.value *= (flags & 0x100u) ? 0.4469444444f : 1.0f / 3.6f;
            // The order's limit, as openRTS's own (the КЛУБ's map, testers).
            if (without_tolerance) s.value = simulation::without_tolerance(s.value);
        }
        break;
    }
    case 3:
        s.flags = item.item_flags;
        s.link = item.linked;
        s.name = u16(item.name);
        s.station = u16(item.station);
        s.min_wait = item.min_wait;
        s.passengers = item.passengers;
        break;
    case 4:
        s.flags = item.item_flags;
        s.link = item.linked;
        s.name = u16(item.name);
        break;
    case 6:
        s.link = item.crossover[0];
        s.section = item.crossover[1];
        break;
    case 7:
        s.value = item.pickup_amount;
        s.flags = item.pickup_flags;
        break;
    default:
        break;
    }
    return s;
}

// What the host needs of one car (CarSpec), with its cab and whether a DLL
// runs it. `tables` collects the sound scripts' tables.
// Every part of Brakes.dll this engine uses is openRTS's: its brakes
// understood, a КЛУБ openRTS takes, no speed recorder (its ALSN delay and
// the КПД-3, УКБМ, МУ blocks are Brakes.dll's).
bool brakes_dll_all_ours(const formats::EngineDefinition& e) { return brakes_dll_kept_reason(e).empty(); }

bool is_brakes_module(const std::string& module) {
    const auto m = core::fold_case(module);
    return m == "brakes.dll" || (m.size() > 11 && (m.ends_with("/brakes.dll") || m.ends_with("\\brakes.dll")));
}

// RTSConnector.dll: a link from the cab to an outside program (a radio and
// screens) that never came out. It only opens a TCP server and prints its
// state ("[MDD RTS Environment] ..."); the game needs nothing from it, so
// it is never loaded (its car's other libraries read its stack, kept).
bool is_connector_module(const std::string& module) {
    const auto m = core::fold_case(module);
    for (const char* name : {"rtsconnector.dll", "rtsconnector_64.dll"}) {
        const std::string n = name;
        if (m == n || (m.size() > n.size() && m.ends_with(n) && (m[m.size() - n.size() - 1] == '/' || m[m.size() - n.size() - 1] == '\\')))
            return true;
    }
    return false;
}

// An AnimNode as RTS gives it to the DLL (dllhost::AnimSpec).
dllhost::AnimSpec anim_spec(const formats::CabAnimation& a) {
    std::string flags = a.flags;
    for (auto& c : flags) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    std::uint32_t bits = 0;
    if (flags.find("continuous") != std::string::npos) bits |= 2u;
    if (flags.find("loop") != std::string::npos) bits |= 4u;
    return {.key_frames = a.key_frames, .time = a.anim_time, .flags = bits};
}

BuiltCar build_spec(const core::Vfs& vfs, const std::filesystem::path& cache_root, const LegacyCar& car,
                    const core::VirtualPath* route, SoundTables& tables, std::string& problems, const bool without_brakes_dll,
                    const bool own_savpe) {
    BuiltCar out;
    CarSpec& spec = out.spec;
    spec.uid = car.uid;
    spec.key = car.key;
    if (!car.definition) return out;
    const auto global_sound = core::VirtualPath::parse("SOUND");
    const auto& d = *car.definition;
    spec.mass = d.mass;
    spec.name = u16(d.name);
    // The exterior and cab scripts, looked up as the viewer does
    // (TrainView::update_sound / update_cab_sound).
    const auto folder = car.file.parent();
    const auto sound_folder = folder.resolve("SOUND");
    if (!d.sound.empty())
        spec.sound_ext = tables.add(vfs, {sound_folder ? in(*sound_folder, d.sound) : std::nullopt,
                                          global_sound ? in(*global_sound, d.sound) : std::nullopt},
                                    &out.compressor);
    if (!d.cab_sound.empty())
        spec.sound_cab = tables.add(vfs, {sound_folder ? in(*sound_folder, d.cab_sound) : std::nullopt, in(folder, d.cab_sound),
                                          global_sound ? in(*global_sound, d.cab_sound) : std::nullopt},
                                    &out.compressor);
    if (d.engine) {
        const auto& e = *d.engine;
        spec.kind = e.kind == formats::EngineKind::electric ? car_electric
                  : e.kind == formats::EngineKind::diesel   ? car_diesel
                                                            : car_wagon;
        spec.series = u16(e.series);
        spec.lib_param = e.library_param;
        spec.stack_size = e.variable_stack;
        spec.num_engines = e.num_engines;
        spec.num_axles = e.num_axles;
        spec.parameters = parameters(e.parameters);
        if (!e.library_module.empty() && spec.kind != car_wagon) {
            // A 64-bit build alone (name_64.dll) runs too, on the 64-bit host
            // (fit_car).
            auto path = find_module(vfs, cache_root, car.file, e.library_module);
            if (!path) path = find_module64(vfs, cache_root, car.file, e.library_module);
            if (path) {
                spec.module = absolute_text(*path);
                out.dll = true;
            } else {
                problems += "DLL not found: " + e.library_module + " (" + d.name + ")\n";
            }
        }
        for (const auto& a : e.aux_libraries) {
            AuxLibrarySpec aux;
            aux.name = u16(a.name);
            aux.stack_size = a.variable_stack;
            aux.parameters = parameters(a.parameters);
            aux.has_sound = !a.sound.empty();
            if (aux.has_sound) {
                // TrainView::update_aux_sounds: the route's SOUND first
                // for ROUTEFORWAGON, then next to the .eng.
                std::optional<core::VirtualPath> route_file;
                if (route && a.sound_type == formats::AuxSoundType::route_for_wagon)
                    if (const auto f = route->resolve("SOUND")) route_file = in(*f, a.sound);
                aux.sound_table = tables.add(vfs, {route_file, in(folder, a.sound)});
            }
            for (const auto& [fn, order] : a.calls)
                if (const auto ev = aux_event(fn)) aux.calls.push_back({ev, static_cast<std::int16_t>(order)});
            if (without_brakes_dll && is_brakes_module(a.module) && brakes_dll_all_ours(e)) {
                aux.stub = true;
                out.stubbed = true;
            }
            // openRTS's САВПЭ speaks in its place (TrainView's SavpeVoice);
            // a Usavp.dll that runs no САВПЭ (another cab's devices alone) is kept.
            if (own_savpe && LegacyConsist::is_savpe_library(a)) aux.stub = true;
            if (is_connector_module(a.module)) aux.stub = true;
            auto path = find_module(vfs, cache_root, car.file, a.module);
            if (!path) path = find_module64(vfs, cache_root, car.file, a.module);
            if (path) {
                aux.module = absolute_text(*path);
                out.aux_index.push_back(static_cast<std::int16_t>(spec.aux.size()));
                spec.aux.push_back(std::move(aux));
            } else {
                out.aux_index.push_back(-1);
                problems += "aux library not found: " + a.module + " (" + d.name + ")\n";
            }
        }
        // The cab: the .sd of the EngExtended Cabin shape (through a
        // .repaint file when the cab is a repaint of another one).
        if (!e.cabin.empty()) {
            std::optional<core::VirtualPath> sd;
            const auto cabin = car.file.parent().resolve(e.cabin);
            if (cabin) sd = shape_description(vfs, *cabin);
            if (sd) {
                {
                    auto cab = formats::load_cab_description(vfs, *sd);
                    if (cab.ok()) {
                        CabSpec& c = spec.cab;
                        c.present = true;
                        for (const auto& s : cab.switches) {
                            SwitchSpec ss;
                            ss.id = s.id;
                            ss.num_states = s.num_states;
                            ss.initial_state = s.initial_state;
                            ss.fixed_state = s.fixed_state;
                            ss.flags = s.flags;
                            ss.anim_time = s.anim_time;
                            ss.name = u16(s.name);
                            ss.precision[0] = s.precision[0];
                            ss.precision[1] = s.precision[1];
                            switch_key_bytes(s.keys, ss.keys);
                            ss.parent = static_cast<std::int16_t>(s.parent);
                            c.switches.push_back(std::move(ss));
                        }
                        add_shortcuts(vfs, *cabin, cab, c.switches);
                        for (const auto& dsp : cab.displays) {
                            DisplaySpec ds;
                            ds.id = dsp.id;
                            std::copy(dsp.range.begin(), dsp.range.end(), ds.range);
                            ds.granularity = dsp.granularity;
                            ds.flags = dsp.flags;
                            ds.name = u16(dsp.name);
                            ds.initial_state = dsp.initial_state;
                            if (dsp.screen.present) {
                                const auto& screen = dsp.screen;
                                ds.has_screen = true;
                                for (int k = 0; k < 3; ++k) {
                                    ds.corners[k] = screen.top_left[k];
                                    ds.corners[3 + k] = screen.top_right[k];
                                    ds.corners[6 + k] = screen.bottom_right[k];
                                }
                                ds.reference_screen = screen.reference_screen;
                                for (const auto& o : screen.objects) ds.screen.push_back(screen_object_spec(o));
                            }
                            c.displays.push_back(std::move(ds));
                        }
                        c.internal_lights = static_cast<std::uint32_t>(cab.lights.size());
                        c.tex_changes = static_cast<std::uint32_t>(cab.texture_changes.size());
                        c.doors = cab.interior_doors;
                        for (const auto& door : cab.doors) {
                            c.door_names.push_back(u16(door.name));
                            c.door_groups.push_back(door.global_id);
                            c.door_can_open.push_back(door.can_be_opened ? 1 : 0);
                        }
                        for (const auto& window : cab.windows) {
                            c.window_names.push_back(u16(window.name));
                            c.window_can_open.push_back(window.can_open ? 1 : 0);
                            dllhost::WindowSpec spec{.radius = window.radius, .anim_time = window.anim_time,
                                                     .sound_closed = window.sound_closed, .sound_open = window.sound_open,
                                                     .parent = static_cast<std::int16_t>(window.parent),
                                                     .opened = static_cast<std::uint8_t>(window.opened ? 1 : 0)};
                            for (std::size_t a = 0; a < 3; ++a) {
                                spec.position[a] = window.position[a];
                                spec.head_out[a] = window.head_out[a];
                            }
                            spec.sms_triggers[0] = window.sms_triggers[0];
                            spec.sms_triggers[1] = window.sms_triggers[1];
                            c.window_specs.push_back(spec);
                        }
                        c.signal_lights = static_cast<std::uint32_t>(cab.signalization.lights.size());
                        c.signal_aspects = static_cast<std::uint32_t>(cab.signalization.aspects.size());
                        c.signal_scripted = cab.signalization.scripted;
                        c.switch_count = cab.switch_count;
                        for (const auto& lamp : cab.lights) {
                            c.internal_light_groups.push_back(lamp.global_id);
                            dllhost::LampSpec spec{.colour = lamp.colour, .spot_exponent = lamp.spot_exponent};
                            for (std::size_t a = 0; a < 3; ++a) {
                                spec.position[a] = lamp.position[a];
                                spec.points_to[a] = lamp.points_to[a];
                            }
                            spec.radius[0] = lamp.radius[0];
                            spec.radius[1] = lamp.radius[1];
                            c.internal_light_specs.push_back(spec);
                        }
                        for (const auto& change : cab.texture_changes) {
                            c.tex_change_images.push_back(change.texture);
                            c.tex_change_groups.push_back(change.values[1]);
                        }
                        c.display_count = cab.display_count;
                        for (const auto& a : cab.animations) {
                            c.animations.push_back(u16(a.name));
                            c.animation_specs.push_back(anim_spec(a));
                        }
                        out.cab = std::move(cab);
                    } else {
                        problems += "cab " + std::string(sd->str()) + ": " + cab.error + "\n";
                    }
                }
            }
        }
    }
    // Exterior lights by LightID: a DLL switches them (SwitchLight).
    spec.lights = static_cast<std::uint32_t>(d.lights.size());
    for (const auto& light : d.lights) {
        dllhost::LightSpec l;
        l.type = light.type;
        l.fade_in = light.fade_in;
        l.fade_out = light.fade_out;
        l.spot_exponent = light.spot_exponent;
        if (!light.states.empty()) {
            const auto& s = light.states.front();
            l.colour = s.colour;
            l.radius = s.radius;
            for (int k = 0; k < 3; ++k) l.position[k] = s.position[k];
        }
        spec.light_specs.push_back(l);
    }
    // The car's own shape: free animations and doors a DLL looks up by name.
    if (!d.shape.empty()) {
        if (const auto shape = car.file.parent().resolve(d.shape)) {
            const auto ext = formats::load_exterior_details(vfs, shape_description(vfs, *shape));
            for (const auto& a : ext.animations) {
                spec.animations.push_back(u16(a.name));
                spec.animation_specs.push_back(anim_spec(a));
            }
            spec.doors = static_cast<std::uint32_t>(ext.doors.size());
            for (const auto& door : ext.door_details) {
                spec.door_times.push_back(door.anim_time);
                spec.door_groups.push_back(door.global_id);
            }
        }
    }
    return out;
}

// A car's DLLs for the host of `bits64`: on the 64-bit one the 64-bit
// builds (find_module64) in place of the 32-bit ones; an aux library with
// none not loaded (stubbed, told in `notes`), Brakes.dll only where all of
// it is openRTS's. On the 32-bit one 32-bit DLLs only. False, `why` set,
// when a DLL the car cannot go without has no build for that host.
bool fit_car(const core::Vfs& vfs, const std::filesystem::path& cache_root, const LegacyCar& car, BuiltCar& built,
             const bool bits64, std::string& why, std::string* notes = nullptr) {
    if (!built.dll || !car.definition || !car.definition->engine) return true;
    const auto& e = *car.definition->engine;
    const auto wanted = bits64 ? machine_x64 : machine_x86;
    const auto fits = [&](const std::u16string& path) { return pe_machine(std::filesystem::path(path)) == wanted; };
    if (!fits(built.spec.module)) {
        const auto other = bits64 ? find_module64(vfs, cache_root, car.file, e.library_module) : std::nullopt;
        if (!other) {
            why = e.library_module;
            return false;
        }
        built.spec.module = absolute_text(*other);
    }
    for (std::size_t k = 0; k < e.aux_libraries.size() && k < built.aux_index.size(); ++k) {
        if (built.aux_index[k] < 0) continue;
        auto& aux = built.spec.aux[static_cast<std::size_t>(built.aux_index[k])];
        if (aux.stub || fits(aux.module)) continue;
        if (bits64) {
            if (const auto other = find_module64(vfs, cache_root, car.file, e.aux_libraries[k].module)) {
                aux.module = absolute_text(*other);
                continue;
            }
            if (!is_brakes_module(e.aux_libraries[k].module)) {
                aux.stub = true;
                if (notes)
                    *notes += ui::trf("%s: %s has no 64-bit build and is not loaded", car.definition->name.c_str(),
                                      e.aux_libraries[k].module.c_str()) +
                              "\n";
                continue;
            }
            if (brakes_dll_all_ours(e)) {
                aux.stub = true;
                built.stubbed = true;
                continue;
            }
        }
        why = e.aux_libraries[k].module;
        return false;
    }
    return true;
}

} // namespace

std::filesystem::path dll_working_folder(const core::Vfs& vfs, const std::filesystem::path& rts_root) {
    std::error_code ec;
    for (const auto& source : vfs.sources()) {
        if (source.layer != core::VfsLayer::folder || source.archive || source.mount_point.key() != "trains") continue;
        const auto trains = std::filesystem::absolute(source.location, ec);
        const auto root = trains.parent_path();
        const auto program = rts_root.empty() ? rts_root : std::filesystem::absolute(rts_root, ec);
        for (const auto& folder : {program, root / "RTS", trains}) {
            if (!folder.empty() && std::filesystem::is_directory(folder, ec)
                && std::filesystem::equivalent(folder.parent_path(), root, ec))
                return folder;
        }
    }
    return {};
}

std::unique_ptr<LegacyConsist> LegacyConsist::create(const core::Vfs& vfs, const std::filesystem::path& cache_root,
                                                     std::vector<LegacyCar> cars,
                                                     const std::filesystem::path& rts_root, std::string* error,
                                                     const std::filesystem::path& host_executable,
                                                     const core::VirtualPath* route) {
    std::unique_ptr<LegacyConsist> consist(new LegacyConsist());
    const bool without_brakes_dll_next = without_brakes_dll_choice.load();
    consist->without_brakes_dll_ = without_brakes_dll_next;
    // openRTS's САВПЭ in place of Usavp.dll, unless a car's Usavp.dll also
    // runs other devices: its ИТП (testers 2026-12-15: v0.74.0 left the
    // ЭД4М's ИТП dark) or its roller route board (PMU_*; testers
    // 2026-12-24: the ЭР9П's rollers did not turn, its Usavp.dll not
    // loaded). A consist with no САВПЭ (has_savpe: a Usavp.dll for other devices
    // alone, or none) has neither: its Usavp.dll runs as installed and
    // openRTS's САВПЭ is off (testers 2026-12-24: its welcome at the start
    // in a cab without a САВПЭ).
    const bool fitted = std::any_of(cars.begin(), cars.end(), [](const LegacyCar& c) {
        return c.definition && c.definition->engine && has_savpe(*c.definition->engine);
    });
    consist->savpe_stubbed_ = own_savpe_choice.load() && fitted && std::none_of(cars.begin(), cars.end(), [](const LegacyCar& c) {
        return c.definition && c.definition->engine && savpe_runs_other_devices(*c.definition->engine);
    });
    // Kept for those, openRTS's САВПЭ still works beside it (testers
    // 2026-12-17: the installed one under openRTS shows no distance and
    // announces nothing).
    consist->savpe_beside_ = own_savpe_choice.load() && fitted && !consist->savpe_stubbed_;
    SetupRequest setup;
    setup.rts_root = absolute_text(rts_root);
    setup.train_type = 1;
    bool any = false;
    std::string problems;
    SoundTables tables{setup.sound_tables, consist->sound_paths_, consist->compressor_paths_, 0};
    consist->cabs_.resize(cars.size());
    consist->dll_.assign(cars.size(), false);
    consist->aux_index_.resize(cars.size());
    std::vector<BuiltCar> builts;
    builts.reserve(cars.size());
    for (std::size_t i = 0; i < cars.size(); ++i)
        builts.push_back(build_spec(vfs, cache_root, cars[i], route, tables, problems, without_brakes_dll_next, consist->savpe_stubbed_));
    // One host for the consist: the 64-bit one when every DLL car has 64-bit
    // builds and the player prefers them or some car has nothing else.
    bool all32 = true, all64 = true;
    for (std::size_t i = 0; i < cars.size(); ++i) {
        std::string unused;
        auto as32 = builts[i];
        auto as64 = builts[i];
        all32 = fit_car(vfs, cache_root, cars[i], as32, false, unused) && all32;
        all64 = fit_car(vfs, cache_root, cars[i], as64, true, unused) && all64;
    }
    const bool bits64 = all64 && (prefer_64bit_dlls_choice.load() || !all32);
    consist->bits64_ = bits64;
    for (std::size_t i = 0; i < cars.size(); ++i) {
        auto& built = builts[i];
        std::string why;
        if (!fit_car(vfs, cache_root, cars[i], built, bits64, why, &problems)) {
            const char* name = cars[i].definition->name.c_str();
            problems += (bits64 ? ui::trf("%s: no 64-bit build of %s; the car runs without its DLL", name, why.c_str())
                                : ui::trf("%s: no 32-bit build of %s; the car runs without its DLL", name, why.c_str())) +
                        "\n";
            built.dll = false;
            built.spec.module.clear();
        }
        if (built.stubbed && bits64 && !without_brakes_dll_next) consist->forced_stub_.insert(cars[i].key);
    }
    for (std::size_t i = 0; i < cars.size(); ++i) {
        auto& built = builts[i];
        if (cars[i].key) consist->compressor_codes_[cars[i].key] = built.compressor;
        if (!built.compressor.on.empty()) {
            std::string on, off;
            for (const auto c : built.compressor.on) on += ' ' + std::to_string(c);
            for (const auto c : built.compressor.off) off += ' ' + std::to_string(c);
            std::cout << ui::trf("legacy: car %zu: its compressor's sound codes, on%s, off%s", i + 1, on.c_str(), off.c_str()) << std::endl;
        }
        consist->cabs_[i] = std::move(built.cab);
        consist->dll_[i] = built.dll;
        if (built.dll) any = true;
        consist->aux_index_[i] = std::move(built.aux_index);
        setup.cars.push_back(std::move(built.spec));
    }
    consist->sound_count_ = static_cast<std::int32_t>(setup.sound_tables.size());
    consist->train_first_ = {0, cars.size()};
    consist->cache_root_ = cache_root;
    consist->station_names_ = load_klub_station_names(vfs);
    if (route) consist->route_ = *route;
    if (!any) {
        if (error) *error = problems.empty() ? "no DLL in the consist" : problems;
        return nullptr;
    }
    std::string why;
    consist->host_ = LegacyHost::start(&why, host_executable.empty() ? LegacyHost::default_executable(bits64) : host_executable,
                                       dll_working_folder(vfs, rts_root));
    if (!consist->host_) {
        if (error) *error = why;
        return nullptr;
    }
    if (!consist->host_->setup(setup, consist->modules_)) {
        if (error) *error = "dllhost setup: " + consist->host_->error() + "\n" + consist->host_->take_messages();
        return nullptr;
    }
    consist->messages_ = problems + consist->host_->take_messages();
    if (bits64) consist->messages_ += std::string(ui::tr("The consist's DLLs run in their 64-bit builds.")) + "\n";
    consist->cars_ = std::move(cars);
    consist->refresh_stubbed();
    return consist;
}

LegacyConsist::~LegacyConsist() {
    outputs_->valid = false;
    outputs_->cars.clear();
}

std::vector<CarInput> LegacyConsist::inputs(const std::vector<const simulation::Train*>& trains,
                                            const LegacyWorld* world) const {
    std::vector<CarInput> out(cars_.size());
    for (std::size_t t = 0; t < trains.size() && t < this->trains(); ++t) {
    if (!trains[t]) continue;
    const auto& cars = trains[t]->cars();
    const std::size_t n = (std::min)(cars.size(), train_first_[t + 1] - train_first_[t]);
    for (std::size_t i = 0; i < n; ++i) {
        const auto& c = cars[i];
        CarInput& in = out[train_first_[t] + i];
        std::uint32_t flags = c.flipped ? 1u : 0u;
        flags |= static_cast<std::uint32_t>(c.pipe_ends) << 8;
        // Byte 3, WagonData::Cables: SMECable 0x10000 front / 0x20000 rear,
        // HVBus 0x40000 / 0x80000 (CarState::cables, the car menu's); byte 4
        // bits 1, 2: the bogies fastened (brake shoes).
        flags |= static_cast<std::uint32_t>(c.cables & 0x0Fu) << 16;
        flags |= static_cast<std::uint32_t>(c.chocks & 0x03u) << 24;
        in.flags = flags;
        in.coupling = c.coupler_open;
        in.mass = c.definition ? c.definition->mass : 0.0f;
        in.velocity = c.velocity;
        in.acceleration = c.acceleration;
        in.resistance = c.resistance;
        in.slope = c.grade;
        in.zord = c.offset;
        // The player's train's coordinate on each engine (RTS 0x50B690).
        if (t == 0 && world && world->milepost.known && c.definition && c.definition->engine)
            in.current_milepost = simulation::car_milepost(world->milepost, c.offset);
        in.brake_force = c.brake_force;
        in.brake_cylinder = c.cylinder;
        in.independent = c.independent;
        // openRTS's cab brake devices in place of Brakes.dll's: a multiple
        // unit's car (its Brakes.dll in BR_MODE 1) has its ЭПТ pressure in
        // its independent brake under RTS, its train brake's cylinder the
        // air's alone; openRTS's ЭПТ fills that one cylinder. The train DLL
        // is shown them as RTS has them: the ЭПТ's part as the independent
        // brake, the rest as the cylinder. The ЭП2Д's parking brake (АСТ)
        // goes on with the cylinder at the auxiliary reservoir (a full
        // service) and off with the independent over 3.5 atm and the
        // cylinder under it (a full service with the ЭПТ); it never let off
        // (testers). That part is the car's own ЭВР's (CarState::ep_pressure),
        // as under RTS each car's EP pressure is its own: until 2026-12-12
        // the line's level, the same on every car, and an ЭП2Д's motor cars
        // were shown the ЭПТ its head car asked for its trailer cars and
        // dropped their electric brake (testers).
        if (air_ && air_->own_brakes && c.ep_pressure > 0.0f && c.definition && c.definition->engine) {
            const void* key = &*c.definition->engine;
            auto found = multiple_unit_.find(key);
            if (found == multiple_unit_.end()) found = multiple_unit_.emplace(key, brakes_parameters(*c.definition->engine).multiple_unit).first;
            if (found->second) {
                in.independent = (std::max)(in.independent, c.ep_pressure);
                in.brake_cylinder = (std::max)(c.cylinder - c.ep_pressure, 0.0f);
            }
        }
        in.auxiliary = c.auxiliary;
        in.control = c.control;
        in.train_pipe = c.pipe;
        in.charging_pipe = c.charging_pipe;
        in.handbrake = c.handbrake;
        in.main_reservoir = c.main_reservoir;
        in.sand_left = c.sand_left;
        in.fuel_left = c.fuel_left;
        in.wheelslip = c.wheelslip;
        // openRTS's 395 over Brakes.dll (own_valve; its demands of the last
        // step): the DLL's own valve gets its УР, which it keeps in
        // Engine::UR. Left to itself it drifted (after an emergency the
        // ЭД9М's held 0) and, its cocks opened, vented the pipe towards it:
        // taken for its ЭПК, the pipe fell to 0 (testers 2026-11-18).
        if (const auto* asked = trains[t]->demands_of(i); asked && asked->equalising_kept >= 0.0f) in.equalising = asked->equalising_kept;
        // RTS (0x5031D8): a release bit of EngineFlags is cleared once its
        // cylinder has bled empty (docs/reverse/brakes.md, section 7).
        if (const auto at = train_first_[t] + i; outputs_ && outputs_->valid && at < outputs_->cars.size() && outputs_->cars[at].has_engine) {
            const auto engine_flags = outputs_->cars[at].engine.engine_flags;
            if ((engine_flags & 1u) && c.cylinder <= 0.001f) in.clear_engine_flags |= 1u;
            if ((engine_flags & 2u) && c.independent <= 0.001f) in.clear_engine_flags |= 2u;
        }
        if (c.definition && c.definition->engine && c.definition->engine->kind == formats::EngineKind::electric) {
            // The route's line (Electrification::apply) when modelled, else the world's.
            if (c.line_voltage >= 0.0f) {
                in.line_voltage = c.line_voltage;
                in.line_frequency = c.line_frequency;
                in.line_current = c.line_current;
                in.line_burnt = c.line_burnt ? 1 : 0;
            } else if (world) {
                in.line_voltage = world->line_voltage;
                in.line_frequency = world->line_frequency;
            }
        }
    }
    }
    return out;
}

namespace {

// A DLL has power: a pantograph up, a diesel running, its own compressor
// on, or traction (a cold start's compressors wait for it).
bool has_power(const std::vector<CarOutput>& cars) {
    return std::any_of(cars.begin(), cars.end(), [](const CarOutput& c) {
        const auto& e = c.engine;
        return c.has_engine && (e.panto != 0 || e.diesel_on != 0 || e.main_reservoir_rate > 0.0f || e.rpm > 0.0f || std::abs(e.force) > 1.0f);
    });
}

} // namespace


bool LegacyConsist::enter(std::size_t car, const simulation::Train& train, bool running, int state) {
    if (!host_ || !host_->alive()) return false;
    EnterRequest request;
    request.car = static_cast<std::uint32_t>(car);
    request.running = running;
    request.state = state;
    LegacyWorld world;
    request.cars = inputs(train, &world);
    StepReply reply;
    const bool ok = host_->enter(request, reply);
    messages_ += host_->take_messages();
    if (!ok) return false;
    player_ = car;
    entered_air_ = std::move(reply.air);
    outputs_->cars = std::move(reply.cars);
    outputs_->valid = true;
    if (outputs_->cold && has_power(outputs_->cars)) outputs_->cold = false;
    return true;
}

int LegacyConsist::aux_library(const std::size_t car, const std::string_view name) const {
    if (car >= cars_.size() || car >= aux_index_.size() || !cars_[car].definition || !cars_[car].definition->engine) return -1;
    const auto& libraries = cars_[car].definition->engine->aux_libraries;
    for (std::size_t k = 0; k < libraries.size() && k < aux_index_[car].size(); ++k) {
        const auto& own = libraries[k].name;
        const bool same = own.size() == name.size() && std::equal(own.begin(), own.end(), name.begin(), [](const char a, const char b) {
                              return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
                          });
        if (same) return aux_index_[car][k];
    }
    return -1;
}

bool LegacyConsist::save_state(std::vector<std::pair<std::uint32_t, std::vector<std::uint8_t>>>& states) {
    states.clear();
    if (!host_ || !host_->alive()) return false;
    std::vector<CarDllState> saved;
    const bool ok = host_->save_state(saved);
    messages_ += host_->take_messages();
    if (!ok) return false;
    for (auto& s : saved) {
        if (s.car >= cars_.size() || cars_[s.car].key == 0) continue;
        // openRTS's recorder, then its КЛУБ after the DLL's bytes.
        recorder_save(cars_[s.car].key, s.bytes);
        klub_save(cars_[s.car].key, s.bytes);
        states.emplace_back(cars_[s.car].key, std::move(s.bytes));
    }
    return true;
}

bool LegacyConsist::restore_state(const std::vector<std::pair<std::uint32_t, std::vector<std::uint8_t>>>& states) {
    if (!host_ || !host_->alive()) return false;
    std::vector<CarDllState> by_index;
    for (const auto& [key, bytes] : states) {
        if (key == 0) continue;
        for (std::size_t i = 0; i < cars_.size(); ++i) {
            if (cars_[i].key != key) continue;
            auto dll = bytes;
            klub_restore(i, dll);
            recorder_restore(i, dll);
            by_index.push_back({.car = static_cast<std::uint32_t>(i), .bytes = std::move(dll)});
        }
    }
    if (by_index.empty()) return true;
    StepReply reply;
    const bool ok = host_->restore_state(by_index, reply);
    messages_ += host_->take_messages();
    if (!ok) return false;
    outputs_->cars = std::move(reply.cars);
    outputs_->valid = true;
    return true;
}

bool enter_new_train(LegacyConsist& consist, const std::size_t car, simulation::Train& train, const bool running, const int state) {
    const std::size_t count = train.cars().size();
    // The main reservoirs the train had: an engine whose DLL Init does not
    // run here (not in the player's group, no DLL) keeps its own (else a
    // ВЛ80Т section standing apart started with 0, 2026-11-13).
    std::vector<float> reservoirs(count);
    for (std::size_t i = 0; i < count; ++i) {
        reservoirs[i] = train.cars()[i].main_reservoir;
        train.set_air(i, {});
    }
    if (!consist.enter(car, train, running, state)) {
        for (std::size_t i = 0; i < count; ++i) train.set_air(i, {.main_reservoir = reservoirs[i]});
        return false;
    }
    const auto& air = consist.entered_air();
    if (car >= air.size() || air.size() != count) return true;
    const auto& from = air[car];
    // Started cold (TrainState 0) the main reservoirs are as Init left them,
    // empty unless a DLL fills them: openRTS put 8.5 back where Init left 0
    // (the ЭД4М's cold start had air in them; testers, 2026-11-16).
    const bool cold = state == 0;
    consist.set_cold_start(cold);
    // A pipe the DLL charged has its reservoirs charged with it: MaDaDev's
    // Brakes.dll sets the pipe in Init (the ЭП2Д 4.4) and leaves the ЗР and
    // the РК as given (0), so under the realistic air the whole train's ЗР
    // started empty and charged for minutes: the cylinders filled no higher
    // than it (the ЭП2Д's 0.43 in emergency, its V nothing; testers,
    // 2026-11-16: "затормозил ... а ни на блоке, ни манометрами не набралось тц").
    const auto charged = [&from](const float reservoir) {
        return from.pipe > 0.5f && reservoir + 0.2f < from.pipe ? from.pipe : reservoir;
    };
    // Started cold with the pipe empty, the ЗР and the РК are empty too and
    // the cylinders released: Init leaves the ЗР as given (5), and the
    // distributors braked from it (testers 2026-12-07: the cold ЭП2К's
    // cylinders filled to 3.8 atm, its pipe and main reservoir empty).
    const bool empty = cold && from.pipe < 0.5f;
    for (std::size_t i = 0; i < count; ++i) {
        train.set_air(i, {.pipe = from.pipe,
                          .charging_pipe = from.charging_pipe,
                          .cylinder = empty ? 0.0f : from.cylinder,
                          .auxiliary = empty ? 0.0f : charged(from.auxiliary),
                          .control = empty ? 0.0f : charged(from.control),
                          .main_reservoir = cold || air[i].main_reservoir > 0.0f ? air[i].main_reservoir : reservoirs[i]});
    }
    // OPENRTS_TEST_MR=<atm> (automated runs): the engines' main reservoirs
    // started at that, to see the compressors cut in.
    if (const char* test_mr = std::getenv("OPENRTS_TEST_MR")) {
        const float mr = static_cast<float>(std::atof(test_mr));
        for (std::size_t i = 0; i < count; ++i)
            if (train.cars()[i].definition && train.cars()[i].definition->engine) {
                const auto& s = train.cars()[i];
                train.set_air(i, {.pipe = s.pipe, .charging_pipe = s.charging_pipe, .cylinder = s.cylinder, .auxiliary = s.auxiliary,
                                  .control = s.control, .main_reservoir = mr});
            }
    }
    return true;
}

bool LegacyConsist::step(double dt, const std::vector<const simulation::Train*>& trains, const LegacyWorld& world) {
    for (const auto& [car, id] : std::exchange(start_switches_, {})) (void)operate(car, id, 1);
    if (!host_ || !host_->alive()) {
        outputs_->valid = false;
        return false;
    }
    core::SequentialZone part;
    part.open("DLL: request");
    StepRequest request;
    request.day_time = world.day_time;
    request.dt = static_cast<float>(dt);
    request.air_temperature = world.air_temperature;
    request.night = world.night ? 1 : 0;
    request.keyboard = world.keyboard ? 1 : 0;
    if (world.keyboard) request.pad_keys = world.pad_keys;
    request.display_events = world.display_events;
    if (!world.cab_windows.empty() && player_ < cars_.size()) {
        request.cab_windows_car = static_cast<std::uint32_t>(player_);
        request.cab_windows = world.cab_windows;
    }
    // RTS's train direction (train +4 bit 0x40): the way the player's cab
    // faces, its car turned or its Cabin ( x 1 ) turned in it. The leading
    // cab gets the signal (Cabin::Signal), and DLLs read it (RTS_TRAINDIR,
    // Run's `reversed`): the ЭД9М's rear cab, driven with car 0's front
    // ahead, took its own end for the head of the group, saw no motor car
    // behind it and lit "Напряжение сети", its doors and ЭПТ dead (testers
    // 2026-11-18); with the train turned round it works as the front cab.
    request.train_direction = 1;
    if (!trains.empty() && trains[0] && player_ >= train_first_[0] && player_ < train_first_[1] && player_ < cars_.size()) {
        const auto& cars = trains[0]->cars();
        const std::size_t i = player_ - train_first_[0];
        const auto* definition = cars_[player_].definition;
        const bool cab_turned = definition && definition->engine && !definition->engine->cabin.empty() && definition->engine->cabin_param == 1;
        if (i < cars.size() && cars[i].flipped != cab_turned) request.train_direction = 0;
    }
    // At the rear desk of a two-desk cab: the other way (2026-11-30, the
    // ЧС4т: its ALSN read from the desk left, on the cars' side).
    if (world.rear_desk) request.train_direction = request.train_direction ? 0 : 1;
    request.cars = inputs(trains, &world);
    request.route = world.route;
    request.signal = world.signal;
    request.event = world.event;
    request.signals_ahead = world.signals_ahead;
    request.alsn_ahead = world.alsn_ahead;
    request.alsn_behind = world.alsn_behind;
    request.alsn_passing = world.alsn_passing;
    request.next_limit = world.next_limit;
    request.next_limit_distance = world.next_limit_distance;
    // What the host has not been sent yet: the items the list names and the
    // route database's signals the SignalInputs name.
    request.track_items = world.track_items;
    request.items_range = world.items_range;
    request.tape_car = world.tape_car;
    request.want_aux_vars = world.record_aux_vars ? 1 : 0;
    // The libraries' sounds by the host's numbering of the libraries.
    for (const auto& p : world.sound_pairs) {
        auto q = p;
        if (q.object >= 0) {
            const auto& map = q.car < aux_index_.size() ? aux_index_[q.car] : std::vector<std::int16_t>{};
            if (static_cast<std::size_t>(q.object) >= map.size() || map[static_cast<std::size_t>(q.object)] < 0) continue;
            q.object = map[static_cast<std::size_t>(q.object)];
        }
        request.sound_pairs.push_back(q);
    }
    if (world.tdb) {
        for (const auto& e : world.track_items) {
            if (e.item >= world.tdb->items.size() || !items_sent_.insert(e.item).second) continue;
            request.items.push_back(item_spec(world.tdb->items[e.item], world.route_speed_limit, world.limits_without_tolerance));
        }
    }
    if (world.route_database) {
        const auto& units = world.route_database->signal_units;
        for (const auto* list : {&request.signals_ahead, &request.alsn_ahead, &request.alsn_behind, &request.alsn_passing}) {
            for (const auto& s : *list) {
                if (s.unit < 0 || static_cast<std::size_t>(s.unit) >= units.size() || !units_sent_.insert(s.unit).second) continue;
                const auto& unit = units[static_cast<std::size_t>(s.unit)];
                SignalUnitSpec spec;
                spec.id = s.unit;
                spec.tile[0] = static_cast<std::int16_t>(unit.position.tile_x);
                spec.tile[1] = static_cast<std::int16_t>(unit.position.tile_z);
                spec.position[0] = static_cast<float>(-unit.position.x);
                spec.position[1] = static_cast<float>(unit.position.y);
                spec.position[2] = static_cast<float>(unit.position.z);
                spec.name = u16(unit.name);
                request.signal_units.push_back(std::move(spec));
            }
        }
    }
    klub_before(request);
    recorder_before(request);
    stub_before(request, trains);
    part.close(nullptr);
    StepReply reply;
    const bool ok = host_->step(request, reply);
    messages_ += host_->take_messages();
    // Busy (a call that outran its time): the last outputs kept.
    if (!ok && host_->alive() && host_->busy()) return true;
    if (!ok) {
        outputs_->valid = false;
        return false;
    }
    outputs_->cars = std::move(reply.cars);
    outputs_->valid = true;
    sections_after();
    own_air_after();
    klub_after(request, world);
    recorder_after(request, world);
    epk_watch(request);
    stub_after();
    if (outputs_->cold && has_power(outputs_->cars)) outputs_->cold = false;
    items_wanted_ = reply.items_wanted;
    if (reply.tape_set) {
        tape_request_ = {.set = true, .restart = reply.tape_restart != 0, .car = reply.tape_car};
    }
    return true;
}

bool LegacyConsist::reconsist(const core::Vfs& vfs, std::vector<LegacyCar> cars, const simulation::Train& train) {
    if (player_ >= cars_.size()) return false;
    const auto player_key = cars_[player_].key;
    if (!player_key || std::none_of(cars.begin(), cars.end(), [&](const LegacyCar& c) { return c.key == player_key; })) return false;
    std::vector<std::vector<LegacyCar>> trains;
    trains.push_back(std::move(cars));
    return reconsist(vfs, std::move(trains), {&train});
}

bool LegacyConsist::reconsist(const core::Vfs& vfs, std::vector<std::vector<LegacyCar>> trains,
                              const std::vector<const simulation::Train*>& sims) {
    if (!host_ || !host_->alive() || trains.empty()) return false;
    const auto player_key = player_ < cars_.size() ? cars_[player_].key : 0u;
    std::unordered_map<std::uint32_t, std::size_t> before;
    for (std::size_t i = 0; i < cars_.size(); ++i)
        if (cars_[i].key) before.emplace(cars_[i].key, i);
    ReconsistRequest request;
    std::string problems;
    SoundTables tables{request.sound_tables, sound_paths_, compressor_paths_, sound_count_};
    std::vector<LegacyCar> cars;
    std::vector<std::size_t> first{0};
    for (auto& train : trains) {
        for (auto& car : train) cars.push_back(std::move(car));
        first.push_back(cars.size());
    }
    std::size_t player = SIZE_MAX;
    for (std::size_t i = 0; i < first[1] && player_key; ++i)
        if (cars[i].key == player_key) player = i;
    std::vector<formats::CabDescription> cabs(cars.size());
    std::vector<bool> dll(cars.size(), false);
    std::vector<std::vector<std::int16_t>> aux(cars.size());
    std::vector<bool> kept(cars_.size(), false);
    request.trains.resize(trains.size());
    for (std::size_t t = 0; t < trains.size(); ++t) {
        request.trains[t].type = static_cast<std::uint8_t>(t < train_types_.size() ? train_types_[t] : t == 0 ? 1u : 3u); // the player's, LOOSE
        request.trains[t].start_state = t < train_starts_.size() ? train_starts_[t] : std::int16_t{-1};
    }
    for (std::size_t i = 0; i < cars.size(); ++i) {
        const auto t = static_cast<std::size_t>(std::upper_bound(first.begin(), first.end(), i) - first.begin()) - 1;
        ReconsistCar entry;
        entry.spec.uid = cars[i].uid;
        entry.spec.key = cars[i].key;
        if (const auto it = before.find(cars[i].key); it != before.end() && !kept[it->second]) {
            const auto from = it->second;
            kept[from] = true;
            entry.from = static_cast<std::int32_t>(from);
            cabs[i] = std::move(cabs_[from]);
            dll[i] = dll_[from];
            aux[i] = std::move(aux_index_[from]);
        } else if (const auto p = parked_.find(cars[i].key); p != parked_.end()) {
            entry.from = reconsist_parked;
            cabs[i] = std::move(p->second.cab);
            dll[i] = p->second.dll;
            aux[i] = std::move(p->second.aux_index);
            if (dll[i]) ++restored_;
            parked_.erase(p);
        } else {
            auto built = build_spec(vfs, cache_root_, cars[i], route_ ? &*route_ : nullptr, tables, problems, without_brakes_dll_,
                                    savpe_stubbed_);
            // The host is the consist's: a car joining runs its DLL on it or
            // goes without.
            std::string why;
            if (!fit_car(vfs, cache_root_, cars[i], built, bits64_, why, &problems)) {
                const char* name = cars[i].definition->name.c_str();
                problems += (bits64_ ? ui::trf("%s: no 64-bit build of %s; the car runs without its DLL", name, why.c_str())
                                     : ui::trf("%s: no 32-bit build of %s; the car runs without its DLL", name, why.c_str())) +
                            "\n";
                built.dll = false;
                built.spec.module.clear();
            }
            if (built.stubbed && bits64_ && !without_brakes_dll_) forced_stub_.insert(cars[i].key);
            if (cars[i].key) compressor_codes_[cars[i].key] = built.compressor;
            entry.spec = std::move(built.spec);
            cabs[i] = std::move(built.cab);
            dll[i] = built.dll;
            aux[i] = std::move(built.aux_index);
        }
        request.trains[t].cars.push_back(std::move(entry));
    }
    // What left waits, as the host keeps its mirror.
    for (std::size_t i = 0; i < cars_.size(); ++i) {
        if (kept[i] || !cars_[i].key) continue;
        parked_[cars_[i].key] = Parked{cars_[i], std::move(cabs_[i]), dll_[i], std::move(aux_index_[i])};
    }
    sound_count_ += static_cast<std::int32_t>(request.sound_tables.size());
    cars_ = std::move(cars);
    cabs_ = std::move(cabs);
    dll_ = std::move(dll);
    aux_index_ = std::move(aux);
    train_first_ = std::move(first);
    if (outputs_) outputs_->smooth_switches.clear(); // by the cars as they were; the desk says again
    refresh_stubbed();
    request.running = !sims.empty() && sims[0] && std::abs(sims[0]->speed()) > 0.01;
    request.inputs = inputs(sims, nullptr);
    StepReply reply;
    const bool ok = host_->reconsist(request, reply);
    messages_ += problems + host_->take_messages();
    if (!ok) {
        outputs_->valid = false;
        return false;
    }
    player_ = player;
    outputs_->cars = std::move(reply.cars);
    outputs_->valid = true;
    if (outputs_->cold && has_power(outputs_->cars)) outputs_->cold = false;
    return true;
}

bool LegacyConsist::operate(std::size_t car, std::uint32_t id, std::uint32_t state) {
    if (!host_ || !host_->alive()) return false;
    // Brakes.dll's CanSwitch comes before the train DLL's: its refusal is
    // the last word.
    if (stub_lock_refuses(flat(0, car), id)) return false;
    bool allowed = false;
    const bool ok = host_->can_switch({static_cast<std::uint32_t>(car), id, state}, allowed);
    messages_ += host_->take_messages();
    // A КЛУБ key acts at the click (Brakes.dll: CanSwitch to a state not 0).
    if (ok && state != 0 && (id & dllhost::screen_click_flag) == 0) klub_key(flat(0, car), id);
    return ok && allowed;
}

void LegacyConsist::set_smooth_switch(const std::size_t car, const std::uint32_t id, const bool smooth) {
    if (!outputs_) return;
    auto& all = outputs_->smooth_switches;
    std::erase(all, std::pair{flat(0, car), id});
    if (smooth) all.emplace_back(flat(0, car), id);
}

bool LegacyConsist::drag(std::size_t car, std::uint32_t id, float delta, bool release) {
    if (!host_ || !host_->alive()) return false;
    if (stub_lock_refuses(flat(0, car), id)) return false;
    bool moved = false;
    SwitchState state;
    const SwitchState before = outputs_->valid && car < outputs_->cars.size() && id < outputs_->cars[car].switches.size()
                                   ? outputs_->cars[car].switches[id]
                                   : SwitchState{};
    const bool ok = host_->drag_switch({static_cast<std::uint32_t>(car), id, delta, release ? 1u : 0u}, moved, state);
    messages_ += host_->take_messages();
    if (ok && moved && state.set_state != 0 && state.set_state != before.set_state) klub_key(flat(0, car), id);
    // The cab shows the dragged switch at once (RTS moves its node in the
    // mouse handler), not at the next 50 ms step.
    if (ok && outputs_->valid && car < outputs_->cars.size() && id < outputs_->cars[car].switches.size())
        outputs_->cars[car].switches[id] = state;
    return ok && moved;
}

const CarOutput* LegacyConsist::output(std::size_t car) const { return output(0, car); }

const CarOutput* LegacyConsist::output(std::size_t train, std::size_t car) const {
    const auto at = flat(train, car);
    return outputs_->valid && at < outputs_->cars.size() ? &outputs_->cars[at] : nullptr;
}

const formats::CabDescription* LegacyConsist::cab(std::size_t car) const {
    const auto at = flat(0, car);
    return at < cabs_.size() && !cabs_[at].switches.empty() ? &cabs_[at] : nullptr;
}

CabBrakes LegacyConsist::cab_brakes(const std::size_t train, const std::size_t car) const {
    const auto at = flat(train, car);
    if (!outputs_->valid || at >= outputs_->cars.size() || at >= cars_.size() || at >= cabs_.size()) return {};
    const auto* definition = cars_[at].definition;
    if (!definition || !definition->engine || !definition->engine->brakes_library.present) return {};
    // As the controller reads them (LegacyController).
    const auto& all = definition->engine->brakes_library;
    const auto cab = working_cab(all, outputs_->cars[at].switches);
    const auto ids = cab == 0 ? all : all.for_cab(cab);
    return brake_cab_controls(ids, cabs_[at]).read(ids, outputs_->cars[at].switches);
}

std::size_t working_cab(const formats::EngineDefinition::BrakesLibrary& ids, const std::vector<dllhost::SwitchState>& switches) {
    if (ids.cabs.size() <= 1 || ids.block_operating < 0) return 0;
    for (std::size_t k = 0; k < ids.cabs.size(); ++k) {
        const auto block = ids.cabs[k].block;
        if (block >= 0 && static_cast<std::size_t>(block) < switches.size()
            && static_cast<std::int32_t>(switches[static_cast<std::size_t>(block)].state) == ids.block_operating)
            return k;
    }
    return 0;
}

BrakeCabControls brake_cab_controls(const formats::EngineDefinition::BrakesLibrary& ids, const formats::CabDescription& cab) {
    BrakeCabControls controls;
    for (std::size_t k = 1; k < ids.cabs.size(); ++k) controls.more.push_back(brake_cab_controls(ids.for_cab(k), cab));
    const auto control = [&](const std::int32_t id) { return id >= 0 ? cab.find_switch(static_cast<std::uint32_t>(id)) : nullptr; };
    if (const auto* valve = control(ids.valve)) {
        controls.valve = valve_states(*valve);
        controls.valve394 = valve_is_394(*valve);
    }
    if (const auto* controller = control(ids.controller)) controls.controller = valve_states(*controller);
    // The reducer: its hints are the pressures, "[4.0]" .. "[5.9]".
    if (const auto* reducer = control(ids.reducer)) {
        for (const auto& hint : reducer->state_hints) {
            std::string s;
            for (const char c : hint) {
                if ((c >= '0' && c <= '9') || c == '.') s += c;
                else if (c == ',') s += '.';
            }
            const float value = s.empty() ? 0.0f : static_cast<float>(std::atof(s.c_str()));
            controls.reducer.push_back(value >= 3.0f && value <= 8.0f ? value : 0.0f);
        }
    }
    // The combined valve усл. 114: "Двойная тяга", "Нормальное", "Экстренное".
    if (const auto* combined = control(ids.combined)) {
        for (const auto& hint : combined->state_hints) {
            const auto s = core::fold_case(hint);
            const bool twin = s.find("\xd0\xb4\xd0\xb2\xd0\xbe\xd0\xb9\xd0\xbd") != std::string::npos;     // двойн
            const bool emergency = s.find("\xd1\x8d\xd0\xba\xd1\x81\xd1\x82\xd1\x80") != std::string::npos; // экстр
            controls.combined.push_back(static_cast<std::int8_t>(twin ? 1 : emergency ? 2 : 0));
        }
    }
    // The blowdown buttons: a button (NONFIXED, not dragged) whose hint says
    // «продув…», «Резервуар N» (the ВЛ82М's and the ВЛ80с's three, testers
    // 2026-12-07: their blowdown took no air) or «Водоотвод гл.
    // резервуаров» (the ЧС4т's); a toggle so named (the 2ЭС6's «АЗВ
    // Продувка ГР», a breaker) is not one.
    for (const auto& sw : cab.switches) {
        if ((sw.flags & formats::cab_non_fixed) == 0 ||
            (sw.flags & (formats::cab_controller_x | formats::cab_controller_y | formats::cab_disabled)) != 0)
            continue;
        const auto hint = core::fold_case(sw.hint);
        constexpr std::string_view reservoir = "\xd1\x80\xd0\xb5\xd0\xb7\xd0\xb5\xd1\x80\xd0\xb2\xd1\x83\xd0\xb0\xd1\x80"; // резервуар
        const auto numbered = [&] {
            if (hint.rfind(reservoir, 0) != 0) return false;
            const auto rest = hint.find_first_not_of(' ', reservoir.size());
            return rest != std::string::npos && hint[rest] >= '0' && hint[rest] <= '9';
        };
        if (hint.find("\xd1\x80\xd0\xbe\xd0\xb4\xd1\x83\xd0\xb2") != std::string::npos || // родув
            hint.find("\xd0\xb2\xd0\xbe\xd0\xb4\xd0\xbe\xd0\xbe\xd1\x82\xd0\xb2\xd0\xbe\xd0\xb4") != std::string::npos || // водоотвод
            numbered())
            controls.blowdowns.push_back(sw.id);
    }
    return controls;
}

CabBrakes BrakeCabControls::read(const formats::EngineDefinition::BrakesLibrary& ids, const std::vector<dllhost::SwitchState>& switches,
                                 const CabBrakes& last) const {
    CabBrakes now = last;
    const auto state = [&](const std::int32_t id) -> int {
        return id >= 0 && static_cast<std::size_t>(id) < switches.size() ? static_cast<int>(switches[static_cast<std::size_t>(id)].state) : -1;
    };
    // The 395: the cab's hints, else 0..6 are I..VI. With a КПТ (BR_KPTID1,
    // the ЭП2Д) the handle moved last sets the position, the 395 at first:
    // until 2026-11-16 the КПТ did nothing to openRTS's valve, while
    // Brakes.dll works the pipe from it (testers braked by it, the ТЦ empty).
    const auto position_of = [](const std::vector<std::int8_t>& states, const int s) {
        if (states.empty()) return s <= 6 ? s : -1;
        return static_cast<std::size_t>(s) < states.size() ? static_cast<int>(states[static_cast<std::size_t>(s)]) : -1;
    };
    const int valve_state = state(ids.valve);
    const int controller_state = state(ids.controller);
    const bool valve_moved = valve_state >= 0 && valve_state != last.raw;
    const bool controller_moved = controller_state >= 0 && last.controller_raw >= 0 && controller_state != last.controller_raw;
    if (valve_state >= 0) now.raw = valve_state;
    if (controller_state >= 0) now.controller_raw = controller_state;
    int known = -1;
    if (controller_moved) {
        known = position_of(controller, controller_state);
        now.by_controller = true;
    } else if (valve_moved) {
        known = position_of(valve, valve_state);
        now.by_controller = false;
    }
    else if (last.position < 0) known = valve_state >= 0 ? position_of(valve, valve_state) : controller_state >= 0 ? position_of(controller, controller_state) : -1;
    if (known >= 0) now.position = known;
    if (const int s = state(ids.reducer); s >= 0 && static_cast<std::size_t>(s) < reducer.size() && reducer[static_cast<std::size_t>(s)] > 0.0f) {
        now.charging = reducer[static_cast<std::size_t>(s)];
    }
    if (const int s = state(ids.combined); s >= 0 && static_cast<std::size_t>(s) < combined.size()) {
        now.combined = combined[static_cast<std::size_t>(s)];
    }
    if (const int s = state(ids.block); s >= 0 && ids.block_operating >= 0) now.blocked = s != ids.block_operating;
    if (const int s = state(ids.separating); s >= 0) now.separated = s == 0;
    now.valve394 = valve394;
    return now;
}

bool LegacyConsist::has_dll(std::size_t car) const { return has_dll(0, car); }

bool LegacyConsist::has_dll(std::size_t train, std::size_t car) const {
    const auto at = flat(train, car);
    return at < dll_.size() && dll_[at];
}

bool LegacyConsist::alive() const { return host_ && host_->alive(); }

bool LegacyConsist::busy() const { return host_ && host_->alive() && host_->busy(); }

double LegacyConsist::busy_seconds() const { return busy() ? host_->busy_seconds() : 0.0; }

std::string LegacyConsist::error() const { return host_ ? host_->error() : std::string("no host"); }

std::string LegacyConsist::take_messages() { return std::exchange(messages_, {}); }

std::unique_ptr<simulation::CarModule> LegacyConsist::controller(std::size_t car) const { return controller(0, car); }

std::unique_ptr<simulation::CarModule> LegacyConsist::controller(std::size_t train, std::size_t car) const {
    const auto at = flat(train, car);
    // The cab's Brakes.dll controls (the 395, the reducer, the combined valve)
    // and what their states are.
    BrakeCabControls cab;
    if (at < cars_.size() && at < cabs_.size() && cars_[at].definition && cars_[at].definition->engine) {
        cab = brake_cab_controls(cars_[at].definition->engine->brakes_library, cabs_[at]);
    }
    // Its Brakes.dll's parameters, for openRTS's cab brake devices.
    BrakesParameters brakes;
    if (at < cars_.size() && cars_[at].definition && cars_[at].definition->engine) brakes = brakes_parameters(*cars_[at].definition->engine);
    // Its train's wagons, as RTSGetInteger 2 counts them (not engines).
    std::uint32_t wagons = 0;
    if (train + 1 < train_first_.size())
        for (std::size_t k = train_first_[train]; k < train_first_[train + 1] && k < cars_.size(); ++k)
            if (cars_[k].definition && !cars_[k].definition->engine) ++wagons;
    CompressorCodes compressor;
    if (at < cars_.size() && cars_[at].key)
        if (const auto it = compressor_codes_.find(cars_[at].key); it != compressor_codes_.end()) compressor = it->second;
    // Its scripts sound no compressor: does another car of its train with
    // the same DLL (by file name) sound one? A multiple unit's cars (with
    // seats) by their DLLs' folder too: the ЭД2Т's head cars run ed2t.dll,
    // its motor and trailer cars ed4m.dll, both in mdd_ED4m-Alias/CAB
    // (testers 2026-12-05: in the 4-car ЭД2Т, no trailer car, the motor
    // cars charged by the .eng's governor, silent, their ВУ off).
    const auto dll_name = [this](const std::size_t k) {
        if (k >= cars_.size() || !cars_[k].definition || !cars_[k].definition->engine) return std::string{};
        auto name = cars_[k].definition->engine->library_module;
        if (const auto slash = name.find_last_of("/\\"); slash != std::string::npos) name.erase(0, slash + 1);
        return core::fold_case(name);
    };
    const auto seated = [this](const std::size_t k) {
        return k < cars_.size() && cars_[k].definition && cars_[k].definition->passenger_capacity > 0.0f;
    };
    const auto dll_folder = [this](const std::size_t k) {
        if (k >= cars_.size() || !cars_[k].definition || !cars_[k].definition->engine) return std::string{};
        const auto& module = cars_[k].definition->engine->library_module;
        if (module.empty()) return std::string{};
        const auto path = cars_[k].file.parent().resolve(module);
        return path ? core::fold_case(path->parent().str()) : std::string{};
    };
    if (train + 1 < train_first_.size())
        if (const auto own = dll_name(at); !own.empty())
            for (std::size_t k = train_first_[train]; k < train_first_[train + 1] && k < cars_.size(); ++k) {
                if (k == at) continue;
                if (dll_name(k) != own) {
                    if (!seated(at) || !seated(k)) continue;
                    const auto folder = dll_folder(at);
                    if (folder.empty() || dll_folder(k) != folder) continue;
                }
                compressor.peers.push_back(k);
                if (!compressor.on.empty() || !cars_[k].key) continue;
                const auto it = compressor_codes_.find(cars_[k].key);
                if (it != compressor_codes_.end() && !it->second.on.empty()) compressor.elsewhere = true;
            }
    return std::make_unique<LegacyController>(outputs_, at, air_, std::move(cab), std::move(brakes), aux_library(at, "BRAKES"), wagons,
                                              std::move(compressor));
}

std::vector<std::int8_t> valve_states(const formats::CabSwitch& control) {
    // The cabs name them (MaDaDev's, 2026-11-16): a Roman numeral first
    // ("[V торможение]", "[VЭ Положение]", "[Vа Торможение замедленным
    // темпом]"), alone ("[Va]"), or words only ("[торможение]",
    // "[Торможение ЭПТ]", "Торможение замедленным темпом/ЭПТ торможение").
    // The ЧС7's "[торможение]" and "[VЭ торможение]" were read as no
    // position, and openRTS's valve stayed in II.
    const auto position = [&](const std::string& hint) -> int {
        // Lower case; brackets, quotes and dots off; tokens at spaces and "/".
        std::string s;
        for (const char c : hint)
            if (c != '[' && c != ']' && c != '"' && c != '.') s += c;
        s = core::fold_case(s);
        std::vector<std::string> tokens;
        std::string token;
        for (const char c : s + " ") {
            if (c == ' ' || c == '/' || c == '\t') {
                if (!token.empty()) tokens.push_back(token);
                token.clear();
            } else {
                token += c;
            }
        }
        // A Roman numeral first; the Cyrillic а / э of "Vа" / "VЭ" read as Latin.
        if (!tokens.empty()) {
            auto roman = tokens.front();
            for (const auto& [from, to] : {std::pair<const char*, const char*>{"\xd0\xb0", "a"}, {"\xd1\x8d", "e"}, {"-", ""}}) {
                for (auto at = roman.find(from); at != std::string::npos; at = roman.find(from)) roman.replace(at, std::strlen(from), to);
            }
            if (roman == "i") return 0;
            if (roman == "ii") return 1;
            if (roman == "iii") return 2;
            if (roman == "iv") return 3;
            if (roman == "va" || roman == "ve") return 4;
            if (roman == "v") return 5;
            if (roman == "vi") return 6;
        }
        // Words.
        const auto has = [&](const char* part) { return s.find(part) != std::string::npos; };
        const bool braking = has("\xd1\x82\xd0\xbe\xd1\x80\xd0\xbc");                           // торм
        if (has("\xd1\x8d\xd0\xba\xd1\x81\xd1\x82\xd1\x80")) return 6;                       // экстр
        if (has("\xd0\xb7\xd0\xb0\xd0\xbc\xd0\xb5\xd0\xb4\xd0\xbb")) return 4;               // замедл: Va
        if (braking && has("\xd1\x8d\xd0\xbf\xd1\x82")) return 4;                            // торможение ЭПТ: VЭ
        // "[электрическое торможение]" (the ЧС2's VЭ): its step was taken
        // for V, the pipe vented under the ЭПТ (testers 2026-12-01).
        if (braking && has("\xd1\x8d\xd0\xbb\xd0\xb5\xd0\xba\xd1\x82\xd1\x80")) return 4; // электр(опневматическое) торможение: VЭ
        if (has("\xd0\xbf\xd0\xbe\xd0\xb5\xd0\xb7\xd0\xb4")) return 1;                       // поезд
        if (has("\xd0\xbf\xd0\xb5\xd1\x80\xd0\xb5\xd0\xba\xd1\x80")) {                     // перекр
            return has("\xd0\xb1\xd0\xb5\xd0\xb7") ? 2 : 3;                                       // без питания: III
        }
        if (has("\xd0\xb7\xd0\xb0\xd1\x80\xd1\x8f\xd0\xb4") || has("\xd0\xbe\xd1\x82\xd0\xbf\xd1\x83\xd1\x81\xd0\xba")) return 0; // заряд, отпуск
        if (has("\xd1\x81\xd0\xbb\xd1\x83\xd0\xb6") || braking) return 5;                     // служебное, торможение: V
        return -1;
    };
    std::vector<std::int8_t> states;
    bool any = false;
    for (const auto& hint : control.state_hints) {
        const int p = position(hint);
        any = any || p >= 0;
        states.push_back(static_cast<std::int8_t>(p));
    }
    if (any) return states;
    states.clear();
    if (control.num_states == 7)
        for (std::int8_t s = 0; s < 7; ++s) states.push_back(s);
    return states;
}

bool valve_is_394(const formats::CabSwitch& control) {
    // The number alone, not inside a longer one: "усл. 394", "394 кран
    // машиниста:", "394-000-2". The installation's cabs name it so on the
    // ЭП2Д, the 2ТЭ10М, the 2ТЭ10У and the 3ТЭ10М; the rest "усл. 395" or
    // no number ("Тормоз поезда"), taken for a 395 as before.
    const auto names = [&](const std::string_view number) {
        const std::string& hint = control.hint;
        for (auto at = hint.find(number); at != std::string::npos; at = hint.find(number, at + 1)) {
            const auto end = at + number.size();
            const bool inside = (at > 0 && std::isdigit(static_cast<unsigned char>(hint[at - 1]))) ||
                                (end < hint.size() && std::isdigit(static_cast<unsigned char>(hint[end])));
            if (!inside) return true;
        }
        return false;
    };
    return names("394") && !names("395");
}

std::unique_ptr<simulation::CarModule> make_legacy_controller(std::weak_ptr<const LegacyConsist::Outputs> outputs,
                                                                         const std::size_t car,
                                                                         std::shared_ptr<const DllAirSetting> air,
                                                                         BrakeCabControls cab, BrakesParameters brakes,
                                                                         const int brakes_library, LegacyConsist::CompressorCodes compressor) {
    return std::make_unique<LegacyController>(std::move(outputs), car, std::move(air), std::move(cab), std::move(brakes),
                                              brakes_library, 0u, std::move(compressor));
}


// --- openRTS's cab brake devices' air sounds (own_brakes; docs/brakes-dll-replacement.md step 1 of the rest) ---

namespace {

// Brakes.dll's air sounds (docs/reverse/brakes-dll.md §7): the valve's,
// the ЭПТ's, the pipe gauge's, the 4ВК's, and their 31xx forms.
bool air_sound(const std::uint16_t code) { return (code >= 120 && code <= 137) || (code >= 3120 && code <= 3137); }

} // namespace

void LegacyConsist::own_air_after() {
    auto& o = *outputs_;
    if (trans_sound_.size() != o.cars.size()) trans_sound_.assign(o.cars.size(), -1);
    for (std::size_t i = 0; i < o.cars.size() && i < o.own_air.size(); ++i) {
        if (!o.own_air[i]) continue;
        o.own_air[i] = 0;
        auto& out = o.cars[i];
        auto& ours = o.own_air_sounds[i];
        const auto drop = [](std::vector<std::uint16_t>& triggers) {
            triggers.erase(std::remove_if(triggers.begin(), triggers.end(), air_sound), triggers.end());
        };
        // On Brakes.sms in place of Brakes.dll's.
        const int library = aux_library(i, "BRAKES");
        if (library >= 0 && static_cast<std::size_t>(library) < out.aux_sound.size()) {
            auto& triggers = out.aux_sound[static_cast<std::size_t>(library)].triggers;
            drop(triggers);
            triggers.insert(triggers.end(), ours.begin(), ours.end());
        }
        // On the locomotive's SMS too with TRANS_SOUND 1 or the train's DLL
        // asking, as Brakes.dll posts them.
        if (trans_sound_[i] < 0) {
            trans_sound_[i] = 0;
            if (i < cars_.size() && cars_[i].definition && cars_[i].definition->engine)
                trans_sound_[i] = brakes_parameters(*cars_[i].definition->engine).trans_sound ? 1 : 0;
        }
        const bool to_loco = trans_sound_[i] == 1 || (library >= 0 && static_cast<std::size_t>(library) < out.aux_exchange.size() &&
                                                      (out.aux_exchange[static_cast<std::size_t>(library)].before & 0x100u));
        if (to_loco) {
            drop(out.sound_ext);
            drop(out.sound_cab);
            out.sound_ext.insert(out.sound_ext.end(), ours.begin(), ours.end());
            out.sound_cab.insert(out.sound_cab.end(), ours.begin(), ours.end());
        }
        ours.clear();
    }
}

// --- openRTS's КЛУБ in place of Brakes.dll's (set_own_klub; step 3.4) -----------------

namespace {

// The КЛУБ's sounds of Brakes.sms (docs/reverse/brakes-dll.md §7).
bool klub_sound(const std::uint16_t code) { return code == 56 || code == 57 || (code >= 3192 && code <= 3199) || code == 3956 || code == 3957; }

// A saved КЛУБ after the DLL's bytes: its state, its size, the magic.
constexpr std::uint32_t klub_magic = 0x42554C4Bu;
static_assert(std::is_trivially_copyable_v<simulation::KlubState>);
// Its recorder (3СЛ-2м, КПД-3, МУ) the same way, before the КЛУБ.
constexpr std::uint32_t recorder_magic = 0x43455252u;
static_assert(std::is_trivially_copyable_v<simulation::RecorderState>);

std::u16string cp1251(const std::string_view text) {
    std::u16string out;
    for (const char ch : text) {
        const auto c = static_cast<unsigned char>(ch);
        if (c < 0x80) out.push_back(c);
        else if (c >= 0xC0) out.push_back(static_cast<char16_t>(0x0410 + (c - 0xC0)));
        else if (c == 0xA8) out.push_back(u'Ё');
        else if (c == 0xB8) out.push_back(u'ё');
        else out.push_back(u'?');
    }
    return out;
}

std::u16string upper_names(std::u16string s) {
    for (auto& c : s) {
        if (c >= u'a' && c <= u'z') c = static_cast<char16_t>(c - 32);
        else if (c >= u'а' && c <= u'я') c = static_cast<char16_t>(c - 32);
        else if (c == u'ё') c = u'Ё';
    }
    return s;
}

} // namespace

std::vector<std::pair<std::u16string, std::u16string>> load_klub_station_names(const core::Vfs& vfs) {
    // Brakes.dll reads it from RTS's folder: ../TRAINS/TRAINSET/mdd_Libraries/Brakes.
    std::vector<std::pair<std::u16string, std::u16string>> names;
    const auto path = core::VirtualPath::parse("TRAINS/TRAINSET/mdd_Libraries/Brakes/ChangeStanc.bto");
    if (!path || !vfs.exists(*path)) return names;
    const auto text = vfs.read(*path);
    if (!text) return names;
    std::size_t at = 0;
    while (at < text->size()) {
        auto end = text->find('\n', at);
        if (end == std::string::npos) end = text->size();
        std::string_view line(text->data() + at, end - at);
        at = end + 1;
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.remove_suffix(1);
        const auto tab = line.find('\t');
        if (tab == std::string_view::npos || tab == 0) continue;
        names.emplace_back(upper_names(cp1251(line.substr(0, tab))), upper_names(cp1251(line.substr(tab + 1))));
    }
    return names;
}

const simulation::KlubState* LegacyConsist::klub_state(const std::size_t car) const {
    const auto at = flat(0, car);
    if (at >= cars_.size()) return nullptr;
    const auto found = klub_.find(cars_[at].key);
    return found != klub_.end() && found->second && found->second->on ? &found->second->state : nullptr;
}

std::optional<float> LegacyConsist::klub_milepost(const std::size_t car) const {
    if (!klub_state(car)) return std::nullopt;
    const auto& ek = klub_.find(cars_[flat(0, car)].key)->second->ek;
    if (!ek.beside || ek.milepost.base < 0.0f) return std::nullopt;
    return ek.milepost.base;
}

void LegacyConsist::klub_key(const std::size_t at, const std::uint32_t id) {
    if (at >= cars_.size()) return;
    const auto found = klub_.find(cars_[at].key);
    if (found == klub_.end() || !found->second || !found->second->on) return;
    // The working cab's keys only (as Brakes.dll's КЛУБ takes them).
    const auto& p = found->second->parameters;
    const int cab = at < outputs_->cars.size() ? p.working_cab(outputs_->cars[at].switches) : 0;
    if (cab < 0) return;
    if (const auto* press = p.cabs[static_cast<std::size_t>(cab)].key(static_cast<std::int32_t>(id))) found->second->keys.push_back(*press);
    // САУТ's (the working cab's).
    // САУТ's (the working cab's): its block's keys, and their twins on the
    // КЛУБ's block.
    const auto& c = p.cabs[static_cast<std::size_t>(cab)];
    for (const auto* saut : {&c.saut_keys, &c.klub_saut_keys})
        for (std::size_t k = 0; k < saut->size(); ++k)
            if ((*saut)[k] >= 0 && static_cast<std::uint32_t>((*saut)[k]) == id)
                found->second->saut_keys.push_back(static_cast<simulation::SautKey>(k));
    // The КЛУБ's own ОТПР (KLUB_BSOID) is К280 for the КЛУБ too (testers
    // 2026-12-21); the САУТ block's (SAUT_OTPID) is САУТ's alone.
    if (const auto otp = c.klub_saut_keys[static_cast<std::size_t>(simulation::SautKey::otp)]; otp >= 0 && static_cast<std::uint32_t>(otp) == id)
        found->second->keys.push_back({simulation::KlubKey::departure});
}

LegacyConsist::KlubCar* LegacyConsist::klub_car(const std::size_t i) {
    if (i >= cars_.size()) return nullptr;
    const auto key = cars_[i].key;
    const auto* definition = cars_[i].definition;
    if (!key || !definition || !definition->engine) return nullptr;
    auto found = klub_.find(key);
    if (found == klub_.end()) {
        // A КЛУБ of Brakes.dll that openRTS's takes: PB_SETUP 2, in each
        // of its cabs (KLUB_*<n>); or САУТ or ТСКБМ alone (PB_SETUP 1, the
        // ВЛ85's; 4, the 2ТЭ116's: its step runs each part by its own bit,
        // as Brakes.dll's _Run).
        std::unique_ptr<KlubCar> made;
        auto parameters = klub_parameters(*definition->engine);
        if (parameters.present && (parameters.settings.setup & 7) && parameters.setup_index >= 0) {
            // The БЛОК screen's own arc top (its sub-object 39, "Скорость
            // красная", a SECTOR) where it is not Brakes.dll's 150 / 300.
            if (const auto* cab_description = cab(i); cab_description && !parameters.cabs.empty() && parameters.cabs.front().screen >= 0) {
                for (const auto& display : cab_description->displays) {
                    if (static_cast<std::int32_t>(display.id) != parameters.cabs.front().screen || display.screen.objects.size() <= 39) continue;
                    const auto& arc = display.screen.objects[39];
                    if (arc.type == formats::ScreenObjectType::sector && arc.range[1] > arc.range[0]) parameters.settings.block_arc_scale = arc.range[1];
                }
            }
            made = std::make_unique<KlubCar>();
            made->parameters = std::move(parameters);
        }
        found = klub_.emplace(key, std::move(made)).first;
    }
    return found->second.get();
}

void LegacyConsist::klub_before(StepRequest& request) {
    const bool want = own_klub_ && air_->mode != DllAir::rts;
    const std::size_t first = train_first_.size() > 1 ? train_first_[0] : 0;
    const std::size_t end = train_first_.size() > 1 ? train_first_[1] : 0;
    klub_working_ = 0;
    for (std::size_t i = 0; i < cars_.size(); ++i) {
        auto* car = klub_car(i);
        if (!car) continue;
        const int library = aux_library(i, "BRAKES");
        // DEFBRAKE.json: this locomotive keeps Brakes.dll's КЛУБ.
        const bool default_brakes = cars_[i].definition && cars_[i].definition->engine && cars_[i].definition->engine->default_brakes;
        const bool on = want && !default_brakes && library >= 0 && i >= first && i < end;
        const auto index = static_cast<std::uint32_t>(i);
        const auto lib = static_cast<std::uint16_t>(library);
        const auto setup = static_cast<std::uint16_t>(car->parameters.setup_index);
        if (!on) {
            if (car->on && library >= 0) // Brakes.dll's КЛУБ back
                request.aux_parameters.push_back({index, lib, setup, static_cast<float>(car->parameters.settings.setup)});
            car->on = false;
            continue;
        }
        if (!car->on && !car->resume) {
            car->state = {};
            car->screens.clear();
            car->switches.clear();
        }
        car->on = true;
        car->resume = false;
        ++klub_working_;
        // Brakes.dll without its КЛУБ (its КЛУБ, its keys and its
        // ЭПК); sent every step (a reconsist builds the parameters again).
        // Brakes.dll without its ТСКБМ and САУТ too:
        // openRTS's run in the КЛУБ's step.
        request.aux_parameters.push_back({index, lib, setup, static_cast<float>(car->parameters.settings.setup & ~7u)});
        // What its КЛУБ would have written in its Run, put in just before
        // that Run (the train's DLL reads it in its next; Brakes.dll's other
        // parts go on over it as they did): docs/reverse/brakes-dll.md §5, §6.
        if (!car->state.started) continue;
        const auto& s = car->state;
        // САУТ's coefficient where Brakes.dll's keeps it (Engine +120).
        if ((car->parameters.settings.setup & 1) && i < request.cars.size())
            request.cars[i].engine_flags_word = static_cast<std::int32_t>(s.saut_coefficient);
        const auto put = [&](const std::uint16_t offset, const std::uint32_t mask, const std::uint32_t bits,
                             const bool after_run = false) {
            request.aux_writes.push_back({index, lib, offset, mask, bits, after_run ? 1u : 0u});
        };
        const auto put_float = [&](const std::uint16_t offset, const float v, const bool after_run = false) {
            std::uint32_t bits = 0;
            std::memcpy(&bits, &v, sizeof bits);
            put(offset, ~0u, bits, after_run);
        };
        // Bit 4 every step where there is a КЛУБ (the КЛУБ clears and sets
        // it, PB_SETUP 2); without one (a ВЛ85 with САУТ alone, PB_SETUP 1) it
        // is the train's DLL's: cleared here, the recorder took the ALSN as
        // unpowered and whistled from the start, its РБ and РБС refused
        // (testers 2026-11-27). Bit 1 only when the КЛУБ wrote it (its trip,
        // an answer, the ЭПК key off): set by Brakes.dll's other parts, it
        // stays theirs.
        if (car->parameters.settings.setup & 2) put(32, 4u, car->out.safety_powered ? 4u : 0u);
        if (car->out.epk_bit_written) put(32, 1u, s.epk_bit ? 1u : 0u);
        put(8, ~0u, s.flags); // ТСКБМ's request (0x10) too: openRTS's
        put(4, 0x600u | 0x8u | 0x2000u | 0x400000u, s.device); // КОН, its vent; ТСКБМ on, its whistle, its warning
        put_float(24, s.timer);
        put_float(12, s.tskbm_timer); // ТСКБМ's timer (the screens, the train's DLLs)
        // The ЭПК part's last aspect: a float, 0 unpowered, every step the
        // ALSN is on (docs/reverse/brakes-dll.md §6).
        put_float(48, static_cast<float>(s.epk_aspect));
        // The limit and the next target after that Run: САУТ (0x4022A0)
        // runs in it before the КЛУБ and reads them as _ALSN gave them this
        // step; Brakes.dll's КЛУБ puts its own there after.
        put_float(80, s.limit, true);
        put_float(116, s.target_speed, true);
        put_float(120, s.target_distance, true);
        put_float(140, s.permitted);
        put_float(144, s.signal_metres);
        put(148, ~0u, s.white_speed);
        put(160, ~0u, s.track);
        put(164, ~0u, s.driver);
        put(168, ~0u, s.train_number);
        put(172, ~0u, s.axles);
        put(176, ~0u, s.wagons);
        put(180, ~0u, s.mass);
        put(240, ~0u, s.alsen_table);
        put(244, ~0u, s.alsen_count);
        // САУТ's: its "on", its braking (the train's DLLs cut
        // traction), its flags beside the КЛУБ's,
        // timers, target, speed shown (the ЧС7's, 2ЭС6's, ЭП1М's screens) and
        // distance.
        if (car->parameters.settings.setup & 1) {
            put(4, 0x40u, s.device);
            put(32, 8u, s.saut_braking ? 8u : 0u);
            put(88, ~0u, s.limit_marks | s.saut_flags);
            put_float(92, s.saut_display_timer);
            put_float(96, s.saut_reminder);
            put_float(100, s.saut_target);
            put_float(104, s.saut_mode_distance);
            put_float(108, s.saut_mode_start);
            put_float(112, s.saut_mode_time);
            put(124, ~0u, s.saut_aspect);
            put_float(252, s.saut_coefficient_timer);
            put_float(256, s.saut_shown);
            put_float(260, s.saut_stop_timer);
            put_float(288, s.saut_clock);
            put_float(292, s.saut_caught);
            put_float(308, s.saut_distance);
        }
    }
    // Its screens read what Brakes.dll's other parts keep (ТСКБМ's timer,
    // САУТ's distance, the ЭП20's var + 296): the library's variables back.
    if (klub_working_) request.want_aux_vars = 1;
}

// Each car's driven car of its locomotive's sections: next to a driven
// one (LocoFlags 1) the cars its DLL took (LocoFlags 0x10 without 1), in
// its train (Outputs::section_master).
void LegacyConsist::sections_after() {
    const auto& cars = outputs_->cars;
    auto& master = outputs_->section_master;
    master.assign(cars.size(), -1);
    if (outputs_->section_brake.size() != cars.size()) outputs_->section_brake.assign(cars.size(), {});
    const auto taken = [&](const std::size_t k) { return cars[k].has_engine && (cars[k].loco_flags & 0x11u) == 0x10u; };
    for (std::size_t t = 0; t + 1 < train_first_.size(); ++t) {
        const std::size_t first = train_first_[t], end = (std::min)(train_first_[t + 1], cars.size());
        // Each taken car goes to the nearest driven car along its run of
        // taken cars: two locomotives coupled cab to cab (their taken
        // sections side by side) each keep their own (testers 2026-12-02:
        // the rear engine's 254 braked the front one's second section,
        // the front one's only its cab's).
        std::vector<std::size_t> distance(end - first, static_cast<std::size_t>(-1));
        for (std::size_t i = first; i < end; ++i) {
            if (!cars[i].has_engine || !(cars[i].loco_flags & 1u)) continue;
            const auto claim = [&](const std::size_t k, const std::size_t d) {
                if (d < distance[k - first]) {
                    distance[k - first] = d;
                    master[k] = static_cast<std::int32_t>(i);
                }
            };
            for (std::size_t k = i + 1; k < end && taken(k); ++k) claim(k, k - i);
            for (std::size_t k = i; k-- > first && taken(k);) claim(k, i - k);
        }
    }
}

void LegacyConsist::klub_after(const StepRequest& request, const LegacyWorld& world) {
    outputs_->klub_vent.assign(outputs_->cars.size(), 0);
    if (!klub_working_) return;
    const std::size_t first = train_first_.size() > 1 ? train_first_[0] : 0;
    const std::size_t end = train_first_.size() > 1 ? train_first_[1] : 0;
    // The leading car (dllhost Host::signals: the train's front as it runs).
    const std::size_t leading = request.train_direction ? first : (end > first ? end - 1 : first);
    // Its signals: ahead of the train's front, or, driven from the rear
    // cab (the train runs the other way, RTS train +4 bit 0x40), the chain
    // behind its rear, as RTS's rear pass gives them (testers 2026-11-28:
    // from an ЭП2Д's rear cab the КЛУБ read the signals behind the driver,
    // КЖ for good).
    std::vector<simulation::KlubSignal> signals;
    // Another train standing between the engine and a signal: the codes
    // come from the signal's end of the block and its first wheels shunt
    // them, none reach the engine (the real rules; testers 2026-12-17: on a
    // track a train occupied in front of the coding signal the КЛУБ took
    // its codes).
    // Where the rails are coded and the block ends nearer than that train, at
    // a border without a mast, the code comes from there.
    const auto& rail = world.rails.from(!request.train_direction);
    float other = request.train_direction ? world.other_train_ahead : world.other_train_behind;
    if (rail.given && rail.border >= 0.0f && other > rail.border) other = -1.0f;
    for (const auto& g : request.train_direction ? request.alsn_ahead : request.alsn_behind) {
        simulation::KlubSignal k;
        k.distance = g.distance;
        std::memcpy(k.aspect, g.aspect, sizeof k.aspect);
        k.flags = g.flags;
        if (other >= 0.0f && g.distance > other && simulation::klub_real_rules()) k.flags |= 0x10u;
        k.speed_limit = g.speed_limit;
        k.unit = g.unit; // the ЭК's target found by it (KlubState::stop_beyond)
        const auto& shunting = request.train_direction ? world.shunting_ahead : world.shunting_behind;
        k.shunting = std::find(shunting.begin(), shunting.end(), g.distance) != shunting.end();
        signals.push_back(k);
    }
    // The route's limit at the front: the КЛУБ holds a rise for the entered
    // length itself (testers 2026-12-20: given the one that waits for the
    // rear, a 2ЭС6 of 1000 m held it a train length too long).
    float limit = -1.0f;
    for (const float v : {world.route_head_limit, request.signal.limit, request.event.limit})
        if (v >= 0.0f && (limit < 0.0f || v < limit)) limit = v;
    // The screen's track items (RTSGetTrackItems: under the train, then ahead
    // and behind outward) and the target signal's name.
    std::vector<simulation::KlubTrackItem> items;
    const auto add_item = [&world](std::vector<simulation::KlubTrackItem>& list, const std::uint32_t index, const float distance,
                                   const std::uint16_t pos) {
        if (!world.tdb || index >= world.tdb->items.size()) return;
        const auto spec = item_spec(world.tdb->items[index], world.route_speed_limit, world.limits_without_tolerance);
        if (spec.type < 2 || spec.type > 5) return;
        simulation::KlubTrackItem item;
        item.type = static_cast<std::uint8_t>(spec.type);
        item.distance = distance;
        item.pos = pos;
        item.name = spec.type == 3 ? spec.station : spec.name;
        item.flags = spec.flags;
        item.value = spec.value;
        list.push_back(std::move(item));
    };
    if (world.tdb) {
        for (const auto& e : world.track_items) add_item(items, e.item, e.distance, e.pos);
        std::stable_sort(items.begin(), items.end(), [](const auto& a, const auto& b) {
            const int ra = (a.pos & 4) ? 0 : 1, rb = (b.pos & 4) ? 0 : 1;
            return ra != rb ? ra < rb : a.distance < b.distance;
        });
    }
    // The target signal's name from the driver's cab end too (the rear chain
    // driven from the rear cab: before, the front's, 2026-11-29).
    std::u16string signal_name;
    const auto& named = request.train_direction ? request.alsn_ahead : request.alsn_behind;
    if (world.route_database) {
        for (const auto& g : named) {
            if (!request.train_direction && !(g.flags & 1u)) continue; // the rear's first train signal
            const auto unit = g.unit;
            if (unit >= 0 && static_cast<std::size_t>(unit) < world.route_database->signal_units.size())
                signal_name = u16(world.route_database->signal_units[static_cast<std::size_t>(unit)].name);
            break;
        }
    }
    for (std::size_t i = first; i < end && i < cars_.size() && i < outputs_->cars.size() && i < request.cars.size(); ++i) {
        const auto found = klub_.find(cars_[i].key);
        if (found == klub_.end() || !found->second || !found->second->on) continue;
        auto& car = *found->second;
        auto& out = outputs_->cars[i];
        const auto& input = request.cars[i];
        const auto& p = car.parameters;
        const bool first_step = car.switches.empty();
        if (first_step) car.switches = out.switches; // the first step: as they stand
        const auto state_in = [](const std::vector<SwitchState>& list, const std::int32_t id) {
            return id >= 0 && static_cast<std::size_t>(id) < list.size() ? list[static_cast<std::size_t>(id)].state : 0u;
        };
        const auto on = [&](const std::int32_t id) { return state_in(car.switches, id) != 0; };
        const auto moved = [&](const std::int32_t id) { return id >= 0 && state_in(car.switches, id) != state_in(out.switches, id); };
        const bool flipped = (input.flags & 1u) != 0;
        simulation::KlubInputs in;
        in.dt = request.dt;
        in.speed = flipped ? -input.velocity : input.velocity;
        in.signals = signals;
        in.rail = rail;
        // The cab's own next signal: the front's, or from the rear cab the
        // first train signal of the rear pass (RTS: the last car's
        // Cabin::Signal when the train runs the other way).
        const dllhost::SignalInput* rear_first = nullptr;
        if (!request.train_direction)
            for (const auto& g : request.alsn_behind)
                if (g.flags & 1u) {
                    rear_first = &g;
                    break;
                }
        if (i == leading && !request.train_direction && rear_first) {
            const auto& g = *rear_first;
            in.cab_signal.distance = g.distance;
            std::memcpy(in.cab_signal.aspect, g.aspect, sizeof in.cab_signal.aspect);
            in.cab_signal.flags = g.flags;
            in.cab_signal.speed_limit = g.speed_limit;
        } else if (i == leading && !request.train_direction) {
            in.cab_signal = {};
            in.cab_signal.speed_limit = -1.0f;
        } else if (i == leading && !request.signals_ahead.empty()) {
            const auto& g = request.signals_ahead.front();
            in.cab_signal.distance = g.distance;
            std::memcpy(in.cab_signal.aspect, g.aspect, sizeof in.cab_signal.aspect);
            in.cab_signal.flags = g.flags;
            in.cab_signal.speed_limit = g.speed_limit;
        } else {
            in.cab_signal = {};
            in.cab_signal.aspect[0] = i == leading ? 0u : 8u;
            in.cab_signal.speed_limit = -1.0f;
        }
        in.cars_ahead = i != leading;
        in.limit = limit;
        in.next_limit = request.next_limit;
        in.next_limit_distance = request.next_limit_distance;
        // Powered unless one of its switches is there and at 0 (Brakes.dll
        // 0x4015A4: a switch the cab has not counts as on).
        in.powered = true;
        for (const auto id : p.power) {
            const bool there = id >= 0 && static_cast<std::size_t>(id) < car.switches.size();
            in.powered = in.powered && (!there || on(id));
        }
        // Brakes.dll's variables after this step (klub_before asks for them):
        // what its other parts keep (САУТ, ТСКБМ).
        const int brakes = aux_library(i, "BRAKES");
        const auto var_at = [&](const std::size_t offset, const float otherwise) {
            if (brakes < 0 || static_cast<std::size_t>(brakes) >= out.aux_vars.size()) return otherwise;
            const auto& var = out.aux_vars[static_cast<std::size_t>(brakes)].var;
            return offset / 4 < var.size() ? var[offset / 4] : otherwise;
        };
        const auto var_bits = [&](const std::size_t offset) {
            std::uint32_t u = 0;
            const float v = var_at(offset, 0.0f);
            std::memcpy(&u, &v, sizeof u);
            return u;
        };
        // The cabs: the working one's devices; the РБ, the РБС and the ЭПК
        // key of any (Brakes.dll's Switched goes through them all), the
        // ЭПК key last turned setting Engine::ALSNOn.
        const int working = p.working_cab(car.switches);
        const auto& wc = p.cabs[static_cast<std::size_t>(working < 0 ? 0 : working)];
        if (first_step) {
            car.alsn_on = false;
            for (const auto& c : p.cabs) car.alsn_on = car.alsn_on || on(c.epk_key);
        }
        in.epk_key = car.alsn_on;
        in.rb_held = false;
        for (const auto& c : p.cabs) {
            in.rb_held = in.rb_held || on(c.rb);
            in.rbs_held = in.rbs_held || on(c.rbs);
            in.rb = in.rb || moved(c.rb);
            in.rbs = in.rbs || moved(c.rbs);
            if (moved(c.epk_key)) {
                in.epk_key_turned = true;
                in.epk_key_to = state_in(out.switches, c.epk_key) != 0;
            }
        }
        if (in.epk_key_turned) car.alsn_on = in.epk_key_to;
        // ТСКБМ's switch of any cab.
        for (const auto& c : p.cabs) in.tskbm = in.tskbm || on(c.tskbm);
        in.alsn_on = out.engine.alsn_on;
        // Any switch of the car moved (Switched): ТСКБМ's timer again.
        for (std::size_t k = 0; k < out.switches.size() && !in.switched; ++k)
            in.switched = k < car.switches.size() && car.switches[k].state != out.switches[k].state;
        // САУТ goes on in Brakes.dll: its own "on" and its permitted
        // speed.
        in.saut = (var_bits(4) & 0x40u) != 0;
        in.saut_permitted = var_at(256, 0.0f);
        // САУТ's "announced": the РБ lets it go in Brakes.dll's
        // vigilance, still loaded; openRTS's
        // САУТ puts it there before Run and only sets it.
        if ((p.settings.setup & 1) && !(var_bits(88) & 0x20000u)) car.state.saut_flags &= ~0x20000u;
        // The way the train runs as the player's cab faces (RTS train +4
        // bit 0x40: the car's turn, its Cabin ( x 1 ), a rear desk): the
        // КЛУБ's "reversed" (var + 4 0x800), by which its screen and САУТ
        // take the items ahead or behind (testers 2026-12-01: from the
        // 2ЭС4К's "b" section, its cab turned in a car that is not, САУТ
        // named crossings and platforms once past them).
        if (request.train_direction) car.state.device &= ~simulation::klub_device::reversed;
        else car.state.device |= simulation::klub_device::reversed;
        // openRTS's САУТ (PB_SETUP 1) in the КЛУБ's step: what it reads.
        std::vector<simulation::SautInputs::Cab> saut_cabs;
        if (p.settings.setup & 1) {
            auto& u = in.saut_in;
            u.own = true;
            u.powered = true;
            for (const auto id : p.saut_power) u.powered = u.powered && (id < 0 || static_cast<std::size_t>(id) >= car.switches.size() || on(id));
            u.high = p.saut_mode || (p.saut_mode_switch >= 0 && state_in(car.switches, p.saut_mode_switch) == p.saut_mode_on);
            u.clock = (p.settings.setup & 16) != 0;
            u.acceleration = input.acceleration;
            u.cylinder = input.brake_cylinder;
            u.ept = (out.engine.systems & 2u) != 0;
            u.brake_bits = var_bits(4) & 0x180u;
            u.reverser = out.engine.reverse;
            u.traction = out.engine.throttle != 0;
            u.equalising = out.engine.equalising;
            u.milepost = out.engine.milepost; // Engine::CurrentMilepost (simulation/milepost.hpp)
            u.signal_name = signal_name; // Cabin::Signal's (+136) RTSSignalData name
            u.items = items;
            // The items are the train's (ahead of its front, behind its
            // rear): the way the player's cab faces picks them, through the
            // КЛУБ's "reversed" below, not the car's turn again.
            u.flipped = false;
            u.keys = car.saut_keys;
            for (std::size_t c = 0; c < p.cabs.size(); ++c)
                saut_cabs.push_back({.working = static_cast<int>(c) == working,
                                     .on = on(p.cabs[c].saut),
                                     .os = on(p.cabs[c].saut_os) || on(p.cabs[c].klub_saut_os),
                                     .cassette = on(p.cabs[c].cassette),
                                     .turned_on = moved(p.cabs[c].saut) && state_in(out.switches, p.cabs[c].saut) != 0,
                                     .rb_moved = moved(p.cabs[c].rb)});
            u.cabs = saut_cabs;
            u.flip = p.flip;
        }
        in.wheelslip = input.wheelslip != 0;
        in.cylinder = (std::max)(input.brake_cylinder, input.independent);
        in.day_time = request.day_time;
        in.cassette = on(wc.cassette);
        in.keys = car.keys;
        in.alsn_frequency = world.alsn_frequency;
        // openRTS's map in the leading cab: the entered track's target.
        std::u16string target_name = signal_name;
        // The entered track's way's objects (KlubScreenInputs::way_items),
        // both ways' bits: the way runs from the driven end.
        std::vector<simulation::KlubTrackItem> way_items;
        bool way_known = false;
        std::optional<simulation::MilepostState> way_milepost; // EkTarget::milepost
        // К1s entered since the last step (KlubState::branch_entries): the map's to take or refuse.
        const std::uint32_t branch_commands = car.state.branch_entries - car.ek_branch_entries;
        car.ek_branch_entries = car.state.branch_entries;
        if (world.electronic_map && i == leading) {
            // A track entered (the same number too): the map starts afresh
            // for it, keeping what a number entered on the way needs (the
            // route the train is on, rule 14; the track left, rule 13; the
            // direction), as the tests drive it. It was wiped: rule 14 never
            // came in the game (testers 2026-12-09).
            if (car.state.track_entries != car.ek_entries) {
                car.ek.number = ~0u;
                car.ek_entries = car.state.track_entries;
            }
            car.ek.branch_requests += branch_commands;
            auto target = world.electronic_map(car.state.track & 0x7Fu, car.ek);
            // Its sign entered wrong, till step_klub() puts it right: the
            // entered track's signal the other way (testers 2026-12-28).
            if (simulation::klub_real_rules() && world.electronic_map_other_way && simulation::klub_sign_back(car.state, car.ek.parity, in.powered))
                target = world.electronic_map_other_way(car.state.track & 0x7Fu, car.ek, std::move(target));
            way_known = target.objects_known;
            way_milepost = target.milepost;
            for (const auto& o : target.objects) {
                const auto metres = static_cast<float>(o.distance);
                if (o.item < 0) way_items.push_back({.type = simulation::klub_switch_item, .distance = metres, .pos = 3});
                else add_item(way_items, static_cast<std::uint32_t>(o.item), metres, 3);
            }
            // К1's answer (testers 2026-12-23; the real КЛУБ-У's screen not
            // known to show it: the log alone).
            switch (target.branch) {
            case simulation::EkBranch::none: break;
            case simulation::EkBranch::taken:
                std::cout << ui::trf("КЛУБ ЭК: К1 taken, the ЭК leads to %s", target.branch_to.c_str()) << std::endl;
                break;
            case simulation::EkBranch::ek_off: std::cout << ui::tr("КЛУБ ЭК: К1 not taken: без ЭК") << std::endl; break;
            case simulation::EkBranch::no_fork: std::cout << ui::tr("КЛУБ ЭК: К1 not taken: no fork here") << std::endl; break;
            case simulation::EkBranch::too_far:
                std::cout << ui::trf("КЛУБ ЭК: К1 not taken: %d m past the exit, more than %d", static_cast<int>(target.branch_past),
                                     static_cast<int>(target.branch_reach))
                          << std::endl;
                break;
            case simulation::EkBranch::one_line: std::cout << ui::tr("КЛУБ ЭК: К1 not taken: one line this way") << std::endl; break;
            }
            // The entered track's way's limits in place of the train's
            // (testers 2026-11-26): the next as the most restrictive one
            // ahead, a switch off the straight 40 km/h from its head on (the
            // КЛУБ lifts it once the train's entered length has run past).
            car.ek_turn_hold = (std::max)(car.ek_turn_hold - std::abs(in.speed) * in.dt, 0.0f);
            if (target.matched && target.way_known) {
                // САУТ does not know the entered track: the limits of the way
                // the train really goes (a tester, 2026-12-31).
                in.saut_in.own_limits = true;
                in.saut_in.limit = in.limit;
                in.saut_in.next_limit = world.strictest_limit;
                in.saut_in.next_limit_distance = world.strictest_distance;
                for (const auto& [d, v] : target.turns) {
                    if (d > 3.0) continue;
                    car.ek_turn_speed = car.ek_turn_hold > 0.0f ? (std::min)(car.ek_turn_speed, v) : v;
                    car.ek_turn_hold = 12.0f;
                }
                if (car.ek_turn_hold > 0.0f) {
                    in.limit = in.limit < 0.0f ? car.ek_turn_speed : (std::min)(in.limit, car.ek_turn_speed);
                    in.limit_switch = in.limit == car.ek_turn_speed; // KlubWhy: the switch's
                }
                float speed = -1.0f, distance = -1.0f;
                for (const auto& [v, d] : target.limits) {
                    if (d <= 0.0 || (in.limit >= 0.0f && v >= in.limit)) continue;
                    if (speed < 0.0f || simulation::limit_need(v, d) < simulation::limit_need(speed, static_cast<double>(distance))) {
                        speed = v;
                        distance = static_cast<float>(d);
                    }
                }
                // None lower: the next one ahead (the screen's target), as the train's way gives it.
                for (const auto& [v, d] : target.limits) {
                    if (speed >= 0.0f || d <= 0.0) continue;
                    speed = v;
                    distance = static_cast<float>(d);
                }
                in.next_limit = speed;
                in.next_limit_distance = distance;
                // A switch's (its turn at that place), not a speed post's.
                for (const auto& [d, v] : target.turns)
                    if (v == speed && std::abs(d - static_cast<double>(distance)) < 0.5) in.next_limit_switch = true;
            }
            in.ek = {.given = true, .matched = target.matched, .has_target = target.has_target, .distance = static_cast<float>(target.distance),
                     .parity = car.ek.parity, .unit = target.unit, .back = target.back};
            if (target.matched && target.has_target && world.route_database && target.unit >= 0
                && static_cast<std::size_t>(target.unit) < world.route_database->signal_units.size())
                target_name = u16(world.route_database->signal_units[static_cast<std::size_t>(target.unit)].name);
            else if (target.matched && target.has_target)
                target_name.clear();
            // The log: the map's answer when it changes (a track entered).
            const std::uint32_t track = car.state.track & 0x7Fu;
            const int mode = target.matched ? 1 : 0;
            const std::uint32_t object = target.has_target ? target.object : ~0u;
            if (track && (track != car.ek_logged_track || mode != car.ek_logged_mode || (mode && object != car.ek_logged_object))) {
                const std::string name = utf16_to_utf8(target_name);
                const int metres = static_cast<int>(target.distance);
                std::cout << (!target.matched     ? ui::trf("КЛУБ ЭК, track %u: без ЭК", track)
                              : !target.has_target ? ui::trf("КЛУБ ЭК, track %u: no signal ahead", track)
                              : name.empty()       ? ui::trf("КЛУБ ЭК, track %u: target signal %u in %d m", track, object, metres)
                                                   : ui::trf("КЛУБ ЭК, track %u: target %s in %d m", track, name.c_str(), metres))
                          << std::endl;
            }
            car.ek_logged_track = track;
            car.ek_logged_mode = mode;
            car.ek_logged_object = object;
        }
        // Switched on with the ЭПК key in (its Init's Switched, or the
        // setting turned on): the КЛУБ's beep.
        if (!car.state.started && in.epk_key) in.epk_key_turned = in.epk_key_to = true;
        // OPENRTS_TEST_KLUB_TRACK=<n> (automated runs): the track entered
        // as if keyed in, once the КЛУБ has none.
        if (static const int test_track = [] {
                const char* text = std::getenv("OPENRTS_TEST_KLUB_TRACK");
                return text ? std::atoi(text) : 0;
            }();
            test_track > 0 && car.state.track == 0)
            car.state.track = static_cast<std::uint32_t>(test_track) & 0x7Fu;
        simulation::step_klub(car.state, p.settings, in, car.out);
        // The log: why the permitted speed is what it is, when that changes
        // (the kind and its speed; a curve's metres run down every step).
        if (i == leading && in.powered) {
            // The frequency the F key chose, and the codes lost or back.
            const auto hz = car.state.frequency;
            if (car.logged_frequency && hz != car.logged_frequency && in.alsn_frequency > 0.0f)
                std::cout << ui::trf("КЛУБ: ALSN frequency %u Hz (the track's %.0f Hz)", hz, static_cast<double>(in.alsn_frequency)) << std::endl;
            car.logged_frequency = hz;
            const bool lost = simulation::klub_codes_lost(car.state);
            if (lost != car.logged_codes_lost) {
                car.logged_codes_lost = lost;
                std::cout << (lost ? ui::trf("КЛУБ: no codes: the ALSN frequency %u Hz is not the track's %.0f Hz", hz, static_cast<double>(in.alsn_frequency))
                                   : ui::trf("КЛУБ: the codes are back (%u Hz)", hz))
                          << std::endl;
            }
            // The commands of the testers' 2026-12-21 rules, taken and over.
            if (car.state.k282 != car.logged_k282) {
                car.logged_k282 = car.state.k282;
                std::cout << (car.state.k282 ? ui::tr("КЛУБ: К282 taken: the signal beyond the yellow one is open, no stop before it")
                                             : ui::tr("КЛУБ: К282 over: the signal passed or the code changed"))
                          << std::endl;
            }
            if (car.state.k280 != car.logged_k280) {
                car.logged_k280 = car.state.k280;
                std::cout << (car.state.k280 ? ui::tr("КЛУБ: К280 taken: on Б after Ж the signal ahead is open, no stop before it")
                                             : ui::tr("КЛУБ: К280 over: the signal passed or a code came"))
                          << std::endl;
            }
            const int why_speed = static_cast<int>(std::lround(car.state.why_speed));
            if (car.state.why != car.logged_why || why_speed != car.logged_why_speed) {
                car.logged_why = car.state.why;
                car.logged_why_speed = why_speed;
                if (const auto text = simulation::klub_why_text(car.state); !text.empty())
                    std::cout << "КЛУБ: допустимая " << static_cast<int>(std::lround(simulation::klub_why_permitted(car.state))) << " — " << text
                              << std::endl;
            }
        }
        // OPENRTS_KLUB_TRACE=1: what the КЛУБ reckons, once a second.
        if (static const bool trace = std::getenv("OPENRTS_KLUB_TRACE") != nullptr; trace && i == leading) {
            static double clock = 0.0, next = 0.0;
            clock += in.dt;
            if (clock >= next) {
                next = clock + 1.0;
                const auto& s = car.state;
                std::fprintf(stderr,
                             "klub trace %.1f s: car %zu v %.1f km/h permitted %.1f (drawn %.1f) limit %.1f target %.1f at %.0f m signal %.0f m "
                             "track %u aspect %u ek %d saut %d km %.3f shown %u rail %d\n",
                             clock, i, std::abs(in.speed) * 3.6, s.permitted, s.drawn_permitted, s.limit, s.target_speed,
                             s.target_distance, s.signal_metres, s.track & 0x7Fu, static_cast<unsigned>(in.cab_signal.aspect[0]),
                             in.ek.matched ? 1 : 0, s.saut_rules ? 1 : 0, static_cast<double>(out.engine.milepost), static_cast<unsigned>(s.signal.aspect[0]),
                             in.rail.given ? static_cast<int>(in.rail.code) : -1);
                std::string power;
                for (const auto id : p.power) power += " " + std::to_string(id) + "=" + std::to_string(state_in(car.switches, id));
                std::fprintf(stderr, "klub trace: powered %d, power switches%s; ЭПК key %d, timer %.1f, flags 0x%x, device 0x%x, КОН %.1f, ТСКБМ %d %.1f, vent %d\n",
                             in.powered ? 1 : 0, power.c_str(), in.epk_key ? 1 : 0, s.timer, s.flags, s.device, s.kon_timer, in.tskbm ? 1 : 0,
                             s.tskbm_timer, car.out.vent ? 1 : 0);
            }
        }
        car.keys.clear();
        car.saut_keys.clear();
        // The screens and the lamps: each cab's (the КЛУБ draws them all).
        car.screens.resize(p.cabs.size());
        simulation::KlubScreenInputs si;
        si.powered = in.powered;
        si.epk_key = in.epk_key;
        si.speed = in.speed;
        // The ТМ gauge as Brakes.dll's last step left it, else the pipe.
        si.pipe = car.last_gauge > 0.0f ? car.last_gauge : (car.last_pipe > 0.0f ? car.last_pipe : input.train_pipe);
        si.cylinder = in.cylinder;
        si.equalising = car.last_ur;
        // The car's own (Wagon::Acceleration, as the speed): the input is
        // towards the train's front, which a cab change turns away from the
        // driver (testers 2026-12-05: speeding up read "-" after it).
        si.acceleration = flipped ? -input.acceleration : input.acceleration;
        si.line_frequency = input.line_frequency;
        si.wheelslip = in.wheelslip;
        si.day_time = request.day_time;
        si.signal_name = target_name;
        si.items = items;
        si.station_names = station_names_;
        si.objects_line = world.klub_objects;
        si.map = in.ek.given;
        si.way_known = way_known;
        si.way_items = way_items;
        for (std::size_t c = 0; c < p.cabs.size(); ++c) {
            si.working_cab = static_cast<int>(c) == working;
            si.direction = p.flip == static_cast<std::int32_t>(c) ? -1 : 1; // PB_FLIP: the cab (from 0) the other way
            si.cassette = on(p.cabs[c].cassette);
            si.cassette_given = p.cabs[c].cassette >= 0;
            // САУТ's braking coefficient, its SAUT_SWID<n> given and on
            // (Brakes.dll's САУТ goes on running: Engine::Flags / 100).
            si.saut_coefficient = p.cabs[c].saut >= 0 && on(p.cabs[c].saut)
                                      ? static_cast<float>((p.settings.setup & 1) ? car.state.saut_coefficient : out.engine.flags) * 0.01f
                                      : -1.0f;
            si.tskbm_timer = car.state.tskbm_shown; // openRTS's ТСКБМ
            si.tskbm_switch = on(p.cabs[c].tskbm);
            si.block_value = var_at(296, 0.0f);
            si.saut_distance = (p.settings.setup & 1) ? car.state.saut_distance : var_at(308, 0.0f);
            si.milepost = way_milepost ? simulation::car_milepost(*way_milepost, input.zord) : out.engine.milepost;
            si.saut_caught = (((p.settings.setup & 1) ? car.state.saut_flags : var_bits(88)) & 0x100u) != 0;
            simulation::draw_klub(car.state, p.settings, si, car.screens[c]);
        }
        car.last_ur = out.engine.equalising;
        car.last_pipe = input.train_pipe;
        car.last_gauge = var_at(28, 0.0f);
        car.switches = out.switches;
        // Its drawing over the outputs (the screen keeps what it drew).
        const auto* cab = i < cabs_.size() ? &cabs_[i] : nullptr;
        const auto display_of = [&](const std::int32_t id) -> const formats::CabDisplay* {
            if (!cab || id < 0) return nullptr;
            for (const auto& dd : cab->displays)
                if (static_cast<std::int32_t>(dd.id) == id) return &dd;
            return nullptr;
        };
        const auto apply = [&](const std::int32_t id, std::span<const simulation::KlubScreenObject> objects) {
            if (id < 0) return;
            const auto* display = display_of(id);
            for (auto& screen : out.screens) {
                if (static_cast<std::int32_t>(screen.display) != id) continue;
                for (std::size_t k = 0; k < objects.size() && k < screen.objects.size(); ++k) {
                    const auto& o = objects[k];
                    auto& g = screen.objects[k];
                    if (o.state_set) g.state = o.state;
                    if (o.value_set) g.value = o.value;
                    if (o.blink_set) {
                        g.fade[1] = 0.0f;
                        g.fade[2] = o.blink;
                    }
                    // A label RTS gives no text buffer (no character width or
                    // length in the cab, screen_object_spec) takes no text.
                    const auto* def = display && k < display->screen.objects.size() ? &display->screen.objects[k] : nullptr;
                    if (o.text_set && k < screen.texts.size() && (!def || (def->char_width[1] > 0.0f && def->max_length > 0))) {
                        auto text = o.text;
                        if (def && text.size() > def->max_length) text.resize(def->max_length);
                        screen.texts[k] = std::move(text);
                    }
                }
            }
        };
        // САУТ's displays (SAUT_DBID, SAUT_DFID) as its step drew them.
        const auto apply_saut = [&](const std::int32_t id, std::span<const simulation::SautObject> objects) {
            std::vector<simulation::KlubScreenObject> as_klub(objects.size());
            for (std::size_t k = 0; k < objects.size(); ++k) {
                as_klub[k].state = objects[k].state;
                as_klub[k].state_set = objects[k].state_set;
                as_klub[k].blink = objects[k].blink;
                as_klub[k].blink_set = objects[k].blink_set;
                as_klub[k].text = objects[k].text;
                as_klub[k].text_set = objects[k].text_set;
            }
            apply(id, as_klub);
        };
        // What this step set over what the cab keeps, then all of it.
        const auto keep = [](auto& kept, const auto& now) {
            for (std::size_t k = 0; k < kept.size() && k < now.size(); ++k) {
                const auto& o = now[k];
                auto& g = kept[k];
                if (o.state_set) {
                    g.state = o.state;
                    g.state_set = true;
                }
                if (o.blink_set) {
                    g.blink = o.blink;
                    g.blink_set = true;
                }
                if (o.text_set) {
                    g.text = o.text;
                    g.text_set = true;
                }
            }
        };
        if (car.saut_screens.size() != car.out.saut_screens.size()) car.saut_screens.assign(car.out.saut_screens.size(), {});
        for (std::size_t c = 0; c < car.out.saut_screens.size(); ++c) {
            keep(car.saut_screens[c].db, car.out.saut_screens[c].db);
            keep(car.saut_screens[c].df, car.out.saut_screens[c].df);
        }
        for (std::size_t c = 0; c < p.cabs.size() && c < car.saut_screens.size(); ++c) {
            apply_saut(p.cabs[c].saut_db, car.saut_screens[c].db);
            apply_saut(p.cabs[c].saut_df, car.saut_screens[c].df);
        }
        for (std::size_t c = 0; c < p.cabs.size(); ++c) {
            const auto& ids = p.cabs[c];
            const auto& drawn = car.screens[c];
            apply(ids.screen, drawn.bil);
            apply(ids.dals, drawn.dals);
            apply(ids.dpom, drawn.dpom);
            for (std::size_t k = 0; k < ids.lamps.size(); ++k) {
                const auto id = ids.lamps[k];
                if (id >= 0 && static_cast<std::size_t>(id) < out.displays.size())
                    out.displays[static_cast<std::size_t>(id)].state = static_cast<std::uint32_t>(drawn.lamps[k]);
            }
            // ТСКБМ's display and lamps, L2's blink (its Fade).
            if (p.settings.setup & 4) {
                apply(ids.tskbm_screen, drawn.tskbm);
                const auto lamp = [&](const std::int32_t id, const std::int8_t lit) {
                    if (id >= 0 && static_cast<std::size_t>(id) < out.displays.size())
                        out.displays[static_cast<std::size_t>(id)].state = static_cast<std::uint32_t>(lit);
                };
                lamp(ids.tskbm_power, drawn.tskbm_power);
                for (std::size_t k = 0; k < 3; ++k) lamp(ids.tskbm_lamps[k], drawn.tskbm_lamps[k]);
                if (const auto l2 = ids.tskbm_lamps[1]; l2 >= 0 && static_cast<std::size_t>(l2) < out.displays.size()) {
                    out.displays[static_cast<std::size_t>(l2)].fade[1] = 0.0f;
                    out.displays[static_cast<std::size_t>(l2)].fade[2] = drawn.tskbm_l2_blink;
                }
            }
        }
        const auto& shown = car.screens.front();
        // The КЛУБ's power lamp and backlight (KLUB_PLAMP, KLUB_TCHNUM: 0
        // when not given) only on an engine with a КЛУБ's screen: the
        // ВЛ80с-1274 has the КПД alone, and its cab's object 0 is the
        // gauges' light (sl_podsv), lit for ever by the КЛУБ's power lamp
        // (testers 2026-11-26; Brakes.dll leaves it).
        const bool has_klub = std::any_of(p.cabs.begin(), p.cabs.end(), [](const auto& c) { return c.screen >= 0; });
        if (has_klub && p.lamp >= 0 && static_cast<std::size_t>(p.lamp) < out.displays.size())
            out.displays[static_cast<std::size_t>(p.lamp)].state = static_cast<std::uint32_t>(shown.lamp);
        if (has_klub && p.backlight >= 0 && static_cast<std::size_t>(p.backlight) < out.tex_changes.size())
            out.tex_changes[static_cast<std::size_t>(p.backlight)] = static_cast<std::uint16_t>(shown.backlight);
        out.cab_aspect = car.state.signal.aspect[0];
        // Its sounds on Brakes.sms in place of Brakes.dll's КЛУБ's.
        const int library = aux_library(i, "BRAKES");
        if (library >= 0 && static_cast<std::size_t>(library) < out.aux_sound.size()) {
            auto& triggers = out.aux_sound[static_cast<std::size_t>(library)].triggers;
            triggers.erase(std::remove_if(triggers.begin(), triggers.end(), klub_sound), triggers.end());
            triggers.insert(triggers.end(), car.out.sounds.begin(), car.out.sounds.end());
        }
        // On the locomotive's SMS too with TRANS_SOUND 1, or the train's DLL
        // asking for it (var + 32 bit 0x100), as Brakes.dll does (0x404B10).
        const bool to_loco = p.trans_sound || (library >= 0 && static_cast<std::size_t>(library) < out.aux_exchange.size() &&
                                               (out.aux_exchange[static_cast<std::size_t>(library)].before & 0x100u));
        if (to_loco) {
            out.sound_ext.insert(out.sound_ext.end(), car.out.sounds.begin(), car.out.sounds.end());
            out.sound_cab.insert(out.sound_cab.end(), car.out.sounds.begin(), car.out.sounds.end());
        }
        outputs_->klub_vent[i] = car.out.vent ? 1 : 0;
        if (outputs_->klub_saut_service.size() != outputs_->cars.size()) outputs_->klub_saut_service.assign(outputs_->cars.size(), 0.0f);
        outputs_->klub_saut_service[i] = car.out.saut_service;
    }
}

// --- openRTS's speed recorder and ALSN vigilance (docs/brakes-dll-replacement.md "The rest", 4) ---

namespace {

// Brakes.dll's recorder sounds (the whistle, a better aspect, the clock's key).
bool recorder_sound(const std::uint16_t c) { return c == 56 || c == 57 || c == 106 || c == 970 || c == 171; }

} // namespace

LegacyConsist::RecorderCar* LegacyConsist::recorder_car(const std::size_t i) {
    if (i >= cars_.size()) return nullptr;
    const auto key = cars_[i].key;
    const auto* definition = cars_[i].definition;
    if (!key || !definition || !definition->engine) return nullptr;
    auto found = recorder_.find(key);
    if (found == recorder_.end()) {
        std::unique_ptr<RecorderCar> made;
        auto parameters = recorder_parameters(*definition->engine);
        if (parameters.own && (parameters.speed1_index >= 0 || parameters.kpd_index >= 0 ||
                               (parameters.settings.mu && parameters.setup_index >= 0))) {
            made = std::make_unique<RecorderCar>();
            made->parameters = std::move(parameters);
            const auto klub = klub_parameters(*definition->engine);
            made->alsn_delay = klub.settings.alsn_delay;
            made->saut_power = klub.saut_power;
            for (const auto& library : definition->engine->aux_libraries) {
                if (!is_brakes_module(library.module)) continue;
                for (const auto& [call, order] : library.calls) made->takes_alsn = made->takes_alsn || call == "alsn";
            }
            made->delay_timer = made->alsn_delay; // _Init: the first change taken a step on
        }
        found = recorder_.emplace(key, std::move(made)).first;
    }
    return found->second.get();
}

void LegacyConsist::recorder_before(StepRequest& request) {
    const bool want = own_klub_ && air_->mode != DllAir::rts;
    const std::size_t first = train_first_.size() > 1 ? train_first_[0] : 0;
    const std::size_t end = train_first_.size() > 1 ? train_first_[1] : 0;
    for (std::size_t i = 0; i < cars_.size(); ++i) {
        auto* car = recorder_car(i);
        if (!car) continue;
        const int library = aux_library(i, "BRAKES");
        // DEFBRAKE.json: this locomotive keeps Brakes.dll's recorder.
        const bool default_brakes = cars_[i].definition && cars_[i].definition->engine && cars_[i].definition->engine->default_brakes;
        const bool on = want && !default_brakes && library >= 0 && i >= first && i < end;
        const auto index = static_cast<std::uint32_t>(i);
        const auto lib = static_cast<std::uint16_t>(library);
        // Its recorder's gate in Brakes.dll: SL_SPEED1 (the needle) or
        // SL_KPDSPD1 (the КПД-3).
        // The МУ's: SL_SETUP without 0x10.
        const bool kpd = car->parameters.settings.kpd, mu = car->parameters.settings.mu;
        const auto speed1 = static_cast<std::uint16_t>(mu ? car->parameters.setup_index : kpd ? car->parameters.kpd_index : car->parameters.speed1_index);
        const float given = mu ? static_cast<float>(car->parameters.settings.setup) : kpd ? car->parameters.kpd_value : car->parameters.speed1;
        if (!on) {
            if (car->on && library >= 0) request.aux_parameters.push_back({index, lib, speed1, given}); // Brakes.dll's back
            car->on = false;
            car->started = false;
            continue;
        }
        car->on = true;
        // Its state put back (a save, the cars handed over in a network
        // game): on from it, not from a fresh Init.
        if (car->resume) {
            car->resume = false;
            car->started = true;
        }
        // Brakes.dll without its recorder (SL_SPEED1 −1: its part of Run
        // skipped); sent every step.
        request.aux_parameters.push_back({index, lib, speed1, mu ? static_cast<float>(car->parameters.settings.setup & ~0x10u) : -1.0f});
        request.want_aux_vars = 1;
        if (!car->started) continue;
        const auto& s = car->state;
        const auto put = [&](const std::uint16_t offset, const std::uint32_t mask, const std::uint32_t bits, const bool after_run = false) {
            request.aux_writes.push_back({index, lib, offset, mask, bits, after_run ? 1u : 0u});
        };
        const auto put_float = [&](const std::uint16_t offset, const float v) {
            std::uint32_t bits = 0;
            std::memcpy(&bits, &v, sizeof bits);
            put(offset, ~0u, bits);
        };
        // What its Run would have left there, for Brakes.dll's Switched and
        // other parts and the train's DLLs: the timers, the aspect seen, the
        // whistle, its flags; the ЭПК's bit after the Run (it clears it first).
        put_float(16, s.kon_timer);
        put_float(20, s.vented);
        put_float(36, s.needle_timer);
        put_float(44, s.periodic);
        put_float(48, s.aspect_seen);
        put_float(52, s.whistle);
        put_float(56, s.blink);
        put(4, simulation::recorder_flag::mask, s.flags);
        put(8, 0x10000000u, s.whistle_flag ? 0x10000000u : 0u);
        put(32, 1u, s.epk_bit ? 1u : 0u, true);
        // The ВК on К: the cab's aspect 2 for the rest of that step.
        if (car->out.cab_aspect >= 0)
            request.aux_writes.push_back({index, lib, 0, 0, static_cast<std::uint32_t>(car->out.cab_aspect), 1u, 1u});
        if (i < request.cars.size()) request.cars[i].alsn_on_word = s.alsn_on ? 1 : 0;
    }
}

void LegacyConsist::epk_watch(const StepRequest& request) {
    // The КЛУБ's ЭПК trip is var + 8's epk_vented (Brakes.dll's and
    // openRTS's КЛУБ keep the same variables, klub.hpp), why it whistled
    // the flags beside it: the testers' reports of a trip had nothing of it
    // in openrts.log (2026-12-01).
    namespace f = simulation::klub_flag;
    namespace d = simulation::klub_device;
    const auto& cars = outputs_->cars;
    epk_vented_.resize(cars.size(), 0);
    for (std::size_t i = 0; i < cars.size(); ++i) {
        const int brakes = aux_library(i, "BRAKES");
        if (brakes < 0 || static_cast<std::size_t>(brakes) >= cars[i].aux_vars.size()) continue;
        const auto& var = cars[i].aux_vars[static_cast<std::size_t>(brakes)].var;
        const auto bits = [&](const std::size_t offset) {
            std::uint32_t u = 0;
            if (offset / 4 < var.size()) std::memcpy(&u, &var[offset / 4], sizeof u);
            return u;
        };
        const auto flags = bits(8), device = bits(4), power = bits(32);
        const bool vented = (flags & f::epk_vented) != 0;
        const bool was = epk_vented_[i] != 0;
        epk_vented_[i] = vented ? 1 : 0;
        if (!vented || was) continue;
        std::string why;
        if (flags & f::tskbm) why = "ТСКБМ: бодрствование не подтверждено";
        // (var + 4's kon comes with every trip: not a cause.)
        else if (device & d::kon_vented) why = "КОН: движение при выключенном ключе ЭПК";
        else if (flags & (f::overspeed | f::over_permitted)) why = "превышение допустимой скорости";
        else if (!(power & 4u)) why = "КЛУБ без питания";
        else if (flags & f::epk_test) why = "проверка ЭПК";
        else if (flags & f::vigilance) why = "бдительность не подтверждена (РБ, РБС)";
        else why = "причина не видна по флагам КЛУБ";
        const float kmh = i < request.cars.size() ? std::abs(request.cars[i].velocity) * 3.6f : 0.0f;
        const auto& file = i < cars_.size() ? cars_[i].file.str() : std::string{};
        char speed[32];
        std::snprintf(speed, sizeof speed, "%.0f", kmh);
        char hex[16];
        std::snprintf(hex, sizeof hex, "%X", flags);
        // In openrts.log (stdout), as the consist's other lines.
        std::cout << "ЭПК сорвал: вагон " << i + 1 << " (" << file << "), КЛУБ " << (own_klub_ ? "openRTS" : "Brakes.dll") << ": " << why
                  << "; скорость " << speed << " км/ч, флаги КЛУБ 0x" << hex << std::endl;
    }
}

void LegacyConsist::recorder_after(const StepRequest& request, const LegacyWorld& world) {
    if (outputs_->klub_vent.size() != outputs_->cars.size()) outputs_->klub_vent.assign(outputs_->cars.size(), 0);
    // Without Brakes.dll the leading cab's aspect is RTS's next train
    // signal's: a white marker before it (a DISTANCE head at RESTRICTING,
    // the routes' "T_Always_W" on crossovers and dead ends) gives Б, as
    // Brakes.dll's ALSN and openRTS's КЛУБ do (klub.cpp; testers
    // 2026-12-18: on the cabs without a КЛУБ the next signal's aspect
    // stayed, as if no marker stood there).
    const std::size_t first = train_first_.size() > 1 ? train_first_[0] : 0;
    const std::size_t end = train_first_.size() > 1 ? train_first_[1] : 0;
    const std::size_t leading = request.train_direction ? first : (end > first ? end - 1 : first);
    // Another train's cars standing before that signal: its first wheels shunt
    // the code, none reaches the engine, as in openRTS's КЛУБ (klub_after;
    // testers 2026-12-25: a ВЛ60 placed before the cars it is to couple to
    // had КЖ in the cab facing them). No code is Б, К after КЖ (alsn below).
    float other = !simulation::klub_real_rules() ? -1.0f : request.train_direction ? world.other_train_ahead : world.other_train_behind;
    // The code of the section itself where openRTS codes the rails, as the КЛУБ
    // takes it: no guess by the signals ahead then.
    const auto& rail = world.rails.from(!request.train_direction);
    const bool coded = rail.given && simulation::klub_real_rules();
    if (coded && rail.border >= 0.0f && other > rail.border) other = -1.0f;
    const bool shunted = other >= 0.0f && !request.signals_ahead.empty() && request.signals_ahead.front().distance > other;
    // The next one a shunting signal: it gives no codes, a КЖ there is taken
    // only by a train come in the train order, as the КЛУБ takes it (testers
    // 2026-12-25: every device on one principle).
    bool shunting = false;
    const auto& shunting_at = request.train_direction ? world.shunting_ahead : world.shunting_behind;
    if (simulation::klub_real_rules()) {
        for (const auto& g : request.train_direction ? request.alsn_ahead : request.alsn_behind) {
            shunting = std::find(shunting_at.begin(), shunting_at.end(), g.distance) != shunting_at.end();
            if (shunting || (g.flags & 1u)) break;
        }
    }
    bool white_marker = false;
    for (const auto& g : request.train_direction ? request.alsn_ahead : request.alsn_behind) {
        if (other >= 0.0f && g.distance > other) break;
        if ((g.flags & 2u) && g.aspect[1] == 2) {
            white_marker = true;
            break;
        }
        if (g.flags & 1u) break;
    }
    const auto run_aspect = [&](const std::size_t i, RecorderCar& car, const std::uint32_t signal) {
        const auto aspect = coded && i == leading ? simulation::coded_aspect(rail.code, signal) : signal;
        if (i == leading && !shunted && aspect >= 3 && aspect <= 7) car.train_order = true;
        const bool none = i == leading && (shunted || (coded ? rail.code == simulation::TrackCode::none : shunting && aspect == 1 && !car.train_order));
        const auto code = car.alsn(none ? 0u : aspect, coded && i == leading);
        return i == leading && white_marker ? 2u : code;
    };
    for (std::size_t i = 0; i < cars_.size() && i < outputs_->cars.size() && i < request.cars.size(); ++i) {
        auto* found = recorder_car(i);
        if (!found || !found->on) continue;
        auto& car = *found;
        auto& out = outputs_->cars[i];
        const auto& input = request.cars[i];
        const auto& p = car.parameters;
        const int brakes = aux_library(i, "BRAKES");
        const auto var_at = [&](const std::size_t offset, const float otherwise) {
            if (brakes < 0 || static_cast<std::size_t>(brakes) >= out.aux_vars.size()) return otherwise;
            const auto& var = out.aux_vars[static_cast<std::size_t>(brakes)].var;
            return offset / 4 < var.size() ? var[offset / 4] : otherwise;
        };
        const auto var_bits = [&](const std::size_t offset) {
            std::uint32_t u = 0;
            const float v = var_at(offset, 0.0f);
            std::memcpy(&u, &v, sizeof u);
            return u;
        };
        const bool flipped = (input.flags & 1u) != 0;
        const float speed = flipped ? -input.velocity : input.velocity;
        if (!car.started) {
            // Brakes.dll's Init's: its random odometer (it ran on this step).
            car.started = true;
            car.state = {};
            car.held_values.clear();
            car.held_states.clear();
            car.state.distance = static_cast<float>(var_at(224, 0.0f) - std::abs(static_cast<double>(speed)) * request.dt);
            // Brakes.dll not loaded: the cab's aspect taken at once, as its
            // Init on a train started on (var + 72 the aspect from the first
            // step); "no code" first made a ВЛ80с with the КПД ask for
            // vigilance standing and whistle on (testers 2026-11-27).
            if (i < stubbed_.size() && stubbed_[i]) {
                car.alsn_after_kzh = false;
                car.accepted_aspect = car.previous_aspect = car.shown_aspect = run_aspect(i, car, out.run_aspect);
                car.delay_timer = 0.0f;
                car.state.aspect_seen = static_cast<float>(car.accepted_aspect);
            }
            // Started on or on the move (a pantograph up, a diesel running):
            // the КПД-3 and the УКБМ powered as Brakes.dll left them (testers
            // 2026-11-25: the ВЛ60ПК's КПД-3 dark, no vigilance, until its
            // switch was turned). Only in the section the driver works (the
            // leading one while nobody has entered a cab): the other section's
            // recorder, powered with its ЭПК key out and its ALSN off, vented
            // the pipe by "the ALSN off on the move" after 12 s running (testers'
            // event check 2026-12-19: a ЧС7 started on stopped itself at 22 km/h).
            const std::size_t worked = player_ < cars_.size() ? player_ : leading;
            if (i == worked && has_power(outputs_->cars)) {
                for (const auto& c : p.settings.cabs) {
                    for (const auto id : {c.kpd_power, c.ukbm_power}) {
                        if (id >= 0 && static_cast<std::size_t>(id) < out.switches.size() && out.switches[static_cast<std::size_t>(id)].state == 0)
                            start_switches_.emplace_back(i, static_cast<std::uint32_t>(id));
                    }
                }
            }
            car.last_var4 = var_bits(4);
            car.last_ep = var_at(40, 0.0f);
            car.switches = out.switches;
        }
        const auto state_in = [](const std::vector<SwitchState>& list, const std::int32_t id) {
            return id >= 0 && static_cast<std::size_t>(id) < list.size() ? list[static_cast<std::size_t>(id)].state : 0u;
        };
        const auto on = [&](const std::int32_t id) { return state_in(car.switches, id) != 0; };
        const auto moved = [&](const std::int32_t id) { return id >= 0 && state_in(car.switches, id) != state_in(out.switches, id); };
        // Every ЭПК key out: the codes taken are forgotten.
        const auto& keyed = p.settings.cabs;
        if (std::any_of(keyed.begin(), keyed.end(), [](const auto& c) { return c.epk_key >= 0; })
            && std::none_of(keyed.begin(), keyed.end(), [&](const auto& c) { return on(c.epk_key); }))
            car.train_order = false;
        std::vector<simulation::RecorderCabInputs> cabs;
        for (const auto& c : p.settings.cabs) {
            simulation::RecorderCabInputs ci;
            ci.epk_key = on(c.epk_key);
            ci.als = on(c.als);
            ci.rb = on(c.rb);
            ci.rbs = on(c.rbs);
            ci.h = on(c.h);
            ci.dvij = on(c.dvij);
            ci.kid = on(c.kid);
            ci.rb_pressed = moved(c.rb) && state_in(out.switches, c.rb) != 0;
            ci.rbs_pressed = moved(c.rbs) && state_in(out.switches, c.rbs) != 0;
            ci.vk_pressed = moved(c.vk) && state_in(out.switches, c.vk) != 0;
            ci.zavod_moved = moved(c.zavod);
            ci.epk_key_moved = moved(c.epk_key);
            ci.epk_key_to = state_in(out.switches, c.epk_key) != 0;
            // The КПД-3's switches and keys.
            ci.kpd_power = on(c.kpd_power);
            ci.kpd_light = on(c.kpd_light);
            ci.ukbm_power = on(c.ukbm_power);
            // The МУ: a power switch not given counts on (Brakes.dll reads -1).
            ci.mu_power = c.mu_power1 < 0 || on(c.mu_power1) || c.mu_power2 < 0 || on(c.mu_power2);
            for (std::size_t b = 0; b < 7; ++b) ci.mu_held[b] = c.mu_keys[b] >= 0 && on(c.mu_keys[b]);
            ci.mu_fast = c.mu_fast >= 0 && on(c.mu_fast);
            ci.mu_cassette = on(c.mu_cassette);
            for (std::size_t b = 0; b < c.kpd_keys.size(); ++b)
                if (moved(c.kpd_keys[b]) && state_in(out.switches, c.kpd_keys[b]) != 0) ci.kpd_pressed |= static_cast<std::uint8_t>(1u << b);
            cabs.push_back(ci);
        }
        // The needle's error: Brakes.dll's (rand / 4096 − 6) × 0.2778 each step.
        car.random = car.random * 22695477u + 1u;
        const auto r = static_cast<int>((car.random >> 16) & 0x7FFFu);
        simulation::RecorderInputs ri;
        ri.dt = request.dt;
        ri.speed = speed;
        ri.cylinder = input.brake_cylinder;
        ri.independent = input.independent;
        ri.main_reservoir = input.main_reservoir;
        ri.reverser = out.engine.reverse;
        ri.traction = out.engine.throttle != 0;
        ri.aspect = var_bits(72); // the cab's after Brakes.dll's ALSN delay
        if (i < stubbed_.size() && stubbed_[i]) {
            // No Brakes.dll: the cab's aspect (Cabin::Signal.Aspect[0], RTS's
            // for the car's cab, as the train's DLL left it, without the ВК's
            // 2 written after: CarOutput::run_aspect) through openRTS's ALSN
            // delay.
            std::uint32_t aspect = run_aspect(i, car, out.run_aspect);
            if (aspect == car.accepted_aspect) {
                car.delay_timer = 0.0f;
            } else if (car.alsn_delay >= car.delay_timer) {
                car.delay_timer += request.dt;
                aspect = car.accepted_aspect;
            } else {
                car.accepted_aspect = aspect;
                car.delay_timer = 0.0f;
            }
            if (aspect == 2 && car.previous_aspect == 1) aspect = 0;
            else car.previous_aspect = aspect;
            ri.aspect = aspect;
            car.shown_aspect = aspect;
        }
        ri.powered = (var_bits(32) & 4u) != 0;
        // САУТ powered: every SAUT_PIT on (a ВЛ85 with САУТ, PB_SETUP 17,
        // whistled on without end: never set, its РБ and РБС refused, testers
        // 2026-11-27).
        ri.saut_powered = true;
        for (const auto id : car.saut_power) ri.saut_powered = ri.saut_powered && (id < 0 || static_cast<std::size_t>(id) >= car.switches.size() || on(id));
        ri.tskbm_on = (car.last_var4 & 8u) != 0;
        ri.bypass = (car.last_var4 & 0x200u) != 0;
        ri.ep_pressure = car.last_ep;
        ri.day_time = request.day_time;
        ri.random = static_cast<float>(static_cast<double>(r / 4096 - 6) * 0.2777777777777777709);
        ri.cabs = cabs;
        ri.acceleration = flipped ? -input.acceleration : input.acceleration;
        ri.tape_recording = request.tape_car == static_cast<std::int32_t>(i);
        ri.milepost = out.engine.milepost;
        {
            const auto now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
            std::tm local{};
            localtime_s(&local, &now);
            ri.date_year = local.tm_year + 1900;
            ri.date_month = local.tm_mon + 1;
            ri.date_day = local.tm_mday;
            ri.date_weekday = local.tm_wday;
        }
        // Engine::ALSNOn as the train's DLL left it: Brakes.dll's recorder
        // reads the shared field. The ТУ2's tu2.dll keeps it 1; with SL_SETUP
        // 0x20 and no ЭПК key Brakes.dll leaves it so, and the "ALSN off on
        // the move" 12 s rule (КОН) never runs. Ours kept its own 0 and vented
        // the pipe 12 s after starting on openRTS's brakes (testers
        // 2026-11-29). Where the DLL does not touch it, it is ours as written
        // before its Run (alsn_on_word).
        car.state.alsn_on = out.engine.alsn_on != 0;
        simulation::step_recorder(car.state, p.settings, ri, car.out);
        simulation::recorder_switched(car.state, p.settings, ri, car.out);
        // OPENRTS_RECORDER_TRACE (a check): each second the recorder's ALSN,
        // the train DLL's ALSNOn, the КОН timer and its vent.
        if (static const bool trace = std::getenv("OPENRTS_RECORDER_TRACE") != nullptr; trace) {
            // A clock of the steps (the first car's), a second's line for each car.
            static double clock = 0.0;
            static std::vector<double> next;
            if (i == 0) clock += request.dt;
            if (next.size() <= i) next.resize(i + 1, 0.0);
            if (clock >= next[i]) {
                next[i] = clock + 1.0;
                std::printf("recorder %zu: t %.1f SL_SETUP %u powered %d dll ALSNOn %u ALSN %d КОН %.1f vent %d speed %.2f"
                            " aspect %u (seen %.0f) periodic %.1f whistle %.0f flags 0x%x\n",
                            i, clock, p.settings.setup, ri.powered ? 1 : 0, static_cast<unsigned>(out.engine.alsn_on), car.state.alsn_on ? 1 : 0,
                            static_cast<double>(car.state.kon_timer), car.out.vent ? 1 : 0, static_cast<double>(ri.speed), ri.aspect,
                            static_cast<double>(car.state.aspect_seen), static_cast<double>(car.state.periodic),
                            static_cast<double>(car.state.whistle), car.state.flags);
            }
        }
        // Brakes.dll's odometer goes on in its Run all the same: the same.
        car.last_var4 = var_bits(4);
        car.last_ep = var_at(40, 0.0f);
        car.switches = out.switches;
        // Its cab objects, as last set.
        for (const auto& [id, v] : car.out.values) car.held_values[id] = v;
        for (const auto& [id, v] : car.out.states) car.held_states[id] = v;
        for (const auto& [id, v] : car.held_values)
            if (id >= 0 && static_cast<std::size_t>(id) < out.displays.size()) out.displays[static_cast<std::size_t>(id)].value = v;
        for (const auto& [id, v] : car.held_states)
            if (id >= 0 && static_cast<std::size_t>(id) < out.displays.size()) out.displays[static_cast<std::size_t>(id)].state = v;
        // The КПД-3's: its lamps' blink, its light's texture, its screens'
        // parts (as last set: the cab keeps them).
        for (const auto& [id, period] : car.out.blinks) car.held_blinks[id] = period;
        for (const auto& [id, v] : car.out.textures) car.held_textures[id] = v;
        for (const auto& part : car.out.screen_parts) {
            auto& kept = car.held_parts[{part.screen, part.part}];
            if (part.text_set) {
                kept.text = part.text;
                kept.text_set = true;
            }
            if (part.state_set) {
                kept.state = part.state;
                kept.state_set = true;
            }
            if (part.blink_set) {
                kept.blink = part.blink;
                kept.blink_set = true;
            }
        }
        for (const auto& [id, period] : car.held_blinks) {
            if (id < 0 || static_cast<std::size_t>(id) >= out.displays.size()) continue;
            out.displays[static_cast<std::size_t>(id)].fade[1] = 0.0f;
            out.displays[static_cast<std::size_t>(id)].fade[2] = period;
        }
        for (const auto& [id, v] : car.held_textures)
            if (id >= 0 && static_cast<std::size_t>(id) < out.tex_changes.size()) out.tex_changes[static_cast<std::size_t>(id)] = v;
        for (const auto& [where, part] : car.held_parts) {
            for (auto& screen : out.screens) {
                if (static_cast<std::int32_t>(screen.display) != where.first) continue;
                const auto k = static_cast<std::size_t>(where.second);
                if (k < screen.objects.size()) {
                    if (part.state_set) screen.objects[k].state = part.state;
                    if (part.blink_set) {
                        screen.objects[k].fade[1] = 0.0f;
                        screen.objects[k].fade[2] = part.blink;
                    }
                }
                if (part.text_set && k < screen.texts.size()) screen.texts[k] = part.text;
            }
        }
        // The cab's lights: the ВК's 2 on К; without Brakes.dll, else the
        // accepted aspect, as its Run leaves the cab (a cab with openRTS's
        // КЛУБ shows the КЛУБ's).
        if (car.out.cab_aspect >= 0) {
            out.cab_aspect = static_cast<std::uint32_t>(car.out.cab_aspect);
        } else if (const auto klub = klub_.find(cars_[i].key);
                   i < stubbed_.size() && stubbed_[i] && !(klub != klub_.end() && klub->second && klub->second->on)) {
            out.cab_aspect = car.shown_aspect;
        }
        // Its sounds on Brakes.sms in place of Brakes.dll's (its Switched's
        // too: they go on Brakes.dll's state as openRTS's put it).
        const auto drop = [](std::vector<std::uint16_t>& triggers) {
            triggers.erase(std::remove_if(triggers.begin(), triggers.end(), recorder_sound), triggers.end());
        };
        if (brakes >= 0 && static_cast<std::size_t>(brakes) < out.aux_sound.size()) {
            auto& triggers = out.aux_sound[static_cast<std::size_t>(brakes)].triggers;
            drop(triggers);
            triggers.insert(triggers.end(), car.out.sounds.begin(), car.out.sounds.end());
        }
        const bool to_loco = p.trans_sound || (brakes >= 0 && static_cast<std::size_t>(brakes) < out.aux_exchange.size() &&
                                               (out.aux_exchange[static_cast<std::size_t>(brakes)].before & 0x100u));
        if (to_loco) {
            drop(out.sound_ext);
            drop(out.sound_cab);
            out.sound_ext.insert(out.sound_ext.end(), car.out.sounds.begin(), car.out.sounds.end());
            out.sound_cab.insert(out.sound_cab.end(), car.out.sounds.begin(), car.out.sounds.end());
        }
        if (car.out.vent) outputs_->klub_vent[i] = 1;
    }
}

// --- Brakes.dll not loaded (docs/brakes-dll-replacement.md "The rest", 7) ---

std::string brakes_dll_kept_reason(const formats::EngineDefinition& e) {
    const auto b = brakes_parameters(e);
    if (!b.present) return "no Brakes.dll";
    if (e.default_brakes) return "content: default brakes";
    if (!b.understood()) return b.unknown;
    const auto k = klub_parameters(e);
    // A car with no vigilance of Brakes.dll's at all (no PB_SETUP, no РБ or
    // ЭПК key: the ЭР9's and ЭР2's cars between the head cars, their brakes
    // only) needs nothing more of it (testers 2026-11-24: one such car kept
    // Brakes.dll loaded for the whole train).
    const bool vigilance = k.setup_index >= 0 || std::any_of(k.cabs.begin(), k.cabs.end(), [](const KlubCabParameters& c) {
        return c.rb >= 0 || c.rbs >= 0 || c.epk_key >= 0;
    });
    const auto r = recorder_parameters(e);
    // A cab without the КЛУБ: its vigilance is the speed recorder's
    // (openRTS's, with the ALSN delay; the КПД-3's too; 2026-11-24).
    const bool klub = k.present && k.setup_index >= 0 && (k.settings.setup & 2u);
    const std::uint32_t setup = k.setup_index >= 0 ? k.settings.setup : 0u; // 7 when not given
    // САУТ (PB_SETUP 1) and ТСКБМ (4) are openRTS's in its КЛУБ's step
    // without the КЛУБ too.
    (void)setup;
    const bool by_recorder = r.present && r.own;
    if (vigilance && !klub && !by_recorder) return "no КЛУБ";
    return {};
}

void LegacyConsist::set_without_brakes_dll(const bool on) noexcept { without_brakes_dll_choice = on; }

void LegacyConsist::set_prefer_64bit_dlls(const bool on) noexcept { prefer_64bit_dlls_choice = on; }
void LegacyConsist::set_own_savpe(const bool on) noexcept { own_savpe_choice = on; }
bool LegacyConsist::own_savpe() noexcept { return own_savpe_choice.load(); }
bool LegacyConsist::is_savpe_module(const std::string& module) {
    const auto m = core::fold_case(module);
    for (const char* name : {"usavp.dll", "usavp_64.dll"}) {
        const std::string n = name;
        if (m == n || (m.size() > n.size() && m.ends_with(n) && (m[m.size() - n.size() - 1] == '/' || m[m.size() - n.size() - 1] == '\\')))
            return true;
    }
    return false;
}

bool LegacyConsist::is_savpe_library(const formats::AuxLibraryDefinition& library) {
    return is_savpe_module(library.module) && simulation::savpe_controls(library.parameters).any();
}

bool LegacyConsist::has_savpe(const formats::EngineDefinition& engine) {
    return std::any_of(engine.aux_libraries.begin(), engine.aux_libraries.end(), [](const auto& library) { return is_savpe_library(library); });
}

bool LegacyConsist::is_informer_library(const formats::AuxLibraryDefinition& library) {
    return is_savpe_module(library.module) && simulation::savpe_informer(library.parameters);
}

bool LegacyConsist::has_informer(const formats::EngineDefinition& engine) {
    return !has_savpe(engine) &&
           std::any_of(engine.aux_libraries.begin(), engine.aux_libraries.end(), [](const auto& library) { return is_informer_library(library); });
}

bool LegacyConsist::savpe_runs_other_devices(const formats::EngineDefinition& engine) {
    for (const auto& library : engine.aux_libraries) {
        if (!is_savpe_library(library)) continue;
        // The САВПЭ's own keys are all USAVP_<name> (savpe_controls); any
        // other names a device of the DLL's alone (ITP_*, PMU_*).
        for (const auto& p : library.parameters)
            if (!core::fold_case(p.name).starts_with("usavp_")) return true;
    }
    return false;
}

void LegacyConsist::refresh_stubbed() {
    stubbed_.assign(cars_.size(), 0);
    stubbed_count_ = 0;
    if (!without_brakes_dll_ && forced_stub_.empty()) return;
    for (std::size_t i = 0; i < cars_.size(); ++i) {
        const auto* d = cars_[i].definition;
        if (!d || !d->engine || d->engine->default_brakes || aux_library(i, "BRAKES") < 0 || !brakes_dll_all_ours(*d->engine))
            continue;
        // On the 64-bit host a car whose Brakes.dll has no 64-bit build.
        if (!without_brakes_dll_ && !forced_stub_.contains(cars_[i].key)) continue;
        stubbed_[i] = 1;
        ++stubbed_count_;
    }
    if (stubbed_count_ == 0) return;
    // Brakes.dll is not there to go back to: openRTS's КЛУБ and brakes on
    // the realistic air for good.
    own_klub_ = true;
    air_->own_brakes = true;
    if (air_->mode == DllAir::rts) air_->mode = DllAir::own_valve;
}

bool LegacyConsist::stub_lock_refuses(const std::size_t at, const std::uint32_t id) const {
    if ((id & dllhost::screen_click_flag) != 0 || at >= stubbed_.size() || !stubbed_[at] || at >= cars_.size()) return false;
    const auto* d = cars_[at].definition;
    if (!d || !d->engine || !outputs_ || !outputs_->valid || at >= outputs_->cars.size()) return false;
    const auto found = stub_cars_.find(cars_[at].key);
    const float pipe = found != stub_cars_.end() ? found->second.pipe : 0.0f;
    return brake_lock_refuses(brakes_parameters(*d->engine), outputs_->cars[at].switches, id, pipe);
}

// What Brakes.dll's Run kept for the train's DLL there, before its Run:
// the "it runs" bit, the distance, the ЭПТ's pressure, the 418's bit, its
// braking positions' bits (САУТ's coefficient); Engine::ALSNOn by the ЭПК key.
void LegacyConsist::stub_before(StepRequest& request, const std::vector<const simulation::Train*>& trains) {
    if (!outputs_) return;
    // The 418 (the train's DLLs cut traction) as openRTS's cab brakes
    // have it, after Brakes.dll's step, on every car they work.
    for (std::size_t i = 0; i < cars_.size() && i < request.cars.size(); ++i) {
        const simulation::EngineDemands* asked = nullptr;
        for (std::size_t t = 0; t + 1 < train_first_.size() && t < trains.size(); ++t)
            if (trains[t] && i >= train_first_[t] && i < train_first_[t + 1]) asked = trains[t]->demands_of(i - train_first_[t]);
        const int library = aux_library(i, "BRAKES");
        if (!asked || !asked->cab_brakes || library < 0) continue;
        request.aux_writes.push_back({static_cast<std::uint32_t>(i), static_cast<std::uint16_t>(library), 32, 2u,
                                      asked->cab_brakes->lamp_pipe ? 2u : 0u, 1u});
        // Their gauges on the cab's displays, over Brakes.dll's or in its
        // place: a train's DLL draws a needle of its own after them (the
        // 2ЭС6's ТЦ1 its ТЦ2 less 0.1; without Brakes.dll it stood at 0,
        // testers 2026-12-10).
        if (i < outputs_->own_gauges.size()) {
            for (const auto& [id, value] : outputs_->own_gauges[i]) {
                std::uint32_t bits = 0;
                std::memcpy(&bits, &value, sizeof bits);
                request.aux_writes.push_back({static_cast<std::uint32_t>(i), static_cast<std::uint16_t>(library), id, 0u, bits, 1u, 2u});
            }
            outputs_->own_gauges[i].clear();
        }
    }
    if (stubbed_count_ == 0) return;
    for (std::size_t i = 0; i < cars_.size() && i < stubbed_.size() && i < request.cars.size(); ++i) {
        if (!stubbed_[i]) continue;
        const int library = aux_library(i, "BRAKES");
        if (library < 0) continue;
        const auto index = static_cast<std::uint32_t>(i);
        const auto lib = static_cast<std::uint16_t>(library);
        auto& car = stub_cars_[cars_[i].key];
        const auto put = [&](const std::uint16_t offset, const std::uint32_t mask, const std::uint32_t bits) {
            request.aux_writes.push_back({index, lib, offset, mask, bits, 0u});
        };
        const auto put_float = [&](const std::uint16_t offset, const float v) {
            std::uint32_t bits = 0;
            std::memcpy(&bits, &v, sizeof bits);
            put(offset, ~0u, bits);
        };
        put(4, 0x01000000u, 0x01000000u);
        const auto& input = request.cars[i];
        car.pipe = input.train_pipe; // the 367's lock (stub_lock_refuses) goes by it, as Brakes.dll's by the car's pipe
        car.distance = static_cast<float>(std::abs(static_cast<double>(input.velocity)) * request.dt + car.distance);
        put_float(224, car.distance);
        // openRTS's cab brakes' last step (the train's demands of the car).
        const simulation::EngineDemands* asked = nullptr;
        for (std::size_t t = 0; t + 1 < train_first_.size() && t < trains.size(); ++t)
            if (trains[t] && i >= train_first_[t] && i < train_first_[t + 1]) asked = trains[t]->demands_of(i - train_first_[t]);
        if (asked && asked->cab_brakes) {
            const auto& r = *asked->cab_brakes;
            // Its own EP pressure (BR_MODE 1: its train DLL's requests too).
            put_float(40, r.ep_own_value >= 0.0f ? r.ep_own_value : 0.0f);
            if (r.braking) car.braking = 0x180u;
            else if (car.braking & 0x80u) car.braking &= ~0x80u;
            else car.braking &= ~0x100u;
            put(4, 0x180u, car.braking);
        }
        if (const auto found = klub_.find(cars_[i].key); found != klub_.end() && found->second)
            request.cars[i].alsn_on_word = found->second->alsn_on ? 1 : 0;
    }
}

// Its Switched's sounds: the 395's and 254's handles, the РБ, the РБС, the
// ЭПК key, on Brakes.sms and with TRANS_SOUND the
// locomotive's.
void LegacyConsist::stub_after() {
    if (stubbed_count_ == 0 || !outputs_) return;
    for (std::size_t i = 0; i < cars_.size() && i < stubbed_.size() && i < outputs_->cars.size(); ++i) {
        if (!stubbed_[i]) continue;
        auto& out = outputs_->cars[i];
        auto& car = stub_cars_[cars_[i].key];
        const auto* d = cars_[i].definition;
        if (!d || !d->engine) continue;
        if (car.switches.empty()) car.switches = out.switches;
        const auto bp = brakes_parameters(*d->engine);
        const auto kp = klub_parameters(*d->engine);
        const auto state_of = [](const std::vector<SwitchState>& list, const std::int32_t id) -> std::int64_t {
            return id >= 0 && static_cast<std::size_t>(id) < list.size() ? static_cast<std::int64_t>(list[static_cast<std::size_t>(id)].state) : -1;
        };
        std::vector<std::uint16_t> sounds;
        for (std::size_t k = 0; k < out.switches.size(); ++k) {
            const auto id = static_cast<std::int32_t>(k);
            const auto now = state_of(out.switches, id);
            if (now == state_of(car.switches, id)) continue;
            for (std::size_t c = 0; c < bp.cabs.size(); ++c) {
                const auto& cab = bp.cabs[c];
                if (cab.valve == id) sounds.push_back((now && now != 6) ? (bp.sounds_130 ? 3917 : 917) : (bp.sounds_130 ? 3918 : 918));
                // The 334's handle clicks as the 395's (2026-12-01: the ЭР9П's
                // round cabs had none): off its 0 and 5 the one, else the other.
                else if (cab.valve334 == id) sounds.push_back((now && now != 5) ? 917 : 918);
                else if (cab.independent == id || cab.independent2 == id) sounds.push_back(bp.sounds_224 ? 3919 : 919);
                const auto* kc = c < kp.cabs.size() ? &kp.cabs[c] : nullptr;
                if (kc && (kc->rb == id || kc->rbs == id)) sounds.push_back(now ? 901 : 902);
                else if (kc && kc->epk_key == id) sounds.push_back(bp.epk_sounds ? 3903 : 903);
            }
        }
        car.switches = out.switches;
        if (sounds.empty()) continue;
        const int brakes = aux_library(i, "BRAKES");
        // The library's own sound (AuxLibrarySound: Brakes.sms), else the
        // engine's cab sound, where Brakes.dll posts them when its library
        // has none (the 2ТЭ10М's and 2ТЭ10В's: the 395's and 254's clicks in
        // their cab .sms; testers 2026-12-02: none with openRTS's brakes).
        bool own_sound = false;
        for (const auto& library : d->engine->aux_libraries) {
            const auto& name = library.name;
            if (name.size() == 6 && std::equal(name.begin(), name.end(), "BRAKES", [](const char a, const char b) {
                    return std::toupper(static_cast<unsigned char>(a)) == b;
                }))
                own_sound = !library.sound.empty();
        }
        if (own_sound && brakes >= 0 && static_cast<std::size_t>(brakes) < out.aux_sound.size()) {
            auto& triggers = out.aux_sound[static_cast<std::size_t>(brakes)].triggers;
            triggers.insert(triggers.end(), sounds.begin(), sounds.end());
        } else if (!bp.trans_sound) {
            out.sound_cab.insert(out.sound_cab.end(), sounds.begin(), sounds.end());
        }
        if (bp.trans_sound) {
            out.sound_ext.insert(out.sound_ext.end(), sounds.begin(), sounds.end());
            out.sound_cab.insert(out.sound_cab.end(), sounds.begin(), sounds.end());
        }
    }
}

void LegacyConsist::klub_save(const std::uint32_t key, std::vector<std::uint8_t>& bytes) const {
    const auto found = klub_.find(key);
    if (found == klub_.end() || !found->second || !found->second->on) return;
    const auto& state = found->second->state;
    const auto at = bytes.size();
    bytes.resize(at + sizeof state + 8);
    std::memcpy(bytes.data() + at, &state, sizeof state);
    const auto size = static_cast<std::uint32_t>(sizeof state);
    std::memcpy(bytes.data() + at + sizeof state, &size, 4);
    std::memcpy(bytes.data() + at + sizeof state + 4, &klub_magic, 4);
}

void LegacyConsist::klub_restore(const std::size_t i, std::vector<std::uint8_t>& bytes) {
    std::uint32_t magic = 0, size = 0;
    if (bytes.size() < 8) return;
    std::memcpy(&magic, bytes.data() + bytes.size() - 4, 4);
    std::memcpy(&size, bytes.data() + bytes.size() - 8, 4);
    if (magic != klub_magic || size + 8 > bytes.size()) return;
    const auto at = bytes.size() - 8 - size;
    if (size == sizeof(simulation::KlubState)) {
        if (auto* car = klub_car(i)) {
            std::memcpy(&car->state, bytes.data() + at, size);
            car->ek_branch_entries = car->state.branch_entries; // its К1s were the map's then, not now
            car->screens.clear();
            car->switches.clear();
            car->resume = true;
        }
    }
    bytes.resize(at);
}

// openRTS's recorder goes with the DLL's state as its КЛУБ does. Until
// 2026-12-07 it did not: an engine given back at a network cut (or loaded)
// started its recorder anew, and the ВЛ10 given back vented its pipe by the
// ЭПК at once.
void LegacyConsist::recorder_save(const std::uint32_t key, std::vector<std::uint8_t>& bytes) const {
    const auto found = recorder_.find(key);
    if (found == recorder_.end() || !found->second || !found->second->on || !found->second->started) return;
    const auto& state = found->second->state;
    const auto at = bytes.size();
    bytes.resize(at + sizeof state + 8);
    std::memcpy(bytes.data() + at, &state, sizeof state);
    const auto size = static_cast<std::uint32_t>(sizeof state);
    std::memcpy(bytes.data() + at + sizeof state, &size, 4);
    std::memcpy(bytes.data() + at + sizeof state + 4, &recorder_magic, 4);
}

void LegacyConsist::recorder_restore(const std::size_t i, std::vector<std::uint8_t>& bytes) {
    std::uint32_t magic = 0, size = 0;
    if (bytes.size() < 8) return;
    std::memcpy(&magic, bytes.data() + bytes.size() - 4, 4);
    std::memcpy(&size, bytes.data() + bytes.size() - 8, 4);
    if (magic != recorder_magic || size + 8 > bytes.size()) return;
    const auto at = bytes.size() - 8 - size;
    if (size == sizeof(simulation::RecorderState)) {
        if (auto* car = recorder_car(i)) {
            std::memcpy(&car->state, bytes.data() + at, size);
            car->resume = true;
        }
    }
    bytes.resize(at);
}

} // namespace openrts::trainplugin
