// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <openrts/net/wire.hpp>

// The dispatchers' consoles on the server (docs/native-signalling-implementation.md,
// "A program of its own", "Network"; docs/server.md, "The АРМ's line"): a
// line of the interlocking's library kept by the server for the consoles that
// log in as dispatchers (openrts-arm, protocol v2's messages 48 to 79).
//
// Today the line is a trainer's: a file of stations' diagrams with its own
// trains (--signalling-line), not the route's track; the route's stations
// come with their derivation from the track database (the plan's stages 1,
// 1a and 3). The interlocking, the seats and the session are the ones that
// stay: signalling/sim/room.hpp.
namespace openrts::signalling::sim {
class Room;
}

namespace openrts::server {

class GameServer;

class SignallingHost {
public:
    // Null and `error` when the line's file does not read. `trainer`: every
    // console may use the trainer's menu and run its time.
    [[nodiscard]] static std::unique_ptr<SignallingHost> start(GameServer& game, const std::filesystem::path& line, bool trainer, std::string& error,
                                                              std::vector<std::string>& lines);
    ~SignallingHost();
    SignallingHost(const SignallingHost&) = delete;
    SignallingHost& operator=(const SignallingHost&) = delete;

    // After the game's tick: who came and went, the line's time (it stands
    // while no console is on the line), what goes out.
    void step(double real_seconds);
    // The server's own console: "signalling", "signalling pause|go|speed <n>|restart".
    [[nodiscard]] std::string command(const std::vector<std::string>& words);
    [[nodiscard]] signalling::sim::Room& room() noexcept { return *room_; }

private:
    explicit SignallingHost(GameServer& game);
    void message(std::uint32_t user, std::uint32_t type, net::ByteView body);

    GameServer& game_;
    std::unique_ptr<signalling::sim::Room> room_;
    double people_at_ = 0.0; // the consoles gone are looked for twice a second
    double clock_ = 0.0;
    std::uint64_t sent_ = 0, sent_bytes_ = 0, taken_ = 0;
};

} // namespace openrts::server
