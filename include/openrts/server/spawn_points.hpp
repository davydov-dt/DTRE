// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The points where freight trains appear (docs/server.md, "Points where
// trains appear"): the host puts them on the server's map or by the
// console's `spawn`; each keeps so many trains of its own on the track,
// made of what is installed for the route's industries (freight_maker.hpp),
// put on a free track, their cars already going somewhere. The trains stand
// and wait for a driver. None by default, and nothing of the server changes
// then. Kept a route in <data>/server/<route>/spawn_points.json5.

#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <openrts/server/freight_maker.hpp>
#include <openrts/server/game_server.hpp>
#include <openrts/server/server_route.hpp>

namespace openrts::simulation {
struct SignalHead;
class SignalSystem;
} // namespace openrts::simulation

namespace openrts::server {

// The direction a train there faces, by the names of the signals ahead of
// it along the junctions as they lie («Ч…» even, «Н…» odd, the automatic
// block's by its number; one for the other way read the other way round):
// 1 even, -1 odd, 0 none is named so.
[[nodiscard]] int track_parity(const simulation::TrackNetwork& network, const std::vector<simulation::SignalHead>& heads,
                               const std::map<std::uint32_t, std::string>& names, const simulation::TrackLocation& from);

struct SpawnPoint {
    std::uint32_t id{}; // its number on the route, never another's
    std::string name;   // empty: by its number
    // The trains' front, and the way they face along the vector node.
    std::uint32_t node{};
    double offset{};
    bool forward = true;
    bool on = true;         // off: only by the host's word (place_now)
    std::uint32_t keep = 1; // so many of its trains on the track
    double every = 60.0;    // s between its looks whether one is to come
    std::string consists;   // FreightOrder::consists
    std::string industry;   // FreightOrder::industry
};

class SpawnPoints {
public:
    static constexpr std::uint32_t most_kept = 20, most_trains = 100, usual_trains = 10;
    static constexpr double shortest_look = 10.0, longest_look = 86400.0; // s

    // What of the route the points need (of(): a loaded route's).
    struct Route {
        const simulation::TrackNetwork* network = nullptr;
        const simulation::Electrification* line = nullptr;
        const simulation::SignalSystem* signals = nullptr;
        std::map<std::uint32_t, std::string> signal_names; // by TDB item
        std::shared_ptr<const industry::RouteIndustries> industries;
        // What is installed; nothing while it is being read.
        std::function<std::optional<FreightStock>()> stock;
        std::function<ConsistTrain(const std::vector<formats::ConsistEntry>& entries, float max_velocity, std::uint32_t number)> cars;
        std::filesystem::path file; // empty: nothing is kept
        [[nodiscard]] static Route of(ServerRoute& route);
    };

    // `game` and what `route` points at outlive it.
    SpawnPoints(GameServer& game, Route route);
    ~SpawnPoints();
    SpawnPoints(const SpawnPoints&) = delete;
    SpawnPoints& operator=(const SpawnPoints&) = delete;

    // The points kept on this route; what to tell the host (empty: none
    // kept). A file that does not read is put aside as .broken.
    std::string load();

    // After the game's tick; `now` as the tick's, s.
    void step(double now);

    struct Row {
        SpawnPoint point;
        std::string title;                // «Точка 3», its name
        std::uint32_t there{};            // its trains on the track
        std::vector<std::uint32_t> trains; // their ids
        std::string state;                // in words: «держит 2 из 3; путь занят: поезд 2003»
        bool trouble = false;             // it cannot go on by itself
    };
    [[nodiscard]] std::vector<Row> rows() const;
    [[nodiscard]] std::uint32_t trains() const; // of all the points, on the track
    [[nodiscard]] std::uint32_t limit() const noexcept { return limit_; }
    void set_limit(std::uint32_t trains);

    // `point`'s id is given here.
    std::optional<std::uint32_t> add(SpawnPoint point, std::string& error);
    bool change(const SpawnPoint& point, std::string& error); // the one of its id
    bool remove(std::uint32_t id);                            // its trains stay
    // One train more by the host's word, kept or not; what to tell him (the
    // train's making goes on beside the game: the rest is in the journal).
    std::string place_now(std::uint32_t id);

    // The console's `spawn …`, its words.
    std::string command(const std::vector<std::string>& words);

private:
    enum class Stop : std::uint8_t { none, reading, picking, nothing, failed, paused, late, limit, no_track, junction, train, route };
    // A car by its lasting number and its file: a placement kept from
    // another run may have given the number to another car.
    using Car = std::pair<std::uint64_t, std::string>;
    struct Kept {
        std::uint32_t train{}; // its id in this run; 0: not seen yet
        std::vector<Car> cars;
        bool there = false;
    };
    [[nodiscard]] std::vector<Car> cars_of(std::uint32_t train) const;
    struct Ready {
        FreightTrain train;
        std::vector<formats::ConsistEntry> unread; // the cars whose files the server has not read
    };
    struct Point {
        SpawnPoint it;
        std::vector<Kept> trains;
        std::uint32_t there{};
        double next = -1.0; // its next look; -1: to be set
        double again{};     // when nothing suited: the next try
        bool asked = false; // place_now
        std::optional<Ready> ready;
        Stop stop = Stop::none;
        std::uint32_t by{};
        NoFreight nothing = NoFreight::none;
        std::string failed;
        std::string said; // the trouble the journal has
    };
    struct Job {
        std::uint32_t point{};
        std::future<FreightAnswer> answer;
    };

    [[nodiscard]] Point* find(std::uint32_t id);
    [[nodiscard]] std::string title(const SpawnPoint& point) const;
    [[nodiscard]] std::string stop_text(const Point& p) const;
    [[nodiscard]] std::string state_text(const Point& p) const;
    [[nodiscard]] bool wants(const Point& p) const { return p.asked || (p.it.on && p.there < p.it.keep); }
    [[nodiscard]] bool check(SpawnPoint& point, std::string& error) const;
    void look();
    void take_answer();
    void pick(Point& p, FreightStock stock);
    // What stops any train now: the game paused (one asked for comes), the
    // server late, the limit.
    [[nodiscard]] Stop stopped(bool asked) const;
    void try_place(Point& p);
    void hold(Point& p, Stop stop, std::uint32_t by = 0);
    void tell_trouble(Point& p);
    [[nodiscard]] double room(const SpawnPoint& point) const;
    [[nodiscard]] std::uint32_t free_number(int parity) const;
    void save();

    GameServer& game_;
    Route route_;
    std::vector<Point> points_;
    std::uint32_t next_id_ = 1;
    std::uint32_t limit_ = usual_trains;
    std::optional<Job> job_;
    double now_{};
    double next_look_ = 0.0;
    std::deque<double> late_; // when the server's steps came late, the last minute's
    double last_step_ = -1.0;
    bool worked_ = false; // the last step read a car's file or put a train: the next one's delay is its own
    std::uint32_t seed_;
    bool save_failed_ = false;
};

} // namespace openrts::server
