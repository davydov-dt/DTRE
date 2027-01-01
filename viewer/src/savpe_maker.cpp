// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "savpe_maker.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <system_error>

#include <openrts/core/virtual_path.hpp>
#include <openrts/ui/layout.hpp>
#include <openrts/ui/text.hpp>

#ifdef OPENRTS_HAS_IMGUI
#include <imgui.h>
#endif

namespace openrts::viewer {

using ui::tr;
using ui::trf;

std::vector<simulation::SavpeTimetable> load_savpe_timetables(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return {};
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return simulation::savpe_read_timetables(text);
}

bool save_savpe_timetables(const std::filesystem::path& file, const std::vector<simulation::SavpeTimetable>& timetables) {
    std::error_code error;
    std::filesystem::create_directories(file.parent_path(), error);
    // Written aside, then over the old file: a crash leaves the old one.
    auto temporary = file;
    temporary += ".new";
    {
        std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        const auto text = simulation::savpe_write_timetables(timetables);
        out.write(text.data(), static_cast<std::streamsize>(text.size()));
        if (!out) return false;
    }
    std::filesystem::rename(temporary, file, error);
    return !error;
}

void SavpeMaker::open(Source source, const simulation::SavpeTimetable* current) {
    source_ = std::move(source);
    draft_ = simulation::savpe_new_timetable(source_.stops);
    draft_.strict = settings_.strict.value_or(draft_.strict);
    draft_.express = settings_.express.value_or(false) && announced();
    // The clock's next whole minute.
    draft_.start = std::fmod(std::ceil(source_.clock / 60.0) * 60.0, 86400.0);
    // A passenger train's traction (2026-12-23): the driven train's when it
    // is loco-hauled, else the saved timetable's; a passenger train by
    // default when it is loco-hauled.
    draft_.hauled = source_.hauled;
    draft_.kind = source_.hauled ? simulation::SavpeTrainKind::passenger : simulation::SavpeTrainKind::multiple_unit;
    // The one it goes by now, on this path: its number, start, ticks.
    if (current && current->path == source_.path) {
        draft_.number = current->number;
        draft_.strict = current->strict;
        draft_.express = current->express;
        draft_.start = current->start;
        draft_.kind = current->kind;
        // The force typed over for the same locomotive kept.
        if (current->hauled && !draft_.hauled) draft_.hauled = current->hauled;
        else if (current->hauled && draft_.hauled->locomotive == current->hauled->locomotive) draft_.hauled->force = current->hauled->force;
        const auto matched = simulation::savpe_match_stops(*current, source_.stops);
        for (std::size_t i = 0; i < matched.size() && i < draft_.stops.size(); ++i) {
            if (matched[i] < 0) continue;
            const auto& was = current->stops[static_cast<std::size_t>(matched[i])];
            draft_.stops[i].stops = was.stops;
            draft_.stops[i].standing = was.standing;
            draft_.stops[i].set_arrival = was.set_arrival;
        }
    }
    // How it is announced: the player's last choice here, else that timetable's.
    const auto* own = current && current->path == source_.path ? current : nullptr;
    const Settings none;
    const auto& chosen = announced() ? settings_ : none;
    draft_.doors_first = chosen.doors_first.value_or(own && own->doors_first);
    draft_.arrival_alone = chosen.arrival_alone.value_or(own && own->arrival_alone);
    draft_.terminus_ahead = chosen.terminus_ahead.value_or(!own || own->terminus_ahead);
    const auto wanted = chosen.voice.value_or(own ? own->voice : std::string());
    // A voice this route has not: the main one (the choice kept for the routes that have it).
    draft_.voice.clear();
    for (const auto& voice : source_.voice_choices)
        if (core::fold_case(voice.name) == core::fold_case(wanted)) draft_.voice = voice.name;
    if (!draft_.hauled) draft_.kind = simulation::SavpeTrainKind::multiple_unit;
    else if (source_.passenger) draft_.kind = simulation::SavpeTrainKind::passenger;
    draft_.path = source_.path;
    number_.fill(0);
    if (draft_.number) std::snprintf(number_.data(), number_.size(), "%u", draft_.number);
    start_.fill(0);
    std::snprintf(start_.data(), start_.size(), "%s", simulation::savpe_clock_text(draft_.start).substr(0, 5).c_str());
    arrivals_.assign(draft_.stops.size(), {});
    editing_arrival_ = -1;
    arrival_wrong_ = false;
    dirty_ = true;
    asking_replace_ = false;
    message_.clear();
    open_ = true;
}

#ifdef OPENRTS_HAS_IMGUI
namespace {

// A radio button whose label wraps at the window's edge, as ui::wrapped_checkbox's.
bool wrapped_radio(const char* label, int* value, const int button) {
    ImGui::PushID(button);
    bool chosen = ImGui::RadioButton("##mode", value, button);
    ImGui::PopID();
    ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
    ui::wrapped_text(label);
    if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
        *value = button;
        chosen = true;
    }
    return chosen;
}

void warning(const std::string& text) {
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.75f, 0.3f, 1.0f));
    ui::wrapped_text(text.c_str());
    ImGui::PopStyleColor();
}

} // namespace
#endif

void SavpeMaker::recompute() {
    simulation::savpe_make_times(draft_, source_.along, source_.limits, source_.train_length, source_.max_speed);
    dirty_ = false;
}

std::optional<simulation::SavpeTimetable> SavpeMaker::save(const bool replace) {
    if (!simulation::savpe_express_allowed(draft_)) draft_.express = false;
    auto all = load_savpe_timetables(source_.file);
    const auto same = std::find_if(all.begin(), all.end(), [&](const auto& t) { return t.number == draft_.number; });
    if (same != all.end() && !replace) {
        asking_replace_ = true;
        return std::nullopt;
    }
    if (same != all.end()) *same = draft_;
    else all.push_back(draft_);
    std::sort(all.begin(), all.end(), [](const auto& a, const auto& b) { return a.number < b.number; });
    asking_replace_ = false;
    if (!save_savpe_timetables(source_.file, all)) {
        const auto name = source_.file.u8string();
        message_ = trf("Could not write %s", reinterpret_cast<const char*>(name.c_str()));
        return std::nullopt;
    }
    message_ = source_.passenger ? trf("Train %u saved; it goes by this timetable now.", draft_.number)
                                 : trf("Train %u saved; the САВПЭ goes by it now.", draft_.number);
    return draft_;
}

// How the train is announced (testers 2026-12-27): the order of an ordinary
// departure's words, arriving with or without the next stop, the last stop
// ahead or at its platform, the route's voice
// when it has more than one.
void SavpeMaker::draw_voice() {
#ifdef OPENRTS_HAS_IMGUI
    const auto& voices = source_.voice_choices;
    const auto chosen = std::find_if(voices.begin(), voices.end(), [&](const auto& v) { return v.name == draft_.voice; });
    if (ui::wrapped_checkbox(tr("«Двери закрываются» before the next stop##savpe_doors"), &draft_.doors_first))
        choose(settings_.doors_first, draft_.doors_first);
    // The stops made: said by the voice, and those whose leaving keeps its
    // order (one recording, no such phrase) or whose arrival is one
    // recording, but the first and the last.
    std::size_t made = 0, said = 0, fixed = 0, joined = 0;
    if (chosen != voices.end()) {
        std::vector<std::size_t> stops;
        for (std::size_t i = 0; i < draft_.stops.size() && i < chosen->says.size() && i < chosen->fixed.size(); ++i)
            if (draft_.stops[i].stops) stops.push_back(i);
        made = stops.size();
        for (std::size_t k = 0; k < stops.size(); ++k) {
            said += chosen->says[stops[k]] ? 1 : 0;
            if (k == 0 || k + 1 == stops.size()) continue;
            fixed += chosen->fixed[stops[k]] ? 1 : 0;
            joined += stops[k] < chosen->joined.size() && chosen->joined[stops[k]] ? 1 : 0;
        }
    }
    if (draft_.doors_first && fixed > 0) ui::wrapped_hint(trf("no separate phrases, the order stays: %zu stops", fixed).c_str());
    if (ui::wrapped_checkbox(tr("Arriving, the next stop is not announced##savpe_arrival"), &draft_.arrival_alone))
        choose(settings_.arrival_alone, draft_.arrival_alone);
    if (draft_.arrival_alone && joined > 0) ui::wrapped_hint(trf("one recording, stays whole: %zu stops", joined).c_str());
    if (ui::wrapped_checkbox(tr("«Перед конечной» 200 m ahead##savpe_terminus"), &draft_.terminus_ahead))
        choose(settings_.terminus_ahead, draft_.terminus_ahead);
    if (draft_.terminus_ahead && chosen != voices.end() && !chosen->foretells)
        ui::wrapped_hint(tr("no «перед конечной» recording"));
    if (voices.size() < 2) return;
    // Wide enough for the longest name, the label after it kept in the window.
    const auto shown = [](const std::string& name) { return name.empty() ? tr("Main##savpe_voice") : name.c_str(); };
    const auto& style = ImGui::GetStyle();
    float width = 0.0f;
    for (const auto& v : voices) width = (std::max)(width, ImGui::CalcTextSize(shown(v.name), nullptr, true).x);
    width += style.FramePadding.x * 2.0f + ImGui::GetFrameHeight() + style.ItemInnerSpacing.x;
    const char* label = tr("Voice##savpe_voice");
    const float room = ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize(label, nullptr, true).x - style.ItemInnerSpacing.x;
    ImGui::SetNextItemWidth((std::max)((std::min)(width, room), ImGui::GetFontSize() * 5.0f));
    if (ImGui::BeginCombo(label, shown(draft_.voice))) {
        for (std::size_t i = 0; i < voices.size(); ++i) {
            ImGui::PushID(static_cast<int>(i));
            const bool now = voices[i].name == draft_.voice;
            if (ImGui::Selectable(shown(voices[i].name), now) && !now) {
                draft_.voice = voices[i].name;
                choose(settings_.voice, draft_.voice);
            }
            if (now) ImGui::SetItemDefaultFocus();
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    if (!draft_.voice.empty())
        ui::wrapped_hint((said < made ? trf("%zu stops of %zu, the others by the main voice", said, made) : trf("%zu stops of %zu", said, made)).c_str());
#endif
}

std::optional<simulation::SavpeTimetable> SavpeMaker::draw() {
#ifdef OPENRTS_HAS_IMGUI
    if (!open_) return std::nullopt;
    if (dirty_) recompute();
    ImGui::SetNextWindowSize(ImVec2(700.0f, 680.0f), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin(source_.passenger ? tr("Passenger train's timetable###savpe_maker") : tr("САВПЭ timetable###savpe_maker"), &open_,
                      ImGuiWindowFlags_NoCollapse)) {
        ImGui::End();
        return std::nullopt;
    }
    std::optional<simulation::SavpeTimetable> made;
    ImGui::TextWrapped("%s", trf("Path: %s", source_.path.c_str()).c_str());
    if (!source_.voices.empty()) ImGui::TextWrapped("%s", source_.voices.c_str());
    else if (source_.line >= 0) ImGui::TextWrapped("%s", trf("Voices: line %d of the installed САВПЭ's sounds.", source_.line).c_str());
    else if (!source_.passenger)
        ImGui::TextWrapped("%s", tr("No voices found for this path: the timetable works, the stops are not announced."));

    // The number and its check, said beside it.
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 5.0f);
    if (ImGui::InputText(tr("Train number##savpe_number"), number_.data(), number_.size(), ImGuiInputTextFlags_CharsDecimal)) {
        draft_.number = static_cast<std::uint32_t>(std::strtoul(number_.data(), nullptr, 10));
        asking_replace_ = false;
    }
    // Odd or even: by the line's own trains when its timetables tell
    // (Pavlovsk's and Kuban's odd ones run with the kilometres falling),
    // else not checked: the kilometres say nothing of it (testers
    // 2026-12-21).
    const int odd_way = source_.odd_direction != 0 ? simulation::savpe_direction(source_.stops) * source_.odd_direction : 0;
    const auto check = simulation::savpe_check_number(draft_.number, odd_way, draft_.kind);
    const bool number_ok = check == simulation::SavpeNumberCheck::fits;
    // What to change, with a number that would do (testers, 2026-12-21:
    // 6001 on an even path, "Make the timetable" grey, the line read as a
    // statement, not as what to do).
    std::string check_text;
    switch (check) {
    case simulation::SavpeNumberCheck::fits: check_text = tr("The number fits."); break;
    case simulation::SavpeNumberCheck::not_four_digits: check_text = tr("A suburban train's number: four digits from 6 or 7."); break;
    case simulation::SavpeNumberCheck::not_suburban: check_text = tr("A suburban train's number starts with 6 or 7."); break;
    case simulation::SavpeNumberCheck::not_passenger: check_text = tr("A passenger train's number: 1 to 998."); break;
    case simulation::SavpeNumberCheck::odd_wanted:
        check_text = trf("On this line the odd trains run this way (by the route's САВПЭ timetables): the number must be odd (for example %u).",
                         draft_.number + 1);
        break;
    case simulation::SavpeNumberCheck::even_wanted:
        check_text = trf("On this line the even trains run this way (by the route's САВПЭ timetables): the number must be even (for example %u).",
                         draft_.number + 1);
        break;
    }
    if (check == simulation::SavpeNumberCheck::fits) ImGui::TextDisabled("%s", check_text.c_str());
    else warning(check_text);
    // An express (testers 2026-12-22): its welcome "с остановками" and the
    // stops it makes; only with more passed than made. The voice's alone: a
    // passenger train without a САВПЭ has no tick for it.
    if (announced()) {
        const bool express_allowed = simulation::savpe_express_allowed(draft_);
        bool express = draft_.express && express_allowed;
        ImGui::BeginDisabled(!express_allowed);
        if (ui::wrapped_checkbox(express_allowed ? tr("Express: «с остановками» and its stops##savpe_express")
                                                 : tr("Express: more stops passed than made needed##savpe_express"),
                                 &express)) {
            draft_.express = express;
            choose(settings_.express, express);
        }
        ImGui::EndDisabled();
        draw_voice();
    }

    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 5.0f);
    if (ImGui::InputText("##savpe_start", start_.data(), start_.size())) {
        const double start = simulation::savpe_parse_clock(start_.data());
        if (start >= 0.0) {
            draft_.start = start;
            dirty_ = true;
        }
    }
    ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
    ui::wrapped_text(tr("Leaves the first stop at (hh:mm)"));
    const bool start_ok = simulation::savpe_parse_clock(start_.data()) >= 0.0;
    if (!start_ok) warning(tr("The time as hh:mm, for example 12:05."));

    // The train (2026-12-23, testers): a multiple unit speeds up at one
    // rate, a loco-hauled passenger train by its traction. Coaches behind a
    // locomotive are the one, a multiple unit the other: nothing to choose
    // (testers 2026-12-25); a choice for a locomotive without coaches, or
    // this timetable saved as a passenger train's.
    int train = draft_.kind == simulation::SavpeTrainKind::passenger && draft_.hauled ? 1 : 0;
    if (draft_.hauled) {
        const auto& hauled = *draft_.hauled;
        if (source_.passenger) {
            ImGui::TextWrapped("%s", trf("Train: %s + %d cars, %.0f t", hauled.locomotive.c_str(), hauled.cars, hauled.mass / 1000.0f).c_str());
        } else {
            bool kind_changed = ImGui::RadioButton(tr("Multiple unit##savpe_kind"), &train, 0);
            const auto passenger =
                trf("Passenger: %s + %d cars, %.0f t###savpe_passenger", hauled.locomotive.c_str(), hauled.cars, hauled.mass / 1000.0f);
            kind_changed = ImGui::RadioButton(passenger.c_str(), &train, 1) || kind_changed;
            if (kind_changed) {
                draft_.kind = train == 1 ? simulation::SavpeTrainKind::passenger : simulation::SavpeTrainKind::multiple_unit;
                dirty_ = true;
            }
        }
    }
    const bool by_traction = train == 1 && draft_.hauled;
    if (by_traction) {
        // The .eng's MaxForce, typed over: a DLL engine's is often far
        // above what it pulls.
        float force = draft_.hauled->force / 1000.0f;
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 5.0f);
        if (ImGui::InputFloat(tr("Traction force, kN##savpe_force"), &force, 0.0f, 0.0f, "%.0f") && force >= 1.0f) {
            draft_.hauled->force = force * 1000.0f;
            dirty_ = true;
        }
        ImGui::SameLine();
        ImGui::TextDisabled("%s", trf("%.0f kW", draft_.hauled->power / 1000.0f).c_str());
    }

    int mode = draft_.strict ? 0 : 1;
    bool mode_changed = wrapped_radio(by_traction ? tr("strict: 10 km/h under the allowed speed, 0.15 m/s² up, 0.4 down")
                                                  : tr("strict: 10 km/h under the allowed speed, 0.6 m/s²"),
                                      &mode, 0);
    mode_changed = wrapped_radio(by_traction ? tr("easy: 20 km/h under the allowed speed, 0.1 m/s² up, 0.25 down")
                                             : tr("easy: 20 km/h under the allowed speed, 0.45 m/s²"),
                                 &mode, 1) ||
                   mode_changed;
    if (mode_changed) {
        draft_.strict = mode == 0;
        choose(settings_.strict, draft_.strict);
        dirty_ = true;
    }
    ImGui::TextWrapped("%s", tr("Tick the stops the train makes; the standing goes in steps of 30 s. The times come from the path's "
                                "permanent limits and switches, a minute more to the first stop (the brakes tried) and to the last "
                                "(a red signal ahead)."));
    ImGui::TextWrapped("%s", tr("An arrival may be typed in (hh:mm or hh:mm:ss, then Enter): the departure follows by the standing, the "
                                "times after it from there; «by the limits» gives the worked-out one back."));
    if (source_.stations_by_base)
        ImGui::TextWrapped("%s", tr("Stations are the route's station base's (its .rtsdb); every other platform is a halt (о.п.), and so is "
                                    "one named «о.п.», «пл.» or «... км»."));

    // Every stop ticked, or none but the first and the last (testers 2026-12-24: an express).
    if (ImGui::Button(tr("Tick all##savpe_stops"))) {
        for (auto& s : draft_.stops) s.stops = true;
        dirty_ = true;
    }
    ImGui::SameLine();
    if (ImGui::Button(tr("Untick all##savpe_stops"))) {
        for (std::size_t i = 0; i < draft_.stops.size(); ++i) draft_.stops[i].stops = i == 0 || i + 1 == draft_.stops.size();
        dirty_ = true;
    }

    // The stops.
    std::size_t ticked = 0;
    for (const auto& s : draft_.stops) ticked += s.stops ? 1 : 0;
    // Room under it for the buttons, and the warnings when there are some.
    const bool any_early = std::any_of(draft_.stops.begin(), draft_.stops.end(), [](const auto& s) { return s.stops && s.too_early(); });
    const float below = 3.5f + (any_early ? 2.5f : 0.0f) + (arrival_wrong_ ? 1.5f : 0.0f);
    const float table_height = (std::max)(ImGui::GetContentRegionAvail().y - ImGui::GetFrameHeightWithSpacing() * below, 120.0f);
    auto flags = ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp;
    // A narrow window: sideways too, the names kept readable.
    const float least = ImGui::GetFontSize() * 38.0f;
    const bool narrow = ImGui::GetContentRegionAvail().x < least;
    if (narrow) flags |= ImGuiTableFlags_ScrollX;
    if (ImGui::BeginTable("##savpe_stops", 6, flags, ImVec2(0.0f, table_height), narrow ? least : 0.0f)) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn(tr("Stops##savpe_col"), ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableSetupColumn(tr("Platform##savpe_col"), ImGuiTableColumnFlags_WidthStretch, 3.0f);
        ImGui::TableSetupColumn(tr("km##savpe_col"), ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableSetupColumn(tr("Standing##savpe_col"), ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableSetupColumn(tr("Arrives##savpe_col"), ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableSetupColumn(tr("Leaves##savpe_col"), ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableHeadersRow();
        for (std::size_t i = 0; i < draft_.stops.size(); ++i) {
            auto& s = draft_.stops[i];
            ImGui::PushID(static_cast<int>(i));
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            if (ImGui::Checkbox("##tick", &s.stops)) dirty_ = true;
            ImGui::TableNextColumn();
            const auto kind = s.station ? tr("station") : tr("halt");
            if (s.stops) ImGui::TextWrapped("%s (%s)", s.name.c_str(), kind);
            else ImGui::TextDisabled("%s (%s, %s)", s.name.c_str(), kind, tr("passed"));
            ImGui::TableNextColumn();
            if (s.km >= 0.0f) ImGui::Text("%.1f", s.km);
            ImGui::TableNextColumn();
            if (s.stops) {
                ImGui::PushButtonRepeat(true); // held: on and on, a long standing has no other way in
                if (ImGui::SmallButton("-") && s.standing > simulation::savpe_standing_step) {
                    s.standing -= simulation::savpe_standing_step;
                    dirty_ = true;
                }
                ImGui::SameLine();
                ImGui::TextUnformatted(simulation::savpe_standing_text(s.standing).c_str());
                ImGui::SameLine();
                if (ImGui::SmallButton("+") && s.standing < simulation::savpe_standing_most) {
                    s.standing += simulation::savpe_standing_step;
                    dirty_ = true;
                }
                ImGui::PopButtonRepeat();
            }
            ImGui::TableNextColumn();
            if (s.arrival >= 0.0 && i < arrivals_.size()) {
                // Typed in: taken when the field is left (Enter, a click elsewhere).
                auto& typed = arrivals_[i];
                if (editing_arrival_ != static_cast<int>(i))
                    std::snprintf(typed.data(), typed.size(), "%s", simulation::savpe_clock_text(s.arrival).c_str());
                ImGui::SetNextItemWidth(ImGui::CalcTextSize("00:00:00").x + ImGui::GetStyle().FramePadding.x * 2.0f + 2.0f);
                if (s.too_early()) ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.75f, 0.3f, 1.0f));
                ImGui::InputText("##arrival", typed.data(), typed.size(), ImGuiInputTextFlags_CharsNoBlank | ImGuiInputTextFlags_AutoSelectAll);
                if (s.too_early()) ImGui::PopStyleColor();
                if (ImGui::IsItemActive()) editing_arrival_ = static_cast<int>(i);
                if (ImGui::IsItemDeactivatedAfterEdit()) {
                    const double typed_at = simulation::savpe_parse_clock(typed.data());
                    arrival_wrong_ = typed_at < 0.0 && typed[0] != 0;
                    if (typed_at >= 0.0 || typed[0] == 0) {
                        s.set_arrival = typed_at >= 0.0 ? typed_at : -1.0;
                        dirty_ = true;
                    }
                    editing_arrival_ = -1;
                } else if (ImGui::IsItemDeactivated()) {
                    editing_arrival_ = -1;
                }
                if (s.set_arrival >= 0.0) {
                    ImGui::SameLine();
                    if (ImGui::SmallButton(tr("by the limits##savpe_arrival"))) {
                        s.set_arrival = -1.0;
                        dirty_ = true;
                    }
                }
            }
            ImGui::TableNextColumn();
            if (s.departure >= 0.0) ImGui::TextUnformatted(simulation::savpe_clock_text(s.departure).c_str());
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    // Arrivals typed in before the train can be there by the limits.
    std::string early;
    for (const auto& s : draft_.stops)
        if (s.stops && s.too_early())
            early += (early.empty() ? "" : ", ") + trf("%s (not before %s)", s.name.c_str(), simulation::savpe_clock_text(s.earliest).c_str());
    if (!early.empty()) warning(trf("Earlier than the limits let the train be there: %s.", early.c_str()));
    if (arrival_wrong_) warning(tr("An arrival as hh:mm or hh:mm:ss, for example 12:05:30; empty: by the limits."));

    const bool ready = number_ok && start_ok && ticked >= 2;
    if (asking_replace_) {
        warning(trf("Train %u is already saved on this route: replace it, or change the number.", draft_.number));
        if (ImGui::Button(tr("Replace it##savpe"))) made = save(true);
        ImGui::SameLine();
        if (ImGui::Button(tr("Keep the saved one##savpe"))) asking_replace_ = false;
    } else {
        ImGui::BeginDisabled(!ready);
        if (ImGui::Button(tr("Make the timetable##savpe"))) made = save(false);
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button(tr("Close##savpe_maker"))) open_ = false;
        // Why it is grey, beside it.
        if (!ready) {
            ImGui::SameLine();
            ui::wrapped_hint(!number_ok  ? tr("first fix the train's number (above)")
                             : !start_ok ? tr("first fix the departure time (above)")
                                         : tr("at least two stops ticked"));
        }
    }
    if (!message_.empty()) ImGui::TextWrapped("%s", message_.c_str());
    ImGui::End();
    return made;
#else
    return std::nullopt;
#endif
}

namespace {

// A difference of times of the day, -12 h .. +12 h.
double day_difference(double seconds) {
    seconds = std::fmod(seconds, 86400.0);
    if (seconds > 43200.0) seconds -= 86400.0;
    if (seconds < -43200.0) seconds += 86400.0;
    return seconds;
}

// "2:05" (minutes:seconds), "1:02:05" past an hour.
std::string span_text(double seconds) {
    const auto s = static_cast<long long>(std::llround(std::abs(seconds)));
    char text[24];
    if (s >= 3600) std::snprintf(text, sizeof text, "%lld:%02lld:%02lld", s / 3600, s / 60 % 60, s % 60);
    else std::snprintf(text, sizeof text, "%lld:%02lld", s / 60, s % 60);
    return text;
}

// "+2:05" late, "-0:40" early.
std::string delta_text(const double seconds) {
    return (seconds >= 0.0 ? "+" : "-") + span_text(seconds);
}

constexpr double on_time = 30.0; // s either way: on time

} // namespace

void SavpeTimetableWindow::follow(const Now& now, const float dt) {
    const std::size_t n = now.stops.size();
    if (now.version != version_ || came_.size() != n) {
        version_ = now.version;
        came_.assign(n, -1.0);
        left_.assign(n, -1.0);
        passed_.assign(n, -1.0);
        last_place_.reset();
        standing_at_.reset();
        standing_ = 0.0f;
        delay_known_ = false;
        missed_.reset();
    }
    if (!now.place) return;
    const double at = *now.place;
    const auto zone = [&](const std::size_t i) {
        const double length = (std::max)(now.stops[i].length, 50.0);
        return at >= now.stops[i].along - length - 20.0 && at <= now.stops[i].along + 50.0;
    };
    // The first place: the stops behind were before it was followed.
    if (!last_place_)
        for (std::size_t i = 0; i < n; ++i)
            if (now.stops[i].along + 50.0 < at) passed_[i] = -2.0;
    std::optional<std::size_t> here;
    if (std::abs(now.speed) < 0.3f)
        for (std::size_t i = 0; i < n; ++i)
            if (!now.stops[i].through && zone(i)) here = i;
    if (here) {
        standing_ = here == standing_at_ ? standing_ + dt : dt;
        // Came: once it has stood there a moment (not a stop at a signal through it).
        if (came_[*here] < 0.0 && standing_ >= 2.0f) {
            came_[*here] = now.clock;
            missed_.reset();
            if (now.stops[*here].arrival >= 0.0) {
                delay_ = day_difference(now.clock - now.stops[*here].arrival);
                delay_known_ = true;
            }
        }
        standing_at_ = here;
    } else {
        if (standing_at_) {
            const auto i = *standing_at_;
            if (came_[i] >= 0.0 && left_[i] < 0.0) {
                left_[i] = now.clock;
                if (now.stops[i].departure >= 0.0) {
                    delay_ = day_difference(now.clock - now.stops[i].departure);
                    delay_known_ = true;
                }
            }
        }
        standing_at_.reset();
        standing_ = 0.0f;
    }
    // Gone through without standing. A stop with its times: late or early
    // by its departure (as if it had left there), and said (testers
    // 2026-12-21: through о.п. Новая 1:20 early, the window still said
    // "On time" from the stop before).
    if (last_place_)
        for (std::size_t i = 0; i < n; ++i) {
            // A platform with no stop: its time at its far end, as worked out.
            if (now.stops[i].through) {
                if (passed_[i] == -1.0 && at >= now.stops[i].along) passed_[i] = *last_place_ < now.stops[i].along ? now.clock : -2.0;
                continue;
            }
            if (came_[i] < 0.0 && passed_[i] == -1.0 && *last_place_ <= now.stops[i].along + 50.0 && at > now.stops[i].along + 50.0) {
                passed_[i] = now.clock;
                const auto& s = now.stops[i];
                const double due = s.departure >= 0.0 ? s.departure : s.arrival;
                if (due >= 0.0) {
                    delay_ = day_difference(now.clock - due);
                    delay_known_ = true;
                    missed_ = i;
                }
            }
        }
    last_place_ = at;
}

bool SavpeTimetableWindow::draw(const Now& now) {
#ifdef OPENRTS_HAS_IMGUI
    if (!open_) return false;
    // Wide enough for all its columns at the font in use (narrower: they scroll).
    const float font = ImGui::GetFontSize();
    ImGui::SetNextWindowSize(ImVec2(font * 52.0f, font * 30.0f), ImGuiCond_FirstUseEver);
    bool open = true;
    if (!ImGui::Begin(now.passenger ? tr("The passenger train's timetable###savpe_timetable_window")
                                    : tr("САВПЭ: the timetable###savpe_timetable_window"),
                      &open, ImGuiWindowFlags_NoCollapse)) {
        ImGui::End();
        open_ = open;
        return !open;
    }
    const ImVec4 warm(1.0f, 0.75f, 0.3f, 1.0f);
    const ImVec4 green(0.55f, 0.9f, 0.55f, 1.0f);
    if (!now.has_device && now.passenger) {
        ImGui::TextWrapped("%s", tr("The train needs a path: an activity, a timetable or the path of the start menu."));
    } else if (!now.has_device) {
        ImGui::TextWrapped("%s", tr("openRTS's САВПЭ is not on this train: it runs on a train with an installed САВПЭ (its keys in the "
                                    "cab) put on a path, an activity or a timetable."));
    } else {
        if (now.number) ImGui::TextWrapped("%s", trf("Train %u on the path %s.", now.number, now.path.c_str()).c_str());
        else if (now.passenger)
            ImGui::TextWrapped("%s", tr("No timetable: make one in the Train window («Passenger train's timetable...»). The path's stops "
                                        "below, without times."));
        else if (now.informer)
            ImGui::TextWrapped("%s", tr("The informer is silent: enter the number of a train with a saved timetable on the КЛУБ (the train's data: the driver's number, then the train's)."));
        else
            ImGui::TextWrapped("%s", tr("No timetable: enter the train's number on the САВПЭ's keys (Ф1), or make one in the Train window "
                                        "(«Make a САВПЭ timetable...»). The path's stops below, without times."));
        if (!now.powered) ImGui::TextColored(warm, "%s", tr("The САВПЭ is switched off (its «Сеть» in the cab): it says nothing."));
        else if (now.keyed && !now.started && now.informer) {
            if (now.number) ImGui::TextWrapped("%s", tr("The informer waits for its button «ИНФОРМАТОР»: it gives the welcome."));
        } else if (now.keyed && !now.started)
            ImGui::TextWrapped("%s", tr("The САВПЭ waits for a train: made here or entered on its keys at a stop, it gives the welcome and the time to the departure. "
                                        "ТЕСТ takes the pause (the star) off, the next stop comes 15 s before the departure; ПУСК counts the way to it."));
        // Whose voices it says: the train's own recordings, or why not, or
        // that nothing voices it (testers 2026-12-21).
        if (!now.voices.empty()) ImGui::TextWrapped("%s", now.voices.c_str());
        // Where the train is: at a stop, or the next one.
        const std::size_t n = now.stops.size();
        std::optional<std::size_t> next;
        const auto at = now.place;
        if (at)
            for (std::size_t i = 0; i < n && i < came_.size(); ++i) {
                if (now.stops[i].through || left_[i] >= 0.0 || passed_[i] != -1.0 || now.stops[i].along + 50.0 < *at) continue;
                next = i;
                break;
            }
        double delay = delay_known_ ? delay_ : 0.0;
        bool known = delay_known_;
        if (!at) {
            ImGui::TextColored(warm, "%s", tr("The train's place on its path is not known."));
        } else if (standing_at_ && standing_at_ == next && came_[*next] >= 0.0) {
            const auto& s = now.stops[*next];
            if (s.departure >= 0.0) {
                const double wait = day_difference(s.departure - now.clock);
                ImGui::TextWrapped("%s", (wait >= 0.0 ? trf("At %s; leaves at %s, in %s.", s.name.c_str(), simulation::savpe_clock_text(s.departure).c_str(),
                                                            span_text(wait).c_str())
                                                      : trf("At %s; it was to leave at %s.", s.name.c_str(), simulation::savpe_clock_text(s.departure).c_str()))
                                             .c_str());
                if (wait < -on_time) {
                    delay = -wait;
                    known = true;
                }
            } else if (*next + 1 >= n) {
                ImGui::TextWrapped("%s", trf("At %s, the last stop.", s.name.c_str()).c_str());
            } else {
                ImGui::TextWrapped("%s", trf("At %s.", s.name.c_str()).c_str()); // no timetable: no time to leave
            }
        } else if (next) {
            const auto& s = now.stops[*next];
            const double km = (std::max)(s.along - *at, 0.0) / 1000.0;
            if (s.arrival >= 0.0) {
                ImGui::TextWrapped("%s", trf("Next: %s, %.1f km on; arrives at %s.", s.name.c_str(), km, simulation::savpe_clock_text(s.arrival).c_str()).c_str());
                const double over = day_difference(now.clock - s.arrival);
                if (over > on_time && over > delay) {
                    delay = over;
                    known = true;
                }
            } else {
                ImGui::TextWrapped("%s", trf("Next: %s, %.1f km on.", s.name.c_str(), km).c_str());
            }
        } else if (n > 0) {
            ImGui::TextWrapped("%s", tr("All the stops are behind."));
        }
        if (missed_ && *missed_ < n)
            ImGui::TextColored(warm, "%s", trf("Went through %s without stopping.", now.stops[*missed_].name.c_str()).c_str());
        if (now.number && known) {
            if (delay > on_time) ImGui::TextColored(warm, "%s", trf("Late by %s.", span_text(delay).c_str()).c_str());
            else if (delay < -on_time) ImGui::TextColored(green, "%s", trf("Early by %s.", span_text(delay).c_str()).c_str());
            else ImGui::TextColored(green, "%s", tr("On time."));
        }
        // The stops: sideways scrolled when the window is narrow, the names wrapped.
        const float em = ImGui::GetFontSize();
        const float table_height = (std::max)(ImGui::GetContentRegionAvail().y - ImGui::GetFrameHeightWithSpacing() * 1.5f, 100.0f);
        const auto flags = ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollX | ImGuiTableFlags_ScrollY |
                           ImGuiTableFlags_SizingFixedFit;
        if (ImGui::BeginTable("##savpe_timetable", 6, flags, ImVec2(0.0f, table_height))) {
            ImGui::TableSetupScrollFreeze(1, 1);
            ImGui::TableSetupColumn(tr("Stop##savpe_window"), ImGuiTableColumnFlags_WidthFixed, em * 14.5f);
            ImGui::TableSetupColumn(tr("Arrives##savpe_window"), ImGuiTableColumnFlags_WidthFixed);
            ImGui::TableSetupColumn(tr("Leaves##savpe_window"), ImGuiTableColumnFlags_WidthFixed);
            ImGui::TableSetupColumn(tr("Came##savpe_window"), ImGuiTableColumnFlags_WidthFixed);
            ImGui::TableSetupColumn(tr("Left##savpe_window"), ImGuiTableColumnFlags_WidthFixed);
            ImGui::TableSetupColumn(tr("Late / early##savpe_window"), ImGuiTableColumnFlags_WidthFixed);
            ImGui::TableHeadersRow();
            for (std::size_t i = 0; i < n; ++i) {
                const auto& s = now.stops[i];
                const bool behind = i < came_.size() && (left_[i] >= 0.0 || passed_[i] != -1.0);
                ImGui::TableNextRow();
                if (next && *next == i) ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg1, ImGui::GetColorU32(ImVec4(0.25f, 0.4f, 0.25f, 0.55f)));
                ImGui::TableNextColumn();
                const auto kind = s.station ? tr("station") : tr("halt");
                if (behind) ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
                ImGui::PushTextWrapPos(0.0f);
                ImGui::TextUnformatted((s.name + " (" + kind + ")").c_str());
                ImGui::PopTextWrapPos();
                ImGui::TableNextColumn();
                if (s.through) ImGui::TextUnformatted(tr("passed"));
                else ImGui::TextUnformatted(s.arrival >= 0.0 ? simulation::savpe_clock_text(s.arrival).c_str() : "");
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(s.departure >= 0.0 ? simulation::savpe_clock_text(s.departure).c_str() : "");
                ImGui::TableNextColumn();
                if (i < came_.size() && came_[i] >= 0.0) ImGui::TextUnformatted(simulation::savpe_clock_text(came_[i]).c_str());
                else if (i < passed_.size() && passed_[i] >= 0.0) ImGui::TextUnformatted(trf("passed %s", simulation::savpe_clock_text(passed_[i]).c_str()).c_str());
                ImGui::TableNextColumn();
                if (i < left_.size() && left_[i] >= 0.0) ImGui::TextUnformatted(simulation::savpe_clock_text(left_[i]).c_str());
                ImGui::TableNextColumn();
                // Late or early: by the departure when it has left, else by the arrival.
                std::optional<double> d;
                if (i < left_.size() && left_[i] >= 0.0 && s.departure >= 0.0) d = day_difference(left_[i] - s.departure);
                else if (i < came_.size() && came_[i] >= 0.0 && s.arrival >= 0.0) d = day_difference(came_[i] - s.arrival);
                else if (i < passed_.size() && passed_[i] >= 0.0 && (s.departure >= 0.0 || s.arrival >= 0.0))
                    d = day_difference(passed_[i] - (s.departure >= 0.0 ? s.departure : s.arrival));
                if (d) {
                    if (behind) ImGui::PopStyleColor();
                    ImGui::TextColored(*d > on_time ? warm : green, "%s", delta_text(*d).c_str());
                    if (behind) ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
                }
                if (behind) ImGui::PopStyleColor();
            }
            ImGui::EndTable();
        }
    }
    if (ImGui::Button(tr("Close##savpe_timetable_window"))) open = false;
    ImGui::SameLine();
    ImGui::TextDisabled("%s", tr("Ctrl+F11 opens and closes it."));
    ImGui::End();
    const bool closed = open_ && !open;
    open_ = open;
    return closed;
#else
    (void)now;
    return false;
#endif
}

} // namespace openrts::viewer
