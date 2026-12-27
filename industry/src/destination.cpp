#include <openrts/industry/destination.hpp>

#include <algorithm>

#include <openrts/simulation/cargo.hpp>

namespace openrts::industry {

namespace {

constexpr double standing_reach = 60.0; // m from a spot: the car stands at the place
constexpr float full_part = 0.01f;      // of its room: a car with less left is full

} // namespace

Action next_action(const simulation::CarCargo& cargo, const formats::CargoKinds& kinds, const Action now) {
    if (!cargo.loadable()) return Action::none;
    if (cargo.empty()) return Action::load;
    if (now != Action::load) return Action::unload;
    for (const auto& load : cargo.loads()) {
        if (!load.object.empty()) return Action::unload;
        const auto* kind = kinds.find(load.cargo);
        if (kind && cargo.space_for(*kind) > cargo.room() * full_part) return Action::load;
    }
    return Action::unload;
}

std::optional<Suitable> choose(const Industries& industries, const CarSpec& car, const Action action, const std::optional<TrackPlace>& from,
                               const Assigned assigned, const std::function<bool(std::size_t)>& skip) {
    const auto list = industries.suitable(car, action, from);
    const auto count = [&](const Suitable& s) { return s.industry < assigned.size() ? assigned[s.industry] : 0u; };
    for (const bool onward : {true, false}) {
        const Suitable* best = nullptr;
        double nearest = 0.0;
        for (const auto& s : list) { // the best fit first, the nearest first
            if (s.onward != onward || s.fit == Fit::other || (skip && skip(s.industry))) continue;
            if (!best) {
                best = &s;
                nearest = s.distance;
                continue;
            }
            if (s.fit != best->fit || s.distance > nearest + tie_distance) break;
            if (count(s) < count(*best)) best = &s;
        }
        if (best) return *best;
    }
    return std::nullopt;
}

std::optional<Destination> next_destination(const Industries& industries, const formats::CargoKinds& kinds, const std::vector<formats::CargoObject>& objects,
                                            const CarState& car, const Assigned assigned) {
    const auto& now = car.now;
    const auto changed = [&](Destination to) { return to == now ? std::nullopt : std::optional(std::move(to)); };
    if (!car.cargo && now.by_hand) return std::nullopt;
    if (!car.cargo || !car.cargo->loadable() || industries.empty()) return changed({});
    if (now.by_hand && now.action == Action::none) return std::nullopt;
    const auto action = next_action(*car.cargo, kinds, now.action);
    const auto here = now.action == Action::none ? std::nullopt : industries.find(now.industry);
    if (action == now.action && (here || now.industry.empty())) return std::nullopt;
    const bool worked = now.action != Action::none && action != now.action;
    const auto spec = car_spec(*car.cargo, kinds, objects);
    bool only_back = false; // the place that has just worked it would take it back
    const auto to = choose(industries, spec, action, car.place, assigned, [&](const std::size_t i) {
        if (!worked) return false;
        const auto d = car.place ? industries.distance(i, *car.place) : std::nullopt;
        if (!(here && *here == i) && !(d && *d <= standing_reach)) return false;
        only_back = true;
        return true;
    });
    if (!to) return changed(only_back && action == Action::unload ? Destination{.action = action} : Destination{});
    return changed({.action = action, .industry = industries.all()[to->industry].key});
}

} // namespace openrts::industry
