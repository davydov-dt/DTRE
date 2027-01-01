// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/tape/journal.hpp>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <system_error>

namespace openrts::tape {
namespace {

namespace fs = std::filesystem;

constexpr std::string_view bom = "\xEF\xBB\xBF";

[[nodiscard]] std::vector<std::string_view> split(std::string_view line) {
    std::vector<std::string_view> out;
    for (std::size_t start = 0;;) {
        const auto at = line.find(';', start);
        out.push_back(line.substr(start, at == std::string_view::npos ? std::string_view::npos : at - start));
        if (at == std::string_view::npos) break;
        start = at + 1;
    }
    return out;
}

[[nodiscard]] bool number(std::string_view text, double& out) {
    while (!text.empty() && text.front() == ' ') text.remove_prefix(1);
    while (!text.empty() && text.back() == ' ') text.remove_suffix(1);
    if (text.empty()) return false;
    const auto result = std::from_chars(text.data(), text.data() + text.size(), out);
    return result.ec == std::errc{} && std::isfinite(out);
}

// "19:30:29": seconds into the day.
[[nodiscard]] std::int32_t clock_of(std::string_view text) {
    int h = 0, m = 0, s = 0;
    const auto two = [&](const std::size_t at, int& out) {
        if (at + 2 > text.size()) return false;
        return std::from_chars(text.data() + at, text.data() + at + 2, out).ec == std::errc{};
    };
    if (text.size() < 8 || text[2] != ':' || text[5] != ':' || !two(0, h) || !two(3, m) || !two(6, s)) return -1;
    return h * 3600 + m * 60 + s;
}

[[nodiscard]] std::string_view cell(const std::vector<std::string_view>& cells, const int at) {
    return at >= 0 && static_cast<std::size_t>(at) < cells.size() ? cells[static_cast<std::size_t>(at)] : std::string_view{};
}

[[nodiscard]] bool ends_with(const std::wstring& text, const std::wstring& tail) {
    return text.size() > tail.size() && text.compare(text.size() - tail.size(), tail.size(), tail) == 0;
}

// A whole number cell, else `none` (an empty cell: not known).
[[nodiscard]] int whole(const std::string_view text, const int none = -1) {
    double value = 0.0;
    return number(text, value) ? static_cast<int>(std::lround(value)) : none;
}

} // namespace

std::string journal_extra_header() {
    return ";номер_поезда;вид_движения;вид_по;причина_экстренного;КЛУБ;режим_КЛУБ;ЭК;К799;установленная_кмч;осей_в_боксовании;ВК";
}

std::string journal_extra_cells(const JournalExtra& e) {
    std::string out;
    out += ';';
    if (e.train_number) out += std::to_string(e.train_number);
    out += ';';
    out += train_kind_journal_name(e.kind.kind);
    out += ';';
    out += kind_by_journal_name(e.kind.by);
    out += ';';
    out += e.emergency_cause;
    out += ';';
    out += e.klub;
    out += ';';
    out += e.klub_mode;
    out += ';';
    if (e.map >= 0) out += std::to_string(e.map);
    out += ';';
    if (e.k799 >= 0) out += std::to_string(e.k799);
    out += ';';
    if (e.track_limit_kmh >= 0.0f) {
        char text[32];
        std::snprintf(text, sizeof text, "%.0f", static_cast<double>(e.track_limit_kmh));
        out += text;
    }
    out += ';';
    if (e.slipping_axles >= 0) out += std::to_string(e.slipping_axles);
    out += ';';
    if (e.vk >= 0) out += std::to_string(e.vk);
    return out;
}

fs::path journal_path(const fs::path& tape) {
    auto name = tape.filename().wstring();
    const std::wstring tail = L"_rts.txt";
    if (ends_with(name, tail)) {
        name.replace(name.size() - tail.size(), tail.size(), L"_openrts.csv");
    } else {
        name += L".openrts.csv";
    }
    return tape.parent_path() / name;
}

std::optional<fs::path> tape_of_journal(const fs::path& journal) {
    auto name = journal.filename().wstring();
    if (ends_with(name, L"_openrts.csv")) {
        name.replace(name.size() - 12, 12, L"_rts.txt");
        return journal.parent_path() / name;
    }
    if (ends_with(name, L".openrts.csv")) {
        name.resize(name.size() - 12);
        return journal.parent_path() / name;
    }
    return std::nullopt;
}

bool read_journal_line(std::string_view line, JournalColumns& columns, JournalRow& row) {
    while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.remove_suffix(1);
    if (line.starts_with(bom)) line.remove_prefix(bom.size());
    if (line.empty()) return false;
    const auto cells = split(line);
    if (cells.front() == "время") {
        columns = {};
        for (std::size_t i = 0; i < cells.size(); ++i) {
            const auto name = cells[i];
            const int at = static_cast<int>(i);
            if (name == "время") columns.time = at;
            else if (name == "с_начала") columns.since = at;
            else if (name == "событие") columns.event = at;
            else if (name == "кран") columns.valve = at;
            else if (name == "сигнал") columns.signal = at;
            else if (name == "АЛСН_вкл") columns.epk_key = at;
            else if (name == "огонь_АЛСН") columns.cab_signal = at;
            else if (name == "станция") columns.station = at;
            else if (name == "тележек_в_юзе") columns.sliding = at;
            else if (name == "номер_поезда") columns.number = at;
            else if (name == "вид_движения") columns.kind = at;
            else if (name == "вид_по") columns.kind_by = at;
            else if (name == "причина_экстренного") columns.cause = at;
            else if (name == "КЛУБ") columns.klub = at;
            else if (name == "режим_КЛУБ") columns.mode = at;
            else if (name == "ЭК") columns.map = at;
            else if (name == "К799") columns.k799 = at;
            else if (name == "установленная_кмч") columns.limit = at;
            else if (name == "осей_в_боксовании") columns.slipping = at;
            else if (name == "ВК") columns.vk = at;
        }
        return false;
    }
    if (columns.since < 0) return false;
    double since = 0.0;
    if (!number(cell(cells, columns.since), since)) return false;
    row = {};
    row.since_start = since;
    row.clock = clock_of(cell(cells, columns.time));
    row.event = std::string(cell(cells, columns.event));
    row.valve = std::string(cell(cells, columns.valve));
    row.signal = std::string(cell(cells, columns.signal));
    row.epk_key = whole(cell(cells, columns.epk_key));
    row.sliding = whole(cell(cells, columns.sliding));
    row.cab_signal = whole(cell(cells, columns.cab_signal));
    row.station = std::string(cell(cells, columns.station));
    row.station_known = columns.station >= 0;
    row.train_number = static_cast<std::uint32_t>((std::max)(0, whole(cell(cells, columns.number), 0)));
    row.kind = train_kind_from_journal_name(cell(cells, columns.kind));
    row.kind_by = std::string(cell(cells, columns.kind_by));
    row.emergency_cause = std::string(cell(cells, columns.cause));
    row.klub = std::string(cell(cells, columns.klub));
    row.klub_mode = std::string(cell(cells, columns.mode));
    row.map = whole(cell(cells, columns.map));
    row.k799 = whole(cell(cells, columns.k799));
    if (double limit = 0.0; number(cell(cells, columns.limit), limit)) row.track_limit = static_cast<float>(limit);
    row.slipping = whole(cell(cells, columns.slipping));
    row.vk = whole(cell(cells, columns.vk));
    return true;
}

std::pair<std::uint32_t, TrainKind> journal_train(const std::vector<JournalRow>& rows) {
    // The last row that tells either (a number entered late, the cars changed).
    std::uint32_t number = 0;
    TrainKind kind = TrainKind::unknown;
    for (auto it = rows.rbegin(); it != rows.rend() && (number == 0 || kind == TrainKind::unknown); ++it) {
        if (number == 0) number = it->train_number;
        if (kind == TrainKind::unknown) kind = it->kind;
    }
    return {number, kind};
}

bool JournalReader::refresh() {
    std::ifstream in(path_, std::ios::binary);
    readable_ = in.good();
    if (!readable_) return false;
    in.seekg(0, std::ios::end);
    const auto size = static_cast<std::uint64_t>(in.tellg());
    bool changed = false;
    if (size < offset_) {
        rows_.clear();
        offset_ = 0;
        columns_ = {};
        changed = true;
    }
    if (size == offset_) return changed;
    in.seekg(static_cast<std::streamoff>(offset_));
    std::string text(static_cast<std::size_t>(size - offset_), '\0');
    in.read(text.data(), static_cast<std::streamsize>(text.size()));
    text.resize(static_cast<std::size_t>(in.gcount()));
    const auto end = text.rfind('\n');
    if (end == std::string::npos) return changed;
    JournalColumns columns = columns_;
    std::string_view rest(text.data(), end + 1);
    while (!rest.empty()) {
        const auto newline = rest.find('\n');
        const auto line = rest.substr(0, newline);
        rest.remove_prefix(newline + 1);
        JournalRow row;
        if (read_journal_line(line, columns, row)) rows_.push_back(std::move(row));
    }
    columns_ = columns;
    offset_ += end + 1;
    return true;
}

std::size_t journal_line(const double since_start, const std::size_t tape_lines) {
    if (tape_lines == 0) return 0;
    const double line = std::round(since_start) - 1.0;
    if (line <= 0.0) return 0;
    return (std::min)(static_cast<std::size_t>(line), tape_lines - 1);
}

EventKind event_kind(const std::string_view text) {
    // Its parts, ", " between them (a front's reason may hold a comma: its
    // parts then are read as others).
    bool emergency = false, front = false, off = false, valve = false, ep = false, independent = false, throttle = false,
         reverser = false, start = false;
    for (std::size_t from = 0; from <= text.size();) {
        auto at = text.find(", ", from);
        if (at == std::string_view::npos) at = text.size();
        const auto part = text.substr(from, at - from);
        if (part.starts_with("волна экстренного")) front = true;
        else if (part == "экстренное") emergency = true;
        else if (part == "экстренное снято") off = true;
        else if (part.starts_with("кран ")) valve = true;
        else if (part.starts_with("ЭПТ ")) ep = true;
        else if (part.starts_with("вспом ")) independent = true;
        else if (part.starts_with("контроллер ")) throttle = true;
        else if (part.starts_with("реверс ")) reverser = true;
        else if (part == "начало") start = true;
        from = at + 2;
    }
    if (emergency) return EventKind::emergency;
    if (front) return EventKind::emergency_front;
    if (off) return EventKind::emergency_off;
    if (valve) return EventKind::valve;
    if (ep) return EventKind::ep;
    if (independent) return EventKind::independent;
    if (throttle) return EventKind::throttle;
    if (reverser) return EventKind::reverser;
    if (start) return EventKind::start;
    return EventKind::other;
}

bool is_emergency(const EventKind kind) noexcept { return kind == EventKind::emergency || kind == EventKind::emergency_front; }

std::vector<JournalEvent> journal_events(const std::vector<JournalRow>& rows, const std::size_t tape_lines) {
    std::vector<JournalEvent> out;
    for (const auto& row : rows) {
        if (row.event.empty()) continue;
        JournalEvent e;
        e.line = journal_line(row.since_start, tape_lines);
        e.since_start = row.since_start;
        e.kind = event_kind(row.event);
        e.text = row.event;
        e.valve = row.valve;
        e.cause = row.emergency_cause;
        out.push_back(std::move(e));
    }
    return out;
}

std::string short_event(const std::string_view text, const std::size_t most) {
    auto first = text.substr(0, text.find(", "));
    // A front's "волна экстренного от вагона 47: why": up to its colon.
    if (const auto colon = first.find(": "); colon != std::string_view::npos) first = first.substr(0, colon);
    std::size_t characters = 0, at = 0;
    while (at < first.size() && characters < most) {
        const auto c = static_cast<unsigned char>(first[at]);
        at += c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
        ++characters;
    }
    if (at >= first.size()) return std::string(first);
    return std::string(first.substr(0, at)) + "\xE2\x80\xA6"; // …
}

std::vector<std::size_t> journal_rows_by_line(const std::vector<JournalRow>& rows, const std::size_t tape_lines) {
    std::vector<std::size_t> out(tape_lines, SIZE_MAX);
    std::size_t row = 0;
    std::size_t in_force = SIZE_MAX;
    for (std::size_t line = 0; line < tape_lines; ++line) {
        // Line k is written k + 1 s after the start: the rows up to then.
        const double until = static_cast<double>(line) + 1.0 + 1e-6;
        while (row < rows.size() && rows[row].since_start <= until) in_force = row++;
        out[line] = in_force;
    }
    return out;
}

} // namespace openrts::tape
