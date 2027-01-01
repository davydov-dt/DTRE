// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <imgui.h>

#include <openrts/formats/route_world.hpp>
#include <openrts/simulation/signals.hpp>
#include <openrts/trackmap/label_layout.hpp>
#include <openrts/simulation/track_network.hpp>
#include <openrts/simulation/train_route.hpp>

// The map of a route's track from above (RTS's track control, 0x549A60, and
// its server's console map; docs/reverse/dispatcher.md): the real track,
// junctions, signals with their names, platforms, sidings and stations,
// with the trains, lines and marks its owner gives each frame. It draws in
// an ImGui window (wheel zooms, right drag pans), shows tooltips on signals
// and platforms, and tells its owner what was clicked; the viewer's Track
// control and the server's window build their panels and menus on it.
namespace openrts::trackmap {

// A signal's aspect (RTS's SIGASP_*) as the map and the line profile colour
// it, one palette (2026-12-13: the console showed RESTRICTING yellow, the
// profile white): red STOP and STOP_AND_PROCEED, white RESTRICTING, yellow
// the approaches, green the clears; grey a head that lights nothing (`dark`)
// or an aspect unknown.
[[nodiscard]] ImU32 signal_aspect_colour(int aspect, bool dark = false);

// A train: its cars, front and rear, and how it is drawn.
struct MapTrain {
    std::uint64_t id{};
    std::string label; // by its driver's car (label_car), else by its head
    // The car its driver sits in (the nick by him, 2026-12-20: it stood at
    // the first car's end whatever the train's head); SIZE_MAX not known.
    std::size_t label_car = SIZE_MAX;
    ImU32 colour{};
    bool derailed = false;
    // It runs rear first (driven from its rear cab, 2026-11-28): the arrow at
    // its last car, pointing past it.
    bool rear_first = false;
    std::vector<std::pair<simulation::TrackPoint, simulation::TrackPoint>> cars; // front, rear
    // By car: a locomotive, drawn with a red core, so a train pushed from
    // behind shows its engine at the rear and its arrow at the cars ahead
    // (2026-12-12: the arrow was taken for the engine; 2026-12-13 red, a
    // dark core was hard to see). Shorter: none marked.
    std::vector<bool> engines;
};

// An arrow just ahead of `front`, pointing away from `rear`: the way a
// train faces. The map's trains have one, a consist being placed too.
void draw_direction_arrow(ImDrawList* draw, ImVec2 front, ImVec2 rear, ImU32 fill, ImU32 outline, float size);

// A line over the track (a route, a path, the wire).
struct MapLine {
    std::vector<simulation::TrackPoint> points;
    ImU32 colour{};
    float width = 3.0f;
    // A route's (laid, a station route, waiting, being set): over the
    // junctions and signals too, under the platforms and sidings only (the
    // dispatcher's map was a mash of junctions and signals over the routes,
    // 2026-11-29). Else (the wire) under the junctions and signals.
    bool over = false;
};

// A mark: a disc with a letter, or a ring.
struct MapMark {
    simulation::TrackPoint at;
    ImU32 colour{};
    std::string letter;
    ImU32 letter_colour{};
    float radius = 7.0f;
    bool ring = false;
};

// The names on the map are kept apart (2026-12-21, testers: a big route's
// trains' and stations' names piled up; label_layout.hpp): each is moved
// round its thing when its own place is taken (a thin line back to it when
// it stands off), the least important left out when there is no room, by
// these (a station's own plus its platform items, up to 99 more).
namespace label_priority {
inline constexpr int selected_train = 1000;
inline constexpr int edited = 900; // the owner's shape being edited
inline constexpr int train = 800;
inline constexpr int station = 600;
inline constexpr int platform = 400;
inline constexpr int siding = 300;
inline constexpr int signal = 200;
inline constexpr int owner = 100; // the owner's (a radio zone's)
} // namespace label_priority

// A name of the owner's (a radio zone's), put among the map's own: its
// text's upper left corner at `at` (its own place), else round it.
struct MapLabel {
    simulation::TrackPoint at;
    std::string text;
    ImU32 colour{};
    int priority = label_priority::owner;
};

enum class PickKind : std::uint8_t { none, train, junction, signal, track, retarder };

// What is under the cursor.
struct Pick {
    PickKind kind = PickKind::none;
    std::uint64_t train{};
    std::uint32_t junction{};
    std::uint32_t signal{}; // signal object
    std::uint32_t retarder{}, retarder_point{}; // a track retarder's point (its ref ID, its index)
    simulation::TrackLocation location; // track
    double x{}, z{};                    // route metres at the cursor
};

// What the map shows of the route.
struct Layers {
    bool signals = true;
    bool platforms = true;
    bool sidings = true;
    bool station_names = true;
    bool signal_names = true;
    // The signal names' size against the map's (2.5 m tall, at most 16 px),
    // and on white plates (testers 2026-12-12: small, unseen zoomed out).
    float signal_name_scale = 1.5f;
    bool signal_name_plates = true;
    bool junction_ids = false;
    bool retarders = true; // the hump's track retarders (their points, each one's setting)
};

class TrackMap {
public:
    TrackMap(const simulation::TrackNetwork& network, formats::RoutePosition origin);

    Layers layers;
    // The view turned by quarter turns (0..3), clockwise on the screen.
    int rotation = 0;
    // What this frame shows besides the route, given before draw().
    std::vector<MapTrain> trains;
    std::vector<MapLine> lines; // over the track, under the junctions and signals
    std::vector<MapMark> marks; // under the trains
    std::vector<MapLabel> labels; // put with the map's names
    std::uint64_t selected_train = 0;
    std::optional<std::uint32_t> selected_signal;
    // A signal object's name ("литера"), and more lines for its tooltip.
    std::function<std::string(std::uint32_t object)> signal_name;
    // A head's name (its TDB item's in the route database). A signal with
    // heads of both ways (a shunting signal and the other way's white marker
    // on one mast: two signals on rts_server.exe's console) is drawn as two
    // squares, each in the colour of its own heads; given this, each name
    // stands by the track of the heads it belongs to, else the object's name
    // by its first head's.
    std::function<std::string(std::uint32_t head)> signal_head_name;
    std::function<std::vector<std::string>(std::uint32_t object)> signal_notes;
    // The owner's own drawing, after the map's layers, in its clip.
    std::function<void(ImDrawList*)> overlay;
    // A left drag up or down on a track retarder's point sets it (0..100 %;
    // the owner applies Frame::retarder): a dispatcher's map.
    bool retarders_editable = false;

    struct Frame {
        bool hovered = false; // the cursor is on the map
        bool active = false;  // a button is held on it
        ImVec2 mouse;
        std::optional<Pick> left_click;  // pressed this frame
        std::optional<Pick> right_click; // released without a drag: a menu
        // A track retarder's point being dragged: its new setting (%),
        // `done` as the button is let go.
        struct RetarderSetting {
            std::uint32_t retarder{}, point{};
            float setting{};
            bool done = false;
        };
        std::optional<RetarderSetting> retarder;
    };
    // Draws the map in the current ImGui window's free region. `quiet`: no
    // tooltips (a menu of the owner's is open).
    Frame draw(const simulation::SignalSystem* signals, bool quiet = false);

    // The view: the route point at its centre and pixels per metre.
    [[nodiscard]] double centre_x() const noexcept { return centre_x_; }
    [[nodiscard]] double centre_z() const noexcept { return centre_z_; }
    [[nodiscard]] double scale() const noexcept { return scale_; }
    void centre(double x, double z) noexcept;
    // Pixels per metre (a view kept when the map is made again).
    void set_scale(double scale) noexcept { scale_ = scale; }
    // Centred on a point, zoomed in to at least `min_scale`.
    void centre_on(const simulation::TrackPoint& point, double min_scale = 0.0);
    // Every one of `points` on the map: unchanged when they all are,
    // else centred on them and zoomed out (or in, to `max_scale` at most)
    // until they fit with a margin.
    void fit(const std::vector<simulation::TrackPoint>& points, double max_scale = 1.5);
    // The route's stations, in the order the TDB names them.
    [[nodiscard]] std::vector<std::string> station_names() const;
    // Centred on a station's platforms, zoomed in to `max_scale` at most.
    bool focus_station(const std::string& name, double max_scale = 2.0);

    // Route metres against the origin of a point.
    [[nodiscard]] double world_x(const simulation::TrackPoint& point) const;
    [[nodiscard]] double world_z(const simulation::TrackPoint& point) const;
    // Where a point is on the screen (as last drawn).
    [[nodiscard]] ImVec2 screen(const simulation::TrackPoint& point) const;
    [[nodiscard]] ImVec2 screen(double x, double z) const;
    // What is under a screen point: a train, a junction, a signal, else the
    // track within 12 px.
    [[nodiscard]] Pick pick(ImVec2 mouse, const simulation::SignalSystem* signals) const;
    // The track point nearest to a screen point within `reach` px.
    [[nodiscard]] std::optional<simulation::TrackLocation> nearest_track(ImVec2 mouse, double reach) const;
    // Points along a stretch of a vector node, every 10 m.
    [[nodiscard]] std::vector<simulation::TrackPoint> along(std::uint32_t node, double from, double to) const;
    // Points along a route leg between leg distances `from` and `to`.
    [[nodiscard]] std::vector<simulation::TrackPoint> along(const simulation::RouteLeg& leg, double from, double to) const;

    [[nodiscard]] const formats::RoutePosition& origin() const noexcept { return origin_; }
    [[nodiscard]] const simulation::TrackNetwork& network() const noexcept { return *network_; }
    // The names as the last frame put them (in the order they were met:
    // signals, platforms and sidings, stations, trains, the owner's).
    [[nodiscard]] const LabelLayout& label_layout() const noexcept { return layout_; }

private:
    struct Line {
        std::uint32_t node{};
        std::vector<double> x, z, offset; // samples along the node, route metres
        double min_x{}, max_x{}, min_z{}, max_z{};
    };
    // Platforms and sidings: the stretch of track between their two ends.
    struct Place {
        bool platform = true;
        std::string name;
        std::vector<double> x, z; // route metres along the track
        double length{};          // m between its two ends
    };
    // Station names (RTS 0x555624): every platform item counted under its
    // station's name, the label at the middle of them.
    struct Station {
        std::string name;
        double x{}, z{};
        std::uint32_t items{};
        std::vector<simulation::TrackPoint> points; // its platform items
    };
    void build_lines();
    void build_places();
    void hover_tooltip(ImVec2 mouse, const simulation::SignalSystem* signals) const;
    [[nodiscard]] std::pair<double, double> unproject(ImVec2 mouse) const;
    // The track retarder's point within `reach` px of a screen point (an
    // index in Retarders::points()).
    [[nodiscard]] std::optional<std::size_t> retarder_at(ImVec2 mouse, double reach) const;
    void draw_retarders(ImDrawList* draw, ImVec2 corner, ImVec2 far_corner) const;
    // The names of a frame: gathered as the layers are drawn, put apart
    // (layout_) and drawn over them all.
    struct PendingLabel {
        std::string text;
        ImFont* font = nullptr;
        float size{};
        ImU32 colour{}, plate{};
        ImVec2 anchor;      // its thing's point
        ImVec2 text_size;   // laid flat
        std::uint32_t standing_off{}; // its places from this one on stand off: a line back to `anchor`
    };
    // A level name by `anchor`: its own place a corner `gap_x`, `gap_y` px
    // off it (upper right, else lower right), then the others, above and
    // below it, then the same farther off.
    void level_label(std::uint64_t key, int priority, ImVec2 anchor, float gap_x, float gap_y, bool lower, std::string_view text, ImFont* font,
                     float size, ImU32 colour);
    // A name along a track at `anchor` (the track's way on the screen
    // `along`; the text turned so it never reads upside down), `side` px off
    // the line on the side of `towards` (none: above it as it reads),
    // centred on the anchor or starting at it: its own place, the other
    // side, moved along by its length either way, then the same farther off.
    void track_label(std::uint64_t key, int priority, ImVec2 anchor, ImVec2 along, std::optional<ImVec2> towards, float side, bool centred,
                     std::string_view text, float size, ImU32 colour, ImU32 plate);
    void draw_labels(ImDrawList* draw);
    std::vector<PendingLabel> pending_;
    std::size_t pending_count_ = 0;
    LabelLayout layout_;
    std::vector<LabelBox> places_scratch_;

    const simulation::TrackNetwork* network_;
    formats::RoutePosition origin_;
    std::vector<Line> lines_;
    std::vector<Place> places_;
    std::vector<Station> stations_;
    double centre_x_ = 0.0, centre_z_ = 0.0, scale_ = 0.25;
    float canvas_x_ = 0.0f, canvas_y_ = 0.0f, canvas_w_ = 1.0f, canvas_h_ = 1.0f;
    float drag_ = 0.0f;
    // A retarder's point held by a left drag: its index in points(), the
    // setting and the cursor's height as it was pressed.
    struct RetarderDrag {
        std::size_t point{};
        float start{};
        float press_y{};
        float last{};
    };
    std::optional<RetarderDrag> retarder_drag_;
};

} // namespace openrts::trackmap
