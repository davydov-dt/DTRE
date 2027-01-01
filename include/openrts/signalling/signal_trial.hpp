// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// A signal of a line tried out (docs/native-signalling-implementation.md, "The map's author"): a route set from it with
// so many blocks free past it, and what every signal shows then. The map editor's «Проверить»: the interlocking is the
// game's own (world.hpp), alone on its line, with nobody else at it; nothing is written down and no train runs. A block
// taken is a train standing in it.
//
// What is free ahead is counted from signal to signal: 0, the way right past the signal is taken; 1, it is free and the
// next signal is closed; 2, the next one is open to a closed one, and so on. The next signals of the station are opened by
// routes of their own, the main ones, out of the station where they lead there.

#include <openrts/signalling/route_line.hpp>
#include <openrts/signalling/world.hpp>

#include <memory>
#include <string>
#include <vector>

namespace openrts::signalling {

class SignalTrial {
public:
    explicit SignalTrial(std::shared_ptr<const RouteLine> line);

    // Where a route leads from the signal: the main way to each end, trains first.
    struct End {
        RouteId route = RouteId::none;
        RouteKind kind = RouteKind::train;
        std::string name;                    // "3П", "Титаровка"
        SectionId section = SectionId::none; // the track, or the first of the stretch
    };
    [[nodiscard]] std::vector<End> ends(SignalId start) const;
    // The end that lies on this edge of the graph (a click on the track): the shortest route from the signal that ends
    // there, or runs over it. None: no route goes there.
    [[nodiscard]] RouteId route_to(SignalId start, std::uint32_t edge) const;

    // A signal is looked at with nothing set: it shows what it shows by itself.
    void look(SignalId start);
    // The route set and the blocks laid free past it. False: error() says why it cannot be, in the interface's language.
    bool set(RouteId route);
    void set_ahead(int blocks);
    void clear();

    [[nodiscard]] const RouteLine& line() const noexcept { return *line_; }
    [[nodiscard]] SignalId start() const noexcept { return start_; }
    [[nodiscard]] RouteId route() const noexcept { return route_; }
    [[nodiscard]] int ahead() const noexcept { return ahead_; }
    // How many blocks there are to lay free past the signal, up to three; a shunting route has none.
    [[nodiscard]] int most_ahead() const noexcept { return most_; }
    [[nodiscard]] const std::string& error() const noexcept { return error_; }
    // Null before a signal is picked.
    [[nodiscard]] const World* world() const noexcept { return world_.get(); }
    // The signals the train meets, the first of them start(): what they show is why it shows what it does.
    [[nodiscard]] const std::vector<SignalId>& met() const noexcept { return met_; }
    // Why the signal shows what it shows: one line in the interface's words.
    [[nodiscard]] std::string why(SignalId signal) const;
    // Changes with every new state (what is drawn by it is drawn anew).
    [[nodiscard]] std::uint64_t revision() const noexcept { return revision_; }

private:
    void run();
    // The sections from a signal to the next one the same way; empty: the line ends. `next`: that signal.
    [[nodiscard]] std::vector<SectionId> block(SignalId from, RouteId route, SignalId& next) const;
    [[nodiscard]] RouteId onward(SignalId from) const;
    [[nodiscard]] bool settle(int ticks, const Field& field, SignalId until);

    std::shared_ptr<const RouteLine> line_;
    std::unique_ptr<World> world_;
    SignalId start_ = SignalId::none;
    RouteId route_ = RouteId::none;
    int ahead_ = 1;
    int most_ = 0;
    std::string error_;
    std::vector<SignalId> met_;
    std::uint64_t revision_ = 0;
};

} // namespace openrts::signalling
