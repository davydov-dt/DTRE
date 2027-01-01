// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The consoles' windows (docs/native-signalling-implementation.md,
// "Modules": dispatch/, and "A program of its own"): the АРМ ДСП's station
// window, command bar, the chosen object, the route queue, the journal and
// the status line, drawn from a Console, what the console shows. Hosted by
// openrts-arm (OpenGL) and later the game client; no renderer's backend here.
//
// Today a Console is filled by the mock-ups' scenes (openrts-arm --demo:
// the plan's screens, docs/images/signalling); the client of the native
// signalling (dispatch_client, stage 4) fills the same from the server.

#include <openrts/diagram/draw.hpp>
#include <openrts/diagram/layout.hpp>
#include <openrts/dispatch/blocks.hpp>

#include <cstdint>
#include <functional>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

struct ImFont;

namespace openrts::dispatch {

// A command of the command bar: its name, the line under it (its key, or
// "ответственная"), chosen, dangerous (a responsible command).
struct Command {
    std::string label;
    std::string sub;
    bool chosen = false;
    bool responsible = false;
    bool disabled = false; // no connection, no control: the bar is dead
};

struct StatusItem {
    std::string text;
    Tone tone = Tone::normal;
    bool right = false;
};

struct ObjectButton {
    std::string label;
    bool disabled = false;
    bool responsible = false;
};

struct TimedText {
    std::string time;
    std::string who;
    std::string text;
    Tone tone = Tone::normal;
};

// The chosen object's panel.
struct ObjectPanel {
    diagram::Pick object;
    std::string title;
    std::optional<Chip> chip;
    std::vector<Property> properties;
    // A signal's head as on site: its lenses, the lit ones and a word for each.
    std::string lenses;
    std::set<int> lit;
    std::vector<std::string> lens_texts;
    std::vector<ObjectButton> buttons;
    std::string note;
    std::vector<TimedText> history;
    // The panel's content as blocks, in place of the parts above (the plan's
    // screens and the live console write the panel this way).
    std::vector<Block> blocks;
};

struct QueueRow {
    std::string route;
    diagram::TrainTag train;
    Chip state;
    std::string why;
    std::string by;
    bool automatic = false;    // put by no person at a console: the automation, auto working, the server
    bool waiting = false;      // in the queue, not set yet
    bool auto_working = false; // set again each time it ends
};

struct StationTab {
    std::string title;
    std::string id;
};

struct Console {
    const diagram::Layout* layout = nullptr;
    std::string title; // the OS window's
    std::string area;  // the menu bar's right: the line's part
    std::vector<Command> commands;
    std::string mode;
    std::string mode_hint;
    Tone mode_tone = Tone::normal; // the mode's line in this tone (an error: no connection)

    std::vector<StationTab> station_tabs; // the first: the station; the others' views come later
    diagram::LiveState state;
    float yscale = 1.0f;
    bool train_numbers = true;
    bool section_names = true;
    // The codes in the rails, drawn beside the tracks (draw_codes): by the section's name on the diagram, those
    // with a code. `codes_known`: the station has some that are openRTS's, the toolbar offers them.
    bool codes_known = false;
    bool codes_shown = false;
    CodesShown codes;
    int scale = 0; // 0: fit the window, 1: 100 %, 2: 150 %
    std::optional<Chip> control;
    std::optional<Chip> bell;
    std::vector<Chip> chips; // more of them at the toolbar's right, before those two
    // A button of the toolbar that leads back to where the station was opened from (the ДНЦ's line), its key
    // in its words; empty: none. back_asked: it was pressed this frame.
    std::string back;
    bool back_asked = false;
    // A strip under the toolbar: what the console waits for now (a route's
    // end, a confirmation), its controls at its right.
    std::string hint;
    std::string hint_lead;
    Tone hint_tone = Tone::info;
    std::vector<Item> hint_items;
    std::vector<Overlay> overlays; // drawn over the diagram
    // ... and what a console of its own has there (hump_desk.hpp), in the diagram's window: `hovered`, the mouse is on
    // it. True: the mouse is over something of that, not over the diagram's objects.
    std::function<bool(const diagram::Geometry& geometry, const ImRect& rect, bool hovered)> over;
    // Another drawing of the same diagram in its place (hump_desk.hpp, the block console); what it returns and what is
    // picked on it are the diagram's.
    std::function<diagram::Geometry(ImDrawList* list, const ImRect& rect, const diagram::DrawOptions& options, diagram::Interaction* picks)> paint;
    // More of the toolbar's items, after its scale, and who takes what they ask for.
    std::vector<Item> bar_items;
    std::function<void(const std::string& action)> bar_action;
    std::vector<StretchCells> cells;
    std::vector<LegendItem> legend; // the line under the diagram; empty: the usual one
    // What the dispatcher did on the diagram this frame, and where it drew its objects.
    diagram::Interaction interaction;
    diagram::Geometry geometry;
    ImRect diagram_rect;
    // A diagram larger than its window scrolls; it opens at its main tracks (the stretches' ends), and
    // again when the layout or the scale changes: what the scroll was last set for.
    const diagram::Layout* scrolled_layout = nullptr;
    float scrolled_unit = 0.0f;
    // The view moved by the mouse (the user 2026-12-19: Междуреченск did
    // not fit the window): the wheel's own scale, px per grid unit (0: the
    // toolbar's); the point it keeps under the mouse next frame (its share
    // of the canvas, the mouse from the window's corner); the button that
    // pans while held (the right one, when it confirms nothing, or the left
    // pressed on the diagram's ground). right_confirms: the right button
    // confirms a command or holds one now (the desk says so), so it does
    // not pan.
    float zoom_unit = 0.0f;
    std::optional<std::pair<ImVec2, ImVec2>> zoom_anchor;
    int panning = -1;
    bool right_confirms = false;
    bool diagram_hovered = false;     // the mouse is over the diagram (a right click there confirms a command)
    bool ground_clicked = false;      // the left button let go on the diagram's ground, the view not dragged: nothing is chosen
    std::vector<std::string> actions; // the controls' actions asked for this frame
    // The console in work (desk.hpp), not a picture of the plan: the queue's
    // buttons ask ("queue.cancel:<row>", "queue.auto:<row>") and change nothing themselves.
    bool live = false;

    ObjectPanel object;
    std::vector<ObjectPanel> objects; // the scene's other objects' panels, by object

    std::vector<QueueRow> queue;
    int queue_selected = -1;
    // The chosen row's command that waits for its confirmation: 1 its cancel, 2 its auto working. The same
    // button then confirms ("desk.confirm").
    int queue_pending = 0;
    // The messages window (протокол), as the dispatcher's АРМ has it: «дата и время, сообщение».
    std::string date; // the game's date, «14.12.2026»
    std::vector<TimedText> journal;
    int journal_selected = -1; // a row shown chosen (framed)
    int responsible_count = 0;
    std::vector<StatusItem> status;
};

// The interface's fonts (ui::load_fonts), the titles' and the diagram's,
// into the current ImGui atlas.
Fonts load_fonts();

// The windows' names ("label###id": the label in the interface's language,
// the id fixed for the dock layout).
[[nodiscard]] std::string command_bar_name();
[[nodiscard]] std::string object_window_name();
[[nodiscard]] std::string train_window_name();
[[nodiscard]] std::string stretch_window_name();
[[nodiscard]] std::string queue_window_name(const Console& console);
[[nodiscard]] std::string automation_window_name();
[[nodiscard]] std::string journal_window_name();
[[nodiscard]] std::string responsible_window_name(const Console& console);
[[nodiscard]] std::string station_tab_name(const StationTab& tab);
[[nodiscard]] std::string switch_legend_name();
[[nodiscard]] std::string legend_tab_name(int which); // 1 signals, 2 sections and routes, 3 trains

// What the menu bar's items asked for this frame.
struct MenuActions {
    bool quit = false;
    bool legend = false; // Справка › Условные обозначения
};
// The main menu bar (Файл, Вид, Пульт, Станция, Справка) with `right` at its end.
MenuActions menu_bar(const std::string& right);
// The status line along the bottom; returns its height.
float status_bar(const std::vector<StatusItem>& items);
// The same line in the current window, across what is left of its width (the
// game's console mode): the items that do not fit go a row lower.
[[nodiscard]] float status_row_height(const std::vector<StatusItem>& items, float width);
void status_row(const std::vector<StatusItem>& items);
void command_bar(Console& console, const Fonts& fonts);
void station_window(Console& console, const Fonts& fonts, double time, bool still);
// The same in the current window: its toolbar, the diagram, what is under it.
void station_diagram(Console& console, const Fonts& fonts, double time, bool still);
// What a dispatcher may close (the tabs' crosses, the legend's) and have again from «Вид» (the
// dispatcher among the testers 2026-12-25).
struct Panels {
    bool line_trains = true;  // «Поезда на участке»
    bool line_journal = true; // «Протокол участка»
    bool journal = true;      // a station's «Протокол»
    bool legend = true;       // the legends under the line, the graph and the diagram
    bool mini = true;         // the line's mini-diagram beside the graph
    // The mini-diagram has its place in the windows' layout (GraphDesk puts it beside the graph the
    // first time, and leaves it out where the graph has little room).
    bool mini_placed = false;
};
[[nodiscard]] Panels& panels();
// ImGui::Begin of such a panel, a cross on its tab: closed by it, `shown` is false from the next frame on.
bool begin_panel(const char* name, bool& shown);
// The width a legend has in one of `width`: the rest is its cross.
[[nodiscard]] float legend_width(float width);
// A legend of that height at the cursor, drawn by `draw` in legend_width of the room, and its cross.
void closable_legend(float height, const std::function<void()>& draw);
// The consoles' own settings in the windows' layout file (ImGui's ini: the stretches' cells folded,
// the panels closed): once ImGui runs, before that file is read.
void register_console_settings();
// Text at the right of the current window's title bar, left of its close
// cross (sheets 21–29, 52: «голос: есть», «черновик», «F8»). Call after
// Begin; nothing for a docked window (its title is a tab).
void title_right(std::string_view text);
// What is behind a dialog darkened (a responsible command's window, sheet
// 07): call before the dialog's Begin. Clicks do not go through it to the
// windows below; the menu bar and the status line stay in reach.
void dim_behind(float amount = 0.6f, bool blocks_input = true);
// ImGui::Begin of a window that lies over the others (a card, a form, a dialog): its title's strip and
// its border in colours of their own, so that it stands out of what is under it (the dispatcher among
// the testers 2026-12-25); the one with the focus brighter. ImGui::End as after Begin.
bool begin_floating(const char* name, bool* open = nullptr, int window_flags = 0);
// The part of the screen the consoles' windows have: the main viewport's work
// area in a program of their own; in the game the workplace's window (a
// dialog is centred in it, dim_behind darkens it alone).
void set_work_area(ImVec2 pos, ImVec2 size);
void reset_work_area();
[[nodiscard]] ImVec2 work_pos();
[[nodiscard]] ImVec2 work_size();
[[nodiscard]] ImVec2 work_centre();
// The consoles' keys (F1–F9, Esc): pressed, and the consoles have the
// keyboard. They always have it in a program of their own; in the game only
// while one of their windows is the focused one (Workplace::frame says so).
void set_keys_enabled(bool enabled);
[[nodiscard]] bool keys_enabled();
[[nodiscard]] bool key_pressed(ImGuiKey key);
// A window of blocks.
// `open`: a close cross (on its tab when docked).
void panel_window(const std::string& name, std::vector<Block>& blocks, Context& context, int window_flags = 0, bool* open = nullptr);
// A view not drawn in ImGui yet: says on which picture of the plan it is.
void later_window(const std::string& name, const char* picture);
void object_window(Console& console, const Fonts& fonts, double time = 0.0, bool still = false);
// The same in the current window.
void object_panel(Console& console, const Fonts& fonts, double time = 0.0, bool still = false);
void queue_window(Console& console);
void journal_window(Console& console);
// Справка › Условные обозначения: a switch's states, each on the same piece
// of the station (screen 17).
void switch_legend_window(const diagram::Layout& layout, const Fonts& fonts, double time, bool still);

} // namespace openrts::dispatch
