// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/formats/zds_route.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <optional>
#include <sstream>
#include <string_view>
#include <tuple>
#include <utility>

#include "cp1251.hpp"

namespace openrts::formats {
namespace {

[[nodiscard]] std::optional<std::string> read_text(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return std::nullopt;
    std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (bytes.size() >= 3 && static_cast<unsigned char>(bytes[0]) == 0xEF && static_cast<unsigned char>(bytes[1]) == 0xBB &&
        static_cast<unsigned char>(bytes[2]) == 0xBF) {
        bytes.erase(0, 3);
    }
    return zds_text(bytes);
}

[[nodiscard]] std::vector<std::string> lines_of(const std::string& text) {
    std::vector<std::string> out;
    std::string line;
    std::istringstream in(text);
    while (std::getline(in, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
        out.push_back(std::move(line));
    }
    return out;
}

// A file's name, UTF-8 (path::string() throws on a name the code page lacks).
[[nodiscard]] std::string file_name(const std::filesystem::path& path) {
    const auto text = path.filename().u8string();
    return {text.begin(), text.end()};
}

// Tokens split at tabs and spaces (the .dat files' columns).
[[nodiscard]] std::vector<std::string> columns(const std::string& line) {
    std::vector<std::string> out;
    std::string token;
    for (const char c : line) {
        if (c == '\t' || c == ' ' || c == ';') {
            if (!token.empty()) out.push_back(std::move(token));
            token.clear();
        } else {
            token.push_back(c);
        }
    }
    if (!token.empty()) out.push_back(std::move(token));
    return out;
}

// A line of tab-separated fields where an empty one counts (svetofor*.dat:
// "560<TAB>ab_entr<TAB>Ч<TAB><TAB>signal_enterN", no flag, a model; ZDS's
// docs, routes/signals); each field trimmed. A line without a tab: as
// columns() (spaces).
[[nodiscard]] std::vector<std::string> tab_columns(const std::string& line) {
    if (line.find('\t') == std::string::npos) return columns(line);
    std::vector<std::string> out;
    std::size_t at = 0;
    while (true) {
        const auto tab = line.find('\t', at);
        auto field = line.substr(at, tab == std::string::npos ? std::string::npos : tab - at);
        const auto a = field.find_first_not_of(" ;");
        const auto b = field.find_last_not_of(" ;");
        out.push_back(a == std::string::npos ? std::string{} : field.substr(a, b - a + 1));
        if (tab == std::string::npos) break;
        at = tab + 1;
    }
    while (!out.empty() && out.back().empty()) out.pop_back();
    return out;
}

[[nodiscard]] std::optional<long long> integer(const std::string& token) {
    if (token.empty()) return std::nullopt;
    char* end = nullptr;
    const long long value = std::strtoll(token.c_str(), &end, 10);
    if (end == token.c_str() || *end != '\0') return std::nullopt;
    return value;
}

[[nodiscard]] std::optional<double> number(const std::string& token) {
    if (token.empty()) return std::nullopt;
    char* end = nullptr;
    const double value = std::strtod(token.c_str(), &end);
    if (end == token.c_str() || *end != '\0') return std::nullopt;
    return value;
}

// route1.trk / route2.trk: "x1,y1,z1,x2,y2,z2,prev,next,command,voltage,ordinate;".
void read_track(const std::filesystem::path& path, std::vector<ZdsTrackElement>& out, ZdsRoute& route) {
    const auto text = read_text(path);
    if (!text) {
        route.error = "no " + path.filename().string();
        return;
    }
    std::size_t number_of_line = 0;
    for (auto line : lines_of(*text)) {
        ++number_of_line;
        while (!line.empty() && (line.back() == ';' || line.back() == ' ' || line.back() == '\t')) line.pop_back();
        if (line.empty()) continue;
        std::vector<std::string> fields;
        std::string field;
        for (const char c : line) {
            if (c == ',') {
                fields.push_back(field);
                field.clear();
            } else if (c != ' ' && c != '\t') {
                field.push_back(c);
            }
        }
        fields.push_back(field);
        if (fields.size() < 11) {
            route.warnings.push_back(path.filename().string() + ":" + std::to_string(number_of_line) + ": " +
                                     std::to_string(fields.size()) + " fields, 11 wanted");
            continue;
        }
        ZdsTrackElement e;
        double* targets[] = {&e.begin.x, &e.begin.y, &e.begin.z, &e.end.x, &e.end.y, &e.end.z};
        bool good = true;
        for (std::size_t k = 0; k < 6; ++k) {
            const auto v = number(fields[k]);
            if (!v) good = false;
            else *targets[k] = *v;
        }
        const auto previous = integer(fields[6]);
        const auto next = integer(fields[7]);
        const auto voltage = integer(fields[9]);
        const auto ordinate = number(fields[10]);
        if (!good || !previous || !next) {
            route.warnings.push_back(path.filename().string() + ":" + std::to_string(number_of_line) + ": not a track element");
            continue;
        }
        e.previous = static_cast<std::int32_t>(*previous);
        e.next = static_cast<std::int32_t>(*next);
        e.command = fields[8];
        e.voltage = voltage ? static_cast<std::int32_t>(*voltage) : 0;
        // Some routes give the picket negative (RRS's converter takes it
        // as positive too).
        e.ordinate = ordinate ? static_cast<std::int64_t>(std::llround(std::abs(*ordinate))) : 0;
        out.push_back(std::move(e));
    }
    if (out.empty() && route.error.empty()) route.error = path.filename().string() + ": no track elements";
}

void read_branches(const std::filesystem::path& path, const std::size_t elements, std::vector<ZdsBranch>& out, ZdsRoute& route) {
    const auto text = read_text(path);
    if (!text) return; // a route without side tracks
    ZdsBranch branch;
    std::string comment;
    std::size_t number_of_line = 0;
    for (const auto& line : lines_of(*text)) {
        ++number_of_line;
        if (line.empty()) continue;
        if (line.front() == ';') {
            comment = line.substr(1);
            while (!comment.empty() && (comment.front() == ' ' || comment.front() == '\t')) comment.erase(0, 1);
            continue;
        }
        const auto tokens = columns(line);
        if (tokens.size() < 2) continue;
        if (tokens[0] == "sh_sig") {
            // A shunting signal of the side track just given (or the one
            // being given).
            const auto element = tokens.size() > 1 ? integer(tokens[1]) : std::nullopt;
            const auto offset = tokens.size() > 2 ? number(tokens[2]) : std::nullopt;
            ZdsBranch* owner = !branch.points.empty() ? &branch : !out.empty() ? &out.back() : nullptr;
            if (!element || *element < 1 || static_cast<std::size_t>(*element) > elements || !owner) {
                route.warnings.push_back(path.filename().string() + ":" + std::to_string(number_of_line) + ": skipped (" + line + ")");
                continue;
            }
            owner->shunting.push_back({.element = static_cast<std::int32_t>(*element - 1),
                                       .offset = offset.value_or(0.0),
                                       .liter = tokens.size() > 3 ? tokens[3] : std::string()});
            continue;
        }
        const auto element = integer(tokens[0]);
        const auto offset = number(tokens[1]);
        if (!element || !offset || *element < 1 || static_cast<std::size_t>(*element) > elements || std::abs(*offset) > 100.0) {
            route.warnings.push_back(path.filename().string() + ":" + std::to_string(number_of_line) + ": skipped (" + line + ")");
            continue;
        }
        ZdsBranchPoint point{.element = static_cast<std::int32_t>(*element - 1), .offset = std::abs(*offset) < 0.01 ? 0.0 : *offset};
        if (tokens.size() > 2) point.signal = tokens[2];
        if (tokens.size() > 3) point.special = tokens[3];
        if (branch.points.empty()) branch.comment = comment;
        // The same element again after a point off the main: it replaces
        // that point (RRS's converter reads it so).
        if (!branch.points.empty() && branch.points.back().element == point.element && branch.points.back().offset != 0.0) {
            branch.points.back().offset = point.offset;
            if (!point.signal.empty()) {
                branch.points.back().signal = point.signal;
                branch.points.back().special = point.special;
            }
        } else {
            branch.points.push_back(std::move(point));
        }
        if (branch.points.back().offset == 0.0) {
            if (branch.points.size() >= 2) {
                out.push_back(std::move(branch));
            } else {
                route.warnings.push_back(path.filename().string() + ":" + std::to_string(number_of_line) + ": a side track that ends where it starts");
            }
            branch = {};
            comment.clear();
        }
    }
    if (!branch.points.empty()) {
        route.warnings.push_back(path.filename().string() + ": the last side track does not come back to the main track (taken as it is)");
        out.push_back(std::move(branch));
    }
}

void read_signals(const std::filesystem::path& path, const std::size_t elements, std::vector<ZdsSignal>& out, ZdsRoute& route) {
    const auto text = read_text(path);
    if (!text) return;
    std::size_t number_of_line = 0;
    for (const auto& line : lines_of(*text)) {
        ++number_of_line;
        if (line.empty() || line.front() == ';') continue;
        const auto tokens = tab_columns(line);
        if (tokens.size() < 2) continue;
        const auto element = integer(tokens[0]);
        if (!element || *element < 1 || static_cast<std::size_t>(*element) > elements) {
            route.warnings.push_back(path.filename().string() + ":" + std::to_string(number_of_line) + ": skipped (" + line + ")");
            continue;
        }
        ZdsSignal s{.element = static_cast<std::int32_t>(*element - 1), .type = tokens[1]};
        // ab_enter / ab_route: the same as ab_entr / ab_rout.
        if (s.type.size() >= 5 && s.type.ends_with("enter")) s.type.erase(s.type.size() - 2, 1);
        if (s.type.size() >= 5 && s.type.ends_with("route")) s.type.pop_back();
        if (tokens.size() > 2) s.liter = tokens[2];
        if (tokens.size() > 3) s.flag = tokens[3];
        if (tokens.size() > 4) s.model = tokens[4];
        out.push_back(std::move(s));
    }
}

void read_speeds(const std::filesystem::path& path, const std::size_t elements, std::vector<ZdsSpeed>& out, ZdsRoute& route) {
    const auto text = read_text(path);
    if (!text) return;
    std::size_t number_of_line = 0;
    for (const auto& line : lines_of(*text)) {
        ++number_of_line;
        if (line.empty() || line.front() == ';') continue;
        const auto tokens = columns(line);
        if (tokens.size() < 3) continue;
        const auto from = integer(tokens[0]);
        const auto to = integer(tokens[1]);
        const auto kmh = number(tokens[2]);
        if (!from || !to || !kmh || *from < 1 || *to < 1 || elements == 0) {
            route.warnings.push_back(path.filename().string() + ":" + std::to_string(number_of_line) + ": skipped (" + line + ")");
            continue;
        }
        // An end past the route (a range written for a longer version of it)
        // cut to the route.
        const auto cut = [&](const long long v) { return static_cast<std::int32_t>((std::min)(static_cast<std::size_t>(v), elements) - 1); };
        std::string note;
        for (std::size_t k = 3; k < tokens.size(); ++k) note += (k > 3 ? " " : "") + tokens[k];
        out.push_back({.from = cut(*from), .to = cut(*to), .kmh = *kmh, .note = std::move(note)});
    }
}

// The station list: the language's, else the plain one, else any. With
// `emu`, the electric trains' list (start_kilometers_EMU_<language>.dat),
// which has the stopping points as well.
[[nodiscard]] std::optional<std::filesystem::path> stations_file(const std::filesystem::path& folder, const std::string_view language,
                                                                 const bool emu = false) {
    std::error_code ec;
    const std::string base = emu ? "start_kilometers_EMU" : "start_kilometers";
    const auto named = folder / (base + "_" + std::string(language) + ".dat");
    if (std::filesystem::exists(named, ec)) return named;
    const auto plain = folder / (base + ".dat");
    if (std::filesystem::exists(plain, ec)) return plain;
    std::optional<std::filesystem::path> any;
    for (const auto& entry : std::filesystem::directory_iterator(folder, ec)) {
        const auto name = file_name(entry.path());
        const bool is_emu = name.find("_EMU") != std::string::npos;
        if (name.starts_with(base + "_") && name.ends_with(".dat") && is_emu == emu) {
            if (!any || name < any->filename().string()) any = entry.path();
        }
    }
    return any;
}

void read_stations(const std::filesystem::path& path, const ZdsRoute& route, std::vector<ZdsStation>& out, std::vector<std::string>& warnings) {
    const auto text = read_text(path);
    if (!text) return;
    std::size_t number_of_line = 0;
    for (const auto& line : lines_of(*text)) {
        ++number_of_line;
        if (line.empty() || line.front() == ';') continue;
        auto tokens = columns(line);
        if (tokens.size() < 3) continue;
        // The name may have spaces: the last two columns are the elements.
        const auto backward = integer(tokens.back());
        const auto forward = integer(tokens[tokens.size() - 2]);
        if (!forward || !backward) {
            warnings.push_back(path.filename().string() + ":" + std::to_string(number_of_line) + ": skipped (" + line + ")");
            continue;
        }
        std::string name;
        for (std::size_t k = 0; k + 2 < tokens.size(); ++k) name += (k ? " " : "") + tokens[k];
        const auto clamp = [](const long long v, const std::size_t n) {
            return static_cast<std::int32_t>(n == 0 ? 0 : (std::max)(0LL, (std::min)(v - 1, static_cast<long long>(n) - 1)));
        };
        out.push_back({.name = std::move(name), .forward = clamp(*forward, route.tracks[0].size()), .backward = clamp(*backward, route.tracks[1].size())});
    }
}

// --- the stopping points of the scenarios' timetables -------------------------

[[nodiscard]] std::string ascii_lower(std::string text) {
    for (auto& c : text)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return text;
}

[[nodiscard]] std::u32string code_points(const std::string_view text) {
    std::u32string out;
    for (std::size_t i = 0; i < text.size();) {
        const auto c = static_cast<unsigned char>(text[i]);
        char32_t code = c;
        std::size_t extra = 0;
        if (c >= 0xF0) {
            code = c & 0x07u;
            extra = 3;
        } else if (c >= 0xE0) {
            code = c & 0x0Fu;
            extra = 2;
        } else if (c >= 0xC0) {
            code = c & 0x1Fu;
            extra = 1;
        }
        for (std::size_t k = 1; k <= extra && i + k < text.size(); ++k) code = (code << 6) | (static_cast<unsigned char>(text[i + k]) & 0x3Fu);
        i += 1 + extra;
        out.push_back(code);
    }
    return out;
}

[[nodiscard]] char32_t lower_letter(const char32_t c) {
    if (c >= U'A' && c <= U'Z') return c + 32;
    if (c >= 0x0410 && c <= 0x042F) return c + 0x20; // А..Я
    if (c >= 0x0400 && c <= 0x040F) return c + 0x50; // Ё, Є, І, Ї ...
    if (c == 0x0490) return 0x0491;                  // Ґ
    return c;
}

// A stopping point's prefix in a timetable (з.п.Черкес, оп_Сальницкий).
[[nodiscard]] std::u32string without_stop_prefix(std::u32string name) {
    for (const std::u32string_view prefix : {U"з.п.", U"о.п.", U"ост.п.", U"оп ", U"зп ", U"о.п ", U"з.п "}) {
        if (name.starts_with(prefix)) return name.substr(prefix.size());
    }
    return name;
}

// A name's consonants and digits, one case, a letter repeated once: the
// spellings of one place alike ("Вили" and "Вылы", "Сестриновка" and
// "Сестреновка", "з.п.Черкес" and "Черкес").
[[nodiscard]] std::u32string skeleton(const std::string_view name) {
    static constexpr std::u32string_view vowels = U"aeiouyаеёиіїйоуыэюяєьъ";
    std::u32string lowered;
    for (const auto c : code_points(name)) lowered.push_back(c == U'_' ? U' ' : lower_letter(c));
    std::u32string out;
    for (const auto c : without_stop_prefix(lowered)) {
        const bool letter = (c >= U'a' && c <= U'z') || (c >= 0x0430 && c <= 0x045F) || c == 0x0491;
        const bool digit = c >= U'0' && c <= U'9';
        if (!(letter || digit) || vowels.find(c) != std::u32string_view::npos) continue;
        if (out.empty() || out.back() != c) out.push_back(c);
    }
    return out;
}

// One place's names: their skeletons begin alike (four letters, three of a short one).
[[nodiscard]] bool same_place(const std::u32string& a, const std::u32string& b) {
    if (a.size() < 3 || b.size() < 3) return false;
    const auto n = (std::min)({std::size_t{4}, a.size(), b.size()});
    return a.compare(0, n, b, 0, n) == 0;
}

// A name with a stopping point's prefix (о.п. Береговая).
[[nodiscard]] bool stop_prefixed(const std::string_view name) {
    std::u32string lowered;
    for (const auto c : code_points(name)) lowered.push_back(c == U'_' ? U' ' : lower_letter(c));
    return without_stop_prefix(lowered) != lowered;
}

// A block post (бл.п., Б.П.200 км): trains stop there by a signal, no platform.
[[nodiscard]] bool block_post(const std::string_view name) {
    std::u32string lowered;
    for (const auto c : code_points(name)) lowered.push_back(lower_letter(c));
    for (const std::u32string_view prefix : {U"бл.п", U"бл. п", U"б.п", U"б. п", U"блокпост", U"блок-пост", U"блок пост", U"пост "})
        if (lowered.starts_with(prefix)) return true;
    return false;
}

[[nodiscard]] bool has_cyrillic(const std::string_view name) {
    const auto points = code_points(name);
    return std::any_of(points.begin(), points.end(), [](const char32_t c) { return c >= 0x0400 && c <= 0x04FF; });
}

// The scenarios: scenaries/<language>/*.sc1 and *.sc2, else of Russian,
// Ukrainian, English, the first folder, else the scenaries folder's own.
[[nodiscard]] std::vector<std::filesystem::path> scenario_files(const std::filesystem::path& folder, const std::string_view language) {
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::path root;
    for (const auto& entry : fs::directory_iterator(folder, ec))
        if (entry.is_directory(ec) && ascii_lower(file_name(entry.path())) == "scenaries") root = entry.path();
    if (root.empty()) return {};
    std::vector<fs::path> folders;
    for (const auto& entry : fs::directory_iterator(root, ec))
        if (entry.is_directory(ec)) folders.push_back(entry.path());
    std::sort(folders.begin(), folders.end());
    fs::path chosen;
    for (const auto& wanted : {std::string(language), std::string("Russian"), std::string("Ukrainian"), std::string("English")}) {
        for (const auto& f : folders)
            if (chosen.empty() && ascii_lower(file_name(f)) == ascii_lower(wanted)) chosen = f;
    }
    if (chosen.empty() && !folders.empty()) chosen = folders.front();
    std::vector<fs::path> out;
    for (const auto& dir : {chosen, root}) {
        if (dir.empty() || !out.empty()) continue;
        for (const auto& entry : fs::directory_iterator(dir, ec)) {
            const auto name = ascii_lower(file_name(entry.path()));
            if (entry.is_regular_file(ec) && (name.ends_with(".sc1") || name.ends_with(".sc2"))) out.push_back(entry.path());
        }
    }
    std::sort(out.begin(), out.end());
    return out;
}

// The element of track `to` nearest element `e` of track `from` (by place).
[[nodiscard]] std::int32_t nearest_element(const ZdsRoute& route, const std::size_t from, const std::int32_t e, const std::size_t to) {
    const auto& a = route.tracks[from];
    const auto& b = route.tracks[to];
    if (a.empty() || b.empty()) return 0;
    const auto& p = a[static_cast<std::size_t>(std::clamp<std::int32_t>(e, 0, static_cast<std::int32_t>(a.size()) - 1))].begin;
    const auto distance = [&](const std::size_t k) { return (b[k].begin.x - p.x) * (b[k].begin.x - p.x) + (b[k].begin.y - p.y) * (b[k].begin.y - p.y); };
    const auto search = [&](const std::size_t first, const std::size_t last) {
        std::size_t best = first;
        for (auto k = first; k <= last; ++k)
            if (distance(k) < distance(best)) best = k;
        return best;
    };
    // The numbers run side by side: near the same number first.
    constexpr std::size_t window = 400;
    const auto centre = static_cast<std::size_t>((std::max)(e, 0));
    auto best = search(centre > window ? centre - window : 0, (std::min)(b.size() - 1, centre + window));
    if (distance(best) > 300.0 * 300.0) best = search(0, b.size() - 1);
    return static_cast<std::int32_t>(best);
}

// Where the scenarios' trains stop and no list has a station or stopping
// point: their timetables' lines ("element<TAB>name<TAB>arrival<TAB>departure",
// .sc1 in track 1's numbering, .sc2 in track 2's), apart from those within
// 8 elements of a listed one (40 by a like name), passing ones (one time
// twice) and block posts. The scenarios' points of a place come together
// (within 6 elements, 25 by a like name; a scenario's own two points never),
// the most scenarios' first, at their middle element, by their most usual
// name (a Cyrillic one first, then one without о.п.); a track 1 point and a track 2 point of a
// place make one, a point of one track only takes the other's nearest
// element.
[[nodiscard]] std::vector<ZdsStation> timetable_stops(const std::filesystem::path& folder, const std::string_view language, const ZdsRoute& route) {
    struct Entry {
        std::size_t track{};
        std::int32_t element{};
        std::string name;
        std::u32string skeleton;
    };
    const auto files = scenario_files(folder, language);
    std::vector<std::vector<Entry>> scenarios(files.size());
    std::vector<std::u32string> listed;
    for (const auto& s : route.stations) listed.push_back(skeleton(s.name));
    for (std::size_t k = 0; k < files.size(); ++k) {
        const auto text = read_text(files[k]);
        if (!text) continue;
        const std::size_t t = ascii_lower(file_name(files[k])).ends_with(".sc1") ? 0 : 1;
        bool timetable = false;
        for (auto line : lines_of(*text)) {
            while (!line.empty() && (line.back() == ' ' || line.back() == '\t')) line.pop_back();
            if (!line.empty() && line.front() == '[') {
                timetable = ascii_lower(line) == "[timetable]";
                continue;
            }
            if (!timetable || line.empty() || line.front() == ';') continue;
            const auto fields = tab_columns(line);
            if (fields.size() < 3) continue;
            const auto element = integer(fields[0]);
            if (!element || *element < 1 || static_cast<std::size_t>(*element) > route.tracks[t].size()) continue;
            const std::string arrival = fields[2], departure = fields.size() > 3 ? fields[3] : std::string();
            // Passing: the same time twice (or none).
            if (arrival == departure) continue;
            std::string name = fields[1];
            std::replace(name.begin(), name.end(), '_', ' ');
            if (name.empty() || block_post(name)) continue;
            Entry entry{.track = t, .element = static_cast<std::int32_t>(*element - 1), .name = name, .skeleton = skeleton(name)};
            bool near_listed = false;
            for (std::size_t i = 0; i < route.stations.size() && !near_listed; ++i) {
                const auto at = t == 0 ? route.stations[i].forward : route.stations[i].backward;
                const auto d = std::abs(entry.element - at);
                near_listed = d <= 8 || (d <= 40 && same_place(entry.skeleton, listed[i]));
            }
            if (!near_listed) scenarios[k].push_back(std::move(entry));
        }
    }
    struct Cluster {
        std::size_t track{};
        std::vector<std::int32_t> elements;
        std::vector<std::pair<std::string, int>> names;
        std::vector<std::u32string> skeletons;
        std::vector<std::size_t> scenarios;
        [[nodiscard]] std::int32_t middle() const {
            auto sorted = elements;
            std::sort(sorted.begin(), sorted.end());
            return sorted[sorted.size() / 2];
        }
        [[nodiscard]] std::string name() const {
            const auto* best = &names.front();
            for (const auto& n : names) {
                const auto rank = [](const std::pair<std::string, int>& x) {
                    return std::tuple{has_cyrillic(x.first), x.second, !stop_prefixed(x.first)};
                };
                if (rank(n) > rank(*best)) best = &n;
            }
            return best->first;
        }
        [[nodiscard]] bool like(const std::u32string& s) const {
            return std::any_of(skeletons.begin(), skeletons.end(), [&](const std::u32string& x) { return same_place(s, x); });
        }
    };
    std::vector<std::size_t> order(files.size());
    for (std::size_t k = 0; k < order.size(); ++k) order[k] = k;
    std::stable_sort(order.begin(), order.end(), [&](const std::size_t a, const std::size_t b) { return scenarios[a].size() > scenarios[b].size(); });
    std::vector<Cluster> clusters;
    for (const auto k : order) {
        for (const auto& entry : scenarios[k]) {
            Cluster* best = nullptr;
            std::int32_t best_distance = 0;
            for (auto& c : clusters) {
                if (c.track != entry.track || std::find(c.scenarios.begin(), c.scenarios.end(), k) != c.scenarios.end()) continue;
                const auto d = std::abs(c.middle() - entry.element);
                if (d <= (c.like(entry.skeleton) ? 25 : 6) && (!best || d < best_distance)) {
                    best = &c;
                    best_distance = d;
                }
            }
            if (!best) {
                clusters.push_back({.track = entry.track});
                best = &clusters.back();
            }
            best->elements.push_back(entry.element);
            best->skeletons.push_back(entry.skeleton);
            best->scenarios.push_back(k);
            const auto known = std::find_if(best->names.begin(), best->names.end(), [&](const auto& n) { return n.first == entry.name; });
            if (known != best->names.end()) ++known->second;
            else best->names.emplace_back(entry.name, 1);
        }
    }
    std::vector<ZdsStation> out;
    std::vector<bool> paired(clusters.size(), false);
    const bool stops = !route.stations.empty();
    for (const auto& a : clusters) {
        if (a.track != 0) continue;
        const auto forward = a.middle();
        auto backward = nearest_element(route, 0, forward, 1);
        std::optional<std::size_t> partner;
        std::int32_t partner_distance = 0;
        for (std::size_t j = 0; j < clusters.size(); ++j) {
            const auto& b = clusters[j];
            if (b.track != 1 || paired[j]) continue;
            const auto d = std::abs(b.middle() - backward);
            const bool like = std::any_of(a.skeletons.begin(), a.skeletons.end(), [&](const std::u32string& s) { return b.like(s); });
            if (d <= (like ? 25 : 6) && (!partner || d < partner_distance)) {
                partner = j;
                partner_distance = d;
            }
        }
        if (partner) {
            paired[*partner] = true;
            backward = clusters[*partner].middle();
        }
        out.push_back({.name = a.name(), .forward = forward, .backward = backward, .stop = stops, .timetable = true});
    }
    for (std::size_t j = 0; j < clusters.size(); ++j) {
        const auto& b = clusters[j];
        if (b.track != 1 || paired[j]) continue;
        out.push_back({.name = b.name(), .forward = nearest_element(route, 1, b.middle(), 0), .backward = b.middle(), .stop = stops, .timetable = true});
    }
    return out;
}

} // namespace

std::string zds_text(const std::string_view bytes) {
    return detail::valid_utf8(bytes) ? std::string(bytes) : detail::cp1251_to_utf8(bytes);
}

ZdsRoute load_zds_route(const std::filesystem::path& folder, const std::string_view language) {
    ZdsRoute route;
    route.name = folder.filename().string();
    read_track(folder / "route1.trk", route.tracks[0], route);
    if (!route.ok()) return route;
    read_track(folder / "route2.trk", route.tracks[1], route);
    if (!route.ok()) return route;
    for (int t = 0; t < 2; ++t) {
        const auto suffix = std::to_string(t + 1);
        const auto n = route.tracks[static_cast<std::size_t>(t)].size();
        read_branches(folder / ("branch_tracks" + suffix + ".dat"), n, route.branches[static_cast<std::size_t>(t)], route);
        read_signals(folder / ("svetofor" + suffix + ".dat"), n, route.signals[static_cast<std::size_t>(t)], route);
        read_speeds(folder / ("speeds" + suffix + ".dat"), n, route.speeds[static_cast<std::size_t>(t)], route);
    }
    if (const auto stations = stations_file(folder, language)) read_stations(*stations, route, route.stations, route.warnings);
    // The stopping points (з.п., о.п.): only in the electric trains' list,
    // which repeats the stations (testers 2026-12-03: the converted routes
    // had no stopping points in F6 and the track control).
    if (const auto emu = stations_file(folder, language, true)) {
        std::vector<ZdsStation> all;
        read_stations(*emu, route, all, route.warnings);
        const bool had = !route.stations.empty();
        for (auto& point : all) {
            const bool known = std::any_of(route.stations.begin(), route.stations.end(), [&](const ZdsStation& s) {
                return s.name == point.name || s.forward == point.forward;
            });
            if (known) continue;
            point.stop = had;
            route.stations.push_back(std::move(point));
        }
    }
    // The stopping points no list has: where the scenarios' trains stop
    // (testers 2026-12-05: the Steam routes, without the EMU list, got only
    // the stations' platforms).
    for (auto& point : timetable_stops(folder, language, route)) route.stations.push_back(std::move(point));
    std::stable_sort(route.stations.begin(), route.stations.end(), [](const ZdsStation& a, const ZdsStation& b) { return a.forward < b.forward; });
    return route;
}

} // namespace openrts::formats
