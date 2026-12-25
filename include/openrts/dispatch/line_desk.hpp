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
#include <string>
#include <vector>

namespace openrts::dispatch {

// The windows' names ("label###id").
[[nodiscard]] std::string line_window_name(const Client& client);
[[nodiscard]] std::string line_alerts_name();
[[nodiscard]] std::string line_trains_name();
[[nodiscard]] std::string line_journal_name();
[[nodiscard]] std::string graph_window_name();
[[nodiscard]] std::string selector_window_name();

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

    Client& client_;
    LineView view_;
    Console bar_;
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
    void perform(const std::string& action);

private:
    void build();
    void put_mark(const GraphPick& pick, const std::string& words);
    void take_mark(std::uint64_t id);
    void mark_windows();
    void show_station(const std::string& name);
    void draw_sheet(const Fonts& fonts);
    [[nodiscard]] std::string mark_card(const signalling::GraphMark& mark) const;
    [[nodiscard]] bool may_take(const signalling::GraphMark& mark) const;
    Client& client_;
    GraphView view_;
    GraphMini mini_;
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
