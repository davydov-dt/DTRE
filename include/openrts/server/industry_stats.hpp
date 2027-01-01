// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The industry's statistics of a network game (docs/server.md, "Industry
// statistics"): what each player loaded and unloaded at the pickups (the
// cars' loads as his openRTS sends them, 0x461C), the loaded cars his
// trains moved and their tonne-kilometres, by cargo. The server feeds it
// and keeps it in its data over a restart.

#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>

namespace openrts::server {

struct CargoMass {
    double loaded_kg{};
    double unloaded_kg{};
};

// One player's (or everyone's) work.
struct IndustryRecord {
    double loaded_kg{};
    double unloaded_kg{};
    std::uint32_t cars_loaded{};   // empty cars he began to load
    std::uint32_t cars_unloaded{}; // cars he emptied
    // Loaded cars his trains ran IndustryStats::moved_metres or more, each
    // loading once (a car loaded again counts again).
    std::uint32_t cars_moved{};
    double tonne_km{}; // the loads' tonnes times the kilometres his trains ran them
    double car_km{};   // the loaded cars' kilometres
    std::map<std::string, CargoMass> cargo; // by cargo: a kind's id, a cargo object's id
    void add(const IndustryRecord& other);
};

class IndustryStats {
public:
    // A loaded car run this far in one player's train counts as moved by him.
    static constexpr double moved_metres = 200.0;
    // Less than this on a car is an empty car (kg).
    static constexpr double empty_kg = 1.0;

    struct Load {
        std::string cargo; // a kind's id (coal, ash) or a cargo object's
        double mass_kg{};
        // The loaded file's own cargo (docs/cargo.md), what is left of it: 0
        // it is out. Its cargo: unnamed_cargo until somebody says which.
        bool own = false;
    };
    static constexpr const char* unnamed_cargo = "unnamed";

    // A car's loads now, all of them, as `player`'s openRTS sends them: what
    // grew he loaded, what shrank he unloaded. A car not seen before had
    // `before` (the server's kept loads of it; empty: none).
    void set_loads(std::uint32_t car, std::span<const Load> loads, std::string_view player, std::span<const Load> before = {});
    // The car's loads as the game has them, nothing credited (a car put
    // back loaded, first seen running).
    void know_loads(std::uint32_t car, std::span<const Load> loads);
    [[nodiscard]] bool knows(std::uint32_t car) const { return cars_.contains(car); }
    // A train ran `metres` with these cars, driven by `player` ("": by no
    // player, counted in no one's work).
    void ran(std::span<const std::uint32_t> cars, double metres, std::string_view player);

    [[nodiscard]] const std::map<std::string, IndustryRecord>& players() const noexcept { return players_; }
    [[nodiscard]] IndustryRecord total() const;
    // Grows with every change: the server saves when it moved.
    [[nodiscard]] std::uint64_t changes() const noexcept { return changes_; }
    // When the count began ("2026-12-09 19:00"), as given.
    [[nodiscard]] const std::string& since() const noexcept { return since_; }
    // Everything counted dropped; the cars' loads stay known.
    void clear(std::string since);

    // Plain JSON (other programs read it too): since when and each player's
    // record. The cars are not in it: their ids are this run's.
    [[nodiscard]] std::string json() const;
    bool read_json(std::string_view text, std::string& error);
    // For a spreadsheet (';' between the fields, decimal commas, UTF-8 with
    // its mark): a row a player and the total, then a row a cargo.
    // `cargo_name` names a cargo as the players see it.
    [[nodiscard]] std::string csv(const std::function<std::string(const std::string&)>& cargo_name) const;

private:
    struct Car {
        std::map<std::string, double> loads; // kg by cargo
        double mass_kg{};
        // This loading's run (from empty): metres by player, and the
        // players it counted as moved for.
        std::map<std::string, double> run;
        std::set<std::string> counted;
    };
    [[nodiscard]] static std::map<std::string, double> by_cargo(std::span<const Load> loads);

    std::unordered_map<std::uint32_t, Car> cars_;
    std::map<std::string, IndustryRecord> players_;
    std::uint64_t changes_ = 0;
    std::string since_;
};

} // namespace openrts::server
