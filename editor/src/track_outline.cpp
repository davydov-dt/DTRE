// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "track_outline.hpp"

#include "track_object_common.hpp"

#include <openrts/track/placements.hpp>
#include <openrts/ui/look.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>
#include <utility>

namespace openrts::editor {

using objects_common::Picture;
using objects_common::pixels_between;

namespace {

constexpr double half_ballast = 2.5; // m from the axis
constexpr double over_base = 0.2;    // m: the ballast's top over the track's base
constexpr double off_curve = 0.03;   // m: a chord's middle from its arc
constexpr float edges_apart = 6.0f;  // pixels: closer, the axis alone
constexpr std::size_t most_tracks = 4000;

// As the viewer's boxes of the chosen (viewer_scene.cpp).
constexpr ImU32 colour_active = IM_COL32(255, 224, 32, 255);
constexpr ImU32 colour_chosen = IM_COL32(64, 160, 255, 255);

[[nodiscard]] double plan_distance(const glm::dvec3& p, const glm::dvec3& a, const glm::dvec3& b) {
    const double dx = b.x - a.x, dz = b.z - a.z, of = dx * dx + dz * dz;
    const double t = of > 0.0 ? std::clamp(((p.x - a.x) * dx + (p.z - a.z) * dz) / of, 0.0, 1.0) : 0.0;
    return std::hypot(p.x - a.x - dx * t, p.z - a.z - dz * t);
}

[[nodiscard]] bool in_ballast(const glm::dvec3& p, const TrackEdges& track, const std::size_t but) {
    for (std::size_t k = 0; k < track.paths.size(); ++k) {
        if (k == but) continue;
        const auto& axis = track.paths[k].axis;
        for (std::size_t i = 0; i + 1 < axis.size(); ++i)
            if (plan_distance(p, axis[i], axis[i + 1]) < half_ballast - 0.05) return true;
    }
    return false;
}

// A segment's part in the picture (a little more than it), of its ends' clip coordinates.
struct Part {
    ImVec2 from, to;
    bool whole_from = true, whole_to = true;
};
[[nodiscard]] std::optional<Part> in_picture(const Picture& picture, const glm::vec4& a, const glm::vec4& b) {
    float t0 = 0.0f, t1 = 1.0f;
    const auto keep = [&](const float da, const float db) { // the side where it is positive
        if (da < 0.0f && db < 0.0f) return false;
        if (da < 0.0f) t0 = (std::max)(t0, da / (da - db));
        if (db < 0.0f) t1 = (std::min)(t1, da / (da - db));
        return t0 <= t1;
    };
    constexpr float room = 1.1f;
    if (!keep(a.w - 0.05f, b.w - 0.05f) || !keep(room * a.w - a.x, room * b.w - b.x) || !keep(room * a.w + a.x, room * b.w + b.x)
        || !keep(room * a.w - a.y, room * b.w - b.y) || !keep(room * a.w + a.y, room * b.w + b.y))
        return std::nullopt;
    const auto at = [&](const float t) {
        const auto c = a + (b - a) * t;
        const float w = (std::max)(c.w, 1e-4f);
        return ImVec2{picture.pos.x + (c.x / w + 1.0f) * 0.5f * picture.size.x, picture.pos.y + (1.0f - c.y / w) * 0.5f * picture.size.y};
    };
    return Part{at(t0), at(t1), t0 == 0.0f, t1 == 1.0f};
}

} // namespace

TrackEdges track_edges(const scene::Object& track, const track::PieceSource& pieces) {
    TrackEdges out;
    const auto count = track::track_path_count(track, pieces);
    for (std::size_t k = 0; k < count; ++k) {
        const auto line = track::track_path(track, static_cast<std::uint32_t>(k), pieces);
        if (!line || !(line->length > 0.0) || !line->pose) continue;
        TrackEdges::Path path;
        // Paths side by side part somewhere: closer points show where.
        const double longest = count > 1 ? std::clamp(line->length / 200.0, 2.0, 25.0) : 50.0;
        for (double s = 0.0;;) {
            const auto pose = line->pose(s);
            const auto right = objects_common::right_of(pose.heading) * half_ballast;
            const auto at = pose.position + glm::dvec3{0.0, over_base, 0.0};
            path.axis.push_back(at);
            path.left.push_back(at - right);
            path.right.push_back(at + right);
            if (s >= line->length) break;
            // The step this place's curvature asks, and the one its end's does
            // (a transition's grows on the way).
            const auto step_at = [&](const double curvature) {
                return std::clamp(std::sqrt(8.0 * off_curve / (std::max)(std::abs(curvature), 1e-9)), 1.0, longest);
            };
            double step = step_at(pose.curvature);
            step = (std::min)(step, step_at(line->pose((std::min)(s + step, line->length)).curvature));
            s = line->length - s - step < step * 0.25 ? line->length : s + step;
        }
        out.paths.push_back(std::move(path));
    }
    for (std::size_t k = 0; k < out.paths.size(); ++k) {
        auto& path = out.paths[k];
        const auto segments = path.axis.size() - 1;
        path.left_shown.assign(segments, 1);
        path.right_shown.assign(segments, 1);
        if (out.paths.size() < 2) continue;
        for (std::size_t i = 0; i < segments; ++i) {
            path.left_shown[i] = !in_ballast((path.left[i] + path.left[i + 1]) * 0.5, out, k);
            path.right_shown[i] = !in_ballast((path.right[i] + path.right[i + 1]) * 0.5, out, k);
        }
        // Across an end: not where the track goes on by another path.
        path.start_shown = !in_ballast(path.left.front(), out, k) || !in_ballast(path.right.front(), out, k);
        path.end_shown = !in_ballast(path.left.back(), out, k) || !in_ballast(path.right.back(), out, k);
    }
    return out;
}

void TrackOutline::draw(World& world, const EditCamera& camera, const ImVec2 pos, const ImVec2 size) {
    if (!world.active() || !camera.valid || size.x < 1.0f || size.y < 1.0f) return;
    if (&world != world_ || revision_ != world.track_revision()) {
        world_ = &world;
        revision_ = world.track_revision();
        edges_.clear();
    }
    const auto active = world.active_choice();
    std::vector<std::pair<const TrackEdges*, bool>> chosen;
    for (const auto& key : world.choice()) {
        if (!key.scene.track) continue;
        std::vector<scene::Object*> stack;
        if (auto* object = world.find(key)) stack.push_back(object);
        while (!stack.empty() && chosen.size() < most_tracks) {
            auto* object = stack.back();
            stack.pop_back();
            for (auto* child : object->children()) stack.push_back(child);
            if (!track::is_track_object(*object)) continue;
            const ObjectKey one{key.scene, object->id()};
            auto it = edges_.find(one);
            if (it == edges_.end()) it = edges_.emplace(one, track_edges(*object, world.track_pieces())).first;
            chosen.emplace_back(&it->second, active && *active == one);
        }
    }
    if (chosen.empty()) return;
    std::stable_sort(chosen.begin(), chosen.end(), [](const auto& a, const auto& b) { return a.second < b.second; });
    const auto picture = objects_common::picture_of(camera, pos, size);
    auto* list = ImGui::GetWindowDrawList();
    list->PushClipRect(pos, {pos.x + size.x, pos.y + size.y}, true);
    const auto clip = [&](const glm::dvec3& p) { return picture.clip * glm::vec4(glm::vec3(p - picture.origin), 1.0f); };
    // Points straight from the clip space, a step along the line at a time.
    std::vector<glm::vec4> axis, left, right;
    for (const auto& [track, first] : chosen) {
        const ImU32 colour = first ? colour_active : colour_chosen;
        const float width = ui::look::px(first ? 2.5f : 1.8f);
        const auto flush = [&] {
            if (line_.size() > 1) list->AddPolyline(line_.data(), static_cast<int>(line_.size()), colour, ImDrawFlags_None, width);
            line_.clear();
        };
        const auto segment = [&](const glm::vec4& a, const glm::vec4& b, const bool last) {
            const auto part = in_picture(picture, a, b);
            if (!part) return flush();
            if (!part->whole_from) flush();
            if (line_.empty()) line_.push_back(part->from);
            // Points closer than a pixel and a half are the same one.
            if (last || !part->whole_to || pixels_between(line_.back(), part->to) >= 1.5f) line_.push_back(part->to);
            if (!part->whole_to) flush();
        };
        for (const auto& path : track->paths) {
            const auto count = path.axis.size();
            axis.resize(count);
            left.resize(count);
            right.resize(count);
            for (std::size_t i = 0; i < count; ++i) {
                axis[i] = clip(path.axis[i]);
                left[i] = clip(path.left[i]);
                right[i] = clip(path.right[i]);
            }
            // Where its edges are one line: the axis.
            const auto together = [&](const std::size_t i) {
                if (left[i].w <= 0.05f || right[i].w <= 0.05f) return false;
                const float x = (left[i].x / left[i].w - right[i].x / right[i].w) * 0.5f * size.x, y = (left[i].y / left[i].w - right[i].y / right[i].w) * 0.5f * size.y;
                return x * x + y * y < edges_apart * edges_apart;
            };
            std::vector<std::uint8_t> one(count);
            for (std::size_t i = 0; i < count; ++i) one[i] = together(i);
            const auto along = [&](const std::vector<glm::vec4>& points, const auto& shown) {
                for (std::size_t i = 0; i + 1 < count; ++i) {
                    if (shown(i)) segment(points[i], points[i + 1], i + 2 == count);
                    else flush();
                }
                flush();
            };
            along(left, [&](const std::size_t i) { return !(one[i] && one[i + 1]) && path.left_shown[i]; });
            along(right, [&](const std::size_t i) { return !(one[i] && one[i + 1]) && path.right_shown[i]; });
            along(axis, [&](const std::size_t i) { return one[i] && one[i + 1]; });
            const auto across = [&](const std::size_t i) {
                if (one[i]) return;
                segment(left[i], right[i], true);
                flush();
            };
            if (path.start_shown) across(0);
            if (path.end_shown) across(count - 1);
        }
    }
    list->PopClipRect();
}

} // namespace openrts::editor
