// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The codes in the rails (АЛСН), section by section (docs/native-signalling-implementation.md, "Codes in the rails").
// Two questions, apart from each other:
//   1. Is a section coded now, and which way: a stretch's blocks the way its direction is set, the sections of a train
//      route, a station's main tracks. What depends on the road is CodingSettings.
//   2. By what code: by what lies at the end of the coded piece, a signal or the border of a block without a mast. The
//      rules are a table of their own (signalling/data/cis/coding.json5) and know no lamps, so a line run by the cab
//      signal alone is coded by them too.
//
// Worked out from the infrastructure, the state and the tables alone, nothing kept: the server asks for the sections the
// trains' ends are on, a console for those it shows, and both get the same. When the code changes is thereby known too:
// as an end crosses a joint, or as what lies ahead changes. How long the cab takes to show it, the white and the red
// after КЖ are the locomotive's (simulation/klub.hpp, simulation/signal_reading.hpp).

#include <openrts/signalling/aspect_table.hpp>
#include <openrts/signalling/explain.hpp>
#include <openrts/signalling/infrastructure.hpp>
#include <openrts/signalling/state.hpp>

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace openrts::signalling {

// What is coded, where it depends on the road.
struct CodingSettings {
    bool side_tracks = false;    // a station's tracks that are not main ones, and the routes onto them
    bool diverging = false;      // a route over a switch's minus: its sections between the station's tracks and the stretch
    bool invitation = false;     // a route set by the invitation signal
    bool semi_automatic = false; // a stretch with the semi-automatic block; false: not given (SectionCode::given)
    std::map<SectionId, bool> tracks; // a station's track by itself, over `side_tracks`
    friend bool operator==(const CodingSettings&, const CodingSettings&) = default;
};

class CodingTable {
public:
    // Reads a table's text. Null when anything is wrong with it, and `errors` says what, in the interface's language.
    [[nodiscard]] static std::shared_ptr<const CodingTable> read(std::string_view text, std::vector<std::string>& errors);
    // The one built into the program (signalling/data/cis/coding.json5), and its text.
    [[nodiscard]] static const std::shared_ptr<const CodingTable>& built_in();
    [[nodiscard]] static std::string_view built_in_text();

    [[nodiscard]] const CodingSettings& settings() const noexcept { return settings_; }
    // The rules' names, in the table's order.
    [[nodiscard]] const std::vector<std::string>& rules() const noexcept { return rules_; }
    struct Answer {
        CabCode code = CabCode::none;
        std::uint8_t rule = 0; // in rules()
    };
    [[nodiscard]] Answer answer(Permit permit, SpeedHere speed, NextWord next) const { return answers_[place(permit, speed, next)]; }

private:
    friend struct CodingTableReader;
    static constexpr std::size_t permits = 5, speeds = 3, nexts = 4;
    static constexpr std::size_t place(const Permit p, const SpeedHere s, const NextWord n) {
        return (static_cast<std::size_t>(p) * speeds + static_cast<std::size_t>(s)) * nexts + static_cast<std::size_t>(n);
    }
    CodingSettings settings_;
    std::vector<std::string> rules_;
    std::array<Answer, permits * speeds * nexts> answers_{};
};

// Why a section is coded, or why it is not.
enum class CodeWhy : std::uint8_t {
    // Coded, by what lies ahead (or, by that, without a code):
    block, // a block of a stretch, the way its direction is set
    route, // a section of a train route
    track, // a station's track, towards the signal at its end
    // No code (of a section no train route runs over at all: not given):
    against,        // the stretch, or the route, runs the other way
    turning,        // the stretch's direction is changing
    semi_automatic, // the semi-automatic block: not given
    no_route,       // no route leads over the switches
    shunting,       // a shunting route's
    invitation,     // a train goes by the invitation signal
    closed,         // the route's signal has not opened yet
    side_track,     // the track is not coded, nor is the way onto it
    diverging,      // off the straight way
    no_signal,      // the interlocking knows of nothing at the end that tells a train anything (the line's edge): not given
    shunted,        // another train stands between: its wheels take the code
};

struct SectionCode {
    CabCode code = CabCode::none;
    CodeWhy why = CodeWhy::no_route;
    bool given = true;   // false: the cab reads the signals, as where openRTS does not light them
    std::int8_t dir = 0; // the way it is coded for
    RouteInstanceId route = RouteInstanceId::none; // the one that leads over the section
    // What the code tells of: a signal, a block's border (als_only). None: nothing.
    SignalId ahead = SignalId::none;
    std::uint8_t rule = 0;   // in CodingTable::rules(); of the three `why`s that code
    bool by_lights = false;  // the lights of that signal ask for more care than the rule: theirs is the code
    bool by_map = false;     // ... or the map's lights at a zone's border do (State::seen)
    SectionId taken = SectionId::none; // `shunted`: who by stands there
    friend bool operator==(const SectionCode&, const SectionCode&) = default;
};
// The stricter of two codes; no code is none of them.
[[nodiscard]] CabCode stricter(CabCode a, CabCode b) noexcept;

class Coding {
public:
    // `in` and `aspects` (the World's, or the built-in one of a console) outlive it.
    Coding(const Infrastructure& in, const AspectTable& aspects, std::shared_ptr<const CodingTable> table = CodingTable::built_in());

    CodingSettings settings; // the table's own at the start
    [[nodiscard]] const CodingTable& table() const noexcept { return *table_; }
    [[nodiscard]] const AspectTable& aspects() const noexcept { return aspects_; }

    // The code a train gets on a section, its end there facing `dir` (+1, -1).
    [[nodiscard]] SectionCode code(const State& state, SectionId section, int dir) const;
    // The way a section is coded now, or a train on it faces; 0: neither.
    [[nodiscard]] int way(const State& state, SectionId section) const;
    // The signal, or the border without a mast, the block a section of a stretch is in ends at, the way its switches
    // lie; `between`: the sections up to it.
    [[nodiscard]] SignalId ahead_of(const State& state, SectionId section, int dir, std::vector<SectionId>* between = nullptr) const;
    // A station's main track: by its Roman number; at a station that numbers none so, one with a way straight in and
    // straight out.
    [[nodiscard]] bool main_track(const SectionId section) const { return main_[ix(section)] != 0; }
    // A station's track with a code: a main one, or as the settings have it.
    [[nodiscard]] bool coded_track(SectionId section) const;
    // From a place on an edge (mm from its a) to that signal as the switches lie; -1: the way does not come to it.
    [[nodiscard]] std::int64_t distance_mm(const State& state, std::uint32_t edge, std::int64_t at_mm, int dir, SignalId ahead) const;

private:
    [[nodiscard]] static std::size_t place(const SectionId s, const int dir) { return ix(s) * 2 + (dir > 0 ? 1 : 0); }
    [[nodiscard]] std::uint32_t next_edge(const State& state, std::uint32_t edge, int& dir) const; // the way the switches lie; `dir` over it
    [[nodiscard]] SectionId next_section(const State& state, SectionId section, int& dir) const;
    SectionCode& by_ahead(SectionCode& out, const State& state, SignalId ahead) const;

    const Infrastructure& in_;
    const AspectTable& aspects_;
    std::shared_ptr<const CodingTable> table_;
    struct Of { // a stretch's track
        StretchId stretch = StretchId::none;
        std::uint8_t track = 0;
    };
    std::vector<Of> of_;           // by section: a stretch's, the switches of a branch in the middle of one with them
    std::vector<char> main_;       // by section
    std::vector<char> routed_;     // by section: a train route runs over it
    std::vector<SignalId> behind_; // by place(): the train signal, or the border, right past the section
};

// The words of it, for a console's card and the server's: «Ж», «КЖ», «нет».
[[nodiscard]] const char* code_text(CabCode code);
struct CodeWords {
    std::string code;    // «Ж»
    std::string summary; // «Ж: впереди светофор Ч1, открыт, следующий за ним закрыт»
};
[[nodiscard]] CodeWords code_words(const Infrastructure& in, const Coding& coding, const State& state, SectionId section, const SectionCode& code);

// "Why this code", as "why does it show that" of a signal (explain.hpp): the section's, the way it is coded now or the
// train on it faces. `Explanation::open`: there is a code.
[[nodiscard]] Explanation explain_code(const Infrastructure& in, const Coding& coding, const State& state, SectionId section);

// The part of a line whose codes are openRTS's, as a server tells its consoles of it: they work the codes out themselves.
struct CodedLine {
    CodingSettings settings;
    std::vector<SectionId> sections; // in order; none: the whole line goes by the map's signals
    friend bool operator==(const CodedLine&, const CodedLine&) = default;
};

} // namespace openrts::signalling
