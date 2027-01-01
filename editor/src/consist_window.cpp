// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "consist_window.hpp"

#include "field_ui.hpp"

#include <openrts/core/core.hpp>
#include <openrts/core/json5.hpp>
#include <openrts/editor/car_data.hpp>
#include <openrts/project/build.hpp>
#include <openrts/project/project.hpp>
#include <openrts/ui/game_view.hpp>
#include <openrts/ui/layout.hpp>
#include <openrts/ui/look.hpp>
#include <openrts/ui/text.hpp>

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cfloat>
#include <cstdio>
#include <cstring>
#include <set>
#include <span>
#include <utility>

namespace openrts::editor {

using ui::tr;
using ui::trf;
namespace json5 = core::json5;
namespace look = ui::look;

namespace {

constexpr const char* window_id = "###editor_consist";

// The editor's palette (include/openrts/ui/look.hpp).
const ImVec4 error_colour = look::colour::bad;
const ImVec4 warning_colour = look::colour::warn;
const ImVec4 engine_colour = look::colour::accent_text; // a locomotive's name

// A number at its column's right edge: a column's digits one under another.
void number_cell(const double value, const int decimals) {
    char text[32];
    std::snprintf(text, sizeof text, "%.*f", decimals, value);
    const float room = ImGui::GetContentRegionAvail().x, wide = ImGui::CalcTextSize(text).x;
    if (wide < room) ImGui::SetCursorPosX(ImGui::GetCursorPosX() + room - wide);
    ImGui::TextUnformatted(text);
}

// A button of a row of them: beside the last one when it fits in the row,
// else a row lower.
bool row_button(const look::Icon icon, const char* label, const bool first = false, const look::ButtonLook& how = {}) {
    if (!first) ui::same_line_if_fits(look::button_width(icon, label, how));
    return look::button(icon, label, how);
}

// A search field as wide as its place, what it searches said in it.
bool search_field(const char* id, const char* hint, char* buffer, const std::size_t size) {
    ImGui::SetNextItemWidth(-FLT_MIN);
    return look::search_field(id, hint, buffer, size);
}

// A caption on its own line, then the field as wide as its place.
bool text_field(const char* caption, const char* id, char* buffer, const std::size_t size, const ImGuiInputTextFlags flags = 0) {
    ui::wrapped_text(caption);
    ImGui::SetNextItemWidth(-FLT_MIN);
    return ImGui::InputText(id, buffer, size, flags);
}

void put(char* buffer, const std::size_t size, const std::string& text) {
    std::snprintf(buffer, size, "%s", text.c_str());
}

// A problem's few words for the table's column.
const char* short_issue(const ConsistIssueKind kind) {
    switch (kind) {
    case ConsistIssueKind::empty: return tr("empty");
    case ConsistIssueKind::no_engine: return tr("no locomotive");
    case ConsistIssueKind::unnamed: return tr("names no file");
    case ConsistIssueKind::no_file: return tr("no file");
    case ConsistIssueKind::unreadable: return tr("file not read");
    case ConsistIssueKind::no_model: return tr("no model named");
    case ConsistIssueKind::model_missing: return tr("model missing");
    case ConsistIssueKind::couplers: return tr("another coupler behind");
    case ConsistIssueKind::load_model: return tr("load's model missing");
    case ConsistIssueKind::load_refused: return tr("load not for pickups");
    case ConsistIssueKind::data: return tr("its data");
    }
    return "";
}

const char* kind_name(const ConsistCarInfo& info, const bool engine) {
    if (engine || info.has_engine) return tr("locomotive");
    switch (info.kind) {
    case formats::WagonKind::passenger: return tr("passenger car");
    case formats::WagonKind::freight: return tr("freight car");
    case formats::WagonKind::tender: return tr("tender");
    default: return tr("car");
    }
}

// A car's settings of the .con in a few words for the table ("" none).
std::string settings_text(const formats::ConsistEntry& entry) {
    std::string text;
    const auto add = [&](const std::string& part) { text += (text.empty() ? "" : ", ") + part; };
    if (entry.cold) add(tr("cold"));
    if (entry.handbrake) add(trf("handbrake %.0f %%", static_cast<double>(*entry.handbrake)));
    if (entry.place_drag) add(entry.place_drag == 1 ? tr("chock ahead") : entry.place_drag == 2 ? tr("chock behind") : tr("chocks at both ends"));
    if (entry.shoes[1] != formats::BrakeShoe::unknown) add(tr("shoes"));
    return text;
}

std::string file_name_of(const std::string& path) {
    const auto slash = path.find_last_of('/');
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

} // namespace

void ConsistWindow::update(const ConsistFrame& frame) {
    frame_ = frame;
    model_.set_undo(frame.undo);
    model_.set_vfs(frame.vfs);
    model_.set_installation(frame.installation);
    model_.set_car_data(frame.cars);
    // Play is over (or did not start): the consist where it stood.
    if (back_on_track_ && !frame.session && !frame.loading) {
        back_on_track_ = false;
        const auto error = show_on_track(true);
        if (!error.empty()) say(trf("Not shown on the track: %s", error.c_str()), true);
        else if (message_.empty()) say(tr("The consist stands on the track beside the Edit camera."));
    }
    if (!frame.vfs) return;
    if (!window_open_ && listed_vfs_ == nullptr) return; // listed when first wanted (the window, a tool)
    const auto generation = frame.vfs->generation();
    if (listed_vfs_ == frame.vfs && listed_generation_ == generation) return;
    listed_vfs_ = frame.vfs;
    listed_generation_ = generation;
    stock_ = list_stock(*frame.vfs);
    consists_ = list_consists(*frame.vfs);
    stock_infos_.clear();
    shapes_generation_ = ~std::uint64_t{0};
    consist_choice_ = -1;
}

namespace {

// A consist's name as its file's: none of the characters a file's may not have.
[[nodiscard]] std::filesystem::path file_name(std::string name) {
    for (auto& c : name)
        if (static_cast<unsigned char>(c) < 0x20 || std::string_view("/\\:*?\"<>|").find(c) != std::string_view::npos) c = '_';
    if (name.empty()) name = "consist";
    return core::utf8_path(name + ".con");
}

} // namespace

std::filesystem::path ConsistWindow::default_folder() const {
    if (frame_.project) return frame_.project->root / "Trains" / "CONSISTS";
    return project::default_projects_folder().parent_path() / "Consists";
}

void ConsistWindow::say(std::string text, const bool error) {
    message_ = std::move(text);
    message_error_ = error;
}

const ConsistCarInfo& ConsistWindow::stock_info(const StockItem& item) {
    // (One the project changes: by what it says now.)
    const bool own = frame_.vfs && frame_.cars && frame_.cars->keeps(item);
    const auto key = item.folder + "/" + item.name + (item.engine ? ".eng" : ".wag") + (own ? "|" + std::to_string(frame_.cars->revision()) : "");
    auto it = stock_infos_.find(key);
    if (it == stock_infos_.end() && own) it = stock_infos_.emplace(key, car_info(*frame_.vfs, item.folder, frame_.cars->car(item))).first;
    if (it == stock_infos_.end())
        it = stock_infos_.emplace(key, frame_.vfs ? car_info(*frame_.vfs, item.folder, item.name, item.engine) : ConsistCarInfo{}).first;
    return it->second;
}

std::string ConsistWindow::save_to(const std::filesystem::path& file) {
    auto target = file;
    if (core::fold_case(core::path_text(target.extension())) != ".con") target += ".con";
    const auto error = model_.save(target);
    say(error, !error.empty()); // where it is saved is beside the name
    return error;
}

bool ConsistWindow::save() {
    if (model_.own_file()) return save_to(model_.file()).empty();
    save_open_ = window_open_ = true;
    return false;
}

// The cars' blocks one after another: what the train on the track is made
// of (the consist's own values change nothing seen there).
std::string ConsistWindow::cars_text() const {
    std::string text;
    for (std::size_t i = 0; i < model_.cars().size(); ++i) text += model_.document().car_text(i);
    // And what the project says of them.
    if (frame_.cars) {
        const auto companions = frame_.cars->companions();
        std::set<std::string> told;
        for (const auto& car : model_.cars()) {
            const auto path = formats::wagon_override_path(car.folder, car.name, car.engine).key();
            for (const auto& [file, bytes] : companions)
                if (core::fold_case(file) == path && told.insert(path).second) text += "|" + bytes;
        }
    }
    return text;
}

std::string ConsistWindow::show_on_track(const bool show) {
    if (!frame_.bridge || !frame_.bridge->show_consist) return tr("the game cannot show a consist here");
    if (!show) {
        const bool was = on_track_;
        on_track_ = false;
        return was ? frame_.bridge->show_consist({}) : std::string();
    }
    if (frame_.session) return tr("the game runs: stop it first");
    if (!model_.open() || model_.cars().empty()) {
        if (on_track_) (void)frame_.bridge->show_consist({});
        on_track_ = false;
        return tr("the consist is empty: nothing to show");
    }
    shown_revision_ = model_.revision();
    shown_data_ = frame_.cars ? frame_.cars->revision() : 0;
    shown_cars_ = cars_text();
    if (const auto error = write_preview(); !error.empty()) {
        on_track_ = false;
        return error;
    }
    const auto error = frame_.bridge->show_consist(preview_file());
    on_track_ = error.empty();
    return error;
}

std::string ConsistWindow::write_preview() const {
    const auto file = preview_file();
    std::error_code made;
    std::filesystem::create_directories(file.parent_path(), made);
    return project::write_file_atomically(file, model_.document().bytes()) ? std::string() : trf("%s cannot be written", core::path_text(file).c_str());
}

std::string ConsistWindow::try_it() {
    if (!model_.open() || model_.cars().empty()) return tr("the consist is empty: nothing to try");
    if (frame_.loading) return tr("the route is not loaded yet");
    // A car the game cannot make: it would play with no train.
    for (const auto& issue : model_.issues())
        if (issue.kind == ConsistIssueKind::unnamed || issue.kind == ConsistIssueKind::no_file || issue.kind == ConsistIssueKind::unreadable)
            return consist_issue_text(issue);
    if (const auto error = write_preview(); !error.empty()) return error;
    PlayTry wanted{.consist = preview_file()};
    if (on_track_ && frame_.bridge && frame_.bridge->consist_place) wanted.stands = frame_.bridge->consist_place();
    if (!model_.unsaved()) wanted.opened = model_.own_file() ? core::path_text(model_.file()) : model_.from();
    try_ = std::move(wanted);
    return {};
}

bool ConsistWindow::try_again(const std::string& opened) {
    window_open_ = true;
    auto error = core::fold_case(opened).starts_with("trains/") ? model_.open_game(opened) : model_.open_file(core::utf8_path(opened));
    if (error.empty()) error = try_it();
    if (!error.empty()) say(error, true);
    return error.empty();
}

void ConsistWindow::leave_for_play() {
    if (!on_track_ || !frame_.bridge) return;
    on_track_ = false;
    if (!message_error_) message_.clear(); // (where it stood)
    if (frame_.bridge->hide_consist) {
        frame_.bridge->hide_consist();
        back_on_track_ = true;
    } else if (frame_.bridge->show_consist) {
        (void)frame_.bridge->show_consist({});
    }
}

void ConsistWindow::open_from_game(const std::string& path) {
    window_open_ = true;
    ask(Ask::open_game, path);
}

void ConsistWindow::open_from_disk(const std::filesystem::path& file) {
    window_open_ = true;
    ask(Ask::open_file, core::path_text(file));
}

std::vector<StockItem> ConsistWindow::chosen_files() const {
    std::vector<StockItem> out;
    if (!model_.open() || model_.cars().empty()) return out;
    const auto add = [&](const std::size_t i) {
        const auto& car = model_.cars()[i];
        if (!car.name.empty()) out.push_back({.folder = car.folder, .name = car.name, .engine = car.engine});
    };
    add(model_.chosen());
    for (const auto i : model_.selection())
        if (i != model_.chosen()) add(i);
    return out;
}

void ConsistWindow::done(const std::string& error) {
    if (!error.empty()) say(error, true);
    else if (message_error_) say({});
}

void ConsistWindow::choose_click(const std::size_t index) {
    const auto& io = ImGui::GetIO();
    model_.choose(index, io.KeyShift ? ConsistChoose::range : io.KeyCtrl ? ConsistChoose::toggle : ConsistChoose::replace);
}

void stock_drag_source(const std::string& path) {
    const auto item = stock_item_of(path);
    if (!item || !ImGui::BeginDragDropSource()) return;
    ImGui::SetDragDropPayload(stock_payload, path.data(), path.size());
    ImGui::TextUnformatted(trf("Into the consist: %s", item->name.c_str()).c_str());
    ImGui::EndDragDropSource();
}

// The last item a place of the consist: a car let go on it goes to `at`.
void ConsistWindow::take_stock_drop(const std::size_t at) {
    if (!ImGui::BeginDragDropTarget()) return;
    if (const auto* payload = ImGui::AcceptDragDropPayload(stock_payload)) {
        const std::string path(static_cast<const char*>(payload->Data), static_cast<std::size_t>(payload->DataSize));
        if (const auto item = stock_item_of(path)) done(model_.add(at, *item));
        else say(trf("Not a car of TRAINS/TRAINSET: %s", path.c_str()), true);
    }
    ImGui::EndDragDropTarget();
}

void ConsistWindow::ask(const Ask what, std::string argument) {
    asked_ = what;
    asked_argument_ = std::move(argument);
    if (model_.unsaved()) confirm_open_ = true;
    else run_asked();
}

void ConsistWindow::run_asked() {
    std::string error;
    switch (asked_) {
    case Ask::make_new: error = model_.make_new(asked_argument_); break;
    case Ask::open_game: error = model_.open_game(asked_argument_); break;
    case Ask::open_file: error = model_.open_file(core::utf8_path(asked_argument_)); break;
    case Ask::none: break;
    }
    if (!error.empty()) say(error, true);
    else if (asked_ == Ask::make_new) say(tr("A new consist: add cars from the list on the left."));
    else if (asked_ != Ask::none) say(trf("Opened: %s", model_.from().c_str()));
    asked_ = Ask::none;
    asked_argument_.clear();
}

void ConsistWindow::toolbar() {
    if (row_button(look::Icon::file_plus, tr("New consist"), true)) {
        put(new_name_, sizeof new_name_, "");
        new_open_ = true;
    }
    if (row_button(look::Icon::folder, tr("Open a consist..."))) {
        inserting_ = false;
        open_open_ = true;
    }
    ImGui::BeginDisabled(!model_.open());
    if (row_button(look::Icon::save, tr("Save the consist"))) (void)save();
    if (row_button(look::Icon::download, tr("Save as..."))) save_open_ = true;
    ImGui::EndDisabled();
    const bool can_show = frame_.bridge && frame_.bridge->show_consist && model_.open() && !model_.cars().empty() && !frame_.session;
    ImGui::BeginDisabled(!can_show && !on_track_);
    const char* label = on_track_ ? tr("Take off the track") : tr("Show on the track");
    // On the track: the button lit.
    if (row_button(look::Icon::eye, label, false, {.selected = on_track_})) {
        const auto error = show_on_track(!on_track_);
        if (!error.empty()) say(trf("Not shown on the track: %s", error.c_str()), true);
        else say(on_track_ ? tr("The consist stands on the track beside the Edit camera.") : tr("The consist is taken off the track."));
    }
    ImGui::EndDisabled();
    // Play with it, and out of Play again: one button.
    ImGui::BeginDisabled(frame_.session ? !frame_.stop : !can_show || frame_.loading);
    if (row_button(frame_.session ? look::Icon::stop : look::Icon::play, frame_.session ? tr("Stop") : tr("Try it"))) {
        if (frame_.session) frame_.stop();
        else if (const auto error = try_it(); !error.empty()) say(error, true);
    }
    ImGui::EndDisabled();
}

void ConsistWindow::stock_pane(const float height) {
    // The pane does not scroll by itself: the catalogue is laid to its
    // height, and the window gives it no less than it needs.
    ImGui::BeginChild("##stock", {0.0f, height}, ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    look::section(tr("Cars to take"));
    // The catalogue (consist_catalog_view.hpp): the search, the sections,
    // the cards; under them the buttons, always in view, and over the
    // buttons, where the pane has the room, a line about the chosen car.
    // Both as tall as they were last drawn (the line: as it would be).
    const auto picked = catalog_.pane({.vfs = frame_.vfs, .held = frame_.held, .stock = &stock_, .listed = listed_generation_, .bridge = frame_.bridge, .user_data = frame_.user_data},
                                      {.buttons = stock_buttons_ > 0.0f ? stock_buttons_ : ImGui::GetFrameHeightWithSpacing(),
                                       .words = stock_words_ > 0.0f ? stock_words_ : ImGui::GetTextLineHeightWithSpacing()});
    std::optional<StockItem> add_now = picked.add;
    const StockItem* chosen = picked.chosen ? &*picked.chosen : nullptr;
    std::string text;
    if (chosen) {
        const auto& info = stock_info(*chosen);
        text = chosen->name + " (" + chosen->folder + "): ";
        if (!info.file_there) text += tr("its file is not there");
        else if (!info.error.empty()) text += trf("not read: %s", info.error.c_str());
        else text += trf("%s, %.2f m, %.1f t, %d axles", kind_name(info, chosen->engine), static_cast<double>(info.length), static_cast<double>(info.mass) / 1000.0, info.axles);
    } else {
        text = tr("Double click: to the end. Drag: to a place in the consist.");
    }
    stock_words_ = ImGui::CalcTextSize(text.c_str(), nullptr, false, ImGui::GetContentRegionAvail().x).y + ImGui::GetStyle().ItemSpacing.y;
    if (picked.words) {
        if (chosen) ui::wrapped_text(text.c_str());
        else ui::wrapped_hint(text.c_str());
    }
    const float over_buttons = ImGui::GetCursorPosY();
    ImGui::BeginDisabled(!chosen || !model_.open());
    if (ui::wrapped_button(tr("Add to the end")) && chosen) add_now = *chosen;
    ui::same_line_for(tr("Put before the chosen car"));
    const bool before = ui::wrapped_button(tr("Put before the chosen car"));
    ImGui::EndDisabled();
    if (frame_.open_car) {
        ui::same_line_for(tr("Open the car"));
        ImGui::BeginDisabled(!chosen);
        if (ui::wrapped_button(tr("Open the car")) && chosen) frame_.open_car(*chosen);
        ImGui::EndDisabled();
    }
    stock_buttons_ = ImGui::GetCursorPosY() - over_buttons;
    if (before && chosen && model_.open()) {
        const auto error = model_.add(model_.chosen(), *chosen);
        if (!error.empty()) say(error, true);
        else catalog_.took(*chosen);
    } else if (add_now && model_.open()) {
        const auto error = model_.add(model_.cars().size(), *add_now);
        if (!error.empty()) say(error, true);
        else catalog_.took(*add_now);
    }
    ImGui::EndChild();
}

void ConsistWindow::side_view(const float height) {
    // The cars a problem names: marked in the picture.
    std::vector<std::size_t> wrong, doubtful;
    for (const auto& issue : model_.issues()) {
        if (issue.car == ConsistIssue::whole) continue;
        (issue.warning ? doubtful : wrong).push_back(issue.car);
    }
    // The train's picture (consist_views.hpp): its cars' own models. What
    // was done in it is taken once it is drawn.
    const auto did = views_.side(model_, frame_.bridge, height,
                                 model_.cars().empty() ? std::span<const std::size_t>{} : std::span<const std::size_t>{model_.selection()}, wrong, doubtful);
    if (did.clicked) model_.choose(*did.clicked, did.range ? ConsistChoose::range : did.toggle ? ConsistChoose::toggle : ConsistChoose::replace);
    if (did.moved) {
        const auto [from, joint] = *did.moved;
        if (model_.is_chosen(from) && model_.selection().size() > 1) {
            // The chosen cars as one to that joint, wherever they stood.
            done(model_.move_chosen_to_joint(joint));
        } else if (joint != from && joint != from + 1) {
            // Let go at a joint (the car it goes before): the place it takes.
            done(model_.move(from, joint > from ? joint - 1 : joint));
        }
    }
    // A car of the catalogue or the Assets window let go on the train: put
    // at that joint.
    if (did.dropped && model_.open()) {
        const auto error = model_.add(did.dropped->second, did.dropped->first);
        done(error);
        if (error.empty()) catalog_.took(did.dropped->first);
    }
    // The right button on a car: chosen unless it is, the menu.
    if (did.context) {
        if (!model_.is_chosen(*did.context)) model_.choose(*did.context);
        ImGui::OpenPopup("##train_car_menu");
    }
    if (ImGui::BeginPopup("##train_car_menu")) {
        cars_menu();
        ImGui::EndPopup();
    }
}

void ConsistWindow::cars_table(const float height) {
    const auto& cars = model_.cars();
    const auto& infos = model_.infos();
    const auto& issues = model_.issues();
    constexpr ImGuiTableFlags flags = ImGuiTableFlags_ScrollY | ImGuiTableFlags_ScrollX | ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV |
                                      ImGuiTableFlags_BordersOuter | ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingFixedFit;
    if (!ImGui::BeginTable("##consist_cars", 9, flags, {0.0f, height})) return;
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn(tr("No."));
    ImGui::TableSetupColumn(tr("Car"));
    ImGui::TableSetupColumn(tr("Folder"));
    ImGui::TableSetupColumn(tr("Length, m"));
    ImGui::TableSetupColumn(tr("Mass, t"));
    ImGui::TableSetupColumn(tr("Turned"));
    // Of what some car has.
    bool cargo = false, set_cars = false;
    for (std::size_t i = 0; i < cars.size(); ++i) {
        const auto& settings = model_.document().settings(i);
        cargo = cargo || !settings.freight.empty();
        set_cars = set_cars || !settings_text(settings).empty();
    }
    ImGui::TableSetupColumn(tr("Cargo"), cargo ? ImGuiTableColumnFlags_None : ImGuiTableColumnFlags_Disabled);
    ImGui::TableSetupColumn(tr("Settings"), set_cars ? ImGuiTableColumnFlags_None : ImGuiTableColumnFlags_Disabled);
    ImGui::TableSetupColumn(tr("Problem"));
    if (const auto held = model_.from() + (cars.empty() ? "|" : "|cars") + (cargo ? "|cargo" : "") + (set_cars ? "|set" : ""); held != table_held_) {
        ImGui::TableSetColumnWidthAutoAll(ImGui::GetCurrentTable());
        table_held_ = held;
    }
    ImGui::TableHeadersRow();
    const auto shown = model_.revision();
    for (std::size_t i = 0; i < cars.size() && model_.revision() == shown; ++i) {
        const auto& car = cars[i];
        const ConsistCarInfo* info = i < infos.size() ? &infos[i] : nullptr;
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::PushID(static_cast<int>(i));
        const bool row_clicked =
            ImGui::Selectable(std::to_string(i + 1).c_str(), model_.is_chosen(i), ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap | ImGuiSelectableFlags_AllowDoubleClick);
        if (row_clicked) choose_click(i);
        if (row_clicked && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && frame_.open_car && !car.name.empty())
            frame_.open_car({.folder = car.folder, .name = car.name, .engine = car.engine});
        if (i == model_.chosen() && table_choice_ != i) {
            // In a table two cars tall the chosen one is its first, whole:
            // not half a car over it and half under.
            if (const float row = ImGui::GetTextLineHeight() + 2.0f * ImGui::GetStyle().CellPadding.y; height < 4.0f * row) ImGui::SetScrollY(static_cast<float>(i) * row);
            else ImGui::SetScrollHereY(0.5f);
            table_choice_ = i;
        }
        take_stock_drop(i);
        car_context_menu(i);
        ImGui::PopID();
        if (model_.revision() != shown) break; // the consist changed here: the rows with the next frame
        ImGui::TableNextColumn();
        if (car.engine) ImGui::PushStyleColor(ImGuiCol_Text, engine_colour);
        ImGui::TextUnformatted(car.name.empty() ? tr("(no file named)") : car.name.c_str());
        if (car.engine) ImGui::PopStyleColor();
        ImGui::TableNextColumn();
        ImGui::TextUnformatted(car.folder.c_str());
        ImGui::TableNextColumn();
        if (info && info->read()) number_cell(static_cast<double>(info->length), 2);
        else ImGui::TextDisabled("—");
        ImGui::TableNextColumn();
        if (info && info->read()) number_cell(static_cast<double>(info->mass) / 1000.0, 1);
        else ImGui::TextDisabled("—");
        ImGui::TableNextColumn();
        if (car.flipped) ImGui::TextUnformatted(tr("yes"));
        else ImGui::TextDisabled("—");
        ImGui::TableNextColumn();
        const auto& settings = model_.document().settings(i);
        if (settings.freight.empty()) {
            ImGui::TextDisabled("—");
        } else {
            std::string text = load_text(model_.cargo(), settings.freight.front());
            if (settings.freight.size() > 1) text += trf(" and %zu more", settings.freight.size() - 1);
            ImGui::TextUnformatted(text.c_str());
        }
        ImGui::TableNextColumn();
        const auto set = settings_text(settings);
        if (set.empty()) ImGui::TextDisabled("—");
        else ImGui::TextUnformatted(set.c_str());
        ImGui::TableNextColumn();
        const ConsistIssue* issue = nullptr;
        for (const auto& candidate : issues)
            if (candidate.car == i && (!issue || (issue->warning && !candidate.warning))) issue = &candidate;
        if (issue) ImGui::TextColored(issue->warning ? warning_colour : error_colour, "%s", short_issue(issue->kind));
    }
    ImGui::EndTable();
}

// What is seldom wanted of the chosen cars, with its keys: under "..." and
// by the right button on a car.
void ConsistWindow::cars_menu() {
    const auto count = model_.cars().size(), chosen = model_.selection().size();
    std::optional<std::string> error;
    if (frame_.open_car && count > 0 && !model_.cars()[model_.chosen()].name.empty()) {
        if (ImGui::MenuItem(tr("Open the car"))) frame_.open_car(chosen_files().front());
        ImGui::Separator();
    }
    if (ImGui::MenuItem(tr("Copy"), "Ctrl+C", false, count > 0)) error = model_.copy_chosen();
    if (ImGui::MenuItem(tr("Cut"), "Ctrl+X", false, count > 0)) error = model_.cut_chosen();
    if (ImGui::MenuItem(tr("Paste behind the chosen"), "Ctrl+V", false, model_.copied() > 0)) error = model_.paste(count == 0 ? 0 : model_.selection().back() + 1);
    if (ImGui::MenuItem(tr("Choose all"), "Ctrl+A", false, count > 1)) model_.choose_all();
    ImGui::Separator();
    if (ImGui::MenuItem(tr("Turn the group round as one"), nullptr, false, chosen > 1)) error = model_.turn_chosen_round();
    if (ImGui::MenuItem(tr("Insert a consist..."))) inserting_ = open_open_ = true;
    if (error) done(*error);
}

// The right button on the last item, car `index`: chosen unless it is, the
// menu.
void ConsistWindow::car_context_menu(const std::size_t index) {
    if (ImGui::IsItemHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Right) && !model_.is_chosen(index)) model_.choose(index);
    if (!ImGui::BeginPopupContextItem("##car_menu")) return;
    cars_menu();
    ImGui::EndPopup();
}

void ConsistWindow::totals_and_issues() {
    const auto count = model_.cars().size();
    const auto chosen = model_.selection().size();
    const float top = ImGui::GetCursorPosY();
    std::optional<std::string> error;
    const auto button = [&](const char* label, const bool first = false, const look::ButtonLook& how = {}) {
        return row_button(look::Icon::none, label, first, how);
    };
    ImGui::BeginDisabled(count == 0);
    if (button(tr("Towards the head"), true)) error = model_.shift_chosen(false);
    if (button(tr("Towards the tail"))) error = model_.shift_chosen(true);
    if (button(tr("Turn round"))) error = model_.flip_chosen();
    if (button(tr("Duplicate"))) error = model_.duplicate_chosen();
    if (button(chosen > 1 ? tr("Remove the cars") : tr("Remove the car"))) error = model_.remove_chosen();
    ImGui::EndDisabled();
    if (button(tr("More to do..."), false, {.menu = true})) ImGui::OpenPopup("##consist_more");
    if (ImGui::BeginPopup("##consist_more")) {
        cars_menu();
        ImGui::EndPopup();
    }
    if (error) done(*error);

    const auto totals = model_.totals();
    auto text = trf("Cars: %zu, of them locomotives: %zu. Length: %.1f m. Mass: %.1f t. Axles: %d.", totals.cars, totals.engines, totals.length,
                    totals.mass / 1000.0, totals.axles);
    if (totals.load > 0.0) text += " " + trf("Loads: %.1f t.", totals.load / 1000.0);
    if (totals.unread > 0 && frame_.vfs) text += " " + trf("Not counted (files not read): %zu.", totals.unread);
    ui::wrapped_text(text.c_str());
    below_height_ = ImGui::GetCursorPosY() - top;

    const auto& issues = model_.issues();
    if (count == 0) return; // the empty place for the cars says it
    if (issues.empty()) {
        look::note(look::Icon::check, tr("No problems found."), look::Tone::good);
        return;
    }
    ui::wrapped_text(trf("Problems: %zu (a click chooses the car)", issues.size()).c_str());
    ImGui::BeginChild("##issues", {0.0f, 0.0f}, ImGuiChildFlags_Borders);
    for (std::size_t i = 0; i < issues.size(); ++i) {
        const auto& issue = issues[i];
        ImGui::PushStyleColor(ImGuiCol_Text, issue.warning ? warning_colour : error_colour);
        ui::wrapped_text(consist_issue_text(issue).c_str());
        ImGui::PopStyleColor();
        if (ImGui::IsItemClicked() && issue.car != ConsistIssue::whole) model_.choose(issue.car);
    }
    ImGui::EndChild();
}

void ConsistWindow::shortcuts() {
    if (!ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) || ImGui::GetIO().WantTextInput) return;
    if (frame_.undo) {
        if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_Z)) frame_.undo->undo();
        if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_Y) || ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_Z)) frame_.undo->redo();
    }
    // With the cars' data the project has.
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_S)) {
        if (frame_.cars && frame_.cars->unsaved()) done(frame_.cars->save());
        if (model_.open()) (void)save();
    }
    if (!model_.open()) return;
    const auto count = model_.cars().size();
    std::optional<std::string> error;
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_V) && model_.copied() > 0) error = model_.paste(count == 0 ? 0 : model_.selection().back() + 1);
    if (count > 0 && !error) {
        const auto chosen = model_.chosen();
        if (ImGui::Shortcut(ImGuiKey_Delete)) error = model_.remove_chosen();
        else if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_D)) error = model_.duplicate_chosen();
        else if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_C)) error = model_.copy_chosen();
        else if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_X)) error = model_.cut_chosen();
        else if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_A)) model_.choose_all();
        else if (ImGui::Shortcut(ImGuiMod_Alt | ImGuiKey_LeftArrow)) error = model_.shift_chosen(false);
        else if (ImGui::Shortcut(ImGuiMod_Alt | ImGuiKey_RightArrow)) error = model_.shift_chosen(true);
        else if (ImGui::Shortcut(ImGuiKey_F)) error = model_.flip_chosen();
        const auto pressed = [](const ImGuiKeyChord mod, const ImGuiKey a, const ImGuiKey b) {
            return ImGui::Shortcut(mod | a, ImGuiInputFlags_Repeat) || ImGui::Shortcut(mod | b, ImGuiInputFlags_Repeat);
        };
        if (pressed(0, ImGuiKey_LeftArrow, ImGuiKey_UpArrow) && chosen > 0) model_.choose(chosen - 1);
        else if (pressed(0, ImGuiKey_RightArrow, ImGuiKey_DownArrow) && chosen + 1 < count) model_.choose(chosen + 1);
        else if (pressed(ImGuiMod_Shift, ImGuiKey_LeftArrow, ImGuiKey_UpArrow) && chosen > 0) model_.choose(chosen - 1, ConsistChoose::range);
        else if (pressed(ImGuiMod_Shift, ImGuiKey_RightArrow, ImGuiKey_DownArrow) && chosen + 1 < count) model_.choose(chosen + 1, ConsistChoose::range);
    }
    if (error) done(*error);
}

// The game's consists with a search, `below` left under them; the one
// double-clicked or taken with the button.
std::string ConsistWindow::consists_list(const float below, const char* button) {
    std::string taken;
    search_field("##open_search", tr("Search among the game's consists"), open_search_, sizeof open_search_);
    if (const auto key = std::to_string(listed_generation_) + "|" + open_search_; key != consist_rows_key_) {
        consist_rows_key_ = key;
        consist_rows_.clear();
        const auto folded = core::fold_case(open_search_);
        for (int i = 0; i < static_cast<int>(consists_.size()); ++i)
            if (folded.empty() || core::fold_case(consists_[static_cast<std::size_t>(i)]).find(folded) != std::string::npos) consist_rows_.push_back(i);
    }
    ui::wrapped_hint(trf("Found: %zu of %zu", consist_rows_.size(), consists_.size()).c_str());
    const float height = ImGui::GetContentRegionAvail().y - ImGui::GetFrameHeightWithSpacing() - below;
    if (ImGui::BeginChild("##consist_list", {0.0f, (std::max)(height, ImGui::GetFontSize() * 6.0f)}, ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar)) {
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(consist_rows_.size()));
        while (clipper.Step()) {
            for (int r = clipper.DisplayStart; r < clipper.DisplayEnd; ++r) {
                const int i = consist_rows_[static_cast<std::size_t>(r)];
                const auto& path = consists_[static_cast<std::size_t>(i)];
                const auto slash = path.find_last_of('/');
                const std::string label = file_name_of(path) + "   (" + (slash == std::string::npos ? std::string() : path.substr(0, slash)) + ")";
                ImGui::PushID(i);
                if (ImGui::Selectable(label.c_str(), i == consist_choice_, ImGuiSelectableFlags_AllowDoubleClick | ImGuiSelectableFlags_NoAutoClosePopups)) {
                    consist_choice_ = i;
                    if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) taken = path;
                }
                ImGui::PopID();
            }
        }
    }
    ImGui::EndChild();
    const bool any = consist_choice_ >= 0 && static_cast<std::size_t>(consist_choice_) < consists_.size();
    ImGui::BeginDisabled(!any);
    if (look::button(look::Icon::none, button, {.primary = true}) && any) taken = consists_[static_cast<std::size_t>(consist_choice_)];
    ImGui::EndDisabled();
    return taken;
}

void ConsistWindow::dialogs() {
    const auto* viewport = ImGui::GetMainViewport();
    const auto centre = viewport->GetCenter();
    const float em = ImGui::GetFontSize();
    using Choice = look::DialogChoice;

    if (new_open_) {
        ImGui::OpenPopup("###consist_new");
        new_open_ = false;
    }
    if (look::begin_dialog((std::string(tr("New consist")) + "###consist_new").c_str(), 448.0f)) {
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        const bool enter = text_field(tr("The consist's name"), "##new_name", new_name_, sizeof new_name_, ImGuiInputTextFlags_EnterReturnsTrue);
        const auto choice = look::dialog_buttons(tr("Create"), tr("Cancel"), new_name_[0] != '\0');
        const bool create = choice == Choice::ok || (enter && new_name_[0] != '\0');
        const bool cancel = choice == Choice::cancel;
        if (create || cancel) ImGui::CloseCurrentPopup();
        look::end_dialog();
        if (create) ask(Ask::make_new, new_name_);
    }

    if (open_open_) {
        ImGui::OpenPopup("###consist_open");
        open_open_ = false;
    }
    ImGui::SetNextWindowPos(centre, ImGuiCond_Appearing, {0.5f, 0.5f});
    // No larger than the window it is in.
    ImGui::SetNextWindowSize({(std::min)(em * 44.0f, viewport->WorkSize.x - em * 2.0f), (std::min)(em * 34.0f, viewport->WorkSize.y - em * 2.0f)}, ImGuiCond_Appearing);
    if (ImGui::BeginPopupModal((std::string(inserting_ ? tr("Insert a consist") : tr("Open a consist")) + "###consist_open").c_str(), nullptr, ImGuiWindowFlags_NoSavedSettings)) {
        std::string open_file, open_game;
        if (inserting_) ui::wrapped_text(tr("Its cars go behind the chosen one."));
        open_game = consists_list(ImGui::GetFrameHeightWithSpacing() * 3.0f + ImGui::GetTextLineHeightWithSpacing() * 1.5f,
                                  inserting_ ? tr("Insert the chosen consist") : tr("Open the chosen consist"));
        ui::wrapped_text(tr("Or a .con file on the disk (its full path)"));
        const bool enter = file_field(frame_.bridge, "##open_path", open_path_, sizeof open_path_, tr("Consists"), "*.con", ImGuiInputTextFlags_EnterReturnsTrue);
        ImGui::BeginDisabled(open_path_[0] == '\0');
        if (look::button(look::Icon::none, inserting_ ? tr("Insert the file") : tr("Open the file")) || (enter && open_path_[0] != '\0')) open_file = open_path_;
        ImGui::EndDisabled();
        const bool cancel = row_button(look::Icon::none, tr("Cancel")) || ImGui::IsKeyPressed(ImGuiKey_Escape, false);
        if (cancel || !open_game.empty() || !open_file.empty()) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        const auto behind = model_.selection().empty() ? model_.cars().size() : model_.selection().back() + 1;
        if (inserting_ && !open_game.empty()) done(model_.insert_game(behind, open_game));
        else if (inserting_ && !open_file.empty()) done(model_.insert_file(behind, core::utf8_path(open_file)));
        else if (!open_game.empty()) ask(Ask::open_game, open_game);
        else if (!open_file.empty()) ask(Ask::open_file, open_file);
    }

    if (save_open_) {
        // Its own file's place, else the default folder with its name.
        const auto file = model_.own_file() ? model_.file() : default_folder() / file_name(model_.document().name());
        put(save_path_, sizeof save_path_, core::path_text(file));
        message_.clear();
        ImGui::OpenPopup("###consist_save");
        save_open_ = false;
    }
    if (look::begin_dialog((std::string(tr("Save the consist as")) + "###consist_save").c_str(), 704.0f)) {
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        const bool enter = text_field(tr("The file (its full path)"), "##save_path", save_path_, sizeof save_path_, ImGuiInputTextFlags_EnterReturnsTrue);
        ui::wrapped_hint(tr("Never inside the game's folder: its files are only read."));
        if (message_error_ && !message_.empty()) look::note(look::Icon::error, message_.c_str(), look::Tone::bad);
        const auto choice = look::dialog_buttons(tr("Save the consist"), tr("Cancel"), save_path_[0] != '\0');
        const bool save = choice == Choice::ok || (enter && save_path_[0] != '\0');
        const bool cancel = choice == Choice::cancel;
        const bool saved = save && save_to(core::utf8_path(save_path_)).empty();
        if (cancel || saved) ImGui::CloseCurrentPopup();
        look::end_dialog();
        // Saved on the way to another consist: on to it.
        if ((cancel || saved) && std::exchange(after_save_, false)) {
            if (saved) run_asked();
            else asked_ = Ask::none;
        }
    }

    if (confirm_open_) {
        ImGui::OpenPopup("###consist_confirm");
        confirm_open_ = false;
    }
    if (look::begin_dialog((std::string(tr("Unsaved changes")) + "###consist_confirm").c_str(), 640.0f)) {
        ui::wrapped_text(tr("The consist has changes that are not saved. Save them first?"));
        const auto choice = look::dialog_buttons(tr("Save and go on"), tr("Back to the consist"), true, true, tr("Go on without saving"));
        const bool save = choice == Choice::ok, go = choice == Choice::other, cancel = choice == Choice::cancel;
        if (save || go || cancel) ImGui::CloseCurrentPopup();
        look::end_dialog();
        if (save && !model_.own_file()) save_open_ = after_save_ = true; // where to first
        else if (save && !save_to(model_.file()).empty()) asked_ = Ask::none;
        else if (save || go) run_asked();
        else if (cancel) asked_ = Ask::none;
    }
}

void ConsistWindow::draw_window() {
    if (!window_open_) {
        finish_editing();
        if (on_track_ || std::exchange(back_on_track_, false)) {
            on_track_ = true; // (its place let go too)
            (void)show_on_track(false);
        }
        mark_on_track();
        views_.end_frame(frame_.bridge, true);
        catalog_.end_frame();
        return;
    }
    draw_open_window();
    // The Studio window beside this one; the pictures let go once neither
    // is shown.
    if (window_open_ && model_.open() && !frame_.studio_taken) {
        const auto did = views_.studio_window(model_, frame_.bridge,
                                              model_.cars().empty() ? std::span<const std::size_t>{} : std::span<const std::size_t>{model_.selection()});
        if (did.clicked) model_.choose(*did.clicked, did.range ? ConsistChoose::range : did.toggle ? ConsistChoose::toggle : ConsistChoose::replace);
    }
    views_.end_frame(frame_.bridge, !window_open_ || !model_.open());
    catalog_.end_frame();
    finish_editing();
    // The train on the track follows the consist, its window's tab in front
    // or not (a car dropped from the Assets window beside it).
    if (on_track_ && (shown_revision_ != model_.revision() || shown_data_ != (frame_.cars ? frame_.cars->revision() : 0))) {
        shown_revision_ = model_.revision();
        shown_data_ = frame_.cars ? frame_.cars->revision() : 0;
        if (cars_text() != shown_cars_) {
            const auto error = show_on_track(true);
            if (!error.empty()) say(trf("Not shown on the track: %s", error.c_str()), true);
            else if (message_error_) say({});
        }
    }
    mark_on_track();
}

void ConsistWindow::draw_open_window() {
    ui::dockable_next_window();
    ImGui::SetNextWindowSize({1040.0f, 620.0f}, ImGuiCond_FirstUseEver);
    const std::string title = std::string(tr("Consist")) + (model_.unsaved() ? " *" : "") + window_id;
    if (!ImGui::Begin(title.c_str(), &window_open_)) {
        ImGui::End();
        return;
    }
    toolbar();
    if (!message_.empty()) {
        ui::same_line_for(message_.c_str());
        ImGui::PushStyleColor(ImGuiCol_Text, message_error_ ? error_colour : ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ui::wrapped_text(message_.c_str());
        ImGui::PopStyleColor();
    }
    if (!model_.open()) {
        // Nothing open: the game's consists to open one of.
        look::section(tr("The game's consists"));
        if (const auto game = consists_list(0.0f, tr("Open the chosen consist")); !game.empty()) ask(Ask::open_game, game);
    } else {
        // The name; where it is kept.
        if (name_revision_ != model_.revision() && !ImGui::IsAnyItemActive()) {
            put(name_, sizeof name_, model_.document().name());
            name_revision_ = model_.revision();
        }
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(tr("Name:"));
        ImGui::SameLine();
        ImGui::SetNextItemWidth((std::min)(ImGui::GetFontSize() * 22.0f, ImGui::GetContentRegionAvail().x));
        ImGui::InputText("##consist_name", name_, sizeof name_);
        if (ImGui::IsItemDeactivatedAfterEdit() && name_[0] != '\0') {
            const auto error = model_.rename(name_);
            if (!error.empty()) say(error, true);
        }
        std::string where = model_.unsaved() ? tr("Changed, not saved.") : tr("Saved.");
        where += " ";
        where += model_.from().empty() ? std::string(tr("A new consist, in no file yet.")) : trf("File: %s", model_.from().c_str());
        ui::same_line_for(where.c_str());
        ui::wrapped_hint(where.c_str());

        const float em = ImGui::GetFontSize();
        // The panes are as tall as the window shows: what stands at a pane's
        // foot is in view. No shorter than the catalogue needs for a whole
        // row of cards and its buttons: a window with less room scrolls as
        // a whole.
        const float height = (std::max)(ImGui::GetContentRegionAvail().y - ImGui::GetStyle().CellPadding.y * 2.0f - 1.0f, (std::max)(em * 13.0f, catalog_.least_height()));
        // The cars' cards two in a row where the window is wide enough for
        // them beside the rest.
        const float cards = ImGui::GetContentRegionAvail().x >= em * 88.0f ? ConsistCatalogView::width_for(2) : (std::max)(em * 16.0f, ConsistCatalogView::width_for(1));
        if (ImGui::BeginTable("##consist_panes3", 3, ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV, {0.0f, height})) {
            ImGui::TableSetupColumn("##stock", ImGuiTableColumnFlags_WidthFixed, cards);
            ImGui::TableSetupColumn("##consist", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("##settings", ImGuiTableColumnFlags_WidthFixed, em * 20.0f);
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            stock_pane(height);
            ImGui::TableNextColumn();
            ImGui::BeginChild("##consist", {0.0f, height});
            look::section(tr("The consist from the side: its head on the left"), look::Icon::train);
            side_view(ConsistViews::side_height(height));
            // Under the table: the buttons, the totals and as many lines as
            // there are problems, up to four.
            const auto problems = model_.cars().empty() ? std::size_t{0} : model_.issues().size();
            const float lines = problems == 0 ? 1.0f : 1.0f + static_cast<float>((std::min)(problems, std::size_t{4}));
            const float below = (below_height_ > 0.0f ? below_height_ : ImGui::GetFrameHeightWithSpacing() * 2.2f) +
                                ImGui::GetTextLineHeightWithSpacing() * lines + (problems == 0 ? 0.0f : ImGui::GetStyle().WindowPadding.y * 2.0f);
            // No lower than its heading and two cars: the buttons under it stay in view in a short pane.
            const float table_least = 3.0f * (ImGui::GetTextLineHeight() + 2.0f * ImGui::GetStyle().CellPadding.y) + 2.0f;
            cars_table((std::max)(ImGui::GetContentRegionAvail().y - below, table_least));
            totals_and_issues();
            ImGui::EndChild();
            ImGui::TableNextColumn();
            settings_pane(height);
            ImGui::EndTable();
        }
    }
    shortcuts();
    dialogs();
    ImGui::End();
}

namespace {

// The cars the game makes a train of: those naming a file, by their places.
std::vector<std::size_t> cars_made(const std::vector<formats::ConsistCar>& cars) {
    std::vector<std::size_t> made;
    for (std::size_t i = 0; i < cars.size(); ++i)
        if (!cars[i].name.empty()) made.push_back(i);
    return made;
}

} // namespace

// The chosen cars outlined on the track (the train's places: a car that
// names no file is none of it), told once when they change.
void ConsistWindow::mark_on_track() {
    if (!frame_.bridge || !frame_.bridge->mark_consist) return;
    std::vector<std::size_t> marks;
    if (on_track_) {
        const auto made = cars_made(model_.cars());
        std::optional<std::size_t> active;
        for (std::size_t place = 0; place < made.size(); ++place) {
            if (made[place] == model_.chosen()) active = place;
            else if (model_.is_chosen(made[place])) marks.push_back(place);
        }
        if (active) marks.push_back(*active);
    }
    if (marks == marked_) return;
    marked_ = marks;
    frame_.bridge->mark_consist(marked_);
}

std::optional<std::pair<std::size_t, float>> ConsistWindow::car_on_track(const float x, const float y, const bool through) const {
    if (!on_track_ || !frame_.bridge || !frame_.bridge->consist_car_at) return std::nullopt;
    const auto hit = frame_.bridge->consist_car_at(x, y, through);
    const auto made = cars_made(model_.cars());
    if (!hit || hit->first >= made.size()) return std::nullopt;
    return std::pair{made[hit->first], hit->second};
}

void ConsistWindow::draw_in_picture(const ImVec2 pos, const ImVec2 size, const bool hovered, const bool select_tool) {
    has_mouse_ = false;
    if (!on_track_ || !window_open_ || size.x <= 0.0f || size.y <= 0.0f) return;
    const auto& io = ImGui::GetIO();
    const float x = (io.MousePos.x - pos.x) / size.x, y = (io.MousePos.y - pos.y) / size.y;
    if (ImGui::BeginDragDropTarget()) {
        if (const auto* payload = ImGui::AcceptDragDropPayload(stock_payload, ImGuiDragDropFlags_AcceptBeforeDelivery | ImGuiDragDropFlags_AcceptNoDrawDefaultRect)) {
            has_mouse_ = true;
            const std::string path(static_cast<const char*>(payload->Data), static_cast<std::size_t>(payload->DataSize));
            const auto item = stock_item_of(path);
            const auto hit = item ? car_on_track(x, y, true) : std::nullopt;
            // Before the car under the cursor, over its rear half behind it.
            const bool behind = hit && hit->second > 0.5f;
            const auto text = !item ? tr("not a car") : !hit ? tr("Over a car of the consist: before or behind it")
                                                             : behind ? tr("Behind this car") : tr("Before this car");
            const auto said = hit ? trf("%s (No. %zu)", text, hit->first + 1) : std::string(text);
            auto* draw = ImGui::GetWindowDrawList();
            const auto extent = ImGui::CalcTextSize(said.c_str());
            const ImVec2 at{(std::min)(io.MousePos.x + 14.0f, pos.x + size.x - extent.x - 8.0f), io.MousePos.y - extent.y - 14.0f};
            draw->AddRectFilled({at.x - 6.0f, at.y - 3.0f}, {at.x + extent.x + 6.0f, at.y + extent.y + 3.0f}, IM_COL32(20, 24, 30, 220), 3.0f);
            draw->AddText(at, IM_COL32(240, 240, 240, 255), said.c_str());
            if (payload->IsDelivery() && item && hit) done(model_.add(hit->first + (behind ? 1 : 0), *item));
        }
        ImGui::EndDragDropTarget();
    }
    if (!hovered || !select_tool || io.KeyAlt || !ImGui::IsMouseClicked(ImGuiMouseButton_Left)) return;
    if (const auto hit = car_on_track(x, y, false)) {
        has_mouse_ = true;
        choose_click(hit->first);
    }
}

namespace {

constexpr const char* chocks_words[] = {"none", "head", "tail", "both"};

// A car's settings as MCP tells them: what the .con says, no more.
json5::Value settings_value(const formats::ConsistEntry& entry) {
    auto out = mcp::object_value();
    if (entry.cold) mcp::set_member(out, "cold", mcp::boolean_value(true));
    if (entry.handbrake) mcp::set_member(out, "handbrake", mcp::number_value(*entry.handbrake));
    if (entry.place_drag) mcp::set_member(out, "chocks", mcp::string_value(chocks_words[entry.place_drag & 3]));
    if (entry.shoes[0] != formats::BrakeShoe::unknown) mcp::set_member(out, "shoe_front", mcp::string_value(formats::brake_shoe_name(entry.shoes[0])));
    if (entry.shoes[1] != formats::BrakeShoe::unknown) mcp::set_member(out, "shoe_rear", mcp::string_value(formats::brake_shoe_name(entry.shoes[1])));
    return out;
}

json5::Value load_value(const formats::ConsistFreight& load) {
    auto out = mcp::object_value();
    if (load.remove) mcp::set_member(out, "remove", mcp::boolean_value(true));
    if (!load.cargo_type.empty()) mcp::set_member(out, "cargo", mcp::string_value(load.cargo_type));
    if (!load.cargo_object.empty()) mcp::set_member(out, "object", mcp::string_value(load.cargo_object));
    if (!load.service_object.empty()) mcp::set_member(out, "service_object", mcp::string_value(load.service_object));
    if (!load.shape.empty()) mcp::set_member(out, "model", mcp::string_value(load.shape));
    if (load.mass != 0.0f) mcp::set_member(out, "mass", mcp::number_value(load.mass));
    if (load.volume != 0.0f) mcp::set_member(out, "volume", mcp::number_value(load.volume));
    if (load.area != 0) mcp::set_member(out, "area", mcp::number_value(load.area));
    if (load.placed)
        mcp::set_member(out, "position", mcp::array_value({mcp::number_value(load.position[0]), mcp::number_value(load.position[1]), mcp::number_value(load.position[2])}));
    return out;
}

// What of a load `args` gives, put over `load`; "" done, else what is wrong.
std::string read_load(const json5::Value& args, formats::ConsistFreight& load) {
    const auto text = [&](const char* key, std::string& into) {
        if (const auto* value = args.find(key); value && value->is_string()) into = value->string;
    };
    const auto number = [&](const char* key, float& into) {
        if (const auto* value = args.find(key); value && value->is_number()) into = static_cast<float>(value->number);
    };
    text("cargo", load.cargo_type);
    text("object", load.cargo_object);
    text("service_object", load.service_object);
    if (const auto* model = args.find("model"); model && model->is_string()) load.shape = model->string, load.shape_location = 0;
    number("mass", load.mass);
    number("volume", load.volume);
    if (load.mass < 0.0f || load.volume < 0.0f) return "mass and volume: not below 0";
    if (const auto* area = args.find("area"); area && area->is_number()) load.area = static_cast<std::int32_t>(area->number);
    if (const auto* remove = args.find("remove"); remove && remove->is_boolean()) load.remove = remove->boolean;
    if (const auto* place = args.find("position"); place) {
        if (!place->is_array() || place->items.size() != 3) return "position: [x, y, z]";
        for (std::size_t i = 0; i < 3; ++i) {
            if (!place->items[i].is_number()) return "position: [x, y, z]";
            load.position[i] = static_cast<float>(place->items[i].number);
        }
        load.placed = true;
    }
    return {};
}

// The settings `args` gives; "" done, else what is wrong.
std::string read_change(const json5::Value& args, ConsistCarChange& change) {
    if (const auto* cold = args.find("cold"); cold && cold->is_boolean()) change.cold = cold->boolean;
    if (const auto* handbrake = args.find("handbrake")) {
        if (handbrake->is_null()) change.handbrake = std::optional<float>{};
        else if (handbrake->is_number()) change.handbrake = static_cast<float>(handbrake->number);
        else return "handbrake: per cent, or null";
    }
    if (const auto* chocks = args.find("chocks")) {
        const auto* found = std::find_if(std::begin(chocks_words), std::end(chocks_words), [&](const char* word) { return chocks->is_string() && chocks->string == word; });
        if (found == std::end(chocks_words)) return "chocks: none, head, tail or both";
        change.chocks = static_cast<std::uint8_t>(found - std::begin(chocks_words));
    }
    for (const bool front : {true, false}) {
        const auto* shoe = args.find(front ? "shoe_front" : "shoe_rear");
        if (!shoe) continue;
        const auto kind = shoe->is_string() ? formats::brake_shoe_from(shoe->string) : formats::BrakeShoe::unknown;
        if (kind == formats::BrakeShoe::unknown && !(shoe->is_string() && shoe->string == "own")) return "shoes: own, cast_iron, composite, disc or wood";
        (front ? change.shoe_front : change.shoe_rear) = kind;
    }
    if (!change.cold && !change.handbrake && !change.chocks && !change.shoe_front && !change.shoe_rear)
        return "settings: cold, handbrake, chocks, shoe_front, shoe_rear";
    return {};
}

} // namespace

std::string ConsistWindow::state_json() {
    auto state = mcp::object_value();
    mcp::set_member(state, "open", mcp::boolean_value(model_.open()));
    mcp::set_member(state, "window", mcp::boolean_value(window_open_));
    mcp::set_member(state, "on_track", mcp::boolean_value(on_track_));
    mcp::set_member(state, "save_folder", mcp::string_value(core::path_text(default_folder())));
    if (frame_.undo) {
        mcp::set_member(state, "undo_next", mcp::string_value(frame_.undo->undo_name()));
        mcp::set_member(state, "redo_next", mcp::string_value(frame_.undo->redo_name()));
    }
    if (!message_.empty()) mcp::set_member(state, "message", mcp::string_value(message_));
    if (!model_.open()) return json5::write(state, {.strict = true});
    mcp::set_member(state, "name", mcp::string_value(model_.document().name()));
    mcp::set_member(state, "from", mcp::string_value(model_.from()));
    mcp::set_member(state, "file", mcp::string_value(core::path_text(model_.file())));
    mcp::set_member(state, "unsaved", mcp::boolean_value(model_.unsaved()));
    mcp::set_member(state, "chosen", mcp::number_value(static_cast<double>(model_.chosen())));
    auto selection = mcp::array_value();
    for (const auto i : model_.selection()) selection.items.push_back(mcp::number_value(static_cast<double>(i)));
    mcp::set_member(state, "chosen_cars", std::move(selection));
    mcp::set_member(state, "copied", mcp::number_value(static_cast<double>(model_.copied())));
    mcp::set_member(state, "title", mcp::string_value(model_.document().title()));
    if (const auto limit = model_.document().max_velocity()) mcp::set_member(state, "max_velocity", mcp::number_value(*limit));
    if (const auto durability = model_.document().durability()) mcp::set_member(state, "durability", mcp::number_value(*durability));
    const auto& infos = model_.infos();
    auto cars = mcp::array_value();
    for (std::size_t i = 0; i < model_.cars().size(); ++i) {
        const auto& car = model_.cars()[i];
        auto item = mcp::object_value({{"index", mcp::number_value(static_cast<double>(i))},
                                       {"engine", mcp::boolean_value(car.engine)},
                                       {"car", mcp::string_value(car.name)},
                                       {"folder", mcp::string_value(car.folder)},
                                       {"flipped", mcp::boolean_value(car.flipped)},
                                       {"uid", mcp::number_value(car.uid)}});
        if (i < infos.size()) {
            mcp::set_member(item, "read", mcp::boolean_value(infos[i].read()));
            if (infos[i].read()) {
                mcp::set_member(item, "length", mcp::number_value(infos[i].length));
                mcp::set_member(item, "mass", mcp::number_value(infos[i].mass));
                mcp::set_member(item, "axles", mcp::number_value(infos[i].axles));
            }
        }
        const auto& entry = model_.document().settings(i);
        if (auto settings = settings_value(entry); !settings.members.empty()) mcp::set_member(item, "settings", std::move(settings));
        if (!entry.freight.empty() && i < infos.size()) {
            auto loads = mcp::array_value();
            for (const auto& freight : entry.freight) {
                auto one = load_value(freight);
                if (!freight.remove) {
                    const auto load = consist_load(model_.cargo(), car, infos[i], freight);
                    mcp::set_member(one, "worked", mcp::boolean_value(load.worked));
                    if (!load.why.empty()) mcp::set_member(one, "why_not", mcp::string_value(load.why));
                }
                loads.items.push_back(std::move(one));
            }
            mcp::set_member(item, "loads", std::move(loads));
            if (const auto limit = load_limit(model_.cargo(), car, infos[i]); limit > 0.0) mcp::set_member(item, "load_limit", mcp::number_value(limit));
        }
        cars.items.push_back(std::move(item));
    }
    mcp::set_member(state, "cars", std::move(cars));
    const auto totals = model_.totals();
    mcp::set_member(state, "totals",
                    mcp::object_value({{"cars", mcp::number_value(static_cast<double>(totals.cars))},
                                       {"engines", mcp::number_value(static_cast<double>(totals.engines))},
                                       {"unread", mcp::number_value(static_cast<double>(totals.unread))},
                                       {"length", mcp::number_value(totals.length)},
                                       {"mass", mcp::number_value(totals.mass)},
                                       {"load", mcp::number_value(totals.load)},
                                       {"axles", mcp::number_value(totals.axles)}}));
    auto issues = mcp::array_value();
    for (const auto& issue : model_.issues()) {
        auto item = mcp::object_value({{"warning", mcp::boolean_value(issue.warning)}, {"text", mcp::string_value(consist_issue_text(issue))}});
        if (issue.car != ConsistIssue::whole) mcp::set_member(item, "car", mcp::number_value(static_cast<double>(issue.car)));
        issues.items.push_back(std::move(item));
    }
    mcp::set_member(state, "issues", std::move(issues));
    return json5::write(state, {.strict = true});
}

namespace {

std::string text_of(const json5::Value& args, const char* key) {
    const auto* value = args.find(key);
    return value && value->is_string() ? value->string : std::string();
}

std::optional<std::size_t> index_of(const json5::Value* value) {
    if (!value || !value->is_number() || value->number < 0.0) return std::nullopt;
    return static_cast<std::size_t>(value->number);
}

bool flag_of(const json5::Value& args, const char* key) {
    const auto* value = args.find(key);
    return value && value->is_boolean() && value->boolean;
}

// A list of cars' indices; nothing for anything else.
std::optional<std::vector<std::size_t>> indices_of(const json5::Value* value) {
    if (!value || !value->is_array() || value->items.empty()) return std::nullopt;
    std::vector<std::size_t> out;
    for (const auto& item : value->items) {
        const auto index = index_of(&item);
        if (!index) return std::nullopt;
        out.push_back(*index);
    }
    return out;
}

} // namespace

// consist_edit's one change; "" done, else why not.
std::string ConsistWindow::edit_by(const json5::Value& args) {
    const auto of_consist = [&](const json5::Value& values) -> std::string {
        // Each value one step.
        const auto number = [&](const char* key) -> std::optional<std::optional<float>> {
            const auto* value = values.find(key);
            if (value && value->is_null()) return std::optional<float>{};
            if (value && value->is_number() && value->number >= 0.0) return std::optional<float>{static_cast<float>(value->number)};
            return std::nullopt;
        };
        const auto limit = number("max_velocity"), durability = number("durability");
        const auto* title = values.find("title");
        if (!limit && !durability && !(title && title->is_string())) return "consist: max_velocity, durability or title";
        std::string error;
        if (limit) error = model_.set_max_velocity(*limit);
        if (error.empty() && durability) error = model_.set_durability(*durability);
        if (error.empty() && title && title->is_string()) error = model_.set_title(title->string);
        return error;
    };
    if (const auto* add = args.find("add"); add && add->is_object()) {
        const StockItem item{.folder = text_of(*add, "folder"), .name = text_of(*add, "car"), .engine = flag_of(*add, "engine")};
        return model_.add(index_of(add->find("at")).value_or(model_.cars().size()), item, flag_of(*add, "flipped"));
    }
    if (const auto remove = index_of(args.find("remove"))) return model_.remove(*remove);
    if (const auto* move = args.find("move"); move && move->is_object()) {
        const auto from = index_of(move->find("from")), to = index_of(move->find("to"));
        return from && to ? model_.move(*from, *to) : std::string("move: {from, to}");
    }
    if (const auto flip = index_of(args.find("flip"))) return model_.flip(*flip);
    if (const auto copy = index_of(args.find("copy"))) return model_.duplicate(*copy);
    if (const auto name = text_of(args, "name"); !name.empty()) return model_.rename(name);
    if (const auto* consist = args.find("consist"); consist && consist->is_object()) return of_consist(*consist);
    if (const auto* insert = args.find("insert"); insert && insert->is_object()) {
        const auto at = index_of(insert->find("at")).value_or(model_.cars().size());
        if (const auto game = text_of(*insert, "game"); !game.empty()) return model_.insert_game(at, game);
        if (const auto path = text_of(*insert, "path"); !path.empty()) return model_.insert_file(at, core::utf8_path(path));
        return "insert: {game or path, at}";
    }
    if (const auto* choose = args.find("choose")) {
        if (const auto one = index_of(choose)) return model_.choose(*one), std::string();
        if (auto several = indices_of(choose)) {
            const auto active = several->back();
            return model_.choose_cars(std::move(*several), active), std::string();
        }
        if (const auto *x = choose->find("x"), *y = choose->find("y"); x && y && x->is_number() && y->is_number()) {
            const auto hit = car_on_track(static_cast<float>(x->number), static_cast<float>(y->number), false);
            if (!hit) return "no car of the consist there";
            return model_.choose(hit->first), std::string();
        }
        return "choose: a car's index, a list of them, or {x, y} of the Edit picture";
    }
    if (const auto paste = index_of(args.find("paste"))) return model_.paste(*paste);
    // The rest is of several cars.
    auto cars = indices_of(args.find("cars"));
    if (args.find("cars") && !cars) return "cars: a list of indices";
    if (!cars) cars = model_.selection();
    if (const auto* settings = args.find("settings"); settings && settings->is_object()) {
        ConsistCarChange change;
        if (auto error = read_change(*settings, change); !error.empty()) return error;
        return model_.change(*cars, change);
    }
    if (const auto* load = args.find("load"); load && load->is_object()) {
        // A kind alone: each car full of it.
        if (load->members.size() == 1 && !text_of(*load, "cargo").empty()) return model_.add_full_load(*cars, text_of(*load, "cargo"));
        formats::ConsistFreight value;
        if (auto error = read_load(*load, value); !error.empty()) return error;
        return model_.add_load(*cars, value);
    }
    if (const auto* change = args.find("change_load"); change && change->is_object()) {
        const auto index = index_of(change->find("index"));
        if (!index) return "change_load: {index, ...}";
        formats::ConsistFreight checked;
        if (auto error = read_load(*change, checked); !error.empty()) return error;
        return model_.change_load(*cars, *index, [&](std::size_t, formats::ConsistFreight& value) { (void)read_load(*change, value); });
    }
    if (const auto* unload = args.find("unload")) {
        if (const auto index = index_of(unload)) return model_.remove_load(*cars, *index);
        if (unload->is_string() && unload->string == "all") return model_.set_loads(*cars, {});
        return "unload: a load's index or \"all\"";
    }
    if (const auto group = text_of(args, "group"); !group.empty()) {
        if (std::any_of(cars->begin(), cars->end(), [&](const std::size_t i) { return i >= model_.cars().size(); })) return tr("no such car in the consist");
        model_.choose_cars(*cars, args.find("cars") ? cars->back() : model_.chosen());
        if (group == "remove") return model_.remove_chosen();
        if (group == "flip") return model_.flip_chosen();
        if (group == "turn_round") return model_.turn_chosen_round();
        if (group == "duplicate") return model_.duplicate_chosen();
        if (group == "towards_head") return model_.shift_chosen(false);
        if (group == "towards_tail") return model_.shift_chosen(true);
        if (group == "copy") return model_.copy_chosen();
        if (group == "cut") return model_.cut_chosen();
        return "group: remove, flip, turn_round, duplicate, towards_head, towards_tail, copy or cut";
    }
    return "give add, remove, move, flip, copy, name, consist, insert, choose, settings, load, change_load, unload, group or paste";
}

void ConsistWindow::add_tools(mcp::Endpoint& endpoint) {
    using mcp::object_schema;
    using mcp::typed_schema;
    views_.add_tools(endpoint, model_);
    catalog_.add_tools(endpoint);
    // The lists the tools need, made when first asked for.
    const auto listed = [this] {
        if (!frame_.vfs || (listed_vfs_ == frame_.vfs && listed_generation_ == frame_.vfs->generation())) return;
        const bool was = window_open_;
        window_open_ = true;
        update(frame_);
        window_open_ = was;
    };

    endpoint.add_tool({
        .name = "consist_state",
        .title = "The consist editor's state",
        .description = "The consist open in the consist editor (docs/consist-editor.md): its name, where it came from, its file, whether it has "
                       "unsaved changes, its cars front to back (index from 0, car = the file's name, folder, engine, flipped, uid, and from "
                       "the car's files: length m, mass kg, axles), the totals, the problems in plain words, the undo's next step, whether "
                       "it stands on the track. save_folder: where consists are saved by default. chosen_cars: the cars chosen together, "
                       "chosen the active one of them; title: the name for other programs; max_velocity m/s, durability; a car's settings "
                       "and loads (kg, m³) when the .con gives any (consist_edit's words for them; worked: the pickups work the load, else "
                       "why_not); load_limit: the most it carries, kg; the totals' mass is with the loads.",
        .input_schema = object_schema({}),
        .changes = false,
        .call = [this](const json5::Value&, const mcp::Reply& reply) { reply(mcp::text_result(state_json())); },
    });
    endpoint.add_tool({
        .name = "consist_open",
        .title = "Open or start a consist",
        .description = "Opens a consist in the consist editor and shows its window. One of: new (a name: an empty consist), game (a name as "
                       "the game takes it, or a virtual path such as TRAINS/CONSISTS/x.con), path (a .con file on the disk). Unsaved "
                       "changes of the consist open before are dropped. The game's files are only read. Or dialog (new, open or save): "
                       "the window's own dialog put before the user, who chooses there.",
        .input_schema = object_schema({{"new", typed_schema("string", "A new consist's name.")},
                                       {"game", typed_schema("string", "A consist of the game's files.")},
                                       {"path", typed_schema("string", "A .con file on the disk.")},
                                       {"dialog", typed_schema("string", "new, open or save: the window's dialog for the user.")}}),
        .changes = true,
        .call =
            [this](const json5::Value& args, const mcp::Reply& reply) {
                std::string error;
                if (const auto name = text_of(args, "new"); !name.empty()) error = model_.make_new(name);
                else if (const auto game = text_of(args, "game"); !game.empty()) error = model_.open_game(game);
                else if (const auto path = text_of(args, "path"); !path.empty()) error = model_.open_file(core::utf8_path(path));
                else if (const auto dialog = text_of(args, "dialog"); !dialog.empty()) {
                    if (dialog == "new") new_open_ = true;
                    else if (dialog == "open") open_open_ = true, inserting_ = false;
                    else if (dialog == "save" && model_.open()) save_open_ = true;
                    else return reply(mcp::text_result("dialog: new, open, or save with a consist open", true));
                    window_open_ = true;
                    return reply(mcp::text_result("the dialog is before the user"));
                } else return reply(mcp::text_result("give new, game, path or dialog", true));
                if (!error.empty()) return reply(mcp::text_result(error, true));
                window_open_ = true;
                reply(mcp::text_result(state_json()));
            },
    });
    endpoint.add_tool({
        .name = "consist_edit",
        .title = "Edit the consist",
        .description = "One change of the open consist, one step of the editor's undo (Edit > Undo). One of: add {car, folder, engine "
                       "(true: an .eng), at (index it gets; left out: the end), flipped}; remove (index); move {from, to}; flip (index); "
                       "copy (index: the car once more behind it); name (the consist's new name); consist {max_velocity (m/s; 0 no "
                       "limit, null: said nothing), durability (0..1, null), title (the name for other programs)}, each a step of its own; insert {game (a "
                       "consist of the game's files) or path, at}: its cars; choose (an index, or a list: the last one the active one; or {x, y}, 0..1 "
                       "of the Edit picture: the car on the track seen there). "
                       "Of several cars at once, those of cars (a list of indices; left out: the chosen ones): settings {cold "
                       "(locomotives), handbrake (per cent, null), chocks (none, head, tail, both), shoe_front, shoe_rear (own, "
                       "cast_iron, composite, disc, wood)}; load {cargo (a kind: coal, sand ...), object (a piece of cargo), model (a "
                       ".s of the car's folder), mass (kg), volume (m³), area, position [x, y, z], remove (true: the car's own load "
                       "taken off)}: put on each, a kind alone fills the car; change_load {index, and what to change of the above}; "
                       "unload (a load's index, or \"all\"); group (remove, flip, turn_round: the group as one, duplicate, "
                       "towards_head, towards_tail, copy, cut); paste (index: what was copied goes before that car). Indices from 0, "
                       "the head first. Answers the new state.",
        .input_schema = object_schema({{"add", typed_schema("object", "{car, folder, engine, at, flipped}")},
                                       {"remove", typed_schema("number", "The car's index.")},
                                       {"move", typed_schema("object", "{from, to}")},
                                       {"flip", typed_schema("number", "The car's index.")},
                                       {"copy", typed_schema("number", "The car's index.")},
                                       {"name", typed_schema("string", "The consist's new name.")},
                                       {"consist", typed_schema("object", "{max_velocity, durability, title}")},
                                       {"insert", typed_schema("object", "{game or path, at}")},
                                       {"choose", mcp::object_value({{"description", mcp::string_value("A car's index, a list of them, or {x, y} of the Edit picture.")}})},
                                       {"cars", typed_schema("array", "The cars settings, load, change_load, unload and group change.")},
                                       {"settings", typed_schema("object", "{cold, handbrake, chocks, shoe_front, shoe_rear}")},
                                       {"load", typed_schema("object", "{cargo, object, model, mass, volume, area, position, remove}")},
                                       {"change_load", typed_schema("object", "{index, and what to change of a load}")},
                                       {"unload", mcp::object_value({{"description", mcp::string_value("A load's index on its car, or \"all\".")}})},
                                       {"group", typed_schema("string", "remove, flip, turn_round, duplicate, towards_head, towards_tail, copy or cut.")},
                                       {"paste", typed_schema("number", "The index the first of them gets.")}}),
        .changes = true,
        .call = [this](const json5::Value& args, const mcp::Reply& reply) {
            if (!model_.open()) return reply(mcp::text_result("no consist is open (consist_open)", true));
            const auto error = edit_by(args);
            reply(error.empty() ? mcp::text_result(state_json()) : mcp::text_result(error, true));
        },
    });
    endpoint.add_tool({
        .name = "consist_cars",
        .title = "Cars to take",
        .description = "The cars of the game's files (TRAINS/TRAINSET/<folder>/<car>.eng or .wag) whose name or folder has every word of "
                       "search; engines / wagons false leaves those out; limit (50 by default, 500 at most). details: true reads each "
                       "one's length, mass and axles too. Also consists: true lists the game's consists matching search instead.",
        .input_schema = object_schema({{"search", typed_schema("string", "Words of the name or the folder.")},
                                       {"engines", typed_schema("boolean", "Locomotives too (true by default).")},
                                       {"wagons", typed_schema("boolean", "Wagons too (true by default).")},
                                       {"limit", typed_schema("number", "How many at most.")},
                                       {"details", typed_schema("boolean", "Length, mass, axles of each.")},
                                       {"consists", typed_schema("boolean", "List consists, not cars.")}}),
        .changes = false,
        .call =
            [this, listed](const json5::Value& args, const mcp::Reply& reply) {
                if (!frame_.vfs) return reply(mcp::text_result("the game's files are not read yet", true));
                listed();
                const auto flag = [&](const char* key, const bool fallback) {
                    const auto* value = args.find(key);
                    return value && value->is_boolean() ? value->boolean : fallback;
                };
                const auto* limit_value = args.find("limit");
                const auto limit = static_cast<std::size_t>(std::clamp(limit_value && limit_value->is_number() ? limit_value->number : 50.0, 1.0, 500.0));
                const auto search = text_of(args, "search");
                auto out = mcp::object_value();
                auto list = mcp::array_value();
                if (flag("consists", false)) {
                    const auto folded = core::fold_case(search);
                    std::size_t matching = 0;
                    for (const auto& path : consists_) {
                        if (!folded.empty() && core::fold_case(path).find(folded) == std::string::npos) continue;
                        if (++matching <= limit) list.items.push_back(mcp::string_value(path));
                    }
                    mcp::set_member(out, "total", mcp::number_value(static_cast<double>(consists_.size())));
                    mcp::set_member(out, "matching", mcp::number_value(static_cast<double>(matching)));
                    mcp::set_member(out, "consists", std::move(list));
                    return reply(mcp::text_result(json5::write(out, {.strict = true})));
                }
                const bool details = flag("details", false);
                for (const auto* item : find_stock(stock_, search, flag("engines", true), flag("wagons", true), limit)) {
                    auto car = mcp::object_value({{"car", mcp::string_value(item->name)}, {"folder", mcp::string_value(item->folder)}, {"engine", mcp::boolean_value(item->engine)}});
                    if (details) {
                        const auto& info = stock_info(*item);
                        mcp::set_member(car, "read", mcp::boolean_value(info.read()));
                        if (info.read()) {
                            mcp::set_member(car, "length", mcp::number_value(info.length));
                            mcp::set_member(car, "mass", mcp::number_value(info.mass));
                            mcp::set_member(car, "axles", mcp::number_value(info.axles));
                        }
                    }
                    list.items.push_back(std::move(car));
                }
                mcp::set_member(out, "total", mcp::number_value(static_cast<double>(stock_.size())));
                mcp::set_member(out, "cars", std::move(list));
                reply(mcp::text_result(json5::write(out, {.strict = true})));
            },
    });
    endpoint.add_tool({
        .name = "consist_save",
        .title = "Save the consist",
        .description = "Writes the open consist as a .con (RTS reads it too; what the editor does not understand in it is written back as "
                       "it was read). path: the file (a full path); left out: its own file, else <save_folder>/<name>.con. Refused inside "
                       "the game's folder: its files are only read.",
        .input_schema = object_schema({{"path", typed_schema("string", "The file to write.")}}),
        .changes = true,
        .call =
            [this](const json5::Value& args, const mcp::Reply& reply) {
                if (!model_.open()) return reply(mcp::text_result("no consist is open (consist_open)", true));
                auto path = text_of(args, "path");
                std::filesystem::path file = core::utf8_path(path);
                if (path.empty()) file = model_.own_file() ? model_.file() : default_folder() / file_name(model_.document().name());
                const auto error = save_to(file);
                reply(error.empty() ? mcp::text_result("saved " + core::path_text(model_.file())) : mcp::text_result(error, true));
            },
    });
    endpoint.add_tool({
        .name = "consist_show",
        .title = "Show the consist on the track",
        .description = "show true: the open consist is put on the track nearest the Edit camera as a standing train (the game's renderer; "
                       "no session starts), the Edit camera moved to its side; it follows every change. show false: taken off.",
        .input_schema = object_schema({{"show", typed_schema("boolean", "On the track or off it.")}}, {"show"}),
        .changes = true,
        .call =
            [this](const json5::Value& args, const mcp::Reply& reply) {
                const auto* show = args.find("show");
                const auto error = show_on_track(show && show->is_boolean() && show->boolean);
                if (error.empty()) say(on_track_ ? tr("The consist stands on the track beside the Edit camera.") : tr("The consist is taken off the track."));
                reply(error.empty() ? mcp::text_result(on_track_ ? "on the track" : "off the track") : mcp::text_result(error, true));
            },
    });
}

} // namespace openrts::editor
