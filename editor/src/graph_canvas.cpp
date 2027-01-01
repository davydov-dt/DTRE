// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "graph_canvas.hpp"

#include <openrts/ui/layout.hpp>
#include <openrts/ui/look.hpp>
#include <openrts/ui/text.hpp>

#include <imgui_internal.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <set>

namespace openrts::editor {

namespace look = ui::look;
namespace colour = ui::look::colour;
using graph::Hit;
using graph::Owner;
using graph::Point;
using graph::PropertyKind;
using graph::Rect;
using ui::tr;
using ui::trf;

namespace {

constexpr int button_flags = ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle;

[[nodiscard]] ImVec4 mixed(const ImVec4& a, const ImVec4& b, const float t) {
    return {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t, a.w + (b.w - a.w) * t};
}

[[nodiscard]] const graph::PropertyType* start_type(const graph::NodeKind& kind) {
    for (const auto& p : kind.properties)
        if (p.kind == PropertyKind::node) return &p;
    return nullptr;
}

// The text's end where it is as wide as `width` lets, dots after it.
[[nodiscard]] std::string fitted(ImFont* font, const float size, const std::string& text, const float width) {
    if (font->CalcTextSizeA(size, FLT_MAX, 0.0f, text.c_str()).x <= width) return text;
    const char* rest = nullptr;
    const float dots = font->CalcTextSizeA(size, FLT_MAX, 0.0f, "...").x;
    font->CalcTextSizeA(size, (std::max)(width - dots, 1.0f), 0.0f, text.c_str(), nullptr, &rest);
    return std::string(text.c_str(), rest) + "...";
}

} // namespace

ImVec4 graph_group_colour(const graph::Schema& schema, const std::string_view group) {
    static constexpr ImVec4 heads[] = {{0.130f, 0.400f, 0.430f, 1.0f}, {0.380f, 0.300f, 0.580f, 1.0f}, {0.560f, 0.365f, 0.150f, 1.0f},
                                       {0.220f, 0.430f, 0.250f, 1.0f}, {0.540f, 0.250f, 0.360f, 1.0f}, {0.290f, 0.350f, 0.460f, 1.0f}};
    std::vector<std::string_view> groups;
    for (const auto& kind : schema.nodes)
        if (std::find(groups.begin(), groups.end(), kind.group) == groups.end()) groups.push_back(kind.group);
    const auto index = static_cast<std::size_t>(std::find(groups.begin(), groups.end(), group) - groups.begin());
    return index < groups.size() ? heads[index % std::size(heads)] : ImVec4{0.290f, 0.320f, 0.380f, 1.0f};
}

ImVec4 graph_pin_colour(const graph::Schema& schema, const std::string_view type) {
    static constexpr ImVec4 dots[] = {{0.860f, 0.880f, 0.910f, 1.0f}, {0.400f, 0.780f, 0.520f, 1.0f}, {0.900f, 0.400f, 0.400f, 1.0f}, {0.420f, 0.660f, 0.980f, 1.0f},
                                      {0.940f, 0.720f, 0.320f, 1.0f}, {0.760f, 0.520f, 0.940f, 1.0f}, {0.380f, 0.800f, 0.820f, 1.0f}};
    if (type.empty()) return colour::text_dim;
    std::vector<std::string_view> types;
    for (const auto& kind : schema.nodes)
        for (const auto& pin : kind.pins)
            if (!pin.type.empty() && std::find(types.begin(), types.end(), pin.type) == types.end()) types.push_back(pin.type);
    return dots[static_cast<std::size_t>(std::find(types.begin(), types.end(), type) - types.begin()) % std::size(dots)];
}

std::vector<std::string> graph_node_lines(const graph::Schema& schema, const graph::NodeKind& outer, const graph::Node& node) {
    std::vector<std::string> out;
    const auto* kind = schema.node(node.kind);
    if (!kind) return {node.kind};
    const auto line = [&](const graph::PropertyType& type) {
        const auto* value = node.properties.find(type.name);
        if (!value) return;
        const auto words = graph::value_words(type, *value);
        if (!words.empty()) out.push_back((type.label.empty() ? type.name : std::string(tr(type.label.c_str()))) + ": " + words);
    };
    for (const auto& p : kind->properties)
        if (p.required && out.size() < 2) line(p);
    for (const auto& p : outer.child_properties)
        if (p.kind != PropertyKind::text && p.kind != PropertyKind::texts && out.size() < 4) line(p);
    if (!kind->contains.empty()) out.push_back(node.nodes.empty() ? std::string(tr("Empty inside")) : trf("Inside: %zu", node.nodes.size()));
    if (out.empty() && kind->pins.empty()) out.emplace_back(tr(kind->label.c_str()));
    return out;
}

std::string graph_link_words(const graph::NodeKind& outer, const graph::Link& link) {
    if (!outer.links) return {};
    std::string conditions, times;
    for (const auto& p : outer.links->properties) {
        const auto* value = link.properties.find(p.name);
        if (p.kind == PropertyKind::conditions && value && value->is_array() && !value->items.empty()) {
            constexpr std::size_t shown = 2;
            for (std::size_t i = 0; i < value->items.size() && i < shown; ++i) {
                if (!conditions.empty()) conditions += ", ";
                conditions += value->items[i].string;
            }
            if (value->items.size() > shown) conditions += " +" + std::to_string(value->items.size() - shown);
        } else if (p.kind == PropertyKind::real && !p.unit.empty() && times.empty()) {
            const auto& own = value ? *value : p.otherwise;
            times = graph::value_words(p, own);
        }
    }
    return conditions.empty() ? times : times.empty() ? conditions : conditions + " \xC2\xB7 " + times;
}

std::string graph_start(const graph::Editing& editing) {
    const auto* type = editing.inside().empty() ? nullptr : start_type(editing.outer());
    if (!type || editing.nodes().empty()) return {};
    const auto* node = editing.outer_node();
    const auto named = node ? node->properties.text_or(type->name, "") : std::string();
    return named.empty() ? editing.nodes().front().id : named;
}

// --- places ------------------------------------------------------------------------

float GraphCanvas::scale() const noexcept { return zoom_ * look::scale(); }

ImVec2 GraphCanvas::on_screen(const Point p) const noexcept {
    const auto it = views_.find(inside_);
    const auto w = (it == views_.end() ? graph::CanvasView{} : it->second).to_window(p) * look::scale();
    return {origin_.x + w.x, origin_.y + w.y};
}

Point GraphCanvas::on_canvas(const ImVec2 screen) const noexcept {
    const auto it = views_.find(inside_);
    const float ui = look::scale();
    return (it == views_.end() ? graph::CanvasView{} : it->second).to_canvas({(screen.x - origin_.x) / ui, (screen.y - origin_.y) / ui});
}

Point GraphCanvas::at_mouse() const { return on_canvas(ImGui::GetIO().MousePos); }

void GraphCanvas::lay(const GraphCanvasFrame& frame) {
    auto& editing = *frame.editing;
    const auto key = std::to_string(editing.revision()) + "|" + editing.inside() + "|" + std::to_string(look::scale()) + "|" + tr("yes");
    if (key == laid_key_) return;
    laid_key_ = key;
    graph::CanvasWords words;
    const float ui = look::scale();
    ImFont* text = look::font(look::Font::text);
    ImFont* bold = look::font(look::Font::bold);
    words.width = [=](const std::string_view s, const bool title) {
        auto* font = title ? bold : text;
        return font->CalcTextSizeA(font->FontSize, FLT_MAX, 0.0f, s.data(), s.data() + s.size()).x / ui;
    };
    const auto& schema = editing.schema();
    const auto& outer = editing.outer();
    words.lines = [&](const graph::Node& node) { return graph_node_lines(schema, outer, node); };
    words.link = [&](const graph::Link& link) { return graph_link_words(outer, link); };
    words.any = tr("From any");
    laid_ = graph::lay_out(editing.canvas(), words);
}

void GraphCanvas::marks(const GraphCanvasFrame& frame) {
    const auto key = std::to_string(frame.messages_version) + "|" + frame.editing->inside();
    if (key == marks_key_) return;
    marks_key_ = key;
    node_marks_.clear();
    link_marks_.clear();
    if (!frame.messages) return;
    const auto mark = [](bool& now, const bool error) { now = now || error; };
    for (const auto& m : *frame.messages) {
        const bool error = m.severity == graph::Message::Severity::error;
        const auto place = graph::place_of(frame.editing->document(), m.where);
        if (place.link && place.inside == frame.editing->inside()) mark(link_marks_[*place.link], error);
        // The nodes it lies in too: it is found from the top.
        auto path = place.inside;
        if (!place.node.empty()) path += (path.empty() ? "" : "/") + place.node;
        while (!path.empty()) {
            mark(node_marks_[path], error);
            const auto slash = path.rfind('/');
            path.resize(slash == std::string::npos ? 0 : slash);
        }
    }
}

Rect GraphCanvas::chosen_bounds(const graph::Editing& editing) const {
    std::optional<Rect> out;
    const auto take = [&](const Rect& r) { out = out ? graph::joined(*out, r) : r; };
    for (const auto& box : laid_.boxes)
        if (box.is_any() ? editing.choice().any : editing.choice().has(box.id)) take(box.rect);
    for (const auto& wire : laid_.wires)
        if (editing.choice().has(wire.link)) take(wire.bounds()), take(wire.label);
    return out.value_or(laid_.bounds);
}

// --- the commands of its buttons and keys ---------------------------------------------------

void GraphCanvas::copy(const GraphCanvasFrame& frame, const bool cut) {
    std::string text;
    if (cut && !frame.read_only) (void)frame.editing->cut(text);
    else text = frame.editing->copy();
    if (!text.empty()) ImGui::SetClipboardText(text.c_str());
}

void GraphCanvas::paste(const GraphCanvasFrame& frame) {
    if (frame.read_only) return;
    const char* text = ImGui::GetClipboardText();
    const auto mouse = ImGui::GetIO().MousePos;
    const bool over = mouse.x >= origin_.x && mouse.y >= origin_.y && mouse.x < origin_.x + room_.x && mouse.y < origin_.y + room_.y;
    const auto error = frame.editing->paste(text ? text : "", over ? std::optional(at_mouse()) : std::nullopt);
    if (!error.empty()) look::toast(look::Icon::warning, error, look::Tone::warn);
    else picked_ = true;
}

void GraphCanvas::arrange(const GraphCanvasFrame& frame) {
    if (frame.read_only) return;
    lay(frame);
    const auto start = graph_start(*frame.editing);
    const auto places = graph::arrange(laid_, frame.editing->canvas(), start.empty() ? -1 : laid_.box_of(start));
    std::vector<std::pair<std::string, Point>> nodes;
    std::optional<Point> any;
    for (std::size_t i = 0; i < places.size(); ++i) {
        if (laid_.boxes[i].is_any()) any = places[i];
        else nodes.emplace_back(laid_.boxes[i].id, places[i]);
    }
    frame.editing->place(nodes, any, tr("Put in order"));
    show_all();
}

void GraphCanvas::align(const GraphCanvasFrame& frame, const graph::Align how) {
    if (frame.read_only) return;
    std::vector<Rect> rects;
    std::vector<const graph::NodeBox*> boxes;
    for (const auto& box : laid_.boxes)
        if (box.is_any() ? frame.editing->choice().any : frame.editing->choice().has(box.id)) rects.push_back(box.rect), boxes.push_back(&box);
    const auto places = graph::align(rects, how);
    std::vector<std::pair<std::string, Point>> nodes;
    std::optional<Point> any;
    for (std::size_t i = 0; i < places.size(); ++i) {
        if (boxes[i]->is_any()) any = places[i];
        else nodes.emplace_back(boxes[i]->id, places[i]);
    }
    frame.editing->place(nodes, any, tr("Align"));
}

void GraphCanvas::keys(const GraphCanvasFrame& frame) {
    auto& editing = *frame.editing;
    const bool may = !frame.read_only && !busy();
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_C)) copy(frame, false);
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_X) && may) copy(frame, true);
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_V) && may) paste(frame);
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_D) && may) {
        const auto error = editing.duplicate();
        if (!error.empty()) look::toast(look::Icon::warning, error, look::Tone::warn);
    }
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_A)) editing.choose_all();
    if (ImGui::Shortcut(ImGuiKey_Delete) && may) {
        const auto error = editing.erase_chosen();
        if (!error.empty()) look::toast(look::Icon::info, error);
    }
    if (ImGui::Shortcut(ImGuiKey_F)) editing.choice().empty() ? show_all() : show_chosen();
    if (ImGui::Shortcut(ImGuiKey_Home)) show_all();
    if (ImGui::Shortcut(ImGuiKey_F2) && may && editing.choice().nodes.size() == 1) rename_ = true;
    if (ImGui::Shortcut(ImGuiKey_Backspace)) editing.leave();
    if (ImGui::Shortcut(ImGuiKey_Enter) && editing.choice().nodes.size() == 1) (void)editing.enter(editing.path_of(editing.choice().nodes.front()));
    if (ImGui::Shortcut(ImGuiKey_Space) && may) adding_ = {.at = at_mouse()}, open_add_ = true;
    if (ImGui::Shortcut(ImGuiKey_Escape) && !busy()) editing.choose_none();
    // The arrows: a step of the grid.
    Point step{};
    const auto pressed = [](const ImGuiKey key) { return ImGui::Shortcut(key, ImGuiInputFlags_Repeat); };
    if (pressed(ImGuiKey_LeftArrow)) step.x -= graph::canvas::grid;
    if (pressed(ImGuiKey_RightArrow)) step.x += graph::canvas::grid;
    if (pressed(ImGuiKey_UpArrow)) step.y -= graph::canvas::grid;
    if (pressed(ImGuiKey_DownArrow)) step.y += graph::canvas::grid;
    if (may && (step.x != 0.0f || step.y != 0.0f) && !editing.choice().nodes.empty()) {
        editing.begin(tr("Move"));
        editing.move_chosen(step, false);
        editing.end();
    }
}

// --- the mouse ---------------------------------------------------------------------------------

namespace {

// Where a link being pulled would go: "" in `why` it may.
struct Aim {
    std::string from, from_pin, to, to_pin, why;
    bool empty = true; // over nothing
};

[[nodiscard]] Aim aim_at(const graph::Editing& editing, const graph::Canvas& laid, const Hit& from, const Hit& over) {
    Aim aim;
    const auto& a = laid.boxes[static_cast<std::size_t>(from.box)];
    const auto* pin = from.what == Hit::What::pin ? a.pins[static_cast<std::size_t>(from.pin)].pin : nullptr;
    const bool back = pin && pin->input;
    (back ? aim.to : aim.from) = a.id;
    if (pin) (back ? aim.to_pin : aim.from_pin) = pin->name;
    if (over.box < 0) return aim;
    aim.empty = false;
    const auto& b = laid.boxes[static_cast<std::size_t>(over.box)];
    (back ? aim.from : aim.to) = b.id;
    if (!pin) {
        aim.why = editing.why_not_link(aim.from, "", aim.to, "");
        return aim;
    }
    // On a pin: that one; on the node: its first that fits.
    std::string first;
    for (std::size_t i = 0; i < b.pins.size(); ++i) {
        if (over.what == Hit::What::pin && static_cast<int>(i) != over.pin) continue;
        const auto& other = *b.pins[i].pin;
        if (over.what != Hit::What::pin && other.input == pin->input) continue;
        const auto why = back ? editing.why_not_link(b.id, other.name, a.id, pin->name) : editing.why_not_link(a.id, pin->name, b.id, other.name);
        if (why.empty()) {
            (back ? aim.from_pin : aim.to_pin) = other.name;
            return aim;
        }
        if (first.empty()) first = why;
    }
    aim.why = first.empty() ? std::string(tr("the nodes here have no pins")) : first;
    return aim;
}

} // namespace

void GraphCanvas::toggle(const GraphCanvasFrame& frame, const Hit& what, const bool add) {
    auto choice = add ? frame.editing->choice() : graph::Choice{};
    if (what.what == Hit::What::link) {
        const auto link = laid_.wires[static_cast<std::size_t>(what.wire)].link;
        if (add && choice.has(link)) std::erase(choice.links, link);
        else choice.links.push_back(link);
    } else if (what.box >= 0) {
        const auto& box = laid_.boxes[static_cast<std::size_t>(what.box)];
        if (box.is_any()) choice.any = !(add && choice.any);
        else if (add && choice.has(box.id)) std::erase(choice.nodes, box.id);
        else choice.nodes.push_back(box.id);
    }
    frame.editing->choose(std::move(choice));
    picked_ = true;
}

void GraphCanvas::mouse(const GraphCanvasFrame& frame, const bool hovered) {
    auto& editing = *frame.editing;
    auto& view = views_[inside_];
    const auto& io = ImGui::GetIO();
    const float ui = look::scale();
    const float reach = 6.0f / zoom_;
    const float threshold = look::px(4.0f);
    const auto at = at_mouse();
    const bool pulling = hand_ == Hand::link || hand_ == Hand::relink;
    hover_ = pulling || (hovered && !panning_ && hand_ != Hand::box && hand_ != Hand::move && hand_ != Hand::minimap) ? graph::hit(laid_, at, reach) : Hit{};
    if (frame.read_only && hover_.what == Hit::What::handle) hover_.what = Hit::What::node;

    if (hovered && io.MouseWheel != 0.0f) view.zoom_at({(io.MousePos.x - origin_.x) / ui, (io.MousePos.y - origin_.y) / ui}, std::pow(1.16f, io.MouseWheel));

    // The right and the middle button move the canvas; the right one let go
    // where it was pressed opens the menu.
    if (hovered && !panning_ && (ImGui::IsMouseClicked(ImGuiMouseButton_Right) || ImGui::IsMouseClicked(ImGuiMouseButton_Middle))) panning_ = true, pan_moved_ = false, pan_on_ = hover_;
    if (panning_) {
        const auto button = ImGui::IsMouseDown(ImGuiMouseButton_Middle) ? ImGuiMouseButton_Middle : ImGuiMouseButton_Right;
        if (ImGui::IsMouseDown(button)) {
            if (pan_moved_ || ImGui::IsMouseDragging(button, threshold)) {
                pan_moved_ = true;
                view.drag({io.MouseDelta.x / ui, io.MouseDelta.y / ui});
                ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
            }
        } else {
            if (!pan_moved_ && ImGui::IsMouseReleased(ImGuiMouseButton_Right) && hand_ == Hand::none) {
                if (const auto& on = pan_on_; on.box >= 0 || on.what == Hit::What::link) {
                    const auto& choice = editing.choice();
                    const bool chosen = on.what == Hit::What::link ? choice.has(laid_.wires[static_cast<std::size_t>(on.wire)].link)
                                                                   : laid_.boxes[static_cast<std::size_t>(on.box)].is_any() ? choice.any : choice.has(laid_.boxes[static_cast<std::size_t>(on.box)].id);
                    if (!chosen) toggle(frame, on, false);
                } else {
                    editing.choose_none();
                }
                adding_ = {.at = at};
                open_menu_ = true;
            }
            panning_ = false;
        }
    }

    const bool more = io.KeyShift || io.KeyCtrl;
    if (hovered && hand_ == Hand::none && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && !more) {
            // (A node with nothing in it takes it as a press.)
            if (hover_.what == Hit::What::node && !laid_.boxes[static_cast<std::size_t>(hover_.box)].is_any() &&
                editing.enter(editing.path_of(laid_.boxes[static_cast<std::size_t>(hover_.box)].id)))
                return;
            if (!hover_ && !frame.read_only) {
                adding_ = {.at = at};
                open_add_ = true;
                return;
            }
        }
        pressed_ = hover_;
        press_ = at;
        hand_ = Hand::pressed;
        const bool own = pressed_.what == Hit::What::node || pressed_.what == Hit::What::link;
        if (own) {
            const auto& choice = editing.choice();
            const bool chosen = pressed_.what == Hit::What::link ? choice.has(laid_.wires[static_cast<std::size_t>(pressed_.wire)].link)
                                                                 : laid_.boxes[static_cast<std::size_t>(pressed_.box)].is_any() ? choice.any : choice.has(laid_.boxes[static_cast<std::size_t>(pressed_.box)].id);
            if (more || !chosen) toggle(frame, pressed_, more);
        } else if (!pressed_ && !more) {
            editing.choose_none();
        }
    }
    const bool held = ImGui::IsMouseDown(ImGuiMouseButton_Left);
    if (hand_ == Hand::pressed) {
        if (!held) {
            // A click on one of several: it alone.
            if ((pressed_.what == Hit::What::node || pressed_.what == Hit::What::link) && !more) toggle(frame, pressed_, false);
            hand_ = Hand::none;
        } else if (ImGui::IsMouseDragging(ImGuiMouseButton_Left, threshold)) {
            hand_ = Hand::none;
            switch (pressed_.what) {
            case Hit::What::node:
                if (frame.read_only) break;
                any_was_.reset();
                for (const auto& box : laid_.boxes)
                    if (box.is_any()) any_was_ = box.rect.min;
                editing.begin(tr("Move"));
                hand_ = Hand::move;
                break;
            case Hit::What::handle: hand_ = Hand::link; break;
            case Hit::What::pin:
                if (frame.read_only) break;
                hand_ = Hand::link;
                // An input that takes one link and has it: that link's end.
                if (const auto& box = laid_.boxes[static_cast<std::size_t>(pressed_.box)]; box.pins[static_cast<std::size_t>(pressed_.pin)].pin->input) {
                    const auto& pin = *box.pins[static_cast<std::size_t>(pressed_.pin)].pin;
                    for (std::size_t i = 0; !pin.many && i < editing.links().size(); ++i)
                        if (editing.links()[i].to == box.id && editing.links()[i].to_pin == pin.name) hand_ = Hand::relink, relinked_ = i, relink_end_ = true;
                }
                break;
            case Hit::What::link: {
                if (frame.read_only) break;
                // By one of its ends: that end goes elsewhere.
                const auto& wire = laid_.wires[static_cast<std::size_t>(pressed_.wire)];
                const auto far = [&](const Point p) { return std::hypot(p.x - press_.x, p.y - press_.y); };
                const float near_end = far(wire.curve[3]), near_start = far(wire.curve[0]);
                if ((std::min)(near_end, near_start) * scale() > look::px(36.0f)) break;
                relinked_ = wire.link;
                relink_end_ = near_end <= near_start;
                hand_ = Hand::relink;
                break;
            }
            case Hit::What::nothing:
                box_before_ = more ? editing.choice() : graph::Choice{};
                hand_ = Hand::box;
                break;
            }
        }
    }
    const bool away = busy() && ImGui::IsKeyPressed(ImGuiKey_Escape, false);
    // Near the edge the canvas comes along.
    if (busy() && hand_ != Hand::minimap && held) {
        const float edge = look::px(24.0f), speed = 700.0f * io.DeltaTime;
        const auto push = [&](const float p, const float low, const float high) { return p < low + edge ? -speed : p > high - edge ? speed : 0.0f; };
        if (room_.x > edge * 6.0f && room_.y > edge * 6.0f)
            view.drag({-push(io.MousePos.x, origin_.x, origin_.x + room_.x), -push(io.MousePos.y, origin_.y, origin_.y + room_.y)});
    }
    switch (hand_) {
    case Hand::move:
        if (away) {
            editing.cancel();
            hand_ = Hand::none;
            break;
        }
        editing.move_chosen(at_mouse() - press_, !io.KeyCtrl, any_was_);
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
        if (!held) {
            editing.end();
            hand_ = Hand::none;
        }
        break;
    case Hand::box: {
        auto choice = box_before_;
        if (!away) {
            const auto in = graph::taken(laid_, graph::between(press_, at_mouse()));
            for (const int i : in.boxes) {
                const auto& box = laid_.boxes[static_cast<std::size_t>(i)];
                if (box.is_any()) choice.any = true;
                else if (!choice.has(box.id)) choice.nodes.push_back(box.id);
            }
            for (const int i : in.wires)
                if (const auto link = laid_.wires[static_cast<std::size_t>(i)].link; !choice.has(link)) choice.links.push_back(link);
        }
        editing.choose(std::move(choice));
        if (away || !held) hand_ = Hand::none, picked_ = !away;
        break;
    }
    case Hand::link:
        if (away) hand_ = Hand::none;
        else if (!held) {
            hand_ = Hand::none;
            drop_link(frame);
        }
        break;
    case Hand::relink:
        if (away) {
            hand_ = Hand::none;
        } else if (!held) {
            hand_ = Hand::none;
            const bool pins = editing.outer().links && editing.outer().links->pins;
            if (hover_.box < 0) {
                // A wire pulled off its pin and let go is gone.
                if (pins) {
                    editing.choose({.nodes = {}, .links = {relinked_}});
                    (void)editing.erase_chosen();
                }
                break;
            }
            const auto& box = laid_.boxes[static_cast<std::size_t>(hover_.box)];
            const std::string pin = hover_.what == Hit::What::pin ? box.pins[static_cast<std::size_t>(hover_.pin)].pin->name : std::string();
            if (pins && pin.empty()) break;
            if (const auto why = editing.relink(relinked_, relink_end_, box.id, pin); !why.empty()) look::toast(look::Icon::warning, why, look::Tone::warn);
        }
        break;
    default: break;
    }
}

void GraphCanvas::drop_link(const GraphCanvasFrame& frame) {
    auto& editing = *frame.editing;
    const auto aim = aim_at(editing, laid_, pressed_, hover_);
    if (aim.empty) {
        const auto& box = laid_.boxes[static_cast<std::size_t>(pressed_.box)];
        const auto* pin = pressed_.what == Hit::What::pin ? box.pins[static_cast<std::size_t>(pressed_.pin)].pin : nullptr;
        adding_ = {.at = at_mouse(), .other = box.id, .pin = pin ? pin->name : std::string(), .to_it = !pin || !pin->input};
        open_add_ = true;
        return;
    }
    const auto why = aim.why.empty() ? editing.link(aim.from, aim.from_pin, aim.to, aim.to_pin) : aim.why;
    if (!why.empty()) look::toast(look::Icon::warning, why, look::Tone::warn);
    else picked_ = true;
}

// --- its menu, the list of nodes to add --------------------------------------------------------------

void GraphCanvas::menu(const GraphCanvasFrame& frame) {
    if (std::exchange(open_menu_, false)) ImGui::OpenPopup("##graph_menu");
    if (!ImGui::BeginPopup("##graph_menu")) return;
    auto& editing = *frame.editing;
    const auto choice = editing.choice(); // (a click below changes it)
    const bool may = !frame.read_only;
    const auto item = [](const look::Icon icon, const char* text, const char* key = nullptr, const bool enabled = true) {
        return ImGui::MenuItem(look::label(icon, text).c_str(), key, false, enabled);
    };
    if (choice.nodes.size() == 1) {
        const auto id = choice.nodes.front();
        const auto* node = editing.node(id);
        const auto* kind = node ? editing.schema().node(node->kind) : nullptr;
        if (kind && !kind->contains.empty() && item(look::Icon::chevron_right, tr("Open what is inside"), tr("double click"))) (void)editing.enter(editing.path_of(id));
        if (frame.companion && frame.companion->may_enter(editing.document(), editing.path_of(id)) && item(look::Icon::play, tr("Make it the current one"))) frame.companion->enter(editing.path_of(id));
        if (const auto* start = editing.inside().empty() ? nullptr : start_type(editing.outer()); start && item(look::Icon::pin, tr("Begin with it"), nullptr, may && graph_start(editing) != id)) {
            const Owner owner{.what = Owner::What::outer};
            editing.set({&owner, 1}, start->name, graph::text(id));
        }
        if (item(look::Icon::edit, tr("Rename..."), "F2", may)) rename_ = true;
    }
    if (!choice.nodes.empty()) {
        if (editing.outer().ordered) {
            if (item(look::Icon::none, tr("Earlier in the order"), nullptr, may)) editing.shift_chosen(false);
            if (item(look::Icon::none, tr("Later in the order"), nullptr, may)) editing.shift_chosen(true);
        }
        ImGui::Separator();
        if (item(look::Icon::copy, tr("Copy"), "Ctrl+C")) copy(frame, false);
        if (item(look::Icon::none, tr("Cut"), "Ctrl+X", may)) copy(frame, true);
    } else if (choice.links.empty() && !choice.any) {
        if (item(look::Icon::plus, tr("Add a node..."), tr("Space"), may)) open_add_ = true;
    }
    if (choice.links.empty() || !choice.nodes.empty())
        if (item(look::Icon::none, tr("Paste"), "Ctrl+V", may)) {
            const char* text = ImGui::GetClipboardText();
            const auto error = editing.paste(text ? text : "", choice.nodes.empty() ? std::optional(adding_.at) : std::nullopt);
            if (!error.empty()) look::toast(look::Icon::warning, error, look::Tone::warn);
        }
    if (!choice.nodes.empty() && item(look::Icon::none, tr("Duplicate"), "Ctrl+D", may)) (void)editing.duplicate();
    if ((!choice.nodes.empty() || !choice.links.empty()) && item(look::Icon::trash, tr("Delete"), "Del", may)) (void)editing.erase_chosen();
    ImGui::Separator();
    if (item(look::Icon::none, tr("Choose all"), "Ctrl+A")) editing.choose_all();
    if (item(look::Icon::none, tr("Put in order"), nullptr, may)) arrange(frame);
    if (item(look::Icon::none, tr("Show all"), "Home")) show_all();
    if (!editing.inside().empty() && item(look::Icon::none, tr("One graph up"), "Backspace")) editing.leave();
    ImGui::EndPopup();
}

void GraphCanvas::add_list(const GraphCanvasFrame& frame) {
    auto& editing = *frame.editing;
    if (std::exchange(ask_add_, false)) {
        adding_ = {.at = on_canvas({origin_.x + room_.x * 0.5f - look::px(80.0f), origin_.y + room_.y * 0.5f - look::px(20.0f)})};
        open_add_ = true;
    }
    if (std::exchange(open_add_, false)) {
        search_[0] = '\0';
        row_ = 0;
        add_from_ = ImGui::GetIO().MousePos;
        if (!ImGui::IsMousePosValid(&add_from_)) add_from_ = on_screen(adding_.at);
        add_high_ = 0.0f;
        ImGui::OpenPopup("##graph_add");
    }
    const float wide = look::px(300.0f);
    // Whole in the editor's window, wherever the mouse is.
    const auto* viewport = ImGui::GetMainViewport();
    const float high = (std::min)(look::px(360.0f), viewport->WorkSize.y * 0.6f);
    ImGui::SetNextWindowSizeConstraints({wide, 0.0f}, {wide, FLT_MAX});
    const auto kept = [](const float at, const float size, const float low, const float room) { return (std::max)((std::min)(at, low + room - size), low); };
    const float tall = add_high_ > 0.0f ? add_high_ : high + ImGui::GetFrameHeightWithSpacing() * 2.0f;
    ImGui::SetNextWindowPos({kept(add_from_.x, wide, viewport->WorkPos.x, viewport->WorkSize.x), kept(add_from_.y, tall, viewport->WorkPos.y, viewport->WorkSize.y)});
    if (!ImGui::BeginPopup("##graph_add")) return;
    // (The tallest it was: it does not jump as the search finds less.)
    add_high_ = ImGui::IsWindowAppearing() ? 0.0f : (std::max)(add_high_, ImGui::GetWindowHeight());
    look::hint(adding_.other.empty() ? tr("What to add") : trf("What to add and link with \"%s\"", adding_.other == graph::any_node ? tr("From any") : adding_.other.c_str()).c_str());
    if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (look::search_field("##graph_add_search", tr("Search"), search_, sizeof search_)) row_ = 0;
    const auto wanted = ui::search_form(search_);
    struct Row {
        const graph::NodeKind* kind = nullptr;
        std::string group, name, note; // name: a thing it is made for (a clip)
        std::string property;
    };
    std::vector<Row> rows;
    const auto may = [&](const graph::NodeKind& kind) { return adding_.other.empty() || editing.may_link_new(kind.name, adding_.other, adding_.pin, adding_.to_it); };
    const auto fits = [&](const std::string_view text) { return ui::search_form(text).find(wanted) != std::string::npos; };
    for (const auto& kind : editing.schema().nodes) {
        if (!editing.may_add(kind.name) || !may(kind)) continue;
        if (wanted.empty() || fits(tr(kind.label.c_str())) || fits(kind.label) || fits(kind.name) || fits(tr(kind.group.c_str()))) rows.push_back({.kind = &kind, .group = kind.group});
    }
    // In the groups' order, as the schema has them.
    std::stable_sort(rows.begin(), rows.end(), [&](const Row& a, const Row& b) {
        const auto place = [&](const Row& r) {
            const auto& nodes = editing.schema().nodes;
            return std::find_if(nodes.begin(), nodes.end(), [&](const graph::NodeKind& k) { return k.group == r.group; }) - nodes.begin();
        };
        return place(a) < place(b);
    });
    // By the names of the things a kind is about: a clip at once with its name.
    for (const auto& kind : editing.schema().nodes) {
        if (!frame.companion || !editing.may_add(kind.name) || !may(kind)) continue;
        for (const auto& p : kind.properties) {
            if (!p.required || p.kind != PropertyKind::reference) continue;
            for (auto& name : frame.companion->names(p.refers))
                if (wanted.empty() || fits(name.name)) rows.push_back({.kind = &kind, .group = kind.label, .name = std::move(name.name), .note = std::move(name.note), .property = p.name});
            break;
        }
    }
    const int count = static_cast<int>(rows.size());
    if (ImGui::IsKeyPressed(ImGuiKey_DownArrow)) ++row_;
    if (ImGui::IsKeyPressed(ImGuiKey_UpArrow)) --row_;
    row_ = std::clamp(row_, 0, (std::max)(count - 1, 0));
    int taken = ImGui::IsKeyPressed(ImGuiKey_Enter, false) && count > 0 ? row_ : -1;
    // As tall as what is found, up to that.
    ImGui::SetNextWindowSizeConstraints({0.0f, 0.0f}, {FLT_MAX, high});
    if (ImGui::BeginChild("##graph_add_rows", {wide - ImGui::GetStyle().WindowPadding.x * 2.0f, 0.0f}, ImGuiChildFlags_AutoResizeY)) {
        std::string group;
        for (int i = 0; i < count; ++i) {
            const auto& row = rows[static_cast<std::size_t>(i)];
            const auto title = row.name.empty() ? row.group : row.group + ":";
            if (title != group) {
                group = title;
                const look::FontScope small(look::Font::caption);
                ImGui::TextDisabled("%s", tr(row.group.c_str()));
            }
            ImGui::PushID(i);
            const auto icon = frame.companion ? frame.companion->icon(*row.kind) : look::Icon::file;
            const std::string text = row.name.empty() ? std::string(tr(row.kind->label.c_str())) : row.name;
            if (ImGui::Selectable(look::label(icon, text.c_str()).c_str(), i == row_)) taken = i;
            if (!row.note.empty()) look::row_note(row.note.c_str());
            if (i == row_ && (ImGui::IsKeyPressed(ImGuiKey_DownArrow) || ImGui::IsKeyPressed(ImGuiKey_UpArrow))) ImGui::SetScrollHereY(0.5f);
            ImGui::PopID();
        }
        if (count == 0) look::hint(tr("Nothing found."));
    }
    ImGui::EndChild();
    if (taken >= 0) {
        const auto& row = rows[static_cast<std::size_t>(taken)];
        graph::Properties properties;
        if (!row.name.empty()) properties.set(row.property, graph::text(row.name));
        std::string id;
        const std::string wanted_id = row.name;
        std::string error;
        if (adding_.other.empty()) {
            error = editing.add(row.kind->name, adding_.at, id, wanted_id, properties);
        } else {
            error = editing.together(trf("New node: %s", tr(row.kind->label.c_str())), [&] {
                auto why = editing.add_linked(row.kind->name, adding_.at, adding_.other, adding_.pin, adding_.to_it, id, properties);
                if (why.empty() && !wanted_id.empty() && graph::good_id(wanted_id) && !editing.node(wanted_id)) (void)editing.rename(id, wanted_id);
                return why;
            });
        }
        if (!error.empty()) look::toast(look::Icon::warning, error, look::Tone::warn);
        picked_ = true;
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

// --- drawing ------------------------------------------------------------------------------------------

void GraphCanvas::draw_grid(ImDrawList& list) const {
    const float ui = look::scale(), fine = graph::canvas::grid * scale();
    const auto first = on_canvas(origin_);
    const auto lines = [&](const float step, const ImU32 colour) {
        const float pixels = step * scale();
        for (float x = (std::ceil(first.x / step) * step - first.x) * scale(); x < room_.x; x += pixels) list.AddLine({std::floor(origin_.x + x), origin_.y}, {std::floor(origin_.x + x), origin_.y + room_.y}, colour);
        for (float y = (std::ceil(first.y / step) * step - first.y) * scale(); y < room_.y; y += pixels) list.AddLine({origin_.x, std::floor(origin_.y + y)}, {origin_.x + room_.x, std::floor(origin_.y + y)}, colour);
    };
    const float shown = std::clamp((fine / ui - 6.0f) / 10.0f, 0.0f, 1.0f);
    if (shown > 0.0f) lines(graph::canvas::grid, look::u32(colour::border_soft, 0.35f * shown));
    lines(graph::canvas::grid * 5.0f, look::u32(colour::border_soft, 0.75f));
}

void GraphCanvas::draw_wire(ImDrawList& list, const graph::Wire& wire, const ImU32 colour, const float thick, const bool arrow) const {
    const auto a = on_screen(wire.curve[0]), b = on_screen(wire.curve[1]), c = on_screen(wire.curve[2]), d = on_screen(wire.curve[3]);
    if (!arrow) {
        list.AddBezierCubic(a, b, c, d, colour, thick);
        return;
    }
    // Its head at the node, the line up to it.
    const float size = (std::max)(9.0f * scale(), look::px(4.0f)) + thick;
    ImVec2 way{d.x - c.x, d.y - c.y};
    const float length = (std::max)(std::hypot(way.x, way.y), 0.001f);
    way = {way.x / length, way.y / length};
    const ImVec2 foot{d.x - way.x * size, d.y - way.y * size};
    list.AddBezierCubic(a, b, c, foot, colour, thick);
    list.AddTriangleFilled(d, {foot.x - way.y * size * 0.5f, foot.y + way.x * size * 0.5f}, {foot.x + way.y * size * 0.5f, foot.y - way.x * size * 0.5f}, colour);
}

void GraphCanvas::draw_wires(ImDrawList& list, const GraphCanvasFrame& frame) {
    const auto& editing = *frame.editing;
    const auto& outer = editing.outer();
    const bool pins = outer.links && outer.links->pins;
    const Rect seen{on_canvas(origin_), on_canvas({origin_.x + room_.x, origin_.y + room_.y})};
    const float size = scale(), ui = look::scale();
    ImFont* font = look::font(look::Font::text);
    const float text = font->FontSize / ui * size;
    const std::map<std::size_t, GraphLive::Link>* live = nullptr;
    if (frame.live)
        if (const auto it = frame.live->links.find(editing.inside()); it != frame.live->links.end()) live = &it->second;
    for (std::size_t i = 0; i < laid_.wires.size(); ++i) {
        const auto& wire = laid_.wires[i];
        if (!wire.bounds().grown(20.0f).meets(seen)) continue;
        const bool chosen = editing.choice().has(wire.link), hovered = hover_.what == Hit::What::link && hover_.wire == static_cast<int>(i);
        const auto mark = link_marks_.find(wire.link);
        if (hand_ == Hand::relink && relinked_ == wire.link) continue; // it is in the hand
        ImVec4 tone = mixed(colour::text_faint, colour::text_dim, 0.35f);
        if (pins) {
            const auto& link = editing.links()[wire.link];
            const auto* node = editing.node(link.from);
            const auto* kind = node ? editing.schema().node(node->kind) : nullptr;
            if (kind)
                for (const auto& p : kind->pins)
                    if (!p.input && p.name == link.from_pin) tone = graph_pin_colour(editing.schema(), p.type);
        }
        if (mark != link_marks_.end()) tone = mark->second ? colour::bad : colour::warn;
        if (hovered) tone = mixed(tone, colour::text, 0.6f);
        if (chosen) tone = colour::accent_hovered;
        const float thick = (std::max)((chosen ? 3.0f : hovered ? 2.6f : 2.0f) * size, ui * (chosen ? 2.0f : 1.0f));
        draw_wire(list, wire, look::u32(tone), thick, !pins);
        // The way that is gone now: from its beginning on.
        if (live)
            if (const auto now = live->find(wire.link); now != live->end()) {
                const float share = std::clamp(now->second.share, 0.0f, 1.0f);
                constexpr int pieces = 32;
                for (int k = 0; k < pieces && static_cast<float>(k) / pieces < share; ++k)
                    list.AddLine(on_screen(wire.point(static_cast<float>(k) / pieces)), on_screen(wire.point((std::min)(static_cast<float>(k + 1) / pieces, share))), look::u32(colour::good), thick * 1.6f);
                list.AddCircleFilled(on_screen(wire.point(share)), (std::max)(6.0f * size, 3.0f * ui), look::u32(colour::good));
            }
        if (wire.text.empty() || text < 7.0f * ui) continue;
        // (The words of a long line of nodes are seen where they are.)
        const auto low = on_screen(wire.label.min), high = on_screen(wire.label.max);
        list.AddRectFilled(low, high, look::u32(chosen ? colour::accent_soft : colour::panel, 0.94f), 5.0f * size);
        list.AddRect(low, high, look::u32(chosen ? colour::accent : colour::border, hovered || chosen ? 1.0f : 0.7f), 5.0f * size);
        list.AddText(font, text, {low.x + 6.0f * size, (low.y + high.y - text) * 0.5f}, look::u32(chosen || hovered ? colour::text : colour::text_dim), wire.text.c_str());
    }
}

void GraphCanvas::draw_node(ImDrawList& list, const GraphCanvasFrame& frame, const graph::NodeBox& box) {
    const auto& editing = *frame.editing;
    const auto& schema = editing.schema();
    const float size = scale(), ui = look::scale(), round = 6.0f * size;
    const auto low = on_screen(box.rect.min), high = on_screen(box.rect.max);
    const auto* node = box.is_any() ? nullptr : &editing.nodes()[box.node];
    const auto* kind = node ? schema.node(node->kind) : nullptr;
    const bool chosen = box.is_any() ? editing.choice().any : editing.choice().has(box.id);
    const bool hovered = hover_.box >= 0 && &laid_.boxes[static_cast<std::size_t>(hover_.box)] == &box;
    const auto path = box.is_any() ? std::string() : editing.path_of(box.id);
    const GraphLive::Node* live = nullptr;
    if (frame.live && node)
        if (const auto it = frame.live->nodes.find(path); it != frame.live->nodes.end()) live = &it->second;
    ImFont* font = look::font(look::Font::text);
    ImFont* bold = look::font(look::Font::bold);
    const float text = font->FontSize / ui * size, title = bold->FontSize / ui * size;
    const ImVec4 head = !node ? ImVec4{0.250f, 0.285f, 0.350f, 1.0f} : kind ? graph_group_colour(schema, kind->group) : ImVec4{0.420f, 0.200f, 0.190f, 1.0f};
    const float header = graph::canvas::head * size;

    list.AddRectFilled({low.x + 2.0f * size, low.y + 3.0f * size}, {high.x + 2.0f * size, high.y + 4.0f * size}, IM_COL32(0, 0, 0, 70), round);
    if (live && live->weight > 0.001f) {
        const float glow = std::clamp(live->weight, 0.0f, 1.0f), out = (live->current ? 5.0f : 3.0f) * (std::max)(size, 0.5f * ui);
        list.AddRectFilled({low.x - out, low.y - out}, {high.x + out, high.y + out}, look::u32(colour::good, 0.15f + 0.45f * glow), round + out);
    }
    if (!box.is_any()) list.AddRectFilled(low, high, look::u32(colour::raised), round);
    // Of a small one its name is all there is room for.
    const bool names_only = text < 7.5f * ui;
    if (box.is_any()) list.AddRectFilled(low, high, look::u32(head), (high.y - low.y) * 0.5f);
    else if (names_only || box.lines.empty()) list.AddRectFilled(low, high, look::u32(head), round);
    else list.AddRectFilled(low, {high.x, low.y + header}, look::u32(head), round, ImDrawFlags_RoundCornersTop);
    if (names_only) {
        const float own = std::clamp((high.y - low.y) * 0.62f, title, 11.0f * ui);
        const auto name = box.is_any() ? std::string(tr("From any")) : box.id;
        if (own >= 7.0f * ui) {
            const float room = high.x - low.x - 6.0f * ui;
            const auto shown = fitted(bold, own, name, room);
            const float wide = bold->CalcTextSizeA(own, FLT_MAX, 0.0f, shown.c_str()).x;
            if (wide <= room + 1.0f) list.AddText(bold, own, {(low.x + high.x - wide) * 0.5f, (low.y + high.y - own) * 0.5f}, look::u32(colour::text), shown.c_str());
        }
    } else {
        float x = low.x + graph::canvas::pad * size;
        const float y = low.y + (header - title) * 0.5f;
        const auto icon = box.is_any() ? look::Icon::layers : !kind ? look::Icon::help : frame.companion ? frame.companion->icon(*kind) : look::Icon::file;
        list.AddText(font, title, {x, y}, look::u32(colour::text, 0.85f), look::glyph(icon));
        x += 24.0f * size;
        list.AddText(bold, title, {x, y}, look::u32(colour::text), box.is_any() ? tr("From any") : box.id.c_str());
        float line = low.y + header + graph::canvas::pad * 0.5f * size;
        for (const auto& words : box.lines) {
            list.AddText(font, text, {low.x + graph::canvas::pad * size, line + (graph::canvas::line * size - text) * 0.5f}, look::u32(colour::text_dim), words.c_str());
            line += graph::canvas::line * size;
        }
    }
    // How far it is along its own course, at the bottom.
    if (live && live->phase >= 0.0f) {
        const float strip = (std::max)(3.0f * size, 2.0f * ui);
        list.AddRectFilled({low.x + round, high.y - strip}, {high.x - round, high.y}, look::u32(colour::field), strip * 0.5f);
        list.AddRectFilled({low.x + round, high.y - strip}, {low.x + round + (high.x - low.x - round * 2.0f) * std::clamp(live->phase, 0.0f, 1.0f), high.y}, look::u32(colour::good), strip * 0.5f);
    }
    if (live && live->weight > 0.001f && live->weight < 0.999f && !names_only) {
        const auto share = trf("%d %%", static_cast<int>(std::lround(live->weight * 100.0f)));
        const float wide = font->CalcTextSizeA(text, FLT_MAX, 0.0f, share.c_str()).x;
        list.AddText(font, text, {high.x - wide, low.y - text - 6.0f * size}, look::u32(colour::good), share.c_str());
    }
    for (std::size_t i = 0; i < box.pins.size(); ++i) {
        const auto& pin = box.pins[i];
        const auto at = on_screen(pin.at);
        const bool under = hovered && hover_.what == Hit::What::pin && hover_.pin == static_cast<int>(i);
        const auto tone = look::u32(graph_pin_colour(schema, pin.pin->type));
        const float radius = graph::canvas::pin_radius * size * (under ? 1.4f : 1.0f);
        const bool linked = std::any_of(editing.links().begin(), editing.links().end(), [&](const graph::Link& l) {
            return pin.pin->input ? l.to == box.id && l.to_pin == pin.pin->name : l.from == box.id && l.from_pin == pin.pin->name;
        });
        list.AddCircleFilled(at, radius, linked || under ? tone : look::u32(colour::panel));
        list.AddCircle(at, radius, tone, 0, (std::max)(1.6f * size, 1.0f));
        if (names_only || pin.pin->label.empty()) continue;
        const char* label = tr(pin.pin->label.c_str());
        const float wide = font->CalcTextSizeA(text, FLT_MAX, 0.0f, label).x, off = (graph::canvas::pin_radius + 6.0f) * size;
        list.AddText(font, text, {pin.pin->input ? at.x + off : at.x - off - wide, at.y - text * 0.5f}, look::u32(colour::text_dim), label);
    }
    list.AddRect(low, high, look::u32(chosen ? colour::accent_hovered : hovered ? colour::text_faint : colour::rim, chosen ? 1.0f : 0.8f), box.is_any() ? (high.y - low.y) * 0.5f : round, 0,
                 chosen ? (std::max)(2.0f * size, 2.0f * ui) : (std::max)(size, 1.0f));
    if (box.handle && !frame.read_only) {
        const auto at = on_screen(*box.handle);
        const bool under = hovered && hover_.what == Hit::What::handle;
        const float radius = graph::canvas::handle_radius * size * (under ? 1.35f : 0.8f);
        if (radius >= 2.0f * ui) {
            list.AddCircleFilled(at, radius, look::u32(under ? colour::accent : hovered || chosen ? colour::accent_soft : colour::field));
            list.AddCircle(at, radius, look::u32(under ? colour::text : colour::rim), 0, (std::max)(size, 1.0f));
        }
    }
    if (const auto mark = node ? node_marks_.find(path) : node_marks_.end(); mark != node_marks_.end()) {
        const auto tone = mark->second ? colour::bad : colour::warn;
        const float dot = (std::max)(9.0f * size, 6.0f * ui);
        const ImVec2 at{high.x - 2.0f * size, low.y + 2.0f * size};
        list.AddCircleFilled(at, dot, look::u32(tone));
        const float own = dot * 1.7f;
        const float wide = bold->CalcTextSizeA(own, FLT_MAX, 0.0f, "!").x;
        list.AddText(bold, own, {at.x - wide * 0.5f, at.y - own * 0.5f}, look::u32(colour::base), "!");
    }
    // What the graph begins with: an arrow into it out of nowhere.
    if (node && graph_start(editing) == box.id) {
        const float y = low.y + header * 0.5f, reach = 30.0f * size, head_size = (std::max)(7.0f * size, 4.0f * ui);
        const auto tone = look::u32(colour::good);
        list.AddCircleFilled({low.x - reach, y}, (std::max)(4.5f * size, 2.5f * ui), tone);
        list.AddLine({low.x - reach, y}, {low.x - head_size, y}, tone, (std::max)(2.0f * size, 1.0f));
        list.AddTriangleFilled({low.x - 1.0f, y}, {low.x - head_size, y - head_size * 0.55f}, {low.x - head_size, y + head_size * 0.55f}, tone);
        if (!names_only) {
            const char* words = tr("Beginning");
            list.AddText(font, text * 0.86f, {low.x + 2.0f * size, low.y - text - 2.0f * size}, tone, words);
        }
    }
    // Its place in the order, where that means something.
    if (node && editing.outer().ordered && !names_only) {
        const auto place = std::to_string(box.node + 1);
        const float wide = bold->CalcTextSizeA(title, FLT_MAX, 0.0f, place.c_str()).x;
        list.AddText(bold, title, {low.x - wide - 10.0f * size, low.y + (header - title) * 0.5f}, look::u32(colour::text_faint), place.c_str());
    }
}

void GraphCanvas::draw_pulled(ImDrawList& list, const GraphCanvasFrame& frame) {
    if (hand_ == Hand::box) {
        const auto rect = graph::between(press_, at_mouse());
        list.AddRectFilled(on_screen(rect.min), on_screen(rect.max), look::u32(colour::accent, 0.14f));
        list.AddRect(on_screen(rect.min), on_screen(rect.max), look::u32(colour::accent, 0.9f));
        return;
    }
    if (hand_ != Hand::link && hand_ != Hand::relink) return;
    const auto& editing = *frame.editing;
    const auto mouse = at_mouse();
    std::string words;
    bool bad = false;
    graph::Wire wire;
    if (hand_ == Hand::link) {
        const auto& from = laid_.boxes[static_cast<std::size_t>(pressed_.box)];
        wire = graph::pulled(from, pressed_.what == Hit::What::pin ? from.pins[static_cast<std::size_t>(pressed_.pin)].pin : nullptr, mouse);
        // (Over the node it goes from still: nothing is said yet.)
        const auto aim = aim_at(editing, laid_, pressed_, hover_);
        if (aim.empty) words = tr("Let go: a new node");
        else if (hover_.box != pressed_.box || aim.why.empty()) words = aim.why, bad = !aim.why.empty();
    } else {
        const auto& link = editing.links()[relinked_];
        const int fixed = laid_.box_of(relink_end_ ? link.from : link.to);
        if (fixed < 0) return;
        const auto& from = laid_.boxes[static_cast<std::size_t>(fixed)];
        const graph::Pin* pin = nullptr;
        for (const auto& p : from.pins)
            if (p.pin->input != relink_end_ && p.pin->name == (relink_end_ ? link.from_pin : link.to_pin)) pin = p.pin;
        wire = graph::pulled(from, pin, mouse);
        if (!relink_end_ && !pin) std::reverse(wire.curve.begin(), wire.curve.end());
    }
    const auto tone = look::u32(bad ? colour::bad : colour::accent_hovered);
    draw_wire(list, wire, tone, (std::max)(2.6f * scale(), 2.0f * look::scale()), !(editing.outer().links && editing.outer().links->pins));
    if (words.empty()) return;
    ImFont* font = look::font(look::Font::text);
    const auto at = ImGui::GetIO().MousePos;
    const float pad = look::px(6.0f), wrap = look::px(320.0f);
    const auto size = font->CalcTextSizeA(font->FontSize, FLT_MAX, wrap, words.c_str());
    ImVec2 low{at.x + look::px(16.0f), at.y + look::px(12.0f)};
    low.x = (std::max)((std::min)(low.x, origin_.x + room_.x - size.x - pad * 3.0f), origin_.x);
    low.y = (std::max)((std::min)(low.y, origin_.y + room_.y - size.y - pad * 3.0f), origin_.y);
    list.AddRectFilled(low, {low.x + size.x + pad * 2.0f, low.y + size.y + pad * 2.0f}, look::u32(colour::base, 0.95f), look::px(5.0f));
    list.AddRect(low, {low.x + size.x + pad * 2.0f, low.y + size.y + pad * 2.0f}, look::u32(bad ? colour::bad : colour::border), look::px(5.0f));
    list.AddText(font, font->FontSize, {low.x + pad, low.y + pad}, look::u32(bad ? colour::bad : colour::text), words.c_str(), nullptr, wrap);
}

// The whole of a graph too large for the window, what is shown of it a
// rectangle: a drag there moves the view.
void GraphCanvas::draw_minimap(const GraphCanvasFrame& frame) {
    const Rect seen{on_canvas(origin_), on_canvas({origin_.x + room_.x, origin_.y + room_.y})};
    const auto& all = laid_.bounds;
    const bool whole = seen.min.x <= all.min.x && seen.min.y <= all.min.y && seen.max.x >= all.max.x && seen.max.y >= all.max.y;
    const ImVec2 most{look::px(190.0f), look::px(130.0f)};
    if (laid_.boxes.empty() || (whole && hand_ != Hand::minimap) || room_.x < most.x * 2.4f || room_.y < most.y * 2.2f) return;
    const auto shown = graph::joined(all, seen).grown(20.0f);
    const float k = (std::min)(most.x / shown.width(), most.y / shown.height());
    const ImVec2 size{shown.width() * k, shown.height() * k};
    const float gap = look::px(10.0f);
    const ImVec2 low{origin_.x + room_.x - size.x - gap, origin_.y + room_.y - size.y - gap};
    ImGui::SetCursorScreenPos(low);
    ImGui::InvisibleButton("##minimap", size);
    if (ImGui::IsItemActive()) {
        hand_ = Hand::minimap;
        const auto mouse = ImGui::GetIO().MousePos;
        const Point centre{shown.min.x + (mouse.x - low.x) / k, shown.min.y + (mouse.y - low.y) / k};
        auto& view = views_[inside_];
        view.at = centre - Point{seen.width(), seen.height()} * 0.5f;
    } else if (hand_ == Hand::minimap) {
        hand_ = Hand::none;
    }
    auto& list = *ImGui::GetWindowDrawList();
    const auto at = [&](const Point p) { return ImVec2{low.x + (p.x - shown.min.x) * k, low.y + (p.y - shown.min.y) * k}; };
    list.AddRectFilled(low, {low.x + size.x, low.y + size.y}, look::u32(colour::panel, 0.92f), look::px(4.0f));
    for (const auto& box : laid_.boxes) {
        const auto* node = box.is_any() ? nullptr : &frame.editing->nodes()[box.node];
        const auto* kind = node ? frame.editing->schema().node(node->kind) : nullptr;
        const bool chosen = node && frame.editing->choice().has(box.id);
        const auto a = at(box.rect.min), b = at(box.rect.max);
        const auto tone = chosen ? colour::accent_hovered : kind ? mixed(graph_group_colour(frame.editing->schema(), kind->group), colour::text, 0.2f) : colour::text_faint;
        list.AddRectFilled(a, {(std::max)(b.x, a.x + 2.0f), (std::max)(b.y, a.y + 2.0f)}, look::u32(tone));
    }
    list.PushClipRect(low, {low.x + size.x, low.y + size.y}, true);
    list.AddRect(at(seen.min), at(seen.max), look::u32(colour::text_dim), 0.0f, 0, look::px(1.5f));
    list.PopClipRect();
    list.AddRect(low, {low.x + size.x, low.y + size.y}, look::u32(colour::rim), look::px(4.0f));
}

// The scale at the bottom left: smaller, as it is (a click: 100 %), larger.
void GraphCanvas::draw_zoom() {
    const look::ButtonLook quiet{.quiet = true};
    const auto now = trf("%d %%", static_cast<int>(std::lround(zoom_ * 100.0f)));
    const float high = ImGui::GetFrameHeight(), gap = look::px(8.0f);
    const float wide = look::button_width(look::Icon::minus, "##less", quiet) + look::button_width(look::Icon::plus, "##larger", quiet) + look::px(64.0f);
    if (room_.x < wide * 2.0f || room_.y < high * 4.0f) return;
    const ImVec2 low{origin_.x + gap, origin_.y + room_.y - high - gap};
    ImGui::GetWindowDrawList()->AddRectFilled({low.x - look::px(3.0f), low.y - look::px(2.0f)}, {low.x + wide + look::px(3.0f), low.y + high + look::px(2.0f)}, look::u32(colour::panel, 0.9f), look::px(5.0f));
    ImGui::SetCursorScreenPos(low);
    const ImVec2 middle{room_.x * 0.5f / look::scale(), room_.y * 0.5f / look::scale()};
    auto& view = views_[inside_];
    if (look::button(look::Icon::minus, "##less", quiet)) view.zoom_at({middle.x, middle.y}, 1.0f / 1.25f);
    ImGui::SameLine(0.0f, 0.0f);
    if (look::button(look::Icon::none, (now + "##same").c_str(), {.quiet = true, .width = look::px(64.0f)})) view.zoom_at({middle.x, middle.y}, 1.0f / view.zoom);
    ImGui::SameLine(0.0f, 0.0f);
    if (look::button(look::Icon::plus, "##larger", quiet)) view.zoom_at({middle.x, middle.y}, 1.25f);
}

void GraphCanvas::settle(const GraphCanvasFrame& frame) {
    const auto& editing = *frame.editing;
    lay(frame);
    marks(frame);
    if (room_.x <= 1.0f || room_.y <= 1.0f) return; // not drawn yet
    const Point window{room_.x / look::scale(), room_.y / look::scale()};
    // Another graph: as it was left, one not seen yet whole.
    if (!entered_ || inside_ != editing.inside()) {
        entered_ = true;
        inside_ = editing.inside();
        if (!views_.contains(inside_)) ask_all_ = true;
        hand_ = Hand::none;
    }
    auto& view = views_[inside_];
    // The whole of it shown and not moved since: the window has another
    // size, it is whole in that too.
    if (whole_ && whole_->zoom == view.zoom && whole_->at.x == view.at.x && whole_->at.y == view.at.y &&
        (std::abs(whole_in_.x - window.x) > 0.5f || std::abs(whole_in_.y - window.y) > 0.5f))
        ask_all_ = true;
    if (std::exchange(ask_all_, false)) {
        view.show(laid_.boxes.empty() ? Rect{{-200, -100}, {200, 100}} : laid_.bounds.grown(10.0f), window, (std::min)({40.0f, window.x * 0.08f, window.y * 0.08f}), 1.0f);
        whole_ = view, whole_in_ = window;
    }
    if (std::exchange(ask_chosen_, false)) {
        const auto rect = chosen_bounds(editing);
        if (view.zoom < 0.45f) view.show(rect, window, 60.0f, 1.0f);
        view.bring(rect, window, (std::min)({60.0f, window.x * 0.2f, window.y * 0.2f}) * 1.0f);
    }
    if (ask_zoom_) view.zoom_at(window * 0.5f, *std::exchange(ask_zoom_, std::nullopt) / view.zoom);
    zoom_ = view.zoom;
}

void GraphCanvas::draw(const GraphCanvasFrame& frame, const ImVec2 size) {
    const auto began = std::chrono::steady_clock::now();
    auto& editing = *frame.editing;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0.0f, 0.0f});
    ImGui::PushStyleColor(ImGuiCol_ChildBg, colour::base);
    ImGui::BeginChild("##graph_canvas", size, ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoMove);
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
    origin_ = ImGui::GetCursorScreenPos();
    room_ = ImGui::GetContentRegionAvail();
    room_ = {(std::max)(room_.x, 2.0f), (std::max)(room_.y, 2.0f)};
    settle(frame);
    const auto& view = views_[inside_];

    ImGui::SetNextItemAllowOverlap();
    ImGui::InvisibleButton("##canvas", room_, button_flags);
    const bool hovered = ImGui::IsItemHovered();
    if (hovered) ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);
    mouse(frame, hovered);
    // What the mouse did is seen in the same frame.
    if (inside_ == editing.inside()) {
        lay(frame);
        marks(frame);
        zoom_ = view.zoom;
        auto& list = *ImGui::GetWindowDrawList();
        list.PushClipRect(origin_, {origin_.x + room_.x, origin_.y + room_.y}, true);
        draw_grid(list);
        draw_wires(list, frame);
        const Rect seen{on_canvas(origin_), on_canvas({origin_.x + room_.x, origin_.y + room_.y})};
        for (const auto& box : laid_.boxes)
            if (box.rect.grown(40.0f).meets(seen)) draw_node(list, frame, box);
        draw_pulled(list, frame);
        list.PopClipRect();
        if (editing.nodes().empty()) {
            ImGui::SetCursorScreenPos({origin_.x, origin_.y + room_.y * 0.25f});
            look::empty_state(look::Icon::graph, tr("Nothing here yet"), frame.read_only ? "" : tr("A double click or the right button adds a node."));
        }
        draw_minimap(frame);
        draw_zoom();
    }
    menu(frame);
    add_list(frame);
    ImGui::EndChild();
    draw_ms_ = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - began).count();
}

} // namespace openrts::editor
