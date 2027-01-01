// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "mods_tab.hpp"

#include <algorithm>
#include <cstddef>
#include <optional>
#include <system_error>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellapi.h>
#endif

#include <imgui.h>

#include <openrts/core/core.hpp>
#include <openrts/ui/text.hpp>

#include "../../viewer/src/menu_style.hpp"

namespace openrts::game {
namespace fs = std::filesystem;
using ui::tr;
using ui::trf;
using viewer::menu::hint;
using viewer::menu::warning;

namespace {

// The folder's entries and openrts.ini with their times, as one text:
// another when a mod was added, taken away or replaced.
[[nodiscard]] std::string look(const fs::path& root) {
    std::vector<std::string> found;
    const auto note = [&](const fs::path& path) {
        std::error_code error;
        const auto time = fs::last_write_time(path, error);
        found.push_back(core::path_text(path.filename()) + '|' + (error ? std::string("-") : std::to_string(time.time_since_epoch().count())));
    };
    std::error_code error;
    for (const auto& entry : fs::directory_iterator(root / "MODS_OPENRTS", error)) note(entry.path());
    std::sort(found.begin(), found.end());
    note(root / "openrts.ini");
    std::string text;
    for (const auto& line : found) text += line + '\n';
    return text;
}

void open_mods_folder(const fs::path& root) {
#ifdef _WIN32
    const auto folder = root / "MODS_OPENRTS";
    std::error_code error;
    fs::create_directories(folder, error);
    ShellExecuteW(nullptr, L"open", folder.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
#else
    (void)root;
#endif
}

[[nodiscard]] const char* reason(const core::ModListResult result) {
    switch (result) {
    case core::ModListResult::done: return "";
    case core::ModListResult::not_read: return tr("openrts.ini is not read: no access to the RTS folder.");
    case core::ModListResult::not_written: return tr("openrts.ini is not written: no access to the RTS folder.");
    case core::ModListResult::not_text: return tr("openrts.ini is not UTF-8 text: save it as UTF-8.");
    case core::ModListResult::bad_name: return tr("A mod's name with \";\" cannot be in openrts.ini: rename the mod.");
    }
    return "";
}

} // namespace

void ModsTab::read(const fs::path& root) {
    root_ = root;
    mods_ = mods::installed_mods(root);
    seen_ = look(root);
    next_look_ = std::chrono::steady_clock::now() + std::chrono::seconds(2);
}

bool ModsTab::draw(const fs::path& root, const float height) {
    if (root != root_) {
        result_ = core::ModListResult::done;
        read(root);
    } else if (const auto now = std::chrono::steady_clock::now(); now >= next_look_) {
        next_look_ = now + std::chrono::seconds(2);
        if (look(root) != seen_) read(root);
    }

    // One change a frame, made after the table is drawn.
    struct Change {
        std::string file;
        std::optional<bool> on;
        int by = 0;
    };
    std::optional<Change> change;
    if (ImGui::BeginChild("##mods", {0.0f, height}, viewer::menu::panel_flags)) {
        hint(tr("Changes take effect at the game's next start."));
        hint(tr("When two mods have the same file, the lower one's is used."));
        if (result_ != core::ModListResult::done) warning(reason(result_));
        if (mods_.empty()) {
            ImGui::TextWrapped("%s", tr("No mods yet: put a mod's folder or .zip in MODS_OPENRTS."));
        } else if (ImGui::BeginTable("##mods_table", 4, ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingFixedFit)) {
            const auto& style = ImGui::GetStyle();
            const char* up = tr("Up");
            const char* down = tr("Down");
            const float button = (std::max)(ImGui::CalcTextSize(up).x, ImGui::CalcTextSize(down).x) + style.FramePadding.x * 2.0f;
            const float place = ImGui::CalcTextSize("000").x;
            ImGui::TableSetupColumn(tr("On"));
            ImGui::TableSetupColumn(tr("Mod"), ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn(tr("Version"));
            ImGui::TableSetupColumn(tr("Order"), ImGuiTableColumnFlags_WidthFixed, place + (button + style.ItemSpacing.x) * 2.0f);
            ImGui::TableHeadersRow();
            const auto on = static_cast<std::size_t>(std::count_if(mods_.begin(), mods_.end(), [](const auto& m) { return m.on; }));
            for (std::size_t i = 0; i < mods_.size(); ++i) {
                const auto& mod = mods_[i];
                ImGui::PushID(mod.file.c_str());
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                bool ticked = mod.on;
                if (ImGui::Checkbox("##on", &ticked)) change = Change{.file = mod.file, .on = ticked};
                ImGui::TableNextColumn();
                ImGui::AlignTextToFramePadding();
                ImGui::TextWrapped("%s", (mod.name.empty() ? mod.file : mod.name).c_str());
                std::string about = mod.name.empty() || mod.name == mod.file ? std::string() : mod.file;
                if (mod.script) about += (about.empty() ? "" : " · ") + std::string(tr("scripts"));
                if (!about.empty()) hint(about.c_str());
                if (!mod.there) warning(tr("not in MODS_OPENRTS"));
                if (!mod.problem.empty()) warning(mod.problem.c_str());
                ImGui::TableNextColumn();
                ImGui::AlignTextToFramePadding();
                ImGui::TextUnformatted(mod.version.empty() ? "—" : mod.version.c_str());
                ImGui::TableNextColumn();
                if (mod.on) {
                    ImGui::AlignTextToFramePadding();
                    ImGui::Text("%zu", i + 1);
                    ImGui::SameLine(place + style.ItemSpacing.x);
                    ImGui::BeginDisabled(i == 0);
                    if (ImGui::Button((std::string(up) + "###up").c_str(), {button, 0.0f})) change = Change{.file = mod.file, .by = -1};
                    ImGui::EndDisabled();
                    ImGui::SameLine();
                    ImGui::BeginDisabled(i + 1 >= on);
                    if (ImGui::Button((std::string(down) + "###down").c_str(), {button, 0.0f})) change = Change{.file = mod.file, .by = 1};
                    ImGui::EndDisabled();
                }
                ImGui::PopID();
            }
            ImGui::EndTable();
        }
#ifdef _WIN32
        ImGui::Spacing();
        if (ImGui::Button(tr("Open the MODS_OPENRTS folder"))) open_mods_folder(root);
#endif
    }
    ImGui::EndChild();
    if (!change) return false;
    result_ = change->on ? core::set_mod_listed(root, change->file, *change->on) : core::move_listed_mod(root, change->file, change->by);
    read(root);
    return result_ == core::ModListResult::done;
}

} // namespace openrts::game
