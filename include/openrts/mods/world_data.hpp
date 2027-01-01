// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// What stage 2's modules read of the world (docs/mods-api.md §6.3, §6.5 -
// §6.9): trains and their cars, players, the track's switches, signals,
// segments and station routes, the route, the weather and the ground. The
// server (server/src/session_mods.cpp) and the game
// (viewer/src/game_mods_world.cpp) give it from what they have; the mods'
// host never sees the engine's types (§4.2: never the engine's layout).
//
// Read once a slot (server) or a frame (client) and kept: every mod reads
// the same values in that slot, whatever it asked for (§2.3).

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <openrts/core/json5.hpp>

namespace openrts::mods {

// A point of the world as Vector has it: X east, Y up, Z north, metres from
// tile (0, 0)'s centre (§4.3).
struct Point {
    double x{}, y{}, z{};
};

// A place on the track (§6.6, TrackPlace): an opaque piece of track (a TDB
// vector node today), metres along it, facing along it or against it.
struct TrackPlace {
    std::uint64_t track{};
    double offset{};
    bool forward = true;
    std::optional<Point> position;
};

struct CarData {
    std::uint64_t id{};        // WagonId: its lasting number
    std::uint32_t train{};     // the train's number
    bool flipped = false;
    std::string file;          // its .eng or .wag, as the consist names it
    std::string name;          // its Name
    std::string kind = "other"; // engine, passenger, freight, tender, other
    double mass{};             // kg, 0 not known
    double speed{};            // m/s
    std::optional<TrackPlace> place;
    std::vector<std::pair<std::string, double>> loads; // cargo, kg
};

// A car's mod component as one level gives it (§6.4, "Where a car's mod
// components come from"): 1 the pack's (the stock rules' c.components), 2
// the car's file (ORTSComponents), 3 the consist's. The fourth, the car
// itself, is the mods' commands.
struct CarComponentSpec {
    enum class Act : std::uint8_t { add, set, remove };
    int level = 1;
    std::string type; // "door_lamp/DoorLamp" or its short name; matched without case
    Act act = Act::add;
    std::vector<std::pair<std::string, std::string>> fields; // name → value as written
};

// The engine's own components of a car for the mods, read only (stage 6,
// §6.5: car:Get("Doors"), "Lights", "Pantographs", "Cargo"): what the game
// or the server has of them now; a part it does not know stays unknown.
struct CarEngineState {
    struct Door {
        std::string name;
        std::uint32_t group{}; // 1 the right doors, 2 the left ones, 0 none
        double open{};         // 0 shut .. 1 open
    };
    bool doors_known = false;
    std::vector<Door> doors;   // the game's (the server knows the sides only)
    std::uint8_t sides_open{}; // bit n: the doors of side n + 1 open (1 right, 2 left)
    bool pantographs_known = false;
    std::uint8_t pantographs_wanted{}; // bit n - 1: pantograph n wanted up
    std::uint8_t pantographs_up{};     // and risen
    bool lights_known = false;
    std::vector<bool> lights;  // its Lights entries lit, in the file's order
    bool cargo_known = false;
    bool loadable = false;
    std::vector<std::pair<std::string, double>> loads; // cargo, kg
    double load_mass{}, mass_limit{}, fill_percent{};
};

struct CrewMemberData {
    std::uint64_t player{};
    std::string role = "driver"; // driver, assistant
    std::uint64_t cab{};         // the car (WagonId), 0 not known
};

struct TrainData {
    std::uint32_t number{};    // the dispatcher's train number: its handle's id
    std::string name, notes;
    std::string kind = "static"; // player, static, traffic, loose
    double speed{};            // m/s
    double length{};           // m
    double mass{};             // kg, 0 not known
    // Its structure (cars, owners, crew) as one value: a command made
    // before it changed is stale (§2.4).
    std::uint64_t version{};
    std::optional<TrackPlace> head, rear;
    std::vector<CarData> cars; // head to rear
    std::vector<std::uint64_t> owners;    // players
    std::vector<CrewMemberData> crew;
    bool server_authority = true;         // the server computes it, else `host`'s openRTS
    std::uint64_t host{};
    bool traffic_moving = false;          // a TRAFFIC train told to go
    std::uint32_t platform{};             // the platform it stands at, 0 none
};

// A train about to be made (§6.5, trains.Spawning): what the mods are shown
// before it is built, and their way to its cars' data (Spawn fields too).
// The engine gives one to ModHost::train_spawning; it lives inside the call.
struct TrainDraft {
    struct Car {
        std::uint64_t id{}; // as the built train's car will have (WagonId)
        std::string file;
        bool flipped = false;
    };
    std::uint32_t number{};
    std::string name;
    std::string kind = "static"; // player, static, traffic, loose
    std::vector<Car> cars;       // head to rear

    // A car's value as it stands (`car` from 0); nothing and `error`: why.
    [[nodiscard]] virtual std::optional<core::json5::Value> car_data(std::size_t car, std::string_view path, std::string& error) const = 0;
    // Set at once, checked by the engine; false and `error`: refused.
    virtual bool set_car_data(std::size_t car, std::string_view path, const core::json5::Value& value, const std::string& mod, std::string& error) = 0;
    // Back to the file's (an empty path: all the car's); false: none was set.
    virtual bool reset_car_data(std::size_t car, std::string_view path) = 0;

protected:
    ~TrainDraft() = default;
};

struct PlayerData {
    std::uint64_t id{};
    std::string nick;
    std::string role = "player"; // player, helper, dispatcher, admin, observer
    bool connected = true;
    std::uint64_t seat{};        // the car he is in (WagonId), 0 none
    std::optional<Point> position;
};

struct SwitchData {
    std::uint64_t id{};          // opaque (a TDB junction node today)
    std::uint32_t branch{};      // set now, 0 the first
    std::uint32_t branches{};
    bool locked = false, held = false, occupied = false;
    std::optional<Point> position;
};

struct SignalData {
    std::uint64_t id{};          // opaque (a TDB signal item today)
    std::string name;            // its name in the route database, the литера
    std::string aspect;          // the sigcfg name: STOP, CLEAR_2 ...
    std::string mode = "auto";   // manual, open, auto
    bool dispatcher = false;     // its aspect a dispatcher's pick
    std::optional<Point> position;
    std::optional<TrackPlace> place;
};

struct SegmentData {
    std::uint64_t id{};
    std::uint32_t train{};
    std::uint64_t route{};       // the station route
    bool back = false, hold = false, rear = false;
    std::uint32_t priority{};
    std::string state = "waiting"; // waiting, set, partial, occupied, passed
    std::string why;             // why it waits, as the consoles show it
    std::string by;              // who queued it: "mod <id>", a nick, empty not known
};

struct StationRouteData {
    std::uint64_t id{};
    std::string name, station, from, to;
    std::uint32_t flags{};
    bool laid = true;
};

struct RouteChoiceData {
    std::uint64_t route{};
    bool back = false, rear = false, main_track = false, wrong_track = false;
    std::optional<double> track_length; // onto a station track ("[П]")
    double distance{};
};

struct PlatformData {
    std::uint64_t id{};
    std::string name, station;
    double length{};
    std::optional<TrackPlace> place;
};

struct RouteInfo {
    std::string id, name, folder;
};

struct WeatherData {
    std::string kind = "clear";  // clear, rain, snow, storm
    bool dynamic = false;
    std::string season = "summer"; // spring, summer, autumn, winter
};

// The world as stage 2's modules read it. Each list is asked for at most
// once a slot or frame; what a side does not have is left empty.
class WorldData {
public:
    virtual ~WorldData() = default;
    [[nodiscard]] virtual RouteInfo route() const { return {}; }
    [[nodiscard]] virtual WeatherData weather() const { return {}; }
    [[nodiscard]] virtual std::vector<TrainData> trains() const { return {}; }
    // A car's mod components from levels 1 - 3 (§6.4), in their order:
    // asked once when the server's mods first see the car (in its train).
    // Empty: none.
    [[nodiscard]] virtual std::vector<CarComponentSpec> car_components(const CarData& /*car*/) const { return {}; }
    // Its engine's own components (stage 6), read only; none: not known here.
    [[nodiscard]] virtual std::optional<CarEngineState> car_engine_state(const CarData& /*car*/) const { return std::nullopt; }
    // A car's data (§6.5, car:GetData): the value at `path` (the files'
    // names: "mass", "brakes.max_brake_force", "engine.max_power") as the
    // car has it now, its own when one was set for it. Nothing: not known
    // on this side, or `error` says why (no such field).
    [[nodiscard]] virtual std::optional<core::json5::Value> car_data(const CarData& /*car*/, std::string_view /*path*/, std::string& /*error*/) const {
        return std::nullopt;
    }
    [[nodiscard]] virtual std::vector<PlayerData> players() const { return {}; }
    // This side's own player (the client); 0 none.
    [[nodiscard]] virtual std::uint64_t local_player() const { return 0; }
    [[nodiscard]] virtual std::vector<SwitchData> switches() const { return {}; }
    [[nodiscard]] virtual std::vector<SignalData> signals() const { return {}; }
    [[nodiscard]] virtual std::vector<SegmentData> segments() const { return {}; }
    [[nodiscard]] virtual std::vector<std::string> stations() const { return {}; }
    // A station's routes (empty: every station's).
    [[nodiscard]] virtual std::vector<StationRouteData> station_routes(std::string_view /*station*/) const { return {}; }
    [[nodiscard]] virtual std::vector<RouteChoiceData> next(std::uint32_t /*train*/, bool /*back*/) const { return {}; }
    [[nodiscard]] virtual std::vector<PlatformData> platforms() const { return {}; }
    [[nodiscard]] virtual std::optional<TrackPlace> locate(const Point& /*point*/) const { return std::nullopt; }
    // The terrain's height under (x, z); nullopt where it is not loaded.
    [[nodiscard]] virtual std::optional<double> ground_height(double /*x*/, double /*z*/) const { return std::nullopt; }
    // Latitude and longitude, degrees.
    [[nodiscard]] virtual std::optional<std::pair<double, double>> lat_lon(const Point& /*point*/) const { return std::nullopt; }
    // A line to a player at once (players' Message: the mod's own, §2.3);
    // `kind` box, hint or line. False and why when it was not sent.
    virtual bool message(std::uint64_t /*player*/, const std::string& /*text*/, const std::string& /*kind*/, std::string& error) {
        error = "no players here";
        return false;
    }
};

// A `net` event between the two sides (§6.8): its name with the mod's
// prefix ("station_stats/update"), its values packed. The server's sends name
// the players (none: all); a client's reach the server from `player`.
struct NetMessage {
    std::string name;
    std::string body;            // packed values (net_storage.cpp)
    std::uint64_t player{};      // to (the server's) or from (at the server)
    bool to_all = false;
    bool unreliable = false;
};

// Where `storage` keeps its things (§6.9, §3.3); an empty folder: that
// scope is refused with an error.
struct StorageOptions {
    std::filesystem::path server_files;  // storage.Server: <server_files>/<mod id>/
    std::filesystem::path save_folder;   // storage.Save: <save_folder>/<mod id>.json5
    std::filesystem::path player_folder; // storage.Player: <player_folder>/<mod id>.json5
};

} // namespace openrts::mods
