// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The game's world for the script mods (docs/mods-api.md §6.3 - §6.7):
// what their modules read in the scene (its trains, the track's switches
// and signals, the ground, the weather) and, in single player, the server
// side's commands the game can do. The scene (viewer_scene.cpp) makes one;
// GameMods gives it to both hosts.

#include <cstdint>
#include <functional>
#include <map>
#include <string>

#include <openrts/formats/route_geo.hpp>
#include <openrts/formats/route_world.hpp>
#include <openrts/mods/host.hpp>
#include <openrts/mods/train_spawn.hpp>
#include <openrts/simulation/car_data.hpp>

namespace openrts::simulation {
class TrackNetwork;
class SignalSystem;
class Train;
} // namespace openrts::simulation

namespace openrts::viewer {

class TrainView;

class GameModWorld final : public mods::WorldData, public mods::World {
public:
    // Where it reads from, each asked anew (they come as the scene loads).
    struct Sources {
        std::function<const TrainView*()> trains;
        std::function<simulation::TrackNetwork*()> network;
        std::function<const simulation::SignalSystem*()> signals;
        std::function<const std::map<std::uint32_t, std::string>*()> signal_names;
        formats::RoutePosition origin;
        std::function<formats::RouteGeo()> geo; // where the route is on the globe
        std::string route; // its folder
        // A network game: the trains are the server's. The players' mods
        // read them by the server's numbers and their cars by their lasting
        // numbers (protocol v2's train_structure), as the server's mods do.
        bool networked = false;
        struct ServerTrain {
            std::uint32_t number{};          // the server's
            std::uint64_t local{};           // in TrainView, 0 not on the track here
            std::vector<std::uint64_t> cars; // lasting numbers, head to rear
            bool his = false;                // he drives it (his own, or at its controls)
        };
        std::function<std::vector<ServerTrain>()> server_trains;
        // Single player: a train of this game by its id, to point a car at
        // its own data (car:SetData, simulation/car_data.hpp); null none.
        std::function<simulation::Train*(std::uint64_t)> train_to_change;
        // Single player: the mods' say on a train about to be made
        // (trains.Spawning): the game's server side's host; null none.
        std::function<void(mods::TrainDraft&)> spawning;
    };
    explicit GameModWorld(Sources sources) : sources_(std::move(sources)) {}

    // The window's clock this frame (ClockControls: the season 0..3, the
    // weather 0 clear, 1 snow, 2 rain, 3 a thunderstorm): read, and in
    // single player set by world.SetWeather and SetSeason.
    void set_clock(int* season, int* weather) noexcept {
        season_ = season;
        weather_ = weather;
    }

    // mods::WorldData
    [[nodiscard]] mods::RouteInfo route() const override;
    [[nodiscard]] mods::WeatherData weather() const override;
    [[nodiscard]] std::vector<mods::TrainData> trains() const override;
    [[nodiscard]] std::vector<mods::CarComponentSpec> car_components(const mods::CarData& car) const override;
    [[nodiscard]] std::optional<mods::CarEngineState> car_engine_state(const mods::CarData& car) const override;
    [[nodiscard]] std::optional<core::json5::Value> car_data(const mods::CarData& car, std::string_view path, std::string& error) const override;
    [[nodiscard]] std::vector<mods::PlayerData> players() const override;
    [[nodiscard]] std::uint64_t local_player() const override { return 1; }
    [[nodiscard]] std::vector<mods::SwitchData> switches() const override;
    [[nodiscard]] std::vector<mods::SignalData> signals() const override;
    [[nodiscard]] std::vector<mods::PlatformData> platforms() const override;
    [[nodiscard]] std::optional<mods::TrackPlace> locate(const mods::Point& point) const override;
    [[nodiscard]] std::optional<double> ground_height(double x, double z) const override;
    [[nodiscard]] std::optional<std::pair<double, double>> lat_lon(const mods::Point& point) const override;
    bool message(std::uint64_t player, const std::string& text, const std::string& kind, std::string& error) override;

    // mods::World: single player's server side (the clock's own commands
    // are GameMods').
    mods::Outcome apply(const mods::Command& command) override;

    // A network game: what the server set for the cars alone (its mods'
    // car:SetData and trains.Spawning, a placement's kept data), as the
    // servers' host has it this frame. Set the same on this game's trains,
    // so one this computer computes runs on the server's values; a car that
    // comes later (a train new here, a player who joined after the values
    // were set) gets them as soon as it is on the track here.
    void server_car_data(const std::vector<mods::ModHost::CarDataSetInfo>& sets);
    // A train about to be made by this game (TrainView): its cars' data
    // made ready and the train built, by the steps the server takes
    // (mods/train_spawn.hpp). A network game's trains are the server's: it
    // asked its mods, and what it set comes with server_car_data; the train
    // is built from its files here.
    [[nodiscard]] mods::SpawnOutcome spawn(const mods::SpawnTrain& train, const mods::SpawnBuild& build);
    // What is set for a car of this game's train over its file's values,
    // for a person to read (the car's inspector): each field's value in the
    // file, the one in force and who set it.
    [[nodiscard]] std::vector<simulation::CarDataStore::Row> car_overrides(const simulation::Train& train, std::size_t car) const;

private:
    // A network game's car by its lasting number: its train here and its place in it.
    struct LocalCar {
        const simulation::Train* train = nullptr;
        std::size_t index{};
    };
    [[nodiscard]] std::optional<LocalCar> local_car(const TrainView& view, const mods::CarData& car) const;

    Sources sources_;
    // What is set for a car alone: single player's by the car's id; a
    // network game's by its lasting number, as the server sent it.
    simulation::CarDataStore car_data_;
    struct ServerSet {
        std::string fields, by;
        bool set = false; // on a car here
    };
    std::map<std::uint64_t, ServerSet> server_sets_;
    int* season_ = nullptr;
    int* weather_ = nullptr;
};

} // namespace openrts::viewer
