// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/ui/cargo_text.hpp>

#include <openrts/ui/text.hpp>

namespace openrts::ui {

std::string work_place_text(const std::string_view name, const std::string_view tracks) {
    std::string out = name.empty() ? std::string(tr("a place without a name")) : std::string(name);
    if (tracks.empty()) return out;
    const bool several = tracks.find(',') != std::string_view::npos || tracks.find("\xE2\x80\x93") != std::string_view::npos;
    return out + ", " + (several ? trf("tracks %s", std::string(tracks).c_str()) : trf("track %s", std::string(tracks).c_str()));
}

std::string cars_destination_text(const int action, const std::string_view name, const std::string_view tracks) {
    if (action == 3) return trf("Off the map: %s", std::string(name).c_str());
    if (action != 1 && action != 2) return tr("no destination");
    const auto place = work_place_text(name, tracks);
    return action == 1 ? trf("Loading at: %s", place.c_str()) : trf("Unloading at: %s", place.c_str());
}

std::string cars_going_text(const int action, const std::string_view name, const std::string_view tracks, const unsigned cars, const bool by_hand) {
    return cars_destination_text(action, name, tracks) + " \xE2\x80\x94 " + trf("cars: %u", cars) + (by_hand ? tr(", by hand") : "");
}

std::string work_choice_text(const WorkChoice& choice) {
    auto out = cars_destination_text(choice.action, choice.name, choice.tracks);
    if (!choice.purpose.empty()) out += " (" + std::string(choice.purpose) + ")";
    out += trf(", %.1f km", choice.km);
    if (choice.other_cargo) out += tr(", named for another cargo");
    return out;
}

} // namespace openrts::ui
