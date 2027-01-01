// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Helpers shared by the blocks' sources (dispatch/src/blocks*.cpp).

#include <openrts/dispatch/blocks.hpp>

#include <string>
#include <string_view>

#include <imgui.h>
#include <imgui_internal.h>

namespace openrts::dispatch::detail {

// A font and the size it is drawn at.
struct Face {
    ImFont* font = nullptr;
    float size = 15.0f;
};

// "", bold, small, heading, title, sans, sans_bold, mono.
[[nodiscard]] Face face(const Context& context, std::string_view name);
[[nodiscard]] ImU32 text_colour(Tone tone, bool dim);
[[nodiscard]] ImVec2 text_size(const Face& f, const std::string& s, float wrap = 0.0f);
void text_at(ImDrawList* list, const Face& f, ImVec2 at, ImU32 colour, const std::string& s, float wrap = 0.0f);
// The diagram's icons and the status ones, by name.
void any_icon(ImDrawList* list, std::string_view name, ImVec2 centre, float size, ImU32 colour, ImU32 background);
// A pie of what is left: the plan's timers.
void countdown_at(ImDrawList* list, ImVec2 centre, float r, float fraction, ImU32 colour, ImU32 background);
void dashes(ImDrawList* list, ImVec2 a, ImVec2 b, ImU32 colour, float width, float dash, float gap);

} // namespace openrts::dispatch::detail
