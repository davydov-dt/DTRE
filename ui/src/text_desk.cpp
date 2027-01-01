// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The player's own control desks (viewer/src/desk_*.cpp, cab_hands.cpp): the
// window they are assigned in, their messages. Joined by text.cpp's table.

#include "text_tables.hpp"

namespace openrts::ui {

std::span<const TextPair> desk_texts() {
    static constexpr TextPair texts[] = {
        // What the cab's controls are.
        {"Controller", "Контроллер"},
        {"Driver's brake valve", "Кран машиниста"},
        {"Vigilance button", "Рукоятка бдительности"},
        {"Horn (typhon)", "Тифон"},
        {"Whistle", "Свисток"},
        {"EPK key", "Ключ ЭПК"},
        {"Locomotive's brakes: release", "Отпуск тормозов локомотива"},
        {"Electro-pneumatic brake", "ЭПТ"},
        {"Doors, left", "Двери слева"},
        {"Doors, right", "Двери справа"},
        {"pressed", "нажато"},
        {"not pressed", "не нажато"},
        // The window.
        {"Desks and joysticks###desks", "Пульты и джойстики###desks"},
        {"Desks and joysticks", "Пульты и джойстики"},
        {"The desks work the cab", "Пульты управляют кабиной"},
        {"No joystick or control desk is connected.", "Ни джойстик, ни пульт не подключены."},
        {"%s: axes %zu, buttons %zu", "%s: осей %zu, кнопок %zu"},
        {"%s: not connected", "%s: не подключён"},
        {"not connected", "не подключён"},
        {"Sit down in the cab: its controls are assigned there.", "Сядьте в кабину: её органы назначаются там."},
        {"Find a control", "Найти орган"},
        {"In the cab: %s", "В кабине: %s"},
        {"follows the desk", "повторяет пульт"},
        {"on its way", "идёт к положению пульта"},
        {"waits for the desk's handle to move", "ждёт движения ручки на пульте"},
        {"the desk is not connected", "пульт не подключён"},
        {"Assign", "Назначить"},
        {"A button for each position", "Кнопка на каждое положение"},
        {"Move the handle or press the button on the desk", "Подвигайте ручку или нажмите кнопку на пульте"},
        {"Put the desk's handle in \"%s\" (%zu of %zu)", "Поставьте ручку пульта в «%s» (%zu из %zu)"},
        {"Skip it", "Пропустить"},
        {"%s: move the handle from stop to stop", "%s: проведите ручку от упора до упора"},
        {"Done##learn", "Готово##learn"},
        {"Cancel##learn", "Отмена##learn"},
        {"axis %s", "ось %s"},
        {"button %s", "кнопка %s"},
        {"Hat up", "крестовины вверх"},
        {"Hat right", "крестовины вправо"},
        {"Hat down", "крестовины вниз"},
        {"Hat left", "крестовины влево"},
        {"The borders are moved with the mouse", "Границы двигаются мышью"},
        {"The desk's handle is now in:", "Ручка пульта сейчас в положении:"},
        {"The positions on the handle", "Положения на ручке"},
        {"The other way round", "Наоборот"},
        {"Smoothly, between the positions too", "Плавно, и между положениями"},
        {"The handle in the cab is drawn by the axis", "Ручка в кабине рисуется по оси"},
        {"The travel again", "Снять ход заново"},
        {"also works: %s", "назначено и на: %s"},
        {"pressed: \"%s\"", "нажата: «%s»"},
        {"position \"%s\"", "положение «%s»"},
        {"on while it is down, off when up", "тумблер: включён, пока замкнут"},
        {"each press: over to the other position", "каждое нажатие переключает"},
        {"each press: a position up", "каждое нажатие: на положение вверх"},
        {"each press: a position down", "каждое нажатие: на положение вниз"},
        {"Remove##desk", "Убрать##desk"},
        {"In this cab only", "Только в этой кабине"},
        // The cab for other programs.
        {"Other programs on this computer may read and work the cab", "Другие программы на этом компьютере могут читать кабину и управлять ею"},
        {"127.0.0.1, port %d; programs: %zu", "127.0.0.1, порт %d; программ: %zu"},
        {"port %d is taken", "порт %d занят"},
        {"port##cab", "порт##cab"},
        {"no network sockets here", "сетевые сокеты недоступны"},
        {"the cab for other programs: %s", "кабина для других программ: %s"},
        {"the cab for other programs: 127.0.0.1:%d", "кабина для других программ: 127.0.0.1:%d"},
        {"too many commands at once", "слишком много команд сразу"},
        {"it stands only at its positions", "между положениями он не стоит"},
        {"%s has no position \"%s\"", "%s: нет положения «%s»"},
        {"it is a button: press it and release it", "это кнопка: её нажимают и отпускают"},
        {"it stays where it is put: set its position", "он остаётся там, где поставлен: задайте положение"},
        {"it has no such position", "такого положения нет"},
        {"another command came for it", "пришла другая команда"},
        {"the player has no cab to work now", "сейчас у игрока нет кабины"},
        {"this cab has no control \"%s\"", "в этой кабине нет органа «%s»"},
        {"the player went to another cab", "игрок перешёл в другую кабину"},
        // On the screen.
        {"Control desk %s is gone: the controls stay as they are", "Пульт «%s» отключён: органы остались как были"},
        {"Control desk %s is connected", "Пульт «%s» подключён"},
        {"Control desk, %s: %s", "Пульт, %s: %s"},
        {"the desk's handle is at \"%s\", the cab's at \"%s\": move it through \"%s\"",
         "ручка пульта в «%s», в кабине «%s»: проведите её через «%s»"},
        {"the controller is not at 0", "контроллер не на нуле"},
        {"the reverser is at 0", "реверсор на нуле"},
        {"the cab does not let it", "кабина не пускает"},
        {"the cab has it switched off", "в кабине он отключён"},
        {"the cab moved it back", "кабина вернула его сама"},
        // The log.
        {"control desk %s: gone", "пульт %s: отключён"},
        {"control desk %s: %s, axes %zu, buttons %zu", "пульт %s: %s, осей %zu, кнопок %zu"},
        {"control_desks.json5 is not read: %s", "control_desks.json5 не прочитан: %s"},
        {"control_desks.json5 is not written", "control_desks.json5 не записан"},
    };
    return texts;
}

} // namespace openrts::ui
