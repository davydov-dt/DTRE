// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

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
                                            const CarState& car, const Assigned assigned, const Random& random) {
    const auto& now = car.now;
    const auto changed = [&](Destination to) { return to == now ? std::nullopt : std::optional(std::move(to)); };
    if (!car.cargo && now.by_hand) return std::nullopt;
    const bool known = car.cargo && car.cargo->loadable();
    if (!car.cargo || (!known && !car.freight) || industries.empty()) return changed({});
    if (now.by_hand && now.action == Action::none) return std::nullopt;
    const auto here = now.action == Action::none ? std::nullopt : industries.find(now.industry);
    const bool loaded = !car.cargo->empty();
    // On its way off the map: by hand to the end, else while its cargo is as it was.
    if (now.action == Action::leave && here && (now.by_hand || now.loaded == loaded)) return std::nullopt;
    const auto off_the_map = [&](const std::size_t exit) {
        return Destination{.action = Action::leave, .industry = industries.all()[exit].key, .loaded = loaded};
    };
    const auto exits = industries.suitable({}, Action::leave, car.place); // the nearest first
    if (!known) return changed(exits.empty() ? Destination{} : off_the_map(exits.front().industry));
    const auto action = next_action(*car.cargo, kinds, now.action);
    const auto spec = car_spec(*car.cargo, kinds, objects);
    // (A works may have come to its place, that takes no such cargo.)
    const bool still = !here || now.by_hand || !industries.all()[*here].at_works || industries.suits(*here, spec, action);
    if (action == now.action && still && (here || now.industry.empty())) return std::nullopt;
    const bool worked = now.action != Action::none && action != now.action;
    bool only_back = false; // the place that has just worked it would take it back
    const auto not_there = [&](const std::size_t i) {
        if (!worked) return false;
        const auto d = car.place ? industries.distance(i, *car.place) : std::nullopt;
        if (!(here && *here == i) && !(d && *d <= standing_reach)) return false;
        only_back = true;
        return true;
    };
    if (random && worked) {
        auto any = industries.suitable(spec, action, car.place);
        std::erase_if(any, [&](const Suitable& s) { return s.fit == Fit::other || not_there(s.industry); });
        // With no way off the map a car is loaded with what some place unloads.
        if (exits.empty() && std::any_of(any.begin(), any.end(), [](const Suitable& s) { return s.onward; }))
            std::erase_if(any, [](const Suitable& s) { return !s.onward; });
        any.insert(any.end(), exits.begin(), exits.end());
        if (!any.empty()) {
            const auto& one = any[random(any.size()) % any.size()];
            if (one.action == Action::leave) return changed(off_the_map(one.industry));
            return changed({.action = action, .industry = industries.all()[one.industry].key});
        }
    }
    const auto to = choose(industries, spec, action, car.place, assigned, not_there);
    if (!to && !exits.empty()) return changed(off_the_map(exits.front().industry));
    if (!to) return changed(only_back && action == Action::unload ? Destination{.action = action} : Destination{});
    return changed({.action = action, .industry = industries.all()[to->industry].key});
}

} // namespace openrts::industry
