// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "signalling_details.hpp"

#include "track_object_common.hpp"
#include "track_tools.hpp"

#include "signalling_lights.hpp" // server/src

#include <openrts/core/virtual_path.hpp>
#include <openrts/signalling/aspect_table.hpp>
#include <openrts/signalling/author_rules.hpp>
#include <openrts/signalling/case_file.hpp>
#include <openrts/signalling/coding.hpp>
#include <openrts/signalling/reasons.hpp>
#include <openrts/signalling/variants.hpp>
#include <openrts/signalling/world.hpp>
#include <openrts/ui/layout.hpp>
#include <openrts/ui/look.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <cstdio>
#include <iterator>
#include <utility>

namespace openrts::editor {

namespace sg = signalling;
namespace look = ui::look;
using namespace objects_common;
using look::Icon;
using sg::ix;
using ui::tr;
using ui::trf;
using What = sg::AuthorRules::When::What;

namespace {

constexpr int speeds[] = {15, 25, 40, 50, 60, 70, 80, 100, 120};
constexpr std::uint8_t uses[] = {sg::AuthorRules::freight, sg::AuthorRules::passenger, sg::AuthorRules::suburban, sg::AuthorRules::shunting};
constexpr const char* use_words[] = {"freight", "passenger", "suburban", "shunting"};
constexpr What whats[] = {What::occupied, What::position, What::route_set, What::direction};

const char* what_text(const What what) {
    switch (what) {
    case What::occupied: return tr("A section is occupied");
    case What::position: return tr("A switch lies so");
    case What::route_set: return tr("A route is set");
    case What::direction: return tr("A stretch runs one way");
    }
    return "";
}

const char* kind_text(const sg::Route& r) { return r.kind == sg::RouteKind::shunting ? tr("shunting") : r.cls == sg::RouteClass::departure ? tr("departure") : tr("reception"); }
const char* kind_word(const sg::Route& r) { return r.kind == sg::RouteKind::shunting ? "shunting" : r.cls == sg::RouteClass::departure ? "departure" : "reception"; }
const char* kind_text(const sg::Section& s) { return s.kind == sg::SectionKind::track ? tr("a track") : s.kind == sg::SectionKind::block ? tr("a block section") : s.plain() ? tr("no switches (a section)") : tr("switches (a section)"); }
const char* kind_word(const sg::Section& s) { return s.kind == sg::SectionKind::track ? "track" : s.kind == sg::SectionKind::block ? "block" : s.plain() ? "plain" : "switches"; }

std::string lies(const std::string& number, const bool minus) { return number + (minus ? "\xE2\x88\x92" : "+"); }
// "1+ 9− 11−": its own switches, with a real minus.
std::string way_shown(const sg::Infrastructure& in, const sg::Route& r) {
    std::string out;
    for (const auto& w : r.switches)
        if (!w.flank) out += (out.empty() ? "" : " ") + lies(in.at(w.sw).number, w.minus);
    return out;
}
template <class Ids> std::string names_of(const sg::Infrastructure& in, const Ids& ids) {
    std::string out;
    for (const auto id : ids) out += (out.empty() ? "" : ", ") + in.at(id).name;
    return out;
}
double length_of(const sg::Infrastructure& in, const sg::Section& s) {
    double mm = 0.0;
    for (const auto e : s.edges) mm += in.edges[e].length_mm;
    return mm / 1000.0;
}
// A flank switch as the edits name it.
std::string name_for(const sg::Infrastructure& in, const sg::StationId station, const sg::SwitchId sw) {
    return in.at(sw).station == station ? in.at(sw).number : in.at(sw).key;
}
std::string dash(const std::string& text) { return text.empty() ? "\xE2\x80\x94" : text; }

float text_width(const std::string& text) { return ImGui::CalcTextSize(text.c_str()).x; }

json5::Value strings(const std::vector<std::string>& list) {
    std::vector<json5::Value> out;
    for (const auto& s : list) out.push_back(mcp::string_value(s));
    return mcp::array_value(std::move(out));
}

} // namespace

// --- The work ---------------------------------------------------------------

void SignallingDetails::choose(const std::string& station) {
    if (station == station_) return;
    station_ = station;
    if (!station.empty()) used_ = true;
    result_.reset();
    id_ = sg::StationId::none;
    ground_.clear();
    layout_ = {};
    shapes_.clear();
    route_ = sg::RouteId::none;
    section_ = sg::SectionId::none;
    apart_of_ = sg::RouteId::none;
    rows_.clear();
    sections_.clear();
    shown_.reset();
    missing_.reset();
    draft_.reset();
    message_.clear();
    later_ = nullptr;
    find_[0] = '\0';
    kinds_ = 0;
}

void SignallingDetails::open(const Page page, const bool everything) {
    everything_ = everything;
    page_ = everything || page == Page::routes || page == Page::tracks ? page : Page::routes;
}

void SignallingDetails::update(const TrackFrame& frame, const std::shared_ptr<const SignallingResult>& result) {
    state_ = frame.frame;
    if (const auto what = std::exchange(later_, nullptr); what && frame.world && !frame.world->stepping()) what();
    if (station_.empty() || !result || result == result_ || !result->line || result->stage.station != station_) return;
    // What is chosen stays so, by its name.
    const auto before = result_;
    const auto& line = *result->line;
    const auto& now = *line.infra;
    std::size_t at = 0;
    while (at < line.stations.stations.size() && line.stations.stations[at].key != station_) ++at;
    const auto id = at < line.binding.stations.size() ? line.binding.stations[at] : sg::StationId::none;
    if (id == sg::StationId::none) return choose({});
    if (before) {
        const auto& was = *before->line->infra;
        if (route_ != sg::RouteId::none) route_ = now.route(was.at(route_).key);
        if (section_ != sg::SectionId::none) section_ = now.section(was.at(section_).key);
        if (draft_) {
            auto& ban = draft_->ban;
            if (ban.signal != sg::SignalId::none) ban.signal = now.signal(was.at(ban.signal).key);
            if (ban.route != sg::RouteId::none) ban.route = now.route(was.at(ban.route).key);
            for (auto& w : ban.when) {
                if (w.section != sg::SectionId::none) w.section = now.section(was.at(w.section).key);
                if (w.sw != sg::SwitchId::none) w.sw = now.sw(was.at(w.sw).key);
                if (w.route != sg::RouteId::none) w.route = now.route(was.at(w.route).key);
                if (w.stretch != sg::StretchId::none) w.stretch = now.stretch(was.at(w.stretch).name);
            }
        }
    }
    result_ = result;
    id_ = id;
    if (route_ != sg::RouteId::none && ix(route_) >= now.table_routes()) route_ = sg::RouteId::none;
    layout_ = sg::console_layout(line, at);
    shapes_ = sg::console_shapes(line, at);
    for (auto& g : layout_.signals)
        if (const auto drawn = now.signal(now.at(id_).name + ":" + g.name); drawn != sg::SignalId::none) g.lenses = sg::lenses_shown(now, drawn);
    ground_.build(*result, id_);
    apart_of_ = sg::RouteId::none;
    // Kept by the result's address: another one may lie where the last was
    // (points taken away, the station built again with fewer sections).
    section_rows_of_.first = nullptr;
    bans_of_ = nullptr;
    shown_.reset();
    missing_.reset();
    // The tracks first, in their order, then the throats.
    sections_.clear();
    for (const auto s : now.at(id_).sections)
        if (now.at(s).kind == sg::SectionKind::track) sections_.push_back(s);
    for (const auto s : now.at(id_).sections)
        if (now.at(s).kind != sg::SectionKind::track) sections_.push_back(s);
    coded_.clear();
    const sg::Coding coding(now, *sg::AspectTable::built_in());
    for (const auto s : sections_)
        if (now.at(s).kind == sg::SectionKind::track) coded_[s] = data_.side_tracks() || coding.main_track(s);
    refresh_rows();
}

const sg::AuthorEdits& SignallingDetails::edits() {
    if (edits_seen_ != data_.revision()) {
        edits_ = data_.edits();
        edits_seen_ = data_.revision();
    }
    return edits_;
}

std::string SignallingDetails::change(const char* name, const std::function<void(sg::AuthorEdits&)>& what) {
    if (!ready()) return message_ = tr("The station is not ready yet.");
    auto next = data_.edits();
    what(next);
    return message_ = data_.set(next, name);
}

std::string SignallingDetails::set_enabled(const sg::RouteId route, const bool on) {
    return change(on ? tr("Switch a route on") : tr("Switch a route off"), [&](sg::AuthorEdits& e) { sg::set_enabled(e, in(), route, on); });
}
std::string SignallingDetails::set_speed(const sg::RouteId route, const std::optional<int> speed) {
    return change(tr("Set a route's speed"), [&](sg::AuthorEdits& e) { sg::set_speed(e, in(), route, speed); });
}
std::string SignallingDetails::set_flank(const sg::RouteId route, const sg::SwitchId sw, const sg::FlankEdit to) {
    return change(tr("Set a route's flank switch"), [&](sg::AuthorEdits& e) { sg::set_flank(e, in(), route, sw, to); });
}
std::string SignallingDetails::clear_route(const sg::RouteId route) {
    return change(tr("Take a route's found values"), [&](sg::AuthorEdits& e) { sg::clear_route(e, in(), route); });
}
std::string SignallingDetails::set_use(const sg::SectionId track, const std::uint8_t use) {
    return change(tr("Set whom a track is for"), [&](sg::AuthorEdits& e) { sg::set_use(e, in(), track, use); });
}
std::string SignallingDetails::set_coded(const sg::SectionId track, const std::optional<bool> coded) {
    return change(tr("Set a track's codes"), [&](sg::AuthorEdits& e) { sg::set_coded(e, in(), track, coded, data_.side_tracks()); });
}

bool SignallingDetails::whole(const sg::AuthorRules::When& w) {
    switch (w.what) {
    case What::occupied: return w.section != sg::SectionId::none;
    case What::position: return w.sw != sg::SwitchId::none;
    case What::route_set: return w.route != sg::RouteId::none;
    case What::direction: return w.stretch != sg::StretchId::none;
    }
    return false;
}

std::string SignallingDetails::set_ban(const sg::AuthorRules::Ban& ban, const std::optional<std::size_t> at) {
    if (!ready()) return message_ = tr("The station is not ready yet.");
    if (ban.signal == sg::SignalId::none) return message_ = tr("Choose the signal.");
    if (ban.when.empty() || !std::all_of(ban.when.begin(), ban.when.end(), whole)) return message_ = tr("Choose what is so.");
    if (ban.text.empty()) return message_ = tr("Write why: the dispatcher is told so.");
    const auto edit = sg::ban_edit(in(), ban);
    // As the line will take it: a ban that could never let go is said at once.
    sg::AuthorEdits alone;
    alone.bans = {edit};
    if (const auto taken = sg::author_rules(alone, in()); !taken.problems.empty()) return message_ = taken.problems.front().text;
    return change(at ? tr("Change a ban") : tr("Add a ban"), [&](sg::AuthorEdits& e) {
        if (at && *at < e.bans.size()) e.bans[*at] = edit;
        else e.bans.push_back(edit);
    });
}

std::string SignallingDetails::drop_ban(const std::size_t at) {
    return change(tr("Take a ban off"), [&](sg::AuthorEdits& e) {
        if (at < e.bans.size()) e.bans.erase(e.bans.begin() + static_cast<std::ptrdiff_t>(at));
    });
}

void SignallingDetails::look(const sg::RouteId route) {
    route_ = route;
    section_ = sg::SectionId::none;
    scroll_to_ = true;
}
void SignallingDetails::look(const sg::SectionId section) {
    section_ = section;
    scroll_to_ = true;
}

void SignallingDetails::visit(const sg::RouteId route) const {
    if (const auto place = ground_.place_of(route); place && go_to) go_to(*place, std::clamp(ground_.length_of(route) * 0.5, 90.0, 600.0));
}
void SignallingDetails::visit(const sg::SectionId section) const {
    if (const auto place = ground_.place_of(section); place && go_to) go_to(*place, 120.0);
}

void SignallingDetails::find(const std::string& text) {
    std::snprintf(find_, sizeof find_, "%s", text.c_str());
    refresh_rows();
}

// "Н →": from Н alone; "Н → 3": from Н to what begins so. Else every word of the text begins a word of the route's: a
// signal, a track, a switch as it lies ("9-"), "маневровый".
bool SignallingDetails::matches(const sg::Infrastructure& in, const sg::RouteId route, const std::string& find) {
    const auto& r = in.at(route);
    auto text = core::fold_case(find);
    for (std::size_t at = 0; (at = text.find("->", at)) != std::string::npos;) text.replace(at, 2, "\xE2\x86\x92");
    const auto words = [](const std::string& of) {
        std::vector<std::string> out(1);
        for (const char c : of) {
            if (c != ' ' && c != ',') out.back() += c;
            else if (!out.back().empty()) out.emplace_back();
        }
        if (out.back().empty()) out.pop_back();
        return out;
    };
    const auto name = core::fold_case(r.name);
    std::vector<std::string> theirs;
    if (const auto arrow = text.find("\xE2\x86\x92"); arrow != std::string::npos) {
        const auto from = words(text.substr(0, arrow));
        if (!from.empty() && core::fold_case(in.at(r.start).name) != from.front()) return false;
        text = text.substr(arrow + 3);
        const auto past = name.find("\xE2\x86\x92");
        theirs = words(past == std::string::npos ? name : name.substr(past + 3));
    } else {
        theirs = words(name);
        for (const auto& w : words(core::fold_case(sg::way_text(in, route)))) theirs.push_back(w);
        for (const auto& w : words(core::fold_case(kind_text(r)))) theirs.push_back(w);
    }
    for (const auto& word : words(text))
        if (std::none_of(theirs.begin(), theirs.end(), [&](const std::string& w) { return w.starts_with(word); })) return false;
    return true;
}

void SignallingDetails::refresh_rows() {
    rows_.clear();
    ++rows_seen_;
    if (!ready()) return;
    const std::string find = find_;
    for (const auto id : in().at(id_).routes) {
        const auto& r = in().at(id);
        if (r.beyond_entry || (kinds_ == 1 && r.kind != sg::RouteKind::train) || (kinds_ == 2 && r.kind != sg::RouteKind::shunting)) continue;
        if (find.empty() || matches(in(), id, find)) rows_.push_back(id);
    }
}

const std::vector<SignallingDetails::BanRow>& SignallingDetails::bans() {
    if (bans_seen_ == data_.revision() && bans_of_ == result_.get()) return bans_;
    bans_seen_ = data_.revision();
    bans_of_ = result_.get();
    bans_.clear();
    const auto& all = edits().bans;
    for (std::size_t i = 0; i < all.size(); ++i) {
        BanRow row{.at = i, .edit = all[i]};
        sg::AuthorEdits alone;
        alone.bans = {all[i]};
        auto taken = sg::author_rules(alone, in());
        if (!taken.rules.bans.empty()) row.ban = std::move(taken.rules.bans.front());
        if (!taken.problems.empty()) row.problem = taken.problems.front().text;
        const auto& key = all[i].signal.empty() ? all[i].route : all[i].signal;
        row.station = in().station(key.substr(0, key.find(':')));
        bans_.push_back(std::move(row));
    }
    return bans_;
}

std::vector<SignallingDetails::Shown> SignallingDetails::shown_at(const sg::Infrastructure& in, const sg::StationId station) {
    std::vector<Shown> out;
    const auto& table = *sg::AspectTable::built_in();
    for (const auto signal : in.at(station).signals) {
        const auto first = out.size();
        for (const auto id : in.routes_from(signal)) {
            const auto& r = in.at(id);
            Shown one{.signal = signal, .routes = {id}};
            one.closed = sg::indication(table, in, r, sg::NextWord::closed).aspect;
            one.reduced = sg::indication(table, in, r, sg::NextWord::reduced).aspect;
            one.open = sg::indication(table, in, r, sg::NextWord::open).aspect;
            one.alone = one.closed == one.reduced && one.reduced == one.open;
            const auto same = std::find_if(out.begin() + static_cast<std::ptrdiff_t>(first), out.end(), [&](const Shown& s) { return s.closed == one.closed && s.reduced == one.reduced && s.open == one.open; });
            if (same == out.end()) out.push_back(std::move(one));
            else same->routes.push_back(id);
        }
    }
    return out;
}

const std::vector<std::string>& SignallingDetails::lamps_missing() {
    if (missing_) return *missing_;
    missing_.emplace();
    if (!ready() || !result_->stage.signals) return *missing_;
    const sg::World world(result_->line->infra, sg::game_settings(), 1);
    sg::SignallingZone zone;
    zone.name = in().at(id_).name;
    zone.stations = {id_};
    zone.signals = in().at(id_).signals;
    // (Nothing of it is lit: the zone is not turned on.)
    const server::SignallingLights lights(world, result_->line->binding, *result_->stage.signals, {std::move(zone)}, {});
    // The masts that miss the same, on one line: «Н1, Н2: no ...».
    std::vector<std::pair<std::string, std::string>> same;
    std::set<std::string> masts;
    const auto place = in().at(id_).name + ", ";
    for (const auto& told : lights.unreachable()) {
        const auto colon = told.find(": ");
        auto name = told.substr(0, colon), what = colon == std::string::npos ? std::string() : told.substr(colon + 2);
        if (name.starts_with(place)) name.erase(0, place.size());
        name.resize(std::min(name.size(), name.find(" (")));
        const auto it = std::find_if(same.begin(), same.end(), [&](const auto& s) { return s.second == what; });
        if (it == same.end()) same.emplace_back(name, what);
        else it->first += ", " + name;
        masts.insert(name);
    }
    masts_missing_ = masts.size();
    for (const auto& [names, what] : same) missing_->push_back(names + ": " + what);
    return *missing_;
}

// --- MCP's values -----------------------------------------------------------

json5::Value SignallingDetails::route_value(const sg::Infrastructure& in, const sg::RouteId route, const bool all) {
    const auto& r = in.at(route);
    const auto* edit = sg::route_edit(edits(), in, route);
    const auto derived = sg::derived_speed(in, route);
    std::vector<std::pair<std::string, json5::Value>> members{{"key", mcp::string_value(r.key)},
                                                              {"name", mcp::string_value(r.name)},
                                                              {"kind", mcp::string_value(kind_word(r))},
                                                              {"switches", mcp::string_value(sg::way_text(in, route))},
                                                              {"enabled", mcp::boolean_value(!edit || !edit->enabled || edit->enabled->set)}};
    if (edit && edit->speed) members.emplace_back("speed", mcp::number_value(edit->speed->set));
    else if (derived) members.emplace_back("speed", mcp::number_value(*derived));
    members.emplace_back("by_hand", mcp::boolean_value(edit != nullptr));
    members.emplace_back("auto_working", mcp::boolean_value(r.kind == sg::RouteKind::train));
    if (!all) return mcp::object_value(std::move(members));
    if (derived) members.emplace_back("speed_found", mcp::number_value(*derived));
    std::vector<std::string> list;
    for (const auto s : r.sections) list.push_back(in.at(s).name);
    members.emplace_back("sections", strings(list));
    list.clear();
    for (const auto& w : r.switches)
        if (w.flank) list.push_back(in.at(w.sw).number + (w.minus ? "-" : "+"));
    for (const auto& g : in.guards_of(route)) list.push_back(name_for(in, r.station, g.sw) + (g.minus ? "-" : "+"));
    members.emplace_back("flank", strings(list));
    list.clear();
    for (const auto& o : sg::flank_offers(in, route)) list.push_back(name_for(in, r.station, o.sw) + (o.minus ? "-" : "+"));
    members.emplace_back("flank_offered", strings(list));
    list.clear();
    for (const auto& b : in.beside_of(route)) list.push_back(in.at(b.section).name);
    members.emplace_back("free_beside", strings(list));
    list.clear();
    for (const auto s : in.at(r.start).approach) list.push_back(in.at(s).name);
    members.emplace_back("approach", strings(list));
    std::vector<json5::Value> apart;
    for (const auto id : in.at(r.station).routes)
        if (id != route && !in.at(id).beyond_entry && in.at(id).start != r.start)
            if (const auto why = sg::apart_text(in, route, id); !why.empty()) apart.push_back(mcp::object_value({{"route", mcp::string_value(in.at(id).name)}, {"why", mcp::string_value(why)}}));
    members.emplace_back("not_together", mcp::array_value(std::move(apart)));
    return mcp::object_value(std::move(members));
}

json5::Value SignallingDetails::section_value(const sg::Infrastructure& in, const sg::SectionId section) {
    const auto& s = in.at(section);
    std::vector<std::pair<std::string, json5::Value>> members{{"key", mcp::string_value(s.key)}, {"name", mcp::string_value(s.name)}, {"kind", mcp::string_value(kind_word(s))}, {"length", mcp::number_value(length_of(in, s))}};
    std::vector<std::string> list;
    for (const auto w : s.switches) list.push_back(in.at(w).number);
    if (!list.empty()) members.emplace_back("switches", strings(list));
    if (s.kind != sg::SectionKind::track) return mcp::object_value(std::move(members));
    const auto* edit = sg::track_edit(edits(), in, section);
    list.clear();
    for (std::size_t i = 0; edit && edit->use && i < std::size(uses); ++i)
        if (*edit->use & uses[i]) list.emplace_back(use_words[i]);
    const bool found = data_.side_tracks() || sg::Coding(in, *sg::AspectTable::built_in()).main_track(section);
    members.emplace_back("track", mcp::string_value(s.track));
    members.emplace_back("use", strings(list));
    members.emplace_back("coded", mcp::boolean_value(edit && edit->coded ? edit->coded->set : found));
    members.emplace_back("coded_found", mcp::boolean_value(found));
    members.emplace_back("by_hand", mcp::boolean_value(edit != nullptr));
    return mcp::object_value(std::move(members));
}

json5::Value SignallingDetails::ban_value(const sg::Infrastructure& in, const std::size_t at) {
    const auto& ban = edits().bans[at];
    sg::AuthorEdits alone;
    alone.bans = {ban};
    const auto taken = sg::author_rules(alone, in);
    std::vector<std::pair<std::string, json5::Value>> members{{"number", mcp::number_value(static_cast<double>(at))}, {ban.signal.empty() ? "route" : "signal", mcp::string_value(ban.signal.empty() ? ban.route : ban.signal)}, {"text", mcp::string_value(ban.text)}};
    if (!taken.rules.bans.empty()) {
        std::vector<std::string> list;
        for (const auto& w : taken.rules.bans.front().when) list.push_back(sg::condition_text(w, in));
        members.emplace_back("if", strings(list));
    }
    if (!taken.problems.empty()) members.emplace_back("problem", mcp::string_value(taken.problems.front().text));
    return mcp::object_value(std::move(members));
}

// --- The window -------------------------------------------------------------

void SignallingDetails::layers_button() {
    if (look::button(Icon::layers, tr("Layers"), {.menu = true})) ImGui::OpenPopup("##layers");
    if (!ImGui::BeginPopup("##layers")) return;
    ImGui::MenuItem(tr("Sections"), nullptr, &layers_.sections);
    ImGui::MenuItem(tr("Occupied sections"), nullptr, &layers_.occupied);
    ImGui::MenuItem(tr("What the route hangs on"), nullptr, &layers_.route);
    ImGui::EndPopup();
}

void SignallingDetails::draw() {
    if (!ready()) {
        look::empty_state(Icon::clock, tr("The station is being made ready..."), "");
        return;
    }
    const auto page = [&](const Page which, const std::string& label) {
        ui::same_line_if_fits(look::button_width(Icon::none, label.c_str()));
        if (look::button(Icon::none, label.c_str(), {.selected = page_ == which}) && page_ != which) {
            page_ = which;
            message_.clear();
            scroll_to_ = true;
        }
    };
    const auto numbered = [](const char* text, const std::size_t n) { return std::string(text) + " " + std::to_string(n); };
    std::size_t routes = 0;
    for (const auto id : in().at(id_).routes) routes += in().at(id).beyond_entry ? 0 : 1;
    page(Page::routes, numbered(tr("Routes"), routes) + "###routes");
    page(Page::tracks, numbered(tr("Tracks and sections"), sections_.size()) + "###tracks");
    if (everything_) {
        const auto theirs = static_cast<std::size_t>(std::count_if(bans().begin(), bans().end(), [&](const auto& b) { return b.station == id_; }));
        page(Page::aspects, std::string(tr("What signals show")) + "###aspects");
        page(Page::bans, (theirs ? numbered(tr("Bans"), theirs) : std::string(tr("Bans"))) + "###bans");
    }
    const auto everything = std::string(tr("Everything")) + "###everything";
    ui::same_line_if_fits(look::button_width(Icon::sliders, everything.c_str()));
    if (look::button(Icon::sliders, everything.c_str(), {.selected = everything_})) open(page_, !everything_);
    ui::same_line_if_fits(look::button_width(Icon::layers, tr("Layers"), {.menu = true}));
    layers_button();
    const auto room_now = ImGui::GetContentRegionAvail();
    const bool tall = room_now.y >= look::px(400.0f);
    if (page_ == Page::routes || page_ == Page::tracks) {
        const bool on = diagram_wanted_.value_or(tall);
        ui::same_line_if_fits(look::button_width(Icon::map, tr("Diagram")));
        if (look::button(Icon::map, tr("Diagram"), {.selected = on})) diagram_wanted_ = !on;
    }
    if (!message_.empty()) look::note(Icon::warning, message_.c_str());
    const auto room = ImGui::GetContentRegionAvail();
    ImGui::PushID(static_cast<int>(page_));
    if (page_ == Page::routes) draw_routes(room);
    else if (page_ == Page::tracks) draw_tracks(room);
    else if (page_ == Page::aspects) draw_aspects(room);
    else draw_bans(room);
    ImGui::PopID();
}

bool SignallingDetails::beside_fits(const ImVec2 room) { return room.x >= look::px(780.0f); }

void SignallingDetails::split(const ImVec2 room, const bool panel, const std::function<void(ImVec2)>& table, const std::function<void()>& beside) {
    if (!panel) return table(room);
    const float gap = ImGui::GetStyle().ItemSpacing.x;
    if (beside_fits(room)) {
        const float wide = std::clamp(room.x * 0.36f, look::px(320.0f), look::px(480.0f));
        table({room.x - wide - gap, room.y});
        ImGui::SameLine();
        if (ImGui::BeginChild("##panel", {wide, room.y}, ImGuiChildFlags_AlwaysUseWindowPadding | ImGuiChildFlags_Borders)) beside();
        ImGui::EndChild();
        return;
    }
    // One under the other, both in one scroll.
    if (ImGui::BeginChild("##both", room)) {
        table({0.0f, std::max(look::px(150.0f), room.y * 0.5f)});
        ImGui::Spacing();
        beside();
    }
    ImGui::EndChild();
}

diagram::LiveState SignallingDetails::live() const {
    diagram::LiveState out;
    for (const auto& [side, id] : {std::pair{"left", in().at(id_).left}, std::pair{"right", in().at(id_).right}})
        if (id != sg::StretchId::none)
            for (const auto& t : in().at(id).tracks) out.stretch_dir[side][t.name] = t.normal_dir;
    if (page_ != Page::routes || route_ == sg::RouteId::none || !layers_.route) return out;
    const auto& r = in().at(route_);
    for (const auto& w : r.switches)
        if (in().at(w.sw).station == id_) out.switches[in().at(w.sw).number] = {.position = w.minus ? diagram::SwitchPosition::minus : diagram::SwitchPosition::plus, .in_route = !w.flank};
    for (const auto& g : in().guards_of(route_))
        if (in().at(g.sw).station == id_) out.switches[in().at(g.sw).number] = {.position = g.minus ? diagram::SwitchPosition::minus : diagram::SwitchPosition::plus};
    out.routes = route_bands(in(), shapes_, route_);
    out.selected.push_back({diagram::PickKind::signal, in().at(r.start).name});
    return out;
}

void SignallingDetails::draw_diagram(const ImVec2 room) {
    const SignallingLook what{.layers = layers_, .route = page_ == Page::routes ? route_ : sg::RouteId::none, .section = page_ == Page::tracks ? section_ : sg::SectionId::none};
    const auto clicked = draw_station_diagram("##diagram", layout_, live(), room, [&](ImDrawList* list, const diagram::Geometry& geometry) { ground_.draw_on(list, geometry, shapes_, what); });
    if (!clicked) return;
    if (clicked->kind == diagram::PickKind::section) {
        const auto id = in().section(in().at(id_).name + ":" + clicked->key);
        if (id == sg::SectionId::none || in().at(id).station != id_) return;
        page_ = Page::tracks;
        look(id);
    } else if (clicked->kind == diagram::PickKind::signal && in().signal(in().at(id_).name + ":" + clicked->key) != sg::SignalId::none) {
        page_ = Page::routes;
        kinds_ = 0;
        find(clicked->key + " \xE2\x86\x92 ");
    }
}

std::optional<std::size_t> SignallingDetails::choose_one(const char* id, const std::string& now, const std::size_t count, const std::function<std::string(std::size_t)>& name) {
    std::optional<std::size_t> chosen;
    ImGui::SetNextWindowSizeConstraints({0.0f, 0.0f}, {look::px(560.0f), look::px(360.0f)});
    if (!ImGui::BeginCombo(id, now.c_str(), ImGuiComboFlags_HeightLargest)) return chosen;
    auto& pick = picks_[id];
    if (ImGui::IsWindowAppearing()) pick.find[0] = '\0';
    if (count > 12) (void)look::search_field("##find", tr("Search"), pick.find, sizeof pick.find);
    const auto find = core::fold_case(pick.find);
    std::vector<std::size_t> found;
    for (std::size_t i = 0; i < count; ++i)
        if (find.empty() || core::fold_case(name(i)).find(find) != std::string::npos) found.push_back(i);
    float wide = ImGui::GetContentRegionAvail().x;
    for (const auto i : found) wide = std::max(wide, text_width(name(i)));
    const float high = std::min(look::px(260.0f), static_cast<float>(std::max<std::size_t>(found.size(), 1)) * ImGui::GetTextLineHeightWithSpacing() + look::px(4.0f));
    if (ImGui::BeginChild("##list", {std::min(wide + look::px(20.0f), look::px(530.0f)), high}, ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar)) {
        if (found.empty()) look::hint(tr("Nothing found."));
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(found.size()));
        while (clipper.Step())
            for (int k = clipper.DisplayStart; k < clipper.DisplayEnd; ++k) {
                const auto i = found[static_cast<std::size_t>(k)];
                const auto text = name(i);
                ImGui::PushID(static_cast<int>(i));
                if (ImGui::Selectable(text.c_str(), text == now)) chosen = i;
                ImGui::PopID();
            }
    }
    ImGui::EndChild();
    if (chosen) ImGui::CloseCurrentPopup();
    ImGui::EndCombo();
    return chosen;
}

// --- The routes

void SignallingDetails::draw_routes(const ImVec2 room) {
    if (route_ == sg::RouteId::none && !rows_.empty()) route_ = rows_.front(), scroll_to_ = true;
    split(room, route_ != sg::RouteId::none, [&](const ImVec2 size) {
        const float wide = size.x > 0.0f ? size.x : ImGui::GetContentRegionAvail().x;
        const bool tall = size.y >= look::px(330.0f);
        const bool diagram = diagram_wanted_.value_or(tall);
        ImGui::BeginGroup();
        if (diagram && !tall) draw_diagram({wide, size.y});
        else {
            const float under = diagram ? size.y * 0.46f : 0.0f;
            route_table({wide, size.y - under - (diagram ? ImGui::GetStyle().ItemSpacing.y : 0.0f)});
            if (diagram) draw_diagram({wide, under});
        }
        ImGui::EndGroup();
    }, [&] { route_panel(); });
}

void SignallingDetails::route_table(const ImVec2 size) {
    const float top = ImGui::GetCursorPosY();
    const auto filter = [&](const int which, const char* text) {
        if (look::button(Icon::none, text, {.selected = kinds_ == which}) && kinds_ != which) kinds_ = which, refresh_rows();
        ImGui::SameLine();
    };
    const float find_wide = std::clamp(size.x * 0.3f, look::px(150.0f), look::px(320.0f));
    ImGui::SetNextItemWidth(find_wide);
    ImGui::BeginGroup();
    if (ImGui::BeginChild("##find_box", {find_wide, ImGui::GetFrameHeight()}))
        if (look::search_field("##find", tr("Н → 3 or 9-"), find_, sizeof find_)) refresh_rows();
    ImGui::EndChild();
    ImGui::EndGroup();
    ImGui::SameLine();
    filter(0, (std::string(tr("All")) + "##routes").c_str());
    filter(1, tr("Train routes"));
    filter(2, tr("Shunting routes"));
    const auto found = trf("%zu shown", rows_.size());
    ui::same_line_if_fits(text_width(found));
    ImGui::AlignTextToFramePadding();
    if (text_width(found) <= ImGui::GetContentRegionAvail().x) look::hint(found.c_str());
    else ImGui::NewLine();

    struct Row {
        std::string name, way, flank, beside, approach;
    };
    const auto row_of = [&](const sg::RouteId id) {
        const auto& r = in().at(id);
        Row row{.name = r.name, .way = way_shown(in(), r), .flank = {}, .beside = {}, .approach = {}};
        if (!everything_) return row;
        for (const auto& w : r.switches)
            if (w.flank) row.flank += (row.flank.empty() ? "" : " ") + lies(in().at(w.sw).number, w.minus);
        for (const auto& g : in().guards_of(id)) row.flank += (row.flank.empty() ? "" : " ") + lies(name_for(in(), r.station, g.sw), g.minus);
        for (const auto& b : in().beside_of(id)) row.beside += (row.beside.empty() ? "" : ", ") + in().at(b.section).name;
        row.approach = names_of(in(), in().at(r.start).approach);
        return row;
    };
    const int columns = everything_ ? 9 : 6;
    const auto flags = ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_ScrollX | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_PadOuterX | ImGuiTableFlags_BordersOuter;
    const float high = std::max(look::px(90.0f), size.y - (ImGui::GetCursorPosY() - top));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {ImGui::GetStyle().FramePadding.x, look::px(1.0f)});
    if (ImGui::BeginTable(everything_ ? "##routes_all" : "##routes", columns, flags, {size.x, high})) {
        // As wide as the widest row: the columns stay while the table scrolls.
        auto& widths = widths_.of;
        const char* names[9] = {tr("On"), tr("Route"), tr("Kind"), tr("km/h"), tr("Auto working"), tr("Flank"), tr("Free beside"), tr("Approach"), tr("Switches (of a route)")};
        // The switches last: of a long route they are wider than the window.
        const auto shown = [&](const std::size_t c) { return everything_ || c < 5 || c == 8; };
        if (widths_.rows != rows_seen_ || widths_.everything != everything_ || widths_.font != ImGui::GetFontSize()) {
            widths_ = {.rows = rows_seen_, .everything = everything_, .font = ImGui::GetFontSize()};
            for (std::size_t c = 0; c < widths.size(); ++c) widths[c] = text_width(names[c]);
            for (const auto id : rows_) {
                const auto row = row_of(id);
                const std::string* texts[] = {&row.name, nullptr, nullptr, nullptr, &row.flank, &row.beside, &row.approach, &row.way};
                for (std::size_t c = 1; c < widths.size(); ++c)
                    if (texts[c - 1]) widths[c] = std::max(widths[c], text_width(*texts[c - 1]));
            }
            for (const auto* kind : {tr("shunting"), tr("departure"), tr("reception")}) widths[2] = std::max(widths[2], text_width(kind));
            widths[0] = std::max(widths[0], ImGui::GetFrameHeight());
        }
        for (std::size_t c = 0; c < widths.size(); ++c)
            if (shown(c)) ImGui::TableSetupColumn(names[c], ImGuiTableColumnFlags_WidthFixed | ImGuiTableColumnFlags_NoResize, widths[c] + look::px(4.0f));
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableHeadersRow();
        const auto chosen_at = std::find(rows_.begin(), rows_.end(), route_) - rows_.begin();
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(rows_.size()));
        if (scroll_to_ && chosen_at < static_cast<std::ptrdiff_t>(rows_.size())) clipper.IncludeItemByIndex(static_cast<int>(chosen_at));
        while (clipper.Step())
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                const auto id = rows_[static_cast<std::size_t>(i)];
                const auto& r = in().at(id);
                const auto* edit = sg::route_edit(edits(), in(), id);
                const auto row = row_of(id);
                bool on = !edit || !edit->enabled || edit->enabled->set;
                ImGui::PushID(static_cast<int>(ix(id)));
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                if (ImGui::Checkbox("##on", &on)) later_ = [this, id, on] { (void)set_enabled(id, on); };
                const auto cell = [&](const std::string& text, const bool hand = false) {
                    ImGui::TableNextColumn();
                    ImGui::AlignTextToFramePadding();
                    ImGui::PushStyleColor(ImGuiCol_Text, !on ? look::colour::text_faint : hand ? look::colour::accent_text : look::colour::text);
                    ImGui::TextUnformatted(text.c_str());
                    ImGui::PopStyleColor();
                };
                ImGui::TableNextColumn();
                if (ImGui::Selectable("##row", id == route_, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap, {0.0f, ImGui::GetFrameHeight()})) {
                    route_ = id;
                    message_.clear();
                }
                if (scroll_to_ && id == route_) {
                    ImGui::SetScrollHereY(0.4f);
                    scroll_to_ = false;
                }
                if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) visit(id);
                ImGui::SameLine(0.0f, 0.0f);
                ImGui::AlignTextToFramePadding();
                ImGui::PushStyleColor(ImGuiCol_Text, !on ? look::colour::text_faint : edit ? look::colour::accent_text : look::colour::text);
                ImGui::TextUnformatted(row.name.c_str());
                ImGui::PopStyleColor();
                cell(kind_text(r));
                const auto derived = sg::derived_speed(in(), id);
                const bool own = edit && edit->speed;
                cell(own ? std::to_string(edit->speed->set) : derived ? std::to_string(*derived) : dash({}), own);
                cell(r.kind == sg::RouteKind::train ? tr("possible") : dash({}));
                if (everything_) {
                    cell(dash(row.flank), edit && (!edit->add.empty() || !edit->remove.empty()));
                    cell(dash(row.beside));
                    cell(dash(row.approach));
                }
                cell(dash(row.way));
                ImGui::PopID();
            }
        if (rows_.empty()) {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(1);
            look::hint(tr("Nothing found."));
        }
        ImGui::EndTable();
    }
    ImGui::PopStyleVar();
}

void SignallingDetails::route_panel() {
    if (route_ == sg::RouteId::none) return;
    const auto id = route_;
    const auto& r = in().at(id);
    const auto* edit = sg::route_edit(edits(), in(), id);
    if (apart_of_ != id) {
        apart_of_ = id;
        apart_.clear();
        for (const auto other : in().at(id_).routes)
            if (other != id && !in().at(other).beyond_entry && in().at(other).start != r.start && !in().switched_off(other))
                if (auto why = sg::apart_text(in(), id, other); !why.empty()) apart_.emplace_back(other, std::move(why));
        offers_ = sg::flank_offers(in(), id);
    }
    {
        const look::FontScope bold(look::Font::bold);
        ui::wrapped_text(r.name.c_str());
    }
    if (look::button(Icon::pin, tr("On the map"))) visit(id);
    ui::same_line_for(tr("Check the lights"));
    if (look::button(Icon::light, tr("Check the lights"), {.enabled = !in().switched_off(id)}) && try_out) later_ = [this, id] { try_out(id); };
    if (edit) {
        ui::same_line_for(tr("Take the found values"));
        if (look::button(Icon::undo, tr("Take the found values"))) later_ = [this, id] { (void)clear_route(id); };
    }
    const auto words = [](const std::string& text) { ui::wrapped_text(dash(text).c_str()); };
    look::begin_form("##route", 0.34f);
    bool on = !edit || !edit->enabled || edit->enabled->set;
    look::form_row(tr("Switched on"), !on);
    if (ImGui::Checkbox("##on", &on)) later_ = [this, id, on] { (void)set_enabled(id, on); };
    // The speed: what the lights ask for, or the author's own.
    const auto derived = sg::derived_speed(in(), id);
    const bool own = edit && edit->speed;
    const auto by_lights = derived ? trf("%d km/h, by the lights", *derived) : std::string(tr("no limit, by the lights"));
    look::form_row(tr("Speed"), own);
    if (ImGui::BeginCombo("##speed", own ? trf("%d km/h", edit->speed->set).c_str() : by_lights.c_str())) {
        if (ImGui::Selectable(by_lights.c_str(), !own) && own) later_ = [this, id] { (void)set_speed(id, std::nullopt); };
        for (const auto v : speeds)
            if (v != derived && ImGui::Selectable(trf("%d km/h", v).c_str(), own && edit->speed->set == v)) later_ = [this, id, v] { (void)set_speed(id, v); };
        ImGui::EndCombo();
    }
    look::form_row(tr("Switches (of a route)"));
    words(way_shown(in(), r));
    look::form_row(tr("Sections"));
    words(names_of(in(), r.sections));
    look::form_row(tr("Length"));
    words(length_text(ground_.length_of(id)));
    if (r.kind == sg::RouteKind::train) {
        look::form_row(tr("Auto working"));
        words(tr("possible"));
    }
    if (everything_) {
        look::form_row(tr("Approach"));
        words(names_of(in(), in().at(r.start).approach));
        // The flank switches: found, taken off, his own; the ones offered.
        const bool hand = edit && (!edit->add.empty() || !edit->remove.empty());
        look::form_row(tr("Flank switches"), hand);
        const auto position = [](const std::string& number, const bool minus) { return minus ? trf("%s in minus", number.c_str()) : trf("%s in plus", number.c_str()); };
        // The first line of a row of the form is on it, the next ones under it.
        bool any = false;
        const auto under = [&] {
            if (std::exchange(any, true)) look::form_row("");
        };
        const auto line = [&](const std::string& text, const char* origin, const char* action, const sg::SwitchId sw, const sg::FlankEdit to, const bool off = false) {
            under();
            ImGui::PushID(static_cast<int>(ix(sw)));
            ImGui::AlignTextToFramePadding();
            ImGui::PushStyleColor(ImGuiCol_Text, off ? look::colour::text_faint : look::colour::text);
            ui::wrapped_text((text + ", " + origin).c_str());
            ImGui::PopStyleColor();
            if (action) {
                ui::same_line_for(action);
                if (look::button(Icon::none, action, {.quiet = true})) later_ = [this, id, sw, to] { (void)set_flank(id, sw, to); };
            }
            ImGui::PopID();
        };
        for (const auto& w : r.switches)
            if (w.flank) line(position(in().at(w.sw).number, w.minus), tr("of its crossover"), nullptr, w.sw, sg::FlankEdit::as_found);
        std::set<std::string> told;
        for (const auto& g : in().guards_found(id)) {
            const auto name = name_for(in(), r.station, g.sw);
            const bool removed = edit && std::any_of(edit->remove.begin(), edit->remove.end(), [&](const auto& f) { return f.sw == name; });
            line(position(name, g.minus), removed ? tr("taken off by hand") : tr("found (a switch)"), removed ? tr("Give back") : tr("Take off"), g.sw, removed ? sg::FlankEdit::as_found : sg::FlankEdit::remove, removed);
            told.insert(name);
        }
        if (edit)
            for (const auto& f : edit->add)
                for (const auto sw : in().at(r.station).switches)
                    if (name_for(in(), r.station, sw) == f.sw && told.insert(f.sw).second) line(position(f.sw, f.minus), tr("set by hand (a switch)"), tr("Take off"), sw, sg::FlankEdit::as_found);
        for (const auto& o : offers_) {
            const auto name = name_for(in(), r.station, o.sw);
            if (told.contains(name) || (edit && std::any_of(edit->add.begin(), edit->add.end(), [&](const auto& f) { return f.sw == name; }))) continue;
            line(position(name, o.minus), o.lost == 0 ? tr("offered") : trf("offered; keeps out routes: %zu", o.lost).c_str(), tr("Use it"), o.sw, o.minus ? sg::FlankEdit::add_minus : sg::FlankEdit::add_plus, true);
            told.insert(name);
        }
        if (!any) words({}), any = true;
        // Any other of the station's.
        std::vector<std::pair<sg::SwitchId, bool>> others;
        for (const auto sw : in().at(id_).switches)
            if (std::none_of(r.switches.begin(), r.switches.end(), [&](const auto& w) { return w.sw == sw; }) && !told.contains(in().at(sw).number)) others.insert(others.end(), {{sw, false}, {sw, true}});
        if (!others.empty()) {
            under();
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (const auto k = choose_one("##add_flank", tr("Add..."), others.size(), [&](const std::size_t i) { return position(in().at(others[i].first).number, others[i].second); }))
                later_ = [this, id, w = others[*k]] { (void)set_flank(id, w.first, w.second ? sg::FlankEdit::add_minus : sg::FlankEdit::add_plus); };
        }
        look::form_row(tr("Free beside"));
        any = false;
        for (const auto& b : in().beside_of(id)) {
            under();
            ui::wrapped_text(trf("%s, at switch %s", in().at(b.section).name.c_str(), in().at(b.at).number.c_str()).c_str());
        }
        for (const auto& t : result_->line->report.tight_joints)
            if (!t.taken && t.section != sg::SectionId::none && std::any_of(r.switches.begin(), r.switches.end(), [&](const auto& w) { return !w.flank && w.sw == t.sw && w.minus != t.minus; })) {
                under();
                ui::wrapped_hint(trf("%s, at switch %s: near, not looked at", in().at(t.section).name.c_str(), in().at(t.sw).number.c_str()).c_str());
            }
        if (!any) words({});
        if (const auto theirs = in().bans_of(id); !theirs.empty()) {
            look::form_row(tr("Bans"), true);
            any = false;
            for (const auto b : theirs) under(), ui::wrapped_text(in().at(b).text.c_str());
        }
    }
    look::end_form();
    if (look::begin_card("##apart", trf("Not together with it: %zu", apart_.size()).c_str(), Icon::none, false)) {
        if (ImGui::BeginTable("##apart", 2, ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingStretchProp)) {
            for (const auto& [other, why] : apart_) {
                ImGui::PushID(static_cast<int>(ix(other)));
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                if (ImGui::Selectable("##go", false, ImGuiSelectableFlags_SpanAllColumns)) later_ = [this, other = other] { look(other); };
                ImGui::SameLine(0.0f, 0.0f);
                ui::wrapped_text(in().at(other).name.c_str());
                ImGui::TableNextColumn();
                ui::wrapped_hint(why.c_str());
                ImGui::PopID();
            }
            ImGui::EndTable();
        }
    }
    look::end_card();
}

// --- The tracks and the sections

void SignallingDetails::draw_tracks(const ImVec2 room) {
    if (section_ == sg::SectionId::none && !sections_.empty()) section_ = sections_.front(), scroll_to_ = true;
    split(room, section_ != sg::SectionId::none, [&](const ImVec2 size) {
        const float wide = size.x > 0.0f ? size.x : ImGui::GetContentRegionAvail().x;
        const bool tall = size.y >= look::px(330.0f);
        const bool diagram = diagram_wanted_.value_or(tall);
        ImGui::BeginGroup();
        if (diagram && !tall) draw_diagram({wide, size.y});
        else {
            const float under = diagram ? size.y * 0.5f : 0.0f;
            section_table({wide, size.y - under - (diagram ? ImGui::GetStyle().ItemSpacing.y : 0.0f)});
            if (diagram) draw_diagram({wide, under});
        }
        ImGui::EndGroup();
    }, [&] { section_panel(); });
}

void SignallingDetails::section_table(const ImVec2 size) {
    const int columns = everything_ ? 6 : 5;
    const char* names[6] = {tr("Section"), tr("What it is"), tr("Switches (of a route)"), tr("Length"), tr("For whom"), tr("Codes")};
    const auto flags = ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_ScrollX | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_PadOuterX | ImGuiTableFlags_BordersOuter;
    if (!ImGui::BeginTable(everything_ ? "##sections_all" : "##sections", columns, flags, {size.x, std::max(look::px(90.0f), size.y)})) return;
    const auto row_of = [&](const sg::SectionId id) {
        const auto& s = in().at(id);
        std::string switches;
        for (const auto w : s.switches) switches += (switches.empty() ? "" : ", ") + in().at(w).number;
        const auto* edit = sg::track_edit(edits(), in(), id);
        const bool track = s.kind == sg::SectionKind::track;
        const bool coded = edit && edit->coded ? edit->coded->set : track && coded_.at(id);
        return std::array<std::string, 6>{s.name, kind_text(s), dash(switches), length_text(length_of(in(), s)), track ? edit && edit->use ? sg::use_text(*edit->use) : std::string(tr("any (trains)")) : dash({}), track ? coded ? tr("yes") : tr("no") : dash({})};
    };
    auto& rows = section_rows_;
    if (section_rows_of_ != std::pair{result_.get(), data_.revision()}) {
        section_rows_of_ = {result_.get(), data_.revision()};
        rows.clear();
        for (const auto id : sections_) rows.push_back(row_of(id));
    }
    for (int c = 0; c < columns; ++c) {
        float wide = text_width(names[c]);
        for (const auto& row : rows) wide = std::max(wide, text_width(row[static_cast<std::size_t>(c)]));
        ImGui::TableSetupColumn(names[c], ImGuiTableColumnFlags_WidthFixed | ImGuiTableColumnFlags_NoResize, wide + look::px(6.0f));
    }
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableHeadersRow();
    for (std::size_t i = 0; i < sections_.size(); ++i) {
        const auto id = sections_[i];
        const auto* edit = sg::track_edit(edits(), in(), id);
        ImGui::PushID(static_cast<int>(i));
        ImGui::TableNextRow();
        for (int c = 0; c < columns; ++c) {
            ImGui::TableNextColumn();
            if (c == 0) {
                if (ImGui::Selectable("##row", id == section_, ImGuiSelectableFlags_SpanAllColumns)) {
                    section_ = id;
                    message_.clear();
                }
                if (scroll_to_ && id == section_) {
                    ImGui::SetScrollHereY(0.4f);
                    scroll_to_ = false;
                }
                if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) visit(id);
                ImGui::SameLine(0.0f, 0.0f);
            }
            const bool hand = edit && ((c == 0) || (c == 4 && edit->use) || (c == 5 && edit->coded));
            ImGui::PushStyleColor(ImGuiCol_Text, hand ? look::colour::accent_text : look::colour::text);
            ImGui::TextUnformatted(rows[i][static_cast<std::size_t>(c)].c_str());
            ImGui::PopStyleColor();
        }
        ImGui::PopID();
    }
    ImGui::EndTable();
}

void SignallingDetails::section_panel() {
    if (section_ == sg::SectionId::none) return;
    const auto id = section_;
    const auto& s = in().at(id);
    {
        const look::FontScope bold(look::Font::bold);
        ui::wrapped_text(s.name.c_str());
    }
    if (look::button(Icon::pin, tr("On the map"))) visit(id);
    look::begin_form("##section", 0.34f);
    look::form_row(tr("What it is"));
    ui::wrapped_text(kind_text(s));
    look::form_row(tr("Length"));
    ui::wrapped_text(length_text(length_of(in(), s)).c_str());
    if (!s.switches.empty()) {
        look::form_row(tr("Switches (of a route)"));
        std::string list;
        for (const auto w : s.switches) list += (list.empty() ? "" : ", ") + in().at(w).number;
        ui::wrapped_text(list.c_str());
    }
    std::vector<sg::SignalId> masts;
    for (const auto g : in().at(id_).signals)
        if (in().at(g).behind == id) masts.push_back(g);
    look::form_row(tr("Signals from it"));
    ui::wrapped_text(dash(names_of(in(), masts)).c_str());
    std::size_t over = 0;
    for (const auto route : in().at(id_).routes) over += std::find(in().at(route).sections.begin(), in().at(route).sections.end(), id) != in().at(route).sections.end() ? 1 : 0;
    look::form_row(tr("Routes over it"));
    ui::wrapped_text(std::to_string(over).c_str());
    if (s.kind == sg::SectionKind::track) {
        const auto* edit = sg::track_edit(edits(), in(), id);
        const std::uint8_t use = edit && edit->use ? *edit->use : std::uint8_t{0};
        look::form_row(tr("For whom"), use != 0);
        for (std::size_t i = 0; i < std::size(uses); ++i) {
            const char* labels[] = {tr("freight (trains)"), tr("passenger (trains)"), tr("suburban (trains)"), tr("shunting (moves)")};
            bool on = (use & uses[i]) != 0;
            if (i > 0) look::form_row("");
            if (look::checkbox(labels[i], &on)) later_ = [this, id, next = static_cast<std::uint8_t>(on ? use | uses[i] : use & ~uses[i])] { (void)set_use(id, next); };
        }
        if (use == 0) {
            look::form_row("");
            look::hint(tr("nothing chosen: for any"));
        }
        if (everything_) {
            const bool found = coded_.at(id);
            const bool own = edit && edit->coded;
            look::form_row(tr("Codes in the rails"), own);
            const auto as_found = found ? tr("yes, as found") : tr("no, as found");
            if (ImGui::BeginCombo("##coded", own ? edit->coded->set ? tr("yes") : tr("no") : as_found)) {
                if (ImGui::Selectable(as_found, !own) && own) later_ = [this, id] { (void)set_coded(id, std::nullopt); };
                if (ImGui::Selectable(found ? tr("no") : tr("yes"), own) && !own) later_ = [this, id, found] { (void)set_coded(id, !found); };
                ImGui::EndCombo();
            }
        }
    }
    look::end_form();
}

// --- What the signals show

void SignallingDetails::draw_aspects(const ImVec2 room) {
    if (!shown_) shown_ = shown_at(in(), id_);
    if (!ImGui::BeginChild("##aspects", room)) return ImGui::EndChild();
    // Do the map's masts have the lamps: the check of the station's.
    if (!result_->stage.signals) look::note(Icon::info, result_->stage.note.c_str(), look::Tone::neutral);
    else if (const auto& missing = lamps_missing(); missing.empty()) look::note(Icon::check, tr("Every mast has the lamps for what its signal shows."), look::Tone::good);
    else if (missing.size() <= 2)
        for (const auto& what : missing) look::note(Icon::warning, what.c_str());
    else {
        // Many of them would leave the table no room.
        if (look::begin_card("##lamps", trf("Masts without the lamps they need: %zu", masts_missing_).c_str(), Icon::warning, false))
            for (const auto& what : missing) look::note(Icon::warning, what.c_str());
        look::end_card();
    }
    if (!data_.aspects().empty())
        for (const auto& note : data_.aspect_notes()) look::note(Icon::info, (data_.aspects() + ": " + note).c_str(), look::Tone::neutral);
    const float high = std::max(look::px(160.0f), ImGui::GetContentRegionAvail().y);
    const auto flags = ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_PadOuterX | ImGuiTableFlags_BordersOuter | ImGuiTableFlags_SizingStretchProp;
    if (ImGui::BeginTable("##shown", 5, flags, {0.0f, high})) {
        ImGui::TableSetupColumn(tr("Signal"), ImGuiTableColumnFlags_WidthStretch, 0.6f);
        ImGui::TableSetupColumn(tr("Where to"), ImGuiTableColumnFlags_WidthStretch, 1.4f);
        ImGui::TableSetupColumn(tr("The next one is closed"), ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableSetupColumn(tr("The next one asks for less speed"), ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableSetupColumn(tr("The next one is open"), ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableSetupScrollFreeze(0, 1);
        // The heads' words wrap as the others.
        ImGui::TableNextRow(ImGuiTableRowFlags_Headers);
        for (int c = 0; c < 5; ++c) {
            ImGui::TableNextColumn();
            ui::wrapped_text(ImGui::TableGetColumnName(c));
        }
        auto last = sg::SignalId::none;
        for (const auto& s : *shown_) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            if (s.signal != last) {
                const look::FontScope bold(look::Font::bold);
                ui::wrapped_text(in().at(s.signal).name.c_str());
            }
            last = s.signal;
            ImGui::TableNextColumn();
            std::vector<std::string> ends;
            for (const auto id : s.routes) {
                const auto name = sg::plain_name(in(), in().at(id));
                const auto arrow = name.find("\xE2\x86\x92 ");
                auto end = arrow == std::string::npos ? name : name.substr(arrow + 4);
                if (std::find(ends.begin(), ends.end(), end) == ends.end()) ends.push_back(std::move(end));
            }
            std::string text;
            for (const auto& end : ends) text += (text.empty() ? "" : ", ") + end;
            ui::wrapped_text(text.c_str());
            for (const auto aspect : {s.closed, s.reduced, s.open}) {
                ImGui::TableNextColumn();
                ui::wrapped_text(sg::aspect_text(aspect).c_str());
                if (s.alone) break; // the same whatever is ahead
            }
        }
        ImGui::EndTable();
    }
    ImGui::EndChild();
}

// --- The bans

void SignallingDetails::open_ban(const std::optional<std::size_t> at) {
    draft_.reset();
    message_.clear();
    if (at && *at >= bans().size()) return;
    draft_ = Draft{};
    if (at) {
        const auto& row = bans()[*at];
        draft_->at = at;
        draft_->was = row.edit;
        if (row.ban) draft_->ban = *row.ban;
        else draft_->ban.text = row.edit.text;
    }
    if (draft_->ban.when.empty()) draft_->ban.when.push_back({});
}

void SignallingDetails::draw_bans(const ImVec2 room) {
    // Undone, taken off elsewhere: the form's ban has another place in the list, or none.
    if (draft_ && draft_->at) {
        const auto& all = edits().bans;
        if (*draft_->at >= all.size() || !(all[*draft_->at] == draft_->was)) {
            const auto it = std::find(all.begin(), all.end(), draft_->was);
            if (it == all.end()) draft_.reset();
            else draft_->at = static_cast<std::size_t>(it - all.begin());
        }
    }
    // No room for both: the form by itself, till it is closed.
    if (draft_ && !beside_fits(room)) {
        if (ImGui::BeginChild("##form", room)) ban_panel();
        ImGui::EndChild();
        return;
    }
    split(room, draft_.has_value(), [&](const ImVec2 size) {
        if (!ImGui::BeginChild("##bans", size)) return ImGui::EndChild();
        if (look::button(Icon::plus, tr("Add a ban"), {.primary = !draft_, .enabled = !draft_})) later_ = [this] { open_ban(std::nullopt); };
        bool any = false;
        const auto& rows = bans();
        if (std::any_of(rows.begin(), rows.end(), [&](const BanRow& b) { return b.station == id_; }) && ImGui::BeginTable("##bans", 3, ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_RowBg | ImGuiTableFlags_PadOuterX | ImGuiTableFlags_SizingStretchProp)) {
            any = true;
            ImGui::TableSetupColumn(tr("Do not open"), ImGuiTableColumnFlags_WidthStretch, 0.8f);
            ImGui::TableSetupColumn(tr("if"), ImGuiTableColumnFlags_WidthStretch, 1.4f);
            ImGui::TableSetupColumn(tr("Why"), ImGuiTableColumnFlags_WidthStretch, 1.4f);
            ImGui::TableHeadersRow();
            for (const auto& row : rows) {
                if (row.station != id_) continue;
                ImGui::PushID(static_cast<int>(row.at));
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                const auto name = row.ban ? row.ban->route != sg::RouteId::none ? in().at(row.ban->route).name : in().at(row.ban->signal).name : row.edit.signal.empty() ? row.edit.route : row.edit.signal;
                std::string when;
                if (row.ban)
                    for (const auto& w : row.ban->when) when += (when.empty() ? "" : "\n") + sg::condition_text(w, in());
                else when = row.problem;
                // The row is as high as its longest cell: known a frame later, by what the last one took.
                const auto at = ImGui::GetCursorPosY();
                const bool chosen = draft_ && draft_->at == row.at;
                float& high = *ImGui::GetStateStorage()->GetFloatRef(ImGui::GetID("##high"), ImGui::GetTextLineHeight());
                if (ImGui::Selectable("##row", chosen, ImGuiSelectableFlags_SpanAllColumns, {0.0f, high}) && !chosen) later_ = [this, k = row.at] { open_ban(k); };
                ImGui::SameLine(0.0f, 0.0f);
                high = ImGui::GetTextLineHeight();
                const auto cell = [&](const std::string& text, const ImVec4& colour) {
                    ImGui::PushStyleColor(ImGuiCol_Text, colour);
                    ui::wrapped_text(text.c_str());
                    ImGui::PopStyleColor();
                    high = std::max(high, ImGui::GetCursorPosY() - at - ImGui::GetStyle().ItemSpacing.y);
                };
                cell(name, look::colour::text);
                ImGui::TableNextColumn();
                cell(when, row.ban ? look::colour::text : look::colour::warn);
                ImGui::TableNextColumn();
                cell(row.edit.text, look::colour::text);
                ImGui::PopID();
            }
            ImGui::EndTable();
        }
        if (!any && !draft_) look::empty_state(Icon::lock, tr("No bans here"), tr("A ban keeps a signal closed while something is so, and says why."));
        ImGui::EndChild();
    }, [&] { ban_panel(); });
}

bool SignallingDetails::condition_row(sg::AuthorRules::When& when) {
    bool keep = true;
    const float cross = look::button_width(Icon::close, "##off", {.quiet = true}) + ImGui::GetStyle().ItemSpacing.x;
    ImGui::SetNextItemWidth(-cross);
    if (ImGui::BeginCombo("##what", what_text(when.what))) {
        for (const auto what : whats)
            if (ImGui::Selectable(what_text(what), when.what == what) && when.what != what) {
                when = {};
                when.what = what;
            }
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    if (look::button(Icon::close, "##off", {.quiet = true})) keep = false;
    // Everything of the station it could be about, in the very words the dispatcher will read.
    std::vector<sg::AuthorRules::When> all;
    const auto& of = in().at(id_);
    if (when.what == What::occupied) {
        for (const auto s : sections_) all.push_back({.what = when.what, .section = s});
        for (const auto id : in().stretches_of(id_))
            for (const auto& t : in().at(id).tracks)
                for (const auto s : t.sections) all.push_back({.what = when.what, .section = s});
    } else if (when.what == What::position) {
        for (const auto sw : of.switches)
            for (const bool minus : {false, true}) all.push_back({.what = when.what, .sw = sw, .minus = minus});
    } else if (when.what == What::route_set) {
        for (const auto id : of.routes)
            if (!in().at(id).beyond_entry && in().at(id).start != draft_->ban.signal) all.push_back({.what = when.what, .route = id});
    } else {
        for (const auto id : in().stretches_of(id_))
            for (std::size_t k = 0; k < in().at(id).tracks.size(); ++k)
                for (const int dir : {1, -1}) all.push_back({.what = when.what, .stretch = id, .track = static_cast<std::uint8_t>(k), .dir = static_cast<std::int8_t>(dir)});
    }
    look::form_row("");
    ImGui::SetNextItemWidth(-cross);
    if (const auto k = choose_one("##object", whole(when) ? sg::condition_text(when, in()) : std::string(tr("choose...")), all.size(), [&](const std::size_t i) { return sg::condition_text(all[i], in()); })) when = all[*k];
    return keep;
}

void SignallingDetails::ban_panel() {
    if (!draft_) return;
    auto& ban = draft_->ban;
    {
        const look::FontScope bold(look::Font::bold);
        ui::wrapped_text(tr("Do not open the signal while..."));
    }
    std::vector<sg::SignalId> signals;
    for (const auto id : in().at(id_).signals)
        if (std::any_of(in().at(id_).routes.begin(), in().at(id_).routes.end(), [&](const auto r) { return in().at(r).start == id; })) signals.push_back(id);
    look::begin_form("##ban", 0.28f);
    look::form_row(tr("Signal"));
    if (const auto k = choose_one("##signal", ban.signal != sg::SignalId::none ? in().at(ban.signal).name : std::string(tr("choose...")), signals.size(), [&](const std::size_t i) { return in().at(signals[i]).name; })) {
        ban.signal = signals[*k];
        ban.route = sg::RouteId::none;
    }
    if (ban.signal != sg::SignalId::none) {
        std::vector<sg::RouteId> routes{sg::RouteId::none};
        for (const auto r : in().routes_from(ban.signal)) routes.push_back(r);
        const auto name = [&](const sg::RouteId r) { return r == sg::RouteId::none ? std::string(tr("by any route")) : in().at(r).name; };
        look::form_row(tr("Route"));
        if (const auto k = choose_one("##route", name(ban.route), routes.size(), [&](const std::size_t i) { return name(routes[i]); })) ban.route = routes[*k];
    }
    std::optional<std::size_t> off;
    for (std::size_t i = 0; i < ban.when.size(); ++i) {
        look::form_row(i == 0 ? tr("While") : tr("and"));
        ImGui::PushID(static_cast<int>(i));
        if (!condition_row(ban.when[i])) off = i;
        ImGui::PopID();
    }
    if (off && ban.when.size() > 1) ban.when.erase(ban.when.begin() + static_cast<std::ptrdiff_t>(*off));
    else if (off) ban.when.front() = {};
    if (ban.when.size() < 8 && whole(ban.when.back())) {
        look::form_row("");
        if (look::button(Icon::plus, tr("One more condition"), {.quiet = true})) ban.when.push_back({});
    }
    look::form_row(tr("Why"));
    char text[801];
    std::snprintf(text, sizeof text, "%s", ban.text.c_str());
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::InputTextWithHint("##why", tr("the dispatcher reads this"), text, sizeof text)) ban.text = text;
    look::end_form();
    if (!draft_->error.empty()) look::note(Icon::warning, draft_->error.c_str());
    const bool ready = ban.signal != sg::SignalId::none && !ban.text.empty() && std::all_of(ban.when.begin(), ban.when.end(), whole);
    if (look::button(Icon::check, tr("Keep the ban"), {.primary = true, .enabled = ready}))
        later_ = [this] {
            if (!draft_) return;
            draft_->error = set_ban(draft_->ban, draft_->at);
            message_.clear();
            if (draft_->error.empty()) draft_.reset();
        };
    ui::same_line_for(tr("Cancel"));
    if (look::button(Icon::none, tr("Cancel"))) later_ = [this] { draft_.reset(); };
    if (draft_->at) {
        ui::same_line_for(tr("Take the ban off"));
        if (look::button(Icon::trash, tr("Take the ban off")))
            later_ = [this] {
                if (draft_ && draft_->at && drop_ban(*draft_->at).empty()) draft_.reset();
            };
    }
}

// --- On the map

void SignallingDetails::draw_in_picture(const ImVec2 pos, const ImVec2 size) const {
    if (!ready() || !state_ || !state_->edit_camera.valid) return;
    const auto picture = picture_of(state_->edit_camera, pos, size);
    auto* list = ImGui::GetWindowDrawList();
    list->PushClipRect(pos, {pos.x + size.x, pos.y + size.y}, true);
    ground_.draw(list, picture, {.layers = layers_, .route = page_ == Page::routes ? route_ : sg::RouteId::none, .section = page_ == Page::tracks ? section_ : sg::SectionId::none});
    list->PopClipRect();
}

} // namespace openrts::editor
