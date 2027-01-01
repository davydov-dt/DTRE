// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Consists (.con) and rolling stock (.wag, .eng with their .rtswag / .rtseng
// companions and RTSInclude files), read as rts1.exe reads them: values,
// defaults and units follow the RTS loaders (0x4770E0 / 0x477928 consists,
// 0x44247C wagons and engines, 0x566944 file merging). See
// docs/reverse/rolling-stock.md.

#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <openrts/core/vfs.hpp>
#include <openrts/formats/car_place.hpp>

namespace openrts::formats {

// Brake shoes (openRTS; their friction under the realistic air,
// simulation/brake_shoes.hpp): not given, cast iron, composite, disc pads,
// wood (the first railways'; they char and catch fire).
enum class BrakeShoe : std::uint8_t { unknown, cast_iron, composite, disc, wood };
// A shoe type's name as the files give it, in any case: "cast_iron" /
// "cast", "composite", "disc", "wood"; anything else is unknown.
[[nodiscard]] BrakeShoe brake_shoe_from(std::string_view name);
// Its name as written: "cast_iron", "composite", "disc", "wood", "" for unknown.
[[nodiscard]] const char* brake_shoe_name(BrakeShoe shoe) noexcept;

// The brake distributor (ВР) a car carries under the realistic air
// (openRTS): ORTSBrakeDistributor's built-in names. inferred: none given,
// the simulation infers it from the car (simulation::distributor_kind: EP
// equipment 305, Type ( Freight ) 483, the rest 292). RTS and MSTS content
// cannot tell a multiple unit's car from a locomotive's train, so a player
// chooses it in the car menu, kept in a mod (docs/train.md).
enum class BrakeDistributor : std::uint8_t {
    inferred,
    vr483,      // ВР 483 (freight)
    vr292,      // ВР 292 (passenger)
    evr305,     // ЭВР 305-000 with a 292: coaches of a locomotive's train
    evr305_001, // ЭВР 305-001 with a 292: multiple units (a faster release)
};
// A built-in name in any case: "483" / "vr483", "292" / "vr292", "305" /
// "305-000" / "evr305", "305-001" / "evr305-001"; anything else (a Luau
// file) is none.
[[nodiscard]] std::optional<BrakeDistributor> brake_distributor_from(std::string_view name);
// Its name as written: "483", "292", "305-000", "305-001", "" for inferred.
[[nodiscard]] const char* brake_distributor_name(BrakeDistributor distributor) noexcept;

// The draft gear (поглощающий аппарат) behind a car's automatic coupler
// under openRTS's couplers (simulation/draft_gear.hpp, docs/train.md
// "Couplers"): file, the RTS spring of the file's Coupling blocks; sh1tm,
// the СА-3's Ш-1-ТМ; r2p and r5p, the passenger cars' rubber gears Р-2П and
// Р-5П (experimental, estimated curves); passenger, a passenger car's or a
// multiple unit's: Р-2П, Р-5П or the file's by the Train window's setting.
// ORTSDraftGear ( name ) in the file or its companion, else the stock rules
// (freight cars and locomotives: Ш-1-ТМ; passenger cars and multiple
// units: passenger).
enum class DraftGear : std::uint8_t { file, sh1tm, r2p, r5p, passenger };
// "Ш-1-ТМ" / "SH-1-TM" / "sh1tm", "Р-2П" / "R-2P", "Р-5П" / "R-5P",
// "passenger" in any case, "none" / "file": the file's; anything else:
// nothing.
[[nodiscard]] std::optional<DraftGear> draft_gear_from(std::string_view name);
// Its name as written: "Ш-1-ТМ", "Р-2П", "Р-5П", "passenger", "none".
[[nodiscard]] const char* draft_gear_name(DraftGear gear) noexcept;

// ---- consists ---------------------------------------------------------------

// FreightAnim of a consist entry (RTS "FreightAnim description", read by
// rts1.exe 0x4D7AE8): a cargo or another object fastened to the car, with its
// mass. One that names a cargo (a bulk kind, a cargo object) is a load of the
// car (simulation::CarCargo::take_consist_load).
struct ConsistFreight {
    std::string shape;                 // FreightAnimShape, relative to the car's folder
    std::uint32_t shape_location{};    // its second value
    std::array<float, 3> position{};   // FreightAnimPosition, in the car
    bool placed = false;               // FreightAnimPosition given
    float mass{};                      // FreightAnimMass, kg
    float volume{};                    // FreightAnimVolume, m³
    std::string cargo_type;            // FreightAnimCargoType: a kind's id (coal, iron_ore, ash ...), lower case
    std::string cargo_object;          // CargoObjectID: a CargoObject of RTSObjects.dat by its ID, lower case
    std::string service_object;        // ServiceObjectID: a ServiceObject of it (a drag), no cargo
    // FreightAnimContainerID: the car's loading area it lies in, 1..n; 0 none,
    // -1 the object's own box.
    std::int32_t area{};
    // FreightAnimCargoID: the load's own number on the car (RTS: 0 of no
    // account, -1 the next free), not what it is.
    std::int32_t cargo_id{};
    // The block's text between the parentheses, kept as written so that the
    // editor can save fields it does not know without losing them.
    std::string raw;
    // FreightAnimRemove ( ): not an object; takes the .wag's own FreightAnim
    // off the car (RTS: "remove one of the standard FreightAnims written in
    // the car's .wag"), the one of its shape, or any when it names none.
    bool remove = false;
};

struct ConsistEntry {
    bool engine = false;
    std::uint32_t uid{};
    std::string name;   // file stem, e.g. vl10k-1461a
    std::string folder; // TRAINSET subfolder
    bool flipped = false;
    bool cold = false;                  // engines
    std::optional<float> handbrake;     // HandbrakePercent
    // PlaceDrag ( n ): chocks under the car, 1 its end towards the train's
    // front, 2 towards the rear, 3 both (RTS 0x477928: car flags << 24).
    std::uint8_t place_drag{};
    std::vector<ConsistFreight> freight; // FreightAnim blocks
    // openRTS: ORTSBrakeShoes ( front [rear] ): the shoes of the car's front
    // and rear bogie (by the car's own ends), one value for both; unknown:
    // the car's own (ORTSBrakeShoeType, else by its kind).
    std::array<BrakeShoe, 2> shoes{};
};

struct ConsistDefinition {
    std::string name;
    float max_velocity{};  // MaxVelocity, first value (m/s)
    float durability = 1.0f;
    // Present only when the file has them; the editor keeps them so a saved
    // consist does not lose the sequence numbers RTS writes.
    std::optional<std::uint32_t> serial;
    std::optional<std::uint32_t> next_uid;
    std::optional<std::uint32_t> next_wagon_id;
    std::vector<ConsistEntry> entries; // front to back
    std::string error;
    [[nodiscard]] bool ok() const noexcept { return error.empty(); }
};

// `preserve_case`: keep the file's spelling of names (the editor does); the
// game has always folded them for lookup.
[[nodiscard]] ConsistDefinition parse_consist(std::string_view bytes, bool preserve_case = false);
// `name` as RTS takes it (TRAINS\CONSISTS_RTS\<name>.con, then
// TRAINS\CONSISTS\<name>.con), or a virtual path to a .con file.
[[nodiscard]] ConsistDefinition load_consist(const core::Vfs& vfs, std::string_view name);
[[nodiscard]] std::optional<core::VirtualPath> find_consist(const core::Vfs& vfs, std::string_view name);

// The consist as a .con file (UTF-16 LE with a BOM, CRLF line ends).
[[nodiscard]] std::string write_consist(const ConsistDefinition& consist);
// Writes it over path, keeping the previous file as path.bak.
[[nodiscard]] bool save_consist(const std::filesystem::path& path, const ConsistDefinition& consist, std::string& error);

// ---- wagons and engines -----------------------------------------------------

enum class WagonKind : std::uint8_t { freight, passenger, engine, tender, unknown };
enum class EngineKind : std::uint8_t { electric, diesel, steam, unknown };

// One coupling end (RTS 40-byte block).
struct Coupling {
    std::uint8_t type{};  // 0 automatic, 1 bar, 2 chain, 3 other
    bool rigid = false;   // CouplingHasRigidConnection
    float stiffness_tension{}, stiffness_compression{}; // N/m
    float damping_tension{}, damping_compression{};     // N/m/s
    float break_tension{}, break_compression{};         // N
    float r0_tension{}, r0_compression{};               // m
    float velocity{};
};

// MSTS Friction: the first five values (the second row is not used by RTS).
struct Friction {
    float c1{}, e1{}, transition{}, c2{}, e2{};
};

struct BrakeEquipment {
    std::uint16_t equipment{}; // 1 triple_valve, 2 auxilary_reservoir, 4 ep_brake, 8 handbrake, 0x10 vacuum
    std::uint16_t system{};    // 1 air_single_pipe, 2 ep, 4 twin / charge pipe, 8 vacuum_single_pipe
    float max_handbrake_force{};        // N
    float max_brake_force{};            // N
    float triple_valve_ratio = 1.0f;
    float max_release_rate{};           // atm/s
    float max_application_rate{};       // atm/s
    float max_auxiliary_charging_rate{}; // atm/s
    float cylinder_pressure_for_max_force{}; // atm
    float train_pipe_leak_rate{};       // atm/s
    // openRTS: ORTSBrakeShoeType ( cast_iron | composite | disc | wood ).
    BrakeShoe shoe = BrakeShoe::unknown;
    // openRTS: ORTSBrakeForce ( N ): the brake force at the full cylinder
    // (BrakeCylinderPressureForMaxBrakeBrakeForce) at 40 km/h for the
    // realistic air's shoes, in place of MaxBrakeForce (which RTS's model
    // keeps); 0: not given. Not scaled by ScaleBrakeForce / AddBrakeForce.
    float realistic_brake_force{};
    // openRTS: ORTSBrakeDistributor ( "483" | "292" | "305-000" | "305-001" ),
    // a built-in distributor (BrakeDistributor), or ( "file.luau" ), one in
    // Luau for the realistic air model (docs/scripting.md), its file next to
    // the .wag / .eng; the source as read (load_wagon), or why not.
    BrakeDistributor distributor = BrakeDistributor::inferred;
    // The one the car has with no companion naming one (the file's, else the
    // stock rules', else inferred), and whether a companion names it (the
    // car menu's choice, kept in a mod).
    BrakeDistributor default_distributor = BrakeDistributor::inferred;
    bool distributor_in_companion = false;
    // openRTS: ORTSBrakeSensor418 ( 0 | 1 ), the 418 (the pipe's break
    // sensor) on a locomotive; none: as its distributor gives (a locomotive
    // with the 483 has it, testers 2026-11-20). Only a locomotive with the
    // 483 has one: 1 adds none to a 292 (simulation::sensor418_fitted).
    std::optional<bool> sensor418;
    // Open Rails's ORTSFreightAnims ( WagonEmptyWeight ( 22t ) ...
    // FreightWeightWhenFull ( 70t ) ), kg, 0: not given: the car's tare and
    // its freight's mass when full (the 265А-1 auto mode's load,
    // simulation/auto_mode.hpp).
    float empty_mass{};
    float freight_full_mass{};
    std::string distributor_script;
    std::string distributor_source;
    std::string distributor_error;
};

// EngExtended EngineParameters / AuxLibraryParameters entry (names lower
// case, as RTS reads the file).
struct EngineParameter {
    std::string name;
    float value{};
    std::string text; // the quoted form, when the value is a string
};

// EngExtended AuxLibraries ( AuxLibrary ( ... ) ): an extra DLL run around
// the main one (docs/reverse/train-dll.md section 7).
// One state of a light (RTS keeps the first for a steady light).
struct LightState {
    std::uint32_t colour = 0xFFFFFFFFu; // LightColour, AARRGGBB
    float duration{};
    std::array<float, 3> position{};    // in the car's shape
    std::array<float, 3> azimuth{};     // degrees: [1] turns it about the vertical (180: backwards)
    std::array<float, 3> elevation{};   // degrees: [0] up / down
    float transition{};
    float radius{};                     // a glow's half size; a beam's reach, m
    float angle{};                      // a beam's half angle, degrees
    float source_radius{};
};

// An exterior light of a car (Lights / RTSLights). Type 0 is a glow sprite
// (LightTexture), 1 a spotlight, 2 a sphere, 3 orthogonal, 4 a cone: the
// light sources RTS's shaders take. A DLL switches them (LightObj Flags 8).
struct LightDefinition {
    std::uint8_t type{};
    // Conditions: Headlight, Control, Service, Unit, TimeOfDay, Weather.
    std::uint8_t headlight{}, control{}, service{}, unit{}, time_of_day{}, weather{};
    float fade_in{}, fade_out{}, cycle{};
    std::string texture;                // relative to TRAINS/TRAINSET
    std::vector<LightState> states;
    std::array<float, 3> attenuation{2.0f, 0.6f, 0.4f}; // kind (2 linear), start share, length share
    float spot_exponent = 64.0f;        // SpotExponent x 128
    // openRTS's photometric light (renderer/photometric.hpp; the experimental
    // path): ORTSCandela, ORTSLumens, ORTSKelvin; 0 not given.
    float candela{}, lumens{}, kelvin{};
    // openRTS's own label (ORTSName ( "..." )), to tell lights apart in the
    // inspector; RTS skips it.
    std::string name;
};

// AuxLibrarySoundType: AMBIENT (no position), WAGON (at the car, with its
// sound variables), ROUTEFORWAGON (a wagon sound looked up in the route's
// SOUND first, then next to the engine).
enum class AuxSoundType : std::uint8_t { ambient, wagon, route_for_wagon };

struct AuxLibraryDefinition {
    std::string name;   // AuxLibraryName
    std::string module; // AuxLibraryModule, relative to the .eng folder
    std::uint32_t variable_stack{};
    std::vector<EngineParameter> parameters;
    std::vector<std::pair<std::string, int>> calls; // AuxCall ( "run" order ), lower case
    std::string sound;  // AuxLibrarySound, relative to the .eng folder
    AuxSoundType sound_type = AuxSoundType::wagon;
    std::array<float, 3> sound_position{}; // AuxLibrarySoundPosition, in the car
    bool sound_external = false;    // AuxLibrarySoundExternal: fades with distance
    bool sound_own_stack = false;   // AuxLibrarySoundOwnStack: no Var1..8 from the engine
    bool sound_single_wagon = false; // AuxLibrarySoundSingleWagon: only with the player in the car
};

// One LineVoltage ( MinVoltage MaxVoltage MinFreq MaxFreq ) of
// WorksOnLineVoltages: V and Hz (0 0 for DC).
struct LineVoltageRange {
    float min_voltage{}, max_voltage{};
    float min_frequency{}, max_frequency{};
    [[nodiscard]] bool contains(const float voltage, const float frequency) const noexcept {
        return voltage >= min_voltage && voltage <= max_voltage && frequency >= min_frequency && frequency <= max_frequency;
    }
};

// DieselSpecialEffects ( ExhaustN ( x y z  dx dy dz  size  [RTS:] Colour
// Density Mass Magnitude Rate Dispersion Texture ) ) as rts1.exe 0x44247C
// reads it, its defaults and limits; the smoke itself: 0x50D3B4.
struct DieselExhaust {
    std::array<float, 3> position{};
    std::array<float, 3> direction{};
    float size{};                       // the nozzle's width, m
    std::uint32_t colour = 0xCF656577u; // ARGB
    float density{};
    float mass = 1.0f;                  // 0.5..5 when used
    std::array<float, 2> magnitude{};   // idle, full load
    std::array<float, 2> rate{};        // puffs a second: idle, full load
    float dispersion = 1.0f;
    std::string texture;                // relative to the engine's folder; empty: GLOBAL t_diesel_smoke.ace
};

struct EngineDefinition {
    EngineKind kind = EngineKind::unknown;
    float max_power{};            // W
    float max_force{};            // N
    float max_continuous_force{}; // N
    float max_velocity{};         // m/s (used for the overspeed penalty)
    float max_current{};
    float sanding_speed{};
    float max_sanding_time = -1.0f; // MaxSandingTime, s of sand (-1: unlimited)
    float max_diesel_level = -1.0f; // MaxDieselLevel, l of fuel (-1: not given; RTS's DLL host starts it at 5000)
    float main_reservoir_volume{};
    // AirBrakesMainMaxAirPressure and AirBrakesCompressorRestartPressure: the
    // compressor governor's cut-out and cut-in, atm (psi unless the file gives
    // bar / kPa / inHg); 0: not given.
    float main_reservoir_max{};
    float compressor_restart{};
    // openRTS: ORTSCompressorCapacity ( m³ of free air a minute ), the
    // compressor's delivery under the realistic air; 0: a КТ-6's 5.3 (the
    // stock rules give the multiple units' theirs).
    float compressor_capacity{};
    float dynamic_brake_max_force{};
    std::uint32_t throttle_notches{};
    std::string library_module; // EngExtended LibraryModule (legacy DLL), relative to the .eng folder
    std::uint32_t library_param{}; // its second value (Locomotive::LibParam)
    bool cab_view = false;      // CabView ( .cvf ): a driving cab (a motor car's Cabin may be a salon)
    std::string cabin;          // EngExtended Cabin: the cab shape
    std::uint32_t cabin_param{};
    // EngExtended DoNotHideExtInCabin ( n ) & 3 (RTS 0x44247C): non-zero
    // keeps the exterior shape drawn while the player is in the cab.
    std::uint8_t keep_exterior_in_cab{};
    std::uint32_t variable_stack{};
    std::string series;         // LocomotiveSeries (CanWorkWith)
    std::uint32_t num_engines{}; // NumEngines
    std::uint32_t num_axles{};   // NumAxles
    // NumEngines ( n EngineAxles ( k a1 .. ak ) ... ): the axles (from 0)
    // each traction motor turns. RTS checks each motor's force against its
    // axles' adhesion and spins those wheels when it slips (0x424488).
    std::vector<std::vector<std::uint8_t>> engine_axles;
    std::uint32_t max_slaves{};  // MaxNumSlaveLoco
    std::array<std::uint8_t, 2> sme_cable{}; // SMECable ( front rear ): multiple-unit control cable
    std::array<std::uint8_t, 2> hv_bus{};    // HVBus ( front rear )
    // Pantographs without a DLL (rts1.exe 0x44247C, used by the AI logic in
    // 0x424488): bit n-1 is pantograph n.
    std::uint8_t exclude_pantographs{};  // ExcludePantograph ( n ), repeated: never raised
    std::uint8_t always_use_panto{};     // AlwaysUsePanto ( bitmask ): raised whatever the direction
    std::uint8_t lower_panto_on_stop{};  // LowerPantoOnStop ( bitmask ): lowered at a stop
    float raise_second_panto_below{};    // RaiseSecondPantoWhenSpeedBelow, m/s (0: never)
    // MaxLineCurrentVelocityIncrease ( MLC_B MLC_A ): the wire cools by
    // MLC_B + MLC_A * speed a second (negative read as none).
    std::array<float, 2> line_current_cooling{};
    // EngExtended ORTSTrainPlugin: a native openRTS plugin (train_plugin.h),
    // relative to the .eng folder. With it the legacy LibraryModule is not run.
    std::string train_plugin;
    std::vector<EngineParameter> parameters; // EngineParameters
    std::vector<AuxLibraryDefinition> aux_libraries;
    // MaDaDev's Brakes.dll among them (an AuxLibrary whose module is
    // Brakes.dll), from its parameters: the cab control of its 395 valve
    // (BR_395ID1), the display of its equalising reservoir gauge (BR_MANU1),
    // the charging pressure (BR_ZARPRESS, atm), the cab controls of the
    // charging pressure reducer (BR_REDID1), of the combined valve усл. 114
    // (BR_KKID1), of the blocking device усл. 367 (BR_367ID1) and the
    // state it works in (BR_367OPPOL); -1 / 0 when not given.
    // BR_KPTID1: the КПТ, a second handle of the train brake (the ЭП2Д's,
    // its states named as its 395's; Brakes.dll works the pipe from either).
    struct BrakesLibrary {
        bool present = false;
        std::int32_t valve = -1;
        std::int32_t controller = -1;
        std::int32_t equalising_gauge = -1;
        float charging{};
        std::int32_t reducer = -1;
        std::int32_t combined = -1;
        std::int32_t block = -1;
        std::int32_t block_operating = -1;
        // The separating cock between the 395 and the brake pipe (BR_RAZID1,
        // "Кран тормозной магистрали" on the ЭД9М): only with BR_RAZOBSHK
        // non-zero; open while its switch is not 0 (Brakes.dll Run).
        std::int32_t separating = -1;
        // A locomotive with several cabs in one car (BR_NUMCABS; the ЭП20:
        // BR_395ID2 ( 200 ) ... for its second): each cab's switches
        // (BR_...ID1, ID2, ...). The fields above are the first cab's.
        struct CabIds {
            std::int32_t valve = -1, controller = -1, equalising_gauge = -1, reducer = -1, combined = -1, block = -1,
                         separating = -1;
        };
        std::vector<CabIds> cabs;
        // These settings with cab `k`'s switches (k from 0), no `cabs`.
        [[nodiscard]] BrakesLibrary for_cab(const std::size_t k) const {
            BrakesLibrary one = *this;
            one.cabs.clear();
            if (k < cabs.size()) {
                const auto& c = cabs[k];
                one.valve = c.valve;
                one.controller = c.controller;
                one.equalising_gauge = c.equalising_gauge;
                one.reducer = c.reducer;
                one.combined = c.combined;
                one.block = c.block;
                one.separating = separating >= 0 || c.separating >= 0 ? c.separating : -1;
            }
            return one;
        }
    };
    BrakesLibrary brakes_library;
    // EngExtended WorksOnLineVoltages: the supplies it works on, in file
    // order (RTS gives the middle of the first on a route without an
    // .electrotype, docs/electrification.md).
    std::vector<LineVoltageRange> line_voltages;
    float max_line_current{};          // MaxLineCurrent, A per raised pantograph
    float max_line_current_burn_time{}; // MaxLineCurrentCatenaryBurnTime, s
    // DieselSmokeEffect* (defaults for the exhausts' Magnitude and Rate).
    float smoke_initial_magnitude{}, smoke_max_magnitude{}, smoke_initial_rate{}, smoke_max_rate{};
    std::vector<DieselExhaust> exhausts;
    // openRTS content markers in the locomotive's TRAINSET folder
    // (load_wagon, docs/ru/train.md "Маркеры локомотива"):
    // NOEPK.json: no ЭПК. Its vigilance still whistles, but the КЛУБ and
    // the speed recorder do not vent the brake pipe through an ЭПК.
    bool no_epk = false;
    // DEFBRAKE.json: the locomotive keeps Brakes.dll's/RTS's brakes; the
    // player's choice of openRTS's brakes does not replace them.
    bool default_brakes = false;
};

// A script mod's component on a car (docs/mods-api.md §6.4, "Where a car's
// mod components come from"): what one level says of one type. The levels:
// 1 the stock rules' (`c.components`), 2 the car's file (ORTSComponents),
// 3 the consist's, 4 the car itself (the mods' commands).
struct CarComponentEntry {
    enum class Act : std::uint8_t { add, set, remove };
    // "door_lamp/DoorLamp" or its short name; a file's is lower case (it is
    // matched without case).
    std::string type;
    Act act = Act::add;
    // Its fields as written: name → "2", "red", "1.45 3.1 0", "true".
    std::vector<std::pair<std::string, std::string>> fields;
};

// openRTS: ORTSAttach ( "name" x y z yaw pitch roll Node ( "main" )
// Model ( "aerial.glb" ) Shown ( outside ) ), any number of them in the
// Wagon block: a point of the car with a name, and a model standing on it.
// The place is the car's (CarPlace), or a node's of its model, with which it
// then moves. Of the points of one name the first counts (a companion comes
// before the car's file); one with its name alone takes the point away. RTS,
// and an openRTS that does not know the word, skip it.
struct CarAttach {
    // outside: not while the player is in this car's cab or salon and sees
    // no more than that; inside: only then.
    enum class Shown : std::uint8_t { always, outside, inside };
    std::string name;
    CarPlace place;
    std::string node;  // of the car's own model; "" the car
    std::string model; // a file of the car's folder, of TRAINS/OBJECTS or GLOBAL/SHAPES, or its whole path; "" the point alone
    Shown shown = Shown::always;
    bool operator==(const CarAttach&) const = default;
};
inline constexpr std::size_t most_attached = 256; // of a car

// openRTS: ORTSMirror ( "node" x y z ), any number of them in the Wagon
// block: a side mirror found wrong or not at all, said by hand
// (docs/car-editor.md, "Side mirrors"). The node is one of the car's own model;
// with a point (the car's space, its model at rest) the flat face of it that
// is there, without one all of the node that looks back along the car. A
// `not` at the end: that is no mirror. Of the words about one node and point
// the first counts (a companion comes before the car's file). RTS skips them.
struct CarMirror {
    std::string node;
    std::optional<std::array<float, 3>> at;
    bool mirror = true; // `not`: false
    bool operator==(const CarMirror&) const = default;
    // About the same thing: the node (no case) and the point, to a millimetre.
    [[nodiscard]] bool about(const CarMirror& other) const;
};
inline constexpr std::size_t most_mirror_marks = 64; // of a car

struct WagonDefinition {
    std::string name;
    // load_wagon: Name ( "VL80s-606" ) of the Engine block, else of the
    // Wagon block, as the file writes it (RTS reads the files lower-cased);
    // for people only (the Discord profile). Empty without one.
    std::string display_name;
    std::filesystem::path file;
    WagonKind kind = WagonKind::unknown;
    std::string shape;          // RTSWagonShape, else WagonShape
    // FreightAnim ( shape Y1 Y2 ): a shape drawn with the car's, where the
    // car's own is (its cargo, details, a shadow under it); its .rtswag's
    // first. Y1 / Y2 (RTS: the shift empty and full) are not read: the
    // content models the shape in place and writes "0 0", "1 1", "0.01 1",
    // "3.25 3.25" alike.
    std::string freight_shape;
    // openRTS: ORTSFreightAnimPlace ( x y z yaw pitch roll ), where that
    // shape stands in the car and how it is turned (car_place.hpp); nothing
    // said: where the car's own is. RTS skips the word.
    CarPlace freight_place;
    std::vector<CarAttach> attached; // ORTSAttach, in the files' order
    std::vector<CarMirror> mirrors;  // ORTSMirror, in the files' order
    float width{}, height{}, length{}; // Size, m
    float mass{};               // kg (RTS reads tonnes)
    // load_wagon: what the car's loaded pair carries, kg (loaded_pair_load:
    // the pair's mass over its own); 0: no pair, or not a full one.
    float pair_load{};
    // load_wagon: the mass of the same car empty, kg, where this file is the
    // loaded one of a pair (empty_pair_name): the car's tare. 0: no pair, or
    // the pair is no lighter.
    float empty_pair_mass{};
    // load_wagon: what the loaded one of a pair carries itself, kg: its mass
    // over the empty one's, where that is the car full (loaded_pair_load);
    // else 0 and it is its mass, no cargo (docs/cargo.md, "The loaded file's
    // own cargo"). With it the empty one's file, for what an emptied car is.
    float own_load{};
    std::shared_ptr<const WagonDefinition> empty_pair;
    float wheel_radius{};       // m
    std::uint8_t wheels{};      // NumWheels
    // Coupling blocks in file order; the second is a copy of the first when
    // the file has one. RTS uses [0] at the joint behind a car and [1] at the
    // joint ahead of it (swapped for a flipped car), see 0x505414.
    std::array<Coupling, 2> couplings;
    Friction friction;
    std::array<float, 4> adhesion{};
    float pantograph_raise_time = 3.0f; // PantographRaiseTime, s (RTS default 3; <= 0 is 3)
    // PassengerCapacity: who boards at a stop (RTS 0x44247C: 200 for a
    // Carriage without it, 0 for anything else; negative read as 0).
    float passenger_capacity{};
    // A car of a passenger train where nothing names the train's category
    // (a stock rule's `c.passenger`; 2026-12-23, testers: a multiple
    // unit's cars are all Type ( Engine ), and an ЭД4М obeyed the freight
    // trains' speed posts). carries_passengers.
    bool passenger_train = false;
    DraftGear draft_gear = DraftGear::file; // under openRTS's couplers
    float derail_rail_height{};
    float derail_rail_force = 240000.0f;
    float derail_buffer_force{};
    // Body on its springs (RTS 0x44247C, used by 0x4F5B34). 0: the file has
    // none; RTS's model then uses mass * 30 / mass * 1.25, openRTS's its
    // kind's springs (body_modes).
    double frame_spring_stiffness{}; // FrameSpringStiffness
    double frame_spring_damping{};   // FrameSpringDamping
    // FrameOscCorrection: lateral amplitude, lateral frequency, vertical
    // amplitude factors (default 1, negative read as 0).
    float frame_osc_correction[3]{1.0f, 1.0f, 1.0f};
    BrakeEquipment brakes;
    std::string sound;          // RTSExteriorSound, else Sound
    std::string cab_sound;      // RTSCabinSound
    // A passenger car's salon (RTS 0x44247C, loaded by 0x515434): Wagon
    // Interior ( InteriorFile ( "x.s" flipped ) SoundInt ( "x.sms" )
    // DoNotHideExtInSalon ( n ) ). The file is relative to the car's folder
    // (a .repaint too), turned round in the car when flipped & 3 is not 0;
    // the sound is relative to its SOUND folder; DoNotHideExtInSalon & 3 not
    // 0 keeps the exterior drawn while the player is inside. RTS reads the
    // last two only with an InteriorFile.
    std::string interior;
    std::uint8_t interior_flipped{};
    std::string interior_sound;
    std::uint8_t keep_exterior_in_salon{};
    // Lights ( n Light ( ... ) ) and RTSLights: by LightID (RTS 0x44247C,
    // 0x50036C); an entry that was never given has no states.
    std::vector<LightDefinition> lights;
    // SMECable / HVBus ( front rear ) in the Wagon block of a car without
    // an engine: the cables run through it (a DMU's or an EMU's trailers,
    // .rtswag: Д1, ЭР2К; without them a motor car behind the trailers was
    // no slave of the head car, and the Д1's second diesel did not start).
    std::array<std::uint8_t, 2> sme_cable{};
    std::array<std::uint8_t, 2> hv_bus{};
    std::optional<EngineDefinition> engine;
    // Script mods' components (docs/mods-api.md §6.4): the stock rules'
    // (level 1) and the file's own ORTSComponents ( Component ( "type"
    // Field ( value ) ... ) SetComponent ( ... ) RemoveComponent ( "type" ) )
    // in the Wagon or Engine block (level 2), in their order.
    std::vector<CarComponentEntry> pack_components;
    std::vector<CarComponentEntry> components;
    std::string error;
    [[nodiscard]] bool ok() const noexcept { return error.empty(); }
    // The car's cable ends ( front rear ): an engine's from EngExtended, a
    // wagon's from its Wagon block.
    [[nodiscard]] const std::array<std::uint8_t, 2>& cable_ends(const bool hv) const noexcept {
        if (engine) return hv ? engine->hv_bus : engine->sme_cable;
        return hv ? hv_bus : sme_cable;
    }
};

// Parses one wagon / engine text (already merged with its companions).
[[nodiscard]] WagonDefinition parse_wagon(std::string_view bytes);
// TRAINS\TRAINSET\<folder>\<name>.wag or .eng with its .rtswag / .rtseng
// companion and RTSInclude files merged as RTS does, then openRTS's own
// companion (wagon_override_path) merged the same way over them.
// What openRTS's stock rules (simulation::StockRules, Luau) give a car over
// its file: the file < the rules < the companion. A distributor the file
// names (or a Luau one) stays; the compressor's governor goes over the
// file's.
struct WagonOverrides {
    std::optional<BrakeDistributor> distributor;
    std::optional<float> compressor_on, compressor_off; // atm
    std::optional<float> compressor_capacity;           // m³ of free air a minute
    std::optional<DraftGear> draft_gear;
    std::optional<bool> passenger_train;
    // The rules' `c.components`, in their order (level 1 of a car's mod components).
    std::vector<CarComponentEntry> components;
};
// A car that makes its train a passenger one when nothing names the
// train's category: a passenger car, or a stock rule's (a multiple unit's).
[[nodiscard]] inline bool carries_passengers(const WagonDefinition& car) noexcept {
    return car.kind == WagonKind::passenger || car.passenger_train;
}
// The car as parsed, its folder, its file (with the extension), an .eng.
using WagonRules = std::function<WagonOverrides(const struct WagonDefinition& car, std::string_view folder, std::string_view file,
                                                bool engine)>;
[[nodiscard]] WagonDefinition load_wagon(const core::Vfs& vfs, std::string_view folder, std::string_view name,
                                         bool engine, const WagonRules& rules = {});
// The same with this companion (its bytes, "" none) in place of the one the
// files have: the consist editor's, saved or not (docs/consist-editor.md,
// stage 3).
[[nodiscard]] WagonDefinition load_wagon(const core::Vfs& vfs, std::string_view folder, std::string_view name,
                                         bool engine, const WagonRules& rules, std::string_view companion);
[[nodiscard]] core::VirtualPath wagon_path(std::string_view folder, std::string_view name, bool engine);
// The content keeps a freight car twice, empty and loaded, as two files of
// one folder that differ in the last letter: "rzFr_Tanker-0007e" and
// "rzFr_Tanker-0007f". The loaded one's name for an empty one's (no
// extension); "" when `name` is not an empty car's.
[[nodiscard]] std::string loaded_pair_name(std::string_view name);
// And the empty one's for a loaded one's; "" when `name` is not a loaded car's.
[[nodiscard]] std::string empty_pair_name(std::string_view name);
// What the loaded one of such a pair carries by the two masses, kg; 0 when
// that is not the car full (no more than the empty one, under half of its
// mass or over five times it: docs/cargo.md, "A car's weight limit").
[[nodiscard]] float loaded_pair_load(float empty_mass, float loaded_mass) noexcept;
// The numbers that go with a car's cargo, its mass aside: the resistance, the
// brake shoes' force, the force that throws it off the rails.
struct PairForces {
    Friction friction;
    float max_brake_force{}, realistic_brake_force{}, derail_rail_force{};
};
// A loaded file's own or, `emptied`, its empty pair's
// (WagonDefinition::empty_pair); what the empty one does not give is the
// loaded one's.
[[nodiscard]] PairForces pair_forces(const WagonDefinition& file, bool emptied);
void put_forces(WagonDefinition& car, const PairForces& forces);
// Whether an emptied car of the loaded file may be drawn with its empty
// pair's shape: the same car by its length, wheels and couplers' places.
[[nodiscard]] bool empty_pair_fits(const WagonDefinition& file) noexcept;
// A car whose files this computer does not have, of the size (m) and mass
// (kg) a network game's train gives it: a plain freight car with an air
// brake, put in its place so the train is still there (openRTS, testers
// 2026-12-05: the ДСП saw no train whose locomotive he lacked).
[[nodiscard]] WagonDefinition stand_in_wagon(float width, float height, float length, float mass);
// openRTS's companion of a .wag / .eng: <name>.wag.openrts / .eng.openrts,
// in the file's syntax (Wagon ( ... ) / Engine ( ... ) blocks), merged as RTS
// merges its .rtswag (its values found first). A mod carries it
// (MODS_OPENRTS/<mod>/TRAINS/TRAINSET/<folder>/...), so a player's choice
// (the car menu's distributor) changes nothing of the content's own files.
[[nodiscard]] core::VirtualPath wagon_override_path(std::string_view folder, std::string_view name, bool engine);
// `text` (a companion's, may be empty) with its Wagon block's
// ORTSBrakeDistributor set to `distributor`, or taken out for inferred; the
// rest kept. Empty when nothing is left in it.
[[nodiscard]] std::string set_override_distributor(std::string_view text, BrakeDistributor distributor);
// The same with ORTSBrakeSensor418 ( 0 | 1 ), taken out for none.
[[nodiscard]] std::string set_override_sensor418(std::string_view text, std::optional<bool> fitted);
// The lights as a companion's Lights block (every light, by LightID) and an
// empty RTSLights (the file's own would be added after them).
[[nodiscard]] std::string write_lights(const std::vector<LightDefinition>& lights);
// `text` (a companion's) with its Lights / RTSLights blocks replaced by
// `lights`' (the inspector's lamps), or taken out for none.
[[nodiscard]] std::string set_override_lights(std::string_view text, const std::optional<std::vector<LightDefinition>>& lights);
// Where a lamp's state stands in the car and how it is turned: its
// Position, Azimuth and Elevation, a beam of the train's last car (Unit 3
// or 5) turned round the car's middle as the game has it. And the other
// way: `place` written into the state (a lamp has no roll).
[[nodiscard]] CarPlace light_place(const LightDefinition& light, const LightState& state) noexcept;
void place_light(const LightDefinition& light, LightState& state, const CarPlace& place) noexcept;
// A point of the car as its file has it, one line; the name such a file can
// have made of any text (a bracket is a square one there; "" none is left).
[[nodiscard]] std::string write_attach(const CarAttach& attach);
[[nodiscard]] std::string write_mirror(const CarMirror& mirror);
[[nodiscard]] std::string attach_name(std::string_view text);

// RTS value readers, exposed for tests.
[[nodiscard]] double rts_quantity_value(std::string_view token);
[[nodiscard]] double rts_product_value(std::string_view token);

} // namespace openrts::formats
