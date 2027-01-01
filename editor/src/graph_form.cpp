// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "graph_form.hpp"

#include "field_ui.hpp"

#include <openrts/ui/layout.hpp>
#include <openrts/ui/look.hpp>
#include <openrts/ui/text.hpp>

#include <imgui_internal.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace openrts::editor {

namespace json5 = core::json5;
namespace look = ui::look;
namespace colour = ui::look::colour;
using graph::Owner;
using graph::ParameterType;
using graph::PropertyKind;
using graph::PropertyType;
using graph::Value;
using ui::tr;
using ui::trf;

namespace {

[[nodiscard]] std::string label_of(const PropertyType& type) { return type.label.empty() ? type.name : std::string(tr(type.label.c_str())); }

[[nodiscard]] const char* type_label(const ParameterType type) {
    switch (type) {
    case ParameterType::real: return tr("A number");
    case ParameterType::integer: return tr("Whole number");
    case ParameterType::boolean: return tr("Yes or no");
    case ParameterType::trigger: return tr("Trigger");
    }
    return "";
}

// A file keeps no more figures than a hand sets.
[[nodiscard]] double tidy(const double v) { return std::round(v * 10000.0) / 10000.0; }

// A property as the inspector's fields know one: its values are graph::Value.
[[nodiscard]] reflect::Member member_of(const PropertyType& type) {
    reflect::Member m;
    m.name = type.name;
    m.meta = {.label = type.label.empty() ? std::string_view(type.name) : std::string_view(type.label), .unit = type.unit, .min = type.min, .max = type.max};
    const auto of = [](const void* at) -> const Value& { return *static_cast<const Value*>(at); };
    const auto to = [](void* at) -> Value& { return *static_cast<Value*>(at); };
    switch (type.kind) {
    case PropertyKind::boolean:
        m.type.kind = reflect::Kind::boolean;
        m.type.get = [=](const void* at) { return reflect::Value(of(at).boolean); };
        m.type.set = [=](void* at, const reflect::Value& v) { return to(at) = graph::boolean(std::get<bool>(v)), true; };
        break;
    case PropertyKind::integer:
        m.type.kind = reflect::Kind::integer;
        m.type.get = [=](const void* at) { return reflect::Value(static_cast<std::int64_t>(of(at).number)); };
        m.type.set = [=](void* at, const reflect::Value& v) { return to(at) = graph::number(static_cast<double>(std::get<std::int64_t>(v))), true; };
        break;
    case PropertyKind::real:
        m.type.kind = reflect::Kind::real;
        m.type.get = [=](const void* at) { return reflect::Value(of(at).number); };
        m.type.set = [=](void* at, const reflect::Value& v) { return to(at) = graph::number(tidy(std::get<double>(v))), true; };
        break;
    case PropertyKind::choice:
        m.type.kind = reflect::Kind::choice;
        for (const auto& [value, label] : type.choices) m.type.choices.emplace_back(static_cast<std::int64_t>(m.type.choices.size()), label);
        m.type.get = [=, &type](const void* at) {
            for (const auto& [value, label] : type.choices)
                if (value == of(at).string) return reflect::Value(label);
            return reflect::Value(of(at).string);
        };
        m.type.set = [=, &type](void* at, const reflect::Value& v) {
            for (const auto& [value, label] : type.choices)
                if (label == std::get<std::string>(v)) return to(at) = graph::text(value), true;
            return false;
        };
        break;
    case PropertyKind::point:
        m.type.kind = reflect::Kind::vector;
        m.type.arity = 2;
        m.type.get = [=](const void* at) {
            const auto& items = of(at).items;
            return reflect::Value(reflect::Vector{!items.empty() ? items[0].number : 0.0, items.size() > 1 ? items[1].number : 0.0, 0.0, 0.0});
        };
        m.type.set = [=](void* at, const reflect::Value& v) {
            const auto& p = std::get<reflect::Vector>(v);
            return to(at) = graph::list({graph::number(tidy(p[0])), graph::number(tidy(p[1]))}), true;
        };
        break;
    default:
        m.type.kind = reflect::Kind::text;
        m.type.get = [=](const void* at) { return reflect::Value(of(at).string); };
        m.type.set = [=](void* at, const reflect::Value& v) { return to(at) = graph::text(std::get<std::string>(v)), true; };
        break;
    }
    return m;
}

[[nodiscard]] std::optional<Value> copied(const Value* value) { return value ? std::optional(*value) : std::nullopt; }

[[nodiscard]] Value zero_of(const PropertyType& type) {
    switch (type.kind) {
    case PropertyKind::boolean: return graph::boolean(false);
    case PropertyKind::integer:
    case PropertyKind::real: return graph::number((std::max)(type.min.value_or(0.0), 0.0));
    case PropertyKind::point: return graph::list({graph::number(0), graph::number(0)});
    case PropertyKind::texts:
    case PropertyKind::conditions:
    case PropertyKind::records: return graph::list({});
    case PropertyKind::choice: return graph::text(type.choices.empty() ? std::string() : type.choices.front().first);
    default: return graph::text("");
    }
}

// The parameters a property may name.
[[nodiscard]] std::vector<GraphName> parameters_for(const graph::Document& document, const std::vector<ParameterType>& types) {
    std::vector<GraphName> out;
    for (const auto& p : document.parameters)
        if (types.empty() || std::find(types.begin(), types.end(), p.type) != types.end()) out.push_back({p.name, type_label(p.type)});
    return out;
}

// Before an item as wide as `width`: the rest of the row.
[[nodiscard]] float room_beside(const float width) { return (std::max)(ImGui::GetContentRegionAvail().x - width - ImGui::GetStyle().ItemInnerSpacing.x, look::px(40.0f)); }

bool small_cross(const char* id) {
    return ImGui::SmallButton((std::string(look::glyph(look::Icon::close)) + id).c_str());
}
[[nodiscard]] float cross_width() { return ImGui::CalcTextSize(look::glyph(look::Icon::close)).x + ImGui::GetStyle().FramePadding.x * 2.0f; }

} // namespace

bool GraphForm::Slot::written() const noexcept {
    return std::any_of(values.begin(), values.end(), [](const std::optional<Value>& v) { return v.has_value(); });
}

// --- the undo's steps ---------------------------------------------------------------------

void GraphForm::change(const GraphFormFrame& frame, const std::string& name, const std::function<void()>& work) {
    const auto active = ImGui::GetActiveID();
    // A drag of the same item goes on in its step.
    if (held_ && held_ != active) settle(*frame.editing);
    if (!held_ && active != 0 && active == ImGui::GetItemID() && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        held_ = active;
        frame.editing->begin(name);
    }
    if (held_) {
        work();
        return;
    }
    frame.editing->begin(name);
    work();
    frame.editing->end();
}

void GraphForm::settle(graph::Editing& editing) {
    if (!held_ || ImGui::GetActiveID() == held_) return;
    held_ = 0;
    editing.end();
}

// --- the rows -----------------------------------------------------------------------------------

bool GraphForm::rows() {
    if (!table_) table_ = begin_fields("##graph_fields");
    return table_;
}

void GraphForm::no_rows() {
    if (table_) end_fields();
    table_ = false;
}

bool GraphForm::pick(const char* id, const std::string& now, const std::vector<GraphName>& names, std::string& out, const bool other) {
    bool taken = false;
    if (!ImGui::BeginCombo(id, now.c_str(), ImGuiComboFlags_HeightLarge)) return false;
    const bool searched = names.size() > 8 || other;
    if (ImGui::IsWindowAppearing()) {
        search_[0] = '\0';
        if (searched) ImGui::SetKeyboardFocusHere();
    }
    if (searched) {
        ImGui::SetNextItemWidth((std::max)(ImGui::GetContentRegionAvail().x, look::px(180.0f)));
        look::search_field("##pick_search", other ? tr("Search or a new name") : tr("Search"), search_, sizeof search_);
    }
    const auto wanted = ui::search_form(search_);
    bool any = false, same = false;
    const bool enter = searched && ImGui::IsKeyPressed(ImGuiKey_Enter, false);
    for (const auto& n : names) {
        if (!wanted.empty() && ui::search_form(n.name).find(wanted) == std::string::npos) continue;
        same = same || n.name == search_;
        ImGui::PushID(n.name.c_str());
        if (ImGui::Selectable(n.name.c_str(), n.name == now) || (enter && !any && !wanted.empty() && (!other || n.name == search_))) out = n.name, taken = true;
        if (!n.note.empty()) look::row_note(n.note.c_str());
        ImGui::PopID();
        any = true;
    }
    if (other && search_[0] && !same) {
        if (ImGui::Selectable(trf("Take \"%s\"", search_).c_str()) || (enter && !taken)) out = search_, taken = true;
        any = true;
    }
    if (!any) look::hint(tr("Nothing found."));
    if (taken) ImGui::CloseCurrentPopup();
    ImGui::EndCombo();
    return taken;
}

void GraphForm::name_field(const GraphFormFrame& frame, const char* id, const std::string& now, const std::function<std::string(const std::string&)>& rename, const bool focus) {
    char buffer[160];
    std::snprintf(buffer, sizeof buffer, "%s", now.c_str());
    if (focus) ImGui::SetKeyboardFocusHere();
    ImGui::BeginDisabled(frame.read_only);
    const bool enter = ImGui::InputText(id, buffer, sizeof buffer, ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
    if ((enter || ImGui::IsItemDeactivatedAfterEdit()) && now != buffer)
        if (const auto error = rename(buffer); !error.empty()) look::toast(look::Icon::warning, error, look::Tone::warn, 4.0f);
    ImGui::EndDisabled();
}

void GraphForm::properties(const GraphFormFrame& frame, const std::vector<PropertyType>& types, const std::vector<Owner>& owners) {
    auto& editing = *frame.editing;
    for (const auto& type : types) {
        if (type.kind == PropertyKind::records) continue; // the document's: with the parameters
        Slot slot;
        for (const auto& owner : owners) {
            const auto* all = editing.properties(owner);
            slot.values.push_back(copied(all ? all->find(type.name) : nullptr));
        }
        slot.set = [&](const Value& value) { editing.set(owners, type.name, value); };
        slot.unset = [&] { editing.unset(owners, type.name); };
        row(frame, type, slot);
    }
}

// (The table is begun and ended outside the row's id.)
void GraphForm::row(const GraphFormFrame& frame, const PropertyType& type, const Slot& slot) {
    if (type.kind == PropertyKind::conditions || type.kind == PropertyKind::texts) no_rows();
    else if (!rows()) return;
    ImGui::PushID(type.name.c_str());
    property(frame, type, slot);
    ImGui::PopID();
}

void GraphForm::property(const GraphFormFrame& frame, const PropertyType& type, const Slot& slot) {
    const auto label = label_of(type);
    switch (type.kind) {
    case PropertyKind::conditions: return conditions(frame, slot, label);
    case PropertyKind::texts: return texts(frame, type, slot, label);
    case PropertyKind::parameter:
    case PropertyKind::node:
    case PropertyKind::reference:
    case PropertyKind::entry: return names(frame, type, slot, label);
    default: break;
    }
    if (type.or_parameter) return number_or_parameter(frame, type, slot, label);
    if (type.kind == PropertyKind::text && !type.refers.empty()) return names(frame, type, slot, label);
    if (!rows()) return;
    const auto member = member_of(type);
    const bool written = slot.written();
    FieldOptions options{.read_only = frame.read_only};
    bool back = false;
    if (written && !type.required && !frame.read_only) options.marked = &member, options.take_back = [&](const reflect::Member&) { back = true; };
    // Nothing is written and there is nothing it is without it.
    const bool nothing = type.otherwise.kind == json5::Kind::null;
    if (nothing && type.kind == PropertyKind::boolean) {
        field_row(label, {}, {.read_only = frame.read_only});
        const char* now = !written ? tr("As it is by itself") : !slot.first() ? "" : slot.first()->boolean ? tr("yes") : tr("no");
        ImGui::BeginDisabled(frame.read_only);
        if (ImGui::BeginCombo("##v", now)) {
            if (ImGui::Selectable(tr("As it is by itself"), !written) && written) change(frame, label, slot.unset);
            if (ImGui::Selectable(tr("yes"), false)) change(frame, label, [&] { slot.set(graph::boolean(true)); });
            if (ImGui::Selectable(tr("no"), false)) change(frame, label, [&] { slot.set(graph::boolean(false)); });
            ImGui::EndCombo();
        }
        ImGui::EndDisabled();
        return;
    }
    if (nothing && !written && type.kind != PropertyKind::text) {
        field_row(label, {}, {.read_only = frame.read_only});
        ImGui::BeginDisabled(frame.read_only);
        if (ImGui::Button(look::label(look::Icon::plus, tr("Set it")).c_str(), {-FLT_MIN, 0.0f})) change(frame, label, [&] { slot.set(zero_of(type)); });
        ImGui::EndDisabled();
        return;
    }
    std::vector<Value> cells;
    std::vector<void*> addresses;
    for (const auto& v : slot.values) cells.push_back(v ? *v : nothing ? zero_of(type) : type.otherwise);
    for (auto& c : cells) addresses.push_back(&c);
    if (edit_field(member, addresses, options)) change(frame, label, [&] { slot.set(cells.front()); });
    if (back) change(frame, label, slot.unset);
}

// A number, or the name of a parameter whose value it takes.
void GraphForm::number_or_parameter(const GraphFormFrame& frame, const PropertyType& type, const Slot& slot, const std::string& label) {
    if (!rows()) return;
    const auto* now = slot.first();
    const bool named = now && now->is_string();
    const auto member = member_of(type);
    const bool written = slot.written();
    FieldOptions options{.read_only = frame.read_only};
    bool back = false;
    if (written && !type.required && !frame.read_only) options.marked = &member, options.take_back = [&](const reflect::Member&) { back = true; };
    if (!named) {
        Value cell = now ? *now : type.otherwise.kind == json5::Kind::null ? zero_of(type) : type.otherwise;
        void* address = &cell;
        if (edit_field(member, {&address, 1}, options)) change(frame, label, [&] { slot.set(cell); });
    } else {
        field_row(label, {}, options);
    }
    ImGui::BeginDisabled(frame.read_only);
    ImGui::SetNextItemWidth(-FLT_MIN);
    const auto parameters = parameters_for(frame.editing->document(), type.parameters);
    if (ImGui::BeginCombo("##from", named ? trf("Parameter: %s", now->string.c_str()).c_str() : tr("A number of its own"))) {
        if (ImGui::Selectable(tr("A number of its own"), !named) && named) change(frame, label, [&] { slot.set(type.otherwise.is_number() ? type.otherwise : zero_of(type)); });
        for (const auto& p : parameters) {
            if (ImGui::Selectable(p.name.c_str(), named && now->string == p.name)) change(frame, label, [&] { slot.set(graph::text(p.name)); });
            look::row_note(p.note.c_str());
        }
        if (parameters.empty()) look::hint(tr("The graph has no such parameters."));
        ImGui::EndCombo();
    }
    ImGui::EndDisabled();
    if (back) change(frame, label, slot.unset);
}

// One of the names there are: a parameter, a node, a record, a thing outside.
void GraphForm::names(const GraphFormFrame& frame, const PropertyType& type, const Slot& slot, const std::string& label) {
    if (!rows()) return;
    auto& editing = *frame.editing;
    std::vector<GraphName> all;
    bool other = false;
    std::string none = tr("not chosen");
    switch (type.kind) {
    case PropertyKind::parameter: all = parameters_for(editing.document(), type.parameters); break;
    case PropertyKind::node: {
        // One of those inside whose property it is: the chosen node, or the
        // one the canvas shows the inside of.
        const auto* chosen = of_chosen_ && !editing.choice().nodes.empty() ? editing.node(editing.choice().nodes.front()) : nullptr;
        const auto& nodes = chosen ? chosen->nodes : editing.nodes();
        for (const auto& n : nodes) all.push_back({n.id, {}});
        if (!nodes.empty()) none = trf("the first: %s", nodes.front().id.c_str());
        break;
    }
    case PropertyKind::entry:
        if (const auto* records = editing.document().properties.find(type.refers); records && records->is_array())
            for (const auto& record : records->items)
                if (const auto* name = record.find("name"); name && name->is_string()) all.push_back({name->string, {}});
        none = tr("none");
        break;
    default:
        if (frame.companion) all = frame.companion->names(type.refers);
        other = true;
        if (!type.required) none = tr("none");
        break;
    }
    const auto* now = slot.first();
    const bool mixed = std::any_of(slot.values.begin(), slot.values.end(), [&](const std::optional<Value>& v) { return v.has_value() != (now != nullptr) || (v && v->string != now->string); });
    const bool written = slot.written();
    const auto member = member_of(type);
    FieldOptions options{.read_only = frame.read_only};
    bool back = false;
    if (written && !type.required && !frame.read_only) options.marked = &member, options.take_back = [&](const reflect::Member&) { back = true; };
    field_row(label, {}, options);
    ImGui::BeginDisabled(frame.read_only);
    std::string taken;
    const bool known = !now || all.empty() || std::any_of(all.begin(), all.end(), [&](const GraphName& n) { return n.name == now->string; });
    if (!known) ImGui::PushStyleColor(ImGuiCol_Text, colour::warn);
    const bool picked = pick("##v", mixed ? "\xE2\x80\x94" : now && !now->string.empty() ? now->string : none, all, taken, other);
    if (!known) ImGui::PopStyleColor();
    if (picked) change(frame, label, [&] { slot.set(graph::text(taken)); });
    ImGui::EndDisabled();
    if (type.kind == PropertyKind::parameter && all.empty()) look::hint(tr("The graph has no such parameters."));
    if (back) change(frame, label, slot.unset);
}

void GraphForm::conditions(const GraphFormFrame& frame, const Slot& slot, const std::string& label) {
    no_rows();
    auto& editing = *frame.editing;
    const auto id = ImGui::GetID("##as_text");
    bool& as_text = as_text_[id];
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s", label.c_str());
    const auto* now = slot.first();
    const bool one = std::all_of(slot.values.begin(), slot.values.end(), [&](const std::optional<Value>& v) { return (!v && !now) || (v && now && graph::same(*v, *now)); });
    if (!one) {
        look::hint(tr("They differ: choose one."));
        return;
    }
    const char* mode = as_text ? tr("As a list") : tr("As text");
    ui::same_line_if_fits(look::button_width(look::Icon::none, mode, {.quiet = true}));
    if (look::button(look::Icon::none, mode, {.quiet = true})) as_text = !as_text;
    std::vector<std::string> lines;
    if (now)
        for (const auto& item : now->items) lines.push_back(item.string);
    const auto put = [&](const std::vector<std::string>& all) {
        std::vector<Value> items;
        for (const auto& line : all)
            if (!line.empty()) items.push_back(graph::text(line));
        change(frame, label, [&] { items.empty() ? slot.unset() : slot.set(graph::list(std::move(items))); });
    };
    ImGui::BeginDisabled(frame.read_only);
    if (as_text) {
        std::string all;
        for (const auto& line : lines) all += line + "\n";
        char buffer[2048];
        std::snprintf(buffer, sizeof buffer, "%s", all.c_str());
        ImGui::InputTextMultiline("##lines", buffer, sizeof buffer, {-FLT_MIN, ImGui::GetTextLineHeight() * (std::max)(4.0f, static_cast<float>(lines.size()) + 2.0f)});
        if (ImGui::IsItemDeactivatedAfterEdit() && all != buffer) {
            std::vector<std::string> typed;
            std::string_view rest(buffer);
            while (!rest.empty()) {
                const auto end = rest.find('\n');
                auto line = rest.substr(0, end);
                while (!line.empty() && (line.back() == ' ' || line.back() == '\r')) line.remove_suffix(1);
                while (!line.empty() && line.front() == ' ') line.remove_prefix(1);
                typed.emplace_back(line);
                rest = end == std::string_view::npos ? std::string_view() : rest.substr(end + 1);
            }
            put(typed);
        }
        look::hint(tr("One in a line: speed > 0.2, seated, !seated"));
        ImGui::EndDisabled();
        return;
    }
    const float gap = ImGui::GetStyle().ItemInnerSpacing.x;
    for (std::size_t i = 0; i < lines.size(); ++i) {
        ImGui::PushID(static_cast<int>(i));
        std::string error;
        auto condition = graph::read_condition(lines[i], error);
        const auto write = [&](const graph::Condition& c) {
            auto all = lines;
            all[i] = graph::write_condition(c);
            put(all);
        };
        const float cross = cross_width() + gap;
        if (!condition) {
            // Not to be understood: as it is written, to be set right.
            char buffer[256];
            std::snprintf(buffer, sizeof buffer, "%s", lines[i].c_str());
            ImGui::PushStyleColor(ImGuiCol_Text, colour::bad);
            ImGui::SetNextItemWidth(room_beside(cross));
            ImGui::InputText("##raw", buffer, sizeof buffer);
            ImGui::PopStyleColor();
            if (ImGui::IsItemDeactivatedAfterEdit() && lines[i] != buffer) {
                auto all = lines;
                all[i] = buffer;
                put(all);
            }
        } else {
            const auto* parameter = editing.document().parameter(condition->parameter);
            const bool numbers = parameter ? parameter->type == ParameterType::real || parameter->type == ParameterType::integer
                                           : condition->is != graph::Comparison::is_set && condition->is != graph::Comparison::not_set;
            const bool trigger = parameter && parameter->type == ParameterType::trigger;
            const float room = ImGui::GetContentRegionAvail().x - cross;
            const float sign = numbers ? look::px(58.0f) : trigger ? 0.0f : look::px(74.0f), value = numbers ? (std::max)(room * 0.26f, look::px(56.0f)) : 0.0f;
            ImGui::SetNextItemWidth((std::max)(room - sign - value - (sign > 0.0f ? gap : 0.0f) - (value > 0.0f ? gap : 0.0f), look::px(70.0f)));
            std::string taken;
            if (!parameter) ImGui::PushStyleColor(ImGuiCol_Text, colour::warn);
            const bool picked = pick("##parameter", condition->parameter, parameters_for(editing.document(), {}), taken, false);
            if (!parameter) ImGui::PopStyleColor();
            if (picked) {
                auto c = *condition;
                c.parameter = taken;
                const auto* other = editing.document().parameter(taken);
                const bool number = other && (other->type == ParameterType::real || other->type == ParameterType::integer);
                const bool was = c.is != graph::Comparison::is_set && c.is != graph::Comparison::not_set;
                if (number && !was) c.is = graph::Comparison::greater;
                if (!number && was) c.is = graph::Comparison::is_set;
                write(c);
            }
            if (numbers) {
                ImGui::SameLine(0.0f, gap);
                ImGui::SetNextItemWidth(sign);
                if (ImGui::BeginCombo("##sign", std::string(graph::sign_of(condition->is)).c_str(), ImGuiComboFlags_NoArrowButton)) {
                    for (const auto is : {graph::Comparison::greater, graph::Comparison::greater_or_equal, graph::Comparison::less, graph::Comparison::less_or_equal, graph::Comparison::equal,
                                          graph::Comparison::not_equal})
                        if (ImGui::Selectable(std::string(graph::sign_of(is)).c_str(), is == condition->is)) {
                            auto c = *condition;
                            c.is = is;
                            write(c);
                        }
                    ImGui::EndCombo();
                }
                ImGui::SameLine(0.0f, gap);
                ImGui::SetNextItemWidth(value);
                double v = condition->value;
                const float speed = static_cast<float>((std::max)(std::abs(v) * 0.005, 0.01));
                const bool whole = parameter && parameter->type == ParameterType::integer;
                if (ImGui::DragScalar("##value", ImGuiDataType_Double, &v, whole ? 0.05f : speed, nullptr, nullptr, whole ? "%.0f" : "%.3g")) {
                    auto c = *condition;
                    c.value = whole ? std::round(v) : tidy(v);
                    write(c);
                }
            } else if (!trigger) {
                ImGui::SameLine(0.0f, gap);
                ImGui::SetNextItemWidth(sign);
                const bool no = condition->is == graph::Comparison::not_set;
                if (ImGui::BeginCombo("##is", no ? tr("no") : tr("yes"), ImGuiComboFlags_NoArrowButton)) {
                    for (const bool set : {true, false})
                        if (ImGui::Selectable(set ? tr("yes") : tr("no"), set != no)) {
                            auto c = *condition;
                            c.is = set ? graph::Comparison::is_set : graph::Comparison::not_set;
                            write(c);
                        }
                    ImGui::EndCombo();
                }
            }
        }
        ImGui::SameLine(0.0f, gap);
        if (small_cross("##away")) {
            auto all = lines;
            all.erase(all.begin() + static_cast<std::ptrdiff_t>(i));
            put(all);
            ImGui::PopID();
            break; // (the lines are others now)
        }
        ImGui::PopID();
    }
    if (lines.empty()) look::hint(tr("None: always."));
    const auto& parameters = editing.document().parameters;
    if (look::button(look::Icon::plus, tr("Condition"), {.enabled = !parameters.empty()})) {
        const auto& p = parameters.front();
        auto all = lines;
        const bool number = p.type == ParameterType::real || p.type == ParameterType::integer;
        all.push_back(graph::write_condition({.parameter = p.name, .is = number ? graph::Comparison::greater : graph::Comparison::is_set}));
        put(all);
    }
    if (parameters.empty()) look::hint(tr("A condition is of a parameter: add one first."));
    ImGui::EndDisabled();
}

void GraphForm::texts(const GraphFormFrame& frame, const PropertyType& type, const Slot& slot, const std::string& label) {
    no_rows();
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s", label.c_str());
    const auto* now = slot.first();
    std::vector<Value> items;
    if (now) items = now->items;
    const auto known = frame.companion ? frame.companion->names(type.refers) : std::vector<GraphName>{};
    const auto put = [&](std::vector<Value> all) { change(frame, label, [&] { all.empty() && !type.required ? slot.unset() : slot.set(graph::list(std::move(all))); }); };
    ImGui::BeginDisabled(frame.read_only);
    const float gap = ImGui::GetStyle().ItemInnerSpacing.x;
    for (std::size_t i = 0; i < items.size(); ++i) {
        ImGui::PushID(static_cast<int>(i));
        ImGui::SetNextItemWidth(room_beside(cross_width() + gap));
        std::string taken;
        const bool there = known.empty() || std::any_of(known.begin(), known.end(), [&](const GraphName& n) { return n.name == items[i].string; });
        if (!there) ImGui::PushStyleColor(ImGuiCol_Text, colour::warn);
        const bool picked = pick("##text", items[i].string, known, taken, true);
        if (!there) ImGui::PopStyleColor();
        if (picked) {
            auto all = items;
            all[i] = graph::text(taken);
            put(std::move(all));
        }
        ImGui::SameLine(0.0f, gap);
        const bool away = small_cross("##away");
        ImGui::PopID();
        if (away) {
            auto all = items;
            all.erase(all.begin() + static_cast<std::ptrdiff_t>(i));
            put(std::move(all));
            break;
        }
    }
    ImGui::SetNextItemWidth(-FLT_MIN);
    std::string added;
    if (pick("##add", tr("Add..."), known, added, true)) {
        auto all = items;
        all.push_back(graph::text(added));
        put(std::move(all));
    }
    ImGui::EndDisabled();
}

// --- what is chosen --------------------------------------------------------------------------------

void GraphForm::problems(const GraphFormFrame& frame, const std::string& inside, const std::string& node, const std::optional<std::size_t> link) {
    if (!frame.messages) return;
    for (const auto& m : *frame.messages) {
        const auto place = graph::place_of(frame.editing->document(), m.where);
        if (place.inside != inside || place.node != node || place.link != link) continue;
        const bool error = m.severity == graph::Message::Severity::error;
        look::note(error ? look::Icon::error : look::Icon::warning, m.text.c_str(), error ? look::Tone::bad : look::Tone::warn);
    }
}

void GraphForm::node(const GraphFormFrame& frame) {
    auto& editing = *frame.editing;
    const auto owners = editing.owners();
    const auto& choice = editing.choice();
    if (owners.empty()) {
        look::section(trf("Nodes chosen: %zu", choice.nodes.size()).c_str());
        look::hint(tr("Of different kinds: their properties show one kind at a time."));
        return;
    }
    const auto& outer = editing.outer();
    const auto* one = editing.node(choice.nodes.front());
    const auto* kind = editing.schema().node(one->kind);
    const bool single = choice.nodes.size() == 1;
    const auto title = kind ? std::string(tr(kind->label.c_str())) : trf("Unknown kind: %s", one->kind.c_str());
    look::section((single ? title : title + ": " + std::to_string(choice.nodes.size())).c_str(), kind && frame.companion ? frame.companion->icon(*kind) : look::Icon::help);
    if (single) {
        problems(frame, editing.inside(), one->id, std::nullopt);
        if (rows()) {
            field_row(tr("Name"), {}, {});
            name_field(frame, "##id", one->id, [&](const std::string& to) { return editing.rename(editing.choice().nodes.front(), to); }, std::exchange(name_focus_, false));
            field_row(tr("Note"), {}, {});
            // (The node may be another one after the name was changed.)
            if (const auto* now = editing.node(editing.choice().nodes.front()))
                name_field(frame, "##note", now->note, [&](const std::string& to) {
                    editing.set_note({.what = Owner::What::node, .node = editing.choice().nodes.front()}, to);
                    return std::string();
                });
        }
        if (kind && !kind->contains.empty()) {
            no_rows();
            const auto* now = editing.node(editing.choice().nodes.front());
            if (now && look::button(look::Icon::chevron_right, trf("Open what is inside (%zu)", now->nodes.size()).c_str(), {.width = -FLT_MIN})) (void)editing.enter(editing.path_of(now->id));
        }
    }
    const auto now = editing.owners(); // renamed: by its new name
    if (now.empty() || now.front().what != Owner::What::node) {
        no_rows();
        return;
    }
    no_rows();
    if (kind) {
        ImGui::PushID("own");
        properties(frame, kind->properties, now);
        no_rows();
        ImGui::PopID();
    }
    std::vector<PropertyType> given;
    for (const auto& p : outer.child_properties)
        if (!kind || std::none_of(kind->properties.begin(), kind->properties.end(), [&](const PropertyType& own) { return own.name == p.name; })) given.push_back(p);
    if (!given.empty()) {
        no_rows();
        look::section(tr(outer.label.c_str()));
        ImGui::PushID("given");
        // (The rows keep the types' addresses: they are the schema's.)
        for (const auto& p : outer.child_properties)
            if (std::any_of(given.begin(), given.end(), [&](const PropertyType& g) { return g.name == p.name; })) {
                Slot slot;
                for (const auto& owner : now) slot.values.push_back(copied(editing.properties(owner)->find(p.name)));
                slot.set = [&](const Value& value) { editing.set(now, p.name, value); };
                slot.unset = [&] { editing.unset(now, p.name); };
                row(frame, p, slot);
            }
        no_rows();
        ImGui::PopID();
    }
    no_rows();
    if (single && frame.companion)
        if (const auto* last = editing.choice().nodes.empty() ? nullptr : editing.node(editing.choice().nodes.front())) frame.companion->draw_facts(editing.path_of(last->id), *last);
}

void GraphForm::link(const GraphFormFrame& frame) {
    auto& editing = *frame.editing;
    const auto& choice = editing.choice();
    const auto& kind = *editing.outer().links;
    const auto owners = editing.owners();
    if (choice.links.size() == 1) {
        const auto& l = editing.links()[choice.links.front()];
        look::section(tr(kind.label.c_str()));
        const auto shown = [](const std::string& id, const std::string& pin) { return (id == graph::any_node ? std::string(tr("From any")) : id) + (pin.empty() ? "" : "." + pin); };
        ui::wrapped_text((shown(l.from, l.from_pin) + " " + look::glyph(look::Icon::chevron_right) + " " + shown(l.to, l.to_pin)).c_str());
        problems(frame, editing.inside(), "", choice.links.front());
        if (rows()) {
            field_row(tr("Note"), {}, {});
            name_field(frame, "##note", l.note, [&](const std::string& to) {
                editing.set_note(owners.front(), to);
                return std::string();
            });
        }
    } else {
        look::section((std::string(tr(kind.label.c_str())) + ": " + std::to_string(choice.links.size())).c_str());
    }
    properties(frame, kind.properties, owners);
    no_rows();
}

// Nothing is chosen: the open graph itself.
void GraphForm::outer(const GraphFormFrame& frame) {
    auto& editing = *frame.editing;
    const auto& schema = editing.schema();
    if (editing.inside().empty()) {
        look::section(tr("The whole graph"), look::Icon::graph);
        if (rows()) {
            field_row(tr("Its name"), {}, {});
            name_field(frame, "##label", editing.document().label, [&](const std::string& to) {
                editing.set_label(to);
                return std::string();
            });
        }
        properties(frame, schema.properties, {Owner{}});
        no_rows();
        // (What is wrong with it as a whole.)
        if (frame.messages)
            for (const auto& m : *frame.messages) {
                const auto place = graph::place_of(editing.document(), m.where);
                if (!place.inside.empty() || !place.node.empty() || place.link || !place.parameter.empty()) continue;
                const bool error = m.severity == graph::Message::Severity::error;
                look::note(error ? look::Icon::error : look::Icon::warning, m.shown().c_str(), error ? look::Tone::bad : look::Tone::warn);
            }
    } else {
        look::section(editing.inside().c_str(), look::Icon::graph);
        look::hint(tr(editing.outer().label.c_str()));
        ImGui::PushID("outer");
        properties(frame, editing.outer().properties, {Owner{.what = Owner::What::outer}});
        no_rows();
        ImGui::PopID();
    }
    if (!frame.read_only) look::hint(tr("Choose a node or a link: its properties show here."));
}

void GraphForm::draw_chosen(const GraphFormFrame& frame) {
    auto& editing = *frame.editing;
    ImGui::PushID("chosen");
    const auto& choice = editing.choice();
    if (!choice.nodes.empty()) of_chosen_ = true, node(frame), of_chosen_ = false;
    else if (!choice.links.empty() && editing.outer().links) link(frame);
    else outer(frame);
    no_rows();
    ImGui::PopID();
}

// --- the parameters -------------------------------------------------------------------------------------

void GraphForm::parameter(const GraphFormFrame& frame, const graph::Parameter& shown) {
    auto& editing = *frame.editing;
    const auto p = shown; // (a change below makes another one in its place)
    ImGui::PushID(p.name.c_str());
    const bool open = parameter_ == p.name;
    if (open && std::exchange(parameter_scroll_, false)) ImGui::SetScrollHereY(0.2f);
    // Its name opens its settings.
    const auto text = std::string(look::glyph(open ? look::Icon::chevron_down : look::Icon::chevron_right)) + " " + p.name;
    if (ImGui::Selectable((text + "##open").c_str(), open)) parameter_ = open ? std::string() : p.name;
    look::row_note(p.label.empty() ? type_label(p.type) : p.label.c_str());
    if (frame.companion && frame.companion->has_preview()) {
        ImGui::SetNextItemWidth(-FLT_MIN);
        frame.companion->draw_parameter(p);
    }
    if (open) {
        auto to = p;
        bool other = false;
        const bool number = p.type == ParameterType::real || p.type == ParameterType::integer;
        if (begin_fields("##parameter")) {
            field_row(tr("Name"), {}, {});
            name_field(frame, "##name", p.name, [&](const std::string& name) {
                auto error = editing.rename_parameter(p.name, name);
                if (error.empty()) parameter_ = name;
                return error;
            });
            ImGui::BeginDisabled(frame.read_only);
            field_row(tr("Type"), {}, {});
            if (ImGui::BeginCombo("##type", type_label(p.type))) {
                for (const auto type : editing.schema().parameters)
                    if (ImGui::Selectable(type_label(type), type == p.type) && type != p.type) to.type = type, other = true;
                ImGui::EndCombo();
            }
            const auto real = [&](const char* id, double& value) {
                const float speed = static_cast<float>((std::max)(std::abs(value) * 0.005, 0.01));
                if (!ImGui::DragScalar(id, ImGuiDataType_Double, &value, p.type == ParameterType::integer ? 0.05f : speed, nullptr, nullptr, p.type == ParameterType::integer ? "%.0f" : "%.3f")) return false;
                value = p.type == ParameterType::integer ? std::round(value) : tidy(value);
                return true;
            };
            if (p.type == ParameterType::boolean) {
                field_row(tr("At first"), {}, {});
                bool on = p.otherwise != 0.0;
                if (ImGui::Checkbox("##otherwise", &on)) to.otherwise = on ? 1.0 : 0.0, other = true;
            } else if (number) {
                field_row(tr("At first"), p.unit.empty() ? std::string() : std::string(tr(p.unit.c_str())), {});
                if (real("##otherwise", to.otherwise)) other = true;
                if (other) change(frame, tr("At first"), [&] { (void)editing.set_parameter(p.name, to); }), other = false;
                const auto limit = [&](const char* label, const char* id, std::optional<double>& value, const double first) {
                    field_row(label, {}, {});
                    if (!value) {
                        if (ImGui::Button((look::label(look::Icon::plus, tr("Set it")) + id).c_str(), {-FLT_MIN, 0.0f})) value = first, other = true;
                        return;
                    }
                    ImGui::SetNextItemWidth(room_beside(cross_width()));
                    if (real(id, *value)) change(frame, label, [&] {
                        if (const auto error = editing.set_parameter(p.name, to); !error.empty()) look::toast(look::Icon::warning, error, look::Tone::warn, 2.6f, "graph_limit");
                    });
                    ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
                    if (small_cross(id)) value.reset(), other = true;
                };
                limit(tr("Not below"), "##min", to.min, (std::min)(p.otherwise, 0.0));
                limit(tr("Not above"), "##max", to.max, (std::max)(p.otherwise, 1.0));
                field_row(tr("Unit"), {}, {});
                name_field(frame, "##unit", p.unit, [&](const std::string& unit) {
                    to.unit = unit;
                    return editing.set_parameter(p.name, to);
                });
            }
            field_row(tr("What it is"), {}, {});
            name_field(frame, "##label", p.label, [&](const std::string& label) {
                to.label = label;
                return editing.set_parameter(p.name, to);
            });
            ImGui::EndDisabled();
            end_fields();
        }
        if (other)
            if (const auto error = editing.set_parameter(p.name, to); !error.empty()) look::toast(look::Icon::warning, error, look::Tone::warn);
        const auto uses = graph::uses_of_parameter(editing.document(), editing.schema(), p.name);
        look::hint(uses == 0 ? std::string(tr("Used nowhere.")).c_str() : trf("Used in places: %zu.", uses).c_str());
        ImGui::BeginDisabled(frame.read_only);
        if (look::button(look::Icon::none, tr("Higher in the list"))) editing.shift_parameter(p.name, false);
        ui::same_line_if_fits(look::button_width(look::Icon::none, tr("Lower in the list")));
        if (look::button(look::Icon::none, tr("Lower in the list"))) editing.shift_parameter(p.name, true);
        ui::same_line_if_fits(look::button_width(look::Icon::trash, tr("Delete")));
        if (look::button(look::Icon::trash, tr("Delete"))) {
            (void)editing.erase_parameter(p.name);
            parameter_.clear();
        }
        ImGui::EndDisabled();
        ImGui::Spacing();
    }
    ImGui::PopID();
}

void GraphForm::records(const GraphFormFrame& frame, const PropertyType& type) {
    auto& editing = *frame.editing;
    ImGui::PushID(type.name.c_str());
    look::section(label_of(type).c_str());
    std::vector<std::string> all;
    if (const auto* now = editing.document().properties.find(type.name); now && now->is_array())
        for (const auto& record : now->items) {
            const auto* name = record.find("name");
            all.push_back(name && name->is_string() ? name->string : std::string());
        }
    for (const auto& name : all) {
        ImGui::PushID(name.c_str());
        const auto uses = graph::uses_of_entry(editing.document(), editing.schema(), type.name, name);
        if (ImGui::TreeNodeEx(name.c_str(), ImGuiTreeNodeFlags_SpanAvailWidth)) {
            if (rows()) {
                field_row(tr("Name"), {}, {});
                name_field(frame, "##name", name, [&](const std::string& to) { return editing.rename_record(type.name, name, to); });
            }
            for (const auto& field : type.fields) {
                if (field.name == "name") continue;
                // (As it is now: a row above may have changed it.)
                const auto* now = editing.document().properties.find(type.name);
                const Value* record = nullptr;
                if (now)
                    for (const auto& r : now->items)
                        if (const auto* own = r.find("name"); own && own->string == name) record = &r;
                if (!record) break;
                Slot slot{.values = {copied(record->find(field.name))},
                          .set = [&](const Value& value) { (void)editing.set_record(type.name, name, field.name, value); },
                          .unset = [&] { (void)editing.set_record(type.name, name, field.name, std::nullopt); }};
                row(frame, field, slot);
            }
            no_rows();
            look::hint(uses == 0 ? std::string(tr("Used nowhere.")).c_str() : trf("Used in places: %zu.", uses).c_str());
            if (look::button(look::Icon::trash, tr("Delete"), {.enabled = !frame.read_only})) (void)editing.erase_record(type.name, name);
            ImGui::TreePop();
        }
        ImGui::PopID();
    }
    if (all.empty()) look::hint(tr("None."));
    if (look::button(look::Icon::plus, tr("Add"), {.enabled = !frame.read_only})) {
        std::string name;
        (void)editing.add_record(type.name, {}, name);
    }
    ImGui::PopID();
}

void GraphForm::draw_parameters(const GraphFormFrame& frame) {
    auto& editing = *frame.editing;
    ImGui::PushID("parameters");
    look::section(tr("Parameters"), look::Icon::sliders);
    // (A copy: they may be moved and renamed as they are drawn.)
    const auto all = editing.document().parameters;
    for (const auto& p : all) parameter(frame, p);
    if (all.empty()) look::hint(tr("None yet. The game sets them: the graph goes by them."));
    if (look::button(look::Icon::plus, tr("Parameter"), {.enabled = !frame.read_only, .menu = true})) ImGui::OpenPopup("##new_parameter");
    if (ImGui::BeginPopup("##new_parameter")) {
        for (const auto type : editing.schema().parameters)
            if (ImGui::MenuItem(type_label(type))) {
                std::string name;
                if (const auto error = editing.add_parameter(type, {}, name); error.empty()) open_parameter(name);
                else look::toast(look::Icon::warning, error, look::Tone::warn);
            }
        ImGui::EndPopup();
    }
    for (const auto& type : editing.schema().properties)
        if (type.kind == PropertyKind::records) {
            ImGui::Spacing();
            records(frame, type);
        }
    no_rows();
    ImGui::PopID();
}

} // namespace openrts::editor
