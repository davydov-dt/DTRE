// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The reports of the flank switches and of the joints that do not clear (flanks.hpp).

#include "flanks.hpp"

#include <openrts/signalling/flanks.hpp>
#include <openrts/signalling/world.hpp>

#include <algorithm>
#include <cstdio>
#include <set>

namespace openrts::tools {

namespace sg = signalling;

namespace {

[[nodiscard]] const char* lies(const bool minus) { return minus ? "minus" : "plus"; }

} // namespace

void flanks_report(const sg::Infrastructure& in, const std::string& name, const bool list) {
    const auto r = sg::flank_report(in);
    std::set<sg::SwitchId> running, spare;
    for (const auto& d : r.doubts) (d.lost > 0 ? running : spare).insert(d.sw);
    const auto offered = std::count_if(r.doubts.begin(), r.doubts.end(), [](const sg::FlankDoubt& d) { return d.lost == 0; });
    std::printf("%s: places where another track joins a route %zu: by a signal %zu, a dead end %zu, the crossover's other switch %zu, a trap switch %zu, "
                "the station's border %zu, another switch %zu\n",
                name.c_str(), r.places, r.signal, r.dead_end, r.crossover, r.trap, r.border, r.doubts.size());
    std::printf("%s: locked: trap switches as flank ones for %zu routes; only offered: %zu places (%zu switches) with nothing lost by it, %zu places (%zu switches) "
                "where routes that stand together now would not\n",
                name.c_str(), r.guarded_routes, static_cast<std::size_t>(offered), spare.size(), r.doubts.size() - static_cast<std::size_t>(offered), running.size());
    std::printf("%s: trap switches %td\n", name.c_str(), std::count_if(in.switches.begin(), in.switches.end(), [](const sg::Switch& w) { return w.trap; }));
    if (!list) return;
    for (const auto& w : in.switches)
        if (w.trap) std::printf("  trap switch: %s%s%s\n", w.key.c_str(), w.pair != sg::SwitchId::none ? ", thrown with " : "", w.pair != sg::SwitchId::none ? in.at(w.pair).number.c_str() : "");
    for (std::size_t i = 0; i < in.routes.size(); ++i)
        for (const auto& g : in.guards_of(static_cast<sg::RouteId>(i)))
            std::printf("  locked: %s: switch %s in %s\n", in.routes[i].key.c_str(), in.at(g.sw).key.c_str(), lies(g.minus));
    for (const auto& d : r.doubts) {
        std::printf("  offered: switch %s in %s for %zu routes over %s in %s", in.at(d.sw).key.c_str(), lies(d.minus), d.routes, in.at(d.at).number.c_str(), lies(!d.at_minus));
        if (d.lost > 0) std::printf("; it would part %zu pairs, the first: %s and %s", d.lost, in.at(d.route).name.c_str(), in.at(d.other).name.c_str());
        std::printf("\n");
    }
}

void clearance_report(const sg::Infrastructure& in, const sg::RouteReport& report, const std::string& name, const bool list) {
    std::size_t taken = 0, tracks = 0, beside = 0;
    for (const auto& j : report.tight_joints) {
        taken += j.taken;
        tracks += in.at(j.section).kind == sg::SectionKind::track;
    }
    for (std::size_t i = 0; i < in.routes.size(); ++i) beside += !in.beside_of(static_cast<sg::RouteId>(i)).empty();
    std::printf("%s: joints with a signal that do not clear %zu: looked at %zu (by %zu routes), left out %zu, of them a station's tracks %zu\n", name.c_str(),
                report.tight_joints.size(), taken, beside, report.tight_joints.size() - taken, tracks);
    if (!list) return;
    for (const auto& j : report.tight_joints)
        std::printf("  %s: signal %s, %.0f m from switch %s on its %s; the ways clear at %.0f m; past it %s%s\n", j.taken ? "looked at" : "left out", j.signals.c_str(),
                    j.joint_m, in.at(j.sw).key.c_str(), lies(j.minus), j.clear_m, in.at(j.section).name.c_str(),
                    in.at(j.section).kind == sg::SectionKind::track ? " (a track)" : in.at(j.section).kind == sg::SectionKind::block ? " (a block)" : "");
}

void four_aspects_report(const std::shared_ptr<const sg::Infrastructure>& infra, const sg::RouteReport& report, const std::string& name, const bool list) {
    const auto& in = *infra;
    std::size_t masts = 0, lit = 0, partly = 0, without = 0;
    std::set<sg::StretchId> stretches, four;
    for (const auto& row : report.block_masts) {
        masts += row.masts;
        lit += row.yellow_green;
        stretches.insert(row.stretch);
        if (row.four_aspect) four.insert(row.stretch);
        partly += row.yellow_green != 0 && row.yellow_green != row.masts;
        without += row.four_aspect ? row.masts - row.yellow_green : 0;
        const auto& s = in.at(row.stretch);
        if (list)
            std::printf("  %s, track %s: %zu passing signals, %zu light a yellow and a green%s\n", s.name.c_str(), s.tracks[row.track].name.c_str(), row.masts, row.yellow_green,
                        row.four_aspect ? ": four aspects" : "");
    }
    std::printf("%s: stretches with an automatic block's masts %zu, tracks %zu; of four aspects stretches %zu, tracks %zu; tracks where only some masts are such %zu; masts %zu, with a yellow and a green %zu, "
                "masts of such tracks without %zu\n",
                name.c_str(), stretches.size(), report.block_masts.size(), four.size(), report.four_aspect, partly, masts, lit, without);
    if (in.four_aspect.empty()) return;
    sg::World world(infra, sg::game_settings(), 1);
    sg::Field field;
    sg::TickOutput out;
    for (int i = 0; i < 10; ++i) world.tick(field, out);
    std::size_t shown = 0;
    for (const auto& s : world.state().signals) shown += s.shown == sg::Aspect::yellow_green;
    std::printf("%s: turned on, with no train %zu signals show a yellow and a green\n", name.c_str(), shown);
}

} // namespace openrts::tools
