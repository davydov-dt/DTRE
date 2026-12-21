#pragma once

// The ГИД, the train graph (docs/native-signalling-implementation.md, "ГИД,
// the train graph"; sheets 25-29, 50, 51): the stations of a line down the
// window by their distance, the time across it; a train is a thread: its
// plan thin and colourless, what it has run thick in the colour of its kind
// (by its number), its forecast dashed. A station opens into its tracks; a
// possession («окно») is a dashed parallelogram on a stretch, a rectangle
// over the tracks of an opened station, a bar along a folded one's axis.
//
// GraphView is plain data: the mock-ups' scenes fill it from JSON5
// (graph_from), the simulator and the client fill the same view from the
// trains as they run (a train's `actual` grows by a point at a time: «ГИД
// пишет себя сам»). draw_graph() draws it and changes only the view's own
// settings (what is shown, the time, the height, the scroll, a station
// opened); what the dispatcher asks for comes back in Context::actions:
//   graph.select:train:<number>   a click on a thread or its number (also sets GraphView::selected)
//   graph.select:window:<index>   a click on a possession
//   graph.select:alarm:<index>    a click on a forecast alarm
//   graph.open:<station>          a station's name clicked: opened into its tracks
//   graph.fold:<station>          and folded back
//   graph.edit:on, graph.edit:off «Правка мышью» switched (the tools' row)
//   graph.mark.at                 with «Правка мышью» on, a click on the graph: the point is in
//                                 GraphView::pick (and the train whose thread was clicked); the
//                                 host asks for the mark's words
//   graph.mark:<id>               a click on a mark (GraphSign::id)
//   graph.now                     «К „сейчас“» pressed (the view has moved its time itself)
//
// The wheel scrolls the stations, Shift+wheel the time, Ctrl+wheel changes
// the height; by default the whole line fits the view's height.

#include <openrts/core/json5.hpp>
#include <openrts/dispatch/blocks.hpp>

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace openrts::dispatch {

// A station of the line; they go down the graph as their distance grows.
struct GraphStation {
    std::string name;
    double km = 0.0;
    std::vector<std::string> tracks; // top to bottom, drawn when it is opened
    bool opened = false;
    std::string control;             // who sets its routes, as written beside its name: «ДЦ», «ДСП», «пустая»
    Tone control_tone = Tone::neutral;
};

// A point of a thread: when and where. Time is minutes from the day's
// midnight (12:42:30 is 762.5; past 1440 the next day). The place is a
// station (its track when known) or, with no station, a point of a stretch
// by its distance along the line.
struct GraphPoint {
    double time = 0.0;
    std::string station;
    std::string track;
    double km = 0.0;
};
using GraphThread = std::vector<GraphPoint>; // in the order of time

// Where a train's number is written along its thread.
struct GraphLabel {
    double time = 0.0;
    std::string layer; // "plan", "actual", "forecast"
    int side = +1;     // +1 above the line, -1 below it
};

struct GraphTrain {
    std::string number;
    std::string kind;     // a kind's key (graph_kind); empty: by the number
    GraphThread plan;     // thin, colourless
    GraphThread actual;   // thick, in the kind's colour; grows as the train runs
    GraphThread forecast; // dashed, from where the actual ends
    std::optional<GraphLabel> label; // none: found by draw_graph (the middle of what is seen, clear of the others)
    // Its card beside the pointer over its thread or number: a title and rows of a label and a value.
    std::string card_title;
    std::vector<std::pair<std::string, std::string>> card;
    // And the card's «Расписание» block (client.hpp, TrainCard::schedule): a row a station, nine cells.
    std::vector<std::array<std::string, 9>> schedule;
};

// A possession («окно»): of a station (its tracks; all of them when none
// are named) or of a stretch between two stations (the odd track's leans
// like «\», the even one's like «/»).
struct GraphWindow {
    std::string station;
    std::vector<std::string> tracks;
    std::string from;
    std::string to;
    bool odd = true;
    double begin = 0.0;
    double end = 0.0;
};

// A forecast alarm: a red ring with «!» on the threads.
struct GraphAlarm {
    GraphPoint at;
    std::string text;      // in a box beside it, with a leader
    float text_dx = 15.0f; // the box's left middle from the ring's centre, px
    float text_dy = 0.0f;
    bool pulse = false;    // the one being decided: a dashed ring around it
    std::string card;      // a block's id (Context::rects, "float:<id>"): a leader to its card
};

// A thread dragged or proposed: light wide dashes over the graph.
struct GraphGhost {
    GraphThread thread;
    Tone tone = Tone::normal; // normal: the ghost's own light grey
    float width = 3.2f;
    std::string number;       // written along it at `label`
    std::optional<GraphLabel> label;
    bool selected = false;    // the number as the chosen train's
};

// What an edit draws over the graph: "arrow" (from, to), "handle" (from),
// "cursor" (from), "tag" (a short text in a box at from).
struct GraphNote {
    std::string kind;
    GraphPoint from;
    GraphPoint to;
    std::string text;
    Tone tone = Tone::normal; // normal: the arrow's violet, the others' light grey
    float dx = 0.0f;
    float dy = 0.0f;
};

// A mark on the graph (signalling::GraphMark as it is drawn):
//   "text"      a dispatcher's words in a box, a pin at its point;
//   "held"      a train held before a closed entry signal: a red bar over
//               its thread from when it stopped until it went on (`until`;
//               none: it still stands, the bar runs to «сейчас»);
//   "overtime"  a running time over its norm: an amber «+3 мин» at the arrival.
struct GraphSign {
    std::string id;
    std::string kind;
    GraphPoint at;
    std::optional<double> until;
    std::string text; // beside it
    std::string card; // under the mouse: all of it, who wrote it and when
};

// What «Правка мышью» has picked: a point of the graph and the train whose thread is there.
struct GraphPick {
    GraphPoint at;
    std::string number;
};

struct GraphView {
    std::vector<GraphStation> stations;
    double begin = 12 * 60.0; // the time shown
    double end = 14 * 60.0;
    double day_begin = 0.0;   // what the time bar under the graph scrolls over
    double day_end = 24 * 60.0;
    std::optional<double> now;
    std::vector<GraphTrain> trains;
    std::vector<GraphWindow> windows;
    std::vector<GraphAlarm> alarms;
    std::vector<GraphGhost> ghosts;
    std::vector<GraphNote> notes;
    std::vector<GraphSign> signs;
    std::optional<GraphPick> pick; // set with graph.mark.at
    std::string selected; // "train:2406", "window:0", "alarm:0"; empty: nothing
    std::string hover;    // a train's number: its card is shown as if the pointer were on its thread (a script, a capture)

    // The view's own settings (the tools' row and the mouse change them).
    bool show_plan = true;
    bool show_actual = true;
    bool show_forecast = true;
    bool edit = false;         // «Правка мышью»
    double height_scale = 1.0; // 1: every station in the view's height; above: that many heights, scrolled
    double scroll = 0.0;       // 0..1 of what is scrolled when height_scale > 1
    float names_width = 180.0f; // the names' column: at least this, wider for a long name
    float track_step = 14.0f;  // px between the tracks of an opened station

    std::string hint; // the tools' row's right: what the graph waits for now
    Tone hint_tone = Tone::info;
    std::vector<LegendItem> legend_marks; // the legend's third row when not the usual one
};

// How a kind of train is drawn: the CIS numbering table's sections (the
// dispatcher among the testers, 2026-12-15). colour: red, yellow, brown,
// blue, lblue, green, plan.
struct GraphKind {
    std::string_view key; // passenger, special, through, district, pickup, trip, locomotive, technical, suburban, recovery, heavy, other
    std::string_view colour;
    bool thick = false;
    bool dashed = false;
};
// A train's kind: by `key` when it names one, else by the number.
[[nodiscard]] const GraphKind& graph_kind(std::string_view number, std::string_view key = {});
// Its name in the interface's language («сквозной грузовой»).
[[nodiscard]] const char* graph_kind_name(const GraphKind& kind);
// A kind's colour, a tone's or one of the graph's own (plan, now, alarm, ghost).
[[nodiscard]] unsigned int graph_colour(std::string_view name);

// "12:42", "12:42:30" → minutes; and back ("12:42"; with_seconds: "12:42:30").
[[nodiscard]] double graph_time(std::string_view text);
[[nodiscard]] std::string graph_time_text(double minutes, bool with_seconds = false);

// A point of the graph in words: «12:42 · Берёзово, путь 3», «12:42 · Сосновка — Берёзово».
[[nodiscard]] std::string graph_place_text(const GraphView& view, const GraphPoint& point);

// A view from a scene (the keys: dispatch/src/sheets_graph.cpp).
[[nodiscard]] GraphView graph_from(const core::json5::Value& value);

// The graph in `size` at the cursor: the time ruler, the stations' axes,
// the possessions, the threads, «сейчас», the alarms; the time bar under it
// and the stations' bar at its right when the height is scrolled.
void draw_graph(GraphView& view, Context& context, ImVec2 size);
// Its row of tools: План, Факт, Прогноз, Правка мышью, Окно, Высота, К «сейчас», the hint.
void draw_graph_tools(GraphView& view, Context& context);
// Its legend: the lines, the kinds by number, the marks.
void draw_graph_legend(const GraphView& view, Context& context);
[[nodiscard]] float graph_legend_height(const GraphView& view, float width);

// The mini-diagram of the line beside the graph: the stations top to bottom
// as on the graph, two tracks with their block sections, the trains as
// badges (even ones at the left by track II, odd ones at the right by I).
struct GraphMiniTrain {
    std::string number;
    std::string kind;    // as GraphTrain's
    int stretch = -1;    // on the stretch after this station (by index): on `track` ("I", "II"), in block `block`
    int block = 0;
    std::string station; // or at a station; `track` is then written beside it as it is ("4П")
    std::string track;
    float dy = 0.0f;     // moved by this much (two trains at one station)
    std::string delay;   // "+5"
};
struct GraphMini {
    std::vector<GraphStation> stations; // name and km
    std::vector<int> blocks;            // block sections of each stretch
    std::vector<GraphMiniTrain> trains;
    std::string selected;               // a train's number
};
[[nodiscard]] GraphMini graph_mini_from(const core::json5::Value& value);
// A click on a train's badge: graph.select:train:<number>.
void draw_graph_mini(GraphMini& mini, Context& context, ImVec2 size);

} // namespace openrts::dispatch
