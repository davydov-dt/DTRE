// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "signalling_layers.hpp"

#include <openrts/ui/look.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <utility>

namespace openrts::editor {

namespace sg = signalling;
namespace look = ui::look;
using namespace objects_common;
using sg::ix;
using ui::trf;

namespace {

constexpr double seen_within = 4000.0;       // of the picture's eye, m
constexpr double named_within = 500.0;       // the sections' names, the switches'
constexpr ImU32 colour_occupied = IM_COL32(240, 80, 70, 240);
constexpr ImU32 colour_train = IM_COL32(70, 214, 110, 235);
constexpr ImU32 colour_shunting = IM_COL32(240, 208, 84, 235);
constexpr ImU32 colour_flank = IM_COL32(150, 200, 255, 255);
constexpr ImU32 colour_beside = IM_COL32(255, 160, 60, 240);
// Neighbours apart at a glance, none of them the occupied one's red or a route's green.
constexpr std::array<ImU32, 6> section_colours{IM_COL32(86, 180, 233, 225), IM_COL32(230, 159, 0, 225), IM_COL32(178, 132, 236, 225), IM_COL32(240, 228, 66, 225), IM_COL32(236, 130, 190, 225), IM_COL32(120, 210, 200, 225)};

bool apart(const diagram::Point& p, const diagram::Point& q) { return std::abs(p.x - q.x) > 0.05 || std::abs(p.y - q.y) > 0.05; }

// A short text in the middle of `at`, on a dark ground; none where one stands already (a throat seen from afar).
void tag(ImDrawList* list, std::vector<ImRect>& taken, const ImVec2 at, const std::string& text, const ImU32 colour) {
    const auto size = ImGui::CalcTextSize(text.c_str());
    const ImVec2 a{at.x - size.x / 2.0f, at.y - size.y / 2.0f};
    const ImRect box({a.x - look::px(4.0f), a.y - look::px(1.0f)}, {a.x + size.x + look::px(4.0f), a.y + size.y + look::px(1.0f)});
    if (std::any_of(taken.begin(), taken.end(), [&](const ImRect& other) { return other.Overlaps(box); })) return;
    taken.push_back(box);
    list->AddRectFilled(box.Min, box.Max, IM_COL32(12, 14, 18, 190), look::px(4.0f));
    list->AddText(a, colour, text.c_str());
}

std::string lies(const sg::Infrastructure& in, const sg::SwitchId sw, const bool minus) { return in.at(sw).number + (minus ? "\xE2\x88\x92" : "+"); }

// The flank switches of a route, the other ones of its crossovers among them.
std::vector<std::pair<sg::SwitchId, bool>> flanks_of(const sg::Infrastructure& in, const sg::RouteId route) {
    std::vector<std::pair<sg::SwitchId, bool>> out;
    for (const auto& w : in.at(route).switches)
        if (w.flank) out.emplace_back(w.sw, w.minus);
    for (const auto& g : in.guards_of(route)) out.emplace_back(g.sw, g.minus);
    return out;
}

} // namespace

std::vector<diagram::RouteState> route_bands(const sg::Infrastructure& in, const std::map<std::uint32_t, std::vector<diagram::Point>>& shapes, const sg::RouteId route) {
    std::vector<diagram::RouteState> out;
    const auto& r = in.at(route);
    diagram::RouteState band{.shunting = r.kind == sg::RouteKind::shunting, .path = {}};
    const auto end_band = [&] {
        if (band.path.size() > 1) out.push_back(band);
        band.path.clear();
    };
    for (std::size_t i = 0; i < r.path.size(); ++i) {
        const auto it = shapes.find(r.path[i]);
        if (it == shapes.end()) {
            end_band();
            continue;
        }
        auto points = it->second;
        if (r.dir_at(i) < 0) std::reverse(points.begin(), points.end());
        if (!band.path.empty() && !points.empty() && apart(band.path.back(), points.front())) end_band();
        for (const auto& p : points)
            if (band.path.empty() || apart(band.path.back(), p)) band.path.push_back(p);
    }
    end_band();
    return out;
}

std::optional<diagram::Pick> draw_station_diagram(const char* id, const diagram::Layout& layout, const diagram::LiveState& live, const ImVec2 room,
                                                  const std::function<void(ImDrawList*, const diagram::Geometry&)>& over) {
    if (layout.pieces.empty() || room.y < look::px(60.0f) || room.x < look::px(60.0f)) return std::nullopt;
    const float xscale = layout.xscale > 0.0 ? static_cast<float>(layout.xscale) : 1.0f, yscale = layout.yscale > 0.0 ? static_cast<float>(layout.yscale) : 1.0f;
    const float w = std::max(1.0f, static_cast<float>(layout.view[2] - layout.view[0]) * xscale), h = std::max(1.0f, static_cast<float>(layout.view[3] - layout.view[1]) * yscale);
    float unit = std::min(room.x / w, room.y / h);
    if (layout.unit > 0.0) {
        const float usual = static_cast<float>(layout.unit) * 0.9f;
        if (unit < usual * 0.75f) unit = usual;
    }
    const ImVec2 canvas{std::max(room.x, w * unit), std::max(room.y - (w * unit > room.x + 1.0f ? ImGui::GetStyle().ScrollbarSize : 0.0f), h * unit)};
    diagram::Interaction interaction;
    ImGui::SetNextWindowContentSize(canvas);
    if (ImGui::BeginChild(id, room, ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar)) {
        if (ImGui::IsWindowAppearing() && canvas.x > room.x) ImGui::SetScrollX((canvas.x - room.x) / 2.0f);
        const auto at = ImGui::GetCursorScreenPos();
        ImGui::InvisibleButton("##canvas", canvas);
        diagram::DrawOptions options;
        options.xscale = xscale;
        options.yscale = yscale;
        options.time = ImGui::GetTime();
        options.background = ImGui::GetColorU32(ImGuiCol_WindowBg);
        const auto geometry = diagram::draw(ImGui::GetWindowDrawList(), ImRect(at, {at.x + canvas.x, at.y + canvas.y}), layout, live, options, &interaction);
        if (over) over(ImGui::GetWindowDrawList(), geometry);
    }
    ImGui::EndChild();
    return interaction.clicked;
}

void SignallingGround::clear() {
    line_.reset();
    station_ = sg::StationId::none;
    edges_.clear();
    colour_.clear();
}

void SignallingGround::build(const SignallingResult& result, const sg::StationId station) {
    clear();
    if (!result.line || !result.network || station == sg::StationId::none) return;
    line_ = result.line;
    station_ = station;
    const auto& in = *line_->infra;
    const auto& of = in.at(station);
    for (const auto& [node, spans] : line_->binding.pieces)
        for (const auto& span : spans) {
            const auto section = in.edges[span.edge].section;
            if (section == sg::SectionId::none || edges_.contains(span.edge)) continue;
            const auto& s = in.at(section);
            if (s.station != station && (s.stretch == sg::StretchId::none || (s.stretch != of.left && s.stretch != of.right))) continue;
            std::vector<glm::dvec3> points;
            const int steps = std::max(1, static_cast<int>(std::ceil((span.to - span.from) / 20.0)));
            for (int k = 0; k <= steps; ++k)
                if (const auto p = result.network->point(node, span.from + (span.to - span.from) * k / steps)) points.push_back({p->tile_x * tile_size + p->x, p->y + 0.4, p->tile_z * tile_size + p->z});
            if (points.size() < 2) continue;
            if (!span.forward) std::reverse(points.begin(), points.end());
            edges_.emplace(span.edge, std::move(points));
        }
    // The sections beside one another in different colours.
    std::map<std::uint32_t, std::vector<sg::SectionId>> at_node;
    std::vector<sg::SectionId> all;
    for (const auto& [edge, points] : edges_) {
        const auto& e = in.edges[edge];
        for (const auto node : {e.a, e.b}) at_node[node].push_back(e.section);
        if (std::find(all.begin(), all.end(), e.section) == all.end()) all.push_back(e.section);
    }
    for (const auto id : all) {
        std::array<bool, section_colours.size()> taken{};
        for (const auto edge : in.at(id).edges)
            for (const auto node : {in.edges[edge].a, in.edges[edge].b})
                for (const auto other : at_node[node])
                    if (const auto it = colour_.find(other); other != id && it != colour_.end()) taken[it->second] = true;
        const auto free = std::find(taken.begin(), taken.end(), false);
        colour_[id] = free == taken.end() ? 0 : static_cast<std::uint8_t>(free - taken.begin());
    }
}

std::optional<glm::dvec3> SignallingGround::place_of(const sg::SectionId section) const {
    if (!line_ || section == sg::SectionId::none) return std::nullopt;
    const auto& edges = line_->infra->at(section).edges;
    for (std::size_t i = edges.size() / 2; i < edges.size(); ++i)
        if (const auto it = edges_.find(edges[i]); it != edges_.end()) return it->second[it->second.size() / 2];
    return std::nullopt;
}

std::optional<glm::dvec3> SignallingGround::place_of(const sg::RouteId route) const {
    if (!line_ || route == sg::RouteId::none) return std::nullopt;
    const auto& path = line_->infra->at(route).path;
    for (std::size_t i = path.size() / 2; i < path.size(); ++i)
        if (const auto it = edges_.find(path[i]); it != edges_.end()) return it->second[it->second.size() / 2];
    return std::nullopt;
}

double SignallingGround::length_of(const sg::RouteId route) const {
    double mm = 0.0;
    if (line_ && route != sg::RouteId::none)
        for (const auto e : line_->infra->at(route).path) mm += line_->infra->edges[e].length_mm;
    return mm / 1000.0;
}

void SignallingGround::draw(ImDrawList* list, const Picture& picture, const SignallingLook& what) const {
    if (!line_) return;
    const auto& in = *line_->infra;
    const auto run = [&](const std::vector<glm::dvec3>& points, const ImU32 colour, const float width) {
        for (std::size_t i = 0; i + 1 < points.size(); ++i) {
            if (glm::distance(points[i], picture.eye) > seen_within) continue;
            const auto a = picture.at(points[i]), b = picture.at(points[i + 1]);
            if (a && b) list->AddLine(*a, *b, colour, width);
        }
    };
    const auto near = [&](const glm::dvec3& p) { return glm::distance(p, picture.eye) < named_within ? picture.at(p) : std::nullopt; };
    const auto whole = [&](const sg::SectionId id, const ImU32 colour, const float width) {
        for (const auto e : in.at(id).edges)
            if (const auto it = edges_.find(e); it != edges_.end()) run(it->second, colour, width);
    };
    if (what.layers.sections)
        for (const auto& [id, colour] : colour_) whole(id, section_colours[colour], look::px(id == what.section ? 7.0f : 4.0f));
    if (what.section != sg::SectionId::none) whole(what.section, what.layers.sections ? IM_COL32_WHITE : look::u32(look::colour::accent_text), look::px(what.layers.sections ? 2.0f : 5.0f));
    std::vector<ImRect> taken; // by the texts
    if (what.layers.route && what.route != sg::RouteId::none) {
        const auto& r = in.at(what.route);
        for (const auto& b : in.beside_of(what.route)) whole(b.section, colour_beside, look::px(3.0f));
        for (const auto e : r.path)
            if (const auto it = edges_.find(e); it != edges_.end()) run(it->second, r.kind == sg::RouteKind::shunting ? colour_shunting : colour_train, look::px(5.0f));
        // Its switches as they lie for it, the flank ones ringed.
        const auto at_switch = [&](const sg::SwitchId sw) -> std::optional<ImVec2> {
            for (const auto e : {in.at(sw).stem, in.at(sw).plus, in.at(sw).minus})
                if (const auto it = e == sg::no_edge ? edges_.end() : edges_.find(e); it != edges_.end()) return near(in.edges[e].a == in.at(sw).node ? it->second.front() : it->second.back());
            return std::nullopt;
        };
        for (const auto& [sw, minus] : flanks_of(in, what.route))
            if (const auto p = at_switch(sw)) {
                list->AddCircle(*p, look::px(9.0f), colour_flank, 0, look::px(2.0f));
                tag(list, taken, {p->x, p->y - look::px(20.0f)}, trf("flank %s", lies(in, sw, minus).c_str()), colour_flank);
            }
        for (const auto& w : r.switches)
            if (!w.flank)
                if (const auto p = at_switch(w.sw)) tag(list, taken, {p->x, p->y - look::px(16.0f)}, lies(in, w.sw, w.minus), IM_COL32_WHITE);
    }
    if (what.layers.sections)
        for (const auto& [id, colour] : colour_)
            if (const auto place = place_of(id))
                if (const auto p = near(*place)) tag(list, taken, *p, in.at(id).name, section_colours[colour]);
}

void SignallingGround::draw_occupied(ImDrawList* list, const Picture& picture, const std::set<sg::SectionId>& occupied) const {
    if (!line_) return;
    for (const auto id : occupied)
        for (const auto e : line_->infra->at(id).edges)
            if (const auto it = edges_.find(e); it != edges_.end())
                for (std::size_t i = 0; i + 1 < it->second.size(); ++i) {
                    if (glm::distance(it->second[i], picture.eye) > seen_within) continue;
                    const auto a = picture.at(it->second[i]), b = picture.at(it->second[i + 1]);
                    if (a && b) list->AddLine(*a, *b, colour_occupied, look::px(6.0f));
                }
}

void SignallingGround::draw_on(ImDrawList* list, const diagram::Geometry& geometry, const std::map<std::uint32_t, std::vector<diagram::Point>>& shapes, const SignallingLook& what) const {
    if (!line_) return;
    const auto& in = *line_->infra;
    const auto whole = [&](const sg::SectionId id, const ImU32 colour, const float width) {
        for (const auto e : in.at(id).edges)
            if (const auto it = shapes.find(e); it != shapes.end())
                for (std::size_t i = 0; i + 1 < it->second.size(); ++i) list->AddLine(geometry.to_screen(it->second[i]), geometry.to_screen(it->second[i + 1]), colour, width);
    };
    const float line = std::max(2.0f, geometry.line);
    // Wide under what the route and the trains draw in their middle.
    if (what.layers.sections)
        for (const auto& [id, colour] : colour_)
            if (in.at(id).station == station_) whole(id, section_colours[colour] | IM_COL32_A_MASK, line + look::px(4.0f));
    if (what.section != sg::SectionId::none) whole(what.section, what.layers.sections ? IM_COL32_WHITE : look::u32(look::colour::accent_text), line + look::px(what.layers.sections ? 0.0f : 1.0f));
    // What stands and what is taken keeps its colour over the sections'.
    const auto over = [&](const std::uint32_t edge, const ImU32 colour, const float width) {
        if (const auto it = shapes.find(edge); it != shapes.end())
            for (std::size_t i = 0; i + 1 < it->second.size(); ++i) list->AddLine(geometry.to_screen(it->second[i]), geometry.to_screen(it->second[i + 1]), colour, width);
    };
    const auto stands = [&] {
        if (what.layers.sections && what.layers.occupied && what.occupied)
            for (const auto id : *what.occupied) whole(id, colour_occupied | IM_COL32_A_MASK, line);
    };
    if (!what.layers.route || what.route == sg::RouteId::none) return stands();
    if (what.layers.sections)
        for (const auto e : in.at(what.route).path) over(e, (in.at(what.route).kind == sg::RouteKind::shunting ? colour_shunting : colour_train) | IM_COL32_A_MASK, line);
    for (const auto& b : in.beside_of(what.route)) whole(b.section, colour_beside, line * 0.6f);
    stands();
    for (const auto& [sw, minus] : flanks_of(in, what.route))
        if (const auto it = geometry.switch_boxes.find(in.at(sw).number); in.at(sw).station == station_ && it != geometry.switch_boxes.end()) {
            const auto& box = it->second;
            list->AddRect({box.Min.x - look::px(3.0f), box.Min.y - look::px(3.0f)}, {box.Max.x + look::px(3.0f), box.Max.y + look::px(3.0f)}, colour_flank, look::px(3.0f), 0, look::px(1.5f));
        }
}

} // namespace openrts::editor
