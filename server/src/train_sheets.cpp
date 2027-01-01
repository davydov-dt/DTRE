// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/server/train_sheets.hpp>

#include <openrts/core/core.hpp>
#include <openrts/etsng/etsng.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <cmath>

namespace openrts::server {

namespace sg = signalling;
using ui::tr;

namespace {

constexpr std::size_t most_trips = 200; // of a locomotive, the latest
constexpr double least_trip_m = 100.0;  // under it a locomotive has not gone anywhere

[[nodiscard]] bool digit(const char c) { return c >= '0' && c <= '9'; }

// By the car's model (11-066, 12-119, 13-401, 15-1548...): its two first figures are the kind.
[[nodiscard]] std::string_view kind_of_model(const std::string_view file) {
    for (std::size_t at = 0; at + 6 <= file.size(); ++at) {
        if (file[at] != '1' || !digit(file[at + 1]) || file[at + 2] != '-' || (at > 0 && digit(file[at - 1])) || (at > 1 && file[at - 1] == '-' && digit(file[at - 2]))) continue;
        std::size_t end = at + 3;
        while (end < file.size() && digit(file[end])) ++end;
        if (end - at - 3 < 3 || end - at - 3 > 4) continue;
        switch (file[at + 1]) {
        case '1': return "boxcar";
        case '2': return "gondola";
        case '3': return "flatcar";
        case '5': return "tanker";
        case '6': return "isothermic";
        default: break;
        }
    }
    return {};
}

// By its number of eight figures: the first is the kind, the second of a private owner's car (5).
[[nodiscard]] std::string_view kind_of_number(const std::string_view number) {
    if (number.size() != 8) return {};
    switch (number[0] == '5' ? number[1] : number[0]) {
    case '2': return "boxcar";
    case '4': return "flatcar";
    case '6': return "gondola";
    case '7': return "tanker";
    case '8': return "isothermic";
    default: return {};
    }
}

[[nodiscard]] std::int32_t kilograms(const double kg) { return static_cast<std::int32_t>(std::lround(std::clamp(kg, 0.0, 2.0e9))); }

} // namespace

std::string car_kind(const formats::WagonDefinition* const definition, const std::string_view file) {
    if (!definition) return {};
    if (definition->engine) return definition->passenger_train ? "motor" : "locomotive";
    switch (definition->kind) {
    case formats::WagonKind::engine: return "locomotive";
    case formats::WagonKind::tender: return "tender";
    case formats::WagonKind::passenger: return "passenger";
    case formats::WagonKind::freight:
    case formats::WagonKind::unknown: break;
    }
    const auto name = core::fold_case(std::string(file));
    for (const char* word : {"isothermic", "hopper", "gondola", "boxcar", "tanker", "flatcar", "dumpcar", "mail"})
        if (name.find(word) != std::string::npos) return word;
    if (const auto kind = kind_of_model(file); !kind.empty()) return std::string(kind);
    return std::string(kind_of_number(car_number(file, {})));
}

std::string car_number(const std::string_view file, const std::string_view name) {
    for (const auto text : {file, name})
        for (std::size_t at = 0; at < text.size();) {
            if (!digit(text[at])) {
                ++at;
                continue;
            }
            std::size_t end = at;
            while (end < text.size() && digit(text[end])) ++end;
            if (end - at == 8) return std::string(text.substr(at, 8));
            at = end;
        }
    return {};
}

bool dangerous_cargo(const std::string_view cargo) {
    // openRTS's own kinds are written as their file has them: KEROSENE.
    const auto same = [&](const std::string_view one) {
        return cargo.size() == one.size() && std::equal(cargo.begin(), cargo.end(), one.begin(), [](const char a, const char b) {
                   return (a >= 'A' && a <= 'Z' ? static_cast<char>(a + 32) : a) == b;
               });
    };
    for (const std::string_view one : {"diesel", "gasoline", "alcohol", "gas", "oil", "mazut", "kerosene", "methanol", "ammonia"})
        if (same(one)) return true;
    return false;
}

void TrainSheets::look(const std::uint64_t train, const std::string& number, const std::vector<std::uint64_t>& locos, const double at_s) {
    auto& t = trains_[train];
    t.locos = locos;
    t.seen_s = at_s;
    for (const auto id : locos) {
        auto& e = engines_[id];
        e.seen_s = at_s;
        if (e.train == train && e.number == number && !e.trips.empty()) continue;
        // In another train, or under another number: a trip of its own, from where it is.
        if (!e.trips.empty() && e.trip_metres < least_trip_m) e.trips.pop_back();
        if (e.trips.size() >= most_trips) e.trips.erase(e.trips.begin());
        e.train = train;
        e.number = number;
        e.trip_metres = 0.0;
        const auto now = std::llround(at_s);
        e.trips.push_back({.number = number, .from = e.station, .start_s = now, .end_s = now});
    }
}

void TrainSheets::ran(const std::uint64_t train, const double metres) {
    const auto it = trains_.find(train);
    if (it == trains_.end() || !(metres > 0.0)) return;
    for (const auto id : it->second.locos) {
        auto& e = engines_[id];
        e.metres += metres;
        if (e.trips.empty()) continue;
        e.trip_metres += metres;
        e.trips.back().metres = kilograms(e.trip_metres);
    }
}

void TrainSheets::event(const sg::GraphEvent& event, const std::string& station) {
    const auto it = trains_.find(static_cast<std::uint64_t>(event.train));
    if (it == trains_.end() || station.empty()) return;
    const auto at = static_cast<std::int64_t>(event.tick / sg::ticks_per_second);
    for (const auto id : it->second.locos) {
        auto& e = engines_[id];
        e.station = station;
        if (e.trips.empty()) continue;
        auto& trip = e.trips.back();
        // It is from here, unless it has come from somewhere the line does not have.
        if (trip.from.empty() && trip.to.empty() && e.trip_metres < least_trip_m) {
            trip.from = station;
            trip.start_s = at;
        }
        if (trip.from == station && (trip.to.empty() || trip.to == station)) {
            const bool sets_out = event.kind == sg::GraphEvent::Kind::departed;
            if (sets_out) trip.start_s = at;
            // Under way, or not yet gone anywhere: it has come to no station.
            if (sets_out || e.trip_metres < least_trip_m) {
                trip.to.clear();
                continue;
            }
        } else if (trip.from.empty() && !trip.to.empty() && trip.to != station) {
            trip.from = trip.to; // the first station it was seen at
            trip.start_s = trip.end_s;
        }
        if (event.kind == sg::GraphEvent::Kind::departed && trip.to == station) continue; // when it came stays
        trip.to = station;
        trip.end_s = at;
    }
}

void TrainSheets::forget(const double at_s, const double seconds) {
    const auto old = [&](const auto& entry) { return at_s - entry.second.seen_s > seconds; };
    std::erase_if(written_, old);
    std::erase_if(engines_, old);
    std::erase_if(trains_, old);
}

std::string TrainSheets::write(const sg::PapersAsk& ask, const std::vector<Car>& cars, const double at_s) {
    using What = sg::PapersAsk::What;
    const auto known = trains_.find(ask.train);
    if (known == trains_.end()) return tr("there is no such train on the line now");
    if (ask.what == What::write_ends) {
        known->second.from = ask.from;
        known->second.to = ask.to;
        return {};
    }
    bool done = false;
    for (const auto id : ask.ids) {
        if (ask.what == What::write_depot) {
            if (std::find(known->second.locos.begin(), known->second.locos.end(), id) == known->second.locos.end()) continue;
            engines_[id].depot = ask.text;
            done = true;
        } else if (std::any_of(cars.begin(), cars.end(), [&](const Car& c) { return c.id == id; })) {
            auto& w = written_[id];
            w.texts[static_cast<std::size_t>(ask.field)] = ask.text;
            if (ask.field == sg::CarField::cargo) w.code = ask.text.empty() ? std::string() : ask.code;
            w.seen_s = at_s;
            done = true;
        }
    }
    return done ? std::string() : std::string(tr("the train has no such cars any more"));
}

sg::TrainPapers TrainSheets::cars(const std::uint64_t train, const std::vector<Car>& cars) const {
    sg::TrainPapers out{.train = train, .part = sg::TrainPapers::Part::cars};
    if (const auto it = trains_.find(train); it != trains_.end()) {
        out.from = it->second.from;
        out.to = it->second.to;
    }
    for (const auto& car : cars) {
        const auto* d = car.definition;
        sg::PaperCar row{.id = car.id, .kind = car_kind(d, car.file), .destination = car.destination, .tracks = car.tracks, .action = car.action};
        const std::string display = d ? (d->display_name.empty() ? d->name : d->display_name) : std::string();
        row.number = car_number(car.file, display);
        row.name = display.empty() ? car.file : display;
        row.traction = d && d->engine;
        double loaded = 0.0;
        bool own_told = false; // what is left of the loaded file's own cargo is among the loads
        bool coded = false;
        for (const auto& load : car.loads) {
            loaded += load.mass_kg;
            own_told = own_told || load.own;
            if (load.mass_kg <= 0.0) continue;
            row.dangerous = row.dangerous || dangerous_cargo(load.cargo);
            if (load.name.empty() || row.cargo.find(load.name) != std::string::npos) continue;
            const auto code = etsng::code_of_kind(load.cargo);
            coded = coded || !code.empty();
            row.code += (row.cargo.empty() ? "" : ", ") + (code.empty() ? std::string("\xE2\x80\x94") : std::string(code));
            row.cargo += (row.cargo.empty() ? "" : ", ") + load.name;
        }
        if (!coded) row.code.clear();
        if (d && d->mass > 0.0f) {
            // Its tare: its file's mass; the empty one's of the pair where the file is the loaded one,
            // which carries the difference. A freight car of no pair and with no load told may be
            // either: neither is known then.
            const bool freight = !d->engine && (d->kind == formats::WagonKind::freight || d->kind == formats::WagonKind::unknown);
            if (d->empty_pair_mass > 0.0f) {
                row.tare_kg = kilograms(d->empty_pair_mass);
                row.load_kg = kilograms((own_told ? 0.0 : static_cast<double>(d->mass) - d->empty_pair_mass) + loaded);
            } else if (loaded > 0.0) {
                row.tare_kg = kilograms(d->mass);
                row.load_kg = kilograms(loaded);
            } else if (d->pair_load > 0.0f) {
                row.tare_kg = kilograms(d->mass);
                row.load_kg = 0;
            } else if (!freight) {
                row.tare_kg = kilograms(d->mass);
            }
        }
        if (const auto it = written_.find(car.id); it != written_.end()) {
            const auto text = [&](const sg::CarField f) -> const std::string& { return it->second.texts[static_cast<std::size_t>(f)]; };
            if (const auto& w = text(sg::CarField::destination); !w.empty()) {
                row.destination = w;
                row.tracks.clear();
                row.action = 0;
            }
            if (const auto& w = text(sg::CarField::cargo); !w.empty()) {
                row.cargo = w;
                row.code = it->second.code;
            }
            row.consignee = text(sg::CarField::consignee);
            row.oversize = text(sg::CarField::oversize);
            row.danger = text(sg::CarField::dangerous);
            row.note = text(sg::CarField::note);
        }
        out.cars.push_back(std::move(row));
    }
    return out;
}

sg::TrainPapers TrainSheets::locos(const std::uint64_t train, const std::vector<Loco>& locos) const {
    sg::TrainPapers out{.train = train, .part = sg::TrainPapers::Part::locos};
    if (const auto it = trains_.find(train); it != trains_.end()) {
        out.from = it->second.from;
        out.to = it->second.to;
    }
    for (const auto& loco : locos) {
        sg::PaperLoco row{.id = loco.id, .name = loco.name};
        if (const auto it = engines_.find(loco.id); it != engines_.end()) {
            row.depot = it->second.depot;
            // Tens of metres change with every look: a hundred is enough of a run.
            row.metres = std::llround(it->second.metres / 100.0) * 100;
            for (auto trip : it->second.trips) {
                if (trip.metres < static_cast<std::int32_t>(least_trip_m)) continue;
                trip.metres = (trip.metres + 50) / 100 * 100;
                row.trips.push_back(std::move(trip));
            }
        }
        out.locos.push_back(std::move(row));
    }
    return out;
}

void name_by_code(sg::PapersAsk& ask) {
    if (ask.what != sg::PapersAsk::What::write_cars || ask.field != sg::CarField::cargo) {
        ask.code.clear();
        return;
    }
    const auto& all = etsng::classifier();
    if (const auto* cargo = ask.code.empty() ? all.typed(ask.text) : all.find(ask.code)) {
        ask.code = cargo->code;
        ask.text = sg::car_text(cargo->name);
    } else if (!etsng::is_code(ask.code)) {
        ask.code.clear();
    } else if (ask.text.empty()) {
        ask.text = ask.code;
    }
}

std::uint64_t papers_revision(const sg::TrainPapers& consist) {
    auto plain = consist;
    plain.revision = 0;
    plain.same = false;
    plain.error.clear();
    // A whole number a console's text holds exactly (2^53).
    return (static_cast<std::uint64_t>(std::hash<std::string>{}(sg::papers_text(plain))) & 0xFFFFFFFFFFFFull) + 1;
}

} // namespace openrts::server
