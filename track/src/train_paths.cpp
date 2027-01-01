// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/track/train_paths.hpp>

#include <openrts/core/virtual_path.hpp>

#include <algorithm>
#include <cmath>

namespace openrts::track {

namespace {

// To the millimetre: what a scene's file needs of it.
glm::dvec3 rounded(const glm::dvec3& p) {
    return {std::round(p.x * 1000.0) / 1000.0, std::round(p.y * 1000.0) / 1000.0, std::round(p.z * 1000.0) / 1000.0};
}

// A Cyrillic letter (small, U+0430..U+0491) in Latin ones.
const char* latin(const char32_t letter) {
    static constexpr const char* russian[] = {"a", "b", "v", "g", "d", "e", "zh", "z", "i", "y", "k", "l", "m", "n", "o", "p",
                                              "r", "s", "t", "u", "f", "h", "ts", "ch", "sh", "sch", "", "y", "", "e", "yu", "ya"};
    if (letter >= 0x430 && letter < 0x430 + std::size(russian)) return russian[letter - 0x430];
    switch (letter) {
    case 0x451: return "e";
    case 0x454: return "ye";
    case 0x456: return "i";
    case 0x457: return "yi";
    case 0x491: return "g";
    default: return nullptr;
    }
}

} // namespace

void describe(reflect::Type<TrainPathPoint>& type) {
    type.name("TrainPathPoint");
    type.field("track", &TrainPathPoint::track, {.label = "On the track object"});
    type.field("path", &TrainPathPoint::path, {.label = "Its path (a line's track from the left)"});
    type.field("distance", &TrainPathPoint::distance, {.label = "Distance along the path", .unit = "m", .min = 0.0});
    type.field("place", &TrainPathPoint::place, {.label = "Where it was last (the route's metres)", .unit = "m"});
    type.choice("kind", &TrainPathPoint::kind,
                {{TrainPathPointKind::through, "through"}, {TrainPathPointKind::wait, "wait"}, {TrainPathPointKind::back, "back"}},
                {.label = "What the train does there"});
    type.field("wait", &TrainPathPoint::wait, {.label = "Waits", .unit = "s", .min = 0.0});
}

void describe(reflect::Type<TrackTrainPath>& type) {
    type.name("TrackTrainPath");
    type.field("file", &TrackTrainPath::file, {.label = "File in PATHS, without .pat"});
    type.field("start_name", &TrackTrainPath::start_name, {.label = "The start in words"});
    type.field("end_name", &TrackTrainPath::end_name, {.label = "The end in words"});
    type.field("points", &TrackTrainPath::points, {.label = "Points: the start, those between, the end"});
}

bool is_train_path_object(const scene::Object& object) noexcept { return object.get<TrackTrainPath>() != nullptr; }

TrainPathPoint train_path_point(const TrackPlaceFound& at, const TrainPathPointKind kind) {
    TrainPathPoint point;
    point.track = reflect::ObjectRef{at.track};
    point.path = at.path;
    point.distance = at.distance;
    point.place = rounded(at.pose.position);
    point.kind = kind;
    return point;
}

std::optional<TrainPathSpot> train_path_spot(const scene::Scene& scene, const TrainPathPoint& point, const PieceSource& pieces) {
    if (const auto* track = scene.find(point.track.id); track && track->active_in_hierarchy())
        if (const auto line = track_path(*track, point.path, pieces); line && line->pose) {
            const double s = std::clamp(point.distance, 0.0, line->length);
            return TrainPathSpot{{point.track.id, point.path, s}, line->pose(s)};
        }
    // Its rails are gone: those laid there again.
    if (const auto found = nearest_track_place(scene, pieces, point.place, rails_again_within);
        found && std::abs(found->pose.position.y - point.place.y) <= 5.0)
        return TrainPathSpot{{found->track, found->path, found->distance}, found->pose};
    return std::nullopt;
}

bool follow_train_path(scene::Object& object, const PieceSource& pieces) {
    auto* path = object.get<TrackTrainPath>();
    if (!path) return false;
    bool changed = false;
    for (auto& point : path->points) {
        const auto at = train_path_spot(object.scene(), point, pieces);
        if (!at) continue;
        if (TrackSpot{point.track.id, point.path, point.distance} != at->spot) {
            point.track = reflect::ObjectRef{at->spot.track};
            point.path = at->spot.path;
            point.distance = at->spot.distance;
            changed = true;
        }
        if (const auto place = rounded(at->pose.position); place != point.place) {
            point.place = place;
            changed = true;
        }
    }
    if (path->points.empty()) return changed;
    auto& t = object.transform();
    if (t.position != path->points.front().place || t.rotation != glm::identity<glm::quat>() || t.scale != glm::vec3(1.0f)) {
        t.position = path->points.front().place;
        t.rotation = glm::identity<glm::quat>();
        t.scale = glm::vec3(1.0f);
        changed = true;
    }
    return changed;
}

std::string free_train_path_file(const scene::Scene& scene, const std::string& wanted, const std::set<std::string>& taken, const scene::ObjectId except) {
    std::set<std::string> have = taken;
    for (const auto* object : scene.ordered())
        if (const auto* path = object->get<TrackTrainPath>(); path && object->id() != except) have.insert(core::fold_case(path->file));
    if (!have.contains(core::fold_case(wanted))) return wanted;
    for (unsigned n = 2;; ++n)
        if (auto other = wanted + "_" + std::to_string(n); !have.contains(core::fold_case(other))) return other;
}

std::string train_path_file_stem(const std::string_view name) {
    std::string out;
    const auto space = [&] {
        if (!out.empty() && out.back() != '_') out += '_';
    };
    for (std::size_t i = 0; i < name.size();) {
        const auto c = static_cast<unsigned char>(name[i]);
        if (c < 0x80) {
            ++i;
            if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-') out += static_cast<char>(c);
            else if (c >= 'A' && c <= 'Z') out += static_cast<char>(c - 'A' + 'a');
            else space();
            continue;
        }
        // One UTF-8 letter of two bytes; the longer ones (a dash, a quote): a space.
        const std::size_t length = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : 2;
        char32_t letter = 0;
        if (length == 2 && i + 1 < name.size()) letter = ((c & 0x1Fu) << 6) | (static_cast<unsigned char>(name[i + 1]) & 0x3Fu);
        i += length;
        if (letter >= 0x410 && letter <= 0x42F) letter += 0x20;
        else if (letter >= 0x400 && letter <= 0x40F) letter += 0x50;
        else if (letter == 0x490) letter = 0x491;
        if (const auto* text = latin(letter)) out += text;
        else space();
    }
    while (!out.empty() && (out.back() == '_' || out.back() == '-')) out.pop_back();
    if (out.size() > 60) out.resize(60);
    return out.empty() ? "path" : out;
}

bool valid_train_path_file(const std::string_view file) noexcept {
    if (file.empty() || file.size() > 100 || file.front() == ' ' || file.front() == '.' || file.back() == ' ' || file.back() == '.') return false;
    return std::none_of(file.begin(), file.end(), [](const char c) {
        return static_cast<unsigned char>(c) < 0x20 || std::string_view("/\\:*?\"<>|").find(c) != std::string_view::npos;
    });
}

void register_train_path_components(scene::Registry& registry) { registry.add<TrackTrainPath>(); }

} // namespace openrts::track
