#pragma once

// Level crossings as block sections: a train entering the approach section
// holds the crossing closed until its whole body has passed, as the real
// approach/removal sections do. The approach length is the real notice
// distance (docs/world-objects.md, "Level crossings"): the time a car needs
// to clear the crossing, the apparatus' reaction and a reserve, at the
// route's speed. The RTS per-frame time (distance / speed) is not used: a
// stopped train must not open the crossing.
//
// The viewer renders the gates and lights from CrossingInfo; RoadTraffic
// stops cars at the crossing's stop line from it. See docs/world-objects.md.

#include <cstdint>
#include <span>
#include <unordered_map>
#include <vector>

#include <openrts/formats/route_world.hpp>
#include <openrts/simulation/track_network.hpp>

namespace openrts::simulation {

class SpeedLimits;
class Train;

struct CrossingSettings {
    // The minimum notice time of a guarded crossing (АПС): 40 s, 50 s with
    // the attendant's warning signalling. openRTS uses the guarded value.
    double min_notice = 40.0;
    // The barriers start lowering this long after the lights and the bell:
    // the release relay's 14..16 s, so a car already entering can clear.
    double warning_delay = 14.0;
    // t_notice = 0.72 * crossing length + this: 35 s for a crossing the
    // barriers do not fully cover, 45 s for one they do.
    double notice_base = 45.0;
    // A train leaving the approach section opens the crossing after the
    // release relay's delay (8..16 s), not at once: a short loss of shunt
    // must not open it under a train.
    double release_delay = 8.0;
    double min_approach = 50.0;
    double max_approach = 3000.0;
    // Without a route speed: 30 m/s (108 km/h).
    double fallback_speed = 30.0;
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

    // One step after the trains moved: marks the approach and removal
    // sections, latches the crossing closed, and releases it after the
    // release delay once no train holds it.
    void update(std::span<const Train* const> trains, double elapsed);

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
        bool held = false;
        bool approach_now = false;
        bool occupied_now = false;
        double warning = 0.0;
        double eta = 1.0e9;
        double release = 0.0;
    };

    void recompute(Crossing& crossing);
    void rebuild_max_approach();

    const TrackNetwork& network_;
    CrossingSettings settings_;
    const SpeedLimits* limits_ = nullptr;
    std::unordered_map<std::uint32_t, Place> item_place_; // TDB item -> node and offset
    std::unordered_map<std::uint32_t, Crossing> crossings_; // by world object uid
    std::unordered_map<std::uint32_t, std::uint32_t> by_road_item_;
    std::unordered_map<std::uint32_t, std::vector<std::uint32_t>> by_rail_item_;
    std::unordered_map<std::uint64_t, float> last_direction_; // train id -> +1 / -1
    double max_approach_ = 0.0;
};

} // namespace openrts::simulation
