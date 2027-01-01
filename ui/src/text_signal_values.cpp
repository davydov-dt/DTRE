// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The Russian of the map editor's signals: their letters and RTS values
// (editor/src/track_signal_values.cpp, project/signal_units.hpp).

#include "text_tables.hpp"

#include <iterator>

namespace openrts::ui {
namespace {

constexpr TextPair texts[] = {
    // Its window.
    {"The chosen signal", "Выбранный светофор"},
    {"Signals chosen: %zu", "Выбрано светофоров: %zu"},
    {"Its heads the other way", "Головки для встречных поездов"},
    {"New objects", "Новые объекты"},
    {"Letter", "Литера"},
    {"%s: Enter", "%s — Enter"},
    {"Default aspect", "Показание по умолчанию"},
    {"Entry signal", "Входной"},
    {"Open from the start", "Открыт при запуске"},
    {"Automatic block", "Автоблокировка"},
    {"Other flags, kept: %08x", "Другие флаги, сохраняются: %08x"},
    {"(the shape's own)", "(как у модели)"},
    {"Raw RTS values", "Сырые значения RTS"},
    {"UnitFlags, the other way", "UnitFlags, встречные"},
    {"Head %u: item", "Головка %u: объект пути"},
    {"Head %u: flags", "Головка %u: флаги"},
    {"Head %u: angle, radians", "Головка %u: угол, рад"},
    {"Head %u: link", "Головка %u: связь"},
    {"junction %u: %u %u %u", "стрелка %u: %u %u %u"},
    {"A gesture is under way: finish it first.", "Сначала закончите начатое действие."},
    // The steps.
    {"Name a signal", "Литера светофора"},
    {"Change a signal's type", "Сменить тип светофора"},
    {"Change a signal head's type", "Сменить тип головки"},
    {"Set a signal's default aspect", "Показание светофора по умолчанию"},
    {"Change a signal's flags", "Флаги светофора"},
    {"Change a signal's raw values", "Сырые значения светофора"},
    {"Change a signal's values", "Значения светофора"},
    // The scene's fields.
    {"Name (its letter)", "Имя (литера)"},
    {"UnitFlags (1 entry, 2 open, 4 automatic block)", "UnitFlags (1 входной, 2 открыт, 4 автоблокировка)"},
    {"DefaultAspect", "DefaultAspect"},
    {"In the route database (.rtsdb)", "В базе маршрута (.rtsdb)"},
    {"In the route database: its heads the other way", "В базе маршрута: головки для встречных"},
    // The Problems window.
    {"Signals' letters", "Литеры светофоров"},
    {"Signals' letters: being checked...", "Литеры светофоров: проверяются..."},
    {"%s is built as it is: %s", "%s собирается как есть: %s"},
    {"the signal \"%s\" cannot be named in %s: the track ends within 20 m of it",
     "светофор «%s» не получит литеру в %s: до конца пути меньше 20 м"},
    {"%s has the signal \"%s\" where no signal stands", "в %s есть светофор «%s», а на его месте светофора нет"},
    {"the signal \"%s\" has another at its place: the game gives its name to that one",
     "на месте светофора «%s» стоит ещё один: игра даст его литеру тому"},
    {"the signals \"%s\" and \"%s\" stand at one place: to the game they are one, the first",
     "светофоры «%s» и «%s» стоят в одном месте: для игры это один светофор, первый"},
    {"the route point \"%s\" is off the track now: its station routes are gone",
     "маршрутная точка «%s» теперь не на пути: её станционных маршрутов нет"},
    {"station routes that no longer run on the track: %s, the first \"%s\"", "станционных маршрутов, которые больше не проходят по пути: %s, первый — «%s»"},
    {"the signal \"%s\" was moved %s m: the route point \"%s\" stays where it stood",
     "светофор «%s» перенесён на %s м, а маршрутная точка «%s» осталась на прежнем месте"},
    {"%s signals called \"%s\" at the station %s", "%s светофора с литерой «%s» на станции %s"},
    // The converter's line.
    {"converted: the signals' names and flags from the .rtsdb: %zu of %zu, names %zu of %zu",
     "переведено: литеры и флаги светофоров из .rtsdb: %zu из %zu, литер %zu из %zu"},
};

} // namespace

std::span<const TextPair> signal_values_texts() {
    return texts;
}

} // namespace openrts::ui
