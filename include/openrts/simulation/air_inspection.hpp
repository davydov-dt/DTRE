// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// A car's air as the pneumatics inspector shows it (docs/pneumatics.md,
// "The inspector"): the physical air's parts at the car after the last
// step, each with its name, an English key the interface translates
// (openrts/pneumatics/inspect.hpp; a chamber's is "SHORT: description").

#include <vector>

namespace openrts::simulation {

struct AirChamber {
    const char* name = "";
    int number = 0;         // a numbered one's (the pipe's cells from the car's front, from 1); 0: none
    float pressure = 0.0f;  // atm over the atmosphere (kgf/cm²)
    float volume = 0.0f;    // litres; 0: a boundary (the atmosphere, a reservoir the train sets)
    bool outside = false;   // not the car's own: a neighbour's pipe, the atmosphere
    bool old_model = false; // the old model's value at a distributor not of parts
};

struct AirPiston {
    const char* name = "";
    float position = 0.0f, min = 0.0f, max = 0.0f; // mm
    float speed = 0.0f;                            // mm/s
    // N, + towards its + travel: the air on its faces, its springs, what its
    // seats and stops hold, the rest that moves it past its static friction.
    float air = 0.0f, springs = 0.0f, seats = 0.0f, unbalanced = 0.0f;
    float static_friction = 0.0f;
    bool moving = false;
};

struct AirLink {
    const char* name = "";
    int number = 0;
    int from = -1, to = -1; // the chambers' indices
    float opening = 0.0f;   // 0..1
    float flow = 0.0f;      // l/min of free air (1.204 kg/m³), + from `from` to `to`
    float drop = 0.0f;      // kPa: from's pressure − to's
};

struct AirInspection {
    double time = 0.0; // s the train's physical air has run (graphs)
    bool distributor_parts = false; // a 483, a 292 (a 305) of parts
    bool driver_valve = false;      // the 395 of parts on its pipe
    bool old_distributor = false;   // a distributor as the old model's on the physical pipe
    std::vector<AirChamber> chambers;
    std::vector<AirPiston> pistons;
    std::vector<AirLink> links;
};

} // namespace openrts::simulation
