// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The АРМ's connection to an openRTS server (docs/native-signalling-implementation.md,
// "A program of its own"): a dispatcher's console's login in protocol v2 and
// the wire the consoles' session goes by (signalling/sim/remote.hpp, the
// messages 48 to 79 of net/v2/signalling.hpp). The login is made on a thread
// of its own: the window does not wait for the network.

#include <openrts/dispatch/workplace.hpp>
#include <openrts/signalling/sim/remote.hpp>

#include <memory>
#include <string>

namespace openrts::arm {

using dispatch::ServerAsk;

// The workplace's connection (dispatch/workplace.hpp) as this program makes it.
class ServerLink final : public dispatch::ServerConnection {
public:
    explicit ServerLink(ServerAsk ask);
    ~ServerLink() override;
    ServerLink(const ServerLink&) = delete;
    ServerLink& operator=(const ServerLink&) = delete;

    [[nodiscard]] State state() const override;
    // failed: why the server did not take the console; lost: how the connection ended.
    [[nodiscard]] std::string error() const override;
    [[nodiscard]] std::string address() const override { return ask_.address; }
    // Once up: the wire for a sim::RemoteLink (the link stays this object's).
    [[nodiscard]] std::unique_ptr<signalling::sim::Wire> wire() override;
    // The server's answer time, ms (below zero: not measured yet).
    [[nodiscard]] double round_trip_ms() const override;
    // The selector's voice: the game's voice package (net/voice.hpp) with
    // its selector's mark, by UDP when the connection has it, else TCP.
    void send_voice(const dispatch::VoicePacket& packet) override;
    [[nodiscard]] std::vector<dispatch::VoicePacket> take_voice() override;

    struct Shared;

private:
    ServerAsk ask_;
    std::shared_ptr<Shared> shared_;
};

} // namespace openrts::arm
