// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The work of a hump yard beside the interlocking (docs/native-signalling-implementation.md, "The hump"): the program
// of the cuts, the switches before each, the retarders and their air. The server has one for each hump of its line
// (sim/room.hpp) and steps it after the World; what it wants of the interlocking it asks by commands, as anybody. It
// is told where the cars are, never moves one.
//
// The program («ГАЦ») is a queue of tracks. The cut whose first car comes onto the gate section takes the track that
// stands first («Очередной»); the display shows «00» for half a second and the next one moves up. The head switch is
// set to the next cut's bunch as soon as the one before is past it, each switch after it when the cut has passed the
// one before. An occupied switch is never thrown: a cut that catches up with the one ahead follows it.

#include <openrts/signalling/commands.hpp>
#include <openrts/signalling/infrastructure.hpp>
#include <openrts/signalling/state.hpp>

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace openrts::signalling {

inline constexpr std::size_t hump_program_most = 24; // cuts in the program
inline constexpr std::size_t hump_list_most = 120;   // cuts of a sorting list
inline constexpr std::size_t hump_cars_most = 1000;  // ... and its cars, one by one

// The cars on a hump and its tracks at a tick.
// Cars on a track of the yard: a piece of one of its edges.
struct HumpLying {
    std::uint16_t track = 0; // of Hump::tracks
    std::uint16_t edge = 0;  // of its section's edges
    std::int32_t from = 0;   // metres from the edge's a, by fives: cars that roll are not told of every tick
    std::int32_t to = 0;
    bool rolling = false;
    friend bool operator==(const HumpLying&, const HumpLying&) = default;
};
struct HumpCars {
    // A retarder of Hump::brakes before the cars or under them: from the first car's centre to where it begins to brake
    // one, and from the last car's to where it no longer does, mm; `to` is below zero once the first is on it.
    struct Reach {
        std::uint16_t brake = 0;
        std::int32_t to = 0;
        std::int32_t left = 0;
        friend bool operator==(const Reach&, const Reach&) = default;
    };
    struct Car {
        static constexpr std::size_t drags = 13;
        float mass = 0.0f, length = 0.0f, wheelbase = 0.0f; // kg, m, m between its bogies
        bool empty = false;
        std::array<float, drags> drag{}; // N of its running resistance at 0, 1, 2 ... m/s, as the game has it
    };
    struct Body { // cars coupled together
        std::uint64_t lead = 0;          // the car farthest down the hump, by a number that stays its own
        std::vector<SectionId> sections; // where it lies, the farthest down first
        bool standing = false;
        bool engine = false; // with a locomotive
        std::int32_t cars = 0; // without the locomotives
        std::int32_t speed_kmh = 0;
        double speed = 0.0;    // m/s down the slope; below zero: up it
        std::vector<Reach> reaches; // those they have not left behind, on every way from where they are (hump_ground.hpp)
        struct Place {
            std::uint32_t edge = no_edge;
            std::int32_t at = 0; // mm from its a
        };
        Place front, tail;       // their lower and their upper end
        std::vector<Car> wagons; // the farthest down first, as far as the first locomotive
    };
    std::vector<Body> bodies;
    std::vector<std::int32_t> on_track; // the cars on each of Hump::tracks
    std::vector<std::int32_t> metres;   // ... and how long they are together
    std::vector<HumpLying> lying;       // ... and where they are
};

// A cut of the sorting list.
struct HumpCut {
    std::string track;
    std::int32_t cars = 0;
    std::int32_t weight_t = 0;
    std::int32_t length = 0; // in conditional cars, tenths
    std::string note;        // what is carried, where to, a special mark
    std::string last;        // the number of its last car
    // «Отметка об условиях роспуска» as the ДСПГ has written it; none: what its cars' own marks say.
    std::optional<std::string> mark;
    friend bool operator==(const HumpCut&, const HumpCut&) = default;
};
// A car of the sorting list: what the printed sheets say of each (dispatch/hump_sheets.hpp).
struct HumpCar {
    std::string number;         // its eight figures; the car's own name where its files give none
    std::string to, cargo;      // the station it goes to, what it carries
    std::int32_t weight_kg = 0; // with the cargo; 0: not known
    std::int32_t load_kg = -1;  // 0: empty; -1: not known
    std::string code;           // the ЕСР code of `to`, where the map gives one
    std::string consignee;      // the consignee's code, where a dispatcher has written one
    std::string marks;          // «особые отметки»: "ЛВ", "ДБ НВ"
    std::optional<std::string> roll; // «отметка об условиях роспуска» written by hand; none: the letters of `marks`
    std::string note;           // «примечание»
    bool oversize = false;      // a dispatcher has written it down as out of gauge
    friend bool operator==(const HumpCar&, const HumpCar&) = default;
};
// The train the list was made of. The times are the game's clock, seconds from midnight; -1: not known.
struct HumpTrain {
    std::string number;
    std::string track;          // it came to
    std::int32_t arrived_s = -1;
    std::int32_t made_s = -1;   // the list was made
    std::int32_t car_mm = 0;    // a car's length, the train's mean; 0: not known
    friend bool operator==(const HumpTrain&, const HumpTrain&) = default;
};
// What a sorting list has beside its cuts. The cars go cut after cut; as many as the cuts have, or none of them is known.
struct HumpPaper {
    HumpTrain train;
    std::vector<HumpCar> cars;
    friend bool operator==(const HumpPaper&, const HumpPaper&) = default;
};

// Of HumpView::exits: a cut leaves it as fast as the next position can still take from it; as it is to come to the cars
// on its track; it rests there.
inline constexpr std::int32_t hump_exit_by_next = 9999;
inline constexpr std::int32_t hump_exit_by_join = 9998;
inline constexpr std::int32_t hump_exit_rest = 9997;

// What the ДСПГ's console asks.
struct HumpAsk {
    enum class What : std::uint8_t {
        watch,        // send the view: the console has just sat down
        mode,         // on: «П», the program; off: «М», one cut
        add,          // `track` joins the queue
        clear,        // the queue is emptied
        replace_down, // «Замена» is pressed ...
        replace_up,   // ... and let go, `track` typed meanwhile, empty: nothing was
        brake,        // retarder `brake` is held raised: repeated while it is; `on` false: let go
        latch,        // ... left raised, or not
        list,         // the sorting list is `cuts` now, with `paper`
        program,      // the list goes into the program from its row `row` on
        uncouple,     // on: the server uncouples the cuts by the list, else the shunter does
        automatic,    // on: «Торможение: автоматически», the server works the retarders; off: by hand
        lower,        // ... then: `brake` lies till the cut over it has left it, though the automation would raise it; `on` false: given back
    } what = What::watch;
    std::string track;
    std::int32_t brake = -1;
    std::int32_t row = 0;
    bool on = false;
    std::vector<HumpCut> cuts;
    HumpPaper paper;
};

// What it shows.
struct HumpView {
    struct Cut { // on the hump's switches
        std::uint32_t number = 0; // of this turn, from 1
        std::string track;        // where it goes; empty: it has no task
        std::string meant;        // ... and was to go, where that is another track
        std::int32_t row = -1;    // of the sorting list
        SectionId at = SectionId::none; // its first car
        std::int32_t cars = 0;
        std::int32_t speed_kmh = 0;
        bool standing = false; // it has stopped there
        friend bool operator==(const Cut&, const Cut&) = default;
    };
    struct Task {
        std::string track;
        std::int32_t row = -1;
        friend bool operator==(const Task&, const Task&) = default;
    };
    StationId station = StationId::none;
    bool program = true;     // «П»
    std::vector<Task> queue; // the first is «Очередной»
    bool zero = false;       // «00» is lit
    bool replacing = false;
    bool uncouple = false;
    std::uint32_t gone = 0; // cuts gone this turn
    std::vector<Cut> cuts;
    // Of Hump::brakes, bits: raised, left raised; a cut is over it; the nearest cut coming to its position comes to it;
    // raised by the automation; lowered by hand till the cut over it has left.
    enum Brake : std::uint8_t { raised = 1, stays = 2, under = 4, next = 8, works = 16, lowered = 32 };
    std::vector<std::uint8_t> brakes;
    bool automatic = false; // «Торможение: автоматически»
    // Then, of Hump::brakes: the most a cut leaves it at, tenths of km/h, or hump_exit_by_next, hump_exit_by_join,
    // hump_exit_rest; 0: there is nothing to go by, it does not brake. And `aims`: what is reckoned for the nearest cut
    // before it or on it; 0: there is none.
    std::vector<std::int32_t> exits, aims;
    std::vector<std::int32_t> push; // Hump::push; empty: not said
    // Two cuts are to come too close, by their numbers, and where. The signal is to be closed once the first of them is let
    // go; now; it is to stay closed; it is too late for that.
    struct Warning {
        enum class Kind : std::uint8_t { none, soon, stop, wait, late } kind = Kind::none;
        std::uint32_t ahead = 0, behind = 0;
        std::string where;
        friend bool operator==(const Warning&, const Warning&) = default;
    } warning;
    std::vector<std::int32_t> on_track, metres; // as HumpCars has them
    std::vector<HumpLying> lying;
    std::int32_t air = 0; // hundredths of kg/cm²
    bool compressor = false;
    std::vector<HumpCut> list;
    HumpPaper paper;         // the list's cars and train
    std::string code;        // the station's ЕСР code; empty: the map gives none
    std::string note;        // the last thing said to this console
    std::uint32_t notes = 0; // ... and how many there were
    friend bool operator==(const HumpView&, const HumpView&) = default;
};

// The brakes one key of a whole position works: those with a cut over them; with none there, the one the nearest cut
// comes to. Empty: nothing is coming.
[[nodiscard]] std::vector<std::size_t> hump_aim(const Hump& hump, const HumpView& view, std::uint8_t position);

[[nodiscard]] bool is_hump_message(std::string_view text) noexcept;
[[nodiscard]] std::string hump_ask_text(const HumpAsk& ask);
[[nodiscard]] std::string hump_ask_from(std::string_view text, HumpAsk& out); // the error, empty: none
// The sorting list and its paper go only when they are others (`list`); without them `out` keeps those it has.
[[nodiscard]] std::string hump_view_text(const HumpView& view, const Infrastructure& in, bool list = true);
[[nodiscard]] std::string hump_view_from(std::string_view text, const Infrastructure& in, HumpView& out);

class HumpGround;

class HumpControl {
public:
    HumpControl(const Infrastructure& in, std::size_t hump);
    ~HumpControl();
    // The hump's ways with their slopes (hump_ground.hpp): without them no retarder works by itself.
    void set_ground(std::shared_ptr<const HumpGround> ground);

    struct Note {
        bool alarm = false;
        std::string text;
    };
    struct Step {
        std::vector<CommandBody> commands; // to the interlocking, as the server's
        std::vector<Note> notes;           // for the journal
        // «Расцепка: сервер»: the coupling after the first `cars` cars of the body that `lead` leads is to be opened,
        // once it is over the crest (whoever knows the ground says when).
        struct Uncouple {
            std::uint64_t lead = 0;
            std::int32_t cars = 0;
        };
        std::optional<Uncouple> uncouple;
    };

    void ask(const HumpAsk& ask, Tick now);
    void vacate(); // nobody sits there any more: the retarders are let go
    void set_code(std::string code) { view_.code = std::move(code); } // the station's ЕСР code, as the host knows it
    // After the World's tick, with where the cars were in it.
    [[nodiscard]] Step step(const State& state, const HumpCars& cars);

    [[nodiscard]] const HumpView& view() const noexcept { return view_; }
    // The force of Hump::brakes[i], % of its retarders' greatest: with the air there is.
    [[nodiscard]] std::int32_t force(std::size_t brake) const;
    [[nodiscard]] const Hump& hump() const { return in_.humps[index_]; }

private:
    using Tries = std::vector<std::pair<SwitchId, std::uint8_t>>; // the throws asked for one cut, by switch
    struct Cut {
        std::uint64_t lead = 0;
        std::uint32_t number = 0;
        std::string track, meant;
        std::int32_t row = -1;
        std::size_t passed = 0; // switches of its way behind its first car
        Tries tries; // of those before it
        bool stray = false;
        bool arrived = false;
        std::uint32_t stands = 0; // ticks
        bool alarmed = false;
    };
    struct Brake {
        bool latched = false;
        bool held = false;
        Tick beat = 0;
        bool raised = false;
        bool works = false;   // raised by the automation ...
        double grade = 1.0;   // ... with this share of its force
        bool lowered = false; // by hand, though the automation ...
        std::uint64_t lowered_for = 0; // ... till this one has left it; 0: the next to come
    };
    // A cut over a retarder under the automation, by its first car.
    struct Over {
        std::size_t brake = 0;
        std::uint64_t lead = 0;
        double left = 0.0;    // m till it has left it
        double speed = 0.0;   // m/s, last seen
        double limit = 0.0;   // ... it is not to leave faster than: said if it does; 0: nothing is said
        double norm = 0.0;    // ... it is let go faster than its norm, not to stop short ...; 0: it is not
        bool hurried = false; // ... or for the sake of the one behind it
        bool empty = false;
        bool by_hand = false; // the ДСПГ has had a hand in it
        bool braked = false;  // by the automation
        bool stopped = false; // told of
    };
    struct Braking; // hump_braking.hpp: the cuts on their ways

    [[nodiscard]] const Hump::Track* track(std::string_view number) const;
    [[nodiscard]] bool on_tree(SectionId section) const;
    void say(bool alarm, std::string text);
    void tell(std::string text); // to the console alone
    void feed();
    void follow(const State& state, const HumpCars& cars);
    void switches(const State& state, bool lit, Step& out);
    void brakes(const State& state, const HumpCars& cars, Step& out);
    // hump_braking.cpp
    void look(const State& state, const HumpCars& cars); // where the cuts are on their ways; how fast one has come to the cars before it
    void plan(const State& state, const HumpCars& cars); // what each retarder is to leave each cut with
    void automation(const State& state, const HumpCars& cars);
    [[nodiscard]] std::string name_of(std::uint64_t lead) const;
    [[nodiscard]] std::uint32_t number_of(std::uint64_t lead) const; // of a cut let go; 0: it has none
    [[nodiscard]] std::string brake_name(std::size_t brake) const;
    [[nodiscard]] double air_share() const; // of the retarders' force
    [[nodiscard]] const Hump::Track* goes_to(const HumpCars::Body& body) const; // the track it is on, its task's; null: none is known
    [[nodiscard]] bool comes_to(const State& state, const HumpCars::Body& body, std::size_t brake) const; // on its way, or as the switches lie
    void aim(const State& state, const HumpCars& cars);

    const Infrastructure& in_;
    std::size_t index_;
    std::vector<SectionId> tree_; // the sections of its switches
    HumpView view_;
    std::vector<Cut> cuts_; // the oldest first
    // The cars let go that have not come to the first switch yet, by their first car: the program's next tasks are
    // theirs, though the signal be closed behind them.
    std::vector<std::uint64_t> coming_;
    std::vector<Brake> brakes_;
    std::vector<Over> over_;
    std::unique_ptr<Braking> braking_;
    std::vector<std::pair<std::uint64_t, std::string>> named_; // the cuts' names for what is said of them, by their first car
    std::vector<Note> notes_;
    std::size_t fed_ = 0; // the rows of the list given to the program
    bool feeding_ = false;
    std::uint32_t shifts_ = 0;
    std::uint32_t replace_at_ = 0; // `shifts_` when «Замена» was pressed
    bool insert_ = false;
    Tick zero_until_ = 0;
    Tries front_tries_;
    double air_ = 0.0;            // thousandths of kg/cm²
};

} // namespace openrts::signalling
