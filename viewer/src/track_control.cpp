// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#ifdef OPENRTS_HAS_WGPU
#include "track_control.hpp"

#include "console_panel.hpp"
#include "file_dialog.hpp"
#include "hud_style.hpp"
#include "ui_fonts.hpp"
#include "ui_text.hpp"
#include "viewer_state.hpp"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <map>
#include <utility>

#include <openrts/core/core.hpp>
#include <openrts/simulation/signal_reading.hpp>
#include <openrts/simulation/track_traveller.hpp>
#include <openrts/ui/game_view.hpp>
#include <openrts/ui/layout.hpp>
#include <openrts/ui/look.hpp>

#ifdef OPENRTS_HAS_IMGUI
#include <imgui.h>
#endif

namespace openrts::viewer {
namespace {

constexpr double tile = 2048.0;

[[nodiscard]] const char* role_name(const TrainView::Role role) {
    switch (role) {
    case TrainView::Role::driven: return tr("driven");
    case TrainView::Role::ai: return tr("traffic (AI)");
    case TrainView::Role::standing: return tr("standing");
    }
    return "?";
}

// Distance from (px, py) to the segment a-b, all in pixels; `t` gets the
// position along it (0..1).
[[nodiscard]] double segment_distance(const double px, const double py, const double ax, const double ay, const double bx,
                                      const double by, double& t) {
    const double dx = bx - ax, dy = by - ay;
    const double length = dx * dx + dy * dy;
    t = length > 0.0 ? std::clamp(((px - ax) * dx + (py - ay) * dy) / length, 0.0, 1.0) : 0.0;
    const double cx = ax + dx * t - px, cy = ay + dy * t - py;
    return std::sqrt(cx * cx + cy * cy);
}

// What the console says of its radio zone sent: its circles, its rectangles.
[[nodiscard]] std::string radio_zone_sent(const net::RadioZone& zone, const net::RadioChannel channel) {
    if (channel == net::RadioChannel::station)
        return zone.empty() ? std::string(tr("station radio zone: as the train radio's, sent to the server"))
                            : trf("station radio zone: %zu circles, %zu rectangles, sent to the server", zone.circles.size(), zone.rectangles.size());
    if (zone.empty()) return tr("radio zone: the whole route, sent to the server");
    if (zone.rectangles.empty()) return trf("radio zone: %zu circles, sent to the server", zone.circles.size());
    return trf("radio zone: %zu circles, %zu rectangles, sent to the server", zone.circles.size(), zone.rectangles.size());
}

} // namespace

TrackControl::TrackControl(simulation::TrackNetwork& network, const formats::RoutePosition origin)
    : network_(&network), origin_(origin), map_(network, origin) {}

bool TrackControl::show_signal(const simulation::SignalSystem& signals, const std::uint32_t item) {
    for (const auto& head : signals.heads()) {
        if (head.track_item != item || !head.placed) continue;
        const simulation::TrackTraveller at(*network_, head.node, head.offset, head.forward);
        map_.centre_on(at.pose(), 1.0);
        open_ = true;
        return true;
    }
    return false;
}

void TrackControl::show_train(TrainView& trains, const std::uint64_t train) {
    const auto* t = trains.train_by_id(train);
    const auto front = t && t->placed() ? t->front_end() : std::nullopt;
    if (!front) return;
    selected_ = train;
    map_.centre_on(front->pose(), 1.0);
    open_ = true;
}

std::optional<TrackControl::RadioHandle> TrackControl::radio_handle_at(const ImVec2 mouse) const {
#ifdef OPENRTS_HAS_IMGUI
    if (!radio_editing_ || !network_actions_.radio_zone || !network_actions_.set_radio_zone) return std::nullopt;
    const auto zone = network_actions_.radio_zone(radio_editing_->channel);
    if (!radio_editing_->rectangle) {
        if (radio_editing_->index >= zone.circles.size()) return std::nullopt;
        // Within 6 px of the edge: the radius; inside (or within 9 px of the
        // centre): moved.
        const auto& c = zone.circles[radio_editing_->index];
        const auto centre = map_.screen(simulation::TrackPoint{.tile_x = c.tile_x, .tile_z = c.tile_z, .x = c.x, .z = c.z});
        const auto radius = static_cast<float>(c.radius * map_.scale());
        const auto off = std::hypot(mouse.x - centre.x, mouse.y - centre.y);
        if (radius >= 12.0f && std::abs(off - radius) <= 6.0f) return RadioHandle::radius;
        if (off <= (std::max)(radius, 9.0f)) return RadioHandle::move;
        return std::nullopt;
    }
    if (radio_editing_->index >= zone.rectangles.size()) return std::nullopt;
    // A rectangle (2026-12-21): its turning handle within 8 px; an end or a
    // side within 6 px (the rectangle 12 px across at least); inside (or
    // within 9 px of the centre): moved.
    const auto& b = zone.rectangles[radio_editing_->index];
    const auto handle = radio_turn_handle(b);
    if (std::hypot(mouse.x - handle.x, mouse.y - handle.y) <= 8.0f) return RadioHandle::turn;
    const auto corners = radio_corners(b);
    if (b.length * map_.scale() >= 12.0 && b.width * map_.scale() >= 12.0) {
        constexpr RadioHandle edges[] = {RadioHandle::end_ahead, RadioHandle::side_right, RadioHandle::end_behind, RadioHandle::side_left};
        std::optional<RadioHandle> nearest;
        double best = 6.0, t = 0.0;
        for (std::size_t i = 0; i < 4; ++i) {
            const auto& a = corners[i];
            const auto& e = corners[(i + 1) % 4];
            const double d = segment_distance(mouse.x, mouse.y, a.x, a.y, e.x, e.y, t);
            if (d <= best) {
                best = d;
                nearest = edges[i];
            }
        }
        if (nearest) return nearest;
    }
    // Inside: on the same side of every edge (the corners go round one way).
    bool inside = true;
    float sign = 0.0f;
    for (std::size_t i = 0; i < 4 && inside; ++i) {
        const auto& a = corners[i];
        const auto& e = corners[(i + 1) % 4];
        const float cross = (e.x - a.x) * (mouse.y - a.y) - (e.y - a.y) * (mouse.x - a.x);
        if (sign == 0.0f) sign = cross >= 0.0f ? 1.0f : -1.0f;
        inside = cross * sign >= 0.0f;
    }
    const auto centre = map_.screen(simulation::TrackPoint{.tile_x = b.tile_x, .tile_z = b.tile_z, .x = b.x, .z = b.z});
    if (inside || std::hypot(mouse.x - centre.x, mouse.y - centre.y) <= 9.0f) return RadioHandle::move;
#else
    (void)mouse;
#endif
    return std::nullopt;
}

std::pair<double, double> TrackControl::radio_centre(const net::RadioRectangle& b) const {
    const simulation::TrackPoint centre{.tile_x = b.tile_x, .tile_z = b.tile_z, .x = b.x, .z = b.z};
    return {world_x(centre), world_z(centre)};
}

std::array<ImVec2, 4> TrackControl::radio_corners(const net::RadioRectangle& b) const {
    const auto [cx, cz] = radio_centre(b);
    const double angle = b.angle * 3.14159265358979323846 / 180.0;
    const double ax = std::cos(angle) * b.length * 0.5, az = std::sin(angle) * b.length * 0.5;  // half its length
    const double nx = -std::sin(angle) * b.width * 0.5, nz = std::cos(angle) * b.width * 0.5;  // half its width, to its left
    return {map_.screen(cx + ax + nx, cz + az + nz), map_.screen(cx + ax - nx, cz + az - nz), map_.screen(cx - ax - nx, cz - az - nz),
            map_.screen(cx - ax + nx, cz - az + nz)};
}

ImVec2 TrackControl::radio_turn_handle(const net::RadioRectangle& b) const {
    const auto [cx, cz] = radio_centre(b);
    const double angle = b.angle * 3.14159265358979323846 / 180.0;
    const auto end = map_.screen(cx + std::cos(angle) * b.length * 0.5, cz + std::sin(angle) * b.length * 0.5);
    // 22 px on past its end ahead, the way its length goes (z up the screen).
    return {end.x + static_cast<float>(std::cos(angle)) * 22.0f, end.y - static_cast<float>(std::sin(angle)) * 22.0f};
}

net::RadioZone TrackControl::own_radio_zone(const net::RadioChannel channel) const {
    if (radio_drag_ && radio_drag_->shape.channel == channel) return radio_drag_->zone;
    return network_actions_.radio_zone ? network_actions_.radio_zone(channel) : net::RadioZone{};
}

std::vector<net::DispatcherZone> TrackControl::others_radio_zones() const {
    if (!network_actions_.radio_zones) return {};
    // This console's own as the server has it (as sent, not as being
    // dragged; an older server's: the circles that stand for its rectangles).
    auto zones = network_actions_.radio_zones();
    const auto sent = network_actions_.radio_zone ? network_actions_.radio_zone(net::RadioChannel::train) : net::RadioZone{};
    const auto station = station_radio() && network_actions_.radio_zone ? network_actions_.radio_zone(net::RadioChannel::station) : net::RadioZone{};
    const auto as_older = net::RadioZone{.circles = net::radio_rectangle_circles(sent)};
    std::erase_if(zones, [&](const net::DispatcherZone& d) { return (d.zone == sent || d.zone == as_older) && d.station == station; });
    return zones;
}

void TrackControl::radio_zone_labels() {
    // The radio zones' names go among the map's own (2026-12-21: placed so
    // that none covers another, the zones' first left out): inside a
    // circle's upper left, inside a rectangle's highest corner; the shape
    // being edited named first of all but the picked train.
    if (!network_actions_.radio_zones) return;
    const double scale = map_.scale();
    const auto add = [&](const std::int16_t tile_x, const std::int16_t tile_z, const double x, const double z, std::string text,
                         const ImU32 colour, const int priority) {
        // Map metres against the shape's tile: a point there.
        map_.labels.push_back({.at = {.tile_x = tile_x, .tile_z = tile_z, .x = static_cast<float>(x), .z = static_cast<float>(z)},
                               .text = std::move(text),
                               .colour = colour,
                               .priority = priority});
    };
    const auto circle = [&](const net::RadioCircle& c, std::string text, const ImU32 colour, const int priority) {
        if (c.radius * scale < 2.0) return;
        add(c.tile_x, c.tile_z, c.x - c.radius * 0.7, c.z + c.radius * 0.7, std::move(text), colour, priority);
    };
    const auto rectangle = [&](const net::RadioRectangle& b, std::string text, const ImU32 colour, const int priority) {
        if ((std::min)(b.length, b.width) * scale < 2.0) return;
        const double angle = b.angle * 3.14159265358979323846 / 180.0;
        const double ax = std::cos(angle) * b.length * 0.5, az = std::sin(angle) * b.length * 0.5;
        const double nx = -std::sin(angle) * b.width * 0.5, nz = std::cos(angle) * b.width * 0.5;
        const std::pair<double, double> corners[] = {{ax + nx, az + nz}, {ax - nx, az - nz}, {-ax - nx, -az - nz}, {-ax + nx, -az + nz}};
        auto top = corners[0];
        for (const auto& c : corners)
            if (c.second > top.second || (c.second == top.second && c.first < top.first)) top = c;
        // 10 px in from it towards the centre (at most half the way).
        const double reach = std::hypot(top.first, top.second);
        const double in = reach > 0.0 ? (std::min)(10.0 / scale, reach * 0.5) / reach : 0.0;
        add(b.tile_x, b.tile_z, b.x + top.first * (1.0 - in), b.z + top.second * (1.0 - in), std::move(text), colour, priority);
    };
    constexpr ImU32 orange = IM_COL32(160, 70, 0, 255);
    const auto own_labels = [&](const net::RadioChannel channel, const std::string& mine, const ImU32 colour) {
        const auto own = own_radio_zone(channel);
        for (std::size_t i = 0; i < own.circles.size(); ++i) {
            const bool edited = radio_editing_ == RadioShape{.rectangle = false, .index = i, .channel = channel};
            circle(own.circles[i], edited ? trf("editing the circle, %.2f km", own.circles[i].radius / 1000.0f) : mine, edited ? orange : colour,
                   edited ? trackmap::label_priority::edited : trackmap::label_priority::owner);
        }
        for (std::size_t i = 0; i < own.rectangles.size(); ++i) {
            const auto& b = own.rectangles[i];
            const bool edited = radio_editing_ == RadioShape{.rectangle = true, .index = i, .channel = channel};
            rectangle(b, edited ? trf("editing the rectangle, %.2f x %.2f km, %.0f degrees", b.length / 1000.0f, b.width / 1000.0f, b.angle) : mine,
                      edited ? orange : colour, edited ? trackmap::label_priority::edited : trackmap::label_priority::owner);
        }
    };
    own_labels(net::RadioChannel::train, tr("my radio zone"), IM_COL32(20, 150, 60, 255));
    if (station_radio()) own_labels(net::RadioChannel::station, tr("my station radio zone"), IM_COL32(25, 95, 210, 255));
    const auto others = [&](const net::RadioZone& zone, const std::string& name, const ImU32 colour) {
        for (const auto& c : zone.circles) circle(c, name, colour, trackmap::label_priority::owner - 1);
        for (const auto& b : zone.rectangles) rectangle(b, name, colour, trackmap::label_priority::owner - 1);
    };
    for (const auto& d : others_radio_zones()) {
        const auto nick = net::to_utf8(d.nick);
        others(d.zone, nick, IM_COL32(90, 90, 100, 255));
        others(d.station, trf("%s (station radio)", nick.c_str()), IM_COL32(80, 100, 140, 255));
    }
}

void TrackControl::draw_radio_zones(ImDrawList* draw) const {
#ifdef OPENRTS_HAS_IMGUI
    // The dispatchers' radio zones (net/voice.hpp): this console's green, its
    // station radio's blue, the others' grey and a bluish grey (their nicks
    // among the map's names); under everything else.
    if (!network_actions_.radio_zones) return;
    const auto circle = [&](const net::RadioCircle& c, const ImU32 line, const ImU32 fill, const float thickness) {
        const auto centre = map_.screen(simulation::TrackPoint{.tile_x = c.tile_x, .tile_z = c.tile_z, .x = c.x, .z = c.z});
        const auto radius = static_cast<float>(c.radius * map_.scale());
        if (radius < 2.0f) return;
        draw->AddCircleFilled(centre, radius, fill, 96);
        draw->AddCircle(centre, radius, line, 96, thickness);
    };
    const auto rectangle = [&](const net::RadioRectangle& b, const ImU32 line, const ImU32 fill, const float thickness) {
        if ((std::min)(b.length, b.width) * map_.scale() < 2.0) return;
        const auto q = radio_corners(b);
        draw->AddQuadFilled(q[0], q[1], q[2], q[3], fill);
        draw->AddQuad(q[0], q[1], q[2], q[3], line, thickness);
    };
    constexpr ImU32 orange_line = IM_COL32(230, 110, 0, 255), orange_fill = IM_COL32(255, 150, 30, 40);
    const auto dot = [&](const ImVec2 p, const float r) {
        draw->AddCircleFilled(p, r, orange_line);
        draw->AddCircle(p, r, IM_COL32(255, 255, 255, 255), 0, 1.5f);
    };
    const auto own_shapes = [&](const net::RadioChannel channel, const ImU32 line, const ImU32 fill) {
        const auto own = own_radio_zone(channel);
        for (std::size_t i = 0; i < own.circles.size(); ++i) {
            const auto& c = own.circles[i];
            if (radio_editing_ != RadioShape{.rectangle = false, .index = i, .channel = channel}) {
                circle(c, line, fill, 2.0f);
                continue;
            }
            // The one being edited: orange, a thick edge (dragged: the radius),
            // its centre marked (inside dragged: moved).
            circle(c, orange_line, orange_fill, 4.0f);
            dot(map_.screen(simulation::TrackPoint{.tile_x = c.tile_x, .tile_z = c.tile_z, .x = c.x, .z = c.z}), 5.0f);
        }
        for (std::size_t i = 0; i < own.rectangles.size(); ++i) {
            const auto& b = own.rectangles[i];
            if (radio_editing_ != RadioShape{.rectangle = true, .index = i, .channel = channel}) {
                rectangle(b, line, fill, 2.0f);
                continue;
            }
            // The one being edited: orange, a thick edge, a square at the middle
            // of each end and side (dragged: its length, its width), its centre
            // (inside dragged: moved), a round handle past its end ahead on a
            // line (dragged round: turned).
            rectangle(b, orange_line, orange_fill, 4.0f);
            const auto q = radio_corners(b);
            for (std::size_t k = 0; k < 4; ++k) {
                const ImVec2 m((q[k].x + q[(k + 1) % 4].x) * 0.5f, (q[k].y + q[(k + 1) % 4].y) * 0.5f);
                draw->AddRectFilled(ImVec2(m.x - 4.0f, m.y - 4.0f), ImVec2(m.x + 4.0f, m.y + 4.0f), orange_line);
                draw->AddRect(ImVec2(m.x - 4.0f, m.y - 4.0f), ImVec2(m.x + 4.0f, m.y + 4.0f), IM_COL32(255, 255, 255, 255), 0.0f, 0, 1.5f);
            }
            const ImVec2 end((q[0].x + q[1].x) * 0.5f, (q[0].y + q[1].y) * 0.5f);
            const auto handle = radio_turn_handle(b);
            draw->AddLine(end, handle, orange_line, 2.0f);
            dot(handle, 6.0f);
            dot(map_.screen(simulation::TrackPoint{.tile_x = b.tile_x, .tile_z = b.tile_z, .x = b.x, .z = b.z}), 4.0f);
        }
    };
    own_shapes(net::RadioChannel::train, IM_COL32(20, 150, 60, 220), IM_COL32(40, 200, 90, 28));
    if (station_radio()) own_shapes(net::RadioChannel::station, IM_COL32(30, 105, 225, 230), IM_COL32(60, 140, 255, 34));
    const auto others = [&](const net::RadioZone& zone, const ImU32 line, const ImU32 fill) {
        for (const auto& c : zone.circles) circle(c, line, fill, 2.0f);
        for (const auto& b : zone.rectangles) rectangle(b, line, fill, 2.0f);
    };
    for (const auto& d : others_radio_zones()) {
        others(d.zone, IM_COL32(110, 110, 120, 200), IM_COL32(120, 120, 130, 20));
        others(d.station, IM_COL32(95, 115, 155, 200), IM_COL32(110, 130, 170, 20));
    }
#else
    (void)draw;
#endif
}

net::RadioCircle TrackControl::radio_circle_at(const double x, const double z, const float radius) const {
    const auto& origin = map_.origin();
    constexpr double tile = 2048.0;
    const double route_x = x + origin.x, route_z = z + origin.z; // against the origin tile's centre
    const auto tiles_x = static_cast<std::int32_t>(std::floor((route_x + tile * 0.5) / tile));
    const auto tiles_z = static_cast<std::int32_t>(std::floor((route_z + tile * 0.5) / tile));
    return {.tile_x = static_cast<std::int16_t>(origin.tile_x + tiles_x),
            .tile_z = static_cast<std::int16_t>(origin.tile_z + tiles_z),
            .x = static_cast<float>(route_x - tiles_x * tile),
            .z = static_cast<float>(route_z - tiles_z * tile),
            .radius = radius};
}

double TrackControl::map_x(const double scene_x) const {
    return (scene_origin_.tile_x - origin_.tile_x) * tile + scene_origin_.x - origin_.x + scene_x;
}

double TrackControl::map_z(const double scene_z) const {
    return (scene_origin_.tile_z - origin_.tile_z) * tile + scene_origin_.z - origin_.z + scene_z;
}

void TrackControl::request_teleport(const double x, const double z, const simulation::TrackPoint* track) {
    Teleport request;
    request.at = origin_;
    request.at.x = origin_.x + x;
    request.at.z = origin_.z + z;
    if (track) {
        request.at.y = track->y;
        request.on_track = true;
        // Looking along the track (camera forward is -sin / -cos of yaw).
        request.yaw = track->heading + 3.14159265f;
    } else {
        // Keep looking the way the camera looks.
        request.yaw = std::atan2(-forward_.x, -forward_.z);
    }
    teleport_ = request;
}

double TrackControl::world_x(const simulation::TrackPoint& point) const {
    return map_.world_x(point);
}

double TrackControl::world_z(const simulation::TrackPoint& point) const {
    return map_.world_z(point);
}

TrackControl::Pick TrackControl::pick(const float mouse_x, const float mouse_y, TrainView& trains,
                                      const simulation::SignalSystem* signals) const {
    (void)trains;
    const ImVec2 mouse(mouse_x, mouse_y);
    // The consist being placed comes before anything under it.
    if (placement_.active && placement_car_at(mouse_x, mouse_y) >= 0) {
        const auto picked = map_.pick(mouse, signals);
        return Pick{.kind = PickKind::placement, .x = picked.x, .z = picked.z};
    }
    // Path points of the edited path within 7 px.
    if (editing_) {
        double best = 7.0;
        std::optional<Pick> found;
        const auto consider = [&](const simulation::TrackPoint& at, const Pick& candidate) {
            const auto p = map_.screen(at);
            const double d = std::hypot(p.x - mouse_x, p.y - mouse_y);
            if (d < best) {
                best = d;
                found = candidate;
            }
        };
        if (const auto start = network_->point(plan_.start.node, plan_.start.offset)) consider(*start, Pick{.kind = PickKind::start_point});
        for (std::size_t i = 0; i < plan_.points.size(); ++i) {
            if (const auto where = network_->point(plan_.points[i].node, plan_.points[i].offset)) {
                consider(*where, Pick{.kind = PickKind::plan_point, .point = i});
            }
        }
        if (found) return *found;
    }
    const auto picked = map_.pick(mouse, signals);
    Pick result{.train = picked.train, .junction = picked.junction, .signal = picked.signal, .retarder = picked.retarder,
                .retarder_point = picked.retarder_point, .location = picked.location, .x = picked.x, .z = picked.z};
    switch (picked.kind) {
    case trackmap::PickKind::train: result.kind = PickKind::train; break;
    case trackmap::PickKind::junction: result.kind = PickKind::junction; break;
    case trackmap::PickKind::signal: result.kind = PickKind::signal; break;
    case trackmap::PickKind::track: result.kind = PickKind::track; break;
    case trackmap::PickKind::retarder: result.kind = PickKind::retarder; break;
    default: break;
    }
    return result;
}

std::optional<simulation::TrackLocation> TrackControl::nearest_track(const float mouse_x, const float mouse_y, const double reach) const {
    return map_.nearest_track(ImVec2(mouse_x, mouse_y), reach);
}

int TrackControl::placement_car_at(const float mouse_x, const float mouse_y) const {
    if (!placement_.active) return -1;
    const double reach = (std::max)(8.0, map_.scale() * 3.2 * 0.5 + 4.0);
    double best = reach;
    double t = 0.0;
    int found = -1;
    for (std::size_t i = 0; i < placement_.cars.size(); ++i) {
        const auto& [front, rear] = placement_.cars[i];
        const auto a = map_.screen(front), b = map_.screen(rear);
        const double d = segment_distance(mouse_x, mouse_y, a.x, a.y, b.x, b.y, t);
        if (d < best) {
            best = d;
            found = static_cast<int>(i);
        }
    }
    return found;
}

void TrackControl::start_placement(TrainView& trains, const std::string& consist, simulation::TrackLocation where) {
    TrainView::ConsistLayout layout;
    if (const auto error = trains.consist_layout(consist, layout); !error.empty()) {
        message_ = error;
        return;
    }
    placement_ = {};
    placement_.active = true;
    placement_.consist = consist;
    placement_.layout = std::move(layout);
    // The front where the menu was opened, the cars behind it: whichever way
    // they fit, along the node first.
    where.forward = true;
    placement_.head = where;
    lay_placement(trains);
    if (!placement_.fits) {
        placement_.head.forward = false;
        lay_placement(trains);
        if (!placement_.fits) {
            placement_.head.forward = true;
            lay_placement(trains);
        }
    }
    message_ = trf("placing %s: drag it along the track, click another track to move it there", placement_.layout.name.c_str());
}

void TrackControl::start_lifted(TrainView& trains, const net::PlacementTrain& train, simulation::TrackLocation where) {
    TrainView::ConsistLayout layout;
    if (const auto error = trains.placement_layout(train, layout); !error.empty()) {
        message_ = error;
        return;
    }
    placement_ = {};
    placement_.active = true;
    placement_.layout = std::move(layout);
    placement_.lifted = train.lifted_key;
    // As a consist put here: the front where the menu was opened, the cars
    // behind it, whichever way they fit.
    where.forward = true;
    placement_.head = where;
    lay_placement(trains);
    if (!placement_.fits) {
        placement_.head.forward = false;
        lay_placement(trains);
        if (!placement_.fits) {
            placement_.head.forward = true;
            lay_placement(trains);
        }
    }
    message_ = trf("putting %s back: drag it along the track, click another track to move it there", placement_.layout.name.c_str());
}

std::optional<double> TrackControl::way_to(const simulation::TrackLocation& from, const simulation::TrackLocation& to) const {
    // Metre by metre along the junctions as they stand: where the place is
    // passed (within 3 m of it), the distance.
    simulation::TrackTraveller walk(*network_, from.node, from.offset, from.forward);
    for (double done = 0.0; done < route_preview_metres; done += 1.0) {
        if (walk.node() == to.node && std::abs(walk.offset() - to.offset) < 3.0) return done;
        if (walk.move(1.0).moved <= 0.0) break;
    }
    return std::nullopt;
}

void TrackControl::start_moving(TrainView& trains, const std::uint64_t id) {
    TrainView::ConsistLayout layout;
    if (const auto error = trains.train_layout(id, layout); !error.empty()) {
        message_ = tr(error.c_str());
        return;
    }
    const auto* train = trains.train_by_id(id);
    const auto front = train ? train->front_end() : std::nullopt;
    if (!front) {
        message_ = tr("the train is not on the track");
        return;
    }
    placement_ = {};
    placement_.active = true;
    placement_.layout = std::move(layout);
    placement_.moving = id;
    placement_.head = {front->node(), front->offset(), front->forward()};
    lay_placement(trains);
    message_ = trf("moving %s: drag it along the track, click another track to move it there", placement_.layout.name.c_str());
}

void TrackControl::chocks_menu(TrainView& trains, const std::uint64_t id) {
    if (!ImGui::BeginMenu(tr("Chocks"))) return;
    const auto now = trains.train_chocks(id);
    const char* labels[] = {tr("none"), tr("under the head"), tr("under the tail"), tr("under both ends")};
    for (std::uint8_t mask = 0; mask < 4; ++mask) {
        if (!ImGui::MenuItem(labels[mask], nullptr, now == mask)) continue;
        if (network_actions_.throw_junction) {
            if (network_actions_.set_chocks) network_actions_.set_chocks(id, mask);
            message_ = tr("asked the server to put the train again with them");
        } else {
            const auto error = trains.set_train_chocks(id, mask);
            message_ = error.empty() ? trf("chocks: %s", labels[mask]) : std::string(tr(error.c_str()));
        }
    }
    ImGui::EndMenu();
}

void TrackControl::server_train_menus(const std::uint64_t id) {
    const auto record = network_actions_.train_record ? network_actions_.train_record(id) : std::nullopt;
    if (!record) return;
    const char* categories[] = {tr("Other"), tr("Passenger"), tr("Freight")};
    // Its category, the speed limits it obeys (testers 2026-12-21: a
    // locomotive coupled to passenger cars kept freight ones).
    if (network_actions_.set_category &&
        ImGui::BeginMenu((trf("Category: %s", categories[record->subtype < 3 ? record->subtype : 0]) + "###train_category").c_str())) {
        for (const int k : {1, 2, 0}) {
            if (!ImGui::MenuItem(categories[k], nullptr, record->subtype == k)) continue;
            network_actions_.set_category(id, k);
            message_ = tr("asked the server to change it");
        }
        if (ImGui::MenuItem(tr("By its number and cars"))) {
            network_actions_.set_category(id, -1);
            message_ = tr("asked the server to change it");
        }
        ImGui::EndMenu();
    }
    // Its kept state dropped, started anew as chosen (testers 2026-12-21:
    // a VL10's battery ran flat, only putting it again helped).
    if (!network_actions_.reset_state) return;
    const std::string label = std::string(record->owned ? tr("Reset its state (take it back from its player first)") : tr("Reset its state")) +
                              "###train_reset_state";
    if (!ImGui::BeginMenu(label.c_str(), !record->owned)) return;
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 22.0f);
    ImGui::TextDisabled("%s", tr("What was kept of it (air, devices, the DLLs' memory) is dropped; its number and place stay. It starts anew:"));
    ImGui::PopTextWrapPos();
    const char* states[] = {tr("Cold, everything off"), tr("Switched on, standing"), tr("Running")};
    for (std::uint8_t s = 0; s < 3; ++s) {
        if (!ImGui::MenuItem(states[s])) continue;
        network_actions_.reset_state(id, s);
        message_ = tr("asked the server to reset its state");
    }
    ImGui::EndMenu();
}

void TrackControl::lay_placement(TrainView& trains) {
    auto& p = placement_;
    p.cars.clear();
    p.fits = true;
    p.overlaps.clear();
    for (std::size_t i = 0; i < p.layout.lengths.size(); ++i) {
        simulation::TrackTraveller front(*network_, p.head.node, p.head.offset, p.head.forward);
        const auto to_front = front.move(-p.layout.fronts[i]);
        simulation::TrackTraveller rear = front;
        const auto to_rear = rear.move(-p.layout.lengths[i]);
        if (!to_front.ok() || !to_rear.ok()) {
            p.fits = false;
            if (to_front.ok()) p.cars.emplace_back(front.pose(), rear.pose());
            break;
        }
        p.cars.emplace_back(front.pose(), rear.pose());
    }
    // Another train in the way: a car end or middle of the preview within
    // 1.6 m of one of its cars (tracks lie 4 m and more apart).
    double t = 0.0;
    for (const auto& summary : trains.summaries()) {
        if (summary.id == p.moving) continue;
        const auto* train = trains.train_by_id(summary.id);
        if (!train || !train->placed()) continue;
        for (const auto& car : train->placements()) {
            // placements() spans the bogies (35 % of the length either side
            // of the centre): out to the car ends.
            const double fx0 = world_x(car.front), fz0 = world_z(car.front), rx0 = world_x(car.rear), rz0 = world_z(car.rear);
            constexpr double ends = (0.5 - 0.35) / 0.7;
            const double ax = fx0 + (fx0 - rx0) * ends, az = fz0 + (fz0 - rz0) * ends;
            const double bx = rx0 - (fx0 - rx0) * ends, bz = rz0 - (fz0 - rz0) * ends;
            for (const auto& [front, rear] : p.cars) {
                const double fx = world_x(front), fz = world_z(front), rx = world_x(rear), rz = world_z(rear);
                const double points[3][2] = {{fx, fz}, {(fx + rx) * 0.5, (fz + rz) * 0.5}, {rx, rz}};
                for (const auto& point : points) {
                    if (segment_distance(point[0], point[1], ax, az, bx, bz, t) < 1.6) {
                        p.overlaps = summary.name;
                        return;
                    }
                }
            }
        }
    }
}

void TrackControl::slide_placement(TrainView& trains, const double metres) {
    if (!placement_.active || metres == 0.0) return;
    const auto previous = placement_.head;
    const bool fitted = placement_.fits;
    simulation::TrackTraveller head(*network_, previous.node, previous.offset, previous.forward);
    head.move(metres);
    placement_.head = {head.node(), head.offset(), head.forward()};
    lay_placement(trains);
    if (fitted && !placement_.fits) {
        // The front ran off the track or the rear would: stay where it was.
        placement_.head = previous;
        lay_placement(trains);
    }
}

void TrackControl::move_placement(TrainView& trains, simulation::TrackLocation where) {
    if (!placement_.active) return;
    // Facing the way it faced on the screen as far as the new track allows.
    simulation::TrackTraveller old(*network_, placement_.head.node, placement_.head.offset, placement_.head.forward);
    const float facing = old.pose().heading;
    simulation::TrackTraveller along(*network_, where.node, where.offset, true);
    where.forward = std::cos(along.pose().heading - facing) >= 0.0f;
    placement_.head = where;
    lay_placement(trains);
}

void TrackControl::turn_placement(TrainView& trains) {
    if (!placement_.active) return;
    simulation::TrackTraveller tail(*network_, placement_.head.node, placement_.head.offset, placement_.head.forward);
    if (!tail.move(-placement_.layout.length).ok()) {
        message_ = tr("turning needs the whole consist on the track");
        return;
    }
    tail.reverse();
    placement_.head = {tail.node(), tail.offset(), tail.forward()};
    lay_placement(trains);
}

void TrackControl::finish_placement(TrainView& trains) {
    if (!placement_.active) return;
    if (!placement_.fits) {
        message_ = tr("the consist does not fit here: not enough track");
        return;
    }
    // A train lifted off the track, put again by the server (2026-12-12).
    if (placement_.lifted != 0) {
        if (network_actions_.put_lifted) network_actions_.put_lifted(placement_.lifted, placement_.head);
        message_ = trf("%s: asked the server to put it there", placement_.layout.name.c_str());
        placement_ = {};
        return;
    }
    // A train put again: the server's (a network game) or here.
    if (placement_.moving != 0) {
        const auto id = placement_.moving;
        if (network_actions_.throw_junction) {
            if (network_actions_.move_train) network_actions_.move_train(id, placement_.head);
            message_ = trf("%s: asked the server to put it there", placement_.layout.name.c_str());
        } else {
            const auto error = trains.move_train(id, placement_.head);
            if (!error.empty()) {
                message_ = tr(error.c_str());
                return;
            }
            message_ = trf("%s put there", placement_.layout.name.c_str());
        }
        placement_ = {};
        return;
    }
    // A network game: the server places it (the console), nothing here.
    if (network_actions_.throw_junction) {
        if (network_actions_.place_consist) {
            const NetworkActions::PlaceOptions options{
                .number = net_number_[0] ? static_cast<std::uint32_t>(std::strtoul(net_number_, nullptr, 10)) : 0u,
                .name = net_name_,
                .kind = static_cast<std::uint16_t>(new_train_kind(net_kind_)),
                .state = static_cast<std::uint8_t>(net_state_),
                .chocks = static_cast<std::uint8_t>(std::clamp(net_chocks_, 0, 3)),
                .own_cargo = placement_.own_cargo,
            };
            network_actions_.place_consist(placement_.consist, placement_.head, options);
            net_number_[0] = 0;
            message_ = trf("%s: asked the server to place it", placement_.layout.name.c_str());
        }
        placement_ = {};
        return;
    }
    const std::optional<simulation::TrainCategory> category =
        spawn_category_ == 1   ? std::optional{simulation::TrainCategory::passenger}
        : spawn_category_ == 2 ? std::optional{simulation::TrainCategory::freight}
        : spawn_category_ == 3 ? std::optional{simulation::TrainCategory::other}
                               : std::nullopt;
    const int state = spawn_state_ == 2 ? 0 : spawn_state_ == 1 ? 1 : -1;
    const auto error = trains.spawn(placement_.consist, placement_.head, spawn_ai_ ? TrainView::Role::ai : TrainView::Role::standing, category,
                                    state, static_cast<std::uint8_t>(std::clamp(spawn_chocks_, 0, 3)), placement_.own_cargo);
    if (!error.empty()) {
        message_ = error;
        return;
    }
    message_ = trf("%s put on the track", placement_.layout.name.c_str());
    placement_ = {};
}

void TrackControl::apply_plan(TrainView& trains) {
    if (selected_ == 0) return;
    const auto error = trains.assign_path(selected_, plan_);
    if (error.empty()) {
        const auto* route = trains.dispatcher().route(selected_);
        message_ = tr("path set: ") + std::to_string(route ? route->legs.size() : 0) + " leg(s)";
    } else {
        message_ = tr("path: ") + error;
    }
}

void TrackControl::start_editing(TrainView& trains, const std::uint64_t id) {
    selected_ = id;
    editing_ = true;
    if (const auto* plan = trains.dispatcher().plan(id)) {
        plan_ = *plan;
        return;
    }
    plan_ = {};
    plan_.name = "path";
    if (const auto* train = trains.train_by_id(id)) {
        // From the train's rear, the way its front faces.
        if (const auto rear = train->rear_end()) plan_.start = {rear->node(), rear->offset(), rear->forward()};
    }
    message_ = tr("editing: right-click the track to place waiting, reverse and end points");
}

// The consist's type and state, as the ТЧД console's train form gives them
// ("Редактирование поезда": its type and Холодный / Включен / Движется).
void TrackControl::net_spawn_options() {
    ImGui::SetNextItemWidth(90.0f);
    ImGui::InputTextWithHint("##net_number", tr("number"), net_number_, sizeof net_number_, ImGuiInputTextFlags_CharsDecimal);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(200.0f);
    ImGui::InputTextWithHint("##net_name", tr("name (the map shows it)"), net_name_, sizeof net_name_);
    new_train_kind_and_state(net_kind_, net_state_);
    ImGui::SameLine();
    new_train_chocks(net_chocks_);
}

void TrackControl::spawn_options() {
    const char* categories[] = {tr("by its cars"), tr("passenger"), tr("freight"), tr("other")};
    ImGui::SetNextItemWidth(150.0f);
    // For the speed posts (docs/paths.md).
    ImGui::Combo(tr("Train type##spawn"), &spawn_category_, categories, 4);
    const char* states[] = {tr("running"), tr("on, standing"), tr("cold")};
    ImGui::SetNextItemWidth(150.0f);
    ImGui::Combo(tr("State##spawn"), &spawn_state_, states, 3);
    new_train_chocks(spawn_chocks_);
}

void TrackControl::draw(TrainView& trains, simulation::SignalSystem* signals) {
#ifdef OPENRTS_HAS_IMGUI
    if (!open_) return;
    if (!centred_ && !editor_tab_) {
        centred_ = true;
        const auto* driven = trains.train();
        if (driven && driven->placed() && driven->front_end()) map_.centre_on(driven->front_end()->pose());
    }
    const ui::look::Scope editor_look(editor_tab_);
    hud::push_window_style();
    bool shown = false;
    if (editor_tab_) {
        // The editor's tab, beside its Edit tab ("###editor_edit", editor/src/host.cpp).
        ui::dockable_next_window();
        ui::dock_next_beside("###editor_edit");
        const std::string title = std::string(tr("Map##tab")) + "###editor_map";
        shown = ImGui::Begin(title.c_str(), nullptr, ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoCollapse);
    } else {
        ImGui::SetNextWindowSize(ImVec2(1150.0f, 720.0f), ImGuiCond_FirstUseEver);
        ui::keep_in_game_view("###track_control"); // in the map editor: inside the game's picture
        shown = ImGui::Begin(read_only_ ? tr("Map (Ctrl+Alt+F7)###track_control") : tr("Track control (Ctrl+Alt+F7)###track_control"), &open_);
    }
    if (!shown) {
        ImGui::End();
        hud::pop_window_style();
        return;
    }
    // The editor's: on its Edit camera when first shown (made while the
    // route loaded, the camera then nowhere yet).
    if (!centred_ && editor_tab_) {
        centred_ = true;
        map_.centre(map_x(eye_.x), map_z(eye_.z));
    }
    // OPENRTS_TEST_PLACE (automated captures; simulation::TestPlace): a
    // consist being placed there, put with "put".
    if (static bool asked = false; const char* text = std::exchange(asked, true) ? nullptr : std::getenv("OPENRTS_TEST_PLACE")) {
        if (const auto test = simulation::read_test_place(text)) {
            start_placement(trains, test->consist, {.node = test->node, .offset = test->offset});
            if (!placement_.cars.empty()) map_.centre_on(placement_.cars.front().first, 1.0);
            placement_.own_cargo = test->cargo;
            if (test->put) finish_placement(trains);
        }
    }
    focused_ = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    poll_routing();
    hud::push_window_font();
    // Its text wraps at its shown edge; what cannot (a row of buttons, a
    // table) scrolls sideways (2026-12-06, the organizer: the console's text
    // ran past its edges).
    ImGui::BeginChild("panel", ImVec2(320.0f, 0.0f), ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar);
    ImGui::PushTextWrapPos(ui::wrap_pos_here());
    // Setting a route: the panel greyed under what is asked (as the server's).
    if (routing_.active) routing_banner();
    ImGui::BeginDisabled(routing_.active);
    draw_panel(trains, signals);
    ImGui::EndDisabled();
    ImGui::PopTextWrapPos();
    ImGui::EndChild();
    hud::pop_window_font();
    ImGui::SameLine();
    ImGui::BeginChild("map", ImVec2(0.0f, 0.0f), true, ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    draw_map(trains, signals);
    ImGui::EndChild();
    ImGui::End();
    hud::pop_window_style();
    draw_signal_window(signals);
#else
    (void)trains;
    (void)signals;
#endif
}

void TrackControl::draw_map(TrainView& trains, const simulation::SignalSystem* signals) {
#ifdef OPENRTS_HAS_IMGUI
    auto& io = ImGui::GetIO();
    map_.trains.clear();
    map_.lines.clear();
    map_.marks.clear();
    map_.labels.clear();
    map_.selected_train = selected_;
    map_.selected_signal = selected_signal_;
    // Electrification: each stretch in its supply type's colour (the
    // .electrotype's AARRGGBB), dead wire grey; track without wire stays black.
    auto& electro = trains.electrification();
    if (show_electrification_ && electro.mode() == simulation::Electrification::Mode::sections) {
        // Read again every second: a section switched, the pieces of track
        // a route gave its train's current (2026-12-21: drawn once, the map
        // kept the section's colour over them).
        if (electro_built_.size() < network_->node_count() || ImGui::GetTime() - electro_built_at_ >= 1.0) {
            electro_built_at_ = ImGui::GetTime();
            electro_built_.assign(network_->node_count(), false);
            electro_stretches_.assign(network_->node_count(), {});
        }
        for (std::uint32_t n = 1; n < network_->node_count(); ++n) {
            const auto* node = network_->node(n);
            if (!node || node->kind != formats::TrackNodeKind::vector) continue;
            if (!electro_built_[n]) {
                electro_stretches_[n] = electro.stretches(n);
                electro_built_[n] = true;
            }
            for (const auto& piece : electro_stretches_[n]) {
                if (piece.state == simulation::LineState::no_wire) continue;
                ImU32 colour = IM_COL32(150, 150, 150, 255);
                if (piece.state == simulation::LineState::live && piece.type) {
                    const auto c = piece.type->colour;
                    colour = IM_COL32((c >> 16) & 0xff, (c >> 8) & 0xff, c & 0xff, 255);
                }
                // A piece on a route's current (its own source) a little wider.
                map_.lines.push_back({.points = map_.along(n, piece.from, piece.to), .colour = colour, .width = piece.own ? 4.5f : 3.0f});
            }
        }
    }
    // Paths: the reserved way green, the rest of the leg blue, later legs pale.
    for (const auto& summary : trains.summaries()) {
        if (!show_all_paths_ && summary.id != selected_) continue;
        const auto* route = trains.dispatcher().route(summary.id);
        const auto* progress = trains.dispatcher().progress(summary.id);
        if (!route || !progress) continue;
        for (std::size_t l = progress->leg; l < route->legs.size(); ++l) {
            const auto& leg = route->legs[l];
            if (l == progress->leg) {
                map_.lines.push_back({.points = map_.along(leg, progress->head, progress->authority), .colour = IM_COL32(0, 170, 0, 230), .width = 6.0f, .over = true});
                map_.lines.push_back({.points = map_.along(leg, progress->authority, leg.length()), .colour = IM_COL32(40, 90, 230, 200), .width = 4.0f, .over = true});
            } else {
                map_.lines.push_back({.points = map_.along(leg, 0.0, leg.length()), .colour = IM_COL32(120, 150, 240, 160), .width = 3.0f, .over = true});
            }
            for (const auto& mark : leg.marks) {
                const auto location = leg.at(mark.distance);
                if (!location) continue;
                const auto where = network_->point(location->node, location->offset);
                if (!where) continue;
                const char* letter = mark.kind == simulation::RouteMarkKind::wait      ? "W"
                                     : mark.kind == simulation::RouteMarkKind::reverse ? "R"
                                     : mark.kind == simulation::RouteMarkKind::end     ? "E"
                                                                                       : "o";
                map_.marks.push_back({.at = *where, .colour = IM_COL32(255, 255, 255, 230), .letter = letter, .letter_colour = IM_COL32(20, 20, 160, 255)});
            }
        }
    }
    // The edited path's points (its start: overlay, with its direction).
    if (editing_) {
        for (const auto& point : plan_.points) {
            if (const auto where = network_->point(point.node, point.offset)) {
                map_.marks.push_back({.at = *where, .colour = IM_COL32(200, 0, 120, 255), .radius = 8.0f, .ring = true});
            }
        }
    }
    // The routes the server holds (0x4619): green from each train's head
    // (its rear, laid rear first) along the junctions as they stand.
    if (network_actions_.route_left) {
        for (const auto& summary : trains.summaries()) {
            const auto route = network_actions_.route_left(summary.id);
            const auto* train = trains.train_by_id(summary.id);
            if (!route || route->first <= 0.0f || !train || !train->placed()) continue;
            const auto end = route->second ? train->rear_end() : train->front_end();
            if (!end) continue;
            simulation::TrackTraveller walk(*network_, end->node(), end->offset(), route->second ? !end->forward() : end->forward());
            trackmap::MapLine line{.colour = IM_COL32(0, 190, 0, 210), .width = 5.0f, .over = true};
            line.points.push_back(walk.pose());
            const double step = (std::max)(2.0, 6.0 / map_.scale());
            for (double done = 0.0; done < route->first;) {
                const double move = (std::min)(step, route->first - done);
                if (walk.move(move).moved <= 0.0) break;
                done += move;
                line.points.push_back(walk.pose());
            }
            map_.lines.push_back(std::move(line));
        }
    }
    // The routes by signals waiting for their junctions (orange).
    if (network_actions_.waiting_routes) {
        for (const auto& spans : network_actions_.waiting_routes())
            for (const auto& s : spans)
                map_.lines.push_back({.points = map_.along(s.node, s.from, s.to), .colour = IM_COL32(255, 140, 0, 210), .width = 5.0f, .over = true});
    }
    // The routes given up as their train approached, junctions still held (red).
    if (network_actions_.releasing_routes) {
        for (const auto& spans : network_actions_.releasing_routes())
            for (const auto& s : spans)
                map_.lines.push_back({.points = map_.along(s.node, s.from, s.to), .colour = IM_COL32(230, 60, 50, 220), .width = 5.0f, .over = true});
    }
    // The routes without a train (2026-12-03): green as a train's, white a
    // shunting one, pale blue by the invitation signal; their number at the
    // start of what is still held.
    if (network_actions_.free_routes) {
        for (const auto& f : network_actions_.free_routes()) {
            const ImU32 colour = f.kind == 1 ? IM_COL32(230, 230, 230, 220) : f.kind == 2 ? IM_COL32(170, 190, 255, 220) : IM_COL32(0, 190, 0, 200);
            for (const auto& s : f.spans)
                map_.lines.push_back({.points = map_.along(s.node, s.from, s.to), .colour = colour, .width = 5.0f, .over = true});
            // The interlocking's own are named, not numbered.
            if (f.spans.empty() || f.number > net::console_standing_route_base) continue;
            if (const auto p = network_->point(f.spans.front().node, f.spans.front().from))
                map_.marks.push_back({.at = *p, .colour = colour, .letter = std::to_string(f.number), .letter_colour = IM_COL32(0, 0, 0, 255),
                                      .radius = 8.0f});
        }
    }
    // RTS's hand route: the picked train's way from its head along the
    // junctions as they stand (and from its rear, fainter); the dispatcher
    // throws them, then sets the end on this line.
    if (network_actions_.route_length && selected_ != 0 && !(network_actions_.route_left && network_actions_.route_left(selected_))) {
        if (const auto* train = trains.train_by_id(selected_); train && train->placed()) {
            for (const bool rear : {false, true}) {
                const auto end = rear ? train->rear_end() : train->front_end();
                if (!end) continue;
                simulation::TrackTraveller walk(*network_, end->node(), end->offset(), rear ? !end->forward() : end->forward());
                trackmap::MapLine line{.colour = rear ? IM_COL32(0, 170, 220, 110) : IM_COL32(0, 200, 255, 220), .width = rear ? 3.0f : 4.0f, .over = true};
                line.points.push_back(walk.pose());
                const double step = (std::max)(2.0, 6.0 / map_.scale());
                for (double done = 0.0; done < route_preview_metres; done += step) {
                    if (walk.move(step).moved <= 0.0) break;
                    line.points.push_back(walk.pose());
                }
                map_.lines.push_back(std::move(line));
            }
        }
    }
    // Trains: their cars, in the colour of their role.
    for (const auto& summary : trains.summaries()) {
        const auto* train = trains.train_by_id(summary.id);
        if (!train || !train->placed()) continue;
        trackmap::MapTrain t{.id = summary.id, .derailed = summary.derailed};
        // The car its driver sits in: his nick by it.
        if (summary.role == TrainView::Role::driven) {
            t.label_car = trains.head_car();
        } else if (network_actions_.driver_car) {
            if (const auto car = network_actions_.driver_car(summary.id)) t.label_car = *car;
        }
        // Standing: the end its driver's active cab faces (the train driven
        // here), else the last one (kept here; the server's in a network
        // game), else the server's head and way.
        std::optional<bool> standing;
        if (summary.role == TrainView::Role::driven) {
            if (const auto cab = trains.active_cab_rear()) {
                standing = cab;
                cab_rear_[summary.id] = *cab;
            } else if (const auto last = cab_rear_.find(summary.id); last != cab_rear_.end() && !network_actions_.rear_first) {
                standing = last->second;
            }
        }
        if (!standing && network_actions_.rear_first) standing = network_actions_.rear_first(summary.id);
        t.rear_first = map_rear_first(*train, standing.value_or(false));
        t.colour = summary.role == TrainView::Role::driven ? IM_COL32(200, 30, 200, 255)
                 : summary.role == TrainView::Role::ai     ? IM_COL32(40, 60, 220, 255)
                                                           : IM_COL32(140, 120, 20, 255);
        for (const auto& car : train->placements()) t.cars.emplace_back(car.front, car.rear);
        if (auto engines = trains.engine_cars(summary.id); engines.size() == t.cars.size()) t.engines = std::move(engines);
        auto title = summary.name;
        if (network_actions_.train_names) {
            if (auto names = network_actions_.train_names(summary.id).first; !names.empty()) title = std::move(names);
        }
        char text[320];
        std::snprintf(text, sizeof text, tr("%s %.0f km/h"), title.c_str(), std::abs(summary.speed) * 3.6);
        t.label = text;
        map_.trains.push_back(std::move(t));
    }
    // Over it all: the edited path's start, the consist being placed, the player.
    // A route being set: the server's way for it, its end and points.
    if (routing_.active && routing_.preview && routing_.preview->ok) {
        const ImU32 colour = routing_.ask.shunting ? IM_COL32(230, 230, 230, 230) : routing_.ask.invitation ? IM_COL32(170, 190, 255, 230)
                                                                                                         : IM_COL32(0, 120, 255, 220);
        for (const auto& s : routing_.preview->spans)
            map_.lines.push_back({.points = map_.along(s.node, s.from, s.to), .colour = colour, .width = 6.0f, .over = true});
    }
    if (routing_.active) {
        const auto numbers = routing_numbers();
        for (std::size_t i = 0; i < numbers.size(); ++i) {
            if (const auto p = network_->point(routing_.ask.via[i].node, routing_.ask.via[i].offset))
                map_.marks.push_back({.at = *p, .colour = IM_COL32(0, 110, 255, 255), .letter = std::to_string(numbers[i]),
                                      .letter_colour = IM_COL32(255, 255, 255, 255), .radius = 9.0f});
        }
        if (routing_.ask.end) {
            if (const auto p = network_->point(routing_.ask.end->node, routing_.ask.end->offset))
                map_.marks.push_back({.at = *p, .colour = IM_COL32(220, 30, 30, 255), .letter = "K", .letter_colour = IM_COL32(255, 255, 255, 255),
                                      .radius = 9.0f});
        }
        for (const auto& [node, branch] : routing_.ask.branches) {
            if (const auto p = network_->point(node, 0.0))
                map_.marks.push_back({.at = *p, .colour = IM_COL32(255, 150, 0, 255), .letter = std::to_string(branch),
                                      .letter_colour = IM_COL32(0, 0, 0, 255), .radius = 9.0f});
        }
    }
    cut_hover_ = std::exchange(cut_hover_next_, CutHover{});
    map_.overlay = [&](ImDrawList* draw) {
        const auto at = [&](const simulation::TrackPoint& p) { return map_.screen(p); };
        // The dispatchers' radio zones: under everything else of the owner's.
        draw_radio_zones(draw);
        if (routing_.active) draw_routing(draw);
        // The cut the uncouple menu's hovered item makes: the cars cut off
        // edged orange, a red bar across the coupling with "cut 5-12", the
        // first and last cars numbered.
        for (const auto& t : map_.trains) {
            if (cut_hover_.train == 0 || t.id != cut_hover_.train || cut_hover_.at == 0 || cut_hover_.at >= t.cars.size()) continue;
            const float width = std::clamp(static_cast<float>(map_.scale() * 3.2), 4.0f, 14.0f);
            for (std::size_t i = cut_hover_.at; i < t.cars.size(); ++i) {
                const auto a = at(t.cars[i].first), b = at(t.cars[i].second);
                draw->AddLine(a, b, IM_COL32(255, 140, 0, 255), width + 8.0f);
                draw->AddLine(a, b, t.colour, width);
                if (i < t.engines.size() && t.engines[i]) draw->AddLine(a, b, IM_COL32(225, 25, 25, 255), (std::max)(width * 0.5f, 2.0f));
            }
            // Across the line, the screen's way: a unit normal at a car.
            const auto across = [&](const std::size_t car) {
                const auto a = at(t.cars[car].first), b = at(t.cars[car].second);
                const float dx = b.x - a.x, dy = b.y - a.y, length = std::hypot(dx, dy);
                return length > 0.5f ? ImVec2(-dy / length, dx / length) : ImVec2(0.0f, -1.0f);
            };
            const auto boxed = [&](const ImVec2 p, const char* text, const ImU32 ink) {
                const auto size = ImGui::CalcTextSize(text);
                const ImVec2 lo(p.x - size.x * 0.5f - 3.0f, p.y - size.y * 0.5f - 1.0f);
                const ImVec2 hi(p.x + size.x * 0.5f + 3.0f, p.y + size.y * 0.5f + 1.0f);
                draw->AddRectFilled(lo, hi, IM_COL32(255, 255, 255, 235), 3.0f);
                draw->AddRect(lo, hi, ink, 3.0f);
                draw->AddText(ImVec2(lo.x + 3.0f, lo.y + 1.0f), ink, text);
            };
            const auto behind = at(t.cars[cut_hover_.at - 1].second), ahead = at(t.cars[cut_hover_.at].first);
            const ImVec2 joint((behind.x + ahead.x) * 0.5f, (behind.y + ahead.y) * 0.5f);
            const auto n = across(cut_hover_.at);
            const float reach = width + 10.0f;
            draw->AddLine(ImVec2(joint.x - n.x * reach, joint.y - n.y * reach), ImVec2(joint.x + n.x * reach, joint.y + n.y * reach),
                          IM_COL32(255, 255, 255, 255), 6.0f);
            draw->AddLine(ImVec2(joint.x - n.x * reach, joint.y - n.y * reach), ImVec2(joint.x + n.x * reach, joint.y + n.y * reach),
                          IM_COL32(220, 0, 0, 255), 3.0f);
            const auto count = t.cars.size();
            const auto part = cut_hover_.at + 1 == count ? std::to_string(count)
                                                         : std::to_string(cut_hover_.at + 1) + "\xE2\x80\x93" + std::to_string(count);
            const auto cut_text = trf("cut %s", part.c_str());
            boxed(ImVec2(joint.x + n.x * (reach + 14.0f), joint.y + n.y * (reach + 14.0f)), cut_text.c_str(), IM_COL32(200, 0, 0, 255));
            const auto first = at(t.cars.front().first), last = at(t.cars.back().second);
            const auto n0 = across(0), n1 = across(count - 1);
            boxed(ImVec2(first.x - n0.x * (width + 12.0f), first.y - n0.y * (width + 12.0f)), "1", IM_COL32(0, 0, 0, 255));
            boxed(ImVec2(last.x - n1.x * (width + 12.0f), last.y - n1.y * (width + 12.0f)), std::to_string(count).c_str(), IM_COL32(0, 0, 0, 255));
        }
        if (editing_) {
            if (const auto start = network_->point(plan_.start.node, plan_.start.offset)) {
                const auto p = at(*start);
                const float heading = start->heading + (plan_.start.forward ? 0.0f : 3.14159265f);
                const ImVec2 tip(p.x + std::sin(heading) * 12.0f, p.y - std::cos(heading) * 12.0f);
                draw->AddLine(p, tip, IM_COL32(200, 0, 120, 255), 3.0f);
                draw->AddCircleFilled(p, 6.0f, IM_COL32(200, 0, 120, 255));
                draw->AddText(ImVec2(p.x + 6.0f, p.y + 2.0f), IM_COL32(120, 0, 80, 255), "S");
            }
        }
        // The consist being placed: outlined cars, the front one orange with
        // an arrow the way the train faces; red outline where it does not fit
        // or runs into a train.
        if (placement_.active && !placement_.cars.empty()) {
            const float width = std::clamp(static_cast<float>(map_.scale() * 3.2), 5.0f, 14.0f);
            const bool trouble = !placement_.fits || !placement_.overlaps.empty();
            const ImU32 outline = trouble ? IM_COL32(220, 0, 0, 255) : IM_COL32(20, 20, 20, 255);
            for (std::size_t i = 0; i < placement_.cars.size(); ++i) {
                auto a = at(placement_.cars[i].first), b = at(placement_.cars[i].second);
                // A small gap between the cars when they are long enough on
                // the screen.
                const float dx = b.x - a.x, dy = b.y - a.y;
                const float span = std::sqrt(dx * dx + dy * dy);
                if (span > 8.0f) {
                    const float gap = 1.5f / span;
                    a = ImVec2(a.x + dx * gap, a.y + dy * gap);
                    b = ImVec2(b.x - dx * gap, b.y - dy * gap);
                }
                const ImU32 fill = i == 0 ? IM_COL32(255, 120, 0, 255)
                                 : placement_.layout.engines[i] ? IM_COL32(255, 200, 120, 235)
                                                               : IM_COL32(250, 250, 250, 235);
                draw->AddLine(a, b, outline, width + 3.0f);
                draw->AddLine(a, b, fill, width);
            }
            // The arrow ahead of the front car.
            const auto front = at(placement_.cars.front().first);
            auto rear = at(placement_.cars.front().second);
            if (std::hypot(front.x - rear.x, front.y - rear.y) < 3.0f) rear = at(placement_.cars.back().second);
            trackmap::draw_direction_arrow(draw, front, rear, IM_COL32(255, 120, 0, 255), outline, std::clamp(width * 2.2f, 18.0f, 30.0f));
            char text[200];
            std::snprintf(text, sizeof text, tr("%s: %zu cars, %.0f m%s"), placement_.layout.name.c_str(), placement_.layout.lengths.size(),
                          placement_.layout.length, !placement_.fits ? tr(" - does not fit") : !placement_.overlaps.empty() ? tr(" - runs into a train") : "");
            draw->AddText(ImVec2(front.x + 10.0f, front.y + 8.0f), trouble ? IM_COL32(200, 0, 0, 255) : IM_COL32(0, 0, 0, 255), text);
        }
        // A camera on the map: a cone the way it looks, and its sign.
        const auto viewer_cone = [&](const glm::vec3& eye, const glm::vec3& forward, const ImU32 colour) {
            const auto p = map_.screen(map_x(eye.x), map_z(eye.z));
            float fx = forward.x, fy = -forward.z; // screen: z up the map
            const float length = std::sqrt(fx * fx + fy * fy);
            if (length > 1e-3f) {
                fx /= length;
                fy /= length;
                constexpr float spread = 0.55f; // about 30 degrees either side
                const float c = std::cos(spread), sn = std::sin(spread);
                const ImVec2 a(p.x + (fx * c - fy * sn) * 46.0f, p.y + (fx * sn + fy * c) * 46.0f);
                const ImVec2 b(p.x + (fx * c + fy * sn) * 46.0f, p.y + (-fx * sn + fy * c) * 46.0f);
                draw->AddTriangleFilled(p, a, b, (colour & 0x00FFFFFFu) | (70u << 24));
                draw->AddLine(p, a, (colour & 0x00FFFFFFu) | (160u << 24), 1.5f);
                draw->AddLine(p, b, (colour & 0x00FFFFFFu) | (160u << 24), 1.5f);
            }
            return p;
        };
        const ImU32 edge = IM_COL32(255, 255, 255, 255);
        // The player (the game's camera): a little person, head and body, white edged.
        const auto person = [&](const ImVec2 p, const ImU32 body) {
            const ImVec2 head(p.x, p.y - 9.0f);
            draw->AddRectFilled(ImVec2(p.x - 5.5f, p.y - 4.5f), ImVec2(p.x + 5.5f, p.y + 7.0f), edge, 4.0f);
            draw->AddRectFilled(ImVec2(p.x - 4.0f, p.y - 3.0f), ImVec2(p.x + 4.0f, p.y + 5.5f), body, 3.0f);
            draw->AddCircleFilled(head, 5.0f, edge);
            draw->AddCircleFilled(head, 3.6f, body);
        };
        // Its name beside it, dark on a light edge (the map is light).
        const auto name = [&](const ImVec2 p, const char* text, const ImU32 colour) {
            const ImVec2 at(p.x + 10.0f, p.y - 20.0f);
            for (const ImVec2 d : {ImVec2(-1, 0), ImVec2(1, 0), ImVec2(0, -1), ImVec2(0, 1)}) draw->AddText(ImVec2(at.x + d.x, at.y + d.y), edge, text);
            draw->AddText(at, colour, text);
        };
        constexpr ImU32 game_colour = IM_COL32(230, 90, 20, 255);
        if (editor_tab_) {
            // The map editor's: the Play tab's camera (the person) and the
            // Edit tab's (a camera), each named (the user, 2026-12-05).
            if (game_viewer_) {
                const auto p = viewer_cone(game_viewer_->first, game_viewer_->second, game_colour);
                person(p, game_colour);
                name(p, tr("Play camera"), game_colour);
            }
            constexpr ImU32 edit_colour = IM_COL32(30, 110, 230, 255);
            const auto p = viewer_cone(eye_, forward_, edit_colour);
            draw->AddRectFilled(ImVec2(p.x - 8.5f, p.y - 6.0f), ImVec2(p.x + 6.5f, p.y + 6.0f), edge, 3.0f);
            draw->AddRectFilled(ImVec2(p.x - 7.0f, p.y - 4.5f), ImVec2(p.x + 5.0f, p.y + 4.5f), edit_colour, 2.0f);
            draw->AddTriangleFilled(ImVec2(p.x + 4.0f, p.y), ImVec2(p.x + 10.5f, p.y - 5.5f), ImVec2(p.x + 10.5f, p.y + 5.5f), edge);
            draw->AddTriangleFilled(ImVec2(p.x + 5.5f, p.y), ImVec2(p.x + 9.0f, p.y - 3.0f), ImVec2(p.x + 9.0f, p.y + 3.0f), edit_colour);
            draw->AddCircleFilled(ImVec2(p.x - 1.0f, p.y), 2.2f, edge);
            name(p, tr("Edit camera"), edit_colour);
        } else {
            person(viewer_cone(eye_, forward_, game_colour), game_colour);
        }
    };
    map_.retarders_editable = retarders_editable();
    radio_zone_labels();
    const auto frame = map_.draw(signals, ImGui::IsPopupOpen("track_control_menu"));
    map_.overlay = nullptr;
    if (frame.retarder) set_retarder(frame.retarder->retarder, frame.retarder->point, frame.retarder->setting, frame.retarder->done);
    // The dispatcher's own radio zone shape being edited (2026-12-12 the
    // circles, 2026-12-21 the rectangles; the menu's "Edit the circle",
    // "Edit the rectangle"): dragged by any point inside it moves; by a
    // circle's edge its radius changes, by a rectangle's end its length and
    // by its side its width (the other end or side stays), by its round
    // handle its angle; it changes once the cursor goes 3 px, and goes to the
    // server as the button is let go, only when it changed. A click outside
    // it, Enter or Escape ends the editing.
    const auto map_point = [&](const ImVec2 at) {
        const auto middle = map_.screen(map_.centre_x(), map_.centre_z());
        return std::pair{map_.centre_x() + (at.x - middle.x) / map_.scale(), map_.centre_z() - (at.y - middle.y) / map_.scale()};
    };
    const auto shape_there = [](const net::RadioZone& zone, const RadioShape& shape) {
        return shape.rectangle ? shape.index < zone.rectangles.size() : shape.index < zone.circles.size();
    };
    const auto editing_done = [&] {
        message_ = radio_editing_ && radio_editing_->rectangle ? tr("radio zone rectangle: editing done") : tr("radio zone circle: editing done");
        radio_editing_.reset();
    };
    // The cursor over a handle: a rectangle's end or side by the way it
    // drags, more along the screen's width or its height.
    const auto cursor = [&](const RadioHandle handle, const net::RadioZone& zone) {
        if (handle == RadioHandle::move) return ImGuiMouseCursor_ResizeAll;
        if (handle == RadioHandle::radius) return ImGuiMouseCursor_ResizeNESW;
        if (handle == RadioHandle::turn) return ImGuiMouseCursor_Hand;
        float angle = 0.0f;
        if (radio_editing_ && radio_editing_->rectangle && radio_editing_->index < zone.rectangles.size())
            angle = zone.rectangles[radio_editing_->index].angle;
        const double radians = angle * 3.14159265358979323846 / 180.0;
        const bool lengthwise = std::abs(std::cos(radians)) >= std::abs(std::sin(radians));
        const bool end = handle == RadioHandle::end_ahead || handle == RadioHandle::end_behind;
        return end == lengthwise ? ImGuiMouseCursor_ResizeEW : ImGuiMouseCursor_ResizeNS;
    };
    if (radio_editing_ && (!network_actions_.radio_zone || !network_actions_.set_radio_zone
                           || !shape_there(network_actions_.radio_zone(radio_editing_->channel), *radio_editing_))) {
        radio_editing_.reset();
        radio_drag_.reset();
    }
    if (radio_editing_ && !radio_drag_ && (frame.hovered || focused_)
        && (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false)
            || ImGui::IsKeyPressed(ImGuiKey_Escape, false))) {
        editing_done();
    }
    bool radio_grabbed = false;
    if (radio_editing_ && !placement_.active && frame.left_click && !radio_drag_) {
        if (const auto handle = radio_handle_at(frame.mouse)) {
            auto zone = network_actions_.radio_zone(radio_editing_->channel);
            double centre_x = 0.0, centre_z = 0.0;
            if (radio_editing_->rectangle) {
                std::tie(centre_x, centre_z) = radio_centre(zone.rectangles[radio_editing_->index]);
            } else {
                const auto& c = zone.circles[radio_editing_->index];
                const simulation::TrackPoint centre{.tile_x = c.tile_x, .tile_z = c.tile_z, .x = c.x, .z = c.z};
                centre_x = world_x(centre);
                centre_z = world_z(centre);
            }
            const auto [press_x, press_z] = map_point(frame.mouse);
            radio_drag_ = RadioDrag{.shape = *radio_editing_,
                                    .handle = *handle,
                                    .zone = zone,
                                    .pressed = zone,
                                    .press = frame.mouse,
                                    .offset_x = centre_x - press_x,
                                    .offset_z = centre_z - press_z};
            radio_grabbed = true;
        } else {
            editing_done();
        }
    }
    if (radio_drag_) {
        if (!shape_there(radio_drag_->zone, radio_drag_->shape) || !network_actions_.set_radio_zone) {
            radio_drag_.reset();
        } else {
            if (!radio_drag_->moving && std::hypot(frame.mouse.x - radio_drag_->press.x, frame.mouse.y - radio_drag_->press.y) > 3.0f)
                radio_drag_->moving = true;
            const auto [mouse_x, mouse_z] = map_point(frame.mouse);
            const auto handle = radio_drag_->handle;
            // In 50 m, within the bounds a size is kept in.
            const auto metres = [](const double m) {
                return std::clamp(static_cast<float>(std::round(m / 50.0) * 50.0), net::radio_zone_smallest, net::radio_zone_largest);
            };
            std::string shown;
            if (!radio_drag_->shape.rectangle) {
                auto& c = radio_drag_->zone.circles[radio_drag_->shape.index];
                if (radio_drag_->moving && handle == RadioHandle::radius) {
                    const simulation::TrackPoint centre{.tile_x = c.tile_x, .tile_z = c.tile_z, .x = c.x, .z = c.z};
                    c.radius = metres(std::hypot(mouse_x - world_x(centre), mouse_z - world_z(centre)));
                } else if (radio_drag_->moving) {
                    c = radio_circle_at(mouse_x + radio_drag_->offset_x, mouse_z + radio_drag_->offset_z, c.radius);
                }
                shown = handle == RadioHandle::radius ? trf("radio zone circle: radius %.2f km", c.radius / 1000.0f) : tr("radio zone circle: moved");
            } else {
                auto& b = radio_drag_->zone.rectangles[radio_drag_->shape.index];
                const auto& was = radio_drag_->pressed.rectangles[radio_drag_->shape.index];
                const auto [was_x, was_z] = radio_centre(was);
                const double radians = was.angle * 3.14159265358979323846 / 180.0;
                const double ax = std::cos(radians), az = std::sin(radians);   // along its length
                const double nx = -std::sin(radians), nz = std::cos(radians); // across, to its left
                // The cursor along it and across it from its centre as pressed.
                const double along = (mouse_x - was_x) * ax + (mouse_z - was_z) * az;
                const double across = (mouse_x - was_x) * nx + (mouse_z - was_z) * nz;
                const auto centre_at = [&](const double x, const double z) {
                    const auto at = radio_circle_at(x, z, 0.0f);
                    b.tile_x = at.tile_x;
                    b.tile_z = at.tile_z;
                    b.x = at.x;
                    b.z = at.z;
                };
                // Its centre `du` along and `dv` across from where it was.
                const auto shift = [&](const double du, const double dv) { centre_at(was_x + ax * du + nx * dv, was_z + az * du + nz * dv); };
                if (radio_drag_->moving) {
                    switch (handle) {
                    case RadioHandle::move: centre_at(mouse_x + radio_drag_->offset_x, mouse_z + radio_drag_->offset_z); break;
                    case RadioHandle::end_ahead:
                        b.length = metres(along + was.length * 0.5);
                        shift((b.length - was.length) * 0.5, 0.0);
                        break;
                    case RadioHandle::end_behind:
                        b.length = metres(was.length * 0.5 - along);
                        shift(-(b.length - was.length) * 0.5, 0.0);
                        break;
                    case RadioHandle::side_left:
                        b.width = metres(across + was.width * 0.5);
                        shift(0.0, (b.width - was.width) * 0.5);
                        break;
                    case RadioHandle::side_right:
                        b.width = metres(was.width * 0.5 - across);
                        shift(0.0, -(b.width - was.width) * 0.5);
                        break;
                    case RadioHandle::turn:
                        // The handle is past its end ahead: the way from its
                        // centre to the cursor, in whole degrees.
                        b.angle = net::radio_angle(static_cast<float>(std::round(std::atan2(mouse_z - was_z, mouse_x - was_x) * 180.0 / 3.14159265358979323846)));
                        break;
                    case RadioHandle::radius: break;
                    }
                }
                shown = handle == RadioHandle::move ? std::string(tr("radio zone rectangle: moved"))
                      : handle == RadioHandle::turn ? trf("radio zone rectangle: angle %.0f degrees", b.angle)
                                                    : trf("radio zone rectangle: %.2f x %.2f km", b.length / 1000.0f, b.width / 1000.0f);
            }
            if (radio_drag_->moving) {
                ImGui::SetMouseCursor(cursor(handle, radio_drag_->zone));
                ImGui::SetTooltip("%s", shown.c_str());
            }
            if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                const auto channel = radio_drag_->shape.channel;
                if (radio_drag_->zone != network_actions_.radio_zone(channel)) {
                    network_actions_.set_radio_zone(radio_drag_->zone, channel);
                    message_ = radio_zone_sent(radio_drag_->zone, channel);
                }
                radio_drag_.reset();
            }
        }
    } else if (frame.hovered && !placement_.active) {
        if (const auto handle = radio_handle_at(frame.mouse)) ImGui::SetMouseCursor(cursor(*handle, network_actions_.radio_zone(radio_editing_->channel)));
    }
    // Ctrl+T: the camera to the point under the cursor (the menu's
    // "Teleport here" stays; 2026-11-21, the organiser).
    if (frame.hovered && io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_T, false)) {
        const auto picked = map_.pick(frame.mouse, signals);
        request_teleport(picked.x, picked.z, nullptr);
    }
    // The editor's Map tab: a double click there too.
    if (editor_tab_ && frame.hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
        const auto picked = map_.pick(frame.mouse, signals);
        request_teleport(picked.x, picked.z, nullptr);
    }
    // A right click without a drag opens the menu for what is under it (the
    // map panned with a right drag); a left click selects.
    if (frame.right_click) {
        menu_ = pick(frame.mouse.x, frame.mouse.y, trains, signals);
        std::tie(menu_map_x_, menu_map_z_) = map_point(frame.mouse);
        // The track's way there (a track within 40 px): a new radio zone
        // rectangle lies along it (2026-12-21).
        menu_track_angle_.reset();
        if (network_actions_.set_radio_zone) {
            if (const auto near = map_.nearest_track(frame.mouse, 40.0))
                if (const auto p = network_->point(near->node, near->offset))
                    menu_track_angle_ = net::radio_angle(static_cast<float>(std::atan2(std::cos(p->heading), std::sin(p->heading)) * 180.0 / 3.14159265358979323846));
        }
        ImGui::OpenPopup("track_control_menu");
    }
    if (placement_.active) {
        // Placing a consist: drag a car along the track; a click on another
        // track moves the front there. Space turns it, Enter places it,
        // Escape drops it, Left / Right nudge it 1 m (Shift: 10 m).
        if (frame.left_click) {
            placement_.grabbed = placement_car_at(frame.mouse.x, frame.mouse.y);
            if (placement_.grabbed < 0) {
                if (const auto where = nearest_track(frame.mouse.x, frame.mouse.y, 14.0)) move_placement(trains, *where);
            }
        }
        if (placement_.grabbed >= 0) {
            if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                placement_.grabbed = -1;
            } else if (!placement_.cars.empty() && (io.MouseDelta.x != 0.0f || io.MouseDelta.y != 0.0f)) {
                // Along the grabbed car on the screen (front to rear points
                // back, so the front is the positive way).
                const auto index = (std::min)(static_cast<std::size_t>(placement_.grabbed), placement_.cars.size() - 1);
                const auto& [front, rear] = placement_.cars[index];
                const double scale = map_.scale();
                const double dx = (world_x(front) - world_x(rear)) * scale;
                const double dy = -(world_z(front) - world_z(rear)) * scale;
                const double span = std::hypot(dx, dy);
                if (span > 1e-6) slide_placement(trains, (io.MouseDelta.x * dx + io.MouseDelta.y * dy) / span / scale);
            }
        }
        if (frame.hovered || focused_) {
            const double step = io.KeyShift ? 10.0 : 1.0;
            if (ImGui::IsKeyPressed(ImGuiKey_Space, false)) turn_placement(trains);
            if (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false)) finish_placement(trains);
            if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
                placement_ = {};
                message_ = tr("placing dropped");
            }
            if (ImGui::IsKeyPressed(ImGuiKey_RightArrow)) slide_placement(trains, step);
            if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow)) slide_placement(trains, -step);
        }
    } else if (frame.left_click && !radio_grabbed) {
        const auto picked = pick(frame.mouse.x, frame.mouse.y, trains, signals);
        if (picked.kind == PickKind::train) selected_ = picked.train;
        if (picked.kind == PickKind::signal) selected_signal_ = picked.signal;
    }
    draw_menu(trains, const_cast<simulation::SignalSystem*>(signals));
#else
    (void)trains;
    (void)signals;
#endif
}

void TrackControl::radio_zone_menu(const net::RadioChannel channel) {
#ifdef OPENRTS_HAS_IMGUI
    // The dispatcher's radio zone (net/voice.hpp, 2026-12-12): circles and
    // (2026-12-21, testers: a varied route took many circles) turned
    // rectangles on the map; only the players in them hear the dispatcher
    // and are heard. A shape the clicked point is in is edited on the map (then
    // dragged) or taken away; a new one put at the point, a rectangle along
    // the track there. Each channel's zone has its own (2026-12-31): the
    // station radio's named so.
    const bool station = channel == net::RadioChannel::station;
    if (station && !station_radio()) {
        ImGui::MenuItem(tr("Station radio zone: this server has none"), nullptr, false, false);
        return;
    }
    const std::size_t sizes = station ? 1 : 0;
    float& new_radius = radio_radius_km_[sizes];
    float& new_length = radio_length_km_[sizes];
    float& new_width = radio_width_km_[sizes];
    ImGui::PushID(station ? "station_zone" : "train_zone");
    auto zone = network_actions_.radio_zone(channel);
    // The one under the point: the last rectangle put (drawn over the
    // circles), else the last circle.
    std::optional<RadioShape> under;
    for (std::size_t i = zone.rectangles.size(); i-- > 0 && !under;) {
        const auto& b = zone.rectangles[i];
        const auto [cx, cz] = radio_centre(b);
        const double radians = b.angle * 3.14159265358979323846 / 180.0;
        const double along = (menu_map_x_ - cx) * std::cos(radians) + (menu_map_z_ - cz) * std::sin(radians);
        const double across = -(menu_map_x_ - cx) * std::sin(radians) + (menu_map_z_ - cz) * std::cos(radians);
        if (std::abs(along) <= b.length * 0.5 && std::abs(across) <= b.width * 0.5) under = RadioShape{.rectangle = true, .index = i, .channel = channel};
    }
    for (std::size_t i = zone.circles.size(); i-- > 0 && !under;) {
        const auto& c = zone.circles[i];
        const simulation::TrackPoint centre{.tile_x = c.tile_x, .tile_z = c.tile_z, .x = c.x, .z = c.z};
        if (std::hypot(menu_map_x_ - world_x(centre), menu_map_z_ - world_z(centre)) <= c.radius) under = RadioShape{.rectangle = false, .index = i, .channel = channel};
    }
    const auto sent = [&] {
        network_actions_.set_radio_zone(zone, channel);
        radio_editing_.reset();
        radio_drag_.reset();
        message_ = radio_zone_sent(zone, channel);
    };
    const bool edited_here = radio_editing_ && radio_editing_->channel == channel;
    if (edited_here && (!under || *under == *radio_editing_)) {
        if (ImGui::MenuItem(radio_editing_->rectangle ? tr("Finish editing the rectangle") : tr("Finish editing the circle"), "Enter")) {
            message_ = radio_editing_->rectangle ? tr("radio zone rectangle: editing done") : tr("radio zone circle: editing done");
            radio_editing_.reset();
        }
    } else if (under && !under->rectangle
               && ImGui::MenuItem((station ? trf("Edit the station zone's circle (%.2f km)", zone.circles[under->index].radius / 1000.0f)
                                           : trf("Edit the circle (%.2f km)", zone.circles[under->index].radius / 1000.0f))
                                      .c_str())) {
        radio_editing_ = *under;
        radio_drag_.reset();
        message_ = tr("editing the radio zone circle: drag it by any point inside to move it, by its edge to change its radius; "
                      "Enter, Escape or a click outside it: done");
    } else if (under && under->rectangle
               && ImGui::MenuItem((station ? trf("Edit the station zone's rectangle (%.1f x %.1f km)", zone.rectangles[under->index].length / 1000.0f,
                                                 zone.rectangles[under->index].width / 1000.0f)
                                           : trf("Edit the rectangle (%.1f x %.1f km)", zone.rectangles[under->index].length / 1000.0f,
                                                 zone.rectangles[under->index].width / 1000.0f))
                                      .c_str())) {
        radio_editing_ = *under;
        radio_drag_.reset();
        message_ = tr("editing the radio zone rectangle: drag it by any point inside to move it, by an end (a square in the middle) to "
                      "change its length, by a side to change its width, by the round handle to turn it; Enter, Escape or a click "
                      "outside it: done");
    }
    if (ImGui::BeginMenu(station ? tr("Station radio zone") : tr("Radio zone"))) {
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 24.0f);
        ImGui::TextWrapped("%s", zone.empty() && station     ? tr("Now: as the train radio's zone")
                                 : zone.empty()            ? tr("Now: the whole route, players everywhere hear you")
                                 : zone.rectangles.empty() ? trf("Now: %zu circles, only players in them hear you and are heard", zone.circles.size()).c_str()
                                                           : trf("Now: %zu circles and %zu rectangles, only players in them hear you and are heard",
                                                                 zone.circles.size(), zone.rectangles.size())
                                                                 .c_str());
        // An older server (its list came without rectangles): it takes a
        // rectangle by the circles round it.
        if (const auto takes = network_actions_.radio_rectangles ? network_actions_.radio_rectangles() : std::nullopt; takes && !*takes) {
            ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(230, 150, 40, 255));
            ImGui::TextWrapped("%s", tr("This server is an older version: it takes each rectangle as a few circles round it, a little "
                                        "larger than the rectangle."));
            ImGui::PopStyleColor();
        }
        ImGui::PopTextWrapPos();
        const bool room = zone.shapes() < net::radio_zone_shapes;
        ImGui::Separator();
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 8.0f);
        ImGui::InputFloat(tr("radius of a new circle, km"), &new_radius, station ? 0.5f : 1.0f, 5.0f, "%.1f");
        new_radius = std::clamp(new_radius, net::radio_zone_smallest / 1000.0f, net::radio_zone_largest / 1000.0f);
        if (room && ImGui::MenuItem(trf("Add a circle of %.1f km round this point", new_radius).c_str())) {
            zone.circles.push_back(radio_circle_at(menu_map_x_, menu_map_z_, new_radius * 1000.0f));
            sent();
        }
        ImGui::Separator();
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 8.0f);
        ImGui::InputFloat(tr("length of a new rectangle, km"), &new_length, station ? 0.5f : 1.0f, 5.0f, "%.1f");
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 8.0f);
        ImGui::InputFloat(tr("width of a new rectangle, km"), &new_width, 0.5f, 1.0f, "%.1f");
        new_length = std::clamp(new_length, net::radio_zone_smallest / 1000.0f, net::radio_zone_largest / 1000.0f);
        new_width = std::clamp(new_width, net::radio_zone_smallest / 1000.0f, net::radio_zone_largest / 1000.0f);
        const auto add_rectangle = menu_track_angle_ ? trf("Add a rectangle of %.1f x %.1f km here, along the track", new_length, new_width)
                                                     : trf("Add a rectangle of %.1f x %.1f km here", new_length, new_width);
        if (room && ImGui::MenuItem(add_rectangle.c_str())) {
            const auto at = radio_circle_at(menu_map_x_, menu_map_z_, 0.0f);
            zone.rectangles.push_back({.tile_x = at.tile_x,
                                       .tile_z = at.tile_z,
                                       .x = at.x,
                                       .z = at.z,
                                       .length = new_length * 1000.0f,
                                       .width = new_width * 1000.0f,
                                       .angle = menu_track_angle_.value_or(0.0f)});
            sent();
        }
        if (!room) {
            ImGui::PushTextWrapPos(ImGui::GetFontSize() * 24.0f);
            ImGui::TextDisabled("%s", trf("At most %zu circles and rectangles together.", net::radio_zone_shapes).c_str());
            ImGui::PopTextWrapPos();
        }
        ImGui::Separator();
        if (under && !under->rectangle &&
            ImGui::MenuItem(trf("Remove the circle of %.1f km this point is in", zone.circles[under->index].radius / 1000.0f).c_str())) {
            zone.circles.erase(zone.circles.begin() + static_cast<std::ptrdiff_t>(under->index));
            sent();
        }
        if (under && under->rectangle &&
            ImGui::MenuItem(trf("Remove the rectangle of %.1f x %.1f km this point is in", zone.rectangles[under->index].length / 1000.0f,
                                zone.rectangles[under->index].width / 1000.0f)
                                .c_str())) {
            zone.rectangles.erase(zone.rectangles.begin() + static_cast<std::ptrdiff_t>(under->index));
            sent();
        }
        if (!zone.empty() && ImGui::MenuItem(station ? tr("Clear the zone: as the train radio's") : tr("Clear the zone: the whole route"))) {
            zone.circles.clear();
            zone.rectangles.clear();
            sent();
        }
        if (!zone.empty()) {
            ImGui::PushTextWrapPos(ImGui::GetFontSize() * 24.0f);
            ImGui::TextDisabled("%s", tr("To change a circle or a rectangle: a right click inside it, \"Edit the circle\" or \"Edit the "
                                         "rectangle\", then drag it on the map."));
            ImGui::PopTextWrapPos();
        }
        ImGui::EndMenu();
    }
    ImGui::PopID();
#else
    (void)channel;
#endif
}

void TrackControl::draw_menu(TrainView& trains, simulation::SignalSystem* signals) {
#ifdef OPENRTS_HAS_IMGUI
    if (!ImGui::BeginPopup("track_control_menu")) return;
    if (routing_.active) {
        routing_menu();
        ImGui::EndPopup();
        return;
    }
    const auto add_point = [&](const simulation::PlanPointKind kind) {
        simulation::PlanPoint point;
        point.kind = kind;
        point.node = menu_.location.node;
        point.offset = menu_.location.offset;
        point.wait = kind == simulation::PlanPointKind::wait ? wait_seconds_ : 0.0f;
        const bool has_end = !plan_.points.empty() && plan_.points.back().kind == simulation::PlanPointKind::end;
        if (kind == simulation::PlanPointKind::end) {
            if (has_end) plan_.points.back() = point;
            else plan_.points.push_back(point);
        } else if (has_end) {
            plan_.points.insert(plan_.points.end() - 1, point);
        } else {
            plan_.points.push_back(point);
        }
        apply_plan(trains);
    };
    switch (menu_.kind) {
    case PickKind::train: {
        const auto id = menu_.train;
        const auto summaries = trains.summaries();
        const auto it = std::find_if(summaries.begin(), summaries.end(), [&](const auto& s) { return s.id == id; });
        if (it == summaries.end()) break;
        selected_ = id;
        ImGui::TextDisabled(tr("%s (%s, %zu cars)"), it->name.c_str(), role_name(it->role), it->cars);
        if (ImGui::MenuItem(tr("Jump to train"))) trains.jump_to_train(id);
        // A player's map: the train's number and name as the server keeps
        // them, nothing more to do with it.
        if (read_only_) {
            if (network_actions_.train_names) {
                if (const auto title = network_actions_.train_names(id).first; !title.empty()) ImGui::TextDisabled("%s", title.c_str());
            }
            break;
        }
        // A network game: the server's train. Who drives it, its route and
        // the rest are the console window's.
        if (network_actions_.throw_junction) {
            const bool routed = network_actions_.route_left && network_actions_.route_left(id).has_value();
            if (network_actions_.cancel_route && ImGui::MenuItem(tr("Cancel the route"), nullptr, false, routed)) {
                network_actions_.cancel_route(id);
                message_ = tr("route cancelled");
            }
            // As the server's map: the end, points to pass, junctions, the
            // order (console_route).
            if (network_actions_.console_route) {
                if (ImGui::MenuItem(tr("Set a route"))) start_routing(id, false);
                if (routed && ImGui::MenuItem(tr("Edit the route"))) start_routing(id, true);
            } else if (network_actions_.route_to && !routed) {
                ImGui::TextDisabled("%s", tr("a route: pick the train, then right-click the track"));
            }
            if (network_actions_.train_form && network_actions_.set_train_form && ImGui::BeginMenu(tr("Number and name"))) {
                if (form_train_ != id || ImGui::IsWindowAppearing()) {
                    form_train_ = id;
                    const auto [number, name] = network_actions_.train_form(id);
                    std::snprintf(form_number_, sizeof form_number_, "%u", number);
                    std::snprintf(form_name_, sizeof form_name_, "%s", name.c_str());
                }
                ImGui::SetNextItemWidth(90.0f);
                ImGui::InputTextWithHint("##form_number", tr("number"), form_number_, sizeof form_number_, ImGuiInputTextFlags_CharsDecimal);
                ImGui::SetNextItemWidth(220.0f);
                ImGui::InputTextWithHint("##form_name", tr("name (the map shows it)"), form_name_, sizeof form_name_);
                if (ImGui::Button(tr("Apply"))) {
                    network_actions_.set_train_form(id, static_cast<std::uint32_t>(std::strtoul(form_number_, nullptr, 10)), form_name_);
                    message_ = tr("asked the server to change it");
                    ImGui::CloseCurrentPopup();
                }
                ImGui::EndMenu();
            }
            if (network_actions_.move_train && ImGui::MenuItem(tr("Move it (on the map)"))) start_moving(trains, id);
            if (network_actions_.set_chocks) chocks_menu(trains, id);
            server_train_menus(id);
            // Off the track for a while, its state kept; put again from the
            // track's menu, "Put a lifted train here" (2026-12-12).
            if (network_actions_.lift_train && ImGui::MenuItem(tr("Lift it off the track (its state kept, to put it again)"))) {
                network_actions_.lift_train(id);
                message_ = tr("asked the server to lift it off the track");
            }
            // Another owner: in his own cab, equal (train-owners.md).
            if (network_actions_.assign_train && network_actions_.player_nicks && ImGui::BeginMenu(tr("Give to the player"))) {
                const auto nicks = network_actions_.player_nicks();
                if (nicks.empty()) ImGui::TextDisabled("%s", tr("no players in the game"));
                for (const auto& nick : nicks) {
                    if (ImGui::MenuItem(nick.c_str())) {
                        network_actions_.assign_train(id, nick);
                        message_ = tr("asked the server to change it");
                        ImGui::CloseCurrentPopup();
                    }
                }
                ImGui::EndMenu();
            }
            if (network_actions_.set_owner && network_actions_.player_nicks && ImGui::BeginMenu(tr("Add an owner (a player)"))) {
                const auto nicks = network_actions_.player_nicks();
                if (nicks.empty()) ImGui::TextDisabled("%s", tr("no players in the game"));
                for (const auto& nick : nicks) {
                    if (ImGui::MenuItem(nick.c_str())) {
                        network_actions_.set_owner(id, nick, true);
                        message_ = trf("asked the server to make %s an owner", nick.c_str());
                    }
                }
                ImGui::EndMenu();
            }
            if (network_actions_.remove_train && ImGui::MenuItem(tr("Remove train for good"))) {
                network_actions_.remove_train(id);
                message_ = tr("asked the server to remove it");
            }
            ImGui::TextDisabled("%s", tr("a driver and a route: in the console's window"));
            break;
        }
        if (ImGui::MenuItem(tr("Move into this train"), nullptr, it->role == TrainView::Role::driven)) message_ = trains.set_role(id, TrainView::Role::driven);
        // RTS's Cast to PLAYER / STATIC / TRAFFIC.
        if (ImGui::MenuItem(tr("Player's: stands, its systems working"), nullptr, it->role == TrainView::Role::standing && it->live))
            message_ = trains.set_live(id, true);
        if (ImGui::MenuItem(tr("Static: stands, everything still"), nullptr, it->role == TrainView::Role::standing && !it->live)) {
            message_ = trains.set_role(id, TrainView::Role::standing);
            if (message_.empty()) message_ = trains.set_live(id, false);
        }
        if (ImGui::MenuItem(tr("Traffic: goes by its path"), nullptr, it->role == TrainView::Role::ai)) message_ = trains.set_role(id, TrainView::Role::ai);
        if (ImGui::MenuItem(tr("Move it (on the map)"))) start_moving(trains, id);
        chocks_menu(trains, id);
        ImGui::Separator();
        if (editing_ && selected_ == id) {
            if (ImGui::MenuItem(tr("Stop editing the path"))) editing_ = false;
        } else if (ImGui::MenuItem(trains.dispatcher().plan(id) ? tr("Edit path") : tr("Create path"))) {
            start_editing(trains, id);
        }
        if (ImGui::MenuItem(tr("Cancel path"), nullptr, false, trains.dispatcher().plan(id) != nullptr)) {
            trains.clear_path(id);
            editing_ = false;
        }
        if (ImGui::BeginMenu(tr("Load path"))) {
            for (const auto& path : trains.route_paths()) {
                const auto label = path.file + (path.name.empty() ? "" : ": " + path.name);
                if (ImGui::MenuItem(label.c_str())) {
                    const auto error = trains.assign_route_path(id, path);
                    message_ = error.empty() ? trf("path %s set", path.file.c_str()) : error;
                    editing_ = false;
                }
            }
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu(tr("Save path as"), trains.dispatcher().plan(id) != nullptr)) {
            ImGui::InputText(tr("name"), path_name_, sizeof path_name_);
            if (ImGui::Button(tr("Save"))) {
                const auto error = trains.save_path(id, path_name_);
                message_ = error.empty() ? trf("saved to %s", core::path_text(trains.user_path_folder()).c_str()) : error;
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndMenu();
        }
        // Each item says what stays and what goes; the hovered one is shown
        // on the map (testers 2026-12-13: which end is car 1?).
        if (it->cars > 1 && ImGui::BeginMenu(tr("Uncouple cars"))) {
            ImGui::PushTextWrapPos(ImGui::GetFontSize() * 24.0f);
            ImGui::TextDisabled("%s", tr("Car 1 is the end with the train's label on the map. The cars from the coupling to the last one go as a "
                                         "train of their own; the map shows the item under the cursor."));
            ImGui::PopTextWrapPos();
            const auto range = [](const std::size_t from, const std::size_t to) {
                return from == to ? std::to_string(from) : std::to_string(from) + "\xE2\x80\x93" + std::to_string(to);
            };
            for (std::size_t k = 1; k < it->cars; ++k) {
                const auto label = trf("before car %zu: train %s, cut %s", k + 1, range(1, k).c_str(), range(k + 1, it->cars).c_str());
                if (ImGui::MenuItem(label.c_str())) {
                    const auto error = trains.uncouple_at(id, k);
                    message_ = error.empty() ? std::string(tr("uncoupled")) : error;
                }
                if (ImGui::IsItemHovered()) cut_hover_next_ = {.train = id, .at = k};
            }
            ImGui::EndMenu();
        }
        // RTS train flags for the signals: the mode its chain gives them
        // (activities' SetSignalMode) and the head types it obeys.
        if (signals && ImGui::BeginMenu(tr("Signals for this train"))) {
            auto settings = signals->train_settings(id);
            bool changed = false;
            ImGui::TextDisabled(tr("Mode its signals get"));
            if (ImGui::MenuItem(tr("as the signals are"), nullptr, !settings.mode)) {
                settings.mode.reset();
                changed = true;
            }
            if (ImGui::MenuItem(tr("shunting (SHUNT)"), nullptr, settings.mode == simulation::SignalMode::shunt)) {
                settings.mode = simulation::SignalMode::shunt;
                changed = true;
            }
            if (ImGui::MenuItem(tr("train (NORMAL)"), nullptr, settings.mode == simulation::SignalMode::normal)) {
                settings.mode = simulation::SignalMode::normal;
                changed = true;
            }
            ImGui::Separator();
            changed |= ImGui::Checkbox(tr("obeys shunting signals"), &settings.obey_shunting);
            changed |= ImGui::Checkbox(tr("obeys distance signals"), &settings.obey_distance);
            changed |= ImGui::Checkbox(tr("obeys info signals"), &settings.obey_info);
            if (changed) signals->set_train_settings(id, settings);
            ImGui::EndMenu();
        }
        if (ImGui::MenuItem(tr("Remove train"))) message_ = trains.remove(id);
        break;
    }
    case PickKind::junction: {
        const auto n = menu_.junction;
        const auto* node = network_->node(n);
        const auto* state = network_->junction(n);
        if (!node || !state) break;
        ImGui::TextDisabled(tr("Junction %u: branch %u of %zu%s"), n, state->selected, node->branch_count(),
                            state->occupied ? tr(", occupied") : "");
        for (const auto& [owner, branch] : state->reservations) {
            const auto* train = trains.train_by_id(owner);
            std::string name = trf("train %llu", static_cast<unsigned long long>(owner));
            for (const auto& summary : trains.summaries()) {
                if (summary.id == owner) name = summary.name;
            }
            ImGui::TextDisabled(tr("  reserved for %s, branch %u%s"), name.c_str(), branch, train ? "" : tr(" (gone)"));
        }
        if (ImGui::MenuItem(tr("Teleport here"))) {
            if (const auto at = network_->node_position(n)) request_teleport(world_x(*at), world_z(*at), &*at);
        }
        if (read_only_) {
            ImGui::TextDisabled("%s", tr("the server's dispatcher throws it"));
        } else if (ImGui::MenuItem(tr("Throw"))) {
            const auto next = static_cast<std::uint32_t>((state->selected + 1) % (std::max<std::size_t>)(node->branch_count(), 1));
            if (network_actions_.throw_junction) {
                network_actions_.throw_junction(n, next);
                message_ = trf("junction %u: asked the server", n);
            } else {
                message_ = network_->throw_junction(n, next) ? trf("junction %u thrown", n)
                                                              : std::string(tr("refused: the junction is occupied or held by a path"));
            }
        }
        // Switch it on the edited path: the next branch at that pass.
        if (editing_ && selected_ != 0) {
            if (const auto* route = trains.dispatcher().route(selected_)) {
                int pass = 0;
                for (const auto& leg : route->legs) {
                    for (const auto& j : leg.junctions) {
                        if (j.junction != n || !j.facing) continue;
                        ++pass;
                        char label[64];
                        std::snprintf(label, sizeof label, tr("Switch junction on the path (pass %d)"), pass);
                        if (ImGui::MenuItem(label) && j.point < plan_.points.size()) {
                            auto& point = plan_.points[j.point];
                            point.branches[n] = static_cast<std::uint32_t>((j.branch + 1) % (std::max<std::size_t>)(node->branch_count(), 1));
                            point.through.clear();
                            point.places.clear();
                            apply_plan(trains);
                        }
                    }
                }
            }
        }
        break;
    }
    case PickKind::signal:
        selected_signal_ = menu_.signal;
        ImGui::TextDisabled(tr("Signal object %u"), menu_.signal);
        if (ImGui::MenuItem(tr("Signal info"))) signal_window_ = menu_.signal;
        if (network_actions_.report_signal && network_actions_.takes_signal_reports && network_actions_.takes_signal_reports()
            && ImGui::MenuItem(tr("Report a wrong signal…")))
            network_actions_.report_signal(menu_.signal);
        if (read_only_) break;
        if (signals && ImGui::MenuItem(tr("Run all heads every step"), nullptr, false)) signals->set_full_evaluation(true);
        // A network game: the server's signals. The dispatcher's console
        // holds a head at an aspect there, or gives it back to its script.
        if (network_actions_.throw_junction) {
            // A route from it without a train, of its kind at once (testers
            // 2026-12-21, as the server's map: the kind was only in the
            // banner); its end then picked on the map.
            if (network_actions_.set_signal && signals && network_actions_.free_routes_available && network_actions_.free_routes_available()) {
                ImGui::Separator();
                if (ImGui::MenuItem(tr("Open for a train route..."))) start_free_routing(*signals, menu_.signal, false, false);
                if (ImGui::MenuItem(tr("Open for a shunting route..."))) start_free_routing(*signals, menu_.signal, true, false);
                // No white lens on the mast: nothing to show the invitation by, and the server refuses
                // the order there; the row says why (its right-hand text).
                const bool light = menu_.signal >= signals->objects().size() ||
                                   !simulation::invitation_lamps(signals->heads(), signals->objects()[menu_.signal].heads, signals->config()).missing();
                if (ImGui::MenuItem(tr("Open by the invitation signal..."), light ? nullptr : tr("no invitation light"), false, light))
                    start_free_routing(*signals, menu_.signal, false, true);
            }
            if (network_actions_.set_signal && signals && menu_.signal < signals->objects().size()) {
                ImGui::Separator();
                for (const auto h : signals->objects()[menu_.signal].heads) {
                    const auto& head = signals->heads()[h];
                    char label[160];
                    std::snprintf(label, sizeof label, tr("Aspect of %s##server%u"), head.type ? head.type->name.c_str() : "?", h);
                    if (!ImGui::BeginMenu(label)) continue;
                    if (ImGui::MenuItem(tr("by the script"))) network_actions_.set_signal(head.track_item, std::nullopt);
                    if (head.type) {
                        for (std::size_t k = 0; k < head.type->aspects.size(); ++k) {
                            const auto& entry = head.type->aspects[k];
                            std::snprintf(label, sizeof label, tr("%s (%s)##serveraspect%zu"), formats::to_string(entry.aspect), entry.draw_state.c_str(), k);
                            if (ImGui::MenuItem(label)) network_actions_.set_signal(head.track_item, entry.aspect);
                        }
                    }
                    ImGui::EndMenu();
                }
            }
            break;
        }
        // RTS SignalOverride per head: a mode and / or an aspect in place of
        // what the script gives (an activity or the dispatcher sets these).
        if (signals && menu_.signal < signals->objects().size()) {
            ImGui::Separator();
            for (const auto h : signals->objects()[menu_.signal].heads) {
                const auto& head = signals->heads()[h];
                const auto* current = signals->override_of(h);
                char label[160];
                std::snprintf(label, sizeof label, tr("Override %s%s##%u"), head.type ? head.type->name.c_str() : "?",
                              current ? tr(" (on)") : "", h);
                if (!ImGui::BeginMenu(label)) continue;
                auto value = current ? *current : simulation::SignalOverride{};
                bool changed = false;
                ImGui::TextDisabled(tr("Mode"));
                if (ImGui::MenuItem(tr("by the script and the train"), nullptr, !value.mode)) {
                    value.mode.reset();
                    changed = true;
                }
                constexpr const char* mode_names[] = {"NORMAL", "SHUNT", "FAILED (dark)", "EXCL (left out)"};
                for (int m = 0; m < 4; ++m) {
                    if (ImGui::MenuItem(tr(mode_names[m]), nullptr, value.mode && static_cast<int>(*value.mode) == m)) {
                        value.mode = static_cast<simulation::SignalMode>(m);
                        changed = true;
                    }
                }
                ImGui::Separator();
                ImGui::TextDisabled(tr("Aspect"));
                if (ImGui::MenuItem(tr("by the script"), nullptr, !value.aspect)) {
                    value.aspect.reset();
                    value.draw_state.reset();
                    value.speed.reset();
                    changed = true;
                }
                if (head.type) {
                    for (std::size_t k = 0; k < head.type->aspects.size(); ++k) {
                        const auto& entry = head.type->aspects[k];
                        std::snprintf(label, sizeof label, tr("%s (%s)##aspect%zu"), formats::to_string(entry.aspect), entry.draw_state.c_str(), k);
                        if (ImGui::MenuItem(label, nullptr, value.aspect == entry.aspect)) {
                            value.aspect = entry.aspect;
                            value.draw_state = -2; // the type's draw state for it
                            value.speed = entry.speed;
                            changed = true;
                        }
                    }
                }
                ImGui::Separator();
                if (ImGui::MenuItem(tr("Clear the override"), nullptr, false, current != nullptr)) {
                    signals->clear_override(h);
                    message_ = tr("override cleared");
                } else if (changed) {
                    if (!value.mode && !value.aspect) {
                        signals->clear_override(h);
                        message_ = tr("override cleared");
                    } else {
                        signals->set_override(h, value);
                        message_ = tr("override set");
                    }
                }
                ImGui::EndMenu();
            }
        }
        break;
    case PickKind::start_point:
        if (ImGui::MenuItem(tr("Change start direction"))) {
            plan_.start.forward = !plan_.start.forward;
            apply_plan(trains);
        }
        break;
    case PickKind::plan_point:
        if (menu_.point < plan_.points.size()) {
            auto& point = plan_.points[menu_.point];
            if (point.kind == simulation::PlanPointKind::wait && ImGui::InputFloat(tr("wait, s"), &point.wait, 10.0f, 60.0f, "%.0f")) {
                apply_plan(trains);
            }
            if (ImGui::MenuItem(tr("Remove point"))) {
                plan_.points.erase(plan_.points.begin() + static_cast<std::ptrdiff_t>(menu_.point));
                apply_plan(trains);
            }
        }
        break;
    case PickKind::track:
        ImGui::TextDisabled(tr("Track node %u, %.0f m"), menu_.location.node, menu_.location.offset);
        // A route without a train over this track: who took it, cancel.
        if (network_actions_.free_routes && network_actions_.cancel_free_route) {
            for (const auto& f : network_actions_.free_routes()) {
                const bool here = std::any_of(f.spans.begin(), f.spans.end(), [&](const net::ConsoleRouteSpan& s) {
                    return s.node == menu_.location.node && menu_.location.offset >= (std::min)(s.from, s.to) - 0.5 &&
                           menu_.location.offset <= (std::max)(s.from, s.to) + 0.5;
                });
                if (!here) continue;
                const auto label = net::to_utf8(f.label);
                ImGui::TextDisabled("%s", (f.train ? trf("Route %s, taken by train %u", label.c_str(), f.train)
                                                   : trf("Route %s, no train yet", label.c_str()))
                                              .c_str());
                if (ImGui::MenuItem(trf("Cancel route %s", label.c_str()).c_str())) network_actions_.cancel_free_route(f.number);
            }
        }
        if (placement_.active && ImGui::MenuItem(tr("Move the consist being placed here"))) move_placement(trains, menu_.location);
        if (network_actions_.route_length && selected_ != 0) {
            // RTS's way: the end on the line the junctions make now.
            if (ImGui::MenuItem(tr("Route end here (along the switches as they stand)"))) {
                const auto* train = trains.train_by_id(selected_);
                std::optional<std::pair<double, bool>> found;
                for (const bool rear : {false, true}) {
                    const auto end = train && train->placed() ? (rear ? train->rear_end() : train->front_end()) : std::nullopt;
                    if (!end) continue;
                    if (const auto d = way_to({end->node(), end->offset(), rear ? !end->forward() : end->forward()}, menu_.location)) {
                        found = std::pair{*d, rear};
                        break;
                    }
                }
                if (found && found->first > 1.0) {
                    network_actions_.route_length(selected_, static_cast<float>(found->first), found->second);
                    message_ = trf("route sent to the server: %.0f m", found->first);
                } else {
                    message_ = tr("not on the train's line: throw the switches so that the line runs here");
                }
            }
        }
        if (network_actions_.route_to && !network_actions_.console_route && selected_ != 0) {
            // Points to pass first (as many as needed, in order), then the end.
            if (route_via_train_ != selected_) {
                route_via_.clear();
                route_via_train_ = selected_;
            }
            if (ImGui::MenuItem(trf("Point to pass for the route (%zu set)", route_via_.size()).c_str())) {
                route_via_.push_back(menu_.location);
                message_ = trf("%zu points to pass; then \"Route for the selected train to here\"", route_via_.size());
            }
            if (!route_via_.empty() && ImGui::MenuItem(tr("Forget the points to pass"))) {
                route_via_.clear();
                message_ = tr("the points to pass forgotten");
            }
            if (ImGui::MenuItem(tr("Route for the selected train to here"))) {
                const auto error = network_actions_.route_to(selected_, route_via_, menu_.location);
                if (error.empty()) {
                    message_ = tr("route sent to the server");
                    route_via_.clear();
                } else {
                    message_ = error;
                }
            }
        }
        if (ImGui::MenuItem(tr("Teleport here"))) {
            if (const auto at = network_->point(menu_.location.node, menu_.location.offset)) {
                request_teleport(world_x(*at), world_z(*at), &*at);
            }
        }
        if (editing_) {
            if (ImGui::MenuItem(tr("Place start point here"))) {
                plan_.start = {menu_.location.node, menu_.location.offset, plan_.start.forward};
                apply_plan(trains);
            }
            if (ImGui::MenuItem(tr("Place a point to pass"))) add_point(simulation::PlanPointKind::via);
            if (ImGui::BeginMenu(tr("Place waiting point"))) {
                ImGui::InputFloat(tr("seconds"), &wait_seconds_, 10.0f, 60.0f, "%.0f");
                if (ImGui::Button(tr("Place"))) {
                    add_point(simulation::PlanPointKind::wait);
                    ImGui::CloseCurrentPopup();
                }
                ImGui::EndMenu();
            }
            if (ImGui::MenuItem(tr("Place reverse point"))) add_point(simulation::PlanPointKind::reverse);
            if (ImGui::MenuItem(tr("Place end point"))) add_point(simulation::PlanPointKind::end);
        } else if (selected_ != 0 && !read_only_ && !network_actions_.throw_junction && ImGui::MenuItem(tr("Path for the selected train to here"))) {
            // Single player's path editor; the network's routes are the server's (above).
            start_editing(trains, selected_);
            plan_.points.clear();
            add_point(simulation::PlanPointKind::end);
        }
        // A train lifted off the track put again here (2026-12-12).
        if (!read_only_ && network_actions_.lifted_trains && network_actions_.put_lifted) {
            if (network_actions_.ask_lifted) network_actions_.ask_lifted();
            const auto& lifted = network_actions_.lifted_trains();
            if (ImGui::BeginMenu((trf("Put a lifted train here (%zu)", lifted.size()) + "###put_lifted").c_str(), !lifted.empty())) {
                for (const auto& t : lifted) {
                    auto label = t.number ? "№" + std::to_string(t.number) : std::string(tr("no number"));
                    if (!t.name.empty()) label += " " + net::to_utf8(t.name);
                    label += trf(", %zu cars", t.cars.size());
                    if (!t.owner.empty()) label += trf(", %s's", t.owner.c_str());
                    label += "##lifted" + std::to_string(t.lifted_key);
                    if (ImGui::MenuItem(label.c_str())) {
                        start_lifted(trains, t, menu_.location);
                        ImGui::CloseCurrentPopup();
                    }
                }
                ImGui::EndMenu();
            }
        }
        if (!read_only_ && (!network_actions_.throw_junction || network_actions_.place_consist) && ImGui::BeginMenu(tr("Put a consist here"))) {
            // Choosing a consist shows it here first (a preview to drag and
            // turn), it is placed on Enter / "Put it here".
            ImGui::InputText(tr("filter"), consist_filter_, sizeof consist_filter_);
            const auto& consists = trains.consist_list();
            std::string filter = consist_filter_;
            for (auto& c : filter) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            if (ImGui::BeginListBox("##consists", ImVec2(320.0f, 200.0f))) {
                int shown = 0;
                for (int i = 0; i < static_cast<int>(consists.size()) && shown < 300; ++i) {
                    const auto& path = consists[static_cast<std::size_t>(i)];
                    auto name = path.substr(path.find_last_of('/') + 1);
                    auto folded = name;
                    for (auto& c : folded) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                    if (!filter.empty() && folded.find(filter) == std::string::npos) continue;
                    ++shown;
                    // The same file name in two folders (CONSISTS and
                    // CONSISTS_RTS, a copy): each its own item, the folder said.
                    const bool twin = (i > 0 && consists[static_cast<std::size_t>(i - 1)].ends_with("/" + name)) ||
                                      (i + 1 < static_cast<int>(consists.size()) && consists[static_cast<std::size_t>(i + 1)].ends_with("/" + name));
                    const auto label = twin ? name + "  (" + path.substr(0, path.find_last_of('/')) + ")" : name;
                    ImGui::PushID(i);
                    if (ImGui::Selectable(label.c_str(), i == consist_choice_)) {
                        consist_choice_ = i;
                        start_placement(trains, path, menu_.location);
                        ImGui::CloseCurrentPopup();
                    }
                    ImGui::PopID();
                }
                ImGui::EndListBox();
            }
            if (network_actions_.place_consist) {
                net_spawn_options();
            } else {
                ImGui::Checkbox(tr("as traffic (AI)"), &spawn_ai_);
                spawn_options();
            }
            // A .con from anywhere: the system's dialog, starting in the
            // folder the last one came from.
            if (ImGui::Button(tr("Browse..."))) {
                auto folder = remembered_folder("consist_folder");
                std::error_code folder_error;
                if (folder.empty() || !std::filesystem::is_directory(folder, folder_error)) folder = trains.default_consist_folder();
                if (const auto file = open_file_dialog(folder, L"Consists (*.con)", L"*.con")) {
                    remember_folder("consist_folder", file->parent_path());
                    const auto text = file->u8string();
                    start_placement(trains, std::string(text.begin(), text.end()), menu_.location);
                    ImGui::CloseCurrentPopup();
                }
            }
            ImGui::SameLine();
            ImGui::TextDisabled(tr("a .con from anywhere (the folder is remembered)"));
            ImGui::EndMenu();
        }
        break;
    case PickKind::placement:
        ImGui::TextDisabled(tr("%s, %zu cars"), placement_.layout.name.c_str(), placement_.layout.lengths.size());
        if (ImGui::MenuItem(tr("Put it here"), tr("Enter"), false, placement_.fits)) finish_placement(trains);
        if (ImGui::MenuItem(tr("Turn around"), tr("Space"))) turn_placement(trains);
        ImGui::MenuItem(tr("As traffic (AI)"), nullptr, &spawn_ai_);
        if (ImGui::MenuItem(tr("Drop it"), tr("Esc"))) {
            placement_ = {};
            message_ = tr("placing dropped");
        }
        break;
    case PickKind::retarder: {
        const auto* retarders = network_->retarders();
        const auto* r = retarders ? retarders->retarder(menu_.retarder) : nullptr;
        const auto* p = retarders ? retarders->point(menu_.retarder, menu_.retarder_point) : nullptr;
        if (!r || !p) break;
        ImGui::TextDisabled(tr("Track retarder %u \"%s\", point %u: %.0f %% (%.1f kN)"), r->id, r->name.c_str(), p->index, p->setting,
                            p->force / 1000.0f);
        const bool editable = retarders_editable();
        for (const float step : {0.0f, 25.0f, 50.0f, 75.0f, 100.0f}) {
            char label[48];
            std::snprintf(label, sizeof label, tr("Set %.0f %% (%.0f kN)"), step, (r->min_force + (r->max_force - r->min_force) * step / 100.0f) / 1000.0f);
            if (ImGui::MenuItem(label, nullptr, p->setting == step, editable)) set_retarder(r->id, p->index, step, true);
        }
        if (r->count > 1 && ImGui::MenuItem(tr("Every point of it as this one"), nullptr, false, editable)) {
            const float value = p->setting;
            for (std::uint32_t k = 0; k < r->count; ++k) set_retarder(r->id, k, value, true);
        }
        if (ImGui::MenuItem(tr("Teleport here"), "Ctrl+T")) {
            const auto track = p->placed ? network_->point(p->node, p->offset) : std::nullopt;
            request_teleport(menu_.x, menu_.z, track ? &*track : nullptr);
        }
        break;
    }
    case PickKind::none:
        ImGui::TextDisabled(tr("Nothing here"));
        if (ImGui::MenuItem(tr("Teleport here"), "Ctrl+T")) request_teleport(menu_.x, menu_.z, nullptr);
        break;
    }
    // The dispatcher's radio zone, wherever the map was clicked.
    if (network_actions_.set_radio_zone && network_actions_.radio_zone) {
        ImGui::Separator();
        radio_zone_menu(net::RadioChannel::train);
        radio_zone_menu(net::RadioChannel::station);
    }
    ImGui::EndPopup();
#else
    (void)trains;
    (void)signals;
#endif
}

bool TrackControl::retarders_editable() const noexcept {
    // A network game: the console's, through the server; alone: here.
    return network_->retarders() && !read_only_ && !placement_.active && (!network_actions_.throw_junction || network_actions_.set_retarder);
}

void TrackControl::set_retarder(const std::uint32_t retarder, const std::uint32_t point, const float setting, const bool done) {
    auto* retarders = network_->retarders();
    if (!retarders || !retarders_editable()) return;
    retarders->set(retarder, point, setting);
    if (!network_actions_.set_retarder) return;
#ifdef OPENRTS_HAS_IMGUI
    const double now = ImGui::GetTime();
#else
    const double now = 0.0;
#endif
    if (!done && retarder_sent_at_ >= 0.0 && now - retarder_sent_at_ < 0.1) return;
    retarder_sent_at_ = done ? -1.0 : now;
    if (const auto* p = retarders->point(retarder, point)) network_actions_.set_retarder(retarder, point, p->setting);
}

// The track retarders' panel: what the map's marks mean, how they are set,
// and each one's points with a slider (0 % its least force, 100 % its
// greatest).
void TrackControl::draw_retarder_panel() {
#ifdef OPENRTS_HAS_IMGUI
    auto* retarders = network_->retarders();
    if (!retarders) return;
    const bool editable = retarders_editable();
    ImGui::SeparatorText(tr("Track retarders"));
    ImGui::TextWrapped("%s", editable ? tr("The violet bars across the track: the deeper, the harder they brake. Drag one up or down on the map "
                                           "to set it (up: harder), or right-click it.")
                                      : tr("The violet bars across the track: the deeper, the harder they brake (the dispatcher sets them)."));
    if (retarders->unplaced() > 0) ImGui::TextWrapped(tr("%zu points found no track: they brake nothing."), retarders->unplaced());
    ImGui::Checkbox(tr("List with sliders"), &show_retarder_list_);
    if (!show_retarder_list_) return;
    ImGui::BeginDisabled(!editable);
    for (const auto& r : retarders->retarders()) {
        ImGui::PushID(static_cast<int>(r.id));
        ImGui::TextWrapped(tr("%u \"%s\": %.0f..%.0f kN"), r.id, r.name.c_str(), r.min_force / 1000.0f, r.max_force / 1000.0f);
        ImGui::SameLine();
        if (ImGui::SmallButton(tr("Show it"))) {
            const auto& first = retarders->points()[r.first];
            const auto track = first.placed ? network_->point(first.node, first.offset) : std::nullopt;
            map_.centre_on(track ? *track : first.at, 1.0);
        }
        for (std::uint32_t k = 0; k < r.count; ++k) {
            const auto& p = retarders->points()[r.first + k];
            float value = p.setting;
            char label[64];
            std::snprintf(label, sizeof label, tr("point %u: %%.0f %%%% (%.1f kN)"), k, p.force / 1000.0f);
            ImGui::PushID(static_cast<int>(k));
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (ImGui::SliderFloat("##setting", &value, 0.0f, 100.0f, label)) set_retarder(r.id, k, std::round(value), false);
            if (ImGui::IsItemDeactivatedAfterEdit()) set_retarder(r.id, k, std::round(value), true);
            ImGui::PopID();
        }
        ImGui::PopID();
    }
    ImGui::EndDisabled();
#endif
}

void TrackControl::draw_signal_window(simulation::SignalSystem* signals) {
#ifdef OPENRTS_HAS_IMGUI
    if (!signal_window_ || !signals || *signal_window_ >= signals->objects().size()) {
        signal_window_.reset();
        return;
    }
    const auto index = *signal_window_;
    const auto& object = signals->objects()[index];
    const auto name = map_.signal_name ? map_.signal_name(index) : std::string{};
    char title[160];
    std::snprintf(title, sizeof title, tr("Signal %s###signal_info"), name.empty() ? std::to_string(index).c_str() : name.c_str());
    bool open = true;
    ImGui::SetNextWindowSize(ImVec2(560.0f, 420.0f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowBgAlpha(0.96f);
    hud::push_window_style();
    ui::keep_in_game_view("###signal_info"); // in the map editor: inside the game's picture
    if (ImGui::Begin(title, &open, ImGuiWindowFlags_HorizontalScrollbar)) {
        hud::push_window_font();
        ImGui::PushTextWrapPos(ui::wrap_pos_here());
        const auto& p = object.placement.position;
        ImGui::TextWrapped(tr("Object %u, UiD %u, shape %s"), index, object.placement.uid, core::path_text(object.placement.shape_file).c_str());
        ImGui::Text(tr("Tile %d %d, x %.1f, z %.1f"), p.tile_x, p.tile_z, p.x, p.z);
        if (ImGui::Button(tr("Teleport to the signal"))) {
            const simulation::TrackPoint at{.tile_x = p.tile_x, .tile_z = p.tile_z, .x = p.x, .y = p.y, .z = p.z};
            request_teleport(world_x(at), world_z(at), nullptr);
        }
        if (!read_only_) {
            ImGui::SameLine();
            bool overridden = false;
            for (const auto h : object.heads) overridden = overridden || signals->override_of(h);
            ImGui::BeginDisabled(!overridden);
            if (ImGui::Button(tr("Clear the overrides"))) {
                for (const auto h : object.heads) signals->clear_override(h);
            }
            ImGui::EndDisabled();
        }
        constexpr const char* functions[] = {"?", "NORMAL", "SHUNTING", "DISTANCE", "REPEATER", "INFO"};
        constexpr const char* mode_names[] = {"NORMAL", "SHUNT", "FAILED", "EXCL"};
        for (const auto h : object.heads) {
            const auto& head = signals->heads()[h];
            const int fn = head.type ? std::clamp(static_cast<int>(head.type->function), 0, 5) : 0;
            char header[160];
            std::snprintf(header, sizeof header, tr("Head %u: %s (%s)"), h, head.type ? head.type->name.c_str() : "?", functions[fn]);
            ImGui::SeparatorText(header);
            // The draw state's name from the type.
            const auto shown = simulation::reading_of(head);
            const auto* picture = simulation::head_picture(head);
            const char* draw_name = picture ? picture->name.c_str() : tr("dark");
            char limit[48];
            if (shown.speed >= 0.0f) std::snprintf(limit, sizeof limit, tr("%.0f km/h"), shown.speed * 3.6f);
            else std::snprintf(limit, sizeof limit, "%s", tr("no limit"));
            ImGui::TextWrapped(tr("Aspect %s, lights %s (%.0f), speed limit %s"), formats::to_string(shown.aspect()), draw_name,
                               shown.draw_state, limit);
            ImGui::TextWrapped(tr("Enabled %.0f, mode %s, block_state %d, route_set %d"), head.enabled,
                               mode_names[std::clamp(static_cast<int>(head.mode), 0, 3)], signals->block_state(h), signals->route_set(h));
            if (head.placed) {
                ImGui::TextWrapped(tr("Track item %u: node %u at %.1f m, protects the way %s"), head.track_item, head.node, head.offset,
                                   head.forward ? tr("along the node") : tr("against the node"));
            } else {
                ImGui::TextWrapped(tr("Track item %u: not on the network"), head.track_item);
            }
            for (const auto& [junction, branch] : head.links) {
                ImGui::BulletText(tr("linked junction %u, branch %u"), junction, branch);
            }
            if (const auto* forced = signals->override_of(h)) {
                ImGui::TextColored(ImVec4(0.95f, 0.6f, 0.1f, 1.0f), tr("Override: mode %s, aspect %s"),
                                   forced->mode ? mode_names[static_cast<int>(*forced->mode)] : tr("by the script"),
                                   forced->aspect ? formats::to_string(*forced->aspect) : tr("by the script"));
            }
        }
        hud::pop_window_font();
        ImGui::PopTextWrapPos();
    }
    ImGui::End();
    hud::pop_window_style();
    if (!open) signal_window_.reset();
#else
    (void)signals;
#endif
}

void TrackControl::draw_panel(TrainView& trains, simulation::SignalSystem* signals) {
#ifdef OPENRTS_HAS_IMGUI
    // The map back to where the camera (the player's figure) is; in the
    // map editor to either of its cameras.
    if (editor_tab_) {
        if (ImGui::Button(tr("To the Edit camera"))) map_.centre(map_x(eye_.x), map_z(eye_.z));
        if (game_viewer_) {
            ui::same_line_for(tr("To the Play camera"));
            if (ImGui::Button(tr("To the Play camera"))) map_.centre(map_x(game_viewer_->first.x), map_z(game_viewer_->first.z));
        }
        ImGui::TextDisabled("%s", tr("Double click or Ctrl+T: the Edit camera there"));
    } else {
        if (ImGui::Button(tr("Centre on me"))) map_.centre(map_x(eye_.x), map_z(eye_.z));
        ImGui::SameLine();
        ImGui::TextDisabled("%s", tr("Ctrl+T: teleport to the cursor"));
    }
    if (read_only_) {
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextDisabled("%s", editor_tab_ ? tr("A view only: the trains, junctions and signals as the game has them; the Play tab works them.")
                                              : tr("A view only: the server's dispatcher throws the junctions and sets the signals."));
        ImGui::PopTextWrapPos();
    }
    if (placement_.active) {
        ImGui::SeparatorText(tr("Placing a consist"));
        ImGui::TextWrapped("%s", placement_.layout.name.c_str());
        ImGui::Text(tr("%zu cars, %.0f m"), placement_.layout.lengths.size(), placement_.layout.length);
        if (!placement_.fits) {
            ImGui::TextColored(ImVec4(0.9f, 0.1f, 0.1f, 1.0f), tr("Does not fit: not enough track"));
        } else if (!placement_.overlaps.empty()) {
            ImGui::TextColored(ImVec4(0.95f, 0.45f, 0.0f, 1.0f), tr("Runs into %s"), placement_.overlaps.c_str());
        }
        ImGui::BeginDisabled(!placement_.fits);
        if (ImGui::Button(tr("Put it here (Enter)"))) finish_placement(trains);
        ImGui::EndDisabled();
        ui::same_line_for(tr("Turn around (Space)"));
        if (ImGui::Button(tr("Turn around (Space)"))) turn_placement(trains);
        if (ImGui::Button(tr("<< 10 m"))) slide_placement(trains, -10.0);
        ImGui::SameLine();
        if (ImGui::Button(tr("< 1 m"))) slide_placement(trains, -1.0);
        ImGui::SameLine();
        if (ImGui::Button(tr("1 m >"))) slide_placement(trains, 1.0);
        ImGui::SameLine();
        if (ImGui::Button(tr("10 m >>"))) slide_placement(trains, 10.0);
        if (!network_actions_.place_consist) {
            ImGui::Checkbox(tr("As traffic (AI)"), &spawn_ai_);
            ImGui::SameLine();
        }
        if (ImGui::Button(tr("Drop (Esc)"))) {
            placement_ = {};
            message_ = tr("placing dropped");
        }
        if (network_actions_.place_consist) net_spawn_options();
        else spawn_options();
        new_train_cargo(placement_.own_cargo, placement_.layout.own_cargoes);
        ImGui::PushTextWrapPos(ui::wrap_pos_here());
        ImGui::TextDisabled("%s", tr("Drag a car along the track; click another track to move it there. Arrows nudge it (1 m, Shift 10 m); > is the way it faces."));
        ImGui::PopTextWrapPos();
    }
    ImGui::TextUnformatted(tr("Trains"));
    const auto summaries = trains.summaries();
    if (ImGui::BeginListBox("##trains", ImVec2(-1.0f, 150.0f))) {
        for (const auto& summary : summaries) {
            auto title = summary.name;
            if (network_actions_.train_names) {
                if (auto names = network_actions_.train_names(summary.id).first; !names.empty()) title = std::move(names);
            }
            char label[360];
            std::snprintf(label, sizeof label, tr("%s  [%s]  %.0f km/h%s##%llu"), title.c_str(),
                          summary.asleep ? "STATIC" : role_name(summary.role), std::abs(summary.speed) * 3.6,
                          summary.derailed ? tr("  DERAILED") : "", static_cast<unsigned long long>(summary.id));
            if (ImGui::Selectable(label, summary.id == selected_)) selected_ = summary.id;
            if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) trains.jump_to_train(summary.id);
        }
        ImGui::EndListBox();
    }
    const auto selected = std::find_if(summaries.begin(), summaries.end(), [&](const auto& s) { return s.id == selected_; });
    if (selected != summaries.end()) {
        ImGui::SeparatorText(selected->name.c_str());
        ImGui::Text(tr("%s%s, %zu cars, %.0f m"), role_name(selected->role), selected->asleep ? tr(" (STATIC: not simulated until moved)") : "",
                    selected->cars, selected->length);
        if (network_actions_.train_names) {
            const auto [title, notes] = network_actions_.train_names(selected->id);
            if (!title.empty()) ImGui::TextUnformatted(title.c_str());
            if (!notes.empty()) {
                ImGui::TextDisabled("%s", tr("Notes"));
                ImGui::PushTextWrapPos(0.0f);
                ImGui::TextUnformatted(notes.c_str());
                ImGui::PopTextWrapPos();
            }
        }
        if (selected->target >= 0.0f) ImGui::Text(tr("Test driver aims at %.0f km/h"), selected->target * 3.6f);
        if (signals) {
            const auto settings = signals->train_settings(selected->id);
            if (settings.mode || settings.obey_shunting || settings.obey_distance || settings.obey_info) {
                ImGui::Text(tr("Signals: %s%s%s%s"), !settings.mode ? tr("as they are") : settings.mode == simulation::SignalMode::shunt ? "SHUNT" : "NORMAL",
                            settings.obey_shunting ? tr(", obeys shunting") : "", settings.obey_distance ? tr(", obeys distance") : "",
                            settings.obey_info ? tr(", obeys info") : "");
            }
        }
        if (!read_only_) ImGui::TextWrapped("%s", tr(trains.path_status(selected->id).c_str()));
        if (const auto* train = trains.train_by_id(selected->id); train && train->placed()) {
            const auto limit = trains.speed_limits().evaluate(*train, simulation::TrainCategory::passenger);
            if (limit.current > 0.0f) {
                if (limit.ahead > 0.0f) {
                    ImGui::Text(tr("Speed limit %.0f km/h, next %.0f km/h in %.0f m"), limit.current * 3.6f, limit.ahead * 3.6f, limit.ahead_distance);
                } else {
                    ImGui::Text(tr("Speed limit %.0f km/h"), limit.current * 3.6f);
                }
            }
        }
        if (ImGui::Button(tr("Jump to"))) trains.jump_to_train(selected->id);
        // A player's map: nothing to change on a train.
        if (!read_only_) {
            ImGui::SameLine();
            if (editing_ && ImGui::Button(tr("Stop editing"))) {
                editing_ = false;
            } else if (!editing_ && ImGui::Button(trains.dispatcher().plan(selected->id) ? tr("Edit path") : tr("Create path"))) {
                start_editing(trains, selected->id);
            }
            ImGui::SameLine();
            if (ImGui::Button(tr("Cancel path"))) {
                trains.clear_path(selected->id);
                editing_ = false;
            }
            // Not for the train driven already; the label says the player moves
            // over (testers 2026-11-22: "Drive" pressed by chance, the cab dead).
            if (selected->role != TrainView::Role::driven && ImGui::Button(tr("Move into this train")))
                message_ = trains.set_role(selected->id, TrainView::Role::driven);
            if (selected->role != TrainView::Role::driven) {
                // RTS's Cast to PLAYER / STATIC / TRAFFIC: what the train is now.
                int cast = selected->role == TrainView::Role::ai ? 2 : selected->live ? 0 : 1;
                const char* casts[] = {tr("player's: its systems working"), tr("static: everything still"), tr("traffic: goes by its path")};
                ImGui::SetNextItemWidth(260.0f);
                if (ImGui::Combo(tr("Kind##cast"), &cast, casts, 3)) {
                    if (cast == 0) message_ = trains.set_live(selected->id, true);
                    if (cast == 1) {
                        message_ = trains.set_role(selected->id, TrainView::Role::standing);
                        if (message_.empty()) message_ = trains.set_live(selected->id, false);
                    }
                    if (cast == 2) message_ = trains.set_role(selected->id, TrainView::Role::ai);
                }
            }
            // A traffic train's speed and rates (its own; the scenario's keep theirs).
            if (selected->role == TrainView::Role::ai) {
                auto now = trains.traffic_tuning(selected->id, true);
                float kmh = now.max_speed * 3.6f;
                bool changed = false;
                ImGui::SetNextItemWidth(160.0f);
                changed |= ImGui::DragFloat(tr("Top speed, km/h##traffic"), &kmh, 0.5f, 5.0f, 300.0f, "%.0f");
                ImGui::SetNextItemWidth(160.0f);
                changed |= ImGui::DragFloat(tr("Speeding up, m/s2##traffic"), &now.acceleration, 0.01f, 0.05f, 3.0f, "%.2f");
                ImGui::SetNextItemWidth(160.0f);
                changed |= ImGui::DragFloat(tr("Slowing down, m/s2##traffic"), &now.deceleration, 0.01f, 0.05f, 3.0f, "%.2f");
                changed |= ImGui::Checkbox(tr("Couples to cars standing on its way##traffic"), &now.couple);
                changed |= ImGui::Checkbox(tr("Stops at every platform##traffic"), &now.stop_at_platforms);
                if (now.stop_at_platforms) {
                    ImGui::SameLine();
                    ImGui::SetNextItemWidth(110.0f);
                    changed |= ImGui::DragFloat(tr("stands, s##traffic"), &now.platform_wait, 1.0f, 5.0f, 1800.0f, "%.0f");
                }
                if (changed) {
                    now.max_speed = kmh / 3.6f;
                    trains.set_traffic_tuning(selected->id, now);
                }
                if (ImGui::Button(tr("Defaults##traffic"))) trains.set_traffic_tuning(selected->id, {});
            }
        }
        if (editing_) {
            ImGui::TextWrapped(tr("Editing: right-click the track for start, waiting, reverse and end points; a junction to switch it "
                               "on the path; a point to remove it."));
        }
    }
    if (selected_signal_ && signals && *selected_signal_ < signals->objects().size()) {
        const auto& object = signals->objects()[*selected_signal_];
        ImGui::SeparatorText(tr("Signal"));
        const auto name = map_.signal_name ? map_.signal_name(*selected_signal_) : std::string{};
        ImGui::TextWrapped(tr("%s%sUiD %u, %zu head(s)"), name.c_str(), name.empty() ? "" : ", ", object.placement.uid, object.heads.size());
        for (const auto h : object.heads) {
            const auto& head = signals->heads()[h];
            const auto shown = simulation::reading_of(head);
            constexpr const char* mode_names[] = {"NORMAL", "SHUNT", "FAILED", "EXCL"};
            const int mode = std::clamp(static_cast<int>(head.mode), 0, 3);
            // Wrapped: the panel is narrow and the lines are long.
            ImGui::Bullet();
            ImGui::TextWrapped(tr("%s: aspect %s, draw state %.0f, enabled %.0f, block %d, route %d, mode %s%s"),
                               head.type ? head.type->name.c_str() : "?", formats::to_string(shown.aspect()), shown.draw_state,
                               head.enabled, signals->block_state(h), signals->route_set(h), mode_names[mode],
                               signals->override_of(h) ? tr(", OVERRIDE") : "");
        }
        if (ImGui::Button(tr("More..."))) signal_window_ = *selected_signal_;
    }
    ImGui::SeparatorText(tr("Show"));
    // Two columns: the labels are long in Russian.
    if (ImGui::BeginTable("##show", 2)) {
        const auto box = [](const char* label, bool& value) {
            ImGui::TableNextColumn();
            ImGui::Checkbox(label, &value);
        };
        box(tr("Signals"), map_.layers.signals);
        box(tr("Platforms"), map_.layers.platforms);
        box(tr("Sidings"), map_.layers.sidings);
        box(tr("Stations"), map_.layers.station_names);
        box(tr("Signal names"), map_.layers.signal_names);
        box(tr("Junction numbers"), map_.layers.junction_ids);
        box(tr("Every path"), show_all_paths_);
        box(tr("Electrification"), show_electrification_);
        if (network_->retarders()) box(tr("Track retarders"), map_.layers.retarders);
        ImGui::EndTable();
    }
    // The signal names' size and plates (testers 2026-12-12), kept.
    if (!name_settings_loaded_) {
        name_settings_loaded_ = true;
        if (const auto size = remembered("track_signal_name_size"))
            map_.layers.signal_name_scale = std::clamp(static_cast<float>(std::atof(size->c_str())) / 100.0f, 0.5f, 3.0f);
        if (const auto plates = remembered("track_signal_name_plates")) map_.layers.signal_name_plates = *plates == "1";
    }
    if (map_.layers.signal_names) {
        int percent = static_cast<int>(std::lround(map_.layers.signal_name_scale * 100.0f));
        ImGui::TextUnformatted(tr("Signal names' size"));
        ImGui::SetNextItemWidth(-1.0f);
        if (ImGui::SliderInt("##signal_name_size", &percent, 50, 300, "%d%%")) {
            map_.layers.signal_name_scale = static_cast<float>(percent) / 100.0f;
            remember("track_signal_name_size", std::to_string(percent));
        }
        if (ImGui::Checkbox(tr("Signal names on white plates"), &map_.layers.signal_name_plates))
            remember("track_signal_name_plates", map_.layers.signal_name_plates ? "1" : "0");
    }
    if (show_electrification_) draw_electrification_panel(trains);
    if (network_->retarders() && map_.layers.retarders) draw_retarder_panel();
    // Messages from the trains come in English; known ones are translated.
    if (!message_.empty()) {
        ImGui::Separator();
        ImGui::TextWrapped("%s", tr(message_.c_str()));
    }
    ImGui::Separator();
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextDisabled(tr("Wheel: zoom. Right drag: move. Right click: menu.\nLeft click: select. Double click a train: follow it."));
    ImGui::TextDisabled(tr("Trains: magenta driven, blue traffic (AI), olive standing.\nJunctions: orange reserved, red occupied."));
    if (network_actions_.set_radio_zone)
        ImGui::TextDisabled("%s", tr("Your radio zone (green circles and rectangles; the station radio's, blue): a right click inside one, \"Edit\", then drag it by "
                                     "any point inside to move it; a circle by its edge to change its radius; a rectangle by an end or a "
                                     "side to change its length or width, by its round handle to turn it; a new one: a right click, "
                                     "Radio zone or Station radio zone."));
    ImGui::PopTextWrapPos();
#else
    (void)trains;
    (void)signals;
#endif
}

void TrackControl::draw_electrification_panel(TrainView& trains) {
#ifdef OPENRTS_HAS_IMGUI
    auto& electro = trains.electrification();
    const auto& data = electro.data();
    using Mode = simulation::Electrification::Mode;
    ImGui::SeparatorText(tr("Electrification"));
    ImGui::PushTextWrapPos(0.0f);
    switch (electro.mode()) {
    case Mode::none:
        ImGui::TextUnformatted(tr("The route is not electrified: electric engines have no voltage."));
        break;
    case Mode::by_engine:
        ImGui::TextUnformatted(tr("No .electrotype: every electric engine gets the middle of its first WorksOnLineVoltages, as RTS."));
        break;
    case Mode::single_type: {
        const auto& t = data.types.supply_types.front();
        ImGui::Text(tr("No .electrodb: %s everywhere (%.0f V, %.0f Hz)."), t.name.c_str(), t.voltage, t.frequency);
        break;
    }
    case Mode::sections:
        break;
    }
    if (electro.mode() != Mode::sections) {
        ImGui::PopTextWrapPos();
        return;
    }
    // Legend: the supply types with their colours.
    for (const auto& t : data.types.supply_types) {
        const auto c = t.colour;
        ImGui::ColorButton(("##supply" + std::to_string(t.id)).c_str(),
                           ImVec4(((c >> 16) & 0xff) / 255.0f, ((c >> 8) & 0xff) / 255.0f, (c & 0xff) / 255.0f, 1.0f),
                           ImGuiColorEditFlags_NoTooltip, ImVec2(14, 14));
        ImGui::SameLine();
        if (t.frequency > 0.0f) {
            ImGui::Text(tr("%s: %.1f kV AC %.0f Hz, drop %.0f V/km"), t.name.c_str(), t.voltage / 1000.0f, t.frequency,
                        t.voltage_drop);
        } else {
            ImGui::Text(tr("%s: %.2f kV DC, drop %.0f V/km"), t.name.c_str(), t.voltage / 1000.0f, t.voltage_drop);
        }
    }
    ImGui::TextDisabled(tr("Grey: wire without voltage (a dead or neutral stretch)."));
    // A player's map: the sources as they are, not switched.
    ImGui::BeginDisabled(read_only_);
    ImGui::Checkbox(tr("A section with several sources feeds what the engine works on"), &electro.automatic_sources);
    ImGui::SameLine();
    ImGui::TextDisabled(tr("(RTS in an activity)"));
    // Sections fed from more than one source: the dispatcher's switch.
    const auto& sections = data.database.sections;
    for (std::size_t i = 0; i < sections.size(); ++i) {
        const auto& section = sections[i];
        if (section.sources.size() < 2) continue;
        const auto describe = [&](const int k) -> std::string {
            if (k < 0) return tr("by the sources' Active flags");
            const auto& source = section.sources[static_cast<std::size_t>(k)];
            const auto* sub = electro.substation(source.substation);
            std::string text = sub ? sub->name : "#" + std::to_string(source.substation);
            if (sub) {
                char buffer[64];
                std::snprintf(buffer, sizeof buffer, " (%.1f kV)", sub->voltage / 1000.0f);
                text += buffer;
            }
            return text;
        };
        const int current = electro.current_source(i);
        ImGui::TextUnformatted(section.name.c_str());
        ImGui::SetNextItemWidth(-1.0f);
        if (ImGui::BeginCombo(("##source" + std::to_string(i)).c_str(), describe(current).c_str())) {
            for (int k = -1; k < static_cast<int>(section.sources.size()); ++k) {
                if (!ImGui::Selectable(describe(k).c_str(), k == current)) continue;
                // The console's: the server's, for everyone (it tells it back).
                // Alone: the pieces of track a route switched take the
                // section's source again, as the server does (2026-12-21).
                if (network_actions_.set_section_source) {
                    network_actions_.set_section_source(section.id, k);
                } else {
                    electro.set_current_source(i, k);
                    (void)electro.pieces_to_section(i);
                }
            }
            ImGui::EndCombo();
        }
    }
    ImGui::EndDisabled();
    // The console: the substations switched by the server (RTS's console
    // "Электроснабжение"); more in the server window and its console
    // (power, substation, section).
    if (network_actions_.set_substation) {
        ImGui::SeparatorText(tr("Substations"));
        for (const auto& sub : data.types.substations) {
            bool on = !electro.substation_off(sub.id);
            if (ImGui::Checkbox((sub.name + "##substation" + std::to_string(sub.id)).c_str(), &on)) network_actions_.set_substation(sub.id, !on);
        }
    }
    // The substations' load (RTS 0x5B6030: the power the trains drew
    // through each phase over the last 2 s), against the substation's Power.
    auto loads = electro.substation_loads();
    // The console has no trains of its own: what the players' draw, as the
    // server relays it.
    if (network_actions_.power_loads) {
        loads.clear();
        for (const auto& [key, w] : network_actions_.power_loads())
            loads.push_back({.substation = static_cast<std::uint32_t>(key >> 32), .phase = static_cast<std::uint32_t>(key & 0xFFFFFFFFu), .power = w});
    }
    if (!loads.empty()) {
        ImGui::SeparatorText(tr("Substation load"));
        for (const auto& load : loads) {
            const auto* sub = electro.substation(load.substation);
            const std::string name = sub ? sub->name : "#" + std::to_string(load.substation);
            if (sub && sub->power > 0.0f) {
                // Power is written in MW (the server reads it x 1000 as kW).
                ImGui::Text(tr("%s, phase %u: %.2f MW of %.1f MW"), name.c_str(), load.phase, load.power / 1e6f, sub->power);
                ImGui::ProgressBar(std::clamp(load.power / (sub->power * 1e6f), 0.0f, 1.0f), ImVec2(-1.0f, 0.0f));
            } else {
                ImGui::Text(tr("%s, phase %u: %.2f MW"), name.c_str(), load.phase, load.power / 1e6f);
            }
        }
    }
    ImGui::PopTextWrapPos();
#else
    (void)trains;
#endif
}

// ---- a route set on the map, as the server's (console_route) ----

// The end a train's arrow is at on the map (2026-12-20, the event of
// 2026-12-19: the consoles' arrows pointed against the way trains went).
// Moving: the end it goes towards, by its speed here (along its car list; a
// train of another player's as his motions come), not the server's last
// position. Standing: `standing_rear_first`, the end its driver's active
// cab faces, or the server's head and way.
bool TrackControl::map_rear_first(const simulation::Train& train, const bool standing_rear_first) {
    const double speed = train.speed();
    if (std::abs(speed) > 0.1) return speed < 0.0;
    return standing_rear_first;
}

void TrackControl::start_routing(const std::uint64_t train, const bool edit) {
    routing_ = {};
    routing_.active = true;
    routing_.train = train;
    selected_ = train;
    // From the end its arrow is at (2026-12-20: always from its first car's
    // end, the dispatchers turned it by hand for every train run from its
    // last car's end).
    for (const auto& t : map_.trains)
        if (t.id == train) routing_.ask.rear_first = t.rear_first;
    if (edit) send_routing(net::ConsoleRouteAsk::Kind::fetch);
}

// A route without a train from a signal (2026-12-03): its first placed
// head with a name (on a mast with the other way's marker, the named
// signal's way, 2026-12-13), else its first placed head, facing the way it
// protects.
void TrackControl::start_free_routing(simulation::SignalSystem& signals, const std::uint32_t object, const bool shunting, const bool invitation) {
    if (object >= signals.objects().size()) return;
    std::optional<std::uint32_t> from;
    std::string name;
    for (const auto h : signals.objects()[object].heads) {
        if (!signals.heads()[h].placed) continue;
        auto own = map_.signal_head_name ? map_.signal_head_name(h) : std::string();
        if (!from || (name.empty() && !own.empty())) {
            from = h;
            name = std::move(own);
        }
        if (!name.empty()) break;
    }
    if (!from) return;
    const auto& head = signals.heads()[*from];
    routing_ = {};
    routing_.active = true;
    routing_.free = true;
    if (name.empty() && map_.signal_name) name = map_.signal_name(object);
    routing_.from_name = name.empty() ? trf("signal %u", head.track_item) : name;
    routing_.ask.from = net::ConsoleRouteStart{head.node, head.offset, head.forward};
    routing_.ask.shunting = shunting;
    routing_.ask.invitation = invitation && !shunting;
}

void TrackControl::send_routing(const net::ConsoleRouteAsk::Kind kind) {
    if (!network_actions_.console_route) return;
    auto ask = routing_.ask;
    ask.kind = kind;
    network_actions_.console_route(routing_.free ? 0 : routing_.train, ask);
    routing_.dirty = false;
#ifdef OPENRTS_HAS_IMGUI
    routing_.asked_at = ImGui::GetTime();
#endif
}

void TrackControl::poll_routing() {
#ifdef OPENRTS_HAS_IMGUI
    if (network_actions_.console_route_answer) {
        while (auto answer = network_actions_.console_route_answer()) {
            if (!routing_.active) {
                if (answer->kind == net::ConsoleRouteAsk::Kind::set) message_ = net::to_utf8(answer->message);
                continue;
            }
            if (answer->kind == net::ConsoleRouteAsk::Kind::set) {
                message_ = net::to_utf8(answer->message);
                if (answer->ok) routing_.active = false;
                continue;
            }
            if (answer->kind == net::ConsoleRouteAsk::Kind::fetch && answer->request) {
                routing_.ask = *answer->request;
                routing_.ask.kind = net::ConsoleRouteAsk::Kind::preview;
            }
            routing_.preview = std::move(*answer);
        }
    }
    if (!routing_.active) return;
    // The way asked again when the request changed, and once a second (the
    // trains move, junctions are taken).
    if (routing_.ask.end && (routing_.dirty || ImGui::GetTime() - routing_.asked_at > 1.0)) send_routing(net::ConsoleRouteAsk::Kind::preview);
    if (focused_ && !ImGui::GetIO().WantTextInput && ImGui::IsKeyPressed(ImGuiKey_Escape, false)) routing_.active = false;
#endif
}

void TrackControl::routing_banner() {
#ifdef OPENRTS_HAS_IMGUI
    auto& r = routing_;
    const auto names = network_actions_.train_names && !r.free ? network_actions_.train_names(r.train) : std::pair<std::string, std::string>{};
    ImGui::TextColored(ImVec4(1.0f, 0.65f, 0.1f, 1.0f), "%s",
                       (r.free ? trf("Setting a route from signal %s (no train: the first train onto it takes it)", r.from_name.c_str())
                               : trf("Setting a route for train %s", names.first.c_str()))
                           .c_str());
    ImGui::TextWrapped("%s", tr("Right-click the track: the end, then points to pass; a junction: the branch to take; anywhere: confirm."));
    ImGui::TextWrapped("%s", trf("End: %s, points to pass: %zu, junctions chosen: %zu, from: %s", r.ask.end ? tr("set") : tr("none"), r.ask.via.size(),
                                 r.ask.branches.size(), r.free ? r.from_name.c_str() : r.ask.rear_first ? tr("the rear") : tr("the head"))
                                 .c_str());
    const bool ok = r.preview && r.preview->ok && r.ask.end;
    // The plate (a dispatcher, 2026-12-12): a hostile route or the track
    // occupied, big and red above the server's words.
    if (r.ask.end && r.preview && r.preview->block != 0) {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.72f, 0.08f, 0.08f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.72f, 0.08f, 0.08f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.72f, 0.08f, 0.08f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 1.0f, 1.0f, 1.0f));
        ImGui::Button(r.preview->block == 1 ? tr("HOSTILE ROUTE") : tr("TRACK OCCUPIED"),
                      ImVec2(-FLT_MIN, ImGui::GetFrameHeight() * 1.6f));
        ImGui::PopStyleColor(4);
    }
    if (ok) {
        double length = 0.0;
        for (const auto& s : r.preview->spans) length += s.forward ? s.to - s.from : s.from - s.to;
        ImGui::TextUnformatted(trf("The way: %.0f m, %u junctions", length, r.preview->junctions).c_str());
        // What would stop it being set now (a junction on another route,
        // a route coming the other way): the server says it with the way.
        if (!r.preview->message.empty()) ImGui::TextColored(ImVec4(1.0f, 0.65f, 0.1f, 1.0f), "%s", net::to_utf8(r.preview->message).c_str());
    } else if (r.ask.end && r.preview) {
        ImGui::TextColored(ImVec4(1.0f, 0.35f, 0.3f, 1.0f), "%s", net::to_utf8(r.preview->message).c_str());
    }
    // Its kind first: the way shown is the kind's (2026-12-03: a train
    // route is refused onto an occupied track, a shunting order or a
    // reception by the invitation signal stops 5 m short of the cars).
    const auto kind = [&](const char* label, const bool shunting, const bool invitation) {
        if (ImGui::RadioButton(label, r.ask.shunting == shunting && r.ask.invitation == invitation)) {
            r.ask.shunting = shunting;
            r.ask.invitation = invitation;
            r.dirty = true;
        }
    };
    kind(tr("Train order"), false, false);
    ImGui::SameLine();
    kind(tr("Shunting order"), true, false);
    ImGui::SameLine();
    kind(tr("By the invitation signal"), false, true);
    if (!r.free) {
        if (ImGui::Button(tr("Turn the direction"))) {
            r.ask.rear_first = !r.ask.rear_first;
            r.dirty = true;
        }
        ImGui::SameLine();
    }
    ImGui::BeginDisabled(!ok);
    if (ImGui::Button(r.ask.shunting ? tr("Set the shunting order") : r.ask.invitation ? tr("Set the reception by the invitation signal")
                                                                                    : tr("Set the train order")))
        send_routing(net::ConsoleRouteAsk::Kind::set);
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button(tr("Cancel"))) r.active = false;
    if (!message_.empty()) ImGui::TextWrapped("%s", message_.c_str());
    ImGui::Separator();
#endif
}

// The points to pass as the server's way passes them (marked in any order).
std::vector<std::size_t> TrackControl::routing_numbers() const {
    simulation::RouteLeg leg;
    if (routing_.preview && routing_.preview->ok)
        for (const auto& s : routing_.preview->spans) leg.spans.push_back({.node = s.node, .forward = s.forward, .from = s.from, .to = s.to, .start = leg.length()});
    std::vector<simulation::TrackLocation> places;
    for (const auto& v : routing_.ask.via) places.push_back({v.node, v.offset});
    return simulation::passing_numbers(leg, places);
}

void TrackControl::routing_menu() {
#ifdef OPENRTS_HAS_IMGUI
    auto& r = routing_;
    const auto spot = [](const simulation::TrackLocation& at) { return net::ConsoleRouteSpot{at.node, at.offset}; };
    if (menu_.kind == PickKind::track) {
        if (!r.ask.end) {
            if (ImGui::MenuItem(tr("The route's end here"))) {
                r.ask.end = spot(menu_.location);
                r.dirty = true;
            }
        } else {
            if (ImGui::MenuItem(tr("A point to pass here"))) {
                r.ask.via.push_back(spot(menu_.location));
                r.dirty = true;
            }
            if (ImGui::MenuItem(tr("Move the end here"))) {
                r.ask.end = spot(menu_.location);
                r.dirty = true;
            }
        }
    } else if (menu_.kind == PickKind::junction) {
        const auto node = menu_.junction;
        const auto* info = network_->node(node);
        const auto chosen = std::find_if(r.ask.branches.begin(), r.ask.branches.end(), [&](const auto& b) { return b.first == node; });
        for (std::uint32_t b = 0; info && b < info->branch_count(); ++b) {
            if (ImGui::MenuItem(trf("Take branch %u", b).c_str(), nullptr, chosen != r.ask.branches.end() && chosen->second == b)) {
                if (chosen != r.ask.branches.end()) chosen->second = b;
                else r.ask.branches.emplace_back(node, b);
                r.dirty = true;
            }
        }
        if (chosen != r.ask.branches.end() && ImGui::MenuItem(tr("Any branch (the shortest way)"))) {
            r.ask.branches.erase(chosen);
            r.dirty = true;
        }
    }
    ImGui::Separator();
    if (!r.ask.via.empty() && ImGui::MenuItem(trf("Remove the point to pass %zu", routing_numbers().back()).c_str())) {
        r.ask.via.pop_back();
        r.dirty = true;
    }
    if (!r.free && ImGui::MenuItem(tr("Turn the direction"))) {
        r.ask.rear_first = !r.ask.rear_first;
        r.dirty = true;
    }
    // Its kind (the way shown is the kind's), then confirm.
    const auto kind = [&](const char* label, const bool shunting, const bool invitation) {
        if (ImGui::MenuItem(label, nullptr, r.ask.shunting == shunting && r.ask.invitation == invitation)) {
            r.ask.shunting = shunting;
            r.ask.invitation = invitation;
            r.dirty = true;
        }
    };
    kind(tr("Train order"), false, false);
    kind(tr("Shunting order"), true, false);
    kind(tr("By the invitation signal"), false, true);
    const bool ok = r.preview && r.preview->ok && r.ask.end;
    if (ImGui::MenuItem(r.ask.shunting ? tr("Set the shunting order") : r.ask.invitation ? tr("Set the reception by the invitation signal")
                                                                                       : tr("Set the train order"),
                        nullptr, false, ok))
        send_routing(net::ConsoleRouteAsk::Kind::set);
    if (ImGui::MenuItem(tr("Cancel setting the route"))) r.active = false;
#endif
}

void TrackControl::draw_routing(ImDrawList* draw) {
#ifdef OPENRTS_HAS_IMGUI
    // Where the way starts and which way it goes.
    const auto& r = routing_;
    if (!r.preview || !r.preview->ok || r.preview->spans.empty()) return;
    const auto& first = r.preview->spans.front();
    const double run = first.forward ? first.to - first.from : first.from - first.to;
    const double ahead = (std::min)(12.0, std::abs(run));
    const auto from = network_->point(first.node, first.from);
    const auto to = network_->point(first.node, first.forward ? first.from + ahead : first.from - ahead);
    if (from && to && ahead > 1.0)
        trackmap::draw_direction_arrow(draw, map_.screen(*to), map_.screen(*from), IM_COL32(0, 110, 255, 255), IM_COL32(255, 255, 255, 255), 20.0f);
#else
    (void)draw;
#endif
}

} // namespace openrts::viewer
#endif
