// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The dispatchers' consoles' texts: the ДНЦ's line (sheets 20-24).

#include "text_dispatch_parts.hpp"

namespace openrts::ui {

std::span<const TextPair> dispatch_line_texts() {
    static constexpr TextPair texts[] = {
        // The line (dispatch/src/sheets_line.cpp): who controls a station, its routes, a stretch's length.
        {"DC", "ДЦ"},
        {"DSP: %s", "ДСП: %s"},
        {"DC: %s", "ДЦ: %s"},
        {"server automation", "автоматика сервера"},
        {"empty: nobody", "пустая: никто"},
        {"routes: %d", "маршрутов: %d"},
        {"%d.%d km", "%d,%d км"},
        {"%d block sections", "%d блок-уч."},
        // Its legend.
        {"block section free", "блок-участок свободен"},
        {"occupied (a block section)", "занят"},
        {"block signals' lights", "огни проходных"},
        {"the stretch's direction", "направление перегона"},
        {"a change asked for", "смена запрошена"},
        {"chosen (on the line)", "выбрано"},
        {"DC: the DNC controls", "ДЦ — управляет ДНЦ"},
        {"DSP: autonomous", "ДСП — автономное"},
        {"empty station: nobody", "пустая — никто"},
        {"a request for control", "запрос управления"},
        {"pass.", "пасс."},
        {"frt.", "груз."},
        {"odd (a train)", "нечётный"},
        {"even (a train)", "чётный"},
        // A stretch's track before and after a change of its direction.
        {"Now", "Сейчас"},
        {"After the change", "После смены"},
        {"odd (a direction)", "нечётное"},
        {"even (a direction)", "чётное"},
    };
    return texts;
}

} // namespace openrts::ui
