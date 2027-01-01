// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The consist window's right column (docs/consist-editor.md, stage 2): the
// consist's own values and the settings of the chosen cars, their loads
// among them. A choice is taken at once; a number or a text once it is let
// go, one step of the undo each, for the cars that were chosen when it was
// taken in hand.

#include "consist_window.hpp"

#include <openrts/core/core.hpp>
#include <openrts/ui/layout.hpp>
#include <openrts/ui/look.hpp>
#include <openrts/ui/text.hpp>

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cfloat>
#include <cstdio>
#include <optional>
#include <utility>

namespace openrts::editor {

using ui::tr;
using ui::trf;
namespace look = ui::look;

namespace {

constexpr const char* several = "—"; // the chosen cars differ
constexpr double kmh = 3.6;

const ImVec4 warning_colour = look::colour::warn; // the editor's palette

// Captions on the left, the fields on the right.
bool begin_rows(const char* id) {
    if (!ImGui::BeginTable(id, 2, ImGuiTableFlags_SizingStretchProp)) return false;
    ImGui::TableSetupColumn("##caption", ImGuiTableColumnFlags_WidthStretch, 0.44f);
    ImGui::TableSetupColumn("##field", ImGuiTableColumnFlags_WidthStretch, 0.56f);
    return true;
}

// The seldom wanted part of a group, shut until it is opened; its rows'
// ids are the group's all the same.
bool more_open(const char* id) {
    return ImGui::TreeNodeEx((std::string(tr("More")) + "###" + id).c_str(), ImGuiTreeNodeFlags_NoTreePushOnOpen | ImGuiTreeNodeFlags_SpanAvailWidth);
}

void row(const char* caption) {
    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    ImGui::AlignTextToFramePadding();
    ui::wrapped_text(caption);
    ImGui::TableNextColumn();
    ImGui::SetNextItemWidth(-FLT_MIN);
}

const char* shoe_label(const formats::BrakeShoe shoe) {
    switch (shoe) {
    case formats::BrakeShoe::cast_iron: return tr("cast iron");
    case formats::BrakeShoe::composite: return tr("composite");
    case formats::BrakeShoe::disc: return tr("disc brake");
    case formats::BrakeShoe::wood: return tr("wooden");
    default: return tr("the car's own");
    }
}

const char* chocks_label(const std::uint8_t chocks) {
    switch (chocks) {
    case 1: return tr("at the front end");
    case 2: return tr("at the rear end");
    case 3: return tr("at both ends of the car");
    default: return tr("none");
    }
}

void warning_text(const std::string& text) {
    ImGui::PushStyleColor(ImGuiCol_Text, warning_colour);
    ui::wrapped_text(text.c_str());
    ImGui::PopStyleColor();
}

bool same_load(const formats::ConsistFreight& a, const formats::ConsistFreight& b) {
    return a.shape == b.shape && a.shape_location == b.shape_location && a.position == b.position && a.placed == b.placed && a.mass == b.mass
        && a.volume == b.volume && a.cargo_type == b.cargo_type && a.cargo_object == b.cargo_object && a.service_object == b.service_object
        && a.area == b.area && a.cargo_id == b.cargo_id && a.remove == b.remove;
}

bool same_loads(const std::vector<formats::ConsistFreight>& a, const std::vector<formats::ConsistFreight>& b) {
    return std::equal(a.begin(), a.end(), b.begin(), b.end(), same_load);
}

} // namespace

// The value under the hand goes into the consist once the field is left,
// also when the field is no longer drawn (another car chosen meanwhile).
void ConsistWindow::finish_editing() {
    if (editing_.id == 0 || ImGui::GetActiveID() == editing_.id) return;
    const auto edited = std::exchange(editing_, {});
    // Escape puts the old value back; a consist changed under it (an undo)
    // is no longer the one it was given for.
    if (!edited.changed || edited.revision != model_.revision() || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) return;
    done(edited.take_number ? edited.take_number(edited.number) : edited.take_text(edited.text));
}

void ConsistWindow::number_field(const char* id, const double value, const bool mixed, const char* format, const char* nothing, const double speed,
                                 const double low, const double high, std::function<std::string(double)> take) {
    const auto key = ImGui::GetID(id);
    const bool held = editing_.id == key;
    double shown = held ? editing_.number : value;
    const char* said = held ? format : mixed ? several : nothing ? nothing : format;
    if (mixed && !held) ImGui::PushItemFlag(ImGuiItemFlags_MixedValue, true);
    const bool changed = ImGui::DragScalar(id, ImGuiDataType_Double, &shown, static_cast<float>(speed), &low, &high, said, ImGuiSliderFlags_AlwaysClamp);
    if (mixed && !held) ImGui::PopItemFlag();
    if (ImGui::IsItemActive() && editing_.id != key) {
        finish_editing();
        editing_ = {.id = key, .number = shown, .revision = model_.revision(), .take_number = std::move(take)};
    }
    if (changed && editing_.id == key) {
        editing_.number = shown;
        editing_.changed = true;
    }
}

void ConsistWindow::text_value(const char* id, const std::string& value, const char* hint, std::function<std::string(const std::string&)> take) {
    const auto key = ImGui::GetID(id);
    char buffer[256];
    std::snprintf(buffer, sizeof buffer, "%s", editing_.id == key ? editing_.text.c_str() : value.c_str());
    const bool changed = ImGui::InputTextWithHint(id, hint, buffer, sizeof buffer);
    if (ImGui::IsItemActive() && editing_.id != key) {
        finish_editing();
        editing_ = {.id = key, .text = buffer, .revision = model_.revision(), .take_text = std::move(take)};
    }
    if (changed && editing_.id == key) {
        editing_.text = buffer;
        editing_.changed = true;
    }
}

const std::vector<std::string>& ConsistWindow::shapes_of(const std::string& folder) {
    const auto generation = frame_.vfs ? frame_.vfs->generation() : 0;
    if (shapes_folder_ != folder || shapes_generation_ != generation) {
        shapes_ = frame_.vfs ? list_car_shapes(*frame_.vfs, folder) : std::vector<std::string>{};
        shapes_folder_ = folder;
        shapes_generation_ = generation;
    }
    return shapes_;
}

// In an open popup: the models of a car's folder with a search.
void ConsistWindow::model_menu(const std::string& folder, const std::function<void(const std::string&)>& chosen) {
    const float em = ImGui::GetFontSize();
    ImGui::SetNextItemWidth(em * 18.0f);
    look::search_field("##model_search", tr("Search"), model_search_, sizeof model_search_);
    const auto wanted = core::fold_case(model_search_);
    if (ImGui::BeginChild("##models", {em * 18.0f, em * 14.0f}, ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar)) {
        std::size_t shown = 0;
        const auto shapes = shapes_of(folder); // a copy: a choice changes the consist under the list
        for (const auto& shape : shapes) {
            if (!wanted.empty() && core::fold_case(shape).find(wanted) == std::string::npos) continue;
            ++shown;
            if (ImGui::Selectable(shape.c_str())) {
                chosen(shape);
                ImGui::CloseCurrentPopup();
            }
        }
        if (shown == 0) ui::wrapped_hint(tr("No models here."));
    }
    ImGui::EndChild();
}

void ConsistWindow::settings_pane(const float height) {
    if (ImGui::BeginChild("##consist_settings", {0.0f, height})) {
        consist_settings();
        if (!model_.selection().empty()) {
            car_settings();
            loads_settings();
        }
    }
    ImGui::EndChild();
}

void ConsistWindow::consist_settings() {
    look::section(tr("The whole consist"));
    if (!begin_rows("##consist_rows")) return;
    const auto& document = model_.document();
    const auto limit = document.max_velocity();
    row(tr("Speed limit"));
    number_field("##max_velocity", static_cast<double>(limit.value_or(0.0f)) * kmh, false, tr("%.0f km/h"), limit.value_or(0.0f) > 0.0f ? nullptr : tr("no limit"), 1.0,
                 0.0, 500.0, [this](const double value) { return model_.set_max_velocity(static_cast<float>(value / kmh)); });
    ImGui::EndTable();
    if (!more_open("more_consist") || !begin_rows("##consist_more_rows")) return;
    row(tr("Name for other programs"));
    text_value("##title", document.title(), tr("not given"), [this](const std::string& title) { return model_.set_title(title); });
    const auto durability = document.durability();
    row(tr("Durability (for RTS)"));
    number_field("##durability", static_cast<double>(durability.value_or(0.0f)), false, "%.2f", durability ? nullptr : tr("not given"), 0.01, 0.0, 1.0,
                 [this](const double value) { return model_.set_durability(static_cast<float>(value)); });
    ImGui::EndTable();
}

void ConsistWindow::car_settings() {
    const auto chosen = model_.selection();
    const auto active = model_.chosen();
    const auto& cars = model_.cars();
    look::section((chosen.size() == 1 ? trf("Car %zu", active + 1) : trf("Cars chosen: %zu", chosen.size())).c_str());
    if (chosen.size() == 1) ui::wrapped_hint(cars[active].name.empty() ? tr("(no file named)") : cars[active].name.c_str());
    if (std::all_of(chosen.begin(), chosen.end(), [&](const std::size_t i) { return cars[i].name.empty(); })) return;
    if (!begin_rows("##car_rows")) return;
    const auto& entry = model_.document().settings(active);
    // Whether the chosen cars differ in what `get` takes from them.
    const auto differ = [&](const auto& get) {
        return std::any_of(chosen.begin(), chosen.end(), [&](const std::size_t i) { return get(model_.document().settings(i)) != get(entry); });
    };
    std::optional<ConsistCarChange> change;

    if (std::any_of(chosen.begin(), chosen.end(), [&](const std::size_t i) { return cars[i].engine; })) {
        std::size_t engines = 0, cold = 0;
        for (const auto i : chosen) {
            engines += cars[i].engine ? 1 : 0;
            cold += cars[i].engine && model_.document().settings(i).cold ? 1 : 0;
        }
        row(tr("Cold locomotive"));
        bool on = cold == engines;
        const bool mixed = cold > 0 && cold < engines;
        if (mixed) ImGui::PushItemFlag(ImGuiItemFlags_MixedValue, true);
        if (ImGui::Checkbox("##cold", &on)) change = ConsistCarChange{.cold = on};
        if (mixed) ImGui::PopItemFlag();
    }

    row(tr("Handbrake"));
    number_field("##handbrake", static_cast<double>(entry.handbrake.value_or(0.0f)), differ([](const formats::ConsistEntry& e) { return e.handbrake.value_or(0.0f); }),
                 "%.0f %%", entry.handbrake.value_or(0.0f) > 0.0f ? nullptr : tr("released"), 1.0, 0.0, 100.0, [this, chosen](const double value) {
                     // Released is what a car with no word of it is.
                     return model_.change(chosen, {.handbrake = value > 0.0 ? std::optional(static_cast<float>(value)) : std::optional<float>{}});
                 });

    row(tr("Chocks"));
    if (ImGui::BeginCombo("##chocks", differ([](const formats::ConsistEntry& e) { return e.place_drag; }) ? several : chocks_label(entry.place_drag))) {
        for (std::uint8_t chocks = 0; chocks < 4; ++chocks)
            if (ImGui::Selectable(chocks_label(chocks), entry.place_drag == chocks)) change = ConsistCarChange{.chocks = chocks};
        ImGui::EndCombo();
    }

    ImGui::EndTable();
    if (!more_open("more_car") || !begin_rows("##car_more_rows")) {
        if (change) done(model_.change(chosen, *change));
        return;
    }
    using formats::BrakeShoe;
    for (const std::size_t bogie : {std::size_t{0}, std::size_t{1}}) {
        row(bogie == 0 ? tr("Brake shoes, front bogie") : tr("Brake shoes, rear bogie"));
        const bool mixed = differ([bogie](const formats::ConsistEntry& e) { return e.shoes[bogie]; });
        if (!ImGui::BeginCombo(bogie == 0 ? "##shoes_front" : "##shoes_rear", mixed ? several : shoe_label(entry.shoes[bogie]))) continue;
        for (const auto shoe : {BrakeShoe::unknown, BrakeShoe::cast_iron, BrakeShoe::composite, BrakeShoe::disc, BrakeShoe::wood}) {
            // The file says a rear one of its own only by its name.
            if (bogie == 1 && shoe == BrakeShoe::unknown && entry.shoes[0] != BrakeShoe::unknown) continue;
            if (!ImGui::Selectable(shoe_label(shoe), entry.shoes[bogie] == shoe)) continue;
            change = ConsistCarChange{};
            (bogie == 0 ? change->shoe_front : change->shoe_rear) = shoe;
        }
        ImGui::EndCombo();
    }
    ImGui::EndTable();
    if (change) done(model_.change(chosen, *change));
}

void ConsistWindow::loads_settings() {
    const auto chosen = model_.selection();
    const auto active = model_.chosen();
    if (active >= model_.cars().size() || model_.cars()[active].name.empty()) return;
    look::section(chosen.size() == 1 ? tr("Its cargo") : trf("Cargo of car %zu", active + 1).c_str(), look::Icon::package);
    const auto shown = model_.revision();
    const auto loads = model_.document().settings(active).freight;
    const bool differ = std::any_of(chosen.begin(), chosen.end(), [&](const std::size_t i) { return !same_loads(model_.document().settings(i).freight, loads); });
    if (loads.empty()) ui::wrapped_hint(tr("No cargo of the consist's own."));
    for (std::size_t i = 0; i < loads.size() && model_.revision() == shown; ++i) load_fields(i);
    if (model_.revision() != shown) return; // the rest with the next frame

    if (!loads.empty()) {
        const auto& infos = model_.infos();
        const double limit = load_limit(model_.cargo(), model_.cars()[active], infos[active]);
        const double mass = model_.loads()[active];
        if (limit > 0.0) {
            const auto text = trf("On the car: %.1f t of %.1f t.", mass / 1000.0, limit / 1000.0);
            if (mass > limit + 0.5) warning_text(text + " " + tr("Over its limit."));
            else ui::wrapped_hint(text.c_str());
        }
    }
    if (ui::wrapped_button(tr("Add cargo..."))) {
        model_search_[0] = '\0';
        ImGui::OpenPopup("##add_load");
    }
    if (ImGui::BeginPopup("##add_load")) {
        add_load_menu();
        ImGui::EndPopup();
    }
    if (model_.revision() != shown) return;
    if (chosen.size() > 1 && differ) {
        warning_text(tr("The chosen cars' cargo differs."));
        if (ui::wrapped_button(tr("The same on all the chosen"))) return done(model_.set_loads(chosen, loads));
    }
    const bool any = std::any_of(chosen.begin(), chosen.end(), [&](const std::size_t i) { return !model_.document().settings(i).freight.empty(); });
    if (any && ui::wrapped_button(tr("Take all the cargo off"))) done(model_.set_loads(chosen, {}));
}

// What may be put on the chosen cars, by the active one: the kinds a loader
// pours into it, then the rest.
void ConsistWindow::add_load_menu() {
    const auto chosen = model_.selection();
    const auto& car = model_.cars()[model_.chosen()];
    const auto& cargo = model_.cargo();
    const auto suitable = kinds_for(cargo, car_loading(cargo, car));
    std::optional<std::string> kind, model;
    bool own_off = false;
    if (suitable.empty()) ImGui::TextDisabled("%s", tr("Loaders pour nothing into this car."));
    for (const auto* one : suitable)
        if (ImGui::Selectable((cargo_kind_name(*one) + "##" + one->id).c_str())) kind = one->id;
    ImGui::Separator();
    if (ImGui::BeginMenu(tr("Another kind"))) {
        for (const auto& one : cargo.kinds.all())
            if (std::find(suitable.begin(), suitable.end(), &one) == suitable.end())
                if (ImGui::Selectable((cargo_kind_name(one) + "##" + one.id).c_str())) kind = one.id;
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu(tr("A model from the car's folder"))) {
        model_menu(car.folder, [&](const std::string& shape) { model = shape; });
        ImGui::EndMenu();
    }
    if (ImGui::MenuItem(tr("Take the car's own cargo off"))) own_off = true;
    if (kind) done(model_.add_full_load(chosen, *kind));
    else if (model) done(model_.add_load(chosen, {.shape = *model}));
    else if (own_off) done(model_.add_load(chosen, {.remove = true}));
    if (kind || model || own_off) ImGui::CloseCurrentPopup();
}

void ConsistWindow::load_fields(const std::size_t load) {
    const auto chosen = model_.selection();
    const auto active = model_.chosen();
    const auto car = model_.cars()[active];
    const auto freight = model_.document().settings(active).freight[load];
    const auto& cargo = model_.cargo();
    // The change goes to every chosen car that has this one in its turn.
    const auto change = [this, chosen, load](const std::function<void(formats::ConsistFreight&)>& edit) {
        return model_.change_load(chosen, load, [&edit](std::size_t, formats::ConsistFreight& value) { edit(value); });
    };
    std::optional<std::string> error;
    ImGui::PushID(static_cast<int>(load));
    {
        const look::FontScope bold(look::Font::bold);
        ui::wrapped_text(trf("%zu. %s", load + 1, load_text(cargo, freight).c_str()).c_str());
    }
    const auto kind_row = [&] {
        row(tr("Kind"));
        const auto* kind = freight.cargo_type.empty() ? nullptr : cargo.kinds.find(std::string_view(freight.cargo_type));
        const auto kind_text = kind ? cargo_kind_name(*kind) : freight.cargo_type.empty() ? std::string(tr("none")) : freight.cargo_type;
        if (ImGui::BeginCombo("##kind", kind_text.c_str(), ImGuiComboFlags_HeightLarge)) {
            const auto set = [&](const std::string& id) {
                error = change([&](formats::ConsistFreight& value) {
                    value.cargo_type = id;
                    if (!id.empty()) value.cargo_object.clear();
                });
            };
            if (ImGui::Selectable(tr("none"), freight.cargo_type.empty())) set({});
            const auto suitable = kinds_for(cargo, car_loading(cargo, car));
            for (const auto* one : suitable)
                if (ImGui::Selectable((cargo_kind_name(*one) + "##" + one->id).c_str(), one == kind)) set(one->id);
            ImGui::SeparatorText(tr("Loaders do not pour these into the car"));
            for (const auto& one : cargo.kinds.all())
                if (std::find(suitable.begin(), suitable.end(), &one) == suitable.end())
                    if (ImGui::Selectable((cargo_kind_name(one) + "##" + one.id).c_str(), &one == kind)) set(one.id);
            ImGui::EndCombo();
        }
    };
    const auto model_row = [&] {
        row(tr("Model"));
        if (ImGui::BeginCombo("##model", freight.shape.empty() ? tr("none") : freight.shape.c_str(), ImGuiComboFlags_HeightLargest)) {
            const auto set = [&](const std::string& shape) {
                error = change([&](formats::ConsistFreight& value) {
                    value.shape = shape;
                    value.shape_location = 0; // the car's folder
                });
            };
            if (ImGui::Selectable(tr("none"), freight.shape.empty())) set({});
            model_menu(car.folder, set);
            ImGui::EndCombo();
        }
    };
    const auto piece_row = [&] {
        if (cargo.objects.empty() && freight.cargo_object.empty()) return;
        const auto label = [](const formats::CargoObject& object) { return object.name.empty() ? object.id : object.name + " (" + object.id + ")"; };
        std::string text = freight.cargo_object.empty() ? std::string(tr("none")) : freight.cargo_object;
        for (const auto& object : cargo.objects)
            if (core::fold_case(object.id) == core::fold_case(freight.cargo_object)) text = label(object);
        row(tr("Piece of cargo"));
        if (ImGui::BeginCombo("##object", text.c_str(), ImGuiComboFlags_HeightLarge)) {
            const auto set = [&](const std::string& id) {
                error = change([&](formats::ConsistFreight& value) {
                    value.cargo_object = id;
                    if (!id.empty()) value.cargo_type.clear();
                });
            };
            if (ImGui::Selectable(tr("none"), freight.cargo_object.empty())) set({});
            for (const auto& object : cargo.objects)
                if (ImGui::Selectable((label(object) + "##" + object.id).c_str(), core::fold_case(object.id) == core::fold_case(freight.cargo_object)))
                    set(object.id);
            ImGui::EndCombo();
        }
    };
    // What it is, by what it names first of all, and its mass; the rest
    // under "More".
    const bool piece = !freight.cargo_object.empty(), poured = !piece && !freight.cargo_type.empty();
    if (begin_rows("##load_rows")) {
        if (piece) piece_row();
        else if (poured) kind_row();
        else model_row();
        if (!freight.remove) {
            row(tr("Mass"));
            number_field("##mass", static_cast<double>(freight.mass) / 1000.0, false, tr("%.1f t"), freight.mass > 0.0f ? nullptr : tr("not given"), 0.1, 0.0, 500.0,
                         [change](const double value) { return change([&](formats::ConsistFreight& load_value) { load_value.mass = static_cast<float>(value * 1000.0); }); });
        }
        ImGui::EndTable();
    }
    if (!freight.remove && more_open("more_load") && begin_rows("##load_more_rows")) {
        if (!poured) kind_row();
        if (!piece) piece_row();
        if (piece || poured) model_row();
        row(tr("Volume"));
        number_field("##volume", static_cast<double>(freight.volume), false, tr("%.1f m³"), freight.volume > 0.0f ? nullptr : tr("not given"), 0.1, 0.0, 1000.0,
                     [change](const double value) { return change([&](formats::ConsistFreight& load_value) { load_value.volume = static_cast<float>(value); }); });
        const auto* loading = car_loading(cargo, car);
        const int areas = loading ? static_cast<int>(loading->areas.size()) : 0;
        if (areas > 0 || freight.area != 0) {
            const auto label = [](const int area) {
                return area < 0 ? std::string(tr("the piece's own place")) : area == 0 ? std::string(tr("the whole car")) : trf("place %d", area);
            };
            row(tr("Place on the car"));
            if (ImGui::BeginCombo("##area", label(freight.area).c_str())) {
                for (int area = -1; area <= areas; ++area)
                    if (ImGui::Selectable(label(area).c_str(), freight.area == area)) error = change([&](formats::ConsistFreight& value) { value.area = area; });
                ImGui::EndCombo();
            }
        }
        static constexpr const char* fields[] = {"##across", "##up", "##along"};
        const char* const captions[] = {tr("Across the car"), tr("In height"), tr("Along the car")};
        for (std::size_t axis = 0; axis < 3; ++axis) {
            row(captions[axis]);
            number_field(fields[axis], static_cast<double>(freight.position[axis]), false, tr("%.2f m"), nullptr, 0.02, -50.0, 50.0, [change, axis](const double value) {
                return change([&](formats::ConsistFreight& load_value) {
                    load_value.position[axis] = static_cast<float>(value);
                    load_value.placed = true;
                });
            });
        }
        ImGui::EndTable();
    }
    if (!freight.remove && !error) {
        const auto load_state = consist_load(cargo, car, model_.infos()[active], freight);
        if (load_state.worked) ui::wrapped_hint(tr("Loaders work it."));
        else if (!load_state.why.empty()) warning_text(trf("Loaders will not work it: %s", load_state.why.c_str()));
        else ui::wrapped_hint(tr("Fastened to the car: loaders do not touch it."));
    }
    if (ui::wrapped_button(tr("Take it off"))) error = model_.remove_load(chosen, load);
    ImGui::Spacing();
    ImGui::PopID();
    if (error) done(*error);
}

} // namespace openrts::editor
