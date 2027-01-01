// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <cstdint>
#include <optional>
#include <unordered_map>
#include <utility>
#include <vector>

#include <openrts/formats/track_database.hpp>
#include <openrts/simulation/track_network.hpp>
#include <openrts/simulation/track_traveller.hpp>

// Speed limits from the route's speed posts (docs/paths.md): a limit post
// sets the limit for trains passing it in the direction its sign faces, a
// post that ends a restriction sets the route's SpeedLimit back (RTS
// 0x482680 reads them). A lower limit applies from the train's front, a
// higher one once the whole train has passed the post.
namespace openrts::simulation {

class Train;

struct SpeedPostOnTrack {
    std::uint32_t item{};
    std::uint32_t node{};
    double offset{};
    // The direction of travel on the node the post is for (along the node,
    // or against it); posts whose angle does not tell apply both ways.
    bool along = true;
    bool against = true;
    formats::SpeedPost post;
};

struct SpeedLimit {
    float current = -1.0f;      // m/s, -1: none
    float ahead = -1.0f;        // m/s, the most restrictive post within the look-ahead (-1: none)
    double ahead_distance = 0.0; // m from the leading end
    // m/s, -1: none. Where the leading end is, the rear not waited for:
    // what a КЛУБ's map gives, the КЛУБ holding a rise for the entered
    // length itself (testers 2026-12-20: with `current` it waited for the
    // rear and then the length again, a 2ЭС6 of 1000 m held the limit far
    // past its post).
    float at_head = -1.0f;
    // m/s, -1: none. Of the limits ahead lower than `at_head`, the one to be
    // braked to first (limit_need) and its metres from the leading end; the
    // next post may be a milder one just short of it.
    float strictest = -1.0f;
    double strictest_distance = 0.0;
};

// Which of two limits ahead asks the lower speed now: v² + 2·0.6 m/s²·d (the
// smaller, the sooner).
[[nodiscard]] constexpr double limit_need(const float speed, const double distance) noexcept {
    return static_cast<double>(speed) * static_cast<double>(speed) + 1.2 * distance;
}

// The limit as the order gives it (openRTS, testers 2026-11-18): many RTS
// routes give a limit 3 km/h over the order's, 103 for 100, 28 for 25 (the
// MaDaDev routes; Lviv's are round), where a real КЛУБ-У's electronic map
// has the order's own. A speed of 5n + 3 km/h less 3, any other as it is
// (m/s in and out).
[[nodiscard]] float without_tolerance(float speed) noexcept;

// A train's category for speed posts: the ТЧД console's "Прочий" /
// "Пассажирский" / "Грузовой" (RTS train byte +1, from the server's 0x4607 /
// 0x4605 in a network game).
enum class TrainCategory : std::uint8_t { other = 0, passenger = 1, freight = 2 };
// openRTS's own choice where nothing names it: no passenger cars, freight.
[[nodiscard]] constexpr TrainCategory category_from_cars(const bool freight) noexcept {
    return freight ? TrainCategory::freight : TrainCategory::passenger;
}

class SpeedLimits {
public:
    // `route_limit`: the .trk SpeedLimit (m/s, 0: none).
    SpeedLimits(const TrackNetwork& network, float route_limit);

    // The limit for a train moving the way it last moved; `category` picks
    // the posts it obeys (applies).
    // `rear_cab`: driven from the cab facing the train's rear (RTS train +4
    // bit 0x40): that end leads while the train stands or runs rear first.
    [[nodiscard]] SpeedLimit evaluate(const Train& train, TrainCategory category, double look_ahead = 3000.0, bool rear_cab = false) const;
    // The limit in force for a train travelling `forward` on `node` at
    // `offset`: the nearest applicable post behind, else the route's limit.
    [[nodiscard]] float limit_at(std::uint32_t node, double offset, bool forward, TrainCategory category) const;
    [[nodiscard]] float route_limit() const noexcept { return route_limit_; }
    // The posts' limits without the routes' +3 km/h (without_tolerance) from
    // now on: every limit this gives (the monitor, F5, the drivers, the speed
    // in force a DLL reads).
    void set_without_tolerance(bool on) noexcept { without_tolerance_ = on; }
    [[nodiscard]] bool without_tolerance() const noexcept { return without_tolerance_; }
    // The limits ahead of the train within `distance` m: (speed m/s, metres
    // from the leading end), nearest first, at most `count` (Ctrl+F5).
    [[nodiscard]] std::vector<std::pair<float, double>> limits_ahead(const Train& train, TrainCategory category, double distance,
                                                                     std::size_t count) const;
    // The train's ordinate (kilometre and picket, RTS's "Milepost"): the
    // nearest kilometre post behind its leading end plus the distance from
    // it, counting up or down as the next post ahead tells; nothing without
    // a post within 5 km behind.
    [[nodiscard]] std::optional<double> ordinate(const Train& train) const;
    // The kilometre posts along the way from `lead` (facing the way it
    // goes) within `ahead` m forward and `behind` m back: (the kilometre a
    // post shows, metres from `lead`: ahead +, behind -), by distance.
    [[nodiscard]] std::vector<std::pair<double, double>> mileposts_along(const TrackTraveller& lead, double ahead, double behind) const;
    [[nodiscard]] const std::vector<SpeedPostOnTrack>& posts() const noexcept { return posts_; }
    // The limits of the posts on `node` from `entry` (not at it) to `exit`
    // for travel `forward`, `at` m from the front at `entry`: appended as
    // (m/s, m from the front) in order (a way other than the train's: the
    // КЛУБ's map's).
    void limits_on(std::uint32_t node, double entry, double exit, bool forward, double at, TrainCategory category,
                   std::vector<std::pair<float, double>>& out) const;
    // The post for item `item`, if it is a limit post on the network.
    [[nodiscard]] const SpeedPostOnTrack* post(std::uint32_t item) const;
    // Whether `post` applies to travel `forward` on its node by a train of
    // `category` (RTS 0x47F7B4: "Прочий" obeys every post; one with flag
    // 0x20 only passenger trains, one with 0x40 only freight trains, so a
    // post with both only "Прочий").
    [[nodiscard]] static bool applies(const SpeedPostOnTrack& post, bool forward, TrainCategory category);

private:
    // A post's limit for a train passing it: its own, the route's where it ends one.
    [[nodiscard]] float speed_of(const SpeedPostOnTrack& on) const noexcept;

    const TrackNetwork* network_;
    float route_limit_;
    bool without_tolerance_ = false;
    std::vector<SpeedPostOnTrack> posts_;
    std::unordered_map<std::uint32_t, std::size_t> by_item_;
    std::unordered_map<std::uint32_t, float> mileposts_; // item -> the kilometre (or mile) it shows
};

} // namespace openrts::simulation
