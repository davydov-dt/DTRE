// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/simulation/klub.hpp>
#include <openrts/simulation/signal_reading.hpp>

#include "saut_part.hpp"

#include <cmath>
#include <cstdint>

// The numbers and the rules are the installed КЛУБ's, so a run can be
// set against its golden runs; float arithmetic follows it where a rounding
// shows (the whole km/h and metres it compares).
namespace openrts::simulation {

namespace {

namespace f = klub_flag;
namespace d = klub_device;

constexpr float white_limit = 11.12f;   // m/s, Б's 40 km/h
constexpr float yellow_limit = 16.667f; // m/s, Ж's 60 km/h without a limit of its own

// The whole number a float makes as Brakes.dll takes it ((unsigned)(int64)x).
std::uint32_t whole(const double x) { return static_cast<std::uint32_t>(static_cast<std::int64_t>(x)); }

// km/h of m/s as Brakes.dll has it: the product in double (its 3.6 is a
// double), kept in a float where it stores one. The own limit's clearing
// turns on it: 120 km/h's float of m/s makes 119.9999954, stored 119.9999924.
double kmh_of(const float ms) { return std::abs(static_cast<double>(ms) * 3.6); }

struct Sounds {
    const KlubSettings& k;
    KlubOutput& out;
    void add(const std::uint16_t code) const { out.sounds.push_back(code); }
    // The КЛУБ's beeps: 3199 / 3198 (the БЛОК's 3195 / 3196).
    void accept() const { add((k.setup & 8) ? 3195 : 3199); }
    void notice() const { add((k.setup & 8) ? 3196 : 3198); }
    void whistle(const bool on) const {
        if ((k.setup & 8) && !k.block_mode) add(on ? 3956 : 3957);
        else add(on ? 56 : 57);
    }
};

bool no_codes(const std::uint32_t aspect) { return aspect == 0 || aspect == 8; }

// The real КЛУБ-У and БЛОК take no codes in the shunting mode nor in double
// traction (РДТ): Б on the screen, whatever the track gives (openRTS,
// klub_real_rules(); testers 2026-12-17). Brakes.dll's take them on.
bool takes_no_codes(const KlubState& s) {
    return klub_real_rules() && (!(s.flags & f::train_mode) || (s.flags & f::double_traction));
}

void ask(KlubState& s, const float at_least = 4.9f) {
    s.flags |= f::vigilance;
    s.overspeed_request = false;
    if (s.timer < at_least) s.timer = at_least;
}

// openRTS's (KlubState::stop_beyond): the train signal beyond the КЛУБ's
// target signal, m from the front (-1 none known), whatever it shows: the
// КЛУБ does not see past its target (testers 2026-12-21; their 2026-12-17
// rule took the first one at STOP or STOP_AND_PROCEED). The target in the
// ALSN array is the map's, found by its route database unit, where the map
// gives one, else the first train signal (Brakes.dll's way); a map's target
// the array has not (the map's way is not the one the switches lie for):
// nothing known beyond. Counted from the target's distance the КЛУБ goes by
// (the map's).
float stop_beyond(const KlubInputs& in, const float target_distance) {
    const bool map_target = in.ek.given && in.ek.matched && in.ek.has_target;
    const KlubSignal* target = nullptr;
    for (const auto& g : in.signals) {
        if (!(g.flags & 1)) continue;
        if (target) return target_distance + (g.distance - target->distance);
        if (!map_target || (in.ek.unit >= 0 && g.unit == in.ek.unit)) target = &g;
    }
    return -1.0f;
}

// The code after the ALSN delay, the one before held till then: the aspect
// and АЛС-ЕН's count.
void take_code(KlubState& s, const KlubSettings& k, const KlubInputs& in) {
    auto& aspect = s.signal.aspect[0];
    if (aspect == s.accepted_aspect && s.alsen_count == s.accepted_count) {
        s.delay_timer = 0.0f;
    } else if (k.alsn_delay >= s.delay_timer) {
        s.delay_timer += in.dt;
        aspect = s.accepted_aspect;
        s.alsen_count = s.accepted_count;
    } else {
        s.accepted_aspect = aspect;
        s.accepted_count = s.alsen_count;
        s.delay_timer = 0.0f;
        s.yellow_run = 0.0f;
    }
}

// openRTS's (the real rules; testers 2026-12-28): the signal's speed is its
// code's, taken with it (KlubState::accepted_speed). Another code on its
// way and the signal passed: the КЛУБ knows nothing of the one now ahead;
// on Ж it is the one beyond the yellow, still taken as closed
// (KlubState::stop_beyond).
void hold_code(KlubState& s, const KlubSettings& k, const KlubInputs& in) {
    const bool passed = s.code_distance >= 0.0f && s.saut_signal_distance > s.code_distance + 5.0f;
    s.code_distance = s.saut_signal_distance;
    const auto ahead = s.signal.aspect[0];
    take_code(s, k, in);
    s.code_held = s.signal.aspect[0] != ahead;
    if (!s.code_held) {
        s.code_passed = false;
        s.accepted_speed = s.signal.speed_limit;
        s.accepted_forced = (s.signal.flags & 0x20) != 0;
        return;
    }
    if (passed) s.code_passed = true;
    s.signal.speed_limit = s.accepted_speed;
    if (s.accepted_forced) s.signal.flags |= 0x20;
    else s.signal.flags &= ~0x20u;
    if (s.code_passed) s.stop_beyond = (std::max)(s.signal.distance, s.saut_signal_distance);
}

// The target: the signal's speed or the limit ahead, whichever asks the
// lower speed now by the curve (0.08 km/h a metre). The signal being
// nearer is not enough: a yellow's 60 at the entry signal hid the 43 of
// the side track's switches just past it (testers 2026-11-29).
struct Target {
    float limit{}, speed{}, distance{}; // the limit in force (КЖ's 63 at most), the target, km/h, m
    bool signal = false;
};
Target target_of(const KlubSignal& ahead, const float next_limit, const float next_distance, const float limit) {
    Target t{.limit = ahead.aspect[0] == 1 && limit > 63.0f ? 63.0f : limit,
             .speed = static_cast<float>(kmh_of(next_limit)),
             .distance = next_distance == -1.0f ? 100000.0f : next_distance};
    if (next_limit < 0.0f) t.speed = t.limit;
    if (ahead.speed_limit >= 0.0f && static_cast<double>(ahead.speed_limit) * 3.6 + static_cast<double>(ahead.distance) * 0.08 <
                                         static_cast<double>(t.speed) + static_cast<double>(t.distance) * 0.08) {
        t.signal = true;
        t.speed = static_cast<float>(kmh_of(ahead.speed_limit));
        t.distance = ahead.distance;
    }
    if (t.speed > 255.0f) t.speed = 255.0f;
    return t;
}

// _ALSN: the signal, the limits, the next limit and the target.
void alsn(KlubState& s, const KlubSettings& k, const KlubInputs& in) {
    s.signal = in.cab_signal;
    s.alsen_count = 0;
    const double train = kmh_of(in.limit);
    s.limit = static_cast<float>(train);
    if (s.own_limit > 0.0f) s.limit = s.own_limit;
    s.device &= ~d::distance_white;
    bool found = false, distance_white = false;
    // A shunting signal nearer than the train signal whose codes are taken,
    // or in its place: the routes' red and white ones have a NORMAL head, RTS
    // gives their red as a train signal's (testers 2026-12-25: a cold engine
    // taken over in a depot before one had КЖ).
    bool shunting_nearer = false;
    // Its frequency not the route's (KlubInputs::alsn_frequency): no codes
    // from any signal, Б, or К after КЖ.
    const bool lost = klub_codes_lost(s);
    // Not taking codes (the shunting mode, РДТ): the КЖ taken before is
    // forgotten with them, so the train mode after it starts as the КЛУБ
    // does when switched on, Б without codes (testers 2026-12-17: an engine
    // shunted up to a train standing at a red, coupled behind its cars,
    // came out on КЖ in the train mode and РДТ was refused on it).
    const bool deaf = takes_no_codes(s);
    if (deaf) {
        s.device &= ~d::after_kzh;
        s.kzh_distance = -1.0f;
        if (s.previous_aspect == 1) s.previous_aspect = 0;
    }
    // Cars ahead of the engine (it is not the train's leading vehicle): the
    // codes come from the signal's end of the block and the first wheels
    // they meet, the cars', shunt them. Under the real rules no code from
    // any signal, whatever Cabin::Signal says (Brakes.dll's takes its
    // aspect 8 where the arrays have no train signal).
    const bool behind_cars = in.cars_ahead && klub_real_rules();
    // The rails' own code (KlubInputs::rail): of the very section the engine
    // is on, so nothing is guessed by the signals ahead, neither by a
    // shunting one standing nearer nor a КЖ kept till its signal is passed.
    const bool coded = in.rail.given && klub_real_rules();
    // The block ends before the signal ahead, at a border without a mast.
    bool border_nearer = false;
    // The first train signal ahead: what the КЛУБ goes by.
    const auto take = [&](const KlubSignal& g) {
        found = true;
        const bool none = (g.flags & 0x10) || in.cars_ahead || lost || deaf;
        const auto given = coded ? coded_aspect(in.rail.code, g.aspect[0]) : g.aspect[0];
        s.signal.aspect[0] = none ? 8 : given;
        s.signal.distance = g.distance;
        s.signal.speed_limit = none ? 0.0f : g.speed_limit;
        s.signal.flags = g.flags;
        if (coded) {
            // The signal's speed is of what it shows; the code of another
            // light has its own (Ж 60, КЖ 0).
            constexpr float beside = 50.0f;
            border_nearer = in.rail.border >= 0.0f && in.rail.border + beside < g.distance;
            if (border_nearer) s.signal.distance = in.rail.border;
            if (!none && (given != g.aspect[0] || border_nearer)) s.signal.speed_limit = -1.0f;
        }
        // No КЖ with a shunting signal ahead: switched on before
        // one (or come to it in the shunting mode) Б; before a
        // prohibiting train signal КЖ; a train come in the train
        // order keeps the КЖ whatever stands between (openRTS, the
        // real КЛУБ-У's; testers 2026-12-05).
        if (klub_real_rules() && !coded && s.signal.aspect[0] == 1 && shunting_nearer && !s.train_order && !(s.device & d::after_kzh)) {
            s.signal.aspect[0] = 2;
            s.signal.speed_limit = white_limit;
            s.signal.flags |= 0x20;
        }
        if (s.signal.aspect[0] >= 3 && s.signal.aspect[0] <= 7 && (s.flags & f::train_mode)) s.train_order = true;
        // The signal that gave КЖ, not passed yet (as near as it
        // was, give or take a roll back), opened to a shunting
        // aspect: without codes, or white on its train head (code Б:
        // RESTRICTING, as the dispatcher's shunting order sets it;
        // testers 2026-12-12, a train running on КЖ got К at once).
        // Its section still gives КЖ; К once the train is past it
        // (Brakes.dll showed К at once, as the old RTS). Not behind
        // cars: no code reaches the engine there (testers
        // 2026-12-17: one coupled behind a train standing at that
        // red kept its КЖ).
        const bool kzh_ahead = !coded && (s.device & d::after_kzh) && !lost && !in.cars_ahead && klub_kzh_until_passed() &&
                               s.kzh_distance >= 0.0f && g.distance <= s.kzh_distance + 5.0f;
        if (kzh_ahead && (no_codes(s.signal.aspect[0]) || s.signal.aspect[0] == 2)) {
            s.signal.aspect[0] = 1;
            s.signal.speed_limit = 0.0f;
            s.kzh_distance = g.distance;
        } else if (no_codes(s.signal.aspect[0])) {
            if (!(s.device & d::after_kzh)) {
                s.signal.aspect[0] = 2;
                s.signal.speed_limit = white_limit;
                s.signal.flags |= 0x20;
            } else {
                s.kzh_distance = -1.0f;
            }
        } else if (s.signal.aspect[0] == 1) {
            s.device |= d::after_kzh;
            s.kzh_distance = g.distance;
        } else {
            s.device &= ~d::after_kzh;
            s.kzh_distance = -1.0f;
        }
    };
    if (!in.signals.empty() || coded) {
        for (const auto& g : in.signals) {
            if ((g.flags & 2) && !found && g.aspect[1] == 2) {
                distance_white = true;
                s.device |= d::distance_white;
            }
            if (!found && (g.shunting || ((g.flags & 4) && !(g.flags & 1)))) shunting_nearer = true;
            if (!(g.flags & 1)) continue;
            if (!found) take(g);
            // АЛС-ЕН's count neither where no code is taken (real rules).
            if (!s.alsen_table || s.alsen_table >= 5 || deaf || behind_cars) break;
            if (g.aspect[0] != 6 && g.aspect[0] != 7) break;
            if (coded && in.rail.code != TrackCode::green) break;
            ++s.alsen_count;
            if (s.alsen_count > 4) s.alsen_count = 4;
        }
        // Coded with no train signal ahead: the rails say it all the same.
        if (coded && !found) {
            KlubSignal end;
            end.distance = in.rail.border >= 0.0f ? in.rail.border : 9999.0f;
            end.aspect[0] = 8;
            end.flags = 1;
            take(end);
        }
        if (distance_white) {
            s.signal.aspect[0] = 2;
            s.signal.speed_limit = white_limit;
            s.signal.flags |= 0x20;
        }
    } else if (!(s.device & d::after_kzh)) {
        s.signal.aspect[0] = 2;
        s.signal.speed_limit = white_limit;
    }
    if (!found && (lost || deaf || behind_cars)) {
        // No signal's codes taken: none, whatever RTS's Cabin::Signal says.
        if (!(s.device & d::after_kzh)) {
            s.signal.aspect[0] = 2;
            s.signal.speed_limit = white_limit;
            s.signal.flags |= 0x20;
        } else {
            s.signal.aspect[0] = 8;
            s.signal.speed_limit = 0.0f;
            s.kzh_distance = -1.0f;
        }
    }
    // openRTS's map: the target where the map has it, the aspect as the
    // codes give it. САУТ keeps the signal actually ahead.
    s.saut_signal_distance = s.signal.distance;
    if (in.ek.given && in.ek.matched && in.ek.has_target)
        s.signal.distance = border_nearer ? (std::min)(s.signal.distance, in.ek.distance) : in.ek.distance;
    // The signal beyond the target (the real rules; update() takes it as
    // closed on Ж in the ЭК mode).
    // Past a border without a mast nothing is known to stand.
    s.stop_beyond = klub_real_rules() && !border_nearer ? stop_beyond(in, s.signal.distance) : -1.0f;
    const auto aspect = s.signal.aspect[0];
    if (aspect == 1) s.signal.speed_limit = 0.0f;
    if ((aspect == 3 || aspect == 4 || aspect == 5) && s.signal.speed_limit < 0.0f) s.signal.speed_limit = yellow_limit;
    // The signal's speed with its code; САУТ's target by the signal itself.
    s.code_held = false;
    s.saut_way = in.saut_in.own_limits;
    const auto for_saut = [&s](const Target& by_signal) {
        s.ahead_limit = by_signal.limit;
        s.ahead_speed = by_signal.speed;
        s.ahead_distance = by_signal.distance;
    };
    if (s.saut_way) {
        const auto& own = in.saut_in;
        auto ahead = s.signal;
        ahead.distance = s.saut_signal_distance;
        for_saut(target_of(ahead, own.next_limit, own.next_limit_distance, static_cast<float>(kmh_of(own.limit))));
    } else if (klub_real_rules()) {
        for_saut(target_of(s.signal, in.next_limit, in.next_limit_distance, s.limit));
    }
    if (klub_real_rules()) hold_code(s, k, in);
    const auto target = target_of(s.signal, in.next_limit, in.next_limit_distance, s.limit);
    s.limit = target.limit;
    if (train > s.own_limit) s.own_limit = 0.0f;
    if (s.signal.distance < 5.0f && train > s.own_limit) s.own_limit = static_cast<float>(train);
    if (in.next_limit_distance < 5.0f && in.next_limit > 0.0f && s.own_limit > 0.0f)
        s.own_limit = static_cast<float>(kmh_of(in.next_limit));
    s.target_speed = target.speed;
    s.target_distance = target.distance;
    s.target_signal = target.signal;
    if (s.signal.speed_limit == 0.0f) s.limit_marks |= 0x4000;
    else s.limit_marks &= ~0x4000u;
    s.signal_from_50 = static_cast<float>(whole(s.signal.distance) - 50u);
    if (s.signal_from_50 > 9999.0f) s.signal_from_50 = 0.0f;
    s.saut_from_50 = static_cast<float>(whole(s.saut_signal_distance) - 50u);
    if (s.saut_from_50 > 9999.0f) s.saut_from_50 = 0.0f;
    s.signal_metres = static_cast<float>(whole(s.signal.distance));
}

} // namespace

std::string klub_why_text(const KlubState& s) {
    const auto speed = static_cast<int>(std::lround(s.why_speed));
    const auto metres = static_cast<int>(std::lround(s.why_distance));
    const auto ahead = [&](const char* what) { return std::string(what) + " " + std::to_string(speed) + " через " + std::to_string(metres) + " м"; };
    switch (static_cast<KlubWhy>(s.why)) {
    case KlubWhy::none: return {};
    case KlubWhy::limit: return "ограничение пути " + std::to_string(speed);
    case KlubWhy::limit_switch: return "стрелка по отклонению (ЭК) " + std::to_string(speed);
    case KlubWhy::limit_rising: return "ограничение " + std::to_string(speed) + " до прохода длины поезда";
    case KlubWhy::curve_signal: return ahead("торможение к светофору:");
    case KlubWhy::curve_stop: return "торможение к светофору: остановка через " + std::to_string(metres) + " м";
    case KlubWhy::curve_limit: return ahead("торможение к ограничению");
    case KlubWhy::curve_switch: return ahead("торможение к стрелке по отклонению (ЭК)");
    case KlubWhy::red_yellow: return "КЖ: 60";
    case KlubWhy::button_20: return "кнопка 20";
    case KlubWhy::no_codes: return "нет кодов АЛСН";
    case KlubWhy::white: return "белый: 40";
    case KlubWhy::white_speed: return "белый: " + std::to_string(speed) + " (введена)";
    case KlubWhy::shunting: return "маневровый режим: 60";
    case KlubWhy::saut: return "САУТ " + std::to_string(speed);
    case KlubWhy::floor_10: return "не ниже 10";
    case KlubWhy::curve_stop_beyond: return "Ж: торможение к светофору за жёлтым (считается закрытым), остановка через " + std::to_string(metres) + " м";
    case KlubWhy::kzh_standing: return "КЖ без ЭК на стоянке: 0, пока светофор не откроется или не введён номер пути";
    case KlubWhy::curve_white_after_yellow: return "Б после Ж: торможение к светофору, остановка через " + std::to_string(metres) + " м";
    case KlubWhy::white_after_yellow: return "Б после Ж без ЭК: не выше 60, к концу блок-участка 20 (через " + std::to_string(metres) + " м)";
    }
    return {};
}

namespace {

// _Run before the КЛУБ: the ALSN delay (the real rules': in alsn(), with the
// signal's speed); Б after КЖ is К.
void delay(KlubState& s, const KlubSettings& k, const KlubInputs& in) {
    auto& aspect = s.signal.aspect[0];
    if (!klub_real_rules() || !in.alsn) take_code(s, k, in);
    if (aspect == 2 && s.previous_aspect == 1) {
        aspect = 0;
        if (s.limit == 0.0f) {
            s.limit = s.target_speed;
            if (s.limit == 0.0f && aspect == 1) s.limit = 63.0f;
        }
    } else if (s.previous_aspect == 1 && s.limit == 0.0f) {
        s.limit = s.target_speed;
        if (s.limit == 0.0f && aspect == 1) s.limit = 63.0f;
    } else {
        s.previous_aspect = aspect;
    }
}

// openRTS's states of the testers' 2026-12-21 rules (the real rules), from
// the aspect taken this step: Б after Ж; К282 and К280 over once their code
// is gone or their signal passed; КЖ without the ЭК held at 0 once the
// train stood. None in the shunting mode, in РДТ, unpowered, nor with
// Brakes.dll's rules.
void code_states(KlubState& s, const KlubInputs& in, const std::uint32_t aspect, const float v) {
    if (!klub_real_rules() || !in.powered || !(s.flags & f::train_mode) || (s.flags & f::double_traction)) {
        s.after_yellow = s.k280 = s.k282 = false;
        s.kzh_stand = 0;
        return;
    }
    // The target passed: its distance came back up, more than a roll back.
    // Not by the signal the other way shown for a wrong sign and the one
    // before again (the last one's metres kept meanwhile).
    const auto passed = [&](float& last) {
        if (in.ek.back) return false;
        const bool gone = last >= 0.0f && s.signal.distance > last + 5.0f;
        last = s.signal.distance;
        return gone;
    };
    const bool yellow = aspect >= 3 && aspect <= 5;
    if (yellow) s.after_yellow = true;
    else if (aspect != 2) s.after_yellow = false;
    // К282 over past its signal with the next one's code (another one on its
    // way: the driver's word for that signal stands till it comes).
    if (s.k282 && passed(s.k282_target)) s.k282_passed = true;
    if (!yellow || (s.k282_passed && !s.code_held)) s.k282 = false;
    if (!s.k282) s.k282_passed = false;
    if (s.k280 && (!s.after_yellow || aspect != 2 || passed(s.k280_target))) s.k280 = false;
    // КЖ without the ЭК: stood, 0 until another code or a track number
    // entered (the map having it or not).
    if (aspect != 1 || klub_ek(s)) {
        s.kzh_stand = 0;
    } else if (s.kzh_stand == 0 && v * 3.6f < 0.5f) {
        s.kzh_stand = 1;
        s.kzh_stand_entries = s.track_entries;
    } else if (s.kzh_stand == 1 && s.track_entries != s.kzh_stand_entries && (s.track & 0x7Fu) != 0) {
        s.kzh_stand = 2;
    }
}

// К280 (or the keypad's ОТПР) taken on Б after Ж: the signal ahead is open.
bool take_280(KlubState& s, const KlubInputs& in) {
    if (!klub_real_rules() || !s.after_yellow || s.signal.aspect[0] != 2) return false;
    s.k280 = true;
    s.k280_target = in.ek.back ? -1.0f : s.signal.distance;
    return true;
}

// The КЛУБ's step.
void update(KlubState& s, const KlubSettings& k, const KlubInputs& in, const Sounds& sound, KlubOutput& out) {
    const float dt = in.dt;
    const float v = std::abs(in.speed);
    auto& aspect = s.signal.aspect[0];
    s.flags &= ~f::overspeed;
    code_states(s, in, aspect, v);
    // Б after Ж braked to the signal ahead (testers 2026-12-21), not with К280
    // nor where К799 / К809 rule the white.
    const bool white_after_yellow = s.after_yellow && aspect == 2 && !s.k280 && !(s.flags & (f::white_799 | f::white_809));
    if (in.powered) {
        if (!(s.flags & f::train_mode)) s.flags &= ~f::permit_20;
        out.safety_powered = true;
        if (v > 0.0f) s.run += v * dt;
        s.refresh = s.refresh <= 0.5f ? s.refresh + dt : 0.0f;
        s.blink = s.blink <= 2.0f ? s.blink + dt : 0.0f;
        if (s.powered_time < 21.0f) s.powered_time += dt;
        if (in.wheelslip) {
            if (s.slip_time > 0.3f && !(s.marks & 8)) {
                sound.notice();
                s.marks |= 8;
            }
            s.slip_time += dt;
        } else {
            s.slip_time = 0.0f;
            s.marks &= ~8u;
        }
    } else {
        s.powered_time = 0.0f;
        s.flags &= ~f::permit_20;
    }
    // A rising limit waits until the train has run its length.
    if (s.limit > s.accepted_limit && s.wagons && in.powered) {
        if (!(s.limit_marks & 0x40000)) {
            s.limit_marks |= 0x40000;
            s.rise_run = 0.0f;
        }
        // In conventional 14 m cars (условные полувагоны) for every train,
        // with ЭПТ or without (testers 2026-12-13; 25 m with ЭПТ before).
        constexpr float wagon = klub_conventional_wagon;
        if (wagon * static_cast<float>(s.wagons) <= s.rise_run) {
            if (s.limit_marks & 0x40000) sound.notice();
            s.limit_marks &= ~0x40000u;
            s.accepted_limit = s.limit;
        }
        s.limit = s.accepted_limit;
        s.rise_run += v * dt;
    } else {
        s.limit_marks &= ~0x40000u;
        s.accepted_limit = s.limit;
    }
    // Without the ЭК: KLUB_GRSPD, and KLUB_YLSPD / 20 after a yellow / КЖ.
    if (k.green_speed > -1.0f && k.green_speed < s.limit) s.limit = k.green_speed;
    if (!klub_ek(s)) {
        if (k.block_length < s.yellow_run) s.yellow_run = k.block_length;
        if (aspect == 3 || aspect == 4 || aspect == 5) {
            s.limit = k.green_speed;
            s.yellow_run += v * dt;
            s.target_speed = k.yellow_speed;
            s.target_distance = k.block_length - s.yellow_run;
        } else if (aspect == 1 || white_after_yellow) {
            // Б after Ж as КЖ (testers 2026-12-21): no code for the signal
            // ahead, its place not known.
            s.limit = k.green_speed;
            s.yellow_run += v * dt;
            s.target_speed = 20.0f;
            s.target_distance = k.block_length - s.yellow_run;
        } else {
            s.limit = k.green_speed;
            s.target_speed = k.green_speed;
            s.target_distance = 10000.0f;
            s.yellow_run = 0.0f;
        }
    }
    // The curve: 0.08 km/h a metre.
    // The limit in force: a switch's, one waiting for the train's length, the route's.
    const auto by_limit = [&] {
        const auto why = (s.limit_marks & 0x40000) ? KlubWhy::limit_rising : in.limit_switch ? KlubWhy::limit_switch : KlubWhy::limit;
        s.why = static_cast<std::uint8_t>(why);
        s.why_speed = s.limit;
        s.why_distance = 0.0f;
    };
    s.why = static_cast<std::uint8_t>(KlubWhy::none);
    const bool curve_marked = (s.marks & 2u) != 0; // a curve's tone given before this step
    if (aspect <= 1 && in.powered && klub_ek(s)) {
        if (static_cast<float>(whole(s.limit)) * 12.5f <= s.signal_metres) {
            s.marks &= ~2u;
            s.permitted = s.limit;
            by_limit();
        } else {
            s.permitted = static_cast<float>(static_cast<double>(s.signal_metres) * 0.08);
            s.why = static_cast<std::uint8_t>(KlubWhy::curve_stop);
            s.why_speed = 0.0f;
            s.why_distance = s.signal_metres;
            if (!(s.marks & 2)) {
                s.marks |= 2;
                sound.notice();
            }
        }
    } else if (in.powered) {
        const bool forced = (s.signal.flags & 0x20) != 0;
        const float from = forced ? 40.0f : s.limit;
        if (from <= s.target_speed || static_cast<float>(whole(from - s.target_speed)) * 12.5f <= s.target_distance ||
            (forced && s.target_speed <= 0.0f)) {
            s.marks &= ~2u;
            s.permitted = s.limit;
            by_limit();
        } else {
            s.permitted = static_cast<float>(static_cast<double>(s.target_distance) * 0.08 + s.target_speed);
            const auto why = s.target_signal ? KlubWhy::curve_signal : in.next_limit_switch ? KlubWhy::curve_switch : KlubWhy::curve_limit;
            s.why = static_cast<std::uint8_t>(why);
            s.why_speed = s.target_speed;
            s.why_distance = s.target_distance;
            if (!(s.marks & 2)) {
                s.marks |= 2;
                sound.notice();
            }
        }
    }
    // openRTS's (the real rules): the КЛУБ does not see past its target
    // signal (testers 2026-12-21). On Ж in the ЭК mode the signal beyond the
    // yellow one (KlubState::stop_beyond) is taken as closed whatever it
    // shows (two yellows, the top one blinking, the next signal open: Ж
    // too) and has its stop curve, at the КЖ's 0.08 km/h a metre, whichever
    // is lower; К282 (the driver knows it is open) lifts it. A short block
    // past a yellow is braked for from before the yellow; past a yellow by
    // 750 m or more it never binds (60 km/h's metres). The curve's tone as
    // the others', once. (Their 2026-12-17 rule took it on З or Ж only where
    // that signal was really at a stop.)
    if (klub_real_rules() && in.powered && klub_ek(s) && aspect >= 3 && aspect <= 5 && s.stop_beyond >= 0.0f && !s.k282) {
        const auto stop = static_cast<float>(static_cast<double>(s.stop_beyond) * 0.08);
        if (stop + 0.01f < s.permitted) {
            s.permitted = stop;
            s.why = static_cast<std::uint8_t>(KlubWhy::curve_stop_beyond);
            s.why_speed = 0.0f;
            s.why_distance = s.stop_beyond;
            if (!(s.marks & 2) && !curve_marked) sound.notice();
            s.marks |= 2;
        }
    }
    const auto set_why = [&](const KlubWhy why, const float speed) {
        s.why = static_cast<std::uint8_t>(why);
        s.why_speed = speed;
        s.why_distance = 0.0f;
    };
    if (aspect == 1) {
        s.signal.speed_limit = 0.0f;
        if (s.permitted > 60.0f) {
            s.permitted = 60.0f;
            set_why(KlubWhy::red_yellow, 60.0f);
        }
    }
    if (s.permitted < 10.0f) {
        s.permitted = 10.0f;
        set_why(KlubWhy::floor_10, 10.0f);
    }
    if (aspect >= 2 && aspect != 8) s.flags &= ~f::permit_20;
    if (aspect != 0 && aspect != 8) s.flags &= ~f::white_permit;
    if (s.flags & f::permit_20) {
        if (no_codes(aspect) || aspect == 1) {
            s.permitted = 20.0f;
            set_why(KlubWhy::button_20, 20.0f);
        }
    } else if (no_codes(aspect)) {
        s.permitted = 0.0f;
        set_why(KlubWhy::no_codes, 0.0f);
    } else if (aspect == 1 && s.kzh_stand == 1) {
        // openRTS's (testers 2026-12-21): КЖ without the ЭК, the train
        // stood: 0 until the signal opens or a track number is entered. On
        // the move as before (60, 20 towards the end of KLUB_BLUCH); the ВК's
        // 20 above still lets the train on.
        s.permitted = 0.0f;
        set_why(KlubWhy::kzh_standing, 0.0f);
    }
    if ((s.flags & f::white_permit) && no_codes(aspect)) {
        aspect = 2;
        s.permitted = 40.0f;
        set_why(KlubWhy::white, 40.0f);
    }
    // openRTS's (testers 2026-12-21): Б after Ж. The signal ahead has a stop
    // curve, open or not: no code has told the КЛУБ it is. In the ЭК mode to
    // the signal (the КЖ's 0.08 km/h a metre, 10 at least); without it as
    // at КЖ, 60 at most and 20 towards the end of KLUB_BLUCH. К280 or the
    // keypad's ОТПР lifts it (the driver sees the signal open). Taken here
    // and again after Б's own start speed below (it sets the permitted
    // speed anew); the curve's tone once.
    const auto white_after_yellow_cap = [&] {
        if (!white_after_yellow || !in.powered) return;
        const bool ek = klub_ek(s);
        const float metres = ek ? s.signal_metres : (std::max)(k.block_length - s.yellow_run, 0.0f);
        const float cap = ek ? (std::max)(static_cast<float>(static_cast<double>(metres) * 0.08), 10.0f)
                             : (std::min)(static_cast<float>(static_cast<double>(metres) * 0.08) + 20.0f, 60.0f);
        if (cap + 0.01f >= s.permitted) return;
        s.permitted = cap;
        s.why = static_cast<std::uint8_t>(ek ? KlubWhy::curve_white_after_yellow : KlubWhy::white_after_yellow);
        s.why_speed = ek ? 0.0f : 20.0f;
        s.why_distance = metres;
        if (!(s.marks & 2) && !curve_marked) sound.notice();
        s.marks |= 2;
    };
    white_after_yellow_cap();
    const double kmh = kmh_of(in.speed);
    if (kmh <= s.permitted) s.flags &= ~f::over_permitted;
    else s.flags |= f::over_permitted;
    // The screen's clock.
    const float period = (k.setup & 8) ? 0.33f : 0.5f;
    if (period <= s.redraw) s.redraw = 0.0f;
    else s.redraw += dt;
    if (!in.powered) return;
    if (s.message_time <= 2.0f) s.message_time += dt;
    if (s.flags & f::white_799) {
        aspect = 2;
        s.permitted = static_cast<float>(s.white_speed);
        set_why(KlubWhy::white_speed, s.permitted);
    }
    if ((s.flags & f::white_809) && aspect == 2) {
        s.permitted = static_cast<float>(s.white_speed);
        set_why(KlubWhy::white_speed, s.permitted);
    }
    if (!(s.flags & f::train_mode)) {
        aspect = 2;
        s.permitted = 60.0f;
        set_why(KlubWhy::shunting, 60.0f);
    }
    if (!(s.flags & f::train_mode) && klub_real_rules()) {
        // No target either: the limits ahead (the ЭК's switches with a
        // track entered) neither shown nor beeped (openRTS; testers
        // 2026-12-05: the real КЛУБ gives 60 in the shunting mode).
        s.target_speed = 60.0f;
        s.target_distance = 10000.0f;
        s.target_signal = false;
    }
    // Periodic vigilance.
    if (!(k.setup & 4) || (s.device & d::tskbm_on) || (in.speed <= 0.1f && in.speed >= -0.1f) || (s.flags & f::traction_262)) {
        s.periodic = 0.0f;
    } else {
        s.periodic += dt;
        const float after = (aspect == 2 || aspect == 6 || aspect == 7) ? 90.0f : 40.0f;
        if (s.periodic > after) {
            if (!(s.flags & f::vigilance)) sound.notice();
            s.flags |= f::vigilance;
            s.overspeed_request = false;
        }
    }
    // К, КЖ and Б at the start.
    if (aspect != 2 || (s.flags & (f::double_traction | f::white_799 | f::white_809)) || !(s.flags & f::train_mode)) {
        s.white_start = -1.0f;
        if (aspect != 1 || (s.flags & f::double_traction)) {
            if (aspect && (aspect != 8 || kmh <= 1.0f || (s.flags & f::double_traction))) {
                s.marks &= ~4u;
                s.flags &= ~f::stood_at_kzh;
            } else {
                if (!(s.flags & f::stood_at_kzh) || kmh > 20.0f) {
                    if (kmh > 0.5f) {
                        ask(s);
                        s.device |= d::kon;
                    }
                }
                s.marks &= ~4u;
            }
        } else {
            if (s.signal.distance < 200.0f && kmh < 0.5f) s.flags |= f::stood_at_kzh;
            if (kmh <= 1.5f) {
                s.marks &= ~4u;
            } else if (!(s.marks & 4)) {
                s.marks |= 4;
                ask(s);
            }
        }
    } else {
        if (s.white_start == -1.0f) {
            s.white_start = static_cast<float>(whole(kmh));
            s.run = 0.0f;
        } else {
            s.permitted = static_cast<float>(static_cast<double>(s.white_start) + 5.0 - 0.02 * s.run);
            if (s.permitted < 43.0f) s.permitted = 43.0f;
        }
        if (kmh <= 1.5f) {
            s.marks &= ~0x20u;
        } else if (!(s.marks & 0x20)) {
            s.marks |= 0x20;
            if (!(k.setup & 8) || !(s.device & d::saut_on)) ask(s);
        }
    }
    // Б after Ж: its stop curve under Б's start speed too.
    if (white_after_yellow) {
        white_after_yellow_cap();
        if (kmh > s.permitted) s.flags |= f::over_permitted;
    }
    // The speed as the screen has it.
    std::uint32_t shown = whole(kmh);
    if (in.wheelslip) shown = static_cast<std::uint32_t>(static_cast<std::int64_t>(static_cast<float>(shown) + 20.0f * s.slip_time));
    if (s.refresh == 0.0f) s.shown_speed = static_cast<float>(shown);
    if (s.flags & f::warning) {
        s.tone += dt;
        if (s.tone > 0.5f) {
            s.tone = 0.0f;
            if (whole(s.permitted) >= shown) sound.accept();
        }
    }
    if (s.redraw != 0.0f) return;
    // The redraw (the working cab).
    s.flags &= ~f::warning;
    s.saut_rules = false;
    // What the screen shows: under САУТ its speed (+5 km/h without the
    // УКБМ). With the УКБМ (PB_SETUP 8) Brakes.dll does it in its drawing
    // alone: var + 140 keeps the КЛУБ's (the ЭП2Д's МПСУ dial reads it; set
    // here it fell for a step at each redraw, every 0.33 s, and the dial
    // jerked, testers 2026-11-28).
    if (s.permitted < 0.0f) s.permitted = 0.0f;
    s.drawn_permitted = s.permitted;
    if ((s.device & d::saut_on) && (k.setup & 1) && !(s.flags & f::white_799) && (!(s.flags & f::white_809) || aspect != 2) &&
        (s.flags & f::train_mode)) {
        // The КЛУБ's drawing does it ("САУТ" / "С" on the screen; the sum
        // in the x87's precision). Brakes.dll's ЭП1 run shows it on both
        // cabs' screens.
        // САУТ's speed shown: openRTS's own, else Brakes.dll's.
        const float saut_permitted = in.saut_in.own ? s.saut_shown : in.saut_permitted;
        if (k.setup & 8) {
            if (s.drawn_permitted > saut_permitted) {
                s.drawn_permitted = saut_permitted;
                s.saut_rules = true;
                set_why(KlubWhy::saut, saut_permitted);
            }
        } else if (static_cast<double>(saut_permitted) + 5.0 < static_cast<double>(s.drawn_permitted)) {
            // Without the УКБМ Brakes.dll keeps it (the ЭП1's run:
            // klub_ep1): the permitted speed itself.
            s.permitted = s.drawn_permitted = static_cast<float>(static_cast<double>(saut_permitted) + 5.0);
            s.saut_rules = true;
            set_why(KlubWhy::saut, s.permitted);
        }
    }
    if (s.drawn_permitted < 0.0f) s.drawn_permitted = 0.0f;
    if (!in.epk_key) return;
    if (s.target_speed >= s.drawn_permitted || s.target_distance >= 2000.0f || !k.has_screen) {
        s.marks &= ~1u;
    } else if (!(s.marks & 1)) {
        s.marks |= 1;
        sound.notice();
    }
    // openRTS's (the real rules; testers 2026-12-28): the overspeed's request
    // over by itself, its whistle with it (epk()), once the speed is not
    // above the permitted one: braked down, or the limit lifted by another
    // track entered. Not once the ЭПК has tripped.
    if (klub_real_rules() && s.overspeed_request && s.drawn_permitted >= static_cast<float>(shown) && !(s.flags & f::epk_vented)) {
        s.flags &= ~f::vigilance;
        s.overspeed_request = false;
    }
    s.drawn_flags = s.flags;
    if (s.drawn_permitted - static_cast<float>(shown) <= 3.0f && shown) {
        if (s.drawn_permitted - static_cast<float>(shown) <= 2.0f && shown > 1) {
            s.flags |= f::warning;
            if (s.drawn_permitted - static_cast<float>(shown) < 0.0f && (s.slip_time == 0.0f || s.slip_time > 10.0f) &&
                !(s.flags & f::double_traction)) {
                const bool alone = !(s.flags & f::vigilance) || s.overspeed_request;
                ask(s);
                s.overspeed_request = alone;
                s.flags |= f::overspeed;
            }
        }
    }
}

// _Run's ЭПК part: the timer, the whistle, the trip; the aspect changes; КОН.
void epk(KlubState& s, const KlubSettings& k, const KlubInputs& in, const Sounds& sound, KlubOutput& out) {
    const float dt = in.dt;
    // ТСКБМ runs before this part and may already have vented: its vent is
    // not the ЭПК's and stays without one.
    const bool vent_before = out.vent;
    if (!k.epk_fitted) {
        // A saved trip must not stick on a locomotive without an ЭПК.
        s.epk_bit = false;
        out.epk_bit_written = true;
    }
    if (in.epk_key) {
        const std::uint32_t seen = in.powered ? s.signal.aspect[0] : 0u;
        // The timer before this step: the whistle starts when it passes 5 s.
        // Unpowered it jumps to 5 at once, and the whistle must start then
        // too (testers 2026-12-10: the ЭПК tripped silent with the КЛУБ-У or
        // the БЛОК off; the УКБМ whistles).
        const float before = s.timer;
        if (!in.powered && s.timer < 5.0f) s.timer = 5.0f;
        if ((!(s.flags & f::vigilance) && in.powered && !(s.flags & f::epk_vented)) || (s.flags & f::developer)) {
            if (s.timer > 0.0f && s.timer < 45.0f) {
                sound.whistle(false);
                s.timer = 0.0f;
                s.epk_bit = false;
                out.epk_bit_written = true;
            }
        } else {
            s.timer += dt;
            if (s.timer >= 5.0f && before < 5.0f) sound.whistle(true);
            if (s.timer > 12.0f || (s.flags & f::epk_vented)) {
                if (k.epk_fitted) {
                    s.timer = 45.0f;
                    s.device |= d::kon;
                    s.flags |= f::epk_vented;
                    s.epk_bit = true;
                    out.epk_bit_written = true;
                } else {
                    // No ЭПК (NOEPK.json): the vigilance has run out, but
                    // there is no valve to vent the pipe. A vent of another
                    // device (ТСКБМ) keeps its timer; otherwise keep the
                    // timer under the trip so a saved vent does not stick.
                    if (!vent_before && s.timer > 11.9f) s.timer = 11.9f;
                    s.flags &= ~f::epk_vented;
                    s.epk_bit = false;
                    out.epk_bit_written = true;
                }
            }
        }
        if (s.epk_aspect != seen && in.powered) {
            s.periodic = 0.0f;
            if ((k.setup & 8) && seen == 2 && (s.device & d::saut_on)) {
                sound.add(3192);
            } else {
                sound.notice();
                if ((seen == 1 || seen == 2 || no_codes(seen)) && std::abs(in.speed) > 1.0f) {
                    s.flags |= f::vigilance;
                    s.overspeed_request = false;
                    s.timer = 4.95f - dt;
                }
            }
        }
        if (s.alsen_count != s.count_seen && in.powered) sound.notice();
        s.count_seen = s.alsen_count;
        s.epk_aspect = seen;
    } else {
        if (s.timer > 5.0f) sound.whistle(false);
        s.timer = 0.0f;
        s.epk_bit = false;
        out.epk_bit_written = true;
        s.flags &= ~f::epk_vented;
    }
    // The КОН's count of the key turned off: afresh a minute after the last
    // (testers 2026-12-11; a stand cleared it until then).
    if (s.kon_offs > 0) {
        s.kon_off_age += dt;
        if (s.kon_off_age > 60.0f) s.kon_offs = 0;
    }
    if (in.powered) {
        if (s.kon_timer < 10.0f) {
            if ((in.speed > 0.1f || in.speed < -0.1f) && !(s.flags & f::double_traction) && !in.epk_key &&
                (in.cylinder < 0.7f || (s.device & d::kon_vented))) {
                s.kon_timer += dt;
            }
        } else {
            s.kon_vented = true;
            s.device |= d::kon_vented;
            s.timer = 45.0f;
        }
    } else if (!in.epk_key) {
        s.kon_timer = 0.0f;
        s.device &= ~d::kon_vented;
        s.kon_vented = false;
        s.timer = 0.0f;
    }
    out.vent = vent_before || (k.epk_fitted && s.timer >= 12.0f) || s.kon_vented;
}

// ТСКБМ (after the КЛУБ's permitted speed): while its switch is on, on the
// move with the ЭПК key in, its timer runs down; under 15 s the lamp L2
// blinks, under 7 the whistle and the request, at 0
// the ЭПК vents (the vigilance timer held at 45, TrainPipeRate -1.2). At a
// stand it waits at 6.9. With the БЛОК (PB_SETUP 8): it runs at a stand
// too, its request from 15 s, its beep 3196 at 15 and 7 s.
void tskbm(KlubState& s, const KlubSettings& k, const KlubInputs& in, KlubOutput& out) {
    const auto whistle = [&](const bool on) {
        const bool block = (k.setup & 8) && !k.block_mode;
        out.sounds.push_back(on ? (block ? 3956 : 56) : (block ? 3957 : 57));
    };
    auto& timer = s.tskbm_timer;
    if (s.flags & f::developer) timer = 60.0f;
    s.tskbm_shown = timer;
    if (!in.tskbm) return;
    const bool moving = std::abs(in.speed) > 0.1f;
    const bool may = !(k.setup & 2) || in.powered;
    if (moving && may) {
        if (timer >= 7.0f) {
            if (s.device & d::tskbm_whistle) {
                s.device &= ~d::tskbm_whistle;
                whistle(false);
            }
        } else {
            s.flags |= f::tskbm | f::vigilance;
            s.overspeed_request = false;
            if (!(s.device & d::tskbm_whistle) && timer > 0.0f) {
                whistle(true);
                s.device |= d::tskbm_whistle;
            }
        }
        if (timer <= 0.0f) {
            if (s.device & d::tskbm_whistle) {
                s.device &= ~d::tskbm_whistle;
                whistle(false);
            }
            s.timer = 45.0f;
            out.vent = true;
        }
    }
    bool warn = false;
    const bool alsn = in.alsn_on >= 0 ? in.alsn_on == 1 : in.epk_key;
    if ((moving || (k.setup & 8)) && alsn && may) {
        timer -= in.dt;
        if (!moving && timer < 7.0f) timer = 6.9f;
        if ((k.setup & 8) && timer < 15.0f) s.flags |= f::tskbm;
        warn = timer < 7.0f || (timer < 15.0f && timer > 14.0f);
    }
    if (warn) {
        if (!(s.device & d::tskbm_warning)) {
            s.device |= d::tskbm_warning;
            if (k.setup & 8) out.sounds.push_back(3196);
        }
    } else {
        s.device &= ~d::tskbm_warning;
    }
}

// The РБ, the РБС and the ЭПК key (Switched).
void answers(KlubState& s, const KlubSettings& k, const KlubInputs& in, const Sounds& sound) {
    const bool klub = (k.setup & 2) != 0;
    if (in.rb && !(s.flags & f::tskbm) && !(s.flags & f::over_permitted)) {
        if (s.timer < 12.0f && (!klub || in.powered)) {
            if (std::abs(in.speed) < 0.1f || !(s.device & d::kon)) {
                if (s.timer > 5.0f) sound.whistle(false);
                s.flags &= ~f::vigilance;
                s.periodic = 0.0f;
                s.timer = 0.0f;
                s.device &= ~d::kon;
            }
            if (klub && in.powered) sound.accept();
        }
    }
    if (in.rbs && !(s.flags & f::over_permitted) && (!klub || in.powered)) {
        if (klub && in.powered) sound.accept();
        if (s.timer < 12.0f) {
            if (s.timer > 5.0f) sound.whistle(false);
            s.flags &= ~f::vigilance;
            s.periodic = 0.0f;
            s.timer = 0.0f;
            s.device &= ~d::kon;
        }
        if (s.flags & f::tskbm) {
            sound.add(57);
            s.flags &= ~f::tskbm;
        }
    }
    if (in.epk_key_turned) {
        if (in.epk_key_to) {
            if (klub && in.powered) sound.notice();
        } else {
            if (s.timer > 5.0f) sound.whistle(false);
            s.timer = 0.0f;
            s.periodic = 0.0f;
            s.flags &= ~f::vigilance;
            s.device &= ~d::kon;
            // The КОН counts the key turned off on the move: the fourth in a
            // row vents at once (the КОН's timer as run out, epk()).
            if (in.powered && std::abs(in.speed) > 0.1f && !(s.flags & f::double_traction)) {
                s.kon_off_age = 0.0f;
                if (++s.kon_offs >= 4) s.kon_timer = 10.0f;
            }
        }
    }
}

// One key of the КЛУБ (CanSwitch, the КЛУБ powered, the working cab).
void key(KlubState& s, const KlubSettings& k, const KlubInputs& in, const KlubPress& press, const Sounds& sound) {
    const bool standing = whole(kmh_of(in.speed)) == 0;
    const auto done = [&] { sound.accept(); };
    const auto digit = [&](const std::uint32_t d) {
        if (s.flags & f::fresh_entry) {
            s.entry = 0;
            s.flags &= ~f::fresh_entry;
        }
        s.entry = s.entry * 10 + d;
        sound.add(3197);
    };
    // ВВОД taken: without the cassette (KLUB_KASS given, its switch off) the
    // refusing beep, the value taken all the same.
    const auto confirm = [&] {
        if (k.cassette_given && !in.cassette) sound.notice();
        else sound.accept();
    };
    switch (press.key) {
    case KlubKey::vk:
        sound.add(3197);
        if (s.flags & f::permit_20) s.flags &= ~f::permit_20;
        if (standing && s.signal.aspect[0] == 1) s.flags |= f::permit_20;
        if (standing && (in.rb_held || in.rbs_held) && no_codes(s.signal.aspect[0])) s.flags |= f::white_permit;
        done();
        return;
    case KlubKey::departure:
        // The keypad's ОТПР: К280 for the КЛУБ (testers 2026-12-21; its САУТ
        // part is САУТ's own, SautKey::otp). A tone only where taken.
        if (take_280(s, in)) done();
        return;
    case KlubKey::frequency:
        // The ALSN's frequency in turn, 25, 50, 75; in the ЭК mode the
        // route's, kept (the key does nothing).
        sound.add(3197);
        if (!klub_ek(s)) {
            s.frequency = s.frequency == 25 ? 50 : s.frequency == 50 ? 75 : 25;
            done();
        }
        return;
    case KlubKey::mp: {
        sound.add(3197);
        if (s.flags & f::double_traction) s.flags &= ~(f::double_traction | f::traction_262);
        // Double traction (РДТ): the МП with the РБ held, standing.
        // Brakes.dll's from the train mode, whatever the aspect. The real
        // КЛУБ-У's and БЛОК's (openRTS, klub_real_rules(); testers
        // 2026-12-17) from the shunting mode too, their way for a second
        // engine coupled up in it, and never on КЖ or К: К799 or the ВК
        // with the РБ gives Б first.
        const bool real = klub_real_rules();
        const auto shown = s.signal.aspect[0];
        const bool prohibiting = shown == 1 || no_codes(shown);
        if (standing && in.rb_held && ((s.flags & f::train_mode) || real) && !(real && prohibiting)) {
            if (s.flags & f::double_traction) s.flags &= ~(f::double_traction | f::traction_262);
            else s.flags |= f::double_traction;
            // From the shunting mode: РДТ is the train mode's (the "П"
            // blinking), out of the train order.
            if (!(s.flags & f::train_mode)) {
                s.flags |= f::train_mode;
                s.train_order = false;
            }
            sound.accept();
            done();
            return;
        }
        // On Б, and (openRTS, the real КЛУБ-У's; testers 2026-12-05) on З
        // or Ж too: no Б needed first. Brakes.dll's took Б alone.
        if ((s.signal.aspect[0] == 2 || (klub_real_rules() && s.signal.aspect[0] >= 3 && s.signal.aspect[0] <= 7)) && standing &&
            !(s.flags & f::double_traction)) {
            s.flags ^= f::train_mode;
            // Out of the train order: a КЖ is taken again only once the
            // codes have come in the train mode (KlubState::train_order).
            if (!(s.flags & f::train_mode)) s.train_order = false;
            sound.accept();
        }
        done();
        return;
    }
    case KlubKey::command:
        sound.add(3197);
        s.flags ^= f::command_mode;
        s.entry = 0;
        s.time_shown = -1.0f;
        done();
        return;
    case KlubKey::data:
        sound.add(3197);
        if (kmh_of(in.speed) < 0.5) {
            s.flags &= ~f::command_mode;
            s.entry = s.driver;
            s.field = 1;
            s.time_shown = -1.0f;
            s.flags |= f::fresh_entry;
        }
        done();
        return;
    case KlubKey::track:
        sound.add(3197);
        s.flags |= f::fresh_entry;
        if (!(s.flags & f::track_entry)) {
            // The field shows the last track until a digit replaces it (the
            // real КЛУБ-У's, the testers' 2026-11-21; Brakes.dll's 0).
            s.flags |= f::track_entry;
            s.entry = s.track & 0x7Fu;
        } else {
            s.flags &= ~f::track_entry;
        }
        s.time_shown = -1.0f;
        done();
        return;
    case KlubKey::info:
        sound.add(3197);
        done();
        return;
    case KlubKey::backlight:
        sound.add(3197);
        s.flags ^= f::backlight;
        done();
        return;
    case KlubKey::reset:
        s.entry = 0;
        sound.add(3197);
        done();
        return;
    case KlubKey::plus:
        ++s.entry;
        sound.add(3197);
        done();
        return;
    case KlubKey::minus:
        if (--s.entry == 0) s.entry = 0;
        sound.add(3197);
        done();
        return;
    case KlubKey::digit:
        digit(press.digit);
        done();
        return;
    case KlubKey::enter:
        break;
    }
    // ВВОД.
    sound.add(3197);
    s.time_shown = -1.0f;
    if (!(s.flags & f::command_mode)) {
        if (s.flags & f::white_entry) {
            s.flags &= ~f::white_entry;
            s.white_speed = s.entry;
            s.entry = 0;
            if (s.white_799_entry) s.flags |= f::white_799;
            s.white_799_entry = false;
            confirm();
        } else if (!(s.flags & f::track_entry)) {
            if (s.flags & f::right_entry) {
                // The track entered takes effect now, with its sign (1: the
                // right track, "ПР").
                s.flags &= ~f::right_entry;
                const std::uint32_t number = s.pending_track ? s.pending_track : (s.track & 0x7Fu);
                s.track = number | (s.entry ? 0x80u : 0u);
                s.pending_track = 0;
                ++s.track_entries;
                s.sign_entered = true;
                s.entry = 0;
                confirm();
            } else {
                switch (s.field) {
                case 1:
                    s.driver = s.entry;
                    s.field = 2;
                    s.entry = s.train_number;
                    s.flags |= f::fresh_entry;
                    confirm();
                    break;
                case 2:
                    s.train_number = s.entry;
                    s.field = 3;
                    s.entry = s.axles;
                    s.flags |= f::fresh_entry;
                    confirm();
                    break;
                case 3:
                    s.axles = s.entry;
                    s.field = 4;
                    s.flags |= f::fresh_entry;
                    confirm();
                    s.entry = s.wagons;
                    break;
                case 4:
                    s.wagons = s.entry;
                    s.field = 5;
                    s.flags |= f::fresh_entry;
                    confirm();
                    s.entry = s.mass;
                    break;
                case 5:
                    s.mass = s.entry;
                    s.field = 0;
                    s.entry = 0;
                    confirm();
                    break;
                default:
                    if (s.alsen_table != 5) return;
                    if (s.entry > 4) s.entry = 0;
                    s.alsen_table = s.entry;
                    s.entry = 0;
                    sound.accept();
                    break;
                }
            }
        } else {
            // The number waits for its sign (KlubState::pending_track), the
            // sign's field showing the last one (1 ПР, 0 НП) until a digit
            // replaces it (the real КЛУБ-У's, the testers' 2026-11-21;
            // Brakes.dll's 0); 0 (no track) at once.
            s.flags &= ~f::track_entry;
            s.flags |= f::right_entry;
            s.pending_track = s.entry > 0x7F ? 0x7F : s.entry;
            s.entry = 0;
            if (!s.pending_track) {
                s.track = 0;
                s.flags &= ~f::right_entry;
                ++s.track_entries;
            } else {
                s.entry = (s.track & 0x80u) ? 1 : 0;
                s.flags |= f::fresh_entry;
            }
            confirm();
        }
        return;
    }
    // A command (К number ВВОД).
    s.flags &= ~f::command_mode;
    sound.notice();
    const std::uint32_t c = s.entry;
    switch (c) {
    case 1:
        // openRTS's (testers 2026-12-23): the ЭК onto the next line at a
        // fork, the map's to take or refuse (KlubState::branch_entries).
        ++s.branch_entries;
        break;
    case 4: s.time_shown = static_cast<float>(static_cast<std::int64_t>(in.day_time)); s.message_time = 0.0f; break;
    case 7:
        if (kmh_of(in.speed) < 0.5 && (k.setup & 8)) {
            s.entry = s.driver;
            s.field = 1;
            s.time_shown = -1.0f;
            s.flags |= f::fresh_entry;
        }
        break;
    case 10: case 45: case 46: case 47: case 1000: case 1001: case 1037: case 1038: s.message_time = 0.0f; break;
    case 70: s.flags &= ~f::lamp_test; break;
    case 71: s.flags |= f::lamp_test; break;
    case 80: s.flags &= ~f::line14_cylinder; s.message_time = 0.0f; break;
    case 81: s.flags |= f::line14_cylinder; s.message_time = 0.0f; break;
    case 91: s.flags &= ~f::second_set; break;
    case 92: s.flags |= f::second_set; break;
    case 122: s.flags &= ~f::kgf; s.message_time = 0.0f; break;
    case 123: s.flags |= f::kgf; s.message_time = 0.0f; break;
    case 137:
        s.entry = s.alsen_table;
        s.alsen_table = 5;
        s.flags |= f::fresh_entry;
        break;
    case 257:
        s.flags |= f::epk_test | f::vigilance;
        s.overspeed_request = false;
        s.timer = 4.7f;
        break;
    case 258:
        if (s.flags & f::epk_test) s.flags &= ~(f::epk_test | f::vigilance);
        break;
    case 259: s.flags |= f::saut_diagnostics; s.message_time = 0.0f; break;
    case 260: s.flags &= ~f::saut_diagnostics; break;
    case 262:
        if (s.flags & f::double_traction) s.flags |= f::traction_262;
        break;
    case 280:
        // openRTS's (testers 2026-12-21): on Б after Ж the signal ahead is
        // open (the driver sees it): no stop curve to it.
        take_280(s, in);
        break;
    case 282:
        // openRTS's (testers 2026-12-21): on Ж the signal beyond the yellow
        // one is open (the driver knows it): no stop curve to it. Closed
        // after all, the КЖ past the yellow brakes the train hard: the
        // driver's fault, as on the real КЛУБ-У.
        if (klub_real_rules() && (s.flags & f::train_mode) && s.signal.aspect[0] >= 3 && s.signal.aspect[0] <= 5) {
            s.k282 = true;
            s.k282_passed = false;
            s.k282_target = in.ek.back ? -1.0f : s.signal.distance;
        }
        break;
    case 799:
        // The speed first; on white once it is entered (ВВОД above).
        s.flags |= f::white_entry | f::fresh_entry;
        s.white_799_entry = true;
        s.entry = s.white_speed;
        break;
    case 800:
        s.flags &= ~(f::white_799 | f::white_809);
        s.white_799_entry = false;
        break;
    case 809:
        s.flags |= f::white_809 | f::white_entry | f::fresh_entry;
        s.entry = s.white_speed;
        break;
    case 1036: s.flags ^= f::dps; s.message_time = 0.0f; break;
    default: break;
    }
}

// openRTS's tone when the permitted speed shown rises (the real КЛУБ-У's and
// the БЛОК's, testers 2026-12-17; klub_real_rules()): the КЛУБ's notice tone
// (3198, the БЛОК's 3196) once the rise has come to 2 km/h, taken at the
// redraws (the speed on the screen, САУТ's where it rules). One a rise:
// redraws in a row each higher are one rise (САУТ's speed moves 10 km/h a
// second). None during the start (its 20 s test), at the first redraw with
// the ЭПК key in (the speed was not shown before), for the curve's metres
// (under 2 km/h and not in a row), nor where another tone or a key of the
// КЛУБ told it within the second before: a better aspect and a rising limit
// taken have Brakes.dll's tone, a mode, a speed or a track entered the key's.
void rise_tone(KlubState& s, const KlubSettings& k, const KlubInputs& in, const Sounds& sound, const bool redrawn) {
    bool told = (k.setup & 2) && in.powered && !in.keys.empty();
    for (const auto c : sound.out.sounds)
        if (c == 3192 || c == 3196 || c == 3198) told = true;
    if (told) s.notice_age = 0.0f;
    else if (s.notice_age < 10.0f) s.notice_age += in.dt;
    if (!in.powered || !in.epk_key || s.powered_time < 20.0f) {
        s.rise_shown = -1.0f;
        s.rise_from = -1.0f;
        return;
    }
    if (!redrawn) return;
    const auto shown = static_cast<float>(std::lround(s.drawn_permitted));
    if (s.rise_shown >= 0.0f && shown > s.rise_shown) {
        if (s.rise_from < 0.0f) {
            s.rise_from = s.rise_shown;
            s.rise_told = s.notice_age <= 1.0f;
        }
        if (!s.rise_told && shown >= s.rise_from + 2.0f) {
            s.rise_told = true;
            if (klub_real_rules()) {
                sound.notice();
                s.notice_age = 0.0f;
            }
        }
    } else {
        s.rise_from = -1.0f;
    }
    s.rise_shown = shown;
}

} // namespace

void step_klub(KlubState& s, const KlubSettings& k, const KlubInputs& in, KlubOutput& out) {
    out.vent = false;
    out.safety_powered = false;
    out.epk_bit_written = false;
    out.sounds.clear();
    const Sounds sound{k, out};
    if (!s.started) {
        s.started = true;
        s.delay_timer = k.alsn_delay;
    }
    // Switched off: out of the train order, the codes taken forgotten; on
    // again it takes them as at its start (a КЖ only from a train signal
    // ahead, else Б; Brakes.dll's remembered the КЖ and showed К).
    if (!in.powered) {
        s.train_order = false;
        if (klub_real_rules()) {
            s.device &= ~d::after_kzh;
            s.kzh_distance = -1.0f;
            s.previous_aspect = 0;
            s.accepted_aspect = 7;
            s.accepted_count = 0;
            s.accepted_speed = -1.0f;
            s.accepted_forced = false;
            s.code_passed = false;
            s.code_distance = -1.0f;
            s.delay_timer = k.alsn_delay;
        }
    }
    // The map's answer for the track entered (the last step's number).
    s.ek_off = in.ek.given && !in.ek.matched;
    // The track's sign by the train's direction (testers 2026-12-09):
    // entered against it, put right after klub_sign_delay; the direction
    // the map's (none known: as entered). Till then the caller's map gives
    // the signal the other way (KlubInputs::ElectronicMap::back).
    {
        const bool wrong = klub_sign_wrong(s, in.ek.parity, in.powered);
        s.sign_wrong = wrong ? s.sign_wrong + in.dt : 0.0f;
        if (wrong && s.sign_wrong >= klub_sign_delay) {
            s.track = (s.track & 0x7Fu) | (~s.track & 0x80u);
            s.sign_wrong = 0.0f;
            s.sign_entered = false;
        } else if (!wrong && in.powered && in.ek.parity != 0 && !(s.flags & (f::track_entry | f::right_entry))) {
            s.sign_entered = false; // right as entered
        }
    }
    // The ALSN's frequency (openRTS's, testers 2026-12-03): the route's in
    // the ЭК mode, else the F key's (the route's at the start).
    const auto route_hz = static_cast<std::uint32_t>(std::lround(in.alsn_frequency));
    if (route_hz && (s.frequency == 0 || klub_ek(s))) s.frequency = route_hz;
    if (in.tskbm) s.device |= d::tskbm_on;
    else s.device &= ~d::tskbm_on;
    // САУТ's "on": openRTS's САУТ sets it, else Brakes.dll's.
    if (!in.saut_in.own) {
        if (in.saut) s.device |= d::saut_on;
        else s.device &= ~d::saut_on;
    }
    out.saut_screens.clear();
    // The keys before the step (CanSwitch).
    if ((k.setup & 2) && in.powered)
        for (const auto& press : in.keys) key(s, k, in, press, sound);
    // Another frequency than the route's: no codes after 6 s.
    if ((k.setup & 2) && in.powered && route_hz && s.frequency && s.frequency != route_hz) s.frequency_off += in.dt;
    else s.frequency_off = 0.0f;
    const bool saut_here = in.saut_in.own && (k.setup & 1);
    if (saut_here) saut::keys(s, k, in, out);
    if (in.alsn) alsn(s, k, in);
    delay(s, k, in);
    // САУТ first, before the permitted speed (it reads this step's ALSN).
    if (saut_here) saut::step(s, k, in, out);
    if (k.setup & 2) update(s, k, in, sound, out);
    // The screen redrawn this step (update()'s clock back at 0).
    const bool redrawn = (k.setup & 2) && in.powered && s.redraw == 0.0f;
    if (k.setup & 4) tskbm(s, k, in, out);
    if (k.setup & 2) epk(s, k, in, sound, out);
    // Switched after Run: the РБ, the РБС, the ЭПК key; any switch starts
    // ТСКБМ's timer again unless it asks.
    answers(s, k, in, sound);
    if (in.switched && !(s.flags & f::tskbm)) s.tskbm_timer = 90.0f;
    // After every other sound of the step: one tone a rise of the permitted
    // speed, none where another told it.
    if (k.setup & 2) rise_tone(s, k, in, sound, redrawn);
    if (in.saut_in.own && (k.setup & 1)) saut::switched(s, in, out);
}

} // namespace openrts::simulation
