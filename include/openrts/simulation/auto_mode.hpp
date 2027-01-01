// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <openrts/formats/rolling_stock.hpp>

// The freight cars' auto mode (авторежим) 265А-1 under the realistic air.
//
// Two implementations live here:
//  - the free functions below (openRTS's relay model: the 483 stands on its
//    medium mode and fills a control line behind which a relay sets the ТЦ by
//    the car's load), used by the physical air and the default realistic path;
//  - class AutoMode265 (the fork's АР-265 device with a working chamber, a
//    damper piston and a calibrated passage), used by the realistic air path.

namespace openrts::simulation {

// 1 atm in MPa.
inline constexpr float mpa_per_atm = 0.101325f;

class AutoMode265 {
public:
    // The device's settings (the RRS ar265.xml values: its 60 s
    // <dempfer_time> and <A> are not read by the RRS loader, so its defaults
    // are used here too).
    float work_volume = 0.003f;       // m³, the working chamber
    float flow_coefficient = 0.05f;   // m³/s, the chamber-to-cylinder passage
    float motion_time = 60.0f;        // s, the damper's full stroke
    float lock_pressure = 0.05f;      // MPa, above it the damper is locked
    float payload_min = 0.1f;         // the lower load-sensitivity limit
    float payload_max = 0.8f;         // the upper load-sensitivity limit
    float reduction_min = 0.4f;       // the cylinder-pressure coefficient at payload_min
    float reduction_max = 1.0f;       // the cylinder-pressure coefficient at payload_max
    float gain = 1.0f;                // m³/(s·MPa), the passage's response

    // false until the first step or restore: the working pressure then comes
    // from the car's current brake cylinder.
    [[nodiscard]] bool initialized() const noexcept { return initialized_; }
    [[nodiscard]] float work_pressure() const noexcept { return work_pressure_; }
    [[nodiscard]] float damper() const noexcept { return damper_; }
    [[nodiscard]] float payload() const noexcept { return payload_; }

    // Start from `work_pressure` MPa and a damper position. The damper is
    // clamped to 0..1; the working pressure is clamped to >= 0.
    void reset(float work_pressure, float damper) noexcept;
    // The car's load: 0 empty .. 1 fully loaded.
    void set_payload(float payload) noexcept;

    // One sub-step of `h` s. `distributor_flow` is the air the distributor
    // sends into the working chamber (MPa·m³/s, negative when it vents it);
    // `brake_cylinder_pressure` is the real brake cylinder's pressure (MPa).
    // Returns the flow into the brake cylinder (MPa·m³/s, negative when it
    // vents the cylinder to the atmosphere).
    [[nodiscard]] float step(float distributor_flow, float brake_cylinder_pressure, float h) noexcept;

    // The brake-cylinder pressure the damper asks for at the current working
    // pressure (MPa). Never above the working pressure.
    [[nodiscard]] float target_brake_pressure() const noexcept;

private:
    float work_pressure_ = -1.0f;
    float damper_ = 0.0f;
    float payload_ = 0.0f;
    bool initialized_ = false;
};
// A car's axles by its file: NumWheels / 2 from 8 wheels (a four-axle car's
// 8), NumWheels below that (files that count the axles: a 95 t car with 4),
// 4 without it.
[[nodiscard]] float car_axles(const formats::WagonDefinition& wagon) noexcept;

// A car's tare and its gross mass, kg: Open Rails's WagonEmptyWeight (the
// tare) and FreightWeightWhenFull (tare + it the gross) when its file gives
// them; else the tare is its mass, at most 6.5 t an axle, and the gross
// 23.5 t an axle or its mass if heavier (RTS content has an empty car and
// a loaded one each a file of its own: the empty one's mass is its tare,
// the loaded one's its gross). Axles: car_axles.
struct AutoModeMasses {
    float tare{};
    float gross{};
};
[[nodiscard]] AutoModeMasses auto_mode_masses(const formats::WagonDefinition& wagon) noexcept;

// The load u, 0..1.
[[nodiscard]] float auto_mode_load(float mass, const AutoModeMasses& masses) noexcept;

// The ТЦ at full service with the load `u` set (atm; the table above, linear
// between its points; empty by the tare, kg).
[[nodiscard]] float auto_mode_full_cylinder(float u, float tare) noexcept;

// The 483's medium mode with the 295М chamber: its control line at full
// service, atm (kgf/cm², 0.32 MPa); the relay passes it whole to a loaded
// car's ТЦ.
inline constexpr float auto_mode_control_full = 0.32f / 0.0980665f;
// The control line's volume (the relay's lower piston), m³.
inline constexpr float auto_mode_control_volume = 0.0015f;
// The damper's full travel, s.
inline constexpr float auto_mode_damper_seconds = 30.0f;

// Whether the setting gives a car the auto mode: a freight car with the
// built-in ВР 483 (not one in Luau) and air brakes.
[[nodiscard]] bool auto_mode_fitted(const formats::WagonDefinition& wagon) noexcept;

// The ТЦ pressure at which an auto mode car's content brake force applies
// (distributor.hpp, brake_force_pressure): ORTSBrakeForce's
// BrakeCylinderPressureForMaxBrakeBrakeForce, else the full service ТЦ of
// the load its file's mass gives, as the content means its MaxBrakeForce.
[[nodiscard]] float auto_mode_force_pressure(const formats::WagonDefinition& wagon) noexcept;

// The damper: the load the relay is set to (`set`, < 0: none yet, the load
// at once) towards `load`, a full travel in auto_mode_damper_seconds.
[[nodiscard]] float step_auto_mode_damper(float set, float load, float h) noexcept;

// The relay's target: `full` (auto_mode_full_cylinder) as the control line
// stands to its full service.
[[nodiscard]] float auto_mode_target(float control, float full) noexcept;

// One sub-step of `h` s of the relay: the ТЦ (`cylinder`, atm) towards
// `target`, filled from the ЗР (`auxiliary`, its air taken as the volumes
// give, m³) while it is higher, or let out, its valves open the wider the
// further it is (1 atm/s at most); at the target, lap: a leak is filled
// again as it goes.
void step_auto_mode_relay(float& cylinder, float& auxiliary, float target, float auxiliary_volume, float cylinder_volume,
                          float h) noexcept;

} // namespace openrts::simulation
