// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// What is put on the ГИД in work by a form (line_desk.hpp, GraphDesk): the
// ДНЦ's possessions («окна») and warnings of speed restrictions with their
// list and their cards; a train's arrival, departure or passing by hand
// where the automatic mark did not come. What may be put and by whom is the server's to
// say (signalling/graph_marks.hpp); the form asks for nothing the server
// would refuse.

#include <openrts/dispatch/line_desk.hpp>

#include <openrts/signalling/graph_marks.hpp>
#include <openrts/signalling/reasons.hpp>
#include <openrts/ui/layout.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstdlib>

#include <imgui.h>

namespace openrts::dispatch {

namespace sg = signalling;
using sg::ix;
using ui::tr;
using ui::trf;

namespace {

using Kind = sg::GraphMark::Kind;

bool works(const sg::GraphMark& mark) {
    return mark.kind == Kind::possession || mark.kind == Kind::warning;
}

template <std::size_t N> void put_text(std::array<char, N>& to, const std::string& text) {
    std::snprintf(to.data(), to.size(), "%s", text.c_str());
}

// «12:20–13:05», «с 12:20 до отмены».
template <class Clock> std::string works_time(const sg::GraphMark& mark, const Clock& clock) {
    return mark.until == 0 ? trf("from %s until it is ended", clock(mark.tick).c_str()) : clock(mark.tick) + "–" + clock(mark.until);
}

std::vector<std::string> parts_of(const std::string& s, const char by) {
    std::vector<std::string> parts(1);
    for (const char c : s) {
        if (c == by) parts.emplace_back();
        else parts.back() += c;
    }
    return parts;
}

} // namespace

double GraphDesk::session_start() const {
    return static_cast<double>(client_.hello().start_s) / 60.0;
}

sg::Tick GraphDesk::tick_of(const double minutes) const {
    return static_cast<sg::Tick>(std::max(0.0, std::round((minutes - session_start()) * 60.0 * sg::ticks_per_second)));
}

bool GraphDesk::may_put_works() const {
    const auto& hello = client_.hello();
    return hello.knows(5) && (hello.you.role == sg::Role::dnc || hello.you.role == sg::Role::admin);
}

// Down the line: each station, then the stretch after it; those this seat may put such a mark on.
std::vector<GraphDesk::Place> GraphDesk::places_for(const Kind kind) const {
    const auto& in = client_.infra();
    const auto& hello = client_.hello();
    std::vector<Place> places;
    std::vector<char> given(in.stretches.size(), 0);
    const auto offer = [&](Place place) {
        sg::GraphMark mark;
        mark.kind = kind;
        mark.station = place.station;
        mark.where = place.where;
        if (kind == Kind::hand && place.station == sg::StationId::none) return;
        if (sg::may_put(mark, in, hello.you, hello.station)) places.push_back(std::move(place));
    };
    const auto stretch = [&](const sg::StretchId id) {
        if (id == sg::StretchId::none || given[ix(id)]) return;
        given[ix(id)] = 1;
        const auto& s = in.at(id);
        if (s.a == sg::StationId::none || s.b == sg::StationId::none) return; // a line's end has no place on the graph
        Place place;
        place.name = s.name;
        place.where = sg::ref(id, 0);
        for (const auto& t : s.tracks) place.tracks.push_back(t.name);
        offer(std::move(place));
    };
    for (std::size_t i = 0; i < in.stations.size(); ++i) {
        Place place;
        place.name = in.stations[i].name;
        place.station = static_cast<sg::StationId>(i);
        for (const auto& t : in.stations[i].tracks) place.tracks.push_back(t.number);
        offer(std::move(place));
        stretch(in.stations[i].right);
    }
    for (std::size_t i = 0; i < in.stretches.size(); ++i) stretch(static_cast<sg::StretchId>(i));
    return places;
}

// The possessions and the warnings as the graph draws them.
void GraphDesk::build_works() {
    const auto& in = client_.infra();
    const double start = session_start();
    const auto minutes = [&](const sg::Tick tick) { return start + static_cast<double>(tick) / (60.0 * sg::ticks_per_second); };
    view_.windows.clear();
    view_.limits.clear();
    window_marks_.clear();
    limit_marks_.clear();
    int standing = 0;
    for (const auto& mark : client_.marks) {
        if (!works(mark)) continue;
        if (!sg::mark_over(mark, client_.clock.tick)) ++standing;
        if (mark.kind == Kind::warning) {
            GraphLimit limit;
            limit.begin = minutes(mark.tick);
            if (mark.until != 0) limit.end = minutes(mark.until);
            std::string tracks;
            if (mark.where.kind == sg::ObjectRef::stretch) {
                if (mark.where.id >= in.stretches.size() || mark.where.track >= in.stretches[mark.where.id].tracks.size()) continue;
                limit.km_from = static_cast<double>(mark.at_mm) / 1e6;
                limit.km_to = static_cast<double>(mark.to_mm) / 1e6;
                tracks = in.stretches[mark.where.id].tracks[mark.where.track].name;
            } else {
                if (mark.station == sg::StationId::none || ix(mark.station) >= in.stations.size()) continue;
                limit.station = in.at(mark.station).name;
                limit.tracks = mark.tracks;
                for (const auto& t : mark.tracks) tracks += (tracks.empty() ? "" : ", ") + t;
            }
            limit.text = (tracks.empty() ? std::string() : tracks + " · ") + std::to_string(mark.speed_kmh);
            view_.limits.push_back(std::move(limit));
            limit_marks_.push_back(mark.id);
            continue;
        }
        GraphWindow window;
        window.begin = minutes(mark.tick);
        window.end = minutes(mark.until);
        if (mark.where.kind == sg::ObjectRef::stretch) {
            if (mark.where.id >= in.stretches.size()) continue;
            const auto& stretch = in.stretches[mark.where.id];
            if (stretch.a == sg::StationId::none || stretch.b == sg::StationId::none || mark.where.track >= stretch.tracks.size()) continue;
            window.from = in.at(stretch.a).name;
            window.to = in.at(stretch.b).name;
            const auto& track = stretch.tracks[mark.where.track];
            window.odd = odd_track(track.name, track.normal_dir);
        } else {
            if (mark.station == sg::StationId::none || ix(mark.station) >= in.stations.size()) continue;
            window.station = in.at(mark.station).name;
            window.tracks = mark.tracks;
        }
        view_.windows.push_back(std::move(window));
        window_marks_.push_back(mark.id);
    }
    view_.buttons.clear();
    view_.buttons.emplace_back(standing > 0 ? trf("Possessions, warnings: %d", standing) : std::string(tr("Possessions, warnings")), "graph.works");
    if (client_.hello().knows(5) && !places_for(Kind::hand).empty()) view_.buttons.emplace_back(tr("A train's mark..."), "graph.hand");
}

// «идёт, ещё 25 мин», «через 10 мин», «закончено досрочно, было до 13:05».
std::string GraphDesk::works_state(const sg::GraphMark& mark) const {
    const auto now = client_.clock.tick;
    if (mark.tick > now) return trf("in %s", sg::span_text(static_cast<std::int64_t>(mark.tick - now)).c_str());
    if (sg::mark_over(mark, now)) {
        if (mark.kind == Kind::warning && mark.planned == 0) return tr("over (a warning)");
        if (mark.planned == 0) return tr("over (a possession)");
        return trf("ended early, it was until %s", graph_time_text(session_start() + static_cast<double>(mark.planned) / (60.0 * sg::ticks_per_second)).c_str());
    }
    if (mark.until == 0) return tr("in force (a warning)");
    return trf("going on, %s more", sg::span_text(static_cast<std::int64_t>((mark.until - now + 600 - 1) / 600 * 600)).c_str());
}

std::string GraphDesk::works_card(const sg::GraphMark& mark) const {
    const double start = session_start();
    const auto clock = [&](const sg::Tick tick) { return graph_time_text(start + static_cast<double>(tick) / (60.0 * sg::ticks_per_second)); };
    std::string text = std::string(mark.kind == Kind::warning ? tr("Warning (its card)") : tr("Possession (its card)")) + ": " + sg::mark_place(mark, client_.infra());
    if (mark.kind == Kind::warning) {
        text += '\n';
        text += sg::warning_span_text(mark) + " · " + trf("not over %d km/h", static_cast<int>(mark.speed_kmh));
    }
    text += '\n';
    text += works_time(mark, clock) + " · " + works_state(mark);
    if (!mark.text.empty()) {
        text += '\n';
        text += mark.text;
    }
    text += '\n';
    text += trf("Put by: %s, at %s.", mark_who(mark).c_str(), clock(mark.written).c_str());
    return text;
}

void GraphDesk::end_mark(const std::uint64_t id) {
    for (const auto& mark : client_.marks) {
        if (mark.id != id || !works(mark)) continue;
        sg::GraphMark ask;
        ask.kind = mark.kind;
        ask.id = id;
        client_.session.mark(std::move(ask));
        return;
    }
}

// ------------------------------------------------------------ the form

void GraphDesk::open_form(const Kind kind, const GraphPick* at) {
    const auto& in = client_.infra();
    form_ = {};
    form_.kind = kind;
    form_.open = form_.appearing = true;
    form_.places = places_for(kind);
    int chosen = 0;
    const double now = view_.now ? *view_.now : session_start();
    // From the next five minutes for an hour, or from the point clicked.
    double begin = std::ceil(now / 5.0) * 5.0;
    std::string track;
    if (at) {
        begin = std::round(at->at.time);
        track = at->at.track;
        for (std::size_t i = 0; i < form_.places.size(); ++i) {
            const auto& place = form_.places[i];
            if (!at->at.station.empty()) {
                if (place.station != sg::StationId::none && place.name == at->at.station) chosen = static_cast<int>(i);
            } else if (place.where.kind == sg::ObjectRef::stretch) {
                const auto& stretch = in.stretches[place.where.id];
                const auto a = in.at(stretch.a).at_mm, b = in.at(stretch.b).at_mm;
                const auto mm = static_cast<std::int64_t>(at->at.km * 1e6);
                if (mm >= std::min(a, b) && mm <= std::max(a, b)) chosen = static_cast<int>(i);
            }
        }
    }
    if (kind == Kind::hand) {
        // What has happened: the minute that runs, or the point clicked.
        begin = at ? std::min(at->at.time, now) : now;
        form_.train = at ? at->number : std::string();
        if (form_.train.empty()) form_.train = selected_train;
    }
    put_text(form_.from, graph_time_text(begin));
    put_text(form_.to, graph_time_text(begin + 60.0));
    form_place(chosen);
    if (form_.places.empty()) return;
    const auto& place = form_.places[static_cast<std::size_t>(form_.place)];
    for (std::size_t i = 0; i < place.tracks.size(); ++i)
        if (place.tracks[i] == track) form_.tracks[i] = 1;
    if (at && at->at.station.empty() && kind == Kind::warning) {
        // The picket clicked.
        const auto picket = sg::km_pk(static_cast<std::int64_t>(std::llround(at->at.km * 1e6)));
        form_.km_from = form_.km_to = {static_cast<int>(picket.km), picket.pk};
    }
}

// Another place chosen: its tracks, none ticked, and its kilometres.
void GraphDesk::form_place(const int place) {
    form_.place = place;
    form_.tracks.clear();
    if (form_.places.empty()) return;
    const auto& chosen = form_.places[static_cast<std::size_t>(place)];
    form_.tracks.assign(chosen.tracks.size(), 0);
    const auto [least, most] = sg::place_span(client_.infra(), chosen.where, chosen.station);
    const auto from = sg::km_pk(least), to = sg::km_pk(most - 1);
    form_.km_from = {static_cast<int>(from.km), from.pk};
    form_.km_to = {static_cast<int>(to.km), to.pk};
}

std::vector<sg::GraphMark> GraphDesk::form_marks(std::string& problem) const {
    problem.clear();
    const auto none = [&](const char* why) {
        problem = why;
        return std::vector<sg::GraphMark>{};
    };
    if (form_.place < 0 || static_cast<std::size_t>(form_.place) >= form_.places.size()) return none(tr("no place of your sections"));
    const auto& place = form_.places[static_cast<std::size_t>(form_.place)];
    sg::GraphMark mark;
    mark.kind = form_.kind;
    mark.station = place.station;
    mark.where = place.where;
    mark.text = form_.words.data();
    std::vector<std::size_t> ticked;
    for (std::size_t i = 0; i < form_.tracks.size(); ++i)
        if (form_.tracks[i]) ticked.push_back(i);
    const bool stretch = place.where.kind == sg::ObjectRef::stretch;
    if (stretch && ticked.empty()) return none(tr("choose the track"));
    const bool warning = form_.kind == Kind::warning;
    const bool ends = !warning || form_.ends;
    if (warning) {
        const auto [least, most] = sg::place_span(client_.infra(), place.where, place.station);
        for (const auto& at : {form_.km_from, form_.km_to})
            if (at[1] < 1 || at[1] > 10) return none(tr("a kilometre has pickets 1 to 10"));
        const auto a = sg::km_pk_begin({form_.km_from[0], form_.km_from[1]}), b = sg::km_pk_begin({form_.km_to[0], form_.km_to[1]});
        mark.at_mm = std::min(a, b);
        mark.to_mm = std::max(a, b) + 100'000;
        if (mark.at_mm < least || mark.to_mm > most) {
            problem = trf("%s runs from %s to %s", place.name.c_str(), sg::km_pk_text(sg::km_pk(least)).c_str(), sg::km_pk_text(sg::km_pk(most - 1)).c_str());
            return {};
        }
        if (form_.speed < static_cast<int>(sg::warning_speed_least) || form_.speed > static_cast<int>(sg::warning_speed_most)) {
            problem = trf("a warning's speed is from %d to %d km/h", static_cast<int>(sg::warning_speed_least), static_cast<int>(sg::warning_speed_most));
            return {};
        }
        mark.speed_kmh = static_cast<std::uint32_t>(form_.speed);
    }
    const auto from = typed_clock(form_.from.data());
    const auto to = ends ? typed_clock(form_.to.data()) : from;
    if (!from || !to) return none(tr("a time is hours and minutes: 12:40"));
    const double now = view_.now ? *view_.now : session_start();
    const double begin = std::max(session_start(), clock_near(*from, now));
    const double end = clock_after(*to, begin);
    mark.tick = tick_of(begin);
    mark.until = ends ? tick_of(end) : 0;
    if (ends && mark.until <= client_.clock.tick) return none(tr("this time is over already"));
    std::vector<sg::GraphMark> marks;
    if (stretch) {
        // A mark a track: each is a parallelogram of its own.
        for (const auto i : ticked) {
            mark.where.track = static_cast<std::uint8_t>(i);
            marks.push_back(mark);
        }
    } else {
        for (const auto i : ticked) mark.tracks.push_back(place.tracks[i]);
        marks.push_back(std::move(mark));
    }
    return marks;
}

// The train of a number: the one on the line, else the last the graph has seen with it.
sg::TrainId GraphDesk::train_of(const std::string& number) const {
    if (client_.mirror.valid)
        for (const auto& train : client_.state().trains)
            if (train.number == number) return train.id;
    for (auto e = client_.graph.rbegin(); e != client_.graph.rend(); ++e)
        if (e->number == number) return e->train;
    return sg::TrainId::none;
}

// The mark the form asks for: what the server would refuse is not put, its reason is said.
std::optional<sg::GraphMark> GraphDesk::hand_mark(std::string& problem) const {
    problem.clear();
    if (static_cast<std::size_t>(form_.place) >= form_.places.size()) {
        problem = tr("no place of your sections");
        return std::nullopt;
    }
    const auto& place = form_.places[static_cast<std::size_t>(form_.place)];
    sg::GraphMark mark;
    mark.kind = Kind::hand;
    mark.station = place.station;
    mark.event = form_.event;
    mark.number = form_.train;
    mark.train = train_of(form_.train);
    for (std::size_t i = 0; i < form_.tracks.size(); ++i)
        if (form_.tracks[i]) mark.track = place.tracks[i];
    if (mark.train == sg::TrainId::none) {
        problem = tr("choose the train");
        return std::nullopt;
    }
    const auto at = typed_clock(form_.from.data());
    if (!at) {
        problem = tr("a time is hours and minutes: 12:40");
        return std::nullopt;
    }
    const double now = view_.now ? *view_.now : session_start();
    // The last such moment, not one to come.
    double when = clock_near(*at, now);
    if (when > now + 1.0 && when - 24.0 * 60.0 >= session_start()) when -= 24.0 * 60.0;
    mark.tick = tick_of(when);
    const auto& hello = client_.hello();
    const auto answer = sg::ask_mark({client_.infra(), client_.state(), client_.marks, client_.graph, hello.start_s}, mark, hello.you, hello.your_name, hello.station);
    if (!answer.refused.empty()) {
        problem = answer.refused;
        return std::nullopt;
    }
    return mark;
}

void GraphDesk::draw_hand_form() {
    const float em = ImGui::GetFontSize();
    const float width = em * 26.0f;
    if (form_.appearing) {
        ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetWorkCenter(), ImGuiCond_Always, {0.5f, 0.5f});
        ImGui::SetNextWindowFocus();
    }
    ImGui::SetNextWindowBgAlpha(1.0f);
    bool open = true;
    const std::string title = std::string(tr("A train's mark by hand")) + "###graph_form";
    if (begin_floating(title.c_str(), &open, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoCollapse)) {
        const auto label = [&](const char* text) {
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(text);
            ImGui::SameLine(em * 6.0f);
        };
        label(tr("Train (a form)"));
        ImGui::SetNextItemWidth(em * 8.0f);
        if (ImGui::BeginCombo("##train", form_.train.empty() ? "\xE2\x80\x94" : form_.train.c_str(), ImGuiComboFlags_HeightLarge)) {
            // Those on the line, then those that have left it, the latest first.
            std::vector<std::string> numbers;
            const auto offer = [&](const std::string& number, const std::uint8_t kind) {
                if (kind != 3 && !number.empty() && std::find(numbers.begin(), numbers.end(), number) == numbers.end()) numbers.push_back(number);
            };
            if (client_.mirror.valid)
                for (const auto& train : client_.state().trains) offer(train.number, train.kind);
            for (auto e = client_.graph.rbegin(); e != client_.graph.rend() && numbers.size() < 100; ++e) offer(e->number, e->train_kind);
            for (const auto& number : numbers)
                if (ImGui::Selectable(number.c_str(), number == form_.train)) form_.train = number;
            ImGui::EndCombo();
        }
        label(tr("What (a form)"));
        for (const auto event : {sg::GraphEvent::Kind::arrived, sg::GraphEvent::Kind::departed, sg::GraphEvent::Kind::passed}) {
            if (event != sg::GraphEvent::Kind::arrived) ImGui::SameLine();
            if (ImGui::RadioButton(sg::event_name(event), form_.event == event)) form_.event = event;
        }
        label(tr("Station (a form)"));
        const std::string shown = form_.places.empty() ? std::string("\xE2\x80\x94") : form_.places[static_cast<std::size_t>(form_.place)].name;
        if (form_.places.size() == 1) {
            ImGui::TextUnformatted(shown.c_str());
        } else {
            ImGui::SetNextItemWidth(width - em * 6.0f);
            if (ImGui::BeginCombo("##place", shown.c_str(), ImGuiComboFlags_HeightLarge)) {
                for (std::size_t i = 0; i < form_.places.size(); ++i) {
                    ImGui::PushID(static_cast<int>(i));
                    if (ImGui::Selectable(form_.places[i].name.c_str(), static_cast<int>(i) == form_.place)) form_place(static_cast<int>(i));
                    ImGui::PopID();
                }
                ImGui::EndCombo();
            }
        }
        if (!form_.places.empty()) {
            const auto& tracks = form_.places[static_cast<std::size_t>(form_.place)].tracks;
            label(tr("Track (a form)"));
            const auto chosen = std::find(form_.tracks.begin(), form_.tracks.end(), 1);
            const std::string name = chosen == form_.tracks.end() ? std::string(tr("not said")) : tracks[static_cast<std::size_t>(chosen - form_.tracks.begin())];
            ImGui::SetNextItemWidth(em * 8.0f);
            if (ImGui::BeginCombo("##track", name.c_str(), ImGuiComboFlags_HeightLarge)) {
                if (ImGui::Selectable(tr("not said"), chosen == form_.tracks.end())) std::fill(form_.tracks.begin(), form_.tracks.end(), 0);
                for (std::size_t i = 0; i < tracks.size(); ++i) {
                    ImGui::PushID(static_cast<int>(i));
                    if (ImGui::Selectable(tracks[i].c_str(), form_.tracks[i] != 0)) {
                        std::fill(form_.tracks.begin(), form_.tracks.end(), 0);
                        form_.tracks[i] = 1;
                    }
                    ImGui::PopID();
                }
                ImGui::EndCombo();
            }
        }
        label(tr("Time (a form)"));
        ImGui::SetNextItemWidth(em * 4.5f);
        if (form_.appearing) ImGui::SetKeyboardFocusHere();
        const bool enter = ImGui::InputText("##from", form_.from.data(), form_.from.size(), ImGuiInputTextFlags_EnterReturnsTrue);
        std::string problem;
        const auto mark = hand_mark(problem);
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width);
        if (mark) {
            ImGui::TextDisabled("%s", tr("The journal says who put it and when."));
        } else {
            ImGui::PushStyleColor(ImGuiCol_Text, tone_colour(Tone::warn));
            ImGui::TextUnformatted(problem.c_str());
            ImGui::PopStyleColor();
        }
        ImGui::PopTextWrapPos();
        ImGui::BeginDisabled(!mark);
        if ((ImGui::Button(tr("Put the train's mark")) || enter) && mark) {
            client_.session.mark(*mark);
            open = false;
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button(tr("Cancel"))) open = false;
        form_.appearing = false;
    }
    ImGui::End();
    if (!open) form_.open = false;
}

void GraphDesk::draw_form() {
    if (!form_.open) return;
    if (form_.kind == Kind::hand) {
        if (form_.places.empty() || !client_.hello().knows(5)) form_.open = false;
        else draw_hand_form();
        return;
    }
    if (!may_put_works()) {
        form_.open = false;
        return;
    }
    const float em = ImGui::GetFontSize();
    const float width = em * 26.0f;
    if (form_.appearing) {
        ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetWorkCenter(), ImGuiCond_Always, {0.5f, 0.5f});
        ImGui::SetNextWindowFocus();
    }
    ImGui::SetNextWindowBgAlpha(1.0f); // over the graph: its threads must not show through
    bool open = true;
    const bool warning = form_.kind == Kind::warning;
    const std::string title = std::string(warning ? tr("New warning") : tr("New possession")) + "###graph_form";
    if (begin_floating(title.c_str(), &open, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoCollapse)) {
        const auto label = [&](const char* text) {
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(text);
            ImGui::SameLine(em * 6.0f);
        };
        // Where.
        label(tr("Place (a form)"));
        const std::string shown = form_.places.empty() ? std::string("\xE2\x80\x94") : form_.places[static_cast<std::size_t>(form_.place)].name;
        ImGui::SetNextItemWidth(width - em * 6.0f);
        if (ImGui::BeginCombo("##place", shown.c_str(), ImGuiComboFlags_HeightLarge)) {
            for (std::size_t i = 0; i < form_.places.size(); ++i) {
                const bool chosen = static_cast<int>(i) == form_.place;
                ImGui::PushID(static_cast<int>(i));
                if (ImGui::Selectable(form_.places[i].name.c_str(), chosen) && !chosen) form_place(static_cast<int>(i));
                if (chosen && ImGui::IsWindowAppearing()) ImGui::SetScrollHereY();
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
        // On which tracks: ticks in rows as wide as the form.
        if (!form_.places.empty()) {
            const auto& place = form_.places[static_cast<std::size_t>(form_.place)];
            form_.tracks.resize(place.tracks.size(), 0);
            const bool stretch = place.where.kind == sg::ObjectRef::stretch;
            label(stretch ? tr("Track (a form)") : tr("Tracks (a form)"));
            const float left = ImGui::GetCursorPosX();
            float used = 0.0f;
            for (std::size_t i = 0; i < place.tracks.size(); ++i) {
                const float w = ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x + ImGui::CalcTextSize(place.tracks[i].c_str()).x;
                if (i > 0 && used + w + ImGui::GetStyle().ItemSpacing.x < width - em * 6.0f) {
                    ImGui::SameLine();
                } else if (i > 0) {
                    ImGui::SetCursorPosX(left);
                    used = 0.0f;
                }
                used += w + ImGui::GetStyle().ItemSpacing.x;
                bool on = form_.tracks[i] != 0;
                ImGui::PushID(static_cast<int>(i));
                if (ImGui::Checkbox(place.tracks[i].c_str(), &on)) form_.tracks[i] = on ? 1 : 0;
                ImGui::PopID();
            }
            if (place.tracks.empty()) ImGui::TextUnformatted("\xE2\x80\x94");
            if (!stretch) {
                ImGui::SetCursorPosX(left);
                ImGui::TextDisabled("%s", tr("none ticked: the whole station"));
            }
        }
        // The kilometres and the speed.
        if (warning) {
            const auto picket = [&](const char* id, std::array<int, 2>& at) {
                ImGui::PushID(id);
                ImGui::SetNextItemWidth(em * 3.5f);
                ImGui::InputInt("##km", &at[0], 0);
                ImGui::SameLine();
                ImGui::TextUnformatted(tr("km (after a number)"));
                ImGui::SameLine();
                ImGui::SetNextItemWidth(em * 2.2f);
                ImGui::InputInt("##pk", &at[1], 0);
                ImGui::SameLine();
                ImGui::TextUnformatted(tr("pk (after a number)"));
                ImGui::PopID();
            };
            label(tr("km, pk (a form)"));
            picket("from", form_.km_from);
            ImGui::SameLine();
            ImGui::TextUnformatted("–");
            ImGui::SameLine();
            picket("to", form_.km_to);
            label(tr("Speed (a form)"));
            ImGui::SetNextItemWidth(em * 3.5f);
            ImGui::InputInt("##speed", &form_.speed, 0);
            ImGui::SameLine();
            ImGui::TextUnformatted(tr("km/h, no more"));
        }
        // When.
        label(tr("Time (a form)"));
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(tr("from (a time)"));
        ImGui::SameLine();
        ImGui::SetNextItemWidth(em * 4.5f);
        ImGui::InputText("##from", form_.from.data(), form_.from.size());
        ImGui::SameLine();
        if (warning) {
            // «до отмены», or till a time.
            if (ImGui::RadioButton(tr("until it is ended"), !form_.ends)) form_.ends = false;
            ImGui::SameLine();
            if (ImGui::RadioButton(tr("to (a time)"), form_.ends)) form_.ends = true;
        } else {
            ImGui::TextUnformatted(tr("to (a time)"));
        }
        ImGui::SameLine();
        ImGui::SetNextItemWidth(em * 4.5f);
        ImGui::BeginDisabled(warning && !form_.ends);
        ImGui::InputText("##to", form_.to.data(), form_.to.size());
        ImGui::EndDisabled();
        // What.
        label(warning ? tr("Reason (of a warning)") : tr("Words (a form)"));
        ImGui::SetNextItemWidth(width - em * 6.0f);
        if (form_.appearing) ImGui::SetKeyboardFocusHere();
        const bool enter = ImGui::InputTextWithHint("##words", warning ? tr("why the speed is less") : tr("what the works are"), form_.words.data(), form_.words.size(), ImGuiInputTextFlags_EnterReturnsTrue);
        // What will come of it, or what is missing.
        std::string problem;
        const auto marks = form_marks(problem);
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width);
        if (marks.empty()) {
            ImGui::PushStyleColor(ImGuiCol_Text, tone_colour(Tone::warn));
            ImGui::TextUnformatted(problem.c_str());
            ImGui::PopStyleColor();
        } else {
            const auto& mark = marks.front();
            const double start = session_start();
            const auto clock = [&](const sg::Tick tick) { return graph_time_text(start + static_cast<double>(tick) / (60.0 * sg::ticks_per_second)); };
            std::string time = works_time(mark, clock);
            if (mark.until != 0) time += ", " + sg::span_text(static_cast<std::int64_t>(mark.until - mark.tick));
            ImGui::TextDisabled("%s", time.c_str());
        }
        ImGui::PopTextWrapPos();
        ImGui::BeginDisabled(marks.empty());
        if ((ImGui::Button(warning ? tr("Put the warning") : tr("Put the possession")) || enter) && !marks.empty()) {
            for (const auto& mark : marks) client_.session.mark(mark);
            open = false;
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button(tr("Cancel"))) open = false;
        form_.appearing = false;
    }
    ImGui::End();
    if (!open) form_.open = false;
}

// ------------------------------------------------------------ the list

void GraphDesk::draw_works() {
    if (!works_open_) return;
    const ImGuiViewport* screen = ImGui::GetMainViewport();
    ImGui::SetNextWindowSize({std::min(ImGui::GetFontSize() * 84.0f, screen->WorkSize.x * 0.94f), ImGui::GetFontSize() * 20.0f}, ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(screen->GetWorkCenter(), ImGuiCond_FirstUseEver, {0.5f, 0.5f});
    ImGui::SetNextWindowBgAlpha(1.0f);
    const std::string title = std::string(tr("Possessions, warnings")) + "###graph_works";
    if (begin_floating(title.c_str(), &works_open_, ImGuiWindowFlags_NoDocking)) {
        const bool dnc = may_put_works();
        if (!client_.hello().knows(5)) {
            ui::wrapped_text(tr("The server is of an older version: it takes no possessions and no warnings."));
        } else if (dnc) {
            if (ImGui::Button(tr("New possession..."))) open_form(Kind::possession, nullptr);
            ImGui::SameLine();
            if (ImGui::Button(tr("New warning..."))) open_form(Kind::warning, nullptr);
        } else {
            ImGui::TextDisabled("%s", tr("The DNC puts them, ends them and takes them off."));
        }
        // Those that go on and are to come by their beginning, then those that are over.
        const auto now = client_.clock.tick;
        std::vector<const sg::GraphMark*> list;
        for (const auto& mark : client_.marks)
            if (works(mark)) list.push_back(&mark);
        std::stable_sort(list.begin(), list.end(), [&](const auto* a, const auto* b) {
            const bool over_a = sg::mark_over(*a, now), over_b = sg::mark_over(*b, now);
            return over_a != over_b ? over_b : a->tick < b->tick;
        });
        if (list.empty()) {
            if (client_.hello().knows(5)) ImGui::TextDisabled("%s", tr("none on this line"));
        } else if (ImGui::BeginTable("##works", dnc ? 9 : 8,
                                     ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollX | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit)) {
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableSetupColumn(tr("What (a column)"));
            if (dnc) ImGui::TableSetupColumn("##acts"); // in sight whatever the window's width
            ImGui::TableSetupColumn(tr("Place (a form)"));
            ImGui::TableSetupColumn(tr("km, pk (a form)"));
            ImGui::TableSetupColumn(tr("Speed, km/h (a train card's column)"));
            ImGui::TableSetupColumn(tr("Time (a form)"));
            ImGui::TableSetupColumn(tr("State (of a possession)"));
            ImGui::TableSetupColumn(tr("Words, reason (a column)"));
            ImGui::TableSetupColumn(tr("Put by (a column)"));
            ImGui::TableHeadersRow();
            const double start = session_start();
            const auto clock = [&](const sg::Tick tick) { return graph_time_text(start + static_cast<double>(tick) / (60.0 * sg::ticks_per_second)); };
            std::uint64_t opened = 0, ended = 0, taken = 0;
            for (const auto* mark : list) {
                const bool over = sg::mark_over(*mark, now);
                ImGui::PushID(static_cast<int>(mark->id));
                ImGui::TableNextRow();
                const ImU32 tone = ImGui::GetColorU32(over ? ImGuiCol_TextDisabled : ImGuiCol_Text);
                ImGui::TableNextColumn();
                const bool warning = mark->kind == Kind::warning;
                ImGui::PushStyleColor(ImGuiCol_Text, tone);
                if (ImGui::Selectable(warning ? tr("Warning (its card)") : tr("Possession (its card)"), card_ == mark->id)) opened = mark->id;
                ImGui::PopStyleColor();
                if (dnc) {
                    ImGui::TableNextColumn();
                    if (may_take(*mark)) {
                        if (!over && mark->tick <= now) {
                            if (ImGui::SmallButton(tr("End it"))) ended = mark->id;
                            ImGui::SameLine();
                        }
                        if (ImGui::SmallButton(tr("Take off"))) taken = mark->id;
                    }
                }
                ImGui::PushStyleColor(ImGuiCol_Text, tone);
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(sg::mark_place(*mark, client_.infra()).c_str());
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(warning ? sg::warning_span_text(*mark).c_str() : "\xE2\x80\x94");
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(warning ? std::to_string(mark->speed_kmh).c_str() : "\xE2\x80\x94");
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(works_time(*mark, clock).c_str());
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(works_state(*mark).c_str());
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(mark->text.empty() ? "\xE2\x80\x94" : mark->text.c_str());
                ImGui::TableNextColumn();
                ImGui::TextUnformatted((mark_who(*mark) + ", " + clock(mark->written)).c_str());
                ImGui::PopStyleColor();
                ImGui::PopID();
            }
            ImGui::EndTable();
            if (opened != 0) open_mark(opened);
            if (ended != 0) end_mark(ended);
            if (taken != 0) take_mark(taken);
        }
    }
    ImGui::End();
}

// ------------------------------------------------------------ by name

bool GraphDesk::perform_works(const std::string& action) {
    if (action == "graph.works") {
        works_open_ = !works_open_;
        return true;
    }
    if (action == "graph.hand") {
        open_form(Kind::hand, nullptr);
        return true;
    }
    if (action.starts_with("graph.hand.")) {
        const bool put = action.starts_with("graph.hand.put:");
        if (!put && !action.starts_with("graph.hand.ask:")) return true;
        const auto parts = parts_of(action.substr(15), '|');
        if (parts.size() < 5) return true;
        GraphPick pick;
        pick.at.time = parts[0] == "now" && view_.now ? *view_.now : graph_time(parts[0]);
        pick.at.station = parts[1];
        pick.at.track = parts[2];
        pick.number = parts[3];
        const auto event = parts[4] == "arrived" ? sg::GraphEvent::Kind::arrived : parts[4] == "departed" ? sg::GraphEvent::Kind::departed : sg::GraphEvent::Kind::passed;
        if (!put) {
            open_form(Kind::hand, &pick);
            form_.event = event;
            return true;
        }
        // Whatever this seat may do: the server's answer is what a script wants to see too.
        sg::GraphMark mark;
        mark.kind = Kind::hand;
        mark.station = client_.infra().station(pick.at.station);
        mark.track = pick.at.track;
        mark.event = event;
        mark.train = train_of(pick.number);
        mark.tick = tick_of(pick.at.time);
        client_.session.mark(std::move(mark));
        return true;
    }
    const auto& in = client_.infra();
    const bool warning = action.starts_with("graph.warning.");
    if (!warning && !action.starts_with("graph.window.")) return false;
    const Kind kind = warning ? Kind::warning : Kind::possession;
    const std::string verb = action.substr(warning ? 14 : 13);
    const double now = view_.now ? *view_.now : session_start();
    if (verb.starts_with("ask:")) {
        const auto parts = parts_of(verb.substr(4), '|');
        GraphPick pick;
        pick.at.time = parts[0] == "now" ? now : graph_time(parts[0]);
        if (parts.size() > 1) pick.at.station = parts[1];
        if (parts.size() > 2) pick.at.track = parts[2];
        open_form(kind, &pick);
        // A stretch by its name: a place of the form with no station.
        for (std::size_t i = 0; i < form_.places.size(); ++i) {
            const auto& place = form_.places[i];
            if (place.name != pick.at.station || place.where.kind != sg::ObjectRef::stretch) continue;
            form_place(static_cast<int>(i));
            for (std::size_t t = 0; t < place.tracks.size(); ++t) form_.tracks[t] = place.tracks[t] == pick.at.track ? 1 : 0;
        }
        return true;
    }
    if (!verb.starts_with("put:")) return true;
    // Whatever this seat may do: the server's answer is what a script wants to see too.
    const auto parts = parts_of(verb.substr(4), '|');
    if (parts.size() < (warning ? 7u : 4u)) return true;
    const auto from = typed_clock(parts[0]), to = typed_clock(parts[1]);
    if (!from || (!to && !warning)) return true;
    sg::GraphMark mark;
    mark.kind = kind;
    mark.station = in.station(parts[2]);
    const double begin = std::max(session_start(), clock_near(*from, now));
    mark.tick = tick_of(begin);
    mark.until = to ? tick_of(clock_after(*to, begin)) : 0;
    if (warning) {
        const auto picket = [](const std::string& text) {
            const auto dot = text.find('.');
            return sg::KmPk{std::atoi(text.c_str()), dot == std::string::npos ? 1 : std::atoi(text.c_str() + dot + 1)};
        };
        mark.at_mm = sg::km_pk_begin(picket(parts[4]));
        mark.to_mm = sg::km_pk_end(picket(parts[5]));
        mark.speed_kmh = static_cast<std::uint32_t>(std::max(0, std::atoi(parts[6].c_str())));
    }
    const std::size_t words = warning ? 7 : 4;
    if (parts.size() > words) mark.text = parts[words];
    const auto tracks = parts[3].empty() ? std::vector<std::string>{} : parts_of(parts[3], ',');
    if (mark.station != sg::StationId::none) {
        mark.tracks = tracks;
        client_.session.mark(std::move(mark));
    } else if (const auto stretch = in.stretch(parts[2]); stretch != sg::StretchId::none) {
        for (const auto& name : tracks)
            for (std::size_t i = 0; i < in.at(stretch).tracks.size(); ++i)
                if (in.at(stretch).tracks[i].name == name) {
                    mark.where = sg::ref(stretch, static_cast<std::uint8_t>(i));
                    client_.session.mark(mark);
                }
    }
    return true;
}

} // namespace openrts::dispatch
