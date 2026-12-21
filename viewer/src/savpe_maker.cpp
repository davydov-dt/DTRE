#include "savpe_maker.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <system_error>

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
    // The clock's next whole minute.
    draft_.start = std::fmod(std::ceil(source_.clock / 60.0) * 60.0, 86400.0);
    // The one it goes by now, on this path: its number, start, ticks.
    if (current && current->path == source_.path) {
        draft_.number = current->number;
        draft_.strict = current->strict;
        draft_.start = current->start;
        const auto matched = simulation::savpe_match_stops(*current, source_.stops);
        for (std::size_t i = 0; i < matched.size() && i < draft_.stops.size(); ++i) {
            if (matched[i] < 0) continue;
            const auto& was = current->stops[static_cast<std::size_t>(matched[i])];
            draft_.stops[i].stops = was.stops;
            draft_.stops[i].standing = was.standing;
        }
    }
    draft_.path = source_.path;
    number_.fill(0);
    if (draft_.number) std::snprintf(number_.data(), number_.size(), "%u", draft_.number);
    start_.fill(0);
    std::snprintf(start_.data(), start_.size(), "%s", simulation::savpe_clock_text(draft_.start).substr(0, 5).c_str());
    dirty_ = true;
    asking_replace_ = false;
    message_.clear();
    open_ = true;
}

void SavpeMaker::recompute() {
    simulation::savpe_make_times(draft_, source_.along, source_.limits, source_.train_length, source_.max_speed);
    dirty_ = false;
}

std::optional<simulation::SavpeTimetable> SavpeMaker::save(const bool replace) {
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
    message_ = trf("Train %u saved; the САВПЭ goes by it now.", draft_.number);
    return draft_;
}

std::optional<simulation::SavpeTimetable> SavpeMaker::draw() {
#ifdef OPENRTS_HAS_IMGUI
    if (!open_) return std::nullopt;
    if (dirty_) recompute();
    ImGui::SetNextWindowSize(ImVec2(700.0f, 620.0f), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin(tr("САВПЭ timetable###savpe_maker"), &open_, ImGuiWindowFlags_NoCollapse)) {
        ImGui::End();
        return std::nullopt;
    }
    std::optional<simulation::SavpeTimetable> made;
    ImGui::TextWrapped("%s", trf("Path: %s", source_.path.c_str()).c_str());
    if (!source_.voices.empty()) ImGui::TextWrapped("%s", source_.voices.c_str());
    else if (source_.line >= 0) ImGui::TextWrapped("%s", trf("Voices: line %d of the installed САВПЭ's sounds.", source_.line).c_str());
    else ImGui::TextWrapped("%s", tr("No voices found for this path: the timetable works, the stops are not announced."));

    // The number and its check, said beside it.
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 5.0f);
    if (ImGui::InputText(tr("Train number##savpe_number"), number_.data(), number_.size(), ImGuiInputTextFlags_CharsDecimal)) {
        draft_.number = static_cast<std::uint32_t>(std::strtoul(number_.data(), nullptr, 10));
        asking_replace_ = false;
    }
    const auto check = simulation::savpe_check_number(draft_.number, simulation::savpe_direction(source_.stops));
    const char* check_text = nullptr;
    switch (check) {
    case simulation::SavpeNumberCheck::fits: check_text = tr("The number fits."); break;
    case simulation::SavpeNumberCheck::not_four_digits: check_text = tr("A suburban train's number: four digits from 6 or 7."); break;
    case simulation::SavpeNumberCheck::not_suburban: check_text = tr("A suburban train's number starts with 6 or 7."); break;
    case simulation::SavpeNumberCheck::odd_wanted: check_text = tr("The kilometres rise along this path: the train is odd, its number odd."); break;
    case simulation::SavpeNumberCheck::even_wanted: check_text = tr("The kilometres fall along this path: the train is even, its number even."); break;
    }
    if (check == simulation::SavpeNumberCheck::fits) ImGui::TextDisabled("%s", check_text);
    else ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.3f, 1.0f), "%s", check_text);

    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 5.0f);
    if (ImGui::InputText(tr("Leaves the first stop at (hh:mm)##savpe_start"), start_.data(), start_.size())) {
        const double start = simulation::savpe_parse_clock(start_.data());
        if (start >= 0.0) {
            draft_.start = start;
            dirty_ = true;
        }
    }
    const bool start_ok = simulation::savpe_parse_clock(start_.data()) >= 0.0;
    if (!start_ok) ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.3f, 1.0f), "%s", tr("The time as hh:mm, for example 12:05."));

    int mode = draft_.strict ? 0 : 1;
    bool mode_changed = ImGui::RadioButton(tr("strict: 10 km/h under the limits, 0.6 m/s²"), &mode, 0);
    mode_changed = ImGui::RadioButton(tr("easy: 20 km/h under the limits, 0.45 m/s²"), &mode, 1) || mode_changed;
    if (mode_changed) {
        draft_.strict = mode == 0;
        dirty_ = true;
    }
    ImGui::TextWrapped("%s", tr("Tick the stops the train makes; the standing goes in steps of 30 s. The times come from the path's "
                                "permanent limits and switches, speeding up and slowing down alike for every train."));

    // The stops.
    std::size_t ticked = 0;
    for (const auto& s : draft_.stops) ticked += s.stops ? 1 : 0;
    const float table_height = (std::max)(ImGui::GetContentRegionAvail().y - ImGui::GetFrameHeightWithSpacing() * 3.5f, 120.0f);
    const auto flags = ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp;
    if (ImGui::BeginTable("##savpe_stops", 6, flags, ImVec2(0.0f, table_height))) {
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
                if (ImGui::SmallButton("-") && s.standing > simulation::savpe_standing_step) {
                    s.standing -= simulation::savpe_standing_step;
                    dirty_ = true;
                }
                ImGui::SameLine();
                ImGui::Text(tr("%d s"), s.standing);
                ImGui::SameLine();
                if (ImGui::SmallButton("+") && s.standing < simulation::savpe_standing_most) {
                    s.standing += simulation::savpe_standing_step;
                    dirty_ = true;
                }
            }
            ImGui::TableNextColumn();
            if (s.arrival >= 0.0) ImGui::TextUnformatted(simulation::savpe_clock_text(s.arrival).c_str());
            ImGui::TableNextColumn();
            if (s.departure >= 0.0) ImGui::TextUnformatted(simulation::savpe_clock_text(s.departure).c_str());
            ImGui::PopID();
        }
        ImGui::EndTable();
    }

    const bool ready = check == simulation::SavpeNumberCheck::fits && start_ok && ticked >= 2;
    if (asking_replace_) {
        ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.3f, 1.0f), "%s",
                           trf("Train %u is already saved on this route: replace it, or change the number.", draft_.number).c_str());
        if (ImGui::Button(tr("Replace it##savpe"))) made = save(true);
        ImGui::SameLine();
        if (ImGui::Button(tr("Keep the saved one##savpe"))) asking_replace_ = false;
    } else {
        ImGui::BeginDisabled(!ready);
        if (ImGui::Button(tr("Make the timetable##savpe"))) made = save(false);
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button(tr("Close##savpe_maker"))) open_ = false;
        if (!ready && ticked < 2) {
            ImGui::SameLine();
            ImGui::TextDisabled("%s", tr("at least two stops ticked"));
        }
    }
    if (!message_.empty()) ImGui::TextWrapped("%s", message_.c_str());
    ImGui::End();
    return made;
#else
    return std::nullopt;
#endif
}

} // namespace openrts::viewer
