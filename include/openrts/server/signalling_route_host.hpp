// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <openrts/signalling/route_line.hpp>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The interlocking on the server's own route (--signalling-route;
// docs/native-signalling-implementation.md, stage 1; docs/server.md, "The
// interlocking on the route"): the route's track and stations become the
// interlocking's line (signalling/route_line.hpp) and a World runs on it
// beside the game.
//
// Each of the server's steps:
// 1. the field: every train on the server's track becomes the edges under
//    it (OccupancyBuilder), a player's train that went silent on the move
//    an uncertain one; a switch the game has other than the interlocking
//    set it is a train's run-through (the train is on the way it now leads
//    to), a throw asked of the interlocking as a command (the switch is
//    free), or is put back (a train is on it);
// 2. the World's ticks, ten a second of the server's game time (the game's
//    speed and its pause are the line's: no console runs this clock);
// 3. the game follows: a switch the interlocking has thrown is set on the
//    server's track and told to the players, a switch it holds is locked in
//    the game, a signal it opens is opened the RTS way (a manual unit open:
//    its own scripts light it; the shunting white and the invitation held),
//    one it closes is closed.
//
// The level crossings on the consoles' diagrams close by the trains' places
// as they do in the game (signalling/crossing_watch.hpp): shown, no more.
//
// The dispatchers' consoles (part 3): the line goes to them as texts (the
// infrastructure and each station's diagram under its names, route_line.hpp,
// console_files), a room keeps their seats and sessions as on a trainer's
// line (signalling/sim/room.hpp) with the trains and the time the game's. A
// seat waits 60 s for a console that went; the server's console frees one
// (`signalling free <name>`). A station nobody holds keeps what was set;
// `signalling auto` lets the automation set its routes.
//
// The RTS signals stay their units' (SignalSystem); the automatic block's
// and the units the route database leaves automatic are not touched. The
// server's older routes (the console's `route`, the map's, the .rtsdb
// segments) go on beside it until they move here too (the stage's last
// part): a switch they throw is a throw asked like any other.
namespace openrts::simulation {
class Electrification;
class SignalSystem;
class TrackNetwork;
} // namespace openrts::simulation
namespace openrts::formats {
struct RouteDatabase;
struct WorldObjectPlacement;
}
namespace openrts::signalling {
struct Explanation;
struct GameExplanation;
class History;
struct RouteCorrections;
struct SignallingFile;
class World;
struct RouteLine;
namespace sim {
class Room;
}
} // namespace openrts::signalling

namespace openrts::server {

class GameServer;
class SignallingCompare;
class SignallingLights;

// Why a signal lit by the route's own script shows that (signalling/explain.hpp), with the interlocking or without it:
// what is known of it, by its item of the track database. Nothing: no signal of it runs here.
[[nodiscard]] std::optional<signalling::GameExplanation> script_why(const simulation::SignalSystem& signals, std::uint32_t item);

class SignallingRouteHost {
public:
    // Null and `error` when the route gives no line (no station with a
    // track): the server runs on without the interlocking. `wire`: the
    // route's electrification, for the consoles' tracks with no overhead
    // wire; null: they say nothing of it. `world`: the world's LevelCr
    // objects, for the crossings on their diagrams; null: none there.
    // `route_limit`: the route's own speed limit, m/s: the trains close the
    // crossings from as far as in the game. `extras`: the map's author's edits (signalling_file.hpp).
    [[nodiscard]] static std::unique_ptr<SignallingRouteHost> start(GameServer& game, simulation::TrackNetwork& network,
                                                                   simulation::SignalSystem* signals, const formats::RouteDatabase& database,
                                                                   const std::string& route, const std::filesystem::path& data,
                                                                   std::string& error, std::vector<std::string>& lines,
                                                                   const simulation::Electrification* wire = nullptr,
                                                                   const std::vector<formats::WorldObjectPlacement>* world = nullptr, float route_limit = 0.0f,
                                                                   const signalling::RouteCorrections* corrections = nullptr,
                                                                   const signalling::LineExtras& extras = {});
    ~SignallingRouteHost();
    SignallingRouteHost(const SignallingRouteHost&) = delete;
    SignallingRouteHost& operator=(const SignallingRouteHost&) = delete;

    // The map's signalling file (signalling/signalling_file.hpp): its zones' signals are lit by the interlocking and
    // not by the map's scripts (server/src/signalling_lights.hpp). `ours`: from now on, else the map lights them until
    // light_zones. What is said of it goes to `lines`. Without a call everything is as it was.
    void set_zones(const signalling::SignallingFile& file, bool ours, std::vector<std::string>& lines);
    // Who lights them, of one zone (its number from 1) or of all: openRTS or the map. A zone with a train on it or a
    // route set stays as it is, and the answer says why.
    [[nodiscard]] std::string light_zones(bool ours, std::optional<std::size_t> zone);
    [[nodiscard]] const SignallingLights* lights() const noexcept; // null: no zones

    // After the game's tick.
    void step(double real_seconds);
    // The server's own console: "signalling", "signalling stations|trains|routes|route|cancel|switch|snapshot …".
    [[nodiscard]] std::string command(const std::vector<std::string>& words);

    [[nodiscard]] const signalling::RouteLine& line() const noexcept;
    [[nodiscard]] const signalling::World& world() const noexcept;
    // The consoles' room on the line: the seats, each console's session.
    [[nodiscard]] signalling::sim::Room& room() noexcept;
    // How long the line took to build at the start, in all.
    [[nodiscard]] double build_ms() const noexcept;
    // A switch's junction on the game's track and its branches for the plus
    // and the minus (by SwitchId's number); nothing: not bound to one.
    struct Junction {
        std::uint32_t node = 0, plus = 0, minus = 0;
    };
    [[nodiscard]] std::optional<Junction> junction_of(std::uint32_t sw) const;
    // A signal's unit of the route's signals (by SignalId's number); nothing:
    // the automatic block's, or a border made here.
    [[nodiscard]] std::optional<std::uint32_t> unit_of(std::uint32_t signal) const;
    // The units of the game's train signals on a route's way (by RouteId's number) that the
    // interlocking has no signal for: they open and close with the route.
    [[nodiscard]] std::vector<std::uint32_t> units_along(std::uint32_t route) const;
    // The server's map console: what the interlocking offers at a signal of the game (by its item
    // of the track database) and at a junction. Its choices are the commands the consoles give,
    // asked as the server; the answer is for the window's log. Nothing: not the interlocking's.
    struct MapRoute {
        std::string label; // «Ч → IIП»
        std::uint32_t route = 0;
        bool shunting = false;
    };
    struct MapSignal {
        std::string title;   // «Брюховецкая, Ч: закрыт»
        std::string set;     // the route set from it now (empty: none)
        std::vector<MapRoute> routes;
    };
    [[nodiscard]] std::optional<MapSignal> map_signal(std::uint32_t item) const;
    // Why the interlocking has the signal so, the automatic block's too.
    [[nodiscard]] std::optional<signalling::Explanation> map_why(std::uint32_t item) const;
    [[nodiscard]] std::string map_route(std::uint32_t route);
    [[nodiscard]] std::string map_cancel(std::uint32_t item);
    struct MapSwitch {
        std::string title; // «Брюховецкая, стрелка 5: плюс, замкнута в маршруте Ч → IIП»
        bool minus = false;
    };
    [[nodiscard]] std::optional<MapSwitch> map_switch(std::uint32_t node) const;
    [[nodiscard]] std::string map_throw(std::uint32_t node, bool minus);
    // A console that is not of the game's network (the tests'): `out` gets what the server sends
    // it, console_says is what it sends. While it is attached it counts as connected; detached,
    // its seat waits for it as any lost console's does.
    void attach_console(std::uint32_t user, const std::string& name, std::function<void(std::uint32_t type, std::string text)> out);
    void console_says(std::uint32_t user, std::uint32_t type, const std::string& text);
    void detach_console(std::uint32_t user);
    [[nodiscard]] std::size_t switches_bound() const noexcept;
    [[nodiscard]] std::size_t signals_bound() const noexcept;
    // The route's own signals compared with the interlocking's (signalling_compare.hpp;
    // --signalling-compare, console: signalling compare): off until asked for, and it only looks.
    // The answer is for the console.
    std::string compare(bool on);
    [[nodiscard]] const SignallingCompare* comparison() const noexcept; // null: off
    // The last minutes of the line, kept always (signalling/history.hpp).
    [[nodiscard]] const signalling::History& history() const noexcept;
    // Off: to measure what it takes (a test's); a server keeps it always.
    void keep_history(bool on);
    // A step's time: the mean and the longest, ms.
    [[nodiscard]] std::pair<double, double> step_ms() const noexcept;

    struct Impl;

private:
    SignallingRouteHost();
    std::unique_ptr<Impl> impl_;
};

} // namespace openrts::server
