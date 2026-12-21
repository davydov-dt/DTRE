// АРМ ДСП: the station window (screen 01): its toolbar, the strip of what
// the console waits for, the diagram with the live state and what is drawn
// over it, the stretches' cells under it and the legend line.

#include <openrts/dispatch/console.hpp>

#include <openrts/ui/text.hpp>

#include <algorithm>
#include <cfloat>
#include <cmath>

#include <imgui.h>
#include <imgui_internal.h>

namespace openrts::dispatch {

using ui::tr;
using ui::trf;

namespace {

ImVec2 add(const ImVec2 a, const ImVec2 b) { return {a.x + b.x, a.y + b.y}; }

// The legend line: what each colour and mark means.
std::vector<LegendItem> usual_legend() {
    return {
        {"line", {"track"}, tr("free")},
        {"line", {"route"}, tr("train route")},
        {"line", {"shunt_route"}, tr("shunting route, invitation's route")},
        {"line", {"occupied"}, tr("occupied")},
        {"dots", {"queued"}, tr("route in the queue")},
        {"swmoving", {"track"}, tr("switch being thrown")},
        {"lamp", {"lamp_yellow"}, tr("lights as on site")},
    };
}

} // namespace

void station_window(Console& console, const Fonts& fonts, const double time, const bool still) {
    console.interaction = {};
    console.diagram_hovered = false;
    if (console.station_tabs.empty() || !console.layout) return;
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;
    if (!ImGui::Begin(station_tab_name(console.station_tabs.front()).c_str(), nullptr, flags)) {
        ImGui::End();
        return;
    }
    Context context;
    context.fonts = &fonts;
    context.time = time;
    context.still = still;
    // The toolbar: what the diagram shows, its scale; the station's control and the approach bell.
    {
        const char* scales[] = {tr("fit the window"), "100 %", "150 %"};
        std::vector<Item> bar(3);
        bar[0].kind = "toggle";
        bar[0].text = tr("Train numbers");
        bar[0].on = console.train_numbers;
        bar[1].kind = "toggle";
        bar[1].text = tr("Section names");
        bar[1].on = console.section_names;
        bar[2].kind = "combo";
        bar[2].text = trf("Scale: %s", scales[std::clamp(console.scale, 0, 2)]);
        bar[2].options = {scales[0], scales[1], scales[2]};
        bar[2].width = 176.0f;
        bar[2].action = "scale";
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
        console.section_names = bar[1].on;
        for (const auto& action : context.actions) {
            if (action == "station.back") console.back_asked = true;
            if (action.starts_with("scale:"))
                for (int i = 0; i < 3; ++i)
                    if (action.substr(6) == scales[i]) console.scale = i;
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
    std::size_t cell_rows = 0;
    for (const auto& c : console.cells) cell_rows = std::max(cell_rows, c.tracks.size() + c.keys.size());
    const float cells_h = console.cells.empty() ? 0.0f : ImGui::GetTextLineHeight() + 5.0f + static_cast<float>(cell_rows) * 28.0f + 6.0f + ImGui::GetStyle().ItemSpacing.y;
    // The legend goes on to further rows in a narrow window: the diagram leaves it that room.
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const auto usual = console.legend.empty() ? usual_legend() : std::vector<LegendItem>{};
    const auto& legend = console.legend.empty() ? usual : console.legend;
    const float legend_h = legend_height(legend, avail.x) + ImGui::GetStyle().ItemSpacing.y;
    const ImVec2 size{avail.x, std::max(80.0f, avail.y - cells_h - legend_h)};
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
    ImVec2 canvas = size;
    if (unit > 0.0f) {
        canvas.x = std::max(size.x, view_w * unit);
        canvas.y = std::max(size.y - ImGui::GetStyle().ScrollbarSize, view_h * unit);
    }
    ImGui::BeginChild("##diagram", size, ImGuiChildFlags_None, unit > 0.0f ? ImGuiWindowFlags_HorizontalScrollbar : ImGuiWindowFlags_NoScrollbar);
    if (console.scrolled_layout != console.layout || console.scrolled_unit != unit) {
        console.scrolled_layout = console.layout;
        console.scrolled_unit = unit;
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
            ImGui::SetScrollY(std::max(0.0f, at - size.y / 2));
        }
    }
    {
        const ImVec2 p = ImGui::GetCursorScreenPos();
        ImGui::InvisibleButton("##canvas", canvas,
                               ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);
        console.diagram_hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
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
        console.geometry = diagram::draw(ImGui::GetWindowDrawList(), rect, *console.layout, console.state, options, &console.interaction);
        console.diagram_rect = rect;
        draw_overlays(console.overlays, *console.layout, console.geometry, rect, context);
    }
    ImGui::EndChild();

    // The stretches' cells, then the legend.
    draw_cells(console.cells, context);
    draw_legend(legend, 0, context);
    console.actions.insert(console.actions.end(), context.actions.begin(), context.actions.end());
    ImGui::End();
}

} // namespace openrts::dispatch
