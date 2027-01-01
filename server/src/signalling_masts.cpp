// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The masts of the route's own signals as the interlocking names them (signalling_masts.hpp).

#include "signalling_masts.hpp"

#include <openrts/core/json5.hpp>
#include <openrts/server/signalling_route_host.hpp>
#include <openrts/signalling/canonical.hpp>
#include <openrts/signalling/explain.hpp>
#include <openrts/signalling/review.hpp>
#include <openrts/signalling/reasons.hpp>
#include <openrts/signalling/route_infrastructure.hpp>
#include <openrts/simulation/signal_reading.hpp>

#include <algorithm>
#include <cmath>
#include <set>

namespace openrts::server {

namespace sg = signalling;
namespace canon = signalling::canon;
using core::json5::Value;

namespace {

[[nodiscard]] const char* key_of(const sg::SignalKind kind) {
    switch (kind) {
    case sg::SignalKind::entry: return "entry";
    case sg::SignalKind::exit: return "exit";
    case sg::SignalKind::route: return "route";
    case sg::SignalKind::shunt: return "shunt";
    case sg::SignalKind::block: return "block";
    }
    return "?";
}
[[nodiscard]] const char* key_of(const sg::Occupancy o) {
    return o == sg::Occupancy::free ? "free" : o == sg::Occupancy::occupied ? "occupied" : "unknown";
}
[[nodiscard]] const char* key_of(const sg::Phase p) {
    switch (p) {
    case sg::Phase::requested: return "requested";
    case sg::Phase::waiting: return "waiting";
    case sg::Phase::locked_preliminary: return "locked_preliminary";
    case sg::Phase::locked_full: return "locked_full";
    case sg::Phase::throwing: return "throwing";
    case sg::Phase::open: return "open";
    case sg::Phase::closed_by_train: return "closed_by_train";
    case sg::Phase::releasing: return "releasing";
    case sg::Phase::cancelling: return "cancelling";
    case sg::Phase::ended: return "ended";
    case sg::Phase::refused: return "refused";
    case sg::Phase::beyond: return "beyond";
    }
    return "?";
}
[[nodiscard]] const char* key_of(const simulation::UnitMode m) {
    return m == simulation::UnitMode::manual ? "manual" : m == simulation::UnitMode::open ? "open" : "automatic";
}
[[nodiscard]] Value array(std::vector<Value> items) {
    Value v;
    v.kind = core::json5::Kind::array;
    v.items = std::move(items);
    return v;
}

} // namespace

MastLights code_of(const formats::SignalAspect aspect) {
    using A = formats::SignalAspect;
    switch (aspect) {
    case A::approach_1:
    case A::approach_2: return {.yellow = 1};
    case A::approach_3:
    case A::clear_1:
    case A::clear_2: return {.green = 1};
    default: return {.red = 1};
    }
}
MastLights code_of(const sg::CabCode code) {
    switch (code) {
    case sg::CabCode::none: return {};
    case sg::CabCode::yellow: return {.yellow = 1};
    case sg::CabCode::green: return {.green = 1};
    default: return {.red = 1};
    }
}
MastLights RouteMasts::native_lights(const sg::Aspect aspect, const bool code) const {
    return code ? code_of(world.aspects().code(aspect)) : lights_of(aspect);
}

MastLights lights_of(const std::span<const simulation::LitLight> lit) {
    MastLights l;
    for (const auto& one : lit) {
        switch (one.colour) {
        case simulation::LightColour::red: ++l.red; break;
        case simulation::LightColour::yellow: ++(one.flashing ? l.yellow_flashing : l.yellow); break;
        case simulation::LightColour::green: ++(one.stripe ? l.stripe : one.flashing ? l.green_flashing : l.green); break;
        case simulation::LightColour::white: ++(one.flashing ? l.white_flashing : l.white); break;
        case simulation::LightColour::blue: ++l.blue; break;
        case simulation::LightColour::other: ++l.other; break;
        }
    }
    return l;
}

RouteMasts::RouteMasts(const sg::World& w, const sg::RouteBinding& binding, const simulation::SignalSystem& s) : world(w), signals(s) {
    bind(binding);
}

float RouteMasts::lens_of(const formats::SignalType& type, const bool white) const {
    float size = 0.0f;
    for (const auto& light : type.lights) {
        const auto* colour = signals.config().find_colour(light.colour);
        const auto seen = colour ? simulation::light_colour(colour->argb) : std::nullopt;
        if (!seen || *seen == simulation::LightColour::other || (*seen == simulation::LightColour::white) != white) continue;
        size = (std::max)(size, light.radius);
    }
    return size;
}
const RouteMasts::Pictures* RouteMasts::pictures_of(const formats::SignalType* type, const bool indicator) {
    const auto [it, made] = pictures.try_emplace({type, indicator});
    if (!made) return &it->second;
    std::uint32_t most = 0;
    for (const auto& d : type->draw_states) most = (std::max)(most, static_cast<std::uint32_t>(d.index));
    it->second.resize(std::size_t{most} + 1);
    simulation::SignalHead head;
    head.type = type;
    for (std::uint32_t d = 0; d <= most; ++d) {
        head.draw_state = static_cast<float>(d);
        auto& l = it->second[d] = lights_of(simulation::head_lights(head, signals.config()));
        if (indicator) l.white = l.white_flashing = 0;
    }
    return &it->second;
}

void RouteMasts::bind(const sg::RouteBinding& binding) {
    const auto& heads = signals.heads();
    std::map<std::pair<std::uint32_t, bool>, std::vector<std::uint32_t>> by_place;
    for (std::uint32_t h = 0; h < heads.size(); ++h)
        if (heads[h].placed && heads[h].type) by_place[{heads[h].node, heads[h].forward}].push_back(h);
    for (std::size_t i = 0; i < in().signals.size() && i < binding.signal_items.size(); ++i) {
        const auto& s = in().signals[i];
        Mast w;
        w.id = static_cast<sg::SignalId>(i);
        for (const auto item : binding.signal_items[i])
            if (const auto unit = signals.unit_of_item(item); unit && std::find(w.units.begin(), w.units.end(), *unit) == w.units.end()) w.units.push_back(*unit);
        for (const auto unit : w.units) signal_of_unit.emplace(unit, w.id);
        std::vector<std::uint32_t> mast;
        for (const auto unit : w.units)
            for (const auto h : signals.unit_heads(unit))
                if (heads[h].type) mast.push_back(h);
        // No mast, no block's end there: the interlocking shows nothing by itself.
        if (mast.empty() || s.als_only || s.through) {
            ++(mast.empty() || s.als_only ? no_mast_ : no_border_);
            continue;
        }
        std::vector<const formats::SignalType*> types;
        float lens = 0.0f;
        for (const auto h : mast) {
            types.push_back(heads[h].type);
            lens = (std::max)(lens, lens_of(*heads[h].type, false));
        }
        // A white lens that stands apart is the mast's (invitation_lamps).
        if (const auto first = std::find_if(mast.begin(), mast.end(), [&](const auto h) { return heads[h].placed; }); first != mast.end()) {
            std::map<double, std::vector<std::uint32_t>> beside;
            for (const auto h : by_place[{heads[*first].node, heads[*first].forward}])
                if (std::find(mast.begin(), mast.end(), h) == mast.end() && std::abs(heads[h].offset - heads[*first].offset) <= simulation::invitation_head_reach)
                    beside[heads[h].offset].push_back(h);
            for (const auto& [_, list] : beside) {
                std::vector<const formats::SignalType*> apart;
                for (const auto h : list) apart.push_back(heads[h].type);
                if (simulation::white_lens_apart(types, apart, signals.config())) mast.insert(mast.end(), list.begin(), list.end());
            }
        }
        bool lights = false;
        for (const auto h : mast) {
            const auto* type = heads[h].type;
            const bool indicator = lens > 0.0f && lens_of(*type, false) == 0.0f && lens_of(*type, true) < 0.5f * lens;
            const auto* p = pictures_of(type, indicator);
            for (auto l : *p) {
                lights = lights || !l.dark();
                l.yellow = static_cast<std::uint8_t>(yellows(l));
                l.green = static_cast<std::uint8_t>(l.green + l.green_flashing);
                l.white = static_cast<std::uint8_t>(l.white + l.white_flashing);
                l.yellow_flashing = l.green_flashing = l.white_flashing = 0;
                w.has = joined(w.has, l);
            }
            w.heads.push_back({.head = h, .pictures = p, .indicator = indicator});
        }
        if (!s.lenses.empty()) {
            const auto letters = [&](const std::string_view letter) {
                int count = 0;
                for (auto at = s.lenses.find(letter); at != std::string::npos; at = s.lenses.find(letter, at + letter.size())) ++count;
                return count;
            };
            w.unknown = letters("Ж") < w.has.yellow || letters("З") < w.has.green;
        }
        // Heads that light nothing in any state: a train signal's still give the cab its code.
        if (!lights) w.code = std::any_of(types.begin(), types.end(), [](const auto* t) { return t->function == formats::SignalFunction::normal; });
        if (!lights && !w.code) {
            ++no_lights_;
            std::string names;
            for (const auto* type : types) names += (names.empty() ? "" : " + ") + type->name;
            auto& [count, example] = dark_types_[names];
            if (++count == 1) example = full_name(w.id);
            continue;
        }
        masts_.push_back(std::move(w));
    }
}

MastLights RouteMasts::picture(const Mast& w) const {
    MastLights l;
    const auto& heads = signals.heads();
    if (w.code) {
        auto best = formats::SignalAspect::stop;
        for (const auto& h : w.heads)
            if (heads[h.head].type->function == formats::SignalFunction::normal) best = (std::max)(best, heads[h.head].aspect());
        return code_of(best);
    }
    for (const auto& h : w.heads) {
        const float draw = simulation::reading_of(heads[h.head]).draw_state;
        if (draw < 0.0f || static_cast<std::size_t>(draw) >= h.pictures->size()) continue;
        l = joined(l, (*h.pictures)[static_cast<std::size_t>(draw)]);
    }
    return l;
}

void RouteMasts::follow(Mast& mast) const {
    for (auto& h : mast.heads)
        if (const float draw = simulation::reading_of(signals.heads()[h.head]).draw_state; draw != h.draw) h.draw_was = std::exchange(h.draw, draw);
}

sg::GameSignal RouteMasts::game(const Mast& w, const MastLights& picture, const bool inputs) const {
    auto g = game_signal(signals, w.units, inputs);
    g.lights = picture;
    return g;
}

sg::GameSignal game_signal(const simulation::SignalSystem& signals, const std::span<const std::uint32_t> units, const bool inputs) {
    sg::GameSignal g;
    if (units.empty()) return g;
    const auto unit = units.front();
    g.aspect = static_cast<std::uint8_t>(signals.unit_aspect(unit));
    const auto next = signals.unit_next(unit);
    g.next = next ? static_cast<std::uint8_t>(signals.unit_aspect(*next)) : sg::GameSignal::no_next;
    const auto mode = signals.unit_mode(unit);
    g.mode = static_cast<std::uint8_t>((mode == simulation::UnitMode::manual ? 0 : mode == simulation::UnitMode::open ? 1 : 2) + (signals.unit_held(unit) ? 4 : 0) +
                                       (signals.unit_pinned(unit) ? 8 : 0) + (signals.unit_lit(unit) ? 16 : 0));
    if (!inputs) return g;
    const auto head = leading_head(signals, units);
    g.route_set = head ? 1 : 0;
    if (head) g.block_state = static_cast<std::int8_t>(std::clamp(signals.block_state(*head), 0, 2));
    return g;
}

std::size_t RouteMasts::memory() const {
    std::size_t bytes = masts_.capacity() * sizeof(Mast);
    for (const auto& m : masts_) bytes += m.heads.capacity() * sizeof(Head) + m.units.capacity() * sizeof(std::uint32_t);
    for (const auto& [_, p] : pictures) bytes += p.capacity() * sizeof(MastLights) + 64;
    return bytes + signal_of_unit.size() * 48;
}

sg::SignalId RouteMasts::signal_of(const std::uint32_t unit) const {
    const auto it = signal_of_unit.find(unit);
    return it == signal_of_unit.end() ? sg::SignalId::none : it->second;
}

const sg::RouteInstance* RouteMasts::route_from(const sg::SignalId id) const { return world.state().from_signal(in(), id); }
sg::SignalId RouteMasts::native_next(const sg::SignalId id) const {
    const auto& s = in().at(id);
    if (s.kind == sg::SignalKind::block) return s.block_next;
    const auto* inst = route_from(id);
    if (!inst) return sg::SignalId::none;
    const auto& r = in().at(inst->route);
    return r.block_signal != sg::SignalId::none ? r.block_signal : r.next_signal;
}
std::vector<sg::SectionId> RouteMasts::native_ahead(const sg::SignalId id) const {
    const auto& s = in().at(id);
    if (s.kind == sg::SignalKind::block) return s.block;
    if (const auto* inst = route_from(id)) {
        const auto& r = in().at(inst->route);
        auto list = r.sections;
        if (r.track_end || r.destination == sg::SectionId::none) {
        } else if (std::find(list.begin(), list.end(), r.destination) == list.end()) {
            list.push_back(r.destination);
        }
        for (const auto b : r.block)
            if (std::find(list.begin(), list.end(), b) == list.end()) list.push_back(b);
        return list;
    }
    return s.ahead != sg::SectionId::none ? std::vector<sg::SectionId>{s.ahead} : std::vector<sg::SectionId>{};
}

std::optional<std::uint32_t> leading_head(const simulation::SignalSystem& signals, const std::span<const std::uint32_t> units) {
    std::optional<std::uint32_t> found;
    for (const auto unit : units)
        for (const auto h : signals.unit_heads(unit)) {
            const auto& head = signals.heads()[h];
            if (!head.placed || !head.type || signals.route_set(h) == 0) continue;
            if (head.type->function == formats::SignalFunction::normal) return h;
            if (!found) found = h;
        }
    return found;
}

std::optional<sg::GameExplanation> script_why(const simulation::SignalSystem& signals, const std::uint32_t item) {
    const auto unit = signals.dispatched() ? signals.unit_of_item(item) : std::nullopt;
    if (!unit) return std::nullopt;
    return sg::explain(game_signal(signals, std::span(&*unit, 1), true));
}

// --- The card

std::string RouteMasts::station_of(const sg::Signal& s) const {
    if (s.station != sg::StationId::none) return in().at(s.station).name;
    return s.stretch != sg::StretchId::none ? in().at(s.stretch).name : std::string();
}
std::string RouteMasts::full_name(const sg::SignalId id) const {
    return sg::signal_full_name(in(), id);
}

Value RouteMasts::game_side(const Mast& w, const MastLights& game) const {
    auto side = canon::object();
    canon::put(side, "lights", canon::text(lights_key(game)));
    std::vector<Value> units;
    for (const auto u : w.units) {
        auto unit = canon::object();
        canon::put(unit, "unit", canon::number(u));
        canon::put(unit, "mode", canon::text(key_of(signals.unit_mode(u))));
        if (signals.unit_held(u)) canon::put(unit, "held", canon::boolean(true));
        if (signals.unit_pinned(u)) canon::put(unit, "pinned", canon::boolean(true));
        canon::put(unit, "aspect", canon::text(formats::to_string(signals.unit_aspect(u))));
        if (const auto next = signals.unit_next(u)) {
            auto n = canon::object();
            const auto named = signal_of_unit.find(*next);
            canon::put(n, "unit", canon::number(*next));
            if (named != signal_of_unit.end()) canon::put(n, "signal", canon::text(full_name(named->second)));
            canon::put(n, "aspect", canon::text(formats::to_string(signals.unit_aspect(*next))));
            // Of several train heads each its own: a script may ask the strongest or the weakest.
            std::vector<Value> each;
            for (const auto h : signals.unit_heads(*next))
                if (const auto& head = signals.heads()[h]; head.type && head.type->function == formats::SignalFunction::normal)
                    each.push_back(canon::number(std::trunc(simulation::reading_of(head).state)));
            if (each.size() > 1) canon::put(n, "heads", array(std::move(each)));
            canon::put(unit, "next", std::move(n));
        }
        std::vector<Value> heads;
        for (const auto h : signals.unit_heads(u)) {
            const auto& head = signals.heads()[h];
            const auto shown = simulation::reading_of(head);
            auto one = canon::object();
            canon::put(one, "item", canon::number(head.track_item));
            canon::put(one, "type", canon::text(head.type ? head.type->name : std::string()));
            canon::put(one, "state", canon::number(std::trunc(shown.state)));
            canon::put(one, "draw", canon::number(std::trunc(shown.draw_state)));
            for (const auto& mine : w.heads)
                if (mine.head == h && mine.draw_was >= 0.0f) canon::put(one, "draw_was", canon::number(std::trunc(mine.draw_was)));
            canon::put(one, "enabled", canon::number(std::trunc(head.enabled)));
            canon::put(one, "features", canon::number(head.features));
            canon::put(one, "route_set", canon::number(signals.route_set(h)));
            canon::put(one, "block_state", canon::number(signals.block_state(h)));
            heads.push_back(std::move(one));
        }
        canon::put(unit, "heads", array(std::move(heads)));
        units.push_back(std::move(unit));
    }
    canon::put(side, "units", array(std::move(units)));
    return side;
}
Value RouteMasts::native_side(const Mast& w, const sg::Aspect native) const {
    auto side = canon::object();
    const auto& st = world.state();
    canon::put(side, "aspect", canon::text(std::string(sg::aspect_key(native))));
    canon::put(side, "lights", canon::text(lights_key(native_lights(native, w.code))));
    // Which rules of the aspect table gave it (aspect_table.hpp), by their lasting names.
    if (const auto i = world.indication(w.id); i.aspect == native && i.rule != sg::RuleId::none) {
        canon::put(side, "rule", canon::text(std::string(world.aspects().rule(i))));
        if (i.mast != sg::RuleId::none) canon::put(side, "mast_rule", canon::text(std::string(world.aspects().mast(i))));
    }
    if (const auto next = native_next(w.id); next != sg::SignalId::none) {
        auto n = canon::object();
        canon::put(n, "signal", canon::text(full_name(next)));
        canon::put(n, "aspect", canon::text(std::string(sg::aspect_key(st.signals[ix(next)].shown))));
        canon::put(side, "next", std::move(n));
    }
    if (st.signals[ix(w.id)].fault != sg::LampFault::none) canon::put(side, "lamp_fault", canon::boolean(true));
    if (st.signals[ix(w.id)].blocked) canon::put(side, "blocked", canon::boolean(true));
    return side;
}

void RouteMasts::put_place(Value& v, const Mast& w) const {
    const auto& s = in().at(w.id);
    canon::put(v, "station", canon::text(station_of(s)));
    canon::put(v, "signal", canon::text(s.name));
    canon::put(v, "key", canon::text(s.key)); // its own name among the line's: a snapshot's signals go by it
    canon::put(v, "kind", canon::text(key_of(s.kind)));
    if (w.code) canon::put(v, "by_code", canon::boolean(true)); // no lamps: the lights are the code's colours
    else {
        canon::put(v, "lenses", canon::text(s.lenses)); // as the interlocking has them, top first
        canon::put(v, "mast", canon::text(lights_key(w.has))); // the most the mast's heads light of each colour
    }
}

void RouteMasts::put_sides(Value& v, const Mast& w, const MastLights& game, const sg::Aspect native) const {
    const auto& s = in().at(w.id);
    const auto& st = world.state();
    canon::put(v, "game", game_side(w, game));
    canon::put(v, "native", native_side(w, native));
    const auto* inst = route_from(w.id);
    if (inst) {
        const auto& r = in().at(inst->route);
        auto route_v = canon::object();
        canon::put(route_v, "name", canon::text(r.name));
        canon::put(route_v, "kind", canon::text(r.kind == sg::RouteKind::shunting ? "shunting" : "train"));
        canon::put(route_v, "phase", canon::text(key_of(inst->phase)));
        canon::put(route_v, "signal_open", canon::boolean(inst->signal_open));
        if (inst->invitation) canon::put(route_v, "invitation", canon::boolean(true));
        if (const auto why = sg::describe(inst->why, in(), &st); !why.empty()) canon::put(route_v, "why", canon::text(why));
        std::vector<Value> switches;
        for (const auto& set : r.switches) {
            const auto& now = st.switches[ix(set.sw)];
            auto one = canon::object();
            canon::put(one, "number", canon::text(in().at(set.sw).number));
            canon::put(one, "wanted", canon::text(set.minus ? "minus" : "plus"));
            canon::put(one, "position", canon::text(now.position == sg::Position::plus    ? "plus"
                                                    : now.position == sg::Position::minus ? "minus"
                                                    : now.position == sg::Position::moving ? "moving"
                                                                                           : "lost"));
            canon::put(one, "locked", canon::boolean(now.locked_by != sg::RouteInstanceId::none));
            switches.push_back(std::move(one));
        }
        canon::put(route_v, "switches", array(std::move(switches)));
        canon::put(v, "route", std::move(route_v));
    }
    std::vector<Value> sections;
    std::set<std::uint64_t> on;
    for (const auto sec : native_ahead(w.id)) {
        const auto& now = st.sections[ix(sec)];
        auto one = canon::object();
        canon::put(one, "name", canon::text(in().at(sec).name));
        canon::put(one, "state", canon::text(key_of(now.occupancy)));
        if (now.locked_by != sg::RouteInstanceId::none) canon::put(one, "locked", canon::boolean(true));
        if (const auto* train = st.train_in(sec)) {
            canon::put(one, "train", canon::text(train->number.empty() ? "id " + std::to_string(static_cast<std::uint64_t>(train->id)) : train->number));
        }
        sections.push_back(std::move(one));
    }
    canon::put(v, "sections", array(std::move(sections)));
    const auto stretch = s.stretch != sg::StretchId::none ? s.stretch : inst ? in().at(inst->route).stretch : sg::StretchId::none;
    if (stretch != sg::StretchId::none) {
        const auto track = s.stretch != sg::StretchId::none ? s.stretch_track : in().at(inst->route).stretch_track;
        const auto& now = st.stretches[ix(stretch)][track];
        auto one = canon::object();
        canon::put(one, "stretch", canon::text(in().at(stretch).name));
        canon::put(one, "track", canon::text(in().at(stretch).tracks[track].name));
        canon::put(one, "runs", canon::text(now.dir > 0 ? "odd" : "even"));
        canon::put(one, "by_default", canon::text(in().at(stretch).tracks[track].normal_dir > 0 ? "odd" : "even"));
        if (now.asked != 0) canon::put(one, "asked", canon::text(now.asked > 0 ? "odd" : "even"));
        if (now.changing_until != 0) canon::put(one, "changing", canon::boolean(true));
        canon::put(v, "direction", std::move(one));
    }
}


} // namespace openrts::server
