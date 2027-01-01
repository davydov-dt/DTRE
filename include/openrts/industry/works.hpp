// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Works (docs/cargo.md, "Works"; a tester's wish, 2026-12-30): places of a
// route that use what is brought and make products of it. Five cars of logs
// unloaded, four of lumber and one of woodchips to be loaded. Who brings
// and takes what is a plan (WorksPlan, works.json5): the route's own file,
// or the server's host's. Set up on the route (set_up_works) each works has
// its pickups and a stock of every cargo its recipes name (WorksStocks): a
// pickup of its loads these from the stock and no more, the rest of the
// world's pickups never run out, as in RTS. The server keeps the stocks of
// a network game, the game its own.

#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <openrts/core/vfs.hpp>
#include <openrts/core/virtual_path.hpp>
#include <openrts/industry/stores.hpp>

namespace openrts::industry {

struct RouteIndustries;

// --- The plan, as it is written

// Several cargoes counted as one: «лес круглый» is nine models of
// RTSObjects.dat.
struct CargoGroup {
    std::string id;
    std::string name;                 // as shown; "": the id
    std::vector<std::string> cargoes; // kinds' ids and cargo objects'
};

struct WorksPlan {
    struct Part {
        std::string cargo; // a group's id, a kind's (coal) or a cargo object's
        double mass{};     // kg
    };
    struct Recipe {
        std::vector<Part> takes, gives; // no takes: it makes them of nothing (a quarry); no gives: it burns them (a power station)
        double seconds{};
    };
    struct Works {
        std::string name;
        std::vector<std::string> places; // industries of the route (Industry::key, or as the programs show them)
        std::vector<Recipe> recipes;
        std::vector<Part> stock;         // what it has to begin with
    };
    std::vector<CargoGroup> groups;
    std::vector<Works> works;
};

// The time of a recipe that gives none: a car of 60 t in a quarter of an hour.
[[nodiscard]] double usual_seconds(const WorksPlan::Recipe& recipe) noexcept;
[[nodiscard]] std::optional<WorksPlan> parse_works(std::string_view text, std::string* error = nullptr);
[[nodiscard]] std::string write_works(const WorksPlan& plan); // for a person to read and change
// openRTS's groups (GLOBAL/OPENRTS/INDUSTRY/cargoes.json5) and the route's
// own works.json5 beside its .trk (openrts_works.json5). `problems`: a line
// each about what could not be read.
[[nodiscard]] WorksPlan load_works(const core::Vfs& vfs, const core::VirtualPath& route, std::vector<std::string>* problems = nullptr);

// --- On the route

struct Works {
    std::string name;
    struct Pickup {
        std::int32_t tile_x{}, tile_z{}; // its world file and UiD
        std::uint32_t uid{};
        double x{}, z{};                 // m east and north of the middle of the tile 0,0: the track at it
        [[nodiscard]] bool is(const std::int32_t tx, const std::int32_t tz, const std::uint32_t id) const noexcept {
            return tile_x == tx && tile_z == tz && uid == id;
        }
    };
    std::vector<Pickup> pickups;
    struct Cargo {
        std::string id;                 // as the plan names it, lower case
        std::string name;               // a group's or an object's; "" a kind: the game has its name
        std::vector<std::string> loads; // the kinds and objects that are it, lower case
        bool taken = false, made = false;
        double mass{};                  // there now, kg
    };
    std::vector<Cargo> cargoes;
    struct Recipe {
        struct Part {
            std::size_t cargo{}; // of `cargoes`
            double mass{};
        };
        std::vector<Part> takes, gives;
        double seconds{};
        double pace{}; // of its full pace, 0..1, the last time it ran
    };
    std::vector<Recipe> recipes;
};

// The plan's works on this route. One with a place or a cargo that is not
// there is left out, with the reason in `problems` (a line each).
[[nodiscard]] std::vector<Works> set_up_works(const WorksPlan& plan, const RouteIndustries& route, std::vector<std::string>* problems = nullptr);

// The route's industries with these works at their places (Industry::at_works)
// and none at any other: where a car goes.
[[nodiscard]] std::shared_ptr<const RouteIndustries> with_works(const std::shared_ptr<const RouteIndustries>& route, const std::vector<Works>& works);

class WorksStocks {
public:
    WorksStocks() = default;
    explicit WorksStocks(std::vector<Works> works) : works_(std::move(works)) {}

    // A car this near a works' pickup was worked by it, when nobody said by which, m.
    static constexpr double reach = 200.0;

    [[nodiscard]] bool empty() const noexcept { return works_.empty(); }
    [[nodiscard]] const std::vector<Works>& works() const noexcept { return works_; }
    [[nodiscard]] std::optional<std::size_t> at(std::int32_t tile_x, std::int32_t tile_z, std::uint32_t uid) const noexcept;
    // The works whose cargo such a load is (its index in Works::cargoes); nullopt: none of its.
    [[nodiscard]] std::optional<std::size_t> cargo(std::size_t works, std::string_view load) const;
    // Nothing else is loaded or unloaded at its places. Not said of a loaded
    // file's own cargo nobody has named ("unnamed"): it may be its.
    [[nodiscard]] bool refuses(std::size_t works, std::string_view load) const;

    // A car's loads were `before` and are `now`, worked at that works: what
    // came off it is there now, what it took is not. A loaded file's own
    // cargo nobody has named ("unnamed") is its raw material, when it takes one alone.
    bool worked(std::size_t works, std::span<const StoreLoad> before, std::span<const StoreLoad> now);
    // The same for a car at x, z: by the nearest of the works with such a cargo.
    bool worked_near(double x, double z, std::span<const StoreLoad> before, std::span<const StoreLoad> now);
    void set(std::size_t works, std::size_t cargo, double mass);
    void run(double seconds);

    // The open stores of a works' cargo by its pickups are as full as its
    // stock; true for each such one.
    std::vector<bool> fill(StoreStocks& stores) const;

    // The stocks alone, to be kept: {works: {"<name>": {<cargo>: <t>}}}. Read
    // into these works; what is not theirs is dropped.
    [[nodiscard]] std::string text() const;
    bool read(std::string_view text, std::string& error);
    // All of it, for a player's game.
    [[nodiscard]] std::string whole() const;
    [[nodiscard]] static std::optional<WorksStocks> from_whole(std::string_view text);

private:
    bool move(std::size_t works, std::string_view load, double mass); // less than 0: out of it
    std::vector<Works> works_;
};

// "unnamed" (server::IndustryStats::unnamed_cargo): a loaded file's own cargo.
inline constexpr std::string_view unnamed_load = "unnamed";

} // namespace openrts::industry
