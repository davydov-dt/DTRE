// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// A train's cars made ready before the train is built (docs/mods-api.md
// §6.5, trains.Spawning): the one way of the server (GameServer::add_train)
// and of single player (the game's TrainView), so the two never drift apart.
//
//  1. Each car is its file's again; then what a saved placement kept for it.
//  2. The mods' say (trains.Spawning): they read and set the cars' data,
//     Spawn fields too; every value is checked as it is set, a refused one
//     is the mod's error and the car keeps what it had.
//  3. The caller builds the train from the cars as they stand (`build`):
//     that is the check that the train can be made at all.
//  4. It did not build and the mods changed something: their changes are
//     dropped (the cars as after step 1) and it is built again; the outcome
//     says so.
//  5. Not built either way: nothing is kept for its cars.

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include <openrts/formats/rolling_stock.hpp>
#include <openrts/mods/world_data.hpp>
#include <openrts/simulation/car_data.hpp>

namespace openrts::mods {

struct SpawnCar {
    // The car in the store: its lasting number (the server), its id (single player).
    std::uint64_t number{};
    // As its file has it; null: a car without data (nothing is set for it).
    const formats::WagonDefinition* file = nullptr;
    std::string name;     // "folder\\name.wag": the mods see it
    bool flipped = false;
    std::string kept;     // what a saved placement kept for it: "{...}", "" none
};

struct SpawnTrain {
    std::uint32_t number{};
    std::string name;
    std::string kind = "static"; // player, static, traffic, loose
    std::vector<SpawnCar> cars;  // head to rear
};

struct SpawnOutcome {
    bool built = false;
    bool changed = false;      // the mods set or reset something
    bool without_mods = false; // their changes did not build: built as the files and the placement have it
    std::string error;         // not built: why
    std::string refused;       // why the mods' version did not build (without_mods)
    std::vector<std::string> notes;    // a placement's kept values refused, in the interface language
    std::vector<std::uint64_t> touched; // the cars whose own data was set or dropped here
};

// The mods' say: ModHost::train_spawning of the side that runs the trains.
using SpawnAsk = std::function<void(TrainDraft&)>;
// The train built from its cars as they stand, head to rear: a car's own
// copy when something is set for it, else its file's (null as given).
// False and `error`: it cannot be made. Called once, or twice (step 4).
using SpawnBuild = std::function<bool(const std::vector<const formats::WagonDefinition*>& cars, std::string& error)>;

// Why a value was refused, in the interface language: the same words on the
// server and in the game.
[[nodiscard]] std::string car_data_refusal(const simulation::CarDataResult& result, std::string_view path);

// `ask` empty: nobody is asked (a network game's player: the server did).
SpawnOutcome spawn_train(simulation::CarDataStore& store, const SpawnTrain& train, const SpawnAsk& ask, const SpawnBuild& build);

} // namespace openrts::mods
