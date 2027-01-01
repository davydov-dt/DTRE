// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/server/industry_stats.hpp>

#include <algorithm>
#include <cstdio>

#include <openrts/core/json5.hpp>
#include <openrts/ui/text.hpp>

namespace openrts::server {

using ui::tr;

void IndustryRecord::add(const IndustryRecord& other) {
    loaded_kg += other.loaded_kg;
    unloaded_kg += other.unloaded_kg;
    cars_loaded += other.cars_loaded;
    cars_unloaded += other.cars_unloaded;
    cars_moved += other.cars_moved;
    tonne_km += other.tonne_km;
    car_km += other.car_km;
    for (const auto& [cargo, mass] : other.cargo) {
        auto& here = this->cargo[cargo];
        here.loaded_kg += mass.loaded_kg;
        here.unloaded_kg += mass.unloaded_kg;
    }
}

std::map<std::string, double> IndustryStats::by_cargo(const std::span<const Load> loads) {
    std::map<std::string, double> out;
    for (const auto& load : loads) {
        if (load.mass_kg > 0.0) out[load.cargo] += load.mass_kg;
    }
    return out;
}

void IndustryStats::set_loads(const std::uint32_t car, const std::span<const Load> loads, const std::string_view player,
                              const std::span<const Load> before) {
    auto [entry, fresh] = cars_.try_emplace(car);
    auto& c = entry->second;
    if (fresh) {
        c.loads = by_cargo(before);
        c.mass_kg = 0.0;
        for (const auto& [_, kg] : c.loads) c.mass_kg += kg;
    }
    auto now = by_cargo(loads);
    double mass = 0.0;
    for (const auto& [_, kg] : now) mass += kg;

    const std::string who(player);
    bool changed = false;
    if (!who.empty()) {
        auto& record = players_[who];
        // Each cargo's growth loaded, its shrinking unloaded.
        std::set<std::string> cargos;
        for (const auto& [cargo, _] : c.loads) cargos.insert(cargo);
        for (const auto& [cargo, _] : now) cargos.insert(cargo);
        for (const auto& cargo : cargos) {
            const auto was = c.loads.contains(cargo) ? c.loads.at(cargo) : 0.0;
            const auto is = now.contains(cargo) ? now.at(cargo) : 0.0;
            const double delta = is - was;
            if (delta > 0.0) {
                record.loaded_kg += delta;
                record.cargo[cargo].loaded_kg += delta;
                changed = true;
            } else if (delta < 0.0) {
                record.unloaded_kg -= delta;
                record.cargo[cargo].unloaded_kg -= delta;
                changed = true;
            }
        }
        if (c.mass_kg < empty_kg && mass >= empty_kg) {
            ++record.cars_loaded;
            changed = true;
        } else if (c.mass_kg >= empty_kg && mass < empty_kg) {
            ++record.cars_unloaded;
            changed = true;
        }
    }
    // A new loading (from empty) or an emptied car: its run starts again.
    if ((c.mass_kg < empty_kg) != (mass < empty_kg)) {
        c.run.clear();
        c.counted.clear();
    }
    c.loads = std::move(now);
    c.mass_kg = mass;
    if (changed) ++changes_;
}

void IndustryStats::know_loads(const std::uint32_t car, const std::span<const Load> loads) {
    auto& c = cars_[car];
    c.loads = by_cargo(loads);
    c.mass_kg = 0.0;
    for (const auto& [_, kg] : c.loads) c.mass_kg += kg;
}

void IndustryStats::ran(const std::span<const std::uint32_t> cars, const double metres, const std::string_view player) {
    if (player.empty() || metres <= 0.0) return;
    const std::string who(player);
    IndustryRecord* record = nullptr;
    const double km = metres / 1000.0;
    for (const auto id : cars) {
        const auto found = cars_.find(id);
        if (found == cars_.end() || found->second.mass_kg < empty_kg) continue;
        auto& c = found->second;
        if (!record) record = &players_[who];
        record->tonne_km += c.mass_kg / 1000.0 * km;
        record->car_km += km;
        auto& run = c.run[who];
        run += metres;
        if (run >= moved_metres && c.counted.insert(who).second) ++record->cars_moved;
    }
    if (record) ++changes_;
}

IndustryRecord IndustryStats::total() const {
    IndustryRecord sum;
    for (const auto& [_, record] : players_) sum.add(record);
    return sum;
}

void IndustryStats::clear(std::string since) {
    players_.clear();
    for (auto& [_, c] : cars_) {
        c.run.clear();
        c.counted.clear();
    }
    since_ = std::move(since);
    ++changes_;
}

std::string IndustryStats::json() const {
    namespace j = core::json5;
    std::string out = "{\n  \"format\": \"openrts-industry-stats\",\n  \"version\": 1,\n  \"since\": " + j::quote(since_) + ",\n  \"players\": [";
    bool first = true;
    for (const auto& [nick, r] : players_) {
        out += first ? "\n" : ",\n";
        first = false;
        out += "    {\"nick\": " + j::quote(nick) + ", \"loaded_kg\": " + j::number(r.loaded_kg) + ", \"unloaded_kg\": " + j::number(r.unloaded_kg) +
               ", \"cars_loaded\": " + j::number(r.cars_loaded) + ", \"cars_unloaded\": " + j::number(r.cars_unloaded) +
               ", \"cars_moved\": " + j::number(r.cars_moved) + ", \"tonne_km\": " + j::number(r.tonne_km) + ", \"car_km\": " + j::number(r.car_km) +
               ", \"cargo\": {";
        bool first_cargo = true;
        for (const auto& [cargo, mass] : r.cargo) {
            out += first_cargo ? "" : ", ";
            first_cargo = false;
            out += j::quote(cargo) + ": {\"loaded_kg\": " + j::number(mass.loaded_kg) + ", \"unloaded_kg\": " + j::number(mass.unloaded_kg) + "}";
        }
        out += "}}";
    }
    out += first ? "]\n}\n" : "\n  ]\n}\n";
    return out;
}

bool IndustryStats::read_json(const std::string_view text, std::string& error) {
    const auto parsed = core::json5::parse(text);
    if (!parsed.ok()) {
        error = parsed.error;
        return false;
    }
    const auto& root = *parsed.value;
    const auto* format = root.find("format");
    if (!format || !format->is_string() || format->string != "openrts-industry-stats") {
        error = tr("not openRTS's industry statistics");
        return false;
    }
    const auto number = [](const core::json5::Value& object, const std::string_view key) {
        const auto* v = object.find(key);
        return v && v->is_number() ? v->number : 0.0;
    };
    std::map<std::string, IndustryRecord> players;
    if (const auto* list = root.find("players"); list && list->is_array()) {
        for (const auto& p : list->items) {
            const auto* nick = p.find("nick");
            if (!nick || !nick->is_string() || nick->string.empty()) continue;
            auto& r = players[nick->string];
            r.loaded_kg = number(p, "loaded_kg");
            r.unloaded_kg = number(p, "unloaded_kg");
            r.cars_loaded = static_cast<std::uint32_t>(number(p, "cars_loaded"));
            r.cars_unloaded = static_cast<std::uint32_t>(number(p, "cars_unloaded"));
            r.cars_moved = static_cast<std::uint32_t>(number(p, "cars_moved"));
            r.tonne_km = number(p, "tonne_km");
            r.car_km = number(p, "car_km");
            if (const auto* cargo = p.find("cargo"); cargo && cargo->is_object()) {
                for (const auto& [name, mass] : cargo->members) {
                    r.cargo[name] = CargoMass{.loaded_kg = number(mass, "loaded_kg"), .unloaded_kg = number(mass, "unloaded_kg")};
                }
            }
        }
    }
    players_ = std::move(players);
    const auto* since = root.find("since");
    since_ = since && since->is_string() ? since->string : std::string{};
    ++changes_;
    return true;
}

namespace {

// A number with a decimal comma (a Russian spreadsheet's).
[[nodiscard]] std::string decimal(const double value, const int digits) {
    char text[64];
    std::snprintf(text, sizeof text, "%.*f", digits, value);
    std::string out(text);
    std::replace(out.begin(), out.end(), '.', ',');
    return out;
}

// A field: quoted when it holds the separator, a quote or a line break.
[[nodiscard]] std::string field(const std::string& text) {
    if (text.find_first_of(";\"\r\n") == std::string::npos) return text;
    std::string out = "\"";
    for (const char c : text) {
        if (c == '"') out += '"';
        out += c;
    }
    return out + "\"";
}

} // namespace

std::string IndustryStats::csv(const std::function<std::string(const std::string&)>& cargo_name) const {
    std::string out = "\xEF\xBB\xBF";
    out += field(tr("Player")) + ";" + field(tr("Loaded, t")) + ";" + field(tr("Cars loaded")) + ";" + field(tr("Unloaded, t")) + ";" +
           field(tr("Cars unloaded")) + ";" + field(tr("Loaded cars moved")) + ";" + field(tr("Tonne-km")) + ";" + field(tr("Loaded car-km")) +
           "\r\n";
    const auto row = [&](const std::string& name, const IndustryRecord& r) {
        out += field(name) + ";" + decimal(r.loaded_kg / 1000.0, 2) + ";" + std::to_string(r.cars_loaded) + ";" + decimal(r.unloaded_kg / 1000.0, 2) + ";" +
               std::to_string(r.cars_unloaded) + ";" + std::to_string(r.cars_moved) + ";" + decimal(r.tonne_km, 1) + ";" + decimal(r.car_km, 2) +
               "\r\n";
    };
    for (const auto& [nick, r] : players_) row(nick, r);
    const auto sum = total();
    row(tr("Total"), sum);
    out += "\r\n" + field(tr("Cargo")) + ";" + field(tr("Loaded, t")) + ";" + field(tr("Unloaded, t")) + "\r\n";
    for (const auto& [cargo, mass] : sum.cargo) {
        out += field(cargo_name ? cargo_name(cargo) : cargo) + ";" + decimal(mass.loaded_kg / 1000.0, 2) + ";" + decimal(mass.unloaded_kg / 1000.0, 2) +
               "\r\n";
    }
    return out;
}

} // namespace openrts::server
