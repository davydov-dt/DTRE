// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The car editor (docs/car-editor.md): the data of the open project's cars
// (car_data.hpp) for every window that shows a car, the Inspector's body
// for the chosen ones (car_panel.hpp), and what the project says of them
// handed to the game, so the cars on the track and in the pictures are
// those of the project. The host asks it which windows are the car's.

#include "car_panel.hpp"
#include "car_view.hpp"

#include <openrts/editor/car_data.hpp>
#include <openrts/editor/host.hpp>
#include <openrts/project/project.hpp>

#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace openrts::editor {

struct CarEditorFrame {
    const core::Vfs* vfs = nullptr; // the game's files (null before a route)
    std::shared_ptr<const core::Vfs> held; // kept while a tool reads them between frames
    const Bridge* bridge = nullptr;
    const project::Project* project = nullptr;
    std::filesystem::path installation; // never written into
    UndoStack* undo = nullptr;
    bool loading = false; // the game's route is not in yet
    std::function<void()> open_project; // its dialog
    Tool tool = Tool::select; // and the gizmo's settings: the map's
    const Snapping* snap = nullptr;
    std::function<void(Tool)> choose_tool;
};

class CarEditor {
public:
    // Once a frame, before the windows and before the consist's: what they
    // show is of this frame's project, and the game was told of it.
    void update(CarEditorFrame frame);
    // The Inspector's window for these cars (the active one first);
    // `opened`: for the car the editor has open, its chosen part first.
    void draw_inspector(std::span<const StockItem> cars, bool opened = false);
    // Once a frame after the windows, drawn or not (with the dialog of
    // changes a project left behind did not take).
    void end_frame();

    // Every changed companion into the project, said over the picture; ""
    // done.
    std::string save();
    [[nodiscard]] bool unsaved() const { return data_.unsaved(); }
    // "Do not save": the project left now takes no changes. For the next
    // update alone (the project may have stayed after all).
    void let_go() noexcept { let_go_ = true; }

    // car_data and its fellows (CarPanel::add_tools), car_open and its
    // (CarView::add_tools; `opened`: a tool opens a car).
    void add_tools(mcp::Endpoint& endpoint, std::function<std::vector<StockItem>()> chosen, std::function<void(const StockItem&)> opened);
    [[nodiscard]] CarDataModel& data() noexcept { return data_; }
    [[nodiscard]] CarPanel& panel() noexcept { return panel_; }
    // The car open in the Studio, its parts in the Hierarchy.
    [[nodiscard]] CarView& view() noexcept { return view_; }

private:
    void tell_game();
    [[nodiscard]] std::string route_of_project() const;

    CarEditorFrame frame_;
    CarDataModel data_;
    CarPanel panel_;
    CarView view_;
    // What the game was told last, and of which revision.
    std::map<std::string, std::string> told_;
    std::string told_route_;
    std::uint64_t told_revision_ = ~std::uint64_t{0};
    bool told_loading_ = true;
    std::optional<StockItem> lamp_of_; // the car whose lamp the World was told of
    // Why the project left did not take its cars' changes ("" it did): it
    // stays the data's till they are saved or dropped.
    std::string not_saved_;
    bool let_go_ = false;
};

} // namespace openrts::editor
