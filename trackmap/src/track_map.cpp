#include <openrts/trackmap/track_map.hpp>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <map>

#include <openrts/ui/fonts.hpp>
#include <openrts/ui/text.hpp>

namespace openrts::trackmap {
namespace {

using ui::tr;

constexpr double tile = 2048.0;

// A name's key on the map from its kind and its thing's number: the same
// each frame, so the layout keeps its place (label_layout.hpp).
enum : std::uint64_t { key_train = 1, key_station, key_place, key_head, key_signal, key_owner };

[[nodiscard]] std::uint64_t label_key(const std::uint64_t kind, const std::uint64_t thing) {
    std::uint64_t x = thing + kind * 0x9E3779B97F4A7C15ull;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
    return x ^ (x >> 31);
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

// A name folded for comparing as RTS's lstrcmpiW does here: ASCII and
// Cyrillic letters in lower case (UTF-8 in, UTF-8 out).
[[nodiscard]] std::string fold_name(const std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size();) {
        const auto c = static_cast<unsigned char>(text[i]);
        if (c < 0x80) {
            out.push_back(static_cast<char>(std::tolower(c)));
            ++i;
            continue;
        }
        if ((c & 0xE0) == 0xC0 && i + 1 < text.size()) {
            unsigned code = ((c & 0x1Fu) << 6) | (static_cast<unsigned char>(text[i + 1]) & 0x3Fu);
            if (code >= 0x410 && code <= 0x42F) code += 0x20; // А-Я
            else if (code == 0x401) code = 0x451;               // Ё
            out.push_back(static_cast<char>(0xC0 | (code >> 6)));
            out.push_back(static_cast<char>(0x80 | (code & 0x3Fu)));
            i += 2;
            continue;
        }
        out.push_back(text[i]);
        ++i;
    }
    return out;
}

[[nodiscard]] simulation::TrackPoint place_of(const formats::RoutePosition& p) {
    return {.tile_x = p.tile_x, .tile_z = p.tile_z, .x = p.x, .y = p.y, .z = p.z};
}

} // namespace

ImU32 signal_aspect_colour(const int aspect, const bool dark) {
    if (dark || aspect < 0 || aspect > 7) return IM_COL32(110, 110, 110, 255);
    if (aspect <= 1) return IM_COL32(230, 30, 20, 255);
    if (aspect == 2) return IM_COL32(240, 240, 240, 255);
    if (aspect <= 5) return IM_COL32(245, 205, 30, 255);
    return IM_COL32(30, 200, 70, 255);
}

void draw_direction_arrow(ImDrawList* draw, const ImVec2 front, const ImVec2 rear, const ImU32 fill, const ImU32 outline, const float size) {
    float dx = front.x - rear.x, dy = front.y - rear.y;
    const float span = std::sqrt(dx * dx + dy * dy);
    if (span < 1e-4f) return;
    dx /= span;
    dy /= span;
    const ImVec2 base(front.x + dx * 2.0f, front.y + dy * 2.0f);
    const ImVec2 tip(base.x + dx * size, base.y + dy * size);
    const float half = size * 0.6f;
    const ImVec2 wing_a(base.x - dy * half, base.y + dx * half);
    const ImVec2 wing_b(base.x + dy * half, base.y - dx * half);
    draw->AddTriangleFilled(tip, wing_a, wing_b, fill);
    draw->AddTriangle(tip, wing_a, wing_b, outline, 1.5f);
}

TrackMap::TrackMap(const simulation::TrackNetwork& network, const formats::RoutePosition origin) : network_(&network), origin_(origin) {
    build_lines();
    build_places();
}

void TrackMap::centre(const double x, const double z) noexcept {
    centre_x_ = x;
    centre_z_ = z;
}

void TrackMap::centre_on(const simulation::TrackPoint& point, const double min_scale) {
    centre_x_ = world_x(point);
    centre_z_ = world_z(point);
    scale_ = (std::max)(scale_, min_scale);
}

double TrackMap::world_x(const simulation::TrackPoint& point) const {
    return (point.tile_x - origin_.tile_x) * tile + point.x - origin_.x;
}

double TrackMap::world_z(const simulation::TrackPoint& point) const {
    return (point.tile_z - origin_.tile_z) * tile + point.z - origin_.z;
}

ImVec2 TrackMap::screen(const double x, const double z) const {
    const double cx = canvas_x_ + canvas_w_ * 0.5, cy = canvas_y_ + canvas_h_ * 0.5;
    const double u = (x - centre_x_) * scale_, v = -(z - centre_z_) * scale_;
    double turn_u = u, turn_v = v;
    switch (rotation & 3) {
    case 1: turn_u = -v; turn_v = u; break;
    case 2: turn_u = -u; turn_v = -v; break;
    case 3: turn_u = v; turn_v = -u; break;
    default: break;
    }
    return {static_cast<float>(cx + turn_u), static_cast<float>(cy + turn_v)};
}

std::pair<double, double> TrackMap::unproject(const ImVec2 mouse) const {
    const double cx = canvas_x_ + canvas_w_ * 0.5, cy = canvas_y_ + canvas_h_ * 0.5;
    const double turn_u = mouse.x - cx, turn_v = mouse.y - cy;
    double u = turn_u, v = turn_v;
    switch (rotation & 3) {
    case 1: u = turn_v; v = -turn_u; break;
    case 2: u = -turn_u; v = -turn_v; break;
    case 3: u = -turn_v; v = turn_u; break;
    default: break;
    }
    return {centre_x_ + u / scale_, centre_z_ - v / scale_};
}

ImVec2 TrackMap::screen(const simulation::TrackPoint& point) const {
    return screen(world_x(point), world_z(point));
}

std::vector<simulation::TrackPoint> TrackMap::along(const std::uint32_t node, const double from, const double to) const {
    std::vector<simulation::TrackPoint> out;
    const double length = std::abs(to - from);
    const int steps = (std::max)(1, static_cast<int>(length / 10.0));
    for (int i = 0; i <= steps; ++i) {
        if (const auto p = network_->point(node, from + (to - from) * i / steps)) out.push_back(*p);
    }
    return out;
}

void TrackMap::fit(const std::vector<simulation::TrackPoint>& points, const double max_scale) {
    if (points.empty()) return;
    double min_x = 1e300, max_x = -1e300, min_z = 1e300, max_z = -1e300;
    bool inside = true;
    constexpr float margin = 90.0f; // room for names by the points
    for (const auto& p : points) {
        const double x = world_x(p), z = world_z(p);
        min_x = (std::min)(min_x, x);
        max_x = (std::max)(max_x, x);
        min_z = (std::min)(min_z, z);
        max_z = (std::max)(max_z, z);
        const auto s = screen(x, z);
        inside = inside && s.x >= canvas_x_ + margin && s.x <= canvas_x_ + canvas_w_ - margin && s.y >= canvas_y_ + margin &&
                 s.y <= canvas_y_ + canvas_h_ - margin;
    }
    if (inside) return;
    centre_x_ = (min_x + max_x) * 0.5;
    centre_z_ = (min_z + max_z) * 0.5;
    const double w = (std::max)(1.0, static_cast<double>(canvas_w_) - 2.0 * margin);
    const double h = (std::max)(1.0, static_cast<double>(canvas_h_) - 2.0 * margin);
    const bool quarter = (rotation & 1) != 0;
    const double needed = (std::min)((quarter ? h : w) / (std::max)(max_x - min_x, 1.0),
                                     (quarter ? w : h) / (std::max)(max_z - min_z, 1.0));
    scale_ = std::clamp((std::min)(needed, (std::max)(scale_, max_scale)), 0.002, 20.0);
}

std::vector<std::string> TrackMap::station_names() const {
    std::vector<std::string> names;
    names.reserve(stations_.size());
    for (const auto& station : stations_) names.push_back(station.name);
    return names;
}

bool TrackMap::focus_station(const std::string& name, const double max_scale) {
    const auto key = fold_name(name);
    const auto found = std::find_if(stations_.begin(), stations_.end(),
                                    [&](const Station& station) { return fold_name(station.name) == key; });
    if (found == stations_.end()) return false;
    centre_x_ = found->x;
    centre_z_ = found->z;
    if (found->points.empty()) return true;
    double min_x = 1e300, max_x = -1e300, min_z = 1e300, max_z = -1e300;
    for (const auto& point : found->points) {
        const double x = world_x(point), z = world_z(point);
        min_x = (std::min)(min_x, x);
        max_x = (std::max)(max_x, x);
        min_z = (std::min)(min_z, z);
        max_z = (std::max)(max_z, z);
    }
    constexpr float margin = 60.0f; // room for the station's name
    const double w = (std::max)(1.0, static_cast<double>(canvas_w_) - 2.0 * margin);
    const double h = (std::max)(1.0, static_cast<double>(canvas_h_) - 2.0 * margin);
    const bool quarter = (rotation & 1) != 0;
    const double needed = (std::min)((quarter ? h : w) / (std::max)(max_x - min_x, 1.0),
                                     (quarter ? w : h) / (std::max)(max_z - min_z, 1.0));
    scale_ = std::clamp((std::min)(needed, max_scale), 0.002, 20.0);
    return true;
}

std::vector<simulation::TrackPoint> TrackMap::along(const simulation::RouteLeg& leg, double from, double to) const {
    std::vector<simulation::TrackPoint> out;
    for (const auto& span : leg.spans) {
        const double a = (std::max)(from, span.start);
        const double b = (std::min)(to, span.start + span.length());
        if (b <= a) continue;
        const double o1 = span.forward ? span.from + (a - span.start) : span.from - (a - span.start);
        const double o2 = span.forward ? span.from + (b - span.start) : span.from - (b - span.start);
        auto piece = along(span.node, o1, o2);
        out.insert(out.end(), piece.begin(), piece.end());
    }
    return out;
}

void TrackMap::build_lines() {
    lines_.clear();
    for (std::uint32_t n = 1; n < network_->node_count(); ++n) {
        const auto* node = network_->node(n);
        if (!node || node->kind != formats::TrackNodeKind::vector || node->sections.empty()) continue;
        Line line{.node = n};
        const double step = 10.0;
        for (double offset = 0.0;; offset += step) {
            const double at = (std::min)(offset, node->length);
            if (const auto point = network_->point(n, at)) {
                line.x.push_back(world_x(*point));
                line.z.push_back(world_z(*point));
                line.offset.push_back(at);
            }
            if (at >= node->length) break;
        }
        if (line.x.empty()) continue;
        line.min_x = *std::min_element(line.x.begin(), line.x.end());
        line.max_x = *std::max_element(line.x.begin(), line.x.end());
        line.min_z = *std::min_element(line.z.begin(), line.z.end());
        line.max_z = *std::max_element(line.z.begin(), line.z.end());
        lines_.push_back(std::move(line));
    }
}

void TrackMap::build_places() {
    // Stations: their platform items grouped by station name, at the mean of
    // the items' positions (0x555624 keeps a running mean and a count).
    {
        std::map<std::string, std::size_t> by_name;
        for (const auto& item : network_->database().items) {
            if (item.kind != formats::TrackItemKind::platform || item.station.empty() || !item.has_position) continue;
            const simulation::TrackPoint at{.tile_x = item.tile_x, .tile_z = item.tile_z, .x = item.x, .y = item.y, .z = item.z};
            const auto key = fold_name(item.station);
            auto [it, added] = by_name.emplace(key, stations_.size());
            if (added) stations_.push_back({.name = item.station});
            auto& station = stations_[it->second];
            ++station.items;
            station.x += (world_x(at) - station.x) / station.items;
            station.z += (world_z(at) - station.z) / station.items;
            station.points.push_back(at);
        }
    }
    // Every TDB item's place on the network.
    std::map<std::uint32_t, std::pair<std::uint32_t, double>> where;
    for (std::uint32_t n = 1; n < network_->node_count(); ++n) {
        const auto* node = network_->node(n);
        if (!node || node->kind != formats::TrackNodeKind::vector) continue;
        for (const auto& entry : node->items) where[entry.item] = {n, entry.offset};
    }
    const auto& items = network_->database().items;
    for (const auto& [id, place] : where) {
        if (id >= items.size()) continue;
        const auto& item = items[id];
        const bool platform = item.kind == formats::TrackItemKind::platform;
        if (!platform && item.kind != formats::TrackItemKind::siding) continue;
        const auto other = where.find(item.linked);
        if (other != where.end() && item.linked < id) continue; // each pair once
        Place result{.platform = platform, .name = item.name};
        if (platform && !item.station.empty() && item.station != item.name) result.name = item.station + " (" + item.name + ")";
        const auto add = [&](const std::uint32_t node, const double offset) {
            if (const auto p = network_->point(node, offset)) {
                result.x.push_back(world_x(*p));
                result.z.push_back(world_z(*p));
            }
        };
        if (other != where.end() && other->second.first == place.first) {
            const double a = place.second, b = other->second.second;
            const int steps = (std::max)(1, static_cast<int>(std::abs(b - a) / 10.0));
            for (int k = 0; k <= steps; ++k) add(place.first, a + (b - a) * k / steps);
            result.length = std::abs(b - a);
        } else {
            add(place.first, place.second);
            if (other != where.end()) add(other->second.first, other->second.second);
            // Ends on two nodes: the straight distance between them.
            if (result.x.size() == 2) result.length = std::hypot(result.x[1] - result.x[0], result.z[1] - result.z[0]);
        }
        if (!result.x.empty()) places_.push_back(std::move(result));
    }
}

void TrackMap::hover_tooltip(const ImVec2 mouse, const simulation::SignalSystem* signals) const {
    // A track retarder's point within 8 px.
    if (const auto i = retarder_at(mouse, 8.0)) {
        const auto& retarders = *network_->retarders();
        const auto& p = retarders.points()[*i];
        const auto* r = retarders.retarder(p.retarder);
        ImGui::BeginTooltip();
        ImGui::Text(tr("Track retarder %u \"%s\", point %u"), p.retarder, r ? r->name.c_str() : "", p.index);
        if (r) {
            ImGui::Text(tr("setting %.0f %%: %.1f kN (from %.0f to %.0f kN)"), p.setting, p.force / 1000.0f, r->min_force / 1000.0f,
                        r->max_force / 1000.0f);
        }
        if (!p.placed) {
            ImGui::TextDisabled("%s", tr("not on the track (none within 5 m): it brakes nothing"));
        } else if (p.decline > 0.0f) {
            ImGui::TextDisabled(tr("the whole force within %.1f m of it, beyond %.1f kN less a metre"), p.radius, p.decline / 1000.0f);
        } else {
            ImGui::TextDisabled(tr("the whole force within %.1f m of it, none beyond"), p.radius);
        }
        if (retarders_editable) ImGui::TextDisabled("%s", tr("drag it up or down to set it"));
        ImGui::EndTooltip();
        return;
    }
    // A signal within 8 px.
    if (signals && layers.signals && scale_ > 0.15) {
        const auto& objects = signals->objects();
        const auto& heads = signals->heads();
        std::optional<std::uint32_t> nearest;
        double best = 8.0;
        for (std::uint32_t i = 0; i < objects.size(); ++i) {
            const auto p = screen(place_of(objects[i].placement.position));
            const double d = std::hypot(p.x - mouse.x, p.y - mouse.y);
            if (d < best) {
                best = d;
                nearest = i;
            }
        }
        if (nearest) {
            const auto name = signal_name ? signal_name(*nearest) : std::string();
            ImGui::BeginTooltip();
            if (name.empty()) {
                ImGui::Text(tr("Signal %u (no name)"), *nearest);
            } else {
                ImGui::Text(tr("Signal %s"), name.c_str());
            }
            // Its heads (a signal is drawn by one or more: each its sigcfg
            // type and its own lamps): the aspect, what is lit (the draw
            // state's name, "dark" none) and the speed.
            ImGui::TextDisabled(tr("%zu heads: type, aspect, lit, speed"), objects[*nearest].heads.size());
            for (const auto h : objects[*nearest].heads) {
                const auto& head = heads[h];
                const auto aspect = static_cast<formats::SignalAspect>(std::clamp(static_cast<int>(head.state), 0, 9));
                std::string lit = tr("dark");
                if (head.type && head.draw_state >= 0.0f) {
                    for (const auto& state : head.type->draw_states) {
                        if (state.index == static_cast<std::uint32_t>(head.draw_state)) lit = '"' + state.name + '"';
                    }
                }
                if (head.speed >= 0.0f) {
                    ImGui::TextDisabled(tr("%s: %s, %s, %.0f km/h"), head.type ? head.type->name.c_str() : "?", formats::to_string(aspect), lit.c_str(),
                                        head.speed * 3.6);
                } else {
                    ImGui::TextDisabled(tr("%s: %s, %s"), head.type ? head.type->name.c_str() : "?", formats::to_string(aspect), lit.c_str());
                }
            }
            if (signal_notes) {
                for (const auto& note : signal_notes(*nearest)) ImGui::TextUnformatted(note.c_str());
            }
            ImGui::EndTooltip();
            return;
        }
    }
    // A platform or a siding within 6 px of its line.
    if ((layers.platforms || layers.sidings) && scale_ > 0.05) {
        const Place* nearest = nullptr;
        double best = 6.0;
        for (const auto& place : places_) {
            if (place.platform ? !layers.platforms : !layers.sidings) continue;
            for (std::size_t k = 0; k < place.x.size(); ++k) {
                double d = 0.0;
                if (k + 1 < place.x.size()) {
                    double t = 0.0;
                    const auto a = screen(place.x[k], place.z[k]), b = screen(place.x[k + 1], place.z[k + 1]);
                    d = segment_distance(mouse.x, mouse.y, a.x, a.y, b.x, b.y, t);
                } else if (place.x.size() == 1) {
                    const auto a = screen(place.x[k], place.z[k]);
                    d = std::hypot(a.x - mouse.x, a.y - mouse.y);
                } else {
                    continue;
                }
                if (d < best) {
                    best = d;
                    nearest = &place;
                }
            }
        }
        if (nearest) {
            ImGui::BeginTooltip();
            ImGui::Text("%s", nearest->name.empty() ? tr("(no name)") : nearest->name.c_str());
            if (nearest->length > 0.0) {
                ImGui::TextDisabled(nearest->platform ? tr("platform, %.0f m") : tr("siding, %.0f m"), nearest->length);
            } else {
                ImGui::TextDisabled("%s", nearest->platform ? tr("platform") : tr("siding"));
            }
            ImGui::EndTooltip();
        }
    }
}

Pick TrackMap::pick(const ImVec2 mouse, const simulation::SignalSystem* signals) const {
    Pick result;
    const auto [world_x_at, world_z_at] = unproject(mouse);
    result.x = world_x_at;
    result.z = world_z_at;
    double best = 9.0;
    double t = 0.0;
    const auto consider = [&](const double d, const Pick& candidate) {
        if (d < best) {
            best = d;
            const double x = result.x, z = result.z;
            result = candidate;
            result.x = x;
            result.z = z;
        }
    };
    // Trains: their cars.
    for (const auto& train : trains) {
        for (const auto& [front, rear] : train.cars) {
            const auto a = screen(front), b = screen(rear);
            consider(segment_distance(mouse.x, mouse.y, a.x, a.y, b.x, b.y, t) - 1.0, Pick{.kind = PickKind::train, .train = train.id});
        }
    }
    // Junctions.
    for (std::uint32_t n = 1; n < network_->node_count(); ++n) {
        const auto* node = network_->node(n);
        if (!node || node->kind != formats::TrackNodeKind::junction) continue;
        const auto where = network_->node_position(n);
        if (!where) continue;
        const auto p = screen(*where);
        consider(std::hypot(p.x - mouse.x, p.y - mouse.y), Pick{.kind = PickKind::junction, .junction = n});
    }
    // Signals.
    if (signals && layers.signals) {
        const auto& objects = signals->objects();
        for (std::uint32_t i = 0; i < objects.size(); ++i) {
            const auto p = screen(place_of(objects[i].placement.position));
            consider(std::hypot(p.x - mouse.x, p.y - mouse.y) + 1.0, Pick{.kind = PickKind::signal, .signal = i});
        }
    }
    // Track retarders' points, before the junctions and signals near them.
    // (A train over one: the train, unless the cursor is right on its mark.)
    if (const auto i = retarder_at(mouse, 9.0)) {
        const auto& p = network_->retarders()->points()[*i];
        const auto track = p.placed ? network_->point(p.node, p.offset) : std::nullopt;
        const auto s = screen(track ? *track : p.at);
        consider(std::hypot(s.x - mouse.x, s.y - mouse.y) - 3.0, Pick{.kind = PickKind::retarder, .retarder = p.retarder, .retarder_point = p.index});
    }
    if (result.kind != PickKind::none) return result;
    if (const auto track = nearest_track(mouse, 12.0)) {
        result.kind = PickKind::track;
        result.location = *track;
    }
    return result;
}

std::optional<simulation::TrackLocation> TrackMap::nearest_track(const ImVec2 mouse, const double reach) const {
    std::optional<simulation::TrackLocation> result;
    double best = reach;
    double t = 0.0;
    for (const auto& line : lines_) {
        for (std::size_t i = 0; i + 1 < line.x.size(); ++i) {
            const auto a = screen(line.x[i], line.z[i]), b = screen(line.x[i + 1], line.z[i + 1]);
            const double d = segment_distance(mouse.x, mouse.y, a.x, a.y, b.x, b.y, t);
            if (d >= best) continue;
            best = d;
            result = simulation::TrackLocation{line.node, line.offset[i] + (line.offset[i + 1] - line.offset[i]) * t, true};
        }
    }
    return result;
}

std::optional<std::size_t> TrackMap::retarder_at(const ImVec2 mouse, const double reach) const {
    const auto* retarders = network_->retarders();
    if (!retarders || !layers.retarders || scale_ < 0.05) return std::nullopt;
    std::optional<std::size_t> found;
    double best = reach;
    const auto& points = retarders->points();
    for (std::size_t i = 0; i < points.size(); ++i) {
        const auto& p = points[i];
        const auto track = p.placed ? network_->point(p.node, p.offset) : std::nullopt;
        const auto s = screen(track ? *track : p.at);
        const double d = std::hypot(s.x - mouse.x, s.y - mouse.y);
        if (d < best) {
            best = d;
            found = i;
        }
    }
    return found;
}

// Track retarders' points: a mark across the track in violet, the deeper
// the harder it brakes, with a gauge of its setting beside it; zoomed in,
// the stretch it brakes with its whole force and the setting in figures.
// A point off the track: a hollow grey mark where the file puts it.
void TrackMap::draw_retarders(ImDrawList* draw, const ImVec2 corner, const ImVec2 far_corner) const {
    const auto* retarders = network_->retarders();
    if (!retarders || !layers.retarders || scale_ < 0.05) return;
    const auto& points = retarders->points();
    std::vector<ImVec2> line;
    for (std::size_t i = 0; i < points.size(); ++i) {
        const auto& p = points[i];
        const auto track = p.placed ? network_->point(p.node, p.offset) : std::nullopt;
        const auto s = screen(track ? *track : p.at);
        if (s.x < corner.x - 40 || s.x > far_corner.x + 40 || s.y < corner.y - 40 || s.y > far_corner.y + 40) continue;
        const bool held = retarder_drag_ && retarder_drag_->point == i;
        if (!track) {
            draw->AddCircle(s, 5.0f, IM_COL32(120, 120, 120, 255), 0, 2.0f);
            continue;
        }
        const float k = std::clamp(p.setting / 100.0f, 0.0f, 1.0f);
        const auto mix = [&](const int a, const int b) { return static_cast<int>(static_cast<float>(a) + (static_cast<float>(b - a)) * k); };
        const ImU32 colour = IM_COL32(mix(150, 190), mix(130, 0), mix(190, 170), 255);
        // The stretch of its whole force.
        if (scale_ > 0.3 && p.radius > 0.0f && p.force > 0.0f) {
            if (const auto* node = network_->node(p.node)) {
                const auto stretch = along(p.node, (std::max)(0.0, p.offset - p.radius), (std::min)(node->length, p.offset + p.radius));
                line.clear();
                for (const auto& q : stretch) line.push_back(screen(q));
                if (line.size() > 1) draw->AddPolyline(line.data(), static_cast<int>(line.size()), (colour & 0x00FFFFFFu) | 0x90000000u, 0, 7.0f);
            }
        }
        // A bar across the track.
        const ImVec2 along_dir(std::sin(track->heading), -std::cos(track->heading));
        const ImVec2 across(-along_dir.y, along_dir.x);
        const float half = std::clamp(static_cast<float>(scale_ * 3.0), 5.0f, 11.0f);
        const float thick = 2.5f;
        const ImVec2 a(s.x - across.x * half - along_dir.x * thick, s.y - across.y * half - along_dir.y * thick);
        const ImVec2 b(s.x + across.x * half - along_dir.x * thick, s.y + across.y * half - along_dir.y * thick);
        const ImVec2 c(s.x + across.x * half + along_dir.x * thick, s.y + across.y * half + along_dir.y * thick);
        const ImVec2 d(s.x - across.x * half + along_dir.x * thick, s.y - across.y * half + along_dir.y * thick);
        draw->AddQuadFilled(a, b, c, d, colour);
        draw->AddQuad(a, b, c, d, held ? IM_COL32(255, 255, 255, 255) : IM_COL32(40, 0, 50, 255), held ? 2.0f : 1.0f);
        // The gauge: 0 % empty, 100 % full.
        const ImVec2 g0(s.x + half + 3.0f, s.y - 9.0f), g1(s.x + half + 8.0f, s.y + 9.0f);
        draw->AddRectFilled(g0, g1, IM_COL32(255, 255, 255, 200));
        draw->AddRectFilled(ImVec2(g0.x, g1.y - (g1.y - g0.y) * k), g1, colour);
        draw->AddRect(g0, g1, IM_COL32(40, 0, 50, 255));
        if (scale_ > 0.8 || held) {
            char text[16];
            std::snprintf(text, sizeof text, "%.0f%%", static_cast<double>(p.setting));
            draw->AddText(ImVec2(g1.x + 3.0f, s.y - 8.0f), IM_COL32(60, 0, 80, 255), text);
        }
    }
}

void TrackMap::level_label(const std::uint64_t key, const int priority, const ImVec2 anchor, const float gap_x, const float gap_y,
                           const bool lower, const std::string_view text, ImFont* font, const float size, const ImU32 colour) {
    if (text.empty()) return;
    if (pending_count_ >= pending_.size()) pending_.emplace_back();
    auto& p = pending_[pending_count_];
    p.text.assign(text);
    p.font = font ? font : ImGui::GetFont();
    p.size = size;
    p.colour = colour;
    p.plate = 0;
    p.anchor = anchor;
    p.text_size = p.font->CalcTextSizeA(size, FLT_MAX, 0.0f, p.text.c_str());
    const float w = p.text_size.x, h = p.text_size.y;
    auto& places = places_scratch_;
    places.clear();
    const auto box = [&](const float x, const float y) { places.push_back({.x = x, .y = y, .half_length = w * 0.5f + 1.0f, .half_height = h * 0.5f}); };
    // Its own corner, the other corners, above and below; then twice more,
    // each farther off (a line back to it), and beside it too.
    for (int ring = 0; ring < 3; ++ring) {
        if (ring == 1) p.standing_off = static_cast<std::uint32_t>(places.size());
        const float gx = gap_x + static_cast<float>(ring) * 12.0f, gy = gap_y + static_cast<float>(ring) * (h + 4.0f);
        const float right = anchor.x + gx + w * 0.5f, left = anchor.x - gx - w * 0.5f;
        const float up = anchor.y - gy - h * 0.5f, down = anchor.y + gy + h * 0.5f;
        box(right, lower ? down : up);
        box(right, lower ? up : down);
        box(left, up);
        box(left, down);
        box(anchor.x, up);
        box(anchor.x, down);
        if (ring > 0) {
            box(right, anchor.y);
            box(left, anchor.y);
        }
    }
    layout_.add(key, priority, places);
    ++pending_count_;
}

void TrackMap::track_label(const std::uint64_t key, const int priority, const ImVec2 anchor, ImVec2 along, const std::optional<ImVec2> towards,
                           const float side, const bool centred, const std::string_view text, const float size, const ImU32 colour,
                           const ImU32 plate) {
    if (text.empty()) return;
    const float length = std::sqrt(along.x * along.x + along.y * along.y);
    along = length < 1e-6f ? ImVec2(1.0f, 0.0f) : ImVec2(along.x / length, along.y / length);
    // Reading left to right (or downwards on a vertical track). The glyphs'
    // "up" follows the reading direction alone; the side only moves the
    // text (flipping this "up" had mirrored the letters).
    if (along.x < 0.0f || (along.x == 0.0f && along.y < 0.0f)) along = ImVec2(-along.x, -along.y);
    const ImVec2 up(along.y, -along.x);
    float off = 1.0f;
    if (towards && (towards->x - anchor.x) * up.x + (towards->y - anchor.y) * up.y < 0.0f) off = -1.0f;
    if (pending_count_ >= pending_.size()) pending_.emplace_back();
    auto& p = pending_[pending_count_];
    p.text.assign(text);
    p.font = ImGui::GetFont();
    p.size = size;
    p.colour = colour;
    p.plate = plate;
    p.anchor = anchor;
    p.text_size = p.font->CalcTextSizeA(size, FLT_MAX, 0.0f, p.text.c_str());
    const float w = p.text_size.x, h = p.text_size.y;
    const float pad = plate != 0 ? (std::max)(1.5f, size * 0.15f) : 1.0f;
    auto& places = places_scratch_;
    places.clear();
    // Its middle from the anchor along the track, then off the line.
    const float start = centred ? 0.0f : w * 0.5f;
    const float step = w + 2.0f * pad + 4.0f;
    for (int ring = 0; ring < 2; ++ring) {
        if (ring == 1) p.standing_off = static_cast<std::uint32_t>(places.size());
        const float away = side + h * 0.5f + static_cast<float>(ring) * (h + 4.0f);
        const auto box = [&](const float way, const float shift) {
            places.push_back({.x = anchor.x + along.x * (start + shift) + up.x * way * away,
                              .y = anchor.y + along.y * (start + shift) + up.y * way * away,
                              .along_x = along.x,
                              .along_y = along.y,
                              .half_length = w * 0.5f + pad,
                              .half_height = h * 0.5f + (plate != 0 ? pad * 0.5f : 0.0f)});
        };
        box(off, 0.0f);
        box(-off, 0.0f);
        box(off, -step);
        box(off, step);
        box(-off, -step);
        box(-off, step);
    }
    layout_.add(key, priority, places);
    ++pending_count_;
}

void TrackMap::draw_labels(ImDrawList* draw) {
    layout_.solve(2.0f);
    // A thin line back to its thing from a name standing off, under the names.
    for (std::size_t i = 0; i < pending_count_; ++i) {
        const auto chosen = layout_.chosen(i);
        const auto& p = pending_[i];
        if (!chosen || *chosen < p.standing_off) continue;
        const auto& b = layout_.place(i, *chosen);
        const float dx = p.anchor.x - b.x, dy = p.anchor.y - b.y;
        const float u = std::clamp(dx * b.along_x + dy * b.along_y, -b.half_length, b.half_length);
        const float v = std::clamp(-dx * b.along_y + dy * b.along_x, -b.half_height, b.half_height);
        const ImVec2 edge(b.x + b.along_x * u - b.along_y * v, b.y + b.along_y * u + b.along_x * v);
        const ImU32 thin = (p.colour & 0x00FFFFFFu) | 0xA0000000u;
        draw->AddLine(p.anchor, edge, thin, 1.0f);
        draw->AddCircleFilled(p.anchor, 1.5f, thin);
    }
    for (std::size_t i = 0; i < pending_count_; ++i) {
        const auto chosen = layout_.chosen(i);
        if (!chosen) continue;
        const auto& p = pending_[i];
        const auto& b = layout_.place(i, *chosen);
        // Laid flat about its middle, then turned about it. It is laid at its
        // place, inside the map: ImGui drops the glyphs of text laid outside
        // the clip rectangle (laid at the screen's corner the names had
        // vanished).
        const int first = draw->VtxBuffer.Size;
        const ImVec2 corner(b.x - p.text_size.x * 0.5f, b.y - p.text_size.y * 0.5f);
        if (p.plate != 0) {
            // A plate under it, turned with it: a white ground and a thin edge.
            const float pad = (std::max)(1.5f, p.size * 0.15f);
            const ImVec2 lo(corner.x - pad, corner.y - pad * 0.5f);
            const ImVec2 hi(corner.x + p.text_size.x + pad, corner.y + p.text_size.y + pad * 0.5f);
            draw->AddRectFilled(lo, hi, p.plate);
            draw->AddRect(lo, hi, IM_COL32(40, 40, 40, 200), 0.0f, 0, 1.0f);
        }
        draw->AddText(p.font, p.size, corner, p.colour, p.text.c_str());
        if (b.along_y == 0.0f && b.along_x == 1.0f) continue;
        for (int k = first; k < draw->VtxBuffer.Size; ++k) {
            auto& v = draw->VtxBuffer[k].pos;
            // Glyph y grows down; the text's down is (-along y, along x).
            const float x = v.x - b.x, y = v.y - b.y;
            v = ImVec2(b.x + x * b.along_x - y * b.along_y, b.y + x * b.along_y + y * b.along_x);
        }
    }
}

TrackMap::Frame TrackMap::draw(const simulation::SignalSystem* signals, const bool quiet) {
    Frame frame;
    layout_.begin();
    pending_count_ = 0;
    const ImVec2 corner = ImGui::GetCursorScreenPos();
    ImVec2 size = ImGui::GetContentRegionAvail();
    size.x = (std::max)(size.x, 50.0f);
    size.y = (std::max)(size.y, 50.0f);
    canvas_x_ = corner.x;
    canvas_y_ = corner.y;
    canvas_w_ = size.x;
    canvas_h_ = size.y;
    ImGui::InvisibleButton("track_map", size, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
    frame.hovered = ImGui::IsItemHovered();
    frame.active = ImGui::IsItemActive();
    auto& io = ImGui::GetIO();
    frame.mouse = io.MousePos;

    // The wheel zooms about the cursor; a right drag pans; a right click
    // without a drag is a menu; a left click picks.
    if (frame.hovered && io.MouseWheel != 0.0f) {
        const auto before = unproject(io.MousePos);
        scale_ = std::clamp(scale_ * std::pow(1.25, static_cast<double>(io.MouseWheel)), 0.002, 20.0);
        const auto after = unproject(io.MousePos);
        centre_x_ += before.first - after.first;
        centre_z_ += before.second - after.second;
    }
    if (frame.hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) drag_ = 0.0f;
    if (frame.active && ImGui::IsMouseDragging(ImGuiMouseButton_Right, 0.0f)) {
        double u = io.MouseDelta.x, v = io.MouseDelta.y;
        switch (rotation & 3) {
        case 1: std::swap(u, v); v = -v; break;
        case 2: u = -u; v = -v; break;
        case 3: std::swap(u, v); u = -u; break;
        default: break;
        }
        centre_x_ -= u / scale_;
        centre_z_ += v / scale_;
        drag_ += std::abs(io.MouseDelta.x) + std::abs(io.MouseDelta.y);
    }
    if (frame.hovered && ImGui::IsMouseReleased(ImGuiMouseButton_Right) && drag_ < 4.0f) frame.right_click = pick(io.MousePos, signals);
    if (frame.hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) frame.left_click = pick(io.MousePos, signals);
    // A track retarder's point dragged up (harder) or down (softer): 150 px
    // the whole range, in steps of 1 %.
    if (const auto* retarders = network_->retarders(); !retarders || !retarders_editable) {
        retarder_drag_.reset();
    } else {
        if (frame.left_click && frame.left_click->kind == PickKind::retarder) {
            if (const auto i = retarder_at(io.MousePos, 9.0)) {
                const float setting = retarders->points()[*i].setting;
                retarder_drag_ = RetarderDrag{.point = *i, .start = setting, .press_y = io.MousePos.y, .last = setting};
            }
        }
        if (retarder_drag_ && retarder_drag_->point < retarders->points().size()) {
            const auto& p = retarders->points()[retarder_drag_->point];
            const bool down = ImGui::IsMouseDown(ImGuiMouseButton_Left);
            const float value = std::round(std::clamp(retarder_drag_->start + (retarder_drag_->press_y - io.MousePos.y) * (100.0f / 150.0f), 0.0f, 100.0f));
            if (value != retarder_drag_->last || !down) {
                frame.retarder = Frame::RetarderSetting{.retarder = p.retarder, .point = p.index, .setting = value, .done = !down};
                retarder_drag_->last = value;
            }
            if (down) {
                ImGui::SetTooltip(tr("Track retarder %u, point %u: %.0f %%"), p.retarder, p.index, value);
            } else {
                retarder_drag_.reset();
            }
        } else {
            retarder_drag_.reset();
        }
    }
    if (frame.hovered && !frame.active && !quiet) hover_tooltip(io.MousePos, signals);

    const auto at = [&](const simulation::TrackPoint& p) { return screen(p); };
    auto* draw = ImGui::GetWindowDrawList();
    const ImVec2 far_corner(corner.x + size.x, corner.y + size.y);
    // RTS track control: light green background, black track.
    draw->AddRectFilled(corner, far_corner, IM_COL32(204, 255, 204, 255));
    draw->PushClipRect(corner, far_corner, true);
    const bool quarter = (rotation & 1) != 0;
    const double half_w = (quarter ? size.y : size.x) * 0.5 / scale_;
    const double half_h = (quarter ? size.x : size.y) * 0.5 / scale_;
    const double left = centre_x_ - half_w, right = centre_x_ + half_w;
    const double bottom = centre_z_ - half_h, top = centre_z_ + half_h;
    std::vector<ImVec2> points;
    // Only the stretches by the map's window, and those in pieces: one line
    // of ImGui's holds 65 535 vertices (its 16-bit indices), and a way of
    // 330 km and more (a point every 10 m) broke, a straight line across the
    // map and nothing drawn after it (testers 2026-12-27).
    const auto polyline = [&](const std::vector<simulation::TrackPoint>& route_points, const ImU32 colour, const float width) {
        constexpr std::size_t most = 4096;
        points.clear();
        const auto flush = [&] {
            if (points.size() > 1) draw->AddPolyline(points.data(), static_cast<int>(points.size()), colour, 0, width);
            points.clear();
        };
        for (std::size_t i = 1; i < route_points.size(); ++i) {
            const auto a = at(route_points[i - 1]), b = at(route_points[i]);
            if ((std::max)(a.x, b.x) < corner.x - width || (std::min)(a.x, b.x) > far_corner.x + width ||
                (std::max)(a.y, b.y) < corner.y - width || (std::min)(a.y, b.y) > far_corner.y + width) {
                flush();
                continue;
            }
            if (points.empty()) points.push_back(a);
            points.push_back(b);
            if (points.size() < most) continue;
            flush();
            points.push_back(b);
        }
        flush();
    };
    // The track's line; platforms and sidings are drawn over it as wide.
    constexpr float track_width = 2.0f;
    for (const auto& line : lines_) {
        if (line.max_x < left || line.min_x > right || line.max_z < bottom || line.min_z > top) continue;
        points.clear();
        for (std::size_t i = 0; i < line.x.size(); ++i) points.emplace_back(screen(line.x[i], line.z[i]));
        draw->AddPolyline(points.data(), static_cast<int>(points.size()), IM_COL32(30, 30, 30, 255), 0, track_width);
    }
    const auto visible = [&](const ImVec2& p) {
        return p.x > corner.x - 20 && p.x < far_corner.x + 20 && p.y > corner.y - 20 && p.y < far_corner.y + 20;
    };
    // The owner's lines under the junctions and signals (the wire); the
    // routes' come after them.
    for (const auto& line : lines)
        if (!line.over) polyline(line.points, line.colour, line.width);
    // Junctions: red occupied, orange reserved; the set branch in green
    // when zoomed in.
    for (std::uint32_t n = 1; n < network_->node_count(); ++n) {
        const auto* node = network_->node(n);
        if (!node || node->kind != formats::TrackNodeKind::junction) continue;
        const auto where = network_->node_position(n);
        if (!where) continue;
        const auto p = at(*where);
        if (!visible(p)) continue;
        const auto* state = network_->junction(n);
        ImU32 colour = IM_COL32(90, 90, 90, 255);
        if (state && !state->reservations.empty()) colour = IM_COL32(240, 150, 0, 255);
        if (state && state->occupied) colour = IM_COL32(220, 0, 0, 255);
        if (state && scale_ > 0.4 && state->selected + 1 < node->pins.size()) {
            const auto& pin = node->pins[1 + state->selected];
            const auto* branch = network_->node(pin.node);
            if (branch && branch->kind == formats::TrackNodeKind::vector) {
                const double reach = (std::min)(25.0, branch->length);
                polyline(along(branch->index, pin.direction == 1 ? 0.0 : branch->length, pin.direction == 1 ? reach : branch->length - reach),
                         IM_COL32(0, 200, 0, 255), 4.0f);
            }
        }
        draw->AddCircleFilled(p, scale_ > 0.4 ? 4.0f : 2.5f, colour);
        if (layers.junction_ids && scale_ > 0.4) {
            char text[16];
            std::snprintf(text, sizeof text, "%u", n);
            draw->AddText(ImVec2(p.x + 5.0f, p.y - 14.0f), IM_COL32(60, 60, 60, 255), text);
        }
    }
    // Signals: a square in the colour of the obeyed NORMAL head. A mast
    // with heads of both ways (a shunting signal and the white marker of the
    // other way on one post) is two squares side by side, each in its own
    // way's colour, as rts_server.exe's console draws its two signal objects
    // (testers 2026-12-13: the marker's white stood for the whole mast and
    // the shunting signal looked gone).
    if (signals && layers.signals && scale_ > 0.15) {
        const auto& objects = signals->objects();
        const auto& heads = signals->heads();
        // The names are sized to the map: 2.5 m tall, at most 16 px, times
        // the layer's scale, and left out below 7 px (a fixed size made a
        // mess zoomed out).
        const float name_size = (std::min)(static_cast<float>(2.5 * scale_), 16.0f) * std::clamp(layers.signal_name_scale, 0.5f, 3.0f);
        const float mark = std::clamp(static_cast<float>(scale_ * 4.0), 4.0f, 10.0f);
        const float r = 3.5f;
        // An object's heads by the way they protect: [0] the first placed
        // head's, [1] the other; each head with its place on the track.
        struct Way {
            std::vector<std::pair<std::uint32_t, std::optional<simulation::TrackPoint>>> heads;
            ImVec2 dir{0.0f, 0.0f}; // its first placed head's way on the screen
            bool placed = false;
            ImU32 colour = 0;
            ImVec2 centre{0.0f, 0.0f};
        };
        Way ways[2];
        for (std::uint32_t i = 0; i < objects.size(); ++i) {
            const auto p = at(place_of(objects[i].placement.position));
            if (!visible(p)) continue;
            for (auto& way : ways) {
                way.heads.clear();
                way.placed = false;
            }
            for (const auto h : objects[i].heads) {
                const auto& head = heads[h];
                std::optional<simulation::TrackPoint> track;
                if (head.placed) track = network_->point(head.node, head.offset);
                ImVec2 dir(0.0f, 0.0f);
                if (track) {
                    const float heading = track->heading + (head.forward ? 0.0f : 3.14159265f);
                    dir = ImVec2(std::sin(heading), -std::cos(heading));
                }
                const int w = track && ways[0].placed && dir.x * ways[0].dir.x + dir.y * ways[0].dir.y < 0.0f ? 1 : 0;
                if (track && !ways[w].placed) {
                    ways[w].dir = dir;
                    ways[w].placed = true;
                }
                ways[w].heads.emplace_back(h, track);
            }
            const bool two = !ways[1].heads.empty();
            for (auto& way : ways) {
                if (way.heads.empty()) continue;
                // Its NORMAL heads' strongest aspect, dark if that head
                // lights nothing (a mast's heads of the other ways, the
                // "-new" types' STOP); else its first head's.
                int aspect = -1;
                const simulation::SignalHead* strongest = nullptr;
                for (const auto& [h, track] : way.heads) {
                    const auto& head = heads[h];
                    if (!head.type || head.type->function != formats::SignalFunction::normal) continue;
                    if (static_cast<int>(head.state) > aspect ||
                        (static_cast<int>(head.state) == aspect && strongest && simulation::head_dark(*strongest))) {
                        aspect = static_cast<int>(head.state);
                        strongest = &head;
                    }
                }
                if (!strongest) {
                    strongest = &heads[way.heads.front().first];
                    aspect = static_cast<int>(strongest->state);
                }
                way.colour = signal_aspect_colour(aspect, simulation::head_dark(*strongest));
                // Two ways: each square moved along the track to the side its
                // heads protect.
                way.centre = two && way.placed ? ImVec2(p.x + way.dir.x * (r + 1.0f), p.y + way.dir.y * (r + 1.0f)) : p;
                // Which track it governs: a line from the signal to the place
                // of each head on the track, and a mark there pointing the way
                // the head protects.
                for (const auto& [h, track] : way.heads) {
                    if (!track) continue;
                    const auto q = at(*track);
                    draw->AddLine(way.centre, q, IM_COL32(60, 60, 60, 220), 1.5f);
                    const float heading = track->heading + (heads[h].forward ? 0.0f : 3.14159265f);
                    const ImVec2 dir(std::sin(heading), -std::cos(heading));
                    draw->AddLine(q, ImVec2(q.x + dir.x * mark, q.y + dir.y * mark), way.colour, 2.0f);
                    draw->AddCircleFilled(q, 2.0f, IM_COL32(40, 40, 40, 255));
                }
            }
            for (const auto& way : ways) {
                if (way.heads.empty()) continue;
                const auto c = way.centre;
                draw->AddRectFilled(ImVec2(c.x - r, c.y - r), ImVec2(c.x + r, c.y + r), way.colour);
                draw->AddRect(ImVec2(c.x - r, c.y - r), ImVec2(c.x + r, c.y + r),
                              selected_signal == i ? IM_COL32(255, 255, 255, 255) : IM_COL32(0, 0, 0, 255));
            }
            if (!layers.signal_names || name_size < 7.0f || (!signal_head_name && !signal_name)) continue;
            // A name along the track by its head's place, beside it on the
            // signal's side; at the signal when it has no place. Put with
            // the map's other names (2026-12-21): moved when its place is
            // taken, left out before the trains' and the stations'.
            const bool plated = layers.signal_name_plates;
            const auto put = [&](const std::string& name, const std::optional<simulation::TrackPoint>& track, const std::uint64_t key) {
                if (track) {
                    const ImVec2 dir(std::sin(track->heading), -std::cos(track->heading));
                    track_label(key, label_priority::signal, at(*track), dir, p, name_size * 0.35f, false, name,
                                name_size, plated ? IM_COL32(15, 15, 15, 255) : IM_COL32(120, 60, 0, 255), plated ? IM_COL32(255, 255, 255, 235) : 0);
                } else {
                    const float height = ImGui::GetFontSize();
                    level_label(key, label_priority::signal, p, 5.0f, (std::max)(0.0f, 15.0f - height), false, name, nullptr, height,
                                IM_COL32(120, 60, 0, 255));
                }
            };
            if (signal_head_name) {
                // Each different name of a way by its first head having it
                // (on a gantry each track's own, on a mast its own way's).
                for (const auto& way : ways) {
                    for (std::size_t k = 0; k < way.heads.size(); ++k) {
                        const auto name = signal_head_name(way.heads[k].first);
                        if (name.empty()) continue;
                        bool again = false;
                        for (std::size_t j = 0; j < k && !again; ++j) again = signal_head_name(way.heads[j].first) == name;
                        if (!again) put(name, way.heads[k].second, label_key(key_head, way.heads[k].first));
                    }
                }
            } else if (const auto name = signal_name(i); !name.empty()) {
                // The object's name by its first placed head.
                std::optional<simulation::TrackPoint> track;
                for (const auto& [h, place] : ways[0].heads) {
                    if (place) {
                        track = place;
                        break;
                    }
                }
                put(name, track, label_key(key_signal, i));
            }
        }
    }
    // The routes' lines: over the junctions and signals, under the
    // platforms and sidings.
    for (const auto& line : lines)
        if (line.over) polyline(line.points, line.colour, line.width);
    // Platforms (blue) and sidings (yellow): the track's line in their colour
    // between their two ends, and the name above its middle.
    if ((layers.platforms || layers.sidings) && scale_ > 0.05) {
        for (std::size_t index = 0; index < places_.size(); ++index) {
            const auto& place = places_[index];
            if (place.platform ? !layers.platforms : !layers.sidings) continue;
            points.clear();
            for (std::size_t k = 0; k < place.x.size(); ++k) points.emplace_back(screen(place.x[k], place.z[k]));
            const auto& middle = points[points.size() / 2];
            // Drawn when its line's box meets the map: a long platform seen
            // in part, its middle and ends off the screen, had vanished.
            float min_x = points.front().x, max_x = min_x, min_y = points.front().y, max_y = min_y;
            for (const auto& q : points) {
                min_x = (std::min)(min_x, q.x);
                max_x = (std::max)(max_x, q.x);
                min_y = (std::min)(min_y, q.y);
                max_y = (std::max)(max_y, q.y);
            }
            if (max_x < corner.x - 20 || min_x > far_corner.x + 20 || max_y < corner.y - 20 || min_y > far_corner.y + 20) continue;
            const ImU32 colour = place.platform ? IM_COL32(30, 90, 230, 255) : IM_COL32(230, 190, 0, 255);
            const float width = track_width;
            if (points.size() > 1) {
                draw->AddPolyline(points.data(), static_cast<int>(points.size()), colour, 0, width);
            } else {
                draw->AddCircleFilled(points.front(), width * 0.6f, colour);
            }
            // Names sized to the map: 3.5 m tall, at most 18 px, left out below 7 px.
            const float name_size = (std::min)(static_cast<float>(3.5 * scale_), 18.0f);
            if (name_size >= 7.0f && !place.name.empty()) {
                // Along the line at its middle, just above it as it reads.
                const auto& a = points[points.size() > 2 ? points.size() / 2 - 1 : 0];
                const auto& b = points[(std::min)(points.size() / 2 + 1, points.size() - 1)];
                track_label(label_key(key_place, index), place.platform ? label_priority::platform : label_priority::siding, middle,
                            ImVec2(b.x - a.x, b.y - a.y), std::nullopt, width * 0.5f + 2.0f, true, place.name, name_size,
                            place.platform ? IM_COL32(0, 0, 170, 255) : IM_COL32(130, 100, 0, 255), 0);
            }
        }
    }
    draw_retarders(draw, corner, far_corner);
    // Station names (RTS 0x53F990): black Arial at the middle of the
    // station's platform items, a little right and up. RTS shows them while
    // its zoom (half the view in units of 64 m) is below 3500 and the station
    // has more platform items than zoom / 300, so the big stations stay named
    // farthest out.
    if (layers.station_names) {
        const double half = (std::min)(size.x, size.y) * 0.5;
        const double rts_zoom = half / scale_ / 64.0;
        if (rts_zoom < 3500.0) {
            ImFont* font = ui::map_label_font() ? ui::map_label_font() : ImGui::GetFont();
            const float font_size = ui::map_label_font() ? ui::map_label_font()->FontSize : ImGui::GetFontSize() * 1.3f;
            const float offset = static_cast<float>(0.03 * half);
            for (std::size_t index = 0; index < stations_.size(); ++index) {
                const auto& station = stations_[index];
                if (station.items * 300.0 <= rts_zoom) continue;
                const auto station_at = screen(station.x, station.z);
                const ImVec2 base(station_at.x + offset, station_at.y - offset);
                if (!visible(base)) continue;
                // Its own place as RTS's; moved round the station's point
                // when taken (the bigger stations kept first).
                level_label(label_key(key_station, index), label_priority::station + static_cast<int>((std::min)(station.items, 99u)),
                            station_at, offset, offset, false, station.name, font, font_size, IM_COL32(0, 0, 0, 255));
            }
        }
    }
    // The owner's marks.
    for (const auto& mark : marks) {
        const auto p = at(mark.at);
        if (!visible(p)) continue;
        if (mark.ring) {
            draw->AddCircle(p, mark.radius, mark.colour, 0, 2.0f);
        } else {
            draw->AddCircleFilled(p, mark.radius, mark.colour);
        }
        if (!mark.letter.empty()) draw->AddText(ImVec2(p.x - 4.0f, p.y - 7.0f), mark.letter_colour, mark.letter.c_str());
    }
    // Trains: their cars; the selected one outlined.
    for (const auto& train : trains) {
        const float width = std::clamp(static_cast<float>(scale_ * 3.2), 4.0f, 14.0f);
        for (std::size_t i = 0; i < train.cars.size(); ++i) {
            const auto a = at(train.cars[i].first), b = at(train.cars[i].second);
            if (train.id == selected_train) draw->AddLine(a, b, IM_COL32(255, 255, 255, 255), width + 4.0f);
            draw->AddLine(a, b, train.derailed ? IM_COL32(255, 0, 0, 255) : train.colour, width);
            if (i < train.engines.size() && train.engines[i]) draw->AddLine(a, b, IM_COL32(225, 25, 25, 255), (std::max)(width * 0.5f, 2.0f));
        }
        // The way it faces: an arrow ahead of its head, along its first car
        // (the whole train when that is too short on the screen to tell).
        if (!train.cars.empty()) {
            const auto& lead = train.rear_first ? train.cars.back() : train.cars.front();
            const auto head = at(train.rear_first ? lead.second : lead.first);
            auto behind = at(train.rear_first ? lead.first : lead.second);
            if (std::hypot(head.x - behind.x, head.y - behind.y) < 3.0f)
                behind = at(train.rear_first ? train.cars.front().first : train.cars.back().second);
            const ImU32 fill = train.derailed ? IM_COL32(255, 0, 0, 255) : train.colour;
            const ImU32 edge = train.id == selected_train ? IM_COL32(255, 255, 255, 255) : IM_COL32(20, 20, 20, 255);
            draw_direction_arrow(draw, head, behind, fill, edge, std::clamp(width * 1.8f, 12.0f, 24.0f));
        }
        if (!train.cars.empty() && !train.label.empty()) {
            // Above the cars' line, its height and the text's own: at a fixed
            // 16 px the text's lower part lay on a thick line (testers
            // 2026-11-30). By its driver's car, else its head (the arrow's
            // end): not the first car's end whatever the train's head
            // (2026-12-20, the event: drivers' nicks at their trains' tails).
            const auto head = train.label_car < train.cars.size()
                                  ? at(train.cars[train.label_car].first)
                                  : at(train.rear_first ? train.cars.back().second : train.cars.front().first);
            // Put with the map's other names (2026-12-21): its own place
            // above the cars' line to the right; moved round the point when
            // taken, the picked train's first.
            if (head.x > corner.x - 300.0f && head.x < far_corner.x + 300.0f && head.y > corner.y - 300.0f && head.y < far_corner.y + 300.0f)
                level_label(label_key(key_train, train.id), train.id == selected_train ? label_priority::selected_train : label_priority::train, head,
                            6.0f, width * 0.5f + 4.0f, false, train.label, nullptr, ImGui::GetFontSize(), IM_COL32(0, 0, 0, 255));
        }
    }
    // The owner's names (a radio zone's): the text's upper left at its point.
    for (std::size_t index = 0; index < labels.size(); ++index) {
        const auto& label = labels[index];
        const auto p = at(label.at);
        if (!visible(p)) continue;
        level_label(label_key(key_owner, std::hash<std::string>{}(label.text) + index), label.priority, p, 0.0f, 0.0f, true, label.text, nullptr,
                    ImGui::GetFontSize(), label.colour);
    }
    // Every name, put apart, over the map's layers.
    draw_labels(draw);
    if (overlay) overlay(draw);
    // Scale bar.
    {
        double metres = 1.0;
        while (metres * scale_ < 60.0) metres *= metres >= 1000.0 ? 2.0 : 10.0;
        const float length = static_cast<float>(metres * scale_);
        const ImVec2 a(corner.x + 12.0f, far_corner.y - 14.0f);
        draw->AddLine(a, ImVec2(a.x + length, a.y), IM_COL32(0, 0, 0, 255), 2.0f);
        char text[32];
        std::snprintf(text, sizeof text, metres >= 1000.0 ? "%.0f km" : "%.0f m", metres >= 1000.0 ? metres / 1000.0 : metres);
        draw->AddText(ImVec2(a.x, a.y - 16.0f), IM_COL32(0, 0, 0, 255), text);
    }
    draw->PopClipRect();
    return frame;
}

} // namespace openrts::trackmap
