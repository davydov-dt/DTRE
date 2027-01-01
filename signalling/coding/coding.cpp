// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The codes in the rails, section by section (include/openrts/signalling/coding.hpp).

#include <openrts/signalling/coding.hpp>
#include <openrts/signalling/group_signals.hpp>

#include <openrts/ui/text.hpp>

#include <algorithm>
#include <utility>

namespace openrts::signalling {

using ui::tr;
using ui::trf;

namespace {

// Does a code end at the signal: a train's signal with a mast, or a block's border without one. The shunting ones stand
// on a train's way and tell it nothing, the masts onto a depot's track are no train's.
bool tells_trains(const Signal& s) { return s.kind != SignalKind::shunt && !s.inward; }

SectionCode none(const CodeWhy why, const int dir = 0) {
    SectionCode out;
    out.why = why;
    out.dir = static_cast<std::int8_t>(dir);
    return out;
}

// The way the train of a route from a group signal's track runs over a section before that signal; 0: it is none of those.
int before_group(const Infrastructure& in, const RouteInstance& inst, const SectionId section) {
    if (const auto* lead = inst.from != SectionId::none ? lead_of(in, inst) : nullptr)
        for (std::size_t i = 0; i < lead->path.size(); ++i)
            if (in.edges[lead->path[i]].section == section) return dir_over(in, *lead, i);
    return 0;
}

// A station's track by its number: the section's own, or of the track it is a part of («IIП(2)»). Empty: no such track.
std::string_view track_number(const Section& s) {
    if (!s.track.empty()) return s.track;
    constexpr std::string_view part = "П(";
    const std::string_view name = s.name;
    const auto at = name.find(part);
    if (s.kind != SectionKind::track || at == std::string_view::npos || at == 0 || std::string_view("0123456789IVX").find(name.front()) == std::string_view::npos) return {};
    return name.substr(0, at);
}
bool roman(const std::string_view number) { return !number.empty() && std::string_view("IVX").find(number.front()) != std::string_view::npos; }

} // namespace

CabCode stricter(const CabCode a, const CabCode b) noexcept {
    if (a == CabCode::none) return b;
    return b == CabCode::none ? a : std::min(a, b);
}

bool Coding::coded_track(const SectionId section) const {
    if (const auto it = settings.tracks.find(section); it != settings.tracks.end()) return it->second;
    return settings.side_tracks || main_track(section);
}

Coding::Coding(const Infrastructure& in, const AspectTable& aspects, std::shared_ptr<const CodingTable> table)
    : settings(table->settings()), in_(in), aspects_(aspects), table_(std::move(table)), of_(in.sections.size()), main_(in.sections.size(), 0), routed_(in.sections.size(), 0), behind_(in.sections.size() * 2, SignalId::none) {
    for (std::size_t i = 0; i < in.signals.size(); ++i)
        if (const auto& s = in.signals[i]; s.behind != SectionId::none && tells_trains(s)) behind_[place(s.behind, s.dir)] = static_cast<SignalId>(i);
    // The stretches' sections, and what lies in the middle of their blocks without being theirs: a branch's switches.
    for (std::size_t i = 0; i < in.sections.size(); ++i)
        if (const auto& s = in.sections[i]; s.stretch != StretchId::none) of_[i] = {s.stretch, s.stretch_track};
    for (const auto& r : in.routes)
        if (r.kind == RouteKind::train)
            for (const auto s : r.sections) routed_[ix(s)] = 1;
    for (const auto& s : in.signals)
        if (s.stretch != StretchId::none)
            for (const auto id : s.block)
                if (of_[ix(id)].stretch == StretchId::none && !routed_[ix(id)]) of_[ix(id)] = {s.stretch, s.stretch_track};
    // The main tracks: where a station has no Roman number at all, by the ways that run straight.
    std::vector<char> numbered(in.stations.size(), 0), into(in.sections.size(), 0), out(in.sections.size(), 0);
    for (std::size_t i = 0; i < in.sections.size(); ++i)
        if (const auto& s = in.sections[i]; s.station != StationId::none && roman(track_number(s))) main_[i] = numbered[ix(s.station)] = 1;
    for (const auto& r : in.routes) {
        if (r.kind != RouteKind::train || r.diverging) continue;
        if (r.cls == RouteClass::reception && r.destination != SectionId::none) into[ix(r.destination)] = 1;
        if (r.cls == RouteClass::departure && r.start != SignalId::none && in.at(r.start).behind != SectionId::none) out[ix(in.at(r.start).behind)] = 1;
    }
    for (std::size_t i = 0; i < in.sections.size(); ++i)
        if (const auto& s = in.sections[i]; s.station != StationId::none && !numbered[ix(s.station)] && into[i] && out[i] && !track_number(s).empty()) main_[i] = 1;
}

SectionId Coding::next_section(const State& state, const SectionId section, int& dir) const {
    const auto& sec = in_.at(section);
    if (sec.edges.empty()) return SectionId::none;
    // From a switch's stem every way out of the section is one the switches lie for.
    auto edge = sec.switches.empty() || in_.at(sec.switches.front()).stem == no_edge ? sec.edges.front() : in_.at(sec.switches.front()).stem;
    for (std::size_t steps = 0; steps <= sec.edges.size(); ++steps) {
        edge = next_edge(state, edge, dir);
        if (edge == no_edge) break;
        if (in_.edges[edge].section != section) return in_.edges[edge].section;
    }
    return SectionId::none;
}

std::uint32_t Coding::next_edge(const State& state, const std::uint32_t edge, int& dir) const {
    const auto node = in_.far_node(edge, dir);
    const auto on = in_.ways(node, dir, edge);
    if (on[0] == no_edge || on[1] == no_edge) return on[0];
    const auto sw = in_.nodes[node].sw;
    if (sw == SwitchId::none) return no_edge;
    return state.switches[ix(sw)].minus ? in_.at(sw).minus : in_.at(sw).plus;
}

SignalId Coding::ahead_of(const State& state, SectionId section, int dir, std::vector<SectionId>* between) const {
    for (std::size_t steps = 0; steps <= in_.sections.size(); ++steps) {
        const auto id = behind_[place(section, dir)];
        // Past the joints no block ends at (Signal::through), and those with nothing at them.
        if (id != SignalId::none && !in_.at(id).through) return id;
        section = id != SignalId::none ? in_.at(id).ahead : next_section(state, section, dir);
        if (section == SectionId::none || of_[ix(section)].stretch == StretchId::none) break;
        if (between) between->push_back(section);
    }
    return SignalId::none;
}

SectionCode& Coding::by_ahead(SectionCode& out, const State& state, const SignalId ahead) const {
    if (ahead == SignalId::none) {
        out.why = CodeWhy::no_signal;
        out.given = false;
        return out;
    }
    out.ahead = ahead;
    const auto shown = indication(aspects_, in_, state, ahead);
    const auto& m = aspects_.meaning(shown);
    const auto answer = table_->answer(m.permit, m.speed, m.next);
    out.code = answer.code;
    out.rule = answer.rule;
    // A mast's lights may ask for more than the meaning does.
    if (const auto code = stricter(out.code, shown.code); !in_.at(ahead).als_only && out.code != CabCode::none && code != out.code) {
        out.code = code;
        out.by_lights = true;
    }
    // The map lights it: what it says there may be stricter.
    for (const auto& [signal, seen] : state.seen) {
        if (signal != ahead || seen == Seen::open) continue;
        const auto code = stricter(out.code, seen == Seen::closed ? CabCode::red_yellow : CabCode::yellow);
        out.by_map = out.by_map || code != out.code;
        out.code = code;
    }
    return out;
}

SectionCode Coding::code(const State& state, const SectionId section, const int dir) const {
    const auto& sec = in_.at(section);
    // A piece of track taken between here and the signal: the code comes from there, the first wheels take it.
    const auto taken = [&](SectionCode& out, const auto& between) {
        for (const auto s : between)
            if (s != section && state.sections[ix(s)].occupancy == Occupancy::occupied) {
                out.code = CabCode::none;
                out.why = CodeWhy::shunted;
                out.taken = s;
                return;
            }
    };

    const auto* inst = state.instance(state.sections[ix(section)].locked_by);
    if (const auto& of = of_[ix(section)]; of.stretch != StretchId::none && !inst) {
        const auto& track = in_.at(of.stretch).tracks[of.track];
        const auto& now = state.stretches[ix(of.stretch)][of.track];
        if (track.semi_automatic && !settings.semi_automatic) {
            auto out = none(CodeWhy::semi_automatic, dir);
            out.given = false;
            return out;
        }
        if (now.changing_until != 0) return none(CodeWhy::turning, dir);
        if (now.dir != dir) return none(CodeWhy::against, dir);
        SectionCode out{.why = CodeWhy::block, .dir = static_cast<std::int8_t>(dir)};
        std::vector<SectionId> between; // the rest of the block, up to that signal
        by_ahead(out, state, ahead_of(state, section, dir, &between));
        if (out.why == CodeWhy::block) taken(out, between);
        return out;
    }

    if (inst) {
        const auto& r = in_.at(inst->route);
        if (r.kind == RouteKind::shunting) return none(CodeWhy::shunting, dir);
        // White from the signal on, whatever piece has a switch and which has none; the track it leads to, and the
        // stretch, are coded as ever, and so is a way that turns off over gentle switches alone.
        const auto sharp = [&](const SwitchSetting& w) { return !w.flank && in_.diverges(w.sw, w.minus) && !in_.at(w.sw).gentle; };
        // Between the picked track and its group signal: that signal's code, as on the track.
        if (const int before = before_group(in_, *inst, section); before != 0) {
            if (dir != 0 && before != dir) return none(CodeWhy::against, before);
            const auto& lead = *lead_of(in_, *inst);
            SectionCode out{.why = CodeWhy::route, .dir = static_cast<std::int8_t>(before), .route = inst->id};
            if (!settings.diverging && std::any_of(lead.switches.begin(), lead.switches.end(), sharp)) {
                out.why = CodeWhy::diverging;
                return out;
            }
            by_ahead(out, state, r.start);
            taken(out, std::vector<SectionId>(std::find(lead.sections.begin(), lead.sections.end(), section) + 1, lead.sections.end()));
            return out;
        }
        const auto here = std::find(r.sections.begin(), r.sections.end(), section);
        int way = r.end_dir();
        for (std::size_t i = 0; i < r.path.size(); ++i)
            if (in_.edges[r.path[i]].section == section) {
                way = r.dir_at(i);
                break;
            }
        SectionCode out{.why = CodeWhy::route, .dir = static_cast<std::int8_t>(way), .route = inst->id};
        const auto no = [&](const CodeWhy why) {
            out.why = why;
            return out;
        };
        if (dir != 0 && way != dir) return no(CodeWhy::against);
        if (inst->invitation && !settings.invitation) return no(CodeWhy::invitation);
        const bool open = (inst->opened && inst->signal_open) || (inst->invitation && r.start != SignalId::none && state.signals[ix(r.start)].shown == Aspect::invitation);
        if (!inst->entered() && !open) return no(CodeWhy::closed);
        // The whole way onto a track without a code goes without one: a code that ends where the track begins would
        // tell the cab of a signal passed closed.
        if (r.cls == RouteClass::reception && r.destination != SectionId::none && !track_number(in_.at(r.destination)).empty() && !coded_track(r.destination))
            return no(CodeWhy::side_track);
        if (r.diverging && !settings.diverging && of_[ix(section)].stretch == StretchId::none && track_number(sec).empty() &&
            std::any_of(r.switches.begin(), r.switches.end(), sharp))
            return no(CodeWhy::diverging);
        by_ahead(out, state, r.block_signal != SignalId::none ? r.block_signal : r.next_signal);
        if (here != r.sections.end()) taken(out, std::vector<SectionId>(here + 1, r.sections.end()));
        if (out.why == CodeWhy::route) taken(out, r.block);
        return out;
    }

    if (track_number(sec).empty() || !routed_[ix(section)]) {
        auto out = none(CodeWhy::no_route, dir);
        // No train is ever let over it by the interlocking (a station it has no routes of): the cab reads the signals.
        out.given = routed_[ix(section)] != 0;
        return out;
    }
    if (!coded_track(section)) return none(CodeWhy::side_track, dir);
    SectionCode out{.why = CodeWhy::track, .dir = static_cast<std::int8_t>(dir)};
    return by_ahead(out, state, behind_[place(section, dir)]);
}

int Coding::way(const State& state, const SectionId section) const {
    const auto* inst = state.instance(state.sections[ix(section)].locked_by);
    if (const auto& of = of_[ix(section)]; of.stretch != StretchId::none && !inst) {
        const auto& now = state.stretches[ix(of.stretch)][of.track];
        return now.changing_until != 0 ? 0 : now.dir;
    }
    if (inst) {
        if (const int before = before_group(in_, *inst, section); before != 0) return before;
        const auto& r = in_.at(inst->route);
        for (std::size_t i = 0; i < r.path.size(); ++i)
            if (in_.edges[r.path[i]].section == section) return r.dir_at(i);
        return r.end_dir();
    }
    const auto* train = state.train_in(section);
    return train ? train->dir : 0;
}

std::int64_t Coding::distance_mm(const State& state, std::uint32_t edge, const std::int64_t at_mm, int dir, const SignalId ahead) const {
    if (ahead == SignalId::none || edge >= in_.edges.size()) return -1;
    std::int64_t way = dir > 0 ? in_.edges[edge].length_mm - at_mm : at_mm;
    for (std::size_t steps = 0; steps < in_.edges.size(); ++steps) {
        const auto node = in_.far_node(edge, dir);
        if (node == in_.at(ahead).node) return std::max<std::int64_t>(way, 0);
        edge = next_edge(state, edge, dir);
        if (edge == no_edge) return -1;
        way += in_.edges[edge].length_mm;
    }
    return -1;
}

const char* code_text(const CabCode code) {
    switch (code) {
    case CabCode::red_yellow: return tr("RY");
    case CabCode::yellow: return tr("Y");
    case CabCode::green: return tr("G");
    default: return tr("no code");
    }
}

CodeWords code_words(const Infrastructure& in, const Coding& coding, const State& state, const SectionId section, const SectionCode& code) {
    CodeWords words;
    words.code = code.given ? code_text(code.code) : tr("by the signals");
    std::string why;
    switch (code.why) {
    case CodeWhy::block:
    case CodeWhy::route:
    case CodeWhy::track: {
        const auto shown = indication(coding.aspects(), in, state, code.ahead);
        const auto& m = coding.aspects().meaning(shown);
        const bool border = in.at(code.ahead).als_only;
        const char* next = m.next == NextWord::closed ? tr("the next one is closed") : m.next == NextWord::reduced ? tr("the next one is open for a reduced speed") : m.next == NextWord::open ? tr("the next one is open") : "";
        const char* past = m.permit != Permit::train ? (border ? tr("the block past it is not free") : tr("it lets no train past"))
                           : m.speed == SpeedHere::reduced ? (border ? tr("a reduced speed past it") : tr("open, a reduced speed past it"))
                                                           : (border ? tr("the block past it is free") : tr("open"));
        why = border ? trf("ahead a block's border without a signal: %s", past) : trf("signal %s ahead: %s", in.at(code.ahead).name.c_str(), past);
        if (m.permit == Permit::train && *next) why += std::string("; ") + next;
        if (code.by_lights) why += std::string("; ") + tr("its mast's lights ask for more care");
        if (code.by_map) why += std::string("; ") + tr("the map's lights there are stricter");
        break;
    }
    case CodeWhy::against:
        why = code.route == RouteInstanceId::none ? tr("the stretch's direction is the other way") : tr("the route is set the other way");
        break;
    case CodeWhy::turning: why = tr("the stretch's direction is changing"); break;
    case CodeWhy::semi_automatic: why = tr("the semi-automatic block: whether it is coded is not known"); break;
    case CodeWhy::no_route: why = tr("no train route over it"); break;
    case CodeWhy::shunting: why = tr("a shunting route: not coded"); break;
    case CodeWhy::invitation: why = tr("by the invitation signal: not coded"); break;
    case CodeWhy::closed: why = tr("the route's signal is closed"); break;
    case CodeWhy::side_track: {
        const auto* inst = state.instance(code.route);
        const auto track = inst ? in.at(inst->route).destination : section;
        why = trf("track %s is not coded", track != SectionId::none ? std::string(track_number(in.at(track))).c_str() : "?");
        break;
    }
    case CodeWhy::diverging: why = tr("off the straight way: not coded"); break;
    case CodeWhy::no_signal: why = tr("no train signal at its end"); break;
    case CodeWhy::shunted: {
        const auto* train = state.train_in(code.taken);
        why = trf("section %s before the signal is taken", in.at(code.taken).name.c_str());
        if (train && !train->number.empty()) why += trf(" (train %s)", train->number.c_str());
        break;
    }
    }
    words.summary = words.code + ": " + why;
    return words;
}

Explanation explain_code(const Infrastructure& in, const Coding& coding, const State& state, const SectionId section) {
    Explanation out;
    const int way = coding.way(state, section);
    const auto code = coding.code(state, section, way);
    if (way == 0 && code.why == CodeWhy::track) { // a free track: coded for a train, there is none
        out.summary = std::string(code_text(CabCode::none)) + ": " + tr("no train and no route on the track");
        return out;
    }
    out.open = code.given && code.code != CabCode::none;
    out.summary = code_words(in, coding, state, section, code).summary;
    if (const auto* inst = state.instance(code.route)) {
        const auto& r = in.at(inst->route);
        out.lines.push_back({Verdict::note, WhyPart::route, r.name, {}});
    }
    if (code.taken != SectionId::none)
        out.lines.push_back({Verdict::unmet, WhyPart::sections, trf("section %s is taken", in.at(code.taken).name.c_str()), ref(code.taken)});
    if (code.ahead != SignalId::none && !in.at(code.ahead).als_only)
        out.lines.push_back({Verdict::note, WhyPart::next, in.at(code.ahead).name + ": " + explain(in, state, code.ahead, {.table = &coding.aspects()}).summary, ref(code.ahead)});
    return out;
}

} // namespace openrts::signalling
