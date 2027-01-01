// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/tape/table.hpp>

#include <openrts/ui/text.hpp>

#include <cmath>
#include <cstdio>
#include <fstream>
#include <system_error>

namespace openrts::tape {
namespace {

using ui::tr;

// Ids in the order of the table; titles with their units (English keys).
const Column columns[] = {
    {"line", "line", true, true},
    {"time", "game time", true, false},
    {"clock", "computer time", false, false},
    {"path", "path, km", true, true},
    {"km", "kilometre", true, true},
    {"speed", "speed, km/h", true, true},
    {"limit", "limit, km/h", true, true},
    {"signal", "cab signal", true, false},
    {"signal_m", "to the signal, m", true, true},
    {"bp", "BP, kgf/cm2", true, true},
    {"bc", "BC, kgf/cm2", true, true},
    {"ibc", "independent BC, kgf/cm2", true, true},
    {"er", "ER, kgf/cm2", true, true},
    {"ep", "EP brake", true, true},
    {"valve", "driver's valve (journal)", true, false},
    {"throttle", "throttle position", true, true},
    {"sand", "sand", false, true},
    {"pantographs", "pantographs up", false, false},
    {"consumption", "consumption", false, true},
    {"grade", "grade, per mille", true, true},
    {"height", "height, m", false, true},
    {"klub", "KLUB permitted, km/h", false, true},
    {"klub_why", "KLUB: why", false, false},
    {"set_limit", "the track's set speed, km/h (journal)", false, true},
    {"klub_unit", "KLUB or BLOK (journal)", false, false},
    {"klub_mode", "KLUB mode (journal)", false, false},
    {"map", "electronic map (journal)", false, false},
    {"k799", "K799 (journal)", false, false},
    {"vk", "VK (journal)", false, false},
    {"epk_key", "EPK key (journal)", false, false},
    {"cab_signal", "cab signal (journal)", false, false},
    {"emergency_cause", "emergency: cause (journal)", false, false},
    {"slipping", "axles slipping (journal)", false, true},
    {"sliding", "bogies sliding (journal)", false, true},
    {"train_number", "train number (journal)", false, true},
    {"train_kind", "kind of traffic (journal)", false, false},
    {"events", "events (journal)", true, false},
    {"findings", "findings", true, false},
    {"mass", "mass, t", false, true},
    {"cars", "cars", false, true},
    {"locomotives", "locomotives working", false, true},
    {"length", "train length, m", false, true},
    {"tile_x", "tile X", false, true},
    {"tile_z", "tile Z", false, true},
    {"x", "X in the tile, m", false, true},
    {"z", "Z in the tile, m", false, true},
    {"kind", "locomotive kind", false, false},
    {"season", "season", false, false},
    {"weather", "weather", false, false},
};

[[nodiscard]] std::string format(const char* pattern, const double value) {
    char text[64];
    std::snprintf(text, sizeof text, pattern, value);
    return text;
}

[[nodiscard]] std::string csv_field(const std::string& text) {
    if (text.find_first_of(";\"\r\n") == std::string::npos) return text;
    std::string out = "\"";
    for (const char c : text) {
        if (c == '"') out += '"';
        out += c;
    }
    out += '"';
    return out;
}

} // namespace

void index_table(TableData& data) {
    const std::size_t n = data.records.size();
    data.events_at.assign(n, {});
    data.findings_at.assign(n, {});
    if (data.events)
        for (std::size_t k = 0; k < data.events->size(); ++k)
            if ((*data.events)[k].line < n) data.events_at[(*data.events)[k].line].push_back(k);
    if (data.findings)
        for (std::size_t k = 0; k < data.findings->size(); ++k) {
            const auto& f = (*data.findings)[k];
            for (std::size_t i = f.line; i <= f.last && i < n; ++i) data.findings_at[i].push_back(k);
        }
}

std::span<const Column> table_columns() { return columns; }

std::string table_cell(const TableData& data, const std::size_t column, const std::size_t line) {
    if (line >= data.records.size() || column >= std::size(columns)) return {};
    const auto& r = data.records[line];
    const std::string_view id = columns[column].id;
    if (id == "line") return std::to_string(line + 1);
    if (id == "time") return clock_text(r.game_time);
    if (id == "clock") return clock_text(r.clock_hour * 3600 + r.clock_minute * 60 + r.clock_second);
    if (id == "path") return format("%.3f", (line < data.distances.size() ? data.distances[line] : 0.0) / 1000.0);
    if (id == "km") return r.ordinate >= 0.0f ? format("%.3f", r.ordinate) : std::string();
    if (id == "speed") return format("%.1f", std::abs(static_cast<double>(r.velocity)) * 3.6);
    if (id == "limit") return r.speed_limit >= 99.9f ? std::string() : format("%.0f", static_cast<double>(r.speed_limit) * 3.6);
    if (id == "signal") return aspect_name(r.signal);
    if (id == "signal_m") return format("%.0f", r.signal_distance);
    if (id == "bp") return format("%.2f", r.train_pipe);
    if (id == "bc") return format("%.2f", r.cylinder);
    if (id == "ibc") return format("%.2f", r.independent);
    if (id == "er") return r.equalising > 0.0f ? format("%.2f", r.equalising) : std::string();
    if (id == "ep") return r.ep ? "1" : "0";
    // The journal's row in force at the line.
    const JournalRow* row = nullptr;
    if (data.journal && data.journal_by_line && line < data.journal_by_line->size()) {
        const auto at = (*data.journal_by_line)[line];
        if (at < data.journal->size()) row = &(*data.journal)[at];
    }
    const auto yes_no = [](const int value) { return value < 0 ? std::string() : value ? std::string(tr("yes")) : std::string(tr("no")); };
    if (id == "valve") return row ? row->valve : std::string();
    if (id == "set_limit") return row && row->track_limit >= 0.0f ? format("%.0f", row->track_limit) : std::string();
    if (id == "klub_unit") return row ? row->klub : std::string();
    if (id == "klub_mode") return row ? row->klub_mode : std::string();
    if (id == "map") return row ? yes_no(row->map) : std::string();
    if (id == "k799") return row ? yes_no(row->k799) : std::string();
    if (id == "vk") {
        // The КЛУБ's ВК taken: 1 on КЖ, 2 with the РБ on К (Б).
        if (!row || row->vk < 0) return std::string();
        return row->vk == 1 ? std::string(tr("on КЖ")) : row->vk == 2 ? std::string(tr("with the РБ (Б)")) : std::string(tr("no"));
    }
    if (id == "epk_key") return row ? (row->epk_key < 0 ? std::string() : row->epk_key ? std::string(tr("key on")) : std::string(tr("key off"))) : std::string();
    if (id == "cab_signal") {
        // Cabin::Signal.Aspect[0] (0 К, 1 КЖ, 2 Б, 3 .. 5 Ж, 6 .. 7 З), out with the ЭПК key off.
        if (!row || row->cab_signal < 0) return std::string();
        const int a = row->cab_signal;
        if (row->epk_key == 0 || a >= 8) return std::string(tr("out"));
        return a == 0 ? "К" : a == 1 ? "КЖ" : a == 2 ? "Б" : a <= 5 ? "Ж" : "З";
    }
    if (id == "emergency_cause") return row ? row->emergency_cause : std::string();
    if (id == "slipping") return row && row->slipping >= 0 ? std::to_string(row->slipping) : std::string();
    if (id == "sliding") return row && row->sliding >= 0 ? std::to_string(row->sliding) : std::string();
    if (id == "train_number") return row && row->train_number ? std::to_string(row->train_number) : std::string();
    if (id == "train_kind") return row && row->kind != TrainKind::unknown ? std::string(train_kind_title(row->kind)) : std::string();
    if (id == "throttle") return std::to_string(r.throttle);
    if (id == "sand") return format("%.2f", r.sanding);
    if (id == "pantographs") {
        const auto up = r.pantographs & 3u;
        return up == 3u ? "1+2" : up == 1u ? "1" : up == 2u ? "2" : "-";
    }
    if (id == "consumption") return format("%.2f", r.consumption);
    if (id == "grade") {
        if (line >= data.profile.grade.size() || !std::isfinite(data.profile.grade[line])) return {};
        return format("%+.1f", std::abs(data.profile.grade[line]) < 0.05 ? 0.0 : static_cast<double>(data.profile.grade[line]));
    }
    if (id == "height") return format("%.2f", r.y);
    if (id == "klub") return r.klub_permitted >= 0.0f ? format("%.0f", r.klub_permitted) : std::string();
    if (id == "klub_why") return r.klub_why;
    if (id == "events") {
        std::string out;
        if (line < data.events_at.size())
            for (const auto k : data.events_at[line]) {
                if (!out.empty()) out += " | ";
                out += (*data.events)[k].text;
            }
        return out;
    }
    if (id == "findings") {
        std::string out;
        if (line < data.findings_at.size())
            for (const auto k : data.findings_at[line]) {
                if (!out.empty()) out += " | ";
                out += "№" + std::to_string(k + 1);
            }
        return out;
    }
    if (id == "mass") return format("%.0f", r.mass / 1000.0);
    if (id == "cars") return std::to_string(r.cars);
    if (id == "locomotives") return std::to_string(r.locomotives);
    if (id == "length") return format("%.1f", r.length);
    if (id == "tile_x") return std::to_string(r.tile_x);
    if (id == "tile_z") return std::to_string(r.tile_z);
    if (id == "x") return format("%.2f", r.x);
    if (id == "z") return format("%.2f", r.z);
    if (id == "kind") return r.kind == 3 ? tr("electric locomotive") : r.kind == 2 ? tr("diesel locomotive") : "-";
    if (id == "season") {
        static const char* const names[] = {"spring", "summer", "autumn", "winter"};
        return r.season < 4 ? tr(names[r.season]) : std::to_string(r.season);
    }
    if (id == "weather") {
        static const char* const names[] = {"clear", "snow", "rain"};
        return r.weather < 3 ? tr(names[r.weather]) : std::to_string(r.weather);
    }
    return {};
}

std::string table_csv(const TableData& data, const std::vector<bool>& shown) {
    const auto take = [&](const std::size_t c) { return shown.empty() || (c < shown.size() && shown[c]); };
    std::string out = "\xEF\xBB\xBF"; // UTF-8, for Excel
    bool first = true;
    for (std::size_t c = 0; c < std::size(columns); ++c) {
        if (!take(c)) continue;
        if (!first) out += ';';
        out += csv_field(tr(columns[c].title));
        first = false;
    }
    out += "\r\n";
    for (std::size_t line = 0; line < data.records.size(); ++line) {
        first = true;
        for (std::size_t c = 0; c < std::size(columns); ++c) {
            if (!take(c)) continue;
            if (!first) out += ';';
            out += csv_field(table_cell(data, c, line));
            first = false;
        }
        out += "\r\n";
    }
    return out;
}

bool export_csv(const std::filesystem::path& file, const TableData& data, const std::vector<bool>& shown, std::string& error) {
    const auto text = table_csv(data, shown);
    std::ofstream out(file, std::ios::binary);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    if (!out) {
        error = ui::trf("cannot write %s", reinterpret_cast<const char*>(file.u8string().c_str()));
        return false;
    }
    return true;
}

std::filesystem::path default_export_path(const std::filesystem::path& tape) {
    auto name = tape.filename().u8string();
    const std::u8string tail = u8"_rts.txt";
    if (name.size() > tail.size() && name.compare(name.size() - tail.size(), tail.size(), tail) == 0) name.resize(name.size() - tail.size());
    name += u8"_таблица.csv";
    return tape.parent_path() / name;
}

} // namespace openrts::tape
