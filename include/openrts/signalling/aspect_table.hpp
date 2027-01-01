// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// What a signal shows, by a table (docs/native-signalling-implementation.md, "The aspect table"). A situation, all
// a rule may know of a signal, becomes an indication in three steps:
//   1. the meaning: the first rule of the table whose conditions the situation meets;
//   2. the aspect: the lights that say it on a mast with every lens the rules speak of;
//   3. the mast: the lights it has in place of those it has not.
// Every rule has a lasting name («entry.diverging.next_closed»); the indication carries it, so "why these lights"
// is answered by the name and not by a number that moves with every row put in.
//
// The table is data (signalling/data/cis/aspects.json5, built into the program); another text may be given in its
// place. It is read strictly: a word it does not know, a rule nothing comes to, a situation without a rule, a rule
// that would open a signal the interlocking has not opened — each is an error, and the table is not taken.
//
// The rules decide the lights alone. Whether a signal may open is the interlocking's (conditions.hpp, to_open), and
// it comes here as a fact.

#include <openrts/signalling/infrastructure.hpp>
#include <openrts/signalling/state.hpp>

#include <algorithm>
#include <array>
#include <concepts>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace openrts::signalling {

// The facts, in the order the table asks them. The words of each, as the table's file has them, are in
// aspect_table.cpp in the same order; a fact that does not concern a signal has the first of them.
enum class Fact : std::uint8_t {
    signal, // SignalPart
    // A block signal's.
    border,    // 0 a block ends at it, 1 through (Signal::through), 2 on no stretch
    direction, // of the stretch's track: 0 set this way, 1 against, 2 changing
    block,     // the block past it: 0 free, 1 occupied, 2 not known
    // A signal's of a station.
    invitation, // the invitation is lit
    route,      // the route set from it, its signal opened by the interlocking: 0 closed, 1 shunting, 2 train
    move,       // a signal onto a depot's track: a shunting route leads past it, its own or one from further back
    // The train route's.
    way,        // 0 reception, 1 departure
    part,       // onto a part of a track, up to the signal that divides it (Route::three_yellows)
    cab,        // onto the wrong track of a stretch with no block signals that way: by the cab signal
    diverging,  // over a switch's minus
    side_track, // from a track that is not a main one
    // Ahead.
    lamp_out,     // its own: 0 none, 1 a permissive lamp, 2 the red one (LampFault)
    next,         // the next signal: 0 none, 1 closed for a train, 2 open
    next_reduced, // ... open with lights that ask for a reduced speed past it
    next_red_out, // ... a block signal whose red lamp is out: its red is shown here
    four_aspect,  // a mast of a four-aspect block (Signal::four_aspect), the next signal open at full speed
    next_last,    // ... the next one says that the one after it is closed: two blocks are free here and no more
    // The mast's lenses.
    yellow, // 0 none, 1 one, 2 more
    green,
    blue,
    white,
    count
};
inline constexpr std::size_t fact_count = static_cast<std::size_t>(Fact::count);

// What a signal is for the rules: its kind, but a mast of a green and a red onto a depot's track apart (Signal::inward).
enum class SignalPart : std::uint8_t { entry, exit, route, shunt, block, depot };

// Every fact of a signal (a rule asks only for some; World asks for them one by one).
struct Situation {
    std::array<std::uint8_t, fact_count> of{};
    [[nodiscard]] std::uint8_t operator[](const Fact f) const { return of[static_cast<std::size_t>(f)]; }
    std::uint8_t& operator[](const Fact f) { return of[static_cast<std::size_t>(f)]; }
};
// Which words a fact can have beside the facts before it, a bit each (a block signal has no route, an entry signal
// no shunting one…): what the table's checks go through, and a test that goes through everything.
[[nodiscard]] std::uint8_t possible_words(const Situation& before, Fact fact);
// Each situation there can be.
void every_situation(const std::function<void(const Situation&)>& each);
// "signal: entry, route: train, next: closed": the facts of a mask as the table's file writes them.
[[nodiscard]] std::string situation_text(const Situation& situation, std::uint32_t facts = 0xFFFFFFFFu);

// The aspect's word in the table and in the journals: "two_yellow_flashing".
[[nodiscard]] std::string_view aspect_key(Aspect aspect);

// What a meaning lets past.
enum class Permit : std::uint8_t { none, stop, invitation, shunting, train };
enum class SpeedHere : std::uint8_t { none, full, reduced };
// What it says of the next signal.
enum class NextWord : std::uint8_t { none, closed, reduced, open };
// What a cab reads in the rails before the signal (АЛСН): no code, КЖ, Ж, З.
enum class CabCode : std::uint8_t { none, red_yellow, yellow, green };

struct Meaning {
    std::string name; // "reduced_next_closed"
    Permit permit = Permit::stop;
    SpeedHere speed = SpeedHere::none;
    NextWord next = NextWord::none;
    Aspect aspect = Aspect::red;
    CabCode code = CabCode::red_yellow;
};

// A rule or a mast's replacement by its place in the table; what is written down is its name.
enum class RuleId : std::uint16_t { none = 0xFFFFu };

struct Indication {
    std::uint8_t meaning = 0;       // the rule's (AspectTable::meaning); on a mast without the lenses the lights say another
    Aspect aspect = Aspect::red;    // the lights
    bool reduced = false;           // the lights ask for a reduced speed past the signal: the one before it says so
    CabCode code = CabCode::none;   // the lights'
    RuleId rule = RuleId::none;     // the rule that gave the meaning
    RuleId mast = RuleId::none;     // the mast's replacement, where the lenses asked for one
};

class AspectTable {
public:
    // Reads a table's text. Null when anything is wrong with it, and `errors` says what, in the interface's
    // language, each with its place.
    [[nodiscard]] static std::shared_ptr<const AspectTable> read(std::string_view text, std::vector<std::string>& errors);
    // The table built into the program: the CIS one (signalling/data/cis/aspects.json5), and its text.
    [[nodiscard]] static const std::shared_ptr<const AspectTable>& built_in();
    [[nodiscard]] static std::string_view built_in_text();

    [[nodiscard]] const std::string& profile() const noexcept { return profile_; }
    [[nodiscard]] const std::vector<Meaning>& meanings() const noexcept { return meanings_; }
    [[nodiscard]] const Meaning& meaning(const Indication& i) const { return meanings_[i.meaning]; }
    // The names, in the table's order; a rule written for several signals is one for each of them.
    [[nodiscard]] const std::vector<std::string>& rules() const noexcept { return rules_; }
    [[nodiscard]] const std::vector<std::string>& masts() const noexcept { return masts_; }
    [[nodiscard]] std::string_view rule(const Indication& i) const { return name_in(rules_, i.rule); }
    [[nodiscard]] std::string_view mast(const Indication& i) const { return name_in(masts_, i.mast); }
    // The facts the rule itself names in its conditions, a bit each (1 << Fact): with a situation they say in words
    // when the rule is used (situation_text here, the interface's words in explain.hpp).
    [[nodiscard]] std::uint32_t rule_facts(const Indication& i) const { return facts_in(rule_facts_, i.rule); }
    [[nodiscard]] std::uint32_t mast_facts(const Indication& i) const { return facts_in(mast_facts_, i.mast); }
    // What a cab reads before a signal with these lights.
    [[nodiscard]] CabCode code(const Aspect aspect) const { return codes_[static_cast<std::size_t>(aspect)]; }

    // The questions of the table as a tree: each node asks one fact, a leaf is an answer. A rule's facts that do
    // not matter in a situation are not asked for.
    struct Tree {
        static constexpr std::uint16_t leaf = 0x8000u;
        struct Node {
            Fact fact = Fact::signal;
            std::uint16_t first = 0; // in `to`, one for each word of the fact
        };
        std::vector<Node> nodes;
        std::vector<std::uint16_t> to; // a node, or `leaf` and the answer's number
        std::uint16_t root = leaf;
        template <class Ask> [[nodiscard]] std::uint16_t answer(Ask&& ask, std::uint16_t from) const {
            while ((from & leaf) == 0) from = to[nodes[from].first + ask(nodes[from].fact)];
            return static_cast<std::uint16_t>(from & ~leaf);
        }
        // Where the questions begin once those among `first` are answered.
        template <class Ask> [[nodiscard]] std::uint16_t start(Ask&& ask, const std::initializer_list<Fact> first) const {
            auto at = root;
            while ((at & leaf) == 0 && std::find(first.begin(), first.end(), nodes[at].fact) != first.end()) at = to[nodes[at].first + ask(nodes[at].fact)];
            return at;
        }
    };
    // `ask(Fact)` gives the fact's word.
    template <std::invocable<Fact> Ask> [[nodiscard]] const Indication& indicate(Ask&& ask) const { return answers_[tree_.answer(ask, tree_.root)]; }
    // Do the lights ask for a reduced speed past the signal? As Indication::reduced, by fewer questions: the
    // signal before asks this of the next one.
    template <class Ask> [[nodiscard]] bool reduces(Ask&& ask) const { return reducing_.answer(ask, reducing_.root) == 2; }
    // Does it say that the next signal is closed, at full speed past itself (one block is free)? The same way.
    template <class Ask> [[nodiscard]] bool last(Ask&& ask) const { return last_.answer(ask, last_.root) == 2; }
    [[nodiscard]] const Indication& indicate(const Situation& s) const {
        return indicate([&](const Fact f) { return s[f]; });
    }

    // How large the trees are (for a report).
    [[nodiscard]] std::size_t questions() const noexcept { return tree_.nodes.size(); }
    [[nodiscard]] std::size_t answers() const noexcept { return answers_.size(); }

private:
    friend class AspectRound;
    friend struct SignalNow;
    friend struct AspectTableReader;
    static std::string_view name_in(const std::vector<std::string>& names, const RuleId id) {
        return static_cast<std::size_t>(id) < names.size() ? std::string_view(names[static_cast<std::size_t>(id)]) : std::string_view();
    }
    static std::uint32_t facts_in(const std::vector<std::uint32_t>& facts, const RuleId id) {
        return static_cast<std::size_t>(id) < facts.size() ? facts[static_cast<std::size_t>(id)] : 0;
    }
    std::string profile_;
    std::vector<Meaning> meanings_;
    std::vector<std::string> rules_, masts_;
    std::vector<std::uint32_t> rule_facts_, mast_facts_; // by rule, by mast
    std::array<CabCode, aspect_count> codes_{};
    std::vector<Indication> answers_; // the first: closed, for what cannot be
    Tree tree_, reducing_, last_;     // the second's and the third's answers: 1 no, 2 yes
};

// --- On a line (situation.cpp)

// What the signal shows now, by the infrastructure and the state alone.
[[nodiscard]] Indication indication(const AspectTable& table, const Infrastructure& in, const State& state, SignalId signal);
// All its facts now.
[[nodiscard]] Situation situation(const AspectTable& table, const Infrastructure& in, const State& state, SignalId signal);
// What the route's signal would show with the route set and open, its lamps whole, and the next signal so.
[[nodiscard]] Indication indication(const AspectTable& table, const Infrastructure& in, const Route& route, NextWord next);

// The signal lets a train past: a block signal by its block and the stretch's direction, a station's by a train
// route with its signal open. No signal (none) does.
[[nodiscard]] bool open_for_train(const Infrastructure& in, const State& state, SignalId signal);
// A departure onto the wrong track of a stretch with two tracks or more (a single track has none).
[[nodiscard]] bool leaves_wrong_way(const Infrastructure& in, const Route& route);
// ... where no block signal stands for that way: the train runs there by its cab signal.
[[nodiscard]] bool leaves_by_cab_signal(const Infrastructure& in, const Route& route);

} // namespace openrts::signalling
