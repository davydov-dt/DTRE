// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The consoles' other windows in work, each filled from the mirrored state
// of a Client (client.hpp):
//   LineDesk      АРМ ДНЦ, the line (sheets 20-23): the stations with who
//                 controls them, the stretches with their directions and
//                 trains; the requests for control and the faults at its
//                 right; the trains and the line's journal below.
//   GraphDesk     the ГИД (sheets 25, 50, 51): the threads write themselves
//                 from what the trains did (signalling::GraphEvent).
//   SelectorDesk  the selector (sheets 52, 53): the ДНЦ's channel, the calls
//                 and the neighbours' lines.

#include <openrts/dispatch/client.hpp>
#include <openrts/dispatch/console.hpp>
#include <openrts/dispatch/graph.hpp>
#include <openrts/dispatch/line.hpp>
#include <openrts/dispatch/sounds.hpp>

#include <array>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace openrts::etsng {
struct Cargo; // etsng/etsng.hpp
}

namespace openrts::dispatch {

// The windows' names ("label###id").
[[nodiscard]] std::string line_window_name(const Client& client);
[[nodiscard]] std::string line_alerts_name();
[[nodiscard]] std::string line_trains_name();
[[nodiscard]] std::string line_journal_name();
[[nodiscard]] std::string graph_window_name();
[[nodiscard]] std::string selector_window_name();
// Trains' numbers in their order: by value ("998" before "2001"), then by
// what follows the digits; one without digits after them all.
[[nodiscard]] bool train_number_before(std::string_view a, std::string_view b);

// The lights of a stretch track's block signals at the joints 1…blocks-1 of its picture, left to right, for the way the
// track runs now (LineStretchTrack::lamps): what the state says they show. Each joint has its own signal's; where none
// stands there, or the picture has another number of blocks than the track, the nearest one's. None: no signal that way.
[[nodiscard]] std::vector<std::string> block_lights(const signalling::Infrastructure& infra, const signalling::State& state, signalling::StretchId stretch,
                                                    std::uint8_t track, int blocks);

class LineDesk {
public:
    explicit LineDesk(Client& client);

    // The answers to this desk's commands.
    void update();
    // Its windows. bar: the command bar is the line's (no station is opened).
    void draw(const Fonts& fonts, double time, bool bar);

    // A station asked to be opened (a double click, «Открыть станцию»): the host takes it.
    // What the mouse does, by name, for a host's script: "line.select:station:
    // Берёзово", "line.select:track:<stretch's index>:<track's name>", or a
    // button's action ("lined.take:<station's index>", …).
    void perform(const std::string& action);

    std::optional<signalling::StationId> open_station;
    bool graph_asked = false;    // «ГИД участка» pressed
    bool selector_asked = false; // «Селектор» pressed
    std::vector<StatusItem> status;

private:
    void build();
    void act(const std::string& action);
    void send(signalling::CommandBody body);
    [[nodiscard]] std::optional<signalling::StationId> chosen_station() const;
    [[nodiscard]] std::optional<std::pair<signalling::StretchId, std::uint8_t>> chosen_track() const;

    // The chosen track's block signals: why each shows what it shows (why_block.hpp).
    [[nodiscard]] std::optional<Block> block_signals(signalling::StretchId stretch, std::uint8_t track) const;

    Client& client_;
    LineView view_;
    Console bar_;
    bool signals_open_ = false; // that list is unfolded, and one of it
    signalling::SignalId why_of_ = signalling::SignalId::none;
    std::vector<std::uint64_t> sent_;
    std::string notice_;
    Tone notice_tone_ = Tone::info;
    double notice_until_ = 0.0;
    double time_ = 0.0;
    int alarms_ = 0;
};

class GraphDesk {
public:
    explicit GraphDesk(Client& client);
    void draw(const Fonts& fonts, double time);
    [[nodiscard]] const GraphView& view() const { return view_; } // as it was drawn last
    std::string selected_train; // chosen on the graph
    // The mark last clicked: its card in full (the words, who wrote them and when), and a number that
    // grows with each click: the host shows the card in the «Объект» panel, where it stays. Or a
    // station's plate clicked beside the graph: its name in full, where it is, who sets its routes.
    std::string note_title;
    std::string note;
    std::uint64_t note_serial = 0;

    // What the mouse does with the graph's marks, by name, for a host's script:
    //   graph.edit:on, graph.edit:off                  «Правка мышью»
    //   graph.mark.put:<HH:MM>|<place>|<train>|<words> a text mark: the place is a station's name
    //                                                  or a distance along the line in km, the
    //                                                  train's number may be empty (the time may be "now")
    //   graph.mark.ask:<HH:MM>|<place>|<train>         the same point clicked: the words are asked
    //   graph.mark.open:<n>                            the n-th mark's card (from 1, as they came)
    //   graph.mark.take:<n>                            the n-th mark is taken off
    //   graph.span:<minutes>                           the time shown, «сейчас» followed
    //   graph.height:<scale>                           «Высота»: 1 every station in the window, 1.5-6 scrolled
    //   graph.scroll:<0..1>                            where the stations are scrolled to
    //   graph.select:station:<name>                    a station's plate beside the graph clicked: its card
    //   graph.open:<station>, graph.fold:<station>     a station opened into its tracks and folded back
    //   graph.card:<number>                            a train's thread clicked: its card's window
    //   graph.page:<schedule, warnings, locomotive, destinations, consist or cargo>
    //                                                  a button of that card: the part in its own window
    //   graph.paper.mark:<from>-<to>                   that card's cars by their numbers in the натурный лист
    //   graph.paper.<destination, consignee, oversize, dangerous, note or cargo>:<words>   written for those marked
    //   graph.paper.ends:<from>|<to>                   the train's stations of formation and destination
    //   graph.paper.depot:<words>                      its locomotives' home depot
    // and of the possessions (a place is a station's name or a stretch's; its tracks by commas):
    //   graph.window.put:<HH:MM>|<HH:MM>|<place>|<tracks>|<words>   a possession put
    //   graph.window.ask:<HH:MM>|<place>|<track>       its form, that point clicked
    //   graph.warning.put:<HH:MM>|<HH:MM>|<place>|<tracks>|<km>.<pk>|<km>.<pk>|<speed>|<words>
    //                                                  a warning (no second time: until it is ended)
    //   graph.warning.ask:<HH:MM>|<place>|<track>      its form
    //   graph.hand.put:<HH:MM>|<station>|<track>|<train>|<arrived, departed or passed>   a train's mark by hand
    //   graph.hand.ask:<the same>                      its form
    //   graph.mark.end:<n>                             the n-th mark is ended now
    //   graph.works                                    the list of the possessions and the warnings
    void perform(const std::string& action);

    // The parts of a train's card, each in a window of its own (the dispatcher among the testers
    // 2026-12-25: «отдельные окна», not tabs scrolled in the card).
    enum class SheetPage { schedule, warnings, locomotive, destinations, consist, cargo, count };
    // The train that part's window is open for; empty: closed.
    [[nodiscard]] const std::string& page_train(const SheetPage page) const { return pages_[static_cast<std::size_t>(page)]; }

private:
    void build();
    void put_mark(const GraphPick& pick, const std::string& words);
    void take_mark(std::uint64_t id);
    void mark_windows();
    void show_station(const std::string& name);
    void draw_sheet(const Fonts& fonts);
    void open_page(SheetPage page);
    void draw_sheet_page(SheetPage page);
    // train_papers.cpp: the windows of its cars and locomotives.
    [[nodiscard]] const signalling::TrainPapers* told_of(const TrainSheet& sheet, signalling::TrainPapers::Part part);
    void ask(signalling::PapersAsk what);
    // What is typed, for the cars marked: a cargo by its code where it is one.
    void write_cars(signalling::CarField field, std::string text);
    void draw_cargo_choice(float height, bool may);
    void draw_consist(const TrainSheet& sheet);
    void draw_destinations(const TrainSheet& sheet, ImVec2 room);
    void draw_cargo(const TrainSheet& sheet, ImVec2 room);
    void draw_locomotives(const TrainSheet& sheet, ImVec2 room);
    void draw_refusal();
    bool perform_papers(const std::string& action);
    [[nodiscard]] std::string mark_card(const signalling::GraphMark& mark) const;
    [[nodiscard]] std::string mark_who(const signalling::GraphMark& mark) const;
    [[nodiscard]] bool may_take(const signalling::GraphMark& mark) const;
    void open_mark(std::uint64_t id);

    // graph_forms.cpp: the possessions, their form and their list.
    struct Place { // a place of the line as the form offers it: a station, or a stretch between two
        std::string name;
        signalling::StationId station = signalling::StationId::none;
        signalling::ObjectRef where;
        std::vector<std::string> tracks;
    };
    struct Form {
        signalling::GraphMark::Kind kind = signalling::GraphMark::Kind::possession;
        bool open = false;
        bool appearing = false;
        std::vector<Place> places;
        int place = 0;
        std::vector<char> tracks; // of the place: ticked
        std::array<char, 8> from{};
        std::array<char, 8> to{};
        std::array<char, 801> words{};
        // A warning's.
        bool ends = false; // it has an end (none: until it is ended)
        int speed = 40;
        std::array<int, 2> km_from{1, 1}; // the kilometre and its picket
        std::array<int, 2> km_to{1, 1};
        // A train's mark by hand.
        std::string train; // its number
        signalling::GraphEvent::Kind event = signalling::GraphEvent::Kind::arrived;
    };
    void draw_mini(Context& context, bool graph_shown);
    void take(const Context& context); // what was clicked on the graph and the mini-diagram
    [[nodiscard]] double session_start() const; // the graph's minutes at tick 0
    [[nodiscard]] signalling::Tick tick_of(double minutes) const;
    [[nodiscard]] std::vector<Place> places_for(signalling::GraphMark::Kind kind) const;
    [[nodiscard]] bool may_put_works() const;
    void build_works();
    void form_place(int place);
    void open_form(signalling::GraphMark::Kind kind, const GraphPick* at);
    void draw_form();
    void draw_hand_form();
    [[nodiscard]] std::optional<signalling::GraphMark> hand_mark(std::string& problem) const;
    [[nodiscard]] signalling::TrainId train_of(const std::string& number) const;
    void draw_works();
    // The marks the form asks for; none, and why not, while something is missing.
    [[nodiscard]] std::vector<signalling::GraphMark> form_marks(std::string& problem) const;
    [[nodiscard]] std::string works_card(const signalling::GraphMark& mark) const;
    [[nodiscard]] std::string works_state(const signalling::GraphMark& mark) const;
    void end_mark(std::uint64_t id);
    bool perform_works(const std::string& action);

    Form form_;
    bool works_open_ = false;
    std::vector<std::uint64_t> window_marks_; // GraphView::windows' marks
    std::vector<std::uint64_t> limit_marks_;  // and GraphView::limits'
    Client& client_;
    GraphView view_;
    GraphMini mini_;
    ImVec2 graph_size_{0.0f, 0.0f}; // of the graph's window a frame ago, until the mini-diagram has its place
    bool follow_ = true; // the time shown runs with «сейчас»
    bool planned_ = false; // the session has a timetable: «План» and «Прогноз» were switched on for it once
    std::vector<std::string> alarm_words_; // the forecast alarms drawn, each in full
    double span_ = 60.0; // minutes shown
    // «Правка мышью»: a new mark's words are asked for this point.
    std::optional<GraphPick> asking_;
    bool ask_open_ = false;
    std::array<char, 801> words_{}; // 200 characters of four bytes at most (graph_mark_text_limit)
    // A mark's card is open (a click on it).
    std::uint64_t card_ = 0;
    bool card_open_ = false;
    // A train's card is open (a click on its thread): its number.
    std::string sheet_;
    ImVec2 sheet_from_{60.0f, 60.0f}, sheet_to_{940.0f, 340.0f}; // the card's corners: its parts' windows first open beside it
    std::array<std::string, static_cast<std::size_t>(SheetPage::count)> pages_; // the train each part is open for; empty: closed
    std::array<ImVec2, static_cast<std::size_t>(SheetPage::count)> page_sizes_{}; // their windows' a frame ago
    std::optional<SheetPage> raise_page_; // just asked for: to the front
    // The натурный лист's own: the cars marked, what is being written for them and for the train.
    struct Papers {
        std::uint64_t train = 0;
        std::set<std::uint64_t> marked; // by PaperCar::id
        std::size_t anchor = 0;         // the row clicked last: Shift marks from it
        signalling::CarField field = signalling::CarField::destination;
        std::array<char, 241> text{}; // car_text_limit characters of four bytes
        std::array<char, 241> from{}, to{};
        bool ends_changed = false; // typed and not yet written
        // The classifier's cargoes for the words typed (etsng/etsng.hpp).
        std::string found_for;
        std::vector<const etsng::Cargo*> found;
    };
    Papers papers_;
    bool fit_consist_ = false;    // its window takes its cars' size once they have come
    ImVec2 fitted_{-9.0f, -9.0f}; // the size it took so
    struct LocoPapers {
        std::uint64_t train = 0, chosen = 0, depot_of = 0;
        std::array<char, 241> depot{};
        std::string depot_known; // the server's when `depot` was last filled in
    };
    LocoPapers loco_papers_;
};

class SelectorDesk {
public:
    explicit SelectorDesk(Client& client);
    void draw(const Fonts& fonts, double time, bool* open);
    // In words for the status line: «Селектор: вызывает Липовая»; empty: quiet.
    [[nodiscard]] std::string ringing() const;
    // The user holds a talk button now (the channel's or a neighbour's line's): the microphone is on.
    [[nodiscard]] bool speaking() const { return talking_ || line_talking_ != signalling::StationId::none; }
    // The window is not drawn any more: a button held in it is let go.
    void release();
    // What this console's sound can do on the selector (sounds.hpp), told
    // every frame by the workplace; none: the console has no sound of its own.
    std::optional<VoiceSound> sound;

private:
    Client& client_;
    bool talking_ = false;
    signalling::StationId line_talking_ = signalling::StationId::none;
};

} // namespace openrts::dispatch
