// A traffic train's lines of a saved game (viewer/src/saved_traffic): the
// speeds set by hand, the scenario's fields and speeds come back as they
// were; a game saved up to 0.78.0, with both under "traffic=", too.
#include <iostream>
#include <optional>
#include <string>

#include "../viewer/src/saved_traffic.hpp"

namespace {

int failures = 0;

void check(const bool condition, const std::string& what) {
    if (!condition) {
        ++failures;
        std::cerr << "FAILED: " << what << '\n';
    }
}

using namespace openrts::viewer;
using openrts::simulation::TrafficSettings;
using openrts::simulation::TrafficTuning;

struct Read {
    TrafficTuning tuning;
    ScenarioTraffic scenario;
    std::optional<std::string> speeds;
    bool cars = false;
    bool line(const std::string& key, const std::string& value) {
        if (key == "car") {
            cars = true;
            return true;
        }
        return read_traffic(key, value, cars, tuning, scenario, speeds);
    }
};

} // namespace

int main() {
    TrafficTuning tuning;
    tuning.max_speed = 16.6666679f;
    tuning.acceleration = 0.3f;
    tuning.deceleration = 0.4f;
    tuning.stop_at_platforms = true;
    tuning.platform_wait = 45.0f;
    tuning.couple = true;
    ScenarioTraffic scenario;
    scenario.traffic = true;
    scenario.remove_at_end = false;
    scenario.force_removal = true;
    scenario.remove_time = 18900;
    scenario.wait_here = 1234.5678901234;
    scenario.wait_left = 12.5f;

    // As saved now.
    Read now;
    check(now.line("traffic", tuning_line(tuning)) && now.line("car", "") && now.line("scenario", scenario_line(scenario)), "the lines are known");
    check(now.tuning.max_speed == tuning.max_speed && now.tuning.acceleration == tuning.acceleration && now.tuning.deceleration == tuning.deceleration
              && now.tuning.stop_at_platforms && now.tuning.platform_wait == 45.0f && now.tuning.couple,
          "the speeds set by hand come back");
    check(now.scenario.traffic && !now.scenario.remove_at_end && now.scenario.force_removal && now.scenario.remove_time == 18900
              && now.scenario.wait_here == scenario.wait_here && now.scenario.wait_left == 12.5f,
          "the scenario's fields come back");
    check(!now.line("route", "0 0") && !now.line("state", "x"), "other lines are left");

    // As saved up to 0.78.0: a scenario's train, nothing set by hand. Read as
    // speeds it ran at 1 m/s and was the scenario's no more.
    Read old;
    check(old.line("car", "") && old.line("traffic", "1 1 1 - 0 -1"), "the old line is known");
    check(old.tuning.empty(), "the old scenario line sets no speeds");
    check(old.scenario.traffic && old.scenario.remove_at_end && old.scenario.force_removal && !old.scenario.remove_time
              && old.scenario.wait_left == -1.0f,
          "the old scenario line is the scenario's");
    // And one with speeds set by hand: both lines there.
    Read both;
    check(both.line("traffic", tuning_line(tuning)) && both.line("car", "") && both.line("traffic", "0 1 0 - 0 -1"), "both old lines are known");
    check(both.tuning.max_speed == tuning.max_speed && both.tuning.platform_wait == 45.0f && !both.scenario.traffic, "both old lines are kept apart");

    // The scenario's speeds as they stand.
    TrafficSettings settings;
    settings.max_speed = 20.0f;
    settings.acceleration = 0.5f;
    settings.deceleration = 0.7f;
    settings.efficiency = 0.9f;
    settings.finish_speed = 3.0f;
    settings.ignore_signals = true;
    TrafficSettings back;
    back.route_limit = 33.0f;
    const auto curves = back.curve_limits.size();
    check(now.line("speeds", speeds_line(settings)) && now.speeds && read_speeds(*now.speeds, back), "the speeds are read");
    check(back.max_speed == 20.0f && back.acceleration == 0.5f && back.deceleration == 0.7f && back.efficiency == 0.9f && back.finish_speed == 3.0f
              && back.ignore_signals && !back.ignore_speed_limits,
          "the scenario's speeds come back");
    check(back.route_limit == 33.0f && back.curve_limits.size() == curves, "the route's limit and the curves' are left");
    TrafficSettings kept = settings;
    check(!read_speeds("20 0.5", kept) && kept.max_speed == 20.0f && kept.ignore_signals, "a line cut short changes nothing");

    if (failures == 0) std::cout << "saved traffic: all passed\n";
    return failures == 0 ? 0 : 1;
}
