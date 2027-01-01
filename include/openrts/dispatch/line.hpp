// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The ДНЦ's line (docs/native-signalling-implementation.md, "АРМ ДНЦ",
// sheets 20-24): the stations along the line as boxes with their tracks, who
// controls each, its modes and its request for control; the stretches between
// them with their tracks' block sections, block signals, directions and
// trains; what is chosen. A plain model: the console fills it from the state
// it mirrors, the plan's scenes read it from JSON5 ({kind: "line", …}), and
// draw_line() draws it.
//
// What the dispatcher does on it comes back as texts in Context::actions,
// "<id>" being LineView::id ("line" unless set):
//   <id>.select:station:<station>     a click on a station's box
//   <id>.select:stretch:<stretch>     a click between two stations
//   <id>.select:track:<stretch>:<track>   a click on a stretch's track
//   <id>.select:train:<number>        a click on a train's number
//   <id>.select:none                  a click beside everything: nothing is chosen (the train stays)
//   <id>.open:station:<station>       a double click: the station's diagram
//   <id>.open:train:<number>          a double click: the train's card
//   <id>.menu:station:<station>       the middle button: the object's menu
//   <id>.menu:stretch:<stretch>
//   <id>.menu:train:<number>
//   <id>.request:<station>            a click on a station's request for control
// <station> is LineStation::id (its name unless set), <stretch> is
// LineStretch::id (its index from the left, 0…, unless set).
//
// The view's own switches are applied by draw_line() itself when it meets them
// in Context::actions (a toolbar of common blocks drawn before the line sends
// them), and taken out of the list:
//   <id>.show:numbers   <id>.show:delays   <id>.show:signals    flip the switch
//   <id>.zoom:<text>    a number in the text is per cent ("150 %"), none: the window's width
//
// Where things were drawn goes to Context::rects (for menus and windows tied
// to them): "<id>:station:<station>", "<id>:stretch:<stretch>",
// "<id>:train:<number>", "<id>:request:<station>".

#include <openrts/core/json5.hpp>
#include <openrts/dispatch/blocks.hpp>

#include <cstdint>
#include <set>
#include <string>
#include <vector>

namespace openrts::dispatch {

// Who sets a station's routes.
enum class LineControl : std::uint8_t {
    dsp,        // a ДСП, autonomous control
    dnc,        // the ДНЦ, central control (ДЦ)
    automation, // the server's automation
    nobody,     // empty: nobody
};

struct LineTrain {
    std::string number;
    diagram::TrainKind kind = diagram::TrainKind::other;
    int dir = 0;       // on the screen: +1 to the right, -1 to the left; 0: its track's direction
    std::string delay; // "+5"; empty: on time
};

struct LineStationTrack {
    std::string name;              // "I", "II", "3", "4"
    bool main = true;              // runs through into the stretches; a side track lies beside the main ones
    bool occupied = false;         // with no train known; a train on it occupies it too
    std::vector<LineTrain> trains; // standing on it: their numbers under the track
};

struct LineStation {
    std::string id; // in actions and rects; empty: its name
    std::string name;
    double km = 0.0; // along the line
    LineControl control = LineControl::dsp;
    std::string who;                      // who holds it: «ДСП Берёзово», «ДНЦ участка»
    std::vector<Chip> modes;              // its modes in words: «автономное», «автодействие: главные», «поезда ждут»
    int routes = -1;                      // routes set now; below 0: not shown
    std::vector<LineStationTrack> tracks; // top to bottom
    std::string request;                  // a request for control shown at it: «просит ДЦ», «просит станцию»; empty: none
    bool nodata = false;                  // no data from the server: its tracks in that colour
};

struct LineBlockTrain {
    int block = 0; // the block section it is on, from the left, 0…
    LineTrain train;
};

struct LineStretchTrack {
    std::string name;                   // "I", "II"
    int dir = +1;                       // its direction now, on the screen: +1 to the right
    int normal_dir = +1;                // its usual one; set the other way, the arrow is amber
    std::set<int> occupied;             // block sections occupied with no train known, from the left, 0…
    std::vector<LineBlockTrain> trains; // the trains on it; each occupies its block section
    // The block signals' lights at the joints 1…blocks-1 from the left: "green", "yellow", "yellow_green", "red", "off".
    // Empty: worked out from the occupancy as a three-aspect automatic block.
    std::vector<std::string> lamps;
    std::string change;  // a change of direction asked for, in words (written under the stretch); empty: none
    bool nodata = false; // no data from the server
};

struct LineStretch {
    std::string id;                       // in actions and rects; empty: its index from the left
    int blocks = 4;                       // block sections of each track
    double km = 0.0;                      // its length; 0: not shown
    std::vector<LineStretchTrack> tracks; // top to bottom
};

enum class LinePickKind : std::uint8_t { none, station, stretch, track, train };

struct LinePick {
    LinePickKind kind = LinePickKind::none;
    std::string key;   // a station's or a stretch's id, a train's number
    std::string track; // a stretch's track (kind track)
    friend bool operator==(const LinePick&, const LinePick&) = default;
};

struct LineView {
    std::string id = "line";
    std::vector<LineStation> stations;  // left to right
    std::vector<LineStretch> stretches; // stretches[i] lies between stations[i] and stations[i + 1]
    LinePick selected;                  // the station, the stretch or the stretch's track chosen on the line
    std::string selected_train;         // the console's selected train: framed on every view
    bool train_numbers = true;
    bool delays = true;
    bool block_signals = true;
    float zoom = 1.0f; // 1: the whole line in the window's width; more: wider, scrolled sideways
    LinePick hovered;  // under the mouse at the last draw_line()
};

// The line at the cursor. size.x 0: the width left; size.y 0: as high as it
// needs. A click chooses (selected, selected_train) and is reported.
void draw_line(LineView& view, Context& context, ImVec2 size);
// The height draw_line() needs for this view in a window this wide.
[[nodiscard]] float line_height(const LineView& view, const Context& context, float width);
// The line's symbols in words, `columns` in a row (fewer in a narrow window).
// odd_dir: where odd trains run on the screen, +1 to the right.
void draw_line_legend(Context& context, int columns = 6, int odd_dir = +1);
// The height it takes in a window this wide.
[[nodiscard]] float line_legend_height(int columns, float width);

// A stretch's track before and after a change of its direction, side by
// side: the dialog of the change (sheet 22).
struct DirectionChange {
    std::string left; // the stations at the stretch's ends, as on the screen
    std::string right;
    int blocks = 4;
    int now = +1; // the direction now, on the screen
    int after = -1;
    int odd_dir = +1; // where odd trains run on the screen
};
void draw_direction_change(const DirectionChange& change, Context& context);

// From a scene (arm/demo/dnc-base.json5 has the line of sheets 20-24). As a
// block, `height` below 0 is the window's rest less that much, `width` its width:
//   {kind: "line", id, zoom, train_numbers, delays, block_signals, selected: ["station", "Берёзово"] |
//    ["stretch", 1] | ["track", 1, "I"], selected_train: "2406",
//    stations: [{name, id, km, control: "dsp|dc|auto|nobody", who, modes: [["text", "tone"]], routes, request, nodata,
//                tracks: ["4", {name: "II", main, occupied, train: {number, kind, dir, delay} | trains: […]}, "I", "3"]}],
//    stretches: [{id, blocks, km, tracks: [{name, dir, normal, occupied: [1], lamps: ["green", …], change, nodata,
//                 trains: [{block, number, kind, dir, delay}]}]}]}
// A station's track named in Roman numerals is a main one unless `main` says.
[[nodiscard]] LineView line_from(const core::json5::Value& value);
[[nodiscard]] DirectionChange direction_change_from(const core::json5::Value& value);

} // namespace openrts::dispatch
