// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The map editor's fences' texts in Russian (docs/editor.md, "Fences";
// editor/src/fence_tools.cpp, track/src/fence.cpp's fields): the key is the
// English text as the code writes it (tr, trf), printf conversions kept in
// their order.

#include "text_tables.hpp"

#include <iterator>

namespace openrts::ui {
namespace {

constexpr TextPair texts[] = {
    {"Fence", "Забор"},
    {"Fence %zu", "Забор %zu"},
    {"The next fence:", "Новый забор:"},
    {"By points", "По точкам"},
    {"Click the fence's points on the ground.", "Щёлкайте точки забора на земле."},
    {"Click beside the track, then where it ends.", "Щёлкните сбоку от пути: начало, затем конец."},
    // How it looks.
    {"Concrete panels", "Плиты"},
    {"Sheets", "Профлист"},
    {"Wire mesh", "Сетка"},
    {"Railing##fence", "Перила##fence"},
    {"Wall##fence", "Стенка##fence"},
    {"Between posts", "Между столбами"},
    {"On a slope", "На склоне"},
    {"In steps", "Ступенями"},
    {"Along the slope", "По уклону"},
    {"More##fence", "Ещё##fence"},
    {"Green", "Зелёный"},
    {"Brown", "Коричневый"},
    {"Grey", "Серый"},
    {"Remove##fence_material", "Убрать##fence_material"},
    {"From the track's axis: %.1f m", "От оси пути: %.1f м"},
    // Gates.
    {"Add a gate", "Ворота"},
    {"Gate at %.0f m", "Ворота на %.0f м"},
    {"Its width", "Ширина проезда"},
    {"Remove##gate", "Убрать##gate"},
    // The buttons.
    {"Done (Enter)##fence", "Готово (Enter)##fence"},
    {"Drop (Esc)##fence", "Отменить (Esc)##fence"},
    // What the mouse does.
    {"Click where the fence begins.", "Щёлкните, где начинается забор."},
    {"Click where the fence begins, as far from the track as it is to stand.", "Щёлкните, где начинается забор: там же его отступ от пути."},
    {"A click ends the fence; Esc drops it.", "Щелчок заканчивает забор; Esc отменяет."},
    {"Click chooses this fence.", "Щелчок выбирает этот забор."},
    {"Click the fence where the gate is to be.", "Щёлкните по забору там, где ворота."},
    {"Drag the gate along the fence; Backspace takes it away.", "Тяните ворота вдоль забора; Backspace убирает их."},
    {"Drag to bend it here.", "Тяните, чтобы изогнуть здесь."},
    {"Drag the point; Backspace takes it away.", "Тяните точку; Backspace убирает её."},
    {"Drag the fence's end along the track.", "Тяните конец забора вдоль пути."},
    {"the fence being drawn", "забор, который вы ведёте"},
    // The steps.
    {"Build a fence", "Забор"},
    {"Change a fence", "Забор изменён"},
    {"Move a fence's point", "Точка забора перенесена"},
    {"Add a fence's point", "Точка забора добавлена"},
    {"Remove a fence's point", "Точка забора убрана"},
    {"Move a fence's end", "Конец забора перенесён"},
    {"Move a gate", "Ворота перенесены"},
    {"Remove a gate", "Ворота убраны"},
    {"A fence's material", "Материал забора"},
    // Why not.
    {"No track near: a fence along it begins within 40 m.", "Рядом нет пути: забор вдоль него начинается не дальше 40 м."},
    {"A fence needs two points.", "Забору нужны две точки."},
    {"Too short for a fence.", "Слишком коротко для забора."},
    {"Not a fence.", "Это не забор."},
    // In the Problems list.
    {"Fences", "Заборы"},
    {"the fence is on no track", "забор вдоль пути, а пути нет"},
    {"a fence shorter than half a metre", "забор короче полуметра"},
    {"the fence goes across a track", "забор перегораживает путь"},
    {"the fence stands %s m from a track's axis, %s m needed", "забор в %s м от оси пути, а нужно %s м"},
    {"the fence goes across a road: a gate is needed there", "забор перегораживает дорогу: нужны ворота"},
    // Its fields in the Inspector.
    {"TrackFence", "Забор"},
    {"Its height", "Высота"},
    {"In steps on a slope", "На склоне ступенями"},
    {"The sheets' colour", "Цвет профлиста"},
    {"Its length along the track", "Длина вдоль пути"},
    {"Gates", "Ворота"},
    {"Along the fence", "Вдоль забора"},
    {"The ground along it", "Земля вдоль него"},
    {"concrete", "плиты"},
    {"sheet", "профлист"},
    {"mesh", "сетка"},
    {"railing", "перила"},
    {"brown", "коричневый"},
    {"grey", "серый"},
};

} // namespace

std::span<const TextPair> fence_texts() { return {texts, std::size(texts)}; }

} // namespace openrts::ui
