// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// Train timetables and their file (include/openrts/timetables/timetable.hpp).

#include <openrts/timetables/timetable.hpp>

#include <openrts/core/json5.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <array>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <map>
#include <set>

namespace openrts::timetables {

using core::json5::Value;
using ui::tr;
using ui::trf;

namespace {

constexpr std::array<std::string_view, category_count> category_words{"passenger", "freight", "suburban", "shunting", "other"};

std::string text_of(const Value* v) {
    if (!v) return {};
    if (v->is_string()) return v->string;
    if (v->is_number()) return core::json5::number(v->number);
    return {};
}

std::int32_t whole(const Value* v, const std::int32_t fallback = 0) {
    return v && v->is_number() ? static_cast<std::int32_t>(v->number) : fallback;
}

// A time: "08:15", "08:15:30", or seconds as a number.
std::optional<std::int32_t> time_of(const Value* v) {
    if (!v) return std::nullopt;
    if (v->is_number()) return static_cast<std::int32_t>(v->number);
    if (v->is_string()) return clock_from(v->string);
    return std::nullopt;
}

std::int64_t leading_number(const std::string_view number) {
    std::int64_t n = 0;
    bool digits = false;
    for (const char ch : number) {
        if (ch >= '0' && ch <= '9') {
            n = n * 10 + (ch - '0');
            digits = true;
            if (n > 1'000'000'000) break;
        } else if (digits) {
            break;
        }
    }
    return digits ? n : -1;
}

} // namespace

const char* category_word(const Category category) noexcept {
    const auto i = static_cast<std::size_t>(category);
    return i < category_words.size() ? category_words[i].data() : "other";
}

std::optional<Category> category_from(const std::string_view word) noexcept {
    for (std::size_t i = 0; i < category_words.size(); ++i)
        if (category_words[i] == word) return static_cast<Category>(i);
    return std::nullopt;
}

Category category_of_number(const std::string_view number) noexcept {
    const auto n = leading_number(number);
    if (n >= 301 && n <= 698) return Category::passenger;
    if (n >= 2001 && n <= 2998) return Category::freight;
    if (n >= 6001 && n <= 6998) return Category::suburban;
    return Category::other;
}

int parity_of_number(const std::string_view number) noexcept {
    // The last digit of its first run of digits («2001», «6014/6013» by the first).
    const auto n = leading_number(number);
    if (n < 0) return 0;
    return n % 2 != 0 ? +1 : -1;
}

const char* call_word(const CallKind kind) noexcept {
    switch (kind) {
    case CallKind::pass: return "pass";
    case CallKind::passenger: return "passenger";
    case CallKind::technical: return "technical";
    }
    return "pass";
}

const Call* Train::call_at(const std::string_view station) const noexcept {
    for (const auto& call : calls)
        if (call.station == station) return &call;
    return nullptr;
}

const Train* Timetable::find(const std::string_view number) const noexcept {
    for (const auto& train : trains)
        if (train.number == number) return &train;
    return nullptr;
}

int Timetable::direction_of(const Train& train) const noexcept {
    if (train.direction != 0) return train.direction > 0 ? +1 : -1;
    const auto place = [&](const std::string& station) {
        const auto it = std::find(stations.begin(), stations.end(), station);
        return it == stations.end() ? -1 : static_cast<int>(it - stations.begin());
    };
    int first = -1;
    for (const auto& call : train.calls) {
        const int at = place(call.station);
        if (at < 0) continue;
        if (first < 0) first = at;
        else if (at != first) return at > first ? +1 : -1;
    }
    return parity_of_number(train.number);
}

std::string clock_text(const std::int32_t seconds) {
    if (seconds < 0) return {};
    char buffer[24];
    if (seconds % 60 == 0) std::snprintf(buffer, sizeof buffer, "%02d:%02d", seconds / 3600, seconds / 60 % 60);
    else std::snprintf(buffer, sizeof buffer, "%02d:%02d:%02d", seconds / 3600, seconds / 60 % 60, seconds % 60);
    return buffer;
}

std::optional<std::int32_t> clock_from(const std::string_view text) noexcept {
    int part[3] = {0, 0, 0};
    int count = 0;
    bool digits = false;
    for (const char ch : text) {
        if (ch >= '0' && ch <= '9') {
            if (part[count] > 100000) return std::nullopt;
            part[count] = part[count] * 10 + (ch - '0');
            digits = true;
        } else if (ch == ':' && digits && count < 2) {
            ++count;
            digits = false;
        } else {
            return std::nullopt;
        }
    }
    if (count < 1 || !digits || part[1] > 59 || part[2] > 59) return std::nullopt;
    return part[0] * 3600 + part[1] * 60 + part[2];
}

ReadResult read(const std::string_view text) {
    ReadResult out;
    const auto parsed = core::json5::parse(text);
    if (!parsed.ok()) {
        out.error = trf("the timetable's file does not read: %s", parsed.error.c_str());
        return out;
    }
    const Value& root = *parsed.value;
    if (!root.is_object()) {
        out.error = tr("the timetable's file is not an object");
        return out;
    }
    if (const auto kind = text_of(root.find("kind")); !kind.empty() && kind != file_kind) {
        out.error = trf("the file is not a timetable: its kind is «%s»", kind.c_str());
        return out;
    }
    if (const int format = whole(root.find("format"), 1); format > format_version) {
        out.error = trf("the timetable is of format %d, this program reads up to %d: it was made by a newer one", format, format_version);
        return out;
    }
    Timetable t;
    t.name = text_of(root.find("name"));
    t.route = text_of(root.find("route"));
    t.note = text_of(root.find("note"));
    if (const Value* stations = root.find("stations"); stations && stations->is_array())
        for (const auto& s : stations->items)
            if (s.is_string() && !s.string.empty()) t.stations.push_back(s.string);
    static constexpr std::string_view root_keys[] = {"kind", "format", "name", "route", "note", "stations", "trains"};
    for (const auto& [key, value] : root.members)
        if (std::find(std::begin(root_keys), std::end(root_keys), key) == std::end(root_keys))
            out.notes.push_back(trf("an unknown word «%s» is left out (%s)", key.c_str(), value.where().c_str()));
    const Value* trains = root.find("trains");
    if (trains && !trains->is_array()) {
        out.error = trf("the timetable's «trains» is not a list (%s)", trains->where().c_str());
        return out;
    }
    if (trains)
        for (const auto& v : trains->items) {
            if (!v.is_object()) {
                out.error = trf("a train is not an object (%s)", v.where().c_str());
                return out;
            }
            Train train;
            train.number = text_of(v.find("number"));
            if (train.number.empty()) {
                out.error = trf("a train has no number (%s)", v.where().c_str());
                return out;
            }
            if (const auto word = text_of(v.find("category")); !word.empty()) {
                train.category = category_from(word);
                if (!train.category) {
                    out.error = trf("train %s: an unknown category «%s» (%s)", train.number.c_str(), word.c_str(), v.where().c_str());
                    return out;
                }
            }
            if (const Value* d = v.find("direction")) {
                if (d->is_number()) train.direction = d->number > 0 ? +1 : d->number < 0 ? -1 : 0;
                else if (d->is_string() && d->string == "odd") train.direction = +1;
                else if (d->is_string() && d->string == "even") train.direction = -1;
                else {
                    out.error = trf("train %s: its direction is «odd» or «even» (%s)", train.number.c_str(), d->where().c_str());
                    return out;
                }
            }
            train.composition.length_m = whole(v.find("length"));
            train.composition.cars = whole(v.find("cars"));
            train.composition.mass_t = whole(v.find("mass"));
            train.composition.power_kw = whole(v.find("power"));
            train.composition.vmax_kmh = whole(v.find("speed"));
            train.source = text_of(v.find("source"));
            train.note = text_of(v.find("note"));
            const auto& c = train.composition;
            if (c.length_m < 0 || c.length_m > 2000 || c.cars < 0 || c.cars > 200 || c.mass_t < 0 || c.mass_t > 20000 || c.power_kw < 0 ||
                c.power_kw > 60000 || c.vmax_kmh < 0 || c.vmax_kmh > 250) {
                out.error = trf("train %s: its length, cars, mass, power or speed is out of range (%s)", train.number.c_str(), v.where().c_str());
                return out;
            }
            const Category kind = train.kind();
            const Value* calls = v.find("calls");
            if (calls && !calls->is_array()) {
                out.error = trf("train %s: its «calls» is not a list (%s)", train.number.c_str(), calls->where().c_str());
                return out;
            }
            if (calls)
                for (const auto& cv : calls->items) {
                    if (!cv.is_object()) {
                        out.error = trf("train %s: a call is not an object (%s)", train.number.c_str(), cv.where().c_str());
                        return out;
                    }
                    Call call;
                    call.station = text_of(cv.find("station"));
                    if (call.station.empty()) {
                        out.error = trf("train %s: a call names no station (%s)", train.number.c_str(), cv.where().c_str());
                        return out;
                    }
                    call.track = text_of(cv.find("track"));
                    call.note = text_of(cv.find("note"));
                    call.min_dwell_s = std::max(0, whole(cv.find("dwell")));
                    for (const char* key : {"pass", "arrival", "departure"})
                        if (const Value* tv = cv.find(key); tv && !time_of(tv)) {
                            out.error = trf("train %s at %s: «%s» is not a time (%s)", train.number.c_str(), call.station.c_str(), key, tv->where().c_str());
                            return out;
                        }
                    if (const auto pass = time_of(cv.find("pass"))) {
                        call.kind = CallKind::pass;
                        call.departure_s = *pass;
                    } else {
                        call.arrival_s = time_of(cv.find("arrival")).value_or(-1);
                        call.departure_s = time_of(cv.find("departure")).value_or(-1);
                        const auto word = text_of(cv.find("stop"));
                        if (word.empty()) call.kind = kind == Category::passenger || kind == Category::suburban ? CallKind::passenger : CallKind::technical;
                        else if (word == "passenger") call.kind = CallKind::passenger;
                        else if (word == "technical") call.kind = CallKind::technical;
                        else {
                            out.error = trf("train %s at %s: a stop is «passenger» or «technical», not «%s» (%s)", train.number.c_str(),
                                            call.station.c_str(), word.c_str(), cv.where().c_str());
                            return out;
                        }
                    }
                    train.calls.push_back(std::move(call));
                }
            t.trains.push_back(std::move(train));
        }
    out.timetable = std::move(t);
    return out;
}

std::string write(const Timetable& t) {
    using core::json5::quote;
    std::string s;
    s += "// A timetable of openRTS (docs/timetables.md). Times are the clock of the day; a call is\n";
    s += "// {station, arrival, departure} for a stop (stop: \"passenger\" or \"technical\", dwell: the least\n";
    s += "// seconds it stands) or {station, pass} where the train does not stop.\n";
    s += "{\n";
    s += "  kind: " + quote(file_kind) + ",\n";
    s += "  format: " + std::to_string(format_version) + ",\n";
    if (!t.name.empty()) s += "  name: " + quote(t.name) + ",\n";
    if (!t.route.empty()) s += "  route: " + quote(t.route) + ",\n";
    if (!t.note.empty()) s += "  note: " + quote(t.note) + ",\n";
    if (!t.stations.empty()) {
        s += "  stations: [";
        for (std::size_t i = 0; i < t.stations.size(); ++i) s += (i > 0 ? ", " : "") + quote(t.stations[i]);
        s += "],\n";
    }
    s += "  trains: [\n";
    for (const auto& train : t.trains) {
        s += "    {\n      number: " + quote(train.number);
        if (train.category) s += std::string(", category: ") + quote(category_word(*train.category));
        if (train.direction != 0) s += std::string(", direction: ") + quote(train.direction > 0 ? "odd" : "even");
        const auto& c = train.composition;
        if (c.length_m != 0) s += ", length: " + std::to_string(c.length_m);
        if (c.cars != 0) s += ", cars: " + std::to_string(c.cars);
        if (c.mass_t != 0) s += ", mass: " + std::to_string(c.mass_t);
        if (c.power_kw != 0) s += ", power: " + std::to_string(c.power_kw);
        if (c.vmax_kmh != 0) s += ", speed: " + std::to_string(c.vmax_kmh);
        s += ",\n";
        if (!train.source.empty()) s += "      source: " + quote(train.source) + ",\n";
        if (!train.note.empty()) s += "      note: " + quote(train.note) + ",\n";
        s += "      calls: [\n";
        const Category kind = train.kind();
        const CallKind usual = kind == Category::passenger || kind == Category::suburban ? CallKind::passenger : CallKind::technical;
        for (const auto& call : train.calls) {
            s += "        {station: " + quote(call.station);
            if (!call.track.empty()) s += ", track: " + quote(call.track);
            if (call.kind == CallKind::pass) {
                s += ", pass: " + quote(clock_text(call.departure_s));
            } else {
                if (call.arrival_s >= 0) s += ", arrival: " + quote(clock_text(call.arrival_s));
                if (call.departure_s >= 0) s += ", departure: " + quote(clock_text(call.departure_s));
                if (call.kind != usual) s += std::string(", stop: ") + quote(call_word(call.kind));
            }
            if (call.min_dwell_s != 0) s += ", dwell: " + std::to_string(call.min_dwell_s);
            if (!call.note.empty()) s += ", note: " + quote(call.note);
            s += "},\n";
        }
        s += "      ],\n    },\n";
    }
    s += "  ],\n}\n";
    return s;
}

ReadResult load(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        ReadResult out;
        out.error = tr("the timetable's file does not open");
        return out;
    }
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return read(text);
}

bool save(const std::filesystem::path& file, const Timetable& timetable, std::string* error) {
    std::error_code ec;
    if (file.has_parent_path()) std::filesystem::create_directories(file.parent_path(), ec);
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    const std::string text = write(timetable);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    out.flush();
    if (!out) {
        if (error) *error = tr("the timetable's file is not written");
        return false;
    }
    return true;
}

std::vector<Issue> check(const Timetable& t, const std::span<const std::string> given) {
    std::vector<Issue> out;
    const std::span<const std::string> stations = given.empty() ? std::span<const std::string>(t.stations) : given;
    const auto place = [&](const std::string& station) {
        const auto it = std::find(stations.begin(), stations.end(), station);
        return it == stations.end() ? -1 : static_cast<int>(it - stations.begin());
    };
    const auto add = [&](const Issue::Kind kind, const bool error, const std::string& train, const std::string& station, std::string text) {
        out.push_back({kind, error, train, station, std::move(text)});
    };
    std::set<std::string> numbers;
    std::set<std::string> served;
    for (const auto& train : t.trains) {
        const char* n = train.number.c_str();
        if (!numbers.insert(train.number).second)
            add(Issue::Kind::same_number, true, train.number, {}, trf("train %s is in the timetable twice", n));
        if (!train.category && category_of_number(train.number) == Category::other)
            add(Issue::Kind::no_category, false, train.number, {},
                trf("train %s: its number tells no category and the file names none: it is counted as «other»", n));
        if (train.calls.empty()) {
            add(Issue::Kind::no_calls, true, train.number, {}, trf("train %s has no call: it is at no station", n));
            continue;
        }
        std::int32_t last = -1;
        int way = 0, before = -1;
        for (std::size_t i = 0; i < train.calls.size(); ++i) {
            const auto& call = train.calls[i];
            const char* s = call.station.c_str();
            served.insert(call.station);
            if (call.first_s() < 0) {
                add(Issue::Kind::no_time, true, train.number, call.station, trf("train %s at %s has no time", n, s));
            } else {
                if (call.first_s() < last || (call.arrival_s >= 0 && call.departure_s >= 0 && call.departure_s < call.arrival_s))
                    add(Issue::Kind::time_order, true, train.number, call.station,
                        trf("train %s at %s: the time %s is before the one before it", n, s, clock_text(call.first_s()).c_str()));
                last = std::max(last, call.last_s());
            }
            if (call.stops() && call.arrival_s < 0 && i != 0)
                add(Issue::Kind::no_time, false, train.number, call.station, trf("train %s stops at %s with no arrival time", n, s));
            if (call.stops() && call.departure_s < 0 && i + 1 != train.calls.size())
                add(Issue::Kind::no_time, false, train.number, call.station, trf("train %s stops at %s with no departure time", n, s));
            if (call.stops() && call.arrival_s >= 0 && call.departure_s >= 0 && call.min_dwell_s > 0 && call.departure_s - call.arrival_s < call.min_dwell_s)
                add(Issue::Kind::short_dwell, false, train.number, call.station,
                    trf("train %s stands at %s for %d s, less than the %d s it needs", n, s, call.departure_s - call.arrival_s, call.min_dwell_s));
            if (stations.empty()) continue;
            const int at = place(call.station);
            if (at < 0) {
                add(Issue::Kind::unknown_station, true, train.number, call.station, trf("train %s: the line has no station «%s»", n, s));
                continue;
            }
            if (before >= 0 && at != before) {
                const int step = at > before ? +1 : -1;
                if (way == 0) way = step;
                else if (step != way)
                    add(Issue::Kind::station_order, true, train.number, call.station,
                        trf("train %s: %s is not on its way after the station before it", n, s));
            }
            before = at;
        }
    }
    for (const auto& station : stations)
        if (!served.contains(station))
            add(Issue::Kind::station_unserved, false, {}, station, trf("station %s: no train of the timetable calls at it or passes it", station.c_str()));
    return out;
}

} // namespace openrts::timetables
