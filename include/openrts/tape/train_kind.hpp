// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

// A train's kind of traffic (вид движения), whose norms differ for the
// tape's analysis (docs/tape.md): freight, passenger, a multiple unit
// (МВПС: electric and diesel trains). The game's brake journal writes it,
// openrts-tape reads it (and lets the user choose it for a tape without).
// Header only.
//
// First by the train's makeup (a multiple unit), then by its number (the
// testers' numbering: 2001–2998 freight, 301–698 passenger, 6001–6998
// suburban, a passenger train when not a multiple unit), then by its cars
// when they are all of one kind; otherwise not known (never guessed).
namespace openrts::tape {

enum class TrainKind : std::uint8_t { unknown, freight, passenger, multiple_unit, other };
// What told the kind.
enum class KindBy : std::uint8_t { none, makeup, number, cars };

// What a train is made of.
struct TrainMakeup {
    std::size_t cars{};
    std::size_t traction{};        // engines that pull (MaxPower 10 kW and more)
    std::size_t seated_traction{}; // of them, with seats (PassengerCapacity > 0)
    std::size_t seated_engines{};  // any engine with seats (a coach made an engine too)
    std::size_t passenger_cars{};  // Type ( Carriage ) wagons
    std::size_t freight_cars{};    // Type ( Freight ) wagons
    double length{};               // m
};

// An engine that pulls: not a coach or a crane made an engine (RTS content
// gives them 0.1 hp, a cab car 1 kW).
inline constexpr float traction_power_w = 10000.0f;

// A multiple unit: motor and trailer cars, no locomotive. RTS content shows
// it by the seats: every engine that pulls carries passengers (ЭД4М, ЭД9М,
// Д1: a locomotive has none); or every car is an engine that pulls, more
// than an engine alone (up to 4 sections and 70 m, as the server's consist
// summaries count it), some with seats (power cars without seats and
// motor cars with them). Engines coupled with no seats at all (locomotives
// sent coupled) are none; nor a locomotive with coaches made engines.
[[nodiscard]] constexpr bool multiple_unit(const TrainMakeup& m) noexcept {
    if (m.traction == 0) return false;
    if (m.seated_traction == m.traction) return true;
    const bool engine_alone = m.cars <= 4 && m.length <= 70.0;
    return m.traction == m.cars && !engine_alone && m.seated_engines > 0;
}

// A passenger train behind a locomotive: no multiple unit, its coaches
// (those made engines too) at least as many as its freight cars.
[[nodiscard]] constexpr bool hauled_passenger(const TrainMakeup& m) noexcept {
    const auto coaches = m.passenger_cars + (m.seated_engines - m.seated_traction);
    return m.traction > 0 && !multiple_unit(m) && coaches > 0 && coaches >= m.freight_cars;
}

// By the number alone: 2001–2998 freight, 301–698 passenger, 6001–6998 a
// suburban train (passenger, unless its makeup is a multiple unit's), any
// other number "other"; none: unknown.
[[nodiscard]] constexpr TrainKind train_kind_of_number(const std::uint32_t number) noexcept {
    if (number == 0) return TrainKind::unknown;
    if (number >= 2001 && number <= 2998) return TrainKind::freight;
    if (number >= 301 && number <= 698) return TrainKind::passenger;
    if (number >= 6001 && number <= 6998) return TrainKind::passenger;
    return TrainKind::other;
}

struct KindFound {
    TrainKind kind = TrainKind::unknown;
    KindBy by = KindBy::none;
};

[[nodiscard]] constexpr KindFound train_kind(const TrainMakeup& m, const std::uint32_t number) noexcept {
    if (multiple_unit(m)) return {TrainKind::multiple_unit, KindBy::makeup};
    if (const auto k = train_kind_of_number(number); k == TrainKind::freight || k == TrainKind::passenger) return {k, KindBy::number};
    if (m.passenger_cars > 0 && m.freight_cars == 0) return {TrainKind::passenger, KindBy::cars};
    if (m.freight_cars > 0 && m.passenger_cars == 0) return {TrainKind::freight, KindBy::cars};
    if (number) return {TrainKind::other, KindBy::number};
    return {};
}

// As the journal's вид_движения and вид_по columns write them ("" unknown).
[[nodiscard]] constexpr std::string_view train_kind_journal_name(const TrainKind kind) noexcept {
    switch (kind) {
    case TrainKind::freight: return "грузовой";
    case TrainKind::passenger: return "пассажирский";
    case TrainKind::multiple_unit: return "МВПС";
    case TrainKind::other: return "прочее";
    default: return "";
    }
}

[[nodiscard]] constexpr TrainKind train_kind_from_journal_name(const std::string_view name) noexcept {
    if (name == "грузовой") return TrainKind::freight;
    if (name == "пассажирский") return TrainKind::passenger;
    if (name == "МВПС") return TrainKind::multiple_unit;
    if (name == "прочее") return TrainKind::other;
    return TrainKind::unknown;
}

[[nodiscard]] constexpr std::string_view kind_by_journal_name(const KindBy by) noexcept {
    switch (by) {
    case KindBy::makeup: return "состав";
    case KindBy::number: return "номер";
    case KindBy::cars: return "вагоны";
    default: return "";
    }
}

// As the rules file names it (tape-rules.json5: kinds, per-kind thresholds).
[[nodiscard]] constexpr std::string_view train_kind_id(const TrainKind kind) noexcept {
    switch (kind) {
    case TrainKind::freight: return "freight";
    case TrainKind::passenger: return "passenger";
    case TrainKind::multiple_unit: return "multiple_unit";
    case TrainKind::other: return "other";
    default: return "unknown";
    }
}

[[nodiscard]] constexpr TrainKind train_kind_from_id(const std::string_view id) noexcept {
    if (id == "freight") return TrainKind::freight;
    if (id == "passenger") return TrainKind::passenger;
    if (id == "multiple_unit") return TrainKind::multiple_unit;
    if (id == "other") return TrainKind::other;
    return TrainKind::unknown;
}

// The kinds the norms are given for (the testers': three), and "other".
inline constexpr TrainKind normed_kinds[] = {TrainKind::freight, TrainKind::passenger, TrainKind::multiple_unit};
inline constexpr TrainKind train_kinds[] = {TrainKind::freight, TrainKind::passenger, TrainKind::multiple_unit, TrainKind::other};

} // namespace openrts::tape
