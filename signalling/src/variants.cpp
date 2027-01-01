// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// Variant buttons (include/openrts/signalling/variants.hpp).

#include <openrts/signalling/variants.hpp>

#include <algorithm>
#include <cstdint>
#include <map>
#include <tuple>
#include <utility>

namespace openrts::signalling {

namespace {

using Ends = std::tuple<SignalId, RouteKind, RouteClass, SectionId, SectionId, std::uint32_t, bool, bool, bool>;

// As the search groups its finds (routes.cpp): what the walk ended at, too.
Ends ends_of(const Infrastructure& in, const Route& r) {
    const auto end_node = r.path.empty() ? no_edge : in.far_node(r.path.back(), r.dir_at(r.path.size() - 1));
    return {r.start, r.kind, r.cls, r.destination, r.beyond, end_node, r.track_end, r.dead_end, r.behind_signal};
}

// A name's end that says the buttons.
std::string through(const Infrastructure& in, const Route& r) {
    return r.via.empty() ? std::string() : " через " + variant_names(in, r.via);
}
// ... and the number, where no buttons tell the way from the better ones.
constexpr const char* numbered = " (вариант ";

struct Placer {
    Infrastructure& in;
    // The pairs of a way and a better one between the same ends: each needs a button that the first runs
    // over and the second does not. By edge: the pairs a button there tells apart.
    std::uint32_t pairs = 0;
    std::map<std::uint32_t, std::vector<std::uint32_t>> tells;

    // A track that is some route's end has a button only where nothing else tells two ways apart: its
    // line is what a dispatcher clicks for that end. A switch's branch, a short slanted piece, is worse
    // than a straight one.
    std::vector<char> ends;
    std::vector<char> branch;
    using Place = std::pair<int, std::int64_t>;
    [[nodiscard]] Place place(const std::uint32_t e) const { return {branch[e] ? 0 : 1, in.edges[e].length_mm}; }
    [[nodiscard]] bool on_end(const std::uint32_t e) const { return ends[ix(in.edges[e].section)] != 0; }

    void station(const StationId id) {
        pairs = 0;
        tells.clear();
        std::map<Ends, std::vector<RouteId>> groups;
        for (const auto r : in.at(id).routes) groups[ends_of(in, in.at(r))].push_back(r);
        for (const auto& [key, ways] : groups)
            for (std::size_t i = 1; i < ways.size(); ++i)
                for (std::size_t j = 0; j < i; ++j, ++pairs) {
                    const auto& better = in.at(ways[j]).path;
                    std::vector<std::uint32_t> only;
                    for (const auto e : in.at(ways[i]).path)
                        if (std::find(better.begin(), better.end(), e) == better.end()) only.push_back(e);
                    const bool clear = std::any_of(only.begin(), only.end(), [&](const std::uint32_t e) { return !on_end(e); });
                    for (const auto e : only)
                        if (!clear || !on_end(e)) tells[e].push_back(pairs);
                }
        if (pairs == 0) return;
        auto chosen = few();
        // Counted along the line from the even end, as the diagram is drawn.
        const auto middle = [&](const std::uint32_t e) { return in.nodes[in.edges[e].a].at_mm + in.nodes[in.edges[e].b].at_mm; };
        std::sort(chosen.begin(), chosen.end(), [&](const std::uint32_t a, const std::uint32_t b) { return std::pair{middle(a), a} < std::pair{middle(b), b}; });
        std::map<std::uint32_t, VariantId> at;
        for (std::size_t i = 0; i < chosen.size(); ++i) {
            at[chosen[i]] = static_cast<VariantId>(in.variants.size());
            in.variants.push_back({"В" + std::to_string(i + 1), id, chosen[i]});
        }
        for (const auto rid : in.at(id).routes) {
            auto& r = in.routes[ix(rid)];
            for (const auto e : r.path)
                if (const auto it = at.find(e); it != at.end()) r.buttons.push_back(it->second);
        }
        for (const auto& [key, ways] : groups)
            for (std::size_t i = 1; i < ways.size(); ++i) name(ways, i);
    }

    // As few edges as tell every pair apart: one by one the edge that tells the most pairs not told yet; the
    // ones the later made needless go; then two of them for one, while there is such a one. The same edges
    // each time: every tie goes to the lower edge.
    std::vector<std::uint32_t> few() {
        std::vector<std::uint32_t> told(pairs, 0);
        std::vector<std::uint32_t> chosen;
        const auto take = [&](const std::uint32_t e) {
            chosen.push_back(e);
            for (const auto p : tells[e]) ++told[p];
        };
        const auto leave = [&](const std::size_t i) {
            for (const auto p : tells[chosen[i]]) --told[p];
            chosen.erase(chosen.begin() + static_cast<std::ptrdiff_t>(i));
        };
        const auto needless = [&] {
            for (std::size_t i = chosen.size(); i-- > 0;) {
                const auto& list = tells[chosen[i]];
                if (std::none_of(list.begin(), list.end(), [&](const std::uint32_t p) { return told[p] < 2; })) leave(i);
            }
        };
        // Of the edges that tell every pair not told now, the one a button stands on best.
        const auto best_for_all = [&] {
            const auto open = std::count(told.begin(), told.end(), 0u);
            std::uint32_t best = no_edge;
            for (const auto& [e, list] : tells) {
                if (std::count_if(list.begin(), list.end(), [&](const std::uint32_t p) { return told[p] == 0; }) != open) continue;
                if (best == no_edge || place(e) > place(best)) best = e;
            }
            return best;
        };
        for (;;) {
            std::uint32_t best = no_edge;
            std::pair<std::int64_t, Place> best_worth;
            for (const auto& [e, list] : tells) {
                const auto fresh = std::count_if(list.begin(), list.end(), [&](const std::uint32_t p) { return told[p] == 0; });
                const std::pair<std::int64_t, Place> worth{fresh, place(e)};
                if (fresh == 0 || (best != no_edge && worth <= best_worth)) continue;
                best = e;
                best_worth = worth;
            }
            if (best == no_edge) break;
            take(best);
        }
        needless();
        for (bool fewer = true; fewer;) {
            fewer = false;
            for (std::size_t i = 0; i < chosen.size() && !fewer; ++i)
                for (std::size_t j = i + 1; j < chosen.size() && !fewer; ++j) {
                    const auto a = chosen[i], b = chosen[j];
                    leave(j);
                    leave(i);
                    if (const auto one = best_for_all(); one != no_edge) {
                        take(one);
                        needless();
                        fewer = true;
                    } else {
                        chosen.insert(chosen.begin() + static_cast<std::ptrdiff_t>(i), a);
                        chosen.insert(chosen.begin() + static_cast<std::ptrdiff_t>(j), b);
                        for (const auto e : {a, b})
                            for (const auto p : tells[e]) ++told[p];
                    }
                }
        }
        // Each moves to the best place that tells what only it does.
        for (std::size_t n = chosen.size(); n-- > 0;) {
            leave(0);
            if (std::find(told.begin(), told.end(), 0u) != told.end()) take(best_for_all());
        }
        return chosen;
    }

    // The fewest of a way's buttons that tell it from every better one: one where one does.
    void name(const std::vector<RouteId>& ways, const std::size_t which) {
        auto& r = in.routes[ix(ways[which])];
        std::vector<RouteId> better(ways.begin(), ways.begin() + static_cast<std::ptrdiff_t>(which));
        while (!better.empty()) {
            const auto told_by = [&](const VariantId b) {
                return std::count_if(better.begin(), better.end(), [&](const RouteId o) {
                    const auto& theirs = in.at(o).buttons;
                    return std::find(theirs.begin(), theirs.end(), b) == theirs.end();
                });
            };
            auto best = r.buttons.end();
            std::ptrdiff_t most = 0;
            for (auto it = r.buttons.begin(); it != r.buttons.end(); ++it)
                if (const auto n = told_by(*it); n > most) {
                    most = n;
                    best = it;
                }
            if (best == r.buttons.end()) break;
            const auto b = *best;
            r.via.push_back(b);
            std::erase_if(better, [&](const RouteId o) {
                const auto& theirs = in.at(o).buttons;
                return std::find(theirs.begin(), theirs.end(), b) == theirs.end();
            });
        }
        // In the train's order.
        std::sort(r.via.begin(), r.via.end(), [&](const VariantId a, const VariantId b) {
            return std::find(r.buttons.begin(), r.buttons.end(), a) < std::find(r.buttons.begin(), r.buttons.end(), b);
        });
        r.name += better.empty() ? through(in, r) : numbered + std::to_string(which + 1) + ")";
    }
};

} // namespace

void place_variants(Infrastructure& in) {
    for (auto& r : in.routes) {
        r.name = plain_name(in, r);
        r.buttons.clear();
        r.via.clear();
    }
    in.variants.clear();
    Placer p{in, 0, {}, {}, {}};
    p.ends.assign(in.sections.size(), 0);
    p.branch.assign(in.edges.size(), 0);
    for (const auto& r : in.routes)
        if (r.destination != SectionId::none) p.ends[ix(r.destination)] = 1;
    for (const auto& w : in.switches)
        if (const auto off = w.straight_minus ? w.plus : w.minus; off != no_edge) p.branch[off] = 1;
    for (std::size_t i = 0; i < in.stations.size(); ++i) p.station(static_cast<StationId>(i));
}

bool same_ends(const Infrastructure& in, const Route& a, const Route& b) { return ends_of(in, a) == ends_of(in, b); }

RouteEnd end_of(const Route& r) {
    RouteEnd end;
    if (r.to_signal()) end.signal = r.next_signal;
    else if (r.end_signal != SignalId::none) end.signal = r.end_signal;
    else if (r.destination != SectionId::none) end.section = r.destination;
    else if (r.beyond != SectionId::none) end.section = r.beyond;
    else if (!r.sections.empty()) end.section = r.sections.back();
    return end;
}

std::vector<RouteId> other_ways(const Infrastructure& in, const RouteId route) {
    std::vector<RouteId> ways;
    if (route == RouteId::none || ix(route) >= in.table_routes()) return ways;
    const auto& r = in.at(route);
    for (const auto id : in.routes_from(r.start))
        if (id != route && same_ends(in, in.at(id), r)) ways.push_back(id);
    return ways;
}

bool runs_over(const Route& route, const std::span<const VariantId> pressed) {
    return std::all_of(pressed.begin(), pressed.end(),
                       [&](const VariantId b) { return std::find(route.buttons.begin(), route.buttons.end(), b) != route.buttons.end(); });
}

const Route* find_route(const Infrastructure& in, const SignalId start, const std::span<const VariantId> pressed, const SignalId end_signal,
                        const SectionId end_section, const RouteKind kind) {
    if (pressed.empty()) return in.find_route(start, end_signal, end_section, kind);
    const Route* found = nullptr;
    std::uint32_t found_minus = 0;
    for (const auto id : in.routes_from(start)) {
        const auto& r = in.at(id);
        if (r.kind != kind || !r.ends_at(end_signal, end_section) || !runs_over(r, pressed)) continue;
        const auto minus = in.diverging_of(r);
        if (found && minus >= found_minus) continue;
        found = &r;
        found_minus = minus;
    }
    return found;
}

std::vector<VariantId> variants_ahead(const Infrastructure& in, const SignalId start, const RouteKind kind, const std::span<const VariantId> pressed,
                                      const SignalId end_signal, const SectionId end_section) {
    std::vector<VariantId> ahead;
    const bool any_end = end_signal == SignalId::none && end_section == SectionId::none;
    std::vector<const Route*> ways;
    for (const auto id : in.routes_from(start)) {
        const auto& r = in.at(id);
        if (r.kind == kind && (any_end || r.ends_at(end_signal, end_section)) && runs_over(r, pressed)) ways.push_back(&r);
    }
    for (std::size_t i = 1; i < ways.size(); ++i) {
        if (ways[i]->via.empty()) continue;
        for (std::size_t j = 0; j < i; ++j) {
            if (!same_ends(in, *ways[i], *ways[j])) continue;
            for (const auto b : ways[i]->buttons) {
                const auto& better = ways[j]->buttons;
                if (std::find(better.begin(), better.end(), b) != better.end() || std::find(pressed.begin(), pressed.end(), b) != pressed.end()) continue;
                ahead.push_back(b);
            }
        }
    }
    std::sort(ahead.begin(), ahead.end());
    ahead.erase(std::unique(ahead.begin(), ahead.end()), ahead.end());
    return ahead;
}

std::string variant_names(const Infrastructure& in, const std::span<const VariantId> buttons) {
    std::string names;
    for (const auto b : buttons)
        if (ix(b) < in.variants.size()) names += (names.empty() ? "" : ", ") + in.variants[ix(b)].name;
    return names;
}

std::string plain_name(const Infrastructure& in, const Route& route) {
    const auto tail = through(in, route);
    return !tail.empty() && route.name.ends_with(tail) ? route.name.substr(0, route.name.size() - tail.size()) : route.name;
}

std::string found_name(const Infrastructure& in, const Route& route) {
    auto name = plain_name(in, route);
    if (const auto at = name.rfind(numbered); at != std::string::npos && name.ends_with(")")) name.resize(at);
    return name;
}

} // namespace openrts::signalling
