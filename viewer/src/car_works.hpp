// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Where the cars go to be loaded and unloaded, in the game (docs/cargo.md,
// "Destinations"): the single player's chosen here (industry::Destinations),
// a network game's as its server tells them (net_session.cpp). By the cars'
// ids in the simulation.

#include <cstdint>
#include <future>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <openrts/core/vfs.hpp>
#include <openrts/industry/destinations.hpp>

namespace openrts::viewer {

class CarWorks {
public:
    // One car's, as the player is shown it.
    struct Work {
        int action{};         // industry::Action's number: 1 to be loaded, 2 to be unloaded; 0: left out by hand
        bool by_hand = false; // the host's or a dispatcher's choice
        std::string name, tracks, purpose;
        [[nodiscard]] bool operator==(const Work&) const = default;
    };
    [[nodiscard]] std::optional<Work> work(std::uint64_t car) const;

    // --- Single player
    // The route's industries made aside of its pickups (SignalView's walk
    // over the world files); `network` must stay until this object goes.
    // A route without pickups: none, the cars go nowhere.
    void load(std::shared_ptr<const core::Vfs> vfs, core::VirtualPath route, const simulation::TrackNetwork& network,
              std::shared_ptr<const formats::RouteDatabase> database, std::vector<assets::RoutePickup> pickups);
    // Made already (load's, a test's).
    void take(std::shared_ptr<const industry::RouteIndustries> route);
    // They are here, and the route has some.
    [[nodiscard]] bool chooses() const noexcept { return own_ != nullptr; }
    // The route's industries, once, when they are made (WorksView::set_up).
    [[nodiscard]] std::shared_ptr<const industry::RouteIndustries> take_industries() noexcept { return std::exchange(made_, nullptr); }
    // The works at them (single player's): the cars are looked over again.
    void set_works(const std::vector<industry::Works>& works);
    struct Train {
        std::uint64_t id{};
        std::vector<industry::Destinations::Car> cars;
    };
    // Every train on the track, looked over once a second: those new or with
    // another cargo are given their destinations, a few a frame.
    [[nodiscard]] bool due(float elapsed);
    void look(std::vector<Train> trains);
    // Kept in a saved game, a placement: by the car, whether they are read yet
    // or not (industry::destination_line; "" none).
    [[nodiscard]] std::string line(std::uint64_t car) const;
    void restore(std::uint64_t car, const std::string& line);
    // By hand.
    struct Choice {
        std::size_t place{}; // for send()
        Work work;
        double distance{}; // m along the track
        bool other_cargo = false;
    };
    [[nodiscard]] std::vector<Choice> choices(const industry::Destinations::Car& car) const;
    bool send(const industry::Destinations::Car& car, const Choice& choice);
    bool leave_out(const industry::Destinations::Car& car);
    void choose_again(std::uint64_t car); // openRTS's choice, at the next look

    // --- A network game: the server's.
    void tell(std::map<std::uint64_t, Work> told) { told_ = std::move(told); }

private:
    void take_loaded();

    std::future<std::shared_ptr<const industry::RouteIndustries>> loading_;
    std::unique_ptr<industry::Destinations> own_;
    std::shared_ptr<const industry::RouteIndustries> made_;
    std::map<std::uint64_t, std::string> kept_; // restore()'s before the industries are read
    float since_look_ = 1.0f;
    std::map<std::uint64_t, std::uint64_t> looked_; // by train: its cars and their cargo as last looked at
    std::map<std::uint64_t, Work> told_;
};

} // namespace openrts::viewer
