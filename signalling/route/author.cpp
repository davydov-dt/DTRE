// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The signalling as the map's author sees it (include/openrts/signalling/author.hpp).

#include <openrts/signalling/author.hpp>

#include <openrts/signalling/aspect_table.hpp>
#include <openrts/signalling/coding.hpp>
#include <openrts/signalling/flanks.hpp>
#include <openrts/signalling/group_signals.hpp>

#include <openrts/ui/text.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <map>
#include <set>
#include <tuple>
#include <utility>

namespace openrts::signalling {

using ui::tr;
using ui::trf;

namespace {

// The station's walk ended by its length alone, round a loop of its own tracks: past the cut's junction it is the same
// station still, not its border.
bool goes_on_past(const RouteTrack& track, const DerivedStation& station, const StationCut& cut) {
    const auto& piece = track.pieces[cut.piece];
    const bool at_a = cut.at < 0.5, at_b = cut.at > piece.length - 0.5;
    if (!at_a && !at_b) return false;
    const auto& node = track.nodes[at_a ? piece.a : piece.b];
    bool any = false;
    for (std::uint8_t k = 0; k < node.count; ++k) {
        const auto next = node.pieces[k];
        if (next == no_piece || next == cut.piece) continue;
        const auto& p = track.pieces[next];
        const double at = p.a == (at_a ? piece.a : piece.b) ? 0.0 : p.length;
        if (std::none_of(station.area.begin(), station.area.end(), [&](const auto& s) { return s.piece == next && s.from <= at + 0.5 && s.to >= at - 0.5; })) return false;
        any = true;
    }
    return any;
}

bool has(const std::string& lenses, const std::string_view lens) { return lenses.find(lens) != std::string::npos; }

// A mast that stops somebody: with a red or a blue lens. A head of white figures, a repeater, a dark head for the cab
// signal against the traffic are nobody's question.
bool stops(const std::string& lenses) { return has(lenses, "К") || has(lenses, "С"); }
bool for_trains(const std::string& lenses) { return has(lenses, "Ж") || has(lenses, "З"); }

// Where the line's things are on the track: a TDB vector node and metres along it.
struct Places {
    const Infrastructure& in;
    std::map<std::uint32_t, std::pair<std::uint32_t, double>> middle; // by edge
    explicit Places(const RouteLine& line) : in(*line.infra) {
        for (const auto& [tdb, list] : line.binding.pieces)
            for (const auto& span : list) middle.emplace(span.edge, std::pair{tdb, (span.from + span.to) / 2.0});
    }
    [[nodiscard]] std::pair<std::uint32_t, double> of(const std::vector<std::uint32_t>& edges, const std::size_t first) const {
        for (std::size_t i = first; i < edges.size(); ++i)
            if (const auto it = middle.find(edges[i]); it != middle.end()) return it->second;
        return {0u, 0.0};
    }
    [[nodiscard]] std::pair<std::uint32_t, double> of(const RouteId id) const { return of(in.at(id).path, 0); }
    [[nodiscard]] std::pair<std::uint32_t, double> of(const SectionId id) const { return of(in.at(id).edges, in.at(id).edges.size() / 2); }
};

struct Asker {
    const RouteLine& line;
    const Infrastructure& in;
    std::vector<Question> found;
    std::vector<SignalId> id_of; // by RouteTrack::signals
    std::map<std::uint32_t, std::vector<std::uint32_t>> signals_by_item;

    explicit Asker(const RouteLine& l) : line(l), in(*l.infra) {
        id_of = ids(l);
    }
    static std::vector<SignalId> ids(const RouteLine& l) {
        std::vector<SignalId> out(l.track.signals.size(), SignalId::none);
        std::map<std::uint32_t, SignalId> by_item;
        for (std::size_t i = 0; i < l.binding.signal_items.size(); ++i)
            for (const auto item : l.binding.signal_items[i]) by_item.emplace(item, static_cast<SignalId>(i));
        for (std::size_t i = 0; i < out.size(); ++i)
            for (const auto item : l.track.signals[i].items)
                if (const auto it = by_item.find(item); it != by_item.end()) {
                    out[i] = it->second;
                    break;
                }
        return out;
    }

    // The way of the trains a track's signal governs, on the line: +1 the odd one.
    [[nodiscard]] int way_of(const RouteTrack::Signal& s) const {
        const auto tdb = line.track.pieces[s.piece].tdb;
        const auto it = line.binding.pieces.find(tdb);
        if (it == line.binding.pieces.end() || it->second.empty()) return 0;
        const RouteBinding::Span* at = &it->second.back();
        for (const auto& span : it->second)
            if (s.offset <= span.to) {
                at = &span;
                break;
            }
        return (s.dir > 0) == at->forward ? +1 : -1;
    }
    [[nodiscard]] std::uint32_t edge_of(const RouteTrack::Signal& s, const double ahead) const {
        const auto& piece = line.track.pieces[s.piece];
        return line.binding.edge_at(piece.tdb, std::clamp(s.offset + ahead * s.dir, 0.0, piece.length));
    }
    [[nodiscard]] StationId station_of(const std::uint32_t edge) const {
        if (edge == no_edge) return StationId::none;
        const auto& s = in.sections[ix(in.edges[edge].section)];
        return s.kind == SectionKind::block ? StationId::none : s.station;
    }
    void place(Question& q, const StationId station, const StretchId stretch) const {
        q.station = station;
        q.stretch = station == StationId::none ? stretch : StretchId::none;
        if (station != StationId::none) q.place = in.at(station).name;
        else if (stretch != StretchId::none) q.place = in.at(stretch).name;
    }
    void place(Question& q, const RouteTrack::Signal& s) const {
        const auto before = edge_of(s, -1.0), after = edge_of(s, +1.0);
        auto station = station_of(after);
        if (station == StationId::none || s.function != SignalFunction::entry)
            if (const auto behind = station_of(before); behind != StationId::none) station = behind;
        auto stretch = StretchId::none;
        for (const auto e : {after, before})
            if (e != no_edge && stretch == StretchId::none) stretch = in.sections[ix(in.edges[e].section)].stretch;
        // Beside a station and on no stretch of it (the line's end): the nearest station's all the same.
        if (station == StationId::none && stretch == StretchId::none)
            for (const auto e : {after, before})
                if (e != no_edge && station == StationId::none) station = in.sections[ix(in.edges[e].section)].station;
        place(q, station, stretch);
    }

    void ask_signal(Question::Kind kind, const std::size_t i, std::vector<Answer> answers) {
        const auto& s = line.track.signals[i];
        Question q;
        q.kind = kind;
        q.signal = static_cast<std::int32_t>(i);
        q.name = s.name;
        q.node = line.track.pieces[s.piece].tdb;
        q.offset = s.offset;
        if (i < line.author.signals.size()) q.object = line.author.signals[i].key;
        // By its object in the world; where that is not known (a tool without the map's objects) by its item.
        q.key = (q.object ? q.object->text() : "item " + std::to_string(s.items.empty() ? 0 : s.items.front())) + ":" + question_word(kind);
        place(q, s);
        // Beside no station and on no stretch: a track the interlocking does not take (a depot's own, a museum's). What the
        // author said of it himself is still asked about.
        if (q.place.empty() && !q.conflict()) return;
        if (q.place.empty()) q.place = tr("Off the stations");
        q.answers = std::move(answers);
        q.answers.push_back({});
        found.push_back(std::move(q));
    }

    // ---------------------------------------------------------------- a letter proposed

    // The letters the station has already; one is proposed that it has not.
    [[nodiscard]] std::set<std::string> letters_of(const StationId station) const {
        std::set<std::string> out;
        for (std::size_t i = 0; i < line.track.signals.size(); ++i) {
            const auto& s = line.track.signals[i];
            if (!s.name.empty() && s.piece < line.track.pieces.size() && (station_of(edge_of(s, -1.0)) == station || station_of(edge_of(s, +1.0)) == station)) out.insert(s.name);
        }
        for (const auto& q : found)
            if (q.station == station && !q.answers.empty() && q.answers.front().kind == Answer::Kind::letter) out.insert(q.answers.front().text);
        return out;
    }
    [[nodiscard]] std::string letter_for(const RouteTrack::Signal& s) const {
        const int way = way_of(s);
        if (way == 0) return {};
        const std::string side = way > 0 ? "Н" : "Ч";
        const auto behind = edge_of(s, -1.0), ahead = edge_of(s, +1.0);
        const auto station_behind = station_of(behind), station_ahead = station_of(ahead);
        const auto station = station_behind != StationId::none ? station_behind : station_ahead;
        if (station == StationId::none) return {}; // on a stretch: its number is by its kilometre, the author's to say
        const auto taken = letters_of(station);
        const auto free = [&](const std::string& name) { return !taken.contains(name); };
        if (for_trains(s.lenses.empty() ? s.lamps : s.lenses)) {
            if (station_behind == StationId::none) return free(side) ? side : free(side + "Д") ? side + "Д" : std::string();
            const auto& track = in.sections[ix(in.edges[behind].section)].track;
            if (!track.empty() && free(side + track)) return side + track;
            for (int n = 1; n < 100; ++n)
                if (const auto name = side + "М" + std::to_string(n); free(name)) return name;
            return {};
        }
        // A shunting one: odd numbers in the throat the odd trains come in by, even ones in the other.
        const auto node = in.edges[behind != no_edge ? behind : ahead].a;
        const bool odd = in.nodes[node].at_mm <= in.at(station).at_mm;
        for (int n = odd ? 1 : 2; n < 400; n += 2)
            if (const auto name = "М" + std::to_string(n); free(name)) return name;
        return {};
    }

    // ---------------------------------------------------------------- the signals

    void signals() {
        std::set<SignalId> starts;
        for (const auto& r : in.routes) starts.insert(r.start);
        for (std::size_t i = 0; i < line.track.signals.size(); ++i) {
            const auto& s = line.track.signals[i];
            if (s.piece >= line.track.pieces.size()) continue;
            const auto* author = i < line.author.signals.size() ? &line.author.signals[i] : nullptr;
            if (author && author->conflict) {
                ask_signal(Question::Kind::function_conflict, i, {{.kind = Answer::Kind::keep_edit, .function = main_function(author->edit->set)}, {.kind = Answer::Kind::drop_edit, .function = author->derived}});
                auto& q = found.back();
                q.answers.pop_back(); // no «does not matter»: one of the two has to be so
                q.set = main_function(author->edit->set);
                q.was = main_function(author->edit->was);
                q.now = author->derived;
                continue;
            }
            const bool answered = author && author->edit; // what it is for the author has said
            if (s.name.empty()) {
                if (answered && author->edit->set.empty()) continue;
                if (!stops(s.lenses.empty() ? s.lamps : s.lenses)) continue;
                std::vector<Answer> answers;
                if (auto letter = letter_for(s); !letter.empty()) answers.push_back({.kind = Answer::Kind::letter, .text = std::move(letter)});
                ask_signal(Question::Kind::signal_unnamed, i, std::move(answers));
                continue;
            }
            if (answered) continue;
            if (s.function == SignalFunction::other) {
                std::vector<Answer> answers;
                for (const auto kind : {SignalKind::shunt, SignalKind::exit, SignalKind::route, SignalKind::entry, SignalKind::block}) answers.push_back({.kind = Answer::Kind::function, .function = kind});
                ask_signal(Question::Kind::signal_unknown, i, std::move(answers));
                continue;
            }
            const auto id = id_of[i];
            if (id == SignalId::none) continue;
            const auto& g = in.at(id);
            if (g.kind == SignalKind::block || g.inward || starts.contains(id)) continue;
            // An exit signal at the end of a track no train leaves by; a shunting one nothing leads past.
            std::vector<Answer> answers;
            if (g.kind != SignalKind::shunt) answers.push_back({.kind = Answer::Kind::function, .function = SignalKind::shunt});
            answers.push_back({.kind = Answer::Kind::function});
            ask_signal(Question::Kind::signal_nowhere, i, std::move(answers));
        }
        for (const auto& key : line.author.signals_gone) {
            Question q;
            q.kind = Question::Kind::signal_gone;
            q.object = key;
            q.place = tr("Off the stations");
            q.key = key.text() + ":" + question_word(q.kind);
            q.answers.push_back({.kind = Answer::Kind::drop_edit});
            found.push_back(std::move(q));
        }
    }

    // ---------------------------------------------------------------- the stations

    void stations() {
        // Tracks trains are received onto that have no number.
        std::set<SectionId> received;
        for (const auto& r : in.routes)
            if (r.kind == RouteKind::train && r.cls == RouteClass::reception && r.destination != SectionId::none) received.insert(r.destination);
        std::map<std::uint32_t, std::vector<std::pair<std::uint32_t, RouteBinding::Span>>> spans; // by edge
        for (const auto& [tdb, list] : line.binding.pieces)
            for (const auto& span : list) spans[span.edge].emplace_back(tdb, span);
        std::map<StationId, std::set<std::string>> numbers;
        for (std::size_t i = 0; i < in.stations.size(); ++i)
            for (const auto& t : in.stations[i].tracks) numbers[static_cast<StationId>(i)].insert(t.number);
        const auto free_number = [&](const StationId station) {
            static const char* const roman[] = {"", "I", "II", "III", "IV", "V", "VI"};
            auto& taken = numbers[station];
            for (int n = 1; n < 500; ++n) {
                const auto plain = std::to_string(n);
                const bool there = std::any_of(taken.begin(), taken.end(), [&](const std::string& t) { return t == plain || t.starts_with(plain + "А") || (n < 7 && t == roman[n]); });
                if (there) continue;
                taken.insert(plain);
                return plain;
            }
            return std::string();
        };
        for (const auto id : received) {
            const auto& s = in.at(id);
            if (s.kind != SectionKind::track || !s.track.empty() || s.station == StationId::none || s.edges.empty() || s.plain()) continue;
            // Its longest piece: the label goes there.
            const std::pair<std::uint32_t, RouteBinding::Span>* best = nullptr;
            double whole = 0.0;
            for (const auto e : s.edges)
                if (const auto it = spans.find(e); it != spans.end())
                    for (const auto& one : it->second) {
                        whole += one.second.to - one.second.from;
                        if (!best || one.second.to - one.second.from > best->second.to - best->second.from) best = &one;
                    }
            if (!best || whole < 50.0) continue;
            Question q;
            q.kind = Question::Kind::track_unnumbered;
            q.key = "track " + std::to_string(best->first) + ":" + question_word(q.kind);
            place(q, s.station, StretchId::none);
            q.name = s.name;
            q.node = best->first;
            q.offset = (best->second.from + best->second.to) / 2.0;
            q.length = best->second.to - best->second.from;
            if (auto number = free_number(s.station); !number.empty()) q.answers.push_back({.kind = Answer::Kind::number, .text = std::move(number)});
            q.answers.push_back({});
            found.push_back(std::move(q));
        }
        for (auto& q : trackless_stations(line.track, line.stations, &line.binding)) found.push_back(std::move(q));
        // Where a station ends with no entry signal.
        for (std::size_t i = 0; i < line.stations.stations.size(); ++i) {
            const auto id = i < line.binding.stations.size() ? line.binding.stations[i] : StationId::none;
            if (id == StationId::none) continue;
            for (const auto& cut : line.stations.stations[i].cuts) {
                if (cut.signal >= 0 || cut.access || cut.piece >= line.track.pieces.size()) continue;
                if (goes_on_past(line.track, line.stations.stations[i], cut)) continue;
                Question q;
                q.kind = Question::Kind::border_open;
                q.node = line.track.pieces[cut.piece].tdb;
                q.offset = cut.at;
                q.key = in.at(id).name + ":track " + std::to_string(q.node) + (cut.inward > 0 ? "+" : "-") + ":" + question_word(q.kind);
                q.name = cut.beyond;
                place(q, id, StretchId::none);
                q.answers.push_back({});
                found.push_back(std::move(q));
            }
        }
        for (std::size_t i = 0; i < in.stations.size() && i < line.report.search.stations.size(); ++i) {
            const auto& counts = line.report.search.stations[i];
            if (counts.variants_dropped == 0) continue;
            Question q;
            q.kind = Question::Kind::routes_left_out;
            q.key = in.stations[i].name + ":" + question_word(q.kind);
            q.name = counts.most_ways_route;
            q.count = counts.variants_dropped;
            place(q, static_cast<StationId>(i), StretchId::none);
            q.answers.push_back({});
            found.push_back(std::move(q));
        }
    }

    // ---------------------------------------------------------------- the author's routes, tracks and bans

    void own_rules() {
        const Places places(line);
        for (std::size_t i = 0; i < line.author.problems.size(); ++i) {
            const auto& p = line.author.problems[i];
            using P = AuthorProblem::Kind;
            using Q = Question::Kind;
            using A = Answer::Kind;
            Question q;
            q.kind = p.kind == P::route_gone ? Q::route_gone : p.kind == P::route_changed ? Q::route_conflict : p.kind == P::track_gone ? Q::track_gone : p.kind == P::track_changed ? Q::track_conflict : Q::ban_gone;
            q.key = p.name + ":" + question_word(q.kind);
            place(q, p.station, StretchId::none);
            if (q.place.empty()) q.place = tr("Off the stations");
            q.name = p.name;
            if (p.ban < 0) q.name = q.name.substr(q.name.find(':') + 1);
            q.problem = static_cast<std::int32_t>(i);
            std::tie(q.node, q.offset) = p.route != RouteId::none ? places.of(p.route) : p.section != SectionId::none ? places.of(p.section) : std::pair{0u, 0.0};
            if (p.kind == P::route_changed || p.kind == P::track_changed || p.route != RouteId::none) q.answers.push_back({.kind = A::keep_edit});
            q.answers.push_back({.kind = A::drop_edit});
            found.push_back(std::move(q));
        }
    }

    // ---------------------------------------------------------------- the stretches

    void stretches() {
        std::map<std::uint32_t, std::pair<std::uint32_t, double>> middle; // by edge: a place on it
        for (const auto& [tdb, list] : line.binding.pieces)
            for (const auto& span : list) middle.emplace(span.edge, std::pair{tdb, (span.from + span.to) / 2.0});
        for (std::size_t i = 0; i < in.stretches.size() && i < line.report.stretch_natures.size(); ++i) {
            const auto& st = in.stretches[i];
            if (st.a == StationId::none || st.b == StationId::none || st.tracks.empty()) continue;
            const auto& n = line.report.stretch_natures[i];
            const auto ask = [&](const Question::Kind kind, std::vector<Answer> answers, const bool leave) {
                Question q;
                q.kind = kind;
                q.key = st.name + ":" + question_word(kind);
                place(q, StationId::none, static_cast<StretchId>(i));
                const auto& sections = st.tracks.front().sections;
                if (!sections.empty())
                    if (const auto& edges = in.at(sections[sections.size() / 2]).edges; !edges.empty())
                        if (const auto it = middle.find(edges.front()); it != middle.end()) std::tie(q.node, q.offset) = it->second;
                q.answers = std::move(answers);
                if (leave) q.answers.push_back({});
                found.push_back(std::move(q));
            };
            if (n.block_conflict)
                ask(Question::Kind::block_conflict, {{.kind = Answer::Kind::keep_edit, .block = n.block_edit->set}, {.kind = Answer::Kind::drop_edit, .block = n.block}}, false);
            else if (!n.block_known && !n.block_edit)
                ask(Question::Kind::block_unknown, {{.kind = Answer::Kind::block, .block = BlockType::ab3}, {.kind = Answer::Kind::block, .block = BlockType::pab}}, false);
            if (n.one_way_conflict)
                ask(Question::Kind::one_way_conflict, {{.kind = Answer::Kind::keep_edit, .on = n.one_way_edit->set}, {.kind = Answer::Kind::drop_edit, .on = false}}, false);
            else if (n.one_sided && !n.one_way_edit && n.block_now() != BlockType::pab)
                ask(Question::Kind::one_way, {{.kind = Answer::Kind::one_way, .on = false}, {.kind = Answer::Kind::one_way, .on = true}}, false);
        }
        for (const auto& name : line.report.author_stretches_gone) {
            Question q;
            q.kind = Question::Kind::stretch_gone;
            q.key = name + ":" + question_word(q.kind);
            q.place = name;
            q.answers.push_back({.kind = Answer::Kind::drop_edit});
            found.push_back(std::move(q));
        }
    }
};

} // namespace

const char* question_word(const Question::Kind kind) {
    using K = Question::Kind;
    switch (kind) {
    case K::function_conflict: return "function_conflict";
    case K::signal_gone: return "signal_gone";
    case K::block_conflict: return "block_conflict";
    case K::one_way_conflict: return "one_way_conflict";
    case K::stretch_gone: return "stretch_gone";
    case K::route_gone: return "route_gone";
    case K::route_conflict: return "route_conflict";
    case K::track_gone: return "track_gone";
    case K::track_conflict: return "track_conflict";
    case K::ban_gone: return "ban_gone";
    case K::station_no_tracks: return "no_tracks";
    case K::signal_unnamed: return "no_letter";
    case K::signal_unknown: return "no_function";
    case K::signal_nowhere: return "nowhere";
    case K::track_unnumbered: return "no_number";
    case K::border_open: return "no_entry_signal";
    case K::block_unknown: return "block";
    case K::one_way: return "one_way";
    case K::routes_left_out: return "routes_left_out";
    }
    return "";
}

std::string function_text(const std::optional<SignalKind> function) {
    if (!function) return tr("not in the signalling");
    switch (*function) {
    case SignalKind::entry: return tr("entry (a signal)");
    case SignalKind::exit: return tr("exit (a signal)");
    case SignalKind::route: return tr("route (a signal)");
    case SignalKind::shunt: return tr("shunting (a signal)");
    case SignalKind::block: return tr("block (a signal)");
    }
    return {};
}

std::string block_text(const BlockType block) {
    switch (block) {
    case BlockType::ab3: return tr("automatic block");
    case BlockType::ab4: return tr("automatic block, four aspects");
    case BlockType::also: return tr("by the cab signal alone");
    case BlockType::pab: return tr("semi-automatic block");
    }
    return {};
}

std::string answer_text(const Answer& a) {
    using K = Answer::Kind;
    switch (a.kind) {
    case K::letter: return trf("Name it %s", a.text.c_str());
    case K::number: return trf("Track %s", a.text.c_str());
    case K::function: return function_text(a.function);
    case K::block: return block_text(a.block);
    case K::one_way: return a.on ? tr("One way") : tr("Both ways");
    case K::keep_edit: return tr("Keep mine");
    case K::drop_edit: return tr("Take the found one");
    case K::leave: return tr("Does not matter");
    }
    return {};
}

std::string question_text(const Question& q, const RouteLine* line) {
    using K = Question::Kind;
    const auto nature = [&]() -> const StretchNature& { return line->report.stretch_natures[ix(q.stretch)]; };
    const auto name = q.name.empty() ? std::string(tr("no letter")) : q.name;
    const auto now = [&] { return line->author.problems[static_cast<std::size_t>(q.problem)].text; };
    switch (q.kind) {
    case K::function_conflict:
        return trf("%s: you set «%s», the map now says «%s»", name.c_str(), function_text(q.set).c_str(), function_text(q.now).c_str());
    case K::signal_gone: return tr("The signal you set by hand is not on the track any more");
    case K::block_conflict: return trf("You set «%s», the masts now say «%s»", block_text(nature().block_edit->set).c_str(), block_text(nature().block).c_str());
    case K::one_way_conflict: return tr("The trains' ways set by hand are not the map's any more");
    case K::stretch_gone: return tr("There is no such stretch any more");
    case K::route_gone:
    case K::route_conflict: return trf("Route %s, set by hand: %s", name.c_str(), now().c_str());
    case K::track_gone:
    case K::track_conflict: return trf("Track %s, set by hand: %s", name.c_str(), now().c_str());
    case K::ban_gone: return trf("The ban «%s»: %s", name.c_str(), now().c_str());
    case K::station_no_tracks: return tr("Not in the signalling yet: its tracks have no numbers");
    case K::signal_unnamed: return tr("A signal with no letter");
    case K::signal_unknown: return trf("%s: what is it for?", name.c_str());
    case K::signal_nowhere: return trf("%s: no route leads from it", name.c_str());
    case K::track_unnumbered: return tr("A track with no number");
    case K::border_open:
        return q.name.empty() ? std::string(tr("The station ends with no entry signal")) : trf("No entry signal from %s", q.name.c_str());
    case K::block_unknown: return tr("How are the trains kept apart?");
    case K::one_way: return tr("Do trains run one way on each track?");
    case K::routes_left_out: return trf("%s: too many ways, %d left out", q.name.c_str(), static_cast<int>(q.count));
    }
    return {};
}

std::vector<Question> trackless_stations(const RouteTrack& track, const RouteStations& stations, const RouteBinding* binding) {
    std::vector<Question> out;
    for (std::size_t i = 0; i < stations.stations.size(); ++i) {
        const auto& s = stations.stations[i];
        if (!s.tracks.empty() || (binding && i < binding->stations.size() && binding->stations[i] != StationId::none)) continue;
        std::set<std::string> taken;
        for (const auto& m : track.marks) {
            if (m.kind != RouteTrack::Mark::Kind::platform || m.spans.empty() || station_key(m.station) != s.key) continue;
            const auto& span = *std::max_element(m.spans.begin(), m.spans.end(), [](const auto& a, const auto& b) { return a.to - a.from < b.to - b.from; });
            if (span.piece >= track.pieces.size()) continue;
            Question q;
            q.kind = Question::Kind::station_no_tracks;
            q.place = s.name;
            q.name = m.text;
            q.node = track.pieces[span.piece].tdb;
            q.offset = (span.from + span.to) / 2.0;
            q.length = span.to - span.from;
            q.key = s.name + ":track " + std::to_string(q.node) + ":" + question_word(q.kind);
            // «1», «2А»: the platform is named by its track.
            const bool number = !m.text.empty() && m.text.size() <= 4 && m.text.front() >= '1' && m.text.front() <= '9';
            std::string text = number ? m.text : std::string();
            for (int n = 1; text.empty() || taken.contains(text); ++n) text = std::to_string(n);
            taken.insert(text);
            q.answers.push_back({.kind = Answer::Kind::number, .text = std::move(text)});
            q.answers.push_back({});
            out.push_back(std::move(q));
        }
    }
    return out;
}

std::vector<Question> questions(const RouteLine& line, const AuthorEdits& edits, std::size_t* hidden) {
    if (hidden) *hidden = 0;
    if (!line.infra) return {};
    Asker asker(line);
    asker.signals();
    asker.stations();
    asker.stretches();
    asker.own_rules();
    auto& list = asker.found;
    // Two alike (two tracks past one end of a station with no signal): each its own key.
    std::map<std::string, int> alike;
    for (auto& q : list)
        if (const int n = ++alike[q.key]; n > 1) q.key += "(" + std::to_string(n) + ")";
    const std::set<std::string> quiet(edits.hidden_doubts.begin(), edits.hidden_doubts.end());
    const auto before = list.size();
    std::erase_if(list, [&](const Question& q) { return !q.conflict() && quiet.contains(q.key); });
    if (hidden) *hidden = before - list.size();
    // The gone ones first, then along the line: a station, the stretch after it.
    const auto& in = *line.infra;
    const auto rank = [&](const Question& q) -> std::int64_t {
        if (q.station != StationId::none) return 2 * static_cast<std::int64_t>(ix(q.station)) + 2;
        if (q.stretch != StretchId::none) {
            const auto& s = in.at(q.stretch);
            const auto a = s.a != StationId::none ? static_cast<std::int64_t>(ix(s.a)) : static_cast<std::int64_t>(ix(s.b)) - 1;
            return 2 * a + 3;
        }
        return q.conflict() ? -2 : 1;
    };
    std::stable_sort(list.begin(), list.end(), [&](const Question& a, const Question& b) {
        return std::pair{rank(a), static_cast<int>(a.kind)} < std::pair{rank(b), static_cast<int>(b.kind)};
    });
    return std::move(asker.found);
}

void set_function(AuthorEdits& edits, const SignalKey& key, const std::optional<SignalKind> derived, const std::optional<std::vector<SignalKind>>& functions) {
    if (!functions) {
        edits.signals.erase(key);
        return;
    }
    auto& f = edits.signals[key];
    f.set = *functions;
    f.was.clear();
    if (derived) f.was.push_back(*derived);
}

void set_group(AuthorEdits& edits, const SignalKey& key, const std::optional<AuthorEdits::Group>& group) {
    if (group) edits.groups[key] = *group;
    else edits.groups.erase(key);
}

namespace {

// The author's words for a stretch: its own edit's name, else the line's.
std::string stretch_name(const RouteLine& line, const StretchId stretch) {
    const auto& natures = line.report.stretch_natures;
    return ix(stretch) < natures.size() && !natures[ix(stretch)].author_name.empty() ? natures[ix(stretch)].author_name : line.infra->at(stretch).name;
}

} // namespace

void set_block(AuthorEdits& edits, const RouteLine& line, const StretchId stretch, const std::optional<BlockType> block) {
    const auto name = stretch_name(line, stretch);
    auto& s = edits.stretches[name];
    const auto& n = line.report.stretch_natures[ix(stretch)];
    if (block) s.block = AuthorEdits::Block{*block, n.block_known ? std::optional(n.block) : std::nullopt};
    else s.block.reset();
    if (!s.block && !s.one_way) edits.stretches.erase(name);
}

void set_one_way(AuthorEdits& edits, const RouteLine& line, const StretchId stretch, const std::optional<bool> one_way) {
    const auto name = stretch_name(line, stretch);
    auto& s = edits.stretches[name];
    if (one_way) s.one_way = AuthorEdits::OneWay{*one_way, false};
    else s.one_way.reset();
    if (!s.block && !s.one_way) edits.stretches.erase(name);
}

namespace {

// The name he has the route under: by it and by its way (AuthorEdits::Route::way).
std::map<std::string, AuthorEdits::Route>::iterator edit_of(AuthorEdits& edits, const Infrastructure& in, const RouteId route) {
    const auto& key = in.at(route).key;
    if (const auto it = edits.routes.find(key); it != edits.routes.end() && named_route(in, key, it->second.way) == route) return it;
    return std::find_if(edits.routes.begin(), edits.routes.end(), [&](const auto& e) { return !e.second.way.empty() && named_route(in, e.first, e.second.way) == route; });
}

void change_route(AuthorEdits& edits, const Infrastructure& in, const RouteId route, const auto& change) {
    AuthorEdits::Route e;
    if (const auto it = edit_of(edits, in, route); it != edits.routes.end()) {
        e = it->second;
        edits.routes.erase(it);
    }
    change(e);
    if (e.empty()) return;
    e.way = way_needed(in, route);
    edits.routes.insert_or_assign(in.at(route).key, std::move(e));
}

void change_track(AuthorEdits& edits, const Infrastructure& in, const SectionId track, const auto& change) {
    const auto& s = in.at(track);
    if (s.track.empty() || s.station == StationId::none) return;
    const auto& station = in.at(s.station).name;
    auto& of = edits.tracks[station];
    auto& t = of[s.track];
    change(t);
    if (t.empty()) of.erase(s.track);
    if (of.empty()) edits.tracks.erase(station);
}

std::string switch_name(const Infrastructure& in, const RouteId route, const SwitchId sw) { return in.at(sw).station == in.at(route).station ? in.at(sw).number : in.at(sw).key; }

} // namespace

void set_enabled(AuthorEdits& edits, const Infrastructure& in, const RouteId route, const bool on) {
    change_route(edits, in, route, [&](AuthorEdits::Route& e) { on ? e.enabled.reset() : void(e.enabled = AuthorEdits::OneWay{false, true}); });
}

void set_speed(AuthorEdits& edits, const Infrastructure& in, const RouteId route, const std::optional<int> speed) {
    const auto derived = derived_speed(in, route);
    change_route(edits, in, route, [&](AuthorEdits::Route& e) { !speed || speed == derived ? e.speed.reset() : void(e.speed = AuthorEdits::Speed{*speed, derived}); });
}

void set_flank(AuthorEdits& edits, const Infrastructure& in, const RouteId route, const SwitchId sw, const FlankEdit to) {
    const auto name = switch_name(in, route, sw);
    const auto guards = in.guards_found(route);
    const auto there = std::find_if(guards.begin(), guards.end(), [&](const RouteGuard& g) { return g.sw == sw; });
    change_route(edits, in, route, [&](AuthorEdits::Route& e) {
        // (A crossover's two switches are one word: the other one's goes too.)
        for (auto* list : {&e.add, &e.remove})
            std::erase_if(*list, [&](const AuthorEdits::FlankSwitch& w) { return w.sw == name || (in.at(sw).pair != SwitchId::none && w.sw == switch_name(in, route, in.at(sw).pair)); });
        if (to == FlankEdit::remove && there != guards.end()) e.remove.push_back({name, there->minus});
        if ((to == FlankEdit::add_plus || to == FlankEdit::add_minus) && there == guards.end()) e.add.push_back({name, to == FlankEdit::add_minus});
    });
}

void clear_route(AuthorEdits& edits, const Infrastructure& in, const RouteId route) {
    if (const auto it = edit_of(edits, in, route); it != edits.routes.end()) edits.routes.erase(it);
}

void set_coded(AuthorEdits& edits, const Infrastructure& in, const SectionId track, const std::optional<bool> coded, const bool side_tracks) {
    const bool derived = side_tracks || Coding(in, *AspectTable::built_in()).main_track(track);
    change_track(edits, in, track, [&](AuthorEdits::Track& t) { !coded || *coded == derived ? t.coded.reset() : void(t.coded = AuthorEdits::OneWay{*coded, derived}); });
}

void set_use(AuthorEdits& edits, const Infrastructure& in, const SectionId track, const std::uint8_t use) {
    change_track(edits, in, track, [&](AuthorEdits::Track& t) { use == 0 ? t.use.reset() : void(t.use = use); });
}

const AuthorEdits::Route* route_edit(const AuthorEdits& edits, const Infrastructure& in, const RouteId route) {
    auto& all = const_cast<AuthorEdits&>(edits); // (looked at only)
    const auto it = edit_of(all, in, route);
    return it == all.routes.end() ? nullptr : &it->second;
}

const AuthorEdits::Track* track_edit(const AuthorEdits& edits, const Infrastructure& in, const SectionId track) {
    const auto& s = in.at(track);
    if (s.station == StationId::none) return nullptr;
    const auto of = edits.tracks.find(in.at(s.station).name);
    if (of == edits.tracks.end()) return nullptr;
    const auto t = of->second.find(s.track);
    return t == of->second.end() ? nullptr : &t->second;
}

std::string apart_text(const Infrastructure& in, const RouteId route, const RouteId other) {
    if (stand_together(in, route, other)) return {};
    const auto& r = in.at(route);
    const auto& o = in.at(other);
    if (r.start == o.start) return tr("from the same signal");
    // A switch each needs otherwise: one on the way of both, before one that is another's flank.
    struct Needed {
        SwitchId sw;
        bool minus, flank;
    };
    const auto needed = [&](const RouteId id) {
        std::vector<Needed> out;
        for (const auto& w : in.at(id).switches) out.push_back({w.sw, w.minus, w.flank});
        for (const auto& g : in.guards_of(id)) out.push_back({g.sw, g.minus, true});
        return out;
    };
    const auto theirs = needed(other);
    const Needed* flank = nullptr;
    const auto ours = needed(route);
    for (const auto& a : ours)
        for (const auto& b : theirs) {
            if (a.sw != b.sw || a.minus == b.minus) continue;
            if (!a.flank && !b.flank) return trf("switch %s lies the other way", in.at(a.sw).number.c_str());
            if (!flank) flank = &a;
        }
    for (const auto s : r.sections)
        if (std::find(o.sections.begin(), o.sections.end(), s) != o.sections.end()) return trf("both go over %s", in.at(s).name.c_str());
    if (flank) return trf("switch %s is the flank one of one of them", in.at(flank->sw).number.c_str());
    return tr("their tracks cross");
}

std::vector<FlankOffer> flank_offers(const Infrastructure& in, const RouteId route) {
    std::vector<FlankOffer> out;
    const auto& r = in.at(route);
    const auto guards = in.guards_of(route);
    for (const auto& w : r.switches) {
        if (w.flank) continue;
        for (const auto& end : flank_walk(in, w.sw, !w.minus)) {
            if (end.kind != FlankKind::other || std::any_of(out.begin(), out.end(), [&](const auto& o) { return o.sw == end.sw; }) ||
                std::any_of(guards.begin(), guards.end(), [&](const auto& g) { return g.sw == end.sw; }) || std::any_of(r.switches.begin(), r.switches.end(), [&](const auto& s) { return s.sw == end.sw; }))
                continue;
            FlankOffer offer{end.sw, end.minus, 0};
            for (const auto id : in.at(r.station).routes)
                if (id != route && std::any_of(in.at(id).switches.begin(), in.at(id).switches.end(), [&](const auto& s) { return s.sw == end.sw && s.minus != end.minus; }) && stand_together(in, route, id)) ++offer.lost;
            out.push_back(offer);
        }
    }
    return out;
}

AuthorEdits::Ban ban_edit(const Infrastructure& in, const AuthorRules::Ban& ban) {
    using What = AuthorRules::When::What;
    AuthorEdits::Ban out;
    out.text = ban.text;
    if (ban.route != RouteId::none) out.route = in.at(ban.route).key, out.way = way_needed(in, ban.route);
    else out.signal = in.at(ban.signal).key;
    for (const auto& w : ban.when) {
        AuthorEdits::When to;
        to.what = w.what;
        switch (w.what) {
        case What::occupied: to.object = in.at(w.section).key; break;
        case What::position: to.object = in.at(w.sw).key, to.minus = w.minus; break;
        case What::route_set: to.object = in.at(w.route).key, to.way = way_needed(in, w.route); break;
        case What::direction: {
            const auto& s = in.at(w.stretch);
            constexpr std::string_view dash = " — ";
            const auto at = s.name.find(dash);
            to.object = s.name + ":" + s.tracks[w.track].name;
            to.toward = at == std::string::npos ? s.name : w.dir > 0 ? s.name.substr(at + dash.size()) : s.name.substr(0, at);
            break;
        }
        }
        out.when.push_back(std::move(to));
    }
    return out;
}

std::string use_text(const std::uint8_t use) {
    std::string out;
    for (const auto& [bit, words] : {std::pair{AuthorRules::freight, tr("freight (trains)")}, std::pair{AuthorRules::passenger, tr("passenger (trains)")}, std::pair{AuthorRules::suburban, tr("suburban (trains)")},
                                     std::pair{AuthorRules::shunting, tr("shunting (moves)")}})
        if ((use & bit) != 0) out += (out.empty() ? "" : ", ") + std::string(words);
    return out;
}

std::size_t edits_count(const AuthorEdits& edits) {
    std::size_t n = edits.signals.size() + edits.stretches.size() + edits.routes.size() + edits.bans.size();
    for (const auto& [station, tracks] : edits.tracks) n += tracks.size();
    for (const auto& [key, group] : edits.groups) n += edits.signals.contains(key) ? 0 : 1;
    return n;
}

std::vector<HandEdit> hand_edits(const RouteLine* line, const AuthorEdits& edits) {
    std::vector<HandEdit> out;
    const auto* in = line && line->infra ? line->infra.get() : nullptr;
    const auto places = in ? std::optional<Places>(*line) : std::nullopt;
    const auto listed = [](std::string& text, const std::string& one) { text += (text.empty() ? "" : ", ") + one; };
    const auto part = [](const std::string& key, const bool first) {
        const auto at = key.find(':');
        return first ? key.substr(0, at) : at == std::string::npos ? std::string() : key.substr(at + 1);
    };
    const auto station_of = [&](const std::string& name) { return in ? in->station(name) : StationId::none; };
    const auto problem = [&](const std::string& name, const std::int32_t ban) {
        return line && std::any_of(line->author.problems.begin(), line->author.problems.end(), [&](const AuthorProblem& p) { return p.name == name && p.ban == ban; });
    };
    std::set<SignalKey> signals;
    for (const auto& [key, f] : edits.signals) signals.insert(key);
    for (const auto& [key, g] : edits.groups) signals.insert(key);
    for (const auto& key : signals) {
        HandEdit e{.kind = HandEdit::Kind::signal, .key = key.text()};
        if (const auto f = edits.signals.find(key); f != edits.signals.end()) e.text = function_text(main_function(f->second.set));
        const auto group = edits.groups.find(key);
        if (group != edits.groups.end()) {
            std::string numbers;
            for (const auto& t : group->second.tracks) listed(numbers, t);
            listed(e.text, !group->second.on ? std::string(tr("not a group signal")) : numbers.empty() ? std::string(tr("a group signal")) : trf("a group signal of tracks %s", numbers.c_str()));
        }
        if (const auto n = in ? signal_nature(*line, key) : std::nullopt) {
            const auto& s = line->track.signals[static_cast<std::size_t>(n->signal)];
            e.name = n->letter;
            e.station = n->station;
            e.place = n->station != StationId::none ? in->at(n->station).name : n->stretch != StretchId::none ? in->at(n->stretch).name : std::string();
            e.node = line->track.pieces[s.piece].tdb;
            e.offset = s.offset;
            const auto& gone = line->author.groups_gone;
            e.taken = !n->conflict && (group == edits.groups.end() || std::find(gone.begin(), gone.end(), key) == gone.end());
        } else e.taken = false;
        if (e.place.empty()) e.place = tr("Off the stations");
        out.push_back(std::move(e));
    }
    for (const auto& [name, s] : edits.stretches) {
        HandEdit e{.kind = HandEdit::Kind::stretch, .key = name, .place = name};
        if (s.block) listed(e.text, block_text(s.block->set));
        if (s.one_way) listed(e.text, s.one_way->set ? tr("One way") : tr("Both ways"));
        e.taken = false;
        if (in)
            for (const auto& n : line->report.stretch_natures)
                if (n.author_name == name) e.taken = !n.block_conflict && !n.one_way_conflict;
        out.push_back(std::move(e));
    }
    for (const auto& [key, r] : edits.routes) {
        HandEdit e{.kind = HandEdit::Kind::route, .key = key, .place = part(key, true), .name = part(key, false), .station = station_of(part(key, true))};
        if (r.enabled) listed(e.text, r.enabled->set ? tr("on (a route)") : tr("off (a route)"));
        if (r.speed) listed(e.text, trf("%d km/h", r.speed->set));
        for (const auto& w : r.add) listed(e.text, w.minus ? trf("flank %s minus", w.sw.c_str()) : trf("flank %s plus", w.sw.c_str()));
        for (const auto& w : r.remove) listed(e.text, trf("%s is no flank one", w.sw.c_str()));
        e.route = in ? named_route(*in, key, r.way) : RouteId::none;
        if (e.route != RouteId::none) e.name = in->at(e.route).name, std::tie(e.node, e.offset) = places->of(e.route);
        e.taken = e.route != RouteId::none && !problem(key, -1);
        out.push_back(std::move(e));
    }
    for (const auto& [station, tracks] : edits.tracks)
        for (const auto& [number, t] : tracks) {
            HandEdit e{.kind = HandEdit::Kind::track, .key = station + ":" + number, .place = station, .name = number, .station = station_of(station)};
            if (t.coded) listed(e.text, t.coded->set ? tr("coded") : tr("not coded"));
            if (t.use) listed(e.text, use_text(*t.use));
            if (e.station != StationId::none)
                for (const auto s : in->at(e.station).sections)
                    if (e.section == SectionId::none && in->at(s).track == number) e.section = s, std::tie(e.node, e.offset) = places->of(s);
            e.taken = e.section != SectionId::none && !problem(e.key, -1);
            out.push_back(std::move(e));
        }
    for (std::size_t i = 0; i < edits.bans.size(); ++i) {
        const auto& b = edits.bans[i];
        const auto& of = b.route.empty() ? b.signal : b.route;
        HandEdit e{.kind = HandEdit::Kind::ban, .key = std::to_string(i), .place = part(of, true), .name = part(of, false), .text = b.text, .station = station_of(part(of, true))};
        if (in && !b.route.empty()) e.route = named_route(*in, b.route, b.way);
        if (e.route != RouteId::none) std::tie(e.node, e.offset) = places->of(e.route);
        else if (const auto s = in ? in->signal(of) : SignalId::none; s != SignalId::none && in->at(s).behind != SectionId::none) std::tie(e.node, e.offset) = places->of(in->at(s).behind);
        e.taken = in && !problem(b.text, static_cast<std::int32_t>(i));
        out.push_back(std::move(e));
    }
    return out;
}

bool drop_edit(AuthorEdits& edits, const HandEdit& e) {
    using K = HandEdit::Kind;
    switch (e.kind) {
    case K::signal: {
        const auto key = parse_signal_key(e.key);
        return key && edits.signals.erase(*key) + edits.groups.erase(*key) > 0;
    }
    case K::stretch: return edits.stretches.erase(e.key) > 0;
    case K::route: return edits.routes.erase(e.key) > 0;
    case K::track: {
        const auto at = e.key.find(':');
        const auto of = edits.tracks.find(e.key.substr(0, at));
        if (at == std::string::npos || of == edits.tracks.end() || of->second.erase(e.key.substr(at + 1)) == 0) return false;
        if (of->second.empty()) edits.tracks.erase(of);
        return true;
    }
    case K::ban: {
        const auto i = static_cast<std::size_t>(std::strtoul(e.key.c_str(), nullptr, 10));
        if (i >= edits.bans.size() || edits.bans[i].text != e.text) return false; // (another list since)
        edits.bans.erase(edits.bans.begin() + static_cast<std::ptrdiff_t>(i));
        return true;
    }
    }
    return false;
}

namespace {

// The answer to what the map has changed under a route, a track, a ban of his (Asker::own_rules).
bool take_rule(AuthorEdits& edits, const AuthorProblem& p, const bool keep, const RouteLine& line) {
    using P = AuthorProblem::Kind;
    const auto& in = *line.infra;
    if (p.kind == P::ban_gone) return !keep && drop_edit(edits, {.kind = HandEdit::Kind::ban, .key = std::to_string(p.ban), .text = p.name});
    if (p.kind == P::track_gone || p.kind == P::track_changed) {
        if (!keep) {
            // What of the track stands goes on.
            const auto colon = p.name.find(':');
            const auto of = edits.tracks.find(p.name.substr(0, colon));
            const auto t = of == edits.tracks.end() ? std::map<std::string, AuthorEdits::Track>::iterator{} : of->second.find(p.name.substr(colon + 1));
            if (of == edits.tracks.end() || t == of->second.end()) return false;
            if (p.kind == P::track_changed && t->second.use) t->second.coded.reset();
            else of->second.erase(t);
            if (of->second.empty()) edits.tracks.erase(of);
            return true;
        }
        if (p.section == SectionId::none) return false;
        change_track(edits, in, p.section, [](AuthorEdits::Track& t) {
            if (t.coded && t.coded->was) t.coded->was = !*t.coded->was;
        });
        return true;
    }
    const auto it = edits.routes.find(p.name);
    if (it == edits.routes.end()) return false;
    if (!keep) {
        edits.routes.erase(it);
        return true;
    }
    if (p.route == RouteId::none) return false;
    // The same edit, over what is derived now; of the flank switches those that can still be.
    auto e = it->second;
    edits.routes.erase(it);
    if (e.speed) e.speed->was = derived_speed(in, p.route);
    const auto guards = in.guards_found(p.route);
    const auto of = [&](const AuthorEdits::FlankSwitch& w) {
        const auto own = in.sw(in.at(in.at(p.route).station).name + ":" + w.sw);
        return own != SwitchId::none ? own : in.sw(w.sw);
    };
    const auto guard = [&](const SwitchId sw) { return std::find_if(guards.begin(), guards.end(), [&](const RouteGuard& g) { return g.sw == sw; }); };
    std::erase_if(e.add, [&](const auto& w) {
        const auto sw = of(w);
        const auto& own = in.at(p.route).switches;
        return sw == SwitchId::none || guard(sw) != guards.end() || std::any_of(own.begin(), own.end(), [&](const SwitchSetting& s) { return s.sw == sw; });
    });
    std::erase_if(e.remove, [&](const auto& w) { return of(w) == SwitchId::none || guard(of(w)) == guards.end(); });
    e.way = way_needed(in, p.route);
    if (!e.empty()) edits.routes.insert_or_assign(in.at(p.route).key, std::move(e));
    return true;
}

} // namespace

bool take_answer(AuthorEdits& edits, const Question& q, const Answer& a, const RouteLine& line) {
    using K = Question::Kind;
    using A = Answer::Kind;
    switch (a.kind) {
    case A::letter:
    case A::number: return false;
    case A::function:
        if (!q.object || q.signal < 0) return false;
        set_function(edits, *q.object, line.author.signals[static_cast<std::size_t>(q.signal)].derived, a.function ? std::vector{*a.function} : std::vector<SignalKind>{});
        return true;
    case A::block:
        set_block(edits, line, q.stretch, a.block);
        return true;
    case A::one_way:
        set_one_way(edits, line, q.stretch, a.on);
        return true;
    case A::keep_edit:
        // The same edit, over what is derived now.
        if (q.problem >= 0) return take_rule(edits, line.author.problems[static_cast<std::size_t>(q.problem)], true, line);
        if (q.kind == K::function_conflict && q.object) {
            const auto it = edits.signals.find(*q.object);
            if (it == edits.signals.end()) return false;
            it->second.was.clear();
            if (q.now) it->second.was.push_back(*q.now);
            return true;
        }
        if (q.kind == K::block_conflict) set_block(edits, line, q.stretch, a.block);
        else if (q.kind == K::one_way_conflict) set_one_way(edits, line, q.stretch, a.on);
        else return false;
        return true;
    case A::drop_edit:
        if (q.problem >= 0) return take_rule(edits, line.author.problems[static_cast<std::size_t>(q.problem)], false, line);
        if (q.kind == K::function_conflict || q.kind == K::signal_gone) return q.object && edits.signals.erase(*q.object) > 0;
        if (q.kind == K::stretch_gone) return edits.stretches.erase(q.place) > 0;
        if (q.kind == K::block_conflict) set_block(edits, line, q.stretch, std::nullopt);
        else if (q.kind == K::one_way_conflict) set_one_way(edits, line, q.stretch, std::nullopt);
        else return false;
        return true;
    case A::leave:
        if (std::find(edits.hidden_doubts.begin(), edits.hidden_doubts.end(), q.key) == edits.hidden_doubts.end()) edits.hidden_doubts.push_back(q.key);
        return true;
    }
    return false;
}

std::vector<std::string> author_notes(const RouteLine& line) {
    std::vector<std::string> out;
    const auto passed = [&](const std::string& what) { out.push_back(trf("%s: the map has changed under this edit, it is not taken", what.c_str())); };
    for (const auto& s : line.author.signals)
        if (s.conflict && s.key) passed("signals." + s.key->text());
    for (const auto& key : line.author.signals_gone) passed("signals." + key.text());
    for (const auto& key : line.author.groups_gone) passed("signals." + key.text() + ".group");
    for (const auto& n : line.report.stretch_natures)
        if (n.block_conflict || n.one_way_conflict) passed("stretches." + n.author_name);
    for (const auto& name : line.report.author_stretches_gone) passed("stretches." + name);
    for (const auto& p : line.author.problems) {
        using P = AuthorProblem::Kind;
        const char* section = p.kind == P::ban_gone ? "bans" : p.kind == P::track_gone || p.kind == P::track_changed ? "stations" : "routes";
        out.push_back(trf("%s «%s»: %s; this edit is not taken", section, p.name.c_str(), p.text.c_str()));
    }
    return out;
}

std::vector<StationSummary> station_summaries(const RouteLine& line, const std::vector<Question>& questions) {
    std::vector<StationSummary> out;
    if (!line.infra) return out;
    for (std::size_t i = 0; i < line.infra->stations.size(); ++i) {
        StationSummary s;
        s.id = static_cast<StationId>(i);
        s.name = line.infra->stations[i].name;
        if (i < line.report.search.stations.size()) {
            const auto& c = line.report.search.stations[i];
            s.receptions = c.receptions;
            s.departures = c.departures;
            s.shunting = c.shunting;
            s.left_out = c.variants_dropped;
        }
        for (const auto& q : questions) s.questions += q.station == s.id ? 1 : 0;
        out.push_back(std::move(s));
    }
    return out;
}

std::optional<SignalNature> signal_nature(const RouteLine& line, const SignalKey& key) {
    for (std::size_t i = 0; i < line.author.signals.size(); ++i) {
        const auto& a = line.author.signals[i];
        if (!a.key || *a.key != key) continue;
        const auto& s = line.track.signals[i];
        SignalNature n;
        n.signal = static_cast<std::int32_t>(i);
        n.letter = s.name;
        n.derived = a.derived;
        n.by_hand = a.edit.has_value() && !a.conflict;
        n.conflict = a.conflict;
        n.function = n.by_hand ? main_function(a.edit->set) : a.derived;
        if (!line.infra) return n;
        n.id = Asker::ids(line)[i];
        const Asker where(line);
        Question q;
        where.place(q, s);
        n.station = q.station;
        n.stretch = q.stretch;
        const auto numbers = [&](const GroupSignal& g) {
            std::vector<std::string> out;
            for (const auto& w : g.ways) out.push_back(line.infra->at(w.track).track);
            return out;
        };
        if (const auto* g = line.infra->group_of(n.id)) n.group = numbers(*g);
        if (const auto g = find_group_signal(*line.infra, n.id)) n.group_found = numbers(*g);
        return n;
    }
    return std::nullopt;
}

} // namespace openrts::signalling
