// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "car_works.hpp"

#include <algorithm>
#include <chrono>
#include <iostream>
#include <set>
#include <utility>

#include <openrts/core/guarded_job.hpp>
#include <openrts/core/load_budget.hpp>
#include <openrts/formats/route_database.hpp>
#include <openrts/simulation/cargo.hpp>
#include <openrts/ui/text.hpp>

namespace openrts::viewer {

using ui::trf;

namespace {

CarWorks::Work work_at(const industry::Industries& industries, const std::size_t place, const industry::Action action, const bool by_hand) {
    const auto& it = industries.all()[place];
    return {.action = static_cast<int>(action), .by_hand = by_hand, .name = it.name, .tracks = it.tracks, .purpose = it.purpose};
}

// The car and what is on it: another number, another look.
void mix_car(std::uint64_t& hash, const industry::Destinations::Car& car) {
    const auto mix = [&](const std::uint64_t value) { hash = (hash ^ value) * 1099511628211ull; };
    mix(car.id);
    if (!car.cargo) return;
    for (const auto& load : car.cargo->loads()) {
        mix(load.cargo);
        mix(static_cast<std::uint64_t>(load.area) + 1);
        mix(static_cast<std::uint64_t>(load.mass * 10.0f));
        mix(static_cast<std::uint64_t>(load.count));
        for (const char c : load.object) mix(static_cast<unsigned char>(c));
    }
}

} // namespace

std::optional<CarWorks::Work> CarWorks::work(const std::uint64_t car) const {
    if (!own_) {
        const auto it = told_.find(car);
        return it == told_.end() ? std::nullopt : std::optional(it->second);
    }
    const auto* to = own_->find(car);
    if (!to) return std::nullopt;
    if (to->action == industry::Action::none) return Work{.by_hand = to->by_hand};
    const auto place = own_->industries().find(to->industry);
    return place ? std::optional(work_at(own_->industries(), *place, to->action, to->by_hand)) : std::nullopt;
}

void CarWorks::load(std::shared_ptr<const core::Vfs> vfs, core::VirtualPath route, const simulation::TrackNetwork& network,
                    std::shared_ptr<const formats::RouteDatabase> database, std::vector<assets::RoutePickup> pickups) {
    if (!vfs || !database || pickups.empty() || loading_.valid() || own_) {
        kept_.clear();
        return;
    }
    loading_ = std::async(std::launch::async, [vfs = std::move(vfs), route = std::move(route), &network, database = std::move(database),
                                               pickups = std::move(pickups)] {
        const core::LoadSlot load_slot; // the loading threads' budget
        // A throw: no industries, the cars go nowhere.
        return core::guarded_job(
            [&] {
                return industry::load_route_industries(*vfs, route, network, *database, pickups);
            },
            [](const std::string&) { return std::make_shared<const industry::RouteIndustries>(); });
    });
}

void CarWorks::take_loaded() {
    if (!loading_.valid() || loading_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
    take(loading_.get());
    if (own_) std::cout << trf("cargo: %zu places where cars are loaded and unloaded", own_->industries().all().size()) << std::endl;
}

void CarWorks::take(std::shared_ptr<const industry::RouteIndustries> route) {
    if (!route || route->industries.empty()) {
        kept_.clear();
        return;
    }
    made_ = route;
    own_ = std::make_unique<industry::Destinations>(std::move(route));
    for (const auto& [car, line] : std::exchange(kept_, {}))
        if (auto destination = industry::destination_from(line)) own_->restore(car, std::move(*destination));
}

void CarWorks::set_works(const std::vector<industry::Works>& works) {
    if (!own_) return;
    own_->set_works(works);
    looked_.clear();
    since_look_ = 1.0f;
}

bool CarWorks::due(const float elapsed) {
    take_loaded();
    if (!own_) return false;
    since_look_ += elapsed;
    if (since_look_ < 1.0f) return false;
    since_look_ = 0.0f;
    return true;
}

void CarWorks::look(std::vector<Train> trains) {
    if (!own_) return;
    // Many new trains at once (a start, a placement): the rest a second
    // later, no frame is held for them.
    constexpr std::size_t at_once = 8;
    std::size_t done = 0;
    std::set<std::uint64_t> there, ids;
    for (const auto& train : trains) {
        ids.insert(train.id);
        std::uint64_t hash = 1469598103934665603ull;
        for (const auto& car : train.cars) {
            there.insert(car.id);
            mix_car(hash, car);
        }
        const auto it = looked_.find(train.id);
        if ((it != looked_.end() && it->second == hash) || done == at_once) continue;
        ++done;
        looked_[train.id] = hash;
        own_->look(train.cars);
    }
    std::erase_if(looked_, [&](const auto& entry) { return !ids.contains(entry.first); });
    own_->keep(there);
    (void)own_->take_changed();
}

std::string CarWorks::line(const std::uint64_t car) const {
    if (own_) return own_->line(car);
    const auto it = kept_.find(car);
    return it == kept_.end() ? std::string() : it->second;
}

void CarWorks::restore(const std::uint64_t car, const std::string& line) {
    if (line.empty() || car == 0) return;
    if (!own_) kept_[car] = line;
    else if (auto destination = industry::destination_from(line)) own_->restore(car, std::move(*destination));
}

std::vector<CarWorks::Choice> CarWorks::choices(const industry::Destinations::Car& car) const {
    std::vector<Choice> out;
    if (!own_) return out;
    for (const auto& s : own_->choices(car))
        out.push_back({.place = s.industry, .work = work_at(own_->industries(), s.industry, s.action, true), .distance = s.distance,
                       .other_cargo = s.fit == industry::Fit::other});
    return out;
}

bool CarWorks::send(const industry::Destinations::Car& car, const Choice& choice) {
    return own_ && own_->send(car, choice.place, static_cast<industry::Action>(choice.work.action));
}

bool CarWorks::leave_out(const industry::Destinations::Car& car) { return own_ && own_->leave_out(car); }

void CarWorks::choose_again(const std::uint64_t car) {
    if (!own_) return;
    own_->give_back(car);
    looked_.clear();
    since_look_ = 1.0f;
}

} // namespace openrts::viewer
