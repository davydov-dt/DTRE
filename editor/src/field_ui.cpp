#include "field_ui.hpp"

#include <openrts/ui/text.hpp>

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include <glm/gtc/quaternion.hpp>

namespace openrts::editor {

using ui::tr;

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

// A row of the table: the label, then the value's widget the column wide.
void row_label(const std::string& label) {
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(label.c_str());
    if (ImGui::IsItemHovered() && ImGui::CalcTextSize(label.c_str()).x > ImGui::GetColumnWidth()) ImGui::SetTooltip("%s", label.c_str());
    ImGui::TableSetColumnIndex(1);
    ImGui::SetNextItemWidth(-FLT_MIN);
}

// A row opening a subtree (a structure, a list): its node in the label column.
bool row_node(const std::string& label, const std::string& note) {
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    const bool open = ImGui::TreeNodeEx(label.c_str(), ImGuiTreeNodeFlags_SpanFullWidth);
    ImGui::TableSetColumnIndex(1);
    if (!note.empty()) ImGui::TextDisabled("%s", note.c_str());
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
        if (!row_node(label, {})) return false;
        const bool changed = edit_structure(*type.structure, addresses, options, depth + 1);
        ImGui::TreePop();
        return changed;
    }
    if (type.kind == Kind::list) {
        std::vector<std::size_t> sizes;
        for (auto* address : addresses) sizes.push_back(type.size(address));
        const bool same_size = std::all_of(sizes.begin(), sizes.end(), [&](const std::size_t s) { return s == sizes[0]; });
        if (!row_node(label, ui::trf("%s items", same_size ? std::to_string(sizes[0]).c_str() : mixed))) return false;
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
                changed = edit_value(*type.element, items, "[" + std::to_string(i) + "]", {}, options, depth + 1) || changed;
                ImGui::PopID();
            }
            if (!options.read_only && type.fixed == 0) {
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(1);
                if (ImGui::SmallButton(tr("Add an item"))) {
                    if (options.before_change) options.before_change();
                    for (auto* address : addresses) type.resize(address, sizes[0] + 1);
                    changed = true;
                }
                if (sizes[0] > 0) {
                    ImGui::SameLine();
                    if (ImGui::SmallButton(tr("Remove the last"))) {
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
    row_label(label);
    ImGui::BeginDisabled(options.read_only);
    if (is_mixed) ImGui::PushItemFlag(ImGuiItemFlags_MixedValue, true);
    bool changed = false;
    const auto unit = unit_of(meta);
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
        const std::string format = is_mixed ? std::string(mixed) : "%lld" + (unit.empty() ? std::string() : " " + unit);
        if (ImGui::DragScalar("##v", ImGuiDataType_S64, &whole, 0.2f, nullptr, nullptr, format.c_str())) {
            if (meta.min) whole = (std::max)(whole, static_cast<std::int64_t>(*meta.min));
            if (meta.max) whole = (std::min)(whole, static_cast<std::int64_t>(*meta.max));
            set_all(type, addresses, whole, options);
            changed = true;
        }
        break;
    }
    case Kind::real: {
        double real = std::holds_alternative<double>(value) ? std::get<double>(value) : 0.0;
        const std::string format = is_mixed ? std::string(mixed) : "%.3f" + (unit.empty() ? std::string() : " " + unit);
        const double speed = (std::max)(std::abs(real) * 0.005, 0.01);
        const double low = meta.min.value_or(-1e300), high = meta.max.value_or(1e300);
        if (ImGui::DragScalar("##v", ImGuiDataType_Double, &real, static_cast<float>(speed), &low, &high, format.c_str())) {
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
        // A file dropped from the Assets window.
        if (type.kind == Kind::asset && !options.read_only && ImGui::BeginDragDropTarget()) {
            if (const auto* payload = ImGui::AcceptDragDropPayload("OPENRTS_ASSET")) {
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
            glm::vec3 angles = glm::degrees(glm::eulerAngles(q));
            const std::string format = is_mixed ? std::string(mixed) : std::string("%.2f°");
            if (ImGui::DragFloat3("##v", &angles.x, 0.25f, 0.0f, 0.0f, format.c_str())) {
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
            const std::string format = is_mixed ? std::string(mixed) : "%.3f" + (unit.empty() ? std::string() : " " + unit);
            const double speed = 0.01;
            if (ImGui::DragScalarN("##v", ImGuiDataType_Double, v.data(), type.arity, static_cast<float>(speed), nullptr, nullptr,
                                   format.c_str())) {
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

bool edit_members(const reflect::TypeInfo& type, const std::span<void* const> objects, const FieldOptions& options) {
    if (objects.empty()) return false;
    if (!ImGui::BeginTable("##fields", 2, ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV)) return false;
    ImGui::TableSetupColumn("##label", ImGuiTableColumnFlags_WidthStretch, 0.42f);
    ImGui::TableSetupColumn("##value", ImGuiTableColumnFlags_WidthStretch, 0.58f);
    const bool changed = edit_structure(type, objects, options, 0);
    ImGui::EndTable();
    return changed;
}

} // namespace openrts::editor
