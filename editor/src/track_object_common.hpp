// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// What the Track objects tool's sources share (track_object_tools.cpp,
// track_speed_posts.cpp): the route's metres, MCP values, the picture's
// projection, colours, labels and rows.

#include <openrts/core/json5.hpp>
#include <openrts/editor/host.hpp>
#include <openrts/formats/route_world.hpp>
#include <openrts/mcp/endpoint.hpp>
#include <openrts/ui/layout.hpp>
#include <openrts/ui/text.hpp>

#include <imgui.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <numbers>
#include <optional>
#include <string>
#include <vector>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/vec3.hpp>

namespace openrts::editor::objects_common {

namespace json5 = core::json5;

inline constexpr double tile_size = formats::route_tile_size;
inline constexpr double pi = std::numbers::pi;
inline constexpr double degrees = pi / 180.0;
// A click this near an object on the track (pixels) takes it.
inline constexpr float pick_pixels = 12.0f;
// Objects on the track drawn this near the camera (m).
inline constexpr double drawn_within = 600.0;

inline constexpr ImU32 colour_marker = IM_COL32(255, 255, 255, 170);
inline constexpr ImU32 colour_chosen = IM_COL32(120, 200, 255, 240);
inline constexpr ImU32 colour_new = IM_COL32(255, 230, 120, 230);
inline constexpr ImU32 colour_way = IM_COL32(90, 230, 110, 240);
inline constexpr ImU32 colour_not_way = IM_COL32(240, 90, 80, 240);

// A placing tool's `track`: the track object the thing goes on (0: the nearest).
[[nodiscard]] inline std::uint64_t only_track(const json5::Value& args) {
    const auto* v = args.find("track");
    return v && v->is_number() && v->number > 0.0 ? static_cast<std::uint64_t>(v->number) : std::uint64_t{0};
}

[[nodiscard]] inline double number_of(const json5::Value* value, const double otherwise) {
    return value && value->is_number() ? value->number : otherwise;
}
[[nodiscard]] inline bool bool_of(const json5::Value* value, const bool otherwise) {
    return value && value->is_boolean() ? value->boolean : otherwise;
}
[[nodiscard]] inline std::string string_of(const json5::Value* value, std::string otherwise = {}) {
    return value && value->is_string() ? value->string : std::move(otherwise);
}

[[nodiscard]] inline glm::dvec3 route_metres(const formats::RoutePosition& place) {
    return {place.tile_x * tile_size + place.x, place.y, place.tile_z * tile_size + place.z};
}

[[nodiscard]] inline json5::Value place_value(const glm::dvec3& p) {
    const auto tx = static_cast<std::int32_t>(std::floor((p.x + tile_size * 0.5) / tile_size));
    const auto tz = static_cast<std::int32_t>(std::floor((p.z + tile_size * 0.5) / tile_size));
    return mcp::object_value({{"tile_x", mcp::number_value(tx)},
                              {"tile_z", mcp::number_value(tz)},
                              {"x", mcp::number_value(p.x - tx * tile_size)},
                              {"y", mcp::number_value(p.y)},
                              {"z", mcp::number_value(p.z - tz * tile_size)}});
}

[[nodiscard]] inline std::string lower(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

// A model's file name (its path's last part).
[[nodiscard]] inline std::string file_name(const std::string& path) { return path.substr(path.find_last_of("/\\") + 1); }

[[nodiscard]] inline glm::dvec3 forward_of(const double heading) { return {std::sin(heading), 0.0, std::cos(heading)}; }
[[nodiscard]] inline glm::dvec3 right_of(const double heading) { return {std::cos(heading), 0.0, -std::sin(heading)}; }

// A heading as TrSignalType's angle: radians from 0 to 2 pi.
[[nodiscard]] inline float signal_angle(double heading) {
    heading = std::fmod(heading, 2.0 * pi);
    if (heading < 0.0) heading += 2.0 * pi;
    return static_cast<float>(heading);
}

// Beside a place of the picture, all of it inside: wrapped when long, moved
// in from the right and the lower edge.
inline void label_at(ImDrawList* list, const ImVec2 at, const std::string& text) {
    if (text.empty()) return;
    const ImVec2 from = list->GetClipRectMin(), to = list->GetClipRectMax();
    const float wrap = std::max(std::min(ImGui::GetFontSize() * 24.0f, to.x - from.x - 12.0f), 1.0f);
    const ImVec2 size = ImGui::CalcTextSize(text.c_str(), nullptr, false, wrap);
    ImVec2 a{at.x + 16.0f, at.y + 16.0f};
    if (at.x >= from.x && at.x < to.x && at.y >= from.y && at.y < to.y) // a place out of the picture keeps its label out
        a = {std::max(std::min(a.x, to.x - size.x - 6.0f), from.x + 6.0f), std::max(std::min(a.y, to.y - size.y - 4.0f), from.y + 4.0f)};
    list->AddRectFilled({a.x - 4.0f, a.y - 2.0f}, {a.x + size.x + 4.0f, a.y + size.y + 2.0f}, IM_COL32(0, 0, 0, 170), 3.0f);
    list->AddText(nullptr, 0.0f, a, IM_COL32(255, 255, 255, 255), text.c_str(), nullptr, wrap);
}

// A label on its own row, then its field the whole width.
inline bool double_row(const char* label, const char* id, double& value, const double step, const double fast, const char* format) {
    ui::wrapped_text(label);
    ImGui::SetNextItemWidth(-FLT_MIN);
    return ImGui::InputDouble(id, &value, step, fast, format);
}

// The Edit picture's projection (TrackObjectTools::on_screen's), made once a frame.
struct Picture {
    glm::mat4 clip{1.0f};
    glm::dvec3 origin{0.0}, eye{0.0};
    ImVec2 pos{}, size{};

    [[nodiscard]] std::optional<ImVec2> at(const glm::dvec3& route) const {
        const glm::vec4 c = clip * glm::vec4(glm::vec3(route - origin), 1.0f);
        if (c.w <= 0.05f) return std::nullopt;
        const float x = c.x / c.w, y = c.y / c.w;
        if (std::abs(x) > 4.0f || std::abs(y) > 4.0f) return std::nullopt;
        return ImVec2{pos.x + (x + 1.0f) * 0.5f * size.x, pos.y + (1.0f - y) * 0.5f * size.y};
    }
    [[nodiscard]] bool shows(const glm::dvec3& route) const {
        const auto p = at(route);
        return p && p->x >= pos.x && p->y >= pos.y && p->x <= pos.x + size.x && p->y <= pos.y + size.y;
    }
};

inline float pixels_between(const ImVec2 a, const ImVec2 b) { return std::hypot(a.x - b.x, a.y - b.y); }
[[nodiscard]] inline Picture picture_of(const EditCamera& camera, const ImVec2 pos, const ImVec2 size) {
    Picture picture{.clip = glm::perspective(camera.fov, camera.aspect, 0.05f, 20000.0f) * camera.view,
                    .origin = route_metres(camera.origin),
                    .pos = pos,
                    .size = size};
    picture.eye = picture.origin + glm::dvec3(camera.eye);
    return picture;
}

inline std::string length_text(const double metres) { return metres < 1000.0 ? ui::trf("%.0f m", metres) : ui::trf("%.2f km", metres / 1000.0); }

// A text with its "%s" filled in, in order.
[[nodiscard]] inline std::string filled(const std::string& text, const std::vector<std::string>& arguments) {
    std::string out;
    std::size_t next = 0;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text.compare(i, 2, "%s") != 0) {
            out += text[i];
            continue;
        }
        if (next < arguments.size()) out += arguments[next++];
        ++i;
    }
    return out;
}

// A text field that gives its text when left or Enter is pressed.
inline bool text_field(const char* id, std::string& value) {
    char buffer[256];
    std::snprintf(buffer, sizeof buffer, "%s", value.c_str());
    bool given = ImGui::InputText(id, buffer, sizeof buffer, ImGuiInputTextFlags_EnterReturnsTrue);
    given = given || ImGui::IsItemDeactivatedAfterEdit();
    if (!given || value == buffer) return false;
    value = buffer;
    return true;
}

// ... its label on its own row over it.
inline bool text_row(const char* label, const char* id, std::string& value) {
    ui::wrapped_text(label);
    ImGui::SetNextItemWidth(-FLT_MIN);
    return text_field(id, value);
}

// A model's file: typed, or dragged from the Assets window. True: given
// (typed and left, Enter, or dropped).
inline bool model_field(const char* id, const char* hint, std::string& value) {
    char buffer[260];
    std::snprintf(buffer, sizeof buffer, "%s", value.c_str());
    ImGui::SetNextItemWidth(-FLT_MIN);
    bool given = false;
    if (ImGui::InputTextWithHint(id, hint, buffer, sizeof buffer, ImGuiInputTextFlags_EnterReturnsTrue)) given = true;
    if (ImGui::IsItemDeactivatedAfterEdit()) given = true;
    if (given) value = buffer;
    if (ImGui::BeginDragDropTarget()) {
        if (const auto* payload = ImGui::AcceptDragDropPayload("OPENRTS_ASSET")) {
            value.assign(static_cast<const char*>(payload->Data), static_cast<std::size_t>(payload->DataSize));
            given = true;
        }
        ImGui::EndDragDropTarget();
    }
    return given;
}

} // namespace openrts::editor::objects_common
