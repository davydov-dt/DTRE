// openrts-arm --demo: scenes from arm-demo/*.json5 and their windows' layouts
// (arm/src/demo.hpp).

#include "demo.hpp"

#include <openrts/core/json5.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <fstream>
#include <iterator>
#include <regex>

#include <imgui.h>
#include <imgui_internal.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

namespace openrts::arm {

using core::json5::Value;
using ui::tr;

namespace fs = std::filesystem;

fs::path demo_folder() {
#ifdef _WIN32
    wchar_t buffer[MAX_PATH * 4];
    const DWORD n = GetModuleFileNameW(nullptr, buffer, static_cast<DWORD>(std::size(buffer)));
    if (n > 0 && n < std::size(buffer)) return fs::path(std::wstring(buffer, n)).parent_path() / "arm-demo";
#endif
    return fs::current_path() / "arm-demo";
}

std::vector<std::string> demo_sheets(const fs::path& folder) {
    std::vector<std::string> out;
    std::error_code error;
    for (const auto& entry : fs::directory_iterator(folder, error)) {
        const auto name = entry.path().filename().string();
        if (name.size() > 8 && std::isdigit(static_cast<unsigned char>(name[0])) && std::isdigit(static_cast<unsigned char>(name[1])) &&
            name[2] == '-' && entry.path().extension() == ".json5")
            out.push_back(name.substr(0, 2));
    }
    std::sort(out.begin(), out.end());
    return out;
}

namespace {

std::string text(const Value& o, const char* key) {
    const auto* v = o.find(key);
    return v && v->is_string() ? v->string : std::string();
}
double number(const Value& o, const char* key, const double fallback) {
    const auto* v = o.find(key);
    return v && v->is_number() ? v->number : fallback;
}
bool flag(const Value& o, const char* key) {
    const auto* v = o.find(key);
    return v && v->is_boolean() && v->boolean;
}
const std::vector<Value>& list(const Value& o, const char* key) {
    static const std::vector<Value> none;
    const auto* v = o.find(key);
    return v && v->is_array() ? v->items : none;
}

dispatch::Tone tone_of(const std::string& name) {
    if (name == "ok") return dispatch::Tone::ok;
    if (name == "warn") return dispatch::Tone::warn;
    if (name == "error") return dispatch::Tone::error;
    if (name == "info") return dispatch::Tone::info;
    if (name == "neutral") return dispatch::Tone::neutral;
    if (name == "disabled") return dispatch::Tone::disabled;
    if (name == "moving") return dispatch::Tone::moving;
    if (name == "blocked") return dispatch::Tone::blocked;
    if (name == "local") return dispatch::Tone::local;
    return dispatch::Tone::normal;
}

dispatch::Chip chip_of(const Value& o) { return {text(o, "text"), tone_of(text(o, "tone")), text(o, "icon")}; }

std::optional<diagram::Pick> pick_of(const Value* v) {
    if (!v || !v->is_array() || v->items.size() != 2 || !v->items[0].is_string() || !v->items[1].is_string()) return std::nullopt;
    const auto& kind = v->items[0].string;
    diagram::Pick pick;
    pick.key = v->items[1].string;
    if (kind == "signal") pick.kind = diagram::PickKind::signal;
    else if (kind == "switch") pick.kind = diagram::PickKind::switch_;
    else if (kind == "section") pick.kind = diagram::PickKind::section;
    else if (kind == "train") pick.kind = diagram::PickKind::train;
    else return std::nullopt;
    return pick;
}

diagram::TrainTag train_of(const Value& o) {
    diagram::TrainTag t;
    t.number = text(o, "number");
    t.section = text(o, "section");
    t.dir = static_cast<int>(number(o, "dir", 0.0));
    t.kind = diagram::train_kind_from(text(o, "kind")).value_or(diagram::TrainKind::other);
    if (const auto* x = o.find("x"); x && x->is_number()) t.x = x->number;
    const auto side = text(o, "side");
    t.side = side == "above" ? -1 : side == "below" ? +1 : 0;
    t.delay = text(o, "delay");
    t.selected = flag(o, "selected");
    if (const auto* v = o.find("occupy"); v && v->is_boolean()) t.occupies = v->boolean;
    return t;
}

dispatch::ObjectPanel panel_of(const Value& o) {
    dispatch::ObjectPanel p;
    if (const auto pick = pick_of(o.find("object"))) p.object = *pick;
    p.title = text(o, "title");
    if (const auto* c = o.find("chip"); c && c->is_object()) p.chip = chip_of(*c);
    for (const auto& r : list(o, "properties")) p.properties.push_back({text(r, "label"), text(r, "value"), tone_of(text(r, "tone"))});
    p.lenses = text(o, "lenses");
    for (const auto& i : list(o, "lit"))
        if (i.is_number()) p.lit.insert(static_cast<int>(i.number));
    for (const auto& t : list(o, "lens_texts"))
        if (t.is_string()) p.lens_texts.push_back(t.string);
    for (const auto& b : list(o, "buttons")) p.buttons.push_back({text(b, "label"), flag(b, "disabled"), flag(b, "responsible")});
    p.note = text(o, "note");
    for (const auto& h : list(o, "history")) p.history.push_back({text(h, "time"), {}, text(h, "text"), tone_of(text(h, "tone"))});
    return p;
}

std::optional<std::string> read_file(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return std::nullopt;
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

} // namespace

SceneResult load_scene(const fs::path& folder, const std::string& sheet) {
    SceneResult result;
    fs::path file;
    std::error_code error;
    for (const auto& entry : fs::directory_iterator(folder, error))
        if (entry.path().filename().string().starts_with(sheet + "-") && entry.path().extension() == ".json5") file = entry.path();
    if (file.empty()) {
        result.error = "no scene " + sheet + " in " + folder.string();
        return result;
    }
    const auto source = read_file(file);
    if (!source) {
        result.error = "cannot read " + file.string();
        return result;
    }
    const auto parsed = core::json5::parse(*source);
    if (!parsed.ok()) {
        result.error = file.filename().string() + ": " + parsed.error;
        return result;
    }
    const Value& root = *parsed.value;
    Scene scene;
    scene.sheet = sheet;
    scene.title = text(root, "title");
    scene.caption = text(root, "caption");
    scene.layout = text(root, "layout");
    const auto station = text(root, "station");
    auto layout = diagram::load_layout(folder / (station.empty() ? "berezovo.layout.json5" : station));
    if (!layout.ok()) {
        result.error = station + ": " + layout.error;
        return result;
    }
    scene.station = std::move(*layout.layout);

    auto& c = scene.console;
    c.title = text(root, "window_title");
    c.area = text(root, "area");
    for (const auto& s : list(root, "status")) c.status.push_back({text(s, "text"), tone_of(text(s, "tone")), flag(s, "right")});
    for (const auto& cmd : list(root, "commands"))
        c.commands.push_back({text(cmd, "label"), text(cmd, "sub"), flag(cmd, "chosen"), flag(cmd, "responsible")});
    c.mode = text(root, "mode");
    c.mode_hint = text(root, "mode_hint");
    for (const auto& t : list(root, "tabs")) {
        dispatch::StationTab tab{text(t, "title"), text(t, "id")};
        if (c.station_tabs.empty()) c.station_tabs.push_back(tab);
        else scene.tabs.push_back({tab, text(t, "picture")});
    }
    c.yscale = static_cast<float>(number(root, "yscale", 1.0));
    if (const auto* v = root.find("control"); v && v->is_object()) c.control = chip_of(*v);
    if (const auto* v = root.find("bell"); v && v->is_object()) c.bell = chip_of(*v);
    for (const auto& b : list(root, "cells")) {
        dispatch::StretchCells cells;
        cells.title = text(b, "title");
        cells.right = flag(b, "right");
        for (const auto& t : list(b, "tracks"))
            cells.tracks.push_back({text(t, "track"), flag(t, "busy"), static_cast<int>(number(t, "dir", 1.0)), text(t, "role") != "send",
                                    text(t, "pending")});
        c.cells.push_back(std::move(cells));
    }
    // The live state: routes by name from the layout's table, then as told.
    if (const auto* st = root.find("state"); st && st->is_object()) {
        auto& s = c.state;
        for (const auto& r : list(*st, "routes"))
            if (r.is_string())
                if (const auto* route = scene.station.find_route(r.string)) s.set_route(*route);
        for (const auto& r : list(*st, "queued"))
            if (r.is_string())
                if (const auto* route = scene.station.find_route(r.string)) s.queued.push_back({route->shunting, route->path});
        if (const auto* sw = st->find("switches"); sw && sw->is_object())
            for (const auto& [number_, v] : sw->members) {
                auto& state = s.switches[number_];
                if (v.is_string()) {
                    state.position = diagram::switch_position_from(v.string).value_or(state.position);
                } else if (v.is_object()) {
                    state.position = diagram::switch_position_from(text(v, "pos")).value_or(state.position);
                    state.blocked = flag(v, "blocked");
                    state.local = flag(v, "local");
                    state.shared = flag(v, "shared");
                }
            }
        if (const auto* sg = st->find("signals"); sg && sg->is_object())
            for (const auto& [name, v] : sg->members) {
                auto& state = s.signals[name];
                if (v.is_string()) state.aspect = diagram::aspect_from(v.string);
                else if (v.is_object()) {
                    state.aspect = diagram::aspect_from(text(v, "aspect"));
                    state.blocked = flag(v, "blocked");
                }
            }
        for (const auto& o : list(*st, "occupied"))
            if (o.is_string()) s.occupied.insert(o.string);
        for (const auto& t : list(*st, "trains")) s.trains.push_back(train_of(t));
        for (const auto& p : list(*st, "selected"))
            if (const auto pick = pick_of(&p)) s.selected.push_back(*pick);
    }
    if (const auto* o = root.find("object"); o && o->is_object()) {
        c.object = panel_of(*o);
        c.objects.push_back(c.object);
    }
    for (const auto& o : list(root, "objects")) c.objects.push_back(panel_of(o));
    for (const auto& q : list(root, "queue")) {
        dispatch::QueueRow row;
        row.route = text(q, "route");
        if (const auto* t = q.find("train"); t && t->is_object()) row.train = train_of(*t);
        if (const auto* s = q.find("state"); s && s->is_object()) row.state = chip_of(*s);
        row.why = text(q, "why");
        row.by = text(q, "by");
        c.queue.push_back(std::move(row));
    }
    c.queue_selected = static_cast<int>(number(root, "queue_selected", -1.0));
    c.date = text(root, "date");
    for (const auto& j : list(root, "journal")) c.journal.push_back({text(j, "time"), text(j, "who"), text(j, "text"), tone_of(text(j, "tone"))});
    c.responsible_count = static_cast<int>(number(root, "responsible", 0.0));
    result.scene = std::move(scene);
    return result;
}

DemoView::DemoView(Scene scene, dispatch::Fonts fonts, const bool caption)
    : scene_(std::move(scene)), fonts_(fonts), caption_(caption) {
    scene_.console.layout = &scene_.station;
    legend_open_ = scene_.layout == "legend";
}

// The plate along the very bottom of a mock-up: its sheet, title and what it shows.
float DemoView::caption_bar() {
    const float h = 34.0f;
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDecoration;
    ImGui::PushStyleColor(ImGuiCol_WindowBg, IM_COL32(26, 28, 34, 255));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0.0f, 0.0f});
    if (ImGui::BeginViewportSideBar("##caption", ImGui::GetMainViewport(), ImGuiDir_Down, h, flags)) {
        auto* list = ImGui::GetWindowDrawList();
        const ImVec2 p = ImGui::GetWindowPos();
        const float w = ImGui::GetWindowWidth();
        list->AddLine({p.x, p.y + 1}, {p.x + w, p.y + 1}, IM_COL32(66, 150, 250, 255), 2.0f);
        ImFont* f = fonts_.heading;
        const float fs = 22.0f;
        const float cy = p.y + h / 2 + 1;
        const ImVec2 nsize = f->CalcTextSizeA(fs, FLT_MAX, 0.0f, scene_.sheet.c_str());
        const float nw = nsize.x + 18;
        list->AddRectFilled({p.x + 10, p.y + 6}, {p.x + 10 + nw, p.y + h - 5}, IM_COL32(66, 150, 250, 255), 3.0f);
        list->AddText(f, fs, {p.x + 10 + (nw - nsize.x) / 2, cy - nsize.y / 2}, IM_COL32(10, 20, 34, 255), scene_.sheet.c_str());
        float x = p.x + 10 + nw + 12;
        const ImVec2 tsize = f->CalcTextSizeA(fs, FLT_MAX, 0.0f, scene_.title.c_str());
        list->AddText(f, fs, {x, cy - tsize.y / 2}, IM_COL32(240, 242, 246, 255), scene_.title.c_str());
        x += tsize.x + 10;
        const char* tag = tr("ImGui mock-up · openRTS");
        const float tag_w = ImGui::CalcTextSize(tag).x;
        list->AddText({p.x + w - 12 - tag_w, cy - ImGui::GetTextLineHeight() / 2}, IM_COL32(130, 136, 146, 255), tag);
        const std::string line = "— " + scene_.caption;
        list->PushClipRect({x, p.y}, {p.x + w - 24 - tag_w, p.y + h}, true);
        list->AddText({x, cy - ImGui::GetTextLineHeight() / 2}, IM_COL32(205, 210, 218, 255), line.c_str());
        list->PopClipRect();
    }
    ImGui::End();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
    return h;
}

void DemoView::lay_out_dsp(const unsigned int dockspace) {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::DockBuilderRemoveNode(dockspace);
    ImGui::DockBuilderAddNode(dockspace, ImGuiDockNodeFlags_DockSpace);
    ImGui::DockBuilderSetNodeSize(dockspace, viewport->WorkSize);
    const float w = viewport->WorkSize.x;
    const float h = viewport->WorkSize.y;
    ImGuiID top = 0;
    ImGuiID rest = 0;
    ImGui::DockBuilderSplitNode(dockspace, ImGuiDir_Up, 58.0f / h, &top, &rest);
    ImGuiID right = 0;
    ImGui::DockBuilderSplitNode(rest, ImGuiDir_Right, 404.0f / w, &right, &rest);
    ImGuiID bottom = 0;
    ImGui::DockBuilderSplitNode(rest, ImGuiDir_Down, 296.0f / (h - 58.0f), &bottom, &rest);
    ImGuiID queue = 0;
    ImGuiID journal = 0;
    ImGui::DockBuilderSplitNode(bottom, ImGuiDir_Left, 0.55f, &queue, &journal);
    auto& c = scene_.console;
    ImGui::DockBuilderDockWindow(dispatch::command_bar_name().c_str(), top);
    ImGui::DockBuilderDockWindow(dispatch::station_tab_name(c.station_tabs.front()).c_str(), rest);
    for (const auto& t : scene_.tabs) ImGui::DockBuilderDockWindow(dispatch::station_tab_name(t.tab).c_str(), rest);
    ImGui::DockBuilderDockWindow(dispatch::object_window_name().c_str(), right);
    ImGui::DockBuilderDockWindow(dispatch::train_window_name().c_str(), right);
    ImGui::DockBuilderDockWindow(dispatch::stretch_window_name().c_str(), right);
    ImGui::DockBuilderDockWindow(dispatch::queue_window_name(c).c_str(), queue);
    ImGui::DockBuilderDockWindow(dispatch::automation_window_name().c_str(), queue);
    ImGui::DockBuilderDockWindow(dispatch::journal_window_name().c_str(), journal);
    ImGui::DockBuilderDockWindow(dispatch::responsible_window_name(c).c_str(), journal);
    if (auto* node = ImGui::DockBuilderGetNode(top))
        node->LocalFlags |= ImGuiDockNodeFlags_NoTabBar | ImGuiDockNodeFlags_NoWindowMenuButton | ImGuiDockNodeFlags_NoCloseButton;
    ImGui::DockBuilderFinish(dockspace);
}

void DemoView::lay_out_legend(const unsigned int dockspace) {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::DockBuilderRemoveNode(dockspace);
    ImGui::DockBuilderAddNode(dockspace, ImGuiDockNodeFlags_DockSpace);
    ImGui::DockBuilderSetNodeSize(dockspace, viewport->WorkSize);
    ImGui::DockBuilderDockWindow(dispatch::switch_legend_name().c_str(), dockspace);
    for (int i = 1; i <= 3; ++i) ImGui::DockBuilderDockWindow(dispatch::legend_tab_name(i).c_str(), dockspace);
    ImGui::DockBuilderFinish(dockspace);
}

namespace {

// Shows a docked window's tab in its node (focusing a docked window does
// not choose its tab in ImGui 1.91).
void select_tab(const std::string& name) {
    ImGuiWindow* window = ImGui::FindWindowByName(name.c_str());
    if (window && window->DockNode && window->DockNode->TabBar)
        window->DockNode->TabBar->NextSelectedTabId = window->TabId;
}

} // namespace

bool DemoView::frame(const double time, const bool still) {
    ++frames_;
    auto& c = scene_.console;
    const auto actions = dispatch::menu_bar(c.area);
    if (actions.legend) legend_open_ = true;
    if (caption_) caption_bar();
    dispatch::status_bar(c.status);
    const ImGuiID dockspace = ImHashStr("arm_dockspace");
    // Laid out once the menu and the bars have taken their places (the
    // viewport's work area is right from the second frame).
    if (frames_ == 2) {
        if (scene_.layout == "legend") lay_out_legend(dockspace);
        else lay_out_dsp(dockspace);
    }
    ImGui::DockSpaceOverViewport(dockspace, ImGui::GetMainViewport());
    if (scene_.layout == "legend") {
        dispatch::switch_legend_window(scene_.station, fonts_, time, still);
        for (int i = 1; i <= 3; ++i) dispatch::later_window(dispatch::legend_tab_name(i), nullptr);
        // Each frame the focused window's tab is the one shown in its node:
        // the legend of a switch, not the last window to appear.
        if (frames_ == 3) {
            select_tab(dispatch::switch_legend_name());
            ImGui::SetWindowFocus(dispatch::switch_legend_name().c_str());
        }
        return !actions.quit;
    }
    // Each node's windows in their tabs' order, the shown one first.
    dispatch::command_bar(c, fonts_);
    dispatch::station_window(c, fonts_, time, still);
    for (const auto& t : scene_.tabs) dispatch::later_window(dispatch::station_tab_name(t.tab), t.picture.empty() ? nullptr : t.picture.c_str());
    dispatch::object_window(c, fonts_);
    dispatch::later_window(dispatch::train_window_name(), "29-gid-train-card.png");
    dispatch::later_window(dispatch::stretch_window_name(), "45-topo-stretch.png");
    dispatch::queue_window(c);
    dispatch::later_window(dispatch::automation_window_name(), "30-auto-station.png");
    dispatch::journal_window(c);
    dispatch::later_window(dispatch::responsible_window_name(c), "07-dsp-responsible-confirm.png");
    if (legend_open_) {
        ImGui::SetNextWindowSize({1400.0f, 900.0f}, ImGuiCond_FirstUseEver);
        dispatch::switch_legend_window(scene_.station, fonts_, time, still);
    }
    // The first tab of each node shown, the station's window focused.
    if (frames_ == 3) {
        for (const auto& name : {dispatch::object_window_name(), dispatch::queue_window_name(c), dispatch::journal_window_name(),
                                 dispatch::station_tab_name(c.station_tabs.front())})
            select_tab(name);
        ImGui::SetWindowFocus(dispatch::station_tab_name(c.station_tabs.front()).c_str());
    }
    return !actions.quit;
}

} // namespace openrts::arm
