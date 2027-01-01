// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// A consist whose locomotives run legacy RTS DLLs (docs/train-dll.md): owns
// the x86 host for the consist, builds its mirrors from the .eng / .wag /
// cab .sd files, and per simulation step sends the cars' state and collects
// what the DLLs did. Locomotive controllers made by controller() turn those
// outputs into the simulation's EngineDemands.
//
// Use: create() -> enter(player car) -> every step: step(train) before
// train.step(). The consist must outlive the train's controllers' use of it
// (they turn inert when it is gone).

#include <array>
#include <cstdint>
#include <functional>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <openrts/core/vfs.hpp>
#include <openrts/dllhost/protocol.hpp>
#include <openrts/formats/cab_description.hpp>
#include <openrts/formats/rolling_stock.hpp>
#include <openrts/formats/route_database.hpp>
#include <openrts/formats/track_database.hpp>
#include <openrts/simulation/cab_brakes.hpp>
#include <openrts/simulation/electronic_map.hpp>
#include <openrts/simulation/milepost.hpp>
#include <openrts/simulation/recorder.hpp>
#include <openrts/simulation/klub.hpp>
#include <openrts/simulation/train.hpp>
#include <openrts/trainplugin/legacy_host.hpp>

namespace openrts::trainplugin {

// The air of trains with legacy DLLs under openRTS's realistic air model
// (docs/train.md, "Realistic air with DLL locomotives"; never with Legacy).
enum class DllAir : std::uint8_t {
    rts,       // as RTS: the DLLs' valves work the train's air themselves
    dll_valve, // the DLL's valve: its УР (Engine::UR) into the model's relay
    own_valve, // openRTS's 395 on the cab's handle (Brakes.dll's BR_395ID1), the DLL's direct vents (the ЭПК) kept
};
struct DllAirSetting {
    DllAir mode = DllAir::rts;
    // openRTS's cab brake devices in place of Brakes.dll's on the realistic
    // air (simulation/cab_brakes.hpp, docs/brakes-dll-replacement.md step
    // 2), for every car whose Brakes.dll parameters openRTS knows
    // (BrakesParameters); their numbers the books' (CabBrakeNumbers::openrts)
    // or Brakes.dll's.
    bool own_brakes = false;
    bool book_numbers = false;
};

// What a cab's Brakes.dll controls tell openRTS's valve (own_valve).
struct CabBrakes {
    int position = -1; // the 395's (simulation::ValvePosition), -1 not known
    int raw = -1;      // its control's state
    int controller_raw = -1; // the КПТ's (BR_KPTID1): the handle moved last sets the position
    bool by_controller = false; // the position is the КПТ's (it moved last)
    float charging{};  // the reducer's charging pressure (BR_REDID1), atm; 0: none
    int combined = 0;  // the combined valve (BR_KKID1): 0 normal, 1 double traction (cut out), 2 emergency
    // The blocking device усл. 367 (BR_367ID1) out of its operating state
    // (BR_367OPPOL): the 395 is cut off the pipe and its feed, and (not a
    // «Кран НМ» in its place, BR_RAZOBSHK) the 254 off the cylinders.
    bool blocked = false;
    // The separating cock (BR_RAZID1 with BR_RAZOBSHK) shut: the 395 off the
    // brake pipe (Brakes.dll charges the pipe only while it is not 0).
    bool separated = false;
    // The driver's valve is a 394 by its hint (BrakeCabControls::valve394):
    // no controller, its handle commands no ЭПТ.
    bool valve394 = false;
};
// The cab's controls read once (brake_cab_controls): per state, the 395's
// position (valve_states; empty: I..VI), the reducer's pressure ("[4.0]" ..
// "[5.9]", 0 not known), the combined valve's kind ("Двойная тяга",
// "Нормальное", "Экстренное").
struct BrakeCabControls {
    std::vector<std::int8_t> valve;
    std::vector<std::int8_t> controller; // the КПТ's, as the valve's
    // The driver's valve (BR_395ID) a 394 by its hint (valve_is_394): the
    // 394 has no controller, so its handle commands no ЭПТ (Крылов 1983,
    // §24, §25; the ЭП2Д's «394 кран машиниста», the 2ТЭ10М's «Тормоз
    // поезда усл. 394»).
    bool valve394 = false;
    std::vector<float> reducer;
    std::vector<std::int8_t> combined;
    // Its blowdown buttons (NONFIXED, the hint «Продувка …»: the ВЛ10's 15
    // and 16, the 2ЭС6's, the ЭП1М's; «Резервуар N»: the ВЛ82М's, the
    // ВЛ80с's; «Водоотвод гл. резервуаров»: the ЧС4т's): held off their
    // FixedState, each lets the main reservoir's air out
    // (simulation::air_use_rate).
    std::vector<std::uint32_t> blowdowns;
    // The tables of the locomotive's other cabs (BrakesLibrary::cabs from
    // the second on): the same cab file, their own switches.
    std::vector<BrakeCabControls> more;
    [[nodiscard]] const BrakeCabControls& of_cab(const std::size_t k) const { return k == 0 || k > more.size() ? *this : more[k - 1]; }
    // From the switches' states now; `last` the reading before (an unknown
    // state keeps its value).
    [[nodiscard]] CabBrakes read(const formats::EngineDefinition::BrakesLibrary& ids,
                                 const std::vector<dllhost::SwitchState>& switches, const CabBrakes& last = {}) const;
};
[[nodiscard]] BrakeCabControls brake_cab_controls(const formats::EngineDefinition::BrakesLibrary& ids,
                                                  const formats::CabDescription& cab);
// Brakes.dll's working cab of a locomotive with several in one car
// (BR_NUMCABS, the ЭП20's): the first whose blocking device 367
// (BR_367ID<k>) stands in BR_367OPPOL, as Brakes.dll's Run looks for it
// (decompiled, 2026-11-18); none: the first (k from 0).
[[nodiscard]] std::size_t working_cab(const formats::EngineDefinition::BrakesLibrary& ids,
                                      const std::vector<dllhost::SwitchState>& switches);

// A car's Brakes.dll parameters (its AuxLibrary's BR_*) as openRTS's cab
// brake devices take them (simulation/cab_brakes.hpp,
// docs/brakes-dll-replacement.md, step 2): each cab's switches and
// displays, and whether openRTS knows every one. A car with a parameter it
// does not know keeps Brakes.dll (the 334 and the custom 292 known since
// 2026-11-24); an id of -1 is no device.
struct BrakesParameters {
    bool present = false;
    std::string unknown;        // the first parameter openRTS does not know
    bool flipped = false;       // BR_FLIPCABS 1: the handles' states from I
    bool multiple_unit = false; // BR_MODE 1
    bool buffer_kvt = false;    // BR_BUFERKVT
    float charging{};           // BR_ZARPRESS, 0 not given
    std::int32_t block_operating = -1;     // BR_367OPPOL
    bool separating_fitted = false;        // BR_RAZOBSHK
    std::vector<std::int32_t> stop_valves; // BR_SK1 .. BR_SK<BR_SKNUM>
    // The air sounds: BR_130MODE / BR_224MODE not 0, the 31xx codes;
    // TRANS_SOUND 1, on the locomotive's SMS too.
    bool sounds_130 = false, sounds_224 = false, trans_sound = false;
    bool epk_sounds = false; // BR_EPKMODE not 0: the ЭПК key's 3903
    bool custom292 = false;  // BR_292CUSTOM: the engine's own 292 (openRTS's air has its distributor)
    struct Cab {
        std::int32_t valve = -1, controller = -1, reducer = -1, combined = -1, block = -1, separating = -1;
        std::int32_t independent = -1, independent_cock = -1, independent2 = -1, independent2_cock = -1;
        std::int32_t vk4 = -1, vk4_cock = -1;
        std::int32_t release = -1, emergency = -1; // ОТ, ЭТ
        std::int32_t ep_apply = -1, ep_release = -1, sensor418 = -1;
        std::int32_t gauge_cylinder = -1, gauge_pipe = -1, gauge_main_reservoir = -1, gauge_equalising = -1;
        std::int32_t lamp_ep_on = -1, lamp_ep_hold = -1, lamp_ep_brake = -1, lamp_pipe = -1;
        std::int32_t ep_volts = -1, ep_amps = -1;
        std::int32_t ppt = -1; // BR_PPTID: at 0 the КПТ works the ЭПТ by itself (the ЭП2Д)
        std::int32_t valve334 = -1; // BR_334ID: the ЭР2's and ЭР9's valve in place of the 395
    };
    std::vector<Cab> cabs; // BR_NUMCABS of them, at least one
    [[nodiscard]] bool understood() const noexcept { return present && unknown.empty(); }
};
[[nodiscard]] BrakesParameters brakes_parameters(const formats::EngineDefinition& engine);

// The handles' springs: in every
// cab the 254's, its second's (BR_254DID) and the КПТ's last position
// springs back to the next once neither the key that moves it there nor
// the mouse button is down. BR_FLIPCABS 1: from 0 to 1 (its key down,
// -1); else the 254's from 5 to 4, the КПТ's from 6 to 5 (its key up, +1).
struct BrakeSpring {
    std::int32_t id = -1;
    std::uint32_t from{}, to{};
    int direction{};
};
[[nodiscard]] std::vector<BrakeSpring> brake_springs(const BrakesParameters& parameters);

// A cab's КЛУБ switches and displays (KLUB_*<n>, PB_*<n>, the cab n from 1);
// an id of -1 is none.
struct KlubCabParameters {
    std::vector<std::pair<std::int32_t, simulation::KlubPress>> keys; // KLUB_B*ID<n>
    std::int32_t rb = -1, rbs = -1, epk_key = -1, cassette = -1, tskbm = -1, saut = -1;
    std::int32_t cab_switch = -1; // BR_367ID<n>: the cab works with it in BR_367OPPOL
    // Its displays: the screen (KLUB_DBIL<n>), the ALSN's lights
    // (KLUB_DALS<n>, KLUB_DPOM<n> screens; KLUB_B1POM<n> .. B8POM<n> lamps).
    std::int32_t screen = -1, dals = -1, dpom = -1;
    std::array<std::int32_t, 8> lamps{-1, -1, -1, -1, -1, -1, -1, -1};
    // ТСКБМ's (TSKBM_DISP<n> a screen; TSKBM_PIT<n>, TSKBM_L1<n> .. L3<n> lamps).
    std::int32_t tskbm_screen = -1, tskbm_power = -1;
    std::array<std::int32_t, 3> tskbm_lamps{-1, -1, -1};
    // САУТ's: its keys (SAUT_KOMID, GRID, YKID, K20ID, PODID, OTPID), the
    // ОС switch (SAUT_OSID), its screens (SAUT_DBID, SAUT_DFID).
    std::array<std::int32_t, 6> saut_keys{-1, -1, -1, -1, -1, -1};
    std::int32_t saut_os = -1, saut_db = -1, saut_df = -1;
    // The КЛУБ block's own САУТ keys, the САУТ block's twins (testers
    // 2026-12-05: they did nothing): KLUB_BSKID К20, KLUB_BSPID подтяг,
    // KLUB_BSOID отпр (by SautKey: k20, pod, otp), and KLUB_BSCID ОС, held
    // as SAUT_OSID.
    std::array<std::int32_t, 6> klub_saut_keys{-1, -1, -1, -1, -1, -1};
    std::int32_t klub_saut_os = -1;
    [[nodiscard]] const simulation::KlubPress* key(std::int32_t id) const noexcept;
};

// Brakes.dll's КЛУБ as openRTS's КЛУБ takes it (simulation/klub.hpp):
// its settings and each cab's switches
// and displays (BR_NUMCABS cabs).
struct KlubParameters {
    bool present = false;
    simulation::KlubSettings settings;
    std::vector<KlubCabParameters> cabs = std::vector<KlubCabParameters>(1); // at least one
    std::int32_t working_position = -1;           // BR_367OPPOL
    std::vector<std::int32_t> power;              // KLUB_PIT1 .. KLUB_PIT<KLUB_PCOUNT> given (a missing one: on)
    // САУТ's power (SAUT_PIT1 .. SAUT_PIT<SAUT_PCOUNT>, every one on), its
    // 162 km/h (SAUT_MODE 1, or SAUT_MODET's switch at SAUT_MODEON).
    std::vector<std::int32_t> saut_power;
    bool saut_mode = false;
    std::int32_t saut_mode_switch = -1;
    std::uint32_t saut_mode_on{};
    std::int32_t flip = -1;                       // PB_FLIP: the cab whose forward is the car's back (from 0)
    std::int32_t setup_index = -1;                // PB_SETUP's index in the library's parameters
    // Its lamp (KLUB_PLAMP) and the cab's texture change for the backlight (KLUB_TCHNUM).
    std::int32_t lamp = -1, backlight = -1;
    // TRANS_SOUND 1: Brakes.dll posts its sounds on the locomotive's SMS too
    // (the outside and the cab's), not only on its own (0x404B10).
    bool trans_sound = false;
    // The working cab as Brakes.dll's КЛУБ finds it: the
    // only one, else the first whose 367 stands in BR_367OPPOL; -1 none.
    [[nodiscard]] int working_cab(const std::vector<dllhost::SwitchState>& switches) const noexcept;
};
[[nodiscard]] KlubParameters klub_parameters(const formats::EngineDefinition& engine);
// Brakes.dll's speed recorder and ALSN vigilance as openRTS's takes them
// (simulation/recorder.hpp): `present`
// with `SL_SPEED1` given (its part of Run); `own`: openRTS's runs it (not
// with the УКБМ, SL_SETUP 8, nor the КПД-3, SL_KPDSPD1: Brakes.dll's yet).
struct RecorderParameters {
    bool present = false, own = false;
    simulation::RecorderSettings settings;
    std::int32_t speed1_index = -1, kpd_index = -1; // SL_SPEED1's and SL_KPDSPD1's in the library's parameters
    float speed1 = -1.0f;                           // SL_SPEED1's value (given back with Brakes.dll's recorder)
    float kpd_value = -1.0f;                        // SL_KPDSPD1's (the same, the КПД-3's)
    std::int32_t setup_index = -1;                  // SL_SETUP's (the МУ's gate: its 0x10)
    bool trans_sound = false;
};
[[nodiscard]] RecorderParameters recorder_parameters(const formats::EngineDefinition& engine);
// Why "without Brakes.dll" leaves Brakes.dll loaded on this engine: empty
// when openRTS has all of it; else "no Brakes.dll", "no КЛУБ", "speed
// recorder", "КПД-3", "УКБМ / МУ" or the brake parameter openRTS does not
// know (BR_PPTID1, BR_334ID1...).
[[nodiscard]] std::string brakes_dll_kept_reason(const formats::EngineDefinition& engine);
// The folder the train's DLLs run in (LegacyHost::start), RTS's own: they
// name some of the installation's files from it ("../USAVPP_ROUTES/...",
// "../RTS_TAPES/..."), so it lies right in the installation, beside its
// TRAINS: `rts_root` (the folder of rts1.exe) when it does, else RTS, else
// TRAINS itself. Empty: `vfs` has no TRAINS on the disk.
[[nodiscard]] std::filesystem::path dll_working_folder(const core::Vfs& vfs, const std::filesystem::path& rts_root);
// mdd_Libraries/Brakes/ChangeStanc.bto: the КЛУБ's station names (upper case).
[[nodiscard]] std::vector<std::pair<std::u16string, std::u16string>> load_klub_station_names(const core::Vfs& vfs);
// The working cab's devices for step_cab_brakes, as its switches stand.
// `valve`: its driver's valve's position as CabBrakes reads it (-1 not
// known: the state by BR_FLIPCABS); `exchange`: Brakes.dll's var + 32
// (protocol AuxExchange); `systems`: the engine's BrakeSystemsEngaged.
[[nodiscard]] simulation::CabBrakeControls cab_brake_controls(const BrakesParameters& parameters, std::size_t cab,
                                                              const std::vector<dllhost::SwitchState>& switches,
                                                              const CabBrakes& valve, dllhost::AuxExchange exchange,
                                                              std::uint16_t systems);
// The blocking device усл. 367's lock (BR_367ID<k>), as RTS keeps it with
// Brakes.dll and as the real 367M's locking piston does (Крылов 1983, §28,
// p. 117: its handle turns only once the brake pipe is vented): moving a
// cab's 367 to any state is refused while another cab's has its key in
// (state not 0) or while the brake pipe at the car `pipe` is over 0.2 atm.
// Not on an engine with a separating cock (BR_RAZOBSHK): there a plain cock
// stands in the 367's place (the ЭД4М's, ЭД2Т's and ЧС7's «Кран НМ»),
// which turns freely. Where Brakes.dll is not loaded openRTS asks this
// before the move (LegacyConsist::operate, drag); until 2026-12-23 nothing
// did, and the ВЛ10's 367 turned with the pipe charged (testers).
[[nodiscard]] bool brake_lock_refuses(const BrakesParameters& parameters, const std::vector<dllhost::SwitchState>& switches,
                                      std::uint32_t id, float pipe);
// What openRTS's devices show on a cab's gauges and lamps (displays by
// BrakesParameters' ids; the УР only in the working cab).
void show_cab_brakes(const BrakesParameters& parameters, std::size_t working, const simulation::CabBrakeOutput& shown,
                     std::vector<dllhost::DisplayState>& displays);
// The values of those gauges (display id, value), as show_cab_brakes puts
// them: for the cab's displays the DLLs read (a train's DLL may draw a
// needle of its own after Brakes.dll's: the 2ЭС6's ТЦ1 after its ТЦ2).
[[nodiscard]] std::vector<std::pair<std::uint16_t, float>> cab_brake_gauges(const BrakesParameters& parameters, std::size_t working,
                                                                            const simulation::CabBrakeOutput& shown);

// A switch's AssignKey keys as RTS keeps them in ActSwitch::Key (+72, the
// loader 0x45AE90): per key, two at most, its virtual-key code and its
// modifiers (1 Shift, 2 Ctrl or Control, 4 Alt), the parts joined by '+'.
// RTS takes the code as VkKeyScanW's low byte (0x45B008, 0x45B19C; Space
// 0x20): a letter's upper case, a digit itself, ; ' [ ] , . / - = ` \ their
// VK_OEM codes (0xBA...). openRTS gives the US layout's codes, the physical
// keys its own key handling binds (RTS took the layout active at its start).
// DLLs read them: the MaDaDev Brakes.dll's Run springs the 254 handle and
// the driver's valve back from their unfixed positions unless
// GetAsyncKeyState of its key, or of the left mouse button, is down. Before
// 2026-11-16 openRTS gave the character itself, ';' 0x3B, ''' 0x27 (the
// right arrow's code), '[' 0x5B (the Windows key's): the 2ES6's valve in I
// and the 254 in its last position sprang back while held, the key's
// repeat put them there again (testers: they jerked and crackled).
void switch_key_bytes(const std::vector<std::string>& keys, std::uint8_t (&out)[4]);

struct LegacyCar {
    const formats::WagonDefinition* definition = nullptr;
    core::VirtualPath file; // its .eng / .wag (relative DLL and cab paths start here)
    std::uint32_t uid{};    // the .con UiD the DLLs see (not unique between consists)
    std::uint32_t key{};    // unique in the game (0: none): reconsist() follows the car by it
};

// What the world tells the DLLs each step.
struct LegacyWorld {
    double day_time = 12.0 * 3600.0; // s since midnight
    bool night = false;
    // The game has the keyboard (its window focused, no text typed): the
    // DLLs' GetAsyncKeyState sees the keys; otherwise none is down.
    bool keyboard = true;
    // The Windows virtual-key codes the gamepad holds (the viewer's
    // gamepad.hpp): the DLLs' GetAsyncKeyState sees them down too.
    std::vector<std::uint8_t> pad_keys;
    // The player sits at the desk at the rear end of a cab with a desk at
    // each end (one shape, two desks: the ЧС4т): the train is driven from
    // that end (RTS train +4 bit 0x40, RTS_TRAINDIR) as from a turned cab.
    bool rear_desk = false;
    // The player's cab's InteriorWindows (1 open), in .sd order.
    std::vector<std::uint8_t> cab_windows;
    float air_temperature = 20.0f;   // °C
    // V and Hz at the pantographs for cars whose CarState carries no line
    // (the route's electrification not modelled).
    float line_voltage = 3000.0f;
    float line_frequency = 0.0f;
    // The ALSN's code frequency on the track under the player's train's
    // front, Hz (25 under an AC line, else 50; 0 unknown): openRTS's КЛУБ
    // takes no codes on another (simulation::KlubInputs::alsn_frequency).
    float alsn_frequency = 0.0f;
    dllhost::SpeedLimitInput route, signal, event; // m/s, m
    // The route's limit at the leading end, m/s (-1 none; SpeedLimit::at_head):
    // openRTS's КЛУБ's, which holds a rise for the entered length itself
    // (`route.limit` waits for the rear, as the DLLs are given it).
    float route_head_limit = -1.0f;
    std::vector<dllhost::SignalInput> signals_ahead; // the next obeyed signal (Cabin::Signal)
    // ALSN's arrays (dllhost::StepRequest) and the next speed post.
    std::vector<dllhost::SignalInput> alsn_ahead, alsn_behind, alsn_passing;
    // Another train's nearest car beyond the front, behind the rear (m, -1
    // none; SignalSystem::other_train): openRTS's КЛУБ takes no codes of the
    // signals beyond it (not the DLLs' arrays).
    float other_train_ahead = -1.0f, other_train_behind = -1.0f;
    // The distances of the shunting signals among alsn_ahead and alsn_behind
    // (SignalPosition::shunting): openRTS's КЛУБ's too.
    std::vector<float> shunting_ahead, shunting_behind;
    // The codes in the rails under the train's ends (openRTS's signalling):
    // openRTS's КЛУБ's and recorder's too; the DLLs go by their arrays.
    simulation::RailCodes rails;
    float next_limit = -1.0f;
    float next_limit_distance = -1.0f;
    // The limit ahead along the train's own way to be braked to first
    // (SpeedLimit::strictest; none lower: the next one): openRTS's САУТ's
    // while the КЛУБ goes by the entered track's way.
    float strictest_limit = -1.0f, strictest_distance = -1.0f;
    // The route database the SignalInputs' units index (RTSSignalData), the
    // TDB the track item list names, and the route's SpeedLimit, m/s (a
    // resuming speed post's Value, RTS 0x482680).
    const formats::RouteDatabase* route_database = nullptr;
    const formats::TrackDatabase* tdb = nullptr;
    float route_speed_limit = 0.0f;
    // The speed posts' limits without the routes' +3 km/h
    // (simulation::without_tolerance) in RTSGetTrackItems too.
    bool limits_without_tolerance = false;
    // openRTS's КЛУБ's next object line: platforms, crossings and limits in
    // place of the target signal, as Brakes.dll's (KlubScreenInputs::objects_line);
    // with the map the entered track's, its switches too.
    bool klub_objects = true;
    // Every car's auxiliary libraries' variable stacks in its output
    // (CarOutput::aux_vars): the golden runs (openrts-train-check --record).
    bool record_aux_vars = false;
    // RTSGetTrackItems: the player's train's items (RTS 0x4808DC) and how
    // far ahead and behind the list reaches.
    std::vector<dllhost::TrackItemEntry> track_items;
    float items_range = 0.0f;
    // The SMS objects' trigger pair states (RTSIsSMSTriggerOn).
    std::vector<dllhost::SoundPairState> sound_pairs;
    // The player's train's car whose tape rolls (simulation/tape.hpp), -1 none.
    std::int32_t tape_car = -1;
    // openRTS's КЛУБ's electronic map (simulation/electronic_map.hpp): the
    // target for track `number` from the player's train's front, a КЛУБ's
    // map state kept here. Empty: no map (Brakes.dll's way).
    std::function<simulation::EkTarget(std::uint32_t number, simulation::EkState& state)> electronic_map;
    // Its target while the track's sign is wrong (ElectronicMap::other_way):
    // `target`, electronic_map's this step, `state` as it left it.
    std::function<simulation::EkTarget(std::uint32_t number, const simulation::EkState& state, simulation::EkTarget target)> electronic_map_other_way;
    // The player's train's coordinate (simulation/milepost.hpp): each
    // engine's Engine::CurrentMilepost.
    simulation::MilepostState milepost;
    // The player's clicks on his train's displays' buttons since the last
    // step (openrts_ts.h's OpenRTS_NextDisplayEvent); LegacyDriver::step
    // clears them once given.
    std::vector<dllhost::DisplayEventInput> display_events;
};

class LegacyConsist {
public:
    struct Outputs {
        std::vector<dllhost::CarOutput> cars;
        bool valid = false;
        // Started cold (TrainState 0): the main reservoirs empty, and
        // openRTS's compressors (the realistic air) off until a DLL reports
        // a pantograph up, a diesel on, its own compressor or traction.
        bool cold = false;
        // openRTS's КЛУБ's ЭПК or КОН venting the pipe at a car (by the
        // index of `cars`; set_own_klub).
        std::vector<std::uint8_t> klub_vent;
        std::vector<float> klub_saut_service; // openRTS's САУТ's УР reduction asked, atm (KlubOutput::saut_service)
        // The switches the player's own control desk holds between two
        // positions (set_smooth_switch), by car and id.
        std::vector<std::pair<std::size_t, std::uint32_t>> smooth_switches;
        // openRTS's cab brake devices' air sounds since the last step, by
        // car, and whether a car's devices worked (own_brakes): its
        // controller writes them (through the read-only outputs it holds),
        // the next step() puts them on Brakes.sms in place of Brakes.dll's.
        mutable std::vector<std::vector<std::uint16_t>> own_air_sounds;
        mutable std::vector<std::uint8_t> own_air;
        // ... and their gauges (display id, value) by car, for the cab's
        // displays the DLLs read as they read Brakes.dll's (the next step
        // writes them after Brakes.dll's Run, or in its place).
        mutable std::vector<std::vector<std::pair<std::uint16_t, float>>> own_gauges;
        // A locomotive's sections (own_brakes, the testers' 2026-11-21: the
        // ВЛ10У's 254 braked and released the first section only): each
        // car's driven car of its group (the sections next to it its DLL
        // took, LocoFlags 0x10 without 1), -1 none; and what the driven
        // cab's independent brake valve asks of them, by the driven car
        // (its controller writes it; not a multiple unit's, BR_MODE 1,
        // whose 254 is its head car's).
        std::vector<std::int32_t> section_master;
        struct SectionBrake {
            bool set = false;
            float independent{};        // the independent brake's target, atm
            bool release_train = false; // the engine's own train brake let off (I)
        };
        mutable std::vector<SectionBrake> section_brake;
    };

    // nullptr (with `error`) when no car has a DLL or the host cannot start.
    [[nodiscard]] static std::unique_ptr<LegacyConsist> create(const core::Vfs& vfs,
                                                               const std::filesystem::path& cache_root,
                                                               std::vector<LegacyCar> cars,
                                                               const std::filesystem::path& rts_root,
                                                               std::string* error,
                                                               const std::filesystem::path& host_executable = {},
                                                               const core::VirtualPath* route = nullptr);
    ~LegacyConsist();

    // The player takes locomotive `car` (Init of it and its multiple-unit group).
    // `state`: Init's start state as an activity's TrainState (0 cold, 1 on,
    // 2 / 3 running), -1 from the train (`running`).
    bool enter(std::size_t car, const simulation::Train& train, bool running = true, int state = -1);
    // Every car's air as the last enter() left it (Init writes the
    // pressures itself: RTS keeps them, LegacyCab::attach puts them in).
    [[nodiscard]] const std::vector<dllhost::CarAir>& entered_air() const noexcept { return entered_air_; }
    // A train just made, started cold (enter_new_train): Outputs::cold.
    void set_cold_start(bool cold) noexcept { outputs_->cold = cold; }
    // One round trip: the trains' state in (the player's first, as the
    // last reconsist ordered them), the DLLs' outputs out.
    bool step(double dt, const std::vector<const simulation::Train*>& trains, const LegacyWorld& world);
    bool step(double dt, const simulation::Train& train, const LegacyWorld& world) { return step(dt, {&train}, world); }
    // Cars were coupled on or cut off: `trains` are the host's trains now,
    // the player's first, then the parts cut off from it, whose DLLs keep
    // running as in RTS (cars matched by key); `sims` their trains. The DLLs
    // of the cars that stay keep their state; new engines join the groups
    // (bound and initialised as slaves); a car in no train keeps its state
    // until it comes back. When the player's engine is no longer in the
    // first train, player() is none until enter(). False: the host failed
    // (start again with create()).
    bool reconsist(const core::Vfs& vfs, std::vector<std::vector<LegacyCar>> trains,
                   const std::vector<const simulation::Train*>& sims);
    // The trains' RTS kinds for the next reconsist (default: the first the
    // player's, 1, the rest LOOSE, 3); 2 (another player's) keeps a train's
    // DLLs bound without running them.
    void set_train_types(std::vector<std::uint32_t> types) { train_types_ = std::move(types); }
    // Each train's start for its engines bound at the next reconsist (ReconsistTrain::start_state).
    void set_train_starts(std::vector<std::int16_t> starts) { train_starts_ = std::move(starts); }
    // Cars with a DLL that came back from the parked ones (by their keys)
    // since the last call: their DLLs as they left them.
    [[nodiscard]] std::size_t take_restored() { return std::exchange(restored_, std::size_t{0}); }
    // A saved game (RTS 0x57194C, docs/reverse/train-dll.md §20): each
    // locomotive's DLL state by its car's key (LegacyCar::key), opaque bytes
    // to keep; restore_state() puts them back into the cars with those keys
    // (after the trains are set up and the player entered: RTS runs Init and
    // then writes the saved state over it). False: no host, or it failed.
    [[nodiscard]] bool save_state(std::vector<std::pair<std::uint32_t, std::vector<std::uint8_t>>>& states);
    bool restore_state(const std::vector<std::pair<std::uint32_t, std::vector<std::uint8_t>>>& states);
    bool reconsist(const core::Vfs& vfs, std::vector<LegacyCar> cars, const simulation::Train& train);
    [[nodiscard]] std::size_t trains() const noexcept { return train_first_.size() - 1; }
    [[nodiscard]] std::size_t train_size(std::size_t train) const noexcept {
        return train + 1 < train_first_.size() ? train_first_[train + 1] - train_first_[train] : 0;
    }
    // Train `train`'s car `car` (train 0: the player's, as output(car)).
    [[nodiscard]] const dllhost::CarOutput* output(std::size_t train, std::size_t car) const;
    [[nodiscard]] bool has_dll(std::size_t train, std::size_t car) const;
    [[nodiscard]] std::unique_ptr<simulation::CarModule> controller(std::size_t train, std::size_t car) const;
    // The player moves a cab switch of `car` to `state`: CanSwitch, then the
    // host moves it (Switched fires when it gets there). False if refused.
    bool operate(std::size_t car, std::uint32_t id, std::uint32_t state);
    // Drags switch `id` (DragSwitchRequest): `delta` in states, or lets it go.
    bool drag(std::size_t car, std::uint32_t id, float delta, bool release);

    [[nodiscard]] const dllhost::CarOutput* output(std::size_t car) const;
    [[nodiscard]] const formats::CabDescription* cab(std::size_t car) const;
    // Train `train`'s car `car`: its cab's Brakes.dll controls as openRTS's
    // valve reads them (the 395's position, the reducer, the combined valve).
    [[nodiscard]] CabBrakes cab_brakes(std::size_t train, std::size_t car) const;
    [[nodiscard]] bool has_dll(std::size_t car) const;
    [[nodiscard]] const std::vector<dllhost::ModuleReport>& modules() const noexcept { return modules_; }
    [[nodiscard]] std::size_t player() const noexcept { return player_; }
    // The farthest RTSGetTrackItems asked for in the last step, m (0: none).
    [[nodiscard]] float items_wanted() const noexcept { return items_wanted_; }
    // What the DLLs asked of the tape in the last step (RTSSetIntegerG 7),
    // once: nothing when `set` is false.
    struct TapeRequest {
        bool set = false;
        bool restart = false; // started (again): a new file
        std::int32_t car = -1; // the player's train's car, -1 stopped
    };
    [[nodiscard]] TapeRequest take_tape_request() { return std::exchange(tape_request_, TapeRequest{}); }
    [[nodiscard]] bool alive() const;
    [[nodiscard]] std::string error() const;
    // Its host busy with a call that outran its time (LegacyHost::busy):
    // the train goes on with the last outputs; how long.
    [[nodiscard]] bool busy() const;
    [[nodiscard]] double busy_seconds() const;
    [[nodiscard]] std::string take_messages();
    // A controller for `car` reading this consist's outputs.
    [[nodiscard]] std::unique_ptr<simulation::CarModule> controller(std::size_t car) const;
    // The air of its trains under the realistic air model (every controller
    // of this consist follows it at once).
    void set_air(DllAir mode) noexcept {
        if (stubbed_count_ == 0 || mode != DllAir::rts) air_->mode = mode; // without Brakes.dll: never RTS's air
    }
    [[nodiscard]] DllAir air() const noexcept { return air_->mode; }
    // openRTS's cab brake devices in place of Brakes.dll's, with the books'
    // numbers or Brakes.dll's (DllAirSetting::own_brakes, book_numbers).
    // Car `car`'s switch `id` stands where its frame is, not at its State:
    // openRTS's brakes read the independent brake valve between its steps
    // (the player's own control desk, a real valve on a potentiometer; the
    // mouse's drags stay at the steps).
    void set_smooth_switch(std::size_t car, std::uint32_t id, bool smooth);
    void set_own_brakes(const bool own, const bool books) noexcept {
        air_->own_brakes = own || stubbed_count_ > 0;
        air_->book_numbers = books;
    }
    // Brakes.dll not loaded on the cars whose every part of it openRTS has
    // (a КЛУБ's locomotive on openRTS's brakes, no speed recorder:
    // docs/brakes-dll-replacement.md "The rest", 7), for the consists made
    // from now on; those keep openRTS's КЛУБ and brakes whatever is chosen
    // after (Brakes.dll is not there to go back to).
    static void set_without_brakes_dll(bool on) noexcept;
    // From the next consist: 64-bit builds of the DLLs (name_64.dll) on
    // openrts-dllhost64 where every DLL car has them; without them, or off,
    // the 32-bit DLLs (a car with a 64-bit build alone still runs it).
    static void set_prefer_64bit_dlls(bool on) noexcept;
    // From the next consist: openRTS's САВПЭ in place of the installed one
    // (docs/savpe.md): the САВПЭ's Usavp.dll (AuxLibrary) not loaded.
    static void set_own_savpe(bool on) noexcept;
    [[nodiscard]] static bool own_savpe() noexcept;
    // The module is the installed САВПЭ's (Usavp.dll; not the locomotives' Usavpl.dll).
    [[nodiscard]] static bool is_savpe_module(const std::string& module);
    // The library is a САВПЭ: that module, naming the САВПЭ's «Сеть» or
    // screen (USAVP_SW, USAVP_DISP: simulation::savpe_controls). In a cab
    // without a САВПЭ the same Usavp.dll runs other devices alone (the
    // ЭР9's with the ПМУ alone, PMU_*; the ЭП2Д's, USAVP_MODE alone): no
    // САВПЭ there, so openRTS's neither speaks nor takes its place (testers
    // 2026-12-24: its welcome at the start in such a cab).
    [[nodiscard]] static bool is_savpe_library(const formats::AuxLibraryDefinition& library);
    // The engine has a САВПЭ (a library of it is_savpe_library).
    [[nodiscard]] static bool has_savpe(const formats::EngineDefinition& engine);
    // The library is an informer without a screen of its own (that module,
    // simulation::savpe_informer): silent till its train's number, entered on
    // the КЛУБ, has a timetable.
    [[nodiscard]] static bool is_informer_library(const formats::AuxLibraryDefinition& library);
    // The engine has one, and no САВПЭ.
    [[nodiscard]] static bool has_informer(const formats::EngineDefinition& engine);
    // The engine's САВПЭ Usavp.dll (is_savpe_library) also runs other devices:
    // a key not of the САВПЭ's (USAVP_*), as the ИТП's ITP_* (the screen and
    // keys of the route indicator, ЭД4М, ЭД9М) or the roller route board's
    // PMU_* (the ЭР9П's, its rollers turned by the DLL). openRTS's САВПЭ has
    // neither, so such a consist keeps the installed Usavp.dll.
    [[nodiscard]] static bool savpe_runs_other_devices(const formats::EngineDefinition& engine);
    // Made with openRTS's САВПЭ: its cars' САВПЭ Usavp.dll not loaded. A
    // consist with no САВПЭ (has_savpe) keeps its Usavp.dll, neither stubbed
    // nor beside: openRTS's САВПЭ is off there.
    [[nodiscard]] bool savpe_stubbed() const noexcept { return savpe_stubbed_; }
    // Made with openRTS's САВПЭ, a car's Usavp.dll kept for its other devices
    // (savpe_runs_other_devices): openRTS's САВПЭ works beside it (its screen,
    // keys and voice; the ИТП or route board the DLL's).
    [[nodiscard]] bool savpe_beside() const noexcept { return savpe_beside_; }
    [[nodiscard]] bool bits64() const noexcept { return bits64_; }
    [[nodiscard]] std::size_t without_brakes_dll() const noexcept { return stubbed_count_; }
    [[nodiscard]] bool own_brakes() const noexcept { return air_->own_brakes; }
    // openRTS's КЛУБ-У in place of Brakes.dll's (simulation/klub.hpp;
    // docs/brakes-dll-replacement.md, step 3.4), with the air not as RTS's:
    // on the player's train's cars whose Brakes.dll has a КЛУБ (PB_SETUP 2)
    // and one cab, Brakes.dll's is switched off (its PB_SETUP without 2)
    // and openRTS's works the ЭПК (Outputs::klub_vent), draws the screen and
    // the lamps, sounds its beeps and whistle on Brakes.sms and leaves in
    // Brakes.dll's variables what the train's DLL reads of a КЛУБ. Switched
    // on, it starts afresh: the track and the train's data to be entered.
    void set_own_klub(const bool own) noexcept { own_klub_ = own || stubbed_count_ > 0; }
    [[nodiscard]] bool own_klub() const noexcept { return own_klub_; }
    // The cars it works on in the last step.
    [[nodiscard]] std::size_t klub_cars() const noexcept { return klub_working_; }
    // Car `car`'s definition (nullptr past the train).
    [[nodiscard]] const formats::WagonDefinition* car_definition(std::size_t car) const noexcept {
        return car < cars_.size() ? cars_[car].definition : nullptr;
    }
    // Its state on a car (nullptr: not there).
    [[nodiscard]] const simulation::KlubState* klub_state(std::size_t car) const;
    // The kilometre its ЭК shows while it keeps to a line the train is not
    // on (EkState::beside), at the driven end; none: the train's own.
    [[nodiscard]] std::optional<float> klub_milepost(std::size_t car) const;

private:
    struct KlubCar;
    void klub_before(dllhost::StepRequest& request);
    void klub_after(const dllhost::StepRequest& request, const LegacyWorld& world);
    void sections_after();
    // The air sounds of openRTS's cab brake devices in place of Brakes.dll's.
    void own_air_after();
    std::vector<std::int8_t> trans_sound_; // by car: TRANS_SOUND 1 (-1 not read yet)
    void klub_key(std::size_t at, std::uint32_t id);
    KlubCar* klub_car(std::size_t at);
    void klub_save(std::uint32_t key, std::vector<std::uint8_t>& bytes) const;
    void klub_restore(std::size_t at, std::vector<std::uint8_t>& bytes);
    void recorder_save(std::uint32_t key, std::vector<std::uint8_t>& bytes) const;
    void recorder_restore(std::size_t at, std::vector<std::uint8_t>& bytes);
    // By the car's key; nullptr: no КЛУБ of Brakes.dll that openRTS's can take.
    std::unordered_map<std::uint32_t, std::unique_ptr<KlubCar>> klub_;
    // openRTS's speed recorder and ALSN vigilance in place of Brakes.dll's
    // (with its КЛУБ: the same switch).
    struct RecorderCar;
    RecorderCar* recorder_car(std::size_t at);
    // Brakes.dll not loaded (set_without_brakes_dll): by car; what its Run
    // and Switched did for the train's DLL, openRTS's.
    std::vector<std::uint8_t> stubbed_;
    std::size_t stubbed_count_ = 0;
    bool without_brakes_dll_ = false; // as it was when the consist was made
    bool savpe_stubbed_ = false;      // its Usavp.dll not loaded (set_own_savpe when it was made)
    bool savpe_beside_ = false;       // set_own_savpe when it was made, Usavp.dll kept for an ИТП
    // The consist's DLLs run on openrts-dllhost64 (their 64-bit builds).
    bool bits64_ = false;
    // Cars whose Brakes.dll is not loaded for want of a 64-bit build (by key).
    std::unordered_set<std::uint32_t> forced_stub_;
    struct StubCar {
        float distance = 0.0f;           // the distance, for the train's DLL
        std::uint32_t braking = 0;       // a braking position, for the train's DLL
        std::vector<dllhost::SwitchState> switches; // the cab's after the last step
        float pipe = 0.0f;               // its brake pipe at the last step, atm (the 367's lock)
    };
    std::unordered_map<std::uint32_t, StubCar> stub_cars_; // by the car's key
    // Brakes.dll's CanSwitch where it is not loaded: the 367's lock
    // (brake_lock_refuses) on car `at` (of all the trains' cars).
    [[nodiscard]] bool stub_lock_refuses(std::size_t at, std::uint32_t id) const;
    void refresh_stubbed();
    void stub_before(dllhost::StepRequest& request, const std::vector<const simulation::Train*>& trains);
    void stub_after();
    void recorder_before(dllhost::StepRequest& request);
    void recorder_after(const dllhost::StepRequest& request, const LegacyWorld& world);
    // A line in the log for each ЭПК trip of a КЛУБ (Brakes.dll's or
    // openRTS's): the car, the cab, why (its flags), the speed.
    void epk_watch(const dllhost::StepRequest& request);
    std::unordered_map<std::uint32_t, std::unique_ptr<RecorderCar>> recorder_;
    bool own_klub_ = false;
    std::size_t klub_working_ = 0;
    // mdd_Libraries/Brakes/ChangeStanc.bto (the КЛУБ's station names).
    std::vector<std::pair<std::u16string, std::u16string>> station_names_;

    LegacyConsist() = default;
    std::vector<dllhost::CarInput> inputs(const std::vector<const simulation::Train*>& trains, const LegacyWorld* world) const;
    std::vector<dllhost::CarInput> inputs(const simulation::Train& train, const LegacyWorld* world) const {
        return inputs(std::vector<const simulation::Train*>{&train}, world);
    }
    // Where each train's cars begin in cars_ (and the end): [0] = 0.
    std::vector<std::size_t> train_first_{0, 0};
    [[nodiscard]] std::size_t flat(std::size_t train, std::size_t car) const {
        return train + 1 < train_first_.size() && car < train_first_[train + 1] - train_first_[train] ? train_first_[train] + car : SIZE_MAX;
    }

    std::unique_ptr<LegacyHost> host_;
    std::vector<LegacyCar> cars_;
    std::vector<formats::CabDescription> cabs_;
    std::vector<bool> dll_;
    std::vector<dllhost::ModuleReport> modules_;
    std::shared_ptr<Outputs> outputs_ = std::make_shared<Outputs>();
    std::shared_ptr<DllAirSetting> air_ = std::make_shared<DllAirSetting>();
    // Each engine's Brakes.dll in BR_MODE 1 (a multiple unit's), by its
    // definition: inputs() gives such a car its ЭПТ level in its independent
    // brake under openRTS's devices, as that Brakes.dll does.
    mutable std::unordered_map<const void*, bool> multiple_unit_;
    std::size_t player_ = SIZE_MAX;
    std::vector<dllhost::CarAir> entered_air_;
    std::vector<std::uint32_t> train_types_;
    std::vector<std::int16_t> train_starts_;
    // Switches to turn on before the next step (car, id): a recorder's
    // power switches when the train starts already on (Brakes.dll's start).
    std::vector<std::pair<std::size_t, std::uint32_t>> start_switches_;
    std::size_t restored_ = 0;
    std::string messages_;
    std::vector<char> epk_vented_; // by car: its ЭПК tripped at the last step
public:
    // The host's number of car `car`'s auxiliary library `name` (AuxLibraryName,
    // case ignored), -1 when it has none or its module was not found: its
    // index in CarOutput::aux_vars and aux_sound.
    [[nodiscard]] int aux_library(std::size_t car, std::string_view name) const;

private:
    // Per car: each AuxLibrary of the .eng as the host numbers them (only
    // the ones whose module was found), -1 missing.
    std::vector<std::vector<std::int16_t>> aux_index_;
    // The sound scripts the host has tables of (by path), for new cars.
    std::map<std::string, std::int32_t> sound_paths_;
public:
    // The codes a car's sound scripts start and stop their compressor's
    // loop by (a stream looping a compressor_sound_file: MK*.wav, *kompr*,
    // *compr*, komp.wav ...): the DLL's
    // compressor sound, which openRTS's compressor follows as it does
    // MSTS's 12 / 13 (the ЭП1М's 101 / 102: testers 2026-11-29, its sound
    // on for ever, the DLL waiting for more air than the .eng's cut-out).
    // `elsewhere`: the car's scripts sound no compressor, another car of its
    // train with the same DLL does (a multiple unit's compressors are on its
    // head and trailer cars, the ЭР2's, ЭД2Т's, ЭД4М's; its motor cars'
    // .eng compressor is a stand-in). `peers`: the other cars of its train
    // with the same DLL (the consist's car indices); a multiple unit's cars
    // (with seats) with a DLL in the same folder too (the ЭД2Т's ed2t.dll
    // and ed4m.dll).
    struct CompressorCodes {
        std::vector<std::uint32_t> on, off;
        bool elsewhere = false;
        std::vector<std::size_t> peers;
    };
private:
    std::map<std::string, CompressorCodes> compressor_paths_; // by script path
    std::map<std::uint32_t, CompressorCodes> compressor_codes_; // by car key
    std::int32_t sound_count_ = 0;
    std::filesystem::path cache_root_;
    std::optional<core::VirtualPath> route_;
    // Cars cut off (by key), as the host keeps them, until coupled again.
    struct Parked {
        LegacyCar car;
        formats::CabDescription cab;
        bool dll = false;
        std::vector<std::int16_t> aux_index;
    };
    std::unordered_map<std::uint32_t, Parked> parked_;
    std::unordered_set<std::uint32_t> items_sent_;
    std::unordered_set<std::int32_t> units_sent_;
    float items_wanted_ = 0.0f;
    TapeRequest tape_request_;
};

// Engine outputs of a legacy DLL as the simulation's demands.
void apply_engine_output(const dllhost::EngineOutput& out, simulation::EngineDemands& demands);

// The player's first entering of a train just made, as RTS does it: the
// cars start with no air (the Wagon constructor 0x4FD65C clears its first
// 0x184 bytes, every pressure), Init writes what its start wants (the
// MaDaDev VL80T and EP1M: cold pipe and main reservoir 0, on 5.0 / 7.0,
// running 5.2 / 8.5), then (0x46955C, once a train) every car takes the
// player's engine's pipe, charging pipe, cylinder, auxiliary reservoir and
// control chamber; main reservoirs stay each engine's. enter()'s result.
bool enter_new_train(LegacyConsist& consist, std::size_t car, simulation::Train& train, bool running = true, int state = -1);

// What each state of a cab's 395 control is (simulation::ValvePosition, -1
// not known), read from its StateHints ("[I]" .. "[VI]", "[Vа]" / "[VЭ]",
// or words: "экстренное", "поездное", "перекрыша" ...): cabs order them
// either way (the ЭД9М's I..VI, the ВЛ80С's VI..I). Without hints a 7-state
// control is taken as I..VI.
[[nodiscard]] std::vector<std::int8_t> valve_states(const formats::CabSwitch& control);
// A driver's valve whose hint names the 394 («Тормоз поезда усл. 394», «394
// кран машиниста:») and not the 395: one without the ЭПТ's controller.
[[nodiscard]] bool valve_is_394(const formats::CabSwitch& control);

// Whether a sound file (a stream's loop in a car's .sms) is a compressor's:
// *kompr*, *compr*, *компр* anywhere, or a word of its name MK, komp or
// comp with a number or none (MK.wav, mdd_CHS2_x-MK.wav, chs2t_komp.wav,
// tsrsound_chs4-komp2.wav), or the make KT or PK with its number
// (x-vl10-kt6.wav, r_pk35.wav). LegacyConsist::CompressorCodes come from them.
[[nodiscard]] bool compressor_sound_file(std::string_view file);

// A controller for car `car` of `outputs` (LegacyConsist::controller makes
// them; tests make them on outputs of their own). `cab`: its cab's brake
// controls (brake_cab_controls); empty: the 395's states I..VI, no reducer.
// `brakes`: its Brakes.dll's parameters, `brakes_library` that library's
// number in the host (aux_library; -1 none), for DllAirSetting::own_brakes.
// `compressor`: its scripts' compressor codes (none: its DLL's 12 / 13).
[[nodiscard]] std::unique_ptr<simulation::CarModule> make_legacy_controller(
    std::weak_ptr<const LegacyConsist::Outputs> outputs, std::size_t car, std::shared_ptr<const DllAirSetting> air,
    BrakeCabControls cab = {}, BrakesParameters brakes = {}, int brakes_library = -1, LegacyConsist::CompressorCodes compressor = {});

} // namespace openrts::trainplugin
