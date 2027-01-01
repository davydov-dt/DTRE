// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/signalling/train_papers.hpp>

#include <openrts/core/json5.hpp>
#include <openrts/signalling/canonical.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <array>
#include <limits>

namespace openrts::signalling {

using core::json5::Value;
using ui::tr;
using ui::trf;

namespace {

constexpr std::array<std::string_view, 5> asks{"cars", "locos", "write_cars", "write_ends", "write_depot"};
constexpr std::array<std::string_view, car_fields> fields{"destination", "consignee", "oversize", "dangerous", "note", "cargo"};
constexpr std::size_t most_cars = 2000; // of a message: a train has some hundred at most

Value read(const std::string_view text, std::string& error) {
    auto parsed = core::json5::parse(text);
    if (parsed.ok() && parsed.value->is_object()) return std::move(*parsed.value);
    error = trf("a «%s» message does not read (%s)", "sig_papers", parsed.ok() ? tr("not an object") : parsed.error.c_str());
    return canon::object();
}

Value whole(const std::uint64_t n) { return canon::number(static_cast<double>(n)); }

std::uint64_t id_of(const Value* v) {
    const auto n = canon::integer(v);
    return n > 0 ? static_cast<std::uint64_t>(n) : 0;
}

std::int32_t amount(const Value* v, const std::int64_t least) {
    return static_cast<std::int32_t>(std::clamp<std::int64_t>(canon::integer(v), least, (std::numeric_limits<std::int32_t>::max)()));
}

} // namespace

CarsLoad cars_load(const std::vector<PaperCar>& cars) {
    CarsLoad out;
    for (const auto& car : cars) {
        if (car.traction || car.kind == "passenger" || car.kind == "motor") continue;
        ++(car.load_kg > 0 ? out.loaded : car.load_kg == 0 ? out.empty : out.unknown);
    }
    return out;
}

std::string car_text(const std::string_view words) {
    std::string text;
    for (const char c : words) text += static_cast<unsigned char>(c) < 0x20 || c == 0x7f ? ' ' : c;
    const auto first = text.find_first_not_of(' ');
    if (first == std::string::npos) return {};
    text = text.substr(first, text.find_last_not_of(' ') - first + 1);
    std::size_t characters = 0, cut = 0;
    while (cut < text.size() && characters < car_text_limit) {
        ++cut;
        while (cut < text.size() && (static_cast<unsigned char>(text[cut]) & 0xC0) == 0x80) ++cut;
        ++characters;
    }
    text.resize(cut);
    while (!text.empty() && text.back() == ' ') text.pop_back();
    return text;
}

std::string papers_ask_text(const PapersAsk& ask) {
    using What = PapersAsk::What;
    Value v = canon::object();
    canon::put(v, "what", canon::text(std::string(asks[static_cast<std::size_t>(ask.what)])));
    canon::put(v, "train", whole(ask.train));
    if (!ask.writes()) {
        canon::put(v, "seen", whole(ask.seen));
        return core::json5::write(v);
    }
    if (ask.what == What::write_ends) {
        canon::put(v, "from", canon::text(ask.from));
        canon::put(v, "to", canon::text(ask.to));
        return core::json5::write(v);
    }
    Value ids = canon::array();
    for (const auto id : ask.ids) ids.items.push_back(whole(id));
    canon::put(v, "ids", std::move(ids));
    if (ask.what == What::write_cars) canon::put(v, "field", canon::text(std::string(fields[static_cast<std::size_t>(ask.field)])));
    canon::put(v, "text", canon::text(ask.text));
    if (!ask.code.empty()) canon::put(v, "code", canon::text(ask.code));
    return core::json5::write(v);
}

std::string papers_ask_from(const std::string_view text, PapersAsk& out) {
    std::string error;
    const Value v = read(text, error);
    if (!error.empty()) return error;
    const auto what = canon::string(v.find("what"));
    const auto at = std::find(asks.begin(), asks.end(), what);
    if (at == asks.end()) return "sig_papers: what is asked?";
    PapersAsk ask{.train = id_of(v.find("train")), .what = static_cast<PapersAsk::What>(at - asks.begin()), .seen = id_of(v.find("seen"))};
    if (const Value* ids = v.find("ids"); ids && ids->is_array())
        for (std::size_t i = 0; i < ids->items.size() && i < most_cars; ++i)
            if (const auto id = id_of(&ids->items[i]); id != 0) ask.ids.push_back(id);
    if (ask.what == PapersAsk::What::write_cars) {
        const auto field = std::find(fields.begin(), fields.end(), canon::string(v.find("field")));
        if (field == fields.end()) return "sig_papers: what is to be written?";
        ask.field = static_cast<CarField>(field - fields.begin());
    }
    ask.text = car_text(canon::string(v.find("text")));
    if (auto code = canon::string(v.find("code")); code.size() == 6 && code.find_first_not_of("0123456789") == std::string::npos) ask.code = std::move(code);
    ask.from = car_text(canon::string(v.find("from")));
    ask.to = car_text(canon::string(v.find("to")));
    out = std::move(ask);
    return {};
}

std::string papers_text(const TrainPapers& c) {
    Value v = canon::object();
    canon::put(v, "what", canon::text(std::string(asks[static_cast<std::size_t>(c.part)])));
    canon::put(v, "train", whole(c.train));
    canon::put(v, "revision", whole(c.revision));
    if (!c.error.empty()) canon::put(v, "error", canon::text(c.error));
    if (c.same) {
        canon::put(v, "same", canon::boolean(true));
        return core::json5::write(v);
    }
    canon::put(v, "from", canon::text(c.from));
    canon::put(v, "to", canon::text(c.to));
    Value rows = canon::array();
    if (c.part == TrainPapers::Part::cars) {
        for (const auto& car : c.cars) {
            Value row = canon::array();
            row.items = {whole(car.id),
                         canon::text(car.number),
                         canon::text(car.name),
                         canon::text(car.kind),
                         canon::number((car.traction ? 1 : 0) | (car.dangerous ? 2 : 0)),
                         canon::number(car.tare_kg),
                         canon::number(car.load_kg),
                         canon::text(car.cargo),
                         canon::text(car.destination),
                         canon::text(car.tracks),
                         canon::number(car.action),
                         canon::text(car.consignee),
                         canon::text(car.oversize),
                         canon::text(car.danger),
                         canon::text(car.note)};
            // An older console passes them over.
            if (!car.code.empty() || !car.station_code.empty()) row.items.push_back(canon::text(car.code));
            if (!car.station_code.empty()) row.items.push_back(canon::text(car.station_code));
            rows.items.push_back(std::move(row));
        }
        canon::put(v, "cars", std::move(rows));
        return core::json5::write(v);
    }
    for (const auto& loco : c.locos) {
        Value row = canon::array();
        Value trips = canon::array();
        for (const auto& t : loco.trips) {
            Value trip = canon::array();
            trip.items = {canon::text(t.number), canon::text(t.from), canon::text(t.to), canon::number(static_cast<double>(t.start_s)),
                          canon::number(static_cast<double>(t.end_s)), canon::number(t.metres)};
            trips.items.push_back(std::move(trip));
        }
        row.items = {whole(loco.id), canon::text(loco.name), canon::text(loco.depot), canon::number(static_cast<double>(loco.metres)), std::move(trips)};
        rows.items.push_back(std::move(row));
    }
    canon::put(v, "locos", std::move(rows));
    return core::json5::write(v);
}

std::string papers_from(const std::string_view text, TrainPapers& out) {
    std::string error;
    const Value v = read(text, error);
    if (!error.empty()) return error;
    const auto what = canon::string(v.find("what"));
    if (what != asks[0] && what != asks[1]) return "sig_papers: what is it of?";
    TrainPapers c{.train = id_of(v.find("train")), .part = what == asks[0] ? TrainPapers::Part::cars : TrainPapers::Part::locos, .revision = id_of(v.find("revision"))};
    c.same = canon::flag(v.find("same"));
    c.error = canon::string(v.find("error"));
    c.from = canon::string(v.find("from"));
    c.to = canon::string(v.find("to"));
    if (const Value* rows = v.find("cars"); rows && rows->is_array())
        for (std::size_t i = 0; i < rows->items.size() && i < most_cars; ++i) {
            const auto& row = rows->items[i];
            if (!row.is_array() || row.items.size() < 15) continue;
            const auto word = [&](const std::size_t k) { return canon::string(&row.items[k]); };
            const auto flags = canon::integer(&row.items[4]);
            c.cars.push_back({.id = id_of(&row.items[0]),
                              .number = word(1),
                              .name = word(2),
                              .kind = word(3),
                              .traction = (flags & 1) != 0,
                              .dangerous = (flags & 2) != 0,
                              .tare_kg = amount(&row.items[5], -1),
                              .load_kg = amount(&row.items[6], -1),
                              .cargo = word(7),
                              .destination = word(8),
                              .tracks = word(9),
                              .action = static_cast<std::uint8_t>(std::clamp<std::int64_t>(canon::integer(&row.items[10]), 0, 2)),
                              .consignee = word(11),
                              .oversize = word(12),
                              .danger = word(13),
                              .note = word(14),
                              .code = row.items.size() > 15 ? word(15) : std::string(),
                              .station_code = row.items.size() > 16 ? word(16) : std::string()});
        }
    if (const Value* rows = v.find("locos"); rows && rows->is_array())
        for (std::size_t i = 0; i < rows->items.size() && i < most_cars; ++i) {
            const auto& row = rows->items[i];
            if (!row.is_array() || row.items.size() < 5) continue;
            PaperLoco loco{.id = id_of(&row.items[0]), .name = canon::string(&row.items[1]), .depot = canon::string(&row.items[2]),
                             .metres = (std::max)(std::int64_t{0}, canon::integer(&row.items[3]))};
            if (row.items[4].is_array())
                for (const auto& trip : row.items[4].items) {
                    if (!trip.is_array() || trip.items.size() < 6) continue;
                    loco.trips.push_back({.number = canon::string(&trip.items[0]),
                                          .from = canon::string(&trip.items[1]),
                                          .to = canon::string(&trip.items[2]),
                                          .start_s = canon::integer(&trip.items[3]),
                                          .end_s = canon::integer(&trip.items[4]),
                                          .metres = amount(&trip.items[5], 0)});
                }
            c.locos.push_back(std::move(loco));
        }
    out = std::move(c);
    return {};
}

} // namespace openrts::signalling
