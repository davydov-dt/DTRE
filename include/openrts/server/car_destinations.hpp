// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include <openrts/industry/destinations.hpp>
#include <openrts/net/snapshot.hpp>
#include <openrts/net/v2/messages.hpp>

// Where the cars of an openRTS server go to be loaded and unloaded
// (docs/cargo.md, "Destinations"; docs/server.md): the server chooses and
// keeps it for every car on its track, whoever drives it; the host and the
// dispatchers change it, the players are told it.
namespace openrts::simulation {
class Train;
}

namespace openrts::server {

// The cars of a train that go to one place.
struct CarsGoing {
    industry::Action action = industry::Action::none; // none: left out by hand
    std::string key, name, tracks, purpose;           // industry::Industry's
    std::uint32_t cars{};
    bool by_hand = false; // all of them
    [[nodiscard]] bool operator==(const CarsGoing&) const = default;
};

// A place cars of a train may be sent to by hand.
struct PlaceForCars {
    std::uint32_t number{}; // its number on the route, from 1: the console's name for it
    industry::Action action = industry::Action::none;
    std::string key, name, tracks, purpose;
    industry::Fit fit = industry::Fit::sure; // the best of the cars'
    double distance{};                       // m along the track from the nearest of them; 0 not known
    std::uint32_t cars{};                    // how many of them it suits
    std::uint32_t going{};                   // the other trains' cars going there
};

// A place of the route, whatever cars there are.
struct RoutePlace {
    std::uint32_t number{};
    std::string key, name, tracks, purpose;
    bool loads = false, unloads = false;
    bool exit = false;     // a way off the map (industry::Exit)
    std::uint32_t going{}; // the cars going there
};

class CarDestinations {
public:
    explicit CarDestinations(std::shared_ptr<const industry::RouteIndustries> route);

    // A train as the server has it. `cargo`: its cars' loads, the bodies of
    // car_cargo (0x461C) by train, car.
    struct Train {
        std::uint32_t id{};
        const std::vector<net::TrainCar>* cars = nullptr;
        const std::vector<net::Bytes>* cargo = nullptr;
        const simulation::Train* run = nullptr;
    };
    // Every train there is: those new, coupled, cut or with another cargo
    // since the last look get their cars' destinations; the cars gone are
    // forgotten. A train not on the track yet waits for its place.
    void look(std::span<const Train> trains);
    // The works at the places (industry::with_works): every car looked at again.
    void set_works(const std::vector<industry::Works>& works);
    // The ways off the map (industry::Destinations::set_exits): the places
    // told to the players anew.
    void set_exits(const simulation::TrackNetwork& network, const std::vector<industry::Exit>& exits,
                   const std::optional<std::pair<std::string, std::string>>& renamed);
    void set_random(industry::Random random) { cars_.set_random(std::move(random)); }
    // Whether the places changed since the last call: whole() is to be sent.
    [[nodiscard]] bool take_places_changed() noexcept { return std::exchange(places_changed_, false); }

    // For the players' openRTS: all of it, and what changed since the last
    // call (nullopt: nothing).
    [[nodiscard]] net::v2::CarDestinations whole() const;
    [[nodiscard]] std::optional<net::v2::CarDestinations> changes();

    [[nodiscard]] std::vector<CarsGoing> going(const Train& train, std::optional<std::uint32_t> one = {}) const;
    // The places for a car of the train (its index), or for any of them.
    [[nodiscard]] std::vector<PlaceForCars> places(const Train& train, std::optional<std::uint32_t> car = {}) const;
    [[nodiscard]] std::vector<RoutePlace> route_places() const;
    // By hand, one car or all of the train's: to a place (the cars it can
    // work so), nowhere, or back to the server's choice. How many it was
    // done to.
    std::uint32_t send(const Train& train, std::optional<std::uint32_t> car, const std::string& key, industry::Action action);
    std::uint32_t leave_out(const Train& train, std::optional<std::uint32_t> car);
    std::uint32_t give_back(const Train& train, std::optional<std::uint32_t> car);

    // For the placements (industry::destination_line), by a car's lasting
    // number.
    [[nodiscard]] std::string line_of(std::uint64_t car) const;
    void restore(std::uint64_t car, const std::string& line);

    [[nodiscard]] const industry::Destinations& cars() const noexcept { return cars_; }

private:
    struct Loaded; // a train's cars with their cargo made of the records
    [[nodiscard]] Loaded loaded(const Train& train) const;
    [[nodiscard]] net::v2::CarDestination told(std::uint64_t car) const;

    industry::Destinations cars_;
    bool places_changed_ = false;
    std::map<std::uint32_t, std::uint64_t> looked_; // by train: its cars and cargo as last looked at
};

} // namespace openrts::server
