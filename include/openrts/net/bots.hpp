// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Headless players over the real protocol and sockets, and a slow link
// between clients and a server (docs/net-protocol-v2.md item 16, step 1):
// the measure of each step of the network's rework. `openrts-bots` runs
// them against a server; `openrts.net_bots` against one on the loopback.

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <openrts/net/connection.hpp>

namespace openrts::net {

// A TCP relay that holds every byte a while each way: `delay_ms` plus up to
// `jitter_ms` (never out of order), at most `bytes_per_second` (0: no cap).
// TCP loses nothing, so a bad link shows as delays, jitter and stalls.
class LinkProxy {
public:
    struct Options {
        std::string target;        // the server, host:port
        int delay_ms = 0;
        int jitter_ms = 0;
        std::size_t bytes_per_second = 0;
        bool local = true;         // listens on 127.0.0.1 alone
        std::uint16_t port = 0;    // 0: any free one
    };
    LinkProxy();
    ~LinkProxy();
    LinkProxy(const LinkProxy&) = delete;
    LinkProxy& operator=(const LinkProxy&) = delete;
    // Listens; false and `error` when it cannot.
    bool start(const Options& options, std::string& error);
    [[nodiscard]] std::uint16_t port() const noexcept;
    // Connections relayed since the start, bytes each way.
    [[nodiscard]] std::size_t connections() const noexcept;
    [[nodiscard]] std::uint64_t bytes_up() const noexcept;
    [[nodiscard]] std::uint64_t bytes_down() const noexcept;
    // A stall (tests of a link that lost its way for a while): nothing
    // passed on up (client to server) and/or down while held; what waits
    // goes on once let go. Every connection, those to come too.
    void hold(bool up, bool down) noexcept;
    void stop();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

struct BotOptions {
    std::string address;         // the server (or a LinkProxy), host:port
    std::string prefix = "bot";  // nicks: prefix and a number from 1
    std::size_t count = 1;
    Protocol protocol = Protocol::automatic;
    int timeout_ms = 10000;      // each login's
    // Engineers (protocol v2 step 3): a bot given a train the server runs
    // sits at its controls as the game's client does: it says the car it
    // is in (helper_input watch, every second: the server sends that cab
    // while it hears it) and puts its hand on a control every
    // `hand_every_ms` (operate on a control no cab has, 0xFFFFFFF0: the
    // whole way to the DLLs and back, nothing changed in the train).
    bool drive = false;
    int hand_every_ms = 200;
    // Cameras (2026-12-25): each bot says where its camera is as the game
    // does (player_pos four times a second while it moves, every 5 s
    // anyway; riding, its place in the car too, revision 4): a driving bot
    // rides its train, the others watch a train each, the trains shared out
    // in turn. As the game, such a bot asks for a train's look when the
    // train comes within 2.9 km of its camera after being 3 km off.
    // `place`: a place of the track in the world (the tool gives it from the
    // route's track database); without it no bot has a camera.
    bool camera = false;
    struct WorldPlace {
        std::int32_t tile_x{}, tile_z{};
        double x{}, y{}, z{};
    };
    std::function<std::optional<WorldPlace>(std::uint32_t node, float offset)> place;
    // The check (BotSwarm::check): each bot keeps every train's place and
    // its cars' looks as they come.
    bool check = false;
};

// BotSwarm::check: what the bots hold against the world a player joining
// now is given (the server's own keeping). A train's place: where its rear
// end stands (the same node, offset and way for one standing; one moving
// within what it runs in 2 s, told only with BotOptions::place). A look:
// what the server keeps of a car (its state, view, lights, the exterior
// sound's state and values, the doors) byte for byte. Counted lost: off in
// two worlds taken 2 s apart, the bot's own unchanged between them (what
// is on its way or changes all the time is not).
struct BotCheck {
    bool done = false;         // both worlds taken
    std::size_t bots{};        // the bots compared
    std::size_t trains{};      // the trains of the second world
    std::size_t places{};      // places compared (bots x trains)
    std::size_t places_moving{}; // of them of moving trains (their tolerance, or not compared without BotOptions::place)
    std::size_t places_lost{};
    std::size_t trains_missing{}; // trains of the world a bot does not have
    std::size_t looks{};       // looks compared (bots x looks kept)
    std::size_t looks_far{};   // not compared: beyond the bot's camera's range
    std::size_t looks_lost{};
    std::vector<std::string> problems; // the first few, "botN: train T: what"
    [[nodiscard]] bool ok() const noexcept { return done && places_lost == 0 && trains_missing == 0 && looks_lost == 0; }
};

struct BotReport {
    std::size_t logged_in{};  // logged in and not gone
    std::size_t protocol2{};  // of them by protocol 2
    std::size_t in_world{};   // have taken the world
    std::size_t gone{};       // lost the connection after the login
    std::size_t failed{};     // could not log in
    double ping_median_ms = -1.0; // the bots' last round trips (protocol 2)
    double ping_worst_ms = -1.0;
    std::size_t structures{};     // train structures held, all bots together
    std::uint64_t packages{};     // RTS packages received, all bots together
    std::uint64_t messages{};     // protocol 2's own messages received
    // BotOptions::drive: the bots at the controls of a train the server
    // runs, their hands sent, the cabs and the places of their own trains
    // that came back.
    std::size_t driving{};
    std::uint64_t hands{};
    std::uint64_t cabs{};
    std::uint64_t own_places{};
    // BotOptions::camera: the bots with a camera, their places sent, the
    // looks they asked for (a train near again).
    std::size_t cameras{};
    std::uint64_t camera_places{};
    std::uint64_t looks_asked{};
    // Step 2 (revision 3): the bots that took the world as one message
    // (World), from asking to having it (s: median, worst) and the largest
    // (bytes). The server's clock: the bots that know it, how far it may be
    // off at most (the worst half round trip of their best pongs, ms), and
    // the worst offset found (ms): against a server on this computer (one
    // steady clock: the truth is 0) its error.
    std::size_t by_world{};
    double join_median_s = -1.0, join_worst_s = -1.0;
    std::size_t world_bytes{};
    std::size_t clock_ready{};
    double clock_error_worst_ms = -1.0;
    double clock_offset_worst_ms = -1.0;
    std::vector<std::string> problems; // the first few, "botN: what"
};

// Bots that log in (protocol 2 by default), come in without a train (an
// openRTS server lets an openRTS player watch), take the world and keep
// reading: they answer pings, keep the trains' structures, ask again for
// those a digest says they lack, as the game's client does.
class BotSwarm {
public:
    explicit BotSwarm(BotOptions options);
    ~BotSwarm();
    BotSwarm(const BotSwarm&) = delete;
    BotSwarm& operator=(const BotSwarm&) = delete;
    // Logs every bot in, each from its own thread; returns when all have
    // logged in or failed.
    void start();
    // Reads what came for every bot and answers; call often (every 10 to
    // 50 ms).
    void step();
    [[nodiscard]] BotReport report() const;
    // BotOptions::check: takes the world twice, 2 s apart, as a player
    // joining then (a bot of its own each time) and compares; some 4 s, the
    // bots stepped meanwhile.
    [[nodiscard]] BotCheck check();
    void stop();

private:
    struct Bot;
    // One bot's turn: what came for it read and answered.
    void advance(Bot& bot, double now, std::size_t index);
    BotOptions options_;
    std::vector<std::unique_ptr<Bot>> bots_;
};

} // namespace openrts::net
