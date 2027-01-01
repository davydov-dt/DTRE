// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The derivation's step 4: the route's track for the diagrams and its
// stations, tracks and parks (include/openrts/signalling/derive_stations.hpp).

#include <openrts/signalling/derive_stations.hpp>

#include <openrts/core/virtual_path.hpp>
#include <openrts/formats/route_database.hpp>
#include <openrts/formats/track_database.hpp>
#include <openrts/simulation/electronic_map.hpp>
#include <openrts/simulation/signals.hpp>
#include <openrts/simulation/station_routes.hpp>
#include <openrts/simulation/track_network.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <optional>
#include <queue>
#include <set>
#include <tuple>
#include <utility>

namespace openrts::signalling {
namespace {

using Span = RouteTrack::Span;

constexpr double tile_metres = 2048.0;

// ------------------------------------------------------------ text helpers

std::string trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n')) s.remove_suffix(1);
    return std::string(s);
}

bool starts(std::string_view s, std::string_view prefix) { return s.substr(0, prefix.size()) == prefix; }

// A UTF-8 string's letters.
std::vector<std::string_view> letters(const std::string_view s) {
    std::vector<std::string_view> out;
    for (std::size_t i = 0; i < s.size();) {
        const auto c = static_cast<unsigned char>(s[i]);
        const std::size_t n = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : 4;
        out.push_back(s.substr(i, std::min(n, s.size() - i)));
        i += n;
    }
    return out;
}

// Latin capitals that stand for Cyrillic ones in names ("HI" for «НI»;
// the Roman numerals I, V, X stay Latin).
std::string cyrillic_lookalikes(const std::string_view s) {
    static constexpr std::pair<char, std::string_view> map[] = {{'A', "А"}, {'B', "В"}, {'C', "С"}, {'E', "Е"}, {'H', "Н"},
                                                                {'K', "К"}, {'M', "М"}, {'O', "О"}, {'P', "Р"}, {'T', "Т"}};
    std::string out;
    for (const char c : s) {
        bool done = false;
        for (const auto& [latin, cyr] : map)
            if (c == latin) {
                out += cyr;
                done = true;
                break;
            }
        if (!done) out += c;
    }
    return out;
}

// A name's words with a Cyrillic letter in them, all in Cyrillic: a Latin letter there is a slip of
// the keyboard that looks the same (Novokuznetsk's label «Cибирь» with a Latin C). Only the letters
// search_form tells apart; a word all in Latin stays.
std::string words_in_one_script(const std::string_view name) {
    static constexpr std::pair<std::string_view, std::string_view> alike[] = {{"B", "В"}, {"C", "С"}, {"c", "с"}, {"H", "Н"}, {"P", "Р"},
                                                                              {"p", "р"}, {"X", "Х"}, {"x", "х"}, {"Y", "У"}, {"y", "у"}};
    const auto l = letters(name);
    const auto cyrillic = [](const std::string_view c) { return c.size() == 2 && (c[0] == '\xD0' || c[0] == '\xD1' || c[0] == '\xD2'); };
    const auto latin = [](const std::string_view c) { return c.size() == 1 && ((c[0] >= 'A' && c[0] <= 'Z') || (c[0] >= 'a' && c[0] <= 'z')); };
    std::string out;
    for (std::size_t i = 0; i < l.size();) {
        std::size_t end = i;
        bool any = false;
        for (; end < l.size() && (cyrillic(l[end]) || latin(l[end])); ++end) any = any || cyrillic(l[end]);
        if (end == i) {
            out += l[i++];
            continue;
        }
        for (; i < end; ++i) {
            auto letter = l[i];
            if (any)
                for (const auto& [from, to] : alike)
                    if (letter == from) letter = to;
            out += letter;
        }
    }
    return out;
}

// The first letter in capitals (Cyrillic а..я).
std::string capitalised(std::string s) {
    if (s.size() >= 2) {
        auto* p = reinterpret_cast<unsigned char*>(s.data());
        if (p[0] == 0xD0 && p[1] >= 0xB0 && p[1] <= 0xBF) p[1] = static_cast<unsigned char>(p[1] - 0x20);
        else if (p[0] == 0xD1 && p[1] >= 0x80 && p[1] <= 0x8F) {
            p[0] = 0xD0;
            p[1] = static_cast<unsigned char>(p[1] + 0x20);
        }
    }
    return s;
}

bool contains_word_park(const std::string_view s) {
    const std::string k = core::fold_case(s);
    return k.find("парк") != std::string::npos;
}

// A track's number as the diagrams write it: «3П» → «3», «1АП» → «1А».
std::string track_number(std::string n) {
    n = trim(n);
    const auto l = letters(n);
    if (l.size() >= 2 && l.back() == "П") {
        const auto prev = l[l.size() - 2];
        const bool digit = prev.size() == 1 && prev[0] >= '0' && prev[0] <= '9';
        const bool roman = prev == "I" || prev == "V" || prev == "X";
        const bool letter = prev == "А" || prev == "Б" || prev == "В" || prev == "Г";
        if (digit || roman || letter) n.resize(n.size() - l.back().size());
    }
    return n;
}

bool main_number(const std::string_view n) { return starts(n, "I") || starts(n, "V") || starts(n, "X"); }

// A station route's name with the author's mark of three yellows: «ЧМ1 => 1БП путь [три желтых]».
bool marks_three_yellows(const std::string_view name) {
    const auto k = core::fold_case(name);
    return k.find("три желтых") != std::string::npos || k.find("три жёлтых") != std::string::npos;
}

// The last hops of a station route's name onto a track: «Н => НМ1 => НМ32 => 14 путь» is from «НМ32» onto «14».
std::vector<std::pair<std::string, std::string>> receptions_named(const std::string_view name) {
    std::vector<std::pair<std::string, std::string>> out;
    std::string from;
    for (std::size_t at = 0; at <= name.size();) {
        const auto end = std::min(name.find("=>", at), name.size());
        const auto hop = trim(std::string(name.substr(at, end - at)));
        if (const auto word = hop.find(" путь"); word != std::string::npos && !from.empty()) out.push_back({from, track_number(hop.substr(0, word))});
        from = cyrillic_lookalikes(hop);
        at = end + 2;
    }
    return out;
}

// ------------------------------------------------------------ signal heads

// A head type's lenses top to bottom as letters (Y G R W B, x: a place this
// head does not light), empty for a logical head (no lights of its own).
std::string head_letters(const std::string_view type) {
    const std::string low = core::fold_case(type);
    if (starts(low, "t_always") || starts(low, "t_stop") || starts(low, "t_barrier") || low.find("route") != std::string::npos ||
        low.find("_back") != std::string::npos || low == "t_head_also" || low == "t_head_also_pred" || low.find("also_pred") != std::string::npos)
        return {};
    std::size_t at = std::string::npos;
    for (const std::string_view prefix : {"t_signal_head_", "t_signal_small_", "t_head_", "t_small_", "t_tunnel_"})
        if (starts(low, prefix)) {
            at = prefix.size();
            break;
        }
    if (at == std::string::npos) return {};
    std::string core(type.substr(at));
    if (const auto dash = core.find('-'); dash != std::string::npos) core.resize(dash);
    std::vector<std::string> groups;
    std::size_t start = 0;
    for (std::size_t i = 0; i <= core.size(); ++i)
        if (i == core.size() || core[i] == '_') {
            groups.push_back(core.substr(start, i - start));
            start = i + 1;
        }
    // Variants of a model, not lenses.
    std::erase_if(groups, [](const std::string& g) {
        const std::string k = core::fold_case(g);
        return k == "new" || k == "speciale" || k == "old" || k == "also" || k.empty() || (k.size() == 1 && k[0] >= '0' && k[0] <= '9');
    });
    if (groups.size() >= 2 && (groups.back() == "G" || groups.back() == "GG")) groups.pop_back(); // a green stripe
    std::string out;
    for (const auto& g : groups) {
        for (const auto letter : letters(g)) {
            if (letter == "Y" || letter == "G" || letter == "R" || letter == "W" || letter == "B") out += letter;
            else if (letter == "x" || letter == "X" || letter == "х" || letter == "Х") out += 'x';
            else if (letter == "I") out += 'W'; // the invitation's own white lens
        }
    }
    if (out.find_first_not_of('x') == std::string::npos) return {};
    return out;
}

std::string lenses_of(const std::vector<std::string>& types) {
    std::string merged;
    for (const auto& type : types) {
        const auto h = head_letters(type);
        if (h.size() > merged.size()) merged.resize(h.size(), 'x');
        for (std::size_t i = 0; i < h.size(); ++i)
            if (merged[i] == 'x' && h[i] != 'x') merged[i] = h[i];
    }
    std::string out;
    for (const char c : merged) {
        switch (c) {
        case 'Y': out += "Ж"; break;
        case 'G': out += "З"; break;
        case 'R': out += "К"; break;
        case 'W': out += "Б"; break;
        case 'B': out += "С"; break;
        default: break;
        }
    }
    return out;
}

bool roman_or_digit(const std::string_view letter) {
    return (letter.size() == 1 && ((letter[0] >= '0' && letter[0] <= '9') || letter[0] == 'I' || letter[0] == 'V' || letter[0] == 'X')) ||
           letter == "І";
}

SignalFunction classify(const std::string& raw, const std::uint32_t flags, const std::string& lenses, bool& wrong_track) {
    wrong_track = false;
    const std::string name = cyrillic_lookalikes(raw);
    const auto l = letters(name);
    const bool train_lenses = lenses.find("Ж") != std::string::npos || lenses.find("З") != std::string::npos;
    // Uspensk's «IН», «IIЧ»: a track's Roman numeral before the letter.
    std::size_t lead = 0;
    while (lead < l.size() && (l[lead] == "I" || l[lead] == "V" || l[lead] == "X")) ++lead;
    const std::string_view first = lead < l.size() ? l[lead] : std::string_view{};
    const std::string_view second = lead + 1 < l.size() ? l[lead + 1] : std::string_view{};
    if (flags == 1 || flags == 5) {
        wrong_track = (first == "Н" || first == "Ч") && (second == "Д" || second == "д" || (second == "Н" && lead + 2 < l.size() && l[lead + 2] == "Д"));
        return SignalFunction::entry;
    }
    // A mast for trains with no red or blue lens stops nobody: a repeater, or a distant signal out on the
    // line. By its name alone «ПЧ8» was an exit signal, with routes from it and to it.
    if (train_lenses && lenses.find("К") == std::string::npos && lenses.find("С") == std::string::npos) return SignalFunction::block;
    // 4 is only the mode a signal starts in, automatic block. A stretch's signals have it, and so do
    // the station signals on the main tracks where the route's author left trains to run through
    // (Pavlovsk's Околицы: ЧМ2А, ЧМ2Б, ЧМ2В, НМ1; testers 2026-12-27). By the name and a red lens
    // those are the station's own; without the lens a repeater, by any other name the stretch's.
    // A mast named «М…» with no lens for trains is a shunting signal in any mode (Немцово's М5 at the
    // crossing; a tester 2026-12-28: missing on the console).
    if (flags == 4 && (train_lenses || l.empty() || l[0] != "М")) {
        const bool own = (first == "Н" || first == "Ч") && (second == "М" || roman_or_digit(second));
        if (!own || lenses.find("К") == std::string::npos) return SignalFunction::block;
    }
    if (l.empty()) return train_lenses ? SignalFunction::exit : lenses.empty() ? SignalFunction::other : SignalFunction::shunt;
    if (l[0] == "М") return SignalFunction::shunt;
    if ((first == "Н" || first == "Ч") && second == "М") return SignalFunction::route;
    if (first == "Н" || first == "Ч") {
        if (second.empty() || second == "Д" || second == "д") {
            wrong_track = !second.empty();
            return SignalFunction::entry;
        }
        if (roman_or_digit(second)) return SignalFunction::exit;
        return train_lenses ? SignalFunction::exit : SignalFunction::shunt;
    }
    if (roman_or_digit(l[0]) && l[0] != "I" && l[0] != "V" && l[0] != "X") return SignalFunction::block;
    if (l[0] == "Г") return SignalFunction::shunt;
    if (train_lenses) return SignalFunction::exit;
    return lenses.empty() ? SignalFunction::other : SignalFunction::shunt;
}

// ------------------------------------------------------------ paths on the pieces

// The track between two places (piece, offset): the shortest way within
// `limit` metres, as spans; empty when there is none.
std::vector<Span> path_spans(const RouteTrack& t, const std::uint32_t pa, const double oa, const std::uint32_t pb, const double ob,
                             const double limit) {
    if (pa == pb) return {{pa, std::min(oa, ob), std::max(oa, ob)}};
    // States: (piece, end) reached at that end (0: a, 1: b); cost so far.
    struct State {
        double cost;
        std::uint32_t piece;
        int end;
        bool operator>(const State& o) const { return std::tie(cost, piece, end) > std::tie(o.cost, o.piece, o.end); }
    };
    std::map<std::pair<std::uint32_t, int>, double> best;
    std::map<std::pair<std::uint32_t, int>, std::pair<std::uint32_t, int>> came; // (piece, end entered) -> previous (piece, end left)
    std::priority_queue<State, std::vector<State>, std::greater<>> queue;
    const auto& A = t.pieces[pa];
    // Leaving piece pa at its a end (cost oa) or b end (cost length - oa).
    const auto leave = [&](const std::uint32_t piece, const int end, const double cost, const std::pair<std::uint32_t, int> from) {
        const auto& p = t.pieces[piece];
        const std::uint32_t node = end == 0 ? p.a : p.b;
        const auto& n = t.nodes[node];
        for (std::uint8_t k = 0; k < n.count; ++k) {
            const std::uint32_t q = n.pieces[k];
            if (q == no_piece) continue;
            const auto& Q = t.pieces[q];
            for (const int qe : {0, 1}) {
                if ((qe == 0 ? Q.a : Q.b) != node || (q == piece && qe == end)) continue;
                const auto key = std::pair{q, qe};
                if (const auto it = best.find(key); it != best.end() && it->second <= cost) continue;
                best[key] = cost;
                came[key] = from;
                queue.push({cost, q, qe});
            }
        }
    };
    leave(pa, 0, oa, {pa, 0});
    leave(pa, 1, A.length - oa, {pa, 1});
    while (!queue.empty()) {
        const State s = queue.top();
        queue.pop();
        if (s.cost > limit) break;
        if (const auto it = best.find({s.piece, s.end}); it != best.end() && it->second < s.cost) continue;
        const auto& P = t.pieces[s.piece];
        if (s.piece == pb) {
            std::vector<Span> out;
            out.push_back(s.end == 0 ? Span{pb, 0.0, ob} : Span{pb, ob, P.length});
            auto key = came[{s.piece, s.end}];
            // Walk back: `key` is the end a piece was left at.
            while (true) {
                if (key.first == pa) {
                    out.push_back(key.second == 0 ? Span{pa, 0.0, oa} : Span{pa, oa, A.length});
                    break;
                }
                out.push_back({key.first, 0.0, t.pieces[key.first].length});
                key = came[{key.first, 1 - key.second}];
            }
            std::reverse(out.begin(), out.end());
            return out;
        }
        leave(s.piece, 1 - s.end, s.cost + P.length, {s.piece, 1 - s.end});
    }
    return {};
}

// ------------------------------------------------------------ labels

struct Parsed {
    std::string station; // as written
    std::string number;
    std::string purpose;
};

// «<станция> п.<путь> (<назначение>)»; nothing when it is not one.
std::optional<Parsed> parse_label(const std::string_view text) {
    const std::string_view marker = " п.";
    const auto at = text.find(marker);
    if (at == std::string_view::npos || at == 0) return std::nullopt;
    Parsed p;
    p.station = trim(text.substr(0, at));
    std::string_view rest = text.substr(at + marker.size());
    while (!rest.empty() && rest.front() == ' ') rest.remove_prefix(1);
    std::size_t end = 0;
    while (end < rest.size() && rest[end] != ' ' && rest[end] != '(' && rest[end] != '[') ++end;
    p.number = trim(rest.substr(0, end));
    if (p.number.empty() || p.station.empty()) return std::nullopt;
    if (const auto open = rest.find('('); open != std::string_view::npos) {
        const auto close = rest.find(')', open);
        p.purpose = trim(rest.substr(open + 1, close == std::string_view::npos ? std::string_view::npos : close - open - 1));
    }
    return p;
}

} // namespace

const char* to_string(const SignalFunction function) noexcept {
    switch (function) {
    case SignalFunction::entry: return "entry";
    case SignalFunction::exit: return "exit";
    case SignalFunction::route: return "route";
    case SignalFunction::shunt: return "shunt";
    case SignalFunction::block: return "block";
    case SignalFunction::other: return "other";
    }
    return "other";
}

std::string station_key(const std::string_view name) {
    std::string out;
    bool space = false;
    for (const char c : ui::search_form(trim(name))) {
        if (c == ' ' || c == '\t') {
            space = true;
            continue;
        }
        if (space && !out.empty()) out += ' ';
        space = false;
        out += c;
    }
    return out;
}

namespace {

// What stands after a station's name (of its key: `suffix` in station_key's letters, the hyphen or the space with it)
// is a depot's or a track gang's: «-МВПС», «-Депо», «-ПМС», «-ПМС-191». After a hyphen only such a word is a park's
// (a dispatcher among the testers, 2026-12-30); a number or a name there is another station's.
bool names_works(const std::string_view suffix) {
    static const std::vector<std::string> words = [] {
        std::vector<std::string> out;
        for (const auto* word : {"МВПС", "Депо", "ПМС", "ТЧ", "ТЧэ", "ТЧМ", "ВЧД", "ВЧДЭ", "ПТОЛ"}) out.push_back(station_key(word));
        return out;
    }();
    for (std::size_t at = 0; at < suffix.size();) {
        const auto end = std::min(suffix.find_first_of(" -.()", at), suffix.size());
        if (std::find(words.begin(), words.end(), suffix.substr(at, end - at)) != words.end()) return true;
        at = end + 1;
    }
    return false;
}

// «%P граница подъездного пути ООО Фанера»: where an access track begins, marked by the map's author (2026-12-31).
// The works' name, the words for the boundary itself out of it, perhaps empty; nothing: another marker.
std::optional<std::string> access_marker(const std::string_view label) {
    const auto text = trim(label);
    std::size_t at = 0;
    for (const std::string_view letter : {"%P", "%p", "%П", "%п", "%Р", "%р"}) // Latin, and the Cyrillic letters of the same sound or look
        if (starts(text, letter)) at = letter.size();
    if (at == 0 || (text.size() > at && text[at] != ' ' && text[at] != ':' && text[at] != '-')) return std::nullopt;
    const auto rest = [](const std::string_view s) {
        const auto from = s.find_first_not_of(" \t:-");
        return from == s.npos ? std::string{} : std::string(s.substr(from));
    };
    auto name = rest(std::string_view(text).substr(at));
    const auto folded = core::fold_case(name);
    if (folded.size() == name.size())
        for (const std::string_view words : {"граница подъездного пути", "граница п/п", "граница"})
            if (starts(folded, words)) {
                name = rest(std::string_view(name).substr(words.size()));
                break;
            }
    if (!name.empty() && !starts(core::fold_case(name), "п/п")) name = "п/п " + name;
    return name;
}

// «Успенская 2»: a number alone, Arabic or Roman, is another station's, not a park's.
bool only_number(std::string_view suffix) {
    while (!suffix.empty() && suffix.front() == ' ') suffix.remove_prefix(1);
    return !suffix.empty() && (suffix.find_first_not_of("0123456789") == suffix.npos || suffix.find_first_not_of("ivx") == suffix.npos);
}

} // namespace

std::string station_name_core(const std::string_view name) {
    std::string key = station_key(words_in_one_script(name));
    // The kind of the place before its name, with a dot, a space or both after it. Alone
    // («Станция») it is the name.
    constexpr std::string_view kinds[] = {"rzd", "razezd", "roz'izd", "st", "stanciya", "o.p", "op", "ostanovochnyy punkt"};
    for (const auto kind : kinds) {
        if (!starts(key, kind)) continue;
        std::size_t at = kind.size();
        while (at < key.size() && (key[at] == '.' || key[at] == ' ')) ++at;
        if (at == kind.size() || at == key.size()) continue;
        key.erase(0, at);
        break;
    }
    // Dashes as one hyphen, no space round it; none between a number and its «км».
    std::string out;
    for (std::size_t i = 0; i < key.size();) {
        const std::string_view rest = std::string_view(key).substr(i);
        const std::size_t dash = rest[0] == '-' ? 1 : starts(rest, "\xE2\x80\x93") || starts(rest, "\xE2\x80\x94") || starts(rest, "\xE2\x80\x91") ? 3 : 0;
        if (dash > 0) {
            while (!out.empty() && out.back() == ' ') out.pop_back();
            out += '-';
            i += dash;
            while (i < key.size() && key[i] == ' ') ++i;
            continue;
        }
        const bool number = !out.empty() && out.back() >= '0' && out.back() <= '9';
        if (key[i] == ' ' && number && starts(rest, " km") && (rest.size() == 3 || rest[3] == ' ' || rest[3] == '.')) {
            ++i;
            continue;
        }
        out += key[i++];
    }
    return out;
}

const DerivedStation* RouteStations::find(const std::string_view name) const {
    const auto key = station_key(name);
    for (const auto& s : stations)
        if (s.key == key) return &s;
    // A park's own name («Нижневолжск ЭЧ»): the station it joined.
    for (const auto& s : stations)
        for (const auto& sp : s.spellings)
            if (station_key(sp) == key) return &s;
    return nullptr;
}

RouteTrack route_track(const simulation::TrackNetwork& network, const formats::RouteDatabase& database) {
    RouteTrack t;
    const auto& tdb = network.database();
    std::map<std::uint32_t, std::uint32_t> node_of;  // TDB junction/end -> nodes
    std::map<std::uint32_t, std::uint32_t> piece_of; // TDB vector -> pieces
    std::optional<std::array<double, 2>> origin;
    const auto global = [&](const simulation::TrackPoint& p) {
        const std::array<double, 2> g{static_cast<double>(p.tile_x) * tile_metres + p.x, static_cast<double>(p.tile_z) * tile_metres + p.z};
        if (!origin) origin = std::array<double, 2>{std::floor(g[0] / tile_metres) * tile_metres, std::floor(g[1] / tile_metres) * tile_metres};
        return std::array<double, 2>{g[0] - (*origin)[0], g[1] - (*origin)[1]};
    };
    for (std::uint32_t i = 1; i < network.node_count(); ++i) {
        const auto* n = network.node(i);
        if (!n) continue;
        if (n->kind == formats::TrackNodeKind::vector) {
            RouteTrack::Piece p;
            p.tdb = i;
            p.length = n->length;
            std::vector<double> at{0.0};
            for (const auto& s : n->sections) at.push_back(s.start);
            for (double o = 10.0; o < n->length; o += 10.0) at.push_back(o);
            at.push_back(n->length);
            std::sort(at.begin(), at.end());
            at.erase(std::unique(at.begin(), at.end(), [](double a, double b) { return std::abs(a - b) < 0.5; }), at.end());
            if (at.back() < n->length) at.back() = n->length;
            for (const double o : at)
                if (const auto pt = network.point(i, o)) {
                    p.line.push_back(global(*pt));
                    p.offsets.push_back(o);
                }
            piece_of[i] = static_cast<std::uint32_t>(t.pieces.size());
            t.pieces.push_back(std::move(p));
        } else {
            RouteTrack::Node node;
            node.tdb = i;
            node.junction = n->kind == formats::TrackNodeKind::junction;
            node.by_hand = node.junction && n->shape && n->shape->manual_junction;
            node.gentle = node.junction && simulation::switch_speed(n->shape, network.sections()) > simulation::switch_turn_speed;
            if (n->uid) {
                node.tile_x = n->uid->world_tile_x;
                node.tile_z = n->uid->world_tile_z;
                node.uid = n->uid->world_uid;
            }
            node_of[i] = static_cast<std::uint32_t>(t.nodes.size());
            t.nodes.push_back(node);
        }
    }
    // The pieces' ends; the nodes' pieces.
    for (auto& p : t.pieces) {
        const auto* n = network.node(p.tdb);
        for (int end = 0; end < 2; ++end) {
            std::uint32_t linked = 0;
            bool found = false;
            if (static_cast<std::size_t>(end) < n->pins.size()) {
                if (const auto it = node_of.find(n->pins[static_cast<std::size_t>(end)].node); it != node_of.end()) {
                    linked = it->second;
                    found = true;
                }
            }
            if (!found) { // a loose end: an end node of its own
                RouteTrack::Node loose;
                loose.tdb = 0;
                linked = static_cast<std::uint32_t>(t.nodes.size());
                t.nodes.push_back(loose);
                auto& ln = t.nodes.back();
                ln.pieces[0] = static_cast<std::uint32_t>(&p - t.pieces.data());
                ln.count = 1;
                const auto& xy = end == 0 ? p.line.front() : p.line.back();
                ln.x = xy[0];
                ln.z = xy[1];
            }
            (end == 0 ? p.a : p.b) = linked;
        }
    }
    for (auto& node : t.nodes) {
        if (node.tdb == 0) continue;
        const auto* n = network.node(node.tdb);
        std::vector<std::uint32_t> pins;
        for (const auto& pin : n->pins) {
            const auto it = piece_of.find(pin.node);
            pins.push_back(it == piece_of.end() ? no_piece : it->second);
        }
        if (!node.junction) {
            node.pieces[0] = pins.empty() ? no_piece : pins[0];
            node.count = 1;
        } else {
            if (pins.size() > 3)
                t.notes.push_back(ui::trf("junction %u has %zu branches: the first two are drawn", node.tdb, pins.size() - 1));
            node.pieces[0] = pins.empty() ? no_piece : pins[0];
            std::uint32_t plus = pins.size() > 1 ? pins[1] : no_piece;
            std::uint32_t minus = pins.size() > 2 ? pins[2] : no_piece;
            const auto* shape = n->shape;
            if (shape && shape->main_route && *shape->main_route == 1 && pins.size() > 2) std::swap(plus, minus);
            node.pieces[1] = plus;
            node.pieces[2] = minus;
            node.count = 3;
        }
        if (const auto pos = network.node_position(node.tdb)) {
            const auto g = global(*pos);
            node.x = g[0];
            node.z = g[1];
        }
    }
    // Where a node's position is not known, the end of a piece there.
    for (std::uint32_t pi = 0; pi < t.pieces.size(); ++pi) {
        const auto& p = t.pieces[pi];
        if (p.line.empty()) continue;
        for (const auto& [node, xy] : {std::pair{p.a, p.line.front()}, std::pair{p.b, p.line.back()}}) {
            auto& n = t.nodes[node];
            if (n.x == 0.0 && n.z == 0.0) {
                n.x = xy[0];
                n.z = xy[1];
            }
        }
    }
    // A junction without its shape's MainRoute: the straighter way is plus.
    const auto leaving = [&](const std::uint32_t piece, const std::uint32_t node) {
        const auto& p = t.pieces[piece];
        const double along = std::min(25.0, p.length);
        const auto q = p.a == node ? t.point(piece, along) : t.point(piece, p.length - along);
        const auto& n = t.nodes[node];
        const double dx = q[0] - n.x, dz = q[1] - n.z;
        const double l = std::max(1e-9, std::hypot(dx, dz));
        return std::array<double, 2>{dx / l, dz / l};
    };
    for (std::uint32_t ni = 0; ni < t.nodes.size(); ++ni) {
        auto& n = t.nodes[ni];
        if (!n.junction || n.pieces[0] == no_piece || n.pieces[1] == no_piece || n.pieces[2] == no_piece) continue;
        const auto* shape = network.node(n.tdb)->shape;
        if (shape && shape->main_route) continue;
        const auto stem = leaving(n.pieces[0], ni);
        const auto b1 = leaving(n.pieces[1], ni);
        const auto b2 = leaving(n.pieces[2], ni);
        const double c1 = -(stem[0] * b1[0] + stem[1] * b1[1]);
        const double c2 = -(stem[0] * b2[0] + stem[1] * b2[1]);
        if (c2 > c1) std::swap(n.pieces[1], n.pieces[2]);
    }

    // Signals: one per mast and way (rts_server.exe's objects), named as its console names them.
    const auto objects = simulation::rts_signal_objects(tdb);
    const auto names = simulation::rts_signal_names(network, database);
    std::map<std::uint32_t, std::int32_t> unit_of;
    {
        const auto by_unit = simulation::rts_signal_name_items(network, database);
        for (std::size_t u = 0; u < by_unit.size(); ++u)
            for (const auto item : by_unit[u]) unit_of.emplace(item, static_cast<std::int32_t>(u));
        const auto plain = formats::rts_signal_units(tdb, database);
        for (std::size_t item = 0; item < plain.size(); ++item)
            if (plain[item] >= 0) unit_of.emplace(static_cast<std::uint32_t>(item), plain[item]);
    }
    for (const auto& object : objects) {
        const auto pit = piece_of.find(object.node);
        if (pit == piece_of.end() || object.items.empty()) continue;
        const auto* n = network.node(object.node);
        RouteTrack::Signal s;
        s.piece = pit->second;
        s.items = object.items;
        const auto first = object.items.front();
        for (const auto& ni : n->items)
            if (ni.item == first) s.offset = ni.offset;
        s.dir = first < tdb.items.size() && tdb.items[first].signal_direction == 0 ? +1 : -1;
        std::vector<std::string> types;
        for (const auto item : object.items) {
            if (item < tdb.items.size()) types.push_back(tdb.items[item].name);
            if (s.name.empty())
                if (const auto it = names.find(item); it != names.end()) s.name = it->second;
            if (const auto it = unit_of.find(item); it != unit_of.end() && s.unit_flags == 0 && it->second >= 0 &&
                static_cast<std::size_t>(it->second) < database.signal_units.size())
                s.unit_flags = database.signal_units[static_cast<std::size_t>(it->second)].flags;
        }
        s.lenses = lenses_of(types);
        s.function = classify(s.name, s.unit_flags, s.lenses, s.wrong_track);
        t.signals.push_back(std::move(s));
    }
    std::sort(t.signals.begin(), t.signals.end(), [](const auto& a, const auto& b) {
        return std::tie(a.piece, a.offset, a.dir, a.items) < std::tie(b.piece, b.offset, b.dir, b.items);
    });

    // Marks: the sidings and platforms between their two items.
    std::map<std::uint32_t, std::pair<std::uint32_t, double>> place; // item -> piece, offset
    for (std::uint32_t pi = 0; pi < t.pieces.size(); ++pi)
        for (const auto& ni : network.node(t.pieces[pi].tdb)->items) place.emplace(ni.item, std::pair{pi, ni.offset});
    std::set<std::uint32_t> done;
    for (const auto& item : tdb.items) {
        if (item.kind != formats::TrackItemKind::siding && item.kind != formats::TrackItemKind::platform) continue;
        if (done.contains(item.id)) continue;
        const auto at = place.find(item.id);
        if (at == place.end()) continue;
        done.insert(item.id);
        RouteTrack::Mark m;
        m.kind = item.kind == formats::TrackItemKind::platform ? RouteTrack::Mark::Kind::platform : RouteTrack::Mark::Kind::siding;
        m.text = item.name;
        m.station = item.station;
        m.item = item.id;
        const auto other = place.find(item.linked);
        if (item.linked != 0xFFFFFFFFu && other != place.end()) {
            done.insert(item.linked);
            m.spans = path_spans(t, at->second.first, at->second.second, other->second.first, other->second.second, 3000.0);
            if (m.spans.empty()) t.notes.push_back(ui::trf("the ends of «%s» are not joined by the track", item.name.c_str()));
        }
        if (m.spans.empty()) m.spans.push_back({at->second.first, at->second.second, at->second.second});
        t.marks.push_back(std::move(m));
    }

    // The diamond crossings, found on the network (simulation/diamonds.hpp).
    for (const auto& d : network.diamonds()) {
        RouteTrack::Diamond rd;
        bool ok = true;
        for (int k = 0; k < 2; ++k) {
            const auto it = piece_of.find(d.side[k].node);
            if (it == piece_of.end()) {
                ok = false;
                break;
            }
            rd.piece[k] = it->second;
            rd.at[k] = d.side[k].at;
            rd.from[k] = d.side[k].from;
            rd.to[k] = d.side[k].to;
        }
        if (!ok) continue;
        rd.angle_deg = d.angle_deg;
        rd.items = d.items;
        t.diamonds.push_back(rd);
    }
    return t;
}

namespace {

// ------------------------------------------------------------ the areas

struct Claim {
    std::uint32_t station;
    double lo, hi;
};

// A block post's kilometre from its name's key (station_key: «Путевой пост
// 1009 км», «ПОСТ 1009 КМ», «блокпост 1009км» give "1009"); empty: no post.
std::string post_km(const std::string_view key) {
    std::vector<std::string_view> words;
    for (std::size_t i = 0; i < key.size();) {
        auto end = key.find(' ', i);
        if (end == std::string_view::npos) end = key.size();
        if (end > i) words.push_back(key.substr(i, end - i));
        i = end + 1;
    }
    const auto digits = [](const std::string_view w) {
        return !w.empty() && std::all_of(w.begin(), w.end(), [](const char c) { return c >= '0' && c <= '9'; });
    };
    for (std::size_t i = 0; i + 1 < words.size(); ++i) {
        const auto w = words[i];
        if (w.size() < 4 || w.substr(w.size() - 4) != "post") continue;
        auto number = words[i + 1];
        bool km = false;
        if (number.size() > 2 && number.substr(number.size() - 2) == "km") {
            number.remove_suffix(2);
            km = true;
        } else if (i + 2 < words.size() && (words[i + 2] == "km" || words[i + 2] == "km.")) {
            km = true;
        }
        if (km && digits(number)) return std::string(number);
    }
    return {};
}

// The keys of one station's other spellings («Водный» of the platforms, «рзд. Водный» of the
// route database): key -> the key they all count as.
using SameStations = std::map<std::string, std::string>;

// The stations with `one`'s names as one. With `doubles`: when places turn out to be one station
// under two spellings, only they are found (what is returned is not finished).
RouteStations derive(const RouteTrack& t, const simulation::StationRoutes& routes, const formats::RouteDatabase& database, const SameStations& one,
                     SameStations* doubles) {
    RouteStations out;
    // Station names: from the platforms and the route database first (whole
    // names), then the labels (perhaps cut short or with an organisation).
    std::map<std::string, std::size_t> by_key;
    std::map<std::string, std::size_t> post_by_km; // a block post under its two spellings («Путевой пост 1009 км», «ПОСТ 1009 КМ»)
    // The station of a name's key, or of another spelling of it (`one`) met before.
    const auto known = [&](const std::string& key) {
        auto it = by_key.find(key);
        if (it != by_key.end()) return it;
        if (const auto as = one.find(key); as != one.end())
            if (const auto first = by_key.find(as->second); first != by_key.end()) it = by_key.emplace(key, first->second).first;
        return it;
    };
    // A station joined with its halt («ОП. НОВОРОДНИКОВЫЙ» on its main tracks) goes by its own name.
    const auto halt = [](const std::string_view name) {
        const auto k = station_key(name);
        return starts(k, "o.p") || starts(k, "op.") || starts(k, "op ") || starts(k, "ostanovochnyy punkt");
    };
    const auto own_name = [&](DerivedStation& s, const std::string& written) {
        if (!halt(s.name) || halt(written) || station_name_core(s.name) != station_name_core(written)) return;
        s.name = written;
        s.key = station_key(written);
    };
    const auto add_station = [&](const std::string& spelling, const int source) -> std::size_t {
        const auto key = station_key(spelling);
        auto it = known(key);
        if (const auto km = post_km(key); it == by_key.end() && !km.empty())
            if (const auto post = post_by_km.find(km); post != post_by_km.end()) it = by_key.emplace(key, post->second).first;
        if (it == by_key.end()) {
            DerivedStation s;
            s.key = key;
            s.name = trim(spelling);
            out.stations.push_back(std::move(s));
            it = by_key.emplace(key, out.stations.size() - 1).first;
            if (const auto as = one.find(key); as != one.end()) by_key.emplace(as->second, it->second);
            if (const auto km = post_km(key); !km.empty()) post_by_km.emplace(km, it->second);
        }
        auto& s = out.stations[it->second];
        const std::string written = trim(spelling);
        if (std::find(s.spellings.begin(), s.spellings.end(), written) == s.spellings.end()) s.spellings.push_back(written);
        // The display name: a platform's, a label's, then the database's (often in capitals).
        const bool halts = halt(written) && !halt(s.name);
        if (source == 0 && !s.from_platforms && !halts) s.name = written;
        if (source == 1 && !s.from_platforms && !s.from_labels && !halts) s.name = written;
        own_name(s, written);
        if (source == 0) s.from_platforms = true;
        if (source == 1) s.from_labels = true;
        if (source == 2) s.from_rtsdb = true;
        return it->second;
    };
    const auto is_stop = [](const std::string_view name) {
        const auto k = core::fold_case(trim(name));
        return starts(k, "о.п.") || starts(k, "о.п ") || starts(k, "оп ");
    };
    for (const auto& m : t.marks)
        if (m.kind == RouteTrack::Mark::Kind::platform && !trim(m.station).empty() && !is_stop(m.station)) add_station(m.station, 0);
    for (const auto& p : database.points) {
        if (p.station.empty()) continue;
        add_station(p.station, 2);
    }
    // A label's station: its name, a name it cuts short («Староминская-Тимаш.»),
    // or a name after an organisation («ТЧ-1 Успенская-II»: a park of it).
    const auto resolve = [&](const std::string& written, std::string& park) -> std::optional<std::size_t> {
        const auto key = station_key(written);
        if (const auto it = known(key); it != by_key.end()) return it->second;
        if (!key.empty() && key.back() == '.') {
            const auto stem = key.substr(0, key.size() - 1);
            std::optional<std::size_t> found;
            int count = 0;
            for (const auto& [k, i] : by_key)
                if (starts(k, stem) && found != i) { // a station's two spellings count once
                    found = i;
                    ++count;
                }
            if (count == 1) return found;
        }
        std::optional<std::size_t> found;
        std::size_t longest = 0;
        for (const auto& [k, i] : by_key)
            if (k.size() + 1 < key.size() && key.substr(key.size() - k.size()) == k && key[key.size() - k.size() - 1] == ' ' && k.size() > longest) {
                longest = k.size();
                found = i;
            }
        // No organisation but the place's kind («рзд. Водный» where only «Водный» is known).
        if (found && station_name_core(written) == station_name_core(out.stations[*found].name)) return found;
        if (found) {
            // The organisation as written: the words before the station's.
            const auto words = written.size() > out.stations[*found].name.size() ? written.size() - out.stations[*found].name.size() : 0;
            park = trim(std::string_view(written).substr(0, words));
            if (park.empty()) park = trim(written);
        }
        return found;
    };

    const auto add_track = [&](DerivedStation& s, std::string number, const std::string& purpose, const std::string& park, const std::vector<Span>& spans,
                               const char* source, const bool platform) {
        number = track_number(number);
        if (number.empty()) return;
        StationTrack* tr = nullptr;
        for (auto& x : s.tracks)
            if (x.number == number) tr = &x;
        if (!tr) {
            s.tracks.push_back({});
            tr = &s.tracks.back();
            tr->number = number;
            tr->main = main_number(number);
        }
        if (tr->purpose.empty()) tr->purpose = purpose;
        if (tr->park.empty() && !park.empty()) {
            tr->park = park;
            if (std::find(s.parks.begin(), s.parks.end(), park) == s.parks.end()) s.parks.push_back(park);
        }
        tr->platform = tr->platform || platform;
        for (const auto& sp : spans) tr->spans.push_back(sp);
        if (std::find(tr->sources.begin(), tr->sources.end(), source) == tr->sources.end()) tr->sources.push_back(source);
    };

    // The labels.
    for (const auto& m : t.marks) {
        if (m.kind != RouteTrack::Mark::Kind::siding) continue;
        const auto text = trim(m.text);
        if (starts(text, "%")) {
            if (!access_marker(text)) ++out.saut_marks; // an access track's boundary: once the areas are laid
            continue;
        }
        if (!post_km(station_key(text)).empty()) continue; // a block post's place: its seed below
        const auto parsed = parse_label(text);
        if (!parsed || is_stop(parsed->station)) {
            if (!text.empty()) out.unparsed.push_back(text);
            continue;
        }
        std::string org;
        auto si = resolve(parsed->station, org);
        if (!si) si = add_station(parsed->station, 1);
        else {
            auto& st = out.stations[*si];
            // A label's whole name before the database's (often in capitals).
            if (!st.from_platforms && !st.from_labels && org.empty() && station_key(parsed->station) == st.key) st.name = parsed->station;
            st.from_labels = true;
            if (std::find(st.spellings.begin(), st.spellings.end(), parsed->station) == st.spellings.end()) st.spellings.push_back(parsed->station);
            own_name(st, parsed->station);
        }
        std::string park = org;
        if (park.empty() && contains_word_park(parsed->purpose)) park = capitalised(parsed->purpose);
        add_track(out.stations[*si], parsed->number, parsed->purpose, park, m.spans, "label", false);
        ++out.labels;
    }
    // The platforms.
    for (const auto& m : t.marks) {
        if (m.kind != RouteTrack::Mark::Kind::platform) continue;
        if (is_stop(m.station) || is_stop(m.text)) {
            ++out.stops;
            continue;
        }
        const auto parsed = parse_label(trim(m.text));
        std::string org;
        std::optional<std::size_t> si;
        if (!trim(m.station).empty()) si = resolve(m.station, org);
        if (!si && parsed) si = resolve(parsed->station, org);
        if (!si || !parsed) continue;
        std::string park = org;
        if (park.empty() && contains_word_park(parsed->purpose)) park = capitalised(parsed->purpose);
        add_track(out.stations[*si], parsed->number, parsed->purpose, park, m.spans, "platform", true);
        ++out.platforms;
    }
    // The route database's tracks.
    std::map<std::uint32_t, std::uint32_t> piece_of;
    for (std::uint32_t pi = 0; pi < t.pieces.size(); ++pi) piece_of[t.pieces[pi].tdb] = pi;
    struct Seed {
        std::size_t station;
        Span span;
    };
    std::vector<Seed> entry_seeds; // for stations with no track: just inside their entries
    // A block post («Путевой пост 1009 км», docs/native-signalling-implementation.md): no track of
    // its own. Its area begins at the switches beside its platform or its label (the mark often
    // stands on a stub of its own, or past the post's signal), else at the mark itself.
    std::vector<Seed> post_seeds;
    constexpr double post_reach = 250.0; // metres from the mark to its switches, as the crow flies
    for (const auto& m : t.marks)
        for (const auto* written : {&m.station, &m.text}) {
            if (post_km(station_key(*written)).empty()) continue;
            const auto si = add_station(*written, m.kind == RouteTrack::Mark::Kind::platform ? 0 : 1);
            for (const auto& sp : m.spans) {
                if (sp.piece >= t.pieces.size()) continue;
                bool near = false;
                for (std::uint32_t n = 0; n < t.nodes.size(); ++n) {
                    const auto& N = t.nodes[n];
                    if (!N.junction || N.pieces[0] == no_piece) continue;
                    bool close = false;
                    for (const double at : {sp.from, (sp.from + sp.to) / 2, sp.to}) {
                        const auto q = t.point(sp.piece, at);
                        close = close || std::hypot(N.x - q[0], N.z - q[1]) <= post_reach;
                    }
                    if (!close) continue;
                    const auto& P = t.pieces[N.pieces[0]];
                    const double at = P.a == n ? 0.0 : P.length;
                    post_seeds.push_back({si, {N.pieces[0], at, at}});
                    near = true;
                }
                if (!near) post_seeds.push_back({si, sp});
            }
            break;
        }
    for (const auto& point : routes.points()) {
        if (!point.data || !point.place1) continue;
        const auto pa = piece_of.find(point.place1->node);
        if (pa == piece_of.end()) continue;
        if (point.data->type == 2 && point.place2) {
            const auto pb = piece_of.find(point.place2->node);
            if (pb == piece_of.end()) continue;
            const auto spans = path_spans(t, pa->second, point.place1->offset, pb->second, point.place2->offset, 3000.0);
            if (spans.empty()) continue;
            std::string org;
            const auto si = resolve(point.data->station, org);
            if (!si) continue;
            add_track(out.stations[*si], point.data->name, {}, org, spans, "rtsdb", (point.data->flags & 8u) != 0);
            ++out.rtsdb_tracks;
        } else if (point.data->type == 1) {
            // «Ч Албаши»: the neighbour's entry.
            const auto& name = point.data->name;
            const auto space = name.find(' ');
            if (space == std::string::npos) continue;
            std::string org;
            const auto si = resolve(name.substr(space + 1), org);
            if (!si) continue;
            entry_seeds.push_back({*si, {pa->second, point.place1->offset, point.place1->offset}});
        }
    }
    // The receptions its routes mark with three yellows, and the tracks they run between.
    std::set<std::size_t> marked;
    for (const auto& route : routes.routes()) {
        if (!route.data || !route.start || !route.end || !marks_three_yellows(route.data->name)) continue;
        out.three_yellows.push_back({static_cast<std::uint32_t>(*route.start), static_cast<std::uint32_t>(*route.end)});
        marked.insert(*route.start);
        marked.insert(*route.end);
    }
    // The signals its routes take trains onto a track from.
    for (const auto& route : routes.routes()) {
        if (!route.data) continue;
        const auto named = receptions_named(route.data->name);
        if (named.empty()) continue;
        std::string org;
        const auto si = resolve(route.data->station, org);
        if (!si) continue;
        for (const auto& [from, number] : named)
            for (auto& tr : out.stations[*si].tracks)
                if (tr.number == number && std::find(tr.received_from.begin(), tr.received_from.end(), from) == tr.received_from.end())
                    tr.received_from.push_back(from);
    }
    for (const auto index : marked) {
        const auto* point = routes.points()[index].data;
        if (!point || point->type != 2) continue;
        std::string org;
        const auto si = resolve(point->station, org);
        if (!si) continue;
        const auto number = track_number(point->name);
        for (auto& tr : out.stations[*si].tracks)
            if (tr.number == number) tr.points.push_back(static_cast<std::uint32_t>(index));
    }

    // One track under two numbers: a main track's Roman numeral in the route
    // database, its Arabic digit on a label («I» and «1») over the same rails.
    // The Roman numeral stays (the main tracks are I and II); the other merged in.
    for (auto& s : out.stations) {
        const auto value = [](const std::string& n) {
            static const std::pair<const char*, int> roman[] = {{"I", 1}, {"II", 2}, {"III", 3}, {"IV", 4}, {"V", 5}};
            for (const auto& [r, v] : roman)
                if (n == r) return v;
            return 0;
        };
        const auto length = [](const StationTrack& tr) {
            double l = 0.0;
            for (const auto& sp : tr.spans) l += sp.to - sp.from;
            return l;
        };
        for (std::size_t a = 0; a < s.tracks.size(); ++a) {
            const int v = value(s.tracks[a].number);
            if (v == 0) continue;
            for (std::size_t b = 0; b < s.tracks.size(); ++b) {
                if (b == a || s.tracks[b].number != std::to_string(v)) continue;
                double common = 0.0;
                for (const auto& x : s.tracks[a].spans)
                    for (const auto& y : s.tracks[b].spans)
                        if (x.piece == y.piece) common += std::max(0.0, std::min(x.to, y.to) - std::max(x.from, y.from));
                const double shorter = std::min(length(s.tracks[a]), length(s.tracks[b]));
                if (shorter <= 0.0 || common < 0.6 * shorter) continue;
                auto& keep = s.tracks[a];
                const auto& gone = s.tracks[b];
                for (const auto& sp : gone.spans) keep.spans.push_back(sp);
                for (const auto& src : gone.sources)
                    if (std::find(keep.sources.begin(), keep.sources.end(), src) == keep.sources.end()) keep.sources.push_back(src);
                if (keep.purpose.empty()) keep.purpose = gone.purpose;
                if (keep.park.empty()) keep.park = gone.park;
                keep.platform = keep.platform || gone.platform;
                keep.points.insert(keep.points.end(), gone.points.begin(), gone.points.end());
                keep.received_from.insert(keep.received_from.end(), gone.received_from.begin(), gone.received_from.end());
                s.tracks.erase(s.tracks.begin() + static_cast<std::ptrdiff_t>(b));
                if (b < a) --a;
                break;
            }
        }
    }

    // The areas: from every station's tracks at once, the nearest first,
    // up to the entry signals; at most `reach` metres past a track. Laid
    // again once the places that are no stations have gone.
    std::set<std::pair<std::uint32_t, std::uint32_t>> touching; // two places' areas meet, no entry signal between
    // By piece: where two places with no entry signal between them part, past the signals that lead into one of
    // them (found below, once the areas are laid: part_by_signals).
    std::map<std::uint32_t, std::vector<double>> partings;
    const auto lay_areas = [&]() {
    for (auto& st : out.stations) {
        st.area.clear();
        st.cuts.clear();
        st.line_junctions.clear();
        st.signals = 0;
    }
    touching.clear();
    constexpr double reach = 3000.0;
    // By piece: offset, signal. An area ends at an entry signal; or, where the route's data has
    // none, at a block signal facing into the station with another block signal facing it next
    // on, no switch between (a stretch's: testers 2026-12-20, Разъезд 997 км on a newer Uspensk
    // with no «Ч», whose area ran on over the stretch to Преображенская's «Н»).
    std::vector<std::vector<std::pair<double, std::uint32_t>>> entries(t.pieces.size());
    // A block post's area ends at its own signals: the first train signal each way, of any kind.
    std::vector<std::vector<std::pair<double, std::uint32_t>>> train_signals(t.pieces.size());
    for (std::uint32_t si = 0; si < t.signals.size(); ++si) {
        const auto f = t.signals[si].function;
        if (f == SignalFunction::entry || f == SignalFunction::block) entries[t.signals[si].piece].emplace_back(t.signals[si].offset, si);
        if (f == SignalFunction::entry || f == SignalFunction::exit || f == SignalFunction::route || f == SignalFunction::block)
            train_signals[t.signals[si].piece].emplace_back(t.signals[si].offset, si);
    }
    for (auto& e : entries) std::sort(e.begin(), e.end());
    for (auto& e : train_signals) std::sort(e.begin(), e.end());
    // The next entry or block signal facing back toward a walk from a place on: true when a block signal.
    const auto block_next = [&](const std::uint32_t piece0, const double at0, const int dir0) {
        struct Probe {
            double dist;
            std::uint32_t piece;
            double at;
            int dir;
            bool operator>(const Probe& o) const { return std::tie(dist, piece, at, dir) > std::tie(o.dist, o.piece, o.at, o.dir); }
        };
        std::priority_queue<Probe, std::vector<Probe>, std::greater<>> probes;
        std::set<std::pair<std::uint32_t, int>> seen;
        probes.push({0.0, piece0, at0, dir0});
        while (!probes.empty()) {
            const auto p = probes.top();
            probes.pop();
            if (p.dist > 6000.0) break;
            if (!seen.insert({p.piece, p.dir}).second) continue;
            std::optional<std::pair<double, std::uint32_t>> next;
            for (const auto& e : entries[p.piece]) {
                if (t.signals[e.second].dir != -p.dir) continue;
                if (p.dir > 0 && e.first > p.at + 0.01) {
                    next = e;
                    break;
                }
                if (p.dir < 0 && e.first < p.at - 0.01) next = e;
            }
            if (next) return t.signals[next->second].function == SignalFunction::block;
            const auto& P = t.pieces[p.piece];
            const double dist = p.dist + (p.dir > 0 ? P.length - p.at : p.at);
            const std::uint32_t node = p.dir > 0 ? P.b : P.a;
            const auto& N = t.nodes[node];
            // A switch before it: a station's or a yard's track past a block signal the route's
            // files give a station's signal (Kievskij's Сухиничи-Главные: an unnamed one before its
            // depot, the depot then «Сухиничи-Главные — Сухиничи-Главные»), not a stretch.
            if (N.junction && N.count >= 3) return false;
            for (std::uint8_t k = 0; k < N.count; ++k) {
                const auto q = N.pieces[k];
                if (q == no_piece) continue;
                const auto& Q = t.pieces[q];
                if (Q.a == node && !(q == p.piece && p.dir < 0)) probes.push({dist, q, 0.0, +1});
                if (Q.b == node && !(q == p.piece && p.dir > 0)) probes.push({dist, q, Q.length, -1});
            }
        }
        return false;
    };
    // From a switch along one of its legs (on through switches the trailing way, a branch onto its
    // stem): true when the first entry signal met faces on along it, into a station past it, entered
    // from outside. The leg is the line's then, not the area's: an area's own entries face back at it.
    const auto runs_out = [&](std::uint32_t node, std::uint32_t piece) {
        double dist = 0.0;
        for (int guard = 0; guard < 64; ++guard) {
            const auto& P = t.pieces[piece];
            if (P.a == P.b) return false;
            const int dir = P.a == node ? +1 : -1;
            std::optional<std::pair<double, std::uint32_t>> first;
            for (const auto& e : entries[piece]) {
                if (t.signals[e.second].function != SignalFunction::entry) continue;
                first = e;
                if (dir > 0) break; // the nearest to a; going toward a, the last one
            }
            if (first) return t.signals[first->second].dir == dir;
            dist += P.length;
            if (dist > 30000.0) return false;
            node = dir > 0 ? P.b : P.a;
            const auto& N = t.nodes[node];
            if (!N.junction || N.count < 3 || N.pieces[0] == piece || (N.pieces[1] != piece && N.pieces[2] != piece)) return false;
            piece = N.pieces[0];
        }
        return false;
    };
    std::vector<char> post(out.stations.size(), 0);
    for (std::size_t si = 0; si < out.stations.size(); ++si) post[si] = out.stations[si].tracks.empty() && !post_km(out.stations[si].key).empty();
    std::vector<std::vector<Claim>> claims(t.pieces.size());
    const auto claim = [&](const std::uint32_t piece, const std::uint32_t station, double lo, double hi) {
        if (lo > hi) std::swap(lo, hi);
        for (auto& c : claims[piece])
            if (c.station == station && lo <= c.hi + 0.01 && hi >= c.lo - 0.01) {
                c.lo = std::min(c.lo, lo);
                c.hi = std::max(c.hi, hi);
                return;
            }
        claims[piece].push_back({station, lo, hi});
    };
    struct Walker {
        double dist;
        std::uint32_t station;
        std::uint32_t piece;
        double at;
        int dir;
        bool operator>(const Walker& o) const { return std::tie(dist, station, piece, at, dir) > std::tie(o.dist, o.station, o.piece, o.at, o.dir); }
    };
    std::priority_queue<Walker, std::vector<Walker>, std::greater<>> queue;
    std::vector<std::vector<StationCut>> cuts(out.stations.size());
    for (std::uint32_t si = 0; si < out.stations.size(); ++si) {
        auto& st = out.stations[si];
        for (const auto& tr : st.tracks)
            for (const auto& sp : tr.spans) {
                claim(sp.piece, si, sp.from, sp.to);
                queue.push({0.0, si, sp.piece, sp.to, +1});
                queue.push({0.0, si, sp.piece, sp.from, -1});
            }
    }
    std::vector<char> seeded(out.stations.size(), 0);
    for (const auto& seed : post_seeds) {
        if (!post[seed.station]) continue;
        const auto si = static_cast<std::uint32_t>(seed.station);
        claim(seed.span.piece, si, seed.span.from, seed.span.to);
        queue.push({0.0, si, seed.span.piece, seed.span.to, +1});
        queue.push({0.0, si, seed.span.piece, seed.span.from, -1});
        seeded[si] = 1;
    }
    for (const auto& seed : entry_seeds) {
        if (!out.stations[seed.station].tracks.empty() || seeded[seed.station]) continue;
        // Just inside the entry: the way its trains run past it.
        for (const auto& s : t.signals)
            if (s.piece == seed.span.piece && std::abs(s.offset - seed.span.from) < 2.0 && s.function == SignalFunction::entry) {
                const double inside = std::clamp(s.offset + s.dir * 0.5, 0.0, t.pieces[s.piece].length);
                claim(s.piece, static_cast<std::uint32_t>(seed.station), inside, inside);
                queue.push({0.0, static_cast<std::uint32_t>(seed.station), s.piece, inside, s.dir});
                break;
            }
    }
    std::set<std::tuple<std::uint32_t, std::uint32_t, int, std::int64_t>> walked;
    while (!queue.empty()) {
        const Walker w = queue.top();
        queue.pop();
        if (!walked.insert({w.station, w.piece, w.dir, std::llround(w.at * 10.0)}).second) continue;
        const auto& P = t.pieces[w.piece];
        // Another station's area ahead on this piece: this one ends where it begins.
        std::optional<std::pair<double, std::uint32_t>> other;
        for (const auto& c : claims[w.piece]) {
            if (c.station == w.station) continue;
            if (w.at > c.lo + 0.01 && w.at < c.hi - 0.01) other = std::pair{w.at, c.station};
            else if (w.dir > 0 && c.lo >= w.at - 0.01 && (!other || c.lo < other->first)) other = std::pair{c.lo, c.station};
            else if (w.dir < 0 && c.hi <= w.at + 0.01 && (!other || c.hi > other->first)) other = std::pair{c.hi, c.station};
        }
        // An entry signal ahead on this piece (a post's: any train signal): the area ends there.
        std::optional<std::pair<double, std::uint32_t>> stop;
        for (const auto& e : (post[w.station] ? train_signals : entries)[w.piece]) {
            if (!post[w.station] && t.signals[e.second].function == SignalFunction::block &&
                (t.signals[e.second].dir != -w.dir || !block_next(w.piece, e.first, w.dir)))
                continue;
            if (w.dir > 0 && e.first > w.at + 0.01) {
                stop = e;
                break;
            }
            if (w.dir < 0 && e.first < w.at - 0.01) stop = e;
        }
        std::optional<double> parting;
        if (const auto at = partings.find(w.piece); at != partings.end())
            for (const double p : at->second)
                if ((w.dir > 0 ? p > w.at + 0.01 : p < w.at - 0.01) && (!parting || (w.dir > 0 ? p < *parting : p > *parting))) parting = p;
        const auto before = [&](const std::optional<std::pair<double, std::uint32_t>>& x) { return !x || (w.dir > 0 ? *parting <= x->first : *parting >= x->first); };
        if (parting && before(other) && before(stop)) {
            claim(w.piece, w.station, w.at, *parting);
            cuts[w.station].push_back({w.piece, *parting, -w.dir, -1, false, {}, true});
            continue;
        }
        if (other && (!stop || (w.dir > 0 ? other->first <= stop->first : other->first >= stop->first))) {
            touching.insert({std::min(w.station, other->second), std::max(w.station, other->second)});
            claim(w.piece, w.station, w.at, other->first);
            cuts[w.station].push_back({w.piece, other->first, -w.dir, -1, false, out.stations[other->second].name, true});
            continue;
        }
        if (stop) {
            claim(w.piece, w.station, w.at, stop->first);
            const auto& sig = t.signals[stop->second];
            // Its own entry faces into the station: its trains run against the walk.
            cuts[w.station].push_back({w.piece, stop->first, -w.dir, static_cast<int>(stop->second), sig.dir == -w.dir, {}});
            continue;
        }
        const double end = w.dir > 0 ? P.length : 0.0;
        claim(w.piece, w.station, w.at, end);
        const double dist = w.dist + std::abs(end - w.at);
        const std::uint32_t node = w.dir > 0 ? P.b : P.a;
        const auto& N = t.nodes[node];
        if (!N.junction) continue; // a buffer stop or the route's end
        if (dist > reach) {
            cuts[w.station].push_back({w.piece, end, -w.dir, -1, false, {}});
            continue;
        }
        // A park out on the line (testers 2026-12-21, Kuban's Краснодар-1 — Краснодар-2: a yard
        // joining main track I 2.2 km before Краснодар-2's «Н», its area took the main track both
        // ways, from Краснодар-1's «ЧД» to that «Н» with its block signal, and the stretch kept only
        // track II): the walk comes to a switch by a branch, and its stem and other branch both run
        // to entry signals facing away from it. That way through is the line between two stations'
        // entries, a stretch's track with the park's junction on it: the area keeps the switch (its
        // park's) and goes no further. A block post's area is its switches on the line: not so.
        bool line_through = false;
        if (!post[w.station] && N.count >= 3 && P.a != P.b && (N.pieces[1] == w.piece || N.pieces[2] == w.piece)) {
            const auto branch = N.pieces[1] == w.piece ? N.pieces[2] : N.pieces[1];
            line_through = N.pieces[0] != no_piece && branch != no_piece && N.pieces[0] != w.piece && branch != w.piece &&
                           runs_out(node, N.pieces[0]) && runs_out(node, branch);
        }
        if (line_through) {
            auto& junctions = out.stations[w.station].line_junctions;
            if (std::find(junctions.begin(), junctions.end(), node) == junctions.end()) junctions.push_back(node);
            continue;
        }
        for (std::uint8_t k = 0; k < N.count; ++k) {
            const auto q = N.pieces[k];
            if (q == no_piece) continue;
            const auto& Q = t.pieces[q];
            if (Q.a == node && !(q == w.piece && w.dir < 0)) queue.push({dist, w.station, q, 0.0, +1});
            if (Q.b == node && !(q == w.piece && w.dir > 0)) queue.push({dist, w.station, q, Q.length, -1});
        }
    }
    for (std::uint32_t pi = 0; pi < t.pieces.size(); ++pi)
        for (const auto& c : claims[pi]) out.stations[c.station].area.push_back({pi, c.lo, c.hi});
    // The cuts, once each; the station past each one.
    for (std::uint32_t si = 0; si < out.stations.size(); ++si) {
        auto& list = cuts[si];
        std::sort(list.begin(), list.end(), [](const auto& a, const auto& b) { return std::tie(a.piece, a.at, a.inward) < std::tie(b.piece, b.at, b.inward); });
        list.erase(std::unique(list.begin(), list.end(),
                               [](const auto& a, const auto& b) { return a.piece == b.piece && std::abs(a.at - b.at) < 0.5 && a.inward == b.inward; }),
                   list.end());
        // A cut inside the station's own area (reached from both sides) is not one.
        std::erase_if(list, [&](const StationCut& c) {
            if (c.signal >= 0) return false;
            for (const auto& cl : claims[c.piece])
                if (cl.station == si && c.at > cl.lo + 0.5 && c.at < cl.hi - 0.5) return true;
            return false;
        });
        for (auto& c : list) {
            if (!c.beyond.empty()) continue;
            // Walk on away from the station to the first piece of another.
            struct W {
                double dist;
                std::uint32_t piece;
                double at;
                int dir;
                bool operator>(const W& o) const { return std::tie(dist, piece, at, dir) > std::tie(o.dist, o.piece, o.at, o.dir); }
            };
            std::priority_queue<W, std::vector<W>, std::greater<>> q;
            std::set<std::pair<std::uint32_t, int>> seen;
            q.push({0.0, c.piece, c.at, -c.inward});
            while (!q.empty() && c.beyond.empty()) {
                const W w = q.top();
                q.pop();
                if (w.dist > 40000.0) break;
                if (!seen.insert({w.piece, w.dir}).second) continue;
                for (const auto& cl : claims[w.piece])
                    if (cl.station != si && ((w.dir > 0 && cl.hi >= w.at) || (w.dir < 0 && cl.lo <= w.at))) {
                        c.beyond = out.stations[cl.station].name;
                        break;
                    }
                if (!c.beyond.empty()) break;
                const auto& P = t.pieces[w.piece];
                const double dist = w.dist + (w.dir > 0 ? P.length - w.at : w.at);
                const std::uint32_t node = w.dir > 0 ? P.b : P.a;
                const auto& N = t.nodes[node];
                for (std::uint8_t k = 0; k < N.count; ++k) {
                    const auto qq = N.pieces[k];
                    if (qq == no_piece) continue;
                    const auto& Q = t.pieces[qq];
                    if (Q.a == node && !(qq == w.piece && w.dir < 0)) q.push({dist, qq, 0.0, +1});
                    if (Q.b == node && !(qq == w.piece && w.dir > 0)) q.push({dist, qq, Q.length, -1});
                }
            }
        }
        out.stations[si].cuts = std::move(list);
    }
    // Named signals in each area.
    for (auto& st : out.stations) {
        for (const auto& s : t.signals) {
            if (s.name.empty()) continue;
            for (const auto& a : st.area)
                if (a.piece == s.piece && s.offset >= a.from - 0.01 && s.offset <= a.to + 0.01) {
                    ++st.signals;
                    break;
                }
        }
    }
    };
    lay_areas();
    // One station under two spellings: the platforms' «Каспийск - Курорт» and the route database's
    // «Каспийск-Курорт», «Водный» and «рзд. Водный» (station_name_core), their areas met or lying
    // over each other with no entry signal between. Two places of one name apart on the route stay two.
    if (doubles) {
        const std::size_t n = out.stations.size();
        const auto over = [&](const std::size_t a, const std::size_t b) {
            for (const auto& x : out.stations[a].area)
                for (const auto& y : out.stations[b].area)
                    if (x.piece == y.piece && std::min(x.to, y.to) - std::max(x.from, y.from) > 0.5) return true;
            return false;
        };
        std::vector<std::size_t> first(n);
        for (std::size_t i = 0; i < n; ++i) first[i] = i;
        const auto root = [&](std::size_t i) {
            while (first[i] != i) i = first[i];
            return i;
        };
        std::map<std::string, std::vector<std::size_t>> by_core;
        for (std::size_t i = 0; i < n; ++i)
            if (!out.stations[i].area.empty()) by_core[station_name_core(out.stations[i].name)].push_back(i);
        for (const auto& [core, places] : by_core)
            for (std::size_t x = 0; x < places.size(); ++x)
                for (std::size_t y = x + 1; y < places.size(); ++y) {
                    const auto a = static_cast<std::uint32_t>(places[x]), b = static_cast<std::uint32_t>(places[y]); // a < b
                    if (!touching.contains({a, b}) && !over(a, b)) continue;
                    const auto ra = root(a), rb = root(b);
                    first[std::max(ra, rb)] = std::min(ra, rb);
                }
        for (std::size_t i = 0; i < n; ++i)
            if (const auto r = root(i); r != i) doubles->emplace(out.stations[i].key, out.stations[r].key);
        if (!doubles->empty()) return out;
    }
    // A place with tracks but no switch in its area is no station: a stop
    // («З.П.», a platform's park) or a mark the author named along a
    // stretch («Снятая К/С …»). Nothing to set there; its track is the
    // stretch's (or its neighbour's) again.
    std::vector<char> gone(out.stations.size(), 0);
    bool any_gone = false;
    for (std::size_t si = 0; si < out.stations.size(); ++si) {
        const auto& st = out.stations[si];
        if (st.area.empty() || (st.tracks.empty() && post_km(st.key).empty())) continue;
        bool has_switch = false;
        for (const auto& a : st.area) {
            const auto& P = t.pieces[a.piece];
            if ((a.from <= 0.01 && t.nodes[P.a].junction) || (a.to >= P.length - 0.01 && t.nodes[P.b].junction)) has_switch = true;
        }
        if (has_switch) continue;
        gone[si] = 1;
        any_gone = true;
        out.notes.push_back(ui::trf("«%s»: no switch, a stop or a mark on a stretch, not a station", st.name.c_str()));
    }
    if (any_gone) {
        constexpr auto no_index = static_cast<std::size_t>(-1);
        std::vector<std::size_t> index(out.stations.size(), 0);
        std::size_t kept = 0;
        for (std::size_t si = 0; si < out.stations.size(); ++si) index[si] = gone[si] ? no_index : kept++;
        const auto remap = [&](std::vector<Seed>& list) {
            std::vector<Seed> seeds;
            for (const auto& seed : list)
                if (index[seed.station] != no_index) seeds.push_back({index[seed.station], seed.span});
            list = std::move(seeds);
        };
        remap(entry_seeds);
        remap(post_seeds);
        std::vector<DerivedStation> stations;
        for (std::size_t si = 0; si < out.stations.size(); ++si)
            if (!gone[si]) stations.push_back(std::move(out.stations[si]));
        out.stations = std::move(stations);
        lay_areas();
    }
    // The access tracks a map's author has marked («%P граница подъездного пути …»; 2026-12-31): the station ends at
    // the marker, and nothing past it is on its console, its own numbered dead ends there neither. Past it is the side
    // with no named signal. A switch there that is not thrown on foot is the console's: such a marker is not taken.
    std::map<std::uint32_t, std::string> marker_names; // the works' names by the marker's piece; not of one with labels of its own
    std::set<std::uint32_t> at_marker;
    {
        struct Marker {
            const RouteTrack::Mark* mark = nullptr;
            std::string name;
            std::uint32_t piece = 0;
            double lo = 0.0, hi = 0.0;
        };
        std::vector<Marker> markers;
        std::set<std::uint32_t> ends_there;
        for (const auto& m : t.marks) {
            if (m.kind != RouteTrack::Mark::Kind::siding || m.spans.empty()) continue;
            const auto name = access_marker(m.text);
            if (!name) continue;
            const auto& sp = m.spans.front();
            markers.push_back({&m, *name, sp.piece, std::min(sp.from, sp.to), std::max(sp.from, sp.to)});
            ends_there.insert(sp.piece);
        }
        struct Side {
            bool signal = false, driven = false; // a named signal; a switch that is not thrown on foot
            bool closed = true;                  // nothing but dead ends and other such markers all round
            std::set<std::uint32_t> pieces;      // the marker's own not among them
        };
        const auto side = [&](const std::uint32_t piece, const double at, const int dir) {
            constexpr std::size_t most = 256;
            Side found;
            const auto& P = t.pieces[piece];
            std::vector<std::uint32_t> open{dir > 0 ? P.b : P.a};
            std::set<std::uint32_t> nodes{open.front()};
            while (!open.empty()) {
                const auto& N = t.nodes[open.back()];
                open.pop_back();
                found.driven = found.driven || (N.junction && !N.by_hand);
                for (std::uint8_t k = 0; k < N.count; ++k) {
                    const auto q = N.pieces[k];
                    if (q == no_piece || q == piece || ends_there.contains(q) || !found.pieces.insert(q).second) continue;
                    if (found.pieces.size() > most) {
                        found.closed = false;
                        return found;
                    }
                    for (const auto v : {t.pieces[q].a, t.pieces[q].b})
                        if (nodes.insert(v).second) open.push_back(v);
                }
            }
            if (P.a != P.b && nodes.contains(dir > 0 ? P.a : P.b)) found.closed = false; // round to its other side
            for (const auto& s : t.signals)
                if (!s.name.empty() && (found.pieces.contains(s.piece) || (s.piece == piece && (s.offset - at) * dir > 0.01))) found.signal = true;
            return found;
        };
        for (const auto& m : markers) {
            const auto ahead = side(m.piece, m.hi, +1), back = side(m.piece, m.lo, -1);
            const auto works_side = [](const Side& s) { return s.closed && !s.signal; };
            if (works_side(ahead) == works_side(back)) {
                out.notes.push_back(ui::trf("the marker «%s» is not taken: which side of it is the works' cannot be told", m.mark->text.c_str()));
                continue;
            }
            const int dir = works_side(ahead) ? +1 : -1;
            const auto& past = dir > 0 ? ahead : back;
            if (past.driven) {
                out.notes.push_back(ui::trf("the marker «%s» is not taken: a switch past it is not thrown on foot", m.mark->text.c_str()));
                continue;
            }
            const double at = dir > 0 ? m.lo : m.hi;
            const auto beyond = [&](const RouteTrack::Span& sp) {
                if (past.pieces.contains(sp.piece)) return true;
                return sp.piece == m.piece && (dir > 0 ? std::min(sp.from, sp.to) >= at - 0.5 : std::max(sp.from, sp.to) <= at + 0.5);
            };
            bool labelled = false; // a place of its own out there: it is the works
            for (auto& st : out.stations) {
                if (!st.tracks.empty() && std::all_of(st.tracks.begin(), st.tracks.end(), [&](const StationTrack& tr) { return std::all_of(tr.spans.begin(), tr.spans.end(), beyond); })) {
                    labelled = true;
                    continue;
                }
                for (auto& tr : st.tracks) {
                    std::erase_if(tr.spans, beyond);
                    for (auto& sp : tr.spans) {
                        if (sp.piece != m.piece) continue;
                        for (double* end : {&sp.from, &sp.to}) *end = dir > 0 ? std::min(*end, at) : std::max(*end, at);
                    }
                }
                std::erase_if(st.tracks, [](const StationTrack& tr) { return tr.spans.empty(); });
            }
            partings[m.piece] = {at};
            at_marker.insert(m.piece);
            if (!labelled) marker_names[m.piece] = m.name;
        }
        if (!at_marker.empty()) lay_areas();
    }
    // A park under its station's name («Нижневолжск (Порт)», «Нижневолжск ЭЧ», «Мыски склад»): a
    // place named as another and a suffix after a space or in brackets, whose area meets that
    // one's (or another such park's of it) with no entry signal between, is a park of that station
    // (the developer, 2026-12-20). Its tracks take the park's short name before their numbers
    // («Порт 40», its section «Порт 40П»): the station's own numbers stay plain and none clash. A
    // hyphen joins a name, not a park: «Успенская-II», «Краснодар-2» stay stations of their own, as do
    // «Москва-Пасс-Киевская» and «Москва-Сорт-Киевская»; but a depot's or a track gang's place after it is
    // the station's park («Сеченово-МВПС», «Михаиловское-Депо»: names_works). So does a place
    // with main tracks of its own (Pavlovsk's «ИВЦЖТ МТБ» with its II and III): a station, not a park.
    // Whatever its name, a place with no named signal whose every way out leads to one station is that
    // station's sidings («Околицы-ПМС»; the testers, 2026-12-27: the
    // way to the works' base was drawn as a stretch to another station, with its block sections): nobody
    // could set a route there, and no stretch lies between.
    constexpr double past_signal = 50.0, access_way = 500.0;
    {
        bool parted = false;
        const std::size_t n = out.stations.size();
        std::vector<std::size_t> base(n, n);
        for (std::size_t i = 0; i < n; ++i) {
            const auto& ki = out.stations[i].key;
            for (std::size_t j = 0; j < n; ++j) {
                const auto& kj = out.stations[j].key;
                if (j == i || kj.empty() || kj.size() >= ki.size() || !starts(ki, kj)) continue;
                const auto suffix = std::string_view(ki).substr(kj.size());
                const bool park = suffix.front() == '-' ? names_works(suffix) : suffix.front() == '(' || (suffix.front() == ' ' && !only_number(suffix));
                if (!park) continue;
                if (base[i] == n || kj.size() > out.stations[base[i]].key.size()) base[i] = j;
            }
        }
        const auto own_main = [&](const std::size_t i) {
            const auto& tracks = out.stations[i].tracks;
            return std::any_of(tracks.begin(), tracks.end(), [](const StationTrack& tr) { return tr.main; });
        };
        const auto by_hand = [&](const DerivedStation& place) {
            std::size_t switches = 0;
            for (const auto& sp : place.area) {
                const auto& p = t.pieces[sp.piece];
                for (const auto& [node, inside] : {std::pair{p.a, sp.from < 0.5}, std::pair{p.b, sp.to > p.length - 0.5}}) {
                    if (!inside || !t.nodes[node].junction) continue;
                    if (!t.nodes[node].by_hand) return false;
                    ++switches;
                }
            }
            return switches != 0;
        };
        for (std::uint32_t i = 0; i < n; ++i) {
            const auto& place = out.stations[i];
            if (place.tracks.empty() || place.signals != 0 || place.cuts.empty() || own_main(i)) continue;
            const auto& to = place.cuts.front().beyond;
            if (base[i] != n && (out.stations[base[i]].name != to || !by_hand(place))) continue;
            if (to.empty() || std::any_of(place.cuts.begin(), place.cuts.end(), [&](const StationCut& c) { return c.signal >= 0 || c.beyond != to; })) continue;
            // A works far past the signal that leads back into the station (Немцово's М7, 2 km before «п/п Фанерный
            // комбинат»; a dispatcher among the testers, 2026-12-28) is reached by an access track: the station ends
            // `past_signal` metres past that signal. A base beside the throat, a signal before it or not, is its sidings.
            // So is one under the station's own name whose switches are all thrown on foot («Немцово В/Ч 38765»,
            // 1.8 km past М5): there is nothing of it at the station's console. With one that is not, it is its park.
            std::vector<std::pair<std::uint32_t, double>> ends;
            for (const auto& c : place.cuts) {
                std::optional<double> way; // from the place's end back to the last such signal
                for (const auto& s : t.signals) {
                    if (s.piece != c.piece || s.name.empty() || s.function == SignalFunction::block || s.dir != -c.inward) continue;
                    if (const double d = (c.at - s.offset) * c.inward; d > -0.01 && (!way || d < *way)) way = d;
                }
                if (way && *way >= access_way) ends.emplace_back(c.piece, c.at - c.inward * (*way - past_signal));
            }
            if (ends.size() == place.cuts.size()) {
                for (const auto& [piece, at] : ends)
                    if (!at_marker.contains(piece)) partings[piece].push_back(at);
                parted = true;
                base[i] = n;
                continue;
            }
            if (base[i] != n) continue; // a park by its name
            for (std::uint32_t j = 0; j < n; ++j)
                if (j != i && out.stations[j].name == to && out.stations[j].signals != 0 && touching.contains({std::min(i, j), std::max(i, j)})) base[i] = j;
        }
        const auto root = [&](std::size_t i) {
            while (base[i] != n) i = base[i];
            return i;
        };
        std::vector<std::size_t> group(n);
        for (std::size_t i = 0; i < n; ++i) group[i] = i;
        const auto find = [&](std::size_t i) {
            while (group[i] != i) i = group[i] = group[group[i]];
            return i;
        };
        const auto may_join = [&](const std::size_t i) { return root(i) == i || !own_main(i); };
        for (const auto& [a, b] : touching)
            if (root(a) == root(b) && may_join(a) && may_join(b)) group[find(a)] = find(b);
        // The park's short name: the suffix as written, out of its brackets; of sidings not named so, the name
        // without the words both begin with («Павловск ВЧДЭ» of «Павловск-I»: «ВЧДЭ»).
        const auto park_name = [&](const DerivedStation& park, const DerivedStation& station) {
            std::string rest;
            if (!starts(park.key, station.key) || (park.key[station.key.size()] != ' ' && park.key[station.key.size()] != '(')) {
                const auto a = letters(park.name), b = letters(station.name);
                const auto ends_word = [](const auto& l, const std::size_t at) { return at >= l.size() || l[at] == " " || l[at] == "-" || l[at] == "("; };
                std::size_t common = 0;
                for (std::size_t i = 0; i < a.size() && i < b.size() && core::fold_case(a[i]) == core::fold_case(b[i]); ++i)
                    if (ends_word(a, i + 1) && ends_word(b, i + 1)) common = i + 1;
                if (common >= a.size()) common = 0;
                for (std::size_t i = common; i < a.size(); ++i) rest += a[i];
                while (!rest.empty() && (rest.front() == '-' || rest.front() == ' ')) rest.erase(rest.begin());
                while (!rest.empty() && (rest.back() == '-' || rest.back() == ' ')) rest.pop_back();
                return rest;
            }
            const auto fp = core::fold_case(park.name), fs = core::fold_case(station.name);
            if (fp.size() == park.name.size() && fs.size() == station.name.size() && starts(fp, fs)) rest = park.name.substr(station.name.size());
            else rest = park.key.substr(station.key.size());
            rest = trim(rest);
            if (rest.size() >= 2 && rest.front() == '(' && rest.back() == ')') rest = trim(std::string_view(rest).substr(1, rest.size() - 2));
            return capitalised(rest);
        };
        std::vector<char> joined(n, 0);
        constexpr auto no_index = static_cast<std::size_t>(-1);
        std::vector<std::size_t> into(n, no_index);
        for (std::size_t i = 0; i < n; ++i) {
            const auto r = root(i);
            if (r == i || find(i) != find(r)) continue;
            auto& P = out.stations[i];
            auto& R = out.stations[r];
            const auto park = park_name(P, R);
            if (park.empty()) continue;
            for (auto tr : P.tracks) {
                tr.number = park + " " + tr.number;
                tr.main = false;
                tr.park = park;
                auto same = std::find_if(R.tracks.begin(), R.tracks.end(), [&](const StationTrack& x) { return x.number == tr.number; });
                if (same == R.tracks.end()) {
                    R.tracks.push_back(std::move(tr));
                    continue;
                }
                for (const auto& sp : tr.spans) same->spans.push_back(sp);
                for (const auto& src : tr.sources)
                    if (std::find(same->sources.begin(), same->sources.end(), src) == same->sources.end()) same->sources.push_back(src);
                same->platform = same->platform || tr.platform;
                same->points.insert(same->points.end(), tr.points.begin(), tr.points.end());
                same->received_from.insert(same->received_from.end(), tr.received_from.begin(), tr.received_from.end());
            }
            if (!P.tracks.empty() && std::find(R.parks.begin(), R.parks.end(), park) == R.parks.end()) R.parks.push_back(park);
            for (const auto& sp : P.spellings)
                if (std::find(R.spellings.begin(), R.spellings.end(), sp) == R.spellings.end()) R.spellings.push_back(sp);
            R.from_labels = R.from_labels || P.from_labels;
            R.from_platforms = R.from_platforms || P.from_platforms;
            R.from_rtsdb = R.from_rtsdb || P.from_rtsdb;
            out.notes.push_back(ui::trf("«%s»: a park of «%s», its tracks «%s 1», «%s 2»…", P.name.c_str(), R.name.c_str(), park.c_str(), park.c_str()));
            joined[i] = 1;
            into[i] = r;
        }
        if (std::find(joined.begin(), joined.end(), 1) != joined.end()) {
            std::vector<std::size_t> index(n, 0);
            std::size_t kept = 0;
            for (std::size_t i = 0; i < n; ++i) index[i] = joined[i] ? no_index : kept++;
            for (std::size_t i = 0; i < n; ++i)
                if (joined[i]) index[i] = index[into[i]];
            const auto remap = [&](std::vector<Seed>& list) {
                for (auto& seed : list) seed.station = index[seed.station];
            };
            remap(entry_seeds);
            remap(post_seeds);
            std::vector<DerivedStation> stations;
            for (std::size_t i = 0; i < n; ++i)
                if (!joined[i]) stations.push_back(std::move(out.stations[i]));
            out.stations = std::move(stations);
            parted = true;
        }
        if (parted) lay_areas();
    }
    // Two places with no entry signal between them (a station and a works' or a depot's own) part where their
    // walks met, the nearer to its tracks the farther: a works' one ran on to the station's throat and took the
    // signal that leads back into the station (Pavlovsk's М10 of Немцово, on no console; a dispatcher among the
    // testers, 2026-12-28). A named signal on the plain track before the throat facing into the station, nearer to it
    // than to the other place, is the station's: they part `past_signal` metres past the farthest one.
    {
        std::vector<std::vector<std::uint32_t>> named(t.pieces.size());
        for (std::uint32_t si = 0; si < t.signals.size(); ++si)
            if (!t.signals[si].name.empty()) named[t.signals[si].piece].push_back(si);
        const auto entry_at = [&](const StationCut& c) {
            const auto here = t.point(c.piece, c.at);
            return std::any_of(t.signals.begin(), t.signals.end(), [&](const RouteTrack::Signal& s) {
                if (s.function != SignalFunction::entry) return false;
                const auto p = t.point(s.piece, s.offset);
                return std::hypot(p[0] - here[0], p[1] - here[1]) < 3.0;
            });
        };
        for (int guard = 0; guard < 4; ++guard) {
            bool more = false;
            for (std::size_t si = 0; si < out.stations.size(); ++si)
                for (const auto& c : out.stations[si].cuts) {
                    if (!c.access || partings.contains(c.piece) || entry_at(c)) continue;
                    const double length = t.pieces[c.piece].length, end = c.inward > 0 ? length : 0.0;
                    const auto from_end = [&](const double at) { return std::abs(at - end); };
                    std::optional<double> last; // from the station's end of the track
                    for (const auto i : named[c.piece]) {
                        const auto& s = t.signals[i];
                        const double d = from_end(s.offset);
                        if (s.dir == c.inward && s.function != SignalFunction::block && d < length * 0.5 && d > from_end(c.at) - 0.01 && (!last || d > *last)) last = d;
                    }
                    if (!last) continue;
                    // The other place's walk came out by the same end too: the two share the throat (one station under
                    // two names, Stepy's Просяна), and a line drawn here would cut its tracks off its own entries.
                    const bool shared = std::any_of(out.stations.begin(), out.stations.end(), [&](const DerivedStation& o) {
                        return &o != &out.stations[si] && std::any_of(o.cuts.begin(), o.cuts.end(), [&](const StationCut& x) {
                            return x.piece == c.piece && x.inward == c.inward && std::abs(x.at - c.at) < 0.5;
                        });
                    });
                    if (shared) continue;
                    double next = length; // the next signal past it, or the track's other end
                    for (const auto i : named[c.piece])
                        if (const double d = from_end(t.signals[i].offset); d > *last + 0.01) next = std::min(next, d);
                    const double parts = *last + std::min(past_signal, (next - *last) * 0.5);
                    // Not across the other place's own track.
                    const bool taken = std::any_of(out.stations.begin(), out.stations.end(), [&](const DerivedStation& o) {
                        return &o != &out.stations[si] && std::any_of(o.tracks.begin(), o.tracks.end(), [&](const StationTrack& tr) {
                            return std::any_of(tr.spans.begin(), tr.spans.end(), [&](const RouteTrack::Span& sp) {
                                return sp.piece == c.piece && std::min(from_end(sp.from), from_end(sp.to)) < parts;
                            });
                        });
                    });
                    if (taken) continue;
                    partings[c.piece].push_back(c.inward > 0 ? length - parts : parts);
                    more = true;
                }
            if (!more) break;
            lay_areas();
        }
        // A works with no numbered track of its own (Pavlovsk's «п/п ООО» past Немцово's switch 4; a dispatcher among
        // the testers, 2026-12-29: «второй стрелки уже не должно быть в централизации, она ручная»): `access_way`
        // metres and more of plain track with no signal and no station track, and past it nothing but switches to dead
        // ends, none of them a station track, no named signal there either. The station ends `past_signal` metres on along
        // that way. By piece: the name of its labels, empty with none. Not where a station has no signals at all.
        std::map<std::uint32_t, std::string> works = marker_names;
        std::vector<char> tracked(t.pieces.size(), 0), signalled(t.pieces.size(), 0);
        {
            for (const auto& st : out.stations)
                for (const auto& tr : st.tracks)
                    for (const auto& sp : tr.spans) tracked[sp.piece] = 1;
            for (const auto& s : t.signals) // not the unnamed red lamp at a buffer stop
                if (!s.name.empty() || (s.function != SignalFunction::other && s.function != SignalFunction::shunt)) signalled[s.piece] = 1;
            // The pieces past `piece` from its end `node` on; none when it is no such place.
            const auto dead_ends = [&](const std::uint32_t piece, const std::uint32_t node) {
                constexpr std::size_t most = 64;
                std::set<std::uint32_t> pieces, nodes{node};
                std::vector<std::uint32_t> open{node};
                bool switches = false;
                while (!open.empty()) {
                    const auto& N = t.nodes[open.back()];
                    open.pop_back();
                    switches = switches || N.junction;
                    for (std::uint8_t k = 0; k < N.count; ++k) {
                        const auto q = N.pieces[k];
                        if (q == no_piece || q == piece || !pieces.insert(q).second) continue;
                        const auto& Q = t.pieces[q];
                        if (tracked[q] || signalled[q] || pieces.size() > most) return std::set<std::uint32_t>{};
                        for (const auto v : {Q.a, Q.b})
                            if (nodes.insert(v).second) open.push_back(v);
                    }
                }
                const auto& P = t.pieces[piece];
                if (!switches || nodes.contains(P.a == node ? P.b : P.a)) return std::set<std::uint32_t>{};
                return pieces;
            };
            for (const auto& st : out.stations) {
                if (st.signals == 0) continue;
                for (const auto& sp : st.area) {
                    const auto& P = t.pieces[sp.piece];
                    if (P.length < access_way || sp.from > 0.5 || sp.to < P.length - 0.5 || P.a == P.b) continue;
                    if (tracked[sp.piece] || signalled[sp.piece] || partings.contains(sp.piece) || works.contains(sp.piece)) continue;
                    for (const auto far : {P.a, P.b}) {
                        const auto pieces = dead_ends(sp.piece, far);
                        if (pieces.empty()) continue;
                        std::map<std::string, std::size_t> names;
                        for (const auto& m : t.marks) {
                            if (m.kind != RouteTrack::Mark::Kind::siding || m.text.starts_with("%")) continue;
                            if (std::none_of(m.spans.begin(), m.spans.end(), [&](const RouteTrack::Span& s) { return pieces.contains(s.piece); })) continue;
                            if (const auto name = trim(std::string_view(m.text).substr(0, m.text.find_first_of("(["))); !name.empty()) ++names[name];
                        }
                        const auto most = std::max_element(names.begin(), names.end(), [](const auto& a, const auto& b) { return a.second < b.second; });
                        works[sp.piece] = most == names.end() ? std::string{} : most->first;
                        partings[sp.piece].push_back(far == P.b ? past_signal : P.length - past_signal);
                        break;
                    }
                }
            }
            if (works.size() > marker_names.size()) lay_areas();
        }
        // The arrows and the consent of a stretch stay where one of the two has its entry signal there, and between
        // two places with no signals at all (a narrow gauge line's: its author put none).
        const auto access = [&] {
            for (auto& st : out.stations)
                for (auto& c : st.cuts) {
                    if (!c.access) continue;
                    if (const auto it = works.find(c.piece); it != works.end()) {
                        c.beyond = it->second;
                        continue;
                    }
                    const auto* past = c.beyond.empty() ? nullptr : &c.beyond;
                    const bool signals = st.signals != 0 || (past && std::any_of(out.stations.begin(), out.stations.end(), [&](const DerivedStation& o) { return o.name == *past && o.signals != 0; }));
                    c.access = past && signals && !entry_at(c);
                }
        };
        access();
        // The places with no signal of their own whose every way out is an access track to one station: its works
        // (StationWorks), no stations.
        const auto works_of = [&](const DerivedStation& st) -> const DerivedStation* {
            if (st.signals != 0 || st.cuts.empty() || std::any_of(st.tracks.begin(), st.tracks.end(), [](const StationTrack& tr) { return tr.main; })) return nullptr;
            const auto& to = st.cuts.front().beyond;
            if (std::any_of(st.cuts.begin(), st.cuts.end(), [&](const StationCut& c) { return !c.access || c.signal >= 0 || c.beyond != to; })) return nullptr;
            const auto it = std::find_if(out.stations.begin(), out.stations.end(), [&](const DerivedStation& o) { return o.name == to && o.signals != 0; });
            return it == out.stations.end() ? nullptr : &*it;
        };
        // The station ends before a switch out there that is thrown on foot by its shape, or that lies `far_switch`
        // metres and more past its last one by every way to it (Немцово's switch 2, 400 and 325 m past 8 and 4:
        // «в жизни ручная», the same dispatchers): its tracks run apart to the edge of the console, most of the way
        // to that switch.
        constexpr double far_switch = 300.0;
        std::map<std::uint32_t, std::uint32_t> left_out; // by piece
        std::fill(tracked.begin(), tracked.end(), 0);
        for (const auto& st : out.stations)
            for (const auto& tr : st.tracks)
                for (const auto& sp : tr.spans) tracked[sp.piece] = 1;
        for (int guard = 0; guard < 8; ++guard) {
            bool more = false;
            for (const auto& st : out.stations) {
                if (st.signals == 0) continue;
                for (const auto& c : st.cuts) {
                    if (!c.access || at_marker.contains(c.piece)) continue; // the author's own boundary stays
                    const auto label = works.find(c.piece);
                    const auto place = std::find_if(out.stations.begin(), out.stations.end(), [&](const DerivedStation& o) { return o.name == c.beyond; });
                    if (label == works.end() && (place == out.stations.end() || works_of(*place) != &st)) continue;
                    // The station's end of the piece, or the node the cut stands at (its piece is the works' then).
                    const auto& P = t.pieces[c.piece];
                    const std::uint32_t v = c.inward > 0 ? P.b : P.a;
                    const double from_v = std::abs(c.at - (c.inward > 0 ? P.length : 0.0));
                    const auto& N = t.nodes[v];
                    if (!N.junction || N.count < 3 || P.a == P.b) continue;
                    if (std::any_of(t.signals.begin(), t.signals.end(), [&](const RouteTrack::Signal& s) {
                            return s.piece == c.piece && !s.name.empty() && std::abs(s.offset - (c.inward > 0 ? P.length : 0.0)) < from_v;
                        }))
                        continue;
                    // The ways from it back into the station; one to dead ends alone is the works' too.
                    std::vector<std::uint32_t> in_ways;
                    bool plain = true;
                    for (std::uint8_t k = 0; k < N.count; ++k) {
                        const auto q = N.pieces[k];
                        if (q == c.piece || q == no_piece) continue;
                        const auto& Q = t.pieces[q];
                        if (Q.a == Q.b || tracked[q]) plain = false;
                        const bool stations = std::any_of(st.area.begin(), st.area.end(), [&](const RouteTrack::Span& sp) {
                            return sp.piece == q && (Q.a == v ? sp.from < 0.5 : sp.to > Q.length - 0.5);
                        });
                        const bool ends = !t.nodes[Q.a == v ? Q.b : Q.a].junction && !signalled[q];
                        if (stations && !ends) in_ways.push_back(q);
                    }
                    if (!plain || in_ways.empty()) continue;
                    if (!N.by_hand && std::any_of(in_ways.begin(), in_ways.end(), [&](const std::uint32_t q) { return t.pieces[q].length < far_switch || signalled[q]; })) continue;
                    for (const auto q : in_ways) {
                        if (partings.contains(q)) continue;
                        const auto& Q = t.pieces[q];
                        const bool from_a = Q.b == v; // the station's end is its a
                        double last = 0.0;            // its last signal, from that end
                        for (const auto i : named[q]) last = std::max(last, from_a ? t.signals[i].offset : Q.length - t.signals[i].offset);
                        const double way = Q.length - last;
                        const double at = way >= access_way ? last + past_signal : Q.length - std::min(past_signal, way * 0.5);
                        partings[q].push_back(from_a ? at : Q.length - at);
                        left_out[q] = v;
                        if (label != works.end()) works[q] = label->second;
                        more = true;
                    }
                }
            }
            if (!more) break;
            lay_areas();
            access();
        }
        for (auto& st : out.stations)
            for (auto& c : st.cuts)
                if (const auto it = left_out.find(c.piece); c.access && it != left_out.end()) c.left_out = it->second;
        // Their tracks and switches; the places among them are no stations any more.
        std::vector<char> is_works(out.stations.size(), 0);
        for (std::size_t si = 0; si < out.stations.size(); ++si)
            if (const auto* of = works_of(out.stations[si])) {
                is_works[si] = 1;
                out.works.push_back({out.stations[si].name, of->name, out.stations[si].area, {}});
            }
        std::set<std::uint32_t> walked_works;
        for (std::size_t si = 0; si < out.stations.size(); ++si) {
            if (is_works[si]) continue;
            for (const auto& c : out.stations[si].cuts) {
                if (!c.access || !works.contains(c.piece) || !walked_works.insert(c.piece).second) continue;
                StationWorks w{c.beyond, out.stations[si].name, {}, {}};
                const auto cut_at = [&](const std::uint32_t piece) -> const StationCut* {
                    for (const auto& x : out.stations[si].cuts)
                        if (x.piece == piece && x.access) return &x;
                    return nullptr;
                };
                const auto past = [&](const StationCut& x) {
                    const double length = t.pieces[x.piece].length;
                    w.area.push_back(x.inward > 0 ? RouteTrack::Span{x.piece, 0.0, x.at} : RouteTrack::Span{x.piece, x.at, length});
                    return x.inward > 0 ? t.pieces[x.piece].a : t.pieces[x.piece].b;
                };
                std::vector<std::uint32_t> open{past(c)};
                std::set<std::uint32_t> nodes{open.front()}, pieces{c.piece};
                while (!open.empty()) {
                    const auto& N = t.nodes[open.back()];
                    open.pop_back();
                    for (std::uint8_t k = 0; k < N.count; ++k) {
                        const auto q = N.pieces[k];
                        if (q == no_piece || !pieces.insert(q).second) continue;
                        if (const auto* x = cut_at(q)) { // its other way back into the station
                            walked_works.insert(q);
                            past(*x);
                            continue;
                        }
                        const auto& Q = t.pieces[q];
                        w.area.push_back({q, 0.0, Q.length});
                        for (const auto u : {Q.a, Q.b})
                            if (nodes.insert(u).second) open.push_back(u);
                    }
                }
                out.works.push_back(std::move(w));
            }
        }
        std::set<std::uint32_t> on_console;
        for (std::size_t si = 0; si < out.stations.size(); ++si)
            for (const auto& sp : out.stations[si].area) {
                if (is_works[si]) continue;
                const auto& p = t.pieces[sp.piece];
                if (sp.from < 0.5) on_console.insert(p.a);
                if (sp.to > p.length - 0.5) on_console.insert(p.b);
            }
        for (auto& w : out.works) {
            for (const auto& sp : w.area) {
                const auto& p = t.pieces[sp.piece];
                for (const auto& [node, inside] : {std::pair{p.a, sp.from < 0.5}, std::pair{p.b, sp.to > p.length - 0.5}})
                    if (inside && t.nodes[node].junction && !on_console.contains(node) && std::find(w.switches.begin(), w.switches.end(), node) == w.switches.end()) w.switches.push_back(node);
            }
            std::sort(w.switches.begin(), w.switches.end());
            out.notes.push_back(ui::trf("«%s»: access tracks of «%s», their switches (%zu) are thrown on foot", works_title(w.name, w.station).c_str(), w.station.c_str(), w.switches.size()));
        }
        if (!out.works.empty()) {
            std::vector<DerivedStation> stations;
            for (std::size_t si = 0; si < out.stations.size(); ++si)
                if (!is_works[si]) stations.push_back(std::move(out.stations[si]));
            out.stations = std::move(stations);
        }
    }
    for (const auto& st : out.stations)
        if (st.tracks.empty() && st.area.empty()) out.unparsed.push_back(ui::trf("station «%s»: no track of it found", st.name.c_str()));
    return out;
}

} // namespace

std::string works_title(const std::string& name, const std::string& station) {
    if (name.empty()) return "п/п";
    return name.size() > station.size() + 1 && name.starts_with(station + " ") ? "п/п " + name.substr(station.size() + 1) : name;
}

RouteStations derive_stations(const RouteTrack& t, const simulation::TrackNetwork& network, const formats::RouteDatabase& database) {
    const auto routes = simulation::StationRoutes::build(network, database, false);
    SameStations same;
    auto out = derive(t, routes, database, {}, &same);
    if (same.empty()) return out;
    // Once more, their names as one: its tracks, their numbers, its area as if all were written alike.
    out = derive(t, routes, database, same, nullptr);
    for (const auto& [other, key] : same)
        if (const auto* s = out.find(key))
            for (const auto& written : s->spellings)
                if (station_key(written) == (station_key(s->name) == other ? key : other)) {
                    out.notes.push_back(ui::trf("«%s» and «%s»: one station, its name written two ways", s->name.c_str(), written.c_str()));
                    break;
                }
    return out;
}

std::vector<std::uint32_t> works_switches(const simulation::TrackNetwork& network, const formats::RouteDatabase& database) {
    const auto track = route_track(network, database);
    std::vector<std::uint32_t> out;
    for (const auto& w : derive_stations(track, network, database).works)
        for (const auto v : w.switches) out.push_back(track.nodes[v].tdb);
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

} // namespace openrts::signalling
