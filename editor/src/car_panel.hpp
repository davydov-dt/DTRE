// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The Inspector's body for cars (docs/car-editor.md): what their files say
// (car_data.hpp), under four headings: look, physics, systems, control. The
// few main ones at once, the rest under "More", a search over all of them;
// a number in its unit; a value the project changes marked, with what the
// file has and the way back beside it; several cars at once, a value they
// differ in shown "—". What does not hold together (car_checks.hpp) is said
// over them, a click goes to the field. A choice is taken at once, a number
// or a text once it is let go, one step of the undo each.

#include <openrts/editor/car_checks.hpp>
#include <openrts/editor/car_data.hpp>
#include <openrts/mcp/endpoint.hpp>
#include <openrts/ui/look.hpp>

#include <imgui.h>

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace openrts::editor {

// A file's path in the room there is, broken after its folders.
void wrapped_path(const std::string& path);

struct CarPanelFrame {
    const core::Vfs* vfs = nullptr;
    CarDataModel* data = nullptr;
    std::function<void()> open_project; // the button beside "open a project" (null: none)
    std::function<std::string()> save;  // "" done
};

class CarPanel {
public:
    // Once a frame before the windows: what it works with.
    void update(CarPanelFrame frame);
    // The body, in an open window; `cars` the chosen ones, the active first.
    void draw(std::span<const StockItem> cars);
    // Only the data whose paths begin with one of `fields` (a part's of the
    // car editor's tree), no heading; false: there are none. `under`: a
    // line below the first field's value (a model's whole path).
    bool draw_part(std::span<const StockItem> cars, std::span<const std::string> fields, const std::string& under = {});
    // Whether a field of the car can be changed here: draw_part has its row.
    [[nodiscard]] bool can_change(const StockItem& car, std::string_view path);
    // Once a frame after the windows, drawn or not: the value under the
    // hand is taken once it is let go.
    void end_frame();
    // A field opened, scrolled to and lit for a moment.
    void show_field(std::string path);

    // car_data, car_data_set, car_data_reset, car_data_save; `chosen`: the
    // cars a tool is about when it names none.
    void add_tools(mcp::Endpoint& endpoint, std::function<std::vector<StockItem>()> chosen);

private:
    // A line of the panel: one field, or the same one of both ends of the
    // car while they are alike.
    struct Row {
        CarDataField field; // the first path's
        std::vector<std::string> paths;
        CarDataSide side{};
        bool essential = false, mixed = false, changed = false, shown_only = false;
        bool not_given = false; // a number its files do not say, zero as it is read
        core::json5::Value now;
        std::uint64_t all_bits = 0, any_bits = 0; // a set of bits: what every car has, what one has
        std::string label, folded, group;
        std::string in_file; // the files' value in words
    };
    struct Editing {
        ImGuiID id = 0;
        double number = 0.0;
        std::string text;
        bool changed = false;
        std::vector<core::json5::Value> was; // what the field had at every car
        std::vector<StockItem> cars;
        std::vector<std::string> paths;
        core::json5::Kind kind{};
        double scale = 1.0;
    };

    void read(std::span<const StockItem> cars);
    void heading();
    void issues();
    void side(CarDataSide side, const char* id, const char* title, ui::look::Icon icon);
    void rows_of(std::span<const Row* const> rows, bool grouped);
    void row(const Row& row);
    void value(const Row& row);
    void number(const Row& row);
    void text(const Row& row);
    void words(const Row& row, const std::vector<std::string>& words);
    void model(const Row& row);
    void curve(const char* id, const char* title, const CarCurve& curve);
    void take(const Row& row, const core::json5::Value& value);
    // The field being typed in: begun, taken as it stands ("" done), and
    // whether the cars still have what it was begun over (no undo since).
    void begin(Editing editing);
    [[nodiscard]] std::vector<core::json5::Value> values_under(const Editing& editing) const;
    [[nodiscard]] bool stands(const Editing& editing) const;
    std::string take(const Editing& editing);
    std::string take_typed();
    void done(const std::string& error, const std::string& path);

    CarPanelFrame frame_;
    std::vector<StockItem> cars_; // each file once
    std::size_t chosen_ = 0;      // how many cars were given
    std::vector<Row> rows_;
    std::string key_;             // what the rows were read for
    std::string locked_, error_;  // why nothing can be changed; why it is not read
    std::size_t changed_ = 0;     // fields the project changes
    std::vector<CarIssue> issues_;
    std::optional<CarCurve> braking_, traction_;
    bool dll_ = false; // its DLL works the traction out
    bool ends_apart_ = false, ends_differ_ = false;
    bool part_drawn_ = false;
    std::string under_, under_path_; // draw_part's line and the field it is below
    std::vector<std::string> part_; // draw_part's: a coupler's own data are not both couplers'
    char search_[96]{};
    std::string wanted_; // show_field
    double lit_ = 0.0;   // until then its row is lit
    std::string lit_path_;
    Editing editing_;
    std::string failed_, failed_path_; // why the last change was not taken, and of which field
    // The models of a car's folder (the last asked for).
    std::string shapes_folder_;
    std::uint64_t shapes_generation_ = ~std::uint64_t{0};
    std::vector<std::string> shapes_;
    char model_search_[96]{};
};

} // namespace openrts::editor
