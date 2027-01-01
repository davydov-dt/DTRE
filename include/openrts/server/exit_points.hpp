// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Where trains leave the map (docs/server.md, "Points where trains leave";
// testers, 2026-12-31): a place on a track and the way out along it. A
// TRAFFIC train the server drives that comes there going that way is taken
// off the track; nobody else's is. Put by the host on the server's map, by
// the console's `despawn`, or by the route's author with a siding label
// «%E Новороссийск». Those of one name are one destination of the cars
// (docs/cargo.md, "Off the map"). Kept a route in
// <data>/server/<route>/exits.json5, with whether the cars' destinations
// are chosen at random.

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <openrts/server/game_server.hpp>
#include <openrts/server/server_route.hpp>
#include <openrts/simulation/track_network.hpp>

namespace openrts::server {

// «%E Новороссийск»: the name a siding label gives an exit, perhaps empty;
// nothing: another label. The letter Latin or Cyrillic.
[[nodiscard]] std::optional<std::string> exit_marker(std::string_view label);

// Which way out of a place the track ends sooner, the junctions as they
// lie: true along the node, false against it; nothing: no end near it.
[[nodiscard]] std::optional<bool> way_out(const simulation::TrackNetwork& network, std::uint32_t node, double offset);

struct ExitPoint {
    std::uint32_t id{}; // its number on the route, never another's
    std::string name;   // empty: by its number
    std::uint32_t node{};
    double offset{};
    bool forward = true; // the way out, along the vector node
    bool on = true;
    std::string label; // the route's author's: the siding label it is from
};

class ExitPoints {
public:
    // The exits the route's own labels give.
    struct Mark {
        std::string label, name;
        std::uint32_t node{};
        double offset{};
        bool forward = true;
    };
    struct Route {
        const simulation::TrackNetwork* network = nullptr;
        std::vector<Mark> marks;
        std::filesystem::path file; // empty: nothing is kept
        [[nodiscard]] static Route of(ServerRoute& route);
        [[nodiscard]] static std::vector<Mark> marks_of(const simulation::TrackNetwork& network);
    };

    // `game` and the network outlive it.
    ExitPoints(GameServer& game, Route route);
    ExitPoints(const ExitPoints&) = delete;
    ExitPoints& operator=(const ExitPoints&) = delete;

    // The route's own and the kept ones; what to tell the host (empty: none).
    // A file that does not read is put aside as .broken.
    std::string load();
    // After the game's tick: the trains that have come to one leave.
    void step();

    struct Row {
        ExitPoint point;
        std::string title;           // «Выход 3», its name
        std::uint32_t trains{}, cars{}; // gone by it since the server started
        std::uint32_t going{};       // the cars sent to it (to all of its name)
    };
    [[nodiscard]] std::vector<Row> rows() const;

    // `point`'s id is given here.
    std::optional<std::uint32_t> add(ExitPoint point, std::string& error);
    bool change(const ExitPoint& point, std::string& error); // the one of its id
    bool remove(std::uint32_t id, std::string& error);       // not the route's own

    // A car just worked goes to any place that can work it or off the map
    // (GameServer::set_random_destinations); kept.
    [[nodiscard]] bool random() const noexcept { return random_; }
    void set_random(bool on);

    // The console's `despawn ...`, its words.
    std::string command(const std::vector<std::string>& words);

private:
    struct Point {
        ExitPoint it;
        std::uint32_t trains{}, cars{};
    };
    [[nodiscard]] Point* find(std::uint32_t id);
    [[nodiscard]] std::string title(const ExitPoint& point) const;
    [[nodiscard]] std::string key(const ExitPoint& point) const; // industry::Exit::key
    [[nodiscard]] bool check(ExitPoint& point, std::string& error) const;
    void apply(const std::optional<std::pair<std::string, std::string>>& renamed = {});
    void save();

    GameServer& game_;
    Route route_;
    std::vector<Point> points_;
    std::vector<std::uint32_t> ways_; // the ids of those the game has, as it has them
    std::uint32_t next_id_ = 1;
    bool random_ = false;
    bool save_failed_ = false;
};

} // namespace openrts::server
