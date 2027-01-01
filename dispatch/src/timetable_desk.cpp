// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The trainer's timetable (include/openrts/dispatch/timetable_desk.hpp).

#include <openrts/dispatch/timetable_desk.hpp>

#include <openrts/core/virtual_path.hpp>
#include <openrts/dispatch/blocks.hpp>
#include <openrts/ui/layout.hpp>
#include <openrts/ui/text.hpp>

#include <imgui.h>

#include <algorithm>
#include <cstdio>
#include <map>
#include <set>

namespace openrts::dispatch {

namespace fs = std::filesystem;
namespace sg = signalling;
namespace sim = signalling::sim;
namespace tt = timetables;
using ui::tr;
using ui::trf;

namespace {

constexpr int tps = sg::ticks_per_second;
constexpr int late_alarm_min = 5;     // a train so far behind its plan is an alarm
constexpr std::size_t most_alarms = 8; // of the conflicts ahead, on the graph at once

std::string utf8(const fs::path& path) {
    const auto text = path.u8string();
    return {reinterpret_cast<const char*>(text.data()), text.size()};
}
fs::path path_of(const std::string& text) { return fs::path(std::u8string(reinterpret_cast<const char8_t*>(text.data()), text.size())); }

const char* kind_name(const std::uint8_t kind) {
    const char* names[] = {tr("passenger"), tr("freight"), tr("suburban"), tr("shunting (a train)"), tr("other (a train)")};
    return names[std::min<std::uint8_t>(kind, 4)];
}

void coloured(const Tone tone, const std::string& text) {
    ImGui::PushStyleColor(ImGuiCol_Text, tone_colour(tone));
    ui::wrapped_text(text.c_str());
    ImGui::PopStyleColor();
}

} // namespace

std::string timetable_window_name() { return std::string(tr("Timetable")) + "###timetable"; }
std::string route_data_window_name() { return std::string(tr("The route's data")) + "###routedata"; }

void TimetableDesk::route(sim::Line& own, const fs::path& folder, const std::string& route_name, const std::optional<std::int32_t> start_s) {
    route_ = route_name;
    notes_.clear();
    std::vector<sim::DataIssue> issues;
    const auto model = sim::line_model(own, &issues);
    own.running = sim::running_of(own, model);
    file_ = folder.empty() ? fs::path() : folder / "timetables" / path_of(core::fold_case(route_name) + ".timetable.json5");
    std::error_code ec;
    bool have = false;
    const bool there = !file_.empty() && fs::exists(file_, ec);
    if (there) {
        auto read = tt::load(file_);
        if (read.ok()) {
            timetable_ = std::move(*read.timetable);
            notes_ = std::move(read.notes);
            source_ = trf("The timetable is the file %s. Edit it as you like: it is read again when the route is opened and by the button below.", utf8(file_).c_str());
            have = true;
        } else {
            notes_.push_back(trf("the timetable's file %s does not read (%s): a timetable is made for this session, the file is left as it is", utf8(file_).c_str(),
                                 read.error.c_str()));
        }
    }
    if (!have) {
        // Made from the line's running times; the trains of the route's scenarios that have a timetable first.
        tt::GenerateOptions options;
        options.route = route_name;
        options.name = trf("%s: the trainer's timetable", route_name.c_str());
        timetable_ = tt::generate(model, options);
        std::size_t taken = 0;
        if (own.extras) {
            for (const auto& train : own.extras->imported.trains) {
                if (timetable_.find(train.number)) continue;
                timetable_.trains.insert(timetable_.trains.begin() + static_cast<std::ptrdiff_t>(taken++), train);
            }
            notes_.insert(notes_.end(), own.extras->import_notes.begin(), own.extras->import_notes.end());
        }
        std::string error;
        if (!file_.empty() && !there && (fs::create_directories(file_.parent_path(), ec), tt::save(file_, timetable_, &error))) {
            source_ = trf("The timetable was made from the route's running times (%d trains of the route's scenarios among them) and written to %s. Edit it "
                          "as you like: it is read again when the route is opened and by the button below.",
                          static_cast<int>(taken), utf8(file_).c_str());
        } else {
            source_ = trf("The timetable was made from the route's running times for this session (%d trains of the route's scenarios among them); it is "
                          "not written to a file.",
                          static_cast<int>(taken));
            if (!error.empty()) notes_.push_back(std::move(error));
        }
    }
    const auto names = model.station_names();
    checks_ = tt::check(timetable_, names);
    plan_conflicts_ = tt::conflicts(timetable_, model);
    // The scenario that runs it: from ten minutes before its first train.
    std::int32_t first = -1;
    for (const auto& train : timetable_.trains)
        for (const auto& call : train.calls)
            if (call.first_s() >= 0 && (first < 0 || call.first_s() < first)) first = call.first_s();
    const std::int32_t start = start_s ? *start_s : first < 0 ? 8 * 3600 : std::max(0, (first - 600) / 600 * 600);
    own.scenario.start_s = start;
    own.scenario.dynamics = true;
    own.scenario.profile = own.profile ? own.profile->hash : std::string();
    std::vector<std::string> left;
    own.scenario.trains = sim::plans_of(own, model, timetable_, start, &left);
    if (!left.empty()) {
        notes_.push_back(trf("%d trains of the timetable do not run in this session:", static_cast<int>(left.size())));
        for (std::size_t i = 0; i < left.size() && i < 12; ++i) notes_.push_back(std::move(left[i]));
        if (left.size() > 12) notes_.push_back(trf(" and %d more", static_cast<int>(left.size() - 12)));
    }
    profile_note_ = own.extras ? own.extras->profile_note : std::string();
    std::snprintf(start_text_, sizeof start_text_, "%s", tt::clock_text(start).substr(0, 5).c_str());
}

void TimetableDesk::begin(std::shared_ptr<const sim::Line> line, const sim::Simulator* simulator) {
    line_ = simulator ? std::move(line) : nullptr;
    trains_.clear();
    told_.clear();
    alarms_.clear();
    issues_.clear();
    model_ = {};
    plans_seen_ = 0;
    told_s_ = -1;
    announced_ = false;
    if (!line_ || line_->name != route_) {
        // One of the trainer's own lines, a server's line: no file of a timetable here.
        route_.clear();
        file_.clear();
        timetable_ = {};
        source_.clear();
        notes_.clear();
        checks_.clear();
        plan_conflicts_.clear();
        profile_note_.clear();
    }
    if (!line_) return;
    model_ = sim::line_model(*line_, &issues_);
    if (line_->extras) issues_.insert(issues_.begin(), line_->extras->issues.begin(), line_->extras->issues.end());
    for (const auto& issue : checks_)
        if (issue.kind == tt::Issue::Kind::station_unserved) {
            // A block post is passed, never called at: a timetable names none.
            const auto id = line_->infra->station(issue.station);
            if (id != sg::StationId::none && line_->infra->at(id).block_post()) continue;
            issues_.push_back({sim::DataIssue::Area::timetable, false, issue.station, issue.text});
        }
    std::stable_sort(issues_.begin(), issues_.end(), [](const sim::DataIssue& a, const sim::DataIssue& b) { return a.serious > b.serious; });
}

std::string TimetableDesk::data_line() const {
    if (!line_ || issues_.empty()) return {};
    const auto serious = std::count_if(issues_.begin(), issues_.end(), [](const sim::DataIssue& i) { return i.serious; });
    return trf("The route's data: %d remarks, %d of them serious. They are listed in «Вид» → «Данные маршрута».", static_cast<int>(issues_.size()),
               static_cast<int>(serious));
}

std::string TimetableDesk::timetable_line() const {
    if (!line_ || trains_.empty()) return {};
    if (route_.empty()) return trf("Timetable: %d trains of the line's scenario; their plan is on the train graph.", static_cast<int>(trains_.size()));
    return trf("Timetable: %d trains in this session of %d in the route's timetable; conflicts of the plan: %d. «Вид» → «Расписание».",
               static_cast<int>(trains_.size()), static_cast<int>(timetable_.trains.size()), static_cast<int>(plan_conflicts_.size()));
}

void TimetableDesk::update(Client& client, const sim::Simulator* simulator) {
    if (!simulator) {
        // A server's line now: no timetable of the trainer's.
        line_.reset();
        trains_.clear();
        told_.clear();
        alarms_.clear();
    }
    if (!line_ || !simulator || !client.mirror.valid) {
        if (!client.timetable.empty() || !client.timetable_alarms.empty()) {
            client.timetable.clear();
            client.timetable_alarms.clear();
        }
        return;
    }
    start_s_ = client.hello().start_s;
    const auto& plans = simulator->plans();
    if (plans.size() != plans_seen_) {
        // The session's trains: each number's latest plan, with its normative times.
        plans_seen_ = plans.size();
        trains_.clear();
        std::set<std::string> numbers;
        const auto& in = *line_->infra;
        for (auto plan = plans.rbegin(); plan != plans.rend(); ++plan) {
            if (!plan->loco || plan->kind == 3 || !numbers.insert(plan->number).second) continue;
            auto planned = sim::planned_times(*line_, *plan);
            if (planned.empty()) continue;
            SessionTrain s;
            s.kind = plan->kind;
            s.length_m = plan->length_m;
            s.mass_t = plan->mass_t;
            s.speed_kmh = plan->speed_kmh;
            s.train.number = plan->number;
            s.train.category = static_cast<tt::Category>(std::min<std::uint8_t>(plan->kind, 4));
            s.train.direction = plan->dir;
            for (std::size_t i = 0; i < planned.size(); ++i) {
                const auto& p = planned[i];
                tt::Call call;
                call.station = in.at(p.station).name;
                call.arrival_s = p.arrival_s < 0 ? -1 : static_cast<std::int32_t>(start_s_ + p.arrival_s);
                call.departure_s = p.departure_s < 0 ? -1 : static_cast<std::int32_t>(start_s_ + p.departure_s);
                // With a departure alone it passes, save where it starts from a track.
                const bool starts = i == 0 && !plan->where.empty();
                call.kind = p.arrival_s < 0 && !starts ? tt::CallKind::pass : tt::CallKind::passenger;
                for (const auto& stop : plan->stops)
                    if (stop.station == call.station) {
                        if (stop.technical) call.kind = tt::CallKind::technical;
                        if (!stop.pass) call.min_dwell_s = static_cast<std::int32_t>(stop.dwell_s);
                    }
                s.train.calls.push_back(std::move(call));
            }
            s.plan = std::move(planned);
            trains_.push_back(std::move(s));
        }
        std::reverse(trains_.begin(), trains_.end());
        told_s_ = -1;
    }
    const std::int64_t now_s = static_cast<std::int64_t>(client.clock.tick / tps);
    if (told_s_ < 0 || now_s / 5 != told_s_ / 5 || now_s < told_s_) {
        forecast(client);
        told_s_ = now_s;
        client.timetable = told_;
        client.timetable_alarms = alarms_;
    }
    if (!announced_) {
        announced_ = true;
        for (const auto& text : {timetable_line(), data_line()}) {
            if (text.empty()) continue;
            sg::JournalEntry entry;
            entry.tick = client.clock.tick;
            entry.kind = sg::JournalKind::event;
            entry.role = sg::Role::server;
            entry.text = text;
            client.journal.push_back(std::move(entry));
        }
    }
}

void TimetableDesk::forecast(Client& client) {
    told_.clear();
    alarms_.clear();
    const auto& in = client.infra();
    const auto now = static_cast<std::int32_t>(start_s_ + static_cast<std::int64_t>(client.clock.tick / tps));
    // Each number's latest event at a station, and whether its train is on the line.
    struct Last {
        const sg::GraphEvent* at = nullptr;
        bool seen = false, gone = false;
    };
    std::map<std::string, Last, std::less<>> last;
    for (const auto& e : client.graph) {
        auto& l = last[e.number];
        l.seen = true;
        if (e.kind == sg::GraphEvent::Kind::left) {
            l.gone = true;
        } else {
            l.gone = false;
            if (e.station != sg::StationId::none && e.kind != sg::GraphEvent::Kind::appeared) l.at = &e;
        }
    }
    tt::Timetable ahead; // as the trains will run by what is known now
    for (const auto& s : trains_) {
        TimetableTrain t;
        t.number = s.train.number;
        t.kind = s.kind;
        t.plan = s.plan;
        const auto found = last.find(t.number);
        if (found == last.end() || !found->second.seen) {
            t.state = TimetableTrain::State::waits;
            // It will come by its plan, if that is still ahead.
            if (!s.train.calls.empty() && s.train.calls.front().last_s() >= now) ahead.trains.push_back(s.train);
            told_.push_back(std::move(t));
            continue;
        }
        if (found->second.gone) {
            t.state = TimetableTrain::State::gone;
            told_.push_back(std::move(t));
            continue;
        }
        t.state = TimetableTrain::State::runs;
        const auto* at = found->second.at;
        std::size_t from = s.train.calls.size();
        if (at)
            for (std::size_t i = 0; i < s.train.calls.size(); ++i)
                if (s.train.calls[i].station == in.at(at->station).name) from = i;
        if (from < s.train.calls.size()) {
            const tt::Call& call = s.train.calls[from];
            const auto actual = static_cast<std::int32_t>(start_s_ + static_cast<std::int64_t>(at->tick / tps));
            std::int32_t leaves = actual;
            tt::Call here = call;
            if (at->kind == sg::GraphEvent::Kind::arrived) {
                t.late_min = tt::late_minutes(actual, call.first_s());
                const std::int32_t given = call.arrival_s >= 0 && call.departure_s >= 0 ? call.departure_s - call.arrival_s : 0;
                const std::int32_t dwell = call.min_dwell_s > 0 ? call.min_dwell_s : std::min(given, 60);
                leaves = call.departure_s < 0 ? -1 : std::max({call.departure_s, actual + dwell, now});
                here.arrival_s = actual;
                here.departure_s = leaves;
                if (here.kind == tt::CallKind::pass) here.kind = tt::CallKind::technical; // it stands where it was to pass
            } else {
                t.late_min = tt::late_minutes(actual, call.last_s());
                here.departure_s = actual;
                if (here.kind != tt::CallKind::pass && here.arrival_s < 0) here.arrival_s = -1;
            }
            tt::Train running = s.train;
            running.calls.assign(1, here);
            if (leaves >= 0) {
                auto rest = tt::forecast(s.train, from, leaves, model_);
                // A train that stands on the stretch is no earlier than now at its next station.
                if (!rest.empty() && rest.front().first_s() < now) {
                    const std::int32_t more = now - rest.front().first_s();
                    for (auto& c : rest) {
                        if (c.arrival_s >= 0) c.arrival_s += more;
                        if (c.departure_s >= 0) c.departure_s += more;
                    }
                }
                if (at->kind == sg::GraphEvent::Kind::arrived) t.forecast.push_back({at->station, -1, static_cast<std::int32_t>(leaves - start_s_)});
                bool alarmed = false;
                for (const auto& c : rest) {
                    const auto station = in.station(c.station);
                    if (station == sg::StationId::none) continue;
                    t.forecast.push_back({station, c.stops() && c.arrival_s >= 0 ? static_cast<std::int32_t>(c.arrival_s - start_s_) : -1,
                                          c.departure_s >= 0 ? static_cast<std::int32_t>(c.departure_s - start_s_) : -1});
                    // Much behind its plan at its next stop.
                    const auto* planned = s.train.call_at(c.station);
                    if (alarmed || !c.stops() || !planned || planned->first_s() < 0) continue;
                    alarmed = true;
                    const int late = tt::late_minutes(c.first_s(), planned->first_s());
                    if (late < late_alarm_min) continue;
                    TimetableAlarm alarm;
                    alarm.at_s = c.first_s() - start_s_;
                    alarm.station = station;
                    alarm.text = trf("%s: +%d min", t.number.c_str(), late);
                    alarm.whole = trf("train %s is expected at %s %d min late: at %s by its timetable, at %s by how it runs", t.number.c_str(), c.station.c_str(), late,
                                      tt::clock_text(planned->first_s()).substr(0, 5).c_str(), tt::clock_text(c.first_s()).substr(0, 5).c_str());
                    alarms_.push_back(std::move(alarm));
                }
                running.calls.insert(running.calls.end(), rest.begin(), rest.end());
            }
            if (running.calls.size() > 1) ahead.trains.push_back(std::move(running));
        }
        told_.push_back(std::move(t));
    }
    // Where two of them will meet as they cannot.
    std::size_t shown = 0;
    auto conflicts = tt::conflicts(ahead, model_);
    std::stable_sort(conflicts.begin(), conflicts.end(), [](const tt::Conflict& a, const tt::Conflict& b) { return a.at_s < b.at_s; });
    for (const auto& c : conflicts) {
        if (c.kind != tt::Conflict::Kind::station_track && c.kind != tt::Conflict::Kind::opposing && c.kind != tt::Conflict::Kind::overtaking) continue;
        if (c.at_s < now - 60 || shown >= most_alarms) continue;
        ++shown;
        TimetableAlarm alarm;
        alarm.at_s = c.at_s - start_s_;
        alarm.station = in.station(c.station);
        alarm.text = c.b.empty() ? c.a : c.a + ", " + c.b;
        alarm.whole = std::string(tt::conflict_word(c.kind)) + ": " + c.text;
        alarms_.push_back(std::move(alarm));
    }
}

void TimetableDesk::draw(bool* timetable_open, bool* data_open) {
    if (*timetable_open) {
        ImGui::SetNextWindowPos({60.0f, 90.0f}, ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSize({820.0f, 560.0f}, ImGuiCond_FirstUseEver);
        if (ImGui::Begin(timetable_window_name().c_str(), timetable_open)) {
            if (!line_) {
                ui::wrapped_hint(tr("The line is a server's: its timetable is the server's own, there is none here."));
            } else if (trains_.empty()) {
                ui::wrapped_hint(tr("This session has no train with a timetable: the trains put by hand in «Тренажёр» run with no plan."));
            } else {
                if (!route_.empty()) {
                    ui::wrapped_text(source_.c_str());
                    ImGui::AlignTextToFramePadding();
                    ImGui::TextUnformatted(tr("The session starts at (HH:MM):"));
                    ImGui::SameLine();
                    ImGui::SetNextItemWidth(80.0f);
                    ImGui::InputText("##start", start_text_, sizeof start_text_);
                    const auto start = tt::clock_from(start_text_);
                    ImGui::SameLine();
                    ImGui::BeginDisabled(!start);
                    if (ImGui::Button(tr("Start the session anew from this time")) && start) asked.start_s = *start;
                    ImGui::EndDisabled();
                    if (!file_.empty()) {
                        if (ImGui::Button(tr("Read the timetable's file again and start the session anew"))) asked.reread = true;
                    }
                } else {
                    ui::wrapped_text(tr("The trains of the line's scenario; their times are counted from the line's running times."));
                }
                ImGui::SeparatorText(trf("Forecast alarms: %d", static_cast<int>(alarms_.size())).c_str());
                if (alarms_.empty()) ui::wrapped_hint(tr("No train is five minutes or more behind its timetable, and none will meet another where it cannot."));
                for (const auto& alarm : alarms_) coloured(Tone::error, alarm.whole);
                ImGui::SeparatorText(trf("Trains: %d", static_cast<int>(trains_.size())).c_str());
                if (ImGui::BeginTable("##trains", 5, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
                    ImGui::TableSetupColumn(tr("Train"), ImGuiTableColumnFlags_WidthStretch, 0.7f);
                    ImGui::TableSetupColumn(tr("Kind"), ImGuiTableColumnFlags_WidthStretch, 1.1f);
                    ImGui::TableSetupColumn(tr("From and to, by the plan"), ImGuiTableColumnFlags_WidthStretch, 3.2f);
                    ImGui::TableSetupColumn(tr("Length, mass"), ImGuiTableColumnFlags_WidthStretch, 1.2f);
                    ImGui::TableSetupColumn(tr("Now"), ImGuiTableColumnFlags_WidthStretch, 1.6f);
                    ImGui::TableHeadersRow();
                    for (std::size_t i = 0; i < trains_.size(); ++i) {
                        const auto& s = trains_[i];
                        ImGui::TableNextRow();
                        ImGui::TableNextColumn();
                        ImGui::TextUnformatted(s.train.number.c_str());
                        ImGui::TableNextColumn();
                        ui::wrapped_text(kind_name(s.kind));
                        ImGui::TableNextColumn();
                        if (!s.train.calls.empty()) {
                            const auto& a = s.train.calls.front();
                            const auto& b = s.train.calls.back();
                            int stops = 0, technical = 0;
                            for (const auto& c : s.train.calls) {
                                stops += c.stops() ? 1 : 0;
                                technical += c.kind == tt::CallKind::technical ? 1 : 0;
                            }
                            ui::wrapped_text(trf("%s %s — %s %s; stops: %d, technical among them: %d", a.station.c_str(), tt::clock_text(a.last_s()).substr(0, 5).c_str(),
                                                 b.station.c_str(), tt::clock_text(b.first_s()).substr(0, 5).c_str(), stops, technical)
                                                 .c_str());
                        }
                        ImGui::TableNextColumn();
                        ui::wrapped_text((s.mass_t > 0 ? trf("%d m, %d t", s.length_m, s.mass_t) : trf("%d m", s.length_m)).c_str());
                        ImGui::TableNextColumn();
                        const TimetableTrain* told = i < told_.size() && told_[i].number == s.train.number ? &told_[i] : nullptr;
                        if (!told || told->state == TimetableTrain::State::waits) {
                            coloured(Tone::neutral, tr("not on the line yet"));
                        } else if (told->state == TimetableTrain::State::gone) {
                            coloured(Tone::neutral, tr("has left the line"));
                        } else if (told->late_min > 0) {
                            coloured(told->late_min >= late_alarm_min ? Tone::error : Tone::warn, trf("%d min late", told->late_min));
                        } else if (told->late_min < 0) {
                            coloured(Tone::info, trf("%d min early", -told->late_min));
                        } else {
                            coloured(Tone::ok, tr("on time"));
                        }
                    }
                    ImGui::EndTable();
                }
                if (!route_.empty()) {
                    if (ImGui::CollapsingHeader(trf("Conflicts of the plan itself: %d", static_cast<int>(plan_conflicts_.size())).c_str())) {
                        if (plan_conflicts_.empty()) ui::wrapped_hint(tr("The timetable's threads do not conflict."));
                        for (const auto& c : plan_conflicts_) ui::wrapped_text((std::string(tt::conflict_word(c.kind)) + ": " + c.text).c_str());
                    }
                    std::size_t remarks = 0;
                    for (const auto& issue : checks_) remarks += issue.kind == tt::Issue::Kind::station_unserved ? 0 : 1;
                    if (ImGui::CollapsingHeader(trf("Remarks to the timetable's file: %d", static_cast<int>(remarks + notes_.size())).c_str())) {
                        for (const auto& issue : checks_)
                            if (issue.kind != tt::Issue::Kind::station_unserved) coloured(issue.error ? Tone::error : Tone::normal, issue.text);
                        for (const auto& note : notes_) ui::wrapped_text(note.c_str());
                    }
                }
            }
        }
        ImGui::End();
    }
    if (*data_open) {
        ImGui::SetNextWindowPos({900.0f, 90.0f}, ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSize({760.0f, 560.0f}, ImGuiCond_FirstUseEver);
        if (ImGui::Begin(route_data_window_name().c_str(), data_open)) {
            if (!line_) {
                ui::wrapped_hint(tr("The line is a server's: what its data lacks is told by the server."));
            } else {
                ui::wrapped_text(tr("What the line's data lacks for the timetable, the trains' speeds and the grades. A serious lack is one the trains cannot run "
                                    "right with; the rest are remarks."));
                if (!profile_note_.empty()) ui::wrapped_text(profile_note_.c_str());
                if (issues_.empty()) {
                    coloured(Tone::ok, tr("Nothing is missing."));
                } else if (ImGui::BeginTable("##issues", 3, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
                    ImGui::TableSetupColumn(tr("Part"), ImGuiTableColumnFlags_WidthStretch, 1.0f);
                    ImGui::TableSetupColumn(tr("Where"), ImGuiTableColumnFlags_WidthStretch, 1.8f);
                    ImGui::TableSetupColumn(tr("What is missing"), ImGuiTableColumnFlags_WidthStretch, 5.0f);
                    ImGui::TableHeadersRow();
                    for (const auto& issue : issues_) {
                        ImGui::TableNextRow();
                        ImGui::TableNextColumn();
                        coloured(issue.serious ? Tone::error : Tone::normal, issue.serious ? std::string(sim::area_word(issue.area)) + tr(" (serious)") : sim::area_word(issue.area));
                        ImGui::TableNextColumn();
                        ui::wrapped_text(issue.where.empty() ? tr("the whole line") : issue.where.c_str());
                        ImGui::TableNextColumn();
                        ui::wrapped_text(issue.text.c_str());
                    }
                    ImGui::EndTable();
                }
            }
        }
        ImGui::End();
    }
}

} // namespace openrts::dispatch
