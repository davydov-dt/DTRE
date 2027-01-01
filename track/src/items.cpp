// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/track/items.hpp>

#include <cmath>
#include <numbers>

#include <openrts/scene/components.hpp>

namespace openrts::track {

void describe(reflect::Type<TrackAttachment>& type) {
    type.name("TrackAttachment");
    type.field("track", &TrackAttachment::track, {.label = "On the track object"});
    type.field("path", &TrackAttachment::path, {.label = "Its path (a line's track from the left)"});
    type.field("distance", &TrackAttachment::distance, {.label = "Distance along the path", .unit = "m", .min = 0.0});
    type.field("reversed", &TrackAttachment::reversed, {.label = "Facing against the path"});
    type.choice("side", &TrackAttachment::side, {{TrackSide::right, "right_side"}, {TrackSide::left, "left_side"}}, {.label = "Side"});
    type.field("sideways", &TrackAttachment::sideways, {.label = "From the track's centre line", .unit = "m"});
    type.field("height", &TrackAttachment::height, {.label = "Height above the track", .unit = "m"});
    type.field("ahead", &TrackAttachment::ahead, {.label = "Ahead of its place on the track", .unit = "m"});
    type.field("turn", &TrackAttachment::turn, {.label = "Turned from the facing (right +)", .unit = "°"});
}

void describe(reflect::Type<SignalLink>& type) {
    type.name("SignalLink");
    type.field("junction", &SignalLink::junction, {.label = "Junction node", .internal = true});
    type.field("values", &SignalLink::values, {.label = "TrSignalDir values"});
}

void describe(reflect::Type<SignalHead>& type) {
    type.name("SignalHead");
    type.field("sub_object", &SignalHead::sub_object, {.label = "Sub-object"});
    type.field("item", &SignalHead::item, {.label = "Track item (empty: given by the build)", .internal = true});
    type.field("type", &SignalHead::type, {.label = "Signal type (sigcfg.dat)"});
    type.field("flags", &SignalHead::flags, {.label = "TrSignalType flags"});
    type.field("angle", &SignalHead::angle, {.label = "TrSignalType angle"});
    type.field("backward", &SignalHead::backward, {.label = "For the trains the other way"});
    type.field("offset", &SignalHead::offset, {.label = "Along the path from the object's place", .unit = "m"});
    type.field("kept", &SignalHead::kept, {.label = "Its item as the RTS route has it"});
    type.field("links", &SignalHead::links, {.label = "Junction links (TrSignalDirs)"});
    type.field("route", &SignalHead::route, {.label = "Its way: the switch's track it is for (none: no link)"});
    type.field("route_path", &SignalHead::route_path, {.label = "Its way's path on that track"});
}

void describe(reflect::Type<SignalUnit>& type) {
    type.name("SignalUnit");
    type.field("name", &SignalUnit::name, {.label = "Name (its letter)"});
    type.field("flags", &SignalUnit::flags, {.label = "UnitFlags (1 entry, 2 open, 4 automatic block)"});
    type.field("default_aspect", &SignalUnit::default_aspect, {.label = "DefaultAspect"});
}

void describe(reflect::Type<TrackSignal>& type) {
    type.name("TrackSignal");
    type.field("sub_objects", &TrackSignal::sub_objects, {.label = "Sub-objects shown"});
    type.field("heads", &TrackSignal::heads, {.label = "Heads"});
    type.field("static_flags", &TrackSignal::static_flags, {.label = "StaticFlags"});
    type.field("collide_flags", &TrackSignal::collide_flags, {.label = "CollideFlags"});
    type.field("unit", &TrackSignal::unit, {.label = "In the route database (.rtsdb)"});
    type.field("unit_back", &TrackSignal::unit_back, {.label = "In the route database: its heads the other way"});
}

void describe(reflect::Type<TrackItemsOwned>& type) {
    type.name("TrackItemsOwned");
    type.field("kinds", &TrackItemsOwned::kinds, {.label = "Track item kinds the scene holds"});
}

void describe(reflect::Type<SpeedPostItem>& type) {
    type.name("SpeedPostItem");
    type.field("item", &SpeedPostItem::item, {.label = "Track item (empty: given by the build)", .internal = true});
    type.field("track", &SpeedPostItem::track, {.label = "On the track object"});
    type.field("path", &SpeedPostItem::path, {.label = "Its path (a line's track from the left)"});
    type.field("distance", &SpeedPostItem::distance, {.label = "Distance along the path", .unit = "m", .min = 0.0});
    type.field("trains", &SpeedPostItem::trains, {.label = "For the trains (0x20 passenger, 0x40 freight, 0x80 both)"});
    type.field("kept", &SpeedPostItem::kept, {.label = "Its item as the RTS route has it"});
    type.field("data", &SpeedPostItem::data, {.label = "Its values as RTS wrote them (empty: the post's)"});
}

void describe(reflect::Type<SpeedPostPlate>& type) {
    type.name("SpeedPostPlate");
    type.field("x", &SpeedPostPlate::x, {.label = "x", .unit = "m"});
    type.field("y", &SpeedPostPlate::y, {.label = "y", .unit = "m"});
    type.field("z", &SpeedPostPlate::z, {.label = "z", .unit = "m"});
    type.field("turn", &SpeedPostPlate::turn, {.label = "Turned about y (radians)"});
}

void describe(reflect::Type<TrackSpeedPost>& type) {
    type.name("TrackSpeedPost");
    type.field("flags", &TrackSpeedPost::flags, {.label = "SpeedpostTrItemData flags (the trains' are each item's)"});
    type.field("speed", &TrackSpeedPost::speed, {.label = "Speed (km/h; mph with flag 0x100)"});
    type.field("number", &TrackSpeedPost::number, {.label = "The number shown (a kilometre post's kilometres)"});
    type.field("angle", &TrackSpeedPost::angle, {.label = "The sign's angle as RTS wrote it (radians; empty: from its facing)"});
    type.field("items", &TrackSpeedPost::items, {.label = "Its items, one on each track it is for"});
    type.field("digit_texture", &TrackSpeedPost::digit_texture, {.label = "Speed_Digit_Tex"});
    type.field("plates", &TrackSpeedPost::plates, {.label = "Speed_Sign_Shape plates"});
    type.field("text_size", &TrackSpeedPost::text_size, {.label = "Speed_Text_Size (height, advance, raise)", .unit = "m"});
    type.field("static_flags", &TrackSpeedPost::static_flags, {.label = "StaticFlags"});
    type.field("collide_flags", &TrackSpeedPost::collide_flags, {.label = "CollideFlags"});
    type.field("front_number", &TrackSpeedPost::front_number, {.label = "Number its trains see (empty: the number)"});
    type.field("back_number", &TrackSpeedPost::back_number, {.label = "Number the trains the other way see (empty: the number)"});
}

void describe(reflect::Type<TrackPlatform>& type) {
    type.name("TrackPlatform");
    type.field("name", &TrackPlatform::name, {.label = "Platform's name"});
    type.field("station", &TrackPlatform::station, {.label = "Station"});
    type.field("min_wait", &TrackPlatform::min_wait, {.label = "Least wait", .unit = "s"});
    type.field("passengers", &TrackPlatform::passengers, {.label = "Passengers waiting"});
    type.field("length", &TrackPlatform::length, {.label = "Length the way it faces", .unit = "m", .min = 0.0});
    type.field("first_item", &TrackPlatform::first_item, {.label = "First end's track item (empty: given by the build)"});
    type.field("last_item", &TrackPlatform::last_item, {.label = "Last end's track item (empty: given by the build)"});
    type.field("kept", &TrackPlatform::kept, {.label = "Its items as the RTS route has them"});
}

void describe(reflect::Type<TrackSiding>& type) {
    type.name("TrackSiding");
    type.field("name", &TrackSiding::name, {.label = "Siding's name"});
    type.field("length", &TrackSiding::length, {.label = "Length the way it faces", .unit = "m", .min = 0.0});
    type.field("first_item", &TrackSiding::first_item, {.label = "First end's track item (empty: given by the build)"});
    type.field("last_item", &TrackSiding::last_item, {.label = "Last end's track item (empty: given by the build)"});
    type.field("kept", &TrackSiding::kept, {.label = "Its items as the RTS route has them"});
}

void describe(reflect::Type<LevelCrossingItem>& type) {
    type.name("LevelCrossingItem");
    type.field("item", &LevelCrossingItem::item, {.label = "Track item (empty: given by the build)", .internal = true});
    type.field("track", &LevelCrossingItem::track, {.label = "On the track object"});
    type.field("path", &LevelCrossingItem::path, {.label = "Its path (a line's track from the left)"});
    type.field("distance", &LevelCrossingItem::distance, {.label = "Distance along the path", .unit = "m", .min = 0.0});
    type.field("kept", &LevelCrossingItem::kept, {.label = "Its item as the RTS route has it"});
}

void describe(reflect::Type<TrackLevelCrossing>& type) {
    type.name("TrackLevelCrossing");
    type.field("parameters", &TrackLevelCrossing::parameters, {.label = "LevelCrParameters (closing time s, distance m)"});
    type.field("crash_probability", &TrackLevelCrossing::crash_probability, {.label = "CrashProbability"});
    type.field("flags", &TrackLevelCrossing::flags, {.label = "LevelCrData flags"});
    type.field("tracks", &TrackLevelCrossing::tracks, {.label = "LevelCrData tracks"});
    type.field("timing", &TrackLevelCrossing::timing, {.label = "LevelCrTiming (initial, serious, gates' animation)", .unit = "s"});
    type.field("items", &TrackLevelCrossing::items, {.label = "Its items, one on each track it crosses"});
    type.field("road_items", &TrackLevelCrossing::road_items, {.label = "Road items (the road database's)"});
    type.field("static_flags", &TrackLevelCrossing::static_flags, {.label = "StaticFlags"});
    type.field("collide_flags", &TrackLevelCrossing::collide_flags, {.label = "CollideFlags"});
}

SpeedPostKind speed_post_kind(const std::uint32_t flags) noexcept {
    const bool limit = (flags & 2u) != 0, one = (flags & 1u) != 0;
    return limit ? (one ? SpeedPostKind::end : SpeedPostKind::limit) : (one ? SpeedPostKind::warning : SpeedPostKind::post);
}

std::uint32_t speed_post_flags(const std::uint32_t flags, const SpeedPostKind kind) noexcept {
    std::uint32_t out = flags & ~3u;
    switch (kind) {
    case SpeedPostKind::limit: out |= 2u; break;
    case SpeedPostKind::end: out |= 3u; break;
    case SpeedPostKind::warning: out |= 1u; break;
    case SpeedPostKind::post: break;
    }
    return out;
}

std::vector<float> speed_post_data(const TrackSpeedPost& post, const SpeedPostItem& item, const float angle) {
    if (!item.data.empty()) return item.data;
    const auto flags = (post.flags & ~speed_post_trains_mask) | (item.trains & speed_post_trains_mask);
    std::vector<float> out{static_cast<float>(flags)};
    if ((flags & 2u) != 0) {
        if ((flags & 1u) == 0) out.push_back(post.speed);
        if ((flags & 0x10u) != 0) out.push_back(post.number);
    } else {
        if ((flags & 8u) != 0) out.push_back(post.speed);
        out.push_back(post.number);
    }
    out.push_back(angle);
    return out;
}

bool read_speed_post_data(const std::span<const float> data, TrackSpeedPost& post, SpeedPostItem& item) {
    if (data.empty() || !(data[0] >= 0.0f) || data[0] != std::floor(data[0])) return false;
    const auto flags = static_cast<std::uint32_t>(data[0]);
    std::size_t at = 1;
    bool short_of = false;
    const auto next = [&]() {
        if (at < data.size()) return data[at++];
        short_of = true;
        return 0.0f;
    };
    float speed = 0.0f, number = 0.0f;
    if ((flags & 2u) != 0) {
        if ((flags & 1u) == 0) speed = next();
        if ((flags & 0x10u) != 0) number = next();
    } else {
        if ((flags & 8u) != 0) speed = next();
        number = next();
    }
    const float angle = next();
    if (short_of || at != data.size()) return false;
    post.flags = flags & ~speed_post_trains_mask;
    post.speed = speed;
    post.number = number;
    post.angle = angle;
    item.trains = flags & speed_post_trains_mask;
    return true;
}

std::vector<std::string> speed_post_plate_texts(const TrackSpeedPost& post, const glm::quat& rotation, const double travel) {
    std::vector<std::string> out;
    if (!post.front_number && !post.back_number) return out;
    const auto text = [](const float n) { return n > 0.0f ? std::to_string(static_cast<long>(std::floor(n + 1e-3f))) : std::string(); };
    const glm::dvec3 along{std::sin(travel), 0.0, std::cos(travel)};
    for (const auto& plate : post.plates) {
        // Facing out of the plate (the way the game writes on it); the
        // trains running `travel` come towards a plate facing back at them.
        const glm::dvec3 facing = glm::dquat(rotation) * glm::dvec3{-std::sin(plate.turn), 0.0, -std::cos(plate.turn)};
        const bool front = facing.x * along.x + facing.z * along.z < 0.0;
        out.push_back(text(front ? post.front_number.value_or(post.number) : post.back_number.value_or(post.number)));
    }
    return out;
}

double speed_post_travel(const float angle) noexcept {
    return 2.5 * std::numbers::pi - static_cast<double>(angle);
}

float speed_post_angle(const double travel) noexcept {
    double a = std::fmod(2.5 * std::numbers::pi - travel, 2.0 * std::numbers::pi);
    if (a < 0.0) a += 2.0 * std::numbers::pi;
    return static_cast<float>(a);
}

bool is_track_item_object(const scene::Object& object) noexcept {
    return object.get<TrackSignal>() != nullptr || object.get<TrackSpeedPost>() != nullptr || object.get<TrackLevelCrossing>() != nullptr
           || (object.get<TrackAttachment>() != nullptr && object.get<scene::Model>() != nullptr && !is_track_span_object(object));
}

bool is_track_span_object(const scene::Object& object) noexcept {
    return object.get<TrackPlatform>() != nullptr || object.get<TrackSiding>() != nullptr;
}

std::string signal_head_key(const scene::ObjectId object, const std::uint32_t sub_object) {
    return "s " + std::to_string(object) + "/" + std::to_string(sub_object);
}

std::string speed_post_item_key(const scene::ObjectId object, const std::uint32_t index) {
    return "p " + std::to_string(object) + "/" + std::to_string(index);
}

std::string span_item_key(const scene::ObjectId object, const bool siding, const std::uint32_t end) {
    return (siding ? "sd " : "pl ") + std::to_string(object) + "/" + std::to_string(end);
}

std::string crossing_item_key(const scene::ObjectId object, const std::uint32_t index) {
    return "lc " + std::to_string(object) + "/" + std::to_string(index);
}

void register_track_item_components(scene::Registry& registry) {
    registry.add<TrackAttachment>();
    registry.add<TrackSignal>();
    registry.add<TrackSpeedPost>();
    registry.add<TrackPlatform>();
    registry.add<TrackSiding>();
    registry.add<TrackLevelCrossing>();
    registry.add<TrackItemsOwned>();
}

} // namespace openrts::track
