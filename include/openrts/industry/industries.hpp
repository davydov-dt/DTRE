// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// A route's industries (docs/cargo.md, "Destinations"): the pickups by the
// tracks they serve. One industry is a station's tracks of one purpose near
// each other («Березовский п.12–14 (склад)») with every pickup that reaches
// them; what it does with cars comes from its pickups' types and, where
// these leave it open, from its tracks' labels. Nothing of stocks or output
// here, only where a car can be worked: those are the works' (works.hpp).
//
// For whoever makes trains for it (the traffic's freight trains later): the
// industries (all), what each gives and takes, which car it suits (suits)
// and which industries suit a car (suitable).

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <openrts/formats/cargo.hpp>
#include <openrts/industry/labels.hpp>
#include <openrts/simulation/track_network.hpp>

namespace openrts::simulation {
class CarCargo;
}

namespace openrts::industry {

// leave: off the map, by an exit (Exit).
enum class Action : std::uint8_t { none = 0, load = 1, unload = 2, leave = 3 };

// A place on the track: a vector node and the way along it, m.
struct TrackPlace {
    std::uint32_t node{};
    double offset{};
};

// A pickup with the track it reaches.
struct PlacedPickup {
    formats::PickupDescription description;
    std::int32_t tile_x{}, tile_z{}; // its world file and UiD: what it is told apart by
    std::uint32_t uid{};
    struct Foot {
        TrackPlace at;
        double distance{}; // m from its point
        double x{}, z{};   // the track there, m from the route's origin
    };
    std::vector<Foot> feet; // none: it stands far from any track
};

// A siding's or a platform's label with its stretch of track.
struct LabelledTrack {
    std::string text;
    bool platform = false;
    std::string station; // a platform's
    struct Span {
        std::uint32_t node{};
        double from{}, to{};
    };
    std::vector<Span> spans;
};

// A way off the map (docs/cargo.md, "Off the map"): the places its trains
// leave at, one a track.
struct Exit {
    std::string key;  // lasting, no industry's
    std::string name; // «Новороссийск»
    std::vector<TrackPlace> spots;
};

struct Industry {
    std::string key;     // lasting: the first of its labels (saves and the network name it so)
    std::string name;    // «Краснодар-2»
    std::string tracks;  // «18», «1–4», «10, 10А»; empty: no number
    std::string purpose; // «выгр. зерна», as its label says; empty: none
    std::uint16_t type{}; // its (first) pickup's PickupType
    // Its label says it works cars. Else a pickup by a plain track or by
    // none: taken only when no such industry suits.
    bool sure = false;
    bool exit = false; // no industry: a way off the map, any car's (Industries::set_exits)
    bool loads = false;
    bool unloads = false;
    std::vector<std::uint16_t> gives; // the bulk and liquid kinds it pours
    std::uint32_t gives_loading{};    // the loading types its cranes put on
    std::uint32_t gives_all_loading{}; // those and its kinds': what a car needs one of
    std::uint32_t takes_loading{};    // the loading types it takes off
    // Of what it loads, the loading types that another place of the route
    // takes off again: Kuban's sand is loaded at three places, unloaded at none.
    std::uint32_t onward{};
    // The cargo it is named for unloading: kinds, loading types, cargo
    // objects (ids, lower case). None: any of takes_loading.
    // `names_unknown`: a cargo the game does not know («выгр. глины» with no
    // clay among the kinds): any too, but the least sure.
    bool names_unknown = false;
    std::vector<std::uint16_t> takes;
    // Its trestles' own word (simulation::Pickup::takes), all of them
    // limited: no other poured kind is taken off here, by hand neither, and
    // `takes` has these whatever the label calls them.
    std::vector<std::uint16_t> takes_only;
    // And the kinds its cargo is only on this route (Fit::unsure): peat has
    // no kind of its own, its loader pours ore, so «выгр. торфа» takes ore.
    std::vector<std::uint16_t> takes_as_loaded;
    std::uint32_t takes_named{};
    std::vector<std::string> takes_objects;
    // Worked by a works (works.hpp): nothing that is none of its cargoes is
    // loaded or taken off here, and what it says goes before the label.
    struct AtWorks {
        struct Side {
            std::vector<std::uint16_t> kinds; // both by code or id
            std::vector<std::string> objects;
            std::uint32_t loads{}; // the loading types of those this place loads
        };
        Side raw, products;
        std::uint32_t cranes{}; // what its cranes take off, whatever the label says they do
    };
    std::optional<AtWorks> at_works;
    std::vector<TrackPlace> spots;    // where its pickups meet its tracks
    std::vector<std::size_t> pickups; // of those given

    [[nodiscard]] bool names_bulk() const noexcept { return !takes.empty() || !takes_as_loaded.empty(); }
    [[nodiscard]] bool names_objects() const noexcept { return takes_named != 0 || !takes_objects.empty(); }
};

// A car as the choice sees it.
struct CarSpec {
    std::uint32_t loading{}; // its loading types; 0: it carries nothing
    struct Load {
        std::uint16_t kind{};  // bulk
        std::string object;    // or a cargo object's id, lower case
        std::uint32_t loading{};
        // The loaded file's own cargo nobody has named: any place that
        // unloads such a car takes it.
        bool unnamed = false;
    };
    std::vector<Load> loads;
};
[[nodiscard]] CarSpec car_spec(const simulation::CarCargo& cargo, const formats::CargoKinds& kinds, const std::vector<formats::CargoObject>& objects);

// How well an industry suits a car, the best first.
enum class Fit : std::uint8_t {
    sure,   // its label says it works such cargo, or any
    unsure, // Industry::sure is false, names_unknown or takes_as_loaded
    other,  // its pickups could, but it is named for another cargo (a works': its product brought back, its raw material taken away): by hand only
};

struct Suitable {
    std::size_t industry{};
    Action action = Action::none;
    Fit fit = Fit::sure;
    double distance{}; // m along the track; 0 when the car's place was not given
    bool onward = true; // to be loaded there: what it is loaded with is unloaded somewhere (Industry::onward)
};

class Industries {
public:
    Industries() = default;
    Industries(const simulation::TrackNetwork& network, std::vector<PlacedPickup> pickups, const std::vector<LabelledTrack>& tracks,
               const formats::CargoKinds& kinds, const std::vector<formats::CargoObject>& objects);

    // By key; then the exits, as they were given.
    [[nodiscard]] const std::vector<Industry>& all() const noexcept { return industries_; }
    [[nodiscard]] bool empty() const noexcept { return industries_.empty(); }
    [[nodiscard]] const std::vector<PlacedPickup>& pickups() const noexcept { return pickups_; }
    [[nodiscard]] std::optional<std::size_t> find(std::string_view key) const;
    // The ways off the map, those before them gone.
    void set_exits(const simulation::TrackNetwork& network, const std::vector<Exit>& exits);
    void set_at_works(std::size_t industry, std::optional<Industry::AtWorks> at) { industries_[industry].at_works = std::move(at); }

    // m along the track from a place to the nearest of an industry's spots,
    // whatever way the switches lie (a train backs up where it must);
    // nullopt: no track leads there.
    [[nodiscard]] std::optional<double> distance(std::size_t industry, const TrackPlace& from) const;

    // Whether it can do that to the car, and how well.
    [[nodiscard]] std::optional<Fit> suits(std::size_t industry, const CarSpec& car, Action action) const;
    // Every industry that can, the best first: by fit, distance, key.
    [[nodiscard]] std::vector<Suitable> suitable(const CarSpec& car, Action action, const std::optional<TrackPlace>& from) const;

private:
    struct Edge {
        std::uint32_t a{}, b{}; // the joints at its ends
        double length = -1.0;   // -1: not a vector node
    };
    void build_joints(const simulation::TrackNetwork& network);
    [[nodiscard]] std::uint32_t taken_elsewhere(std::size_t industry, const formats::CargoKinds& kinds) const;
    [[nodiscard]] std::vector<float> distances(const std::vector<TrackPlace>& spots) const;

    std::vector<PlacedPickup> pickups_;
    std::vector<Industry> industries_;
    std::size_t exits_ = 0; // of those, the last
    std::vector<Edge> edges_; // by node
    std::size_t joints_ = 0;
    std::vector<std::vector<float>> from_joint_; // by industry, by joint: m, < 0 none
};

} // namespace openrts::industry
