// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// АРМ ДСП: the station window (screen 01): its toolbar, the strip of what
// the console waits for, the diagram with the live state and what is drawn
// over it, the stretches' cells under it and the legend line.

#include <openrts/dispatch/console.hpp>

#include <openrts/ui/text.hpp>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <string_view>
#include <utility>

#include <imgui.h>
#include <imgui_internal.h>

namespace openrts::dispatch {

using ui::tr;
using ui::trf;

namespace {

ImVec2 add(const ImVec2 a, const ImVec2 b) { return {a.x + b.x, a.y + b.y}; }

// The stretches' cells folded to one line (a 1280×720 window leaves the diagram ~100 px under
// them otherwise): kept in the windows' layout file, as the dispatcher left it.
bool stretches_folded = false;

void* settings_open(ImGuiContext*, ImGuiSettingsHandler*, const char* name) {
    return std::string_view(name) == "station" ? &stretches_folded : nullptr;
}

void settings_line(ImGuiContext*, ImGuiSettingsHandler*, void*, const char* line) {
    const std::string_view text(line);
    if (constexpr std::string_view key = "StretchesFolded="; text.starts_with(key)) stretches_folded = text.substr(key.size()) == "1";
    auto& p = panels();
    for (const auto& [key, shown] : {std::pair<std::string_view, bool*>{"LineTrains=", &p.line_trains}, {"LineJournal=", &p.line_journal}, {"Journal=", &p.journal}, {"Legend=", &p.legend}, {"GraphMini=", &p.mini}})
        if (text.starts_with(key)) *shown = text.substr(key.size()) != "0";
    if (text.starts_with("GraphMini=")) p.mini_placed = true;
}

void settings_write(ImGuiContext*, ImGuiSettingsHandler* handler, ImGuiTextBuffer* out) {
    const auto& p = panels();
    out->appendf("[%s][station]\nStretchesFolded=%d\nLineTrains=%d\nLineJournal=%d\nJournal=%d\nLegend=%d\n", handler->TypeName, stretches_folded ? 1 : 0,
                 p.line_trains ? 1 : 0, p.line_journal ? 1 : 0, p.journal ? 1 : 0, p.legend ? 1 : 0);
    // Not before it has its place: a seat that never opened the graph keeps none.
    if (p.mini_placed || !p.mini) out->appendf("GraphMini=%d\n", p.mini ? 1 : 0);
    out->append("\n");
}

// The legend line: what each colour and mark means.
std::vector<LegendItem> usual_legend(const bool variants, const bool codes, const diagram::Layout& layout) {
    std::vector<LegendItem> items{
        {"line", {"track"}, tr("free")},
        {"line", {"route"}, tr("train route")},
        {"line", {"shunt_route"}, tr("shunting route, invitation's route")},
        {"line", {"occupied"}, tr("occupied")},
        {"dots", {"queued"}, tr("route in the queue")},
        {"swmoving", {"track"}, tr("switch being thrown")},
        {"lamp", {"lamp_yellow"}, tr("lights as on site")},
    };
    if (variants) items.push_back({"variant", {"variant"}, tr("variant of the way")});
    if (codes) {
        items.push_back({"code", {"lamp_green"}, tr("code: green")});
        items.push_back({"code", {"lamp_yellow"}, tr("code: yellow")});
        items.push_back({"code", {"lamp_red", "lamp_yellow"}, tr("code: red-yellow")});
    }
    // The tracks with no overhead wire where the station has some. A route with none at all: every track
    // would be hatched, which tells nothing; it is said here once.
    if (!layout.bare.empty()) items.push_back({"bare", {"bare"}, tr("no overhead wire")});
    else if (layout.wire == diagram::WireCover::none) items.push_back({"bare", {"bare"}, tr("the whole line: no overhead wire")});
    if (!layout.level_crossings.empty()) items.push_back({"crossing", {"error"}, tr("level crossing, red: closed, flashing: closing")});
    return items;
}

} // namespace

void register_console_settings() {
    if (!ImGui::GetCurrentContext() || ImGui::FindSettingsHandler("OpenrtsConsole")) return;
    ImGuiSettingsHandler handler;
    handler.TypeName = "OpenrtsConsole";
    handler.TypeHash = ImHashStr("OpenrtsConsole");
    handler.ReadOpenFn = settings_open;
    handler.ReadLineFn = settings_line;
    handler.WriteAllFn = settings_write;
    ImGui::AddSettingsHandler(&handler);
}

void station_window(Console& console, const Fonts& fonts, const double time, const bool still) {
    register_console_settings();
    console.interaction = {};
    console.diagram_hovered = false;
    console.ground_clicked = false;
    if (console.station_tabs.empty() || !console.layout) return;
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;
    if (ImGui::Begin(station_tab_name(console.station_tabs.front()).c_str(), nullptr, flags)) station_diagram(console, fonts, time, still);
    ImGui::End();
}

void station_diagram(Console& console, const Fonts& fonts, const double time, const bool still) {
    console.interaction = {};
    console.diagram_hovered = false;
    console.ground_clicked = false;
    if (!console.layout) return;
    Context context;
    context.fonts = &fonts;
    context.time = time;
    context.still = still;
    // The toolbar: what the diagram shows, its scale; the station's control and the approach bell.
    {
        const char* scales[] = {tr("fit the window"), "100 %", "150 %"};
        std::vector<Item> bar(2);
        bar[0].kind = "toggle";
        bar[0].text = tr("Train numbers");
        bar[0].on = console.train_numbers;
        const std::size_t names_at = console.over && console.layout->section_labels.empty() ? 0 : 1; // the hump's diagram has none
        if (names_at != 0) {
            bar[1].kind = "toggle";
            bar[1].text = tr("Section names");
            bar[1].on = console.section_names;
            bar.emplace_back();
        }
        auto& scale = bar.back();
        scale.kind = "combo";
        scale.text = trf("Scale: %s", scales[std::clamp(console.scale, 0, 2)]);
        scale.options = {scales[0], scales[1], scales[2]};
        scale.width = 176.0f;
        scale.action = "scale";
        bar.insert(bar.end(), console.bar_items.begin(), console.bar_items.end());
        const std::size_t codes_at = bar.size();
        if (console.codes_known) {
            Item codes;
            codes.kind = "toggle";
            codes.text = tr("Codes");
            codes.on = console.codes_shown;
            bar.push_back(std::move(codes));
        }
        if (!console.cells.empty()) {
            Item fold;
            fold.kind = "button";
            fold.text = stretches_folded ? tr("Stretches: unfold") : tr("Stretches: fold");
            fold.action = "station.stretches_fold";
            bar.push_back(std::move(fold));
        }
        if (!console.back.empty()) {
            Item back;
            back.kind = "button";
            back.text = console.back;
            back.action = "station.back";
            bar.push_back(std::move(back));
        }
        if (!console.chips.empty() || console.control || console.bell) {
            Item right;
            right.kind = "right";
            bar.push_back(right);
            const auto add_chip = [&](const Chip& c) {
                Item item;
                item.kind = "chip";
                item.text = c.text;
                item.tone = c.tone;
                item.icon = c.icon;
                bar.push_back(std::move(item));
            };
            for (const auto& c : console.chips) add_chip(c);
            if (console.control) add_chip(*console.control);
            if (console.bell) add_chip(*console.bell);
        }
        draw_items(bar, context);
        console.train_numbers = bar[0].on;
        if (names_at != 0) console.section_names = bar[names_at].on;
        if (console.codes_known) console.codes_shown = bar[codes_at].on;
        for (const auto& action : context.actions) {
            if (action == "station.back") console.back_asked = true;
            if (action == "station.stretches_fold") {
                stretches_folded = !stretches_folded;
                ImGui::MarkIniSettingsDirty();
            }
            if (action.starts_with("scale:"))
                for (int i = 0; i < 3; ++i)
                    if (action.substr(6) == scales[i]) {
                        console.scale = i;
                        console.zoom_unit = 0.0f;
                    }
            if (console.bar_action) console.bar_action(action);
        }
        context.actions.clear();
    }
    if (!console.hint.empty() || !console.hint_lead.empty()) {
        std::vector<Block> strip(1);
        strip[0].kind = "banner";
        strip[0].text = console.hint;
        strip[0].lead = console.hint_lead;
        strip[0].tone = console.hint_tone;
        strip[0].items = console.hint_items;
        draw_blocks(strip, context);
        console.hint_items = strip[0].items;
    }

    // The diagram.
    // The legend goes on to further rows in a narrow window: the diagram leaves it that room.
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const auto usual = console.legend.empty() ? usual_legend(!console.state.variants.empty(), console.codes_known && console.codes_shown, *console.layout) : std::vector<LegendItem>{};
    const auto& legend = console.legend.empty() ? usual : console.legend;
    const float legend_h = panels().legend ? legend_height(legend, legend_width(avail.x)) + ImGui::GetStyle().ItemSpacing.y : 0.0f;
    // The stretches' cells under it take what they need up to what leaves the diagram over half the
    // room (never a strip: testers 2026-12-20); more of them scroll in their own box. Folded, one
    // line (scrolling sideways where it is longer); a consent asked of the station unfolds them.
    const float room = avail.y - legend_h;
    bool consent_asked = false;
    for (const auto& c : console.cells)
        for (const auto& t : c.tracks) consent_asked = consent_asked || t.pending == "consent";
    const bool folded = stretches_folded && !consent_asked;
    float cells_box = 0.0f;
    if (folded && !console.cells.empty()) {
        const ImVec2 line = cells_line_size(console.cells, context);
        cells_box = line.y + (line.x > avail.x ? ImGui::GetStyle().ScrollbarSize : 0.0f);
    } else if (!console.cells.empty()) {
        const float cells_full = cells_height(console.cells, avail.x - ImGui::GetStyle().ScrollbarSize, context);
        const float one_row = ImGui::GetTextLineHeight() + 5.0f + 28.0f + 6.0f;
        const float diagram_min = std::min(room, std::max(220.0f, room * 0.55f));
        cells_box = std::min(cells_full, std::max(room - diagram_min - ImGui::GetStyle().ItemSpacing.y, one_row));
    }
    const float cells_h = console.cells.empty() ? 0.0f : cells_box + ImGui::GetStyle().ItemSpacing.y;
    const ImVec2 size{avail.x, std::max(80.0f, room - cells_h)};
    const auto& view = console.layout->view;
    // A layout with its own spacing (a real route's station: diagram/builder.hpp, BuildOptions) is drawn by it.
    const bool spaced = console.layout->xscale > 0.0 && console.layout->yscale > 0.0;
    const float xscale = spaced ? static_cast<float>(console.layout->xscale) : 1.0f;
    const float yscale = spaced ? static_cast<float>(console.layout->yscale) : console.yscale;
    const float view_w = static_cast<float>(view[2] - view[0]) * xscale;
    const float view_h = static_cast<float>(view[3] - view[1]) * yscale;
    float unit = 0.0f; // fit
    if (console.scale == 1) unit = 24.0f;
    if (console.scale == 2) unit = 36.0f;
    // «По окну» does not press such a layout's labels into one another: a station too large for the
    // window at the unit its labels have their room at is drawn at that unit and scrolls.
    if (unit == 0.0f && spaced && console.layout->unit > 0.0) {
        const float fit = std::min(size.x / view_w, size.y / view_h);
        if (fit < static_cast<float>(console.layout->unit) * 0.9f) unit = static_cast<float>(console.layout->unit);
    }
    // The wheel's scale: from the whole station in the window to four times 150 %.
    const float fit_unit = std::min(size.x / std::max(1.0f, view_w), size.y / std::max(1.0f, view_h));
    if (console.zoom_unit > 0.0f) unit = console.zoom_unit;
    ImVec2 canvas = size;
    if (unit > 0.0f) {
        canvas.x = std::max(size.x, view_w * unit);
        canvas.y = std::max(size.y - ImGui::GetStyle().ScrollbarSize, view_h * unit);
    }
    // A new scale or another station is scrolled to its place before the box
    // begins, with the new size known: set inside it, both came a frame late,
    // and each step of the wheel flashed another part of the station (testers
    // 2026-12-25).
    ImVec2 scroll{-1.0f, -1.0f}; // negative: as it is
    if (console.zoom_anchor) {
        const auto [share, mouse] = *console.zoom_anchor;
        scroll = {std::max(0.0f, share.x * canvas.x - mouse.x), std::max(0.0f, share.y * canvas.y - mouse.y)};
        console.zoom_anchor.reset();
        console.scrolled_layout = console.layout;
        console.scrolled_unit = unit;
    }
    if (console.scrolled_layout != console.layout || console.scrolled_unit != unit) {
        console.scrolled_layout = console.layout;
        console.scrolled_unit = unit;
        // Across: the station's middle in the window's (it opened at its left
        // end, the yard's empty corner; the user 2026-12-19).
        if (unit > 0.0f && canvas.x > size.x) scroll.x = (canvas.x - size.x) / 2;
        if (unit > 0.0f && canvas.y > size.y) {
            // The rows of the stretches' ends in the window's middle (a yard's far tracks are a scroll away).
            double sum = 0.0;
            int count = 0;
            for (const auto& piece : console.layout->pieces)
                if (piece.stretch_dir != 0) {
                    sum += piece.a.y;
                    ++count;
                }
            const double row = count > 0 ? sum / count : (view[1] + view[3]) / 2;
            const float at = canvas.y / 2 + static_cast<float>((view[1] + view[3]) / 2 - row) * unit * yscale;
            scroll.y = std::max(0.0f, at - size.y / 2);
        }
    }
    if (unit > 0.0f) {
        ImGui::SetNextWindowContentSize(canvas);
        ImGui::SetNextWindowScroll(scroll);
    }
    ImGui::BeginChild("##diagram", size, ImGuiChildFlags_None,
                      (unit > 0.0f ? ImGuiWindowFlags_HorizontalScrollbar : ImGuiWindowFlags_NoScrollbar) | ImGuiWindowFlags_NoScrollWithMouse);
    {
        const ImVec2 p = ImGui::GetCursorScreenPos();
        ImGui::InvisibleButton("##canvas", canvas,
                               ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);
        console.diagram_hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
        const bool hovered_here = ImGui::IsItemHovered();
        const ImRect rect{p, add(p, canvas)};
        diagram::DrawOptions options;
        options.yscale = yscale;
        options.xscale = xscale;
        options.train_numbers = console.train_numbers;
        options.section_names = console.section_names;
        options.still = still;
        options.time = time;
        options.background = ImGui::GetColorU32(ImGuiCol_WindowBg);
        options.fonts = &fonts.diagram;
        console.geometry = console.paint ? console.paint(ImGui::GetWindowDrawList(), rect, options, &console.interaction)
                                         : diagram::draw(ImGui::GetWindowDrawList(), rect, *console.layout, console.state, options, &console.interaction);
        console.diagram_rect = rect;
        if (console.codes_known && console.codes_shown) draw_codes(console.codes, *console.layout, console.state, console.geometry, rect);
        draw_overlays(console.overlays, *console.layout, console.geometry, rect, context);
        const bool taken = console.over && console.over(console.geometry, rect, console.diagram_hovered);
        if (taken) console.interaction = {};
        // The view dragged: the right button held (when it confirms nothing),
        // or the left one pressed on the ground, not on a signal or a switch.
        const auto& io = ImGui::GetIO();
        if (hovered_here && !taken && console.panning < 0) {
            if (ImGui::IsMouseClicked(ImGuiMouseButton_Right) && !console.right_confirms) console.panning = ImGuiMouseButton_Right;
            else if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !console.interaction.hovered) console.panning = ImGuiMouseButton_Left;
        }
        if (console.panning >= 0) {
            if (!ImGui::IsMouseDown(console.panning)) {
                console.ground_clicked = console.panning == ImGuiMouseButton_Left && io.MouseDragMaxDistanceSqr[ImGuiMouseButton_Left] < 9.0f;
                console.panning = -1;
            } else if (ImGui::IsMouseDragging(console.panning, 3.0f)) {
                ImGui::SetScrollX(ImGui::GetScrollX() - io.MouseDelta.x);
                ImGui::SetScrollY(ImGui::GetScrollY() - io.MouseDelta.y);
                ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
            }
        }
        // The wheel scales the view round the mouse.
        if (hovered_here && io.MouseWheel != 0.0f) {
            const float now = unit > 0.0f ? unit : fit_unit;
            const float next = std::clamp(now * std::pow(1.2f, io.MouseWheel), fit_unit, std::max(fit_unit, 4.0f * 36.0f));
            if (std::fabs(next - now) > 1e-4f) {
                const ImVec2 local{io.MousePos.x - p.x, io.MousePos.y - p.y};
                console.zoom_anchor = std::pair{ImVec2{local.x / canvas.x, local.y / canvas.y},
                                                ImVec2{local.x - ImGui::GetScrollX(), local.y - ImGui::GetScrollY()}};
                console.zoom_unit = next;
            }
        }
    }
    ImGui::EndChild();

    // The stretches' cells (in their box, scrolling where they need more), then the legend.
    if (!console.cells.empty()) {
        ImGui::BeginChild("##cells", {avail.x, cells_box}, ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar);
        if (folded) draw_cells_line(console.cells, context);
        else draw_cells(console.cells, context);
        ImGui::EndChild();
    }
    if (panels().legend) closable_legend(legend_height(legend, legend_width(ImGui::GetContentRegionAvail().x)), [&] { draw_legend(legend, 0, context); });
    console.actions.insert(console.actions.end(), context.actions.begin(), context.actions.end());
}

} // namespace openrts::dispatch
