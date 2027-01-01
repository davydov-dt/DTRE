// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The masts of the route's own signals as the interlocking names them
// (docs/server.md, "The two signallings compared"): which heads stand for a
// signal of the line, what they show, what their scripts and the
// interlocking went by. For the comparison (signalling_compare.cpp) and for
// the history of the line (signalling_cases.cpp). It only reads.

#include <openrts/core/json5.hpp>
#include <openrts/formats/signal_config.hpp>
#include <openrts/server/signalling_compare.hpp>
#include <openrts/signalling/aspect_table.hpp>
#include <openrts/signalling/history.hpp>
#include <openrts/signalling/world.hpp>

#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace openrts::server {

// A border without a mast's lamps (АЛСО) speaks to a cab by its code alone: КЖ, Ж, З. The code as a
// lamp of its colour, from the scripts' aspect and from the interlocking's.
[[nodiscard]] MastLights code_of(formats::SignalAspect aspect);
[[nodiscard]] MastLights code_of(signalling::CabCode code);

// The head of these units the switches lead a way for: the train signal's one first.
[[nodiscard]] std::optional<std::uint32_t> leading_head(const simulation::SignalSystem& signals, std::span<const std::uint32_t> units);
// What a signal of these units is and what its script goes by, its lights left out; `inputs`: with the way and the
// block (its script looks along the track for them).
[[nodiscard]] signalling::GameSignal game_signal(const simulation::SignalSystem& signals, std::span<const std::uint32_t> units, bool inputs);

class RouteMasts {
public:
    // A type's pictures by its draw states' numbers. An indicator's (a head of small white lamps
    // alone beside the mast's lenses): with no white, its letters are no lights of the mast.
    using Pictures = std::vector<MastLights>;
    struct Head {
        std::uint32_t head = 0;
        const Pictures* pictures = nullptr;
        float draw = -1.0f, draw_was = -1.0f; // its draw state and the one before: a script may leave it as it was
        bool indicator = false; // a route indicator beside the mast's lenses: its letters are no lights of the mast
    };
    struct Mast {
        signalling::SignalId id = signalling::SignalId::none;
        std::vector<Head> heads;
        std::vector<std::uint32_t> units;
        MastLights has; // the most lamps of each colour a head of it lights (the yellow and the green with their flashing)
        bool unknown = false; // it has a lamp the interlocking's letters of it (Signal::lenses) have not
        bool code = false;    // no lamps: the cab signal's code stands for them
    };

    RouteMasts(const signalling::World& world, const signalling::RouteBinding& binding, const simulation::SignalSystem& signals);
    RouteMasts(const RouteMasts&) = delete; // the masts point into it
    RouteMasts& operator=(const RouteMasts&) = delete;

    [[nodiscard]] const std::vector<Mast>& masts() const noexcept { return masts_; }
    [[nodiscard]] std::vector<Mast>& masts() noexcept { return masts_; }
    [[nodiscard]] std::size_t no_mast() const noexcept { return no_mast_; }
    [[nodiscard]] std::size_t no_border() const noexcept { return no_border_; }
    [[nodiscard]] std::size_t no_lights() const noexcept { return no_lights_; }
    // Masts left out as they light nothing: by their heads, how many, one of them.
    [[nodiscard]] const std::map<std::string, std::pair<std::size_t, std::string>>& dark_types() const noexcept { return dark_types_; }
    [[nodiscard]] std::size_t memory() const;

    // The draw states now, the ones before them kept.
    void follow(Mast& mast) const;
    [[nodiscard]] MastLights picture(const Mast& mast) const;
    [[nodiscard]] const signalling::World& of_world() const noexcept { return world; }
    [[nodiscard]] signalling::CabCode code(signalling::Aspect aspect) const { return world.aspects().code(aspect); }
    // The interlocking's aspect as the mast's lamps, or as the code of a border that has none (`code`).
    [[nodiscard]] MastLights native_lights(signalling::Aspect aspect, bool code) const;
    // For the history; `inputs`: with what its script goes by (it looks along the track for it).
    [[nodiscard]] signalling::GameSignal game(const Mast& mast, const MastLights& picture, bool inputs) const;

    [[nodiscard]] signalling::SignalId signal_of(std::uint32_t unit) const; // none: the line has none for it
    [[nodiscard]] signalling::SignalId native_next(signalling::SignalId id) const;
    [[nodiscard]] std::vector<signalling::SectionId> native_ahead(signalling::SignalId id) const;
    [[nodiscard]] std::string station_of(const signalling::Signal& signal) const;
    [[nodiscard]] std::string full_name(signalling::SignalId id) const;

    // The journal's card of a signal: whose it is and what stands there; both sides, the route, the
    // sections ahead, the stretch's direction.
    void put_place(core::json5::Value& v, const Mast& mast) const;
    void put_sides(core::json5::Value& v, const Mast& mast, const MastLights& game, signalling::Aspect native) const;

private:
    [[nodiscard]] const signalling::Infrastructure& in() const { return world.infrastructure(); }
    [[nodiscard]] float lens_of(const formats::SignalType& type, bool white) const;
    const Pictures* pictures_of(const formats::SignalType* type, bool indicator);
    void bind(const signalling::RouteBinding& binding);
    [[nodiscard]] const signalling::RouteInstance* route_from(signalling::SignalId id) const;
    [[nodiscard]] core::json5::Value game_side(const Mast& mast, const MastLights& game) const;
    [[nodiscard]] core::json5::Value native_side(const Mast& mast, signalling::Aspect native) const;

    const signalling::World& world;
    const simulation::SignalSystem& signals;
    std::map<std::pair<const formats::SignalType*, bool>, Pictures> pictures;
    std::vector<Mast> masts_;
    std::map<std::uint32_t, signalling::SignalId> signal_of_unit;
    std::size_t no_mast_ = 0, no_border_ = 0, no_lights_ = 0;
    std::map<std::string, std::pair<std::size_t, std::string>> dark_types_;
};

} // namespace openrts::server
