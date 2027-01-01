// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <span>
#include <utility>

#include <openrts/formats/rolling_stock.hpp>

// openRTS's couplers (docs/train.md "Couplers", testers 2026-12-10): the
// СА-3's draft gear (поглощающий аппарат) as a friction gear with
// hysteresis, in place of RTS's linear spring from the files.
//
// The gear is compressed whichever way the train pulls or pushes (the yoke
// and the follower plate turn tension into compression), so its travel x
// runs 0 .. stroke for both. Its force lies between two curves of x: the
// loading one (compression growing) and the return one (the gear giving
// back). Between them the friction wedges stick: the force changes with x
// at the stuck stiffness, so turning back from the loading curve drops the
// force to the return one almost at once (the published cycle's D → E),
// and at x = 0 the gear's preload holds up to the loading curve's first
// force (A → B) before it moves. Past the stroke the gear is closed: the
// metal stops and the cars' frames take the rest, not the gear's F(x)
// carried on. The loop's area is the energy the gear takes from the train.
//
// Stuck wedges are a state, not a stiffness (ГОСТ 32913-2014, 3.26: the
// gear held compressed by static friction): while they hold, what still
// gives is the cars' frames along their length, the same frames as past
// the stroke (counted once: either branch, never both).
namespace openrts::simulation {

struct DraftGearProfile {
    const char* name = "";
    double stroke{}; // m
    // (x m, F N) by x; the loading curve may start with two points at x = 0
    // (the preload: no travel below the second one's force).
    std::span<const std::pair<double, double>> loading;
    // The return curve, by x; empty: the source gives only the loading one,
    // which is no full cycle (it is kept, not used, until a return curve is
    // published).
    std::span<const std::pair<double, double>> unloading;
    [[nodiscard]] bool full_cycle() const noexcept { return !loading.empty() && !unloading.empty(); }
    // The curves at x (0 .. stroke; beyond, their force at the stroke).
    [[nodiscard]] double loading_at(double x) const noexcept;
    [[nodiscard]] double unloading_at(double x) const noexcept;
};

// Ш-1-ТМ, the whole cycle of Sergeev's dissertation (RUT (MIIT), section
// 2.5.1, table 2.1): loading A(0, 0) B(0, 0.2 MN) C(40 mm, 0.8 MN) D(70 mm,
// 2.0 MN), return E(70 mm, 0.4 MN) F(60 mm, 0.148 MN) G(0, 0); 62 kJ in,
// 7.18 kJ back, the loop 54.8 kJ.
[[nodiscard]] const DraftGearProfile& sh1tm_sergeev() noexcept;
// Ш-1-ТМ class T0 (50 kJ), the loading curve read off Osipov's figure 3
// (IrGUPS 2018): 0.2 MN at 0 to 2.5 MN at 70 mm. A second calibration, not
// averaged with the first; no return curve published, so no full cycle.
[[nodiscard]] const DraftGearProfile& sh1tm_osipov_loading() noexcept;
// The passenger cars' rubber-metal gears, experimental (testers
// 2026-12-12): no published force-travel diagram was found, so the curves
// are estimates from the handbooks' figures (dieselloc.ru, studref.com,
// electri4ka.com; they differ). Loading F = F0 + (Fend - F0) (x / stroke)^n,
// a 20 kN preload; the return the loading less the preload times a factor
// that leaves 55 % of the work (45 % taken, the figure given for the
// Р-2П, also used for the Р-5П). The rubber's force growing with the speed
// of compression is not modelled.
// Р-2П (passenger cars, ЭР2): 9 elements, stroke 70 mm, 1.0 MN at its end,
// n 2.4: 21.6 kJ (the books: 20-22).
[[nodiscard]] const DraftGearProfile& r2p_estimate() noexcept;
// Р-5П: 15 elements, stroke 80 mm, 1.13 MN at its end, n 1.2: 42 kJ (the
// books: 40-45); at 20 kJ taken 0.75 MN against the Р-2П's 0.95 (the books:
// 20-25 % less force).
[[nodiscard]] const DraftGearProfile& r5p_estimate() noexcept;
// The profile openRTS's couplers use for a gear; none: the file's spring
// (and for DraftGear::passenger, which the train resolves by its setting).
[[nodiscard]] const DraftGearProfile* draft_gear_profile(formats::DraftGear gear) noexcept;

// One gear's state: its travel and force a step ago.
struct DraftGearState {
    double x{};
    double force{};
};

// One car's frame along its length (its centre sill), N/m: E·A/L of a
// four-axle gondola's (two Z-sections No. 31 and an I-beam No. 19, ГОСТ
// 5267.3-90 / 5267.5-90, 199.85 cm², 13.92 m between the couplers' axes:
// 287.1 MN/m; testers 2026-12-10). A dump car 33-678's is 487 (Ripol-
// Saragosi et al., PGUPS 2026). One value for every car until the cars'
// types give their own.
inline constexpr double car_frame_stiffness = 287.1e6;

// The gear's force at travel `x` (clamped at 0) from where it was: the
// change at the frames' stiffness `structure` while the wedges stick, held
// between the return and the loading curves; past the stroke both curves'
// end forces plus `structure` times the overrun. `damping` (N per m/s)
// acts on `rate` (dx/dt) while the wedges stick only. `structure` is the
// gear's share: with both gears of a joint taking half its travel, the
// joint's is half of it, the two frames in series (equal cars: one car's).
double draft_gear_force(const DraftGearProfile& profile, DraftGearState& state, double x, double rate = 0.0,
                        double damping = 0.0, double structure = car_frame_stiffness) noexcept;

// Two different gears in series at one joint (a locomotive's Ш-1-ТМ and a
// coach's Р-2П): one force, the joint's travel split so that each gear,
// from its own state, gives that force (bisection: each gear's force grows
// with its travel). Both states move on; the force back.
double draft_gears_in_series(const DraftGearProfile& a, DraftGearState& a_state, const DraftGearProfile& b,
                             DraftGearState& b_state, double travel, double rate = 0.0, double damping = 0.0,
                             double structure = car_frame_stiffness) noexcept;

// The СА-3 pair at a joint: the free play between the two heads' pulling
// faces (m) before the gears move: 10 mm for heads of nominal size, up to
// 25 mm worn (Golovanov, Ladygin, "Автосцепка", 1956; measured across the
// faces, not the exact play along the car; testers 2026-12-10). The
// nominal one; each joint's own (CarState::coupler_slack) by the train's
// condition: 10-15 mm at 10, 20-25 at 1 (Train::set_brake_condition).
inline constexpr double sa3_slack = 0.010;

} // namespace openrts::simulation
