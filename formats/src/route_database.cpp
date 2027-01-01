// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/formats/route_database.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <initializer_list>
#include <optional>
#include <tuple>
#include <cstdlib>

#include <openrts/formats/track_database.hpp>

#include "rts_text.hpp"

namespace openrts::formats {
namespace {

using detail::rts_find;
using detail::rts_next;
using detail::rts_token;
using detail::TextRange;

[[nodiscard]] std::vector<std::string> tokens(std::string_view text, const TextRange range) {
    std::vector<std::string> result;
    for (auto position = range.begin; position < range.end; position = rts_next(text, position, range.end)) {
        auto token = rts_token(text, position, range.end);
        if (token.empty()) break;
        result.push_back(std::move(token));
    }
    return result;
}

} // namespace

RouteDatabase parse_route_database(const std::string_view bytes) {
    RouteDatabase database;
    std::string error;
    const auto original = detail::decode_text(bytes, error);
    if (!original) return {.error = error};
    // Keywords on a lower-cased copy; names from the original at the same
    // positions (lower-casing keeps the length).
    std::string lower = *original;
    for (auto& c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    const std::string_view t = lower;
    const std::string_view o = *original;
    const auto units = rts_find(t, "signalunits");
    if (!units) return database;
    auto within = *units;
    while (const auto block = rts_find(t, "signalunit", within)) {
        RouteSignalUnit unit;
        if (const auto position = rts_find(t, "position", *block)) {
            const auto v = tokens(t, *position);
            if (v.size() >= 5) {
                unit.position = {.tile_x = std::atoi(v[0].c_str()),
                                 .tile_z = std::atoi(v[1].c_str()),
                                 .x = std::atof(v[2].c_str()),
                                 .y = std::atof(v[3].c_str()),
                                 .z = std::atof(v[4].c_str())};
            }
        }
        if (const auto items = rts_find(t, "numsigitems", *block)) unit.items = static_cast<std::uint32_t>(std::atoi(rts_token(t, items->begin, items->end).c_str()));
        if (const auto name = rts_find(t, "name", *block)) unit.name = rts_token(o, name->begin, name->end);
        if (const auto flags = rts_find(t, "unitflags", *block)) unit.flags = static_cast<std::uint32_t>(std::strtoul(rts_token(t, flags->begin, flags->end).c_str(), nullptr, 16));
        if (const auto aspect = rts_find(t, "defaultaspect", *block)) unit.default_aspect = rts_token(o, aspect->begin, aspect->end);
        database.signal_units.push_back(std::move(unit));
        within.begin = block->end + 1;
        if (within.begin >= within.end) break;
    }
    // A position and the number after it: tile_x tile_z x y z value.
    const auto place = [&](const TextRange range) {
        RouteTrackPlace out;
        const auto v = tokens(t, range);
        if (v.size() >= 5) {
            out.position = {.tile_x = std::atoi(v[0].c_str()),
                            .tile_z = std::atoi(v[1].c_str()),
                            .x = std::atof(v[2].c_str()),
                            .y = std::atof(v[3].c_str()),
                            .z = std::atof(v[4].c_str())};
        }
        if (v.size() >= 6) out.value = static_cast<std::uint32_t>(std::strtoul(v[5].c_str(), nullptr, 10));
        return out;
    };
    const auto text_of = [&](const TextRange block, const std::string_view keyword) {
        const auto found = rts_find(t, keyword, block);
        return found ? rts_token(o, found->begin, found->end) : std::string();
    };
    const auto number_of = [&](const TextRange block, const std::string_view keyword, const int base) {
        const auto found = rts_find(t, keyword, block);
        return found ? static_cast<std::uint32_t>(std::strtoul(rts_token(t, found->begin, found->end).c_str(), nullptr, base)) : 0u;
    };
    const auto places_in = [&](const TextRange block, const std::string_view list) {
        std::vector<RouteTrackPlace> out;
        const auto found = rts_find(t, list, block);
        if (!found) return out;
        for (TextRange from = *found; const auto point = rts_find(t, "point", from);) {
            out.push_back(place(*point));
            from.begin = point->end + 1;
            if (from.begin >= from.end) break;
        }
        return out;
    };
    if (const auto points = rts_find(t, "routepoints")) {
        for (TextRange from = *points; const auto block = rts_find(t, "routepoint", from);) {
            RoutePoint point;
            point.name = text_of(*block, "name");
            point.type = number_of(*block, "pointtype", 10);
            point.flags = number_of(*block, "flags", 16);
            point.station = text_of(*block, "stationname");
            if (const auto p1 = rts_find(t, "point1", *block)) point.point1 = place(*p1);
            if (const auto p2 = rts_find(t, "point2", *block)) point.point2 = place(*p2);
            point.junctions = places_in(*block, "junctions");
            database.points.push_back(std::move(point));
            from.begin = block->end + 1;
            if (from.begin >= from.end) break;
        }
    }
    if (const auto routes = rts_find(t, "routetrainroutes")) {
        for (TextRange from = *routes; const auto block = rts_find(t, "trainroute", from);) {
            StationRoute route;
            route.id = number_of(*block, "id", 10);
            route.name = text_of(*block, "name");
            route.flags = number_of(*block, "flags", 16);
            route.station = text_of(*block, "stationname");
            route.start = text_of(*block, "start");
            route.end = text_of(*block, "end");
            database.routes.push_back(std::move(route));
            from.begin = block->end + 1;
            if (from.begin >= from.end) break;
        }
    }
    if (const auto paths = rts_find(t, "routetrainpaths")) {
        for (TextRange from = *paths; const auto block = rts_find(t, "trainpath", from);) {
            StationPath path;
            path.route = number_of(*block, "routeid", 10);
            path.name = text_of(*block, "name");
            path.priority = number_of(*block, "priority", 10);
            path.start = number_of(*block, "start", 16);
            path.junctions = places_in(*block, "points");
            database.paths.push_back(std::move(path));
            from.begin = block->end + 1;
            if (from.begin >= from.end) break;
        }
    }
    for (TextRange from{0, t.size()}; const auto type = rts_find(t, "signaltypeshownasnormal", from);) {
        if (auto name = rts_token(o, type->begin, type->end); !name.empty()) database.shown_as_normal.push_back(std::move(name));
        from.begin = type->end + 1;
        if (from.begin >= from.end) break;
    }
    return database;
}

namespace {

// The whole of the first `keyword ( ... )` from `from`: the keyword's first
// character to past its closing bracket (quotes respected).
[[nodiscard]] std::optional<TextRange> block_extent(const std::string_view t, const std::string_view keyword, const std::size_t from) {
    for (std::size_t i = from; i + keyword.size() < t.size(); ++i) {
        if (i > 0 && !detail::rts_space(t[i - 1])) continue;
        if (t.compare(i, keyword.size(), keyword) != 0) continue;
        auto j = i + keyword.size();
        while (j < t.size() && detail::rts_space(t[j])) ++j;
        if (j >= t.size() || t[j] != '(') continue;
        int depth = 0;
        bool quoted = false;
        for (++j; j < t.size(); ++j) {
            const char c = t[j];
            if (c == '"') quoted = !quoted;
            if (quoted) continue;
            if (c == '(') {
                ++depth;
            } else if (c == ')') {
                if (depth == 0) return TextRange{i, j + 1};
                --depth;
            }
        }
        return TextRange{i, t.size()};
    }
    return std::nullopt;
}

[[nodiscard]] std::string lowered(std::string text) {
    for (auto& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}

// UTF-8 to UTF-16LE with a BOM.
[[nodiscard]] std::string utf16_file(const std::string_view text) {
    std::string out("\xFF\xFE", 2);
    out.reserve(text.size() * 2 + 2);
    const auto put = [&](const std::uint32_t unit) {
        out.push_back(static_cast<char>(unit & 0xFF));
        out.push_back(static_cast<char>((unit >> 8) & 0xFF));
    };
    for (std::size_t i = 0; i < text.size();) {
        const auto c = static_cast<unsigned char>(text[i]);
        std::uint32_t code = c;
        std::size_t length = 1;
        if (c >= 0xF0) {
            code = c & 0x07u;
            length = 4;
        } else if (c >= 0xE0) {
            code = c & 0x0Fu;
            length = 3;
        } else if (c >= 0xC0) {
            code = c & 0x1Fu;
            length = 2;
        }
        if (i + length > text.size()) length = 1;
        for (std::size_t k = 1; k < length; ++k) code = (code << 6) | (static_cast<unsigned char>(text[i + k]) & 0x3Fu);
        i += length;
        if (code >= 0x10000) {
            code -= 0x10000;
            put(0xD800 + (code >> 10));
            put(0xDC00 + (code & 0x3FF));
        } else {
            put(code);
        }
    }
    return out;
}

[[nodiscard]] std::string aspect_text(const RouteSignalUnit& unit) { return unit.default_aspect.empty() ? std::string("STOP") : unit.default_aspect; }

[[nodiscard]] std::string position_text(const RoutePosition& p) {
    char line[192];
    std::snprintf(line, sizeof line, "%d %d %.4f %.4f %.4f", p.tile_x, p.tile_z, p.x, p.y, p.z);
    return line;
}

[[nodiscard]] std::string flags_text(const std::uint32_t flags) {
    char line[16];
    std::snprintf(line, sizeof line, "%08x", flags);
    return line;
}

// A SignalUnit as rts_server.exe writes it (0x448914).
[[nodiscard]] std::string unit_text(const RouteSignalUnit& unit) {
    std::string out = "\tSignalUnit ( \r\n\t\tPosition ( " + position_text(unit.position) + " )\r\n\t\tNumSigItems ( " + std::to_string(unit.items) + " )\r\n";
    if (!unit.name.empty()) out += "\t\tName ( \"" + unit.name + "\")\r\n";
    return out + "\t\tUnitFlags ( " + flags_text(unit.flags) + " )\r\n\t\tDefaultAspect ( " + aspect_text(unit) + " )\r\n\t)\r\n";
}

} // namespace

std::string signal_unit_name(const std::string_view text) {
    std::string out;
    for (const char c : text)
        if (static_cast<unsigned char>(c) >= 0x20 && c != '"' && c != 0x7F) out.push_back(c);
    const auto first = out.find_first_not_of(' ');
    if (first == std::string::npos) return {};
    return out.substr(first, out.find_last_not_of(' ') - first + 1);
}

std::string edit_signal_units(const std::string_view original, const std::span<const SignalUnitEdit> units, std::string& error) {
    // The file's characters (UTF-16's units, or bytes), so that what is not
    // touched goes back as it was; `t`, the same with a byte each for the
    // keywords (all of them ASCII).
    const bool wide = original.empty() || original.starts_with("\xFF\xFE");
    std::u16string text;
    if (original.empty()) {
        text = u"SIMISA@@@@@@@@@@JINX1R0t______\r\n\r\n";
    } else if (wide) {
        if (original.size() % 2 != 0) {
            error = "UTF-16LE file has an odd byte count.";
            return {};
        }
        for (std::size_t i = 2; i < original.size(); i += 2)
            text.push_back(static_cast<char16_t>(static_cast<unsigned char>(original[i]) | (static_cast<unsigned char>(original[i + 1]) << 8)));
    } else {
        for (const char c : original) text.push_back(static_cast<unsigned char>(c));
    }
    std::string t;
    t.reserve(text.size());
    for (const auto c : text) t.push_back(c < 0x80 ? static_cast<char>(std::tolower(static_cast<int>(c))) : '\x7F');
    const auto widened = [](const std::string& utf8) {
        const auto bytes = utf16_file(utf8);
        std::u16string out;
        for (std::size_t i = 2; i + 1 < bytes.size(); i += 2)
            out.push_back(static_cast<char16_t>(static_cast<unsigned char>(bytes[i]) | (static_cast<unsigned char>(bytes[i + 1]) << 8)));
        return out;
    };

    const auto old = parse_route_database(original);
    if (!old.ok()) {
        error = old.error;
        return {};
    }
    const auto whole = block_extent(t, "signalunits", 0);
    std::u16string before, after; // the units go between
    std::vector<std::u16string> kept;
    if (!whole) {
        if (units.empty()) return std::string(original);
        before = text;
        if (!before.empty() && before.back() != u'\n') before += u"\r\n";
        before += widened("SignalUnits ( " + std::to_string(units.size()) + " \r\n");
        after = u")";
    } else {
        // Each unit with its own line's start; what stands after one goes with it.
        const auto inner = *rts_find(t, "signalunits");
        std::vector<std::size_t> starts;
        std::size_t last_end = inner.begin;
        for (TextRange from = inner; const auto block = block_extent(std::string_view(t).substr(0, inner.end), "signalunit", from.begin);) {
            auto begin = block->begin;
            while (begin > last_end && (t[begin - 1] == ' ' || t[begin - 1] == '\t')) --begin;
            starts.push_back(begin);
            from.begin = last_end = block->end;
            if (from.begin >= inner.end) break;
        }
        if (starts.size() != old.signal_units.size()) {
            error = "SignalUnits not read whole";
            return {};
        }
        // The end: past the last unit's line, else the closing bracket's line.
        const auto close = whole->end > 0 && t[whole->end - 1] == ')' ? whole->end - 1 : whole->end;
        auto end = starts.empty() ? close : last_end;
        if (starts.empty()) {
            while (end > inner.begin && (t[end - 1] == ' ' || t[end - 1] == '\t')) --end;
        } else {
            while (end < close && (t[end] == ' ' || t[end] == '\t')) ++end;
            if (end < close && t[end] == '\r') ++end;
            if (end < close && t[end] == '\n') ++end;
        }
        for (std::size_t i = 0; i < starts.size(); ++i) kept.push_back(text.substr(starts[i], (i + 1 < starts.size() ? starts[i + 1] : end) - starts[i]));
        // Their count, where the file has one.
        const auto head_end = starts.empty() ? end : starts.front();
        auto number_end = inner.begin;
        while (number_end < head_end && std::isdigit(static_cast<unsigned char>(t[number_end]))) ++number_end;
        before = text.substr(0, inner.begin);
        if (number_end > inner.begin && units.size() != old.signal_units.size()) before += widened(std::to_string(units.size()));
        else before += text.substr(inner.begin, number_end - inner.begin);
        before += text.substr(number_end, head_end - number_end);
        if (!units.empty() && !before.empty() && before.back() != u'\n') before += u"\r\n";
        after = text.substr(end);
    }

    std::u16string out = before;
    // A new name in a file of bytes: its code page is not known.
    const auto fits = [&](const std::string& name) {
        if (wide || std::all_of(name.begin(), name.end(), [](const char c) { return static_cast<unsigned char>(c) < 0x80; })) return true;
        error = "the file is not UTF-16: a name does not fit its characters";
        return false;
    };
    for (const auto& edit : units) {
        if (edit.from < 0 || static_cast<std::size_t>(edit.from) >= kept.size()) {
            auto unit = edit.unit;
            unit.name = signal_unit_name(unit.name);
            if (!fits(unit.name)) return {};
            out += widened(unit_text(unit));
            continue;
        }
        const auto& was = old.signal_units[static_cast<std::size_t>(edit.from)];
        const auto& now = edit.unit;
        auto block = kept[static_cast<std::size_t>(edit.from)];
        // A value in its place: its block's content, else a line after `anchor`'s.
        const auto set = [&](const std::string_view keyword, const char* written, const std::string& value, const std::initializer_list<std::string_view> anchors) {
            std::string b;
            for (const auto c : block) b.push_back(c < 0x80 ? static_cast<char>(std::tolower(static_cast<int>(c))) : '\x7F');
            const auto unit = rts_find(b, "signalunit");
            if (!unit) return;
            if (const auto there = rts_find(b, keyword, *unit)) {
                block.replace(there->begin, there->end - there->begin, widened(value));
                return;
            }
            std::size_t at = unit->begin;
            bool found = false;
            for (const auto anchor : anchors)
                if (const auto a = found ? std::nullopt : rts_find(b, anchor, *unit)) {
                    at = b.find(')', a->end) + 1;
                    found = true;
                }
            const auto line = "\t\t" + std::string(written) + " ( " + value + (value.ends_with('"') ? ")" : " )");
            block.insert(at, widened(found ? "\r\n" + line : line + "\r\n"));
        };
        if (now.position.tile_x != was.position.tile_x || now.position.tile_z != was.position.tile_z || now.position.x != was.position.x
            || now.position.y != was.position.y || now.position.z != was.position.z)
            set("position", "Position", position_text(now.position), {});
        if (now.items != was.items) set("numsigitems", "NumSigItems", std::to_string(now.items), {"position"});
        if (now.name != was.name) {
            if (const auto name = signal_unit_name(now.name); !name.empty()) {
                if (!fits(name)) return {};
                set("name", "Name", "\"" + name + "\"", {"numsigitems", "position"});
            } else {
                // Its line out.
                std::string b;
                for (const auto c : block) b.push_back(c < 0x80 ? static_cast<char>(std::tolower(static_cast<int>(c))) : '\x7F');
                const auto unit = rts_find(b, "signalunit");
                if (const auto there = unit ? rts_find(b, "name", *unit) : std::nullopt) {
                    auto begin = b.rfind("name", there->begin);
                    while (begin > 0 && (b[begin - 1] == ' ' || b[begin - 1] == '\t')) --begin;
                    if (begin > 0 && b[begin - 1] == '\n') --begin;
                    if (begin > 0 && b[begin - 1] == '\r') --begin;
                    block.erase(begin, b.find(')', there->end) + 1 - begin);
                }
            }
        }
        if (now.flags != was.flags) set("unitflags", "UnitFlags", flags_text(now.flags), {"name", "numsigitems", "position"});
        if (now.default_aspect != was.default_aspect) set("defaultaspect", "DefaultAspect", aspect_text(now), {"unitflags", "name", "numsigitems", "position"});
        if (block.empty() || block.back() != u'\n') block += u"\r\n";
        out += block;
    }
    out += after;
    if (out == text && !original.empty()) return std::string(original);

    std::string bytes = wide ? std::string("\xFF\xFE", 2) : std::string();
    bytes.reserve(out.size() * 2 + 2);
    for (const auto c : out) {
        bytes.push_back(static_cast<char>(c & 0xFF));
        if (wide) bytes.push_back(static_cast<char>((c >> 8) & 0xFF));
    }
    return bytes;
}

std::string write_route_database(const std::string_view original, const RouteDatabase& database, std::string& error) {
    std::string text;
    if (!original.empty()) {
        auto decoded = detail::decode_text(original, error);
        if (!decoded) return {};
        text = std::move(*decoded);
    } else {
        text = "SIMISA@@@@@@@@@@JINX1R0t______\r\n\r\n";
    }
    // The old type lines out, each with its line.
    for (;;) {
        const auto block = block_extent(lowered(text), "signaltypeshownasnormal", 0);
        if (!block) break;
        auto begin = block->begin;
        while (begin > 0 && (text[begin - 1] == ' ' || text[begin - 1] == '\t')) --begin;
        auto end = block->end;
        while (end < text.size() && (text[end] == ' ' || text[end] == '\t')) ++end;
        if (end < text.size() && text[end] == '\r') ++end;
        if (end < text.size() && text[end] == '\n') ++end;
        text.erase(begin, end - begin);
    }
    // The units where the old ones were, else at the end.
    std::string units;
    char line[256];
    std::snprintf(line, sizeof line, "SignalUnits ( %zu \r\n", database.signal_units.size());
    units += line;
    for (const auto& unit : database.signal_units) units += unit_text(unit);
    units += ")";
    if (const auto old = block_extent(lowered(text), "signalunits", 0)) {
        text.replace(old->begin, old->end - old->begin, units);
    } else {
        if (!text.empty() && text.back() != '\n') text += "\r\n";
        text += units;
    }
    // The types after the header line (and the blank lines after it).
    std::string types;
    for (const auto& name : database.shown_as_normal) types += "SignalTypeShownAsNormal ( \"" + name + "\" )\r\n";
    if (!types.empty()) {
        std::size_t at = text.find('\n');
        at = at == std::string::npos ? text.size() : at + 1;
        while (at < text.size() && (text[at] == '\r' || text[at] == '\n')) ++at;
        text.insert(at, types);
    }
    return utf16_file(text);
}

std::vector<std::int32_t> rts_signal_units(const TrackDatabase& tdb, const RouteDatabase& database) {
    std::vector<std::int32_t> units(tdb.items.size(), -1);
    for (std::size_t u = 0; u < database.signal_units.size(); ++u) {
        const auto& unit = database.signal_units[u];
        for (std::size_t k = 0; k < tdb.items.size(); ++k) {
            const auto& item = tdb.items[k];
            if (item.kind != TrackItemKind::signal || units[k] >= 0 || !item.has_position) continue;
            if (item.tile_x != unit.position.tile_x || item.tile_z != unit.position.tile_z) continue;
            if (std::abs(item.x - unit.position.x) <= 0.2 && std::abs(item.y - unit.position.y) <= 0.2
                && std::abs(item.z - unit.position.z) <= 0.2)
                units[k] = static_cast<std::int32_t>(u);
        }
    }
    return units;
}

std::map<std::uint32_t, std::size_t> match_signal_units(const TrackDatabase& tdb, const RouteDatabase& database, const double reach) {
    std::map<std::uint32_t, std::size_t> matched;
    std::vector<std::uint32_t> signals;
    for (std::uint32_t k = 0; k < tdb.items.size(); ++k) {
        if (tdb.items[k].kind == TrackItemKind::signal && tdb.items[k].has_position) signals.push_back(k);
    }
    const auto distance = [&](const TrackItem& item, const RouteSignalUnit& unit) {
        const double dx = (item.tile_x - unit.position.tile_x) * 2048.0 + item.x - unit.position.x;
        const double dz = (item.tile_z - unit.position.tile_z) * 2048.0 + item.z - unit.position.z;
        const double dy = item.y - unit.position.y;
        return std::sqrt(dx * dx + dy * dy + dz * dz);
    };
    std::vector<char> unit_done(database.signal_units.size(), 0);
    // As RTS: the same place.
    for (std::size_t u = 0; u < database.signal_units.size(); ++u) {
        const auto& unit = database.signal_units[u];
        if (unit.name.empty()) continue;
        for (const auto k : signals) {
            const auto& item = tdb.items[k];
            if (item.tile_x != unit.position.tile_x || item.tile_z != unit.position.tile_z || matched.contains(k)) continue;
            if (std::abs(item.x - unit.position.x) <= 0.2 && std::abs(item.y - unit.position.y) <= 0.2
                && std::abs(item.z - unit.position.z) <= 0.2) {
                matched[k] = u;
                unit_done[u] = 1;
                break;
            }
        }
    }
    // The rest: nearest pairs first, each item and unit once.
    std::vector<std::tuple<double, std::uint32_t, std::size_t>> candidates;
    for (std::size_t u = 0; u < database.signal_units.size(); ++u) {
        const auto& unit = database.signal_units[u];
        if (unit.name.empty() || unit_done[u]) continue;
        for (const auto k : signals) {
            if (matched.contains(k)) continue;
            const double d = distance(tdb.items[k], unit);
            if (d <= reach) candidates.emplace_back(d, k, u);
        }
    }
    std::sort(candidates.begin(), candidates.end());
    for (const auto& [d, k, u] : candidates) {
        if (unit_done[u] || matched.contains(k)) continue;
        matched[k] = u;
        unit_done[u] = 1;
    }
    return matched;
}

std::optional<core::VirtualPath> route_database_file(const core::Vfs& vfs, const core::VirtualPath& route) {
    std::optional<core::VirtualPath> file;
    const auto definition = load_route_definition(vfs, route);
    if (definition.ok() && !definition.route_id.empty()) {
        if (const auto candidate = route.resolve(definition.route_id + ".rtsdb"); candidate && vfs.exists(*candidate)) file = candidate;
    }
    if (!file) {
        for (const auto& entry : vfs.list(route)) {
            if (entry.directory) continue;
            std::string name(entry.path.filename());
            for (auto& c : name) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            if (name.size() > 6 && name.ends_with(".rtsdb")) {
                file = entry.path;
                break;
            }
        }
    }
    return file;
}

RouteDatabase load_route_database(const core::Vfs& vfs, const core::VirtualPath& route) {
    const auto file = route_database_file(vfs, route);
    if (!file) return {};
    std::string error;
    const auto bytes = vfs.read(*file, &error);
    if (!bytes) return {.error = error};
    return parse_route_database(*bytes);
}

} // namespace openrts::formats
