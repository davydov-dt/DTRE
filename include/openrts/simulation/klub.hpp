// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <openrts/simulation/rail_code.hpp>

// openRTS's КЛУБ-У in place of MaDaDev's Brakes.dll's
// (docs/brakes-dll-replacement.md, step 3). It behaves as the installed one
// does, set against it run by run: the signal from RTS's ALSN arrays, the limits, the permitted
// speed and its curve, the vigilance requests, the whistle and the ЭПК,
// the keys and the commands. The screen and the lamps are drawn from its
// state by the caller. Its state keeps Brakes.dll's variables by their
// meaning (the offsets in the comments), so a run can be set against a
// golden run of Brakes.dll (openrts-train-check --klub shadow).
namespace openrts::simulation {

// A signal of the ALSN array of the running direction (RTS's SignalsInfo).
struct KlubSignal {
    float distance{};             // m
    std::uint32_t aspect[4]{};    // NORMAL, DISTANCE, SHUNTING, INFO heads' states
    std::uint32_t flags{};        // 1 NORMAL, 2 DISTANCE, 0x10 beyond an obstruction; 0x20: Б forced
    float speed_limit = -1.0f;    // m/s, -1 none
    // openRTS's: the signal's route database unit (dllhost::SignalInput::unit,
    // -1 none): the ЭК's target found in the array by it (KlubState::stop_beyond).
    std::int32_t unit = -1;
    // openRTS's: a shunting signal by its lamps (simulation::shunting_signal), whatever its heads' function.
    bool shunting = false;
};

// A switch on the ЭК's way (KlubScreenInputs::way_items); none of RTS's types.
inline constexpr std::uint8_t klub_switch_item = 100;
// A track item as RTSGetTrackItems gives it (the screen's lines, САУТ's
// announcements).
struct KlubTrackItem {
    std::uint8_t type{};        // 2 speed post, 3 platform, 4 siding, 5 level crossing, klub_switch_item
    float distance{};           // m from the front ahead (under the train: < 0), from the rear behind
    std::uint16_t pos{};        // 1 ahead, 2 behind, 4 under the train
    std::u16string name;        // a platform's station, a siding's name
    std::uint32_t flags{};      // a speed post's
    float value{};              // a speed post's limit, m/s
};

// САУТ's keys (SAUT_*ID<n>).
enum class SautKey : std::uint8_t { kom, gr, yk, k20, pod, otp };

// What САУТ (PB_SETUP 1, docs/brakes-dll-replacement.md "The rest", 3) reads besides
// the КЛУБ's: openRTS's (`own`) runs in the КЛУБ's step in place of
// Brakes.dll's.
struct SautInputs {
    bool own = false;
    bool powered = false;        // every SAUT_PIT on
    bool high = false;           // SAUT_MODE 1, or SAUT_MODET's switch at SAUT_MODEON: 162 km/h at most (else 102)
    bool clock = false;          // PB_SETUP 16: the clock on its screen
    float acceleration{};        // Wagon +72, m/s²
    float cylinder{};            // Wagon +96, atm
    bool ept = false;            // Engine +104 bit 2
    std::uint32_t brake_bits{};  // the valve in a braking position
    std::int32_t reverser{};     // Engine +128
    bool traction = false;       // Engine +136 not 0
    float equalising{};          // Engine +84
    float milepost{};            // Engine +140, km (CurrentMilepost)
    std::u16string_view signal_name; // Cabin +136's (RTSSignalData +16)
    std::span<const KlubTrackItem> items; // RTSGetTrackItems'
    bool flipped = false;        // the car's Wagon::Flags bit 0 (RTSGetTrackItems swaps ahead and behind)
    std::span<const SautKey> keys;        // the working cab's pressed (CanSwitch)
    // Each cab (BR_NUMCABS): working (the only one, or its 367 in
    // BR_367OPPOL), SAUT_SWID on, SAUT_OSID on, KLUB_KASS on; after this
    // step's Run (Switched): SAUT_SWID turned on, PB_RB moved.
    struct Cab {
        bool working = false, on = false, os = false, cassette = false;
        bool turned_on = false, rb_moved = false;
    };
    std::span<const Cab> cabs;
    std::int32_t flip = -1; // PB_FLIP: the cab (from 0) whose forward is the car's back
    // The limits of the way the train really goes (m/s, m; -1 none), given
    // while the КЛУБ's own (KlubInputs::limit, next_limit) are the entered
    // track's way's: САУТ goes by its track devices, not by the number
    // entered (a tester, 2026-12-31: braked for the 40 of a crossover the
    // train did not take). Not given: the КЛУБ's.
    bool own_limits = false;
    float limit = -1.0f, next_limit = -1.0f, next_limit_distance = -1.0f;
};

// A САУТ display's objects as one step left them (SAUT_DBID's 0 .. 5,
// SAUT_DFID's 0 .. 4); what it did not set is the cab's.
struct SautObject {
    std::int32_t state{};
    float blink{};
    std::u16string text;
    bool state_set = false, blink_set = false, text_set = false;
};
struct SautScreen {
    std::array<SautObject, 6> db{};
    std::array<SautObject, 5> df{};
};

// The КЛУБ's keys (KLUB_B*ID).
enum class KlubKey : std::uint8_t {
    digit,     // B0 .. B9 (KlubPress::digit)
    plus,      // BPL
    minus,     // BMN
    reset,     // BSB: the entry 0
    command,   // BK (К)
    enter,     // BVV (ВВОД)
    track,     // BP (П)
    data,      // BL: the train's data
    vk,        // BVK (ВК)
    mp,        // BMP (МП)
    backlight, // BPS
    info,      // BI
    // BF (F): the ALSN's frequency without the ЭК, 25, 50, 75 Hz in turn
    // (openRTS's; Brakes.dll does nothing with it).
    frequency,
    // BSO (ОТПР) of the КЛУБ's / БЛОК's own keypad: К280 for the КЛУБ
    // (openRTS's, testers 2026-12-21); its САУТ part goes as SautKey::otp.
    // The САУТ block's own ОТПР (SAUT_OTPID) is САУТ's alone.
    departure,
};
struct KlubPress {
    KlubKey key{};
    std::uint8_t digit{};
};

// The КЛУБ's parameters (the BRAKES library's AuxLibraryParameters).
struct KlubSettings {
    std::uint32_t setup = 7;     // PB_SETUP: 1 САУТ, 2 the КЛУБ, 4 ТСКБМ and the periodic vigilance, 8 the БЛОК
    float alsn_delay = 0.0f;     // ALSN_DELAY, s
    float green_speed = -1.0f;   // KLUB_GRSPD, km/h (-1 none)
    float yellow_speed = -1.0f;  // KLUB_YLSPD, km/h
    float block_length = 1000.0f; // KLUB_BLUCH, m
    bool ept = false;            // BR_EPT: a wagon 25 m (else 14) for the rising limits
    bool has_screen = true;      // KLUB_DBIL given (the target's beep)
    bool cassette_given = false; // KLUB_KASS given: ВВОД's confirmation needs the cassette in
    bool block_mode = false;     // BLOCK_MODE (the БЛОК's whistle codes)
    std::uint32_t screen_type = 0;  // KLUB_BILTYPE (2: the ЭП2К's screen)
    bool block_scale_150 = false;   // BLOCK_MODE 1: the БЛОК's bars to 150 km/h (else 300)
    // openRTS: the locomotive has an ЭПК (NOEPK.json clears it). Without
    // one the vigilance still whistles, but nothing vents the pipe through
    // it and no ЭПК bit is written; the КОН and ТСКБМ stay.
    bool epk_fitted = true;
    // openRTS: the top of the screen's own speed arcs (its "Скорость красная"
    // SECTOR's ValuesRange), 0 none: Brakes.dll's 150 / 300 then. The ЭП2Д's
    // screen goes to 140 while Brakes.dll counts to 150, so its red arc stood
    // 10 km/h under the permitted speed (testers 2026-11-27).
    float block_arc_scale = 0.0f;
};

// What the КЛУБ gets this step.
struct KlubInputs {
    float dt{};
    float speed{}; // m/s, the engine's (Wagon::Velocity as the DLL has it)
    // RTS's ALSN call (the cab has scripted signal lights): the running
    // direction's array (empty: none), Cabin::Signal as RTS set it before
    // (the leading cab: the next signal, else aspect 0; another cab: 8),
    // cars ahead of the engine (no codes), the train's lowest limit, the
    // next speed post's limit and distance.
    bool alsn = true;
    std::span<const KlubSignal> signals;
    KlubSignal cab_signal{.aspect = {0, 0, 0, 0}};
    // The rails' code under the cab's end (openRTS's signalling codes the
    // track here): taken in place of the next signal's aspect, whose
    // distance and speed stay the signals'. Not given: by the signals.
    RailCode rail;
    bool cars_ahead = false;
    float limit = -1.0f, next_limit = -1.0f, next_limit_distance = -1.0f; // m/s, m/s, m
    // The ЭК's: the limit in force, the next one, a switch its way takes off
    // the straight (not a speed post): KlubWhy says so.
    bool limit_switch = false, next_limit_switch = false;
    // The cab.
    bool powered = true;   // every KLUB_PIT on
    bool epk_key = true;   // the ЭПК key (Engine::ALSNOn)
    bool rb_held = false;  // the РБ down (ВК, МП)
    // The РБС down: ВК with it standing on К gives Б as with the РБ (the
    // real КЛУБ-У's, testers 2026-12-03; Brakes.dll's takes the РБ only).
    bool rbs_held = false;
    // The ALSN's code frequency on the track here, Hz: 25 on an AC line, 50
    // else (75 none of the routes gives yet); 0 unknown (no check). The
    // КЛУБ's own (KlubState::frequency) is the route's in the ЭК mode; the F
    // key's without the ЭК, and another than the route's for 6 s, the codes
    // are lost (no codes: Б after З or Ж, К after КЖ; testers 2026-12-03).
    float alsn_frequency{};
    bool tskbm = false;    // ТСКБМ switched on (TSKBM_SW of any cab): no periodic vigilance
    bool saut = false;     // САУТ switched on (SAUT_SWID; PB_SETUP 1)
    float saut_permitted{}; // its permitted speed, km/h
    bool wheelslip = false; // Engine::WheelSlip
    float cylinder{};      // the higher of the engine's cylinders, atm (КОН)
    double day_time{};     // s since midnight (command 4)
    bool cassette = false; // KLUB_KASS's switch on (the ЭК's cassette in)
    // The keys pressed before this step (CanSwitch: they act at once).
    std::span<const KlubPress> keys;
    // Switched after this step's Run (RTS moves a cab switch after the
    // DLLs' Run): the РБ / РБС moved either way, the ЭПК key turned to
    // `epk_key_to` (Engine::ALSNOn from then: `epk_key` the next step).
    bool rb = false, rbs = false;
    bool epk_key_turned = false, epk_key_to = false;
    // A switch of the car moved after this step's Run (Brakes.dll's
    // Switched): ТСКБМ's timer starts again.
    bool switched = false;
    // Engine::ALSNOn as this step's Run found it (the train's DLL sets it
    // too, as the ЭП20 started "on"): ТСКБМ's; -1 as `epk_key`.
    int alsn_on = -1;
    // САУТ (PB_SETUP 1): openRTS's with `saut_in.own` (then `saut` and
    // `saut_permitted` above are its own), else Brakes.dll's.
    SautInputs saut_in;
    // openRTS's electronic map (electronic_map.hpp) for the entered track,
    // the leading cab's: the ЭК mode or "без ЭК", and the distance to the
    // map's target (the entered track's signal, whatever way the switches
    // lie). Not given: Brakes.dll's way (a number entered is the ЭК, the
    // target the next signal as the switches stand).
    struct ElectronicMap {
        bool given = false;
        bool matched = false;
        bool has_target = false;
        float distance{}; // m
        // The train's direction as the map knows it (its stations' routes,
        // Ч… even, Н… odd; EkState::parity): 1 even, -1 odd, 0 not known.
        int parity = 0;
        // The target's route database unit (EkTarget::unit, -1 none): the
        // signals beyond it are the ALSN array's past the signal of that
        // unit (KlubState::stop_beyond).
        std::int32_t unit = -1;
        // The target stands with its back to the train, the track's sign
        // entered wrong (klub_sign_back(), EkTarget::back).
        bool back = false;
    } ek;
};

// var + 8 (KlubState::flags).
namespace klub_flag {
inline constexpr std::uint32_t command_mode = 0x1, kgf = 0x2, lamp_test = 0x4, vigilance = 0x8, tskbm = 0x10,
                               line14_cylinder = 0x20, white_799 = 0x40, white_809 = 0x80, second_set = 0x100, dps = 0x200,
                               train_mode = 0x400, double_traction = 0x800, permit_20 = 0x1000, white_entry = 0x2000,
                               saut_diagnostics = 0x4000, track_entry = 0x8000, right_entry = 0x10000, backlight = 0x20000,
                               stood_at_kzh = 0x80000, traction_262 = 0x100000, epk_test = 0x200000, overspeed = 0x400000,
                               warning = 0x800000, epk_vented = 0x1000000, white_permit = 0x2000000, fresh_entry = 0x4000000,
                               developer = 0x8000000, over_permitted = 0x10000000;
}
// var + 4's bits the КЛУБ keeps (KlubState::device).
namespace klub_device {
inline constexpr std::uint32_t tskbm_on = 0x8, saut_on = 0x40, kon_vented = 0x200, kon = 0x400, reversed = 0x800,
                               tskbm_whistle = 0x2000, after_kzh = 0x100000, distance_white = 0x200000, tskbm_warning = 0x400000;
}

struct KlubState {
    // Cabin::Signal as the КЛУБ leaves it: the aspect shown (0 К, 1 КЖ,
    // 2 Б, 3 .. 5 Ж, 6 .. 7 З, 8 none), its distance, limit, flags.
    KlubSignal signal{.aspect = {7, 0, 0, 0}};
    std::uint32_t device{};               // var + 4 (klub_device)
    std::uint32_t flags = klub_flag::train_mode; // var + 8 (klub_flag)
    std::uint32_t marks{};                // var + 128: 1 the target's beep, 2 the curve's, 4 КЖ's request, 8 the slip's, 0x20 Б's
    std::uint32_t limit_marks{};          // var + 88: 0x4000 the signal's limit 0, 0x40000 a rising limit held
    float timer{};                        // + 24: vigilance (5 the whistle, 12 the ЭПК, 45 vented)
    float limit{};                        // + 80, km/h
    float signal_from_50{};               // + 84
    // САУТ's (it knows where the train is by its track devices): the
    // signal actually ahead, not the ЭК's target (the testers, 2026-11-21);
    // the same where openRTS's map gives none.
    float saut_signal_distance{}, saut_from_50{};
    float target_speed{}, target_distance{}; // + 116, + 120
    // openRTS's (klub_real_rules()): the train signal beyond the target one,
    // m from the front (-1 none known): the first train signal of the ALSN
    // array past the target (the map's by its unit in the ЭК mode, else the
    // first train signal), its metres past the target added to the
    // target's distance as the КЛУБ has it (the map's). The КЛУБ does not
    // see past its target (testers 2026-12-21; their 2026-12-17 rule looked
    // at its real aspect): on Ж in the ЭК mode it is taken as closed,
    // whatever it shows, and the permitted speed is under the stop curve
    // to it as well (KlubWhy::curve_stop_beyond), unless К282 is in force.
    // Past the yellow with its Ж still held (code_passed): the signal now
    // ahead itself.
    float stop_beyond = -1.0f;
    // openRTS's states of the testers' 2026-12-21 rules (klub_real_rules()):
    // К282 (taken on Ж): the driver knows the signal beyond the yellow one
    // is open, no stop curve to it. Over once the code is not Ж or the
    // target signal is passed (its distance comes back up; the last seen
    // kept here) and the next one's code taken (k282_passed till then).
    bool k282 = false;
    float k282_target = -1.0f;
    bool k282_passed = false;
    // Б came after Ж, no other code since: the signal ahead has a stop
    // curve, open or not (KlubWhy::curve_white_after_yellow; without the ЭК
    // 60 at most and 20 towards the end of KLUB_BLUCH, as at КЖ:
    // KlubWhy::white_after_yellow).
    bool after_yellow = false;
    // К280, or the keypad's ОТПР (KlubKey::departure), taken on Б after Ж:
    // the signal ahead is open, no stop curve to it. Over once a code comes
    // or that signal is passed.
    bool k280 = false;
    float k280_target = -1.0f;
    // КЖ without the ЭК once the train stood: 1 permitted 0 until the
    // signal opens or a track number is entered (KlubWhy::kzh_standing; the
    // ВК's 20 still lets the train on), 2 let go by a track entered, 0 none
    // (any other code, the ЭК). kzh_stand_entries: track_entries then.
    std::uint8_t kzh_stand = 0;
    std::uint32_t kzh_stand_entries{};
    float permitted{};                    // + 140, km/h
    float signal_metres{};                // + 144
    std::uint32_t entry{};                // + 132
    float message_time{};                 // + 136, s (a command's message: 2 s)
    std::uint32_t white_speed = 40;       // + 148, km/h
    float periodic{};                     // + 152, s
    float tone{};                         // + 156, s
    std::uint32_t track{};                // + 160: the track number (0x7F), 0x80 the right track
    std::uint32_t driver{}, train_number{}, axles{}, wagons{}, mass{}; // + 164 .. + 180
    std::uint32_t field{};                // + 184: the train's data field (1 .. 5)
    float rise_run{}, accepted_limit{};   // + 188, + 192
    float white_start = -1.0f;            // + 196
    float run{};                          // + 200, m (powered)
    float time_shown = -1.0f;             // + 208 (command 4)
    float refresh{}, slip_time{}, shown_speed{}; // + 212, + 216, + 220
    std::uint32_t alsen_table{}, alsen_count{}; // + 240, + 244
    float redraw{}, blink{}, powered_time{}; // + 284, + 300, + 304
    float yellow_run{};                   // + 332, m
    float own_limit{};                    // + 336, km/h
    // openRTS's: how far the signal that gave КЖ was at the last step (-1
    // none). Opened without codes (a shunting signal) it keeps giving КЖ
    // until the train passes it; К only past it (the testers, 2026-12-02).
    float kzh_distance = -1.0f;
    // openRTS's: the train came in the train order, the codes taken in the
    // train mode (З or Ж) since the КЛУБ was switched on. With a shunting
    // signal ahead (nearer than the train signal) a КЖ is taken only then,
    // else Б; before a prohibiting train signal КЖ at once (testers
    // 2026-12-05, the real КЛУБ-У's). Off with the power and in the
    // shunting mode (klub_real_rules()).
    bool train_order = false;
    // _Run's: the ALSN delay, the aspect before, the ЭПК part's last aspect
    // and АЛС-ЕН count, КОН.
    std::uint32_t accepted_aspect = 7, accepted_count{}; // + 72, + 248
    float delay_timer{};                  // + 68 (ALSN_DELAY at the start)
    // openRTS's (klub_real_rules(); testers 2026-12-28: a yellow signal
    // ahead gave its 60 before the Ж came): the signal's speed is its
    // code's and comes with it, after ALSN_DELAY. The speed (m/s, < 0
    // none) and the Б's mark of the code taken; whether another one is on
    // its way (`code_held`: the aspect and the speed those of the one
    // taken); how far the signal actually ahead was at the last step (-1
    // none), and whether it was passed with the code on its way
    // (`code_passed`: the signal now ahead not known yet).
    float accepted_speed = -1.0f;
    bool accepted_forced = false;
    bool code_held = false;
    bool code_passed = false;
    float code_distance = -1.0f;
    // САУТ knows the signals by its track devices: the limit, the target
    // and its metres by the signal ahead itself, while `code_held` or while
    // it has the limits of the train's own way (`saut_way`: SautInputs::
    // own_limits; the signal then at its own distance, not the map's).
    float ahead_limit{}, ahead_speed{}, ahead_distance{}; // km/h, km/h, m
    bool saut_way = false;
    std::uint32_t previous_aspect{};      // + 64
    std::uint32_t epk_aspect = 7;         // + 48
    std::uint32_t count_seen{};           // + 228
    float kon_timer{};                    // + 16, s
    bool kon_vented = false;              // + 20
    // openRTS's: the ЭПК key turned off on the move, one after another (the
    // count clears a minute after the last one, testers 2026-12-11). The
    // fourth vents through the КОН at once, no delay (instruction Л230: the
    // КЛУБ-У, the БЛОК; testers 2026-12-10).
    std::uint32_t kon_offs{};
    float kon_off_age{}; // s since the last of them
    // openRTS's: one tone when the permitted speed shown rises (the real
    // КЛУБ-У's and the БЛОК's, testers 2026-12-17; Brakes.dll's beeps only
    // at a rising limit taken after the train's length). The speed shown
    // at the last redraw (km/h; -1 not shown: unpowered, the ЭПК key off,
    // the start), where the rise under way began (-1 none) and whether it
    // had its tone (or another tone told it), the time since the КЛУБ's
    // last notice tone or key (s).
    float rise_shown = -1.0f;
    float rise_from = -1.0f;
    bool rise_told = false;
    float notice_age = 0.0f;
    bool epk_bit = false;                 // var + 32 bit 1
    float drawn_permitted{};              // the permitted speed as the screen shows it (САУТ's under it), set at each redraw
    // Why the permitted speed is what it is (openRTS, the tape's field 48
    // and the log: testers 2026-11-29, to catch a 40 for a moment): a
    // KlubWhy, the speed (km/h) and the metres it names; the target the
    // signal's (else the next limit).
    std::uint8_t why{};
    float why_speed{}, why_distance{};
    bool target_signal = false;
    bool saut_rules = false;              // САУТ's speed in place of the КЛУБ's (the screen's "С", "САУТ" on the БЛОК)
    // Command 799 waits for its speed: on white only once it is entered (the
    // real КЛУБ-У's way; Brakes.dll's is on white at once, at the speed
    // before). openRTS's own, not Brakes.dll's.
    bool white_799_entry = false;
    // П N ВВОД (the field showing the last track) waits for its признак
    // правильности (ПРИЗН. ПРАВ. ВВОД, the field showing the last sign): the track number, and the ЭК's target
    // with it, change only then (the real КЛУБ-У's way, the testers'
    // 2026-11-21; Brakes.dll's changes at the first ВВОД, its field 0).
    // openRTS's own, not Brakes.dll's.
    std::uint32_t pending_track{};
    // Tracks entered (with their sign): a new one, the same number too,
    // starts the ЭК afresh (EkState). openRTS's own.
    std::uint32_t track_entries{};
    // К1 entered (the ЭК onto the next line at a fork, testers 2026-12-23):
    // the map takes or refuses each (EkState::branch_requests). The screen
    // shows nothing of it. openRTS's own.
    std::uint32_t branch_entries{};
    // How long the track's sign (ПР / НП) has not been the one of the
    // train's direction (s): put right at klub_sign_delay. openRTS's own.
    float sign_wrong{};
    // The sign is the driver's as entered: from the entry till the map has
    // found it right. One that turned wrong under way (the line's numbering
    // changed) is none of theirs (klub_sign_back()). openRTS's own.
    bool sign_entered = false;
    std::uint32_t drawn_flags = klub_flag::train_mode; // `flags` where the redraw shows the request (before its overspeed check)
    // openRTS's (klub_real_rules(); testers 2026-12-28): the request (and
    // its whistle) is the overspeed's alone: over by itself once the speed
    // is not above the permitted one, no РБ. Any other cause coming in
    // makes it a request for the РБ.
    bool overspeed_request = false;
    bool started = false;
    // The map gives nothing for the entered track ("без ЭК" with a number
    // entered: none of the map's, 99, off its way; KlubInputs::ek).
    bool ek_off = false;
    // The ALSN frequency it receives, Hz (25, 50, 75; 0 before its first
    // step), and how long it has not been the route's (s;
    // KlubInputs::alsn_frequency). openRTS's own.
    std::uint32_t frequency{};
    float frequency_off{};
    // ТСКБМ (PB_SETUP 4; docs/brakes-dll-replacement.md "The rest", 2):
    // its timer (s; 90 at the start and on any switch, 60 in the
    // developer's mode) and the timer as this step's screens show it
    // (before its fall).
    float tskbm_timer = 90.0f;
    float tskbm_shown = 90.0f;
    // САУТ (PB_SETUP 1), openRTS's: its flags (beside the КЛУБ's
    // limit_marks), its timers and values.
    std::uint32_t saut_flags{};           // + 88 (0x1 .. 0x20000 but the КЛУБ's)
    float saut_display_timer{};           // + 92
    float saut_reminder{};                // + 96
    float saut_target{};                  // + 100, km/h
    float saut_mode_distance{};           // + 104, m
    float saut_mode_start{};              // + 108 (the coordinate, km × 1000... as Brakes.dll keeps it)
    float saut_mode_time{};               // + 112, s
    std::uint32_t saut_aspect{};          // + 124: the aspect last announced
    float saut_coefficient_timer{};       // + 252
    float saut_shown{};                   // + 256, km/h
    float saut_stop_timer{};              // + 260
    float saut_clock{};                   // + 288 (0.3 s)
    float saut_caught{};                  // + 292: the УР where it caught up
    float saut_distance{};                // + 308, m
    std::uint32_t saut_coefficient = 33;  // Engine +120 (Flags): Init's 33, 67 in the 162 km/h mode
    bool saut_started = false;
    bool saut_braking = false;            // its braking (kept between its redraws)
    // openRTS's САУТ service braking (saut_service_braking(); not Brakes.dll's,
    // which only cuts traction): the speed's margin under the permitted one
    // at its last redraw (km/h; 99 none), the УР's reduction asked (atm), how
    // long it has been asked at that depth (s).
    float saut_margin = 99.0f;
    float saut_service = 0.0f;
    float saut_service_timer = 0.0f;
};

// What set the КЛУБ's permitted speed (KlubState::why).
enum class KlubWhy : std::uint8_t {
    none,
    limit,          // the limit in force (the route's, a speed post's)
    limit_switch,   // the ЭК's switch passed off the straight
    limit_rising,   // a higher limit waits until the train has run its length
    curve_signal,   // braking to the signal ahead's speed
    curve_stop,     // braking to the signal ahead (КЖ, no codes: to stop)
    curve_limit,    // braking to the next limit (a speed post)
    curve_switch,   // braking to the next limit, the ЭК's switch off the straight
    red_yellow,     // КЖ: 60 at most
    button_20,      // the 20 km/h button (КЖ, no codes)
    no_codes,       // no codes: 0
    white,          // white: 40
    white_speed,    // white: the speed entered (799, 809)
    shunting,       // the shunting mode: 60
    saut,           // САУТ's speed
    floor_10,       // 10 at least
    curve_stop_beyond, // Ж: braking to the signal beyond the yellow one, taken as closed (KlubState::stop_beyond)
    // openRTS's, testers 2026-12-21:
    kzh_standing,             // КЖ without the ЭК, stood: 0 until the signal opens or a track is entered
    curve_white_after_yellow, // Б after Ж in the ЭК mode: braking to the signal ahead, to stop
    white_after_yellow,       // Б after Ж without the ЭК: 60 at most, 20 towards the end of KLUB_BLUCH
};
// The reason in Russian, for the tape and the log: "стрелка по отклонению
// (ЭК) 43 через 240 м" and the like; none: empty.
[[nodiscard]] std::string klub_why_text(const KlubState& s);
// The permitted speed the reason is for: this step's, САУТ's as drawn.
[[nodiscard]] inline float klub_why_permitted(const KlubState& s) noexcept {
    return s.why == static_cast<std::uint8_t>(KlubWhy::saut) ? s.drawn_permitted : s.permitted;
}

// openRTS's САУТ brakes as the real САУТ-ЦМ does (testers 2026-11-26: it
// only cut traction, as Brakes.dll's): over the permitted speed a service
// application of 0.5 atm, 0.3 more every 5 s it stays over (1.5 at most),
// released 3 km/h under it. False: as Brakes.dll (traction alone), for
// tests: the game has no setting for it since 2026-11-29 (testers: the
// САУТ always brakes). Read each step.
inline bool& saut_service_braking() {
    static bool on = true;
    return on;
}

// The signal that gave КЖ opened to a shunting aspect (without codes, or
// white on its train head: code Б) keeps giving КЖ until the train passes
// it, standing or running; К only past it (testers 2026-12-02 and
// 2026-12-12: the real track's coding). False: К at once, as Brakes.dll and
// the old RTS (the shadow against Brakes.dll's golden runs). Read each step.
inline bool& klub_kzh_until_passed() {
    static bool on = true;
    return on;
}

// The real КЛУБ-У's rules the testers gave on 2026-12-05: no КЖ with a
// shunting signal ahead out of the train order (KlubState::train_order), the МП key on З or Ж as on Б, the
// shunting mode's 60 for САУТ too; and since 2026-12-17 a tone when the
// permitted speed shown rises (KlubState::rise_shown, the КЛУБ-У's and the
// БЛОК's); no codes in the shunting mode, in double traction (РДТ) nor
// behind cars (KlubInputs::cars_ahead), the КЖ taken before forgotten in
// the first two; РДТ from the shunting mode too, never on КЖ or К. Since
// 2026-12-21 (testers): on Ж in the ЭК mode the signal beyond the yellow one
// taken as closed (KlubState::stop_beyond, К282 lifts it); Б after Ж braked
// to the signal ahead (К280 or ОТПР lifts it); КЖ without the ЭК, stood: 0.
// Since 2026-12-28 (testers): the signal's speed with its code
// (KlubState::accepted_speed); the overspeed's whistle over by itself
// (KlubState::overspeed_request); the ЭК's target the signal the other way
// while the track's sign is wrong as entered (klub_sign_back()).
// False:
// Brakes.dll's (the shadow against its golden runs). Read each step.
inline bool& klub_real_rules() {
    static bool on = true;
    return on;
}

// The ЭК's limits at the switches its way passes on a curved path (43 / 83
// / 123 km/h by the curve); a setting (testers 2026-11-29: to be always on
// later, kept a setting for now). Off a while on 2026-11-28 (40
// km/h at switches passed straight: the turns were taken from the shapes'
// MainRoute), on again with the curve read from the path's own sections.
// Off by default since 2026-12-07 until the ЭК's way is fixed (testers: 40
// km/h on Pavlovsk_RTS, Сеченово to Ильичёвск-1, an even train on track 1
// taken as going off the straight).
inline bool& ek_switch_limits() {
    static bool on = false;
    return on;
}

// The ЭК mode: a track entered and the map (when there is one) has it.
[[nodiscard]] inline bool klub_ek(const KlubState& s) noexcept { return (s.track & 0x7F) != 0 && !s.ek_off; }

// The train's length the КЛУБ waits out before a higher limit, by its
// entered car count: in conventional 14 m cars (условные полувагоны), for
// every train (testers 2026-12-13).
inline constexpr float klub_conventional_wagon = 14.0f;

// The КЛУБ's frequency has not been the route's for over 6 s: it takes no
// codes.
inline constexpr float klub_frequency_loss_time = 6.0f;
[[nodiscard]] inline bool klub_codes_lost(const KlubState& s) noexcept { return s.frequency_off > klub_frequency_loss_time; }

// A track's sign entered against the train's direction (an even train's
// even tracks ПР, odd ones НП; an odd train's the other way) is put right
// after this long (the real КЛУБ-У's 5-7 s; testers 2026-12-09).
inline constexpr float klub_sign_delay = 6.0f;
// Its sign wrong now (`parity`: the direction the map knows, KlubInputs::
// ElectronicMap; none: the sign as entered).
[[nodiscard]] inline bool klub_sign_wrong(const KlubState& s, const int parity, const bool powered) noexcept {
    const std::uint32_t number = s.track & 0x7Fu;
    const bool entering = (s.flags & (klub_flag::track_entry | klub_flag::right_entry)) != 0;
    return powered && number != 0 && parity != 0 && !entering && ((s.track & 0x80u) != 0) != ((number % 2 == 0) == (parity > 0));
}
// Entered wrong by the driver and not put right yet: meanwhile the ЭК's
// target is the entered track's signal for the trains the other way
// (testers 2026-12-28; ElectronicMap::other_way).
[[nodiscard]] inline bool klub_sign_back(const KlubState& s, const int parity, const bool powered) noexcept {
    return s.sign_entered && klub_sign_wrong(s, parity, powered);
}

struct KlubOutput {
    bool vent = false;            // the ЭПК or КОН vents the pipe (TrainPipeRate -1.2, EPTValue -1)
    // The КЛУБ wrote var + 32 bit 1 this step (KlubState::epk_bit): its
    // trip sets it, an answer with the timer running and the ЭПК key off
    // clear it. Brakes.dll's other parts set it too, so it is written back
    // only then.
    bool epk_bit_written = false;
    bool safety_powered = false;  // var + 32 bit 4
    bool saut_braking = false;    // САУТ's braking (the train's DLLs cut traction)
    // openRTS's САУТ service braking: the УР's reduction asked, atm (0: none).
    float saut_service = 0.0f;
    // САУТ's displays this step, a cab's each (openRTS's САУТ).
    std::vector<SautScreen> saut_screens;
    std::vector<std::uint16_t> sounds; // its SMS triggers (56 / 57, 3192 .. 3199)
};

// One step of the КЛУБ in RTS's call order: the keys (CanSwitch), ALSN,
// the ALSN delay, the КЛУБ itself, the ЭПК, then
// the switches' Switched (the РБ, the ЭПК key).
void step_klub(KlubState& state, const KlubSettings& settings, const KlubInputs& inputs, KlubOutput& out);

} // namespace openrts::simulation
