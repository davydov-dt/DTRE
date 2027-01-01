// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The control desks' window: a control of the cab chosen, its handle moved
// or its button pressed, done. The game goes on behind it, the cab's handle
// follows the real one at once.

#include "desks.hpp"

#ifdef OPENRTS_HAS_IMGUI
#include <imgui.h>

#include <openrts/ui/game_view.hpp>
#endif

#include <algorithm>
#include <cmath>
#include <cstdio>

#include <openrts/core/virtual_path.hpp>

#include "ui_text.hpp"

namespace openrts::viewer {

#ifndef OPENRTS_HAS_IMGUI

void Desks::draw(const CabHands*) {}

#else

namespace {

constexpr ImVec4 dim{0.60f, 0.63f, 0.67f, 1.0f};
constexpr ImVec4 good{0.45f, 0.80f, 0.55f, 1.0f};
constexpr ImVec4 amber{0.91f, 0.67f, 0.36f, 1.0f};

void wrapped(const ImVec4& colour, const std::string& text) {
    ImGui::PushStyleColor(ImGuiCol_Text, colour);
    ImGui::TextWrapped("%s", text.c_str());
    ImGui::PopStyleColor();
}

// A button on this line when it fits, else on the next.
bool flowing_button(const char* label, const bool first) {
    const float width = ImGui::CalcTextSize(label, nullptr, true).x + ImGui::GetStyle().FramePadding.x * 2.0f;
    if (!first) {
        const float right = ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + width;
        if (right < ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x) ImGui::SameLine();
    }
    return ImGui::Button(label);
}

[[nodiscard]] const char* device_name(const std::vector<DeskDevice>& devices, const std::vector<DeskRegistry::Known>& known, const std::string& id) {
    for (const auto& d : devices)
        if (d.id == id) return d.name.c_str();
    for (const auto& k : known)
        if (k.id == id) return k.name.c_str();
    return id.c_str();
}

[[nodiscard]] std::string position_label(const CabControl& c, const int position) {
    if (position == key_out) return tr("the key is out");
    if (position < 0 || static_cast<std::size_t>(position) >= c.positions.size()) return "?";
    return c.positions[static_cast<std::size_t>(position)].label;
}

[[nodiscard]] std::string axis_text(const std::string& axis) { return trf("axis %s", axis.c_str()); }

[[nodiscard]] std::string button_text(const std::string& button) {
    // A hat's ways have their words.
    return trf("button %s", tr(button.c_str()));
}

} // namespace

std::string Desks::source_text(const DeskBinding& b) const {
    return (b.axis.empty() ? button_text(b.button) : axis_text(b.axis)) + " · " + device_name(controls_.devices(), known_, b.device);
}

DeskBinding Desks::new_binding(const CabHands& hands, const std::size_t control) const {
    const auto& c = hands.controls()[control];
    DeskBinding b;
    b.role = c.role != CabRole::none && hands.with_role(c.role) == static_cast<int>(control);
    b.control = b.role ? std::string(cab_role_key(c.role)) : c.name;
    if (!b.role) b.label = c.label;
    // As the control's others: for this cab only, or for all.
    if (const auto others = controls_.bindings_of(hands, control); !others.empty()) b.cab = controls_.bindings()[others.front()].cab;
    return b;
}

// What the player moved since `learning_` began.
void Desks::learn(const CabHands& hands, const std::size_t control) {
    auto& l = *learning_;
    const auto& c = hands.controls()[control];
    const double now = ImGui::GetTime();
    const auto find = [](const std::vector<DeskDevice>& all, const std::string& id) -> const DeskDevice* {
        for (const auto& d : all)
            if (d.id == id) return &d;
        return nullptr;
    };
    if (l.kind == Learning::Kind::travel) {
        const auto* d = find(controls_.devices(), l.device);
        const auto* a = d ? d->axis(l.axis) : nullptr;
        if (a && a->value) {
            l.low = (std::min)(l.low, *a->value);
            l.high = (std::max)(l.high, *a->value);
        }
        return;
    }
    // A button pressed: a push button, or a switch that stays (known when it
    // has been down for a while).
    if (!l.button.empty()) {
        const auto* d = find(controls_.devices(), l.device);
        const auto* button = d ? d->button(l.button) : nullptr;
        const bool down = button && button->down.value_or(false);
        const bool stays = down && now - l.pressed_at > 0.8;
        if (button && down && !stays) return;
        auto b = new_binding(hands, control);
        b.device = l.device;
        b.button = l.button;
        const auto last = c.positions.empty() ? 0 : c.positions.size() - 1;
        if (c.rest >= 0) {
            // A button of the cab: pressed while this one is.
            const auto pressed = static_cast<std::size_t>(c.rest) < last ? static_cast<std::size_t>(c.rest) + 1 : 0;
            b.does = DeskBinding::Does::at;
            b.position = c.positions[pressed].key;
        } else if (c.positions.size() == 2) {
            b.does = stays ? DeskBinding::Does::on_off : DeskBinding::Does::flip;
        } else {
            // The first position no button has yet.
            b.does = DeskBinding::Does::at;
            b.position = c.positions.front().key;
            for (const auto& p : c.positions) {
                if (!p.named) continue;
                const auto mine = controls_.bindings_of(hands, control);
                const bool taken = std::any_of(mine.begin(), mine.end(), [&](const std::size_t i) { return controls_.bindings()[i].position == p.key; });
                if (taken) continue;
                b.position = p.key;
                break;
            }
        }
        controls_.edit().push_back(std::move(b));
        learning_.reset();
        changed();
        return;
    }
    for (const auto& d : controls_.devices()) {
        const auto* before = find(l.before, d.id);
        if (!before || before->session != d.session) {
            // Came meanwhile, or what it says first.
            std::erase_if(l.before, [&](const DeskDevice& b) { return b.id == d.id; });
            l.before.push_back(d);
            continue;
        }
        for (std::size_t i = 0; i < d.buttons.size() && i < before->buttons.size(); ++i) {
            if (d.buttons[i].presses == before->buttons[i].presses) continue;
            if (l.kind == Learning::Kind::each) {
                // The next position's.
                auto& all = controls_.edit();
                const auto& key = c.positions[l.position].key;
                const auto mine = controls_.bindings_of(hands, control);
                for (auto it = mine.rbegin(); it != mine.rend(); ++it)
                    if (all[*it].does == DeskBinding::Does::at && all[*it].position == key) all.erase(all.begin() + static_cast<std::ptrdiff_t>(*it));
                controls_.changed();
                auto b = new_binding(hands, control);
                b.device = d.id;
                b.button = d.buttons[i].name;
                b.position = key;
                all.push_back(std::move(b));
                l.before = controls_.devices();
                do ++l.position;
                while (l.position < c.positions.size() && !c.positions[l.position].named);
                if (l.position >= c.positions.size()) learning_.reset();
                changed();
                return;
            }
            l.device = d.id;
            l.button = d.buttons[i].name;
            l.pressed_at = now;
            return;
        }
        if (l.kind == Learning::Kind::each) continue;
        for (std::size_t i = 0; i < d.axes.size() && i < before->axes.size(); ++i) {
            const auto &was = before->axes[i].value, &is = d.axes[i].value;
            if (!is) continue;
            if (!was) { // its first word
                for (auto& b : l.before)
                    if (b.id == d.id) b.axes[i].value = is;
                continue;
            }
            if (std::abs(*is - *was) < 0.08f) continue;
            l.kind = Learning::Kind::travel;
            l.device = d.id;
            l.axis = d.axes[i].name;
            l.low = (std::min)(*was, *is);
            l.high = (std::max)(*was, *is);
            return;
        }
    }
}

void Desks::draw_learning(const CabHands& hands, const std::size_t control) {
    learn(hands, control);
    if (!learning_) return;
    auto& l = *learning_;
    const auto& c = hands.controls()[control];
    switch (l.kind) {
    case Learning::Kind::any: wrapped(amber, tr("Move the handle or press the button on the desk")); break;
    case Learning::Kind::each:
        wrapped(amber, trf("Put the desk's handle in \"%s\" (%zu of %zu)", c.positions[l.position].label.c_str(), l.position + 1, c.positions.size()));
        if (ImGui::Button(tr("Skip it"))) {
            do ++l.position;
            while (l.position < c.positions.size() && !c.positions[l.position].named);
            if (l.position >= c.positions.size()) {
                learning_.reset();
                return;
            }
        }
        ImGui::SameLine();
        break;
    case Learning::Kind::travel: {
        wrapped(amber, trf("%s: move the handle from stop to stop", axis_text(l.axis).c_str()));
        const ImVec2 from = ImGui::GetCursorScreenPos();
        const ImVec2 size{ImGui::GetContentRegionAvail().x, ImGui::GetFrameHeight()};
        ImGui::Dummy(size);
        auto* draw = ImGui::GetWindowDrawList();
        draw->AddRectFilled(from, {from.x + size.x, from.y + size.y}, ImGui::GetColorU32(ImGuiCol_FrameBg), 3.0f);
        draw->AddRectFilled({from.x + size.x * l.low, from.y}, {from.x + size.x * (std::max)(l.high, l.low + 0.003f), from.y + size.y},
                            ImGui::GetColorU32(ImGuiCol_PlotHistogram), 3.0f);
        ImGui::BeginDisabled(l.high - l.low < 0.05f);
        if (ImGui::Button(tr("Done##learn"))) {
            if (l.again && *l.again < controls_.bindings().size()) {
                // Its divisions were for the old travel.
                auto& b = controls_.edit()[*l.again];
                b.low = l.low;
                b.high = l.high;
                b.layouts.clear();
                b.layouts.push_back(binding_layout(b, hands.controls()[control]));
            } else {
                auto b = new_binding(hands, control);
                b.device = l.device;
                b.axis = l.axis;
                b.low = l.low;
                b.high = l.high;
                // What its places are here, for the cabs with others.
                b.layouts.push_back(binding_layout(b, hands.controls()[control]));
                // The same axis on it already: the new one in its place.
                const auto mine = controls_.bindings_of(hands, control);
                auto& all = controls_.edit();
                for (auto it = mine.rbegin(); it != mine.rend(); ++it)
                    if (all[*it].device == b.device && all[*it].axis == b.axis) all.erase(all.begin() + static_cast<std::ptrdiff_t>(*it));
                all.push_back(std::move(b));
            }
            learning_.reset();
            changed();
            ImGui::EndDisabled();
            return;
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        break;
    }
    }
    if (ImGui::Button(tr("Cancel##learn"))) learning_.reset();
}

bool Desks::draw_axis(DeskBinding& b, const CabControl& c, bool& edited) {
    const auto* device = [&]() -> const DeskDevice* {
        for (const auto& d : controls_.devices())
            if (d.id == b.device) return &d;
        return nullptr;
    }();
    const auto* axis = device ? device->axis(b.axis) : nullptr;
    auto layout = binding_layout(b, c);
    const auto order = layout_order(layout);
    const bool smooth = binding_smooth(b, c);
    const auto keep = [&] {
        std::erase_if(b.layouts, [&](const DeskLayout& l) { return l.positions == layout.positions; });
        b.layouts.push_back(layout);
        edited = true;
    };

    // The axis from end to end: the positions on it, the handle's place.
    const float em = ImGui::GetFontSize();
    const ImVec2 from = ImGui::GetCursorScreenPos();
    const ImVec2 size{(std::max)(ImGui::GetContentRegionAvail().x, em * 6.0f), em * 2.2f};
    ImGui::InvisibleButton("##axis", size);
    const auto x_of = [&](const float at) { return from.x + size.x * at; };
    const auto at_of = [&](const float x) { return std::clamp((x - from.x) / size.x, 0.0f, 1.0f); };
    auto* draw = ImGui::GetWindowDrawList();
    const int now = axis && axis->value ? layout_position(layout, *axis->value, -1) : -1;
    if (!smooth) {
        for (std::size_t k = 0; k < order.size(); ++k) {
            const float left = x_of(k == 0 ? 0.0f : layout.borders[k - 1]), right = x_of(k < layout.borders.size() ? layout.borders[k] : 1.0f);
            const bool here = now == static_cast<int>(order[k]);
            draw->AddRectFilled({left, from.y}, {right, from.y + size.y},
                                here ? ImGui::GetColorU32(ImGuiCol_ButtonActive) : k % 2 ? IM_COL32(44, 58, 78, 255) : IM_COL32(34, 44, 60, 255));
            const auto& position = c.positions[order[k]];
            std::string label = position.label;
            auto text = ImGui::CalcTextSize(label.c_str());
            if (text.x + 4.0f >= right - left && position.key.front() != '#') {
                label = position.key; // "II" for "II running"
                text = ImGui::CalcTextSize(label.c_str());
            }
            if (text.x + 4.0f < right - left)
                draw->AddText({(left + right - text.x) * 0.5f, from.y + (size.y - text.y) * 0.5f}, ImGui::GetColorU32(ImGuiCol_Text), label.c_str());
        }
        // The borders, moved by the mouse.
        if (ImGui::IsItemActivated()) {
            dragged_border_.reset();
            float nearest = em * 0.6f;
            for (std::size_t k = 0; k < layout.borders.size(); ++k) {
                const float off = std::abs(ImGui::GetIO().MousePos.x - x_of(layout.borders[k]));
                if (off > nearest) continue;
                nearest = off;
                dragged_border_ = k;
            }
        }
        if (ImGui::IsItemActive() && dragged_border_ && *dragged_border_ < layout.borders.size() && ImGui::GetIO().MouseDelta.x != 0.0f) {
            const auto k = *dragged_border_;
            layout.borders[k] = std::clamp(at_of(ImGui::GetIO().MousePos.x), layout.points[order[k]], layout.points[order[k + 1]]);
            keep();
        }
        for (std::size_t k = 0; k < layout.borders.size(); ++k) {
            const float x = x_of(layout.borders[k]);
            draw->AddLine({x, from.y}, {x, from.y + size.y}, IM_COL32(150, 165, 185, 255), 2.0f);
        }
    } else {
        draw->AddRectFilled(from, {from.x + size.x, from.y + size.y}, IM_COL32(34, 44, 60, 255));
        float free = from.x;
        for (const auto k : order) {
            const float x = x_of(layout.points[k]);
            draw->AddLine({x, from.y + em * 1.2f}, {x, from.y + size.y}, IM_COL32(110, 125, 145, 255), 1.0f);
            const auto& label = c.positions[k].label;
            const float width = ImGui::CalcTextSize(label.c_str()).x;
            const float left = std::clamp(x - width * 0.5f, from.x, from.x + size.x - width);
            if (left < free) continue;
            draw->AddText({left, from.y + 1.0f}, ImGui::GetColorU32(ImGuiCol_TextDisabled), label.c_str());
            free = left + width + em * 0.5f;
        }
    }
    if (axis && axis->value) {
        const float x = x_of(*axis->value);
        draw->AddLine({x, from.y - 2.0f}, {x, from.y + size.y + 2.0f}, IM_COL32(255, 190, 90, 255), 3.0f);
    }
    if (!smooth && c.positions.size() > 1) wrapped(dim, tr("The borders are moved with the mouse"));

    // Where the handle stands now is this position.
    if (axis && axis->value && c.positions.size() > 1) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextWrapped("%s", tr("The desk's handle is now in:"));
        const bool all = c.positions.size() <= 40;
        bool first = true;
        for (std::size_t p = 0; p < c.positions.size(); ++p) {
            if (layout.points[p] < 0.0f || (!all && p != 0 && p + 1 != c.positions.size())) continue;
            ImGui::PushID(static_cast<int>(p));
            if (flowing_button(c.positions[p].label.c_str(), first)) {
                set_layout_point(layout, p, *axis->value);
                keep();
            }
            first = false;
            ImGui::PopID();
        }
    }
    // A handle with fewer places than the cab's: the others are not on it.
    if (c.positions.size() > 2 && c.positions.size() <= 40 && ImGui::TreeNode(tr("The positions on the handle"))) {
        for (std::size_t p = 0; p < c.positions.size(); ++p) {
            bool used = layout.points[p] >= 0.0f;
            ImGui::PushID(static_cast<int>(p));
            if (ImGui::Checkbox(c.positions[p].label.c_str(), &used)) {
                set_layout_used(layout, p, used);
                keep();
            }
            ImGui::PopID();
        }
        ImGui::TreePop();
    }
    if (ImGui::Checkbox(tr("The other way round"), &b.inverted)) {
        // The divisions mirrored in the travel.
        for (auto& l : b.layouts) {
            for (auto& v : l.points)
                if (v >= 0.0f) v = std::clamp(b.low + b.high - v, 0.0f, 1.0f);
            for (auto& v : l.borders) v = std::clamp(b.low + b.high - v, 0.0f, 1.0f);
            std::reverse(l.borders.begin(), l.borders.end());
        }
        edited = true;
    }
    if (c.smooth) {
        bool on = smooth;
        if (ImGui::Checkbox(tr("Smoothly, between the positions too"), &on)) {
            b.smooth = on;
            edited = true;
        }
    }
    if (c.positions.size() > 1 && ImGui::Checkbox(tr("The handle in the cab is drawn by the axis"), &b.follow_axis)) edited = true;
    return ImGui::Button(tr("The travel again"));
}

bool Desks::draw_binding(const CabHands& hands, const std::size_t control, const std::size_t index) {
    const auto& c = hands.controls()[control];
    auto& b = controls_.edit()[index];
    ImGui::PushID(static_cast<int>(index));
    ImGui::Separator();
    const DeskDevice* device = nullptr;
    for (const auto& d : controls_.devices())
        if (d.id == b.device) device = &d;
    const auto* button = device && !b.button.empty() ? device->button(b.button) : nullptr;
    const bool lit = button && button->down.value_or(false);
    ImGui::PushTextWrapPos(0.0f);
    ImGui::AlignTextToFramePadding();
    if (lit) ImGui::TextColored(good, "%s", source_text(b).c_str());
    else ImGui::TextUnformatted(source_text(b).c_str());
    ImGui::PopTextWrapPos();
    if (!device) wrapped(amber, tr("not connected"));
    // Another control on the same axis or button here.
    for (std::size_t other = 0; other < hands.controls().size(); ++other) {
        if (other == control) continue;
        for (const auto i : controls_.bindings_of(hands, other)) {
            const auto& o = controls_.bindings()[i];
            if (o.device == b.device && o.axis == b.axis && o.button == b.button)
                wrapped(amber, trf("also works: %s", hands.controls()[other].label.c_str()));
        }
    }
    bool edited = false, again = false;
    if (!b.axis.empty()) {
        again = draw_axis(b, c, edited);
        ImGui::SameLine();
    } else {
        // What the button does.
        const auto name = [&](const DeskBinding::Does does, const std::string& position) -> std::string {
            switch (does) {
            case DeskBinding::Does::at:
                return c.rest >= 0 ? trf("pressed: \"%s\"", position_label(c, c.position_of(position)).c_str())
                                   : trf("position \"%s\"", position_label(c, c.position_of(position)).c_str());
            case DeskBinding::Does::on_off: return tr("on while it is down, off when up");
            case DeskBinding::Does::flip: return tr("each press: over to the other position");
            case DeskBinding::Does::up: return tr("each press: a position up");
            case DeskBinding::Does::down: return tr("each press: a position down");
            }
            return {};
        };
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::BeginCombo("##does", name(b.does, b.position).c_str())) {
            const auto offer = [&](const DeskBinding::Does does, const std::string& position) {
                const bool chosen = b.does == does && (does != DeskBinding::Does::at || b.position == position);
                ImGui::PushID(position.c_str());
                if (ImGui::Selectable(name(does, position).c_str(), chosen) && !chosen) {
                    b.does = does;
                    b.position = does == DeskBinding::Does::at ? position : std::string{};
                    edited = true;
                }
                ImGui::PopID();
            };
            for (std::size_t p = 0; p < c.positions.size(); ++p)
                if (static_cast<int>(p) != c.rest && c.positions[p].named) offer(DeskBinding::Does::at, c.positions[p].key);
            if (c.key) offer(DeskBinding::Does::at, std::string(key_out_name));
            if (c.rest < 0) {
                offer(DeskBinding::Does::on_off, {});
                offer(DeskBinding::Does::flip, {});
                offer(DeskBinding::Does::up, {});
                offer(DeskBinding::Does::down, {});
            }
            ImGui::EndCombo();
        }
    }
    const bool removed = ImGui::Button(tr("Remove##desk"));
    ImGui::PopID();
    if (removed) {
        controls_.edit().erase(controls_.edit().begin() + static_cast<std::ptrdiff_t>(index));
        learning_.reset();
        changed();
        return false;
    }
    if (again) learning_ = Learning{.kind = Learning::Kind::travel, .control = c.name, .device = b.device, .axis = b.axis, .again = index};
    if (edited) {
        // A border in the mouse's hand: written once let go.
        if (ImGui::IsMouseDragging(ImGuiMouseButton_Left)) controls_.changed();
        else changed();
    } else if (dragged_border_ && ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
        dragged_border_.reset();
        save();
    }
    return true;
}

void Desks::draw_control(const CabHands& hands, const std::size_t control) {
    const auto& c = hands.controls()[control];
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(c.label.c_str());
    if (c.role != CabRole::none && c.label != cab_role_name(c.role)) ImGui::TextColored(dim, "%s", cab_role_name(c.role));
    ImGui::PopTextWrapPos();
    const auto state = hands.state(control);
    if (state.known) ImGui::TextWrapped("%s", trf("In the cab: %s", position_label(c, state.at).c_str()).c_str());
    const auto status = controls_.status(control);
    using State = DeskControls::State;
    switch (status.state) {
    case State::follows: wrapped(good, tr("follows the desk")); break;
    case State::moving: wrapped(good, tr("on its way")); break;
    case State::waits: wrapped(amber, status.text.empty() ? std::string(tr("waits for the desk's handle to move")) : trf("waits: %s", status.text.c_str())); break;
    case State::refused:
    case State::taken: wrapped(amber, status.text); break;
    case State::away: wrapped(amber, tr("the desk is not connected")); break;
    case State::between:
    case State::none: break;
    }
    ImGui::Spacing();
    const bool learning = learning_ && learning_->control == c.name;
    if (learning) {
        draw_learning(hands, control);
    } else {
        ImGui::BeginDisabled(controls_.devices().empty());
        const auto begin = [&](const Learning::Kind kind) {
            learning_ = Learning{.kind = kind, .control = c.name, .before = controls_.devices()};
        };
        if (ImGui::Button(tr("Assign"))) begin(Learning::Kind::any);
        if (c.rest < 0 && c.positions.size() > 2 && c.positions.size() <= 60
            && flowing_button(tr("A button for each position"), false))
            begin(Learning::Kind::each);
        ImGui::EndDisabled();
    }
    ImGui::Spacing();
    const auto mine = controls_.bindings_of(hands, control);
    for (const auto index : mine)
        if (!draw_binding(hands, control, index)) return;
    if (!mine.empty() && !hands.cab().empty()) {
        ImGui::Separator();
        bool only = !controls_.bindings()[mine.front()].cab.empty();
        if (ImGui::Checkbox(tr("In this cab only"), &only)) {
            for (const auto index : mine) controls_.edit()[index].cab = only ? hands.cab() : std::string{};
            changed();
        }
    }
}

void Desks::draw_list(const CabHands& hands) {
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::InputTextWithHint("##find", tr("Find a control"), find_.data(), find_.size());
    const auto wanted = core::fold_case(find_.data());
    ImGui::BeginChild("##controls", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None);
    const auto& all = hands.controls();
    // The handles everyone has first, in their order; then the cab's.
    std::vector<std::size_t> order;
    for (std::size_t r = 1; r < cab_role_count; ++r)
        if (const int i = hands.with_role(static_cast<CabRole>(r)); i >= 0) order.push_back(static_cast<std::size_t>(i));
    const auto roles = order.size();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (std::find(order.begin(), order.begin() + static_cast<std::ptrdiff_t>(roles), i) == order.begin() + static_cast<std::ptrdiff_t>(roles))
            order.push_back(i);
    for (std::size_t k = 0; k < order.size(); ++k) {
        const auto& c = all[order[k]];
        if (!wanted.empty() && core::fold_case(c.label + " " + c.name).find(wanted) == std::string::npos) continue;
        if (k == roles && wanted.empty()) ImGui::Separator();
        const auto mine = controls_.bindings_of(hands, order[k]);
        std::string text = c.label;
        std::string sub;
        for (const auto i : mine) {
            const auto& b = controls_.bindings()[i];
            if (sub.size() > 60) {
                sub += " …";
                break;
            }
            sub += (sub.empty() ? "" : ", ") + (b.axis.empty() ? button_text(b.button) : axis_text(b.axis));
        }
        ImGui::PushID(static_cast<int>(order[k]));
        const float width = ImGui::GetContentRegionAvail().x;
        const float text_height = ImGui::CalcTextSize(text.c_str(), nullptr, false, width).y;
        const float sub_height = sub.empty() ? 0.0f : ImGui::CalcTextSize(sub.c_str(), nullptr, false, width).y;
        const ImVec2 at = ImGui::GetCursorScreenPos();
        const float pad = ImGui::GetStyle().FramePadding.y;
        if (ImGui::Selectable("##row", selected_ == c.name, ImGuiSelectableFlags_None, ImVec2(0.0f, text_height + sub_height + pad * 2.0f))) {
            selected_ = c.name;
            learning_.reset();
        }
        auto* draw = ImGui::GetWindowDrawList();
        draw->AddText(ImGui::GetFont(), ImGui::GetFontSize(), {at.x, at.y + pad}, ImGui::GetColorU32(ImGuiCol_Text), text.c_str(), nullptr, width);
        if (!sub.empty())
            draw->AddText(ImGui::GetFont(), ImGui::GetFontSize(), {at.x, at.y + pad + text_height},
                          ImGui::GetColorU32(controls_.status(order[k]).state == DeskControls::State::follows ? good : dim), sub.c_str(), nullptr, width);
        ImGui::PopID();
    }
    ImGui::EndChild();
}

void Desks::draw_devices() {
    bool on = controls_.enabled();
    if (ImGui::Checkbox(tr("The desks work the cab"), &on)) {
        controls_.set_enabled(on);
        save();
    }
    if (controls_.devices().empty()) wrapped(dim, tr("No joystick or control desk is connected."));
    for (const auto& d : controls_.devices())
        ImGui::TextWrapped("%s", trf("%s: axes %zu, buttons %zu", d.name.c_str(), d.axes.size(), d.buttons.size()).c_str());
    // Assigned and not here.
    std::vector<std::string> away;
    for (const auto& b : controls_.bindings()) {
        const bool here = std::any_of(controls_.devices().begin(), controls_.devices().end(), [&](const DeskDevice& d) { return d.id == b.device; });
        if (here || std::find(away.begin(), away.end(), b.device) != away.end()) continue;
        away.push_back(b.device);
        wrapped(amber, trf("%s: not connected", device_name(controls_.devices(), known_, b.device)));
    }
    if (!problem_.empty()) wrapped(amber, problem_);
    draw_api();
}

void Desks::draw_api() {
    bool on = port_.running();
    if (ImGui::Checkbox(tr("Other programs on this computer may read and work the cab"), &on)) set_api(on);
    if (port_.running()) {
        wrapped(dim, trf("127.0.0.1, port %d; programs: %zu", static_cast<int>(port_.port()), api_.clients()));
    } else if (!api_problem_.empty()) {
        wrapped(amber, api_problem_);
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 8.0f);
        ImGui::InputInt(tr("port##cab"), &api_port_, 0);
        api_port_ = std::clamp(api_port_, 1024, 65535);
    }
}

void Desks::draw(const CabHands* hands) {
    if (!open_) return;
    const float em = ImGui::GetFontSize();
    ImGui::SetNextWindowSize(ImVec2(em * 46.0f, em * 34.0f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSizeConstraints(ImVec2(em * 26.0f, em * 16.0f), ImVec2(FLT_MAX, FLT_MAX));
    ui::keep_in_game_view("###desks");
    if (ImGui::Begin(tr("Desks and joysticks###desks"), &open_)) {
        draw_devices();
        ImGui::Separator();
        if (!hands) {
            learning_.reset();
            ImGui::TextWrapped("%s", tr("Sit down in the cab: its controls are assigned there."));
        } else {
            if (cab_ != hands->serial()) {
                cab_ = hands->serial();
                learning_.reset();
            }
            int chosen = hands->named(selected_);
            if (chosen < 0) {
                chosen = (std::max)(hands->with_role(CabRole::throttle), 0);
                // The same handle in another cab; a test's by its role.
                if (const auto role = cab_role(selected_); role != CabRole::none && hands->with_role(role) >= 0) chosen = hands->with_role(role);
                if (static_cast<std::size_t>(chosen) < hands->controls().size()) selected_ = hands->controls()[static_cast<std::size_t>(chosen)].name;
            }
            if (ImGui::BeginTable("##split", 2, ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV, ImGui::GetContentRegionAvail())) {
                ImGui::TableSetupColumn("##list", ImGuiTableColumnFlags_WidthStretch, 0.42f);
                ImGui::TableSetupColumn("##control", ImGuiTableColumnFlags_WidthStretch, 0.58f);
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                draw_list(*hands);
                ImGui::TableNextColumn();
                ImGui::BeginChild("##one", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None);
                if (static_cast<std::size_t>(chosen) < hands->controls().size()) draw_control(*hands, static_cast<std::size_t>(chosen));
                ImGui::EndChild();
                ImGui::EndTable();
            }
        }
    } else {
        learning_.reset();
    }
    ImGui::End();
    if (!open_) learning_.reset();
}

#endif

} // namespace openrts::viewer
