// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "signalling_check.hpp"

#include "track_object_common.hpp"
#include "track_tools.hpp"

#include "signalling_lights.hpp" // server/src

#include <openrts/scene/scene.hpp>
#include <openrts/signalling/case_file.hpp>
#include <openrts/signalling/crossing_watch.hpp>
#include <openrts/signalling/lights.hpp>
#include <openrts/signalling/variants.hpp>
#include <openrts/track/items.hpp>
#include <openrts/ui/layout.hpp>
#include <openrts/ui/look.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <cmath>
#include <set>

namespace openrts::editor {

namespace sg = signalling;
namespace look = ui::look;
using namespace objects_common;
using sg::ix;
using ui::tr;
using ui::trf;

namespace {

constexpr double track_reach = 15.0; // m from the click to the track meant
constexpr double way_drawn_within = 4000.0;
constexpr ImU32 way_colour = IM_COL32(70, 214, 110, 235);
constexpr ImU32 way_shunting = IM_COL32(240, 208, 84, 235);

diagram::Aspect aspect_of(const sg::Aspect a) {
    switch (a) {
    case sg::Aspect::red: return diagram::Aspect::red;
    case sg::Aspect::yellow: return diagram::Aspect::yellow;
    case sg::Aspect::two_yellow: return diagram::Aspect::two_yellow;
    case sg::Aspect::two_yellow_flashing: return diagram::Aspect::yellow_flashing_yellow;
    case sg::Aspect::green: return diagram::Aspect::green;
    case sg::Aspect::white: return diagram::Aspect::white;
    case sg::Aspect::blue: return diagram::Aspect::blue;
    case sg::Aspect::invitation: return diagram::Aspect::invitation;
    case sg::Aspect::off: return diagram::Aspect::off;
    case sg::Aspect::yellow_flashing: return diagram::Aspect::yellow_flashing;
    case sg::Aspect::yellow_white: return diagram::Aspect::yellow_white;
    case sg::Aspect::green_white: return diagram::Aspect::green_white;
    case sg::Aspect::two_yellow_white: return diagram::Aspect::two_yellow_white;
    case sg::Aspect::two_yellow_flashing_white: return diagram::Aspect::yellow_flashing_yellow_white;
    case sg::Aspect::three_yellow: return diagram::Aspect::three_yellow;
    case sg::Aspect::yellow_green: return diagram::Aspect::yellow_green;
    }
    return diagram::Aspect::red;
}

// A mast's lenses by its lamps' colours, the top one first.
std::string lenses_of(const std::vector<server::RouteMasts::Head>& heads, const simulation::SignalSystem& signals) {
    std::string out;
    const auto& config = signals.config();
    for (const auto& h : heads) {
        const auto* type = signals.heads()[h.head].type;
        if (h.indicator || !type) continue;
        std::vector<std::pair<float, const char*>> lamps;
        for (const auto& light : type->lights) {
            if (light.position[1] <= 0.0f) continue;
            const auto* colour = config.find_colour(light.colour);
            const auto seen = colour ? simulation::light_colour(colour->argb) : std::nullopt;
            if (!seen) continue;
            using C = simulation::LightColour;
            const char* lens = *seen == C::red ? "К" : *seen == C::yellow ? "Ж" : *seen == C::green ? "З" : *seen == C::white ? "Б" : *seen == C::blue ? "С" : nullptr;
            if (lens) lamps.emplace_back(-light.position[1], lens);
        }
        std::stable_sort(lamps.begin(), lamps.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        // (A head of figures, of a stripe's rows: no lenses to draw one by one.)
        if (lamps.size() > 6) return {};
        for (const auto& lamp : lamps) out += lamp.second;
        break; // the others stand for the same lenses, a way each
    }
    return out;
}

glm::dvec3 metres_of(const simulation::TrackPoint& p) { return {p.tile_x * tile_size + p.x, p.y, p.tile_z * tile_size + p.z}; }

} // namespace

SignallingCheck::SignallingCheck() = default;
SignallingCheck::~SignallingCheck() = default;

void SignallingCheck::choose(const std::string& station) {
    if (station == station_) return;
    station_ = station;
    ahead_ = 1;
    message_.clear();
    lights_.reset();
    trial_.reset();
    stage_ = {};
    result_.reset();
    has_mouse_ = false;
    if (shown_ && bridge_ && bridge_->show_signals) bridge_->show_signals(nullptr);
    shown_ = false;
}

void SignallingCheck::update(const TrackFrame& frame, const std::shared_ptr<const SignallingResult>& result) {
    bridge_ = frame.bridge;
    state_ = frame.frame;
    world_ = frame.world;
    if (station_.empty()) return;
    if (!world_ || !world_->active()) return choose({});
    if (result && result != result_ && result->line && result->stage.station == station_) {
        // The same signal, the same way, by their names.
        const auto* before = result_ && trial_ ? result_->line->infra.get() : nullptr;
        const auto start = before && trial_->start() != sg::SignalId::none ? before->at(trial_->start()).key : std::string();
        const auto route = before && trial_->route() != sg::RouteId::none ? before->at(trial_->route()).key : std::string();
        lights_.reset();
        trial_.reset();
        result_ = result;
        stage_ = result->stage;
        const auto& line = *result->line;
        std::size_t at = 0;
        while (at < line.stations.stations.size() && line.stations.stations[at].key != station_) ++at;
        id_ = at < line.binding.stations.size() ? line.binding.stations[at] : sg::StationId::none;
        if (id_ == sg::StationId::none) return choose({});
        trial_ = std::make_unique<sg::SignalTrial>(result->line);
        layout_ = sg::console_layout(line, at);
        shapes_ = sg::console_shapes(line, at);
        ground_.build(*result, id_);
        // A signal that can show two yellows is drawn with two yellow lenses, as on a console.
        for (auto& g : layout_.signals)
            if (const auto drawn = line.infra->signal(line.infra->at(id_).name + ":" + g.name); drawn != sg::SignalId::none) g.lenses = sg::lenses_shown(*line.infra, drawn);
        masts_.clear();
        std::map<std::uint32_t, scene::ObjectId> object_of; // by the signal's item
        for (std::size_t i = 0; i < line.track.signals.size() && i < result->objects.size(); ++i)
            for (const auto item : line.track.signals[i].items) object_of.emplace(item, result->objects[i]);
        for (const auto id : line.infra->at(id_).signals)
            for (const auto item : line.binding.signal_items[ix(id)]) {
                const auto it = object_of.find(item);
                const auto* object = it != object_of.end() && it->second ? world_->find({SceneKey::track_scene(), it->second}) : nullptr;
                if (!object) continue;
                masts_.push_back({id, object->transform().position});
                break;
            }
        if (!start.empty())
            if (const auto same = line.infra->signal(start); same != sg::SignalId::none) {
                look(same);
                if (const auto way = route.empty() ? sg::RouteId::none : line.infra->route(route); way != sg::RouteId::none) (void)set(way);
            }
        if (trial_->start() == sg::SignalId::none) look(sg::SignalId::none);
        find_lenses();
    }
    if (stage_.signals && shown_) stage_.signals->update({}, 1.0 / 60.0); // the flashing ones
}

sg::SignalId SignallingCheck::signal(const std::string& letter) const {
    if (!trial_) return sg::SignalId::none;
    const auto& in = *trial_->line().infra;
    if (const auto whole = in.signal(letter); whole != sg::SignalId::none) return whole;
    return in.signal(in.at(id_).name + ":" + letter);
}

void SignallingCheck::look(const sg::SignalId signal) {
    if (!trial_) return;
    message_.clear();
    lights_.reset(); // (they hold to the trial's world, another one after this)
    trial_->look(signal);
    refresh();
}

std::string SignallingCheck::set(const sg::RouteId route) {
    if (!trial_) return tr("The station is not ready yet.");
    message_.clear();
    lights_.reset();
    trial_->set_ahead(ahead_);
    if (!trial_->set(route)) message_ = trial_->error();
    refresh();
    return message_;
}

std::string SignallingCheck::set_to(const std::uint32_t edge) {
    if (!trial_) return tr("The station is not ready yet.");
    if (trial_->start() == sg::SignalId::none) return message_ = tr("First the signal, then the track.");
    const auto route = trial_->route_to(trial_->start(), edge);
    if (route == sg::RouteId::none) return message_ = trf("No route leads there from %s.", trial_->line().infra->at(trial_->start()).name.c_str());
    return set(route);
}

void SignallingCheck::set_ahead(const int blocks) {
    ahead_ = std::clamp(blocks, 0, 3);
    if (!trial_) return;
    lights_.reset();
    trial_->set_ahead(ahead_);
    refresh();
}

const std::string& SignallingCheck::note() const { return stage_.note; }

std::optional<sg::MastLights> SignallingCheck::picture(const sg::SignalId signal) const {
    if (!trial_ || !trial_->world() || !stage_.signals) return std::nullopt;
    server::RouteMasts masts(*trial_->world(), trial_->line().binding, *stage_.signals);
    for (auto& mast : masts.masts())
        if (mast.id == signal) {
            masts.follow(mast);
            return masts.picture(mast);
        }
    return std::nullopt;
}

std::string SignallingCheck::lamps(const sg::SignalId signal) const {
    const auto lit = picture(signal);
    return lit ? sg::lights_text(*lit) : std::string();
}

std::string SignallingCheck::lamps_instead(const sg::SignalId signal) const {
    const auto lit = picture(signal);
    if (!lit || *lit == sg::lights_of(trial_->world()->state().signals[ix(signal)].shown)) return {};
    return sg::lights_text(*lit);
}

std::string SignallingCheck::lenses(const sg::SignalId signal) const {
    const auto& known = trial_->line().infra->at(signal).lenses;
    const auto it = known.empty() ? lenses_.find(signal) : lenses_.end();
    return it != lenses_.end() ? it->second : known;
}

// Those of the station's signals whose names are not RTS's, onto the diagram too.
void SignallingCheck::find_lenses() {
    lenses_.clear();
    if (!trial_ || !trial_->world() || !stage_.signals) return;
    const auto& in = *trial_->line().infra;
    const server::RouteMasts masts(*trial_->world(), trial_->line().binding, *stage_.signals);
    for (const auto& mast : masts.masts())
        if (in.at(mast.id).station == id_ && in.at(mast.id).lenses.empty())
            if (auto theirs = lenses_of(mast.heads, *stage_.signals); !theirs.empty()) lenses_.emplace(mast.id, std::move(theirs));
    for (auto& g : layout_.signals)
        if (g.lenses.empty())
            if (const auto it = lenses_.find(in.signal(in.at(id_).name + ":" + g.name)); it != lenses_.end()) g.lenses = it->second;
}

std::optional<glm::dvec3> SignallingCheck::place_of(const std::uint32_t node, const double offset) const {
    const auto p = result_ && result_->network ? result_->network->point(node, offset) : std::nullopt;
    if (!p) return std::nullopt;
    return metres_of(*p);
}

// What the interlocking shows now goes onto the masts of the map.
void SignallingCheck::light() {
    if (!stage_.signals || !trial_ || !trial_->world() || !bridge_ || !bridge_->show_signals) return;
    const auto& line = trial_->line();
    const auto& in = *line.infra;
    const auto& state = trial_->world()->state();
    // The switches first: a head is for the way they lie.
    for (std::size_t i = 0; i < in.switches.size() && i < line.binding.switch_junction.size(); ++i) {
        if (in.switches[i].station != id_) continue;
        if (const auto branches = sg::switch_branches(*result_->network, line.binding, i)) result_->network->throw_junction(line.binding.switch_junction[i], (*branches)[state.switches[i].minus ? 1 : 0]);
    }
    // The station's signals and those of the stretches beside it.
    sg::SignallingZone zone;
    zone.name = in.at(id_).name;
    zone.stations = {id_};
    for (const auto id : {in.at(id_).left, in.at(id_).right})
        if (id != sg::StretchId::none)
            for (std::size_t k = 0; k < in.at(id).tracks.size(); ++k) zone.tracks.emplace_back(id, static_cast<std::uint8_t>(k));
    for (std::size_t s = 0; s < in.signals.size(); ++s) {
        const auto& signal = in.signals[s];
        if (signal.station == id_ || (signal.stretch != sg::StretchId::none && (signal.stretch == in.at(id_).left || signal.stretch == in.at(id_).right))) zone.signals.push_back(static_cast<sg::SignalId>(s));
    }
    lights_ = std::make_unique<server::SignallingLights>(*trial_->world(), line.binding, *stage_.signals, std::vector{std::move(zone)}, [](const std::string&) {});
    lights_->set(0, true);
    auto shown = std::make_shared<SignalsShown>();
    shown->system = stage_.signals;
    shown->track = result_->network;
    const auto& objects = stage_.signals->objects();
    for (std::uint32_t i = 0; i < objects.size(); ++i) shown->objects.emplace(PickedObject{objects[i].placement.position.tile_x, objects[i].placement.position.tile_z, objects[i].placement.uid}, i);
    bridge_->show_signals(std::move(shown));
    shown_ = true;
}

void SignallingCheck::refresh() {
    if (!trial_) return;
    const auto& line = trial_->line();
    const auto& in = *line.infra;
    light();
    live_ = {};
    occupied_.clear();
    way_.clear();
    const auto* world = trial_->world();
    if (!world) return;
    const auto& state = world->state();
    const auto& station = in.at(id_);
    for (const auto id : station.switches) {
        const auto& s = state.switches[ix(id)];
        live_.switches[in.at(id).number] = {.position = s.minus ? diagram::SwitchPosition::minus : diagram::SwitchPosition::plus, .in_route = s.locked_by != sg::RouteInstanceId::none};
    }
    for (const auto id : station.signals) live_.signals[in.at(id).name] = {aspect_of(state.signals[ix(id)].shown)};
    for (std::size_t i = 0; i < in.sections.size(); ++i) {
        const auto& s = in.sections[i];
        if (state.sections[i].occupancy != sg::Occupancy::occupied) continue;
        const bool beside = s.stretch != sg::StretchId::none && (s.stretch == station.left || s.stretch == station.right);
        if (s.station == id_ || beside) {
            live_.occupied.insert(s.name);
            occupied_.insert(static_cast<sg::SectionId>(i));
        }
    }
    for (const auto& [id, side] : {std::pair{station.left, "left"}, std::pair{station.right, "right"}})
        if (id != sg::StretchId::none)
            for (std::size_t k = 0; k < in.at(id).tracks.size(); ++k) live_.stretch_dir[side][in.at(id).tracks[k].name] = state.stretches[ix(id)][k].dir;
    // Each route as its band, on the diagram and on the ground.
    std::map<std::uint32_t, std::pair<std::uint32_t, sg::RouteBinding::Span>> on_track; // by edge
    if (!state.routes.empty())
        for (const auto& [node, spans] : line.binding.pieces)
            for (const auto& span : spans) on_track.emplace(span.edge, std::pair{node, span});
    for (const auto& set : state.routes) {
        const auto& r = in.at(set.route);
        for (auto& band : route_bands(in, shapes_, set.route)) live_.routes.push_back(std::move(band));
        if (r.start != trial_->start()) continue;
        std::vector<glm::dvec3> ground;
        for (std::size_t i = 0; i < r.path.size(); ++i) {
            const auto e = r.path[i];
            const bool back = r.dir_at(i) < 0;
            if (const auto it = on_track.find(e); it != on_track.end()) {
                const auto& [node, span] = it->second;
                const bool against = back == span.forward;
                const int steps = std::max(1, static_cast<int>(std::ceil((span.to - span.from) / 20.0)));
                for (int k = 0; k <= steps; ++k) {
                    const double t = static_cast<double>(k) / steps;
                    if (const auto p = place_of(node, against ? span.to - (span.to - span.from) * t : span.from + (span.to - span.from) * t)) ground.push_back(*p + glm::dvec3(0.0, 0.4, 0.0));
                }
            }
        }
        if (ground.size() > 1) way_.push_back(std::move(ground));
    }
    if (trial_->start() != sg::SignalId::none) {
        live_.selected.push_back({diagram::PickKind::signal, in.at(trial_->start()).name});
        if (trial_->route() == sg::RouteId::none)
            for (const auto& end : trial_->ends(trial_->start()))
                if (end.section != sg::SectionId::none) live_.candidate_tracks.insert(in.at(end.section).name);
    }
}

void SignallingCheck::draw_in_picture(const ImVec2 pos, const ImVec2 size, const bool hovered) {
    has_mouse_ = false;
    if (!on() || !trial_ || !state_ || !state_->edit_camera.valid) return;
    const auto picture = picture_of(state_->edit_camera, pos, size);
    auto* list = ImGui::GetWindowDrawList();
    list->PushClipRect(pos, {pos.x + size.x, pos.y + size.y}, true);
    const auto& in = *trial_->line().infra;
    const bool shunting = trial_->route() != sg::RouteId::none && in.at(trial_->route()).kind == sg::RouteKind::shunting;
    if (layers_) ground_.draw(list, picture, {.layers = *layers_, .route = trial_->route()});
    for (const auto& run : way_)
        for (std::size_t i = 0; i + 1 < run.size(); ++i) {
            if (glm::distance(run[i], picture.eye) > way_drawn_within) continue;
            const auto a = picture.at(run[i]), b = picture.at(run[i + 1]);
            if (a && b) list->AddLine(*a, *b, shunting ? way_shunting : way_colour, look::px(4.0f));
        }
    if (layers_ && layers_->occupied) ground_.draw_occupied(list, picture, occupied_);
    // The station's signals can be clicked: a ring round the one meant, the letters of all near.
    const auto mouse = ImGui::GetIO().MousePos;
    const Mast* under = nullptr;
    float nearest = look::px(16.0f);
    for (const auto& m : masts_) {
        const double far = glm::distance(m.at, picture.eye);
        if (far > drawn_within * 2.0) continue;
        const auto p = picture.at(m.at + glm::dvec3(0.0, 0.5, 0.0));
        if (!p) continue;
        const bool chosen = m.id == trial_->start();
        if (hovered && pixels_between(*p, mouse) < nearest) {
            nearest = pixels_between(*p, mouse);
            under = &m;
        }
        list->AddCircle(*p, look::px(chosen ? 9.0f : 6.0f), chosen ? way_colour : colour_marker, 0, look::px(chosen ? 2.5f : 1.5f));
    }
    if (under)
        if (const auto p = picture.at(under->at + glm::dvec3(0.0, 0.5, 0.0))) list->AddCircle(*p, look::px(12.0f), colour_chosen, 0, look::px(2.5f));
    list->PopClipRect();
    if (!hovered) return;
    has_mouse_ = true;
    if (!ImGui::IsMouseReleased(ImGuiMouseButton_Left) || ImGui::GetIO().MouseDragMaxDistanceSqr[0] > 25.0f) return;
    if (under) return look(under->id);
    if (!bridge_ || !bridge_->ground_under || !result_->network) return;
    const auto ground = bridge_->ground_under((mouse.x - pos.x) / size.x, (mouse.y - pos.y) / size.y);
    if (!ground) return;
    const simulation::TrackPoint at{.tile_x = ground->place.tile_x, .tile_z = ground->place.tile_z, .x = ground->place.x, .y = ground->place.y, .z = ground->place.z};
    const auto place = result_->network->locate(at, track_reach);
    const auto edge = place ? trial_->line().binding.edge_at(place->node, place->offset) : sg::no_edge;
    if (edge == sg::no_edge) message_ = tr("No track there: click the track itself.");
    else (void)set_to(edge);
}

void SignallingCheck::draw() {
    if (!trial_) {
        look::empty_state(look::Icon::clock, tr("The station is being made ready..."), "");
        return;
    }
    const auto& in = *trial_->line().infra;
    const auto start = trial_->start();
    const auto route = trial_->route();
    if (trial_->most_ahead() > 0) {
        const auto& style = ImGui::GetStyle();
        float wide = ImGui::CalcTextSize(tr("Free ahead:")).x;
        for (int k = 0; k <= trial_->most_ahead(); ++k) wide += style.ItemSpacing.x + look::button_width(look::Icon::none, std::to_string(k).c_str());
        ui::same_line_if_fits(wide + look::px(24.0f));
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + look::px(16.0f));
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(tr("Free ahead:"));
        for (int k = 0; k <= trial_->most_ahead(); ++k) {
            ImGui::SameLine();
            const auto label = std::to_string(k) + "##ahead";
            if (look::button(look::Icon::none, label.c_str(), {.selected = std::min(ahead_, trial_->most_ahead()) == k})) set_ahead(k);
        }
    }
    float beside = 0.0f;
    // What to do, or what stands.
    if (start == sg::SignalId::none) {
        look::note(look::Icon::cursor, tr("Click a signal, then the track: on the map or on the diagram."), look::Tone::accent);
    } else {
        const auto shown = trial_->world() ? trial_->world()->state().signals[ix(start)].shown : sg::Aspect::red;
        std::set<int> lit, flashing;
        const auto lenses = this->lenses(start);
        diagram::aspect_lenses(aspect_of(shown), lenses, lit, flashing);
        const auto lens_count = std::count_if(lenses.begin(), lenses.end(), [](const char c) { return (c & 0xC0) != 0x80; });
        // The head beside the words, as tall as they.
        const float radius = std::max(look::px(4.0f), std::min(look::px(7.0f), look::px(34.0f) / std::max<float>(4.0f, static_cast<float>(lens_count) * 2.6f)));
        const auto at = ImGui::GetCursorScreenPos();
        const auto box = lenses.empty() ? ImRect(at, at) : diagram::draw_signal_head(ImGui::GetWindowDrawList(), at, lenses, lit, radius, {}, nullptr, IM_COL32_WHITE, IM_COL32(128, 128, 128, 255), flashing, std::fmod(ImGui::GetTime(), 1.0) < 0.5);
        const float indent = lenses.empty() ? 0.0f : box.GetWidth() + look::px(10.0f);
        if (indent > 0.0f) ImGui::Indent(indent);
        ImGui::BeginGroup();
        std::string title = in.at(start).name;
        if (route != sg::RouteId::none)
            for (const auto& end : trial_->ends(start))
                if (in.at(end.route).destination == in.at(route).destination && in.at(end.route).stretch == in.at(route).stretch && end.kind == in.at(route).kind) {
                    title += " \xE2\x86\x92 " + end.name;
                    break;
                }
        {
            const look::FontScope bold(look::Font::bold);
            ui::wrapped_text((title + ": " + sg::aspect_text(shown)).c_str());
        }
        const auto why = !message_.empty() ? message_ : route == sg::RouteId::none && trial_->error().empty() && in.at(start).kind != sg::SignalKind::block ? std::string(tr("Now the track.")) : trial_->why(start);
        if (!why.empty()) ui::wrapped_hint(why.c_str());
        if (const auto instead = lamps_instead(start); !instead.empty()) look::note(look::Icon::warning, trf("The mast has no such lamps, it burns: %s", instead.c_str()).c_str());
        ImGui::EndGroup();
        beside = indent; // the diagram goes on under the words, the head to the left of both
    }
    if (!stage_.note.empty()) look::note(look::Icon::info, stage_.note.c_str(), look::Tone::neutral);
    // The station's diagram: whole in what is left of the window, a big one scrolls.
    const auto put_back = [&] {
        if (beside > 0.0f) ImGui::Unindent(beside);
    };
    const auto clicked = draw_station_diagram("##diagram", layout_, live_, ImGui::GetContentRegionAvail(), [&](ImDrawList* list, const diagram::Geometry& geometry) {
        if (layers_) ground_.draw_on(list, geometry, shapes_, {.layers = *layers_, .occupied = &occupied_, .route = trial_->route()});
    });
    if (clicked && clicked->kind == diagram::PickKind::signal) look(signal(clicked->key));
    else if (clicked && clicked->kind == diagram::PickKind::section) {
        const auto section = in.section(in.at(id_).name + ":" + clicked->key);
        if (section != sg::SectionId::none && !in.at(section).edges.empty()) (void)set_to(in.at(section).edges.front());
    }
    put_back();
}

} // namespace openrts::editor
