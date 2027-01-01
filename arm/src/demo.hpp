// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// openrts-arm --demo: the plan's screens (docs/images/signalling) drawn by
// the consoles' real windows (dispatch/) from scenes, JSON5 files beside the
// program (arm/demo: one per sheet, and the stations' layouts).
//
// A scene's keys (the blocks' own are listed in dispatch/src/blocks_json.cpp):
//   sheet, title, caption        the plate along the bottom
//   layout                       "dsp" (the ДСП's console: commands, station, object, queue, journal),
//                                "panels" (only the scene's own windows, placed by `dock`), "legend" (screen 17)
//   station                      the layout's file (berezovo.layout.json5); stations: {name: file} for more of them
//   window_title, area, status   the program's title, the menu bar's right, the status line
//   menu: ["Файл", …]            the menu bar's names when not the ДСП's; no_menu, no_status: true: neither drawn
//                                (the windows have their own: blocks os_title, menu_bar, status_line)
//   commands, mode, mode_hint    the command bar; commands_disabled: true, mode_tone: "error" (no connection)
//   tabs_add: {station: ["id"], right: […], queue: […], journal: […]}, sizes: {right: 404, bottom: 296}
//                                more tabs in the ДСП's console's nodes (the ids of `windows`), the nodes' sizes
//   tabs, yscale, control, bell, chips, cells, state, legend
//   hint: {text, lead, tone, items}, overlays: […]      the station window's strip and what is drawn over the diagram
//   object, objects              the chosen object's panel: {object, title, chip, blocks} (or the older properties, …)
//   queue, queue_selected, date, journal, journal_selected, responsible
//   windows: [{id, title, blocks, no_scroll, no_padding, close}]   windows of blocks; an id of the console's own window
//                                (object, train, stretch, queue, automation, journal, responsible) takes its place
//   dock: <node>                 a node: ["id", …] (windows in tabs) or {split: "left|right|up|down", size (px of
//                                1920×1080) | ratio, a: <the part split off>, b: <the rest>, no_tab_bar}
//   front: ["id", …]             the tabs shown (by default the first of each node); the first one is focused
//   floats: [{id, title, right, close, collapse, rect: [x, y, w, h], blocks | menu, modal, no_title,
//             at: {object | block, corner, dx, dy, anchor}}]
//                                right: text at the title's right; close: false: no cross; collapse: true: the triangle
//                                windows over the console: dialogs (modal: what is behind is dimmed), menus;
//                                a float's own box is the block "float:<id>" for the ones after it
//   marks: [{n, at: [x, y] | block: "id" | object: […], corner, dx, dy, text}]   the plan's numbered marks;
//                                {cursor: true, …}: the mouse pointer there
//   dim: 0.6                     what is behind the floats darkened
//   base: "dsp-base.json5"       another file's keys under this scene's own
//   command: "Маневровый"        the command of the bar that is chosen

#include <openrts/diagram/layout.hpp>
#include <openrts/dispatch/console.hpp>

#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace openrts::arm {

struct DemoTab {
    dispatch::StationTab tab;
    std::string picture; // the plan's picture of a view not drawn in ImGui yet
};

struct PanelWindow {
    std::string id;
    std::string title;
    std::vector<dispatch::Block> blocks;
    bool no_scroll = false;
    bool no_padding = false;
    bool close = false; // a close cross on its tab (a document's tab of the editor)
    bool open = true;
};

// Where something stands: a point of the 1920×1080 picture, a diagram's
// object or a block (by its id), moved by (dx, dy).
struct Place {
    std::optional<ImVec2> at;
    std::optional<diagram::Pick> object;
    std::string diagram; // the diagram block's id; empty: the station window's
    std::string block;
    std::string corner = "br";
    float dx = 0.0f;
    float dy = 0.0f;
    std::string anchor; // a float's: "rt" puts its right top corner there (by default its left top)
};

struct FloatWindow {
    std::string id;
    std::string title;
    Place place;
    float width = 0.0f; // 0: as its content needs
    float height = 0.0f;
    bool modal = false;
    bool no_title = false;
    std::string right;     // at the right of its title bar, before the cross
    bool close = true;     // a close cross
    bool collapse = false; // a triangle that folds it
    bool open = true;
    std::vector<dispatch::Block> blocks;
    std::optional<dispatch::Menu> menu;
};

struct DockNode {
    std::string split; // empty: a leaf
    float size = 0.0f;
    float ratio = 0.0f;
    std::unique_ptr<DockNode> a;
    std::unique_ptr<DockNode> b;
    std::vector<std::string> windows;
    bool no_tab_bar = false;
};

struct Mark {
    int number = 0;
    Place place;
    std::string text;
    bool cursor = false; // the mouse pointer, no number
};

struct Scene {
    std::string sheet;   // "01"
    std::string title;   // the caption's title
    std::string caption; // what the sheet shows
    std::string layout;  // the windows' layout: "dsp", "panels" or "legend"
    diagram::Layout station;
    std::map<std::string, diagram::Layout, std::less<>> stations; // the others, by name
    dispatch::Console console;
    std::vector<DemoTab> tabs; // the station window's tabs past the first
    std::vector<std::string> menu;
    std::vector<PanelWindow> windows;
    std::vector<FloatWindow> floats;
    std::unique_ptr<DockNode> dock;
    std::vector<std::string> front;
    std::vector<Mark> marks;
    float dim = 0.0f; // what is behind the floats darkened by this much
    bool no_menu = false;   // no menu bar of the whole picture (its windows draw their own: sheet 47)
    bool no_status = false; // no status line of the whole picture
};

struct SceneResult {
    std::optional<Scene> scene;
    std::string error;
};

// The folder of the scenes: arm-demo beside the program.
[[nodiscard]] std::filesystem::path demo_folder();
// The sheets there ("01", "17"), from the files' names (NN-*.json5).
[[nodiscard]] std::vector<std::string> demo_sheets(const std::filesystem::path& folder);
[[nodiscard]] SceneResult load_scene(const std::filesystem::path& folder, const std::string& sheet);

// One frame of a scene: the menu bar, the caption (when shown), the status
// line, the dock space with the scene's windows (laid out on its first
// frames). Returns false when the window should close.
class DemoView {
public:
    DemoView(Scene scene, dispatch::Fonts fonts, bool caption);
    bool frame(double time, bool still);
    [[nodiscard]] const Scene& scene() const noexcept { return scene_; }

private:
    struct Shown {
        std::string id;
        std::string name; // "title###id"
    };
    void lay_out(unsigned int dockspace);
    void lay_out_legend(unsigned int dockspace);
    void build(const DockNode& node, unsigned int id, ImVec2 size);
    float caption_bar();
    bool menu_bar();
    [[nodiscard]] std::string name_of(const std::string& id) const;
    void window(const std::string& id, double time, bool still);
    void float_window(FloatWindow& w);
    [[nodiscard]] std::optional<ImVec2> point_of(const Place& place) const;

    Scene scene_;
    dispatch::Fonts fonts_;
    dispatch::Context context_;
    bool caption_ = true;
    int frames_ = 0;
    bool legend_open_ = false;
    std::vector<std::string> order_; // the windows' ids, node by node
    std::vector<std::string> front_;
};

} // namespace openrts::arm
