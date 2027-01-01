// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "brake_settings_ui.hpp"

#include <algorithm>
#include <array>
#include <cfloat>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <sstream>
#include <vector>

#include <openrts/ui/text.hpp>

#include "viewer_state.hpp"

#ifdef OPENRTS_HAS_IMGUI
#include <imgui.h>
#endif

namespace openrts::viewer {

using ui::tr;

namespace {

// The presets, the КЛУБ's object line and map aside (sub-settings of the
// КЛУБ the player keeps whichever preset).
constexpr BrakeSettings openrts_brakes{};
constexpr BrakeSettings rts_brakes{.realistic = false, .dll_air = 0, .gauges = false, .rails = 0, .limit = false, .stability = false,
                                   .condition = 0, .pressing = 100, .own_brakes = 0, .brake_numbers = 0, .own_klub = 0,
                                   .no_brakes_dll = false};

[[nodiscard]] bool same_preset(BrakeSettings a, const BrakeSettings& b) {
    a.klub_objects = b.klub_objects;
    a.klub_map = b.klub_map;
    a.ek_switches = b.ek_switches;
    a.overcharge_seconds = b.overcharge_seconds;
    a.freight_auto_mode = b.freight_auto_mode;
    a.physical_air = b.physical_air;
    a.dll_64 = b.dll_64;
    a.own_savpe = b.own_savpe;
    a.savpe_glow = b.savpe_glow;
    a.own_couplers = b.own_couplers;
    a.passenger_gear = b.passenger_gear;
    a.derailment = b.derailment;
    return a == b;
}

[[nodiscard]] int remembered_int(const char* key, const int fallback) {
    const auto value = remembered(key);
    return value && !value->empty() ? std::atoi(value->c_str()) : fallback;
}

// The player's own set, remembered as "brakes_custom": twelve figures
// (2026-11-22); six or eight before (the air's settings only), the devices
// then as openRTS's.
[[nodiscard]] std::string custom_code(const BrakeSettings& s) {
    std::ostringstream out;
    out << (s.realistic ? 1 : 0) << ',' << s.dll_air << ',' << (s.gauges ? 1 : 0) << ',' << s.rails << ',' << (s.limit ? 1 : 0) << ','
        << (s.stability ? 1 : 0) << ',' << s.condition << ',' << s.pressing << ',' << s.own_brakes << ',' << s.brake_numbers << ','
        << s.own_klub << ',' << (s.no_brakes_dll ? 1 : 0);
    return out.str();
}

[[nodiscard]] bool custom_from(const std::string& code, BrakeSettings& s) {
    std::vector<int> v;
    std::istringstream in(code);
    std::string field;
    while (std::getline(in, field, ',')) {
        if (field.empty()) return false;
        v.push_back(std::atoi(field.c_str()));
    }
    if (v.size() != 6 && v.size() != 8 && v.size() != 12) return false;
    v.resize(12, -1);
    s.realistic = v[0] != 0;
    s.dll_air = std::clamp(v[1], 0, 2);
    s.gauges = v[2] != 0;
    s.rails = std::clamp(v[3], 0, 6);
    s.limit = v[4] != 0;
    s.stability = v[5] != 0;
    if (v[6] >= 0) s.condition = std::clamp(v[6], 0, 10);
    if (v[7] >= 0) s.pressing = std::clamp(v[7], 50, 150);
    if (v[8] >= 0) s.own_brakes = std::clamp(v[8], 0, 1);
    if (v[9] >= 0) s.brake_numbers = std::clamp(v[9], 0, 1);
    if (v[10] >= 0) s.own_klub = std::clamp(v[10], 0, 1);
    if (v[11] >= 0) s.no_brakes_dll = v[11] != 0;
    return true;
}

#ifdef OPENRTS_HAS_IMGUI
float label_width = 200.0f; // draw_brake_settings's, for its rows

void row(const char* label) {
    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    ImGui::AlignTextToFramePadding();
    const char* id = std::strstr(label, "##");
    ImGui::TextUnformatted(label, id); // not the id after ##
    ImGui::TableNextColumn();
    ImGui::SetNextItemWidth(-FLT_MIN);
}

[[nodiscard]] bool begin_rows(const char* id) {
    if (!ImGui::BeginTable(id, 2, ImGuiTableFlags_SizingFixedFit)) return false;
    ImGui::TableSetupColumn("label", ImGuiTableColumnFlags_WidthFixed, label_width);
    ImGui::TableSetupColumn("value", ImGuiTableColumnFlags_WidthStretch);
    return true;
}

// One dim line under a control: what the choice made gives, or what the
// game sees now.
void note(const std::string& text) {
    if (text.empty()) return;
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextWrapped("%s", text.c_str());
    ImGui::PopStyleColor();
}


// A combo over `labels` whose entries stand for `values`.
bool choice(const char* id, int& value, const std::vector<std::pair<const char*, int>>& options) {
    int shown = 0;
    for (std::size_t k = 0; k < options.size(); ++k)
        if (options[k].second == value) shown = static_cast<int>(k);
    bool changed = false;
    if (ImGui::BeginCombo(id, options[static_cast<std::size_t>(shown)].first)) {
        for (std::size_t k = 0; k < options.size(); ++k) {
            if (ImGui::Selectable(options[k].first, static_cast<int>(k) == shown) && options[k].second != value) {
                value = options[k].second;
                changed = true;
            }
        }
        ImGui::EndCombo();
    }
    return changed;
}
#endif

} // namespace

BrakeSettings brake_preset(const BrakePreset preset, const BrakeSettings& now) {
    BrakeSettings out = preset == BrakePreset::rts ? rts_brakes : openrts_brakes;
    if (preset == BrakePreset::own) {
        out = now;
        if (const auto code = remembered("brakes_custom")) custom_from(*code, out);
    }
    out.klub_objects = now.klub_objects;
    out.klub_map = now.klub_map;
    out.ek_switches = now.ek_switches;
    out.overcharge_seconds = now.overcharge_seconds;
    out.freight_auto_mode = now.freight_auto_mode;
    out.physical_air = now.physical_air;
    out.dll_64 = now.dll_64;
    out.own_savpe = now.own_savpe;
    out.savpe_glow = now.savpe_glow;
    out.own_couplers = now.own_couplers;
    out.passenger_gear = now.passenger_gear;
    out.derailment = now.derailment;
    return out;
}

BrakePreset brake_preset_of(const BrakeSettings& s) {
    if (same_preset(s, openrts_brakes)) return BrakePreset::openrts;
    if (same_preset(s, rts_brakes)) return BrakePreset::rts;
    return BrakePreset::own;
}

BrakeSettings load_brake_settings() {
    // v0.50.0: once, back to the openRTS preset (the RTS one remembered from
    // before kept Brakes.dll and its 40 km/h without the launcher); the
    // КЛУБ's sub-settings stay.
    if (remembered_int("brake_defaults", 0) < 1) {
        BrakeSettings fresh = openrts_brakes;
        fresh.klub_objects = remembered_int("klub_objects", 0) != 0;
        fresh.klub_map = remembered_int("klub_map", 1) != 0;
        fresh.ek_switches = remembered_int("ek_switches", 0) != 0;
        fresh.own_savpe = std::clamp(remembered_int("own_savpe", 1), 0, 1);
        fresh.savpe_glow = remembered_int("savpe_glow", 1) != 0;
        fresh.own_couplers = std::clamp(remembered_int("own_couplers", 0), 0, 1);
        fresh.derailment = remembered_int("derailment", 1) != 0;
        remember_brake_settings(fresh);
        remember("brake_defaults", "1");
    }
    BrakeSettings s;
    s.realistic = remembered_int("realistic_air", 1) != 0;
    s.dll_air = std::clamp(remembered_int("dll_air", 2), 0, 2);
    s.gauges = remembered_int("gauges_openrts_air", 1) != 0;
    s.rails = std::clamp(remembered_int("rails", 1), 0, 6);
    s.limit = remembered_int("limit_brake_force", 1) != 0;
    s.stability = remembered_int("distributor_stability", 1) != 0;
    s.condition = std::clamp(remembered_int("brake_condition", s.realistic ? 6 : 0), 0, 10);
    s.pressing = std::clamp(remembered_int("brake_pressing", 100), 50, 150);
    s.own_brakes = std::clamp(remembered_int("own_brakes", 1), 0, 1);
    s.brake_numbers = std::clamp(remembered_int("brake_numbers", 1), 0, 1);
    s.own_klub = std::clamp(remembered_int("own_klub", 1), 0, 1);
    s.no_brakes_dll = remembered_int("no_brakes_dll", 1) != 0;
    s.klub_objects = remembered_int("klub_objects", 0) != 0;
    s.klub_map = remembered_int("klub_map", 1) != 0;
    s.ek_switches = remembered_int("ek_switches", 0) != 0;
    s.overcharge_seconds = std::clamp(remembered_int("overcharge_removal", 100), 50, 200);
    // On unless turned off (2026-12-03, the developer and testers: players
    // who run into trouble turn it off).
    s.freight_auto_mode = remembered_int("freight_auto_mode", 1) != 0;
    s.physical_air = remembered_int("physical_air", 0) != 0;
    s.dll_64 = remembered_int("dll_64", 0) != 0;
    s.own_savpe = std::clamp(remembered_int("own_savpe", 1), 0, 1);
    s.savpe_glow = remembered_int("savpe_glow", 1) != 0;
    s.own_couplers = std::clamp(remembered_int("own_couplers", 0), 0, 1);
    s.passenger_gear = std::clamp(remembered_int("passenger_gear", 0), 0, 2);
    // On unless turned off (2026-12-20; RTS derails).
    s.derailment = remembered_int("derailment", 1) != 0;
    // After v0.58.0: once, the brake numbers to the books' for every player
    // (the developer, 2026-12-05; testers: with Brakes.dll's the УР charged
    // in II in 20 s, the real valve's 30-40, and the setting was hard to
    // find). Not on the RTS preset: Brakes.dll runs the valve there and the
    // numbers go unused.
    if (remembered_int("brake_defaults", 0) < 2) {
        if (brake_preset_of(s) != BrakePreset::rts && s.brake_numbers != 1) {
            s.brake_numbers = 1;
            remember("brake_numbers", "1");
        }
        remember("brake_defaults", "2");
    }
    // After v0.63.0: once, the ЭК's limits at switches off for every player
    // until its way is fixed (testers 2026-12-07: 40 km/h on Pavlovsk_RTS
    // where the train went straight); a player may turn them on again.
    if (remembered_int("brake_defaults", 0) < 3) {
        s.ek_switches = false;
        remember("ek_switches", "0");
        remember("brake_defaults", "3");
    }
    // Once, openRTS's САВПЭ for every player when it got its screen and
    // keys (docs/savpe.md, stage 3: the installed one was the default till
    // then); a player may take the installed one again.
    if (remembered_int("savpe_default", 0) < 1) {
        s.own_savpe = 1;
        remember("own_savpe", "1");
        remember("savpe_default", "1");
    }
    return s;
}

const simulation::TrainSettings& remembered_train_settings() {
    static simulation::TrainSettings settings;
    static std::optional<std::uint64_t> read_at;
    if (const auto now = remembered_revision(); !read_at || *read_at != now) {
        const auto s = load_brake_settings();
        settings = {.brake_model = s.realistic ? simulation::BrakeModel::realistic : simulation::BrakeModel::rts,
                    .limit_brake_force = s.limit,
                    .brake_force_factor = static_cast<float>(s.pressing) / 100.0f,
                    .freight_auto_mode = s.freight_auto_mode && s.realistic};
        read_at = remembered_revision(); // reading may remember a default once
    }
    return settings;
}

void remember_brake_settings(const BrakeSettings& s) {
    const auto flag = [](const bool on) { return on ? "1" : "0"; };
    remember("realistic_air", flag(s.realistic));
    remember("dll_air", std::to_string(s.dll_air));
    remember("gauges_openrts_air", flag(s.gauges));
    remember("rails", std::to_string(s.rails));
    remember("limit_brake_force", flag(s.limit));
    remember("distributor_stability", flag(s.stability));
    remember("brake_condition", std::to_string(s.condition));
    remember("brake_pressing", std::to_string(s.pressing));
    remember("own_brakes", std::to_string(s.own_brakes));
    remember("brake_numbers", std::to_string(s.brake_numbers));
    remember("own_klub", std::to_string(s.own_klub));
    remember("no_brakes_dll", flag(s.no_brakes_dll));
    remember("klub_objects", flag(s.klub_objects));
    remember("klub_map", flag(s.klub_map));
    remember("ek_switches", flag(s.ek_switches));
    remember("overcharge_removal", std::to_string(s.overcharge_seconds));
    remember("freight_auto_mode", flag(s.freight_auto_mode));
    remember("physical_air", flag(s.physical_air));
    remember("dll_64", flag(s.dll_64));
    remember("own_savpe", std::to_string(s.own_savpe));
    remember("savpe_glow", flag(s.savpe_glow));
    remember("own_couplers", std::to_string(s.own_couplers));
    remember("passenger_gear", std::to_string(s.passenger_gear));
    remember("derailment", flag(s.derailment));
    if (brake_preset_of(s) == BrakePreset::own) remember("brakes_custom", custom_code(s));
}

bool draw_brake_settings(BrakeSettings& s, const BrakeSettingsStatus* status, const float labels) {
#ifdef OPENRTS_HAS_IMGUI
    label_width = labels;
    const BrakeSettings before = s;
    const BrakeSettingsStatus none;
    const auto& now = status ? *status : none;

    if (capture_panel() >= 0) ImGui::SetScrollHereY(0.0f);
    // The preset and what it gives.
    if (begin_rows("##brake_preset")) {
        row(tr("Set##preset_row"));
        int preset = static_cast<int>(brake_preset_of(s));
        const std::vector<std::pair<const char*, int>> presets = {
            {tr("openRTS (recommended)"), static_cast<int>(BrakePreset::openrts)},
            {tr("as in RTS"), static_cast<int>(BrakePreset::rts)},
            {tr("my own"), static_cast<int>(BrakePreset::own)},
        };
        if (choice("##brake_preset_choice", preset, presets)) s = brake_preset(static_cast<BrakePreset>(preset), s);
        const auto shown = brake_preset_of(s);
        note(tr(shown == BrakePreset::openrts ? "openRTS's air, valves and КЛУБ; Brakes.dll is not loaded where it is not needed."
                : shown == BrakePreset::rts   ? "RTS's air model and Brakes.dll, as RTS has them."
                                              : "Set by hand under \"All brake settings\"."));
        if (!now.train.empty()) {
            row(tr("This train"));
            ImGui::TextWrapped("%s", now.train.c_str());
        }
        ImGui::EndTable();
    }
    // Derailment (simulation::TrainSettings::derailment, 2026-12-20): the
    // world's, not a brake setting; shown open, not under the details
    // (players on the converted ZDSim routes, whose limits do not match
    // their curves, look for it). A network game's server decides it.
    if (begin_rows("##derailment_rows")) {
        row(tr("Derailment"));
        ImGui::BeginDisabled(now.network);
        ImGui::Checkbox(tr("on##derailment"), &s.derailment);
        ImGui::EndDisabled();
        if (now.network) {
            note(tr("Only in single player; in a network game the server decides."));
        } else {
            note(tr(s.derailment ? "A car comes off the rails on a curve taken too fast and at a hard hit."
                                 : "No train ever comes off the rails; handy on routes whose speed limits do not match their curves."));
            note(tr("In a network game the server decides."));
        }
        ImGui::EndTable();
    }

    if (capture_panel() >= 0) ImGui::SetNextItemOpen(true, ImGuiCond_Always);
    if (ImGui::TreeNode(tr("All brake settings##brake_details"))) {
        if (begin_rows("##brake_details_rows")) {
            row(tr("Locomotive DLLs"));
            ImGui::Checkbox(tr("64-bit builds (name_64.dll) where the train has them all"), &s.dll_64);
            note(tr("From the next train."));
            row("САВПЭ");
            choice("##own_savpe", s.own_savpe, {{"openRTS", 1}, {tr("installed (Usavp.dll)"), 0}});
            note(s.own_savpe == 1 ? tr("Announces the stops of the train's path by its place; the cab's screen and keys are openRTS's, "
                                     "a timetable is made in the Train window. "
                                     "Trains with an ИТП (ЭД4М, ЭД9М, ЭР9) keep the installed Usavp.dll for the ИТП, openRTS's САВПЭ works beside it. "
                                     "From the next train.")
                                  : tr("From the next train."));
            row(tr("САВПЭ's screen"));
            ImGui::Checkbox(tr("blue-green, with a glow##savpe_glow"), &s.savpe_glow);
            row(tr("Couplers"));
            choice("##own_couplers", s.own_couplers, {{tr("openRTS (СА-3, Ш-1-ТМ)"), 1}, {tr("standard (RTS)"), 0}});
            note(s.own_couplers == 1 ? tr("Freight cars and locomotives: the СА-3 with the Ш-1-ТМ draft gear, the files' couplings not used. "
                                          "Breaking as before.")
                                     : tr("The files' couplings, as in RTS."));
            if (s.own_couplers == 1) {
                row(tr("Passenger cars' draft gear"));
                choice("##passenger_gear", s.passenger_gear,
                       {{tr("the files' couplings"), 0}, {tr("Р-2П (experimental)"), 1}, {tr("Р-5П (experimental)"), 2}});
                note(s.passenger_gear == 0 ? tr("Passenger cars and multiple units as in RTS; a train with them keeps RTS's couplings throughout.")
                                           : tr("Passenger cars and multiple units: a rubber draft gear, its curves estimated from the handbooks' "
                                                "figures (no published diagram). The locomotive's Ш-1-ТМ works in series with it."));
            }
            row(tr("openRTS's air"));
            ImGui::Checkbox(tr("on##realistic_air"), &s.realistic);
            if (!s.realistic) note(tr("Off: RTS's air model; the settings that need openRTS's air are hidden."));
            if (s.realistic) {
                row(tr("Trains with DLLs"));
                choice("##dll_air", s.dll_air, {{tr("openRTS's valve"), 2}, {tr("the DLL's valve"), 1}, {tr("RTS's air"), 0}});
                if (s.dll_air != 0) {
                    row(tr("Brake devices"));
                    choice("##own_brakes", s.own_brakes, {{"openRTS", 1}, {"Brakes.dll", 0}});
                    if (s.own_brakes == 1) {
                        row(tr("How the valves and gauges work"));
                        choice("##brake_numbers", s.brake_numbers, {{tr("as Brakes.dll's"), 0}, {tr("as the real ones (from the books)"), 1}});
                    }
                    row("КЛУБ");
                    choice("##own_klub", s.own_klub, {{"openRTS", 1}, {"Brakes.dll", 0}});
                    if (s.own_brakes == 1 && s.own_klub == 1) {
                        row("Brakes.dll");
                        ImGui::Checkbox(tr("not loaded where it is not needed"), &s.no_brakes_dll);
                        note(tr("From the next train."));
                    }
                    if (s.own_klub == 1) {
                        row(tr("КЛУБ's object line"));
                        ImGui::Checkbox(tr("platforms, crossings, switches and limits"), &s.klub_objects);
                        row(tr("Electronic map (ЭК)"));
                        ImGui::Checkbox(tr("from the route database"), &s.klub_map);
                        if (s.klub_map) {
                            note(now.map);
                            row(tr("ЭК: switches"));
                            ImGui::Checkbox(tr("limits at the switches its way turns at (43 / 83 / 123 km/h)"), &s.ek_switches);
                        }
                    }
                }
                row(tr("Cab gauges"));
                ImGui::Checkbox(tr("show openRTS's air"), &s.gauges);
                // The 395's and 334's stabiliser in the train position.
                row(tr("Overcharge removal"));
                ImGui::SliderInt("##overcharge_removal", &s.overcharge_seconds, 50, 200, tr("0.2 kgf/cm² in %d s"));
                note(tr("The books: 80-120 s. Even at 50 s slower than the distributors' softness: no braking."));
                row(tr("Condition: brakes, couplers"));
                {
                    std::array<std::string, 11> names;
                    for (int c = 0; c <= 10; ++c) names[static_cast<std::size_t>(c)] = std::to_string(c);
                    names[0] = tr("as the files give it");
                    names[1] = tr("1: due for an overhaul");
                    names[6] = tr("6: in service");
                    names[10] = tr("10: from the works");
                    if (ImGui::BeginCombo("##brake_condition", names[static_cast<std::size_t>(s.condition)].c_str())) {
                        for (int c = 0; c <= 10; ++c)
                            if (ImGui::Selectable(names[static_cast<std::size_t>(c)].c_str(), c == s.condition)) s.condition = c;
                        ImGui::EndCombo();
                    }
                }
                note(now.condition);
                row(tr("Shoe pressing"));
                ImGui::SliderInt("##brake_pressing", &s.pressing, 50, 150, "%d %%");
                note(now.pressing);
                // The freight cars' auto mode 265А-1 (simulation/auto_mode.hpp).
                row(tr("Freight cars"));
                ImGui::Checkbox(tr("auto mode 265А-1, composite shoes"), &s.freight_auto_mode);
                note(tr(s.freight_auto_mode ? "ВР 483 on medium; ТЦ by the car's load: 0.135 MPa empty, 0.29 at half, 0.32 loaded."
                                            : "Off: the ВР 483's mode as set at the car (by the car's mass until then), the shoes as the files give them."));
                // The physical air (docs/pneumatics.md), experimental.
                row(tr("Pneumatics (not ready)"));
                ImGui::Checkbox(tr("the pipe, the 395, the ВР 483, 292 and ЭВР 305 of parts"), &s.physical_air);
                note(tr("Not ready: its numbers are not calibrated yet; for checks, not for driving."));
                note(tr(s.physical_air ? "The pipe with its hoses and end cocks, the 395, the freight cars' ВР 483 and the passenger cars' ВР 292 and "
                                         "ЭВР 305 with their ЗР and ТЦ built of parts; the engines' distributors and the scripts' as before, on that "
                                         "pipe. Under the auto mode the cars keep the old 483."
                                       : "Off: the pipe and the distributors as before."));
            } else if (developer_mode()) {
                // RTS's distributors' stability: for developers (F12).
                row(tr("Distributors"));
                ImGui::Checkbox(tr("a slow pipe fall does not brake"), &s.stability);
            }
            row(tr("Rails"));
            choice("##rails", s.rails,
                   {{tr("by the weather"), 1}, {tr("dry"), 2}, {tr("wet"), 3}, {tr("snow"), 4}, {tr("ice"), 5}, {tr("leaves"), 6}, {tr("as RTS (no weather)"), 0}});
            note(now.rails);
            row(tr("Brake force"));
            ImGui::Checkbox(tr("at most real stock's"), &s.limit);
            ImGui::EndTable();
        }
        ImGui::TreePop();
    }
    if (s == before) return false;
    remember_brake_settings(s);
    return true;
#else
    (void)s;
    (void)status;
    (void)labels;
    return false;
#endif
}

} // namespace openrts::viewer
