// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// What the contact line's sources share (catenary_tools.cpp,
// catenary_masts.cpp): masts and wires in the picture, the window's rows.

#include "track_object_common.hpp"

#include <openrts/track/catenary.hpp>
#include <openrts/track/way.hpp>
#include <openrts/ui/look.hpp>

#include <imgui.h>

#include <algorithm>
#include <array>
#include <optional>
#include <span>
#include <utility>

#include <glm/geometric.hpp>
#include <glm/vec3.hpp>

namespace openrts::editor::catenary_common {

namespace look = ui::look;
using namespace objects_common;

inline constexpr ImU32 colour_edge = IM_COL32(8, 14, 22, 150);
inline constexpr ImU32 colour_bad = IM_COL32(228, 82, 72, 255);
inline constexpr ImU32 colour_white = IM_COL32(255, 255, 255, 255);
inline constexpr float label_share = 0.46f;     // the window's labels, of its width
inline constexpr double shown_within = 2500.0;  // m: a stretch's masts drawn this near the camera
inline constexpr double pole_over = 0.8;        // m: a mast's top over the messenger
inline constexpr float drag_pixels = 4.0f;      // the mouse moved this far with the button down is a drag
inline constexpr float pole_pixels = 8.0f;      // this near a mast takes it
inline constexpr double least_apart = 5.0;      // m: a mast put by hand from its neighbours

inline track::TrackSpot spot(const track::CatenarySupport& support) { return {support.track.id, support.path, support.distance}; }

// ---- The picture ----

struct Pole {
    glm::dvec3 foot{0.0}, top{0.0};
};
inline Pole pole_of(const track::CatenaryPost& post, const track::CatenaryForm& form) {
    const auto at = track::mast_place(post, form);
    return {at - glm::dvec3(0.0, 0.5, 0.0), at + glm::dvec3(0.0, form.height + form.drop + pole_over, 0.0)};
}

// How near the mouse is to a mast in the picture, pixels from its side (inside it, below zero).
inline float pixels_to(const Picture& picture, const Pole& pole, const ImVec2 mouse) {
    const auto a = picture.at(pole.foot), b = picture.at(pole.top);
    if (!a || !b) return 1e9f;
    const float x = b->x - a->x, y = b->y - a->y, square = x * x + y * y;
    const float t = square > 0.0f ? std::clamp(((mouse.x - a->x) * x + (mouse.y - a->y) * y) / square, 0.0f, 1.0f) : 0.0f;
    const float half = pixels_between(*a, *b) * 0.2f / static_cast<float>(pole.top.y - pole.foot.y); // of 0.4 m
    return pixels_between(mouse, {a->x + x * t, a->y + y * t}) - half;
}

inline void draw_segment(ImDrawList* list, const Picture& picture, const glm::dvec3& a, const glm::dvec3& b, const ImU32 colour, const float width) {
    const auto from = picture.at(a), to = picture.at(b);
    if (from && to) list->AddLine(*from, *to, colour, width);
}

// A mast as a column `metres` thick, a line at least from far off.
inline void draw_pole(ImDrawList* list, const Picture& picture, const Pole& pole, const ImU32 colour, const bool edge) {
    const auto a = picture.at(pole.foot), b = picture.at(pole.top);
    if (!a || !b) return;
    const float tall = pixels_between(*a, *b);
    const float width = std::clamp(tall * 0.4f / static_cast<float>(pole.top.y - pole.foot.y), 2.0f, 14.0f);
    if (edge) list->AddLine(*a, *b, colour_edge, width + 3.0f);
    list->AddLine(*a, *b, colour, width);
}

inline void draw_wires(ImDrawList* list, const Picture& picture, const std::span<const track::CatenaryPost> posts, const track::CatenaryForm& form, const ImU32 colour) {
    for (std::size_t i = 0; i + 1 < posts.size(); ++i) {
        const double away = (std::min)(glm::length(posts[i].pose.position - picture.eye), glm::length(posts[i + 1].pose.position - picture.eye));
        if (away > shown_within) continue;
        const auto span = track::catenary_span(posts[i], posts[i + 1], form);
        constexpr int parts = 24; // one end may be behind the camera
        for (const auto& wire : span.contact)
            for (int k = 0; k < parts && !wire.empty(); ++k)
                draw_segment(list, picture, glm::mix(wire.front(), wire.back(), k / double(parts)), glm::mix(wire.front(), wire.back(), (k + 1) / double(parts)),
                             colour, 1.8f);
        for (std::size_t k = 1; k < span.messenger.size(); ++k) draw_segment(list, picture, span.messenger[k - 1], span.messenger[k], colour, 1.8f);
        if (away < 300.0)
            for (const auto& dropper : span.droppers) draw_segment(list, picture, dropper[0], dropper[1], colour, 1.0f);
    }
}

// From the mast to where its wires are (an anchor's are on the mast).
inline void draw_bracket(ImDrawList* list, const Picture& picture, const track::CatenaryPost& post, const track::CatenaryForm& form, const ImU32 colour) {
    if (post.anchor) return;
    const auto messenger = track::messenger_place(post, form), contact = track::contact_place(post, form);
    auto at = track::mast_place(post, form);
    at.y = messenger.y;
    draw_segment(list, picture, at, messenger, colour, 1.8f);
    draw_segment(list, picture, messenger, contact, colour, 1.0f);
}

// A stretch not placed yet: its masts, brackets and wires.
inline void draw_line(ImDrawList* list, const Picture& picture, const std::span<const track::CatenaryPost> posts, const track::CatenaryForm& form,
                      const std::span<const std::size_t> bad) {
    draw_wires(list, picture, posts, form, colour_new);
    for (std::size_t i = 0; i < posts.size(); ++i) {
        if (glm::length(posts[i].pose.position - picture.eye) > shown_within) continue;
        const bool wrong = std::find(bad.begin(), bad.end(), i) != bad.end();
        const auto pole = pole_of(posts[i], form);
        draw_bracket(list, picture, posts[i], form, colour_new);
        draw_pole(list, picture, pole, wrong ? colour_bad : colour_new, true);
    }
}

inline void draw_end(ImDrawList* list, const ImVec2 at, const ImU32 colour, const bool held) {
    const float half = held ? 8.0f : 6.0f;
    list->AddRectFilled({at.x - half, at.y - half}, {at.x + half, at.y + half}, colour, 2.0f);
    list->AddRect({at.x - half, at.y - half}, {at.x + half, at.y + half}, colour_white, 2.0f, 0, 2.0f);
}

template <typename T, std::size_t n>
inline bool choice_row(const char* label, const char* id, const std::array<std::pair<const char*, T>, n>& words, T& value) {
    look::form_row(label);
    const char* now = words.front().first;
    for (const auto& [word, v] : words)
        if (v == value) now = word;
    bool given = false;
    if (ImGui::BeginCombo(id, now)) {
        for (const auto& [word, v] : words)
            if (ImGui::Selectable(word, v == value) && v != value) {
                value = v;
                given = true;
            }
        ImGui::EndCombo();
    }
    return given;
}

// A number given: Enter, a step, or the field left.
inline bool number_row(const char* label, const char* id, double& value, const double step, const double fast, const char* format) {
    const double was = value;
    look::form_row(label);
    ImGui::InputDouble(id, &value, step, fast, format);
    const bool given = ImGui::IsItemDeactivatedAfterEdit() || (ImGui::IsItemEdited() && !ImGui::IsItemActive());
    if (!given) value = was;
    return given && value != was;
}

} // namespace openrts::editor::catenary_common
