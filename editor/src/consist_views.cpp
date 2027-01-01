// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "consist_views.hpp"

#include "consist_window.hpp"

#include <openrts/core/json5.hpp>
#include <openrts/ui/game_view.hpp>
#include <openrts/ui/layout.hpp>
#include <openrts/ui/look.hpp>
#include <openrts/ui/text.hpp>

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <string>
#include <string_view>
#include <utility>

namespace openrts::editor {

using ui::tr;
using ui::trf;
namespace json5 = core::json5;
namespace look = ui::look;

namespace {

constexpr const char* studio_id = "###editor_consist_studio";
// A car with its pantograph, m above the rails' foot: the closest zoom
// leaves it room in the side picture.
constexpr float tallest_car = 6.4f;
// A car with its roof's gear, m above the rails' foot: the picture is as
// tall as it needs at the zoom there is.
constexpr float usual_car = 5.4f;
// By itself a metre of the train is no smaller than this many font heights
// (a car's body two and a half lines tall).
constexpr float readable_em = 0.6f;
// By itself the picture shows about this much of a long train, m (a
// wide window: larger cars, not more of them).
constexpr float usual_shown = 110.0f;
// The side picture's height at least, font heights.
constexpr float least_tall_em = 5.5f;
// The studio's lens (the viewer's), radians: what a pixel is at the eye's distance.
constexpr float studio_fov = 0.60f;
// The pictures are let go this long after neither was shown (their window
// behind another's tab), s.
constexpr double held_unseen = 8.0;

[[nodiscard]] bool has(const std::span<const std::size_t> list, const std::size_t index) {
    return std::find(list.begin(), list.end(), index) != list.end();
}

[[nodiscard]] ImVec4 mix(const ImVec4& a, const ImVec4& b, const float t) {
    return {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t, a.w + (b.w - a.w) * t};
}

// The editor's own colours for the viewer's picture: the window's, so the
// picture's top goes into it, and the look's accent.
void theme_into(ConsistViewAsk& ask) {
    const auto back = ImGui::GetStyleColorVec4(ImGuiCol_WindowBg);
    const auto& mark = look::colour::accent;
    ask.background[0] = back.x, ask.background[1] = back.y, ask.background[2] = back.z;
    ask.accent[0] = mark.x, ask.accent[1] = mark.y, ask.accent[2] = mark.z;
}

// Text on the picture: a dark plate under it.
void plate_text(ImDrawList* draw, const ImVec2 at, const char* text) {
    const auto size = ImGui::CalcTextSize(text);
    const float pad = ImGui::GetFontSize() * 0.3f;
    draw->AddRectFilled({at.x - pad, at.y - pad * 0.5f}, {at.x + size.x + pad, at.y + size.y + pad * 0.5f}, look::u32(look::colour::base, 0.72f), pad);
    draw->AddText(at, look::u32(look::colour::text), text);
}

// The picture's own buttons: lower than the window's, they stand in a title's row.
struct LowButtons {
    LowButtons() {
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {look::px(8.0f), look::px(3.0f)});
    }
    ~LowButtons() {
        ImGui::PopStyleVar();
    }
    LowButtons(const LowButtons&) = delete;
    LowButtons& operator=(const LowButtons&) = delete;
};

} // namespace

float ConsistViews::side_height(const float available) {
    const float em = ImGui::GetFontSize();
    // In a short pane lower, for the table and its buttons under it to stay in view.
    return std::floor(std::clamp(available * 0.38f, em * 5.0f, em * 13.0f));
}

void ConsistViews::refresh(ConsistModel& model) {
    // Made again when the consist changes, and when a car's file does: a
    // file put where there was none, another length in it (the model reads
    // them again as the files are published anew, at the same revision).
    const auto& infos = model.infos();
    if (scene_made_ && scene_.key == consist_scene_key(infos, model.revision()) && scene_.cars.size() == model.cars().size()) return;
    scene_ = consist_scene(model.document(), infos, model.revision());
    scene_made_ = true;
}

void ConsistViews::fit_whole() {
    // The whole train in the width; a short one no larger than by itself.
    const float fit = consist_strip_fit(scene_, strip_.width, strip_.most);
    whole_ = usual_ > 0.0f && fit >= usual_;
    strip_.scale = whole_ ? usual_ : fit;
    strip_ = consist_strip_kept(scene_, strip_);
}

void ConsistViews::focus_car(const std::size_t index) {
    if (index >= scene_.cars.size()) return;
    const auto& car = scene_.cars[index];
    target_ = car.centre();
    target_height_ = 2.1f;
    distance_ = std::clamp(car.length * 1.05f + 5.0f, 10.0f, 400.0f);
    studio_framed_ = true;
}

void ConsistViews::frame_train() {
    target_ = 0.5f * scene_.length;
    target_height_ = 2.1f;
    distance_ = std::clamp(scene_.length * 0.78f + 14.0f, 14.0f, 1900.0f);
    studio_framed_ = true;
}

void ConsistViews::open_studio(const std::optional<std::size_t> car) {
    studio_open_ = studio_asked_ = true;
    if (car) studio_focus_ = car;
}

// The side picture's buttons and, before them, what the mouse does in it (or
// what is still on its way), at the right end of the row the section's
// title before it stands in: the picture keeps no band over the cars for
// them. A row of their own where the title leaves no room.
void ConsistViews::side_row(const std::span<const std::size_t> chosen) {
    const float em = ImGui::GetFontSize();
    // As the picture was last drawn.
    const float total = scene_.length + 2.0f * consist_strip_margin;
    const bool laid = strip_.width > 0.0f && strip_.scale > 0.0f && usual_ > 0.0f;
    const bool all_shown = laid && strip_.width / strip_.scale >= total - 0.01f;
    // The whole train shown smaller than by itself: back to that; all of
    // it there no smaller: nothing to do.
    const bool smaller = laid && strip_.scale < usual_ - 0.001f;
    const std::string zoom_label = std::string(all_shown && smaller ? tr("Closer") : tr("Whole train")) + "##side_zoom";
    const std::string studio_label = std::string(tr("Studio")) + "##side_studio";
    const look::Icon zoom_icon = all_shown && smaller ? look::Icon::search : look::Icon::fullscreen;
    const bool any = !scene_.cars.empty();
    const look::ButtonLook zoom_look{.enabled = any && laid && !(all_shown && !smaller)}, studio_look{.enabled = any};
    const LowButtons low;
    const float spacing = look::px(6.0f);
    const float buttons = look::button_width(zoom_icon, zoom_label.c_str(), zoom_look) + spacing + look::button_width(look::Icon::cube, studio_label.c_str(), studio_look);
    const bool loading = side_last_.loading > 0;
    const std::string note = loading ? trf("Models loading: %d", side_last_.loading) : std::string(any ? tr("Wheel: zoom. Drag a car: move it.") : "");
    const float note_width = note.empty() ? 0.0f : ImGui::CalcTextSize(note.c_str()).x;

    // The title's row: from its text's end to the pane's right edge.
    const ImVec2 title_min = ImGui::GetItemRectMin(), title_max = ImGui::GetItemRectMax();
    const float right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
    const float room = right - title_max.x - em * 1.5f; // a piece of the title's rule stays
    const bool in_row = room >= buttons;
    const float lower = in_row ? look::px(1.0f) : 0.0f; // their text on the title's line
    if (in_row) {
        const bool with_note = note_width > 0.0f && room >= buttons + note_width + em;
        const float from = right - buttons - (with_note ? note_width + em : 0.0f);
        // The title's rule ends before them.
        auto* draw = ImGui::GetWindowDrawList();
        draw->AddRectFilled({from - look::px(8.0f), title_min.y}, {right, title_max.y + look::px(3.0f)}, ImGui::GetColorU32(ImGuiCol_WindowBg));
        if (with_note) draw->AddText({from, title_max.y - ImGui::GetTextLineHeight()}, look::u32(loading ? look::colour::text : look::colour::text_dim), note.c_str());
        ImGui::SameLine(0.0f, 0.0f);
        ImGui::SetCursorScreenPos({right - buttons, title_min.y + lower});
    }
    if (look::button(zoom_icon, zoom_label.c_str(), zoom_look)) {
        if (all_shown) whole_ = true;
        else fit_whole();
    }
    ImGui::SameLine(0.0f, spacing);
    if (in_row) ImGui::SetCursorPosY(ImGui::GetCursorPosY() + lower);
    if (look::button(look::Icon::cube, studio_label.c_str(), studio_look)) open_studio(chosen.empty() ? std::optional<std::size_t>{} : chosen.front());
}

ConsistViews::Done ConsistViews::side(ConsistModel& model, const Bridge* bridge, const float height, const std::span<const std::size_t> chosen,
                                      const std::span<const std::size_t> errors, const std::span<const std::size_t> warnings) {
    Done done;
    refresh(model);
    side_shown_ = true;
    side_row(chosen);
    auto& io = ImGui::GetIO();
    const float em = ImGui::GetFontSize();
    const float width = std::floor((std::max)(ImGui::GetContentRegionAvail().x, em * 8.0f));
    // Under the picture: the whole train small, the part shown framed.
    const float along = std::floor(em * 1.25f), gap = look::px(3.0f);
    const float most_tall = std::floor((std::max)(height - along - gap, em * 4.0f));
    // The rails' foot above the picture's bottom edge (the cars' numbers
    // under it); a little room over the cars.
    const float ground = std::floor(em * 1.75f), headroom = look::px(6.0f);
    const float rise = std::cos(consist_side_pitch);

    // The window on the train: by itself a car is as large whatever the
    // train (about usual_shown metres across, its cars readable), so the
    // picture is as tall with one car as with seventy and nothing under it
    // moves as cars come; then as the wheel and the small train under the
    // picture leave it.
    strip_.width = width;
    strip_.most = (std::max)((most_tall - ground - headroom) / (tallest_car * rise), 2.0f);
    usual_ = (std::min)((std::max)(em * readable_em, width / usual_shown), strip_.most);
    if (whole_) strip_.scale = usual_;
    // A car chosen elsewhere (the table) is brought into the picture.
    const auto first_chosen = chosen.empty() ? std::optional<std::size_t>{} : chosen.front();
    if (first_chosen != last_chosen_) {
        last_chosen_ = first_chosen;
        if (first_chosen && !show_car_) show_car_ = first_chosen;
    }
    strip_ = consist_strip_kept(scene_, strip_);
    if (show_car_) strip_ = consist_strip_showing(scene_, strip_, *std::exchange(show_car_, std::nullopt));
    // As tall as its cars need at this zoom: a strip of the train far off,
    // all the room there is close by.
    const float tall = std::floor(std::clamp(ground + headroom + strip_.scale * usual_car * rise, (std::min)(em * least_tall_em, most_tall), most_tall));
    side_height_ = tall;

    ImGui::InvisibleButton("##train", {width, tall}, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonMiddle | ImGuiButtonFlags_MouseButtonRight);
    const bool hovered = ImGui::IsItemHovered(), active = ImGui::IsItemActive();
    const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
    ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);
    ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelX);
    const float mouse_x = io.MousePos.x - a.x;
    // A row of the picture `up` metres above the rails' foot.
    const auto row_of = [&](const float up) { return b.y - ground - up * rise * strip_.scale; };
    std::optional<std::size_t> under;
    if ((hovered || active) && io.MousePos.y >= row_of(tallest_car)) under = scene_.car_at(strip_.metres_at(mouse_x));

    if (ImGui::IsItemActivated()) {
        pressed_.reset();
        dragging_ = false;
        press_x_ = io.MousePos.x;
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left) && under) pressed_ = under;
        panning_ = !pressed_;
    }
    if (active) {
        if (panning_) {
            if (io.MouseDelta.x != 0.0f) {
                strip_.start -= io.MouseDelta.x / strip_.scale;
                whole_ = false;
            }
        } else if (pressed_ && !dragging_ && std::abs(io.MousePos.x - press_x_) > io.MouseDragThreshold) {
            dragging_ = true;
        }
        if (dragging_) {
            // Near an edge the train runs under the dragged car.
            const float edge = em * 2.5f, run = width / strip_.scale * 0.9f * io.DeltaTime;
            if (mouse_x < edge) strip_.start -= run * std::clamp((edge - mouse_x) / edge, 0.0f, 1.5f), whole_ = false;
            else if (mouse_x > width - edge) strip_.start += run * std::clamp((mouse_x - (width - edge)) / edge, 0.0f, 1.5f), whole_ = false;
        }
    }
    std::optional<std::size_t> drop;
    if (dragging_ && pressed_) drop = scene_.joint_at(strip_.metres_at(mouse_x));
    if (ImGui::IsItemDeactivated()) {
        if (dragging_ && pressed_ && drop) {
            // One car let go beside itself stays; several chosen may come together there.
            const bool group = chosen.size() > 1 && has(chosen, *pressed_);
            if (group || (*drop != *pressed_ && *drop != *pressed_ + 1)) done.moved = std::pair{*pressed_, *drop};
        } else if (pressed_ && !panning_) {
            done.clicked = pressed_;
            done.toggle = io.KeyCtrl;
            done.range = io.KeyShift;
        } else if (panning_ && under && ImGui::IsMouseReleased(ImGuiMouseButton_Right) && std::abs(io.MousePos.x - press_x_) <= io.MouseDragThreshold) {
            done.context = under;
        }
        pressed_.reset();
        dragging_ = panning_ = false;
        drop.reset();
    }
    // A car dragged here from a list (a card of the catalogue, the Assets
    // window): its place shown, taken when let go.
    if (ImGui::BeginDragDropTarget()) {
        constexpr ImGuiDragDropFlags flags = ImGuiDragDropFlags_AcceptBeforeDelivery | ImGuiDragDropFlags_AcceptNoDrawDefaultRect;
        if (const auto* payload = ImGui::AcceptDragDropPayload(stock_payload, flags)) {
            drop = scene_.joint_at(strip_.metres_at(mouse_x));
            if (payload->IsDelivery() && drop) {
                const auto item = stock_item_of(std::string_view(static_cast<const char*>(payload->Data), static_cast<std::size_t>(payload->DataSize)));
                if (item) done.dropped = std::pair{*item, *drop};
            }
        }
        ImGui::EndDragDropTarget();
    }
    if (hovered && under && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) open_studio(*under);
    if (hovered && (io.MouseWheel != 0.0f || io.MouseWheelH != 0.0f)) {
        // The wheel zooms about the pointer; with Shift, or sideways, it moves along the train.
        const float shown = width / strip_.scale;
        if (io.MouseWheelH != 0.0f) strip_.start -= io.MouseWheelH * shown * 0.12f;
        whole_ = false;
        if (io.MouseWheel != 0.0f) {
            const float factor = std::exp(io.MouseWheel * 0.2f);
            if (io.KeyShift) {
                strip_.start -= io.MouseWheel * shown * 0.12f;
            } else if (consist_strip_fit(scene_, width, strip_.most) > usual_) {
                // A short train, all of it there by itself: between that
                // zoom and the closest, about the pointer; out to it again.
                const float under_pointer = strip_.metres_at(mouse_x);
                strip_.scale = std::clamp(strip_.scale * factor, usual_, (std::max)(strip_.most, usual_));
                strip_.start = under_pointer - mouse_x / strip_.scale;
                whole_ = strip_.scale <= usual_;
            } else {
                strip_ = consist_strip_zoomed(scene_, strip_, factor, mouse_x);
            }
        }
    }
    strip_ = consist_strip_kept(scene_, strip_);

    // The picture.
    ConsistViewShown shown;
    if (bridge && bridge->consist_view) {
        ConsistViewAsk ask;
        ask.kind = ConsistViewAsk::Kind::side;
        ask.scene = &scene_;
        ask.width = static_cast<int>(width);
        ask.height = static_cast<int>(tall);
        ask.start = strip_.start;
        ask.scale = strip_.scale;
        ask.ground = ground;
        ask.chosen = chosen;
        theme_into(ask);
        shown = bridge->consist_view(ask);
    }
    side_last_ = shown;
    auto* draw = ImGui::GetWindowDrawList();
    const float rounding = look::px(5.0f);
    if (shown.texture) draw->AddImageRounded(shown.texture, a, b, {0.0f, 0.0f}, {1.0f, 1.0f}, IM_COL32_WHITE, rounding);
    else draw->AddRectFilled(a, b, look::u32(look::colour::base), rounding);
    draw->PushClipRect(a, b, true);
    const ImU32 accent = look::u32(look::colour::accent);
    const ImU32 error_colour = look::u32(look::colour::bad), warning_colour = look::u32(look::colour::warn);
    const float hair = look::px(1.0f);
    for (const auto& car : scene_.cars) {
        const float x0 = a.x + strip_.x_of(car.front), x1 = a.x + strip_.x_of(car.rear);
        if (x1 < a.x || x0 > b.x) continue;
        const bool marked = has(chosen, car.index);
        if (!shown.texture) {
            // No viewer: the car as a plain box of its length.
            const ImU32 fill = look::u32(!car.read ? mix(look::colour::raised, look::colour::bad, 0.35f) : car.engine ? look::colour::accent_soft : look::colour::field_active);
            draw->AddRectFilled({x0 + hair, row_of(4.2f)}, {x1 - hair, row_of(0.35f)}, fill, look::px(3.0f));
        }
        if (under == car.index && !dragging_)
            draw->AddRect({x0 + hair, (std::max)(row_of(usual_car), a.y + 2.0f * hair)}, {x1 - hair, b.y - ground + em * 0.3f}, look::u32(look::colour::text, 0.26f), look::px(5.0f), 0,
                          look::px(1.5f));
        // Dragged: the car, with it the others chosen when it is one of them.
        if (dragging_ && pressed_ && (*pressed_ == car.index || (marked && has(chosen, *pressed_)))) draw->AddRectFilled({x0, a.y}, {x1, b.y}, look::u32(look::colour::base, 0.45f));
        const bool wrong = has(errors, car.index), doubt = !wrong && has(warnings, car.index);
        if (wrong || doubt) draw->AddRectFilled({x0 + 2.0f * hair, b.y - 3.0f * hair}, {x1 - 2.0f * hair, b.y - hair}, wrong ? error_colour : warning_colour, hair);
        // Its number (a chosen car's on a plate of the mark's colour); a
        // turned car's wedge looks to the tail.
        const std::string number = std::to_string(car.index + 1);
        const auto size = ImGui::CalcTextSize(number.c_str());
        const float wedge = car.flipped ? em * 0.55f : 0.0f;
        if (size.x + wedge + em * 1.3f < x1 - x0) {
            const ImVec2 at{std::floor((x0 + x1 - size.x - wedge) * 0.5f), std::floor(b.y - size.y - em * 0.38f)};
            if (marked) draw->AddRectFilled({at.x - em * 0.5f, at.y - hair}, {at.x + size.x + wedge + em * 0.5f, at.y + size.y + hair}, accent, em * 0.6f);
            else draw->AddText({at.x + hair, at.y + hair}, look::u32(look::colour::base, 0.6f), number.c_str());
            draw->AddText(at, marked ? IM_COL32_WHITE : wrong ? error_colour : doubt ? warning_colour : look::u32(look::colour::text, 0.9f), number.c_str());
            if (car.flipped) {
                const float left = at.x + size.x + em * 0.2f, mid = at.y + size.y * 0.5f, half = em * 0.24f;
                draw->AddTriangleFilled({left + half * 1.5f, mid}, {left, mid - half}, {left, mid + half}, warning_colour);
            }
        }
    }
    if (drop) {
        // Where the dragged car goes: the joint's line.
        const float x = std::floor(a.x + strip_.x_of(scene_.joint_place(*drop)));
        const float tip = em * 0.4f;
        const ImU32 line = look::u32(look::colour::accent_hovered);
        draw->AddLine({x, a.y + tip}, {x, b.y - tip}, line, look::px(3.0f));
        draw->AddTriangleFilled({x - tip, a.y + hair}, {x + tip, a.y + hair}, {x, a.y + tip + hair}, line);
        draw->AddTriangleFilled({x - tip, b.y - hair}, {x, b.y - tip - hair}, {x + tip, b.y - hair}, line);
    }
    if (scene_.cars.empty()) {
        const char* text = tr("No cars yet: add one from the list on the left.");
        const auto size = ImGui::CalcTextSize(text);
        if (size.x + em < width) plate_text(draw, {std::floor((a.x + b.x - size.x) * 0.5f), std::floor(a.y + tall * 0.36f)}, text);
    }
    draw->PopClipRect();
    if (dragging_ && pressed_) {
        auto* over = ImGui::GetForegroundDrawList();
        const bool group = chosen.size() > 1 && has(chosen, *pressed_);
        plate_text(over, {io.MousePos.x + em, io.MousePos.y + em * 0.6f}, (group ? trf("Cars chosen: %zu", chosen.size()) : trf("Car %zu", *pressed_ + 1)).c_str());
    }

    // Along the train, when not all of it shows: the whole train small
    // under the picture, the part shown framed; the frame is dragged, a
    // press elsewhere brings it there.
    ImGui::SetCursorScreenPos({a.x, b.y + gap});
    {
        const float first = -consist_strip_margin, total = scene_.length + 2.0f * consist_strip_margin;
        const float shown_metres = width / strip_.scale;
        if (shown_metres < total - 0.01f && !scene_.cars.empty()) {
            ImGui::InvisibleButton("##train_along", {width, along});
            const ImVec2 c = ImGui::GetItemRectMin(), d = ImGui::GetItemRectMax();
            const float thumb = (std::max)(shown_metres / total * width, em);
            const float span = width - thumb;
            float left = (strip_.start - first) / (total - shown_metres) * span;
            if (ImGui::IsItemActivated() && (io.MousePos.x < c.x + left || io.MousePos.x > c.x + left + thumb)) left = io.MousePos.x - c.x - 0.5f * thumb;
            else if (ImGui::IsItemActive()) left += io.MouseDelta.x;
            if (ImGui::IsItemActive()) {
                left = std::clamp(left, 0.0f, span);
                strip_.start = first + (span > 0.0f ? left / span : 0.0f) * (total - shown_metres);
                strip_ = consist_strip_kept(scene_, strip_);
                whole_ = false;
            }
            const bool hot = ImGui::IsItemHovered() || ImGui::IsItemActive();
            const float round = look::px(4.0f);
            draw->AddRectFilled(c, d, look::u32(look::colour::base), round);
            // Its cars: the locomotives lighter, the chosen in the mark's colour.
            const float per_metre = width / total;
            const float top = c.y + std::floor(along * 0.3f), bottom = d.y - std::floor(along * 0.3f);
            const ImU32 engine_colour = look::u32(look::colour::text, 0.78f), car_colour = look::u32(look::colour::text_faint);
            for (const auto& car : scene_.cars) {
                const float x0 = c.x + (car.front - first) * per_metre, x1 = c.x + (car.rear - first) * per_metre;
                const ImU32 colour = has(chosen, car.index) ? accent : has(errors, car.index) || !car.read ? error_colour : car.engine ? engine_colour : car_colour;
                draw->AddRectFilled({x0 + 0.5f, top}, {(std::max)(x1 - 0.5f, x0 + 1.5f), bottom}, colour, 1.5f);
            }
            // The part shown: a window on it.
            draw->AddRectFilled({c.x + left, c.y}, {c.x + left + thumb, d.y}, look::u32(look::colour::text, hot ? 0.17f : 0.10f), round);
            draw->AddRect({c.x + left, c.y}, {c.x + left + thumb, d.y}, look::u32(hot ? look::colour::accent_hovered : look::colour::text, hot ? 1.0f : 0.5f), round, 0, look::px(1.5f));
        } else {
            ImGui::Dummy({width, along});
        }
    }
    return done;
}

ConsistViews::Done ConsistViews::studio_window(ConsistModel& model, const Bridge* bridge, const std::span<const std::size_t> chosen) {
    Done done;
    if (!studio_open_) return done;
    refresh(model);
    // Its first place: a tab beside the World's, over the Consist window.
    ui::dockable_next_window();
    ui::dock_next_beside("###editor_edit");
    ImGui::SetNextWindowSize({look::px(920.0f), look::px(560.0f)}, ImGuiCond_FirstUseEver);
    const std::string title = std::string(tr("Studio")) + studio_id;
    if (!ImGui::Begin(title.c_str(), &studio_open_)) {
        ImGui::End();
        return done;
    }
    studio_shown_ = true;
    auto& io = ImGui::GetIO();
    const float em = ImGui::GetFontSize();
    // The eye's first place: the car asked for, else the chosen one, else the train.
    if (studio_focus_) {
        focus_car(*std::exchange(studio_focus_, std::nullopt));
    } else if (!studio_framed_) {
        if (!chosen.empty() && chosen.front() < scene_.cars.size()) focus_car(chosen.front());
        else frame_train();
    }
    if (look::button(look::Icon::fullscreen, (std::string(tr("Whole train")) + "##studio_whole").c_str())) frame_train();
    const look::ButtonLook to_chosen{.enabled = !chosen.empty()};
    ui::same_line_if_fits(look::button_width(look::Icon::centre, tr("To the chosen car"), to_chosen));
    if (look::button(look::Icon::centre, tr("To the chosen car"), to_chosen) && !chosen.empty()) focus_car(chosen.front());
    const char* hint = tr("Drag: look round. Wheel: closer.");
    ui::same_line_if_fits(ImGui::CalcTextSize(hint).x);
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s", hint);

    const auto room = ImGui::GetContentRegionAvail();
    const float width = std::floor((std::max)(room.x, em * 8.0f)), tall = std::floor((std::max)(room.y, em * 6.0f));
    studio_width_ = static_cast<int>(width);
    studio_height_ = static_cast<int>(tall);
    ImGui::InvisibleButton("##studio", {width, tall}, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonMiddle | ImGuiButtonFlags_MouseButtonRight);
    const bool hovered = ImGui::IsItemHovered(), active = ImGui::IsItemActive();
    const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
    ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);
    if (ImGui::IsItemActivated()) studio_dragged_ = false;
    if (active && (io.MouseDelta.x != 0.0f || io.MouseDelta.y != 0.0f)) {
        const auto travelled = ImGui::GetMouseDragDelta(ImGui::IsMouseDown(ImGuiMouseButton_Left) ? ImGuiMouseButton_Left
                                                        : ImGui::IsMouseDown(ImGuiMouseButton_Right) ? ImGuiMouseButton_Right
                                                                                                    : ImGuiMouseButton_Middle,
                                                        io.MouseDragThreshold);
        if (travelled.x != 0.0f || travelled.y != 0.0f) studio_dragged_ = true;
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left) && !io.KeyShift) {
            // Round the point looked at, as the game's own view turns.
            yaw_ += io.MouseDelta.x * 0.008f;
            pitch_ = std::clamp(pitch_ + io.MouseDelta.y * 0.008f, -0.03f, 1.4f);
        } else {
            // Along the train and up: what is under the pointer goes with it.
            const float metres = 2.0f * distance_ * std::tan(0.5f * studio_fov) / tall;
            target_ = std::clamp(target_ + io.MouseDelta.x * metres * std::sin(yaw_), -consist_strip_margin, scene_.length + consist_strip_margin);
            target_height_ = std::clamp(target_height_ + io.MouseDelta.y * metres, 0.0f, 8.0f);
        }
    }
    if (hovered && io.MouseWheel != 0.0f) distance_ = std::clamp(distance_ * std::exp(-io.MouseWheel * 0.15f), 4.0f, 1900.0f);

    ConsistViewShown shown;
    if (bridge && bridge->consist_view) {
        ConsistViewAsk ask;
        ask.kind = ConsistViewAsk::Kind::studio;
        ask.scene = &scene_;
        ask.width = static_cast<int>(width);
        ask.height = static_cast<int>(tall);
        ask.yaw = yaw_;
        ask.pitch = pitch_;
        ask.distance = distance_;
        ask.target = target_;
        ask.target_height = target_height_;
        ask.chosen = chosen;
        if (hovered) ask.pointer_x = io.MousePos.x - a.x, ask.pointer_y = io.MousePos.y - a.y;
        theme_into(ask);
        shown = bridge->consist_view(ask);
    }
    studio_last_ = shown;
    auto* draw = ImGui::GetWindowDrawList();
    const float rounding = look::px(5.0f);
    if (shown.texture) {
        draw->AddImageRounded(shown.texture, a, b, {0.0f, 0.0f}, {1.0f, 1.0f}, IM_COL32_WHITE, rounding);
    } else {
        draw->AddRectFilled(a, b, look::u32(look::colour::base), rounding);
        const char* text = tr("The game draws this picture: there is none here.");
        const auto size = ImGui::CalcTextSize(text);
        if (size.x + em < width) draw->AddText({std::floor((a.x + b.x - size.x) * 0.5f), std::floor((a.y + b.y - size.y) * 0.5f)}, look::u32(look::colour::text_dim), text);
    }
    const auto under = shown.car_under >= 0 && static_cast<std::size_t>(shown.car_under) < scene_.cars.size() ? std::optional<std::size_t>{static_cast<std::size_t>(shown.car_under)}
                                                                                                             : std::nullopt;
    if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && under) {
        focus_car(*under);
    } else if (ImGui::IsItemDeactivated() && !studio_dragged_ && under && ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
        done.clicked = under;
        done.toggle = io.KeyCtrl;
        done.range = io.KeyShift;
    }
    if (scene_.cars.empty()) {
        const char* text = tr("No cars yet: add one from the list on the left.");
        const auto size = ImGui::CalcTextSize(text);
        if (size.x + em < width) plate_text(draw, {std::floor((a.x + b.x - size.x) * 0.5f), std::floor(a.y + tall * 0.4f)}, text);
    } else if (shown.loading > 0) {
        plate_text(draw, {a.x + em * 0.6f, a.y + em * 0.45f}, trf("Models loading: %d", shown.loading).c_str());
    }
    if (under && !active) {
        // The car under the pointer: its number and its file.
        const auto& car = scene_.cars[*under];
        const std::string text = std::to_string(*under + 1) + "  " + car.name + "  (" + car.folder + ")";
        plate_text(draw, {a.x + em * 0.6f, b.y - em * 1.6f}, text.c_str());
    }
    ImGui::End();
    return done;
}

void ConsistViews::end_frame(const Bridge* bridge, const bool closed) {
    if (closed) studio_open_ = false;
    // What a picture not shown this frame last said is so no longer; a car
    // held in it when it went (the window shut, behind another's tab) is
    // held no more: its label would follow the mouse when it is back.
    if (!side_shown_) {
        side_last_ = {};
        pressed_.reset();
        dragging_ = panning_ = false;
    }
    if (!studio_shown_) studio_last_ = {};
    const bool shown = !closed && (side_shown_ || studio_shown_);
    side_shown_ = studio_shown_ = false;
    if (shown) {
        held_ = true;
        idle_frames_ = 0;
        return;
    }
    if (!held_) {
        // Let go: what the pictures still hold once their last frame was drawn.
        if (recheck_ > 0 && --recheck_ == 0 && bridge && bridge->consist_views_close) left_after_close_ = bridge->consist_views_close();
        return;
    }
    // Unseen: let go at once when the window is closed; a tab behind
    // another's keeps its models a while.
    ++idle_frames_;
    if (idle_frames_ == 1) unseen_since_ = ImGui::GetTime();
    if (!closed && (idle_frames_ < 3 || ImGui::GetTime() - unseen_since_ < held_unseen)) return;
    if (bridge && bridge->consist_views_close) left_after_close_ = bridge->consist_views_close();
    held_ = false;
    recheck_ = 4;
    side_last_ = {};
    studio_last_ = {};
}

std::string ConsistViews::state_json() const {
    auto state = mcp::object_value();
    mcp::set_member(state, "cars", mcp::number_value(static_cast<double>(scene_.cars.size())));
    mcp::set_member(state, "length", mcp::number_value(scene_.length));
    mcp::set_member(state, "held", mcp::boolean_value(held_));
    auto side = mcp::object_value({{"width", mcp::number_value(strip_.width)},
                                   {"height", mcp::number_value(side_height_)},
                                   {"scale", mcp::number_value(strip_.scale)},
                                   {"start", mcp::number_value(strip_.start)},
                                   {"closest", mcp::number_value(strip_.most)},
                                   {"by_itself", mcp::boolean_value(whole_)},
                                   {"picture", mcp::boolean_value(side_last_.texture != ImTextureID{})},
                                   {"loading", mcp::number_value(side_last_.loading)}});
    mcp::set_member(state, "side", std::move(side));
    auto studio = mcp::object_value({{"open", mcp::boolean_value(studio_open_)},
                                     {"width", mcp::number_value(studio_width_)},
                                     {"height", mcp::number_value(studio_height_)},
                                     {"yaw", mcp::number_value(yaw_)},
                                     {"pitch", mcp::number_value(pitch_)},
                                     {"distance", mcp::number_value(distance_)},
                                     {"target", mcp::number_value(target_)},
                                     {"target_height", mcp::number_value(target_height_)},
                                     {"picture", mcp::boolean_value(studio_last_.texture != ImTextureID{})},
                                     {"loading", mcp::number_value(studio_last_.loading)}});
    mcp::set_member(state, "studio", std::move(studio));
    const auto& last = studio_last_.texture != ImTextureID{} ? studio_last_ : side_last_;
    mcp::set_member(state, "memory_bytes", mcp::number_value(static_cast<double>(last.memory)));
    // Not held: what the pictures still had of the card when last let go.
    if (!held_) mcp::set_member(state, "left_after_close_bytes", mcp::number_value(static_cast<double>(left_after_close_)));
    mcp::set_member(state, "draw_ms", mcp::number_value(last.draw_ms));
    mcp::set_member(state, "redraw_ms", mcp::number_value(last.redraw_ms));
    mcp::set_member(state, "redraws", mcp::number_value(static_cast<double>(last.redraws)));
    return json5::write(state, {.strict = true});
}

void ConsistViews::add_tools(mcp::Endpoint& endpoint, ConsistModel& model) {
    using mcp::object_schema;
    using mcp::typed_schema;
    endpoint.add_tool({
        .name = "consist_view",
        .title = "The consist editor's pictures of the train",
        .description = "The consist editor's pictures of its train (docs/consist-editor.md, \"The 3D view\"): the side picture in the Consist "
                       "window (scale: pixels a metre, start: metres behind the head's front end at its left edge, by_itself: the zoom follows "
                       "the window) and the Studio window (the eye turns round the point `target` metres behind the head's front end). With no "
                       "arguments: their state, the models still loading, the card's memory they hold (bytes), the last frame's time on the "
                       "processor (draw_ms), that of the last frame a picture was drawn anew in (redraw_ms) and how many there were (redraws). "
                       "Sets what is given: whole (true: the whole train in the side picture; false: back to the zoom by itself), scale, "
                       "start, car (a car from 0 brought into the side picture, and looked at in the Studio when it is open), studio (true "
                       "opens the Studio window, false closes it), studio_whole (true: the Studio's eye takes in the whole train), yaw, "
                       "pitch (radians), distance (m), target (m), target_height (m).",
        .input_schema = object_schema({{"whole", typed_schema("boolean", "The whole train in the side picture, or the zoom by itself again.")},
                                       {"scale", typed_schema("number", "The side picture's pixels a metre.")},
                                       {"start", typed_schema("number", "Metres behind the head's front end at the side picture's left edge.")},
                                       {"car", typed_schema("integer", "A car from 0: brought into view.")},
                                       {"studio", typed_schema("boolean", "Open or close the Studio window.")},
                                       {"studio_whole", typed_schema("boolean", "True: the Studio's eye takes in the whole train.")},
                                       {"yaw", typed_schema("number", "The Studio's eye: round the train, radians.")},
                                       {"pitch", typed_schema("number", "The Studio's eye: above the train, radians.")},
                                       {"distance", typed_schema("number", "The Studio's eye: metres from the point looked at.")},
                                       {"target", typed_schema("number", "The point looked at: metres behind the head's front end.")},
                                       {"target_height", typed_schema("number", "The point looked at: metres above the rails.")}}),
        .changes = false,
        .call =
            [this, &model](const json5::Value& args, const mcp::Reply& reply) {
                const auto number = [&](const char* key) -> std::optional<float> {
                    const auto* value = args.find(key);
                    return value && value->is_number() ? std::optional<float>{static_cast<float>(value->number)} : std::nullopt;
                };
                const auto flag = [&](const char* key) -> std::optional<bool> {
                    const auto* value = args.find(key);
                    return value && value->is_boolean() ? std::optional<bool>{value->boolean} : std::nullopt;
                };
                refresh(model);
                if (const auto whole = flag("whole")) {
                    whole_ = !*whole;
                    if (*whole) fit_whole();
                }
                if (const auto scale = number("scale")) strip_.scale = *scale, whole_ = false;
                if (const auto start = number("start")) strip_.start = *start, whole_ = false;
                if (const auto studio = flag("studio")) studio_open_ = studio_asked_ = *studio;
                if (flag("studio_whole").value_or(false)) frame_train(), studio_focus_.reset();
                if (const auto car = number("car"); car && *car >= 0.0f && static_cast<std::size_t>(*car) < scene_.cars.size()) {
                    show_car_ = static_cast<std::size_t>(*car);
                    if (studio_open_) studio_focus_ = show_car_;
                }
                if (const auto yaw = number("yaw")) yaw_ = *yaw, studio_framed_ = true;
                if (const auto pitch = number("pitch")) pitch_ = std::clamp(*pitch, -0.03f, 1.4f), studio_framed_ = true;
                if (const auto distance = number("distance")) distance_ = std::clamp(*distance, 4.0f, 1900.0f), studio_framed_ = true, studio_focus_.reset();
                if (const auto target = number("target")) target_ = *target, studio_framed_ = true, studio_focus_.reset();
                if (const auto height = number("target_height")) target_height_ = std::clamp(*height, 0.0f, 8.0f), studio_framed_ = true;
                reply(mcp::text_result(state_json()));
            },
    });
}

} // namespace openrts::editor
