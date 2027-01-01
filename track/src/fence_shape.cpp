// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// A fence's mesh (fence.hpp): its posts, and between two of them a panel of
// concrete, corrugated sheets on two rails, a wire mesh, rails, or a wall
// under a coping. The panels of a run meet on the line between their two
// ways, so a curve and a corner have no gap.

#include <openrts/track/fence.hpp>

#include "structure_builder.hpp"

#include <openrts/track/geometry.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <utility>

#include <glm/geometric.hpp>

namespace openrts::track {

namespace {

using Stuff = StructureStuff;

constexpr double piece_length = 100.0; // m
constexpr double foot = 0.4;           // m under the ground
constexpr double clear = 0.05;         // m a sheet or a mesh hangs over it
constexpr glm::dvec3 up{0.0, 1.0, 0.0};

constexpr double panel_thick = 0.10, panel_post = 0.18, panel_cap = 0.06;
constexpr double panel_wide = 4.0, panel_high = 2.5; // m: what the picture of a concrete panel covers (its stuff's size)
constexpr double steel_post = 0.06;
constexpr double wave = 0.15, wave_deep = 0.024; // the sheets' profile
constexpr double wall_thick = 0.25, coping_wide = 0.37, coping_high = 0.08;

glm::dvec2 plan_of(const glm::dvec3& p) { return {p.x, p.z}; }
glm::dvec3 raised(const glm::dvec2& p, const double y) { return {p.x, y, p.y}; }

Stuff sheet_of(const FencePaint paint) {
    switch (paint) {
    case FencePaint::green: return Stuff::sheet_green;
    case FencePaint::brown: return Stuff::sheet_brown;
    case FencePaint::grey: return Stuff::sheet_grey;
    }
    return Stuff::sheet_green;
}

} // namespace

std::size_t fence_piece_count(const double length) noexcept {
    return (std::max)(std::size_t{1}, static_cast<std::size_t>(std::lround(length / piece_length)));
}
glm::dvec3 fence_piece_origin(const FenceLine& line, const std::size_t piece) {
    return line.point(line.length() * (static_cast<double>(piece) + 0.5) / static_cast<double>(fence_piece_count(line.length())));
}

struct FenceShape::Impl {
    FenceFields fence;
    std::shared_ptr<const FenceLine> line;
    std::size_t count = 1;
    double height = 2.0;

    // A span as it stands: its ends on the line, how far aside its faces are
    // there (a metre off the axis is `aside`), its base and its top.
    struct Span {
        double from = 0.0, to = 0.0;
        std::array<glm::dvec2, 2> plan{};
        std::array<glm::dvec2, 2> aside{};
        std::array<double, 2> ground{};
        std::array<double, 2> base{}; // what its height is over
        double lowest = 0.0;          // the ground under it, relative to its line between the two
        glm::dvec2 way{0.0, 1.0};
        bool first = false, last = false; // of a run: a post alone there, its end closed
    };
    std::vector<Span> spans;
    struct Post {
        glm::dvec2 plan{0.0};
        glm::dvec2 way{0.0, 1.0};
        double ground = 0.0, top = 0.0;
        double along = 0.0;
    };
    std::vector<Post> posts;

    void lay_out() {
        height = std::clamp(fence.height, fence_height_least, fence_height_most);
        bool open = true; // nothing before the next span
        for (const auto& s : fence_spans(fence, *line)) {
            if (s.gate) {
                if (!spans.empty()) spans.back().last = true;
                open = true;
                continue;
            }
            Span span;
            span.from = s.from, span.to = s.to;
            const auto a = line->at(s.from), b = line->at(s.to);
            span.plan = {a.plan, b.plan};
            span.ground = {a.ground, b.ground};
            const auto d = b.plan - a.plan;
            if (glm::length(d) < 0.05) continue;
            span.way = glm::normalize(d);
            const glm::dvec2 side{span.way.y, -span.way.x};
            span.aside = {side, side};
            double highest = (std::max)(a.ground, b.ground), lowest = 0.0;
            const int parts = (std::max)(1, static_cast<int>(std::ceil(s.to - s.from)));
            for (int i = 0; i <= parts; ++i) {
                const double t = static_cast<double>(i) / parts, y = line->at(s.from + (s.to - s.from) * t).ground;
                highest = (std::max)(highest, y);
                lowest = (std::min)(lowest, y - (fence.stepped ? 0.0 : a.ground + (b.ground - a.ground) * t));
                if (fence.stepped) lowest = i == 0 ? y : (std::min)(lowest, y);
            }
            if (fence.stepped) span.base = {highest, highest}, span.lowest = lowest - highest;
            else span.base = span.ground, span.lowest = lowest;
            span.first = open;
            if (!open) {
                // Met half way between the two ways.
                auto& before = spans.back();
                const auto mean = before.aside[1] + side;
                const double long_ = glm::length(mean);
                if (long_ > 0.7) { // (sharper than some 140 degrees: each its own end)
                    const auto n = mean / long_;
                    before.aside[1] = span.aside[0] = n / glm::dot(n, side);
                }
            }
            open = false;
            spans.push_back(span);
        }
        if (!spans.empty()) spans.back().last = true;
        for (std::size_t i = 0; i < spans.size(); ++i) {
            const auto& s = spans[i];
            const double over = s.first ? s.base[0] : (std::max)(s.base[0], spans[i - 1].base[1]);
            const auto turned = s.first ? s.way : glm::normalize(s.way + spans[i - 1].way + s.way * 1e-6);
            posts.push_back({s.plan[0], turned, s.ground[0], over + height, s.from});
            if (s.last) posts.push_back({s.plan[1], s.way, s.ground[1], s.base[1] + height, s.to});
        }
    }

    [[nodiscard]] std::size_t piece_at(const double along) const {
        const double length = line->length();
        return (std::min)(count - 1, static_cast<std::size_t>((std::max)(0.0, along / length * static_cast<double>(count))));
    }
    [[nodiscard]] static glm::dvec2 worn(const double down, const double along) { return {std::clamp(down, 0.004, 0.996), along / 64.0}; }

    // A panel's face `off` m aside, from `low` to `high` over its base; what
    // is painted on it by the metre or, `whole`, once over all of it.
    void panel_face(Builder& out, const Stuff stuff, const int material, const Span& s, const double off, const double low, const double high, const bool whole) const {
        const auto p = [&](const std::size_t e, const double y) { return raised(s.plan[e] + s.aside[e] * off, s.base[e] + y); };
        const double w = whole ? panel_wide : s.to - s.from, h = whole ? panel_high : high - low;
        double u0 = whole ? 0.0 : s.from, u1 = u0 + w;
        // (Every other one or so mirrored: no two beside each other stained alike all along.)
        if (whole && (static_cast<std::uint32_t>(std::lround(s.from * 10.0)) * 2654435761u >> 28 & 1u)) std::swap(u0, u1);
        const glm::dvec2 side{s.way.y, -s.way.x};
        structure_face(out, stuff, material, {p(0, high), p(1, high), p(1, low), p(0, low)}, {{{u0, 0.0}, {u1, 0.0}, {u1, h}, {u0, h}}},
                       {{worn(0.0, s.from), worn(0.0, s.to), worn(1.0, s.to), worn(1.0, s.from)}}, raised(side, 0.0) * (off < 0.0 ? -1.0 : 1.0));
    }
    // A bar along a span: its middle `off` aside, `y` over its base.
    void rail(Builder& out, const Span& s, const double off, const double y, const double half_wide, const double half_high) const {
        const auto a = raised(s.plan[0] + s.aside[0] * off, s.base[0] + y), b = raised(s.plan[1] + s.aside[1] * off, s.base[1] + y);
        const auto d = b - a;
        const double long_ = glm::length(d);
        const auto dir = d / long_;
        const glm::dvec3 side{s.way.y, 0.0, -s.way.x};
        structure_box(out, Stuff::steel, (a + b) * 0.5, side * half_wide, glm::normalize(glm::cross(side, dir)) * half_high, dir * (long_ * 0.5), 0b001111);
    }
    void post(Builder& out, const Stuff stuff, const Post& p, const double half, const double over, const double off, const int level) const {
        const glm::dvec3 side{p.way.y, 0.0, -p.way.x};
        const double low = p.ground - foot, high = p.top + over;
        structure_box(out, stuff, raised(p.plan, (low + high) * 0.5) + side * off, side * half, up * ((high - low) * 0.5), raised(p.way, 0.0) * half,
                      level < 2 ? 0b110111 : 0b110011);
    }
    // From a top down into the ground, a metre of picture for a metre: a
    // plinth, a wall's side.
    void skirt(Builder& out, const Stuff stuff, const int material, const Span& s, const double off, const double top) const {
        const glm::dvec2 side{s.way.y, -s.way.x};
        const auto p = [&](const std::size_t e, const double y) { return raised(s.plan[e] + s.aside[e] * off, s.base[e] + y); };
        const double low = s.lowest - foot, deep = top - low;
        const double seen = (std::max)(top - s.lowest, 0.1);
        structure_face(out, stuff, material, {p(0, top), p(1, top), p(1, low), p(0, low)}, {{{0.0, s.from}, {0.0, s.to}, {deep, s.to}, {deep, s.from}}},
                       {{{0.004, s.from / 64.0}, {0.004, s.to / 64.0}, {deep / seen, s.to / 64.0}, {deep / seen, s.from / 64.0}}}, raised(side, 0.0) * (off < 0.0 ? -1.0 : 1.0));
    }
    // A flat strip across a span, up or down.
    void strip(Builder& out, const Stuff stuff, const Span& s, const double half, const double y, const bool upward) const {
        const auto p = [&](const std::size_t e, const double off) { return raised(s.plan[e] + s.aside[e] * off, s.base[e] + y); };
        structure_face(out, stuff, 0, {p(0, -half), p(1, -half), p(1, half), p(0, half)}, {{{0.0, s.from}, {0.0, s.to}, {half * 2.0, s.to}, {half * 2.0, s.from}}},
                       {{{0.02, 0.0}, {0.02, 0.0}, {0.02, 0.0}, {0.02, 0.0}}}, upward ? up : -up);
    }
    // A solid's end, from its top to the ground.
    void end_face(Builder& out, const Stuff stuff, const Span& s, const std::size_t e, const double half, const double low, const double high) const {
        const auto p = [&](const double off, const double y) { return raised(s.plan[e] + s.aside[e] * off, s.base[e] + y); };
        const double w = half * 2.0, h = high - low;
        structure_face(out, stuff, 0, {p(-half, high), p(half, high), p(half, low), p(-half, low)}, {{{0.0, 0.0}, {0.0, w}, {h, w}, {h, 0.0}}},
                       {{{0.02, 0.0}, {0.02, 0.0}, {0.9, 0.0}, {0.9, 0.0}}}, raised(s.way, 0.0) * (e == 0 ? -1.0 : 1.0));
    }

    void add_span(Builder& out, const Span& s, const int level) const {
        const int own = fence.material.path.empty() ? 0 : 1;
        switch (fence.kind) {
        case FenceKind::concrete: {
            const double half = panel_thick * 0.5;
            for (const double off : {half, -half}) {
                panel_face(out, Stuff::fence_panel, own, s, off, 0.0, height, own == 0);
                skirt(out, Stuff::wall, 0, s, off, 0.0);
            }
            if (level < 2) strip(out, Stuff::edging, s, half, height, true);
            break;
        }
        case FenceKind::sheet: {
            const auto stuff = sheet_of(fence.paint);
            const double low = (std::min)(s.lowest + clear, height * 0.5);
            // (Its hollows clear of the posts and the rails.)
            const double front = steel_post * 0.5 + wave_deep + 0.006;
            if (level == 0) {
                // The profile itself: a quarter of a wave each, flat, sloped, flat, sloped.
                const double long_ = s.to - s.from;
                const int waves = (std::max)(1, static_cast<int>(std::lround(long_ / wave)));
                const auto deep = [](const int q) { return q % 4 < 2 ? 0.0 : -wave_deep; };
                const auto at = [&](const int q, const double y) {
                    const double t = static_cast<double>(q) / (waves * 4);
                    const auto off = s.aside[0] + (s.aside[1] - s.aside[0]) * t;
                    const auto p = s.plan[0] + (s.plan[1] - s.plan[0]) * t + off * (front + deep(q));
                    return raised(p, s.base[0] + (s.base[1] - s.base[0]) * t + y);
                };
                const glm::dvec3 side{s.way.y, 0.0, -s.way.x};
                for (int q = 0; q < waves * 4; ++q) {
                    const double u0 = s.from + long_ * q / (waves * 4), u1 = s.from + long_ * (q + 1) / (waves * 4);
                    for (const double sign : {1.0, -1.0})
                        structure_face(out, sign > 0.0 ? stuff : Stuff::sheet_grey, sign > 0.0 ? own : 0, {at(q, height), at(q + 1, height), at(q + 1, low), at(q, low)},
                                       {{{u0, 0.0}, {u1, 0.0}, {u1, height - low}, {u0, height - low}}}, {{worn(0.0, u0), worn(0.0, u1), worn(1.0, u1), worn(1.0, u0)}}, side * sign);
                }
            } else {
                panel_face(out, stuff, own, s, front - wave_deep * 0.5, low, height, false);
                panel_back(out, Stuff::sheet_grey, s, front - wave_deep * 0.5, low, height);
            }
            if (level < 2)
                for (const double y : {height - 0.30, (std::max)(0.35, low + 0.25)}) rail(out, s, steel_post * 0.5 - 0.02, y, 0.02, 0.02);
            break;
        }
        case FenceKind::mesh: {
            // (Level panels come down to the lowest ground under each.)
            const double low = fence.stepped ? (std::min)(s.lowest + clear, height * 0.5) : clear;
            panel_face(out, Stuff::fence_mesh, own, s, 0.004, low, height - 0.02, false);
            panel_back(out, Stuff::fence_mesh, s, 0.004, low, height - 0.02);
            if (level == 0)
                for (const double y : {height - 0.02, (height + low) * 0.5, low}) rail(out, s, 0.0, y, 0.003, 0.003);
            break;
        }
        case FenceKind::railing:
            rail(out, s, 0.0, height, 0.028, 0.02);
            if (level < 2)
                for (double y = height - 0.36; y > 0.12; y -= 0.36) rail(out, s, 0.0, y, 0.014, 0.014);
            break;
        case FenceKind::wall: {
            const double half = wall_thick * 0.5, over = coping_wide * 0.5, under = height - coping_high;
            for (const double sign : {1.0, -1.0}) {
                skirt(out, Stuff::wall, own, s, half * sign, under);
                panel_face(out, Stuff::edging, 0, s, over * sign, under, height, false);
                if (level == 0) strip_under(out, s, half * sign, over * sign, under);
            }
            strip(out, Stuff::edging, s, over, height, true);
            break;
        }
        }
    }
    // A panel's other side: the same places, looking the other way.
    void panel_back(Builder& out, const Stuff stuff, const Span& s, const double off, const double low, const double high) const {
        const auto p = [&](const std::size_t e, const double y) { return raised(s.plan[e] + s.aside[e] * off, s.base[e] + y); };
        const double h = high - low;
        structure_face(out, stuff, 0, {p(0, high), p(1, high), p(1, low), p(0, low)}, {{{s.from, 0.0}, {s.to, 0.0}, {s.to, h}, {s.from, h}}},
                       {{worn(0.0, s.from), worn(0.0, s.to), worn(1.0, s.to), worn(1.0, s.from)}}, -raised({s.way.y, -s.way.x}, 0.0));
    }
    void strip_under(Builder& out, const Span& s, const double in, const double to, const double y) const {
        const auto p = [&](const std::size_t e, const double off) { return raised(s.plan[e] + s.aside[e] * off, s.base[e] + y); };
        structure_face(out, Stuff::edging, 0, {p(0, in), p(1, in), p(1, to), p(0, to)}, {{{0.0, s.from}, {0.0, s.to}, {0.06, s.to}, {0.06, s.from}}},
                       {{{0.02, 0.0}, {0.02, 0.0}, {0.02, 0.0}, {0.02, 0.0}}}, -up);
    }
    // Where a wall or a panel stops, and where two stand at two heights.
    void add_ends(Builder& out, const std::size_t i) const {
        const auto& s = spans[i];
        if (fence.kind != FenceKind::wall) return;
        const double half = wall_thick * 0.5, over = coping_wide * 0.5, under = height - coping_high;
        for (const std::size_t e : {std::size_t{0}, std::size_t{1}}) {
            const bool alone = e == 0 ? s.first : s.last;
            const Span* beside = alone ? nullptr : &spans[e == 0 ? i - 1 : i + 1];
            const double theirs = beside ? beside->base[1 - e] : -1e9;
            if (beside && theirs >= s.base[e] - 1e-3) continue;
            end_face(out, Stuff::wall, s, e, half, alone ? s.lowest - foot : (std::max)(theirs - s.base[e], s.lowest - foot), under);
            end_face(out, Stuff::edging, s, e, over, under, height);
        }
    }
    void add_post(Builder& out, const Post& p, const int level) const {
        switch (fence.kind) {
        case FenceKind::concrete: post(out, Stuff::edging, p, panel_post * 0.5, panel_cap, 0.0, level); break;
        case FenceKind::sheet:
            if (level < 2) post(out, Stuff::steel, p, steel_post * 0.5, -0.04, 0.0, level);
            break;
        case FenceKind::mesh: post(out, Stuff::steel, p, steel_post * 0.5, 0.06, 0.0, level); break;
        case FenceKind::railing: post(out, Stuff::steel, p, 0.025, 0.0, 0.0, level); break;
        case FenceKind::wall: break;
        }
    }

    [[nodiscard]] StructureShape piece(const std::size_t index, const glm::dvec3& origin) const {
        StructureShape shape;
        if (!line->ok() || index >= count) return shape;
        Builder out(shape, origin);
        if (!fence.material.path.empty()) shape.materials.push_back({fence.material.path, static_cast<float>(std::clamp(fence.material_size, 0.1, 100.0))});
        // What one sees through is not drawn from afar.
        const bool open = fence.kind == FenceKind::mesh || fence.kind == FenceKind::railing;
        const std::vector<float> far = open ? std::vector<float>{60.0f, 500.0f} : std::vector<float>{60.0f, 300.0f, 3000.0f};
        for (int level = 0; level < static_cast<int>(far.size()); ++level) {
            for (std::size_t i = 0; i < spans.size(); ++i) {
                if (piece_at((spans[i].from + spans[i].to) * 0.5) != index) continue;
                add_span(out, spans[i], level);
                add_ends(out, i);
            }
            for (const auto& p : posts)
                if (piece_at(p.along) == index) add_post(out, p, level);
            out.end_level(level);
        }
        shape.level_distances = far;
        for (const auto& s : spans) {
            if (piece_at((s.from + s.to) * 0.5) != index) continue;
            const auto middle = (s.plan[0] + s.plan[1]) * 0.5 - plan_of(origin);
            shape.footprint.push_back({{static_cast<float>(middle.x), static_cast<float>(middle.y)},
                                       {static_cast<float>(s.way.x), static_cast<float>(s.way.y)},
                                       static_cast<float>(glm::length(s.plan[1] - s.plan[0]) * 0.5 + 0.1),
                                       fence.kind == FenceKind::wall ? 0.20f : 0.10f});
        }
        shape.hash = shape_hash(shape);
        return shape;
    }
};

FenceShape::FenceShape(const FenceFields& fence, std::shared_ptr<const FenceLine> line) : impl_(std::make_unique<Impl>()) {
    auto& impl = *impl_;
    impl.fence = fence;
    impl.line = line ? std::move(line) : std::make_shared<const FenceLine>();
    if (!impl.line->ok()) return;
    impl.count = fence_piece_count(impl.line->length());
    impl.lay_out();
}
FenceShape::~FenceShape() = default;
FenceShape::FenceShape(FenceShape&&) noexcept = default;
FenceShape& FenceShape::operator=(FenceShape&&) noexcept = default;

std::size_t FenceShape::pieces() const noexcept { return impl_->line->ok() ? impl_->count : 0; }
glm::dvec3 FenceShape::piece_origin(const std::size_t piece) const { return fence_piece_origin(*impl_->line, piece); }
formats::StructureShape FenceShape::piece(const std::size_t piece) const { return impl_->piece(piece, piece_origin(piece)); }

} // namespace openrts::track
