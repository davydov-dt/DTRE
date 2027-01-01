// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Drawing a station's diagram with its live state into an ImGui draw list
// (docs/native-signalling-implementation.md, "The diagram"; openrts_diagram_ui).
// The `arm` style: the colours of a dispatcher among the testers
// (2026-12-13): a train route green, a shunting route yellow, occupied red,
// free grey; insulated joints white strokes across the track; switches with
// their normal position's stroke and their number at it; micro-signals with
// every lens of the signal, the lit ones in their colours («Розжиг
// настоящий»). The screens of the plan (docs/images/signalling) are drawn by
// this code in openrts-arm --demo.

#include <openrts/diagram/layout.hpp>

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include <imgui.h>
#include <imgui_internal.h>

namespace openrts::diagram {

enum class SwitchPosition : std::uint8_t { plus, minus, moving, no_control, trailed };

struct SwitchState {
    SwitchPosition position = SwitchPosition::plus;
    bool in_route = false; // locked by a route (no sign of its own: the route's band)
    bool blocked = false;  // locked by the ДСП: an empty red square on its point
    bool local = false;    // under local control: a key by its number
    bool shared = false;   // on the edge of two areas of control
};

// A signal's indication, as its lenses light.
enum class Aspect : std::uint8_t {
    red,
    yellow,
    two_yellow,
    green,
    green_flashing,
    yellow_flashing,
    yellow_flashing_yellow,
    white,
    blue,
    invitation, // red and the lunar white flashing
    off,
    unknown, // no data from the server
    // A departure onto the wrong track: the lunar white beside the yellow or the green.
    yellow_white,
    green_white,
    two_yellow_white,
    yellow_flashing_yellow_white,
    three_yellow, // a reception onto a part of a track, up to the signal that divides it
    yellow_green, // a four-aspect block: two blocks are free
};

struct SignalState {
    std::optional<Aspect> aspect; // none: closed (red; a shunting signal blue, a block signal green)
    bool blocked = false;
    std::string track; // a group signal open for a train from this track: its number, green past the head
};

struct RouteState {
    bool shunting = false;
    std::vector<Point> path;
};

enum class TrainKind : std::uint8_t { passenger, freight, suburban, shunting, other };

struct TrainTag {
    std::string number;
    std::string section;
    int dir = 0; // +1 right, -1 left, 0 none
    TrainKind kind = TrainKind::other;
    std::optional<double> x; // along the section's row; else its middle
    int side = 0;            // 0 on the track, -1 above it, +1 below it
    std::string delay;
    bool selected = false;
    bool occupies = true; // its section counts as occupied
};

struct Release {
    std::string left; // "2:41"
    float fraction = 0.5f;
    bool timer = true;       // false: the section only striped (one timer for a route's sections is enough)
    std::optional<Point> at; // the timer's place in grid units; none: the section's middle
};

enum class PickKind : std::uint8_t { signal, switch_, section, train, variant, crossing }; // crossing: `key` is LevelCrossing::id

struct Pick {
    PickKind kind = PickKind::signal;
    std::string key;
    friend bool operator==(const Pick&, const Pick&) = default;
};

// The control lamp of a stretch's track, an arrow over it (a dispatcher among the testers, 2026-12-25):
// green while it is free and runs from the station, yellow while it runs to it, red with a train on it
// whichever way it runs, flashing while the direction changes.
struct StretchControl {
    int dir = +1; // on the diagram
    bool receiving = true;
    bool busy = false;
    bool changing = false;
    bool idle = false; // a semi-automatic block with no consent either way: dark
};

// A variant button («В4», signalling/variants.hpp): a small white dot with its name beside the piece of
// track its ways run over. One that is not open is not under the mouse: a click there is the track's, as if
// it were not drawn.
struct VariantDot {
    std::string name;
    std::vector<Point> at; // that piece as the diagram draws it, end to end
    bool open = false;     // it can be pressed now
    bool lit = false;      // with the light-blue frame of a route's possible ends
};

struct LiveState {
    std::map<std::string, SwitchState, std::less<>> switches; // missing: plus, or as its route sets it
    std::map<std::string, SignalState, std::less<>> signals;
    std::set<std::string, std::less<>> occupied;
    std::set<std::string, std::less<>> nodata;
    bool nodata_all = false;
    std::vector<RouteState> routes;
    std::vector<RouteState> queued;
    std::vector<RouteState> preview;
    std::vector<TrainTag> trains;
    std::map<std::string, Release, std::less<>> release;
    // A stretch's track's direction now ("left"/"right" -> "I"/"II" -> +1/-1).
    std::map<std::string, std::map<std::string, int, std::less<>>, std::less<>> stretch_dir;
    std::map<std::string, StretchControl, std::less<>> stretch_controls; // by the block it stands over
    std::vector<Pick> selected;
    std::set<std::string, std::less<>> candidate_signals;
    std::set<std::string, std::less<>> candidate_tracks; // sections of possible route ends
    std::vector<Point> foul_joints;                      // out-of-gauge joints: red
    std::vector<VariantDot> variants;
    CrossingStates crossings; // the level crossings closing and closed

    // Sets the switches of a route (as the interlocking reports them).
    void set_route(const RouteDef& route);
};

// The control's colour now (`lit`: the flashing's phase), and its arrow round `centre`, `length` px long.
[[nodiscard]] ImU32 control_colour(const StretchControl& control, bool lit);
void draw_control_arrow(ImDrawList* list, ImVec2 centre, float length, int dir, ImU32 colour);

enum class Style : std::uint8_t { arm, relay };

// The diagram's fonts (Arial and Consolas at a few sizes), added to the
// current ImGui atlas by add_fonts(); text is drawn at the size the scale
// wants from the nearest one.
struct Fonts {
    ImFont* sans = nullptr;
    ImFont* sans_bold = nullptr;
    ImFont* mono_bold = nullptr;
};
// Into the current ImGui context's atlas (after ui::load_fonts()); returns
// the fonts (null members where no file was found: ImGui's default is used).
Fonts add_fonts();
// The one of add_fonts()'s plain faces whose size is nearest: text of other sizes stays sharp near it.
[[nodiscard]] ImFont* sans_font(float size);

struct DrawOptions {
    // The window onto the grid (x0, y0, x1, y1); empty: the layout's view.
    std::optional<std::array<double, 4>> view;
    // The rows and the columns apart, in the drawing's units (the unit sizes
    // the lamps, the texts and the line): 1 and 1 a square grid.
    float yscale = 1.0f;
    float xscale = 1.0f;
    Style style = Style::arm;
    bool section_names = true;
    bool track_numbers = true;
    bool stretches = true;  // the neighbours' names
    bool platforms = true;
    bool stretch_arrows = true; // the ДСП's console: arrows, no block signals (the author's views: false)
    bool train_numbers = true;
    // A still picture (the plan's images, --capture): flashing lenses ringed
    // and lit, not blinking.
    bool still = false;
    double time = 0.0; // seconds, for blinking
    ImU32 background = IM_COL32(15, 15, 15, 255);
    const Fonts* fonts = nullptr;
};

struct Interaction {
    std::optional<Pick> hovered;
    std::optional<Pick> clicked;
    std::optional<Pick> right_clicked;
    std::optional<Pick> middle_clicked; // the object's menu (the dispatcher among the testers: the right button only confirms)
};

// Where the diagram drew things (screen px), for callouts, frames and menus.
struct Geometry {
    ImVec2 origin;
    float unit = 1.0f;  // px per grid unit across
    float unit_y = 1.0f;
    float glyph = 1.0f; // the unit its lamps and texts are sized by, px (unit / the options' xscale)
    float line = 4.0f;  // the track's width, px
    std::map<std::string, ImRect, std::less<>> signal_boxes;
    std::map<std::string, ImRect, std::less<>> switch_boxes;
    std::map<std::string, ImRect, std::less<>> train_boxes;
    std::map<std::string, ImRect, std::less<>> variant_boxes; // the dot with its name
    std::map<std::string, ImRect, std::less<>> variant_names; // the letters alone, without the dots
    std::map<std::string, ImRect, std::less<>> variant_dots;  // the dots alone
    std::map<std::string, std::array<ImVec2, 2>, std::less<>> variant_leaders; // from the track to a dot that needs it
    std::vector<ImRect> names; // the other names on the diagram and the signals, as drawn: what the buttons keep off
    std::vector<ImRect> crossing_names; // of them, the level crossings' words
    std::vector<ImRect> crossing_roads; // the level crossings' roads: a box a piece, between two tracks or at an end
    std::map<std::string, std::vector<ImRect>, std::less<>> crossing_boxes; // by LevelCrossing::id: its road's and its word's
    [[nodiscard]] ImVec2 to_screen(Point p) const noexcept {
        return {origin.x + static_cast<float>(p.x) * unit, origin.y - static_cast<float>(p.y) * unit_y};
    }
};

// Draws the layout in `rect` (screen px; clipped to it), scaled to fit the
// view. Mouse picks are reported in `interaction` when the rect is hovered.
Geometry draw(ImDrawList* list, const ImRect& rect, const Layout& layout, const LiveState& state, const DrawOptions& options,
              Interaction* interaction = nullptr);

// An object's box on the drawn diagram (a signal with its name, a switch's
// point, a train's badge, a section's tracks), for frames, callouts and menus.
[[nodiscard]] std::optional<ImRect> object_box(const Layout& layout, const Geometry& geometry, const Pick& pick);

// --- Pieces the consoles draw beside the diagram, in its style.

// A train's number in a frame of its kind's colour with its direction's
// triangle and its delay, centred on `at` (or its top left corner there).
// Returns its box.
ImRect draw_train_badge(ImDrawList* list, ImVec2 at, const TrainTag& train, const Fonts* fonts, float size, ImU32 background,
                        bool dimmed = false, bool top_left = false);
// The size draw_train_badge() gives this train's badge.
[[nodiscard]] ImVec2 train_badge_size(const TrainTag& train, float size);
// A signal head as on site, lenses top to bottom; lit and flashing ones by
// index; optional texts to the right. A flashing lens is lit while
// `flash_lit`; in a still picture it is lit and ringed. Returns its box.
ImRect draw_signal_head(ImDrawList* list, ImVec2 top_left, std::string_view lenses, const std::set<int>& lit, float radius,
                        const std::vector<std::string>& texts = {}, ImFont* font = nullptr, ImU32 text_lit = IM_COL32_WHITE,
                        ImU32 text_dark = IM_COL32(128, 128, 128, 255), const std::set<int>& flashing = {}, bool flash_lit = true,
                        bool still = false);
// Small vector icons: "lock", "key", "cross", "bell", "shared".
void draw_icon(ImDrawList* list, std::string_view name, ImVec2 centre, float size, ImU32 colour, ImU32 background);
// The lit and flashing lenses of an aspect on a set of lenses.
void aspect_lenses(Aspect aspect, std::string_view lenses, std::set<int>& lit, std::set<int>& flashing);

[[nodiscard]] std::optional<Aspect> aspect_from(std::string_view key) noexcept;   // "R", "YY", "Gf", ...
[[nodiscard]] std::optional<SwitchPosition> switch_position_from(std::string_view key) noexcept;
[[nodiscard]] std::optional<TrainKind> train_kind_from(std::string_view key) noexcept;

// The style's colours by meaning (route, occupied, lamp_red, pass, ok, ...).
[[nodiscard]] ImU32 colour(std::string_view meaning) noexcept;
[[nodiscard]] ImU32 mix(ImU32 a, ImU32 b, float t) noexcept;

} // namespace openrts::diagram
