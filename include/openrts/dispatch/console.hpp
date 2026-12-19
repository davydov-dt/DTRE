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

#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <vector>

struct ImFont;

namespace openrts::dispatch {

// What a coloured mark means (its colour follows): never colour alone, a
// word always goes with it.
enum class Tone : std::uint8_t { normal, ok, warn, error, info, neutral, disabled, moving, blocked, local };

struct Chip {
    std::string text;
    Tone tone = Tone::neutral;
    std::string icon; // "bell", "lock", "key"; empty: a dot
};

// A command of the command bar: its name, the line under it (its key, or
// "ответственная"), chosen, dangerous (a responsible command).
struct Command {
    std::string label;
    std::string sub;
    bool chosen = false;
    bool responsible = false;
};

struct StatusItem {
    std::string text;
    Tone tone = Tone::normal;
    bool right = false;
};

struct Property {
    std::string label;
    std::string value;
    Tone tone = Tone::normal;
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
};

struct QueueRow {
    std::string route;
    diagram::TrainTag train;
    Chip state;
    std::string why;
    std::string by;
};

// A stretch's track in the cells under the diagram (the dispatcher among the
// testers, 2026-12-11/13/14): its control lamp, its direction lamps, the state
// in words and the two buttons.
struct StretchTrack {
    std::string track;
    bool busy = false;
    int dir = +1;          // on the screen
    bool receiving = true; // the station receives on it (yellow), or sends (green)
    std::string pending;   // "", "wait" (a change waits for consent), "consent" (asked of us)
};

struct StretchCells {
    std::string title;
    std::vector<StretchTrack> tracks;
    bool right = false;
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

    std::vector<StationTab> station_tabs; // the first: the station; the others' views come later
    diagram::LiveState state;
    float yscale = 1.0f;
    bool train_numbers = true;
    bool section_names = true;
    int scale = 0; // 0: fit the window, 1: 100 %, 2: 150 %
    std::optional<Chip> control;
    std::optional<Chip> bell;
    std::vector<StretchCells> cells;

    ObjectPanel object;
    std::vector<ObjectPanel> objects; // the scene's other objects' panels, by object

    std::vector<QueueRow> queue;
    int queue_selected = -1;
    // The messages window (протокол), as the dispatcher's АРМ has it: «дата и время, сообщение».
    std::string date; // the game's date, «14.12.2026»
    std::vector<TimedText> journal;
    int responsible_count = 0;
    std::vector<StatusItem> status;
};

struct Fonts {
    ImFont* ui = nullptr;
    ImFont* bold = nullptr;
    ImFont* title = nullptr;   // the object panel's name
    ImFont* heading = nullptr; // a legend cell's name
    diagram::Fonts diagram;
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
void command_bar(Console& console, const Fonts& fonts);
void station_window(Console& console, const Fonts& fonts, double time, bool still);
// A view not drawn in ImGui yet: says on which picture of the plan it is.
void later_window(const std::string& name, const char* picture);
void object_window(Console& console, const Fonts& fonts);
void queue_window(Console& console);
void journal_window(Console& console);
// Справка › Условные обозначения: a switch's states, each on the same piece
// of the station (screen 17).
void switch_legend_window(const diagram::Layout& layout, const Fonts& fonts, double time, bool still);

// Pieces in the consoles' style.
[[nodiscard]] unsigned int tone_colour(Tone tone);
// A chip at the cursor (or ending at `right_edge` when > 0): its box's width.
float chip(const Chip& chip, float right_edge = 0.0f);
// A numbered circle (the plan's callouts).
void number_mark(ImDrawList* list, float x, float y, int number, float radius = 10.0f);

} // namespace openrts::dispatch
