// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "aspects.hpp"

#include <openrts/core/core.hpp>

#include <cstdio>
#include <fstream>
#include <iterator>
#include <set>
#include <vector>

namespace openrts::tools {

namespace sg = signalling;

std::shared_ptr<const sg::AspectTable> read_aspects(const std::string& file) {
    if (file.empty()) return sg::AspectTable::built_in();
    std::ifstream in(core::utf8_path(file), std::ios::binary);
    if (!in) {
        std::printf("%s: not read\n", file.c_str());
        return nullptr;
    }
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::vector<std::string> errors;
    auto table = sg::AspectTable::read(text, errors);
    if (!table) std::printf("%s: %zu errors\n", file.c_str(), errors.size());
    for (const auto& e : errors) std::printf("  %s\n", e.c_str());
    return table;
}

void compare_aspects(const sg::AspectTable& table) {
    const auto& own = *sg::AspectTable::built_in();
    std::size_t all = 0, other = 0, named = 0;
    sg::every_situation([&](const sg::Situation& s) {
        ++all;
        const auto &a = own.indicate(s), &b = table.indicate(s);
        if (a.aspect == b.aspect && a.code == b.code && a.reduced == b.reduced) {
            named += own.rule(a) != table.rule(b) || own.mast(a) != table.mast(b) ? 1 : 0;
            return;
        }
        if (++other <= 10)
            std::printf("  other lights: %s (%s) for %s (%s): %s\n", std::string(sg::aspect_key(b.aspect)).c_str(), std::string(table.rule(b)).c_str(), std::string(sg::aspect_key(a.aspect)).c_str(),
                        std::string(own.rule(a)).c_str(), sg::situation_text(s).c_str());
    });
    std::printf("beside the built-in table: of %zu situations other lights in %zu, the same by another rule in %zu\n", all, other, named);
}

void aspects_on_line(const sg::AspectTable& table, const sg::Infrastructure& in, const std::string& name, const bool list, AspectUse& all) {
    const auto& own = *sg::AspectTable::built_in();
    std::map<std::string, std::set<sg::RouteId>> routes;
    std::map<std::string, std::set<sg::SignalId>> signals;
    std::set<sg::RouteId> other;
    for (std::size_t i = 0; i < in.table_routes(); ++i) {
        const auto id = static_cast<sg::RouteId>(i);
        const auto& r = in.at(id);
        using N = sg::NextWord;
        const auto nexts = r.kind != sg::RouteKind::train || r.block_signal == sg::SignalId::none ? std::vector<N>{N::none} : std::vector<N>{N::closed, N::reduced, N::open};
        for (const auto next : nexts) {
            const auto shown = sg::indication(table, in, r, next), was = sg::indication(own, in, r, next);
            for (const auto rule : {table.rule(shown), table.mast(shown)}) {
                if (rule.empty()) continue;
                routes[std::string(rule)].insert(id);
                signals[std::string(rule)].insert(r.start);
            }
            if (shown.aspect == was.aspect) continue;
            other.insert(id);
            if (list)
                std::printf("route|%s|%s|%s|%s|%s\n", r.key.c_str(), in.at(r.start).lenses.c_str(), std::string(sg::aspect_key(was.aspect)).c_str(), std::string(sg::aspect_key(shown.aspect)).c_str(),
                            std::string(table.rule(shown)).c_str());
        }
    }
    for (const auto& [rule, of] : routes) {
        auto& c = all.rules[rule];
        c.routes += of.size();
        c.signals += signals[rule].size();
    }
    ++all.lines;
    std::printf("%s: routes %zu, rules they come to %zu; other lights than by the built-in table: routes %zu\n", name.c_str(), in.table_routes(), routes.size(), other.size());
}

void print_aspects(const sg::AspectTable& table, const AspectUse& use) {
    std::printf("the aspect table «%s»: rules %zu, masts' replacements %zu, meanings %zu\n", table.profile().c_str(), table.rules().size(), table.masts().size(), table.meanings().size());
    const auto line = [&](const std::string& name) {
        const auto it = use.rules.find(name);
        if (use.lines == 0) std::printf("  %s\n", name.c_str());
        else if (it == use.rules.end()) std::printf("  %-48s -\n", name.c_str());
        else std::printf("  %-48s routes %5zu, signals %4zu\n", name.c_str(), it->second.routes, it->second.signals);
    };
    for (const auto& name : table.rules()) line(name);
    for (const auto& name : table.masts()) line(name);
}

} // namespace openrts::tools
