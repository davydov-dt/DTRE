// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// Copyright (C) 2026 Davydov (the level crossings)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Level crossings, in one of two modes (docs/world-objects.md, "Level
// crossings"). The default approach-section mode treats a crossing as a block
// section: a train entering the approach section holds it closed until its
// whole body has passed, as the real approach/removal sections do. The
// approach length is the real notice distance: the time a car needs to clear
// the crossing, the apparatus' reaction and a reserve, at the route's speed;
// a train that stopped after moving must not open the crossing. The RTS mode
// reproduces rts1.exe from the route's own LevelCrParameters and LevelCrTiming:
// distance / speed each step, so a stopped train opens the crossing unless it
// stands on it. A train that has never moved holds neither mode's approach
// section ahead of it, only the crossing under it.
//
// On a server whose interlocking runs the crossings (docs/world-objects.md)
// the states come from it (set_commands): the rule above is left for the
// crossings it does not run.
//
// The viewer renders the gates and lights from CrossingInfo; RoadTraffic
// stops cars at the crossing's stop line from it; the dispatchers' consoles
// show the state (signalling/crossing_watch.hpp). See docs/world-objects.md.

#include <cstdint>
#include <optional>
#include <span>
#include <unordered_map>
#include <vector>

#include <openrts/formats/route_world.hpp>
#include <openrts/simulation/track_network.hpp>

namespace openrts::simulation {

class SpeedLimits;
class Train;

// The crossing logic: openRTS's own approach sections, or RTS's own
// distance / speed from the route's LevelCrParameters and LevelCrTiming.
enum class CrossingMode : std::uint8_t { approach = 0, rts = 1 };

struct CrossingSettings {
    CrossingMode mode = CrossingMode::approach;
    // The minimum notice time of a guarded crossing (АПС): 40 s, 50 s with
    // the attendant's warning signalling. openRTS uses the guarded value.
    double min_notice = 40.0;
    // The barriers start lowering this long after the lights and the bell:
    // openRTS's 14 s, not RTS's. TsSh-530-11 (9.4) requires measuring the
    // interval from the lights to the barrier; it sets no value, so the
    // crossing's project does.
    double warning_delay = 14.0;
    // t_notice = 0.72 * crossing length + this: 35 s for a crossing the
    // barriers do not fully cover, 45 s for one they do.
    double notice_base = 45.0;
    // A train leaving the approach section opens the crossing after this
    // release delay: openRTS's 8 s, the short-loss-of-shunt protection
    // TsSh-530-11 (9.4) has checked. The project sets the real value.
    double release_delay = 8.0;
    double min_approach = 50.0;
    double max_approach = 3000.0;
    // Without a route speed: 30 m/s (108 km/h).
    double fallback_speed = 30.0;
    // A train heads another way (or, one that has not moved yet, any way at
    // all) once it has gone this far that way. Stopping, its front is thrown
    // back by the couplers: 7..16 cm at 0.17..0.34 m/s with the engine's
    // brake released, which closed the crossing it had left for the whole
    // stop, and a speed trembling about nought must not swing the gates.
    double turn_distance = 1.0;
};

enum class CrossingState : std::uint8_t { open = 0, warned = 1, closed = 2 };

struct CrossingInfo {
    std::uint32_t uid{};
    CrossingState state = CrossingState::open;
    bool warned = false;
    bool closed = false;
    bool occupied = false; // a train's body is on the crossing
    double approach_length{}; // m, from the crossing back along the track
    double half_width{};      // m, the crossing's half width over the road
    double barrier_time{};    // s, the gates' swing, from the route in RTS mode
};

// A train as the crossings need it: what a Train says of itself, or a place told another way (the server's
// list, the trainer's line).
struct CrossingTrain {
    // An end's place on the track; `forward`: the train's front is towards the node's end there.
    struct End {
        std::uint32_t node{};
        double offset{};
        bool forward = true;
    };
    std::uint64_t id{};
    float speed{}; // m/s towards its front
    double length{};
    std::optional<End> front, rear;
};

class CrossingSystem {
public:
    explicit CrossingSystem(const TrackNetwork& network, CrossingSettings settings = {});

    // Adds or replaces a world LevelCr object. Its rail items are the TDB
    // LevelCrItem ids; road items are what the cars see.
    void add(const formats::WorldObjectPlacement& crossing);
    void remove(std::uint32_t uid);
    void clear();

    // The route's speed limits, for the approach length. May be null (the
    // fallback speed is used); when it changes the lengths are recomputed.
    void set_speed_limits(const SpeedLimits* limits);

    // Switches between openRTS's approach sections and RTS's own logic. The
    // crossings' transient state is dropped, so the next update starts open.
    void set_mode(CrossingMode mode);

    // The states an interlocking gives, by the crossings' rail items; null: none. Asked at each step, so it
    // outlives the next. `warned`: the lights at once, the barriers after `warning_delay`; a train on the
    // crossing keeps it closed whatever is told.
    using Commands = std::unordered_map<std::uint32_t, CrossingState>;
    void set_commands(const Commands* commands) noexcept { commands_ = commands; }

    // One step after the trains moved: marks the approach and removal
    // sections, latches the crossing closed, and releases it after the
    // release delay once no train holds it.
    void update(std::span<const Train* const> trains, double elapsed);
    // The same by the trains' places.
    void step(std::span<const CrossingTrain> trains, double elapsed);

    [[nodiscard]] CrossingState state(std::uint32_t road_item) const;
    [[nodiscard]] bool warned(std::uint32_t road_item) const;
    [[nodiscard]] bool closed(std::uint32_t road_item) const;
    [[nodiscard]] double half_width(std::uint32_t road_item) const;
    [[nodiscard]] const CrossingInfo* info(std::uint32_t uid) const;
    [[nodiscard]] std::size_t closed_count() const;
    [[nodiscard]] std::size_t size() const noexcept { return crossings_.size(); }

private:
    struct Place {
        std::uint32_t node{};
        double offset{};
    };
    struct Crossing {
        CrossingInfo info;
        std::vector<std::uint32_t> rail_items;
        std::vector<std::uint32_t> road_items;
        std::uint32_t tracks = 1;
        double min_distance = 50.0;
        double crossing_length = 0.0;
        // The route's LevelCrParameters and LevelCrTiming, for RTS mode.
        double close_time = 25.0;
        double close_distance = 50.0;
        double warn_time = 60.0;
        double gate_time = 5.0;
        bool held = false;
        bool approach_now = false;
        bool occupied_now = false;
        double warning = 0.0;
        double eta = 1.0e9;
        double release = 0.0;
        double commanded = 0.0; // s since an interlocking began to close it
    };

    // The way a train heads, by its front car's speed over the time.
    struct Heading {
        float direction = 0.0f; // +1 to its front, -1 to its rear, 0 not moved yet
        double back = 0.0;      // m gone against it (before the first way is known: along the train, signed)
        bool moving = false;
        bool seen = false; // this update
    };
    const Heading& follow(const CrossingTrain& train, double elapsed);
    void forget_gone();
    void recompute(Crossing& crossing);
    void rebuild_max_approach();
    void update_approach(std::span<const CrossingTrain> trains, double elapsed);
    void update_rts(std::span<const CrossingTrain> trains, double elapsed);
    void follow_commands(double elapsed);

    const TrackNetwork& network_;
    CrossingSettings settings_;
    const SpeedLimits* limits_ = nullptr;
    const Commands* commands_ = nullptr;
    std::unordered_map<std::uint32_t, Place> item_place_; // TDB item -> node and offset
    std::unordered_map<std::uint32_t, Crossing> crossings_; // by world object uid
    std::unordered_map<std::uint32_t, std::uint32_t> by_road_item_;
    std::unordered_map<std::uint32_t, std::vector<std::uint32_t>> by_rail_item_;
    std::unordered_map<std::uint64_t, Heading> headings_; // by train id
    double max_approach_ = 0.0;
};

} // namespace openrts::simulation
