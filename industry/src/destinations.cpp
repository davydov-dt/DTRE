// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/industry/destinations.hpp>

#include <algorithm>
#include <utility>

#include <openrts/simulation/cargo.hpp>

namespace openrts::industry {

const Destination* Destinations::find(const std::uint64_t car) const {
    const auto it = cars_.find(car);
    return it == cars_.end() || (it->second.action != Action::none && it->second.industry.empty()) ? nullptr : &it->second;
}

std::string Destinations::line(const std::uint64_t car) const {
    const auto it = cars_.find(car);
    return it == cars_.end() ? std::string() : destination_line(it->second);
}

std::vector<std::uint32_t> Destinations::assigned(const std::span<const Car> without) const {
    auto out = going_;
    for (const auto& car : without) {
        const auto* to = find(car.id);
        if (!to || to->action == Action::none) continue;
        if (const auto place = industries().find(to->industry)) --out[*place];
    }
    return out;
}

void Destinations::count(const Destination& destination, const bool more) {
    if (destination.action == Action::none) return;
    const auto place = industries().find(destination.industry);
    if (!place) return;
    if (more) ++going_[*place];
    else --going_[*place];
}

void Destinations::put(const std::uint64_t car, Destination destination) {
    const auto it = cars_.find(car);
    if (it == cars_.end() ? destination == Destination{} : it->second == destination) return;
    if (it != cars_.end()) count(it->second, false);
    count(destination, true);
    if (destination == Destination{}) cars_.erase(it);
    else cars_.insert_or_assign(car, std::move(destination));
    changed_.insert(car);
}

void Destinations::look(const std::span<const Car> train) {
    if (industries().empty()) return;
    const auto counts = assigned(train);
    for (const auto& car : train) {
        if (car.id == 0) continue;
        const auto now = cars_.find(car.id);
        if (auto next = next_destination(industries(), route_->kinds, route_->objects,
                                         {.cargo = car.cargo, .place = car.place, .now = now != cars_.end() ? now->second : Destination{}, .freight = car.freight}, counts, random_))
            put(car.id, std::move(*next));
    }
}

void Destinations::set_exits(const simulation::TrackNetwork& network, const std::vector<Exit>& exits, const std::optional<std::pair<std::string, std::string>>& renamed) {
    auto route = std::make_shared<RouteIndustries>(*route_);
    route->industries.set_exits(network, exits);
    route_ = std::move(route);
    if (renamed) {
        for (auto& [car, to] : cars_)
            if (to.action == Action::leave && to.industry == renamed->first) to.industry = renamed->second;
    }
    going_.assign(industries().all().size(), 0u);
    for (const auto& [_, to] : cars_) count(to, true);
}

void Destinations::restore(const std::uint64_t car, Destination destination) {
    if (car == 0) return;
    const bool nowhere = destination.action != Action::none && destination.industry.empty();
    if (destination.action == Action::none ? !destination.by_hand : !nowhere && !industries().find(destination.industry)) return;
    if (destination.action == Action::none) destination.industry.clear();
    put(car, std::move(destination));
}

std::vector<Suitable> Destinations::choices(const Car& car) const {
    std::vector<Suitable> out;
    const bool known = car.cargo && car.cargo->loadable();
    const auto exits = known || car.freight ? industries().suitable({}, Action::leave, car.place) : std::vector<Suitable>{};
    if (!known) return exits;
    const auto spec = car_spec(*car.cargo, route_->kinds, route_->objects);
    // Asked with that work under way: one part loaded may still be filled up.
    for (const auto action : {Action::load, Action::unload}) {
        if (next_action(*car.cargo, route_->kinds, action) != action) continue;
        const auto some = industries().suitable(spec, action, car.place);
        out.insert(out.end(), some.begin(), some.end());
    }
    out.insert(out.end(), exits.begin(), exits.end());
    return out;
}

bool Destinations::send(const Car& car, const std::size_t industry, const Action action) {
    if (car.id == 0 || action == Action::none || industry >= industries().all().size()) return false;
    if (action == Action::leave) {
        if (!industries().all()[industry].exit || !(car.freight || (car.cargo && car.cargo->loadable()))) return false;
        put(car.id, {.action = action, .industry = industries().all()[industry].key, .by_hand = true, .loaded = car.cargo && !car.cargo->empty()});
        return true;
    }
    if (!car.cargo) return false;
    if (next_action(*car.cargo, route_->kinds, action) != action) return false;
    if (!industries().suits(industry, car_spec(*car.cargo, route_->kinds, route_->objects), action)) return false;
    put(car.id, {.action = action, .industry = industries().all()[industry].key, .by_hand = true});
    return true;
}

bool Destinations::leave_out(const Car& car) {
    if (car.id == 0 || !(car.freight || (car.cargo && car.cargo->loadable()))) return false;
    put(car.id, {.by_hand = true});
    return true;
}

void Destinations::give_back(const std::uint64_t car) { put(car, {}); }

void Destinations::keep(const std::set<std::uint64_t>& cars) {
    std::erase_if(cars_, [&](const auto& entry) {
        if (cars.contains(entry.first)) return false;
        count(entry.second, false);
        return true;
    });
    std::erase_if(changed_, [&](const std::uint64_t car) { return !cars.contains(car); });
}

std::vector<std::uint64_t> Destinations::take_changed() {
    std::vector<std::uint64_t> out(changed_.begin(), changed_.end());
    changed_.clear();
    return out;
}

std::string destination_line(const Destination& destination) {
    std::string out = destination.action == Action::load    ? "load"
                      : destination.action == Action::unload ? "unload"
                      : destination.action == Action::leave  ? destination.loaded ? "leave-loaded" : "leave"
                                                             : "none";
    if (destination.action != Action::none && destination.industry.empty()) return out + " nowhere";
    out += destination.by_hand ? " hand" : " auto";
    if (destination.action != Action::none) out += " " + destination.industry;
    return out;
}

std::optional<Destination> destination_from(const std::string_view line) {
    const auto first = line.find(' ');
    if (first == std::string_view::npos) return std::nullopt;
    const auto what = line.substr(0, first);
    auto rest = line.substr(first + 1);
    const auto second = rest.find(' ');
    const auto who = rest.substr(0, second);
    const auto key = second == std::string_view::npos ? std::string_view{} : rest.substr(second + 1);
    Destination out;
    if (what == "load") out.action = Action::load;
    else if (what == "unload") out.action = Action::unload;
    else if (what == "leave" || what == "leave-loaded") {
        out.action = Action::leave;
        out.loaded = what != "leave";
    }
    else if (what != "none") return std::nullopt;
    if (who == "nowhere") return out.action == Action::unload && key.empty() ? std::optional(out) : std::nullopt;
    if (who == "hand") out.by_hand = true;
    else if (who != "auto") return std::nullopt;
    if (out.action != Action::none) {
        if (key.empty()) return std::nullopt;
        out.industry = std::string(key);
    }
    return out;
}

} // namespace openrts::industry
