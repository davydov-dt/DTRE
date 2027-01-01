// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "activity_view.hpp"

#include <algorithm>
#include <iomanip>
#include <sstream>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iostream>

#ifdef OPENRTS_HAS_IMGUI
#include <imgui.h>
#include <openrts/ui/game_view.hpp>
#endif

#include <openrts/formats/signal_config.hpp>

#include "hud_style.hpp"
#include "ui_text.hpp"

namespace openrts::viewer {
namespace {

constexpr float hint_seconds = 12.0f;
constexpr float notice_seconds = 6.0f;
// RTS's Suspend without a time, till ActivateEvent (0x5C9DB4): eleven days.
constexpr double forever = 1.0e6;

[[nodiscard]] std::string clock_text(const double time_of_day) {
    const auto minutes = static_cast<long>(std::floor(time_of_day / 60.0));
    char text[16];
    std::snprintf(text, sizeof text, "%02ld:%02ld", (minutes / 60) % 24, minutes % 60);
    return text;
}

[[nodiscard]] std::string lower(std::string text) {
    for (auto& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}

[[nodiscard]] bool truthy(const std::string& value) { return !value.empty() && value != "0"; }

[[nodiscard]] double number(const formats::ActivityNode* node, const std::size_t index, const double fallback = 0.0) {
    if (!node || index >= node->values.size()) return fallback;
    char* end = nullptr;
    const double value = std::strtod(node->values[index].c_str(), &end);
    return end == node->values[index].c_str() ? fallback : value;
}

[[nodiscard]] std::optional<formats::ActivityPoint> point(const formats::ActivityNode* node) {
    if (!node || node->values.size() < 5) return std::nullopt;
    return formats::ActivityPoint{.tile_x = static_cast<std::int32_t>(number(node, 0)),
                                  .tile_z = static_cast<std::int32_t>(number(node, 1)),
                                  .x = number(node, 2),
                                  .y = number(node, 3),
                                  .z = number(node, 4)};
}

[[nodiscard]] bool has_condition(const formats::ActivityEvent& event, const std::string_view name) {
    return std::any_of(event.conditions.begin(), event.conditions.end(),
                       [&](const formats::ActivityNode& condition) { return condition.name == name; });
}

// A TrainID ( s t ) child: negative numbers (any / the event's own) and
// none mean `own`.
[[nodiscard]] ActivityTrainId train_in(const formats::ActivityNode& node, const ActivityTrainId own) {
    const auto* id = node.child("trainid");
    if (!id || id->values.size() < 2 || number(id, 0) < 0.0 || number(id, 1) < 0.0) return own;
    return {static_cast<std::uint32_t>(number(id, 0)), static_cast<std::uint32_t>(number(id, 1))};
}

// ActivateByTimer's time, s: Time ( 30.0 ) inside, as all of RTS's
// installed activities write it; a bare ( 30.0 ) works too.
[[nodiscard]] double timer_of(const formats::ActivityEvent& event) {
    for (const auto& c : event.conditions) {
        if (c.name != "activatebytimer") continue;
        const auto* time = c.child("time");
        return number(time ? time : &c, 0);
    }
    return 0.0;
}

// ReachLocation's car as the world takes it (RTS 0x5068C8): the first one
// when nothing is written, the first and the last for a word it does not know.
[[nodiscard]] std::string reach_of(const formats::ActivityNode& c) {
    const auto* with = c.child("reachwith");
    if (!with) with = c.child("reach");
    if (!with || with->values.empty()) return "WAGON_FRONT";
    const auto key = lower(with->values.front());
    if (key == "player_position" || key == "player") return "PLAYER";
    if (key == "wagon_num") return "WAGON_NUM " + std::to_string(static_cast<int>(number(with, 1)));
    if (key == "wagon_any" || key == "wagon_front" || key == "wagon_back" || key == "wagon_player") return with->values.front();
    return "WAGON_ALL";
}

// A WagonID (ssss-tttt-nnnn): the service and train the car started in, its UiD.
[[nodiscard]] std::optional<ActivityCarRef> wagon_id(const std::string& text) {
    char* end = nullptr;
    const auto s = std::strtoul(text.c_str(), &end, 10);
    if (!end || *end != '-') return std::nullopt;
    const auto t = std::strtoul(end + 1, &end, 10);
    if (!end || *end != '-') return std::nullopt;
    const auto n = std::strtoul(end + 1, &end, 10);
    return ActivityCarRef{.train = {static_cast<std::uint32_t>(s), static_cast<std::uint32_t>(t)},
                          .number = static_cast<std::int32_t>(n),
                          .by_id = true};
}

// A message's buttons (MB_OK, MB_OKCANCEL, MB_YESNO, MB_YESNOCANCEL).
[[nodiscard]] std::vector<std::string> buttons_of(const std::string& written) {
    const auto key = lower(written);
    if (key == "mb_okcancel") return {"ID_OK", "ID_CANCEL"};
    if (key == "mb_yesno") return {"ID_YES", "ID_NO"};
    if (key == "mb_yesnocancel") return {"ID_YES", "ID_NO", "ID_CANCEL"};
    return {"ID_OK"};
}

[[nodiscard]] const char* button_label(const std::string& id) {
    if (id == "ID_CANCEL") return tr("Cancel");
    if (id == "ID_YES") return tr("Yes");
    if (id == "ID_NO") return tr("No");
    return tr("OK");
}

} // namespace

ActivityView::ActivityView(std::shared_ptr<const formats::Activity> activity) : activity_(std::move(activity)) {
    const auto add = [&](const std::uint32_t service, const formats::ActivityEvent& event) {
        events_.push_back({.service = service, .event = &event, .enabled = event.enabled, .level = event.activation_level, .left = timer_of(event)});
    };
    for (const auto& event : activity_->global_events) add(global_events, event);
    for (const auto& service : activity_->services)
        for (const auto& event : service.events) add(service.id, event);
}

ActivityTrainId ActivityView::train_of(const std::uint32_t service) const {
    if (service == global_events || player_.service == service) return player_;
    const auto first = trains_.lower_bound({service, 0});
    if (first != trains_.end() && first->service == service) return *first;
    const auto* s = activity_->service(service);
    return {service, s && !s->trains.empty() ? s->trains.front().id : 1u};
}

std::vector<ActivityTrainId> ActivityView::trains_of(const std::uint32_t service) const {
    if (service == global_events) return {player_};
    std::vector<ActivityTrainId> out;
    for (auto it = trains_.lower_bound({service, 0}); it != trains_.end() && it->service == service; ++it) out.push_back(*it);
    return out;
}

bool ActivityView::in_play(const std::uint32_t service) const { return !trains_of(service).empty(); }

std::uint32_t ActivityView::service_in(const double written, const std::uint32_t own) const {
    if (written < -1.5) return own;           // -2: the current service
    if (written < -0.5) return global_events; // -1: the global events
    return static_cast<std::uint32_t>(written);
}

// RTS looks at every service's events when a menu's item is picked, a message
// closed or the scenario starts (0x5C9C08: OnMenuSelect, OnCloseMessageBox,
// ActivityStarts) and by the clock (0x5CC91C: ActivateOnTime,
// ActivateByTimer), whether the service has a train or not: scenarios keep
// their reports in services of their own (testers 2026-12-27: a night shift,
// its first report's answer). The rest are asked of a train by the service
// it has now (0x5C8C50).

ActivityView::ItemState ActivityView::item_state(const std::int32_t menu, const formats::ActivityMenuItem& item) const {
    const auto found = items_.find({menu, item.id});
    return found == items_.end() ? ItemState{.visible = item.visible, .enabled = item.enabled} : found->second;
}

std::optional<std::pair<bool, bool>> ActivityView::menu_item(const std::int32_t menu, const std::int32_t item) const {
    const auto* found = activity_->menu(menu);
    if (!found) return std::nullopt;
    for (const auto& one : found->items) {
        if (one.id != item) continue;
        const auto state = item_state(menu, one);
        return std::pair{state.visible, state.enabled};
    }
    return std::nullopt;
}

std::vector<ActivityView::Waiting> ActivityView::waiting() const {
    std::vector<Waiting> out;
    for (const auto& script : scripts_)
        if (script.next < script.event->outcomes.size())
            out.push_back({.service = shown(script.service), .event = script.event, .suspended = script.wait, .in_play = in_play(script.service)});
    for (const auto& state : events_)
        if (ready(state) && !state.event->conditions.empty())
            out.push_back({.service = shown(state.service), .event = state.event, .suspended = 0.0, .in_play = in_play(state.service)});
    return out;
}

// RTS 0x5C9DB4: a run of an event is one - fired again while it is in a
// Suspend it goes on from there; the outcomes run at once, inside whatever
// fired it.
void ActivityView::fire(EventState& state, const ActivityTrainId train, ActivityWorld& world) {
    if (!state.event->permanent) state.completed = true;
    auto script = std::find_if(scripts_.begin(), scripts_.end(), [&](const Script& s) { return s.event == state.event && s.service == state.service; });
    if (script != scripts_.end()) {
        if (script->running) return; // from its own outcomes
        script->wait = 0.0;
    } else {
        fired_.insert(state.event);
        std::cout << trf("activity: event %u/%u at %s", shown(state.service), state.event->id, clock_text(now_).c_str()) << std::endl;
        script = scripts_.insert(scripts_.end(), {.event = state.event, .service = state.service, .train = train, .next = 0, .wait = 0.0});
    }
    run(script, world);
}

void ActivityView::run(const ScriptAt script, ActivityWorld& world) {
    script->running = true;
    const auto& outcomes = script->event->outcomes;
    while (script->next < outcomes.size()) {
        const auto& outcome = outcomes[script->next++];
        if (!run_outcome(*script, outcome, world)) {
            script->running = false;
            return;
        }
    }
    scripts_.erase(script);
}

// RTS 0x5CC91C, once a pass before the trains move: the clock, the timers
// (they count only while their event is enabled and keep what is left when
// it is not) and the pauses. A time that comes at a level of 0 turns its
// event off.
void ActivityView::count_down(const double step, ActivityWorld& world) {
    for (auto& state : events_) {
        if (state.enabled && !state.completed) {
            bool due = false;
            for (const auto& c : state.event->conditions) {
                if (c.name == "activatebytimer") {
                    state.left -= step;
                    due = due || state.left <= 0.0;
                } else if (c.name == "activateontime") {
                    const auto* time = c.child("time");
                    const auto* holder = time ? time : &c;
                    const auto at = formats::parse_activity_time(holder->values.empty() ? std::string_view{} : std::string_view(holder->values.front()));
                    due = due || (at && now_ >= *at && state.left >= 0.0);
                }
            }
            if (due && state.level > 0) {
                fire(state, in_play(state.service) ? train_of(state.service) : ActivityTrainId{}, world);
                if (state.event->permanent) {
                    // A timer begins again; the time of day has come once.
                    const double again = std::trunc(timer_of(*state.event));
                    state.left = again > 0.0 || has_condition(*state.event, "activatebytimer") ? (std::max)(again, 0.0) : -1.0;
                }
            } else if (due) {
                state.enabled = false;
            }
        }
        const auto paused = std::find_if(scripts_.begin(), scripts_.end(), [&](const Script& s) { return s.event == state.event && s.service == state.service; });
        if (paused == scripts_.end() || paused->running) continue;
        paused->wait -= step;
        if (paused->wait <= 0.0) run(paused, world);
    }
}

void ActivityView::start_train(const ActivityTrainId train, ActivityWorld& world) {
    trains_.insert(train);
    for (auto& state : events_) {
        if (state.service == train.service && ready(state) && has_condition(*state.event, "onstart")) fire(state, train, world);
    }
}

// activity.pdf 11, RTS 0x5C9DB4: asked at every SetActivationLevel and
// IncreaseActivationLevel, whether the level is another or not, at 0 too
// (the exams' failures: SetActivationLevel ( -1 n 1 )).
void ActivityView::check_level(EventState& state, ActivityWorld& world) {
    if (!state.enabled || state.completed) return;
    for (const auto& c : state.event->conditions) {
        if (c.name != "onactivationlevel") continue;
        const auto* above = c.child("whenabove");
        const auto* below = c.child("whenbelow");
        if ((above && state.level > number(above, 0)) || (below && state.level < number(below, 0))) {
            fire(state, in_play(state.service) ? train_of(state.service) : ActivityTrainId{}, world);
            return;
        }
    }
}

void ActivityView::start(const double time_of_day, ActivityWorld& world) {
    if (started_) return;
    started_ = true;
    now_ = time_of_day;
    if (const auto* player = activity_->player_service()) {
        player_ = activity_->player_train ? ActivityTrainId{activity_->player_train->service, activity_->player_train->train}
                                          : train_of(player->id);
        if (player_.service != player->id) player_ = train_of(player->id);
        trains_.insert(player_);
    }
    // The menu marked MainActivityMenu ( 1 ) is the report menu from the
    // start, before any SetMainMenu (testers 2026-11-21: Novokuznetsk's
    // "Смена на Грузовом (Вторая Часть)" has its first report, the brake
    // test at Томусинская, only there; F8 said there was nothing to report).
    for (const auto& menu : activity_->menus) {
        if (!menu.main) continue;
        main_menu_ = menu.id;
        std::cout << trf("activity: menu %d (MainActivityMenu)", main_menu_) << std::endl;
        break;
    }
    for (auto& state : events_) {
        if (ready(state) && has_condition(*state.event, "activitystarts"))
            fire(state, in_play(state.service) ? train_of(state.service) : ActivityTrainId{}, world);
    }
    if (!(player_ == ActivityTrainId{})) start_train(player_, world);
    std::cout << trf("activity: started at %s, the player's train %u %u, %zu events", clock_text(time_of_day).c_str(), player_.service,
                     player_.train, events_.size())
              << std::endl;
}

namespace {

[[nodiscard]] std::string escape_line(const std::string& text) {
    std::string out;
    for (const char c : text) {
        if (c == '\\') out += "\\\\";
        else if (c == '\n') out += "\\n";
        else if (c == '\t') out += "\\t";
        else if (c != '\r') out += c;
    }
    return out;
}

[[nodiscard]] std::string unescape_line(const std::string& text) {
    std::string out;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\\' && i + 1 < text.size()) {
            const char n = text[++i];
            out += n == 'n' ? '\n' : n == 't' ? '\t' : n;
        } else {
            out += text[i];
        }
    }
    return out;
}

[[nodiscard]] std::vector<std::string> split_tabs(const std::string& value) {
    std::vector<std::string> fields;
    std::size_t start = 0;
    for (;;) {
        const auto tab = value.find('\t', start);
        fields.push_back(value.substr(start, tab == std::string::npos ? std::string::npos : tab - start));
        if (tab == std::string::npos) break;
        start = tab + 1;
    }
    return fields;
}

} // namespace

std::string ActivityView::save() const {
    std::ostringstream out;
    out << std::setprecision(17);
    out << "now=" << now_ << "\noutcome=" << static_cast<int>(outcome_) << "\nmain_menu=" << main_menu_ << "\nplayer=" << player_.service
        << ' ' << player_.train << '\n';
    for (std::size_t i = 0; i < events_.size(); ++i) {
        const auto& e = events_[i];
        // The fourth: when its timer began, as it was kept before 2026-12-31
        // (what is left of it is the last).
        out << "event=" << i << ' ' << (e.enabled ? 1 : 0) << ' ' << e.level << ' ' << now_ - (timer_of(*e.event) - e.left) << ' '
            << (e.held ? 1 : 0) << " 0 " << (e.completed ? 1 : 0) << ' ' << e.left << '\n';
        for (const auto& [where, value] : e.last) {
            out << "last=" << i << ' ' << (std::get<0>(where) ? 1 : 0) << ' ' << std::get<1>(where) << ' ' << std::get<2>(where) << ' '
                << std::get<3>(where) << ' ' << std::get<4>(where) << ' ' << value << '\n';
        }
    }
    for (const auto& script : scripts_) {
        std::size_t index = events_.size();
        for (std::size_t i = 0; i < events_.size(); ++i)
            if (events_[i].event == script.event && events_[i].service == script.service) index = i;
        if (index == events_.size()) continue;
        out << "script=" << index << ' ' << shown(script.service) << ' ' << script.train.service << ' ' << script.train.train << ' ' << script.next
            << ' ' << script.wait << '\n';
    }
    for (const auto& train : trains_) out << "train=" << train.service << ' ' << train.train << '\n';
    for (const auto& [item, state] : items_)
        out << "menuitem=" << item.first << ' ' << item.second << ' ' << (state.visible ? 1 : 0) << ' ' << (state.enabled ? 1 : 0) << '\n';
    for (const auto& [train, set] : tracked_) {
        out << "tracked=" << train.service << ' ' << train.train << ' ' << (set.cars ? 1 : 0);
        if (set.cars)
            for (const auto& car : *set.cars) out << ' ' << car.train.service << ' ' << car.train.train << ' ' << car.number << ' ' << (car.by_id ? 1 : 0);
        out << '\n';
    }
    for (const auto& entry : journal_) out << "journal=" << entry.time << '\t' << escape_line(entry.title) << '\t' << escape_line(entry.text) << '\n';
    for (const auto& window : windows_) {
        std::string buttons;
        for (const auto& b : window.buttons) buttons += (buttons.empty() ? "" : ",") + b;
        out << "window=" << window.id << ' ' << (window.modal ? 1 : 0) << ' ' << window.expires << '\t' << window.entry.time << '\t'
            << escape_line(window.entry.title) << '\t' << escape_line(window.entry.text) << '\t' << buttons << '\t' << window.colour << '\n';
    }
    return out.str();
}

void ActivityView::load(const std::string& text) {
    started_ = true;
    scripts_.clear();
    trains_.clear();
    std::vector<std::uint32_t> services; // a save from before 2026-12-31: the services in play, not the trains
    items_.clear();
    tracked_.clear();
    journal_.clear();
    windows_.clear();
    std::istringstream input(text);
    for (std::string line; std::getline(input, line);) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const auto equals = line.find('=');
        if (equals == std::string::npos) continue;
        const auto key = line.substr(0, equals);
        const auto value = line.substr(equals + 1);
        std::istringstream fields(value);
        if (key == "now") {
            fields >> now_;
        } else if (key == "outcome") {
            int outcome = 0;
            if (fields >> outcome) outcome_ = static_cast<Outcome>(std::clamp(outcome, 0, 2));
        } else if (key == "main_menu") {
            fields >> main_menu_;
        } else if (key == "player") {
            fields >> player_.service >> player_.train;
        } else if (key == "event") {
            std::size_t i{};
            int enabled = 1, held = 0, changed = 0, completed = 0;
            std::int32_t level = 1;
            double began = 0.0, left = 0.0;
            if (fields >> i >> enabled >> level >> began >> held >> changed && i < events_.size()) {
                auto& e = events_[i];
                e.enabled = enabled != 0;
                e.level = level;
                e.held = held != 0;
                // A Permanent time of day that had come was kept as one held (count_down).
                e.left = has_condition(*e.event, "activatebytimer") ? timer_of(*e.event) - (now_ - began) : e.event->permanent && e.held ? -1.0 : 0.0;
                e.completed = false;
                if (fields >> completed >> left) {
                    e.completed = completed != 0;
                    e.left = left;
                }
                e.last.clear();
            }
        } else if (key == "last") {
            std::size_t i{}, relation{};
            int by_id = 0;
            std::uint32_t service{}, train{};
            std::int32_t number{};
            double last = 0.0;
            if (fields >> i >> by_id >> service >> train >> number >> relation >> last && i < events_.size())
                events_[i].last[{by_id != 0, service, train, number, relation}] = last;
        } else if (key == "script") {
            std::size_t i{};
            Script script;
            if (fields >> i >> script.service >> script.train.service >> script.train.train >> script.next && i < events_.size()) {
                // An endless pause was once written "inf", which does not read back.
                if (!(fields >> script.wait)) script.wait = forever;
                auto& e = events_[i];
                script.event = e.event;
                script.service = e.service;
                scripts_.push_back(script);
                // Before 2026-12-31 an event that had fired was kept as one not enabled.
                if (!e.enabled && !e.completed) e.enabled = e.completed = true;
            }
        } else if (key == "train") {
            ActivityTrainId train;
            if (fields >> train.service >> train.train) trains_.insert(train);
        } else if (key == "service") {
            std::uint32_t service{};
            if (fields >> service) services.push_back(service);
        } else if (key == "menuitem") {
            std::pair<std::int32_t, std::int32_t> item;
            int visible = 1, enabled = 1;
            if (fields >> item.first >> item.second >> visible >> enabled) items_[item] = {.visible = visible != 0, .enabled = enabled != 0};
        } else if (key == "tracked") {
            ActivityTrainId train;
            int has_cars = 0;
            if (!(fields >> train.service >> train.train >> has_cars)) continue;
            CarSet set;
            if (has_cars) {
                set.cars.emplace();
                ActivityCarRef car;
                int by_id = 0;
                while (fields >> car.train.service >> car.train.train >> car.number >> by_id) {
                    car.by_id = by_id != 0;
                    set.cars->push_back(car);
                }
            }
            tracked_[train] = std::move(set);
        } else if (key == "journal") {
            const auto parts = split_tabs(value);
            if (parts.size() < 3) continue;
            journal_.push_back({.time = std::atof(parts[0].c_str()), .title = unescape_line(parts[1]), .text = unescape_line(parts[2])});
        } else if (key == "window") {
            const auto parts = split_tabs(value);
            if (parts.size() < 5) continue;
            Window window;
            std::istringstream head(parts[0]);
            int modal = 0;
            head >> window.id >> modal >> window.expires;
            window.modal = modal != 0;
            window.entry = {.time = std::atof(parts[1].c_str()), .title = unescape_line(parts[2]), .text = unescape_line(parts[3])};
            if (parts.size() > 5) window.colour = static_cast<std::uint32_t>(std::strtoul(parts[5].c_str(), nullptr, 10));
            std::size_t start = 0;
            while (start <= parts[4].size() && !parts[4].empty()) {
                const auto comma = parts[4].find(',', start);
                window.buttons.push_back(parts[4].substr(start, comma == std::string::npos ? std::string::npos : comma - start));
                if (comma == std::string::npos) break;
                start = comma + 1;
            }
            windows_.push_back(std::move(window));
        }
    }
    if (trains_.empty())
        for (const auto service : services) trains_.insert(train_of(service));
    std::set<std::uint32_t> in_play_now;
    for (const auto& train : trains_) in_play_now.insert(train.service);
    std::cout << trf("activity: put back at %s, %zu scripts waiting, %zu services in play", clock_text(now_).c_str(), scripts_.size(),
                     in_play_now.size())
              << std::endl;
}

void ActivityView::choose(const std::int32_t menu, const std::int32_t item) {
    choices_.emplace_back(menu, item);
    menu_open_ = false;
    shown_menu_ = -1;
}

bool ActivityView::holds() const { return !windows_.empty() && windows_.front().modal; }

void ActivityView::close_message(const std::string_view button) {
    if (windows_.empty()) return;
    closed_.emplace_back(windows_.front().id, std::string(button));
    windows_.erase(windows_.begin());
}

void ActivityView::update(const float elapsed, const double time_of_day, ActivityWorld& world, const std::optional<float> game) {
    if (!started_) return;
    now_ = time_of_day;
    hint_left_ = (std::max)(hint_left_ - elapsed, 0.0f);
    notice_left_ = (std::max)(notice_left_ - elapsed, 0.0f);
    if (!windows_.empty() && windows_.front().expires > 0.0f) {
        windows_.front().expires -= elapsed;
        if (windows_.front().expires <= 0.0f) close_message("ID_OK");
    }
    if (const auto now = world.player_train(); now && !(*now == player_)) {
        player_ = *now;
        std::cout << trf("activity: the player's train is %u %u now", player_.service, player_.train) << std::endl;
    }
    // The messages closed (OnCloseMessageBox) and the menu items picked
    // (OnMenuSelect), at once, whatever else is open (RTS 0x5C9C08).
    const auto asked_of = [&](const EventState& state) { return in_play(state.service) ? train_of(state.service) : ActivityTrainId{}; };
    for (const auto& [id, button] : std::exchange(closed_, {})) {
        for (auto& state : events_) {
            if (!ready(state)) continue;
            for (const auto& condition : state.event->conditions) {
                if (condition.name != "onclosemessagebox") continue;
                const auto want = condition.text("buttonid");
                if (static_cast<std::int32_t>(number(condition.child("msgid"), 0, -2)) == id && (want.empty() || lower(want) == lower(button))) {
                    fire(state, asked_of(state), world);
                    break;
                }
            }
        }
    }
    for (const auto& [menu, item] : std::exchange(choices_, {})) {
        for (auto& state : events_) {
            if (!ready(state)) continue;
            for (const auto& condition : state.event->conditions) {
                if (condition.name != "onmenuselect") continue;
                const auto want_menu = static_cast<std::int32_t>(number(condition.child("menuid"), 0, -1));
                const auto want_item = static_cast<std::int32_t>(number(condition.child("menuitemid"), 0, -1));
                if ((want_menu < 0 || want_menu == menu) && (want_item < 0 || want_item == item)) { // -1: any
                    fire(state, asked_of(state), world);
                    break;
                }
            }
        }
    }
    // A modal message holds the scenario as it holds the game.
    if (holds()) return;
    count_down(game.value_or(elapsed), world);
    // Trains that came onto the track since the last update: their
    // services' events are in play, OnStart fires.
    for (const auto started : world.take_started()) {
        if (const auto* service = activity_->service(started.service); service && service->type == formats::ActivityServiceType::traffic)
            std::cout << trf("activity: traffic train %u %u started at %s", started.service, started.train, clock_text(now_).c_str()) << std::endl;
        start_train(started, world);
    }
    const auto couplings = world.take_couplings();
    uncouplings_ = world.take_uncouplings();
    for (const auto& u : uncouplings_) {
        std::cout << trf("activity: train %u %u uncoupled: %zu + %zu cars", u.train.service, u.train.train, u.head, u.tail) << std::endl;
        if (u.cut_id) start_train(*u.cut_id, world); // it has its own service from now on (RTS 0x5064AC)
    }
    for (const auto failure : world.take_failures()) {
        const auto& a = *activity_;
        if (failure == ActivityFailure::red_signal && a.fail_on_passing_red_signal.value_or(false))
            finish(Outcome::failed, tr("A signal at danger was passed."));
        else if (failure == ActivityFailure::stop_signal && a.fail_on_passing_stop_signal.value_or(false))
            finish(Outcome::failed, tr("A stop signal was passed."));
        else if (failure == ActivityFailure::forced_junction && a.fail_on_forcing_junction.value_or(false))
            finish(Outcome::failed, tr("A junction set against the train was forced."));
        else if (failure == ActivityFailure::coupling_break && a.fail_on_coupling_break.value_or(false))
            finish(Outcome::failed, tr("A coupling broke."));
        else if (failure == ActivityFailure::derailed && a.fail_on_derail.value_or(false))
            finish(Outcome::failed, tr("The train derailed."));
    }
    // A train's events are its service's as the pass begins: one of them may
    // give it another service, the rest are asked all the same (RTS 0x5C8C50).
    const auto began = trains_;
    renamed_.clear();
    for (auto& state : events_) {
        if (!ready(state)) continue;
        std::vector<ActivityTrainId> trains;
        if (state.service == global_events) trains.push_back(player_);
        else
            for (auto it = began.lower_bound({state.service, 0}); it != began.end() && it->service == state.service; ++it) trains.push_back(*it);
        for (const auto& [from, to] : renamed_)
            for (auto& train : trains)
                if (state.service != global_events && train == from) train = to;
        // A car's state is asked of every service's events (RTS 0x5CEE78).
        if (trains.empty() && has_condition(*state.event, "wagonstate")) trains.push_back({});
        const auto by = std::find_if(trains.begin(), trains.end(), [&](const ActivityTrainId own) { return holds_now(state, own, world, couplings, false); });
        const bool now = by != trains.end();
        const bool was = std::exchange(state.held, now);
        // Permanent: again each time it comes true, not every frame it holds.
        if (now && (!state.event->permanent || !was)) fire(state, *by, world);
    }
    uncouplings_.clear();
    // The trains coupled to others or taken off the track are out of play.
    std::erase_if(trains_, [&](const ActivityTrainId train) { return !(train == player_) && !world.has_train(train); });
}

std::optional<bool> ActivityView::wagon_state(EventState& state, const formats::ActivityNode& c, const ActivityTrainId own,
                                              ActivityWorld& world, const bool check_once) {
    // Looked at while its train's state is tracked (StartWagonStateTracking),
    // or once (CheckWagonState); the dynamic relations only while tracked.
    const auto train = train_in(c, own);
    if (!check_once && !tracked_.contains(train)) return false;
    // activity.pdf 27: with WagonID or WagonNum the relations are checked
    // for that car only, else for each car looked at (the tracking's or the
    // check's WagonRange / WagonList, else every car): the event comes when
    // one car meets them (all of them, or one with Any).
    std::vector<ActivityCarRef> cars;
    if (const auto id = c.text("wagonid"); !id.empty()) {
        if (auto parsed = wagon_id(id)) cars.push_back(*parsed);
    } else if (const auto* num = c.child("wagonnum")) {
        cars.push_back({.train = train, .number = static_cast<std::int32_t>(number(num, 0, 0))});
    } else {
        cars = cars_of(train, check_once, world);
    }
    const bool any = c.child("any") != nullptr;
    bool met = false;
    for (const auto& car : cars) {
        bool tested = false, result = !any, unknown = false;
        for (std::size_t k = 0; k < c.children.size(); ++k) {
            const auto& test = c.children[k];
            const auto& op = test.name;
            const bool dynamic = op == "incpast" || op == "decpast" || op == "setto" || op == "setnotto";
            const bool fixed = op == "equal" || op == "notequal" || op == "above" || op == "aboveorequal" || op == "below" || op == "beloworequal";
            if (!dynamic && !fixed) continue;
            if (test.values.size() < 5) continue;
            const auto value = world.car_value(car, test.values[0], test.values[1], static_cast<int>(number(&test, 2)), static_cast<int>(number(&test, 3)));
            if (!value) {
                if (not_run_.insert("WagonState " + test.values[1]).second)
                    std::cout << trf("activity: WagonState %s not known here", test.values[1].c_str()) << std::endl;
                // Unknown: never met (Any looks at the others).
                unknown = true;
                continue;
            }
            const double want = number(&test, 4);
            bool ok = false;
            if (dynamic) {
                auto& last = state.last;
                const auto key = std::make_tuple(car.by_id, car.train.service, car.train.train, car.number, k);
                const auto before = last.find(key);
                const bool first = before == last.end();
                const double was = first ? *value : before->second;
                last[key] = *value;
                if (check_once || first) {
                    ok = false;
                } else if (op == "incpast") {
                    ok = was < want && *value >= want;
                } else if (op == "decpast") {
                    ok = was > want && *value <= want;
                } else if (op == "setto") {
                    ok = std::abs(was - want) >= 1e-3 && std::abs(*value - want) < 1e-3;
                } else {
                    ok = std::abs(was - want) < 1e-3 && std::abs(*value - want) >= 1e-3;
                }
            } else {
                ok = op == "equal"          ? std::abs(*value - want) < 1e-3
                   : op == "notequal"       ? std::abs(*value - want) >= 1e-3
                   : op == "above"          ? *value > want
                   : op == "aboveorequal"   ? *value >= want
                   : op == "below"          ? *value < want
                                            : *value <= want;
            }
            tested = true;
            result = any ? (result || ok) : (result && ok);
        }
        // Every car is looked at: the dynamic relations keep each car's last value.
        if (tested && result && (any || !unknown)) met = true;
    }
    return met;
}

ActivityView::CarSet ActivityView::car_set(const formats::ActivityNode& node, const ActivityTrainId train) {
    CarSet set;
    if (const auto* range = node.child("wagonrange"); range && range->values.size() >= 2) {
        std::vector<ActivityCarRef> cars;
        const auto a = static_cast<std::int32_t>(number(range, 0)), b = static_cast<std::int32_t>(number(range, 1));
        for (auto n = (std::min)(a, b); n <= (std::max)(a, b); ++n) cars.push_back({.train = train, .number = n});
        set.cars = std::move(cars);
    } else if (const auto* list = node.child("wagonlist")) {
        std::vector<ActivityCarRef> cars;
        for (const auto& wagon : list->children)
            if (wagon.name == "wagon" || wagon.name == "wagonid")
                if (!wagon.values.empty())
                    if (auto id = wagon_id(wagon.values.front())) cars.push_back(*id);
        set.cars = std::move(cars);
    }
    return set;
}

std::vector<ActivityCarRef> ActivityView::cars_of(const ActivityTrainId train, const bool check_once, ActivityWorld& world) const {
    const CarSet* set = check_once ? checking_ : nullptr;
    if (!check_once)
        if (const auto tracked = tracked_.find(train); tracked != tracked_.end()) set = &tracked->second;
    if (set && set->cars) return *set->cars;
    std::vector<ActivityCarRef> cars;
    const auto count = world.car_count(train); // 0: the train is not in play
    for (std::size_t n = 0; n < count; ++n) cars.push_back({.train = train, .number = static_cast<std::int32_t>(n)});
    return cars;
}

bool ActivityView::holds_now(EventState& state, const ActivityTrainId own, ActivityWorld& world,
                             const std::vector<std::pair<ActivityTrainId, ActivityTrainId>>& couplings, const bool check_once) {
    const auto& conditions = state.event->conditions;
    if (conditions.empty()) return false;
    for (const auto& c : conditions) {
        // Fired by their moments, not polled.
        if (c.name == "activitystarts" || c.name == "onstart" || c.name == "onmenuselect" || c.name == "onclosemessagebox"
            || c.name == "onactivationlevel" || c.name == "activateontime" || c.name == "activatebytimer")
            return false;
        if (c.name == "playerboardstrain") {
            const auto area = lower(c.text("area"));
            if (area == "exterior") {
                not_run_.insert("PlayerBoardsTrain EXTERIOR");
                return false;
            }
            if (!world.in_cab(train_in(c, own))) return false;
        } else if (c.name == "reachlocation") {
            const auto at = point(c.child("location"));
            const auto train = train_in(c, own);
            // activity.pdf 3: ReachWith ( WAGON_ANY ... PLAYER_POSITION ).
            // Without a radius above 0 RTS does not take the place at all
            // (0x5C430C): never.
            const double radius = number(c.child("radius"), 0);
            if (!at || radius <= 0.0 || !world.near(train, *at, radius, reach_of(c))) return false;
            const auto* not_above = c.child("speednotabove");
            const auto* not_below = c.child("speednotbelow");
            if (not_above || not_below) {
                const auto speed = world.car_value({.train = train}, "WAGON", "Velocity", 0, 0);
                if (!speed) return false;
                if (not_above && *speed > number(not_above, 0)) return false;
                if (not_below && *speed < number(not_below, 0)) return false;
            }
        } else if (c.name == "couplecars") {
            const auto* other_id = c.child("conjtrainid");
            if (!other_id || other_id->values.size() < 2) return false;
            // -1: any service, any train of it.
            const double service = number(other_id, 0), id = number(other_id, 1);
            const auto wanted = [&](const ActivityTrainId& t) {
                return (service < 0.0 || t.service == static_cast<std::uint32_t>(service)) && (id < 0.0 || t.train == static_cast<std::uint32_t>(id));
            };
            const auto mine = train_in(c, own);
            const bool met = std::any_of(couplings.begin(), couplings.end(), [&](const auto& pair) {
                return (pair.first == mine && wanted(pair.second)) || (wanted(pair.first) && pair.second == mine);
            });
            if (!met) return false;
        } else if (c.name == "wagonstate") {
            const auto met = wagon_state(state, c, own, world, check_once);
            if (!met || !*met) return false;
        } else if (c.name == "reachvelocity") {
            // activity.pdf 21: SpeedNotAbove, the speed it comes below (0:
            // standing); SpeedNotBelow, the speed it comes above; either
            // of the two (RTS 0x5C8C50).
            const auto speed = world.car_value({.train = train_in(c, own)}, "WAGON", "Velocity", 0, -1);
            if (!speed) return false;
            const auto* not_above = c.child("speednotabove");
            const auto* not_below = c.child("speednotbelow");
            const bool slow = not_above && std::abs(*speed) <= number(not_above, 0) + 0.01;
            const bool fast = not_below && std::abs(*speed) > number(not_below, 0);
            if (!slow && !fast) return false;
        } else if (c.name == "uncouplecars") {
            // activity.pdf 2: the train cut in two. WagonRange ( StartNum
            // EndNum ): StartNum cars at its head (the head part goes on as
            // the train), or EndNum at its tail (the tail part does);
            // WagonList: the cars that must be in the cut.
            const auto mine = train_in(c, own);
            const auto* range = c.child("wagonrange");
            const auto* list = c.child("wagonlist");
            const auto wanted = list ? car_set(c, mine).cars : std::nullopt;
            const bool met = std::any_of(uncouplings_.begin(), uncouplings_.end(), [&](const ActivityUncoupling& u) {
                if (u.train != mine) return false;
                if (range && range->values.size() >= 2) {
                    const auto head = static_cast<std::size_t>((std::max)(0.0, number(range, 0)));
                    const auto tail = static_cast<std::size_t>((std::max)(0.0, number(range, 1)));
                    if (head > 0 && u.head != head) return false;
                    if (head == 0 && tail > 0 && u.tail != tail) return false;
                }
                if (wanted) {
                    for (const auto& w : *wanted) {
                        const bool in = std::any_of(u.cut.begin(), u.cut.end(), [&](const ActivityCarRef& car) {
                            return car.train == w.train && car.number == w.number;
                        });
                        if (!in) return false;
                    }
                }
                return true;
            });
            if (!met) return false;
        } else if (c.name == "reachreversepoint") {
            // activity.pdf 16: PointID, the reverse point's number on the
            // player's path from 0 (an AssignService's path counts anew).
            const auto reached = world.reverse_points_reached(train_in(c, own));
            const auto point = static_cast<std::size_t>((std::max)(0.0, number(c.child("pointid"), 0, 0.0)));
            if (!reached || *reached <= point) return false;
        } else if (c.name == "reachendpoint") {
            // activity.pdf 17: the train's head within Distance m of its
            // path's end (none written: at it; below 0: anywhere).
            const double distance = number(c.child("distance"), 0, 0.0);
            const auto left = world.to_path_end(train_in(c, own));
            if (distance >= 0.0 && (!left || *left > distance)) return false;
        } else if (c.name == "stopatstation" || c.name == "departfromstation") {
            // activity.pdf 4, 5: the boarding at a stop of the train's
            // timetable begun, over; StationNum from 0, -1 any.
            const auto station = static_cast<std::int32_t>(number(c.child("stationnum"), 0, -1));
            if (!world.station_reached(train_in(c, own), station, c.name == "departfromstation")) return false;
        } else {
            if (not_run_.insert(c.name).second) std::cout << trf("activity: condition %s not run yet", c.name.c_str()) << std::endl;
            return false;
        }
    }
    return true;
}

void ActivityView::check_wagons(const ActivityTrainId train, const CarSet& cars, ActivityWorld& world) {
    checking_ = &cars;
    for (auto& state : events_) {
        if (!ready(state) || !has_condition(*state.event, "wagonstate")) continue;
        auto trains = trains_of(state.service);
        if (trains.empty()) trains.push_back({});
        for (const auto own : trains) {
            bool mine = false;
            for (const auto& c : state.event->conditions)
                if (c.name == "wagonstate" && train_in(c, own) == train) mine = true;
            if (!mine || !holds_now(state, own, world, {}, true)) continue;
            checking_ = nullptr;
            fire(state, own, world);
            checking_ = &cars;
            break;
        }
    }
    checking_ = nullptr;
}

// Up to sixteen may wait in RTS, the modal ones before the others (0x44DB6F).
void ActivityView::show(Window window) {
    journal_.push_back(window.entry);
    auto at = windows_.end();
    if (window.modal) at = std::find_if(windows_.begin(), windows_.end(), [](const Window& w) { return !w.modal; });
    windows_.insert(at, std::move(window));
}

// RTS 0x41B4F4: a window says it, and why; the game and the scenario's
// events go on.
void ActivityView::finish(const Outcome outcome, const std::string& reason) {
    const bool won = outcome == Outcome::succeeded;
    outcome_ = outcome;
    std::string text = won ? tr("The scenario is completed.") : tr("The scenario has failed.");
    if (!reason.empty()) text += "\n" + reason;
    show({.entry = {.time = now_, .title = activity_->name, .text = std::move(text)}, .id = -1, .buttons = {"ID_OK"}});
    std::cout << (won ? trf("activity: completed at %s", clock_text(now_).c_str()) : trf("activity: failed at %s", clock_text(now_).c_str()));
    if (!reason.empty()) std::cout << ": " << reason;
    std::cout << std::endl;
}

void ActivityView::assign(const ActivityTrainId from, const ActivityTrainId to, const ActivityAssignment& how, ActivityWorld& world) {
    world.reassign(from, to, how);
    for (auto& script : scripts_)
        if (script.train == from) script.train = to; // the same train, whoever waits for it
    if (player_ == from) player_ = to;
    if (const auto tracked = tracked_.find(from); tracked != tracked_.end() && !(from == to)) {
        auto cars = std::move(tracked->second);
        if (cars.cars)
            for (auto& car : *cars.cars)
                if (!car.by_id) car.train = to;
        tracked_.erase(tracked);
        tracked_[to] = std::move(cars);
    }
    trains_.erase(from);
    renamed_.emplace_back(from, to);
    std::cout << trf("activity: train %u %u is now service %u's train %u", from.service, from.train, to.service, to.train) << std::endl;
    start_train(to, world);
}

void ActivityView::say(const formats::ActivityNode& outcome) {
    if (outcome.name == "showmessage") {
        Window window{.entry = {.time = now_, .title = outcome.text("title"), .text = outcome.text("text")},
                      .id = static_cast<std::int32_t>(number(outcome.child("msgid"), 0, -1)),
                      .buttons = buttons_of(outcome.text("buttons")),
                      .modal = truthy(outcome.text("showmodal")),
                      .expires = static_cast<float>(number(outcome.child("expires"), 0, 0.0)),
                      .colour = static_cast<std::uint32_t>(std::strtoul(outcome.text("colour").c_str(), nullptr, 16))};
        show(std::move(window));
    } else if (outcome.name == "postmessage") {
        journal_.push_back({.time = now_, .title = outcome.text("title"), .text = outcome.text("text")});
        notice_ = tr("A new message of the scenario (F11)");
        notice_left_ = notice_seconds;
    } else if (outcome.name == "showhint") {
        hint_ = outcome.text("text");
        const auto expires = static_cast<float>(number(outcome.child("expires"), 0, 0.0));
        hint_left_ = expires > 0.0f ? expires : hint_seconds;
        journal_.push_back({.time = now_, .title = {}, .text = hint_});
    }
}

bool ActivityView::run_outcome(Script& script, const formats::ActivityNode& o, ActivityWorld& world) {
    const auto& name = o.name;
    if (name.starts_with('_') || name == "skip") return true; // a word commented out
    // The train an outcome is for: its TrainID, else the event's.
    const auto train = train_in(o, script.train);
    if (name == "suspend") {
        const double t = number(&o, 0);
        script.wait = t > 0.0 ? t : forever; // <= 0: till ActivateEvent
        return false;
    }
    if (name == "showmessage" || name == "postmessage" || name == "showhint") {
        say(o);
        return true;
    }
    if (name == "setmainmenu") {
        main_menu_ = static_cast<std::int32_t>(number(&o, 0, -1));
        std::cout << trf("activity: menu %d", main_menu_) << std::endl;
        if (const auto* menu = activity_->menu(main_menu_)) {
            notice_ = trf("A report is possible: F8 (%s)", menu->name.c_str());
            notice_left_ = notice_seconds;
        }
        return true;
    }
    if (name == "showactivitymenu") {
        // RTS: a menu shown once; the main one (SetMainMenu's) stays F8's.
        shown_menu_ = static_cast<std::int32_t>(number(&o, 0, main_menu_));
        menu_open_ = activity_->menu(shown_menu_) != nullptr;
        if (!menu_open_) shown_menu_ = -1;
        return true;
    }
    if (name == "modifymenuitem") {
        // ( MenuID MenuItemID Visible Enabled ): 1 on, 0 off, -1 as it is
        // (RTS 0x5C3512, 0x5CC114; activity.pdf 41 has Enabled the wrong way
        // round: 0 there greys the item, as Enabled ( 0 ) in the menu).
        const auto* menu = activity_->menu(static_cast<std::int32_t>(number(&o, 0, -1)));
        const auto id = static_cast<std::int32_t>(number(&o, 1, -1));
        if (!menu) return true;
        for (const auto& item : menu->items) {
            if (item.id != id) continue;
            auto state = item_state(menu->id, item);
            if (const double visible = number(&o, 2, -1.0); visible >= 0.0) state.visible = visible > 0.0;
            if (const double enabled = number(&o, 3, -1.0); enabled >= 0.0) state.enabled = enabled > 0.0;
            items_[{menu->id, id}] = state;
            break;
        }
        return true;
    }
    if (name == "enableevent" || name == "disableevent" || name == "activateevent" || name == "increaseactivationlevel"
        || name == "setactivationlevel" || name == "seteventcompletion") {
        // ( ServiceID EventID [n] ); IncreaseActivationLevel ( n ) alone: this event.
        // Event -1: every one of the service.
        std::uint32_t service = script.service;
        double id = script.event->id;
        double amount = 0.0;
        if (o.values.size() >= 2) {
            service = service_in(number(&o, 0), script.service);
            id = number(&o, 1);
            amount = number(&o, 2);
        } else {
            amount = number(&o, 0);
        }
        const auto drop = [&](const EventState& state) { // its pause, unless it runs now
            std::erase_if(scripts_, [&](const Script& s) { return s.event == state.event && s.service == state.service && !s.running; });
        };
        for (auto& state : events_) {
            if (state.service != service || (id >= 0.0 && state.event->id != static_cast<std::uint32_t>(id))) continue;
            if (name == "enableevent") {
                // An event that has fired stays fired; a timer goes on from what it had left.
                state.enabled = true;
            } else if (name == "disableevent") {
                state.enabled = false;
                state.held = false;
                drop(state);
            } else if (name == "seteventcompletion") {
                state.completed = amount != 0.0;
                state.held = false;
                state.left = timer_of(*state.event);
                drop(state);
            } else if (name == "activateevent") {
                // A paused run goes on; else it runs from its first outcome,
                // fired before or not, if only it is enabled.
                if (state.enabled && state.level > 0 && state.event != script.event)
                    fire(state, service == script.service ? script.train : in_play(service) ? train_of(service) : ActivityTrainId{}, world);
            } else {
                state.level = name == "setactivationlevel" ? static_cast<std::int32_t>(amount) : state.level + static_cast<std::int32_t>(amount);
                check_level(state, world);
            }
        }
        return true;
    }
    if (name == "signaloverride") {
        const auto at = point(o.child("position"));
        if (!at) return true;
        std::optional<simulation::SignalOverride> value;
        if (!o.child("cancel")) {
            value.emplace();
            if (const auto mode = lower(o.text("signalmode")); !mode.empty()) {
                value->mode = mode == "shunting" || mode == "shunt" ? simulation::SignalMode::shunt
                            : mode == "failed"                      ? simulation::SignalMode::failed
                            : mode == "exclude" || mode == "excluded" ? simulation::SignalMode::excluded
                                                                    : simulation::SignalMode::normal;
            }
            if (const auto* aspect = o.child("setaspect"); aspect && aspect->values.size() >= 2)
                value->aspect = formats::signal_aspect_from_name(aspect->values[1]);
            if (const auto* draw = o.child("setdrawstate"); draw && draw->values.size() >= 2)
                value->draw_state = static_cast<int>(number(draw, 1));
        }
        if (world.override_signal(*at, value)) {
            std::cout << (value ? trf("activity: signal at %d %d %g %g held", at->tile_x, at->tile_z, at->x, at->z)
                                : trf("activity: signal at %d %d %g %g let go", at->tile_x, at->tile_z, at->x, at->z))
                      << '\n';
        } else {
            std::cout << trf("activity: SignalOverride: no signal at %d %d %g %g", at->tile_x, at->tile_z, at->x, at->z) << '\n';
        }
        return true;
    }
    if (name == "assignservice") {
        // The train (TrainID, else the event's) over to the service of NewID
        // (RTS 0x5C9DB4): its speeds, its kind (NewType, else the service's)
        // and, with NewPathLoad only, its path. Without NewID the kind alone.
        // Of a service that has no train: nothing.
        if (train == ActivityTrainId{} || !world.has_train(train)) return true;
        ActivityAssignment how{.type = o.text("newtype"),
                               .new_path = o.child("newpathload") != nullptr,
                               .path = o.text("newpathload"),
                               .seek_next = o.text("newpathseeknext")};
        const auto* id = o.child("newid");
        const double service = number(id, 0, -1.0), number_in = number(id, 1, -1.0);
        if (!id || (service < 0.0 && service > -1.5) || (service < -1.5 && script.service == global_events)) {
            how.new_path = false;
            if (!how.type.empty()) world.reassign(train, train, how);
            return true;
        }
        assign(train, {service < 0.0 ? script.service : static_cast<std::uint32_t>(service), number_in < 0.0 ? train.train : static_cast<std::uint32_t>(number_in)},
               how, world);
        return true;
    }
    if (name == "uncouplecars") {
        // RTS 0x5C9DB4: cut before car StartNum (from 0; negative: that many
        // go from the tail) or StartID; the tail part goes to NewID, the
        // head part with Reversed.
        ActivityCutOrder order{.train = train,
                               .start = static_cast<std::int32_t>(number(o.child("startnum"), 0)),
                               .reversed = o.child("reversed") != nullptr,
                               .shut_valves = o.child("shutvalves") != nullptr,
                               .new_type = o.text("newtype"),
                               .assignment = {.type = o.text("newtype"),
                                              .new_path = o.child("newpathload") != nullptr,
                                              .path = o.text("newpathload"),
                                              .seek_next = o.text("newpathseeknext")}};
        if (const auto car = o.text("startid"); !car.empty()) order.start_car = wagon_id(car);
        if (const auto* id = o.child("newid"); id && id->values.size() >= 2 && number(id, 0) >= 0.0)
            order.new_id = ActivityTrainId{static_cast<std::uint32_t>(number(id, 0)), static_cast<std::uint32_t>((std::max)(number(id, 1), 1.0))};
        if (!world.uncouple(order)) std::cout << trf("activity: train %u %u: no such cars to uncouple", train.service, train.train) << std::endl;
        return true;
    }
    if (name == "removetrain") {
        world.remove_train(train);
        return true;
    }
    if (name == "applyemergencybrake") {
        // activity.pdf 4.2 32: ( car time ): the car's emergency valve open
        // that long; a time not above 0 shuts them (RTS 0x5084C8).
        world.emergency_brake(train, static_cast<std::int32_t>(number(&o, 0, -1.0)), number(&o, 1, 60.0));
        return true;
    }
    if (name == "setsignalmode") {
        // As "Start shunting" of the train's menu (RTS 0x508738).
        const auto mode = lower(o.text("signalmode"));
        world.set_signal_mode(train, mode == "shunting" || mode == "shunt");
        return true;
    }
    if (name == "releaseblockpoint" || name == "enableblockpoint") {
        // ( ServiceID PointID ): -1 the global points, -2 this service's;
        // point -1 all. EnableBlockPoint's Distance: a train nearer than it
        // whose way runs past the point goes on.
        if (o.values.size() < 2) return true;
        const auto service = service_in(number(&o, 0), script.service);
        const auto point = static_cast<std::int32_t>(number(&o, 1));
        const bool enable = name == "enableblockpoint";
        world.set_block_point(shown(service), point, enable, enable ? number(o.child("distance"), 0, 0.0) : 0.0);
        std::cout << (enable ? trf("activity: block point %u %d enabled", shown(service), point)
                             : trf("activity: block point %u %d released", shown(service), point))
                  << std::endl;
        return true;
    }
    if (name == "modifyvelocity") {
        world.modify_velocity(train, static_cast<float>(number(&o, 0, -1.0)), static_cast<float>(number(&o, 1, -1.0)),
                              static_cast<float>(number(&o, 2, -1.0)));
        return true;
    }
    if (name == "waithere") {
        world.wait_here(train, number(&o, 0, 0.0));
        return true;
    }
    if (name == "startwagonstatetracking") {
        // activity.pdf 4.2 48: its WagonRange / WagonList, else every car
        // (the Interval: openRTS looks every frame).
        if (number(o.child("enable"), 0, 0.0) != 0.0) {
            tracked_[train] = car_set(o, train);
        } else {
            tracked_.erase(train);
        }
        return true;
    }
    if (name == "checkwagonstate") {
        check_wagons(train, car_set(o, train), world);
        return true;
    }
    if (name == "setdefaultuncouple") {
        // activity.pdf 4.2 45: what the cuts from this train become.
        ActivityUncoupleRule rule;
        if (const auto* id = o.child("newid"); id && id->values.size() >= 2 && number(id, 0) >= 0.0 && number(id, 1) >= 0.0)
            rule.new_id = ActivityTrainId{static_cast<std::uint32_t>(number(id, 0)), static_cast<std::uint32_t>(number(id, 1))};
        rule.new_type = o.text("newtype");
        if (const auto main = o.text("mainwagon"); !main.empty()) rule.main_wagon = wagon_id(main);
        world.set_default_uncouple(train, rule);
        std::cout << (rule.new_id ? trf("activity: cuts from train %u %u become %u %u", train.service, train.train, rule.new_id->service,
                                        rule.new_id->train)
                                  : trf("activity: cuts from train %u %u become unnamed", train.service, train.train))
                  << (rule.new_type.empty() ? std::string() : ' ' + rule.new_type) << std::endl;
        return true;
    }
    if (name == "spawntrain") {
        // activity.pdf 4.2 16: the train starts now (a traffic train waiting
        // for it, without a TrainStartTime of its own).
        const auto service = service_in(number(&o, 0, -2), script.service);
        const auto id = static_cast<std::uint32_t>(number(&o, 1, 1));
        world.spawn_train({service, id});
        std::cout << trf("activity: spawn train %u %u at %s", service, id, clock_text(now_).c_str()) << std::endl;
        return true;
    }
    if (name == "changeservicestartuptype") {
        // activity.pdf 4.2 22: NewStartupType SERIAL / SINGLE start the
        // service's trains (at their times), NONE keeps them back. TrainID
        // ( ServiceID TrainID ) names the service.
        std::uint32_t service = script.service;
        if (const auto* id = o.child("trainid"); id && !id->values.empty()) service = service_in(number(id, 0), script.service);
        const auto type = lower(o.text("newstartuptype"));
        world.set_service_startup(service, type != "none");
        std::cout << trf("activity: service %u starts %s", service, type.empty() ? "single" : type.c_str()) << std::endl;
        return true;
    }
    if (name == "setspeedlimit") {
        // activity.pdf 4.2 29: till another; not positive, none (m/s).
        world.set_speed_limit(train, static_cast<float>(number(&o, 0, 0.0)));
        return true;
    }
    if (name == "startignoringsignals" || name == "stopignoringsignals") {
        // activity.pdf 4.2 27, 28: ( types TrainID ), the types of signal
        // heads (none named: NORMAL). Traffic keeps to NORMAL only unless
        // told otherwise, so the others are ignored already.
        const bool on = name == "startignoringsignals";
        bool normal = o.values.empty();
        std::string others;
        for (const auto& value : o.values) {
            std::istringstream types(value);
            for (std::string type; std::getline(types, type, '|');) {
                type = lower(type);
                if (type == "distance" || type == "info" || type == "shunting" || type == "repeater") {
                    others += ' ' + type;
                } else {
                    normal = true;
                }
            }
        }
        if (normal) {
            world.ignore_signals(train, on);
            std::cout << (on ? trf("activity: train %u %u ignores signals", train.service, train.train)
                             : trf("activity: train %u %u obeys signals", train.service, train.train))
                      << std::endl;
        }
        if (!on && !others.empty() && not_run_.insert(name + others).second)
            std::cout << trf("activity: outcome %s not run yet", (name + others).c_str()) << std::endl;
        return true;
    }
    if (name == "startignoringspeedlimits" || name == "stopignoringspeedlimits") {
        const bool on = name == "startignoringspeedlimits"; // activity.pdf 4.2 30, 31
        world.ignore_speed_limits(train, on);
        std::cout << (on ? trf("activity: train %u %u ignores speed limits", train.service, train.train)
                         : trf("activity: train %u %u obeys speed limits", train.service, train.train))
                  << std::endl;
        return true;
    }
    if (name == "sendsoundtrigger") {
        // ( ObjectNum TriggerID ( Num ) ): object -1, the sounds of car Num.
        const auto object = static_cast<std::int32_t>(number(&o, 0, -1));
        const auto code = static_cast<std::uint32_t>(number(&o, 1));
        const auto* car = o.child("num");
        world.sound_trigger(object, code, {.train = train, .number = static_cast<std::int32_t>(number(car, 0, 0))});
        return true;
    }
    if (name == "modifywagons") {
        // WagonParameters ( n WagonGroup ( Range ( a b ) ... ) ): as a
        // train's own (RTS 0x474590, applied by 0x4FA374).
        if (const auto* parameters = o.child("wagonparameters")) {
            for (const auto& group : formats::read_wagon_parameters(*parameters)) {
                world.modify_wagons(train, group);
                for (const auto& key : group.other)
                    if (not_run_.insert("ModifyWagons " + key).second)
                        std::cout << trf("activity: ModifyWagons %s not run yet", key.c_str()) << std::endl;
            }
        }
        return true;
    }
    if (name == "successfullycompleteactivity" || name == "activityfailed") {
        finish(name == "successfullycompleteactivity" ? Outcome::succeeded : Outcome::failed);
        return true;
    }
    if (not_run_.insert(name).second) std::cout << trf("activity: outcome %s not run yet", name.c_str()) << std::endl;
    return true;
}

void ActivityView::draw() {
#ifdef OPENRTS_HAS_IMGUI
    // The game's picture: the window, or the map editor's panel.
    const auto view = ui::game_view();
    const auto display = view.size;
    const float wide = std::clamp(display.x * 0.5f, 360.0f, 760.0f);
    if (!windows_.empty()) {
        // The scenario's message, in the middle of the screen.
        const auto& window = windows_.front();
        ImGui::SetNextWindowPos(view.at(0.5f, 0.4f), ImGuiCond_Always, ImVec2{0.5f, 0.5f});
        ImGui::SetNextWindowSizeConstraints(ImVec2{wide, 0.0f}, ImVec2{wide, display.y * 0.8f});
        const std::string title = (window.entry.title.empty() ? activity_->name : window.entry.title) + "###activity_message";
        std::string pressed;
        hud::push_window_style(20.0f, 16.0f, true);
        ImGui::SetNextWindowBgAlpha(0.96f);
        if (ImGui::Begin(title.c_str(), nullptr,
                         ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings)) {
            hud::push_window_font();
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + wide - ImGui::GetStyle().WindowPadding.x * 2.0f);
            // Colour ( AARRGGBB ), as RTS's activities write it: the text's.
            const auto part = [&](const int shift) { return static_cast<float>((window.colour >> shift) & 0xFFu) / 255.0f; };
            if (window.colour != 0) ImGui::PushStyleColor(ImGuiCol_Text, ImVec4{part(16), part(8), part(0), window.colour >> 24 ? part(24) : 1.0f});
            ImGui::TextUnformatted(window.entry.text.c_str());
            if (window.colour != 0) ImGui::PopStyleColor();
            ImGui::PopTextWrapPos();
            ImGui::Spacing();
            if (window.modal) ImGui::TextDisabled("%s", tr("(the game waits until the message is closed)"));
            for (std::size_t b = 0; b < window.buttons.size(); ++b) {
                if (b > 0) ImGui::SameLine();
                if (ImGui::Button(button_label(window.buttons[b]), ImVec2{120.0f, 0.0f})) pressed = window.buttons[b];
            }
            if (pressed.empty() && ImGui::IsWindowFocused() && ImGui::IsKeyPressed(ImGuiKey_Enter, false)) pressed = window.buttons.front();
            hud::pop_window_font();
        }
        ImGui::End();
        hud::pop_window_style();
        // OPENRTS_TEST_CLOSE_MESSAGES (automated runs): each closed by its first button.
        if (static const bool test = std::getenv("OPENRTS_TEST_CLOSE_MESSAGES") != nullptr; test && pressed.empty()) pressed = window.buttons.front();
        if (!pressed.empty()) close_message(pressed);
    }
    if (hint_left_ > 0.0f && !hint_.empty()) {
        ImGui::SetNextWindowPos(ImVec2{display.x * 0.5f, display.y * 0.12f}, ImGuiCond_Always, ImVec2{0.5f, 0.0f});
        hud::push_window_style();
        ImGui::SetNextWindowBgAlpha(0.0f);
        ImGui::SetNextWindowSizeConstraints(ImVec2{0.0f, 0.0f}, ImVec2{wide, display.y * 0.5f});
        if (ImGui::Begin("###activity_hint", nullptr,
                         ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings
                             | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoInputs
                             | ImGuiWindowFlags_NoBackground)) {
            hud::push_window_font();
            hud::plate(ImGui::GetWindowDrawList(), ImGui::GetWindowPos(), ImGui::GetWindowSize(), hud::plate_radius,
                       (std::min)(hint_left_, 1.0f));
            ImGui::PushTextWrapPos(wide - ImGui::GetStyle().WindowPadding.x * 2.0f);
            ImGui::TextUnformatted(hint_.c_str());
            ImGui::PopTextWrapPos();
            hud::pop_window_font();
        }
        ImGui::End();
        hud::pop_window_style();
    }
    // Top right: a notice for a while, and a report waiting (F8) as long as it waits.
    const auto* waiting = activity_->menu(main_menu_);
    if ((notice_left_ > 0.0f && !notice_.empty()) || (waiting && !menu_open_)) {
        ImGui::SetNextWindowPos(ImVec2{display.x - 10.0f, display.y * 0.2f}, ImGuiCond_Always, ImVec2{1.0f, 0.0f});
        hud::push_window_style();
        ImGui::SetNextWindowBgAlpha(0.0f);
        if (ImGui::Begin("###activity_notice", nullptr,
                         ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings
                             | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoInputs
                             | ImGuiWindowFlags_NoBackground)) {
            hud::push_window_font();
            hud::plate(ImGui::GetWindowDrawList(), ImGui::GetWindowPos(), ImGui::GetWindowSize());
            if (notice_left_ > 0.0f && !notice_.empty()) ImGui::TextUnformatted(notice_.c_str());
            if (waiting && !menu_open_ && notice_left_ <= 0.0f) ImGui::Text(tr("Report: F8 (%s)"), waiting->name.c_str());
            hud::pop_window_font();
        }
        ImGui::End();
        hud::pop_window_style();
    }
    if (!menu_open_) shown_menu_ = -1;
    if (menu_open_) {
        // F8 (RTS): the menu SetMainMenu gave, its visible items to pick
        // (or the one ShowActivityMenu put up).
        if (const auto* shown = activity_->menu(shown_menu_)) waiting = shown;
        ImGui::SetNextWindowPos(ImVec2{display.x * 0.5f, display.y * 0.55f}, ImGuiCond_Appearing, ImVec2{0.5f, 0.5f});
        const std::string title = std::string(waiting ? waiting->name : std::string(tr("Scenario"))) + "###activity_menu";
        hud::push_window_style(20.0f, 16.0f, true);
        ImGui::SetNextWindowBgAlpha(0.96f);
        if (ImGui::Begin(title.c_str(), &menu_open_, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings)) {
            hud::push_window_font();
            if (!waiting) {
                ImGui::TextDisabled("%s", tr("Nothing to report now."));
            } else {
                for (const auto& item : waiting->items) {
                    const auto state = item_state(waiting->id, item);
                    if (!state.visible) continue;
                    ImGui::BeginDisabled(!state.enabled);
                    if (ImGui::Button((item.label + "##" + std::to_string(item.id)).c_str(), ImVec2{(std::max)(wide * 0.6f, 280.0f), 0.0f}))
                        choose(waiting->id, item.id);
                    ImGui::EndDisabled();
                }
            }
            ImGui::Separator();
            ImGui::TextDisabled("%s", tr("F8 closes this menu."));
            hud::pop_window_font();
        }
        ImGui::End();
        hud::pop_window_style();
    }
    if (journal_open_) {
        // F11 (RTS): the scenario and what it has said.
        ImGui::SetNextWindowPos(ImVec2{display.x - 10.0f, 60.0f}, ImGuiCond_FirstUseEver, ImVec2{1.0f, 0.0f});
        ImGui::SetNextWindowSize(ImVec2{wide, display.y * 0.5f}, ImGuiCond_FirstUseEver);
        hud::push_window_style(20.0f, 16.0f, true);
        ImGui::SetNextWindowBgAlpha(0.96f);
        if (ImGui::Begin((std::string(tr("Scenario")) + "###activity_journal").c_str(), &journal_open_, ImGuiWindowFlags_NoCollapse)) {
            hud::push_window_font();
            const auto& a = *activity_;
            ImGui::TextUnformatted(a.name.c_str());
            if (!a.starts_in.empty() || !a.ends_in.empty()) ImGui::Text(tr("From %s to %s"), a.starts_in.c_str(), a.ends_in.c_str());
            ImGui::Text(tr("Starts at %s, lasts %s"), clock_text(a.start_time).c_str(), clock_text(a.duration).c_str());
            if (outcome_ != Outcome::running)
                ImGui::TextUnformatted(outcome_ == Outcome::succeeded ? tr("The scenario is completed.") : tr("The scenario has failed."));
            if (!a.description.empty()) {
                ImGui::PushTextWrapPos(0.0f);
                ImGui::TextDisabled("%s", a.description.c_str());
                ImGui::PopTextWrapPos();
            }
            ImGui::Separator();
            if (journal_.empty()) ImGui::TextDisabled("%s", tr("No messages yet."));
            ImGui::PushTextWrapPos(0.0f);
            for (const auto& entry : journal_) {
                ImGui::TextDisabled("%s", clock_text(entry.time).c_str());
                ImGui::SameLine();
                if (!entry.title.empty()) ImGui::TextUnformatted(entry.title.c_str());
                ImGui::TextUnformatted(entry.text.c_str());
                ImGui::Spacing();
            }
            ImGui::PopTextWrapPos();
            ImGui::Separator();
            ImGui::TextDisabled("%s", tr("F11 closes this window."));
            hud::pop_window_font();
        }
        ImGui::End();
        hud::pop_window_style();
    }
#endif
}

} // namespace openrts::viewer
