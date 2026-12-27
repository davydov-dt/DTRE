#pragma once

// The destinations of a world's cars (docs/cargo.md, "Destinations"), by the
// car's own number: the server's, the single player's. They are looked at
// when a train appears and when a car's cargo changes; between that they
// stay, whatever trains the cars go to.

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string_view>
#include <vector>

#include <openrts/industry/destination.hpp>
#include <openrts/industry/load.hpp>

namespace openrts::industry {

class Destinations {
public:
    struct Car {
        std::uint64_t id{}; // 0: not one of the world's, left out
        const simulation::CarCargo* cargo = nullptr;
        std::optional<TrackPlace> place;
    };

    explicit Destinations(std::shared_ptr<const RouteIndustries> route) : route_(std::move(route)), going_(route_->industries.all().size(), 0u) {}

    [[nodiscard]] const RouteIndustries& route() const noexcept { return *route_; }
    [[nodiscard]] const Industries& industries() const noexcept { return route_->industries; }
    // The car's; nullptr: it goes nowhere.
    [[nodiscard]] const Destination* find(std::uint64_t car) const;
    // As it is saved (destination_line); empty: nothing to keep.
    [[nodiscard]] std::string line(std::uint64_t car) const;
    // The cars going to each industry, without those of `without`.
    [[nodiscard]] std::vector<std::uint32_t> assigned(std::span<const Car> without = {}) const;

    // The cars of one train, when it appeared or a cargo on it changed: each
    // keeps its destination while its work is not done, else gets the next.
    void look(std::span<const Car> train);
    // As it was saved. One this route has no place for: left out, the next
    // look() chooses anew.
    void restore(std::uint64_t car, Destination destination);

    // By hand: every place that can work the car now, named for its cargo or
    // not, the best first (what is left to fill, then what to unload).
    [[nodiscard]] std::vector<Suitable> choices(const Car& car) const;
    // The car sent to a place (its index); false: it cannot work the car so.
    bool send(const Car& car, std::size_t industry, Action action);
    // None by hand: it stays so until given back.
    bool leave_out(const Car& car);
    // The choice given back to openRTS: made by the next look().
    void give_back(std::uint64_t car);

    // The cars the world still has; the others forgotten.
    void keep(const std::set<std::uint64_t>& cars);
    // The cars changed since the last call (forgotten ones not).
    [[nodiscard]] std::vector<std::uint64_t> take_changed();
    [[nodiscard]] const std::map<std::uint64_t, Destination>& all() const noexcept { return cars_; }

private:
    void put(std::uint64_t car, Destination destination);
    void count(const Destination& destination, bool more);

    std::shared_ptr<const RouteIndustries> route_;
    std::map<std::uint64_t, Destination> cars_; // none by openRTS's choice: not kept
    std::vector<std::uint32_t> going_;          // the cars going to each industry
    std::set<std::uint64_t> changed_;
};

// A destination as the saves and placements write it: "load auto <key>",
// "unload hand <key>", "none hand", "unload nowhere" (no place but the one
// that has just loaded it); nullopt: not one.
[[nodiscard]] std::string destination_line(const Destination& destination);
[[nodiscard]] std::optional<Destination> destination_from(std::string_view line);

} // namespace openrts::industry
