// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The report of the group signals (groups.hpp).

#include "groups.hpp"

#include <openrts/signalling/group_signals.hpp>

#include <algorithm>
#include <cstdio>

namespace openrts::tools {

namespace sg = signalling;

void groups_report(const sg::Infrastructure& in, const sg::RouteBinding& binding, const std::string& name, const bool list) {
    const auto found = sg::find_group_signals(in);
    std::size_t taken = 0, trains = 0;
    for (const auto& g : found) {
        const auto& s = in.at(g.signal);
        const bool train = std::any_of(g.ways.begin(), g.ways.end(), [](const auto& w) { return w.train; });
        const bool shunting = std::any_of(g.ways.begin(), g.ways.end(), [](const auto& w) { return w.shunting; });
        const bool named = in.group_of(g.signal) != nullptr;
        taken += named;
        trains += train;
        std::string tracks;
        for (const auto& w : g.ways) {
            tracks += (tracks.empty() ? "" : " ") + in.at(w.track).track;
            if (train && shunting && !(w.train && w.shunting)) tracks += w.train ? "(п)" : "(м)";
        }
        std::printf("%s|%s|%s|%s|%s%s|%s%s\n", name.c_str(), in.at(s.station).name.c_str(), s.name.c_str(), s.lenses.c_str(), train ? "train " : "", shunting ? "shunting" : "",
                    tracks.c_str(), named ? "|in the file" : "");
        if (!list) continue;
        std::string items;
        for (const auto item : binding.signal_items[sg::ix(g.signal)]) items += " " + std::to_string(item);
        std::printf("  items%s\n", items.c_str());
        for (const auto& w : g.ways) {
            std::string over, sections;
            for (const auto& x : w.switches) over += (over.empty() ? "" : " ") + in.at(x.sw).number + (x.minus ? "-" : "+") + (x.flank ? "f" : "");
            for (const auto sec : w.sections) sections += (sections.empty() ? "" : " ") + in.at(sec).name;
            std::printf("  %s (%s): %s; over %s\n", in.at(w.track).track.c_str(), in.at(w.track).name.c_str(), over.c_str(), sections.c_str());
        }
    }
    std::printf("%s: masts for several tracks with no signal of their own %zu (for trains %zu); group signals by the file %zu\n", name.c_str(), found.size(), trains, taken);
}

} // namespace openrts::tools
