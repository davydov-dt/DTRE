// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// What the dispatchers' consoles are told of a train's cars and locomotives
// for its card (signalling/train_papers.hpp): the game's own knowledge of each car,
// what a dispatcher wrote over it, and the locomotives' runs in this session.
// Kept in memory as the graph's marks are: a server started anew has none.
// It knows no game: signalling_route_host.cpp gives it what the server has.

#include <openrts/formats/rolling_stock.hpp>
#include <openrts/signalling/train_papers.hpp>
#include <openrts/signalling/session.hpp>

#include <array>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace openrts::server {

// A car's kind by its files: "locomotive", "motor", "tender", "passenger", and
// for a freight car the loading type the content's names carry (RTSCargo.dat's
// WagonTypes go by the same words: *Hopper*, *Gondola*): "hopper", "gondola",
// "boxcar", "tanker", "flatcar", "dumpcar", "isothermic", "mail". Empty: the
// files do not say. By the word in the car's file, else by its model (13-401)
// or its number of eight figures.
[[nodiscard]] std::string car_kind(const formats::WagonDefinition* definition, std::string_view file);
// A car's number: the eight digits that stand by themselves in one of its names (its file's first).
[[nodiscard]] std::string car_number(std::string_view file, std::string_view name);
// A cargo that is dangerous whatever is carried under that name: oil and what is made of it, spirit, gas.
[[nodiscard]] bool dangerous_cargo(std::string_view cargo);

class TrainSheets {
public:
    struct Load {
        std::string cargo; // the kind's id
        std::string name; // empty: nobody said which cargo it is
        double mass_kg = 0.0;
        bool own = false; // the loaded file's own cargo (IndustryStats::Load::own)
    };
    // A car as the game has it now.
    struct Car {
        std::uint64_t id = 0;
        const formats::WagonDefinition* definition = nullptr;
        std::string file;
        std::vector<Load> loads;
        std::string destination, tracks; // where it goes to be worked
        std::uint8_t action = 0;
    };
    struct Loco {
        std::uint64_t id = 0;
        std::string name;
    };

    // A train as it stands, with its locomotives. `at_s`: seconds after the session's start.
    void look(std::uint64_t train, const std::string& number, const std::vector<std::uint64_t>& locos, double at_s);
    void ran(std::uint64_t train, double metres);
    // It appeared at, came to, left or passed a station.
    void event(const signalling::GraphEvent& event, const std::string& station);
    // Those not seen for `seconds` are forgotten with what was written of them.
    void forget(double at_s, double seconds = 600.0);

    // What a dispatcher writes; `cars`: the train's now, from the head. The refusal; empty: written.
    [[nodiscard]] std::string write(const signalling::PapersAsk& ask, const std::vector<Car>& cars, double at_s);
    [[nodiscard]] signalling::TrainPapers cars(std::uint64_t train, const std::vector<Car>& cars) const;
    [[nodiscard]] signalling::TrainPapers locos(std::uint64_t train, const std::vector<Loco>& locos) const;

private:
    struct Written {
        std::array<std::string, signalling::car_fields> texts;
        std::string code; // of the cargo written, if it was by a code
        double seen_s = 0.0;
    };
    struct Engine {
        std::string depot;
        double metres = 0.0;
        std::vector<signalling::LocoTrip> trips;
        double trip_metres = 0.0; // the last trip's
        std::uint64_t train = 0;
        std::string number;
        std::string station; // the last it was at
        double seen_s = 0.0;
    };
    struct Train {
        std::vector<std::uint64_t> locos;
        std::string from, to;
        double seen_s = 0.0;
    };
    std::map<std::uint64_t, Written> written_;
    std::map<std::uint64_t, Engine> engines_;
    std::map<std::uint64_t, Train> trains_;
};

// A cargo is written by its ЕТСНГ code (etsng/etsng.hpp) or by words: words that are a code are it (a console
// that knows no codes), and the name is the classifier's, as much of it as is kept. A code of a newer edition than
// this program's stays with the console's words for it.
void name_by_code(signalling::PapersAsk& ask);

// Its revision: the same text has the same one.
[[nodiscard]] std::uint64_t papers_revision(const signalling::TrainPapers& consist);

} // namespace openrts::server
