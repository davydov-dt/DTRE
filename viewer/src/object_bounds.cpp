// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "object_bounds.hpp"

#ifdef OPENRTS_HAS_WGPU
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <string>
#include <utility>

#include <glm/geometric.hpp>
#include <glm/mat4x4.hpp>
#include <glm/vec4.hpp>

#include <openrts/formats/cab_description.hpp>
#include <openrts/formats/cargo.hpp>
#include <openrts/renderer/route_space.hpp>

#include "ui_text.hpp"
#include "walk_rules.hpp"

#ifdef OPENRTS_HAS_IMGUI
#include <imgui.h>
#include <openrts/ui/game_view.hpp>
#endif

namespace openrts::viewer {
namespace {

// 0xAABBGGRR, as ImGui and the wide lines take them.
[[nodiscard]] constexpr std::uint32_t colour(const std::uint8_t r, const std::uint8_t g, const std::uint8_t b, const std::uint8_t a = 255) {
    return static_cast<std::uint32_t>(r) | (static_cast<std::uint32_t>(g) << 8) | (static_cast<std::uint32_t>(b) << 16)
           | (static_cast<std::uint32_t>(a) << 24);
}
[[nodiscard]] constexpr std::uint32_t with_alpha(const std::uint32_t c, const std::uint8_t a) {
    return (c & 0x00ffffffu) | (static_cast<std::uint32_t>(a) << 24);
}

constexpr std::uint32_t colour_sd = colour(70, 235, 90);           // the .sd's boxes
constexpr std::uint32_t colour_model = colour(130, 160, 255, 170); // a model's box (no boxes in its .sd)
constexpr std::uint32_t colour_loading = colour(255, 150, 30);     // a loading zone (or loading and unloading)
constexpr std::uint32_t colour_unloading = colour(235, 80, 235);   // an unloading zone (a trestle)
constexpr std::uint32_t colour_point = colour(255, 255, 255);      // a pickup point and its line to the track
constexpr std::uint32_t colour_loose = colour(255, 50, 50);        // a point with no track within its reach
constexpr std::uint32_t colour_overlap = colour(255, 230, 0);      // points landing on one place of the track
constexpr std::uint8_t fill_alpha = 80;                            // the zones' fill

constexpr std::size_t max_boxes = 4000;   // boxes a frame, the nearest
constexpr std::size_t max_reads = 24;     // .sd files read a frame
constexpr std::size_t max_lookups = 4;    // pickup points tied to the track a frame
constexpr float track_lift = 0.5f;        // m over the track's line
constexpr float band_half_width = 1.6f;   // m: the stretch a car stands on, drawn a car's width
constexpr float gate_half = 0.3f;         // m: a loader's place drawn so far either way along the track
constexpr float overlap_place = 1.0f;     // m: two places nearer than this (past the zones' own length) along one track overlap
constexpr float same_track = 0.6f;        // m sideways: two places on one track
constexpr float label_height = 7.0f;      // m: a pickup's label over its origin

constexpr int box_edges[12][2] = {{0, 1}, {2, 3}, {4, 5}, {6, 7}, {0, 2}, {1, 3}, {4, 6}, {5, 7}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};

[[nodiscard]] glm::vec3 to_scene(const simulation::TrackPoint& p, const formats::RoutePosition& origin, const float lift) {
    return {static_cast<float>(static_cast<double>(p.tile_x - origin.tile_x) * simulation::tile_size + p.x - origin.x),
            static_cast<float>(p.y - origin.y) + lift,
            static_cast<float>(static_cast<double>(p.tile_z - origin.tile_z) * simulation::tile_size + p.z - origin.z)};
}

[[nodiscard]] simulation::TrackPoint to_track(const glm::vec3& local, const formats::RoutePosition& origin) {
    const auto at = renderer::route_position(local, origin);
    simulation::TrackPoint point;
    point.tile_x = at.tile_x;
    point.tile_z = at.tile_z;
    point.x = at.x;
    point.y = at.y;
    point.z = at.z;
    return point;
}

void add_box(const std::array<glm::vec3, 8>& corners, const glm::mat4& transform, const std::uint32_t c, const float thickness,
             std::vector<WorldLine>& lines) {
    std::array<glm::vec3, 8> placed{};
    for (std::size_t k = 0; k < 8; ++k) placed[k] = glm::vec3{transform * glm::vec4{corners[k], 1.0f}};
    for (const auto& edge : box_edges) lines.push_back({placed[static_cast<std::size_t>(edge[0])], placed[static_cast<std::size_t>(edge[1])], c, thickness});
}

[[nodiscard]] std::array<glm::vec3, 8> corners_between(const glm::vec3& low, const glm::vec3& high) {
    std::array<glm::vec3, 8> corners{};
    for (int k = 0; k < 8; ++k)
        corners[static_cast<std::size_t>(k)] = {(k & 1) ? high.x : low.x, (k & 2) ? high.y : low.y, (k & 4) ? high.z : low.z};
    return corners;
}

void add_cross(const glm::vec3& at, const float size, const std::uint32_t c, std::vector<WorldLine>& lines) {
    lines.push_back({at - glm::vec3{size, 0.0f, 0.0f}, at + glm::vec3{size, 0.0f, 0.0f}, c, 2.5f});
    lines.push_back({at - glm::vec3{0.0f, size, 0.0f}, at + glm::vec3{0.0f, size, 0.0f}, c, 2.5f});
    lines.push_back({at - glm::vec3{0.0f, 0.0f, size}, at + glm::vec3{0.0f, 0.0f, size}, c, 2.5f});
}

// A level ring round `centre`.
void add_ring(const glm::vec3& centre, const float radius, const std::uint32_t c, const float thickness, std::vector<WorldLine>& lines) {
    constexpr int pieces = 48;
    glm::vec3 from = centre + glm::vec3{radius, 0.0f, 0.0f};
    for (int i = 1; i <= pieces; ++i) {
        const float a = 6.2831853f * static_cast<float>(i) / static_cast<float>(pieces);
        const glm::vec3 to = centre + glm::vec3{radius * std::cos(a), 0.0f, radius * std::sin(a)};
        lines.push_back({from, to, c, thickness});
        from = to;
    }
}

// The track's level direction at point `i` of a stretch (by its neighbours).
[[nodiscard]] glm::vec3 track_direction(const std::vector<glm::vec3>& points, const std::size_t i) {
    if (points.size() < 2) return {0.0f, 0.0f, 1.0f};
    const auto& a = points[i > 0 ? i - 1 : 0];
    const auto& b = points[i + 1 < points.size() ? i + 1 : points.size() - 1];
    glm::vec3 d{b.x - a.x, 0.0f, b.z - a.z};
    const float length = glm::length(d);
    return length > 1e-4f ? d / length : glm::vec3{0.0f, 0.0f, 1.0f};
}

// A band `half_width` m either side of a stretch of track: its edges and
// ends, its middle, and rungs across it as its fill.
void add_band(const std::vector<glm::vec3>& points, const float half_width, const std::uint32_t c, std::vector<WorldLine>& lines) {
    if (points.size() < 2) return;
    std::vector<glm::vec3> left, right;
    left.reserve(points.size());
    right.reserve(points.size());
    for (std::size_t i = 0; i < points.size(); ++i) {
        const glm::vec3 d = track_direction(points, i);
        const glm::vec3 across{-d.z * half_width, 0.0f, d.x * half_width};
        left.push_back(points[i] - across);
        right.push_back(points[i] + across);
    }
    for (std::size_t i = 0; i + 1 < points.size(); ++i) {
        lines.push_back({left[i], left[i + 1], c, 2.5f});
        lines.push_back({right[i], right[i + 1], c, 2.5f});
        lines.push_back({points[i], points[i + 1], with_alpha(c, 160), 1.5f});
    }
    lines.push_back({left.front(), right.front(), c, 2.5f});
    lines.push_back({left.back(), right.back(), c, 2.5f});
    for (std::size_t i = 1; i + 1 < points.size(); ++i) lines.push_back({left[i], right[i], with_alpha(c, fill_alpha), 4.0f});
}

[[nodiscard]] std::string metres(const double value) {
    char text[32];
    std::snprintf(text, sizeof text, "%.1f", value);
    return text;
}

} // namespace

ObjectBoundsView::ObjectBoundsView(std::shared_ptr<const core::Vfs> vfs) : vfs_(std::move(vfs)) {}

void ObjectBoundsView::collect(const std::vector<renderer::StreamedInstance>& visible, renderer::ModelLibrary& library,
                               const std::vector<PickupZone>& zones, simulation::TrackNetwork* network,
                               const formats::RoutePosition& origin, const glm::vec3& eye, const float range,
                               std::vector<WorldLine>& lines, std::vector<WorldLabel>& labels) {
    counts_ = {};
    add_boxes(visible, library, eye, range, lines);
    std::size_t lookups = 0;
    for (const auto& zone : zones) add_zone(zone, network, origin, lines, labels, lookups);
}

void ObjectBoundsView::add_boxes(const std::vector<renderer::StreamedInstance>& visible, renderer::ModelLibrary& library,
                                 const glm::vec3& eye, const float range, std::vector<WorldLine>& lines) {
    using Kind = formats::WorldObjectKind;
    struct Near {
        const renderer::StreamedInstance* instance = nullptr;
        float distance{};
    };
    std::vector<Near> nearby;
    for (const auto& instance : visible) {
        if (instance.source_path.empty()) continue; // a lamp alone
        if (instance.kind == Kind::forest || instance.kind == Kind::car_spawner || instance.kind == Kind::transfer) continue;
        const float distance = glm::distance(glm::vec3{instance.transform[3]}, eye);
        if (distance <= range) nearby.push_back({&instance, distance});
    }
    std::sort(nearby.begin(), nearby.end(), [](const Near& a, const Near& b) { return a.distance < b.distance; });
    std::size_t reads = 0, drawn = 0;
    for (const auto& n : nearby) {
        if (drawn >= max_boxes) break;
        const auto& instance = *n.instance;
        const std::string key = instance.source_path.str();
        auto found = boxes_.find(key);
        if (found == boxes_.end()) {
            if (reads >= max_reads) continue; // its turn in a later frame
            ++reads;
            // ESD_Complex's boxes, else ESD_Bounding_Box (formats/shape_description.cpp),
            // as the engineer on foot meets them (TrainView's walk).
            std::shared_ptr<const std::vector<formats::WalkBox>> read;
            if (auto sd = formats::load_shape_description(*vfs_, formats::shape_description(*vfs_, instance.source_path));
                sd.ok() && !sd.value->boxes.empty()) {
                read = std::make_shared<const std::vector<formats::WalkBox>>(std::move(sd.value->boxes));
            }
            found = boxes_.emplace(key, std::move(read)).first;
        }
        if (found->second) {
            for (const auto& box : *found->second) {
                add_box(box_corners(box), instance.transform, colour_sd, 2.0f, lines);
                ++counts_.sd_boxes;
                ++drawn;
            }
            continue;
        }
        // Track pieces: their models' boxes would hide the track; a contact
        // line's (openRTS's own) too.
        if (instance.kind == Kind::track || instance.kind == Kind::dynamic_track || instance.source_path.extension() == ".catenary"
            || instance.source_path.extension() == ".structure")
            continue;
        auto* model = library.find(instance.source_path);
        if (!model) continue;
        const auto bounds = model->bounds();
        if (bounds.radius <= 0.0f) continue;
        add_box(corners_between(bounds.min, bounds.max), instance.transform, colour_model, 1.2f, lines);
        ++counts_.model_boxes;
        ++drawn;
    }
}

const ObjectBoundsView::PointPlace* ObjectBoundsView::place_of(const PointKey& key, const glm::vec3& point, const PickupZone& zone,
                                                               simulation::TrackNetwork& network, const formats::RoutePosition& origin,
                                                               std::size_t& lookups) {
    const auto at = to_track(point, origin);
    const auto found = places_.find(key);
    if (found != places_.end()) {
        const auto& kept = found->second;
        if (simulation::horizontal_distance(kept.at, at) < 0.25 && kept.side == zone.side && kept.along == zone.along) return &kept;
    }
    if (lookups >= max_lookups) return found != places_.end() ? &found->second : nullptr;
    ++lookups;
    PointPlace place;
    place.at = at;
    place.side = zone.side;
    place.along = zone.along;
    place.attachments = simulation::track_attachments(network, at, zone.side);
    // The stretch a car stands on (a loader's: a short gate at the place).
    const double half = (std::max)(static_cast<double>(zone.along), static_cast<double>(gate_half));
    const double step = half <= 1.0 ? half : half > 60.0 ? 2.0 : 1.0;
    for (const auto& attachment : place.attachments) place.stretches.push_back(simulation::track_stretch(network, attachment, half, half, step));
    auto& slot = places_[key];
    slot = std::move(place);
    return &slot;
}

void ObjectBoundsView::add_zone(const PickupZone& zone, simulation::TrackNetwork* network, const formats::RoutePosition& origin,
                                std::vector<WorldLine>& lines, std::vector<WorldLabel>& labels, std::size_t& lookups) {
    ++counts_.zones;
    const std::uint32_t c = zone.work == PickupZone::Work::unloading ? colour_unloading : colour_loading;
    const glm::vec3 at{zone.transform[3]};

    // Its label over it: the type, its UiD, what it does, its cargo, the rule.
    // A water rack (5) with a CargoType fills tanks with that cargo (Kuban's
    // oil racks): named a liquid loading rack, as 16.
    const char* type = tr(formats::pickup_type_name(zone.type == 5 && !zone.cargo.empty() ? std::uint16_t{16} : zone.type));
    std::string text = zone.work == PickupZone::Work::unloading ? trf("%s #%u: unloading", type, zone.uid)
                       : zone.work == PickupZone::Work::both    ? trf("%s #%u: loading and unloading", type, zone.uid)
                                                                : trf("%s #%u: loading", type, zone.uid);
    if (!zone.cargo.empty()) text += "\n" + trf("cargo: %s", zone.cargo.c_str());
    switch (zone.kind) {
    case PickupZone::Kind::crane_area:
        text += "\n" + trf("the car's middle in the area, %.1f m over and under it too", zone.margin);
        break;
    case PickupZone::Kind::crane_round:
        text += "\n" + trf("the car's middle within %.0f m of it", zone.reach);
        break;
    case PickupZone::Kind::platform:
        text += "\n" + trf("a car's body on the track within %.1f m of a point either way, the point within %.1f m of the car's axis",
                           zone.along, zone.side);
        break;
    case PickupZone::Kind::loader:
        text += "\n" + trf("a car's loading area or intake under a point, the point within %.1f m of the car's axis", zone.side);
        break;
    }
    const glm::vec3 top = at + glm::vec3{0.0f, label_height, 0.0f};
    lines.push_back({at, top, c, 1.5f});
    labels.push_back({.position = top, .text = std::move(text), .colour = c});

    if (zone.kind == PickupZone::Kind::crane_area) {
        // The area as written (its floor filled), and the margin over and under it.
        const glm::vec3 low{zone.area.low[0], zone.area.low[1], zone.area.low[2]};
        const glm::vec3 high{zone.area.high[0], zone.area.high[1], zone.area.high[2]};
        add_box(corners_between(low - glm::vec3{0.0f, zone.margin, 0.0f}, high + glm::vec3{0.0f, zone.margin, 0.0f}), zone.transform,
                with_alpha(c, 170), 1.5f, lines);
        add_box(corners_between(low, high), zone.transform, c, 2.5f, lines);
        const float width = high.x - low.x;
        const int rungs = std::clamp(static_cast<int>(width), 1, 200);
        for (int i = 1; i < rungs; ++i) {
            const float x = low.x + width * static_cast<float>(i) / static_cast<float>(rungs);
            lines.push_back({glm::vec3{zone.transform * glm::vec4{x, low.y, low.z, 1.0f}},
                             glm::vec3{zone.transform * glm::vec4{x, low.y, high.z, 1.0f}}, with_alpha(c, fill_alpha), 3.0f});
        }
        return;
    }
    if (zone.kind == PickupZone::Kind::crane_round) {
        add_ring(at, zone.reach, c, 2.5f, lines);
        for (int i = 0; i < 12; ++i) {
            const float a = 6.2831853f * static_cast<float>(i) / 12.0f;
            lines.push_back({at, at + glm::vec3{zone.reach * std::cos(a), 0.0f, zone.reach * std::sin(a)}, with_alpha(c, fill_alpha), 3.0f});
        }
        return;
    }

    // A platform's or a loader's points: each tied to the track it lies by,
    // as a car's test takes it (within `side` of the car's axis).
    const std::size_t count = zone.points.size();
    struct Tied {
        glm::vec3 foot{};
        glm::vec3 direction{};
        std::vector<glm::vec3> stretch;
    };
    std::vector<const PointPlace*> places(count, nullptr);
    std::vector<std::vector<Tied>> tied(count);
    for (std::size_t i = 0; i < count; ++i) {
        if (!network) continue;
        places[i] = place_of(PointKey{zone.tile_x, zone.tile_z, zone.uid, i}, zone.points[i], zone, *network, origin, lookups);
        if (!places[i]) continue;
        for (const auto& stretch : places[i]->stretches) {
            Tied t;
            for (const auto& p : stretch.points) t.stretch.push_back(to_scene(p, origin, track_lift));
            if (t.stretch.empty()) continue;
            const std::size_t centre = (std::min)(stretch.centre, t.stretch.size() - 1);
            t.foot = t.stretch[centre];
            t.direction = track_direction(t.stretch, centre);
            tied[i].push_back(std::move(t));
        }
    }
    // Points landing on one place of the track: their places on one track
    // (sideways within `same_track`) nearer along it than their stretches
    // and `overlap_place`; one car is under both.
    std::vector<std::vector<std::size_t>> overlaps(count);
    for (std::size_t i = 0; i < count; ++i) {
        for (std::size_t j = i + 1; j < count; ++j) {
            bool overlap = false;
            for (const auto& a : tied[i]) {
                for (const auto& b : tied[j]) {
                    const glm::vec3 d{b.foot.x - a.foot.x, 0.0f, b.foot.z - a.foot.z};
                    const float along = std::abs(glm::dot(d, a.direction));
                    const float sideways = std::abs(d.x * a.direction.z - d.z * a.direction.x);
                    if (sideways <= same_track && along < 2.0f * zone.along + overlap_place) overlap = true;
                }
            }
            if (!overlap) continue;
            overlaps[i].push_back(j);
            overlaps[j].push_back(i);
        }
    }
    for (std::size_t i = 0; i < count; ++i) {
        const auto& point = zone.points[i];
        const bool loose = places[i] && places[i]->attachments.empty();
        const bool overlapping = !overlaps[i].empty();
        const std::uint32_t pc = loose ? colour_loose : overlapping ? colour_overlap : colour_point;
        add_cross(point, 0.5f, pc, lines);
        if (loose) add_ring(point, zone.side, colour_loose, 2.0f, lines);
        for (const auto& t : tied[i]) {
            lines.push_back({point, t.foot, pc, 2.0f});
            add_band(t.stretch, band_half_width, overlapping ? colour_overlap : c, lines);
        }
        // Its number, how far it is from the track, what is wrong.
        std::string label;
        if (loose) {
            label = trf("%zu: not attached, no track within %.1f m", i + 1, zone.side);
        } else if (places[i] && !places[i]->attachments.empty()) {
            std::string distances;
            for (const auto& a : places[i]->attachments) distances += (distances.empty() ? "" : ", ") + metres(a.distance);
            label = trf("%zu: %s m from the track's axis", i + 1, distances.c_str());
        } else {
            label = std::to_string(i + 1);
        }
        if (overlapping) {
            std::string others;
            for (const auto j : overlaps[i]) others += (others.empty() ? "" : ", ") + std::to_string(j + 1);
            label += "\n" + trf("overlaps point %s", others.c_str());
        }
        if (loose) ++counts_.loose_points;
        if (overlapping) ++counts_.overlaps;
        labels.push_back({.position = point + glm::vec3{0.0f, 0.8f, 0.0f}, .text = std::move(label), .colour = pc});
    }
}

void ObjectBoundsView::draw_legend(const float range) const {
#ifdef OPENRTS_HAS_IMGUI
    const auto view = ui::game_view();
    auto* list = ui::game_background();
    if (!list || view.size.x < 80.0f || view.size.y < 80.0f) return;
    struct Item {
        std::uint32_t colour{}; // 0: no swatch
        std::string text;
    };
    const std::vector<Item> items{
        {0, trf("Bounds and loading zones (Ctrl+Num*) within %.0f m:", range)},
        {colour_sd, trf("the .sd's boxes (ESD_Bounding_Box, ESD_Complex): %zu", counts_.sd_boxes)},
        {colour_model, trf("the model's box, none in its .sd: %zu", counts_.model_boxes)},
        {colour_loading, trf("loading zone (pickups: %zu)", counts_.zones)},
        {colour_unloading, tr("unloading zone")},
        {colour_point, tr("a pickup point, its line to its place on the track")},
        {colour_loose, trf("point not attached, no track within reach: %zu", counts_.loose_points)},
        {colour_overlap, trf("points overlapping on one place of the track: %zu", counts_.overlaps)},
    };
    // Laid out in rows across the picture, each wrapped at its edge.
    const float font = ImGui::GetFontSize();
    constexpr float pad = 6.0f, spacing = 4.0f, margin = 8.0f;
    const float swatch = font * 0.8f, gap = font;
    const float width = view.size.x - 2.0f * (pad + margin);
    struct Placed {
        float x{}, y{}, wrap{};
    };
    std::vector<Placed> placed(items.size());
    float x = 0.0f, y = 0.0f, row = 0.0f, used = 0.0f;
    for (std::size_t i = 0; i < items.size(); ++i) {
        const float lead = items[i].colour ? swatch + spacing : 0.0f;
        const float wrap = (std::max)(font * 4.0f, width - lead);
        const ImVec2 size = ImGui::CalcTextSize(items[i].text.c_str(), nullptr, false, wrap);
        const float w = lead + size.x;
        if (x > 0.0f && x + w > width) {
            x = 0.0f;
            y += row + spacing;
            row = 0.0f;
        }
        placed[i] = {x, y, wrap};
        used = (std::max)(used, x + w);
        x += w + gap;
        row = (std::max)(row, size.y);
    }
    const float height = y + row;
    const ImVec2 corner = view.offset(margin, view.size.y - height - 2.0f * pad - margin);
    list->AddRectFilled(corner, {corner.x + used + 2.0f * pad, corner.y + height + 2.0f * pad}, IM_COL32(0, 0, 0, 170), 4.0f);
    for (std::size_t i = 0; i < items.size(); ++i) {
        ImVec2 at{corner.x + pad + placed[i].x, corner.y + pad + placed[i].y};
        if (items[i].colour) {
            list->AddRectFilled({at.x, at.y + (font - swatch) * 0.5f}, {at.x + swatch, at.y + (font + swatch) * 0.5f},
                                items[i].colour | 0xff000000u, 2.0f);
            at.x += swatch + spacing;
        }
        list->AddText(ImGui::GetFont(), font, at, IM_COL32(255, 255, 255, 255), items[i].text.c_str(), nullptr, placed[i].wrap);
    }
#else
    (void)range;
#endif
}

} // namespace openrts::viewer
#endif
