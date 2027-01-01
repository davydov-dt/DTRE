// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The cuts on their ways down a hump, for the retarders that work by themselves (hump_braking.cpp). Private to the
// signalling library.

#include <openrts/signalling/hump.hpp>
#include <openrts/signalling/hump_ground.hpp>
#include <openrts/signalling/hump_run.hpp>

#include <limits>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace openrts::signalling {

struct HumpControl::Braking {
    static constexpr double never = std::numeric_limits<double>::infinity();

    std::shared_ptr<const HumpGround> ground;
    struct Cut {
        std::uint64_t lead = 0;
        std::uint32_t number = 0; // HumpView::Cut::number, 0: it had no task
        std::int32_t cars = 0;
        const HumpGround::Way* way = nullptr;
        HumpRun run;
        double front = 0.0, speed = 0.0; // its lower end; m/s
        bool standing = false;
        // By Way::brakes: what each is to leave it with; the norm it is let go faster than, m/s, 0: it is not.
        std::vector<HumpRun::Goal> goals;
        std::vector<double> norms;
        HumpRun::Trace trace;
        double after = 0.0; // s till `trace` begins: one still pushed is let go then
        double wall = never; // the cars it is to come to on its track
        // The nearest cars before it there now, how far, how fast they go; those it has come to already.
        std::uint64_t ahead = 0, met = 0;
        double gap = never, ahead_speed = 0.0;
        bool told_past = false; // that it will not stop on its track
        bool told_faster = false; // ... that it is let go faster than the norm
        bool hurried = false; // the one behind it comes too close: it goes faster than the norm as far as the last position
    };
    std::vector<Cut> cuts;
    // Two cuts too close, by their numbers (or first cars): since when, and when seen last; told of once it has lasted.
    struct Close {
        std::uint64_t behind = 0, ahead = 0;
        Tick since = 0, seen = 0;
        bool told = false;
        bool pushed = false, both = false; // the one behind is not let go yet; neither is
        std::string where;
    };
    std::vector<Close> close;
    // The next two cuts, still pushed, as they will roll once they are let go: reckoned at `next_at`.
    std::vector<Cut> next;
    Tick next_at = 0;
    // The train they are pushed by: the approach track whose signal was lit last and how, the speed that lets it have, or
    // the even one it was seen at since, its own a plan ago, m/s; it stands with that signal closed.
    struct Push {
        std::optional<std::size_t> approach;
        Aspect aspect = Aspect::red;
        double speed = 0.0, was = 0.0;
        bool waits = false;
        // The last cut let go by it, when, and by how much later than at an even speed: some drivers hold the train back
        // behind each; below zero: not known yet.
        std::uint32_t gone = 0;
        Tick gone_at = 0;
        double even = 0.0, due = 0.0; // s from the next one to the one after it at an even speed; from the last one to the next
        double late = -1.0;
    } push;
    Tick next_plan = 0;
};

} // namespace openrts::signalling
