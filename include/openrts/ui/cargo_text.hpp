// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <string>
#include <string_view>

// A car's destination in words (docs/cargo.md, "Destinations"): the game's,
// the server's and the dispatchers' console's alike.
namespace openrts::ui {

// «Карьер, путь 3», «Карьер, пути 1–4»; without a name «место без названия».
[[nodiscard]] std::string work_place_text(std::string_view name, std::string_view tracks);
// `action` as CarDestination's (net/v2/messages.hpp), 1 to be loaded, 2 to be
// unloaded, 3 off the map: «Погрузка: Карьер, путь 3», «Выход с карты:
// Новороссийск»; 0: «нет назначения».
[[nodiscard]] std::string cars_destination_text(int action, std::string_view name, std::string_view tracks);
// The cars of a train going to one place: «Погрузка: Карьер, путь 3 — вагонов: 57, вручную».
[[nodiscard]] std::string cars_going_text(int action, std::string_view name, std::string_view tracks, unsigned cars, bool by_hand);
// A place to choose from a list: «Выгрузка: Краснодар-2, путь 18 (выгр. зерна), 12.5 км».
struct WorkChoice {
    int action{};
    std::string_view name, tracks, purpose;
    double km{};
    bool other_cargo = false; // named for another cargo than the cars'
};
[[nodiscard]] std::string work_choice_text(const WorkChoice& choice);

} // namespace openrts::ui
