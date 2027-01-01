// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once
// A traffic train's lines in a saved game and a placement (docs/saves.md):
// the speeds set for it by hand, its scenario fields, the scenario's speeds
// as they stand.

#include <cstdint>
#include <optional>
#include <string>

#include "openrts/simulation/traffic.hpp"
#include "openrts/simulation/train_run.hpp"

namespace openrts::viewer {

struct ScenarioTraffic {
    bool traffic = false, remove_at_end = true, force_removal = false;
    std::optional<std::int32_t> remove_time;
    double wait_here = 0.0;
    float wait_left = -1.0f;
};

// The values after "traffic=", "scenario=" and "speeds=".
[[nodiscard]] std::string tuning_line(const simulation::TrafficTuning& tuning);
[[nodiscard]] std::string scenario_line(const ScenarioTraffic& scenario);
[[nodiscard]] std::string speeds_line(const simulation::TrafficSettings& settings);

void read_tuning(const std::string& value, simulation::TrafficTuning& tuning);
[[nodiscard]] ScenarioTraffic read_scenario(const std::string& value);
// Written over `settings`, the curves' limits left; false: not a whole line.
[[nodiscard]] bool read_speeds(const std::string& value, simulation::TrafficSettings& settings);

// A train's line of a saved game, when it is one of these. Games saved up to
// 0.78.0 have the scenario fields under "traffic=" too, after the cars; the
// speeds set by hand stand before them (`cars`: one was read).
[[nodiscard]] bool read_traffic(const std::string& key, const std::string& value, bool cars, simulation::TrafficTuning& tuning,
                                ScenarioTraffic& scenario, std::optional<std::string>& speeds);

} // namespace openrts::viewer
