// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "car_panel.hpp"

#include "field_ui.hpp"

#include <openrts/core/core.hpp>
#include <openrts/core/virtual_path.hpp>
#include <openrts/ui/layout.hpp>
#include <openrts/ui/look.hpp>
#include <openrts/ui/text.hpp>

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <iterator>
#include <set>
#include <utility>

namespace openrts::editor {

using ui::tr;
using ui::trf;
namespace json5 = core::json5;
namespace look = ui::look;

namespace {

constexpr const char* several = "—"; // the chosen cars differ

std::string file_of(const StockItem& item) {
    return item.folder + "/" + item.name + (item.engine ? ".eng" : ".wag");
}

// The digits after the point a number is shown with: as many as it has, a
// place more than its size alone needs for one near 1.
int decimals_of(const double value) {
    const double size = std::abs(value);
    const int least = size >= 100.0 || size == 0.0 ? 0 : size >= 10.0 ? 1 : size >= 1.0 ? 2 : 3;
    char text[64];
    std::snprintf(text, sizeof text, "%.5g", value);
    const std::string_view shown = text;
    if (shown.find('e') != std::string_view::npos) return size < 1.0 ? 6 : 0;
    const auto point = shown.find('.');
    return (std::max)(least, point == std::string_view::npos ? 0 : static_cast<int>(shown.size() - point - 1));
}

// A unit in a printf format: its per cent signs twice.
std::string escaped(std::string text) {
    for (std::size_t at = 0; (at = text.find('%', at)) != std::string::npos; at += 2) text.insert(at, 1, '%');
    return text;
}

bool nothing(const json5::Value& value) {
    return value.kind == json5::Kind::null || (value.kind == json5::Kind::string && value.string.empty()) || (value.kind == json5::Kind::array && value.items.empty());
}

const char* from_words(const CarDataFrom from) {
    switch (from) {
    case CarDataFrom::nowhere: return tr("in no file: the game's own");
    case CarDataFrom::file: return tr("the car's file");
    case CarDataFrom::rts: return tr("its .rtseng or .rtswag");
    case CarDataFrom::rules: return tr("the stock rules");
    case CarDataFrom::content: return tr("a mod");
    case CarDataFrom::project: return tr("this project");
    }
    return "";
}

const char* from_key(const CarDataFrom from) {
    switch (from) {
    case CarDataFrom::nowhere: return "nowhere";
    case CarDataFrom::file: return "file";
    case CarDataFrom::rts: return "rts";
    case CarDataFrom::rules: return "rules";
    case CarDataFrom::content: return "content";
    case CarDataFrom::project: return "project";
    }
    return "";
}

const char* side_key(const CarDataSide side) {
    switch (side) {
    case CarDataSide::look: return "look";
    case CarDataSide::physics: return "physics";
    case CarDataSide::systems: return "systems";
    case CarDataSide::control: return "control";
    }
    return "";
}

// A field a part of the car stands for: its path begins so.
bool of_part(const std::span<const std::string> fields, const std::string& path) {
    return std::any_of(fields.begin(), fields.end(), [&](const std::string& start) { return !path.empty() && path.starts_with(start); });
}

} // namespace

void wrapped_path(const std::string& path) {
    const float room = ImGui::GetContentRegionAvail().x;
    if (path.find('/') == std::string::npos || ImGui::CalcTextSize(path.c_str()).x <= room) {
        ui::wrapped_text(path.c_str());
        return;
    }
    std::string line;
    const auto shown = [&] {
        ui::wrapped_text(line.c_str());
        line.clear();
    };
    ImGui::BeginGroup();
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {ImGui::GetStyle().ItemSpacing.x, 0.0f});
    for (std::size_t at = 0; at < path.size();) {
        const auto end = (std::min)(path.find('/', at), path.size() - 1) + 1;
        const auto step = path.substr(at, end - at);
        if (!line.empty() && ImGui::CalcTextSize((line + step).c_str()).x > room) shown();
        line += step;
        at = end;
    }
    shown();
    ImGui::PopStyleVar();
    ImGui::EndGroup();
}

void CarPanel::update(CarPanelFrame frame) {
    const auto* before = frame_.data;
    frame_ = std::move(frame);
    if (frame_.data && frame_.data != before)
        frame_.data->set_typed({.waits = [this] { return editing_.changed && ImGui::GetActiveID() == editing_.id; }, .take = [this] { return take_typed(); }});
}

void CarPanel::show_field(std::string path) {
    wanted_ = std::move(path);
    search_[0] = '\0';
}

// The rows for the cars chosen: read again when they or their data are
// others.
void CarPanel::read(const std::span<const StockItem> cars) {
    auto& data = *frame_.data;
    std::string key = std::to_string(data.revision()) + (ends_apart_ ? "|apart" : "|") + (ui::ui_language() == ui::UiLanguage::russian ? "ru" : "en");
    for (const auto& car : cars) key += "|" + file_of(car);
    for (const auto& field : part_) key += "|" + field;
    if (key == key_) return;
    key_ = std::move(key);
    chosen_ = cars.size();
    cars_.clear();
    rows_.clear();
    issues_.clear();
    braking_.reset();
    traction_.reset();
    changed_ = 0;
    locked_.clear();
    error_.clear();
    ends_differ_ = dll_ = false;
    std::set<std::string> seen;
    for (const auto& car : cars)
        if (seen.insert(core::fold_case(file_of(car))).second) cars_.push_back(car);
    if (cars_.empty()) return;
    for (const auto& car : cars_) {
        if (const auto& definition = data.car(car); !definition.ok() && error_.empty()) error_ = trf("%s is not read: %s", file_of(car).c_str(), definition.error.c_str());
        if (locked_.empty()) locked_ = data.locked(car);
    }
    if (!error_.empty()) return;

    const auto alike = [](const std::vector<CarDataValue>& values, const bool file) {
        return std::all_of(values.begin(), values.end(),
                           [&](const CarDataValue& one) { return same_data(file ? one.file : one.now, file ? values.front().file : values.front().now); });
    };
    std::set<std::string> taken;
    // A copy: reading another car may move the model's own.
    const auto fields = data.fields(cars_.front());
    for (const auto& field : fields) {
        if (taken.contains(field.path) || !field.member) continue;
        // Where a second model stands: of a car that has one.
        if (field.path.starts_with("freight_place.") && std::all_of(cars_.begin(), cars_.end(), [&](const StockItem& car) { return data.car(car).freight_shape.empty(); })) continue;
        std::vector<CarDataValue> values, twins;
        for (const auto& car : cars_) {
            auto value = data.value(car, field.path, false);
            if (!value) break;
            values.push_back(std::move(*value));
            if (field.twin.empty()) continue;
            if (auto twin = data.value(car, field.twin, false)) twins.push_back(std::move(*twin));
        }
        if (values.size() != cars_.size()) continue; // one of them has none of it
        Row row{.field = field, .paths = {field.path}, .side = car_data_side(field), .essential = field.member->meta.essential};
        // One line for both ends of the car while they are the same.
        const bool twin = twins.size() == values.size();
        const bool same_ends = twin && std::equal(values.begin(), values.end(), twins.begin(), [](const CarDataValue& a, const CarDataValue& b) { return same_data(a.now, b.now); });
        ends_differ_ = ends_differ_ || (twin && !same_ends);
        if (same_ends && !ends_apart_ && !of_part(part_, field.path) && !of_part(part_, field.twin)) {
            row.paths.push_back(field.twin);
            taken.insert(field.twin);
            values.insert(values.end(), twins.begin(), twins.end());
        }
        row.mixed = !alike(values, false);
        if (!field.member->meta.bits.empty()) {
            row.all_bits = ~std::uint64_t{0};
            for (const auto& one : values) {
                const auto bits = static_cast<std::uint64_t>((std::max)(one.now.number, 0.0));
                row.all_bits &= bits, row.any_bits |= bits;
            }
        }
        row.changed = std::any_of(values.begin(), values.end(), [](const CarDataValue& one) { return one.changed; });
        row.shown_only = field.internal || !field.kept;
        row.now = values.front().now;
        // Nothing to show and nothing to set: no row.
        if (row.shown_only && !row.mixed && nothing(row.now)) continue;
        // A number no file says: nothing, not zero.
        if (cars_.size() == 1 && values.front().file.kind == json5::Kind::number && values.front().file.number == 0.0)
            if (const auto whole = data.value(cars_.front(), field.path)) row.not_given = !whole->given;
        row.label = row.paths.size() > 1 ? car_data_name(field) : car_data_label(field);
        row.group = tr(std::string(field.group).c_str());
        row.in_file = alike(values, true) ? car_data_text(field, values.front().file) : several;
        if (row.in_file.empty() || row.not_given) row.in_file = tr("not given");
        row.folded = core::fold_case(row.label + " " + row.group + " " + field.path);
        changed_ += row.changed ? 1 : 0;
        rows_.push_back(std::move(row));
    }
    if (cars_.size() == 1) {
        const auto& car = data.car(cars_.front());
        issues_ = check_car(car, data.train_settings());
        braking_ = braking_curve(car, data.train_settings());
        traction_ = traction_curve(car);
        dll_ = drives_itself(car);
    }
}

void CarPanel::draw(const std::span<const StockItem> cars) {
    if (!frame_.data || cars.empty()) return;
    if (!std::exchange(part_drawn_, false)) part_.clear();
    read(cars);
    if (cars_.empty()) return;
    heading();
    if (!error_.empty()) {
        look::note(look::Icon::error, error_.c_str(), look::Tone::bad);
        look::hint(tr("The game shows no such car either: look at its file."));
        return;
    }
    issues();
    ImGui::SetNextItemWidth(-FLT_MIN);
    look::search_field("##car_search", tr("Search among the car's data"), search_, sizeof search_);
    ImGui::Spacing();
    using look::Icon;
    side(CarDataSide::look, "car_look", tr("Appearance"), Icon::eye);
    side(CarDataSide::physics, "car_physics", tr("Physics"), Icon::ruler);
    side(CarDataSide::systems, "car_systems", tr("Systems"), Icon::plug);
    side(CarDataSide::control, "car_control", tr("Controls"), Icon::sliders);
    if (const auto wanted = core::fold_case(search_);
        !wanted.empty() && std::none_of(rows_.begin(), rows_.end(), [&](const Row& row) { return row.folded.find(wanted) != std::string::npos; }))
        look::empty_state(Icon::search, tr("Nothing found."), tr("Try a part of the name: mass, brake, coupler."));
    wanted_.clear(); // of no row
}

bool CarPanel::can_change(const StockItem& car, const std::string_view path) {
    if (!frame_.data) return false;
    read(std::span(&car, 1));
    return std::any_of(rows_.begin(), rows_.end(), [&](const Row& row) { return !row.shown_only && row.field.path == path; });
}

bool CarPanel::draw_part(const std::span<const StockItem> cars, const std::span<const std::string> fields, const std::string& under) {
    if (!frame_.data || cars.empty() || fields.empty()) return false;
    under_ = under;
    under_path_ = fields.front();
    part_.assign(fields.begin(), fields.end());
    part_drawn_ = true;
    read(cars);
    std::vector<const Row*> rows;
    for (const auto& row : rows_)
        if (!row.shown_only && of_part(fields, row.field.path)) rows.push_back(&row);
    if (rows.empty()) return false;
    // The main ones first; a long list's rest under "More".
    std::stable_partition(rows.begin(), rows.end(), [](const Row* row) { return row->essential || row->changed; });
    const auto main = static_cast<std::size_t>(std::count_if(rows.begin(), rows.end(), [](const Row* row) { return row->essential || row->changed; }));
    const std::size_t at_once = rows.size() <= 6 ? rows.size() : (std::max)(main, std::size_t{4});
    const std::span<const Row* const> all = rows;
    ImGui::PushID("part");
    rows_of(all.first(at_once), false);
    if (at_once < rows.size()) {
        const auto more = std::string(tr("More")) + " (" + std::to_string(rows.size() - at_once) + ")###more";
        if (ImGui::TreeNodeEx(more.c_str(), ImGuiTreeNodeFlags_NoTreePushOnOpen | ImGuiTreeNodeFlags_SpanAvailWidth)) rows_of(all.subspan(at_once), false);
    }
    ImGui::PopID();
    under_.clear();
    return true;
}

void CarPanel::heading() {
    auto& data = *frame_.data;
    const auto& first = cars_.front();
    {
        const look::FontScope bold(look::Font::bold);
        const auto& name = data.car(first).display_name;
        ui::wrapped_text((chosen_ > 1 && cars_.size() > 1 ? trf("Cars chosen: %zu", chosen_) : name.empty() ? first.name : name).c_str());
    }
    look::hint((cars_.size() > 1 ? trf("Their files: %zu. A change goes into each.", cars_.size()) : file_of(first) + ". " + tr("Its data are the same for every such car.")).c_str());
    if (!error_.empty()) return;
    if (!locked_.empty()) {
        look::note(look::Icon::lock, locked_.c_str(), look::Tone::neutral);
        if (data.project().empty() && frame_.open_project && look::button(look::Icon::folder, tr("Open project..."))) frame_.open_project();
        return;
    }
    const bool unsaved = std::any_of(cars_.begin(), cars_.end(), [&](const StockItem& car) { return data.unsaved(car); });
    // This line is there with nothing changed too: the first change under
    // the hand moves nothing away from it.
    ImGui::AlignTextToFramePadding();
    // Unsaved with no field changed: a place or a mirror marked by hand.
    if (changed_ > 0) look::chip((unsaved ? trf("Changed: %zu, not saved", changed_) : trf("Changed: %zu", changed_)).c_str(), unsaved ? look::Tone::warn : look::Tone::accent);
    else if (unsaved) look::chip(tr("Not saved"), look::Tone::warn);
    else look::chip(tr("As in the file"), look::Tone::neutral);
    if (changed_ > 0) {
        ui::same_line_if_fits(look::button_width(look::Icon::undo, tr("Revert all"), {}));
        if (look::button(look::Icon::undo, tr("Revert all"))) done(data.reset(cars_), {});
    } else {
        ImGui::SameLine();
        ImGui::Dummy({1.0f, ImGui::GetFrameHeight()});
    }
    if (!failed_.empty() && failed_path_.empty()) look::note(look::Icon::error, failed_.c_str(), look::Tone::bad);
}

void CarPanel::issues() {
    for (const auto& issue : issues_) {
        ImGui::PushID(static_cast<int>(issue.kind));
        ImGui::BeginGroup();
        look::note(look::Icon::warning, issue.text.c_str(), look::Tone::warn);
        ImGui::EndGroup();
        if (ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        if (ImGui::IsItemClicked()) show_field(issue.path);
        ImGui::PopID();
    }
}

void CarPanel::side(const CarDataSide which, const char* id, const char* title, const look::Icon icon) {
    const auto folded = core::fold_case(search_);
    std::vector<const Row*> first, rest;
    bool wanted = false, wanted_rest = false;
    for (const auto& row : rows_) {
        if (row.side != which) continue;
        if (!folded.empty() && row.folded.find(folded) == std::string::npos) continue;
        const bool now = !wanted_.empty() && std::find(row.paths.begin(), row.paths.end(), wanted_) != row.paths.end();
        wanted = wanted || now;
        // A search shows what it found at once, and so is what is changed.
        const bool main = row.essential || row.changed || !folded.empty();
        wanted_rest = wanted_rest || (now && !main);
        (main ? first : rest).push_back(&row);
    }
    if (first.empty() && rest.empty()) return;
    if (first.empty()) first.swap(rest), wanted_rest = false; // nothing of it is main: all of it
    if (wanted || !folded.empty()) {
        ImGui::PushID(id);
        ImGui::GetStateStorage()->SetInt(ImGui::GetID("##card"), 1);
        ImGui::PopID();
    }
    if (look::begin_card(id, title, icon)) {
        rows_of(first, first.size() > 8);
        const auto has = [&](const char* group) { return std::any_of(first.begin(), first.end(), [&](const Row* row) { return row->field.group == group; }); };
        if (folded.empty()) {
            if (dll_ && which == CarDataSide::systems && has("Engine")) look::hint(tr("Its DLL works its traction out by itself."));
            if (which == CarDataSide::systems && traction_) curve("##traction", tr("Traction, full"), *traction_);
            if (which == CarDataSide::systems && braking_) {
                // How the line comes out of the force over it.
                const auto& stated = braking_->stated;
                std::string heads = tr("Braking, full");
                if (stated && (stated->factor != 1.0f || stated->taken != stated->own)) { // (RTS's air: the file's, at any speed)
                    const auto kilo = [](const float newtons) { return static_cast<double>(newtons) / 1000.0; };
                    const double factor = static_cast<double>(stated->factor), speed = static_cast<double>(stated->speed);
                    heads = stated->taken < stated->own * 0.999f ? trf("Braking, full: the file has %.0f kN, the game takes %.0f × %.4g at %.0f km/h", kilo(stated->own), kilo(stated->taken), factor, speed)
                                                                 : trf("Braking, full: %.0f kN × %.4g at %.0f km/h", kilo(stated->own), factor, speed);
                }
                curve("##braking", heads.c_str(), *braking_);
            }
        }
        if (!rest.empty()) {
            if (wanted_rest) ImGui::SetNextItemOpen(true);
            const auto more = std::string(tr("More")) + " (" + std::to_string(rest.size()) + ")###more";
            if (ImGui::TreeNodeEx(more.c_str(), ImGuiTreeNodeFlags_NoTreePushOnOpen | ImGuiTreeNodeFlags_SpanAvailWidth)) rows_of(rest, true);
        }
    }
    look::end_card();
}

// Rows of a form; `grouped`: under what they stand (brakes, engine ...).
void CarPanel::rows_of(const std::span<const Row* const> rows, const bool grouped) {
    std::vector<std::string> groups;
    for (const auto* one : rows)
        if (!grouped || std::find(groups.begin(), groups.end(), one->group) == groups.end()) {
            if (!grouped && !groups.empty()) break;
            groups.push_back(one->group);
        }
    for (const auto& group : groups) {
        if (grouped) look::section(group.c_str());
        bool ends = false;
        look::begin_form("##rows", 0.52f);
        for (const auto* one : rows) {
            if (grouped && one->group != group) continue;
            ends = ends || !one->field.twin.empty();
            row(*one);
        }
        look::end_form();
        // The two ends' data as one line each till they are set apart.
        if (grouped && ends && !ends_differ_) (void)look::checkbox(tr("The front end and the rear apart"), &ends_apart_);
    }
}

void CarPanel::row(const Row& row) {
    const auto& path = row.paths.front();
    ImGui::PushID(path.c_str());
    if (!wanted_.empty() && std::find(row.paths.begin(), row.paths.end(), wanted_) != row.paths.end()) {
        ImGui::SetScrollHereY(0.35f);
        lit_ = ImGui::GetTime() + 1.6;
        lit_path_ = path;
        wanted_.clear();
    }
    if (lit_path_ == path && ImGui::GetTime() < lit_) {
        const ImVec2 at = ImGui::GetCursorScreenPos();
        const float side = look::px(4.0f);
        ImGui::GetWindowDrawList()->AddRectFilled({at.x - side, at.y - side * 0.5f},
                                                  {at.x + ImGui::GetContentRegionAvail().x + side, at.y + ImGui::GetFrameHeight() + side * 0.5f},
                                                  look::u32(look::colour::accent_soft), look::px(4.0f));
    }
    look::form_row(row.label.c_str(), row.changed);
    // Where it is said, for who writes such files.
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip) && cars_.size() == 1)
        if (const auto value = frame_.data->value(cars_.front(), path))
            ImGui::SetTooltip("%s\n%s", path.c_str(), trf("From: %s", from_words(value->from)).c_str());
    const float field = ImGui::GetCursorPosX();
    value(row);
    if (row.changed && locked_.empty()) {
        // One line under it: the way back under the label, what the file
        // has under the value.
        if (ImGui::SmallButton(look::label(look::Icon::undo, tr("Revert")).c_str())) done(frame_.data->reset(cars_, row.paths), path);
        ImGui::SameLine((std::max)(field, ImGui::GetItemRectMax().x - ImGui::GetWindowPos().x + ImGui::GetStyle().ItemSpacing.x));
        ui::wrapped_hint(trf("in the file: %s", row.in_file.c_str()).c_str());
    }
    if (!under_.empty() && under_path_ == path) {
        const look::FontScope small(look::Font::caption);
        ImGui::PushStyleColor(ImGuiCol_Text, look::colour::text_dim);
        wrapped_path(under_);
        ImGui::PopStyleColor();
    }
    if (!failed_.empty() && failed_path_ == path) look::note(look::Icon::error, failed_.c_str(), look::Tone::bad);
    ImGui::PopID();
}

void CarPanel::value(const Row& row) {
    const auto& type = *row.field.type;
    if (row.shown_only) {
        wrapped_path(row.mixed ? several : car_data_text(row.field, row.now));
        return;
    }
    ImGui::BeginDisabled(!locked_.empty());
    if (type.kind == reflect::Kind::boolean) {
        bool on = row.now.boolean;
        if (row.mixed) ImGui::PushItemFlag(ImGuiItemFlags_MixedValue, true);
        if (ImGui::Checkbox("##value", &on)) {
            json5::Value wanted;
            wanted.kind = json5::Kind::boolean;
            wanted.boolean = on;
            take(row, wanted);
        }
        if (row.mixed) ImGui::PopItemFlag();
    } else if (const auto known = car_data_words(row.field); !known.empty()) {
        words(row, known);
    } else if (type.kind == reflect::Kind::integer || type.kind == reflect::Kind::real) {
        number(row);
    } else if (row.field.member->meta.asset == "model" && cars_.size() == 1) {
        model(row);
    } else {
        text(row);
    }
    ImGui::EndDisabled();
}

void CarPanel::number(const Row& row) {
    const auto& meta = row.field.member->meta;
    const bool whole = row.field.type->kind == reflect::Kind::integer;
    const auto id = ImGui::GetID("##value");
    const bool held = editing_.id == id;
    const auto unit = shown_unit(meta.unit, row.now.number);
    const double scale = held ? editing_.scale : unit.scale;
    double shown = held ? editing_.number : row.now.number / scale;
    const int decimals = whole ? 0 : decimals_of(row.now.number / scale);
    const std::string format = "%." + std::to_string(decimals) + "f" + (unit.name.empty() ? "" : " " + escaped(unit.name));
    const double step = whole ? 0.1 : (std::max)(std::abs(row.now.number / scale) * 0.004, std::pow(10.0, -decimals) * 0.25);
    const double low = meta.min ? *meta.min / scale : -DBL_MAX, high = meta.max ? *meta.max / scale : DBL_MAX;
    const bool mixed = row.mixed && !held, empty = row.not_given && !held && row.now.number == 0.0;
    if (mixed) ImGui::PushItemFlag(ImGuiItemFlags_MixedValue, true);
    const bool changed = ImGui::DragScalar("##value", ImGuiDataType_Double, &shown, static_cast<float>(step), &low, &high, mixed ? several : empty ? tr("not given") : format.c_str());
    if (mixed) ImGui::PopItemFlag();
    if (ImGui::IsItemActive() && editing_.id != id) {
        begin({.id = id, .number = shown, .cars = cars_, .paths = row.paths, .kind = json5::Kind::number, .scale = scale});
    }
    if (changed && editing_.id == id) {
        editing_.number = whole ? std::round(shown) : shown;
        editing_.changed = true;
    }
}

void CarPanel::text(const Row& row) {
    const auto id = ImGui::GetID("##value");
    char buffer[512];
    std::snprintf(buffer, sizeof buffer, "%s", editing_.id == id ? editing_.text.c_str() : row.mixed ? "" : row.now.string.c_str());
    const bool changed = ImGui::InputTextWithHint("##value", row.mixed ? several : tr("not given"), buffer, sizeof buffer);
    if (ImGui::IsItemActive() && editing_.id != id) {
        begin({.id = id, .text = buffer, .cars = cars_, .paths = row.paths, .kind = json5::Kind::string});
    }
    if (changed && editing_.id == id) {
        editing_.text = buffer;
        editing_.changed = true;
    }
}

// A value with words of its own: a choice, a number's kinds, a set of them.
void CarPanel::words(const Row& row, const std::vector<std::string>& known) {
    const auto& type = *row.field.type;
    const bool bits = !row.field.member->meta.bits.empty() && type.kind != reflect::Kind::choice;
    if (!ImGui::BeginCombo("##value", row.mixed ? several : car_data_text(row.field, row.now).c_str(), ImGuiComboFlags_HeightLarge)) return;
    json5::Value wanted;
    for (std::size_t i = 0; i < known.size(); ++i) {
        ImGui::PushID(static_cast<int>(i));
        if (type.kind == reflect::Kind::choice) {
            const auto& name = type.choices[i].second;
            wanted.kind = json5::Kind::string;
            wanted.string = name;
            if (ImGui::Selectable(known[i].c_str(), !row.mixed && row.now.string == name)) take(row, wanted);
        } else {
            wanted.kind = json5::Kind::number;
            const auto now = static_cast<std::uint64_t>((std::max)(row.now.number, 0.0));
            if (bits) {
                // Several cars: a bit only some have is neither on nor off.
                bool on = (row.all_bits >> i & 1u) != 0;
                const bool some = !on && (row.any_bits >> i & 1u) != 0;
                if (some) ImGui::PushItemFlag(ImGuiItemFlags_MixedValue, true);
                if (ImGui::Checkbox(known[i].c_str(), &on)) done(frame_.data->set_bit(cars_, row.paths, static_cast<unsigned>(i), on), row.paths.front());
                if (some) ImGui::PopItemFlag();
            } else {
                wanted.number = static_cast<double>(i);
                if (ImGui::Selectable(known[i].c_str(), !row.mixed && now == i)) take(row, wanted);
            }
        }
        ImGui::PopID();
    }
    ImGui::EndCombo();
}

// One of the models of the car's folder.
void CarPanel::model(const Row& row) {
    if (!ImGui::BeginCombo("##value", nothing(row.now) ? tr("none") : row.now.string.c_str(), ImGuiComboFlags_HeightLargest)) return;
    const auto& folder = cars_.front().folder;
    const auto generation = frame_.vfs ? frame_.vfs->generation() : 0;
    if (shapes_folder_ != folder || shapes_generation_ != generation) {
        shapes_ = frame_.vfs ? list_car_shapes(*frame_.vfs, folder) : std::vector<std::string>{};
        shapes_folder_ = folder;
        shapes_generation_ = generation;
    }
    const float em = ImGui::GetFontSize();
    ImGui::SetNextItemWidth(em * 18.0f);
    look::search_field("##model_search", tr("Search"), model_search_, sizeof model_search_);
    const auto wanted = core::fold_case(model_search_);
    if (ImGui::BeginChild("##models", {em * 18.0f, em * 12.0f}, ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar)) {
        std::size_t shown = 0;
        for (const auto& shape : shapes_) {
            if (!wanted.empty() && core::fold_case(shape).find(wanted) == std::string::npos) continue;
            ++shown;
            if (!ImGui::Selectable(shape.c_str(), core::fold_case(shape) == core::fold_case(row.now.string))) continue;
            json5::Value value;
            value.kind = json5::Kind::string;
            value.string = shape;
            take(row, value);
            ImGui::CloseCurrentPopup();
        }
        if (shown == 0) ui::wrapped_hint(tr("No models here."));
    }
    ImGui::EndChild();
    ImGui::EndCombo();
}

// A force against the speed, small: its line over what the wheels hold;
// the numbers under the cursor.
void CarPanel::curve(const char* id, const char* title, const CarCurve& curve) {
    if (curve.force.size() < 2) return;
    ImGui::Spacing();
    look::hint(title);
    const float width = ImGui::GetContentRegionAvail().x, head = ImGui::GetFontSize() * 1.2f, height = look::px(84.0f) + head;
    const ImVec2 at = ImGui::GetCursorScreenPos();
    if (width < look::px(40.0f)) return;
    ImGui::InvisibleButton(id, {width, height});
    const bool hovered = ImGui::IsItemHovered();
    auto* list = ImGui::GetWindowDrawList();
    float top = 0.0f;
    for (const auto& point : curve.force) top = (std::max)(top, point[1]);
    for (const auto& point : curve.grip) top = (std::max)(top, point[1]);
    top *= 1.08f;
    const float end = curve.force.back()[0];
    const float under = ImGui::GetFontSize() * 1.15f; // the speeds' line
    const ImVec2 low{at.x, at.y + height - under}, high{at.x + width, at.y + head};
    const auto place = [&](const std::array<float, 2>& point) {
        return ImVec2{low.x + (high.x - low.x) * point[0] / end, low.y - (low.y - high.y) * point[1] / top};
    };
    list->AddRectFilled({low.x, high.y}, {high.x, low.y}, look::u32(look::colour::base), look::px(3.0f));
    std::vector<ImVec2> line;
    for (const auto& point : curve.force) {
        line.push_back(place(point));
        if (line.size() < 2) continue;
        const auto &a = line[line.size() - 2], &b = line.back();
        list->AddQuadFilled({a.x, low.y}, a, b, {b.x, low.y}, look::u32(look::colour::accent, 0.16f));
    }
    std::vector<ImVec2> grip;
    for (const auto& point : curve.grip) grip.push_back(place(point));
    list->AddPolyline(grip.data(), static_cast<int>(grip.size()), look::u32(look::colour::text_faint), 0, look::px(1.0f));
    list->AddPolyline(line.data(), static_cast<int>(line.size()), look::u32(look::colour::accent_text), 0, look::px(1.6f));
    const auto force_text = [](const float force) { return trf("%.0f kN", static_cast<double>(force) / 1000.0); };
    const look::FontScope small(look::Font::caption);
    const float pad = look::px(4.0f);
    const auto put = [&](const ImVec2 pos, const std::string& text, const ImVec4& ink) { list->AddText({std::floor(pos.x), std::floor(pos.y)}, look::u32(ink), text.c_str()); };
    const auto width_of = [](const std::string& text) { return ImGui::CalcTextSize(text.c_str()).x; };
    put({low.x, low.y + look::px(1.0f)}, "0", look::colour::text_faint);
    const auto end_text = trf("%.0f km/h", static_cast<double>(end));
    put({high.x - width_of(end_text), low.y + look::px(1.0f)}, end_text, look::colour::text_faint);
    // The values: where the cursor is, else at the speed the car's own
    // force is said for, else standing.
    std::array<float, 2> force_there = curve.force.front(), grip_there = curve.grip.front();
    if (hovered) {
        const float share = std::clamp((ImGui::GetIO().MousePos.x - low.x) / (high.x - low.x), 0.0f, 1.0f);
        const auto point = static_cast<std::size_t>(std::lround(share * static_cast<float>(curve.force.size() - 1)));
        force_there = curve.force[point], grip_there = curve.grip[point];
    } else if (curve.stated) {
        force_there = {curve.stated->speed, curve.stated->force}, grip_there = {curve.stated->speed, curve.stated->grip};
    }
    if (hovered || curve.stated) {
        const auto there = place(force_there);
        list->AddLine({there.x, high.y}, {there.x, low.y}, look::u32(look::colour::rim), 1.0f);
        list->AddCircleFilled(there, look::px(3.0f), look::u32(look::colour::accent_text));
        const auto speed = trf("%.0f km/h", static_cast<double>(force_there[0]));
        put({std::clamp(there.x - width_of(speed) * 0.5f, low.x + width_of("00"), high.x - width_of(speed) - width_of(end_text) - pad), low.y + look::px(1.0f)}, speed,
            hovered ? look::colour::text : look::colour::text_dim);
    }
    // What the lines are, with those values, over them.
    const auto force = trf("force %s", force_text(force_there[1]).c_str());
    const auto holds = trf("the wheels hold %s", force_text(grip_there[1]).c_str());
    put(at, force, look::colour::accent_text);
    const float right = high.x - width_of(holds);
    if (right > low.x + pad * 2.0f + width_of(force)) put({right, at.y}, holds, look::colour::text_dim);
    ImGui::Spacing();
}

void CarPanel::take(const Row& row, const json5::Value& value) {
    done(frame_.data->set(cars_, row.paths, value), row.paths.front());
}

void CarPanel::done(const std::string& error, const std::string& path) {
    failed_ = error;
    failed_path_ = path;
}

void CarPanel::begin(Editing editing) {
    end_frame(); // the field left for this one
    editing_ = std::move(editing);
    editing_.was = values_under(editing_);
}

std::vector<json5::Value> CarPanel::values_under(const Editing& editing) const {
    std::vector<json5::Value> out;
    for (const auto& car : editing.cars)
        for (const auto& path : editing.paths) out.push_back(frame_.data->value(car, path, false).value_or(CarDataValue{}).now);
    return out;
}

bool CarPanel::stands(const Editing& editing) const {
    const auto now = values_under(editing);
    return std::equal(now.begin(), now.end(), editing.was.begin(), editing.was.end(), same_data);
}

std::string CarPanel::take(const Editing& editing) {
    json5::Value value;
    value.kind = editing.kind;
    value.number = editing.number * editing.scale;
    value.string = editing.text;
    auto why = frame_.data->set(editing.cars, editing.paths, value);
    done(why, editing.paths.front());
    return why;
}

// Saving with the field still open: as Enter, and the field stays open.
std::string CarPanel::take_typed() {
    if (!editing_.changed || !frame_.data || !stands(editing_)) return {};
    auto why = take(editing_);
    if (why.empty()) {
        editing_.changed = false;
        editing_.was = values_under(editing_);
    }
    return why;
}

void CarPanel::end_frame() {
    if (editing_.id == 0 || ImGui::GetActiveID() == editing_.id) return;
    const auto edited = std::exchange(editing_, {});
    // Escape puts the old value back; data changed under it (an undo) are
    // no longer those it was given for.
    if (!edited.changed || !frame_.data || ImGui::IsKeyPressed(ImGuiKey_Escape, false) || !stands(edited)) return;
    take(edited);
}

// --- MCP --------------------------------------------------------------------

namespace {

// The cars a tool names ("folder/car.eng", or its whole path in the game's
// files); none named: `chosen`.
std::optional<std::vector<StockItem>> cars_of(const json5::Value& args, const std::function<std::vector<StockItem>()>& chosen, std::string& error) {
    const auto* list = args.find("cars");
    std::vector<StockItem> out;
    const auto add = [&](const std::string& path) {
        auto item = stock_item_of(path);
        if (!item) item = stock_item_of("TRAINS/TRAINSET/" + path);
        if (!item) return error = "not a car (folder/car.eng or folder/car.wag): " + path, false;
        out.push_back(*item);
        return true;
    };
    if (list && list->is_string()) {
        if (!add(list->string)) return std::nullopt;
    } else if (list && list->is_array()) {
        for (const auto& one : list->items)
            if (!one.is_string() || !add(one.string)) return std::nullopt;
    } else if (chosen) {
        out = chosen();
    }
    if (out.empty()) return error = "no car is chosen: give cars", std::nullopt;
    return out;
}

} // namespace

void CarPanel::add_tools(mcp::Endpoint& endpoint, std::function<std::vector<StockItem>()> chosen) {
    using mcp::object_schema;
    using mcp::typed_schema;
    const auto cars_schema = [] { return typed_schema("array", "The cars, each \"folder/car.eng\" or \"folder/car.wag\" of TRAINS/TRAINSET; left out: the chosen ones."); };
    const auto text_field = [](const json5::Value& args, const char* key) {
        const auto* value = args.find(key);
        return value && value->is_string() ? value->string : std::string();
    };
    const auto on = [](const json5::Value& args, const char* key) {
        const auto* value = args.find(key);
        return value && value->is_boolean() && value->boolean;
    };
    // What a car's data are; `paths`: these alone.
    const auto car_value = [this](const StockItem& car, const std::function<bool(const CarDataField&, const CarDataValue&)>& wanted) {
        auto& data = *frame_.data;
        auto out = mcp::object_value({{"car", mcp::string_value(file_of(car))}});
        const auto definition = data.car(car);
        if (!definition.ok()) {
            mcp::set_member(out, "error", mcp::string_value(definition.error));
            return out;
        }
        if (const auto why = data.locked(car); !why.empty()) mcp::set_member(out, "locked", mcp::string_value(why));
        else mcp::set_member(out, "companion", mcp::string_value(core::path_text(data.companion_file(car))));
        mcp::set_member(out, "unsaved", mcp::boolean_value(data.unsaved(car)));
        auto issues = mcp::array_value();
        for (const auto& issue : check_car(definition, data.train_settings())) issues.items.push_back(mcp::object_value({{"field", mcp::string_value(issue.path)}, {"text", mcp::string_value(issue.text)}}));
        mcp::set_member(out, "issues", std::move(issues));
        auto list = mcp::array_value();
        const auto fields = data.fields(car);
        for (const auto& field : fields) {
            const auto value = data.value(car, field.path);
            if (!value || !field.member || !wanted(field, *value)) continue;
            auto one = mcp::object_value({{"field", mcp::string_value(field.path)}, {"label", mcp::string_value(car_data_label(field))}, {"side", mcp::string_value(side_key(car_data_side(field)))}});
            if (!field.member->meta.unit.empty()) mcp::set_member(one, "unit", mcp::string_value(std::string(field.member->meta.unit)));
            mcp::set_member(one, "value", value->now);
            mcp::set_member(one, "shown", mcp::string_value(car_data_text(field, value->now)));
            mcp::set_member(one, "from", mcp::string_value(from_key(value->from)));
            if (value->changed) mcp::set_member(one, "in_file", value->file);
            if (field.type->kind == reflect::Kind::choice) {
                auto words = mcp::array_value();
                for (const auto& [number, name] : field.type->choices) words.items.push_back(mcp::string_value(name));
                mcp::set_member(one, "one_of", std::move(words));
            }
            if (!field.kept || field.internal) mcp::set_member(one, "only_shown", mcp::boolean_value(true));
            list.items.push_back(std::move(one));
        }
        mcp::set_member(out, "fields", std::move(list));
        return out;
    };
    const auto answer = [car_value](const std::vector<StockItem>& cars, const std::function<bool(const CarDataField&, const CarDataValue&)>& wanted) {
        auto list = mcp::array_value();
        std::set<std::string> seen;
        for (const auto& car : cars)
            if (seen.insert(core::fold_case(file_of(car))).second) list.items.push_back(car_value(car, wanted));
        return mcp::text_result(json5::write(mcp::object_value({{"cars", std::move(list)}}), {.strict = true}));
    };
    const auto ready = [this](const mcp::Reply& reply) {
        if (frame_.data && frame_.vfs) return true;
        reply(mcp::text_result("the game's files are not read yet", true));
        return false;
    };

    endpoint.add_tool({
        .name = "car_data",
        .title = "A car's data",
        .description = "What the cars' files say (docs/car-editor.md), field by field: its path, label, side (look, physics, systems, control), "
                       "value in its unit, shown (the value for people), from (file, rts: its .rtseng or .rtswag, rules: the stock rules, "
                       "content: a mod's companion, project, nowhere), in_file (the files' value, when the project changes it). Without "
                       "search or all only the main fields and the changed ones. issues: what does not hold together, in words. companion: "
                       "the project's file the changes go into; the game's files are never written.",
        .input_schema = object_schema({{"cars", cars_schema()},
                                       {"search", typed_schema("string", "Fields whose label or path has it.")},
                                       {"all", typed_schema("boolean", "Every field.")}}),
        .changes = false,
        .call = [=](const json5::Value& args, const mcp::Reply& reply) {
            if (!ready(reply)) return;
            std::string error;
            const auto cars = cars_of(args, chosen, error);
            if (!cars) return reply(mcp::text_result(error, true));
            const auto search = core::fold_case(text_field(args, "search"));
            const bool all = on(args, "all");
            reply(answer(*cars, [&](const CarDataField& field, const CarDataValue& value) {
                if (!search.empty()) return core::fold_case(car_data_label(field) + " " + field.path).find(search) != std::string::npos;
                return all || value.changed || field.member->meta.essential;
            }));
        },
    });
    endpoint.add_tool({
        .name = "car_data_set",
        .title = "Set a car's data",
        .description = "Sets fields of the cars' data in the open project (car_data gives their paths and units), each one step of the "
                       "editor's undo; every car of the same file gets them. A value is read back as the game will read it and refused in "
                       "words when it does not come out so. Kept in the project once saved (car_data_save).",
        .input_schema = object_schema({{"cars", cars_schema()}, {"values", typed_schema("object", "{path: value}, in the fields' own units: {mass: 92000, \"brakes.shoe\": \"disc\"}")}},
                                      {"values"}),
        .changes = true,
        .call = [=, this](const json5::Value& args, const mcp::Reply& reply) {
            if (!ready(reply)) return;
            std::string error;
            const auto cars = cars_of(args, chosen, error);
            if (!cars) return reply(mcp::text_result(error, true));
            const auto* values = args.find("values");
            if (!values || !values->is_object() || values->members.empty()) return reply(mcp::text_result("values: {path: value}", true));
            std::set<std::string> set;
            for (const auto& [path, value] : values->members) {
                error = frame_.data->set(*cars, path, value);
                if (!error.empty()) return reply(mcp::text_result(error, true));
                set.insert(path);
            }
            reply(answer(*cars, [&](const CarDataField& field, const CarDataValue&) { return set.contains(field.path); }));
        },
    });
    endpoint.add_tool({
        .name = "car_data_reset",
        .title = "A car's data as in its files",
        .description = "Takes the project's values back: fields (a list of paths), or with none given every one of the cars'. One step of the undo.",
        .input_schema = object_schema({{"cars", cars_schema()}, {"fields", typed_schema("array", "The fields' paths; left out: all.")}}),
        .changes = true,
        .call = [=, this](const json5::Value& args, const mcp::Reply& reply) {
            if (!ready(reply)) return;
            std::string error;
            const auto cars = cars_of(args, chosen, error);
            if (!cars) return reply(mcp::text_result(error, true));
            std::vector<std::string> paths;
            if (const auto* fields = args.find("fields"); fields && fields->is_array())
                for (const auto& one : fields->items)
                    if (one.is_string()) paths.push_back(one.string);
            error = frame_.data->reset(*cars, paths);
            if (!error.empty()) return reply(mcp::text_result(error, true));
            reply(answer(*cars, [](const CarDataField&, const CarDataValue& value) { return value.changed; }));
        },
    });
    endpoint.add_tool({
        .name = "car_data_save",
        .title = "Save the cars' data",
        .description = "Writes every changed car's companion into the project (Trains/TRAINSET/<folder>/<car>.eng.openrts or .wag.openrts).",
        .input_schema = object_schema({}),
        .changes = true,
        .call = [this, ready](const json5::Value&, const mcp::Reply& reply) {
            if (!ready(reply)) return;
            const auto files = frame_.data->unsaved_files();
            const auto error = frame_.data->save();
            if (!error.empty()) return reply(mcp::text_result(error, true));
            std::string names;
            for (const auto& file : files) names += (names.empty() ? "" : ", ") + file;
            reply(mcp::text_result(files.empty() ? "nothing to save" : "saved: " + names));
        },
    });
}

} // namespace openrts::editor
