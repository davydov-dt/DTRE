// АРМ ДСП: the station window (screen 01): its toolbar, the diagram with the
// live state, the stretches' cells under it and the legend line.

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

// A two-state button whose label carries the state ("Номера поездов: вкл").
bool toggle(const char* label, bool* on) {
    const ImGuiStyle& style = ImGui::GetStyle();
    const std::string text = trf("%s: %s", label, *on ? tr("on") : tr("off (a toggle)"));
    const float h = ImGui::GetFrameHeight();
    const float w = std::ceil(ImGui::CalcTextSize(text.c_str()).x + 2 * style.FramePadding.x + 16.0f);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::PushID(label);
    const bool pressed = ImGui::InvisibleButton("##toggle", {w, h});
    const bool hovered = ImGui::IsItemHovered();
    ImGui::PopID();
    if (pressed) *on = !*on;
    const ImU32 window = ImGui::GetColorU32(ImGuiCol_WindowBg);
    ImU32 fill = ImGui::GetColorU32(hovered ? ImGuiCol_ButtonHovered : ImGuiCol_Button);
    if (*on && !hovered) fill = diagram::mix(ImGui::GetColorU32(ImGuiCol_ButtonActive), window, 0.25f);
    auto* list = ImGui::GetWindowDrawList();
    list->AddRectFilled(p, {p.x + w, p.y + h}, fill, style.FrameRounding);
    list->AddCircleFilled({p.x + style.FramePadding.x + 5, p.y + h / 2}, 4.5f,
                          *on ? diagram::colour("ok") : diagram::mix(ImGui::GetColorU32(ImGuiCol_TextDisabled), fill, 0.3f), 12);
    list->AddText({p.x + style.FramePadding.x + 14, p.y + style.FramePadding.y}, ImGui::GetColorU32(ImGuiCol_Text), text.c_str());
    return pressed;
}

ObjectPanel panel_for(const Console& console, const diagram::Pick& pick) {
    for (const auto& p : console.objects)
        if (p.object == pick) return p;
    ObjectPanel panel;
    panel.object = pick;
    switch (pick.kind) {
    case diagram::PickKind::signal: panel.title = trf("Signal head %s", pick.key.c_str()); break;
    case diagram::PickKind::switch_: panel.title = trf("Switch %s", pick.key.c_str()); break;
    case diagram::PickKind::section: panel.title = trf("Section %s", pick.key.c_str()); break;
    case diagram::PickKind::train: panel.title = trf("Train %s", pick.key.c_str()); break;
    }
    panel.note = tr("The mock-up has no data of this object.");
    return panel;
}

// A stretch's cells: per track the control lamp, the two direction lamps,
// the state in words, «Смена направления» and «Дача согласия».
// The tracks' names in `bold` (the diagram's bold sans), the rest in the current font.
void stretch_cells(const StretchCells& cells, const float x, const float y, const bool right, ImFont* bold) {
    auto* list = ImGui::GetWindowDrawList();
    const ImGuiStyle& style = ImGui::GetStyle();
    const float rh = 28.0f;
    if (!bold) bold = ImGui::GetFont();
    const auto bold_width = [&](const std::string& s) { return bold->CalcTextSizeA(bold->FontSize, FLT_MAX, 0.0f, s.c_str()).x; };
    float label_w = 0.0f;
    for (const auto& t : cells.tracks) label_w = std::max(label_w, bold_width(t.track));
    label_w += 10.0f;
    float word_w = 0.0f;
    for (const char* w : {tr("receiving"), tr("sending"), tr("waits for consent")}) word_w = std::max(word_w, ImGui::CalcTextSize(w).x);
    word_w += 12.0f;
    const char* change = tr("Change the stretch's direction");
    const char* consent = tr("Give consent");
    const float b1 = ImGui::CalcTextSize(change).x + 2 * style.FramePadding.x;
    const float b2 = ImGui::CalcTextSize(consent).x + 2 * style.FramePadding.x;
    const float width = label_w + 22 + 46 + word_w + b1 + 6 + b2;
    const float x0 = right ? x - width : x;
    list->AddText({x0, y}, ImGui::GetColorU32(ImGuiCol_TextDisabled), cells.title.c_str());
    float yy = y + ImGui::GetTextLineHeight() + 5.0f;
    for (const auto& t : cells.tracks) {
        const float cy = yy + rh / 2;
        const float th = ImGui::GetTextLineHeight();
        list->AddText(bold, bold->FontSize, {x0, cy - bold->FontSize / 2}, ImGui::GetColorU32(ImGuiCol_Text), t.track.c_str());
        const float lx = x0 + label_w;
        list->AddCircleFilled({lx + 7, cy}, 6.5f, t.busy ? diagram::colour("lamp_red") : IM_COL32(96, 102, 112, 255), 16);
        list->AddCircle({lx + 7, cy}, 6.5f, IM_COL32(150, 156, 166, 255), 16, 1.0f);
        const float ax = lx + 22;
        const bool wait = t.pending == "wait";
        for (int k = 0; k < 2; ++k) {
            const int d = k == 0 ? -1 : +1;
            const float cx = ax + 11 + static_cast<float>(k) * 22;
            const bool lit = d == t.dir || wait;
            const ImU32 col = t.receiving ? diagram::colour("lamp_yellow") : diagram::colour("lamp_green");
            const ImU32 fill = lit ? col : diagram::colour("lamp_off");
            const ImVec2 a{cx + d * 8.0f, cy};
            const ImVec2 b{cx - d * 7.0f, cy - 7.0f};
            const ImVec2 c{cx - d * 7.0f, cy + 7.0f};
            list->AddTriangleFilled(a, b, c, fill);
            list->AddTriangle(a, b, c, IM_COL32(150, 156, 166, 255), 1.0f);
        }
        const float wx = ax + 46 + 4;
        const char* word = wait ? tr("waits for consent") : t.receiving ? tr("receiving") : tr("sending");
        list->AddText({wx, cy - th / 2}, t.pending.empty() ? ImGui::GetColorU32(ImGuiCol_Text) : diagram::colour("lamp_yellow"), word);
        const float bx = wx + word_w - 4;
        ImGui::PushID(&t);
        ImGui::SetCursorScreenPos({bx, cy - ImGui::GetFrameHeight() / 2});
        ImGui::Button(change);
        ImGui::SetCursorScreenPos({bx + b1 + 6, cy - ImGui::GetFrameHeight() / 2});
        if (t.pending == "consent") ImGui::PushStyleColor(ImGuiCol_Button, diagram::mix(diagram::colour("warn"), ImGui::GetColorU32(ImGuiCol_WindowBg), 0.2f));
        ImGui::Button(consent);
        if (t.pending == "consent") ImGui::PopStyleColor();
        ImGui::PopID();
        yy += rh;
    }
}

// A switch being thrown as the legend shows it: a scheme switch's size, its
// number with the plus bar over the stem, the stem up to the point and both
// branches after a gap, thin dim lines through the gaps so the broken
// branches still read as one switch (the developer on screen 01, 2026-12-14:
// «это как?» about a smaller one).
void moving_switch_symbol(ImDrawList* list, const float x0, const float x1, const float top, const float bottom,
                          ImFont* number_font) {
    const ImU32 track = diagram::colour("track");
    ImVec4 dim = ImGui::ColorConvertU32ToFloat4(track);
    const ImVec4 bg = ImGui::GetStyleColorVec4(ImGuiCol_WindowBg);
    dim = {dim.x + (bg.x - dim.x) * 0.6f, dim.y + (bg.y - dim.y) * 0.6f, dim.z + (bg.z - dim.z) * 0.6f, 1.0f};
    const ImU32 dim_u = ImGui::ColorConvertFloat4ToU32(dim);
    const float xp = x0 + (x1 - x0) * 0.4f;
    const float g = 8.0f;
    const float k = 0.7071f;
    const float len = (bottom - top) / k;
    list->AddLine({xp - 1, bottom}, {xp + g + 1, bottom}, dim_u, 1.4f);
    list->AddLine({xp, bottom}, {xp + (g + 1) * k, bottom - (g + 1) * k}, dim_u, 1.4f);
    list->AddLine({x0, bottom}, {xp, bottom}, track, 4.5f);
    list->AddLine({xp + g, bottom}, {x1, bottom}, track, 4.5f);
    list->AddLine({xp + g * k, bottom - g * k}, {xp + len * k, bottom - len * k}, track, 4.5f);
    const ImU32 white = IM_COL32(226, 230, 238, 255);
    ImFont* font = number_font ? number_font : ImGui::GetFont();
    const float size = 13.0f;
    const ImVec2 ts = font->CalcTextSizeA(size, FLT_MAX, 0.0f, "5");
    list->AddText(font, size, {xp - 10 - ts.x / 2, bottom - 9 - ts.y}, white, "5");
    list->AddLine({xp - 17, bottom - 7.5f}, {xp - 3, bottom - 7.5f}, white, 1.8f);
}

// The legend line: what each colour and mark means. Each item as wide as it
// needs, the spare room spread evenly.
void legend_line(const float x, const float y, const float width, ImFont* number_font) {
    auto* list = ImGui::GetWindowDrawList();
    struct Item {
        int kind; // 0 line, 1 dots, 2 moving switch, 3 lamps
        const char* meaning;
        const char* text;
    };
    const Item items[] = {
        {0, "track", tr("free")},          {0, "route", tr("train route")},       {0, "shunt_route", tr("shunting route")},
        {0, "occupied", tr("occupied")},   {1, "queued", tr("route in the queue")}, {2, "track", tr("switch being thrown")},
        {3, "lamp_yellow", tr("lights as on site")},
    };
    constexpr int n = 7;
    float need[n];
    float total = 0.0f;
    for (int i = 0; i < n; ++i) {
        const float sym = items[i].kind == 2 ? 62.0f : 34.0f;
        need[i] = sym + 10.0f + ImGui::CalcTextSize(items[i].text).x;
        total += need[i];
    }
    const float gap = std::max(12.0f, (width - total) / n);
    const float h = ImGui::GetTextLineHeight();
    const float cy = y + h / 2;
    float sx = x;
    for (int i = 0; i < n; ++i) {
        const auto& it = items[i];
        const ImU32 c = diagram::colour(it.meaning);
        float sym = 34.0f;
        switch (it.kind) {
        case 0: list->AddLine({sx, cy}, {sx + 34, cy}, c, 4.0f); break;
        case 1:
            for (float t = 0; t < 34; t += 8) list->AddLine({sx + t, cy}, {sx + std::min(34.0f, t + 4), cy}, c, 2.0f);
            break;
        case 2:
            sym = 62.0f;
            moving_switch_symbol(list, sx, sx + sym, cy - h / 2 - 3, cy + h / 2 + 2, number_font);
            break;
        default:
            list->AddCircleFilled({sx + 8, cy}, 6.0f, c, 16);
            list->AddCircleFilled({sx + 24, cy}, 6.0f, c, 16);
            break;
        }
        list->AddText({sx + sym + 10, y}, ImGui::GetColorU32(ImGuiCol_Text), it.text);
        sx += need[i] + gap;
    }
}

} // namespace

void station_window(Console& console, const Fonts& fonts, const double time, const bool still) {
    if (console.station_tabs.empty() || !console.layout) return;
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;
    if (!ImGui::Begin(station_tab_name(console.station_tabs.front()).c_str(), nullptr, flags)) {
        ImGui::End();
        return;
    }
    // The toolbar: what the diagram shows, its scale; the station's control and the approach bell.
    toggle(tr("Train numbers"), &console.train_numbers);
    ImGui::SameLine();
    toggle(tr("Section names"), &console.section_names);
    ImGui::SameLine();
    const char* scales[] = {tr("fit the window"), "100 %", "150 %"};
    ImGui::SetNextItemWidth(176.0f);
    if (ImGui::BeginCombo("##scale", trf("Scale: %s", scales[console.scale]).c_str())) {
        for (int i = 0; i < 3; ++i)
            if (ImGui::Selectable(scales[i], console.scale == i)) console.scale = i;
        ImGui::EndCombo();
    }
    {
        const float right = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x;
        ImGui::SameLine();
        const float y = ImGui::GetCursorScreenPos().y;
        float edge = right;
        if (console.bell) {
            ImGui::SetCursorScreenPos({0.0f, y});
            edge -= chip(*console.bell, edge) + 12.0f;
        }
        if (console.control) {
            ImGui::SetCursorScreenPos({0.0f, y});
            chip(*console.control, edge);
        }
        ImGui::SetCursorScreenPos({ImGui::GetWindowPos().x + ImGui::GetStyle().WindowPadding.x, y});
        ImGui::NewLine();
    }

    // The diagram.
    const float cells_h = console.cells.empty() ? 0.0f : ImGui::GetTextLineHeight() + 5.0f + 2 * 28.0f + 6.0f;
    const float legend_h = ImGui::GetTextLineHeight() + 8.0f;
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const ImVec2 size{avail.x, std::max(80.0f, avail.y - cells_h - legend_h)};
    const auto& view = console.layout->view;
    float unit = 0.0f; // fit
    if (console.scale == 1) unit = 24.0f;
    if (console.scale == 2) unit = 36.0f;
    ImVec2 canvas = size;
    if (unit > 0.0f) {
        canvas.x = std::max(size.x, static_cast<float>(view[2] - view[0]) * unit);
        canvas.y = std::max(size.y - ImGui::GetStyle().ScrollbarSize, static_cast<float>(view[3] - view[1]) * unit * console.yscale);
    }
    ImGui::BeginChild("##diagram", size, ImGuiChildFlags_None, unit > 0.0f ? ImGuiWindowFlags_HorizontalScrollbar : ImGuiWindowFlags_NoScrollbar);
    {
        const ImVec2 p = ImGui::GetCursorScreenPos();
        ImGui::InvisibleButton("##canvas", canvas, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
        const ImRect rect{p, add(p, canvas)};
        diagram::DrawOptions options;
        options.yscale = console.yscale;
        options.train_numbers = console.train_numbers;
        options.section_names = console.section_names;
        options.still = still;
        options.time = time;
        options.background = ImGui::GetColorU32(ImGuiCol_WindowBg);
        options.fonts = &fonts.diagram;
        diagram::Interaction interaction;
        diagram::draw(ImGui::GetWindowDrawList(), rect, *console.layout, console.state, options, &interaction);
        if (interaction.clicked) {
            console.state.selected = {*interaction.clicked};
            console.object = panel_for(console, *interaction.clicked);
        }
    }
    ImGui::EndChild();

    // The stretches' cells, then the legend.
    const ImVec2 below = ImGui::GetCursorScreenPos();
    const float left = ImGui::GetWindowPos().x + ImGui::GetStyle().WindowPadding.x;
    const float right = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x;
    // In the diagram's sans, as its labels.
    if (fonts.diagram.sans) ImGui::PushFont(fonts.diagram.sans);
    for (const auto& cells : console.cells)
        stretch_cells(cells, cells.right ? right - 12.0f : left + 12.0f, below.y + 2.0f, cells.right, fonts.diagram.sans_bold);
    if (fonts.diagram.sans) ImGui::PopFont();
    legend_line(left, below.y + cells_h + 4.0f, right - left, fonts.diagram.sans_bold);
    ImGui::SetCursorScreenPos({left, below.y + cells_h + legend_h});
    ImGui::Dummy({1.0f, 1.0f});
    ImGui::End();
}

} // namespace openrts::dispatch
