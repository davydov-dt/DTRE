// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/track/turnout.hpp>

#include <cmath>
#include <cstdio>
#include <numbers>

namespace openrts::track {

namespace json5 = core::json5;

namespace {

constexpr double degrees = std::numbers::pi / 180.0;

std::string number_text(const double value) {
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%g", value);
    std::string out = buffer;
    for (auto& c : out)
        if (c == '.') c = 'p';
    return out;
}

} // namespace

void describe(reflect::Type<TurnoutParameters>& type) {
    type.name("TurnoutParameters");
    type.field("name", &TurnoutParameters::name, {.label = "Name"});
    type.field("mark", &TurnoutParameters::mark, {.label = "The frog's mark 1/N: N", .min = 2.0});
    type.field("radius", &TurnoutParameters::radius, {.label = "The switch curve's radius (the axis)", .unit = "m", .min = 0.0});
    type.field("front", &TurnoutParameters::front, {.label = "From the toe to the switch's point", .unit = "m", .min = 0.0});
    type.field("tail", &TurnoutParameters::tail, {.label = "Past the frog's centre", .unit = "m", .min = 0.0});
    type.field("gauge", &TurnoutParameters::gauge, {.label = "Gauge", .unit = "m", .min = 0.0});
    type.field("spacing", &TurnoutParameters::spacing, {.label = "Between the axes at the fouling point", .unit = "m", .min = 0.0});
    type.field("left", &TurnoutParameters::left, {.label = "Diverging to the left"});
}

TurnoutDesign turnout_design(const TurnoutParameters& p, std::string& error) {
    error.clear();
    TurnoutDesign g;
    if (!(p.mark >= 3.0 && p.mark <= 60.0)) {
        error = "the frog's mark must be 1/3 to 1/60";
        return g;
    }
    if (!(p.radius >= 30.0 && p.radius <= 10000.0)) {
        error = "the switch curve's radius must be 30 to 10000 m";
        return g;
    }
    if (!(p.gauge >= 0.5 && p.gauge <= 2.5)) {
        error = "the gauge must be 0.5 to 2.5 m";
        return g;
    }
    if (!(p.front >= 0.0 && p.front <= 100.0 && p.tail >= 0.0 && p.tail <= 100.0)) {
        error = "the lengths before the switch and past the frog must be 0 to 100 m";
        return g;
    }
    const double a = std::atan(1.0 / p.mark);
    const double s = std::sin(a), c = std::cos(a);
    g.angle = a;
    g.curve = p.radius * a;
    // The frog's centre: the diverging track's axis S(1 + cos a)/2 off the
    // straight's (its left rail on the straight's right rail).
    const double at_frog = p.gauge * (1.0 + c) / 2.0;
    const double after_curve = p.radius * (1.0 - c);
    g.insert = (at_frog - after_curve) / s;
    if (g.insert < -1e-9) {
        error = "the switch curve runs past the frog: take a smaller radius or a larger N";
        return g;
    }
    g.insert = std::max(0.0, g.insert);
    if (!(p.spacing > at_frog + 1e-3 && p.spacing <= 50.0)) {
        error = "the spacing at the fouling point must be over the gauge and at most 50 m";
        return g;
    }
    // The diverging axis's point at the frog, the frog's centre on the
    // straight's right rail.
    const double axis_z = p.front + p.radius * s + g.insert * c;
    const double frog_z = axis_z + p.gauge / 2.0 * s;
    g.theoretical = frog_z - p.front;
    g.length = frog_z + p.tail;
    g.diverging = p.front + g.curve + g.insert + p.tail;
    g.offset = at_frog + p.tail * s;
    // The fouling point: the diverging axis `spacing` off, its straight run
    // on past the piece.
    g.clearance = axis_z + (p.spacing - at_frog) / s * c;
    return g;
}

TrackPieceDefinition turnout_piece(const TurnoutParameters& p, std::string& error) {
    TrackPieceDefinition piece;
    const auto g = turnout_design(p, error);
    if (!error.empty()) return piece;
    piece.name = p.name;
    piece.gauge = static_cast<float>(p.gauge);
    piece.main_route = 0;
    piece.clearance = static_cast<float>(g.clearance);
    // The straight route.
    PiecePath straight;
    straight.elements.push_back({.kind = ElementKind::straight, .length = static_cast<float>(g.length)});
    straight.from = 0;
    straight.to = 1;
    // The diverging one.
    PiecePath diverging;
    if (p.front > 0.0) diverging.elements.push_back({.kind = ElementKind::straight, .length = static_cast<float>(p.front)});
    diverging.elements.push_back(
        {.kind = ElementKind::arc, .radius = static_cast<float>(p.radius), .angle = static_cast<float>(g.angle / degrees)});
    if (g.insert + p.tail > 1e-4) diverging.elements.push_back({.kind = ElementKind::straight, .length = static_cast<float>(g.insert + p.tail)});
    diverging.from = 0;
    diverging.to = 2;
    const auto end = path_pose(diverging, path_length(diverging));
    piece.connectors.push_back({{0.0f, 0.0f, 0.0f}, 180.0f});
    piece.connectors.push_back({{0.0f, 0.0f, static_cast<float>(g.length)}, 0.0f});
    piece.connectors.push_back({{static_cast<float>(end.position.x), 0.0f, static_cast<float>(end.position.y)}, static_cast<float>(end.heading / degrees)});
    piece.paths.push_back(std::move(straight));
    piece.paths.push_back(std::move(diverging));
    return p.left ? mirror_piece(piece) : piece;
}

std::string save_turnout_piece(const TrackPieceDefinition& piece, const TurnoutParameters& parameters) {
    auto text = save_piece(piece);
    // Beside `piece`: before the file's closing brace.
    const auto close = text.rfind('}');
    if (close == std::string::npos) return text;
    text.insert(close, "    turnout: " + json5::write(reflect::to_json5(parameters)) + ",\n");
    return text;
}

std::optional<TurnoutParameters> turnout_parameters(const std::string_view text) {
    const auto parsed = json5::parse(text);
    if (!parsed.ok() || !parsed.value->is_object()) return std::nullopt;
    const auto* turnout = parsed.value->find("turnout");
    if (!turnout || !turnout->is_object()) return std::nullopt;
    TurnoutParameters p;
    reflect::Reading reading;
    reflect::from_json5(p, *turnout, reading);
    return p;
}

std::string turnout_file_stem(const TurnoutParameters& p) {
    return "turnout_1-" + number_text(p.mark) + "_R" + number_text(p.radius) + (p.left ? "_left" : "_right");
}

} // namespace openrts::track
