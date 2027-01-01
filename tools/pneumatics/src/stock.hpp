// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The synthetic stock openrts-pneumatics runs its trains of (as the train
// tests'): what is run is the air, not a content's numbers.

#include <openrts/formats/rolling_stock.hpp>

namespace openrts::tool {

struct EngineStock {
    double mass = 184.0;          // t
    double length = 33.0;         // m over its couplers: its brake pipe
    double main_reservoir = 60.0; // AirBrakesMainResVolume: litres over 100, else ft³
    bool ep = false;              // the ЭПТ's line powered from it
    // Its distributor; inferred: a 292, with the ЭПТ a 305.
    formats::BrakeDistributor distributor = formats::BrakeDistributor::inferred;
};
[[nodiscard]] formats::WagonDefinition engine_definition(const EngineStock& stock);

struct WagonStock {
    bool freight = true;   // a 483; else a passenger car's 292
    double mass = 94.0;    // t: a loaded gondola
    double length = 13.92; // m over its couplers
    bool ep = false;       // the ЭПТ wired: a 305 beside the 292
    formats::BrakeDistributor distributor = formats::BrakeDistributor::inferred;
};
[[nodiscard]] formats::WagonDefinition wagon_definition(const WagonStock& stock);

} // namespace openrts::tool
