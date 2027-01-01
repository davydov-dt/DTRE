// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Fences and walls in the track scene (docs/editor.md, "Fences"): one fence
// is one object with a TrackFence, along its own points or, with a
// TrackAttachment, along the track beside it (that far from its axis, the
// way the trains go). The placer (placements.hpp) hands it on in pieces as
// formats::StructureShape, the same for the editor and the built route.
//
// - Its posts stand on the ground: `levels` are the ground's heights along
//   it, taken by the editor, for the game has no ground when it places it.
// - Between two corners the posts are evenly apart, near `step`; a gate is
//   an opening with a post on each side of it.
// - Between two posts it goes along the slope, or level (`stepped`), each
//   panel then a step from the next.
//
// Lengths in metres, headings as geometry.hpp's; "along" is from its first
// end.

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

#include <openrts/formats/route_world.hpp>
#include <openrts/scene/components.hpp>
#include <openrts/scene/scene.hpp>
#include <openrts/track/attach.hpp>

namespace openrts::track {

struct FencePoint;
struct FenceGate;
struct TrackFence;
void describe(reflect::Type<FencePoint>& type);
void describe(reflect::Type<FenceGate>& type);
void describe(reflect::Type<TrackFence>& type);

inline constexpr double fence_height_least = 0.3, fence_height_most = 6.0;
inline constexpr double fence_step_least = 1.0, fence_step_most = 8.0;
inline constexpr double fence_gate_least = 0.8, fence_gate_most = 30.0;
// Between two of `levels`, at most.
inline constexpr double fence_level_step = 1.0;
inline constexpr double fence_longest = 10000.0;

enum class FenceKind : std::uint8_t { concrete, sheet, mesh, railing, wall };
enum class FencePaint : std::uint8_t { green, brown, grey }; // the sheets'

struct FencePoint {
    glm::dvec3 place{0.0}; // from the object's Transform
    bool operator==(const FencePoint&) const = default;
};
struct FenceGate {
    double at = 0.0; // its middle, along the fence
    double width = 4.0;
    bool operator==(const FenceGate&) const = default;
};

struct FenceFields {
    FenceKind kind = FenceKind::concrete;
    double height = 2.5;
    double step = 4.0; // between two posts, about
    bool stepped = true;
    FencePaint paint = FencePaint::green;
    reflect::AssetPath material; // its panels' own (a .material.json5)
    double material_size = 2.0;  // m its picture covers
    std::vector<FencePoint> points; // two at least; along the track: none
    double length = 0.0;            // along the track
    std::vector<FenceGate> gates;
    std::vector<double> levels; // the ground, from the Transform's height, evenly from its start to its end
    bool operator==(const FenceFields& other) const;
};

struct TrackFence final : scene::ComponentOf<TrackFence>, FenceFields {
    TrackFence& operator=(const FenceFields& fields) {
        FenceFields::operator=(fields);
        return *this;
    }
};

[[nodiscard]] bool is_fence_object(const scene::Object& object) noexcept;
// What a new one of a kind has.
[[nodiscard]] double fence_height_of(FenceKind kind) noexcept;
[[nodiscard]] double fence_step_of(FenceKind kind) noexcept;
[[nodiscard]] bool fence_stepped_of(FenceKind kind) noexcept;

// Where a fence runs, the route's metres.
class FenceLine {
public:
    FenceLine() = default;
    FenceLine(const scene::Object& object, const scene::Scene& scene, const PieceSource& pieces);

    struct Place {
        glm::dvec2 plan{0.0};
        double heading = 0.0; // the way it runs
        double ground = 0.0;
    };
    [[nodiscard]] bool ok() const noexcept { return length_ > 0.0; }
    [[nodiscard]] double length() const noexcept { return length_; }
    [[nodiscard]] Place at(double along) const;
    [[nodiscard]] glm::dvec3 point(double along) const; // on the ground
    // Where it turns: the corners' places along it (none along the track).
    [[nodiscard]] const std::vector<double>& corners() const noexcept { return corners_; }
    // The nearest place along it to a point, in plan.
    struct Near {
        double along = 0.0, distance = 1e300;
    };
    [[nodiscard]] Near nearest(const glm::dvec2& place) const;
    // How many levels it takes; where the i-th is.
    [[nodiscard]] std::size_t level_count() const noexcept;
    [[nodiscard]] double level_at(std::size_t i) const noexcept;
    // Its way alone as a number: another where it runs otherwise.
    [[nodiscard]] std::uint64_t key() const noexcept { return key_; }

private:
    std::vector<glm::dvec2> plan_;
    std::vector<double> along_;
    std::vector<double> corners_;
    std::vector<double> levels_; // the route's
    double base_ = 0.0;
    double length_ = 0.0;
    std::uint64_t key_ = 0;
};

// Its spans, post to post, in order; a gate's opening is between two.
struct FenceSpan {
    double from = 0.0, to = 0.0;
    bool gate = false;
};
[[nodiscard]] std::vector<FenceSpan> fence_spans(const FenceFields& fence, const FenceLine& line);

class FenceShape {
public:
    FenceShape(const FenceFields& fence, std::shared_ptr<const FenceLine> line);
    ~FenceShape();
    FenceShape(FenceShape&&) noexcept;
    FenceShape& operator=(FenceShape&&) noexcept;

    [[nodiscard]] std::size_t pieces() const noexcept;
    [[nodiscard]] glm::dvec3 piece_origin(std::size_t piece) const;
    [[nodiscard]] formats::StructureShape piece(std::size_t piece) const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
[[nodiscard]] std::size_t fence_piece_count(double length) noexcept;
[[nodiscard]] glm::dvec3 fence_piece_origin(const FenceLine& line, std::size_t piece);

void register_fence_components(scene::Registry& registry);

} // namespace openrts::track
