// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <openrts/tape/train_kind.hpp>

// openRTS's brake journal beside a tape (docs/tape.md, "The brake log"):
// <tape>_trainlog_openrts.csv next to <tape>_trainlog_rts.txt, UTF-8 with a
// BOM, ';' between the fields, a header again when the cars change; a row
// twice a second and one more at every change of a handle, the change named
// in its событие column ("кран V", "ЭПТ вкл", "экстренное"...). Read for the
// tape's paper, its table and its analysis: only the columns they use are
// kept (a journal of hours holds millions of fields).
namespace openrts::tape {

struct JournalRow {
    double since_start{};     // с_начала: game seconds since the tape started
    std::int32_t clock = -1;  // время: seconds into the day, -1 unreadable
    std::string event;        // событие, as written ("" none)
    std::string valve;        // кран: the 395's position (I..VI), "-" or "" when not known
    std::string signal;       // сигнал: the aspect's name (STOP, CLEAR_2...), "" none
    int epk_key = -1;         // АЛСН_вкл: the ЭПК key (Engine::ALSNOn) 1 on, 0 off; -1 not known
    int sliding = -1;         // тележек_в_юзе: bogies sliding; -1 not known
    // огонь_АЛСН: the cab's locomotive signal (Cabin::Signal.Aspect[0]: 0 К,
    // 1 КЖ, 2 Б, 3 .. 5 Ж, 6 .. 7 З, 8 out); -1 not known.
    int cab_signal = -1;
    // станция: the station the train is in (between its entry signals), ""
    // on a line between stations; `station_known` false: no such column
    // (the game does not write it yet: the tape's stations not known).
    std::string station;
    bool station_known = false;
    // The columns at the rows' end (JournalExtra; empty in older journals,
    // and where the game does not know them): -1, 0, "" then.
    std::uint32_t train_number{};
    TrainKind kind = TrainKind::unknown;
    std::string kind_by;       // вид_по: "состав", "номер", "вагоны"
    std::string emergency_cause;
    std::string klub;          // "КЛУБ-У", "БЛОК"
    std::string klub_mode;     // "поездной", "маневровый", "двойная тяга"
    int map = -1;              // ЭК: 1 the electronic map's mode, 0 without it
    int k799 = -1;             // К799: 1 the command in force
    float track_limit = -1.0f; // установленная_кмч, km/h
    int slipping = -1;         // осей_в_боксовании
    int vk = -1;               // ВК: JournalExtra::vk
};

// The columns the game writes at the end of every row (after the cars'),
// for the tape's analysis (docs/tape.md, "The brake log"), the same names
// written and read here. Unknown values (another program's device, a train
// whose DLL keeps them) are written empty, never guessed.
struct JournalExtra {
    std::uint32_t train_number{};   // the number entered (the КЛУБ's, else САВПЭ's); 0 none
    KindFound kind;                 // train_kind(): by the makeup, the number, the cars
    // What asked the emergency braking going on (the engine's request) or
    // started this row (a car's front): journal_cause_* below, ", " between.
    std::string emergency_cause;
    std::string klub;               // openRTS's КЛУБ on the car: "КЛУБ-У" or "БЛОК"; "" none
    std::string klub_mode;          // its mode: "поездной", "маневровый", "двойная тяга"
    int map = -1;                   // the ЭК's mode (a track entered the map knows): 1, 0; -1 no КЛУБ
    int k799 = -1;                  // command К799 in force: 1, 0; -1 no КЛУБ
    float track_limit_kmh = -1.0f;  // the speed set for the track (the posts' for the train's category, else the route's), km/h
    int slipping_axles = -1;        // axles slipping under traction (боксование) in the train; -1 not known
    // The КЛУБ's ВК pressed and taken, in force: 1 on КЖ standing (up to
    // 20 km/h past the signal at stop until the codes come), 2 with the РБ
    // on К standing (Б: shunting); 0 none; -1 no КЛУБ of openRTS's.
    int vk = -1;
};
inline constexpr const char* journal_cause_valve = "кран машиниста";       // the driver's valve in VI
inline constexpr const char* journal_cause_epk = "ЭПК";                    // the ЭПК tripped (vigilance, the КЛУБ)
inline constexpr const char* journal_cause_kon = "КОН";                    // the КЛУБ's КОН vented
inline constexpr const char* journal_cause_open_end = "открытый конец ТМ"; // an emergency accelerator at an open end
inline constexpr const char* journal_cause_fast_fall = "ускоритель экстренного"; // the pipe fell fast at a car
inline constexpr const char* journal_cause_script = "скрипт ВР";           // a distributor's script
// ";номер_поезда;вид_движения;..." and a row's cells for it (each with the ';' before it).
[[nodiscard]] std::string journal_extra_header();
[[nodiscard]] std::string journal_extra_cells(const JournalExtra& extra);

// The journal of a tape: the file's name with _openrts.csv for _rts.txt
// (another name: the name with .openrts.csv added), as the game writes it.
[[nodiscard]] std::filesystem::path journal_path(const std::filesystem::path& tape);
// The tape of a journal (a journal dropped on the program opens its tape):
// nullopt when the name is not a journal's.
[[nodiscard]] std::optional<std::filesystem::path> tape_of_journal(const std::filesystem::path& journal);

// The columns of the header in force (-1: not in it).
struct JournalColumns {
    int time = -1, since = -1, event = -1, valve = -1, signal = -1, epk_key = -1, sliding = -1, cab_signal = -1, station = -1;
    int number = -1, kind = -1, kind_by = -1, cause = -1, klub = -1, mode = -1, map = -1, k799 = -1, limit = -1, slipping = -1, vk = -1;
};

// A journal read as it grows (also the one being written): refresh() reads
// the whole rows added since the last one; a file made anew is read again.
class JournalReader {
public:
    explicit JournalReader(std::filesystem::path path) : path_(std::move(path)) {}
    // True when rows came (or the file was read anew).
    bool refresh();
    [[nodiscard]] const std::filesystem::path& path() const noexcept { return path_; }
    [[nodiscard]] const std::vector<JournalRow>& rows() const noexcept { return rows_; }
    [[nodiscard]] bool readable() const noexcept { return readable_; }

private:
    std::filesystem::path path_;
    std::vector<JournalRow> rows_;
    std::uint64_t offset_ = 0;
    bool readable_ = false;
    JournalColumns columns_;
};

// One row of the journal as text read from a file (for tests): a header row
// sets the columns, false; a data row fills `row`, true.
bool read_journal_line(std::string_view line, JournalColumns& columns, JournalRow& row);

// The train's number and kind as the journal last gives them (none: 0,
// unknown).
[[nodiscard]] std::pair<std::uint32_t, TrainKind> journal_train(const std::vector<JournalRow>& rows);

// The tape's line a journal's row falls on: the tape writes its line k
// (from 0) when k + 1 game seconds passed since it started, the journal
// counts the same seconds (с_начала).
[[nodiscard]] std::size_t journal_line(double since_start, std::size_t tape_lines);

// What a row's event says, by its most telling part.
enum class EventKind : std::uint8_t {
    start,           // начало
    valve,           // кран V
    ep,              // ЭПТ вкл / выкл
    independent,     // вспом 1.5
    throttle,        // контроллер 3
    reverser,        // реверс 1
    emergency,       // экстренное (the valve's VI, the ЭПК, a DLL's vent)
    emergency_front, // волна экстренного от вагона N: why
    emergency_off,   // экстренное снято
    other,
};

struct JournalEvent {
    std::size_t line{};       // the tape's line
    double since_start{};
    EventKind kind = EventKind::other;
    std::string text;         // as written
    std::string valve;        // the row's кран
    std::string cause;        // the row's причина_экстренного ("" none or not known)
};

// The rows with an event, on the tape's lines.
[[nodiscard]] std::vector<JournalEvent> journal_events(const std::vector<JournalRow>& rows, std::size_t tape_lines);
[[nodiscard]] EventKind event_kind(std::string_view text);
[[nodiscard]] bool is_emergency(EventKind kind) noexcept;
// A short form for the paper: the first part (before ", ") cut to `most`
// characters (UTF-8 whole), "…" when cut.
[[nodiscard]] std::string short_event(std::string_view text, std::size_t most = 24);

// For each tape line, the journal's row in force there (the last at or
// before it), or SIZE_MAX before the first.
[[nodiscard]] std::vector<std::size_t> journal_rows_by_line(const std::vector<JournalRow>& rows, std::size_t tape_lines);

} // namespace openrts::tape
