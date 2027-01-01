// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The signals of a zone lit by the interlocking (docs/signalling-file.md, "Who lights the signals"): what the model
// says a signal shows (signalling::World), as draw states of the heads that stand for it on the map, and as the RTS
// aspects those lamps mean there. The scripts of these heads are not run meanwhile (SignalSystem::set_answerer); all the
// others, before the zone and past it, run on and read the zone's signals as they read any.
//
// Past the border the other way: a signal of the zone looks at one the map lights. It is read by its lamps
// (signalling::Seen), and of the map's word and the interlocking's the stricter counts.

#include "signalling_masts.hpp"

#include <openrts/signalling/signalling_file.hpp>
#include <openrts/simulation/signal_outcomes.hpp>
#include <openrts/simulation/signals.hpp>

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace openrts::server {

// How a mast shows an aspect of the interlocking's.
struct MastShow {
    enum class Match : std::uint8_t {
        same,     // these very lamps
        closed,   // closed as asked, by the lamps it has for it (blue beside red, red for blue)
        stricter, // it has no such lamps together: the nearest it has that lets no more past
        none,     // nothing of it is so strict (a mast that cannot close): the least it has
    };
    struct Head {
        std::uint32_t head = 0;
        formats::SignalAspect aspect = formats::SignalAspect::stop;
        int draw_state = -1;
        float speed = -1.0f; // m/s, -1 none: as its script leaves it with these lamps
    };
    Match match = Match::same;
    MastLights lights; // what burns
    std::vector<Head> heads;
};
// The mast's heads a zone lights: with its lamps, no route indicators.
class MastChoice {
public:
    MastChoice(const RouteMasts& masts, const simulation::SignalSystem& signals) : masts_(masts), signals_(signals) {}
    [[nodiscard]] std::vector<std::uint32_t> heads(const RouteMasts::Mast& mast) const;
    // By the heads' ways as the switches lie now: of the heads that can show it the one whose way is set.
    [[nodiscard]] MastShow show(const RouteMasts::Mast& mast, signalling::Aspect aspect);
    // Every aspect the interlocking may ask of the signal (the aspect table's words for its kind and its routes).
    [[nodiscard]] std::vector<signalling::Aspect> asked_of(const RouteMasts::Mast& mast) const;

private:
    const std::vector<simulation::SignalOutcome>& outcomes(std::uint32_t head);
    const RouteMasts& masts_;
    const simulation::SignalSystem& signals_;
    std::map<std::pair<const formats::SignalType*, std::uint32_t>, std::vector<simulation::SignalOutcome>> outcomes_; // by the type and its features
};

class SignallingLights {
public:
    // `say`: a line for the server's journal.
    SignallingLights(const signalling::World& world, const signalling::RouteBinding& binding, simulation::SignalSystem& signals,
                     std::vector<signalling::SignallingZone> zones, std::function<void(const std::string&)> say);
    ~SignallingLights(); // every signal back to the map
    SignallingLights(const SignallingLights&) = delete;
    SignallingLights& operator=(const SignallingLights&) = delete;

    struct Zone {
        signalling::SignallingZone zone;
        bool on = false; // openRTS lights it
    };
    [[nodiscard]] const std::vector<Zone>& zones() const noexcept { return zones_; }
    // Why a zone's lights may not go over now; empty: they may. A track of it taken, a route set, a stretch turning.
    [[nodiscard]] std::string busy(std::size_t zone) const;
    // The zone's lights go over at once, whatever stands there: the caller has asked busy().
    void set(std::size_t zone, bool on);

    // Is a signal (of the interlocking, of the game) lit from here.
    [[nodiscard]] bool lights(signalling::SignalId signal) const { return signalling::ix(signal) < mast_of_.size() && mast_of_[signalling::ix(signal)] >= 0; }
    [[nodiscard]] bool lights_unit(std::uint32_t unit) const { return lights(masts_.signal_of(unit)); }

    // Before the interlocking's ticks: the signals the map lights past the borders, as they are seen now.
    void see(std::vector<std::pair<signalling::SignalId, signalling::Seen>>& seen);
    // After them: what has changed is lit.
    void light();

    struct Totals {
        std::size_t zones = 0, signals = 0, heads = 0;    // lit from here
        std::size_t shown = 0;                            // aspects lit since the start
        std::size_t borders = 0, differ = 0, cases = 0;   // signals looked at past a border; those that say another thing than ours now, and since the start
        std::uint64_t steps = 0;
        double ms = 0.0, ms_max = 0.0, first_ms = 0.0;    // see() and light(): the sum, the longest one, the longest of a zone's first ones (every mast lit)
    };
    [[nodiscard]] const Totals& totals() const noexcept { return totals_; }
    [[nodiscard]] std::string status() const;
    // The aspects no mast of the zones can show, a line each.
    [[nodiscard]] std::vector<std::string> unreachable() const;
    [[nodiscard]] std::size_t memory() const;

private:
    struct Lit {
        std::size_t mast = 0; // in masts_
        std::vector<std::uint32_t> heads;
        std::vector<std::pair<std::uint32_t, simulation::UnitMode>> modes; // its units' before, given back with it
        std::optional<signalling::Aspect> shown;
        std::int32_t limit = 0; // the cab's, km/h, of the map's author: past an open signal by the route set (AuthorRules); 0 none
    };
    struct Border {
        signalling::SignalId id = signalling::SignalId::none;
        std::size_t mast = 0;
        signalling::Seen seen = signalling::Seen::open;
        int apart = 0;      // ticks the two words have been apart
        bool told = false;
    };
    [[nodiscard]] const signalling::Infrastructure& in() const { return world_.infrastructure(); }
    void rebuild();
    void show_all();
    // The author's speed of the train route open from a signal now; 0: he has none.
    [[nodiscard]] std::int32_t limit_of(signalling::SignalId signal) const;

    const signalling::World& world_;
    simulation::SignalSystem& signals_;
    RouteMasts masts_;
    MastChoice choice_;
    std::vector<Zone> zones_;
    std::function<void(const std::string&)> say_;
    std::vector<std::int32_t> mast_of_; // by signal: its place in lit_, -1 none
    std::vector<Lit> lit_;
    std::vector<Border> borders_;
    double see_ms_ = 0.0;      // this step's see()
    int fresh_ = 0;            // the first steps since the zones are another set
    std::vector<std::uint32_t> points_;       // by switch: its change last seen
    std::vector<signalling::StationId> thrown_; // where one was since the last step
    std::map<std::string, std::size_t> misses_; // told already: a mast and an aspect it cannot show
    Totals totals_;
};

} // namespace openrts::server
