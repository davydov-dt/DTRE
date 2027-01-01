// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// A map's signalling file (include/openrts/signalling/signalling_file.hpp).

#include <openrts/signalling/signalling_file.hpp>

#include <openrts/signalling/aspect_table.hpp>
#include <openrts/signalling/author_rules.hpp>
#include <openrts/signalling/canonical.hpp>

#include <openrts/core/core.hpp>
#include <openrts/core/json5.hpp>
#include <openrts/core/json5_edit.hpp>
#include <openrts/core/sha1.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/core/virtual_path.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <initializer_list>
#include <map>
#include <set>
#include <span>

namespace openrts::signalling {

using core::json5::Value;
using ui::tr;
using ui::trf;

namespace {

constexpr std::string_view format_name = "openrts.signalling";
constexpr int format_number = 1;
constexpr std::string_view track_dash = " — ";
constexpr int slowest = 5, fastest = 400;       // a route's speed
constexpr std::size_t most_conditions = 8;      // of one ban
constexpr std::size_t longest_text = 200;       // a ban's, in letters
constexpr std::pair<std::string_view, std::uint8_t> uses[] = {{"freight", AuthorRules::freight}, {"passenger", AuthorRules::passenger}, {"suburban", AuthorRules::suburban}, {"shunting", AuthorRules::shunting}};

std::string listed(const std::initializer_list<std::string_view> words) {
    std::string text;
    for (const auto w : words) text += (text.empty() ? "" : ", ") + std::string(w);
    return text;
}

struct Reader {
    SignallingFile file;
    std::vector<std::string>& errors;

    void wrong(const Value& at, const std::string& what) { errors.push_back(trf("line %d: %s", at.line, what.c_str())); }
    void note(const Value& at, const std::string& what) { file.notes.push_back(trf("line %d: %s", at.line, what.c_str())); }

    // The members it knows, each once; the others are said.
    void only(const Value& v, const std::string& where, const std::initializer_list<std::string_view> known) {
        std::set<std::string_view> seen;
        for (const auto& [key, value] : v.members) {
            if (!seen.insert(key).second) wrong(value, trf("%s: «%s» is written twice", where.c_str(), key.c_str()));
            else if (std::find(known.begin(), known.end(), key) == known.end())
                note(value, trf("%s: «%s» is not known and is passed over; there are: %s", where.c_str(), key.c_str(), listed(known).c_str()));
        }
    }
    bool object(const Value& v, const std::string& where) {
        if (v.is_object()) return true;
        wrong(v, trf("%s: an object { … } is expected", where.c_str()));
        return false;
    }
    bool array(const Value& v, const std::string& where) {
        if (v.is_array()) return true;
        wrong(v, trf("%s: a list [ … ] is expected", where.c_str()));
        return false;
    }
    bool text(const Value& v, const std::string& where) {
        if (v.is_string() && !v.string.empty()) return true;
        wrong(v, trf("%s: a text in quotes is expected", where.c_str()));
        return false;
    }
    bool flag(const Value& v, const std::string& where) {
        if (v.is_boolean()) return true;
        wrong(v, trf("%s: true or false is expected", where.c_str()));
        return false;
    }
    bool whole(const Value& v, const std::string& where, const int from, const int to) {
        if (v.is_number() && std::floor(v.number) == v.number && v.number >= from && v.number <= to) return true;
        wrong(v, trf("%s: a whole number from %d to %d is expected", where.c_str(), from, to));
        return false;
    }
    bool word(const Value& v, const std::string& where, const std::initializer_list<std::string_view> words) {
        if (v.is_string() && std::find(words.begin(), words.end(), v.string) != words.end()) return true;
        wrong(v, trf("%s: one of these is expected: %s", where.c_str(), listed(words).c_str()));
        return false;
    }
    // Each a text, none twice.
    std::vector<std::string> texts(const Value& v, const std::string& where) {
        std::vector<std::string> out;
        if (!array(v, where)) return out;
        for (const auto& item : v.items) {
            if (!text(item, where)) continue;
            if (std::find(out.begin(), out.end(), item.string) != out.end()) wrong(item, trf("%s: «%s» is written twice", where.c_str(), item.string.c_str()));
            else out.push_back(item.string);
        }
        return out;
    }
    const Value* needed(const Value& v, const char* key) {
        const auto* m = v.find(key);
        if (!m) wrong(v, trf("«%s» is missing", key));
        return m;
    }

    std::string hash_of(const Value& v, const char* key, const std::string& where) {
        const auto* m = v.find(key);
        if (!m) {
            wrong(v, trf("%s: «%s» is missing", where.c_str(), key));
            return {};
        }
        constexpr std::string_view prefix = "sha1:";
        const auto here = where + "." + key;
        if (m->is_string() && m->string.starts_with(prefix) && m->string.size() == prefix.size() + 40 &&
            std::all_of(m->string.begin() + prefix.size(), m->string.end(), [](const char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); }))
            return m->string;
        wrong(*m, trf("%s: «sha1:» and 40 digits 0-9, a-f are expected (the server's console gives them: signalling base)", here.c_str()));
        return {};
    }

    void zones(const Value& v) {
        if (!array(v, "zones")) return;
        std::map<std::string, std::string> taken; // by a station or a track: the zone that has it
        std::set<std::string> names;
        for (const auto& z : v.items) {
            if (!object(z, "zones")) continue;
            SignallingFile::Zone zone;
            zone.line = z.line;
            std::string where = "zones";
            if (const auto* name = z.find("name"); !name) wrong(z, trf("%s: «%s» is missing", "zones", "name"));
            else if (text(*name, "zones.name")) {
                zone.name = name->string;
                where = trf("zone «%s»", zone.name.c_str());
                if (!names.insert(zone.name).second) wrong(*name, trf("%s: another zone has this name", where.c_str()));
            }
            only(z, where, {"name", "stations", "tracks"});
            if (const auto* m = z.find("stations")) zone.stations = texts(*m, where + ".stations");
            if (const auto* m = z.find("tracks")) {
                zone.tracks = texts(*m, where + ".tracks");
                for (const auto& t : zone.tracks)
                    if (const auto dash = t.find(track_dash), colon = t.rfind(':'); dash == std::string::npos || dash == 0 || colon == std::string::npos || colon < dash || colon + 1 == t.size())
                        wrong(*m, trf("%s: a stretch's track is written «<station> — <station>:<track>», and here is «%s»", where.c_str(), t.c_str()));
            }
            if (zone.stations.empty() && zone.tracks.empty()) wrong(z, trf("%s: there is neither a station nor a stretch's track", where.c_str()));
            for (const auto* list : {&zone.stations, &zone.tracks})
                for (const auto& one : *list)
                    if (const auto [at, fresh] = taken.emplace(one, zone.name); !fresh && at->second != zone.name)
                        wrong(z, trf("%s: «%s» is in zone «%s» already", where.c_str(), one.c_str(), at->second.c_str()));
            file.zones.push_back(std::move(zone));
        }
    }

    // An edit of what openRTS derived: { set: …, was: … }, `was` the value it stands in for. `check` reads either one,
    // told which.
    void edit(const Value& v, const std::string& where, const auto& check) {
        if (!object(v, where)) return;
        only(v, where, {"set", "was"});
        for (const char* key : {"set", "was"}) {
            const auto* m = v.find(key);
            if (!m) wrong(v, trf("%s: «%s» is missing", where.c_str(), key));
            else if (!m->is_null()) check(*m, where + "." + key);
        }
    }

    // --- The author's edits (AuthorEdits).

    void signals(const Value& v) {
        if (!object(v, "signals")) return;
        for (const auto& [name, s] : v.members) {
            const auto where = trf("signals «%s»", name.c_str());
            const auto key = parse_signal_key(name);
            if (!key) wrong(s, trf("%s: a signal is named by its object in the world: «<tile x>,<tile z>#<number>»", where.c_str()));
            if (!object(s, where)) continue;
            only(s, where, {"functions", "group"});
            if (const auto* g = s.find("group")) {
                AuthorEdits::Group group;
                const auto here = where + ".group";
                if (g->is_boolean()) group.on = g->boolean;
                else if (g->is_array() && !g->items.empty()) group.tracks = texts(*g, here);
                else wrong(*g, trf("%s: true, false or a list of tracks' numbers is expected", here.c_str()));
                if (key) file.edits.groups.insert_or_assign(*key, std::move(group));
            }
            const auto* m = s.find("functions");
            if (!m) continue;
            AuthorEdits::Functions functions;
            edit(*m, where + ".functions", [&](const Value& list, const std::string& here) {
                if (!array(list, here)) return;
                auto& into = &list == m->find("set") ? functions.set : functions.was;
                for (const auto& f : list.items) {
                    if (!word(f, here, {"entry", "exit", "route", "block", "shunting"})) continue;
                    for (const auto kind : {SignalKind::entry, SignalKind::exit, SignalKind::route, SignalKind::block, SignalKind::shunt})
                        if (f.string == function_word(kind) && std::find(into.begin(), into.end(), kind) == into.end()) into.push_back(kind);
                }
            });
            if (key) file.edits.signals.insert_or_assign(*key, std::move(functions));
        }
    }
    // One value of a stretch: { set: …, was: … }, or the value alone.
    void stretch_value(const Value& v, const std::string& where, const auto& read) {
        if (v.is_object()) edit(v, where, [&](const Value& one, const std::string& here) { read(one, here, &one == v.find("set")); });
        else read(v, where, true);
    }
    void stretches(const Value& v) {
        if (!object(v, "stretches")) return;
        for (const auto& [name, s] : v.members) {
            const auto where = trf("stretches «%s»", name.c_str());
            if (name.find(track_dash) == std::string::npos) wrong(s, trf("%s: a stretch is written «<station> — <station>»", where.c_str()));
            if (!object(s, where)) continue;
            only(s, where, {"block", "one_way"});
            AuthorEdits::Stretch stretch;
            if (const auto* m = s.find("block")) {
                AuthorEdits::Block block;
                stretch_value(*m, where + ".block", [&](const Value& one, const std::string& here, const bool set) {
                    if (!word(one, here, {"ab3", "ab4", "also", "pab"})) return;
                    for (const auto type : {BlockType::ab3, BlockType::ab4, BlockType::also, BlockType::pab})
                        if (one.string == block_word(type)) set ? void(block.set = type) : void(block.was = type);
                });
                if (m->is_object())
                    if (const auto* set = m->find("set"); set && set->is_null()) wrong(*set, trf("%s: one of these is expected: %s", (where + ".block.set").c_str(), "ab3, ab4, also, pab"));
                stretch.block = block;
            }
            if (const auto* m = s.find("one_way")) {
                AuthorEdits::OneWay one_way;
                stretch_value(*m, where + ".one_way", [&](const Value& one, const std::string& here, const bool set) {
                    if (flag(one, here)) set ? void(one_way.set = one.boolean) : void(one_way.was = one.boolean);
                });
                if (m->is_object())
                    if (const auto* set = m->find("set"); set && set->is_null()) wrong(*set, trf("%s: true or false is expected", (where + ".one_way.set").c_str()));
                stretch.one_way = one_way;
            }
            if (stretch.block || stretch.one_way) file.edits.stretches.insert_or_assign(name, stretch);
        }
    }

    // A value that has to be there: null would say nothing.
    void not_null(const Value& v, const std::string& where) {
        if (!v.is_object()) return;
        if (const auto* set = v.find("set"); set && set->is_null()) wrong(*set, trf("%s: a value is expected", (where + ".set").c_str()));
    }
    [[nodiscard]] AuthorEdits::OneWay yes_or_no(const Value& v, const std::string& where) {
        AuthorEdits::OneWay out;
        stretch_value(v, where, [&](const Value& one, const std::string& here, const bool set) {
            if (flag(one, here)) set ? void(out.set = one.boolean) : void(out.was = one.boolean);
        });
        not_null(v, where);
        return out;
    }

    // --- The stations: their codes, and what of a track the author says.

    void stations(const Value& v) {
        if (!object(v, "stations")) return;
        for (const auto& [name, s] : v.members) {
            const auto where = trf("stations «%s»", name.c_str());
            if (!object(s, where)) continue;
            only(s, where, {"esr", "tracks"});
            if (const auto* m = s.find("esr"); m && text(*m, where + ".esr")) file.esr[name] = m->string;
            const auto* tracks = s.find("tracks");
            if (!tracks || !object(*tracks, where + ".tracks")) continue;
            for (const auto& [number, t] : tracks->members) {
                const auto here = where + ".tracks «" + number + "»";
                if (!object(t, here)) continue;
                only(t, here, {"coded", "use"});
                AuthorEdits::Track track;
                if (const auto* m = t.find("coded")) track.coded = yes_or_no(*m, here + ".coded");
                if (const auto* m = t.find("use")) {
                    std::uint8_t use = 0;
                    stretch_value(*m, here + ".use", [&](const Value& one, const std::string& at, const bool set) {
                        if (!array(one, at)) return;
                        for (const auto& u : one.items)
                            if (word(u, at, {"freight", "passenger", "suburban", "shunting"}) && set)
                                for (const auto& [w, bit] : uses)
                                    if (u.string == w) use |= bit;
                    });
                    not_null(*m, here + ".use");
                    if (use != 0) track.use = use;
                }
                if (!track.empty()) file.edits.tracks[name][number] = track;
            }
        }
    }
    void coding(const Value& v) {
        if (!object(v, "coding")) return;
        only(v, "coding", {"side_tracks", "diverging", "invitation", "semi_automatic"});
        for (const auto& [key, to] : {std::pair{"side_tracks", &file.coding.side_tracks}, std::pair{"diverging", &file.coding.diverging},
                                      std::pair{"invitation", &file.coding.invitation}, std::pair{"semi_automatic", &file.coding.semi_automatic}})
            if (const auto* m = v.find(key); m && flag(*m, std::string("coding.") + key)) *to = m->boolean;
    }

    // --- The routes and the bans.

    void routes(const Value& v) {
        if (!object(v, "routes")) return;
        for (const auto& [key, r] : v.members) {
            const auto where = trf("routes «%s»", key.c_str());
            if (key.find(':') == std::string::npos) wrong(r, trf("%s: a route is written «<station>:<route>»", where.c_str()));
            if (!object(r, where)) continue;
            only(r, where, {"way", "enabled", "speed", "flank"});
            AuthorEdits::Route route;
            if (const auto* m = r.find("way"); m && text(*m, where + ".way")) route.way = m->string;
            if (const auto* m = r.find("enabled")) route.enabled = yes_or_no(*m, where + ".enabled");
            if (const auto* m = r.find("speed")) {
                AuthorEdits::Speed speed;
                stretch_value(*m, where + ".speed", [&](const Value& n, const std::string& here, const bool set) {
                    if (whole(n, here, slowest, fastest)) set ? void(speed.set = static_cast<int>(n.number)) : void(speed.was = static_cast<int>(n.number));
                });
                not_null(*m, where + ".speed");
                route.speed = speed;
            }
            if (const auto* flank = r.find("flank"); flank && object(*flank, where + ".flank")) {
                only(*flank, where + ".flank", {"add", "remove"});
                for (const auto& [list, into] : {std::pair{"add", &route.add}, std::pair{"remove", &route.remove}}) {
                    const auto* m = flank->find(list);
                    const auto here = where + ".flank." + list;
                    if (!m || !array(*m, here)) continue;
                    for (const auto& one : m->items) {
                        if (!object(one, here)) continue;
                        only(one, here, {"switch", "at"});
                        const auto* s = member(one, "switch", here);
                        const auto* at = member(one, "at", here);
                        if (s && at && text(*s, here + ".switch") && word(*at, here + ".at", {"plus", "minus"})) {
                            if (std::any_of(route.add.begin(), route.add.end(), [&](const auto& w) { return w.sw == s->string; }) ||
                                std::any_of(route.remove.begin(), route.remove.end(), [&](const auto& w) { return w.sw == s->string; }))
                                wrong(*s, trf("%s: «%s» is written twice", here.c_str(), s->string.c_str()));
                            into->push_back({s->string, at->string == "minus"});
                        }
                    }
                }
            }
            if (!route.empty()) file.edits.routes.insert_or_assign(key, std::move(route));
        }
    }
    const Value* member(const Value& v, const char* key, const std::string& where) {
        const auto* m = v.find(key);
        if (!m) wrong(v, trf("%s: «%s» is missing", where.c_str(), key));
        return m;
    }
    // «Do not open, if …»: the conditions are of these four kinds and no other.
    void bans(const Value& v) {
        if (!array(v, "bans")) return;
        using What = AuthorRules::When::What;
        std::size_t n = 0;
        for (const auto& b : v.items) {
            const auto where = trf("bans, %d", static_cast<int>(++n));
            if (!object(b, where)) continue;
            only(b, where, {"signal", "route", "way", "if", "text"});
            AuthorEdits::Ban ban;
            const auto *signal = b.find("signal"), *route = b.find("route");
            if ((signal != nullptr) == (route != nullptr)) wrong(b, trf("%s: either «signal» or «route» is expected", where.c_str()));
            if (signal && text(*signal, where + ".signal")) ban.signal = signal->string;
            if (route && text(*route, where + ".route")) ban.route = route->string;
            if (const auto* m = b.find("way"); m && text(*m, where + ".way")) ban.way = m->string;
            if (const auto* m = member(b, "text", where); m && text(*m, where + ".text")) {
                ban.text = m->string;
                const auto letters = static_cast<std::size_t>(std::count_if(ban.text.begin(), ban.text.end(), [](const char c) { return (static_cast<unsigned char>(c) & 0xC0) != 0x80; }));
                if (letters > longest_text || std::any_of(ban.text.begin(), ban.text.end(), [](const char c) { return static_cast<unsigned char>(c) < 0x20; }))
                    wrong(*m, trf("%s: one line of %d letters at most is expected", (where + ".text").c_str(), static_cast<int>(longest_text)));
            }
            const auto* list = member(b, "if", where);
            const auto here = where + ".if";
            if (list && array(*list, here)) {
                if (list->items.empty() || list->items.size() > most_conditions) wrong(*list, trf("%s: from 1 to %d conditions are expected", here.c_str(), static_cast<int>(most_conditions)));
                for (const auto& one : list->items) {
                    if (!object(one, here)) continue;
                    AuthorEdits::When w;
                    const Value* of = nullptr;
                    std::size_t kinds = 0;
                    for (const auto& [key, what] : {std::pair{"section", What::occupied}, std::pair{"switch", What::position}, std::pair{"route", What::route_set}, std::pair{"stretch", What::direction}})
                        if (const auto* m = one.find(key)) of = m, w.what = what, ++kinds;
                    if (kinds != 1) {
                        wrong(one, trf("%s: one of these is expected: %s", here.c_str(), "section, switch, route, stretch"));
                        continue;
                    }
                    if (text(*of, here)) w.object = of->string;
                    if (w.what == What::occupied) only(one, here, {"section"});
                    else if (w.what == What::position) {
                        only(one, here, {"switch", "at"});
                        if (const auto* m = member(one, "at", here); m && word(*m, here + ".at", {"plus", "minus"})) w.minus = m->string == "minus";
                    } else if (w.what == What::route_set) {
                        only(one, here, {"route", "way"});
                        if (const auto* m = one.find("way"); m && text(*m, here + ".way")) w.way = m->string;
                    } else {
                        only(one, here, {"stretch", "toward"});
                        if (const auto* m = member(one, "toward", here); m && text(*m, here + ".toward")) w.toward = m->string;
                    }
                    ban.when.push_back(std::move(w));
                }
            }
            file.edits.bans.push_back(std::move(ban));
        }
    }
    void read(const Value& root) {
        if (!root.is_object()) {
            errors.push_back(tr("the file is not an object { … }"));
            return;
        }
        // Another program's file, or a newer one, is not told of its every line.
        const auto* format = root.find("format");
        const auto* version = root.find("version");
        if (!format || !format->is_string() || format->string != format_name) {
            wrong(format ? *format : root, trf("format: «%s» is expected", std::string(format_name).c_str()));
            return;
        }
        if (!version || !version->is_number() || version->number != format_number) {
            wrong(version ? *version : root, trf("version: this openRTS reads version %d", format_number));
            return;
        }
        only(root, tr("the file"), {"format", "version", "profile", "base", "zones", "coding", "stations", "signals", "routes", "stretches", "bans", "aspects", "hidden_doubts"});
        if (const auto* m = needed(root, "profile"); m && word(*m, "profile", {"cis"})) file.profile = m->string;
        if (const auto* m = root.find("base"); m && object(*m, "base")) {
            only(*m, "base", {"tdb", "world", "sigcfg"});
            file.base = {hash_of(*m, "tdb", "base"), hash_of(*m, "world", "base"), hash_of(*m, "sigcfg", "base")};
        }
        if (const auto* m = root.find("zones")) zones(*m);
        if (const auto* m = root.find("signals")) signals(*m);
        if (const auto* m = root.find("stretches")) stretches(*m);
        if (const auto* m = root.find("hidden_doubts")) file.edits.hidden_doubts = texts(*m, "hidden_doubts");
        if (const auto* m = root.find("coding")) coding(*m);
        if (const auto* m = root.find("stations")) stations(*m);
        if (const auto* m = root.find("routes")) routes(*m);
        if (const auto* m = root.find("bans")) bans(*m);
        if (const auto* m = root.find("aspects"); m && text(*m, "aspects")) file.aspects = m->string;
    }
};

std::string hash_line(const std::string& hex) { return "sha1:" + hex; }

} // namespace

std::optional<SignallingFile> parse_signalling_file(const std::string_view text, std::vector<std::string>& errors) {
    const auto before = errors.size();
    const auto parsed = core::json5::parse(text);
    if (!parsed.ok()) {
        errors.push_back(trf("line %d: %s", parsed.line, parsed.error.c_str()));
        return std::nullopt;
    }
    Reader reader{{}, errors};
    reader.read(*parsed.value);
    if (errors.size() != before) return std::nullopt;
    reader.file.hash = hash_text(text);
    return std::move(reader.file);
}

std::string SignalKey::text() const { return std::to_string(tile_x) + "," + std::to_string(tile_z) + "#" + std::to_string(uid); }

std::optional<SignalKey> parse_signal_key(const std::string_view text) {
    SignalKey key;
    const char* at = text.data();
    const char* const end = at + text.size();
    const auto number = [&](auto& into, const char after) {
        const auto r = std::from_chars(at, end, into);
        if (r.ec != std::errc{} || (after ? r.ptr == end || *r.ptr != after : r.ptr != end)) return false;
        at = r.ptr + 1;
        return true;
    };
    if (!number(key.tile_x, ',') || !number(key.tile_z, '#') || !number(key.uid, 0)) return std::nullopt;
    return key;
}

std::optional<SignalKind> main_function(const std::vector<SignalKind>& functions) {
    for (const auto kind : {SignalKind::entry, SignalKind::route, SignalKind::exit, SignalKind::block, SignalKind::shunt})
        if (std::find(functions.begin(), functions.end(), kind) != functions.end()) return kind;
    return std::nullopt;
}

const char* block_word(const BlockType type) {
    switch (type) {
    case BlockType::ab3: return "ab3";
    case BlockType::ab4: return "ab4";
    case BlockType::also: return "also";
    case BlockType::pab: return "pab";
    }
    return "ab3";
}

const char* function_word(const SignalKind kind) {
    switch (kind) {
    case SignalKind::entry: return "entry";
    case SignalKind::exit: return "exit";
    case SignalKind::route: return "route";
    case SignalKind::block: return "block";
    case SignalKind::shunt: return "shunting";
    }
    return "exit";
}

std::optional<std::string> write_author_edits(const std::string_view before, const AuthorEdits& edits) {
    std::string text(before);
    if (text.find_first_not_of(" \t\r\n") == std::string::npos)
        text = "// The map's signalling: what its author set by hand (docs/signalling-file.md). The map editor writes it.\n"
               "{\n  format: \"openrts.signalling\",\n  version: 1,\n  profile: \"cis\",\n}\n";
    std::vector<std::string> errors;
    const auto now = parse_signalling_file(text, errors);
    if (!now) return std::nullopt;
    using core::json5::Path;
    bool ok = true;
    const auto set = [&](const Path& path, const std::string_view name, const std::string& value) {
        if (!ok) return;
        auto next = core::json5::set_member(text, path, name, value);
        ok = next.has_value();
        if (next) text = std::move(*next);
    };
    const auto remove = [&](const Path& path, const std::string_view name) {
        if (!ok) return;
        auto next = core::json5::remove_member(text, path, name);
        ok = next.has_value();
        if (next) text = std::move(*next);
    };
    // An object by its way from the root with these of its members changed, the others left; those on the way are made as
    // they are needed and go when their last member does.
    using Values = std::vector<std::pair<std::string, std::optional<std::string>>>;
    const auto change = [&](const std::vector<std::string>& way, const Values& values) {
        enum class There { no, empty, yes };
        const auto at = [&](const std::size_t deep) {
            const auto root = core::json5::parse(text).value;
            const Value* v = root ? &*root : nullptr;
            for (std::size_t i = 0; i < deep; ++i) v = v ? v->find(way[i]) : nullptr;
            return !v ? There::no : v->members.empty() ? There::empty : There::yes;
        };
        const auto to = [&](const std::size_t deep) { return Path(way.begin(), way.begin() + static_cast<std::ptrdiff_t>(deep)); };
        const bool any = std::any_of(values.begin(), values.end(), [](const auto& v) { return v.second.has_value(); });
        for (std::size_t i = 0; any && i < way.size(); ++i)
            if (at(i + 1) == There::no) set(to(i), way[i], i == 0 ? "{\n  }" : "{ }");
        if (at(way.size()) == There::no) return;
        for (const auto& [name, value] : values)
            if (value) set(to(way.size()), name, *value);
            else remove(to(way.size()), name);
        for (std::size_t i = way.size(); i > 0; --i)
            if (at(i) == There::empty) remove(to(i - 1), way[i - 1]);
    };
    const auto edit = [](const std::string& value, const std::string& was) { return "{ set: " + value + ", was: " + was + " }"; };
    const auto flag = [](const bool on) { return std::string(on ? "true" : "false"); };
    const auto yes_or_no = [&](const std::optional<AuthorEdits::OneWay>& f) { return f ? std::optional(edit(flag(f->set), f->was ? flag(*f->was) : "null")) : std::nullopt; };
    const auto kinds = [](const std::vector<SignalKind>& list) {
        std::string out;
        for (const auto k : list) out += (out.empty() ? "" : ", ") + core::json5::quote(function_word(k));
        return "[" + out + "]";
    };
    const auto functions = [&](const AuthorEdits::Functions& f) {
        return "{ set: " + kinds(f.set) + ", was: " + (f.was.empty() ? std::string("null") : kinds(f.was)) + " }";
    };
    for (const auto& [key, was] : now->edits.signals)
        if (!edits.signals.contains(key)) change({"signals", key.text()}, {{"functions", std::nullopt}});
    for (const auto& [key, f] : edits.signals)
        if (const auto it = now->edits.signals.find(key); it == now->edits.signals.end() || !(it->second == f)) change({"signals", key.text()}, {{"functions", functions(f)}});
    const auto group = [&](const AuthorEdits::Group& g) {
        if (!g.on || g.tracks.empty()) return flag(g.on);
        std::string out;
        for (const auto& t : g.tracks) out += (out.empty() ? "" : ", ") + core::json5::quote(t);
        return "[" + out + "]";
    };
    for (const auto& [key, was] : now->edits.groups)
        if (!edits.groups.contains(key)) change({"signals", key.text()}, {{"group", std::nullopt}});
    for (const auto& [key, g] : edits.groups)
        if (const auto it = now->edits.groups.find(key); it == now->edits.groups.end() || !(it->second == g)) change({"signals", key.text()}, {{"group", group(g)}});
    const auto stretch = [&](const std::string& name, const AuthorEdits::Stretch& s) {
        const auto word = [](const BlockType t) { return core::json5::quote(block_word(t)); };
        change({"stretches", name}, {{"block", s.block ? std::optional(edit(word(s.block->set), s.block->was ? word(*s.block->was) : "null")) : std::nullopt}, {"one_way", yes_or_no(s.one_way)}});
    };
    for (const auto& [name, was] : now->edits.stretches)
        if (!edits.stretches.contains(name)) stretch(name, {});
    for (const auto& [name, s] : edits.stretches)
        if (const auto it = now->edits.stretches.find(name); it == now->edits.stretches.end() || !(it->second == s)) stretch(name, s);
    const auto quoted = [](const std::string& s) { return core::json5::quote(s); };
    const auto lies = [&](const bool minus) { return quoted(minus ? "minus" : "plus"); };
    const auto route = [&](const std::string& key, const AuthorEdits::Route& r) {
        const auto list = [&](const std::vector<AuthorEdits::FlankSwitch>& of) {
            std::string out;
            for (const auto& w : of) out += (out.empty() ? "" : ", ") + ("{ switch: " + quoted(w.sw) + ", at: " + lies(w.minus) + " }");
            return "[" + out + "]";
        };
        std::string flank;
        if (!r.add.empty()) flank += "add: " + list(r.add);
        if (!r.remove.empty()) flank += (flank.empty() ? "" : ", ") + ("remove: " + list(r.remove));
        change({"routes", key}, {{"way", r.way.empty() ? std::nullopt : std::optional(quoted(r.way))}, {"enabled", yes_or_no(r.enabled)},
                                 {"speed", r.speed ? std::optional(edit(std::to_string(r.speed->set), r.speed->was ? std::to_string(*r.speed->was) : "null")) : std::nullopt},
                                 {"flank", flank.empty() ? std::nullopt : std::optional("{ " + flank + " }")}});
    };
    for (const auto& [key, was] : now->edits.routes)
        if (!edits.routes.contains(key)) route(key, {});
    for (const auto& [key, r] : edits.routes)
        if (const auto it = now->edits.routes.find(key); it == now->edits.routes.end() || !(it->second == r)) route(key, r);
    const auto track = [&](const std::string& station, const std::string& number, const AuthorEdits::Track& t) {
        std::string words;
        for (const auto& [w, bit] : uses)
            if (t.use && (*t.use & bit) != 0) words += (words.empty() ? "" : ", ") + quoted(std::string(w));
        change({"stations", station, "tracks", number}, {{"coded", yes_or_no(t.coded)}, {"use", t.use ? std::optional(edit("[" + words + "]", "null")) : std::nullopt}});
    };
    const auto track_in = [](const AuthorEdits& of, const std::string& station, const std::string& number) {
        const auto s = of.tracks.find(station);
        if (s == of.tracks.end()) return AuthorEdits::Track{};
        const auto t = s->second.find(number);
        return t == s->second.end() ? AuthorEdits::Track{} : t->second;
    };
    std::set<std::pair<std::string, std::string>> tracks;
    for (const auto* of : {&now->edits, &edits})
        for (const auto& [station, list] : of->tracks)
            for (const auto& [number, t] : list) tracks.emplace(station, number);
    for (const auto& [station, number] : tracks)
        if (const auto want = track_in(edits, station, number); !(want == track_in(now->edits, station, number))) track(station, number, want);
    if (edits.bans != now->edits.bans) {
        using What = AuthorRules::When::What;
        std::string list;
        for (const auto& b : edits.bans) {
            std::string when;
            for (const auto& w : b.when) {
                const auto name = quoted(w.object);
                when += (when.empty() ? "{ " : ", { ") + (w.what == What::occupied ? "section: " + name : w.what == What::position ? "switch: " + name + ", at: " + lies(w.minus)
                                                          : w.what == What::route_set ? "route: " + name + (w.way.empty() ? std::string() : ", way: " + quoted(w.way)) : "stretch: " + name + ", toward: " + quoted(w.toward)) + " }";
            }
            list += "\n    { " + (b.route.empty() ? "signal: " + quoted(b.signal) : "route: " + quoted(b.route)) + (b.way.empty() ? std::string() : ", way: " + quoted(b.way)) + ", if: [" + when + "], text: " + quoted(b.text) + " },";
        }
        if (edits.bans.empty()) remove({}, "bans");
        else set({}, "bans", "[" + list + "\n  ]");
    }
    if (edits.hidden_doubts != now->edits.hidden_doubts) {
        if (edits.hidden_doubts.empty()) remove({}, "hidden_doubts");
        else {
            std::string list;
            for (const auto& one : edits.hidden_doubts) list += "\n    " + core::json5::quote(one) + ",";
            set({}, "hidden_doubts", "[" + list + "\n  ]");
        }
    }
    if (!ok) return std::nullopt;
    // What is written says what was asked, or nothing is written.
    const auto again = parse_signalling_file(text, errors);
    if (!again || !(again->edits == edits)) return std::nullopt;
    return text;
}

std::string signalling_file_path(const std::string_view route) { return std::string(route) + "/signalling.json5"; }

std::optional<SignallingFile> load_signalling_file(const core::Vfs& vfs, const core::VirtualPath& route, std::vector<std::string>& errors) {
    const auto path = core::VirtualPath::parse(signalling_file_path(route.str()));
    if (!path || !vfs.exists(*path)) return std::nullopt;
    std::string error;
    const auto text = vfs.read(*path, &error);
    if (!text) {
        errors.push_back(error);
        return std::nullopt;
    }
    auto file = parse_signalling_file(*text, errors);
    if (file && !file->aspects.empty()) {
        // Not the file's own fault to fail on: nothing is lit by it.
        const auto beside = route.resolve(file->aspects);
        const auto table = beside && vfs.exists(*beside) ? vfs.read(*beside) : std::nullopt;
        if (!table) file->notes.push_back(trf("aspects: there is no file %s", file->aspects.c_str()));
        else
            for (const auto& what : aspect_notes(*table)) file->notes.push_back(trf("aspects, %s: %s", file->aspects.c_str(), what.c_str()));
    }
    return file;
}

bool side_tracks_coded(const SignallingFile* file) {
    const bool own = CodingTable::built_in()->settings().side_tracks;
    return file ? file->coding.side_tracks.value_or(own) : own;
}

std::vector<std::string> aspect_notes(const std::string_view text) {
    std::vector<std::string> out;
    const auto table = AspectTable::read(text, out);
    if (!table) return out;
    const auto& own = *AspectTable::built_in();
    std::size_t all = 0, other = 0;
    every_situation([&](const Situation& s) {
        ++all;
        const auto a = own.indicate(s), b = table->indicate(s);
        other += a.aspect != b.aspect || a.code != b.code || a.reduced != b.reduced ? 1 : 0;
    });
    out.push_back(trf("the table is right; other lights than openRTS's in %d situations of %d. It is not used: every program of a network game has to have the same one", static_cast<int>(other),
                      static_cast<int>(all)));
    return out;
}

SignallingBase signalling_base(const core::Vfs& vfs, const core::VirtualPath& route) {
    const auto of = [&](const std::optional<core::VirtualPath>& path) {
        const auto bytes = path ? vfs.read(*path) : std::nullopt;
        return bytes ? hash_line(core::sha1_hex(*bytes)) : std::string();
    };
    SignallingBase base;
    auto tdb = route.resolve(std::string(route.filename()) + ".tdb");
    if (!tdb || !vfs.exists(*tdb))
        for (const auto& entry : vfs.list(route))
            if (!entry.directory && core::fold_case(entry.path.extension()) == ".tdb") {
                tdb = entry.path;
                break;
            }
    base.tdb = of(tdb);
    base.sigcfg = of(route.resolve(std::string_view("sigcfg.dat")));
    if (const auto world = route.resolve(std::string_view("WORLD"))) {
        std::map<std::string, std::string> files; // by the name in lower case
        for (const auto& entry : vfs.list(*world))
            if (!entry.directory)
                if (const auto bytes = vfs.read(entry.path)) files[core::fold_case(entry.path.filename())] = core::sha1_hex(*bytes);
        std::string list;
        for (const auto& [name, hash] : files) list += name + " " + hash + "\n";
        if (!files.empty()) base.world = hash_line(core::sha1_hex(list));
    }
    return base;
}

std::vector<std::string> base_differences(const SignallingBase& file, const SignallingBase& map) {
    std::vector<std::string> out;
    if (file == SignallingBase{}) return out; // the file does not say (the map's own, by its author)
    if (file.tdb != map.tdb) out.push_back(tr("the map's track database is not the one the file was made for"));
    if (file.world != map.world) out.push_back(tr("the map's WORLD folder is not the one the file was made for"));
    if (file.sigcfg != map.sigcfg) out.push_back(tr("the map's sigcfg.dat is not the one the file was made for"));
    return out;
}

std::vector<SignallingZone> resolve_zones(const SignallingFile& file, const Infrastructure& in, std::vector<std::string>& notes) {
    std::vector<SignallingZone> out;
    std::set<StationId> stations;
    std::set<std::pair<StretchId, std::uint8_t>> tracks;
    for (const auto& z : file.zones) {
        SignallingZone zone;
        zone.name = z.name;
        std::vector<std::string> wrong;
        for (const auto& name : z.stations) {
            if (const auto id = in.station(name); id == StationId::none) wrong.push_back(trf("there is no station «%s» on this map", name.c_str()));
            else if (!stations.contains(id)) zone.stations.push_back(id);
        }
        for (const auto& name : z.tracks) {
            const auto colon = name.rfind(':');
            const auto stretch_name = name.substr(0, colon), number = name.substr(colon + 1);
            auto id = in.stretch(stretch_name);
            // Either end first.
            if (const auto dash = stretch_name.find(track_dash); id == StretchId::none && dash != std::string::npos)
                id = in.stretch(stretch_name.substr(dash + track_dash.size()) + std::string(track_dash) + stretch_name.substr(0, dash));
            if (id == StretchId::none) {
                wrong.push_back(trf("there is no stretch «%s» on this map", stretch_name.c_str()));
                continue;
            }
            const auto& list = in.at(id).tracks;
            const auto at = std::find_if(list.begin(), list.end(), [&](const StretchTrack& t) { return t.name == number; });
            if (at == list.end()) {
                std::string there;
                for (const auto& t : list) there += (there.empty() ? "" : ", ") + t.name;
                wrong.push_back(trf("the stretch «%s» has no track «%s»; there are: %s", stretch_name.c_str(), number.c_str(), there.c_str()));
                continue;
            }
            const std::pair track{id, static_cast<std::uint8_t>(at - list.begin())};
            if (!tracks.contains(track)) zone.tracks.push_back(track);
        }
        if (!wrong.empty()) {
            for (const auto& what : wrong) notes.push_back(trf("zone «%s»: %s; the signals of this zone stay the map's", z.name.c_str(), what.c_str()));
            continue;
        }
        stations.insert(zone.stations.begin(), zone.stations.end());
        tracks.insert(zone.tracks.begin(), zone.tracks.end());
        for (std::size_t i = 0; i < in.signals.size(); ++i) {
            const auto& s = in.signals[i];
            const bool ours = s.kind != SignalKind::block && s.station != StationId::none
                                  ? std::find(zone.stations.begin(), zone.stations.end(), s.station) != zone.stations.end()
                                  : s.stretch != StretchId::none && std::find(zone.tracks.begin(), zone.tracks.end(), std::pair{s.stretch, s.stretch_track}) != zone.tracks.end();
            if (ours) zone.signals.push_back(static_cast<SignalId>(i));
        }
        out.push_back(std::move(zone));
    }
    return out;
}

CodingSettings coding_settings(const SignallingFile& file, const Infrastructure& in, CodingSettings settings, std::vector<std::string>& notes) {
    settings.side_tracks = file.coding.side_tracks.value_or(settings.side_tracks);
    settings.diverging = file.coding.diverging.value_or(settings.diverging);
    settings.invitation = file.coding.invitation.value_or(settings.invitation);
    settings.semi_automatic = file.coding.semi_automatic.value_or(settings.semi_automatic);
    if (std::none_of(file.edits.tracks.begin(), file.edits.tracks.end(), [](const auto& s) { return std::any_of(s.second.begin(), s.second.end(), [](const auto& t) { return t.second.coded.has_value(); }); })) return settings;
    const Coding own(in, *AspectTable::built_in());
    for (const auto& [name, tracks] : file.edits.tracks) {
        const auto id = in.station(name);
        if (id == StationId::none) {
            notes.push_back(trf("stations: there is no station «%s» on this map", name.c_str()));
            continue;
        }
        for (const auto& [number, track] : tracks) {
            if (!track.coded) continue;
            bool found = false;
            // A track of several sections (a signal divides it): every one of them.
            for (const auto s : in.at(id).sections)
                if (in.at(s).track == number) {
                    found = true;
                    if (!changed_under(track.coded, settings.side_tracks || own.main_track(s))) settings.tracks[s] = track.coded->set;
                }
            if (!found) notes.push_back(trf("stations: station «%s» has no track «%s»", name.c_str(), number.c_str()));
        }
    }
    return settings;
}

} // namespace openrts::signalling
