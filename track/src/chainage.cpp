// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/track/chainage.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <set>

#include <openrts/scene/components.hpp>
#include <openrts/track/network.hpp>
#include <openrts/track/placements.hpp>

namespace openrts::track {

namespace {

constexpr double pi = 3.14159265358979323846;
// A path's end and a connector the same place within this (m).
constexpr double meets = 0.1;
constexpr double plan(const glm::dvec3& a, const glm::dvec3& b) { return (a.x - b.x) * (a.x - b.x) + (a.z - b.z) * (a.z - b.z); }

std::optional<TrackPathLine> line_of(const scene::Scene& scene, const scene::ObjectId id, const std::uint32_t path, const PieceSource& pieces) {
    const auto* t = scene.find(id);
    auto line = t ? track_path(*t, path, pieces) : std::nullopt;
    if (line && !line->pose) line.reset();
    return line;
}

} // namespace

void describe(reflect::Type<TrackChainage>& type) {
    type.name("TrackChainage");
    type.field("start", &TrackChainage::start, {.label = "Kilometres at its place", .unit = "km"});
    type.field("length", &TrackChainage::length, {.label = "Track covered", .unit = "m", .min = 0.0});
    type.field("post_every", &TrackChainage::post_every, {.label = "Kilometre posts every", .unit = "m", .min = 1.0});
    type.field("picket_every", &TrackChainage::picket_every, {.label = "Pickets every (0: none)", .unit = "m", .min = 0.0});
    type.field("post_model", &TrackChainage::post_model, {.label = "The kilometre posts' model"});
    type.field("picket_model", &TrackChainage::picket_model, {.label = "The pickets' model (empty: none)"});
    type.field("digit_texture", &TrackChainage::digit_texture, {.label = "Speed_Digit_Tex"});
    type.field("plates", &TrackChainage::plates, {.label = "Speed_Sign_Shape plates"});
    type.field("text_size", &TrackChainage::text_size, {.label = "Speed_Text_Size (height, advance, raise)", .unit = "m"});
    type.field("picket_digit_texture", &TrackChainage::picket_digit_texture, {.label = "The pickets' Speed_Digit_Tex (empty: no numbers)"});
    type.field("picket_plates", &TrackChainage::picket_plates, {.label = "The pickets' plates (none: no numbers)"});
    type.field("picket_text_size", &TrackChainage::picket_text_size, {.label = "The pickets' Speed_Text_Size", .unit = "m"});
    type.field("flags", &TrackChainage::flags, {.label = "The posts' SpeedpostTrItemData flags"});
    type.choice("side", &TrackChainage::side, {{TrackSide::right, "right_side"}, {TrackSide::left, "left_side"}},
                {.label = "Side (of the way the kilometres grow)"});
    type.field("sideways", &TrackChainage::sideways, {.label = "From the track's centre line", .unit = "m"});
    type.field("abreast", &TrackChainage::abreast, {.label = "Tracks this near get the posts' items", .unit = "m", .min = 0.0});
    type.choice("number", &TrackChainage::number, {{ChainageNumber::at_post, "at_post"}, {ChainageNumber::next_km, "next_km"}},
                {.label = "A post's number"});
}

void describe(reflect::Type<TrackGenerated>& type) {
    type.name("TrackGenerated");
    type.field("by", &TrackGenerated::by, {.label = "Made by the generator"});
}

TrackWalked walk_track(const scene::Scene& scene, const PieceSource& pieces, const TrackSpot& from, const bool reversed, const double metres) {
    TrackWalked out{from, reversed, 0.0};
    auto line = line_of(scene, from.track, from.path, pieces);
    if (!line) return out;
    double left = (std::max)(0.0, metres);
    out.spot.distance = std::clamp(out.spot.distance, 0.0, line->length);
    std::set<std::pair<scene::ObjectId, std::uint32_t>> seen;
    for (int guard = 0; guard < 100000; ++guard) {
        const double room = out.reversed ? out.spot.distance : line->length - out.spot.distance;
        if (left <= room) {
            out.spot.distance += out.reversed ? -left : left;
            out.walked += left;
            return out;
        }
        left -= room;
        out.walked += room;
        out.spot.distance = out.reversed ? 0.0 : line->length;
        // Off its end: the connector there, its neighbour's path from it.
        const auto end = line->pose(out.spot.distance);
        const double heading = end.heading + (out.reversed ? pi : 0.0);
        const auto* object = scene.find(out.spot.track);
        if (!object) return out;
        std::optional<NetworkConnector> exit;
        for (const auto& c : object_connectors(*object, pieces))
            if (plan(c.connector.position, end.position) < meets * meets && (!exit || plan(c.connector.position, end.position) < plan(exit->connector.position, end.position)))
                exit = c;
        if (!exit || !exit->joint.joined()) return out;
        const auto* next = scene.find(exit->joint.object.id);
        if (!next) return out;
        const auto paths = track_path_count(*next, pieces);
        std::optional<TrackWalked> best;
        double straightest = -2.0;
        for (std::uint32_t p = 0; p < paths; ++p) {
            const auto l = track_path(*next, p, pieces);
            if (!l || !l->pose) continue;
            for (const bool from_end : {false, true}) {
                const double at = from_end ? l->length : 0.0;
                const auto pose = l->pose(at);
                if (plan(pose.position, end.position) >= meets * meets) continue;
                const double going = pose.heading + (from_end ? pi : 0.0);
                if (std::cos(going - heading) < 0.0) continue;
                // The straighter way: its heading 20 m on nearest the way in.
                const double on = from_end ? (std::max)(0.0, l->length - 20.0) : (std::min)(l->length, 20.0);
                const double later = l->pose(on).heading + (from_end ? pi : 0.0);
                const double straight = std::cos(later - heading);
                if (straight > straightest + 1e-9) {
                    straightest = straight;
                    best = TrackWalked{{next->id(), p, at}, from_end, out.walked};
                }
            }
        }
        if (!best || !seen.insert({best->spot.track, best->spot.path}).second) return out;
        out.spot = best->spot;
        out.reversed = best->reversed;
        line = line_of(scene, out.spot.track, out.spot.path, pieces);
        if (!line) return out;
    }
    return out;
}

std::vector<TrackPlaceFound> tracks_abreast(const TrackPathIndex& index, const TrackAbreastFrom& from, const double reach) {
    std::vector<TrackPlaceFound> out;
    std::vector<glm::dvec3> taken{from.position};
    for (const auto& found : track_places_within(index, from.position, reach)) {
        if (found.track == from.track && found.path == from.path) continue;
        // Abreast of it: not a path's end short of it.
        const auto at = found.pose.position;
        const double along = (from.position.x - at.x) * std::sin(found.pose.heading) + (from.position.z - at.z) * std::cos(found.pose.heading);
        if (std::abs(along) > 0.5) continue;
        // The same track again (a switch's paths at its points): one item.
        if (std::any_of(taken.begin(), taken.end(), [&](const glm::dvec3& t) { return plan(t, at) < 1.0; })) continue;
        taken.push_back(at);
        out.push_back(found);
    }
    return out;
}

std::vector<ChainageMark> chainage_marks(const scene::Object& generator, const PieceSource& pieces) {
    std::vector<ChainageMark> out;
    const auto* g = generator.get<TrackChainage>();
    const auto* a = generator.get<TrackAttachment>();
    if (!g || !a) return out;
    const auto& scene = generator.scene();
    const double from = g->start * 1000.0;
    const double every = g->picket_every > 0.0 && !g->picket_model.empty() ? (std::min)(g->picket_every, g->post_every) : g->post_every;
    if (every < 1.0 || g->post_every < 1.0) return out;
    const auto index = index_track_paths(scene, pieces);
    // The first mark at the first multiple of `every` from the start on.
    double chainage = std::ceil(from / every - 1e-9) * every;
    TrackWalked at{spot_of(*a), a->reversed, 0.0};
    double walked_to = from;
    while (chainage <= from + g->length + 1e-6 && out.size() < 100000) {
        at = walk_track(scene, pieces, at.spot, at.reversed, chainage - walked_to);
        const double reached = walked_to + at.walked;
        if (reached + 1e-6 < chainage) break; // the track ended
        walked_to = chainage;
        at.walked = 0.0;
        ChainageMark mark;
        mark.at = at;
        mark.chainage = chainage;
        const double in_posts = chainage / g->post_every;
        mark.post = std::abs(in_posts - std::round(in_posts)) * g->post_every < 1e-3;
        mark.number = chainage / 1000.0 + (g->number == ChainageNumber::next_km ? 1.0 : 0.0);
        if (mark.post) {
            mark.front = chainage / 1000.0;
            mark.back = mark.front + 1.0;
        } else {
            const double within = chainage - std::floor(chainage / g->post_every + 1e-9) * g->post_every;
            mark.front = std::round(within / every);
            mark.back = mark.front + 1.0;
        }
        if (mark.post && g->abreast > 0.0)
            if (const auto line = line_of(scene, at.spot.track, at.spot.path, pieces))
                mark.abreast = tracks_abreast(index, {at.spot.track, at.spot.path, line->pose(at.spot.distance).position}, g->abreast);
        if (mark.post || !g->picket_model.empty()) out.push_back(std::move(mark));
        chainage += every;
    }
    return out;
}

std::string mark_name(const ChainageMark& mark) {
    char text[64];
    const double km = std::floor(mark.chainage / 1000.0 + 1e-9);
    if (mark.post) {
        const double value = mark.number;
        if (std::abs(value - std::round(value)) < 1e-6) std::snprintf(text, sizeof text, "km %.0f", value);
        else std::snprintf(text, sizeof text, "km %.3f", value);
    } else {
        std::snprintf(text, sizeof text, "PK %.0f+%.0f", km, mark.front);
    }
    return text;
}

void make_mark(scene::Object& object, const scene::Object& generator, const ChainageMark& mark, const PieceSource& pieces) {
    const auto* g = generator.get<TrackChainage>();
    if (!g) return;
    auto& a = object.add<TrackAttachment>();
    a.track = reflect::ObjectRef{mark.at.spot.track};
    a.path = mark.at.spot.path;
    a.distance = mark.at.spot.distance;
    a.reversed = mark.at.reversed;
    a.side = g->side;
    a.sideways = g->sideways;
    object.add<scene::Model>().file.path = mark.post ? g->post_model : g->picket_model;
    object.add<TrackGenerated>().by = reflect::ObjectRef{generator.id()};
    if (mark.post) {
        auto& post = object.add<TrackSpeedPost>();
        post.flags = speed_post_flags(g->flags & ~speed_post_trains_mask, SpeedPostKind::post);
        post.number = static_cast<float>(mark.number);
        post.digit_texture = g->digit_texture;
        post.plates = g->plates;
        post.text_size = g->text_size;
        const auto trains = (g->flags & speed_post_trains_mask) != 0 ? g->flags & speed_post_trains_mask : 0x80u;
        post.items.push_back({.track = a.track, .path = a.path, .distance = a.distance, .trains = trains});
        for (const auto& other : mark.abreast)
            post.items.push_back({.track = reflect::ObjectRef{other.track}, .path = other.path, .distance = other.distance, .trains = trains});
        post.front_number = static_cast<float>(mark.front);
        post.back_number = static_cast<float>(mark.back);
    } else if (!g->picket_plates.empty()) {
        // A numbered picket: a post with no items (no TDB reading).
        auto& post = object.add<TrackSpeedPost>();
        post.flags = speed_post_flags(0, SpeedPostKind::post);
        post.number = static_cast<float>(mark.front);
        post.digit_texture = g->picket_digit_texture;
        post.plates = g->picket_plates;
        post.text_size = g->picket_text_size;
        post.front_number = static_cast<float>(mark.front);
        post.back_number = static_cast<float>(mark.back);
    }
    if (const auto place = attached_place(object.scene(), a, pieces)) {
        object.transform().position = place->position;
        object.transform().rotation = glm::quat(place->rotation);
    }
}

std::vector<scene::Object*> generated_by(scene::Scene& scene, const scene::ObjectId generator) {
    std::vector<scene::Object*> out;
    for (auto* object : scene.ordered())
        if (const auto* g = object->get<TrackGenerated>(); g && g->by.id == generator) out.push_back(object);
    return out;
}

void register_chainage_components(scene::Registry& registry) {
    registry.add<TrackChainage>();
    registry.add<TrackGenerated>();
}

} // namespace openrts::track
