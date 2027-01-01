// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "field_ui.hpp"

#include <openrts/editor/host.hpp>
#include <openrts/ui/layout.hpp>
#include <openrts/ui/look.hpp>
#include <openrts/ui/text.hpp>

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include <glm/gtc/quaternion.hpp>

namespace openrts::editor {

using ui::tr;
namespace look = ui::look;

namespace {

constexpr const char* mixed = "—";

std::string label_of(const reflect::Member& member) {
    if (!member.meta.label.empty()) return tr(std::string(member.meta.label).c_str());
    return member.name;
}

std::string unit_of(const reflect::Meta& meta) {
    if (meta.unit.empty()) return {};
    return tr(std::string(meta.unit).c_str());
}

bool same(const std::vector<reflect::Value>& values) {
    for (std::size_t i = 1; i < values.size(); ++i)
        if (values[i] != values[0]) return false;
    return true;
}

// Writes `value` into every address.
void set_all(const reflect::ValueType& type, std::span<void* const> addresses, const reflect::Value& value, const FieldOptions& options) {
    if (options.before_change) options.before_change();
    for (auto* address : addresses) type.set(address, value);
}

// Where the line under the last row's label starts (the screen's pixels).
ImVec2 under_label{};

// A row of the table: the label (dim; a long one wraps; a marked one's way
// back beside it, or under it), then the value's widget the column wide. The
// unit is said once, in the label ("Place, m"): the numbers stay short.
void row_label(const std::string& label, const std::string& unit = {}, const FieldOptions& options = {}) {
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    ImGui::AlignTextToFramePadding();
    ImGui::PushStyleColor(ImGuiCol_Text, options.marked ? prefab_colour : look::colour::text_dim);
    ImGui::PushTextWrapPos(0.0f);
    if (unit.empty()) ImGui::TextUnformatted(label.c_str());
    else ImGui::TextUnformatted((label + ", " + unit).c_str());
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
    if (options.marked && take_back_button()) options.take_back(*options.marked);
    under_label = ImGui::GetCursorScreenPos();
    ImGui::TableSetColumnIndex(1);
    ImGui::SetNextItemWidth(-FLT_MIN);
}

// A vector's fields after its row's label: beside the label when the value
// column has room for them in a row; in a row under the label, the table
// wide, when it has not (a narrow Inspector stays short); one under
// another only in a table too narrow even for that.
bool axes_row(double* values, const int count, const float speed, const char* format) {
    const ImGuiTable* table = ImGui::GetCurrentTable();
    const float need = look::axes_width(count);
    if (!table || table->ColumnsCount < 2 || ImGui::GetContentRegionAvail().x >= need) return look::drag_axes("##v", values, count, speed, format);
    const float right = table->Columns[1].WorkMaxX;
    if (right - under_label.x < need) return look::drag_axes("##v", values, count, speed, format);
    // The label's column again, its clip rectangle opened to the table's
    // right edge for the fields.
    ImGui::TableSetColumnIndex(0);
    ImGui::SetCursorScreenPos(under_label);
    ImRect clip(under_label, {right, under_label.y + ImGui::GetFrameHeightWithSpacing()});
    clip.ClipWithFull(table->InnerClipRect);
    ImGui::PushClipRect(clip.Min, clip.Max, false);
    ImGui::SetNextItemWidth(right - under_label.x);
    const bool changed = look::drag_axes("##v", values, count, speed, format);
    ImGui::PopClipRect();
    return changed;
}

// A row opening a subtree (a structure, a list): its node in the label
// column, its note in the value's. A name longer than the label column runs
// on over the value's, the note after it: nothing is cut off.
bool row_node(const std::string& label, const std::string& note, const FieldOptions& options) {
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    // (A marked one's way back lies on the row.)
    const ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_SpanFullWidth | (options.marked ? ImGuiTreeNodeFlags_AllowOverlap : 0);
    const auto node = [&] {
        if (options.marked) ImGui::PushStyleColor(ImGuiCol_Text, prefab_colour);
        const bool open = ImGui::TreeNodeEx(label.c_str(), flags);
        if (options.marked) ImGui::PopStyleColor();
        return open;
    };
    const ImGuiTable* table = ImGui::GetCurrentTable();
    const float need = ImGui::GetTreeNodeToLabelSpacing() + ImGui::CalcTextSize(label.c_str(), nullptr, true).x;
    if (!table || table->ColumnsCount < 2 || need <= ImGui::GetContentRegionAvail().x) {
        const bool open = node();
        ImGui::TableSetColumnIndex(1);
        if (!note.empty()) ImGui::TextDisabled("%s", note.c_str());
        if (options.marked && take_back_button(!note.empty())) options.take_back(*options.marked);
        return open;
    }
    // The label column's clip rectangle opened to the table's right edge.
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImRect clip(at, {table->Columns[1].WorkMaxX, at.y + ImGui::GetFrameHeightWithSpacing()});
    clip.ClipWithFull(table->InnerClipRect);
    ImGui::PushClipRect(clip.Min, clip.Max, false);
    const bool open = node();
    if (!note.empty()) {
        ImGui::SameLine();
        ImGui::TextDisabled("%s", note.c_str());
    }
    ImGui::PopClipRect();
    if (options.marked) {
        ImGui::TableSetColumnIndex(1);
        if (take_back_button(false)) options.take_back(*options.marked);
    }
    return open;
}

bool edit_value(const reflect::ValueType& type, std::span<void* const> addresses, const std::string& label, const reflect::Meta& meta,
                const FieldOptions& options, int depth);

// A described structure's members, each at its address in every object.
bool edit_structure(const reflect::TypeInfo& info, std::span<void* const> objects, const FieldOptions& options, const int depth) {
    bool changed = false;
    for (const auto& member : info.members) {
        if (member.property && !member.address) {
            // A property: shown, by its getter (one object's).
            if (member.type.get && member.load && objects.size() == 1) {
                const auto held = member.load(objects[0]);
                const auto value = member.type.get(held.get());
                row_label(label_of(member));
                if (const auto* text = std::get_if<std::string>(&value)) ImGui::TextUnformatted(text->c_str());
                else if (const auto* real = std::get_if<double>(&value)) ImGui::Text("%.3f", *real);
                else if (const auto* whole = std::get_if<std::int64_t>(&value)) ImGui::Text("%lld", static_cast<long long>(*whole));
                else if (const auto* on = std::get_if<bool>(&value)) ImGui::TextUnformatted(*on ? tr("yes") : tr("no"));
            }
            continue;
        }
        if (!member.address) continue;
        std::vector<void*> addresses;
        addresses.reserve(objects.size());
        for (auto* object : objects) addresses.push_back(member.address(object));
        ImGui::PushID(member.name.c_str());
        FieldOptions own = options;
        own.read_only = options.read_only || member.read_only;
        own.marked = depth == 0 && options.changed && options.take_back && options.changed(member) ? &member : nullptr;
        changed = edit_value(member.type, addresses, label_of(member), member.meta, own, depth) || changed;
        ImGui::PopID();
    }
    return changed;
}

bool edit_value(const reflect::ValueType& type, std::span<void* const> addresses, const std::string& label, const reflect::Meta& meta,
                const FieldOptions& options, const int depth) {
    using reflect::Kind;
    if (addresses.empty()) return false;
    if (type.kind == Kind::structure) {
        if (!type.structure) return false;
        if (!row_node(label, {}, options)) return false;
        const bool changed = edit_structure(*type.structure, addresses, options, depth + 1);
        ImGui::TreePop();
        return changed;
    }
    if (type.kind == Kind::list) {
        std::vector<std::size_t> sizes;
        for (auto* address : addresses) sizes.push_back(type.size(address));
        const bool same_size = std::all_of(sizes.begin(), sizes.end(), [&](const std::size_t s) { return s == sizes[0]; });
        if (!row_node(label, ui::trf("%s items", same_size ? std::to_string(sizes[0]).c_str() : mixed), options)) return false;
        FieldOptions within = options;
        within.marked = nullptr;
        bool changed = false;
        if (!same_size) {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::TextDisabled("%s", tr("The lists differ in length: one object at a time."));
        } else if (type.element) {
            for (std::size_t i = 0; i < sizes[0]; ++i) {
                std::vector<void*> items;
                for (auto* address : addresses) items.push_back(type.item(address, i));
                ImGui::PushID(static_cast<int>(i));
                changed = edit_value(*type.element, items, "[" + std::to_string(i) + "]", {}, within, depth + 1) || changed;
                ImGui::PopID();
            }
            if (!options.read_only && type.fixed == 0) {
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(1);
                if (ImGui::SmallButton(look::label(look::Icon::plus, tr("Add an item")).c_str())) {
                    if (options.before_change) options.before_change();
                    for (auto* address : addresses) type.resize(address, sizes[0] + 1);
                    changed = true;
                }
                if (sizes[0] > 0) {
                    ImGui::SameLine();
                    if (ImGui::SmallButton(look::label(look::Icon::minus, tr("Remove the last")).c_str())) {
                        if (options.before_change) options.before_change();
                        for (auto* address : addresses) type.resize(address, sizes[0] - 1);
                        changed = true;
                    }
                }
            }
        }
        ImGui::TreePop();
        return changed;
    }
    if (!type.get) return false;
    std::vector<reflect::Value> values;
    values.reserve(addresses.size());
    for (auto* address : addresses) values.push_back(type.get(address));
    const bool is_mixed = !same(values);
    const auto& value = values.front();
    const auto unit = unit_of(meta);
    // A number's unit in its label; a turn's degrees stay with its numbers.
    const bool numbers = type.kind == Kind::integer || type.kind == Kind::object || type.kind == Kind::real
                         || (type.kind == Kind::vector && !type.quaternion && !meta.colour);
    row_label(label, numbers ? unit : std::string(), options);
    ImGui::BeginDisabled(options.read_only);
    if (is_mixed) ImGui::PushItemFlag(ImGuiItemFlags_MixedValue, true);
    bool changed = false;
    switch (type.kind) {
    case Kind::boolean: {
        bool on = std::holds_alternative<bool>(value) && std::get<bool>(value);
        if (ImGui::Checkbox("##v", &on)) {
            set_all(type, addresses, on, options);
            changed = true;
        }
        break;
    }
    case Kind::integer:
    case Kind::object: {
        std::int64_t whole = std::holds_alternative<std::int64_t>(value) ? std::get<std::int64_t>(value) : 0;
        const char* format = is_mixed ? mixed : "%lld";
        if (ImGui::DragScalar("##v", ImGuiDataType_S64, &whole, 0.2f, nullptr, nullptr, format)) {
            if (meta.min) whole = (std::max)(whole, static_cast<std::int64_t>(*meta.min));
            if (meta.max) whole = (std::min)(whole, static_cast<std::int64_t>(*meta.max));
            set_all(type, addresses, whole, options);
            changed = true;
        }
        break;
    }
    case Kind::real: {
        double real = std::holds_alternative<double>(value) ? std::get<double>(value) : 0.0;
        const char* format = is_mixed ? mixed : "%.3f";
        const double speed = (std::max)(std::abs(real) * 0.005, 0.01);
        const double low = meta.min.value_or(-1e300), high = meta.max.value_or(1e300);
        if (ImGui::DragScalar("##v", ImGuiDataType_Double, &real, static_cast<float>(speed), &low, &high, format)) {
            set_all(type, addresses, real, options);
            changed = true;
        }
        break;
    }
    case Kind::text:
    case Kind::asset: {
        std::string text = std::holds_alternative<std::string>(value) ? std::get<std::string>(value) : std::string();
        if (is_mixed) text.clear();
        char buffer[512];
        std::snprintf(buffer, sizeof buffer, "%s", text.c_str());
        if (ImGui::InputTextWithHint("##v", is_mixed ? mixed : "", buffer, sizeof buffer, ImGuiInputTextFlags_EnterReturnsTrue)
            || (ImGui::IsItemDeactivatedAfterEdit())) {
            if (text != buffer) {
                set_all(type, addresses, reflect::Value{std::string(buffer)}, options);
                changed = true;
            }
        }
        // A file dropped from the Assets window (a prefab where one goes, and
        // there alone).
        if (type.kind == Kind::asset && !options.read_only && ImGui::BeginDragDropTarget()) {
            if (const auto* payload = ImGui::AcceptDragDropPayload(meta.asset == "prefab" ? "OPENRTS_PREFAB" : "OPENRTS_ASSET")) {
                const std::string path(static_cast<const char*>(payload->Data), static_cast<std::size_t>(payload->DataSize));
                set_all(type, addresses, reflect::Value{path}, options);
                changed = true;
            }
            ImGui::EndDragDropTarget();
        }
        break;
    }
    case Kind::choice: {
        std::string now = std::holds_alternative<std::string>(value) ? std::get<std::string>(value) : std::string();
        if (ImGui::BeginCombo("##v", is_mixed ? mixed : tr(now.c_str()))) {
            for (const auto& [number, name] : type.choices) {
                if (ImGui::Selectable(tr(name.c_str()), !is_mixed && name == now)) {
                    set_all(type, addresses, name, options);
                    changed = true;
                }
            }
            ImGui::EndCombo();
        }
        break;
    }
    case Kind::vector: {
        reflect::Vector v = std::holds_alternative<reflect::Vector>(value) ? std::get<reflect::Vector>(value) : reflect::Vector{};
        if (type.quaternion) {
            // Shown as angles about x, y, z (degrees).
            const glm::quat q(static_cast<float>(v[3]), static_cast<float>(v[0]), static_cast<float>(v[1]), static_cast<float>(v[2]));
            const glm::vec3 shown = glm::degrees(glm::eulerAngles(q));
            double turn[3] = {shown.x, shown.y, shown.z};
            for (auto& angle : turn)
                if (std::abs(angle) < 0.005) angle = 0.0; // no "-0.00"
            // Each axis behind its letter and colour (X Y Z), as the gizmo draws them.
            if (axes_row(turn, 3, 0.25f, is_mixed ? mixed : "%.2f°")) {
                const glm::vec3 angles{static_cast<float>(turn[0]), static_cast<float>(turn[1]), static_cast<float>(turn[2])};
                const glm::quat turned(glm::radians(angles));
                set_all(type, addresses, reflect::Vector{turned.x, turned.y, turned.z, turned.w}, options);
                changed = true;
            }
        } else if (meta.colour && (type.arity == 3 || type.arity == 4)) {
            float c[4] = {static_cast<float>(v[0]), static_cast<float>(v[1]), static_cast<float>(v[2]), static_cast<float>(v[3])};
            const bool edited = type.arity == 3 ? ImGui::ColorEdit3("##v", c, ImGuiColorEditFlags_Float | ImGuiColorEditFlags_HDR)
                                                : ImGui::ColorEdit4("##v", c, ImGuiColorEditFlags_Float | ImGuiColorEditFlags_HDR);
            if (edited) {
                set_all(type, addresses, reflect::Vector{c[0], c[1], c[2], c[3]}, options);
                changed = true;
            }
        } else {
            if (axes_row(v.data(), static_cast<int>(type.arity), 0.01f, is_mixed ? mixed : "%.3f")) {
                set_all(type, addresses, v, options);
                changed = true;
            }
        }
        break;
    }
    default:
        ImGui::TextDisabled("%s", tr("(not shown)"));
        break;
    }
    if (is_mixed) ImGui::PopItemFlag();
    ImGui::EndDisabled();
    return changed;
}

} // namespace

float take_back_width() {
    return ImGui::CalcTextSize(look::label(look::Icon::undo, tr("Revert")).c_str()).x + ImGui::GetStyle().FramePadding.x * 2.0f;
}

bool take_back_button(const bool beside) {
    if (beside) ui::same_line_if_fits(take_back_width());
    return ImGui::SmallButton(look::label(look::Icon::undo, tr("Revert")).c_str());
}

bool begin_fields(const char* id) {
    // The line between the columns only while it is dragged: the labels
    // and the fields stand in two even columns without it.
    if (!ImGui::BeginTable(id, 2, ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_NoBordersInBodyUntilResize))
        return false;
    ImGui::TableSetupColumn("##label", ImGuiTableColumnFlags_WidthStretch, 0.42f);
    ImGui::TableSetupColumn("##value", ImGuiTableColumnFlags_WidthStretch, 0.58f);
    return true;
}

void end_fields() { ImGui::EndTable(); }

void field_row(const std::string& label, const std::string& unit, const FieldOptions& options) { row_label(label, unit, options); }

bool edit_field(const reflect::Member& member, const std::span<void* const> addresses, const FieldOptions& options) {
    return edit_value(member.type, addresses, label_of(member), member.meta, options, 0);
}

bool edit_members(const reflect::TypeInfo& type, const std::span<void* const> objects, const FieldOptions& options) {
    if (objects.empty() || !begin_fields()) return false;
    const bool changed = edit_structure(type, objects, options, 0);
    end_fields();
    return changed;
}

bool file_field(const Bridge* bridge, const char* id, char* text, const std::size_t size, const char* files, const char* pattern, const ImGuiInputTextFlags flags) {
    const bool can_browse = bridge && bridge->open_files;
    const char* browse = tr("Browse...");
    const float gap = ImGui::GetStyle().ItemInnerSpacing.x;
    const float button = can_browse ? look::button_width(look::Icon::folder, browse) + gap : 0.0f;
    ImGui::SetNextItemWidth((std::max)(ImGui::GetContentRegionAvail().x - button, look::px(80.0f)));
    bool changed = ImGui::InputText(id, text, size, flags);
    if (!can_browse) return changed;
    ImGui::SameLine(0.0f, gap);
    ImGui::PushID(id);
    if (look::button(look::Icon::folder, browse))
        if (const auto chosen = bridge->open_files(files, pattern); !chosen.empty()) {
            const auto path = chosen.front().u8string();
            std::snprintf(text, size, "%s", reinterpret_cast<const char*>(path.c_str()));
            changed = true;
        }
    ImGui::PopID();
    return changed;
}

} // namespace openrts::editor
