// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The signals of a zone lit by the interlocking (signalling_lights.hpp).

#include "signalling_lights.hpp"

#include <openrts/signalling/review.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <set>
#include <tuple>
#include <utility>

namespace openrts::server {

namespace sg = signalling;
using ui::tr;
using ui::trf;

namespace {

using Clock = std::chrono::steady_clock;
double ms_since(const Clock::time_point at) { return std::chrono::duration<double, std::milli>(Clock::now() - at).count(); }

constexpr int settle_ticks = 20; // the map's word and ours stand apart so long before it is told

// What a picture says of the next signal, the strictest first: closed, open at a reduced speed, more than that, open.
int next_word(const MastLights& l) {
    if (l.yellow_flashing > 0) return 1;
    if (l.green_flashing > 0) return 2;
    return l.green > 0 ? 3 : 0;
}
int speed_past(const MastLights& l) { return sg::yellows(l) > 1 ? 0 : l.stripe > 0 ? 1 : 2; }
int lamps_of(const MastLights& l) {
    return l.red + l.yellow + l.green + l.white + l.blue + l.stripe + l.yellow_flashing + l.green_flashing + l.white_flashing + l.other;
}
int apart(const MastLights& a, const MastLights& b) {
    const auto d = [](const std::uint8_t x, const std::uint8_t y) { return x > y ? x - y : y - x; };
    return d(a.red, b.red) + d(a.yellow, b.yellow) + d(a.green, b.green) + d(a.white, b.white) + d(a.blue, b.blue) + d(a.stripe, b.stripe) +
           d(a.yellow_flashing, b.yellow_flashing) + d(a.green_flashing, b.green_flashing) + d(a.white_flashing, b.white_flashing) + d(a.other, b.other);
}

MastShow::Match match_of(const MastLights& has, const MastLights& asked) {
    using M = MastShow::Match;
    if (has == asked) return M::same;
    const auto a = sg::permit_of(asked), h = sg::permit_of(has);
    if (h == sg::MastPermit::closed && a == sg::MastPermit::closed) return has.dark() == asked.dark() ? M::closed : M::stricter;
    if (h == sg::MastPermit::closed) return M::stricter;
    if (h != a) return M::none;
    if (a != sg::MastPermit::train) return M::stricter;
    return speed_past(has) <= speed_past(asked) && next_word(has) <= next_word(asked) ? M::stricter : M::none;
}

// Among pictures that are no better matched: the one that says the most of what was asked (stricter), or the least
// past it (none), and then the nearest by its lamps.
std::array<int, 4> rank_of(const MastShow::Match match, const MastLights& has, const MastLights& asked) {
    const int sign = match == MastShow::Match::none ? 1 : -1;
    // A dark mast is closed too, but a lamp says so.
    const int said = static_cast<int>(sg::permit_of(has)) * 2 + (has.dark() && !asked.dark() ? 0 : 1);
    return {sign * said, sign * speed_past(has), sign * next_word(has), apart(has, asked)};
}

float table_speed(const formats::SignalType& type, const formats::SignalAspect aspect) {
    for (const auto& entry : type.aspects)
        if (entry.aspect == aspect) return entry.speed;
    return -1.0f;
}

// A route indicator on a mast of its own: letters and digits of small white lamps, many at once, and no other light. A
// signal burns two whites at the most. (Beside a mast's lenses it is told by their size: RouteMasts::Head::indicator.)
bool letters(const RouteMasts::Pictures& pictures) {
    int most = 0;
    for (const auto& l : pictures) {
        if (l.red || l.yellow || l.green || l.blue || l.stripe || l.yellow_flashing || l.green_flashing || l.other) return false;
        most = std::max(most, l.white + l.white_flashing);
    }
    return most > 2;
}

bool train_word(const int aspect) { return aspect >= static_cast<int>(formats::SignalAspect::approach_1); }

} // namespace

// --- The choice of draw states

std::vector<std::uint32_t> MastChoice::heads(const RouteMasts::Mast& mast) const {
    std::vector<std::uint32_t> out;
    for (const auto& h : mast.heads) {
        if (h.indicator || signals_.heads()[h.head].type == nullptr || letters(*h.pictures)) continue;
        // One that lights nothing in any state (a marker beside the mast) keeps its script, but on a border without
        // lamps, which speaks to the cab by its aspect alone.
        if (!mast.code && std::all_of(h.pictures->begin(), h.pictures->end(), [](const MastLights& l) { return l.dark(); })) continue;
        out.push_back(h.head);
    }
    return out;
}

const std::vector<simulation::SignalOutcome>& MastChoice::outcomes(const std::uint32_t head) {
    const auto& h = signals_.heads()[head];
    const auto [it, made] = outcomes_.try_emplace({h.type, h.features});
    if (made) it->second = simulation::signal_outcomes(*h.type, h.script, h.features);
    return it->second;
}

MastShow MastChoice::show(const RouteMasts::Mast& mast, const sg::Aspect aspect) {
    using Match = MastShow::Match;
    using A = formats::SignalAspect;
    // Each head's own choice for each of its pictures: the RTS aspect its script has with those lamps, as the way past
    // it is set now; for a red the one that says "closed" and not "no way" (STOP), which the signal before would show red for.
    struct Option {
        MastLights lights;
        int aspect = 0, draw = 0;
        float speed = -1.0f;
        bool fits = true; // its script can be so with the way as it is
    };
    struct One {
        std::uint32_t head = 0;
        bool way = false;
        bool barred = false; // no way past it and a junction set against it: its script is closed and not "no way"
        std::vector<Option> options;
    };
    const auto asked = mast.code ? code_of(masts_.code(aspect)) : lights_of(aspect);
    const bool closed = sg::permit_of(asked) == sg::MastPermit::closed && !asked.dark();
    const auto& humps = masts_.of_world().infrastructure().humps;
    const bool hump = !mast.code && std::any_of(humps.begin(), humps.end(), [&](const sg::Hump& x) { return sg::approach_of(x, mast.id) != nullptr; });
    std::vector<One> list;
    bool any_way = false;
    for (const auto h : heads(mast)) {
        One one;
        one.head = h;
        one.way = signals_.route_set(h) != 0;
        one.barred = closed && !one.way && signals_.block_state(h) == 2;
        any_way = any_way || one.way;
        const auto& own = *std::find_if(mast.heads.begin(), mast.heads.end(), [&](const RouteMasts::Head& m) { return m.head == h; });
        const auto better = [&](const simulation::SignalOutcome& a, const Option& b, const MastLights& lights, const bool fits, const bool b_table) {
            if (fits != b.fits) return fits;
            if (a.by_table != b_table) return !a.by_table;
            const bool red = sg::permit_of(lights) == sg::MastPermit::closed && !lights.dark();
            const auto place = [&](const int x) { return red && x == static_cast<int>(A::stop_and_proceed) ? -1 : x; };
            return place(a.aspect) < place(b.aspect);
        };
        std::vector<char> by_table;
        for (const auto& o : outcomes(h)) {
            if (static_cast<std::size_t>(o.draw_state) >= own.pictures->size()) continue;
            const auto lights = mast.code ? code_of(static_cast<A>(std::clamp(o.aspect, 0, 9))) : (*own.pictures)[static_cast<std::size_t>(o.draw_state)];
            const bool fits = one.way ? o.way : o.no_way;
            const auto at = std::find_if(one.options.begin(), one.options.end(), [&](const Option& x) { return x.lights == lights; });
            const auto n = static_cast<std::size_t>(at - one.options.begin());
            if (at == one.options.end()) {
                one.options.push_back({lights, o.aspect, o.draw_state, o.speed, fits});
                by_table.push_back(o.by_table);
            } else if (better(o, *at, lights, fits, by_table[n] != 0)) {
                *at = {lights, o.aspect, o.draw_state, o.speed, fits};
                by_table[n] = o.by_table;
            }
        }
        // A hump signal: its head's script goes by one of the lights («жёлтый», «жёлтый + зелёный», «зелёный») as the
        // mast's parts say, once for all. Its type has the pictures of the others, and the duty officer gives any.
        if (hump && !one.options.empty())
            for (std::size_t d = 0; d < own.pictures->size(); ++d) {
                const auto& lights = (*own.pictures)[d];
                if (std::any_of(one.options.begin(), one.options.end(), [&](const Option& x) { return x.lights == lights; })) continue;
                const auto a = sg::permit_of(lights) == sg::MastPermit::closed ? A::stop_and_proceed : A::restricting;
                one.options.push_back({lights, static_cast<int>(a), static_cast<int>(d), table_speed(*signals_.heads()[h].type, a), false});
            }
        // Any head can be dark (as SignalSystem::hold_aspect darkens a unit's others), though its script never has it so:
        // a block signal against its track's direction.
        if (!mast.code && !one.options.empty() && std::none_of(one.options.begin(), one.options.end(), [](const Option& x) { return x.lights.dark(); }))
            one.options.push_back({MastLights{}, static_cast<int>(A::stop), -1, table_speed(*signals_.heads()[h].type, A::stop), false});
        if (!one.options.empty()) list.push_back(std::move(one));
    }
    MastShow best;
    best.match = Match::none;
    if (list.empty()) return best;

    // Every picture the heads can put together, head by head, each by the cheapest way to it: the fewest lamps burning
    // twice (two heads stand for one set of lenses), then the heads whose way is set before the others, then as their
    // scripts would, then the first heads, as SignalSystem::hold_aspect takes the first that has the light when no way is
    // set (a white over switches none of its heads names): the speed a train gets is that head's. Of a closed mast each head is red or dark as its script has it with the junctions as they lie: a
    // script before it asks for the least of them too (next_sig_mr).
    struct Part {
        MastLights lights;
        std::array<int, 4> cost{};
        std::vector<std::uint8_t> chosen;
    };
    std::vector<Part> parts(1), next;
    for (std::size_t i = 0; i < list.size(); ++i) {
        const auto& one = list[i];
        next.clear();
        for (const auto& part : parts)
            for (std::size_t k = 0; k < one.options.size(); ++k) {
                const auto& o = one.options[k];
                const int n = lamps_of(o.lights);
                const bool other = (o.aspect == static_cast<int>(A::stop)) == (one.way || one.barred);
                const auto lights = joined(part.lights, o.lights);
                const std::array cost{part.cost[0] + (closed ? (other ? 1 : 0) : n), part.cost[1] + (n != 0 && any_way && !one.way ? 1 : 0), part.cost[2] + (o.fits ? 0 : 1),
                                      part.cost[3] + (n != 0 ? static_cast<int>(i) : 0)};
                const auto at = std::find_if(next.begin(), next.end(), [&](const Part& x) { return x.lights == lights; });
                if (at != next.end() && at->cost <= cost) continue;
                auto chosen = part.chosen;
                chosen.push_back(static_cast<std::uint8_t>(k));
                if (at == next.end()) next.push_back({lights, cost, std::move(chosen)});
                else *at = {lights, cost, std::move(chosen)};
            }
        std::swap(parts, next);
    }
    // Of the pictures the one that is what was asked, or the nearest that lets no more past.
    using Score = std::tuple<int, std::array<int, 4>, std::array<int, 4>>;
    std::optional<Score> best_score;
    std::vector<std::uint8_t> chosen;
    for (const auto& part : parts) {
        // No code from the track and the code of a red are one word for a cab.
        const auto match = mast.code && sg::permit_of(part.lights) == sg::MastPermit::closed && sg::permit_of(asked) == sg::MastPermit::closed ? Match::closed : match_of(part.lights, asked);
        auto cost = part.cost;
        if (!closed) cost[0] -= lamps_of(part.lights);
        const Score score{static_cast<int>(match), rank_of(match, part.lights, asked), cost};
        if (best_score && !(score < *best_score)) continue;
        best_score = score;
        best.match = match;
        best.lights = part.lights;
        chosen = part.chosen;
    }
    for (std::size_t i = 0; i < list.size(); ++i) {
        const auto& o = list[i].options[chosen[i]];
        auto state = static_cast<A>(std::clamp(o.aspect, 0, 9));
        // By the invitation the signal stays closed for the ones before it, for the cab signal and for the trains'
        // computers, as when the map lights it.
        auto speed = o.speed;
        if (aspect == sg::Aspect::invitation && !o.lights.dark() && !train_word(o.aspect) && state != A::stop_and_proceed) {
            state = A::stop_and_proceed;
            speed = table_speed(*signals_.heads()[list[i].head].type, state);
        }
        best.heads.push_back({.head = list[i].head, .aspect = state, .draw_state = o.draw, .speed = speed});
    }
    return best;
}

std::vector<sg::Aspect> MastChoice::asked_of(const RouteMasts::Mast& mast) const {
    const auto& world = masts_.of_world();
    const auto& in = world.infrastructure();
    const auto& table = world.aspects();
    const auto& s = in.at(mast.id);
    std::set<sg::Aspect> out;
    auto now = sg::situation(table, in, world.state(), mast.id);
    const auto ask = [&] { out.insert(table.indicate(now).aspect); };
    if (s.kind == sg::SignalKind::block) {
        for (const std::uint8_t lamp : {0, 1, 2})
            for (const std::uint8_t direction : {0, 1})
                for (const std::uint8_t block : {0, 1})
                    for (const std::uint8_t next : {0, 1, 2})
                        for (const std::uint8_t reduced : {0, 1}) {
                            now[sg::Fact::lamp_out] = lamp;
                            now[sg::Fact::direction] = direction;
                            now[sg::Fact::block] = block;
                            now[sg::Fact::next] = next;
                            now[sg::Fact::next_reduced] = next == 2 ? reduced : std::uint8_t{0};
                            ask();
                        }
        return {out.begin(), out.end()};
    }
    now[sg::Fact::route] = 0;
    now[sg::Fact::move] = 0;
    now[sg::Fact::next] = now[sg::Fact::next_reduced] = now[sg::Fact::next_red_out] = 0;
    for (const std::uint8_t lamp : {0, 1, 2}) {
        now[sg::Fact::lamp_out] = lamp;
        now[sg::Fact::invitation] = 0;
        ask();
    }
    now[sg::Fact::lamp_out] = 0;
    if ((s.kind == sg::SignalKind::entry || s.kind == sg::SignalKind::exit || s.kind == sg::SignalKind::route) && s.lenses.find("Б") != std::string::npos) {
        now[sg::Fact::invitation] = 1;
        ask();
    }
    for (const auto id : in.routes_from(mast.id))
        for (const auto next : {sg::NextWord::none, sg::NextWord::closed, sg::NextWord::reduced, sg::NextWord::open})
            out.insert(sg::indication(table, in, in.at(id), next).aspect);
    return {out.begin(), out.end()};
}

// --- The zones

SignallingLights::SignallingLights(const sg::World& world, const sg::RouteBinding& binding, simulation::SignalSystem& signals,
                                   std::vector<sg::SignallingZone> zones, std::function<void(const std::string&)> say)
    : world_(world), signals_(signals), masts_(world, binding, signals), choice_(masts_, signals), say_(std::move(say)) {
    for (auto& z : zones) zones_.push_back({.zone = std::move(z)});
    mast_of_.assign(in().signals.size(), -1);
}

SignallingLights::~SignallingLights() {
    for (std::size_t i = 0; i < zones_.size(); ++i) set(i, false);
}

std::string SignallingLights::busy(const std::size_t zone) const {
    const auto& st = world_.state();
    const auto& z = zones_[zone].zone;
    const auto taken = [&](const sg::SectionId id) -> std::string {
        const auto& now = st.sections[ix(id)];
        const auto& s = in().at(id);
        const auto name = (s.station != sg::StationId::none ? in().at(s.station).name + " " : std::string()) + s.name;
        if (now.occupancy != sg::Occupancy::free) return trf("%s is occupied", name.c_str());
        if (now.locked_by != sg::RouteInstanceId::none) return trf("%s is locked in a route", name.c_str());
        return {};
    };
    for (const auto& r : st.routes) {
        const auto& route = in().at(r.route);
        const bool ours = std::find(z.stations.begin(), z.stations.end(), route.station) != z.stations.end() ||
                          (route.stretch != sg::StretchId::none && std::find(z.tracks.begin(), z.tracks.end(), std::pair{route.stretch, route.stretch_track}) != z.tracks.end());
        if (ours) return trf("route %s of station %s is set", route.name.c_str(), in().at(route.station).name.c_str());
    }
    for (const auto id : z.stations)
        for (const auto sec : in().at(id).sections)
            if (auto why = taken(sec); !why.empty()) return why;
    for (const auto& [id, k] : z.tracks) {
        const auto& track = in().at(id).tracks[k];
        for (const auto sec : track.sections)
            if (auto why = taken(sec); !why.empty()) return trf("%s, track %s: %s", in().at(id).name.c_str(), track.name.c_str(), why.c_str());
        if (st.stretches[ix(id)][k].changing_until != 0) return trf("%s, track %s: its direction is being changed", in().at(id).name.c_str(), track.name.c_str());
    }
    return {};
}

void SignallingLights::set(const std::size_t zone, const bool on) {
    if (zone >= zones_.size() || zones_[zone].on == on) return;
    zones_[zone].on = on;
    rebuild();
    light();
}

void SignallingLights::rebuild() {
    std::vector<char> wanted(in().signals.size(), 0);
    totals_.zones = 0;
    for (const auto& z : zones_) {
        if (!z.on) continue;
        ++totals_.zones;
        for (const auto id : z.zone.signals) wanted[ix(id)] = 1;
    }
    // Those that go back to the map, those that come from it.
    std::vector<Lit> now;
    const auto& masts = masts_.masts();
    for (auto& lit : lit_) {
        const auto& mast = masts[lit.mast];
        if (wanted[ix(mast.id)]) {
            now.push_back(std::move(lit));
            continue;
        }
        for (const auto h : lit.heads) signals_.set_answerer(h, simulation::SignalAnswerer::map);
        for (const auto& [unit, mode] : lit.modes) signals_.set_unit_mode(unit, mode);
    }
    for (std::size_t m = 0; m < masts.size(); ++m) {
        const auto& mast = masts[m];
        if (!wanted[ix(mast.id)] || lights(mast.id)) continue;
        Lit lit;
        lit.mast = m;
        lit.heads = choice_.heads(mast);
        if (lit.heads.empty()) continue; // a route indicator on a mast of its own: the map's, its unit's mode too
        // A station's signal is open while the interlocking has it so, whatever the route's database made it.
        if (in().at(mast.id).kind != sg::SignalKind::block)
            for (const auto unit : mast.units) {
                lit.modes.emplace_back(unit, signals_.unit_mode(unit));
                signals_.set_unit_mode(unit, simulation::UnitMode::manual);
            }
        now.push_back(std::move(lit));
    }
    std::sort(now.begin(), now.end(), [](const Lit& a, const Lit& b) { return a.mast < b.mast; });
    lit_ = std::move(now);
    std::fill(mast_of_.begin(), mast_of_.end(), -1);
    totals_.signals = lit_.size();
    totals_.heads = 0;
    for (std::size_t i = 0; i < lit_.size(); ++i) {
        mast_of_[ix(masts[lit_[i].mast].id)] = static_cast<std::int32_t>(i);
        totals_.heads += lit_[i].heads.size();
    }
    // The signals past the borders ours look at.
    std::set<sg::SignalId> ahead;
    for (const auto& lit : lit_) {
        const auto id = masts[lit.mast].id;
        if (in().at(id).kind == sg::SignalKind::block) ahead.insert(in().at(id).block_next);
        else
            for (const auto r : in().routes_from(id)) ahead.insert(in().at(r).block_signal);
    }
    borders_.clear();
    for (std::size_t m = 0; m < masts.size(); ++m)
        if (ahead.contains(masts[m].id) && !lights(masts[m].id)) borders_.push_back({.id = masts[m].id, .mast = m});
    totals_.borders = borders_.size();
    totals_.differ = 0;
    fresh_ = 5;
}

void SignallingLights::see(std::vector<std::pair<sg::SignalId, sg::Seen>>& seen) {
    seen.clear();
    totals_.differ = 0;
    if (borders_.empty()) return;
    const auto began = Clock::now();
    const auto& st = world_.state();
    for (auto& b : borders_) {
        const auto& mast = masts_.masts()[b.mast];
        const auto picture = masts_.picture(mast);
        b.seen = sg::seen_from(picture);
        if (b.seen != sg::Seen::open) seen.emplace_back(b.id, b.seen);
        // Ours says so of it; where it speaks by its code alone nothing of the speed is said.
        auto ours = sg::seen_from(masts_.native_lights(st.signals[ix(b.id)].shown, mast.code));
        if (ours == b.seen) {
            b.apart = 0;
            b.told = false;
            continue;
        }
        ++totals_.differ;
        if (++b.apart < settle_ticks || b.told) continue;
        b.told = true;
        ++totals_.cases;
        if (say_)
            say_(trf("past the border of a zone, signal %s: the map shows %s, the interlocking has %s; the signals before it go by the stricter",
                     masts_.full_name(b.id).c_str(), lights_text(picture).c_str(), lights_text(masts_.native_lights(st.signals[ix(b.id)].shown, mast.code)).c_str()));
    }
    see_ms_ = ms_since(began);
}

void SignallingLights::light() {
    if (lit_.empty()) return;
    const auto began = Clock::now();
    show_all();
    const double ms = std::exchange(see_ms_, 0.0) + ms_since(began);
    ++totals_.steps;
    totals_.ms += ms;
    // The first ones of a zone light every mast of it, and find what each type can show.
    if (fresh_ > 0) {
        --fresh_;
        totals_.first_ms = (std::max)(totals_.first_ms, ms);
    } else totals_.ms_max = (std::max)(totals_.ms_max, ms);
}

std::int32_t SignallingLights::limit_of(const sg::SignalId signal) const {
    if (in().author.routes.empty() || in().at(signal).kind == sg::SignalKind::block) return 0;
    const auto* set = world_.state().from_signal(in(), signal);
    if (!set || !set->signal_open || in().at(set->route).kind != sg::RouteKind::train) return 0;
    const auto* own = in().author_of(set->route);
    return own ? own->speed_kmh : 0;
}

void SignallingLights::show_all() {
    const auto& st = world_.state();
    // The game's junctions are set after the interlocking's step (the host's write_game): what goes by them is looked at
    // again in the next one.
    const auto again = std::exchange(thrown_, {});
    points_.resize(st.switches.size(), 0);
    for (std::size_t i = 0; i < st.switches.size(); ++i) {
        if (st.switches[i].rev == points_[i]) continue;
        points_[i] = st.switches[i].rev;
        const auto station = in().at(static_cast<sg::SwitchId>(i)).station;
        if (std::find(thrown_.begin(), thrown_.end(), station) == thrown_.end()) thrown_.push_back(station);
    }
    for (auto& lit : lit_) {
        const auto& mast = masts_.masts()[lit.mast];
        const auto aspect = st.signals[ix(mast.id)].shown;
        const auto limit = limit_of(mast.id);
        const bool other = lit.shown != aspect || lit.limit != limit;
        if (!other) {
            // Closed ones alone: past an open one the points are locked.
            const auto& s = in().at(mast.id);
            if (again.empty() || s.kind == sg::SignalKind::block || (aspect != sg::Aspect::red && aspect != sg::Aspect::blue) ||
                std::find(again.begin(), again.end(), s.station) == again.end())
                continue;
        }
        if (lit.shown != aspect) ++totals_.shown;
        lit.shown = aspect;
        lit.limit = limit;
        const auto show = choice_.show(mast, aspect);
        for (const auto& h : show.heads) {
            signals_.set_answerer(h.head, simulation::SignalAnswerer::openrts);
            // The author's speed only lowers what the lights let a train do.
            const float speed = limit > 0 && h.aspect != formats::SignalAspect::stop ? static_cast<float>(limit) / 3.6f : -1.0f;
            signals_.answer(h.head, {.aspect = h.aspect, .draw_state = h.draw_state, .speed = speed > 0.0f && (h.speed < 0.0f || h.speed > speed) ? speed : h.speed});
        }
        if (show.match == MastShow::Match::same || show.match == MastShow::Match::closed) continue;
        const auto key = masts_.full_name(mast.id) + '|' + std::string(sg::aspect_key(aspect));
        if (++misses_[key] == 1 && say_)
            say_(trf("signal %s: its mast cannot show %s, it shows %s", masts_.full_name(mast.id).c_str(), lights_text(lights_of(aspect)).c_str(), lights_text(show.lights).c_str()));
    }
}

std::string SignallingLights::status() const {
    if (zones_.empty()) return tr("the signals' lights: the map's signalling everywhere (the map has no file of zones, signalling.json5)");
    std::string text = trf("the signals' lights: zones %zu, lit by openRTS %zu; signals %zu, heads %zu; past the borders the map's signals looked at %zu, of them "
                           "saying another thing than the interlocking now %zu, in all %zu times",
                           zones_.size(), totals_.zones, totals_.signals, totals_.heads, totals_.borders, totals_.differ, totals_.cases);
    if (totals_.steps > 0)
        text += '\n' + trf("lighting them takes %.3f ms a step (the longest %.2f ms, the first %.1f ms); memory about %.0f kB", totals_.ms / static_cast<double>(totals_.steps), totals_.ms_max,
                           totals_.first_ms, static_cast<double>(memory()) / 1024.0);
    for (std::size_t i = 0; i < zones_.size(); ++i) {
        const auto& z = zones_[i];
        std::string what;
        for (const auto id : z.zone.stations) what += (what.empty() ? "" : ", ") + in().at(id).name;
        for (const auto& [id, k] : z.zone.tracks) what += (what.empty() ? "" : ", ") + in().at(id).name + ":" + in().at(id).tracks[k].name;
        text += '\n';
        text += trf("%zu. %s: %s (%s; %zu signals)", i + 1, z.zone.name.c_str(), z.on ? "openRTS" : tr("the map's signalling"), what.c_str(), z.zone.signals.size());
    }
    return text;
}

std::vector<std::string> SignallingLights::unreachable() const {
    std::vector<std::string> out;
    MastChoice choice(masts_, signals_);
    std::set<sg::SignalId> ours;
    for (const auto& z : zones_) ours.insert(z.zone.signals.begin(), z.zone.signals.end());
    for (const auto& mast : masts_.masts()) {
        if (!ours.contains(mast.id)) continue;
        for (const auto aspect : choice.asked_of(mast)) {
            const auto show = choice.show(mast, aspect);
            if (show.match == MastShow::Match::same || show.match == MastShow::Match::closed) continue;
            out.push_back(trf("%s (%s): no %s, instead %s", masts_.full_name(mast.id).c_str(), in().at(mast.id).lenses.c_str(), lights_text(lights_of(aspect)).c_str(),
                              lights_text(show.lights).c_str()));
        }
    }
    return out;
}

std::size_t SignallingLights::memory() const {
    std::size_t bytes = masts_.memory() + lit_.capacity() * sizeof(Lit) + borders_.capacity() * sizeof(Border) + mast_of_.capacity() * sizeof(std::int32_t);
    for (const auto& l : lit_) bytes += l.heads.capacity() * sizeof(std::uint32_t) + l.modes.capacity() * sizeof(l.modes[0]);
    return bytes;
}

} // namespace openrts::server
