// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/track/sections.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <numbers>

#include <glm/geometric.hpp>

namespace openrts::track {
namespace {

constexpr double pi = std::numbers::pi;

[[nodiscard]] double cross(const glm::dvec2 a, const glm::dvec2 b) { return a.x * b.y - a.y * b.x; }

[[nodiscard]] std::string format(const char* pattern, const auto... values) {
    char buffer[256];
    std::snprintf(buffer, sizeof buffer, pattern, values...);
    return buffer;
}

} // namespace

double FittedSection::forward() const { return curved && radius > 0.0 ? radius * std::sin(std::abs(angle)) : length; }

LinePoint section_point(const FittedSection& section, const double s_in) {
    const double s = std::clamp(s_in, 0.0, section.length);
    double forward = s, lateral = 0.0, turn = 0.0;
    if (section.curved && section.radius > 0.0) {
        turn = section.angle * (section.length > 0.0 ? s / section.length : 0.0);
        forward = section.radius * std::sin(std::abs(turn));
        lateral = section.radius * (1.0 - std::cos(turn)) * (turn > 0.0 ? 1.0 : -1.0);
    }
    const double h = section.heading;
    LinePoint point{.at = section.start, .heading = h + turn};
    point.at.x += std::sin(h) * forward + std::cos(h) * lateral;
    point.at.z += std::cos(h) * forward - std::sin(h) * lateral;
    point.at.y -= std::sin(section.pitch) * forward;
    return point;
}

double plan_heading(const glm::dvec2 t) { return std::atan2(t.x, t.y); }

PlanPiece arc_to(const glm::dvec2 from, const glm::dvec2 tangent, const glm::dvec2 to) {
    PlanPiece piece{.from = from, .tangent = tangent};
    const auto chord = to - from;
    const double c = glm::length(chord);
    const double phi = std::atan2(cross(tangent, chord), glm::dot(tangent, chord)); // + to the left
    // A straight when the arc would stand off the chord by under a
    // millimetre (or its radius would be huge).
    const double sagitta = c * 0.5 * std::abs(std::tan(phi * 0.5));
    if (std::abs(phi) < 1e-12 || sagitta < 0.001) {
        piece.length = c;
        return piece;
    }
    piece.curved = true;
    piece.radius = c / (2.0 * std::abs(std::sin(phi)));
    piece.angle = -2.0 * phi;
    piece.length = piece.radius * std::abs(piece.angle);
    return piece;
}

glm::dvec2 circle_tangent(const glm::dvec2 a, const glm::dvec2 b, const glm::dvec2 c) {
    const auto in = b - a, out = c - b;
    const auto v = glm::dot(out, out) * in + glm::dot(in, in) * out;
    return glm::length(v) > 1e-12 ? glm::normalize(v) : glm::normalize(out);
}

std::vector<PlanPiece> biarc(const glm::dvec2 p0, const glm::dvec2 t0, const glm::dvec2 p1, const glm::dvec2 t1) {
    const auto single = arc_to(p0, t0, p1);
    // Where the one arc ends heading: within 1e-6 rad of t1, it is enough.
    const double end_heading = plan_heading(t0) + single.angle;
    const double miss = std::remainder(end_heading - plan_heading(t1), 2.0 * pi);
    if (std::abs(miss) < 1e-6) return {single};
    const auto v = p1 - p0;
    const double vt = glm::dot(v, t0 + t1);
    const double denom = 2.0 * (1.0 - glm::dot(t0, t1));
    double d{};
    if (denom < 1e-12) {
        const double along = glm::dot(v, t0);
        if (std::abs(along) < 1e-9) return {single};
        d = glm::dot(v, v) / (4.0 * along);
    } else {
        d = (-vt + std::sqrt(vt * vt + denom * glm::dot(v, v))) / denom;
    }
    const auto q1 = p0 + d * t0;
    const auto q2 = p1 - d * t1;
    const auto middle = (q1 + q2) * 0.5;
    const auto q = q2 - q1;
    if (glm::length(q) < 1e-12) return {single};
    const auto tm = glm::normalize(q);
    auto first = arc_to(p0, t0, middle);
    auto second = arc_to(middle, tm, p1);
    second.tangent = tm;
    // Two arcs of one curvature: the single arc.
    const auto curvature = [](const PlanPiece& piece) { return piece.curved ? piece.angle / piece.length : 0.0; };
    if (std::abs(curvature(first) - curvature(second)) < 1e-7) return {single};
    return {first, second};
}

double piece_distance(const PlanPiece& piece, const glm::dvec2 point) {
    const auto t = glm::normalize(piece.tangent);
    if (!piece.curved || piece.radius <= 0.0) {
        const double along = std::clamp(glm::dot(point - piece.from, t), 0.0, piece.length);
        return glm::length(point - (piece.from + along * t));
    }
    // The centre: to the right of the tangent for a right turn.
    const glm::dvec2 right{t.y, -t.x};
    const double side = piece.angle > 0.0 ? 1.0 : -1.0;
    const auto centre = piece.from + right * (piece.radius * side);
    const auto from = piece.from - centre;
    const auto to = point - centre;
    // The angle swept from the start to the point, the arc's way.
    double swept = std::atan2(cross(from, to), glm::dot(from, to)); // + to the left (counter-clockwise)
    swept = -swept * side;                                          // + along the arc
    if (swept < 0.0) swept += 2.0 * pi;
    if (swept <= std::abs(piece.angle)) return std::abs(glm::length(to) - piece.radius);
    // Past its ends: the nearer one.
    const double a = -piece.angle; // counter-clockwise turn of the radius vector... as the arc turns
    const double c = std::cos(a), s = std::sin(a);
    const glm::dvec2 end = centre + glm::dvec2{from.x * c - from.y * s, from.x * s + from.y * c};
    return (std::min)(glm::length(point - piece.from), glm::length(point - end));
}

std::uint32_t SectionTable::number(const FittedSection& s) {
    const auto key = s.curved ? std::tuple{true, std::llround(s.angle * 1e9), std::llround(s.radius * 1e4)}
                              : std::tuple{false, std::llround(s.length * 1e4), std::int64_t{0}};
    if (const auto it = numbers.find(key); it != numbers.end()) return it->second;
    const auto n = next++;
    numbers.emplace(key, n);
    ++count;
    text += s.curved ? format("\tTrackSection ( SectionCurve ( 1 ) %u %.9g %.4f )\r\n", n, std::get<1>(key) * 1e-9, std::get<2>(key) * 1e-4)
                     : format("\tTrackSection ( SectionCurve ( 0 ) %u %.4f 0 )\r\n", n, std::get<1>(key) * 1e-4);
    return n;
}

TilePlace tile_place(const glm::dvec3 p, const std::int32_t origin_x, const std::int32_t origin_z) {
    const auto offset = [](const double v) { return static_cast<std::int32_t>(std::floor((v + msts_tile_size * 0.5) / msts_tile_size)); };
    const auto dx = offset(p.x), dz = offset(p.z);
    return {origin_x + dx, origin_z + dz, p.x - dx * msts_tile_size, p.y, p.z - dz * msts_tile_size};
}

std::array<double, 4> qdirection(const double h, const double p) {
    const double sp = std::sin(p * 0.5), cp = std::cos(p * 0.5), sh = std::sin(h * 0.5), ch = std::cos(h * 0.5);
    return {-sp * ch, -cp * sh, sp * sh, cp * ch};
}

} // namespace openrts::track
