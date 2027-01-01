// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// What a siding's label says of the work done on it (docs/cargo.md,
// "Destinations"). The routes name their places there, not at the pickups:
// a trestle or a crane names no cargo, a rack's is often not the label's.
// «<станция> п.<путь> (<назначение>)» as the station diagrams read it
// (signalling/derive_stations.hpp), and what other routes write: brackets,
// the purpose after the number without them, a number without «п.», no
// number at all («Дачная погрузка песка»).

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace openrts::industry {

// How well a label marks a place of work, the better the larger: of the
// tracks a pickup reaches, those of the best kind are its.
enum class LabelKind : std::uint8_t {
    none,    // no track of cars' work: a platform, a main track, a mark for САУТ
    service, // locomotives and repairs: экипировка, заправка, ПТОЛ, депо, мойка
    idle,    // выставочный, ходовой, отстой, вытяжка
    plain,   // a track's number alone
    purpose, // a purpose without a direction: склад, рампа, кран, терминал
    work,    // погрузка, выгрузка, слив, налив
};

struct SidingLabel {
    std::string name;    // «Краснодар-2»; the whole label when it has no number
    std::string number;  // «18», «10А»; empty: none written
    std::string purpose; // «выгр. зерна», as written; empty: none
    LabelKind kind = LabelKind::none;
    // The direction it names (LabelKind::work; «пог/выг» both).
    bool loads = false;
    bool unloads = false;
    // The words that may name its cargo, case folded: after the direction
    // when there is one, else the purpose's; without the numbers and the
    // words that name none («сыпучих», «грузов»).
    std::vector<std::string> words;
};

[[nodiscard]] SidingLabel read_label(std::string_view text, bool platform = false);

// Two forms of one word («муки» and «мука», «контейнеров» and
// «контейнер»), both case folded: the same beginning, two thirds of the
// shorter and three letters at least.
[[nodiscard]] bool same_word(std::string_view a, std::string_view b);

} // namespace openrts::industry
