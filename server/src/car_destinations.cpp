// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/server/car_destinations.hpp>

#include <algorithm>
#include <set>
#include <tuple>
#include <utility>

#include <openrts/net/play.hpp>
#include <openrts/net/world.hpp>
#include <openrts/simulation/cargo.hpp>
#include <openrts/simulation/train.hpp>

namespace openrts::server {

struct CarDestinations::Loaded {
    std::vector<simulation::CarCargo> cargo; // `cars` points into it
    std::vector<industry::Destinations::Car> cars;

    // Those asked for: one, or all.
    [[nodiscard]] std::span<const industry::Destinations::Car> asked(const std::optional<std::uint32_t> car) const {
        if (!car) return cars;
        if (*car >= cars.size()) return {};
        return std::span(cars).subspan(*car, 1);
    }
};

CarDestinations::CarDestinations(std::shared_ptr<const industry::RouteIndustries> route) : cars_(std::move(route)) {}

CarDestinations::Loaded CarDestinations::loaded(const Train& train) const {
    Loaded out;
    const auto count = train.cars->size();
    out.cargo.resize(count);
    out.cars.resize(count);
    std::vector<char> known(count, 1);
    for (std::size_t i = 0; i < count; ++i) {
        const auto& record = (*train.cars)[i];
        auto file = net::to_utf8(record.file);
        if (const auto slash = file.find_last_of("\\/"); slash != std::string::npos) file.erase(0, slash + 1);
        // Its loaded pair's load as the server's files have it: full here is
        // full at the player who loads it.
        const auto* definition = train.run && i < train.run->cars().size() ? train.run->cars()[i].definition : nullptr;
        const auto& types = cars_.route().descriptions;
        const std::array<float, 3> size{record.width, record.height, record.length};
        out.cargo[i] = definition ? simulation::CarCargo::of(types, file, *definition, size) : simulation::CarCargo(types.find(file), size);
    }
    for (const auto& body : *train.cargo) {
        net::WireReader r(body);
        const auto id = r.u32();
        const auto car = r.u32();
        if (!r.ok() || id != train.id || car >= count) continue;
        // One not openRTS's says nothing of what is on the car.
        auto loads = net::placement_loads(net::ByteView(body).subspan(8));
        known[car] = loads.has_value();
        if (loads) out.cargo[car].restore(std::move(*loads));
    }
    std::vector<simulation::TrackTraveller> centres;
    if (train.run && train.run->placed()) centres = train.run->car_centres();
    for (std::size_t i = 0; i < count; ++i) {
        out.cars[i].id = (*train.cars)[i].lasting;
        if (known[i]) out.cars[i].cargo = &out.cargo[i];
        const auto* definition = train.run && i < train.run->cars().size() ? train.run->cars()[i].definition : nullptr;
        out.cars[i].freight = definition && definition->kind == formats::WagonKind::freight && !definition->engine;
        if (i < centres.size()) out.cars[i].place = industry::TrackPlace{centres[i].node(), centres[i].offset()};
    }
    return out;
}

void CarDestinations::look(const std::span<const Train> trains) {
    // Many trains at once (a placement put, the server's start): the rest
    // at the next looks, the tick is not held for them.
    constexpr std::size_t at_once = 16;
    std::size_t done = 0;
    std::set<std::uint64_t> there;
    std::set<std::uint32_t> ids;
    for (const auto& train : trains) {
        ids.insert(train.id);
        std::uint64_t hash = 1469598103934665603ull;
        const auto mix = [&](const std::uint64_t value) { hash = (hash ^ value) * 1099511628211ull; };
        for (const auto& car : *train.cars) {
            there.insert(car.lasting);
            mix(car.lasting);
        }
        for (const auto& body : *train.cargo) {
            mix(body.size());
            for (const auto byte : body) mix(byte);
        }
        if (cars_.industries().empty() || !train.run || !train.run->placed()) continue;
        if (const auto it = looked_.find(train.id); it != looked_.end() && it->second == hash) continue;
        if (done == at_once) continue;
        ++done;
        looked_[train.id] = hash;
        const auto cars = loaded(train);
        cars_.look(cars.cars);
    }
    std::erase_if(looked_, [&](const auto& entry) { return !ids.contains(entry.first); });
    cars_.keep(there);
}

void CarDestinations::set_works(const std::vector<industry::Works>& works) {
    cars_.set_works(works);
    looked_.clear();
}

void CarDestinations::set_exits(const simulation::TrackNetwork& network, const std::vector<industry::Exit>& exits,
                                const std::optional<std::pair<std::string, std::string>>& renamed) {
    cars_.set_exits(network, exits, renamed);
    looked_.clear();
    places_changed_ = true;
}

net::v2::CarDestination CarDestinations::told(const std::uint64_t car) const {
    net::v2::CarDestination out{.car = static_cast<net::v2::CarId>(car)};
    const auto* destination = cars_.find(car);
    if (!destination) return out;
    out.by_hand = destination->by_hand;
    const auto place = destination->action == industry::Action::none ? std::nullopt : cars_.industries().find(destination->industry);
    if (!place) return out;
    out.action = static_cast<std::uint8_t>(destination->action);
    out.place = static_cast<std::uint32_t>(*place + 1);
    return out;
}

net::v2::CarDestinations CarDestinations::whole() const {
    net::v2::CarDestinations out{.whole = true};
    const auto& places = cars_.industries().all();
    for (std::size_t i = 0; i < places.size(); ++i)
        out.places.push_back({.id = static_cast<std::uint32_t>(i + 1), .name = places[i].name, .tracks = places[i].tracks, .purpose = places[i].purpose});
    for (const auto& [car, _] : cars_.all()) out.cars.push_back(told(car));
    return out;
}

std::optional<net::v2::CarDestinations> CarDestinations::changes() {
    const auto changed = cars_.take_changed();
    if (changed.empty()) return std::nullopt;
    net::v2::CarDestinations out;
    for (const auto car : changed) out.cars.push_back(told(car));
    return out;
}

std::vector<CarsGoing> CarDestinations::going(const Train& train, const std::optional<std::uint32_t> one) const {
    std::vector<CarsGoing> out;
    for (std::size_t i = 0; i < train.cars->size(); ++i) {
        if (one && *one != i) continue;
        const auto* to = cars_.find((*train.cars)[i].lasting);
        if (!to) continue;
        const auto it = std::find_if(out.begin(), out.end(), [&](const CarsGoing& g) { return g.action == to->action && g.key == to->industry; });
        if (it != out.end()) {
            ++it->cars;
            it->by_hand = it->by_hand && to->by_hand;
            continue;
        }
        CarsGoing row{.action = to->action, .key = to->industry, .cars = 1, .by_hand = to->by_hand};
        if (const auto place = cars_.industries().find(to->industry)) {
            const auto& it2 = cars_.industries().all()[*place];
            row.name = it2.name;
            row.tracks = it2.tracks;
            row.purpose = it2.purpose;
        }
        out.push_back(std::move(row));
    }
    return out;
}

std::vector<PlaceForCars> CarDestinations::places(const Train& train, const std::optional<std::uint32_t> car) const {
    const auto cars = loaded(train);
    const auto counts = cars_.assigned(cars.cars);
    std::map<std::pair<std::size_t, industry::Action>, PlaceForCars> found;
    for (const auto& one : cars.asked(car)) {
        for (const auto& s : cars_.choices(one)) {
            const auto& place = cars_.industries().all()[s.industry];
            auto [it, fresh] = found.try_emplace({s.industry, s.action},
                                                 PlaceForCars{.number = static_cast<std::uint32_t>(s.industry + 1), .action = s.action, .key = place.key, .name = place.name, .tracks = place.tracks,
                                                              .purpose = place.purpose, .fit = s.fit, .distance = s.distance, .going = counts[s.industry]});
            auto& p = it->second;
            ++p.cars;
            p.fit = (std::min)(p.fit, s.fit);
            p.distance = (std::min)(p.distance, s.distance);
        }
    }
    std::vector<PlaceForCars> out;
    for (auto& [_, place] : found) out.push_back(std::move(place));
    std::sort(out.begin(), out.end(), [](const PlaceForCars& a, const PlaceForCars& b) {
        return std::tie(a.fit, a.distance, a.key, a.action) < std::tie(b.fit, b.distance, b.key, b.action);
    });
    return out;
}

std::vector<RoutePlace> CarDestinations::route_places() const {
    std::vector<RoutePlace> out;
    const auto counts = cars_.assigned();
    const auto& places = cars_.industries().all();
    for (std::size_t i = 0; i < places.size(); ++i)
        out.push_back({.number = static_cast<std::uint32_t>(i + 1), .key = places[i].key, .name = places[i].name, .tracks = places[i].tracks,
                       .purpose = places[i].purpose, .loads = places[i].loads, .unloads = places[i].unloads, .exit = places[i].exit, .going = counts[i]});
    return out;
}

std::uint32_t CarDestinations::send(const Train& train, const std::optional<std::uint32_t> car, const std::string& key, const industry::Action action) {
    const auto place = cars_.industries().find(key);
    if (!place) return 0;
    const auto cars = loaded(train);
    std::uint32_t done = 0;
    for (const auto& one : cars.asked(car)) done += cars_.send(one, *place, action) ? 1u : 0u;
    return done;
}

std::uint32_t CarDestinations::leave_out(const Train& train, const std::optional<std::uint32_t> car) {
    const auto cars = loaded(train);
    std::uint32_t done = 0;
    for (const auto& one : cars.asked(car)) done += cars_.leave_out(one) ? 1u : 0u;
    return done;
}

std::uint32_t CarDestinations::give_back(const Train& train, const std::optional<std::uint32_t> car) {
    const auto cars = loaded(train);
    std::uint32_t done = 0;
    for (const auto& one : cars.asked(car)) {
        if (one.id == 0 || !(one.freight || (one.cargo && one.cargo->loadable()))) continue;
        cars_.give_back(one.id);
        ++done;
    }
    cars_.look(cars.cars);
    return done;
}

std::string CarDestinations::line_of(const std::uint64_t car) const {
    return cars_.line(car);
}

void CarDestinations::restore(const std::uint64_t car, const std::string& line) {
    if (auto destination = industry::destination_from(line)) cars_.restore(car, std::move(*destination));
}

} // namespace openrts::server
