// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The consist editor's window and MCP tools (docs/consist-editor.md, stages
// 1 and 2): the cars one can take as the catalogue's cards
// (consist_catalog_view.hpp), the train from its side with its cars' own
// models and the Studio window (consist_views.hpp), its table, the totals
// and the problems; the consist's settings and those of the chosen cars
// (consist_settings.cpp); opening, a new one, another inserted, saving;
// "Show on the track" (the game puts the consist down beside the Edit
// camera: Bridge::show_consist), its cars chosen by a click there and cars
// dropped onto it; "Try it" (Play with it, play_start.hpp). consist.hpp
// holds what is worked out; the host (host.cpp) runs it.

#include "consist_catalog_view.hpp"
#include "consist_views.hpp"
#include "play_start.hpp"

#include <openrts/editor/consist.hpp>
#include <openrts/editor/host.hpp>
#include <openrts/mcp/endpoint.hpp>

#include <imgui.h>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace openrts::project {
struct Project;
}

namespace openrts::editor {

// A car dragged from the consist window's catalogue or the Assets window:
// its path TRAINS/TRAINSET/<folder>/<name>.eng or .wag.
inline constexpr const char* stock_payload = "OPENRTS_STOCK";
// The last item dragged as one, when `path` is a car's (else nothing).
void stock_drag_source(const std::string& path);

struct ConsistFrame {
    const core::Vfs* vfs = nullptr; // the game's files (null before a route)
    std::shared_ptr<const core::Vfs> held; // kept while a tool reads them between frames
    const Bridge* bridge = nullptr;
    const project::Project* project = nullptr;
    std::filesystem::path installation; // never written into
    std::filesystem::path user_data;    // the preview's file goes under it
    UndoStack* undo = nullptr;
    CarDataModel* cars = nullptr; // the project's data of cars (car_data.hpp)
    std::function<void(const StockItem&)> open_car; // into the car editor (null: none)
    bool studio_taken = false; // the Studio window shows the car editor's car
    bool loading = false;      // the route comes in: nothing to try on yet
    bool session = false;      // Play runs
    std::function<void()> stop; // ends it
};

class ConsistWindow {
public:
    void update(const ConsistFrame& frame);
    void draw_window();
    // The Edit picture (the button over it the last item): a click on a car
    // of the consist on the track chooses it, a car dragged from a list is
    // put before or behind the one under the cursor.
    void draw_in_picture(ImVec2 pos, ImVec2 size, bool hovered, bool select_tool);
    // Its Studio was asked for since the last call: the window is the consist's again.
    [[nodiscard]] bool studio_open() const noexcept { return views_.studio_open(); }
    [[nodiscard]] bool take_studio_asked() noexcept { return views_.take_studio_asked(); }
    // The click this frame was the consist's.
    [[nodiscard]] bool has_mouse() const noexcept { return has_mouse_; }
    // A .con of the game's files opened (the Assets window's double click);
    // unsaved changes asked about first.
    void open_from_game(const std::string& path);
    // The same of a file on the disk (the project's own).
    void open_from_disk(const std::filesystem::path& file);
    void open_window() noexcept { window_open_ = true; }
    [[nodiscard]] bool window_open() const noexcept { return window_open_; }
    void add_tools(mcp::Endpoint& endpoint);

    [[nodiscard]] ConsistModel& model() noexcept { return model_; }
    // The chosen cars' files, the active one's first (the Inspector's).
    [[nodiscard]] std::vector<StockItem> chosen_files() const;
    // Where "Save as" offers to write: the project's Trains/CONSISTS, else
    // the user's Documents/openRTS/Consists.
    [[nodiscard]] std::filesystem::path default_folder() const;
    // The consist as it is now put on the track (or taken off); "" done.
    std::string show_on_track(bool show);
    [[nodiscard]] bool on_track() const noexcept { return on_track_; }
    // Play asked for with the consist as it is now, saved or not; "" asked:
    // the host takes it (take_try).
    std::string try_it();
    [[nodiscard]] std::optional<PlayTry> take_try() { return std::exchange(try_, std::nullopt); }
    // A consist by PlayTry::opened opened and tried; false: said why not.
    bool try_again(const std::string& opened);
    // Off the track while Play runs, back in its place after it.
    void leave_for_play();
    // Changes not saved (a new consist with no cars yet has none).
    // Into its own file; one with none yet: "Save as" is opened, false.
    bool save();
    // The autosave's (ConsistModel::restore), its window open.
    std::string restore(std::string_view bytes, const std::filesystem::path& file, std::string from) {
        window_open_ = true;
        return model_.restore(bytes, file, std::move(from));
    }
    [[nodiscard]] bool unsaved() const { return model_.unsaved() && !(model_.from().empty() && model_.cars().empty()); }
    // The state for MCP, a JSON object.
    [[nodiscard]] std::string state_json();

private:
    enum class Ask : std::uint8_t { none, make_new, open_game, open_file };
    // Something of the editor's own dragged: a car of the lists or the Assets
    // window (its path) let go on a place of the consist.
    void take_stock_drop(std::size_t at);
    void choose_click(std::size_t index);
    // The settings (consist_settings.cpp).
    void settings_pane(float height);
    void consist_settings();
    void car_settings();
    void loads_settings();
    void load_fields(std::size_t load);
    void add_load_menu();
    void model_menu(const std::string& folder, const std::function<void(const std::string&)>& chosen);
    // `nothing`: shown in place of a value that says nothing (null: it says).
    void number_field(const char* id, double value, bool mixed, const char* format, const char* nothing, double speed, double low, double high,
                      std::function<std::string(double)> take);
    void text_value(const char* id, const std::string& value, const char* hint, std::function<std::string(const std::string&)> take);
    void finish_editing();
    void done(const std::string& error);
    [[nodiscard]] const std::vector<std::string>& shapes_of(const std::string& folder);
    void draw_open_window();
    void toolbar();
    void stock_pane(float height);
    void side_view(float height);
    void cars_table(float height);
    void totals_and_issues();
    void cars_menu();
    [[nodiscard]] std::string consists_list(float below, const char* button);
    void car_context_menu(std::size_t index);
    void dialogs();
    void shortcuts();
    void mark_on_track();
    [[nodiscard]] std::string cars_text() const;
    // The consist as it is now in the file the game reads it from; "" done.
    [[nodiscard]] std::filesystem::path preview_file() const { return frame_.user_data / "consist_preview" / "preview.con"; }
    [[nodiscard]] std::string write_preview() const;
    // The car of the consist on the track under a point of the Edit picture
    // (0..1): its place in the consist, how far along it from its end towards
    // the head (0..1); `through`: whatever stands before it.
    [[nodiscard]] std::optional<std::pair<std::size_t, float>> car_on_track(float x, float y, bool through) const;
    void ask(Ask what, std::string argument = {});
    void run_asked();
    void say(std::string text, bool error = false);
    std::string save_to(const std::filesystem::path& file);
    std::string edit_by(const core::json5::Value& args);
    [[nodiscard]] const ConsistCarInfo& stock_info(const StockItem& item);

    ConsistFrame frame_;
    ConsistModel model_;
    // The train's pictures: its side in this window, the Studio window.
    ConsistViews views_;
    // The cars to take: the search, the sections, the cards.
    ConsistCatalogView catalog_;
    bool window_open_ = false;
    // The cars and the consists there are (listed once per generation of
    // the game's files).
    std::vector<StockItem> stock_;
    std::vector<std::string> consists_;
    const core::Vfs* listed_vfs_ = nullptr;
    std::uint64_t listed_generation_ = ~std::uint64_t{0};
    std::map<std::string, ConsistCarInfo> stock_infos_;
    // The models of a car's folder (the last asked for).
    std::string shapes_folder_;
    std::uint64_t shapes_generation_ = ~std::uint64_t{0};
    std::vector<std::string> shapes_;
    char model_search_[96]{};
    // The number or the text under the hand: taken into the consist once it
    // is let go.
    struct Editing {
        ImGuiID id = 0;
        double number = 0.0;
        std::string text;
        bool changed = false;
        std::uint64_t revision{};
        std::function<std::string(double)> take_number;
        std::function<std::string(const std::string&)> take_text;
    };
    Editing editing_;
    // Dialogs.
    Ask asked_ = Ask::none;
    std::string asked_argument_;
    bool confirm_open_ = false, open_open_ = false, save_open_ = false, new_open_ = false;
    bool inserting_ = false; // the "Open" dialog puts the consist into this one
    bool after_save_ = false; // the "Save as" dialog on the way to what was asked for
    char open_search_[128]{}, open_path_[512]{}, save_path_[512]{}, new_name_[128]{}, name_[128]{};
    std::uint64_t name_revision_ = ~std::uint64_t{0};
    int consist_choice_ = -1;
    std::size_t table_choice_ = ~std::size_t{0}; // the row the table last scrolled to
    std::string message_;
    bool message_error_ = false;
    std::vector<int> consist_rows_; // the consists the search finds
    std::string consist_rows_key_;
    std::string table_held_; // what the table's columns were made as wide as
    float below_height_ = 0.0f; // the buttons and the totals under the table, as last drawn
    // Under the cards to take: the buttons as last drawn, the line about
    // the chosen car as it would be drawn.
    float stock_buttons_ = 0.0f, stock_words_ = 0.0f;
    // On the track.
    bool on_track_ = false;
    bool back_on_track_ = false; // taken off for Play
    std::optional<PlayTry> try_;
    bool has_mouse_ = false;
    std::uint64_t shown_revision_ = ~std::uint64_t{0}, shown_data_ = 0;
    std::string shown_cars_;
    std::vector<std::size_t> marked_; // the cars outlined there, the active one last
};

} // namespace openrts::editor
