// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/formats/car_companion.hpp>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>
#include <span>
#include <utility>

#include <openrts/core/virtual_path.hpp>

#include "block_text.hpp"
#include "mirror_word.hpp"

namespace openrts::formats {
namespace {

using detail::add_block;
using detail::blank;
using detail::erase_block;
using detail::extent_of;
using detail::in_quotes;
using detail::low;
using detail::newline_of;
using detail::rts_atof;
using detail::rts_atoi;
using detail::rts_find;
using detail::rts_find_own;
using detail::rts_next;
using detail::rts_quantity;
using detail::rts_space;
using detail::rts_token;
using detail::searched;
using detail::TextRange;

// ---- where each value stands in the files, and how it is written ------------

// How the game reads a value (rolling_stock.cpp), so how it is written.
enum class Reads : std::uint8_t {
    number,   // its leading number; what stands after it is for people
    whole,    // a whole number
    flag,     // 1 or 0
    tonnes,   // its number, in tonnes whatever the unit says
    kilograms, metres, newtons, watts, speed, // with its unit (rts_quantity)
    psi,      // its number in psi; the value is in atm
    pressure, // psi unless it names a unit; the value is in atm
    word,     // a file, a name
    choice,   // a word for the value (`words`)
    bits,     // the words of the value's bits (`words`), all of them the block's one value
    mark,     // the block is there, or it is not
};

// A value's name in the description (a number's: the number) and its word
// in the file; for the bits: the bit and its word.
struct Word {
    std::string_view value, written;
};
constexpr Word car_kinds[] = {{"freight", "Freight"}, {"passenger", "Carriage"}, {"engine", "Engine"}, {"tender", "Tender"}};
constexpr Word engine_kinds[] = {{"electric", "Electric"}, {"diesel", "Diesel"}, {"steam", "Steam"}};
constexpr Word coupler_kinds[] = {{"0", "Automatic"}, {"1", "Bar"}, {"2", "Chain"}};
constexpr Word shoe_kinds[] = {{"unknown", ""}, {"cast_iron", "cast_iron"}, {"composite", "composite"}, {"disc", "disc"}, {"wood", "wood"}};
constexpr Word distributors[] = {{"inferred", ""}, {"483", "483"}, {"292", "292"}, {"305-000", "305-000"}, {"305-001", "305-001"}};
constexpr Word draft_gears[] = {{"file", "none"}, {"sh1tm", "SH-1-TM"}, {"r2p", "R-2P"}, {"r5p", "R-5P"}, {"passenger", "passenger"}};
constexpr Word equipment_bits[] = {{"1", "Triple_valve"}, {"2", "Auxilary_reservoir"}, {"4", "EP_brake"}, {"8", "Handbrake"}, {"16", "Vacuum_brake"}};
constexpr Word system_bits[] = {{"1", "Air_single_pipe"}, {"2", "EP"}, {"4", "Air_twin_pipe"}, {"8", "Vacuum_single_pipe"}};

// A block of a section that a companion holds whole: one value, or several.
struct Entry {
    enum class Where : std::uint8_t {
        anywhere, // the first in the whole text
        section,  // the first in its section
        own,      // the first straight in its section, not inside another block
    };
    std::string_view section; // where a new one goes
    std::string_view block;
    Where where = Where::anywhere;
    std::string_view older;   // read when `block` is not there or empty
    bool pair = false;        // two of them, the car's two couplers
    bool alone = false;       // written with the changed value only: the game reads nothing else of it
    // Blocks read over this one's value (`value` empty: the same is written there).
    struct Over {
        std::string_view block, value;
    };
    std::array<Over, 2> over{};
};

// Which of several a path's number names.
enum class Numbered : std::uint8_t { no, slot, block, inner };

struct Place {
    std::string_view path;  // "#": a number from 1
    std::uint8_t entry;     // of `entries`
    std::string_view inner; // blocks inside it: "Throttle/NumNotches"
    std::uint8_t slot = 0;  // which value of that block
    Reads reads = Reads::number;
    std::string_view unit;  // a number's, for people
    std::span<const Word> words;
    Numbered numbered = Numbered::no;
    bool wide = false;      // a double in the car's data
};

using W = Entry::Where;
constexpr std::string_view wagon = "Wagon", engine = "Engine", extended = "EngExtended";

enum : std::uint8_t {
    e_kind, e_shape, e_freight, e_freight_place, e_size, e_mass, e_wheel_radius, e_wheels, e_raise, e_passengers, e_draft, e_coupling, e_friction, e_adhesion,
    e_derail_height, e_derail_force, e_derail_buffer, e_spring, e_spring_damping, e_sound, e_cab_sound, e_interior, e_cable, e_bus,
    e_equipment, e_system, e_handbrake, e_brake, e_ratio, e_release, e_application, e_charging, e_full_pressure, e_leak, e_shoe, e_own_brake,
    e_distributor, e_sensor, e_tare, e_full,
    e_engine_kind, e_power, e_force, e_continuous, e_velocity, e_current, e_sanding, e_sand_time, e_fuel, e_reservoir, e_reservoir_max, e_restart,
    e_compressor, e_dynamic, e_controllers,
    e_series, e_engines, e_axles, e_slaves, e_engine_cable, e_engine_bus, e_panto_always, e_panto_stop, e_panto_second, e_cooling, e_voltages,
    e_line_current, e_burn_time,
    entry_count
};

constexpr Entry entries[] = {
    {wagon, "Type", W::own},
    {wagon, "RTSWagonShape", W::anywhere, "WagonShape"},
    {wagon, "FreightAnim"},
    {wagon, "ORTSFreightAnimPlace"},
    {wagon, "Size"},
    {wagon, "Mass"},
    {wagon, "WheelRadius"},
    {wagon, "NumWheels"},
    {wagon, "PantographRaiseTime", W::section},
    {wagon, "PassengerCapacity"},
    {wagon, "ORTSDraftGear"},
    {.section = wagon, .block = "Coupling", .pair = true},
    {wagon, "Friction"},
    {wagon, "Adheasion"},
    {wagon, "DerailRailHeight"},
    {wagon, "DerailRailForce"},
    {wagon, "DerailBufferForce"},
    {wagon, "FrameSpringStiffness"},
    {wagon, "FrameSpringDamping"},
    {wagon, "RTSExteriorSound", W::section, "Sound"},
    {engine, "RTSCabinSound", W::section, "Sound"},
    {wagon, "Interior", W::section},
    {wagon, "SMECable", W::section},
    {wagon, "HVBus", W::section},
    {wagon, "BrakeEquipmentType"},
    {wagon, "BrakeSystemType"},
    {wagon, "MaxHandbrakeForce"},
    {.section = wagon, .block = "MaxBrakeForce", .over = {{{"AddBrakeForce", "0"}, {"ScaleBrakeForce", "1"}}}},
    {wagon, "TripleValveRatio"},
    {.section = wagon, .block = "MaxReleaseRate", .over = {{{"RTSMaxReleaseRate", ""}}}},
    {.section = wagon, .block = "MaxApplicationRate", .over = {{{"RTSMaxApplicationRate", ""}}}},
    {wagon, "MaxAuxilaryChargingRate"},
    {wagon, "BrakeCylinderPressureForMaxBrakeBrakeForce"},
    {wagon, "TrainPipeLeakRate"},
    {wagon, "ORTSBrakeShoeType"},
    {wagon, "ORTSBrakeForce"},
    {wagon, "ORTSBrakeDistributor"},
    {wagon, "ORTSBrakeSensor418"},
    {wagon, "WagonEmptyWeight"},
    {wagon, "FreightWeightWhenFull"},
    {engine, "Type", W::own},
    {engine, "MaxPower"},
    {engine, "MaxForce"},
    {engine, "MaxContinuousForce"},
    {engine, "MaxVelocity"},
    {engine, "MaxCurrent"},
    {engine, "Sanding"},
    {engine, "MaxSandingTime"},
    {engine, "MaxDieselLevel"},
    {engine, "AirBrakesMainResVolume"},
    {engine, "AirBrakesMainMaxAirPressure"},
    {engine, "AirBrakesCompressorRestartPressure"},
    {engine, "ORTSCompressorCapacity"},
    {engine, "DynamicBrakesMaximumForce"},
    {.section = engine, .block = "EngineControllers", .alone = true},
    {extended, "LocomotiveSeries", W::section},
    {extended, "NumEngines", W::section},
    {extended, "NumAxles", W::section},
    {extended, "MaxNumSlaveLoco", W::section},
    {extended, "SMECable", W::section},
    {extended, "HVBus", W::section},
    {extended, "AlwaysUsePanto", W::section},
    {extended, "LowerPantoOnStop", W::section},
    {extended, "RaiseSecondPantoWhenSpeedBelow", W::section},
    {extended, "MaxLineCurrentVelocityIncrease", W::section},
    {extended, "WorksOnLineVoltages", W::section},
    {extended, "MaxLineCurrent", W::section},
    {extended, "MaxLineCurrentCatenaryBurnTime", W::section},
};
static_assert(std::size(entries) == entry_count);

using R = Reads;
using N = Numbered;

// Every value a companion keeps, by its path in the car's description
// (simulation/src/car_data.cpp). Not here: name and display_name (the
// file's own), the lamps (put_light), the lists of motors' axles, the
// pantographs never raised (a companion only adds to the file's), and what
// the description calls internal.
constexpr Place places[] = {
    {.path = "kind", .entry = e_kind, .reads = R::choice, .words = car_kinds},
    {.path = "shape", .entry = e_shape, .reads = R::word},
    {.path = "freight_shape", .entry = e_freight, .reads = R::word},
    {.path = "freight_place.x", .entry = e_freight_place, .slot = 0},
    {.path = "freight_place.y", .entry = e_freight_place, .slot = 1},
    {.path = "freight_place.z", .entry = e_freight_place, .slot = 2},
    {.path = "freight_place.yaw", .entry = e_freight_place, .slot = 3},
    {.path = "freight_place.pitch", .entry = e_freight_place, .slot = 4},
    {.path = "freight_place.roll", .entry = e_freight_place, .slot = 5},
    {.path = "width", .entry = e_size, .slot = 0, .unit = "m"},
    {.path = "height", .entry = e_size, .slot = 1, .unit = "m"},
    {.path = "length", .entry = e_size, .slot = 2, .unit = "m"},
    {.path = "mass", .entry = e_mass, .reads = R::tonnes},
    {.path = "wheel_radius", .entry = e_wheel_radius, .unit = "m"},
    {.path = "wheels", .entry = e_wheels, .reads = R::whole},
    {.path = "pantograph_raise_time", .entry = e_raise},
    {.path = "passenger_capacity", .entry = e_passengers},
    {.path = "draft_gear", .entry = e_draft, .reads = R::choice, .words = draft_gears},
    {.path = "couplings.#.type", .entry = e_coupling, .inner = "Type", .reads = R::choice, .words = coupler_kinds, .numbered = N::block},
    {.path = "couplings.#.rigid", .entry = e_coupling, .inner = "CouplingHasRigidConnection", .reads = R::mark, .numbered = N::block},
    {.path = "couplings.#.stiffness_tension", .entry = e_coupling, .inner = "Stiffness", .slot = 0, .unit = "N/m", .numbered = N::block},
    {.path = "couplings.#.stiffness_compression", .entry = e_coupling, .inner = "Stiffness", .slot = 1, .unit = "N/m", .numbered = N::block},
    {.path = "couplings.#.damping_tension", .entry = e_coupling, .inner = "Damping", .slot = 0, .unit = "N/m/s", .numbered = N::block},
    {.path = "couplings.#.damping_compression", .entry = e_coupling, .inner = "Damping", .slot = 1, .unit = "N/m/s", .numbered = N::block},
    {.path = "couplings.#.break_tension", .entry = e_coupling, .inner = "Break", .slot = 0, .unit = "N", .numbered = N::block},
    {.path = "couplings.#.break_compression", .entry = e_coupling, .inner = "Break", .slot = 1, .unit = "N", .numbered = N::block},
    {.path = "couplings.#.r0_tension", .entry = e_coupling, .inner = "r0", .slot = 0, .reads = R::metres, .numbered = N::block},
    {.path = "couplings.#.r0_compression", .entry = e_coupling, .inner = "r0", .slot = 1, .reads = R::metres, .numbered = N::block},
    {.path = "couplings.#.velocity", .entry = e_coupling, .inner = "Velocity", .unit = "m/s", .numbered = N::block},
    {.path = "friction.c1", .entry = e_friction, .slot = 0},
    {.path = "friction.e1", .entry = e_friction, .slot = 1},
    {.path = "friction.transition", .entry = e_friction, .slot = 2},
    {.path = "friction.c2", .entry = e_friction, .slot = 3},
    {.path = "friction.e2", .entry = e_friction, .slot = 4},
    {.path = "adhesion.#", .entry = e_adhesion, .numbered = N::slot},
    {.path = "derail_rail_height", .entry = e_derail_height, .reads = R::metres},
    {.path = "derail_rail_force", .entry = e_derail_force, .reads = R::newtons},
    {.path = "derail_buffer_force", .entry = e_derail_buffer, .reads = R::newtons},
    {.path = "frame_spring_stiffness", .entry = e_spring, .wide = true},
    {.path = "frame_spring_damping", .entry = e_spring_damping, .wide = true},
    {.path = "sound", .entry = e_sound, .reads = R::word},
    {.path = "cab_sound", .entry = e_cab_sound, .reads = R::word},
    {.path = "interior", .entry = e_interior, .inner = "InteriorFile", .slot = 0, .reads = R::word},
    {.path = "interior_flipped", .entry = e_interior, .inner = "InteriorFile", .slot = 1, .reads = R::whole},
    {.path = "interior_sound", .entry = e_interior, .inner = "SoundInt", .reads = R::word},
    {.path = "sme_cable.#", .entry = e_cable, .reads = R::flag, .numbered = N::slot},
    {.path = "hv_bus.#", .entry = e_bus, .reads = R::flag, .numbered = N::slot},
    {.path = "brakes.equipment", .entry = e_equipment, .reads = R::bits, .words = equipment_bits},
    {.path = "brakes.system", .entry = e_system, .reads = R::bits, .words = system_bits},
    {.path = "brakes.max_handbrake_force", .entry = e_handbrake, .reads = R::newtons},
    {.path = "brakes.max_brake_force", .entry = e_brake, .reads = R::newtons},
    {.path = "brakes.triple_valve_ratio", .entry = e_ratio},
    {.path = "brakes.max_release_rate", .entry = e_release, .reads = R::psi},
    {.path = "brakes.max_application_rate", .entry = e_application, .reads = R::psi},
    {.path = "brakes.max_auxiliary_charging_rate", .entry = e_charging, .reads = R::psi},
    {.path = "brakes.cylinder_pressure_for_max_force", .entry = e_full_pressure, .reads = R::psi},
    {.path = "brakes.train_pipe_leak_rate", .entry = e_leak, .reads = R::psi},
    {.path = "brakes.shoe", .entry = e_shoe, .reads = R::choice, .words = shoe_kinds},
    {.path = "brakes.realistic_brake_force", .entry = e_own_brake, .reads = R::newtons},
    {.path = "brakes.distributor", .entry = e_distributor, .reads = R::choice, .words = distributors},
    {.path = "brakes.sensor418", .entry = e_sensor, .reads = R::flag},
    {.path = "brakes.empty_mass", .entry = e_tare, .reads = R::kilograms},
    {.path = "brakes.freight_full_mass", .entry = e_full, .reads = R::kilograms},
    {.path = "engine.kind", .entry = e_engine_kind, .reads = R::choice, .words = engine_kinds},
    {.path = "engine.max_power", .entry = e_power, .reads = R::watts},
    {.path = "engine.max_force", .entry = e_force, .reads = R::newtons},
    {.path = "engine.max_continuous_force", .entry = e_continuous, .reads = R::newtons},
    {.path = "engine.max_velocity", .entry = e_velocity, .reads = R::speed},
    {.path = "engine.max_current", .entry = e_current},
    {.path = "engine.sanding_speed", .entry = e_sanding, .reads = R::speed},
    {.path = "engine.max_sanding_time", .entry = e_sand_time},
    {.path = "engine.max_diesel_level", .entry = e_fuel},
    {.path = "engine.main_reservoir_volume", .entry = e_reservoir},
    {.path = "engine.main_reservoir_max", .entry = e_reservoir_max, .reads = R::pressure},
    {.path = "engine.compressor_restart", .entry = e_restart, .reads = R::pressure},
    {.path = "engine.compressor_capacity", .entry = e_compressor},
    {.path = "engine.dynamic_brake_max_force", .entry = e_dynamic, .reads = R::newtons},
    {.path = "engine.throttle_notches", .entry = e_controllers, .inner = "Throttle/NumNotches", .reads = R::whole},
    {.path = "engine.series", .entry = e_series, .reads = R::word},
    {.path = "engine.num_engines", .entry = e_engines, .reads = R::whole},
    {.path = "engine.num_axles", .entry = e_axles, .reads = R::whole},
    {.path = "engine.max_slaves", .entry = e_slaves, .reads = R::whole},
    {.path = "engine.sme_cable.#", .entry = e_engine_cable, .reads = R::flag, .numbered = N::slot},
    {.path = "engine.hv_bus.#", .entry = e_engine_bus, .reads = R::flag, .numbered = N::slot},
    {.path = "engine.always_use_panto", .entry = e_panto_always, .reads = R::whole},
    {.path = "engine.lower_panto_on_stop", .entry = e_panto_stop, .reads = R::whole},
    {.path = "engine.raise_second_panto_below", .entry = e_panto_second, .reads = R::speed},
    {.path = "engine.line_current_cooling.#", .entry = e_cooling, .numbered = N::slot},
    {.path = "engine.line_voltages.#.min_voltage", .entry = e_voltages, .inner = "LineVoltage", .slot = 0, .numbered = N::inner},
    {.path = "engine.line_voltages.#.max_voltage", .entry = e_voltages, .inner = "LineVoltage", .slot = 1, .numbered = N::inner},
    {.path = "engine.line_voltages.#.min_frequency", .entry = e_voltages, .inner = "LineVoltage", .slot = 2, .numbered = N::inner},
    {.path = "engine.line_voltages.#.max_frequency", .entry = e_voltages, .inner = "LineVoltage", .slot = 3, .numbered = N::inner},
    {.path = "engine.max_line_current", .entry = e_line_current},
    {.path = "engine.max_line_current_burn_time", .entry = e_burn_time},
};

// A path's place, with its number.
struct Spot {
    const Place* place = nullptr;
    const Entry* entry = nullptr;
    std::size_t number = 0; // from 0
    [[nodiscard]] std::size_t block() const noexcept { return place->numbered == N::block ? number : 0; }
    [[nodiscard]] std::size_t inner() const noexcept { return place->numbered == N::inner ? number : 0; }
    [[nodiscard]] std::size_t slot() const noexcept { return place->numbered == N::slot ? number : place->slot; }
};

std::optional<Spot> spot_of(const std::string_view path) {
    // The number in it, if any ("couplings.2.type" -> "couplings.#.type").
    std::string pattern;
    std::size_t number = 0;
    for (std::size_t at = 0; at <= path.size();) {
        const auto dot = (std::min)(path.find('.', at), path.size());
        const auto part = path.substr(at, dot - at);
        std::size_t value = 0;
        const auto [end, wrong] = std::from_chars(part.data(), part.data() + part.size(), value);
        if (!pattern.empty()) pattern += '.';
        if (!part.empty() && wrong == std::errc() && end == part.data() + part.size()) {
            if (value == 0 || value > 1000) return std::nullopt;
            number = value - 1;
            pattern += '#';
        } else {
            pattern += part;
        }
        at = dot + 1;
    }
    for (const auto& place : places) {
        if (place.path != pattern) continue;
        const Spot spot{&place, &entries[place.entry], number};
        if (spot.block() > 1) return std::nullopt;
        return spot;
    }
    return std::nullopt;
}

// ---- finding ----------------------------------------------------------------

// The entry's blocks named `keyword` in `lower`, as the game finds them (a
// pair's two; else the first).
std::vector<TextRange> find_named(const std::string_view lower, const Entry& entry, const std::string_view keyword) {
    std::vector<TextRange> out;
    if (keyword.empty()) return out;
    const auto name = low(keyword);
    TextRange within{0, lower.size()};
    if (entry.where != W::anywhere) {
        const auto section = rts_find(lower, low(entry.section));
        if (!section) return out;
        within = *section;
    }
    const auto first = entry.where == W::own ? rts_find_own(lower, name, within) : rts_find(lower, name, within);
    if (!first) return out;
    out.push_back(*first);
    if (entry.pair)
        if (const auto second = rts_find(lower, name, {first->end, within.end})) out.push_back(*second);
    return out;
}

// The words of a block's own before the blocks inside it.
std::vector<TextRange> words_in(const std::string_view lower, const TextRange block) {
    std::vector<TextRange> out;
    std::size_t at = block.begin;
    while (at < block.end) {
        auto end = at;
        if (lower[end] == '"') {
            ++end;
            while (end < block.end && lower[end] != '"') ++end;
            if (end < block.end) ++end;
        } else {
            while (end < block.end && !rts_space(lower[end]) && lower[end] != '(' && lower[end] != ')') ++end;
        }
        if (end == at) break; // a bracket
        const auto next = rts_next(lower, at, block.end);
        if (next < block.end && lower[next] == '(') break; // a block's keyword
        out.push_back({at, end});
        at = next;
    }
    return out;
}

// The entry as the game reads it from `lower`: its blocks, or the older
// ones in their place; by which keyword they were found.
struct Found {
    std::vector<TextRange> blocks;
    std::string_view keyword;
};
Found read_from(const std::string_view lower, const Entry& entry) {
    Found found{find_named(lower, entry, entry.block), entry.block};
    // An empty word there: the older one is read.
    const bool given = !found.blocks.empty() && !rts_token(lower, found.blocks.front().begin, found.blocks.front().end).empty();
    if (entry.older.empty() || given) return found;
    if (auto older = find_named(lower, entry, entry.older); !older.empty()) return {std::move(older), entry.older};
    return found;
}

// The innermost block a spot's value stands in.
std::optional<TextRange> inner_block(const std::string_view lower, const Spot& spot, TextRange within) {
    auto names = spot.place->inner;
    while (!names.empty()) {
        const auto slash = (std::min)(names.find('/'), names.size());
        const auto name = low(names.substr(0, slash));
        names.remove_prefix((std::min)(slash + 1, names.size()));
        std::size_t from = within.begin;
        std::optional<TextRange> found;
        for (std::size_t i = 0; i <= (names.empty() ? spot.inner() : 0); ++i) {
            found = from < within.end ? rts_find(lower, name, {from, within.end}) : std::nullopt;
            if (!found) return std::nullopt;
            from = found->end + 1;
        }
        within = *found;
    }
    return within;
}

// A value's words in a text the game searches (`as_game`: a car with one
// Coupling has both couplers from it); nullopt: not said. A mark's: empty.
std::optional<std::string> said(const std::string& lower, const Spot& spot, const bool as_game) {
    const auto blocks = read_from(lower, *spot.entry).blocks;
    if (blocks.empty()) return std::nullopt;
    auto nth = spot.block();
    if (nth >= blocks.size()) {
        if (!as_game) return std::nullopt;
        nth = blocks.size() - 1;
    }
    const auto block = inner_block(lower, spot, blocks[nth]);
    if (!block) return std::nullopt;
    if (spot.place->reads == R::mark) return std::string();
    if (spot.place->reads == R::bits) return lower.substr(block->begin, block->end - block->begin);
    const auto words = words_in(lower, *block);
    if (spot.slot() >= words.size()) return std::nullopt;
    const auto at = words[spot.slot()];
    return lower.substr(at.begin, at.end - at.begin);
}

std::string without_quotes(const std::string_view text) {
    std::string out;
    for (const char c : text)
        if (c != '"') out.push_back(c);
    return out;
}

// What a value not given stands as where a later one needs its place.
std::string nothing(const Reads reads) {
    return reads == R::word || reads == R::choice || reads == R::bits ? "\"\"" : "0";
}

// The same to the game: a value not given is one that says nothing.
bool alike(const std::optional<std::string>& a, const std::optional<std::string>& b, const Reads reads) {
    if (reads == R::mark) return a.has_value() == b.has_value();
    const auto plain = [&](const std::optional<std::string>& text) { return without_quotes(low(text.value_or(nothing(reads)))); };
    return plain(a) == plain(b);
}

// ---- writing a value ---------------------------------------------------------

// `value` in decimals, as few as `same` takes for it.
template <typename Same> std::string decimals(const double value, Same&& same) {
    std::string text = "0";
    if (!std::isfinite(value)) return text;
    char buffer[400];
    for (int digits = 1; digits <= 17; ++digits) {
        std::snprintf(buffer, sizeof buffer, "%.*g", digits, value);
        const auto done = std::to_chars(buffer, buffer + sizeof buffer, std::strtod(buffer, nullptr), std::chars_format::fixed);
        if (done.ec != std::errc()) break;
        text.assign(buffer, done.ptr);
        if (same(text)) break;
    }
    return text;
}

// A number as the game reads `word` (lower case) back.
double read_back(const Reads reads, const std::string_view word) {
    switch (reads) {
    case R::tonnes: return rts_atof(word) * 1000.0;
    case R::kilograms:
    case R::metres:
    case R::newtons:
    case R::watts:
    case R::speed: return rts_quantity(word);
    case R::psi: return rts_atof(word) * detail::psi_to_atm;
    case R::pressure: return detail::pressure_atm(word);
    default: return rts_atof(word);
    }
}

std::string number_text(const Place& place, const double value) {
    double scale = 1.0;
    std::string unit(place.unit);
    switch (place.reads) {
    case R::tonnes:
    case R::kilograms: scale = 1000.0, unit = "t"; break;
    case R::metres: unit = "m"; break;
    case R::newtons: scale = 1000.0, unit = "kN"; break;
    case R::watts: scale = 1000.0, unit = "kW"; break;
    case R::speed: scale = 1.0 / 3.6, unit = "km/h"; break;
    case R::psi:
    case R::pressure: scale = detail::psi_to_atm; break;
    default: break;
    }
    return decimals(value / scale, [&](const std::string& digits) {
               const auto back = read_back(place.reads, low(digits + unit));
               return place.wide ? back == value : static_cast<float>(back) == static_cast<float>(value);
           }) +
           unit;
}

// The words of a text separated by blanks and commas.
std::vector<std::string> parts_of(const std::string_view text) {
    std::vector<std::string> out;
    std::string part;
    for (const char c : text) {
        if (rts_space(c) || c == ',' || c == '"') {
            if (!part.empty()) out.push_back(std::exchange(part, {}));
        } else {
            part.push_back(c);
        }
    }
    if (!part.empty()) out.push_back(part);
    return out;
}

// A value in the file's words; nullopt: it has none. `now`: what stands
// there (the bits' words the game does not read are kept).
std::optional<std::string> written(const Place& place, const CarValue& value, const std::string_view now) {
    const auto whole = [&]() -> std::optional<std::int64_t> {
        if (const auto* n = std::get_if<std::int64_t>(&value)) return *n;
        if (const auto* d = std::get_if<double>(&value); d && std::floor(*d) == *d && std::abs(*d) < 1e15) return static_cast<std::int64_t>(*d);
        if (const auto* b = std::get_if<bool>(&value)) return *b ? 1 : 0;
        return std::nullopt;
    };
    const auto* text = std::get_if<std::string>(&value);
    switch (place.reads) {
    case R::mark: return std::string();
    case R::word:
        if (!text) return std::nullopt;
        return in_quotes(*text);
    case R::choice: {
        const auto number = whole();
        const auto name = text ? *text : number ? std::to_string(*number) : std::string();
        for (const auto& word : place.words)
            if (word.value == name) return word.written.empty() ? std::string("\"\"") : std::string(word.written);
        return std::nullopt;
    }
    case R::bits: {
        const auto bits = whole();
        if (!bits || *bits < 0) return std::nullopt;
        std::string all;
        const auto add = [&](const std::string_view word) { all += (all.empty() ? "" : ", ") + std::string(word); };
        std::int64_t left = *bits;
        for (const auto& word : place.words) {
            const auto bit = static_cast<std::int64_t>(rts_atoi(word.value));
            if (*bits & bit) add(word.written);
            left &= ~bit;
        }
        if (left != 0) return std::nullopt;
        // What else stands there and the game does not read is kept.
        for (const auto& part : parts_of(now)) {
            const auto has = [&](const std::string_view word) { return low(part).find(low(word)) != std::string::npos; };
            const bool read = std::any_of(place.words.begin(), place.words.end(), [&](const Word& word) { return has(word.written); }) ||
                              has("electro-pneumatic") || has("auxiliary_reservoir") || has("air_charge_pipe");
            if (!read) add(part);
        }
        return '"' + all + '"';
    }
    case R::whole:
        if (const auto number = whole()) return std::to_string(*number);
        return std::nullopt;
    case R::flag:
        if (const auto number = whole()) return std::string(*number != 0 ? "1" : "0");
        return std::nullopt;
    default: break;
    }
    if (const auto* real = std::get_if<double>(&value)) return number_text(place, *real);
    if (const auto number = whole()) return number_text(place, static_cast<double>(*number));
    return std::nullopt;
}

// ---- the companion's text ----------------------------------------------------

// A block's content with the comments at its ends (rts_find leaves out what
// is blanked there); an empty one stands before its closing bracket.
TextRange as_written(const std::string& text, const std::string_view lower, const TextRange content) {
    auto open = content.begin;
    while (open > 0 && lower[open - 1] != '(') --open;
    auto close = content.end;
    while (close < lower.size() && lower[close] != ')') ++close;
    TextRange out{open, close};
    while (out.begin < out.end && rts_space(text[out.begin])) ++out.begin;
    while (out.end > out.begin && rts_space(text[out.end - 1])) --out.end;
    return out;
}

std::optional<TextRange> section_in(const std::string& text, const std::string_view lower, const std::string_view name) {
    const auto content = rts_find(lower, low(name));
    if (!content) return std::nullopt;
    return as_written(text, lower, *content);
}

// `block` as the last thing of a section, made at the text's end when it is
// not there.
void add_to_section(std::string& text, const std::string_view section, const std::string& block) {
    const auto lower = searched(text);
    if (const auto content = section_in(text, lower, section)) {
        // Its brackets on lines of their own: so is the block.
        if (content->empty()) {
            auto open = content->begin;
            while (open > 0 && lower[open - 1] != '(') --open;
            if (const auto line = text.find('\n', open); line != std::string::npos && line < content->begin) {
                text.insert(line + 1, "\t" + block + newline_of(text));
                return;
            }
        }
        add_block(text, *content, block);
        return;
    }
    const auto newline = newline_of(text);
    const auto made = std::string(section) + " (" + newline + "\t" + block + newline + ")";
    if (text.empty() || text.back() == '\n') text += made + newline;
    else text += newline + made;
}

// A block taken out of its section; the section with it once nothing is
// left there.
void erase_from_section(std::string& text, const std::string_view section, const TextRange content, const std::size_t keyword_length) {
    {
        const auto lower = searched(text);
        const auto within = section_in(text, lower, section);
        if (!within) return;
        erase_block(text, *within, extent_of(lower, content, keyword_length, lower.size()));
    }
    const auto lower = searched(text);
    const auto left = rts_find(lower, low(section));
    if (!left || !as_written(text, lower, *left).empty()) return;
    auto [begin, end] = extent_of(lower, *left, section.size(), lower.size());
    // The line it stood on goes too: the one its adding brought.
    const bool line = begin == 0 || text[begin - 1] == '\n';
    if (line && text.compare(end, 2, "\r\n") == 0) {
        end += 2;
    } else if (line && text.compare(end, 1, "\n") == 0) {
        end += 1;
    } else if (line && begin > 0) {
        begin -= begin > 1 && text[begin - 2] == '\r' ? 2 : 1;
    }
    text.erase(begin, end - begin);
}

// The section of `lower` a place in it stands in.
std::string_view section_at(const std::string_view lower, const std::size_t at, const std::string_view otherwise) {
    for (const auto name : {extended, engine, wagon})
        if (const auto section = rts_find(lower, low(name)); section && at >= section->begin && at < section->end) return name;
    return otherwise;
}

// A block of `text` as it is written, `name` for its keyword.
std::string copied(const std::string& text, const std::string_view lower, const TextRange content, const std::size_t keyword_length,
                   const std::string_view name) {
    const auto extent = extent_of(lower, content, keyword_length, lower.size());
    auto after = text.substr(extent.begin + keyword_length, extent.end - extent.begin - keyword_length);
    if (extent.end == content.end) after += " )"; // its bracket forgotten
    return std::string(name) + after;
}

// The entry's block(s) there, as the car's files write them, to be changed.
void bring(std::string& text, const CarSource& source, const Entry& entry) {
    const auto own = searched(text);
    const auto there = find_named(own, entry, entry.block);
    const std::size_t wanted = entry.pair ? 2 : 1;
    if (there.size() >= wanted) return;
    // With one of the two couplers here the game takes the other one from
    // what the companion is laid over, the first there.
    const auto& files = there.empty() ? source.all() : source.under();
    const auto theirs = read_from(files.searched, entry);
    // Found the first in the whole text: in the same section it is found
    // before theirs.
    const auto section = entry.where == W::anywhere && !theirs.blocks.empty()
                             ? section_at(files.searched, theirs.blocks.front().begin, entry.section)
                             : entry.section;
    std::vector<std::string> blocks;
    for (auto i = there.size(); i < wanted; ++i) {
        // With one Coupling in the files both couplers are of it.
        const auto which = !there.empty() || theirs.blocks.empty() ? 0 : (std::min)(i, theirs.blocks.size() - 1);
        if (!theirs.blocks.empty() && !entry.alone)
            blocks.push_back(copied(files.written, files.searched, theirs.blocks[which], theirs.keyword.size(), entry.block));
        else if (!there.empty())
            blocks.push_back(copied(text, own, there.front(), entry.block.size(), entry.block));
        else
            blocks.push_back(std::string(entry.block) + " ( )");
    }
    for (const auto& block : blocks) add_to_section(text, section, block);
}

// The words of a spot put in its place in the companion, `there` a mark's.
bool put(std::string& text, const Spot& spot, const std::string& word, const bool there) {
    const auto keyword = spot.place->inner;
    for (int guard = 0; guard < 8; ++guard) {
        const auto lower = searched(text);
        const auto blocks = find_named(lower, *spot.entry, spot.entry->block);
        if (spot.block() >= blocks.size()) return false;
        // Down to the block the value stands in, made where it is missing.
        auto within = as_written(text, lower, blocks[spot.block()]);
        bool made = false;
        for (auto names = keyword; !names.empty();) {
            const auto slash = (std::min)(names.find('/'), names.size());
            const auto name = names.substr(0, slash);
            names.remove_prefix((std::min)(slash + 1, names.size()));
            std::size_t from = within.begin;
            std::optional<TextRange> found;
            const auto nth = names.empty() ? spot.inner() : 0;
            for (std::size_t i = 0; i <= nth; ++i) {
                found = from < within.end ? rts_find(lower, low(name), {from, within.end}) : std::nullopt;
                if (!found) break;
                from = found->end + 1;
            }
            if (spot.place->reads == R::mark) {
                if (found.has_value() == there) return true;
                if (there) add_block(text, within, std::string(name) + " ( )");
                else erase_block(text, within, extent_of(lower, *found, name.size(), within.end));
                return true;
            }
            if (!found) {
                if (nth > 0) return false; // one more of a list
                add_block(text, within, std::string(name) + " ( )");
                made = true;
                break;
            }
            within = *found;
        }
        if (made) continue;
        if (spot.place->reads == R::bits) {
            const auto content = as_written(text, lower, within);
            if (content.empty()) add_block(text, content, word);
            else text.replace(content.begin, content.end - content.begin, word);
            return true;
        }
        const auto words = words_in(lower, within);
        if (spot.slot() < words.size()) {
            const auto at = words[spot.slot()];
            text.replace(at.begin, at.end - at.begin, word);
            return true;
        }
        // Those before it are not given: said so.
        std::string rest;
        for (auto i = words.size(); i < spot.slot(); ++i) {
            const auto before = std::find_if(std::begin(places), std::end(places), [&](const Place& place) {
                return place.entry == spot.place->entry && place.inner == spot.place->inner && place.slot == i;
            });
            rest += nothing(before != std::end(places) ? before->reads : R::number) + " ";
        }
        rest += word;
        if (!words.empty()) {
            text.insert(words.back().end, " " + rest);
        } else {
            const bool parted = within.begin > 0 && rts_space(text[within.begin - 1]);
            text.insert(within.begin, (parted ? "" : " ") + rest + " ");
        }
        return true;
    }
    return false;
}

// A block the game reads over an entry's value, as an entry of its own.
Entry entry_of(const Entry::Over& over) {
    return {.section = wagon, .block = over.block, .alone = true};
}

// That block in the companion too, where the files or the companion name it.
void put_over(std::string& text, const CarSource& source, const Entry::Over& over, const std::string& word) {
    if (over.block.empty()) return;
    const auto entry = entry_of(over);
    const auto theirs = find_named(source.all().searched, entry, over.block);
    const auto lower = searched(text);
    const auto own = find_named(lower, entry, over.block);
    if (own.empty()) {
        if (theirs.empty()) return;
        add_to_section(text, section_at(source.all().searched, theirs.front().begin, wagon), std::string(over.block) + " ( " + word + " )");
        return;
    }
    const auto words = words_in(lower, own.front());
    if (!words.empty()) text.replace(words.front().begin, words.front().end - words.front().begin, word);
}

// The words that open a block, in lower case ("stiffness", "comment").
void keywords_in(const std::string_view lower, const TextRange block, std::vector<std::string>& out) {
    bool quoted = false;
    for (auto at = block.begin; at < block.end; ++at) {
        const char c = lower[at];
        if (c == '"') quoted = !quoted;
        if (quoted || c != '(') continue;
        auto end = at;
        while (end > block.begin && rts_space(lower[end - 1])) --end;
        auto begin = end;
        while (begin > block.begin && !rts_space(lower[begin - 1]) && lower[begin - 1] != '(' && lower[begin - 1] != ')') --begin;
        if (end > begin) out.emplace_back(lower.substr(begin, end - begin));
    }
}

// Whether the companion's entry says what the files say and nothing more,
// not a comment: then it need not be there.
bool says_no_more(const std::string& text, const CarSource& source, const Entry& entry) {
    const auto lower = searched(text);
    const auto blocks = find_named(lower, entry, entry.block);
    std::vector<std::string> own, known;
    for (const auto& place : places) {
        if (&entries[place.entry] != &entry) continue;
        for (auto names = place.inner; !names.empty();) {
            const auto slash = (std::min)(names.find('/'), names.size());
            known.push_back(low(names.substr(0, slash)));
            names.remove_prefix((std::min)(slash + 1, names.size()));
        }
        // Each number it may have: the couplers, a list's items (theirs and
        // one more), a block's values.
        for (std::size_t number = 0; number < 64; ++number) {
            const Spot spot{&place, &entry, number};
            if (spot.block() >= (entry.pair ? 2u : 1u)) break;
            const auto here = said(lower, spot, false), there = said(source.all().searched, spot, true);
            if (!alike(here, there, place.reads)) return false;
            if (place.numbered == N::no || (place.numbered != N::block && !here && !there)) break;
        }
    }
    // As written, with the comments.
    const auto& files = source.all();
    const auto raw = low(text), theirs = low(files.written);
    for (const auto& block : blocks) keywords_in(raw, as_written(text, lower, block), own);
    for (const auto& block : read_from(files.searched, entry).blocks)
        keywords_in(theirs, as_written(files.written, files.searched, block), known);
    return std::all_of(own.begin(), own.end(), [&](const std::string& word) { return std::find(known.begin(), known.end(), word) != known.end(); });
}

// The words of a text one by one, its comments' too, an empty section's
// left out: what the game and a person read in it.
std::string words_of(const std::string& text) {
    const auto lower = low(text);
    std::vector<std::string> words;
    for (std::size_t at = 0; at < text.size();) {
        if (rts_space(text[at])) {
            ++at;
            continue;
        }
        auto end = at;
        if (text[end] == '"') {
            ++end;
            while (end < text.size() && text[end] != '"') ++end;
            if (end < text.size()) ++end;
        } else if (text[end] == '(' || text[end] == ')') {
            ++end;
        } else {
            while (end < text.size() && !rts_space(text[end]) && text[end] != '(' && text[end] != ')' && text[end] != '"') ++end;
        }
        words.push_back(text.substr(at, end - at));
        at = end;
        // "Engine", "(", ")": nothing in it.
        if (const auto n = words.size(); n >= 3 && words[n - 1] == ")" && words[n - 2] == "(") {
            const auto name = low(words[n - 3]);
            if (name == low(wagon) || name == low(engine) || name == low(extended)) words.resize(n - 3);
        }
    }
    std::string out;
    for (const auto& word : words) out += word + '\n';
    return out;
}

// The entry as the content's companion has it, to the letter; none of it
// where that one has none: the files' own is read again.
void as_content(std::string& text, const CarSource& source, const Entry& entry) {
    const auto& content = source.content();
    const auto section = [&](const std::string_view lower, const TextRange block) {
        return entry.where == W::anywhere ? section_at(lower, block.begin, entry.section) : entry.section;
    };
    for (const auto keyword : {entry.block, entry.older}) {
        const auto theirs = find_named(content.searched, entry, keyword);
        for (int guard = 0; guard < 16; ++guard) {
            const auto lower = searched(text);
            const auto own = find_named(lower, entry, keyword);
            if (own.size() <= theirs.size()) break;
            erase_from_section(text, section(lower, own.back()), own.back(), keyword.size());
        }
        for (std::size_t i = 0; i < theirs.size(); ++i) {
            const auto from = extent_of(content.searched, theirs[i], keyword.size(), content.searched.size());
            auto block = content.written.substr(from.begin, from.end - from.begin);
            if (from.end == theirs[i].end) block += " )"; // its bracket forgotten
            const auto lower = searched(text);
            const auto own = find_named(lower, entry, keyword);
            if (i >= own.size()) {
                add_to_section(text, section(content.searched, theirs[i]), block);
                continue;
            }
            const auto at = extent_of(lower, own[i], keyword.size(), lower.size());
            if (words_of(text.substr(at.begin, at.end - at.begin)) != words_of(block)) text.replace(at.begin, at.end - at.begin, block);
        }
    }
}

// A companion laid over the files, as load_wagon lays it (rts_merge;
// `apart`: openRTS's own).
void lay_over(CarText& files, const CarText& companion, const bool apart) {
    for (const auto section : {wagon, engine, extended}) {
        const auto name = low(section);
        const auto content = rts_find(companion.searched, name);
        if (!content || content->empty()) continue;
        const auto written = companion.written.substr(content->begin, content->end - content->begin);
        const auto plain = companion.searched.substr(content->begin, content->end - content->begin);
        if (const auto target = rts_find(files.searched, name)) {
            const std::string before = apart ? " " : "";
            files.written.insert(target->begin, before + written + "\r\n");
            files.searched.insert(target->begin, before + plain + "\r\n");
        } else {
            files.written += "\r\n" + std::string(section) + " (\r\n" + written + "\r\n)\r\n";
            files.searched += "\r\n" + name + " (\r\n" + plain + "\r\n)\r\n";
        }
    }
}

} // namespace

// ---- the car's files ---------------------------------------------------------

CarSource CarSource::load(const core::Vfs& vfs, const std::string_view folder, const std::string_view name, const bool engine_file) {
    CarSource source;
    const auto path = wagon_path(folder, name, engine_file);
    const auto bytes = vfs.read(path, &source.error_);
    if (!bytes) {
        if (source.error_.empty()) source.error_ = path.str();
        return source;
    }
    std::string rts, companion;
    if (const auto beside = core::VirtualPath::parse(detail::rts_companion_name(path.str())); beside && vfs.exists(*beside))
        rts = vfs.read(*beside).value_or(std::string());
    if (const auto own = wagon_override_path(folder, name, engine_file); vfs.exists(own)) companion = vfs.read(own).value_or(std::string());
    return of(*bytes, rts, companion);
}

CarSource CarSource::of(const std::string_view file, const std::string_view rts, const std::string_view companion) {
    CarSource source;
    auto text = detail::decode_text(file, source.error_);
    if (!text) return source;
    source.all_.written = std::move(*text);
    source.all_.searched = searched(source.all_.written);
    source.layers_[0] = source.all_.searched;
    source.companion_ = companion;
    source.read_ = true;
    std::string error;
    for (std::size_t layer = 1; layer < car_layers; ++layer) {
        auto given = detail::decode_text(layer == 1 ? rts : detail::companion_bytes(companion), error);
        if (!given || given->empty()) continue;
        CarText over{std::move(*given), {}};
        over.searched = searched(over.written);
        source.layers_[layer] = over.searched;
        if (layer == 2) source.under_ = source.all_;
        lay_over(source.all_, over, layer == 2);
        if (layer == 2) source.content_ = std::move(over);
    }
    return source;
}

namespace {

// `lower` says the value, or a block read over it.
bool layer_says(const std::string& lower, const Spot& spot) {
    if (lower.empty()) return false;
    if (said(lower, spot, true)) return true;
    // A mark not there is said by the block that has none.
    if (spot.place->reads == R::mark && !read_from(lower, *spot.entry).blocks.empty()) return true;
    return std::any_of(spot.entry->over.begin(), spot.entry->over.end(),
                       [&](const Entry::Over& over) { return !over.block.empty() && rts_find(lower, low(over.block)).has_value(); });
}

} // namespace

std::optional<CarLayer> CarSource::says(const std::string_view path) const {
    const auto spot = spot_of(path);
    if (!spot) return std::nullopt;
    for (std::size_t layer = car_layers; layer-- > 0;)
        if (layer_says(layers_[layer], *spot)) return static_cast<CarLayer>(layer);
    return std::nullopt;
}

// ---- the companion -----------------------------------------------------------

std::optional<CarCompanion> CarCompanion::parse(const std::string_view bytes, std::string& error) {
    CarCompanion companion;
    companion.utf16_ = bytes.size() >= 2 && static_cast<unsigned char>(bytes[0]) == 0xFF && static_cast<unsigned char>(bytes[1]) == 0xFE;
    auto text = detail::decode_text(detail::companion_bytes(bytes), error);
    if (!text) return std::nullopt;
    companion.text_ = std::move(*text);
    return companion;
}

std::string CarCompanion::bytes() const {
    return utf16_ ? detail::utf16_bytes(text_) : text_;
}

bool CarCompanion::empty() const {
    return blank(text_);
}

bool CarCompanion::keeps(const std::string_view path) {
    return spot_of(path).has_value();
}

bool CarCompanion::together(const std::string_view one, const std::string_view other) {
    const auto a = spot_of(one), b = spot_of(other);
    if (!a || !b) return false;
    const auto governor = [](const Spot& spot) { return spot.place->entry == e_reservoir_max || spot.place->entry == e_restart; };
    return a->entry == b->entry || (governor(*a) && governor(*b));
}

bool CarCompanion::says(const std::string_view path) const {
    const auto spot = spot_of(path);
    return spot && layer_says(searched(text_), *spot);
}

bool CarCompanion::changes(const CarSource& source, const std::string_view path) const {
    return changes(source, std::span(&path, 1)).front();
}

std::vector<bool> CarCompanion::changes(const CarSource& source, const std::span<const std::string_view> paths) const {
    std::vector<bool> out(paths.size(), false);
    // As the game reads the car with it, and with the content's own.
    CarText with = source.under();
    lay_over(with, {text_, searched(text_)}, true);
    const auto &mine = with.searched, &theirs = source.all().searched;
    if (mine == theirs) return out;
    for (std::size_t i = 0; i < paths.size(); ++i) {
        const auto spot = spot_of(paths[i]);
        if (!spot) continue;
        const auto word = [](const std::string& lower, const std::string_view block) -> std::optional<std::string> {
            const auto found = rts_find(lower, low(block));
            if (!found) return std::nullopt;
            return lower.substr(found->begin, found->end - found->begin);
        };
        // What is read over it differs, or the value's own words do.
        out[i] = std::any_of(spot->entry->over.begin(), spot->entry->over.end(),
                             [&](const Entry::Over& over) { return !over.block.empty() && !alike(word(mine, over.block), word(theirs, over.block), R::number); }) ||
                 !alike(said(mine, *spot, true), said(theirs, *spot, true), spot->place->reads);
    }
    return out;
}

bool CarCompanion::set(const CarSource& source, const std::string_view path, const CarValue& value) {
    const auto spot = spot_of(path);
    if (!spot || !source.read()) return false;
    // None: nothing said of it.
    if (std::holds_alternative<std::monostate>(value)) {
        reset(source, path);
        return true;
    }
    auto now = said(searched(text_), *spot, true);
    if (!now) now = said(source.all().searched, *spot, true);
    const auto word = written(*spot->place, value, now.value_or(std::string()));
    if (!word) return false;
    auto text = text_;
    bring(text, source, *spot->entry);
    const auto* yes = std::get_if<bool>(&value);
    if (!put(text, *spot, *word, yes && *yes)) return false;
    for (const auto& over : spot->entry->over) put_over(text, source, over, over.value.empty() ? *word : std::string(over.value));
    text_ = std::move(text);
    return true;
}

void CarCompanion::reset(const CarSource& source, const std::string_view path) {
    const auto spot = spot_of(path);
    if (!spot) return;
    const auto& entry = *spot->entry;
    // What the content's companion says is said here too.
    const bool there = !find_named(searched(text_), entry, entry.block).empty() || !find_named(source.content().searched, entry, entry.block).empty();
    if (there) {
        // Two couplers while one is said here: both, as set() has them.
        bring(text_, source, entry);
        const auto theirs = said(source.all().searched, *spot, true);
        // As written there, not as the game searches it.
        std::string word = nothing(spot->place->reads);
        if (theirs) {
            CarCompanion as_theirs;
            bring(as_theirs.text_, source, entry);
            const auto lower = searched(as_theirs.text_);
            const auto blocks = find_named(lower, entry, entry.block);
            const auto block = spot->block() < blocks.size() ? inner_block(lower, *spot, blocks[spot->block()]) : std::nullopt;
            word = *theirs;
            if (block && spot->place->reads == R::bits) {
                word = as_theirs.text_.substr(block->begin, block->end - block->begin);
            } else if (block) {
                if (const auto words = words_in(lower, *block); spot->slot() < words.size())
                    word = as_theirs.text_.substr(words[spot->slot()].begin, words[spot->slot()].end - words[spot->slot()].begin);
            }
        }
        if (theirs || said(searched(text_), *spot, false)) (void)put(text_, *spot, word, theirs.has_value());
    }
    for (const auto& over : entry.over)
        if (!over.block.empty()) as_content(text_, source, entry_of(over));
    if (!there || says_no_more(text_, source, entry)) as_content(text_, source, entry);
}

namespace {

// The two blocks a car's lamps are in, each in its Wagon block.
constexpr Entry lamp_lists[] = {{wagon, "Lights", W::section}, {wagon, "RTSLights", W::section}};

// The `index`-th lamp's block, as read_lights numbers them.
std::optional<TextRange> lamp_block(const std::string_view lower, const std::size_t index) {
    std::size_t base = 0;
    for (const auto& [list, item] : {std::pair{"lights", "light"}, std::pair{"rtslights", "rtslight"}}) {
        const auto section = rts_find(lower, low(wagon));
        const auto block = section ? rts_find(lower, list, *section) : std::nullopt;
        if (!block) continue;
        const auto declared = static_cast<std::size_t>((std::clamp)(rts_atoi(lower.substr(block->begin, block->end - block->begin)), 0, 8192));
        std::size_t next = base;
        std::optional<TextRange> found; // the last block of a number is the one read
        for (std::size_t from = block->begin; from < block->end;) {
            const auto lamp = rts_find(lower, item, {from, block->end});
            if (!lamp) break;
            from = lamp->end + 1;
            std::size_t at = next;
            if (const auto id = rts_find(lower, "lightid", *lamp)) {
                const auto wanted = rts_atoi(lower.substr(id->begin, id->end - id->begin));
                if (wanted >= 0 && static_cast<std::size_t>(wanted) < base + declared) at = static_cast<std::size_t>(wanted);
            }
            if (at >= base + declared) break;
            if (at == index) found = lamp;
            next = at + 1;
        }
        if (found) return found;
        base += declared;
    }
    return std::nullopt;
}

// `values` as the first words of the block `name` straight in `within`, the
// block made where there is none. What stands after them is kept.
void put_numbers(std::string& text, const TextRange within, const std::string_view name, const std::span<const float> values) {
    const auto lower = searched(text);
    const auto content = as_written(text, lower, within);
    const auto found = rts_find(lower, low(name), content);
    const auto number = [](const float value) {
        return decimals(value, [&](const std::string& digits) { return static_cast<float>(rts_atof(digits)) == value; });
    };
    if (!found) {
        std::string made = std::string(name) + " (";
        for (const float value : values) made += " " + number(value);
        add_block(text, content, made + " )");
        return;
    }
    const auto words = words_in(lower, *found);
    std::string more;
    for (auto i = words.size(); i < values.size(); ++i) more += " " + number(values[i]);
    if (!more.empty()) {
        if (words.empty()) text.insert(found->begin, more.substr(1) + " ");
        else text.insert(words.back().end, more);
    }
    for (auto i = (std::min)(words.size(), values.size()); i-- > 0;) text.replace(words[i].begin, words[i].end - words[i].begin, number(values[i]));
}

} // namespace

void CarCompanion::put_light(const CarSource& source, const std::vector<LightDefinition>& lights, const std::size_t index) {
    if (!source.read() || index >= lights.size()) return;
    const auto& light = lights[index];
    // Its places alone, in the blocks there are.
    auto text = text_;
    bool all = !light.states.empty();
    for (std::size_t state = 0; state < light.states.size() && all; ++state) {
        const auto& says = light.states[state];
        for (const auto& [name, values] : {std::pair{"Position", &says.position}, std::pair{"Azimuth", &says.azimuth}, std::pair{"Elevation", &says.elevation}}) {
            const auto lower = searched(text);
            const auto lamp = lamp_block(lower, index);
            const auto states = lamp ? rts_find(lower, "states", *lamp) : std::nullopt;
            std::optional<TextRange> at;
            for (std::size_t i = 0, from = states ? states->begin : 0; states && i <= state && from < states->end; ++i) {
                at = rts_find(lower, "state", {from, states->end});
                if (!at) break;
                from = at->end + 1;
            }
            all = at.has_value();
            if (!all) break;
            put_numbers(text, *at, name, *values);
        }
    }
    if (all) {
        text_ = std::move(text);
        return;
    }
    // Every lamp of the car, as the inspector writes them.
    for (const auto& list : lamp_lists) {
        const auto lower = searched(text_);
        if (const auto there = find_named(lower, list, list.block); !there.empty()) erase_from_section(text_, wagon, there.front(), list.block.size());
    }
    auto block = write_lights(lights);
    block.erase(0, block.find_first_not_of('\t'));
    if (newline_of(text_) == "\n") std::erase(block, '\r');
    add_to_section(text_, wagon, block);
}

void CarCompanion::reset_lights(const CarSource& source) {
    for (const auto& list : lamp_lists) as_content(text_, source, list);
}

namespace {

constexpr std::string_view attach_word = "ORTSAttach";

// The car's points with names a file has, by those names, no case.
struct NamedBlock {
    TextRange block;
    std::string name;
};
std::vector<NamedBlock> attached_in(const std::string_view lower) {
    std::vector<NamedBlock> out;
    const auto section = rts_find(lower, low(wagon));
    for (std::size_t from = section ? section->begin : 0; section && from < section->end;) {
        const auto block = rts_find(lower, low(attach_word), {from, section->end});
        if (!block) break;
        out.push_back({*block, core::fold_case(rts_token(lower, block->begin, block->end))});
        from = block->end + 1;
    }
    return out;
}
std::optional<TextRange> attach_block(const std::string_view lower, const std::string& name) {
    for (const auto& one : attached_in(lower))
        if (one.name == name) return one.block;
    return std::nullopt;
}

// `block` in the place of the point of that name, or after everything else.
void put_named(std::string& text, const std::string& name, const std::string& block) {
    const auto lower = searched(text);
    if (const auto there = attach_block(lower, name)) {
        const auto at = extent_of(lower, *there, attach_word.size(), lower.size());
        text.replace(at.begin, at.end - at.begin, block);
    } else {
        add_to_section(text, wagon, block);
    }
}
void erase_named(std::string& text, const std::string& name) {
    for (std::size_t guard = 0; guard < most_attached; ++guard) {
        const auto there = attach_block(searched(text), name);
        if (!there) return;
        erase_from_section(text, wagon, *there, attach_word.size());
    }
}

} // namespace

void CarCompanion::put_attach(const CarAttach& attach, const std::string_view was) {
    const auto name = core::fold_case(attach_name(attach.name)), before = core::fold_case(std::string(was));
    if (before.empty() || before == name || !attach_block(searched(text_), before)) {
        put_named(text_, name, write_attach(attach));
        return;
    }
    erase_named(text_, name); // the word that takes such a one away
    put_named(text_, before, write_attach(attach));
}

void CarCompanion::take_attach(const CarSource& source, const std::string_view name) {
    const auto folded = core::fold_case(std::string(name));
    if (!attach_block(source.under().searched, folded)) {
        erase_named(text_, folded);
        return;
    }
    // The car's own file has it: its name alone, so that the game has none.
    auto block = write_attach({.name = std::string(name)});
    block.erase(block.find('"', block.find('"') + 1) + 1);
    put_named(text_, folded, block + " )");
}

void CarCompanion::reset_attach(const CarSource& source, const std::string_view name) {
    const auto folded = core::fold_case(std::string(name));
    const auto& content = source.content();
    const auto theirs = attach_block(content.searched, folded);
    if (!theirs) {
        erase_named(text_, folded);
        return;
    }
    const auto block = copied(content.written, content.searched, *theirs, attach_word.size(), attach_word);
    if (const auto lower = searched(text_); !attach_block(lower, folded)) {
        // Taken out before: beside its neighbour among the others again.
        std::optional<detail::Extent> before;
        bool after = false;
        for (const auto& one : attached_in(content.searched)) {
            if (one.name == folded) after = true;
            const auto there = one.name == folded ? std::nullopt : attach_block(lower, one.name);
            if (there && after && !before) {
                text_.insert(extent_of(lower, *there, attach_word.size(), lower.size()).begin, block + "\r\n\t");
                return;
            }
            if (there && !after) before = extent_of(lower, *there, attach_word.size(), lower.size());
        }
        if (before) {
            text_.insert(before->end, "\r\n\t" + block);
            return;
        }
    }
    put_named(text_, folded, block);
}

void CarCompanion::reset_attached(const CarSource& source) {
    std::vector<std::string> names;
    for (const auto& text : {searched(text_), source.content().searched})
        for (auto& one : attached_in(text))
            if (std::find(names.begin(), names.end(), one.name) == names.end()) names.push_back(std::move(one.name));
    for (const auto& name : names) reset_attach(source, name);
}

namespace {

using detail::mirror_word;

// The words of `text` about this one's node and point.
std::optional<TextRange> mirror_block(const std::string_view lower, const CarMirror& mirror) {
    const auto section = rts_find(lower, low(wagon));
    for (std::size_t from = section ? section->begin : 0; section && from < section->end;) {
        const auto block = rts_find(lower, low(mirror_word), {from, section->end});
        if (!block) break;
        if (const auto one = detail::read_mirror(lower, *block); one && one->about(mirror)) return *block;
        from = block->end + 1;
    }
    return std::nullopt;
}

} // namespace

void CarCompanion::put_mirror(const CarMirror& mirror) {
    const auto lower = searched(text_);
    if (const auto there = mirror_block(lower, mirror)) {
        const auto at = extent_of(lower, *there, mirror_word.size(), lower.size());
        text_.replace(at.begin, at.end - at.begin, write_mirror(mirror));
    } else {
        add_to_section(text_, wagon, write_mirror(mirror));
    }
}

void CarCompanion::drop_mirror(const CarMirror& mirror) {
    for (std::size_t guard = 0; guard < most_mirror_marks; ++guard) {
        const auto there = mirror_block(searched(text_), mirror);
        if (!there) return;
        erase_from_section(text_, wagon, *there, mirror_word.size());
    }
}

bool CarCompanion::same_words(const CarCompanion& other) const {
    if (words_of(text_) == words_of(other.text_)) return true;
    // A note elsewhere among the same words (a comment, "# by hand" between
    // two blocks): read the same, nothing of it lost.
    const auto split = [](const std::string& text) {
        std::vector<std::string> words;
        const auto all = words_of(text);
        for (std::size_t at = 0; at < all.size();) {
            const auto end = all.find('\n', at);
            words.push_back(all.substr(at, end - at));
            at = end + 1;
        }
        return words;
    };
    const auto read = [&](const std::string& text) {
        auto words = split(searched(text));
        std::vector<std::string> out;
        int depth = 0;
        for (std::size_t i = 0; i < words.size(); ++i) {
            const bool bracket = words[i] == "(" || words[i] == ")";
            if (words[i] == "(") ++depth;
            if (words[i] == ")") --depth;
            // Straight in a section and no block's name: nobody reads it.
            if (bracket || depth != 1 || (i + 1 < words.size() && words[i + 1] == "(")) out.push_back(std::move(words[i]));
        }
        return out;
    };
    const auto sorted = [&](const std::string& text) {
        auto words = split(text);
        std::sort(words.begin(), words.end());
        return words;
    };
    return read(text_) == read(other.text_) && sorted(text_) == sorted(other.text_);
}

} // namespace openrts::formats
