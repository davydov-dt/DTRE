// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "car_editor.hpp"

#include <openrts/core/core.hpp>
#include <openrts/ui/game_view.hpp>
#include <openrts/ui/layout.hpp>
#include <openrts/ui/look.hpp>
#include <openrts/ui/text.hpp>

#include <imgui.h>

#include <cstdio>
#include <utility>

namespace openrts::editor {

using ui::tr;
using ui::trf;
namespace look = ui::look;

void CarEditor::update(CarEditorFrame frame) {
    frame_ = std::move(frame);
    data_.set_undo(frame_.undo);
    data_.set_installation(frame_.installation);
    data_.set_vfs(frame_.vfs);
    if (frame_.bridge && frame_.bridge->train_settings) data_.set_train_settings(frame_.bridge->train_settings());
    const auto root = frame_.project ? frame_.project->root : std::filesystem::path();
    const bool let_go = std::exchange(let_go_, false);
    if (root == data_.project()) {
        not_saved_.clear();
    } else {
        // The project closed or changed: the person was asked, and what was
        // not to be saved goes with it. Else (nobody asked) what was changed
        // goes into the one it was changed in. Not written there (its file
        // held, the disk full): it stays, with the project it is of, till it
        // is or the person drops it.
        if (let_go) {
            data_.set_project(root);
        } else if (data_.unsaved() && not_saved_.empty()) {
            not_saved_ = data_.save();
            if (!not_saved_.empty()) std::fprintf(stderr, "%s\n", not_saved_.c_str());
        }
        if (!data_.unsaved()) not_saved_.clear();
        if (not_saved_.empty()) data_.set_project(root);
    }
    panel_.update({.vfs = frame_.vfs, .data = &data_, .open_project = frame_.open_project, .save = [this] { return save(); }});
    tell_game();
    view_.update({.vfs = frame_.vfs, .held = frame_.held, .bridge = frame_.bridge, .data = &data_, .panel = &panel_, .route = route_of_project(), .tool = frame_.tool, .snap = frame_.snap, .choose_tool = frame_.choose_tool});
    // The lamp in hand burns in the World; the one before goes back to its rules.
    if (const auto& open = view_.item() ? view_.item() : lamp_of_; open && frame_.bridge && frame_.bridge->car_lamp)
        frame_.bridge->car_lamp(open->folder, open->name, open->engine, view_.chosen_lamp());
    lamp_of_ = view_.item();
}

// The open project's route once it is built, as the game's files have it.
std::string CarEditor::route_of_project() const {
    return frame_.project ? "ROUTES/" + frame_.project->id : std::string();
}

// The game's cars are read with the project's data from now on: told when
// they changed, and once more when its route is in (it was not there to hear).
void CarEditor::tell_game() {
    const bool arrived = told_loading_ && !frame_.loading;
    told_loading_ = frame_.loading;
    if (!frame_.bridge || !frame_.bridge->car_companions || (told_revision_ == data_.revision() && !arrived)) return;
    told_revision_ = data_.revision();
    auto now = data_.companions();
    auto route = route_of_project();
    if (now == told_ && route == told_route_ && !arrived) return;
    told_ = std::move(now);
    told_route_ = std::move(route);
    frame_.bridge->car_companions(told_, told_route_);
}

void CarEditor::draw_inspector(const std::span<const StockItem> cars, const bool opened) {
    ui::dockable_next_window();
    const std::string title = std::string(tr("Inspector")) + "###inspector_properties";
    if (ImGui::Begin(title.c_str())) {
        if (opened) view_.draw_part();
        panel_.draw(cars);
        if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_S) && unsaved()) (void)save();
    }
    ImGui::End();
}

void CarEditor::end_frame() {
    panel_.end_frame();
    view_.end_frame();
    if (not_saved_.empty()) return;
    const std::string title = std::string(tr("The cars' data are not saved")) + "###cars_not_saved";
    if (!ImGui::IsPopupOpen(title.c_str())) ImGui::OpenPopup(title.c_str());
    if (!look::begin_dialog(title.c_str(), 560.0f)) return;
    ui::wrapped_text(trf("They were changed in the project %s. See that no other program holds the file and the disk has room, then try again.", core::path_text(data_.project().filename()).c_str()).c_str());
    look::note(look::Icon::error, not_saved_.c_str(), look::Tone::bad);
    switch (look::dialog_buttons(tr("Try again"), nullptr, true, true, tr("Drop the changes"))) {
    case look::DialogChoice::ok: not_saved_ = save(); break;
    case look::DialogChoice::other:
        data_.set_project(frame_.project ? frame_.project->root : std::filesystem::path());
        not_saved_.clear();
        break;
    default: break;
    }
    if (not_saved_.empty()) ImGui::CloseCurrentPopup();
    look::end_dialog();
}

std::string CarEditor::save() {
    if (!data_.unsaved()) return {};
    auto error = data_.save();
    if (error.empty()) look::toast(look::Icon::check, tr("The cars' data are saved in the project"), look::Tone::good);
    else look::toast(look::Icon::error, error, look::Tone::bad);
    return error;
}

void CarEditor::add_tools(mcp::Endpoint& endpoint, std::function<std::vector<StockItem>()> chosen, std::function<void(const StockItem&)> opened) {
    panel_.add_tools(endpoint, std::move(chosen));
    view_.add_tools(endpoint, std::move(opened));
}

} // namespace openrts::editor
