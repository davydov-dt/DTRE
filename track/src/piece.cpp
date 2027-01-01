// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/track/piece.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace openrts::track {

namespace json5 = core::json5;

namespace {

constexpr double degrees = std::numbers::pi / 180.0;
constexpr std::string_view format_name = "openrts.trackpiece";
constexpr int format_version = 1;

} // namespace

void describe(reflect::Type<PieceConnector>& type) {
    type.name("PieceConnector");
    type.field("position", &PieceConnector::position, {.label = "Position", .unit = "m"});
    type.field("heading", &PieceConnector::heading, {.label = "Heading out", .unit = "°"});
}

void describe(reflect::Type<PieceElement>& type) {
    type.name("PieceElement");
    type.choice("kind", &PieceElement::kind,
                {{ElementKind::straight, "straight"}, {ElementKind::arc, "arc"}, {ElementKind::clothoid, "clothoid"}},
                {.label = "Kind"});
    type.field("length", &PieceElement::length, {.label = "Length", .unit = "m", .min = 0.0});
    type.field("radius", &PieceElement::radius, {.label = "Radius", .unit = "m", .min = 0.0});
    type.field("angle", &PieceElement::angle, {.label = "Angle", .unit = "°"});
    type.field("curvature_start", &PieceElement::curvature_start, {.label = "Curvature at the start", .unit = "1/m"});
    type.field("curvature_end", &PieceElement::curvature_end, {.label = "Curvature at the end", .unit = "1/m"});
    type.field("skew", &PieceElement::skew, {.label = "Skew", .unit = "°"});
}

void describe(reflect::Type<PiecePath>& type) {
    type.name("PiecePath");
    type.field("start", &PiecePath::start, {.label = "Start point", .unit = "m"});
    type.field("heading", &PiecePath::heading, {.label = "Heading", .unit = "°"});
    type.field("elements", &PiecePath::elements, {.label = "Elements"});
    type.field("from", &PiecePath::from, {.label = "From connector"});
    type.field("to", &PiecePath::to, {.label = "To connector"});
}

void describe(reflect::Type<TrackPieceDefinition>& type) {
    type.name("TrackPieceDefinition");
    type.field("name", &TrackPieceDefinition::name, {.label = "Name"});
    type.field("gauge", &TrackPieceDefinition::gauge, {.label = "Gauge", .unit = "m", .min = 0.0});
    type.field("connectors", &TrackPieceDefinition::connectors, {.label = "Connectors"});
    type.field("paths", &TrackPieceDefinition::paths, {.label = "Paths"});
    type.field("main_route", &TrackPieceDefinition::main_route, {.label = "Main route"});
    type.field("clearance", &TrackPieceDefinition::clearance, {.label = "Clearance", .unit = "m", .min = 0.0});
    type.field("model", &TrackPieceDefinition::model, {.label = "Model file", .asset = "model"});
    type.field("straight_frame", &TrackPieceDefinition::straight_frame, {.label = "Blades' frame: straight"});
    type.field("diverging_frame", &TrackPieceDefinition::diverging_frame, {.label = "Blades' frame: diverging"});
    type.field("by_hand", &TrackPieceDefinition::by_hand, {.label = "Thrown by hand (a turnout)"});
}

Element PieceElement::element() const {
    switch (kind) {
    case ElementKind::straight: {
        auto e = Element::straight(length);
        e.skew = skew * degrees;
        return e;
    }
    case ElementKind::arc: return Element::arc(radius, angle * degrees);
    case ElementKind::clothoid: return Element::clothoid(length, curvature_start, curvature_end);
    }
    return {};
}

double path_length(const PiecePath& path) {
    double length = 0.0;
    for (const auto& e : path.elements) length += e.element().length;
    return length;
}

PlanPose path_pose(const PiecePath& path, const double s) {
    PlanPose at{{path.start.x, path.start.z}, path.heading * degrees};
    double left = (std::max)(0.0, s);
    for (const auto& piece : path.elements) {
        const auto e = piece.element();
        if (left <= e.length) return advance(at, e, left);
        at = advance(at, e, e.length);
        left -= e.length;
    }
    return at;
}

double path_curvature(const PiecePath& path, const double s) {
    double left = (std::max)(0.0, s), curvature = 0.0;
    for (const auto& piece : path.elements) {
        const auto e = piece.element();
        curvature = e.curvature((std::min)(left, e.length));
        if (left <= e.length) break;
        left -= e.length;
    }
    return curvature;
}

TrackPieceDefinition piece_from_msts(const formats::TrackShapeDefinition& shape, const formats::TrackSectionLibrary& sections,
                                     std::string& error) {
    TrackPieceDefinition piece;
    piece.name = shape.file_name;
    piece.model.path = shape.file_name;
    piece.main_route = shape.main_route;
    piece.clearance = shape.clearance_distance;
    piece.by_hand = shape.manual_junction;
    bool gauge_set = false;
    // A connector: one already there within 1 cm and 1 degree, else a new one.
    const auto connector = [&](const glm::vec3& position, const double heading) -> std::uint32_t {
        const float h = static_cast<float>(wrap_angle(heading * degrees) / degrees);
        for (std::uint32_t i = 0; i < piece.connectors.size(); ++i) {
            const auto& c = piece.connectors[i];
            if (glm::length(c.position - position) < 0.01f && std::abs(wrap_angle((c.heading - h) * degrees)) < degrees) return i;
        }
        piece.connectors.push_back({position, h});
        return static_cast<std::uint32_t>(piece.connectors.size() - 1);
    };
    for (const auto& p : shape.paths) {
        PiecePath path;
        path.start = {p.start[0], p.start[1], p.start[2]};
        path.heading = p.heading_degrees;
        for (const auto index : p.sections) {
            const auto* section = sections.section(index);
            if (!section) {
                error = shape.file_name + ": no TrackSection " + std::to_string(index);
                return piece;
            }
            if (!gauge_set && section->gauge > 0.0f) {
                piece.gauge = section->gauge;
                gauge_set = true;
            }
            PieceElement e;
            if (section->curved) {
                e.kind = ElementKind::arc;
                e.radius = section->radius;
                e.angle = section->angle_degrees;
            } else {
                e.length = section->length;
                if (section->skewed) e.skew = section->angle_degrees;
            }
            path.elements.push_back(e);
        }
        const auto end = path_pose(path, path_length(path));
        path.from = connector(path.start, path.heading + 180.0);
        path.to = connector({static_cast<float>(end.position.x), path.start.y, static_cast<float>(end.position.y)}, end.heading / degrees);
        piece.paths.push_back(std::move(path));
    }
    return piece;
}

TrackPieceDefinition mirror_piece(const TrackPieceDefinition& piece) {
    auto out = piece;
    for (auto& c : out.connectors) {
        c.position.x = -c.position.x;
        c.heading = -c.heading;
    }
    for (auto& path : out.paths) {
        path.start.x = -path.start.x;
        path.heading = -path.heading;
        for (auto& e : path.elements) {
            e.angle = -e.angle;
            e.curvature_start = -e.curvature_start;
            e.curvature_end = -e.curvature_end;
            e.skew = -e.skew;
        }
    }
    return out;
}

std::string save_piece(const TrackPieceDefinition& piece) {
    const auto tree = reflect::to_json5(piece);
    std::string out = "{\n    format: " + json5::quote(format_name) + ",\n    version: " + std::to_string(format_version)
                      + ",\n    piece: {\n";
    for (const auto& [name, value] : tree.members) {
        out += "        " + json5::key(name) + ": ";
        if (value.is_array() && !value.items.empty()) {
            out += "[\n";
            for (const auto& item : value.items) out += "            " + json5::write(item) + ",\n";
            out += "        ],\n";
        } else {
            out += json5::write(value) + ",\n";
        }
    }
    out += "    },\n}\n";
    return out;
}

PieceLoad load_piece(const std::string_view text) {
    PieceLoad result;
    const auto parsed = json5::parse(text);
    if (!parsed.ok()) {
        result.error = parsed.error;
        return result;
    }
    const auto& root = *parsed.value;
    const auto* format = root.find("format");
    if (!root.is_object() || !format || !format->is_string() || format->string != format_name) {
        result.error = "not a track piece (format \"openrts.trackpiece\")";
        return result;
    }
    const auto* version = root.find("version");
    if (version && version->is_number() && version->number > format_version) {
        result.error = "a newer track piece (version " + json5::number(version->number) + ")";
        return result;
    }
    const auto* body = root.find("piece");
    if (!body || !body->is_object()) {
        result.error = "no piece";
        return result;
    }
    reflect::Reading reading;
    reflect::from_json5(result.piece, *body, reading);
    result.issues = std::move(reading.issues);
    return result;
}

} // namespace openrts::track
