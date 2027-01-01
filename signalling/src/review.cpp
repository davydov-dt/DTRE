// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// A history as a list of what happened (include/openrts/signalling/review.hpp).

#include <openrts/signalling/review.hpp>

#include <openrts/signalling/case_file.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <utility>

namespace openrts::signalling {

using ui::tr;
using ui::trf;

namespace {

using Kind = ReviewEvent::Kind;

[[nodiscard]] std::string names(const Infrastructure& in, const std::vector<SectionId>& sections) {
    std::string text;
    for (const auto s : sections) text += (text.empty() ? "" : ", ") + in.at(s).name;
    return text;
}

void add(std::vector<SectionId>& to, const std::vector<SectionId>& from) {
    to.insert(to.end(), from.begin(), from.end());
}

// The signal and the sections a command is about.
void subject(const CommandBody& body, const Infrastructure& in, const State& state, ReviewEvent& event) {
    const auto signal = [&](const SignalId id) {
        if (id == SignalId::none || ix(id) >= in.signals.size()) return;
        event.signal = id;
        event.station = in.at(id).station;
    };
    const auto instance = [&](const RouteInstanceId id) {
        if (const auto* inst = state.instance(id)) {
            signal(in.at(inst->route).start);
            if (const auto* lead = lead_of(in, *inst)) add(event.sections, lead->sections);
            add(event.sections, in.at(inst->route).sections);
        }
    };
    const auto object = [&](const ObjectRef& ref) {
        if (ref.kind == ObjectRef::signal) signal(static_cast<SignalId>(ref.id));
        else if (ref.kind == ObjectRef::section) event.sections.push_back(static_cast<SectionId>(ref.id));
        else if (ref.kind == ObjectRef::sw && ref.id < in.switches.size()) event.sections.push_back(in.switches[ref.id].section);
    };
    const auto stretch = [&](const StretchId id, const std::uint8_t track) {
        if (id != StretchId::none && track < in.at(id).tracks.size()) add(event.sections, in.at(id).tracks[track].sections);
    };
    if (const auto* set = std::get_if<SetRoute>(&body)) signal(set->start);
    else if (const auto* cancel = std::get_if<CancelRoute>(&body)) instance(cancel->instance);
    else if (const auto* release = std::get_if<ArtificialRelease>(&body)) add(event.sections, release->sections);
    else if (const auto* t = std::get_if<ThrowSwitch>(&body)) object(ref(t->sw));
    else if (const auto* block = std::get_if<Block>(&body)) object(block->object);
    else if (const auto* call = std::get_if<Invitation>(&body)) signal(call->signal);
    else if (const auto* change = std::get_if<ChangeDirection>(&body)) stretch(change->stretch, change->track);
    else if (const auto* consent = std::get_if<GiveConsent>(&body)) stretch(consent->stretch, consent->track);
    else if (const auto* sent = std::get_if<SendBlockSignal>(&body)) stretch(sent->stretch, sent->track);
    else if (const auto* close = std::get_if<CloseTrack>(&body)) object(ref(close->section));
    else if (const auto* own = std::get_if<SetAutoWorking>(&body)) instance(own->instance);
    else if (const auto* again = std::get_if<Reopen>(&body)) signal(again->signal);
    else if (const auto* out = std::get_if<ShuntBeyond>(&body)) signal(out->start);
    else if (const auto* lit = std::get_if<LightHump>(&body)) signal(lit->signal);
}

[[nodiscard]] const char* who(const Role role) {
    switch (role) {
    case Role::dnc: return tr("DNC");
    case Role::dsp: return tr("DSP");
    case Role::hump: return tr("the hump's DSP");
    default: return tr("the server");
    }
}

[[nodiscard]] std::string setting_text(const WorldSetting& s, const Infrastructure& in) {
    const std::string station = s.station != StationId::none && ix(s.station) < in.stations.size() ? in.at(s.station).name : std::string();
    switch (s.kind) {
    case WorldSetting::Kind::rules: return s.on ? tr("the rules: professional") : tr("the rules: the game's");
    case WorldSetting::Kind::dnc: return s.on ? tr("a DNC sits on the line") : tr("the DNC has left the line");
    case WorldSetting::Kind::control:
        return s.control == Control::dc    ? trf("%s: central control", station.c_str())
               : s.control == Control::dsp ? trf("%s: a DSP holds it", station.c_str())
                                           : trf("%s: nobody holds it", station.c_str());
    case WorldSetting::Kind::compound: return s.on ? trf("%s: routes to a far signal: on", station.c_str()) : trf("%s: routes to a far signal: off", station.c_str());
    case WorldSetting::Kind::hump: return s.user != 0 ? trf("%s: the hump's DSP sits down", station.c_str()) : trf("%s: nobody at the hump", station.c_str());
    case WorldSetting::Kind::points:
        return s.sw == SwitchId::none ? std::string() : trf("switch %s lies in the field in %s", in.at(s.sw).number.c_str(), s.on ? tr("minus") : tr("plus"));
    }
    return {};
}

} // namespace

std::string signal_full_name(const Infrastructure& in, const SignalId id) {
    const auto& s = in.at(id);
    if (s.station != StationId::none) return in.at(s.station).name + ", " + s.name;
    if (s.stretch == StretchId::none) return s.name;
    const auto& stretch = in.at(s.stretch);
    return stretch.name + ", " + stretch.tracks[s.stretch_track].name + ", " + s.name;
}

ReviewList review(const HistoryRecord& record, const std::function<bool()>& stop) {
    if (!record.infra || !record.base.world) return {};
    HistoryPlayer player(record, 0);
    return review(player, stop);
}

ReviewList review(HistoryPlayer& player, const std::function<bool()>& stop) {
    ReviewList list;
    auto& out = list.events;
    const auto& record = player.record();
    const auto& in = *record.infra;
    player.seek(player.begin());
    const auto put = [&](const Kind kind, const Tick tick, std::string text) -> ReviewEvent& {
        auto& e = out.emplace_back();
        e.kind = kind;
        e.tick = tick;
        e.text = std::move(text);
        return e;
    };
    std::vector<Aspect> shown;
    for (const auto& s : player.world().state().signals) shown.push_back(s.shown);
    std::vector<MastLights> lights(in.signals.size());
    std::vector<char> lit(in.signals.size(), 0);
    for (std::size_t i = 0; i < in.signals.size(); ++i)
        if (const auto* g = player.game(static_cast<SignalId>(i))) {
            lights[i] = g->lights;
            lit[i] = 1;
        }
    std::vector<TrainMark> trains = player.world().state().trains;
    std::size_t input = 0, seen = 0;
    // Where the two differ: the comparison's own cases, where it ran; else a signal is said to differ once its two
    // pictures have stood apart so long (a moment's delay of one of them is no difference).
    constexpr Tick apart = 30;
    const bool compared = !record.base.cases.empty() || std::any_of(record.seen.begin(), record.seen.end(), [](const HistorySeen& s) { return std::holds_alternative<HistoryCase>(s.what); });
    std::vector<Tick> since(in.signals.size(), 0);  // the tick after the one they are apart from; 0: they are not
    std::vector<char> differs(in.signals.size(), 0);
    const auto differ = [&](const Tick tick, const SignalId id, const MastLights& game, const Aspect native) {
        auto& e = put(Kind::difference, tick, trf("%s: they differ: the route %s, openRTS %s", signal_full_name(in, id).c_str(), lights_text(game).c_str(), aspect_text(native).c_str()));
        e.signal = id;
        e.station = in.at(id).station;
    };
    const auto agree = [&](const Tick tick, const SignalId id) {
        auto& e = put(Kind::same, tick, trf("%s: the two agree again", signal_full_name(in, id).c_str()));
        e.signal = id;
        e.station = in.at(id).station;
    };
    for (const auto& c : record.base.cases) differ(player.tick(), c.signal, c.game, c.native);
    const auto compare = [&] {
        if (compared) return;
        const auto now = player.tick();
        for (std::size_t i = 0; i < in.signals.size(); ++i) {
            if (!lit[i] || in.signals[i].als_only) continue;
            if (difference(lights[i], lights_of(shown[i])) == Difference::none) {
                since[i] = 0;
                if (differs[i]) agree(now, static_cast<SignalId>(i));
                differs[i] = 0;
            } else if (since[i] == 0) {
                since[i] = now + 1;
            } else if (!differs[i] && now + 1 - since[i] >= apart) {
                differs[i] = 1;
                differ(now, static_cast<SignalId>(i), lights[i], shown[i]);
            }
        }
    };
    // What was seen at a state, the base's own first.
    const auto look = [&] {
        const auto now = player.tick();
        for (; seen < record.seen.size() && record.seen[seen].tick <= now; ++seen) {
            const auto& what = record.seen[seen].what;
            if (const auto* l = std::get_if<HistoryLights>(&what)) {
                const auto i = ix(l->signal);
                if (i >= lights.size() || (lit[i] && lights[i] == l->game.lights)) continue;
                const bool first = !lit[i];
                lit[i] = 1;
                lights[i] = l->game.lights;
                if (first) continue; // only now told of: it changed nothing
                auto& e = put(Kind::game, now, trf("%s: the route's signal shows %s", signal_full_name(in, l->signal).c_str(), lights_text(l->game.lights).c_str()));
                e.signal = l->signal;
                e.station = in.at(l->signal).station;
            } else if (const auto* c = std::get_if<HistoryCase>(&what)) {
                if (c->over) agree(now, c->signal);
                else differ(now, c->signal, c->game, c->native);
            } else {
                put(Kind::clock, now, trf("the clock is set: %s", clock_text(now, std::get<HistoryClock>(what).start_s).c_str()));
            }
        }
    };
    look();
    compare();
    auto faults = record.base.field.faults;
    for (std::size_t steps = 0;; ++steps) {
        if (stop && steps % 64 == 0 && stop()) return list;
        const auto before = player.tick();
        // What comes to this step, said by the state it comes to; it is seen in the next one.
        for (; input < record.inputs.size() && record.inputs[input].tick <= before; ++input) {
            const auto& what = record.inputs[input].what;
            if (const auto* c = std::get_if<Command>(&what)) {
                // An invitation is held by a command each second: the first and the last of them say it.
                if (const auto* call = std::get_if<Invitation>(&c->body); call && call->held && !out.empty()) {
                    bool told = false;
                    for (auto it = out.rbegin(); it != out.rend() && it->tick + 20 >= before && !told; ++it) told = it->kind == Kind::command && it->signal == call->signal;
                    if (told) continue;
                }
                auto& e = put(Kind::command, before + 1, trf("%s: %s", who(c->actor.role), describe(c->body, in, player.world().state()).c_str()));
                subject(c->body, in, player.world().state(), e);
            } else if (const auto* s = std::get_if<WorldSetting>(&what)) {
                auto text = setting_text(*s, in);
                if (text.empty()) continue;
                auto& e = put(Kind::setting, before + 1, std::move(text));
                e.station = s->station;
                if (s->sw != SwitchId::none) e.sections.push_back(in.at(s->sw).section);
            } else if (const auto* f = std::get_if<HistoryFaults>(&what)) {
                if (f->no_control != faults.no_control || f->run_through != faults.run_through || f->lamps != faults.lamps)
                    put(Kind::setting, before + 1, tr("the field's faults have changed"));
                for (const auto& one : f->seen) {
                    if (std::find(faults.seen.begin(), faults.seen.end(), one) != faults.seen.end()) continue;
                    auto& e = put(Kind::setting, before + 1, trf("%s, a signal the map lights, is seen: %s", signal_full_name(in, one.first).c_str(), words_of(one.second)));
                    e.signal = one.first;
                    e.station = in.at(one.first).station;
                }
                faults = *f;
            } else if (const auto* p = std::get_if<HistoryThrown>(&what)) {
                for (const auto& [sw, minus] : p->points) {
                    auto& e = put(Kind::setting, before + 1, trf("switch %s lies in the field in %s", in.at(sw).number.c_str(), minus ? tr("minus") : tr("plus")));
                    e.sections.push_back(in.at(sw).section);
                    e.station = in.at(sw).station;
                }
            }
        }
        if (!player.step()) break;
        const auto now = player.tick();
        const auto& st = player.world().state();
        for (const auto& j : player.last().journal) {
            if (j.kind == JournalKind::command) continue; // said above, when it was given
            put(Kind::message, now, j.text).station = j.station;
        }
        // The trains: the sections come onto and left, one line for a train in a tick.
        if (player.last().changes.trains) {
            const auto had = [](const std::vector<SectionId>& list_of, const SectionId id) { return std::find(list_of.begin(), list_of.end(), id) != list_of.end(); };
            const auto say = [&](const TrainMark& t, const std::vector<SectionId>& old, const std::vector<SectionId>& next) {
                std::vector<SectionId> came, left;
                for (const auto s : next)
                    if (!had(old, s)) came.push_back(s);
                for (const auto s : old)
                    if (!had(next, s)) left.push_back(s);
                if (came.empty() && left.empty()) return;
                const std::string name = t.number.empty() ? "id " + std::to_string(static_cast<std::uint64_t>(t.id)) : t.number;
                auto& e = put(Kind::train, now,
                              left.empty()   ? trf("train %s: onto %s", name.c_str(), names(in, came).c_str())
                              : came.empty() ? trf("train %s: off %s", name.c_str(), names(in, left).c_str())
                                             : trf("train %s: onto %s, off %s", name.c_str(), names(in, came).c_str(), names(in, left).c_str()));
                e.sections = std::move(came);
                add(e.sections, left);
                e.station = in.at(e.sections.front()).station;
            };
            for (const auto& t : st.trains) {
                const auto it = std::find_if(trains.begin(), trains.end(), [&](const TrainMark& o) { return o.id == t.id; });
                say(t, it == trains.end() ? std::vector<SectionId>{} : it->sections, t.sections);
            }
            for (const auto& t : trains)
                if (std::none_of(st.trains.begin(), st.trains.end(), [&](const TrainMark& o) { return o.id == t.id; })) say(t, t.sections, {});
            trains = st.trains;
        }
        for (const auto id : player.last().changes.signals) {
            const auto i = ix(id);
            if (i >= shown.size() || shown[i] == st.signals[i].shown) continue;
            shown[i] = st.signals[i].shown;
            auto& e = put(Kind::native, now, trf("%s: openRTS shows %s", signal_full_name(in, id).c_str(), aspect_text(shown[i]).c_str()));
            e.signal = id;
            e.station = in.at(id).station;
        }
        look();
        compare();
    }
    list.same_end = player.same_end();
    return list;
}

std::set<SectionId> signal_sections(const Infrastructure& in, const SignalId id) {
    std::set<SectionId> out;
    const auto& s = in.at(id);
    out.insert(s.approach.begin(), s.approach.end());
    out.insert(s.block.begin(), s.block.end());
    if (s.behind != SectionId::none) out.insert(s.behind);
    if (s.ahead != SectionId::none) out.insert(s.ahead);
    for (const auto route : in.routes_from(id)) {
        const auto& r = in.at(route);
        out.insert(r.sections.begin(), r.sections.end());
        out.insert(r.block.begin(), r.block.end());
        if (r.destination != SectionId::none) out.insert(r.destination);
        if (r.beyond != SectionId::none) out.insert(r.beyond);
    }
    return out;
}

bool concerns(const ReviewEvent& event, const SignalId signal, const std::set<SectionId>& sections, const Infrastructure& in) {
    if (signal == SignalId::none || event.kind == ReviewEvent::Kind::clock) return true;
    if (event.signal != SignalId::none) {
        // The next signals say why it shows what it does.
        if (event.signal == signal || in.at(signal).next == event.signal || in.at(signal).block_next == event.signal) return true;
        for (const auto route : in.routes_from(signal))
            if (in.at(route).next_signal == event.signal || in.at(route).end_signal == event.signal) return true;
        return event.kind == ReviewEvent::Kind::command && std::any_of(event.sections.begin(), event.sections.end(), [&](const SectionId s) { return sections.contains(s); });
    }
    if (!event.sections.empty()) return std::any_of(event.sections.begin(), event.sections.end(), [&](const SectionId s) { return sections.contains(s); });
    // The interlocking's messages name their objects in words alone.
    if (event.station == StationId::none || event.station != in.at(signal).station) return false;
    const auto& name = in.at(signal).name;
    const auto letter = [](const char c) { return static_cast<unsigned char>(c) >= 0x80 || (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); };
    for (auto at = event.text.find(name); at != std::string::npos; at = event.text.find(name, at + 1)) {
        const auto after = at + name.size();
        if ((at == 0 || !letter(event.text[at - 1])) && (after >= event.text.size() || !letter(event.text[after]))) return true;
    }
    return false;
}

} // namespace openrts::signalling
