// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The trains whose locomotives run legacy RTS DLLs, driven through the DLL
// host (docs/car-architecture.md, step 5 part 3): owns the LegacyConsist,
// puts its controllers on the DLL engines, enters the player's locomotive,
// steps the host before the simulation and hands out each train's sound
// triggers. No window and no keys: the viewer's LegacyCab is the cab's input
// over it (keys, the mouse, a helper's hand); a server can hold one alone.

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include <openrts/core/vfs.hpp>
#include <openrts/simulation/train.hpp>
#include <openrts/trainplugin/dll_world.hpp>
#include <openrts/trainplugin/legacy_consist.hpp>

namespace openrts::trainplugin {

// A car as the game knows it: its definition, TRAINSET folder, the .con UiD
// the DLLs see, and its key (unique in the game: it follows the car through
// couplings).
struct LegacyCarRef {
    const formats::WagonDefinition* definition = nullptr;
    std::string folder;
    std::uint32_t uid{};
    std::uint32_t key{};
};

class LegacyDriver {
public:
    // nullptr when no car has a DLL (`status` empty) or the DLLs cannot run
    // (`status` says why). `start_state`: the DLLs' Init state as an
    // activity's TrainState (0 cold, 1 on, 3 running), -1 running.
    // `route`: for the library sounds RTS finds in the route's SOUND first
    // (ROUTEFORWAGON). `fresh`: a train just made (loaded, put back): its air
    // as RTS's (empty cars, the pressures Init writes, then every car the
    // player's engine's); else the train keeps its own.
    [[nodiscard]] static std::unique_ptr<LegacyDriver> attach(const core::Vfs& vfs, const std::vector<LegacyCarRef>& cars,
                                                              simulation::Train& train, std::string& status, int start_state = -1,
                                                              const core::VirtualPath* route = nullptr, bool fresh = false);

    // Before the trains step: one round trip with the host. Several trains:
    // the player's first, then the parts cut off from it (as the last
    // reconsist ordered them); per train what its cars' DLLs posted to the
    // exterior SMS, the cab's, and each AuxLibrary's own (`aux[car][library]`).
    // GM_SMS_POST goes into every car's exterior. False: the host stopped
    // (error()).
    struct Triggers {
        std::vector<std::vector<std::uint32_t>> exterior, cab;
        std::vector<std::vector<std::vector<std::uint32_t>>> aux;
    };
    bool step(const std::vector<const simulation::Train*>& trains, std::vector<Triggers>& posted);
    // Cars coupled on or cut off: the host's trains as they are now (the
    // player's first). The DLLs keep their state and regroup; the player's
    // train's DLL engines get their controllers. False: the host failed.
    bool reconsist(const core::Vfs& vfs, const std::vector<std::vector<LegacyCarRef>>& trains,
                   const std::vector<simulation::Train*>& sims);
    // The player takes locomotive `car`: Init, ChangeLoco, the groups.
    // `state`: an activity's TrainState for its Init (0 cold, 1 on), -1 running.
    bool enter(std::size_t car, const simulation::Train& train, int state = -1);

    // What the DLLs and the host said since the last call, an entry each
    // (the host's messages, the DLLs' ShowMessage texts; what it said on a
    // switch worked or a drag through consist() too).
    [[nodiscard]] std::vector<std::string> take_log();

    [[nodiscard]] LegacyConsist& consist() noexcept { return *consist_; }
    [[nodiscard]] const LegacyConsist& consist() const noexcept { return *consist_; }
    // What the DLLs see of the world, set before each step (feed_route, the
    // caller's time and keys).
    [[nodiscard]] LegacyWorld& world() noexcept { return world_; }
    [[nodiscard]] const LegacyWorld& world() const noexcept { return world_; }
    // The route's part of world() for the driven train (DllWorldFeed).
    void feed_route(const DllRoute& route, const DllTrainPlace& place) { feed_.feed(world_, route, place); }
    [[nodiscard]] const DllWorldFeed& route_feed() const noexcept { return feed_; }

    // The car's SMS Var1..Var8 (exterior, cab, an AuxLibrary's own) the DLL
    // set, if any (train 0: the player's).
    [[nodiscard]] const std::array<float, 8>* sound_variables(std::size_t train, std::size_t car) const;
    [[nodiscard]] const std::array<float, 8>* cab_sound_variables(std::size_t car) const;
    [[nodiscard]] const std::array<float, 8>* aux_sound_variables(std::size_t train, std::size_t car, std::size_t library) const;

private:
    LegacyDriver() = default;
    void say(std::string text);

    std::unique_ptr<LegacyConsist> consist_;
    LegacyWorld world_;
    DllWorldFeed feed_;
    std::vector<std::string> log_;
};

} // namespace openrts::trainplugin
