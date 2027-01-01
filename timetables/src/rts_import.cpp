// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// A timetable read from a route's RTS scenarios (include/openrts/timetables/rts_import.hpp).

#include <openrts/timetables/rts_import.hpp>

#include <openrts/formats/activity.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <cmath>

namespace openrts::timetables {

using ui::tr;
using ui::trf;

namespace {

// The first run of digits in a name: «Поезд 310 Игрок» is 310.
std::string number_in(const std::string_view name) {
    std::string digits;
    for (const char ch : name) {
        if (ch >= '0' && ch <= '9') digits += ch;
        else if (!digits.empty()) break;
    }
    return digits;
}

std::string upper(std::string text) {
    for (auto& ch : text)
        if (ch >= 'a' && ch <= 'z') ch = static_cast<char>(ch - 'a' + 'A');
    return text;
}

} // namespace

RtsImport import_rts_activities(const core::Vfs& vfs, const core::VirtualPath& route, const std::span<const std::string> stations) {
    RtsImport out;
    out.timetable.stations.assign(stations.begin(), stations.end());
    std::vector<std::string> folded;
    for (const auto& s : stations) folded.push_back(core::fold_case(s));
    const auto station_of = [&](const std::string& name) -> const std::string* {
        const auto key = core::fold_case(name);
        for (std::size_t i = 0; i < folded.size(); ++i)
            if (folded[i] == key) return &stations[i];
        return nullptr;
    };
    for (const auto& file : formats::load_activities(vfs, route)) {
        ++out.activities;
        if (!file.activity.ok()) {
            out.notes.push_back(trf("scenario «%s» does not read: %s", file.file.c_str(), file.activity.error.c_str()));
            continue;
        }
        for (const auto& service : file.activity.services) {
            for (const auto& train : service.trains) {
                ++out.trains;
                if (train.schedule.empty()) continue;
                ++out.scheduled;
                Train t;
                t.number = number_in(service.name);
                if (t.number.empty()) t.number = number_in(file.activity.name.empty() ? file.file : file.activity.name);
                if (t.number.empty()) t.number = "A" + std::to_string(service.id);
                if (out.timetable.find(t.number)) {
                    out.notes.push_back(trf("scenario «%s»: train %s is in the timetable already, this one is left out", file.file.c_str(), t.number.c_str()));
                    continue;
                }
                if (category_of_number(t.number) == Category::other) {
                    const auto type = upper(train.service_type);
                    t.category = type == "PASSENGER" ? Category::passenger : type == "FREIGHT" ? Category::freight : Category::other;
                }
                if (train.max_speed && *train.max_speed > 1.0f) t.composition.vmax_kmh = static_cast<std::int32_t>(std::lround(*train.max_speed * 3.6f));
                t.source = "activity: " + file.file;
                if (!train.consist.empty()) t.note = train.consist;
                const Category kind = t.kind();
                std::size_t lost = 0;
                for (const auto& stop : train.schedule) {
                    const auto* station = station_of(stop.station);
                    if (!station) {
                        ++lost;
                        out.notes.push_back(trf("scenario «%s», train %s: the line has no station «%s», the stop is left out", file.file.c_str(), t.number.c_str(),
                                                stop.station.c_str()));
                        continue;
                    }
                    Call call;
                    call.station = *station;
                    call.arrival_s = stop.arrival;
                    call.departure_s = std::max(stop.departure, stop.arrival);
                    const bool people = stop.passengers > 0.0f && (kind == Category::passenger || kind == Category::suburban || kind == Category::other);
                    call.kind = people ? CallKind::passenger : CallKind::technical;
                    t.calls.push_back(std::move(call));
                }
                if (t.calls.size() < 2) {
                    out.notes.push_back(trf("scenario «%s»: train %s has fewer than two stops on this line, it is left out", file.file.c_str(), t.number.c_str()));
                    continue;
                }
                // A scenario's day may run over midnight: the times go on past 24:00.
                std::int32_t last = -1;
                for (auto& call : t.calls) {
                    for (auto* time : {&call.arrival_s, &call.departure_s}) {
                        if (*time < 0) continue;
                        while (*time < last) *time += 24 * 3600;
                        last = *time;
                    }
                }
                t.direction = out.timetable.direction_of(t);
                ++out.taken;
                out.timetable.trains.push_back(std::move(t));
            }
        }
    }
    return out;
}

} // namespace openrts::timetables
