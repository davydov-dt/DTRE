// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The map editor's platforms' texts in Russian (docs/editor.md,
// "Platforms"; editor/src/platform_tools.cpp, track/src/platform_body.cpp's
// fields): the key is the English text as the code writes it (tr, trf),
// printf conversions kept in their order.

#include "text_tables.hpp"

#include <iterator>

namespace openrts::ui {
namespace {

constexpr TextPair texts[] = {
    {"The next platform:", "Новая платформа:"},
    {"Click the track where it begins, then where it ends.", "Щёлкните по пути: начало, затем конец."},
    // How it looks.
    {"Height over the rails", "Высота над рельсами"},
    {"Low, %d mm", "Низкая, %d мм"},
    {"Middle, %d mm", "Средняя, %d мм"},
    {"High, %d mm", "Высокая, %d мм"},
    {"An island, to the track beside", "Островная, до соседнего пути"},
    {"To the track beside: %.1f m wide", "До соседнего пути: ширина %.1f м"},
    {"No track beside: as wide as set", "Рядом нет пути: ширина как задана"},
    {"Width: %.1f m", "Ширина: %.1f м"},
    {"Paving", "Плитка"},
    {"More##platform", "Ещё##platform"},
    {"Railing at the back", "Ограждение сзади"},
    {"Yellow line and tactile paving", "Жёлтая линия и тактильная плитка"},
    {"Under the edge", "Под краем"},
    {"Wall", "Стенка"},
    {"Posts", "Опоры"},
    {"Where it begins", "Начало"},
    {"Where it ends", "Конец"},
    {"Ramp##end", "Пандус##end"},
    {"Stairs##end", "Лестница##end"},
    {"Wall##end", "Стенка##end"},
    {"Another height over the rails", "Другая высота над рельсами"},
    {"Its own distance from the track", "Свой отступ от пути"},
    {"Edge from the track's axis", "Край от оси пути"},
    {"Edge from the track's axis: %.3f m, more in a curve", "Край от оси пути: %.3f м, в кривой больше"},
    {"%.3f m", "%.3f м"},
    {"Remove##platform_material", "Убрать##platform_material"},
    // What stands on it.
    {"Lamps, benches, bins", "Фонари, лавки, урны"},
    {"Drag a model here from the Assets window", "Перетащите модель из окна «Ассеты»"},
    {"Models go here. A prefab goes into a row: it stands on the platform.", "Сюда идут модели. Префаб ставьте рядом («Ряд»): он встанет на платформу."},
    {"Every %.0f m", "Каждые %.0f м"},
    {"Change##thing", "Изменить##thing"},
    {"Less##thing", "Свернуть##thing"},
    {"Remove##thing", "Убрать##thing"},
    {"Every, m", "Через, м"},
    {"The first one at, m", "Первый, м от начала"},
    {"From the edge, m (0: at the back)", "От края, м (0: у задней стороны)"},
    {"Turned by", "Поворот"},
    // The buttons.
    {"Done (Enter)##platform", "Готово (Enter)##platform"},
    {"Drop (Esc)##platform", "Отменить (Esc)##platform"},
    {"Its length, m", "Длина, м"},
    {"It is on no track.", "Стоит не на пути."},
    {"To the other side of the track##platform", "На другую сторону пути##platform"},
    {"A platform for the other track too", "Платформа и для второго пути"},
    {"Build this platform", "Сделать платформу"},
    {"Change how it is built", "Изменить платформу"},
    // What the mouse does.
    {"Point at a track.", "Наведите на путь."},
    {"Click where the platform begins, on the side it stands.", "Щёлкните, где начинается платформа, с её стороны пути."},
    {"A click ends the platform; it stands on the mouse's side of the track; Esc drops it.",
     "Щелчок заканчивает платформу; сторона пути — где мышь; Esc отменяет."},
    {"Click chooses this platform.", "Щелчок выбирает эту платформу."},
    {"Drag the platform's end along the track.", "Тяните конец платформы вдоль пути."},
    {"Drag to make it wider or narrower.", "Тяните, чтобы изменить ширину."},
    {"the platform being placed", "платформа, которую вы ставите"},
    // The steps.
    {"Build a platform", "Платформа"},
    {"Move a platform's end", "Конец платформы перенесён"},
    {"A platform's material", "Материал платформы"},
    {"The platform of the other track", "Платформа второго пути"},
    // Why not.
    {"A platform begins on a track.", "Платформа начинается у пути."},
    {"Too short for a platform.", "Слишком коротко для платформы."},
    {"Not a platform.", "Это не платформа."},
    {"No track along the platform's other side.", "С другой стороны платформы нет пути."},
    // In the Problems list.
    {"a platform shorter than a metre", "платформа короче метра"},
    {"the platform is on no track", "платформа стоит не на пути"},
    {"the track ends %s m before the platform does", "путь кончается раньше платформы на %s м"},
    {"the platform's edge is %s m from the track's axis, %s m needed", "край платформы в %s м от оси пути, а нужно %s м"},
    {"an island platform with no track beside", "островная платформа, а соседнего пути нет"},
    {"the platform is %s m wide where it is narrowest", "платформа шириной всего %s м в узком месте"},
    {"the platform stands on a track", "платформа стоит на пути"},
    {"a track runs %s m from the platform, %s m needed", "путь проходит в %s м от платформы, а нужно %s м"},
    {"the platform stands at a switch", "платформа стоит у стрелки"},
    // Its fields in the Inspector.
    {"Height over the rail heads", "Высота над головками рельсов"},
    {"To the track beside", "До соседнего пути"},
    {"Its first end", "Её начало"},
    {"Its last end", "Её конец"},
    {"Railing", "Ограждение"},
    {"Yellow line and tactile strip", "Жёлтая линия и тактильная полоса"},
    {"Its edge from the track's axis (0: by the clearance)", "Край от оси пути (0: по габариту)"},
    {"Every", "Через"},
    {"The first one at", "Первый от начала"},
    {"From the edge (0: at the back)", "От края (0: у задней стороны)"},
    {"paving", "плитка"},
    {"posts", "опоры"},
    {"ramp", "пандус"},
    {"stairs", "лестница"},
    {"wall", "стенка"},
};

} // namespace

std::span<const TextPair> platform_texts() {
    return {std::begin(texts), std::end(texts)};
}

} // namespace openrts::ui
