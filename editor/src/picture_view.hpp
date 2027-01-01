// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The Edit picture's camera as the tools that draw over the picture need it:
// a place of the scene on the screen and the mouse's ray into the scene.
// Scene space is EditCamera's: metres from its origin, MSTS axes.

#include <openrts/editor/host.hpp>
#include <openrts/editor/world.hpp>

#include <imgui.h>

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <cmath>
#include <optional>

namespace openrts::editor {

class PictureView {
public:
    PictureView() = default;
    PictureView(const EditCamera& camera, const ImVec2 pos, const ImVec2 size)
        : origin_(camera.origin), pos_(pos), size_(size), valid_(camera.valid && size.x >= 1.0f && size.y >= 1.0f) {
        if (!valid_) return;
        const glm::dmat4 view(camera.view);
        back_ = glm::inverse(view);
        high_ = std::tan(static_cast<double>(camera.fov) * 0.5);
        wide_ = high_ * static_cast<double>(camera.aspect);
        view_ = view;
    }
    [[nodiscard]] bool valid() const noexcept { return valid_; }
    [[nodiscard]] glm::dvec3 eye() const { return glm::dvec3(back_[3]); }

    struct Ray {
        glm::dvec3 from{0.0}, along{0.0, 0.0, 1.0}; // `along` of length 1
    };
    [[nodiscard]] Ray ray(const ImVec2 screen) const {
        const double x = (screen.x - pos_.x) / size_.x * 2.0 - 1.0, y = 1.0 - (screen.y - pos_.y) / size_.y * 2.0;
        return {eye(), glm::normalize(glm::dmat3(back_) * glm::dvec3{x * wide_, y * high_, -1.0})};
    }
    // None behind the camera.
    [[nodiscard]] std::optional<ImVec2> point(const glm::dvec3& scene) const {
        const auto v = seen(scene);
        return v.z > -nearest ? std::nullopt : std::optional(screen(v));
    }
    // A line between two places, what is before the camera of it.
    void line(ImDrawList* list, const glm::dvec3& from, const glm::dvec3& to, const ImU32 colour, const float width) const {
        auto a = seen(from), b = seen(to);
        if (a.z > -nearest && b.z > -nearest) return;
        if (a.z > -nearest) a = b + (a - b) * ((-nearest - b.z) / (a.z - b.z));
        if (b.z > -nearest) b = a + (b - a) * ((-nearest - a.z) / (b.z - a.z));
        list->AddLine(screen(a), screen(b), colour, width);
    }
    // How many metres a pixel is wide there.
    [[nodiscard]] double pixel(const glm::dvec3& scene) const {
        return (std::max)(-seen(scene).z, nearest) * high_ * 2.0 / static_cast<double>(size_.y);
    }

    [[nodiscard]] glm::dvec3 scene(const RoutePose& pose) const {
        return {(pose.tile_x - origin_.tile_x) * tile + pose.position.x - origin_.x, pose.position.y - origin_.y,
                (pose.tile_z - origin_.tile_z) * tile + pose.position.z - origin_.z};
    }
    [[nodiscard]] glm::dvec3 scene(const formats::RoutePosition& at) const {
        return {(at.tile_x - origin_.tile_x) * tile + at.x - origin_.x, at.y - origin_.y, (at.tile_z - origin_.tile_z) * tile + at.z - origin_.z};
    }
    // Its tile the one the place is in.
    [[nodiscard]] RoutePose route(const glm::dvec3& scene) const {
        RoutePose out{.tile_x = origin_.tile_x, .tile_z = origin_.tile_z, .position = {scene.x + origin_.x, scene.y + origin_.y, scene.z + origin_.z}};
        const auto off = [](const double metres) { return std::floor((metres + tile * 0.5) / tile); };
        const double dx = off(out.position.x), dz = off(out.position.z);
        out.tile_x += static_cast<std::int32_t>(dx);
        out.tile_z += static_cast<std::int32_t>(dz);
        out.position.x -= dx * tile;
        out.position.z -= dz * tile;
        return out;
    }
    // An object's metres into the scene's.
    [[nodiscard]] glm::dmat4 matrix(const RoutePose& pose) const {
        glm::dmat4 m = glm::mat4_cast(glm::normalize(glm::dquat(pose.rotation)));
        for (int k = 0; k < 3; ++k) m[k] *= static_cast<double>(pose.scale[k]);
        m[3] = glm::dvec4(scene(pose), 1.0);
        return m;
    }

private:
    static constexpr double tile = formats::route_tile_size;
    static constexpr double nearest = 0.05;

    [[nodiscard]] glm::dvec3 seen(const glm::dvec3& scene) const { return glm::dvec3(view_ * glm::dvec4(scene, 1.0)); }
    [[nodiscard]] ImVec2 screen(const glm::dvec3& v) const {
        const double x = v.x / (-v.z * wide_), y = v.y / (-v.z * high_);
        return {pos_.x + static_cast<float>((x + 1.0) * 0.5) * size_.x, pos_.y + static_cast<float>((1.0 - y) * 0.5) * size_.y};
    }

    formats::RoutePosition origin_;
    ImVec2 pos_{}, size_{};
    bool valid_ = false;
    glm::dmat4 view_{1.0}, back_{1.0};
    double wide_ = 1.0, high_ = 1.0;
};

// Where along a line (its direction as long as one unit of the answer) the
// ray passes nearest to it; none when they go the same way.
[[nodiscard]] inline std::optional<double> along_line(const glm::dvec3& at, const glm::dvec3& direction, const PictureView::Ray& ray) {
    const auto w = at - ray.from;
    const double a = glm::dot(direction, direction), b = glm::dot(direction, ray.along), d = glm::dot(direction, w), e = glm::dot(ray.along, w);
    const double den = a - b * b;
    if (!(den > a * 1e-6)) return std::nullopt;
    return (b * e - d) / den;
}

} // namespace openrts::editor
