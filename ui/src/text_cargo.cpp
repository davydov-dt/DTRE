// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The cars' destinations (docs/cargo.md, "Destinations"): the game's car
// menu and train window, the server's console, window and log, the
// dispatchers' console.

#include "text_tables.hpp"

#include <iterator>

namespace openrts::ui {
namespace {

constexpr TextPair texts[] = {
    {"Loading at: %s", "Погрузка: %s"},
    {"Unloading at: %s", "Выгрузка: %s"},
    {"tracks %s", "пути %s"},
    {"a place without a name", "место без названия"},
    {"no destination", "нет назначения"},
    // Another place by hand: the game's cargo window, the consoles' lists.
    {"Where its cars go", "Куда едут его вагоны"},
    {"Send elsewhere...", "Другое место..."},
    {"Nowhere", "Никуда"},
    {"Chosen by openRTS", "Выбирает openRTS"},
    {"Chosen by the server", "Выбирает сервер"},
    {"nothing suits now", "сейчас ничего не подходит"},
    {"the whole train", "всему поезду"},
    {"and %zu places more", "и ещё мест: %zu"},
    {"The server is asked to change the train's destination", "Серверу отправлена смена назначения поезда"},
    // The game.
    {"cargo: %zu places where cars are loaded and unloaded", "груз: мест, где грузят и выгружают вагоны: %zu"},
    {"access tracks: %zu switches are thrown on foot", "подъездные пути: стрелок, которые переводят пешком: %zu"},
    // The server's log and answers.
    {"%zu places where cars are loaded and unloaded (%zu pickups)", "мест погрузки и выгрузки: %zu (пунктов погрузки: %zu)"},
    {"the route has no places where cars are loaded or unloaded", "на маршруте нет мест, где грузят и выгружают вагоны"},
    {"train %u has no car %u", "в поезде %u нет вагона %u"},
    {"no place \"%s\" on the route", "на маршруте нет места «%s»"},
    {"no car of it can be worked there now", "ни один его вагон там сейчас не обработать"},
    {"the destination is the server's choice again", "назначение снова выбирает сервер"},
    {"its cars carry no cargo", "его вагоны не возят груз"},
    {"%s: train %u, cars %u: %s", "%s: поезд %u, вагонов %u: %s"},
    {"signalling: %s: the cars' destinations are for a DSP or a DNC to set",
     "сигнализация: %s: назначения вагонов задаёт ДСП или ДНЦ"},
    // The server console's "destination".
    {"loads and unloads", "грузит и выгружает"},
    {"loads", "грузит"},
    {"unloads", "выгружает"},
    {"cars going: %u", "едет вагонов: %u"},
    {"cars: %u", "вагонов: %u"},
    {", by hand", ", вручную"},
    {"the places that suit:", "подходящие места:"},
    {", %.1f km", ", %.1f км"},
    {", named for another cargo", ", названо для другого груза"},
    {"the server's console", "консоль сервера"},
    {"train %u: the destination changed, cars: %u", "поезд %u: назначение изменено, вагонов: %u"},
};

} // namespace

std::span<const TextPair> cargo_texts() {
    return {texts, std::size(texts)};
}

} // namespace openrts::ui
