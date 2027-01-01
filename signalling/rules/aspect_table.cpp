// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The aspect table (include/openrts/signalling/aspect_table.hpp): its text read and checked, the tree of questions
// made of its rules. The rules are gone through once, here: every situation there can be comes to a rule or is told
// as a gap, and a rule none comes to is told too. What the interlocking runs is the tree.

#include <openrts/signalling/aspect_table.hpp>

#include <openrts/core/json5.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <stdexcept>
#include <utility>

#include "aspects_cis.inc"

namespace openrts::signalling {

using core::json5::Value;
using ui::tr;
using ui::trf;

namespace {

constexpr std::string_view format_name = "openrts.signalling.aspects";
constexpr int format_number = 1;

using Words = std::span<const std::string_view>;

struct FactWords {
    std::string_view name;
    Words words;
};

constexpr std::string_view signal_words[]{"entry", "exit", "route", "shunt", "block", "depot"};
constexpr std::string_view border_words[]{"ends", "through", "no_stretch"};
constexpr std::string_view direction_words[]{"set", "against", "changing"};
constexpr std::string_view block_words[]{"free", "occupied", "unknown"};
constexpr std::string_view yes_words[]{"false", "true"};
constexpr std::string_view route_words[]{"closed", "shunting", "train"};
constexpr std::string_view way_words[]{"reception", "departure"};
constexpr std::string_view lamp_words[]{"none", "permissive", "red"};
constexpr std::string_view next_words[]{"none", "closed", "open"};
constexpr std::string_view lens_words[]{"none", "one", "more"};

// By Fact.
constexpr std::array<FactWords, fact_count> facts{{
    {"signal", signal_words},
    {"border", border_words},
    {"direction", direction_words},
    {"block", block_words},
    {"invitation", yes_words},
    {"route", route_words},
    {"move", yes_words},
    {"way", way_words},
    {"part", yes_words},
    {"cab", yes_words},
    {"diverging", yes_words},
    {"side_track", yes_words},
    {"lamp_out", lamp_words},
    {"next", next_words},
    {"next_reduced", yes_words},
    {"next_red_out", yes_words},
    {"four_aspect", yes_words},
    {"next_last", yes_words},
    {"yellow", lens_words},
    {"green", yes_words},
    {"blue", yes_words},
    {"white", yes_words},
}};
constexpr std::string_view permit_words[]{"none", "stop", "invitation", "shunting", "train"};
constexpr std::string_view speed_words[]{"none", "full", "reduced"};
constexpr std::string_view next_said_words[]{"none", "closed", "reduced", "open"};
constexpr std::string_view code_words[]{"none", "red_yellow", "yellow", "green"};
constexpr std::string_view aspect_words[]{"red",  "yellow", "two_yellow", "two_yellow_flashing", "green", "white", "blue", "invitation",
                                          "off", "yellow_flashing", "yellow_white", "green_white", "two_yellow_white", "two_yellow_flashing_white", "three_yellow",
                                          "yellow_green"};
static_assert(std::size(aspect_words) == aspect_count);

constexpr std::size_t of(const Fact f) { return static_cast<std::size_t>(f); }
constexpr std::uint8_t all_words(const Fact f) { return static_cast<std::uint8_t>((1u << facts[of(f)].words.size()) - 1u); }
constexpr std::uint8_t bit(const std::uint8_t word) { return static_cast<std::uint8_t>(1u << word); }

// The facts others hang on (possible_words): asked before those whatever the rules say of them themselves.
constexpr bool leads(const Fact f) {
    return f == Fact::signal || f == Fact::border || f == Fact::invitation || f == Fact::route || f == Fact::way || f == Fact::next;
}
constexpr bool of_mast(const Fact f) { return f == Fact::yellow || f == Fact::green || f == Fact::blue || f == Fact::white; }

// Does the fact concern such a signal at all?
bool concerns(const Fact f, const SignalPart part) {
    const bool station = part == SignalPart::entry || part == SignalPart::exit || part == SignalPart::route;
    switch (f) {
    case Fact::border:
    case Fact::direction:
    case Fact::block:
    case Fact::four_aspect:
    case Fact::next_last: return part == SignalPart::block;
    case Fact::invitation:
    case Fact::way:
    case Fact::part:
    case Fact::cab:
    case Fact::diverging:
    case Fact::side_track: return station;
    case Fact::route: return station || part == SignalPart::shunt;
    case Fact::move: return part == SignalPart::depot;
    case Fact::next:
    case Fact::next_reduced:
    case Fact::next_red_out: return station || part == SignalPart::block;
    default: return true;
    }
}

std::optional<std::uint8_t> word_of(const Words words, const std::string_view text) {
    for (std::size_t i = 0; i < words.size(); ++i)
        if (words[i] == text) return static_cast<std::uint8_t>(i);
    return std::nullopt;
}
std::string listed(const Words words) {
    std::string text;
    for (const auto w : words) text += (text.empty() ? "" : ", ") + std::string(w);
    return text;
}

// The lights let past what the meaning says they do. A depot's signal shows a green for the shunting onto its track.
bool says(const Aspect a, const Permit p) {
    switch (p) {
    case Permit::none: return a == Aspect::off;
    case Permit::stop: return a == Aspect::red || a == Aspect::blue;
    case Permit::invitation: return a == Aspect::invitation;
    case Permit::shunting: return a == Aspect::white || a == Aspect::green;
    case Permit::train: return train_aspect(a);
    }
    return false;
}

} // namespace

std::string_view aspect_key(const Aspect aspect) { return aspect_words[static_cast<std::size_t>(aspect)]; }

std::uint8_t possible_words(const Situation& s, const Fact f) {
    const auto part = static_cast<SignalPart>(s[Fact::signal]);
    if (f != Fact::signal && !concerns(f, part)) return bit(0);
    const bool train = part != SignalPart::block && s[Fact::route] == 2;
    switch (f) {
    case Fact::direction: return s[Fact::border] == 2 ? bit(0) : all_words(f);
    case Fact::route:
        // The interlocking keeps the signal closed under an invitation; no train goes by a shunting signal, no
        // shunting route begins at an entry one (routes.cpp).
        if (s[Fact::invitation] != 0) return bit(0);
        return part == SignalPart::entry ? static_cast<std::uint8_t>(bit(0) | bit(2)) : part == SignalPart::shunt ? static_cast<std::uint8_t>(bit(0) | bit(1)) : all_words(f);
    case Fact::way:
    case Fact::part:
    case Fact::diverging:
    case Fact::side_track: return train ? all_words(f) : bit(0);
    case Fact::cab: return train && s[Fact::way] == 1 ? all_words(f) : bit(0);
    case Fact::next: return train || part == SignalPart::block ? all_words(f) : bit(0);
    case Fact::next_reduced: return s[Fact::next] == 2 ? all_words(f) : bit(0);
    case Fact::next_red_out: return s[Fact::next] != 0 && s[Fact::next_reduced] == 0 ? all_words(f) : bit(0); // a block signal asks for no speed
    case Fact::four_aspect: return s[Fact::border] == 0 && s[Fact::next] == 2 && s[Fact::next_reduced] == 0 ? all_words(f) : bit(0);
    case Fact::next_last: return s[Fact::four_aspect] != 0 ? all_words(f) : bit(0);
    default: return all_words(f);
    }
}

void every_situation(const std::function<void(const Situation&)>& each) {
    const auto from = [&](const auto& self, const Situation& s, const std::size_t f) -> void {
        if (f == fact_count) return each(s);
        const auto possible = possible_words(s, static_cast<Fact>(f));
        for (std::uint8_t word = 0; word < facts[f].words.size(); ++word) {
            if ((possible & bit(word)) == 0) continue;
            auto next = s;
            next.of[f] = word;
            self(self, next, f + 1);
        }
    };
    from(from, Situation{}, 0);
}

std::string situation_text(const Situation& s, const std::uint32_t mask) {
    std::string text;
    for (std::size_t f = 0; f < fact_count; ++f) {
        if ((mask & (1u << f)) == 0) continue;
        text += (text.empty() ? "" : ", ") + std::string(facts[f].name) + ": " + std::string(facts[f].words[s.of[f]]);
    }
    return text;
}

struct AspectTableReader {
    std::vector<std::string>& errors;
    std::shared_ptr<AspectTable> table = std::make_shared<AspectTable>();

    using Allow = std::array<std::uint8_t, fact_count>; // the words a condition lets through, a bit each
    struct Row {
        std::string name;
        int line = 0;
        Allow allow{};
        std::uint8_t meaning = 0;
        bool used = false, opens = false; // it has been told already
    };
    struct Mast {
        std::string name;
        int line = 0;
        Allow allow{};
        std::uint32_t from = 0; // the aspects it stands in for
        std::uint32_t came = 0; // ... that came to it
        Aspect show = Aspect::red;
    };
    std::vector<Row> rows;
    std::vector<Mast> masts;
    std::vector<int> meaning_lines;

    // --- The text

    void fail(std::string text) { errors.push_back(std::move(text)); }

    const Value* member(const Value& root, const char* key, const core::json5::Kind kind) {
        const auto* v = root.find(key);
        if (!v) fail(trf("the aspect table has no «%s»", key));
        else if (v->kind != kind) {
            fail(trf("«%s» of the aspect table is not what is expected there (line %d)", key, v->line));
            return nullptr;
        }
        return v;
    }
    // A word out of a list: its number; an error otherwise.
    std::optional<std::uint8_t> word(const std::string& what, const std::string_view key, const Value* v, const Words words) {
        if (!v) {
            fail(trf("%s: there is no «%s»; it may be: %s", what.c_str(), std::string(key).c_str(), listed(words).c_str()));
            return std::nullopt;
        }
        const auto text = v->is_boolean() ? std::string(v->boolean ? "true" : "false") : v->is_string() ? v->string : v->is_number() ? core::json5::number(v->number) : std::string("?");
        const auto found = word_of(words, text);
        if (!found) fail(trf("%s: «%s» has no word «%s» (line %d); there are: %s", what.c_str(), std::string(key).c_str(), text.c_str(), v->line, listed(words).c_str()));
        return found;
    }
    // One word or a list of them, a bit each; 0: an error.
    std::uint32_t mask(const std::string& what, const std::string_view key, const Value& v, const Words words) {
        std::uint32_t out = 0;
        const std::span<const Value> list = v.is_array() ? std::span<const Value>(v.items) : std::span<const Value>(&v, 1);
        if (list.empty()) fail(trf("%s: «%s» is an empty list (line %d)", what.c_str(), std::string(key).c_str(), v.line));
        bool ok = !list.empty();
        for (const auto& one : list) {
            const auto w = word(what, key, &one, words);
            if (w) out |= 1u << *w;
            else ok = false;
        }
        return ok ? out : 0;
    }
    std::string named(const char* kind, const Value& v, std::string& name) {
        const auto* given = v.is_object() ? v.find("name") : nullptr;
        name = given && given->is_string() ? given->string : std::string();
        return trf("%s «%s» (line %d)", kind, name.c_str(), v.line);
    }
    void only(const std::string& what, const Value& v, const std::initializer_list<std::string_view> keys) {
        std::set<std::string_view> seen;
        for (const auto& [key, value] : v.members) {
            if (std::find(keys.begin(), keys.end(), key) == keys.end()) fail(trf("%s: «%s» is not known (line %d); there are: %s", what.c_str(), key.c_str(), value.line, listed(Words(keys.begin(), keys.size())).c_str()));
            else if (!seen.insert(key).second) fail(trf("%s: «%s» is written twice (line %d)", what.c_str(), key.c_str(), value.line));
        }
    }
    static bool lasting(const std::string_view name) {
        return !name.empty() && std::all_of(name.begin(), name.end(), [](const char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '.'; });
    }

    bool conditions(const std::string& what, const Value& v, Allow& allow, const bool mast) {
        for (std::size_t f = 0; f < fact_count; ++f) allow[f] = all_words(static_cast<Fact>(f));
        const auto* when = v.find("when");
        if (!when || !when->is_object()) {
            fail(trf("%s: there are no conditions «when»", what.c_str()));
            return false;
        }
        bool ok = true;
        std::set<std::string_view> seen;
        for (const auto& [key, value] : when->members) {
            const auto it = std::find_if(facts.begin(), facts.end(), [&](const FactWords& f) { return f.name == key; });
            if (it == facts.end()) {
                std::string names;
                for (const auto& f : facts) names += (names.empty() ? "" : ", ") + std::string(f.name);
                fail(trf("%s: an unknown condition «%s» (line %d); there are: %s", what.c_str(), key.c_str(), value.line, names.c_str()));
                ok = false;
                continue;
            }
            if (!seen.insert(key).second) {
                fail(trf("%s: «%s» is written twice (line %d)", what.c_str(), key.c_str(), value.line));
                ok = false;
            }
            const auto fact = static_cast<Fact>(it - facts.begin());
            if (!mast && of_mast(fact)) {
                fail(trf("%s: «%s» is of the mast's lenses, its place is in «masts» (line %d)", what.c_str(), key.c_str(), value.line));
                ok = false;
            }
            const auto words = mask(what, key, value, it->words);
            if (words == 0) ok = false;
            else allow[of(fact)] = static_cast<std::uint8_t>(words);
        }
        return ok;
    }

    void read_meanings(const Value& list) {
        for (const auto& [name, v] : list.members) {
            const auto what = trf("meaning «%s» (line %d)", name.c_str(), v.line);
            if (!lasting(name)) fail(trf("%s: a name is of small Latin letters, digits, «_» and «.»", what.c_str()));
            if (!v.is_object()) {
                fail(trf("%s: an object is expected", what.c_str()));
                continue;
            }
            only(what, v, {"permit", "speed", "next", "aspect", "code"});
            Meaning m;
            m.name = name;
            const auto permit = word(what, "permit", v.find("permit"), permit_words), aspect = word(what, "aspect", v.find("aspect"), aspect_words),
                       code = word(what, "code", v.find("code"), code_words);
            if (permit) m.permit = static_cast<Permit>(*permit);
            if (aspect) m.aspect = static_cast<Aspect>(*aspect);
            if (code) m.code = static_cast<CabCode>(*code);
            const auto *speed = v.find("speed"), *next = v.find("next");
            if ((m.permit == Permit::train) != (speed != nullptr) || (speed != nullptr) != (next != nullptr))
                fail(trf("%s: a train's meaning has «speed» and «next», any other neither", what.c_str()));
            else if (speed) {
                if (const auto w = word(what, "speed", speed, speed_words)) m.speed = static_cast<SpeedHere>(*w);
                if (const auto w = word(what, "next", next, next_said_words)) m.next = static_cast<NextWord>(*w);
            }
            if (permit && aspect && !says(m.aspect, m.permit))
                fail(trf("%s: the aspect «%s» does not say «permit: %s»", what.c_str(), std::string(aspect_words[*aspect]).c_str(), std::string(permit_words[*permit]).c_str()));
            if (std::any_of(table->meanings_.begin(), table->meanings_.end(), [&](const Meaning& other) { return other.name == name; }))
                fail(trf("%s: the name is taken", what.c_str()));
            table->meanings_.push_back(std::move(m));
            meaning_lines.push_back(v.line);
        }
        if (table->meanings_.size() > 255) fail(tr("the aspect table has too many meanings"));
    }

    void read_rules(const Value& list) {
        for (const auto& v : list.items) {
            std::string name;
            const auto what = named(tr("rule"), v, name);
            if (!v.is_object()) {
                fail(trf("%s: an object is expected", what.c_str()));
                continue;
            }
            only(what, v, {"name", "when", "means"});
            Row row;
            row.line = v.line;
            if (!conditions(what, v, row.allow, false)) continue;
            if (!v.find("when")->find("signal")) {
                fail(trf("%s: the condition «signal» is needed: at which signals the rule is", what.c_str()));
                continue;
            }
            const auto* means = v.find("means");
            const auto meaning = std::find_if(table->meanings_.begin(), table->meanings_.end(), [&](const Meaning& m) { return means && means->is_string() && m.name == means->string; });
            if (meaning == table->meanings_.end()) {
                fail(trf("%s: an unknown meaning «%s»", what.c_str(), means && means->is_string() ? means->string.c_str() : ""));
                continue;
            }
            row.meaning = static_cast<std::uint8_t>(meaning - table->meanings_.begin());
            // One for each of its signals.
            for (std::uint8_t part = 0; part < std::size(signal_words); ++part) {
                if ((row.allow[of(Fact::signal)] & bit(part)) == 0) continue;
                auto own = row;
                own.allow[of(Fact::signal)] = bit(part);
                own.name = name;
                static constexpr std::string_view place = "{signal}";
                if (const auto at = own.name.find(place); at != std::string::npos) own.name.replace(at, place.size(), signal_words[part]);
                const auto who = trf("rule «%s» (line %d)", own.name.c_str(), own.line);
                if (!lasting(own.name)) fail(trf("%s: a name is of small Latin letters, digits, «_» and «.»", who.c_str()));
                if (const auto same = std::find_if(rows.begin(), rows.end(), [&](const Row& r) { return r.name == own.name; }); same != rows.end())
                    fail(trf("%s: the name is taken by the rule of line %d; one for several signals has «{signal}» in its name", who.c_str(), same->line));
                for (std::size_t f = 1; f < fact_count; ++f)
                    if (own.allow[f] != all_words(static_cast<Fact>(f)) && !concerns(static_cast<Fact>(f), static_cast<SignalPart>(part)))
                        fail(trf("%s: the condition «%s» does not concern a signal «%s»", who.c_str(), std::string(facts[f].name).c_str(), std::string(signal_words[part]).c_str()));
                rows.push_back(std::move(own));
            }
        }
    }

    void read_masts(const Value& list) {
        for (const auto& v : list.items) {
            Mast mast;
            mast.line = v.line;
            const auto what = named(tr("replacement"), v, mast.name);
            if (!v.is_object()) {
                fail(trf("%s: an object is expected", what.c_str()));
                continue;
            }
            only(what, v, {"name", "from", "when", "show"});
            if (!lasting(mast.name)) fail(trf("%s: a name is of small Latin letters, digits, «_» and «.»", what.c_str()));
            if (const auto same = std::find_if(masts.begin(), masts.end(), [&](const Mast& m) { return m.name == mast.name; }); same != masts.end())
                fail(trf("%s: the name is taken by the replacement of line %d", what.c_str(), same->line));
            if (!conditions(what, v, mast.allow, true)) continue;
            const auto* from = v.find("from");
            if (!from) fail(trf("%s: there is no «%s»; it may be: %s", what.c_str(), "from", listed(aspect_words).c_str()));
            else mast.from = mask(what, "from", *from, aspect_words);
            const auto show = word(what, "show", v.find("show"), aspect_words);
            if (mast.from == 0 || !show) continue;
            mast.show = static_cast<Aspect>(*show);
            if ((mast.from & (1u << *show)) != 0) fail(trf("%s: «%s» stands in for itself", what.c_str(), std::string(aspect_words[*show]).c_str()));
            masts.push_back(std::move(mast));
        }
    }

    // The code and the speed of each aspect, by the meanings it says: a cab and the signal before see the lights, not the rule.
    std::array<bool, aspect_count> reduced{};
    void read_aspects() {
        std::array<const Meaning*, aspect_count> first{};
        for (const auto& m : table->meanings_) {
            auto& was = first[static_cast<std::size_t>(m.aspect)];
            if (!was) {
                was = &m;
                table->codes_[static_cast<std::size_t>(m.aspect)] = m.code;
                reduced[static_cast<std::size_t>(m.aspect)] = m.speed == SpeedHere::reduced;
            } else if (was->code != m.code || (was->speed == SpeedHere::reduced) != (m.speed == SpeedHere::reduced)) {
                fail(trf("the aspect «%s» has two codes or two speeds: by the meanings «%s» and «%s»", std::string(aspect_words[static_cast<std::size_t>(m.aspect)]).c_str(),
                         was->name.c_str(), m.name.c_str()));
            }
        }
        for (const auto& mast : masts)
            if (!first[static_cast<std::size_t>(mast.show)])
                fail(trf("replacement «%s» (line %d): no meaning has the aspect «%s», its code and speed are not known", mast.name.c_str(), mast.line,
                         std::string(aspect_words[static_cast<std::size_t>(mast.show)]).c_str()));
    }

    // --- The tree

    using Numbers = std::vector<std::uint16_t>;
    static constexpr std::uint16_t cannot_be = AspectTable::Tree::leaf; // the answer 0
    struct Known {
        Situation s;
        std::uint32_t known = 0, asked = 0; // a bit for each fact; asked: it could have been another
        [[nodiscard]] bool is(const Fact f, const std::uint8_t word) const { return (known & (1u << of(f))) != 0 && s[f] == word; }
    };
    std::map<std::pair<Fact, Numbers>, std::uint16_t> nodes;
    std::map<std::pair<std::uint16_t, std::uint16_t>, std::uint16_t> answers; // a rule and a mast
    std::vector<std::string> gaps;
    std::size_t gap_count = 0;

    static std::uint16_t node(AspectTable::Tree& tree, std::map<std::pair<Fact, Numbers>, std::uint16_t>& made, const Fact f, const Numbers& to) {
        // A question whose every answer leads to the same place is not asked.
        std::uint16_t same = cannot_be;
        bool differ = false;
        for (const auto t : to) {
            if (t == cannot_be) continue;
            if (same == cannot_be) same = t;
            else if (same != t) differ = true;
        }
        if (!differ) return same;
        const auto [it, fresh] = made.try_emplace({f, to}, static_cast<std::uint16_t>(tree.nodes.size()));
        if (fresh) {
            tree.nodes.push_back({f, static_cast<std::uint16_t>(tree.to.size())});
            tree.to.insert(tree.to.end(), to.begin(), to.end());
        }
        return it->second;
    }

    // The rules (or the masts) `left` in question, the facts from `f` on not looked at yet. `done(number, known)`:
    // the first of them meets all; no number: none is left.
    template <class List, class Done> std::uint16_t grow(const List& list, const std::size_t from, Numbers left, Known k, const Done& done) {
        const auto asks = [&](const std::uint16_t i, const std::size_t f) { return list[i].allow[f] != all_words(static_cast<Fact>(f)); };
        std::size_t f = from;
        for (; f < fact_count; ++f) {
            // What stands behind one that asks nothing more never gets its turn.
            for (std::size_t i = 0; i < left.size(); ++i) {
                bool more = false;
                for (std::size_t g = f; g < fact_count && !more; ++g) more = asks(left[i], g);
                if (more) continue;
                left.resize(i + 1);
                break;
            }
            if (left.empty()) return done(std::nullopt, k);
            bool first_asks = false;
            for (std::size_t g = f; g < fact_count && !first_asks; ++g) first_asks = asks(left.front(), g);
            if (!first_asks) return done(left.front(), k);
            const auto fact = static_cast<Fact>(f);
            const std::uint32_t this_bit = 1u << f;
            const bool wanted = std::any_of(left.begin(), left.end(), [&](const std::uint16_t i) { return asks(i, f); });
            if (!wanted && !leads(fact)) continue;
            const auto keep = [&](const std::uint8_t word) {
                Numbers kept;
                for (const auto i : left)
                    if ((list[i].allow[f] & bit(word)) != 0) kept.push_back(i);
                return kept;
            };
            if ((k.known & this_bit) != 0) {
                left = keep(k.s[fact]);
                continue;
            }
            const auto possible = possible_words(k.s, fact);
            k.known |= this_bit;
            if ((possible & (possible - 1)) == 0) {
                std::uint8_t word = 0;
                while ((possible & bit(word)) == 0) ++word;
                k.s[fact] = word;
                left = keep(word);
                continue;
            }
            k.asked |= this_bit;
            Numbers to(facts[f].words.size(), cannot_be);
            for (std::uint8_t word = 0; word < to.size(); ++word) {
                if ((possible & bit(word)) == 0) continue;
                auto next = k;
                next.s[fact] = word;
                to[word] = grow(list, f + 1, keep(word), std::move(next), done);
            }
            return node(table->tree_, nodes, fact, to);
        }
        return left.empty() ? done(std::nullopt, k) : done(left.front(), k);
    }

    // The lights open the signal: only where the interlocking has. Told once of a rule.
    void opened(Row& row, const Mast* mast, const Known& k) {
        const auto shown = mast ? mast->show : table->meanings_[row.meaning].aspect;
        const auto part = static_cast<SignalPart>(k.s[Fact::signal]);
        std::string needed;
        if (part == SignalPart::block) {
            if ((train_aspect(shown) || shown == Aspect::white || shown == Aspect::invitation) && !(k.is(Fact::border, 0) && k.is(Fact::direction, 0) && k.is(Fact::block, 0)))
                needed = "border: ends, direction: set, block: free";
        } else if (part == SignalPart::depot) {
            if ((train_aspect(shown) || shown == Aspect::white || shown == Aspect::invitation) && !k.is(Fact::move, 1)) needed = "move: true";
        } else if (train_aspect(shown)) {
            if (!k.is(Fact::route, 2)) needed = "route: train";
        } else if (shown == Aspect::white) {
            if (!k.is(Fact::route, 1)) needed = "route: shunting";
        } else if (shown == Aspect::invitation && !k.is(Fact::invitation, 1)) {
            needed = "invitation: true";
        }
        if (needed.empty() || row.opens) return;
        row.opens = true;
        if (mast && !train_aspect(table->meanings_[row.meaning].aspect))
            fail(trf("replacement «%s» (line %d) after the rule «%s» shows «%s» where the interlocking has not opened the signal; it needs: %s", mast->name.c_str(), mast->line, row.name.c_str(),
                     std::string(aspect_words[static_cast<std::size_t>(shown)]).c_str(), needed.c_str()));
        else fail(trf("rule «%s» (line %d) shows «%s» where the interlocking has not opened the signal; it needs: %s", row.name.c_str(), row.line,
                 std::string(aspect_words[static_cast<std::size_t>(shown)]).c_str(), needed.c_str()));
    }

    std::uint16_t answer(const std::uint16_t row, const std::optional<std::uint16_t> mast) {
        const auto [it, fresh] = answers.try_emplace({row, mast.value_or(0xFFFFu)}, static_cast<std::uint16_t>(table->answers_.size()));
        if (fresh) {
            Indication i;
            i.meaning = rows[row].meaning;
            i.aspect = mast ? masts[*mast].show : table->meanings_[i.meaning].aspect;
            i.reduced = reduced[static_cast<std::size_t>(i.aspect)];
            i.code = table->codes_[static_cast<std::size_t>(i.aspect)];
            i.rule = static_cast<RuleId>(row);
            if (mast) i.mast = static_cast<RuleId>(*mast);
            table->answers_.push_back(i);
        }
        return static_cast<std::uint16_t>(it->second | AspectTable::Tree::leaf);
    }

    void build() {
        table->answers_.push_back(Indication{}); // what cannot be: closed
        Numbers every(rows.size());
        for (std::size_t i = 0; i < every.size(); ++i) every[i] = static_cast<std::uint16_t>(i);
        table->tree_.root = grow(rows, 0, std::move(every), Known{}, [&](const std::optional<std::uint16_t> number, const Known& at) -> std::uint16_t {
            if (!number) {
                if (++gap_count <= 5) gaps.push_back(situation_text(at.s, at.asked));
                return cannot_be;
            }
            auto& row = rows[*number];
            row.used = true;
            const auto lights = table->meanings_[row.meaning].aspect;
            const auto light = 1u << static_cast<std::size_t>(lights);
            Numbers of_these;
            for (std::size_t i = 0; i < masts.size(); ++i)
                if ((masts[i].from & light) != 0) of_these.push_back(static_cast<std::uint16_t>(i));
            return grow(masts, 0, std::move(of_these), at, [&](const std::optional<std::uint16_t> mast, const Known& there) {
                if (mast) masts[*mast].came |= light;
                opened(row, mast ? &masts[*mast] : nullptr, there);
                return answer(*number, mast);
            });
        });
    }

    // The same tree with only one thing to tell; what the questions no longer change is not asked.
    template <class Tells> struct Shorter {
        const AspectTable& table;
        AspectTable::Tree& tree;
        Tells tells; // of an answer: is it so
        std::map<std::pair<Fact, Numbers>, std::uint16_t> nodes;
        std::map<std::uint16_t, std::uint16_t> made;
        std::uint16_t grow(const std::uint16_t at) {
            if (at == cannot_be) return at;
            if ((at & AspectTable::Tree::leaf) != 0) return static_cast<std::uint16_t>(AspectTable::Tree::leaf | (tells(table.answers_[at & ~AspectTable::Tree::leaf]) ? 2u : 1u));
            if (const auto it = made.find(at); it != made.end()) return it->second;
            const auto from = table.tree_.nodes[at];
            Numbers to;
            for (std::size_t w = 0; w < facts[of(from.fact)].words.size(); ++w) to.push_back(grow(table.tree_.to[from.first + w]));
            const auto one = node(tree, nodes, from.fact, to);
            made.emplace(at, one);
            return one;
        }
    };
    template <class Tells> void shorten(AspectTable::Tree& tree, Tells tells) {
        Shorter<Tells> shorter{*table, tree, std::move(tells), {}, {}};
        tree.root = shorter.grow(table->tree_.root);
    }

    void complete() {
        for (const auto& gap : gaps) fail(trf("no rule for: %s", gap.c_str()));
        if (gap_count > gaps.size()) fail(trf("... and for %zu more situations", gap_count - gaps.size()));
        std::size_t idle = 0;
        for (std::size_t i = 0; i < rows.size(); ++i) {
            if (rows[i].used || ++idle > 10) continue; // one wide rule put above may leave them all without work
            const auto covers = [&](const Row& above) {
                for (std::size_t f = 0; f < fact_count; ++f)
                    if ((rows[i].allow[f] & ~above.allow[f]) != 0) return false;
                return true;
            };
            const auto by = std::find_if(rows.begin(), rows.begin() + static_cast<std::ptrdiff_t>(i), covers);
            if (by != rows.begin() + static_cast<std::ptrdiff_t>(i))
                fail(trf("rule «%s» (line %d) is never used: «%s» (line %d) above it takes all it is for", rows[i].name.c_str(), rows[i].line, by->name.c_str(), by->line));
            else fail(trf("rule «%s» (line %d) is never used: the rules above take all it is for, or there is no such situation", rows[i].name.c_str(), rows[i].line));
        }
        if (idle > 10) fail(trf("... and %zu more rules are never used", idle - 10));
        for (const auto& mast : masts)
            for (std::size_t a = 0; a < aspect_count; ++a)
                if ((mast.from & ~mast.came & (1u << a)) != 0)
                    fail(trf("replacement «%s» (line %d): the aspect «%s» never comes to it", mast.name.c_str(), mast.line, std::string(aspect_words[a]).c_str()));
        for (std::size_t m = 0; m < table->meanings_.size(); ++m)
            if (std::none_of(rows.begin(), rows.end(), [&](const Row& r) { return r.meaning == m; }))
                fail(trf("meaning «%s» (line %d): no rule has it", table->meanings_[m].name.c_str(), meaning_lines[m]));
        if (gap_count > 0) return;
        shorten(table->reducing_, [](const Indication& i) { return i.reduced; });
        shorten(table->last_, [&](const Indication& i) {
            const auto& m = table->meanings_[i.meaning];
            return m.permit == Permit::train && m.next == NextWord::closed && !i.reduced;
        });
        // The answer of a signal would hang on the next one's, that one's on the one after it, round a ring for ever.
        const auto asks = [](const AspectTable::Tree& tree, const Fact f) { return std::any_of(tree.nodes.begin(), tree.nodes.end(), [&](const auto& n) { return n.fact == f; }); };
        if (asks(table->reducing_, Fact::next_reduced)) fail(tr("the aspect table: lights for a reduced speed may not hang on «next_reduced», the next signal's own"));
        if (asks(table->reducing_, Fact::next_last) || asks(table->last_, Fact::next_last))
            fail(tr("the aspect table: neither a reduced speed nor «the next signal is closed» may hang on «next_last», the next signal's own"));
    }

    void read(const std::string_view text) {
        const auto parsed = core::json5::parse(text);
        if (!parsed.ok()) {
            fail(trf("the aspect table does not read: %s", parsed.error.c_str()));
            return;
        }
        const auto& root = *parsed.value;
        if (!root.is_object()) {
            fail(tr("the aspect table is not an object"));
            return;
        }
        using core::json5::Kind;
        only(tr("the aspect table"), root, {"format", "version", "profile", "rules", "meanings", "masts"});
        const auto *format = member(root, "format", Kind::string), *version = member(root, "version", Kind::number), *profile = member(root, "profile", Kind::string),
                   *rules = member(root, "rules", Kind::array), *meanings = member(root, "meanings", Kind::object), *lenses = member(root, "masts", Kind::array);
        if (format && version && (format->string != format_name || version->number != format_number)) {
            fail(trf("the aspect table is «%s», version %s; this program reads «%s», version %d", format->string.c_str(), core::json5::number(version->number).c_str(),
                     std::string(format_name).c_str(), format_number));
            return;
        }
        if (!format || !version || !profile || !rules || !meanings || !lenses) return;
        table->profile_ = profile->string;
        read_meanings(*meanings);
        read_rules(*rules);
        read_masts(*lenses);
        read_aspects();
        if (rows.size() >= 0x7FFFu || masts.size() >= 0x7FFFu) fail(tr("the aspect table has too many rules"));
        // The rules are gone through only when each of them is understood: what is missing would be told as a gap.
        if (!errors.empty()) return;
        const auto asked = [](const Allow& allow) {
            std::uint32_t mask = 0;
            for (std::size_t f = 0; f < fact_count; ++f)
                if (allow[f] != all_words(static_cast<Fact>(f))) mask |= 1u << f;
            return mask;
        };
        for (const auto& r : rows) {
            table->rules_.push_back(r.name);
            table->rule_facts_.push_back(asked(r.allow));
        }
        for (const auto& m : masts) {
            table->masts_.push_back(m.name);
            table->mast_facts_.push_back(asked(m.allow));
        }
        build();
        complete();
    }
};

std::shared_ptr<const AspectTable> AspectTable::read(const std::string_view text, std::vector<std::string>& errors) {
    errors.clear();
    AspectTableReader reader{.errors = errors};
    reader.read(text);
    return errors.empty() ? reader.table : nullptr;
}

std::string_view AspectTable::built_in_text() { return {reinterpret_cast<const char*>(aspects_cis), sizeof aspects_cis - 1}; }

const std::shared_ptr<const AspectTable>& AspectTable::built_in() {
    static const auto table = [] {
        std::vector<std::string> errors;
        auto read = AspectTable::read(built_in_text(), errors);
        // Not to be met: openrts.signalling_aspects reads the same text.
        if (!read) throw std::logic_error("signalling/data/cis/aspects.json5: " + (errors.empty() ? std::string() : errors.front()));
        return read;
    }();
    return table;
}

} // namespace openrts::signalling
