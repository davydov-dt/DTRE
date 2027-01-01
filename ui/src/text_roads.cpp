// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The map editor's roads' texts in Russian (docs/editor.md, "Roads";
// editor/src/road_tools.cpp, track/src/road.cpp's fields): the key is the
// English text as the code writes it (tr, trf), printf conversions kept in
// their order.

#include "text_tables.hpp"

#include <iterator>

namespace openrts::ui {
namespace {

constexpr TextPair texts[] = {
    {"Road", "Дорога"},
    {"Road %zu", "Дорога %zu"},
    {"The next road:", "Новая дорога:"},
    {"Click the road's points on the ground.", "Отмечайте точки дороги на земле."},
    // How it looks.
    {"Surface", "Покрытие"},
    {"Asphalt", "Асфальт"},
    {"Slabs", "Плиты"},
    {"Dirt", "Грунт"},
    {"Marking", "Разметка"},
    {"No lines", "Нет"},
    {"Middle line", "Осевая"},
    {"All lines", "Осевая и края"},
    {"Shoulder", "Обочина"},
    {"More##road", "Ещё##road"},
    {"Its own material: drag one here", "Свой материал: перетащите сюда"},
    {"Remove##road_material", "Убрать##road_material"},
    {"Its picture covers", "Картинка покрывает"},
    {"Smooths out hills shorter than", "Сглаживает бугры короче"},
    {"Steepest climb", "Самый крутой подъём"},
    {"Rounding at a junction", "Скругление у примыкания"},
    // The buttons.
    {"Done (Enter)##road", "Готово (Enter)##road"},
    {"Drop (Esc)##road", "Отменить (Esc)##road"},
    {"Place the crossing's barriers", "Поставить переезд"},
    {"Lay on the ground again", "Уложить на землю заново"},
    // What it is.
    {"Length: %.0f m", "Длина: %.0f м"},
    {"least radius %.0f m", "наименьший радиус %.0f м"},
    {"Track crossings: %zu", "Пересечений с путём: %zu"},
    {"Junctions: %zu", "Примыканий: %zu"},
    {"Too sharp an angle with the track", "Слишком острый угол с путём"},
    {"Joined to that road's end", "Соединится с концом той дороги"},
    {"A junction with that road", "Примкнёт к той дороге"},
    // What the mouse does.
    {"Click where the road begins.", "Щёлкните, где начинается дорога."},
    {"Click adds a point; Enter or a double click ends; Backspace takes one back.",
     "Щелчок ставит точку, Enter или двойной щелчок заканчивает, Backspace убирает последнюю."},
    {"Click: this road goes on from its end.", "Щелчок: продолжить эту дорогу."},
    {"Drag to bend it here; a click begins a side road.", "Тяните, чтобы изогнуть; щелчок начинает съезд."},
    {"Click chooses this road.", "Щелчок выбирает эту дорогу."},
    {"Drag the point; Backspace takes it away; a click on an end goes on from it.", "Тяните точку; Backspace убирает её; щелчок по концу продолжает дорогу."},
    {"Let go to keep it there; Esc puts it back.", "Отпустите, чтобы оставить; Esc вернёт обратно."},
    {"Not kept (Esc).", "Отменено (Esc)."},
    {"the road being drawn", "дорога, которую вы ведёте"},
    // The steps.
    {"Draw a road", "Дорога"},
    {"Continue a road", "Продолжение дороги"},
    {"Move a road's point", "Точка дороги перенесена"},
    {"Add a road's point", "Новая точка дороги"},
    {"Remove a road's point", "Точка дороги убрана"},
    {"Change a road", "Правка дороги"},
    {"Lay a road again", "Дорога уложена заново"},
    {"A road's material", "Материал дороги"},
    // Why not.
    {"A road needs two points.", "Дороге нужны две точки."},
    {"Too short for a road.", "Слишком коротко для дороги."},
    {"Not a road.", "Это не дорога."},
    {"No track there.", "Там нет пути."},
    {"Choose the crossing's model in the Track objects tool.", "Выберите модель переезда в инструменте «Объекты пути»."},
    // In the Problems list.
    {"Roads", "Дороги"},
    {"a road of fewer than two points", "дорога короче двух точек"},
    {"the track the road crossed is gone: lay the road again", "пути под переездом больше нет: уложите дорогу заново"},
    {"the road crosses the track at %s degrees: no deck under %s", "дорога пересекает путь под %s градусов: настила нет, если угол меньше %s"},
    {"the road crosses the track with no level crossing's object", "дорога пересекает путь, а объекта переезда нет"},
    {"the road is in the way of the trains for %s m", "дорога мешает поездам на протяжении %s м"},
    {"the road climbs at %s per mille, over %s", "дорога круче заданного: %s ‰, а нужно не больше %s"},
    // Its fields in the Inspector.
    {"asphalt", "асфальт"},
    {"slabs", "плиты"},
    {"gravel", "щебень"},
    {"dirt", "грунт"},
    {"centre", "осевая"},
    {"full", "осевая и края"},
    {"Its own material", "Свой материал"},
    {"Points", "Точки"},
    {"Place", "Место"},
    {"Radius (0: by itself)", "Радиус (0: сам)"},
    {"Heights along it (laid on the ground)", "Высоты вдоль дороги (уложена на землю)"},
    {"Tracks it crosses", "Пересекает пути"},
    {"Roads it joins", "Примыкает к дорогам"},
    {"The other road", "Другая дорога"},
    {"This road's start, its end, or across", "Началом, концом или насквозь"},
    {"start", "начало"},
    {"end", "конец"},
    {"across", "насквозь"},
    {"Along this road", "Вдоль этой дороги"},
    {"Along the other", "Вдоль другой"},
    {"Along the road", "Вдоль дороги"},
    {"The rail heads' middle", "Середина между головками рельсов"},
    {"The track's way", "Направление пути"},
    {"Its grade (rise per metre)", "Его уклон (подъём на метр)"},
    {"Its tilt (rise per metre to the right)", "Его наклон (подъём на метр вправо)"},
    {"Its curvature", "Его кривизна"},
};

} // namespace

std::span<const TextPair> road_texts() {
    return {std::begin(texts), std::end(texts)};
}

} // namespace openrts::ui
