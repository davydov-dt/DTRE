// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "saved_traffic.hpp"

#include <cstdlib>
#include <iomanip>
#include <sstream>

namespace openrts::viewer {

std::string tuning_line(const simulation::TrafficTuning& tuning) {
    std::ostringstream out;
    out << std::setprecision(9) << tuning.max_speed << ' ' << tuning.acceleration << ' ' << tuning.deceleration << ' '
        << (tuning.stop_at_platforms ? 1 : 0) << ' ' << tuning.platform_wait << ' ' << (tuning.couple ? 1 : 0);
    return out.str();
}

std::string scenario_line(const ScenarioTraffic& scenario) {
    std::ostringstream out;
    out << std::setprecision(17) << (scenario.traffic ? 1 : 0) << ' ' << (scenario.remove_at_end ? 1 : 0) << ' '
        << (scenario.force_removal ? 1 : 0) << ' ' << (scenario.remove_time ? std::to_string(*scenario.remove_time) : std::string("-")) << ' '
        << scenario.wait_here << ' ' << scenario.wait_left;
    return out.str();
}

std::string speeds_line(const simulation::TrafficSettings& settings) {
    std::ostringstream out;
    out << std::setprecision(9) << settings.max_speed << ' ' << settings.acceleration << ' ' << settings.deceleration << ' '
        << settings.efficiency << ' ' << settings.finish_speed << ' ' << (settings.ignore_signals ? 1 : 0) << ' '
        << (settings.ignore_speed_limits ? 1 : 0);
    return out.str();
}

void read_tuning(const std::string& value, simulation::TrafficTuning& tuning) {
    std::istringstream fields(value);
    fields >> tuning.max_speed >> tuning.acceleration >> tuning.deceleration;
    int stops = 0;
    if (fields >> stops) {
        tuning.stop_at_platforms = stops != 0;
        fields >> tuning.platform_wait;
        int couples = 0;
        if (fields >> couples) tuning.couple = couples != 0;
    }
}

ScenarioTraffic read_scenario(const std::string& value) {
    ScenarioTraffic scenario;
    std::istringstream fields(value);
    int traffic = 0, remove = 1, force = 0;
    std::string remove_time;
    fields >> traffic >> remove >> force >> remove_time >> scenario.wait_here >> scenario.wait_left;
    scenario.traffic = traffic != 0;
    scenario.remove_at_end = remove != 0;
    scenario.force_removal = force != 0;
    if (!remove_time.empty() && remove_time != "-") scenario.remove_time = std::atoi(remove_time.c_str());
    return scenario;
}

bool read_speeds(const std::string& value, simulation::TrafficSettings& settings) {
    std::istringstream fields(value);
    simulation::TrafficSettings read;
    int signals = 0, limits = 0;
    if (!(fields >> read.max_speed >> read.acceleration >> read.deceleration >> read.efficiency >> read.finish_speed >> signals >> limits))
        return false;
    settings.max_speed = read.max_speed;
    settings.acceleration = read.acceleration;
    settings.deceleration = read.deceleration;
    settings.efficiency = read.efficiency;
    settings.finish_speed = read.finish_speed;
    settings.ignore_signals = signals != 0;
    settings.ignore_speed_limits = limits != 0;
    return true;
}

bool read_traffic(const std::string& key, const std::string& value, const bool cars, simulation::TrafficTuning& tuning,
                  ScenarioTraffic& scenario, std::optional<std::string>& speeds) {
    if (key == "scenario" || (key == "traffic" && cars)) {
        scenario = read_scenario(value);
    } else if (key == "traffic") {
        read_tuning(value, tuning);
    } else if (key == "speeds") {
        speeds = value;
    } else {
        return false;
    }
    return true;
}

} // namespace openrts::viewer
