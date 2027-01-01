// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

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

using dispatch::chip_from;
using dispatch::pick_from;
using dispatch::tone_from;
using dispatch::train_from;

dispatch::ObjectPanel panel_of(const Value& o) {
    dispatch::ObjectPanel p;
    if (const auto pick = pick_from(o.find("object"))) p.object = *pick;
    p.title = text(o, "title");
    if (const auto* c = o.find("chip"); c && c->is_object()) p.chip = chip_from(*c);
    for (const auto& r : list(o, "properties")) p.properties.push_back({text(r, "label"), text(r, "value"), tone_from(text(r, "tone"))});
    p.lenses = text(o, "lenses");
    for (const auto& i : list(o, "lit"))
        if (i.is_number()) p.lit.insert(static_cast<int>(i.number));
    for (const auto& t : list(o, "lens_texts"))
        if (t.is_string()) p.lens_texts.push_back(t.string);
    for (const auto& b : list(o, "buttons")) p.buttons.push_back({text(b, "label"), flag(b, "disabled"), flag(b, "responsible")});
    p.note = text(o, "note");
    for (const auto& h : list(o, "history")) p.history.push_back({text(h, "time"), {}, text(h, "text"), tone_from(text(h, "tone"))});
    p.blocks = dispatch::blocks_from(o.find("blocks"));
    return p;
}

Place place_of(const Value& o) {
    Place place;
    if (const auto* at = o.find("at"); at && at->is_array() && at->items.size() == 2 && at->items[0].is_number())
        place.at = ImVec2{static_cast<float>(at->items[0].number), static_cast<float>(at->items[1].number)};
    if (const auto pick = pick_from(o.find("object"))) place.object = *pick;
    place.diagram = text(o, "diagram");
    place.block = text(o, "block");
    if (const auto corner = text(o, "corner"); !corner.empty()) place.corner = corner;
    place.dx = static_cast<float>(number(o, "dx", 0.0));
    place.dy = static_cast<float>(number(o, "dy", 0.0));
    place.anchor = text(o, "anchor");
    return place;
}

std::unique_ptr<DockNode> node_of(const Value& v) {
    auto node = std::make_unique<DockNode>();
    if (v.is_array()) {
        for (const auto& w : v.items)
            if (w.is_string()) node->windows.push_back(w.string);
        return node;
    }
    if (!v.is_object()) return node;
    node->no_tab_bar = flag(v, "no_tab_bar");
    for (const auto& w : list(v, "windows"))
        if (w.is_string()) node->windows.push_back(w.string);
    node->split = text(v, "split");
    node->size = static_cast<float>(number(v, "size", 0.0));
    node->ratio = static_cast<float>(number(v, "ratio", 0.0));
    if (const auto* a = v.find("a")) node->a = node_of(*a);
    if (const auto* b = v.find("b")) node->b = node_of(*b);
    if (!node->a || !node->b) node->split.clear();
    return node;
}

std::optional<std::string> read_file(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return std::nullopt;
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

// The ДСП's console: the commands along the top, the object at the right,
// the queue and the protocol under the station.
std::unique_ptr<DockNode> dsp_dock(const Scene& scene, const Value& root) {
    const auto leaf = [](std::vector<std::string> windows) {
        auto node = std::make_unique<DockNode>();
        node->windows = std::move(windows);
        return node;
    };
    const auto split = [](const char* dir, const float size, const float ratio, std::unique_ptr<DockNode> a, std::unique_ptr<DockNode> b) {
        auto node = std::make_unique<DockNode>();
        node->split = dir;
        node->size = size;
        node->ratio = ratio;
        node->a = std::move(a);
        node->b = std::move(b);
        return node;
    };
    std::vector<std::string> station;
    for (const auto& t : scene.console.station_tabs) station.push_back(t.id);
    for (const auto& t : scene.tabs) station.push_back(t.tab.id);
    // tabs_add: {station: ["id", …], right: […], queue: […], journal: […]}: more windows in those nodes' tabs;
    // sizes: {right: 404, bottom: 296}: the nodes' sizes when not the usual ones.
    std::vector<std::string> right{"object", "train", "stretch"};
    std::vector<std::string> queue{"queue", "automation"};
    std::vector<std::string> journal{"journal", "responsible"};
    if (const auto* add = root.find("tabs_add"); add && add->is_object()) {
        const auto more = [&](const char* key, std::vector<std::string>& to) {
            for (const auto& w : list(*add, key))
                if (w.is_string()) to.push_back(w.string);
        };
        more("station", station);
        more("right", right);
        more("queue", queue);
        more("journal", journal);
    }
    float right_size = 404.0f;
    float bottom_size = 296.0f;
    if (const auto* sizes = root.find("sizes"); sizes && sizes->is_object()) {
        right_size = static_cast<float>(number(*sizes, "right", right_size));
        bottom_size = static_cast<float>(number(*sizes, "bottom", bottom_size));
    }
    auto commands = leaf({"commands"});
    commands->no_tab_bar = true;
    auto bottom = split("left", 0.0f, 0.55f, leaf(std::move(queue)), leaf(std::move(journal)));
    auto middle = split("down", bottom_size, 0.0f, std::move(bottom), leaf(std::move(station)));
    auto rest = split("right", right_size, 0.0f, leaf(std::move(right)), std::move(middle));
    return split("up", 58.0f, 0.0f, std::move(commands), std::move(rest));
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
    // A scene may stand on another file (base: "dsp-base.json5"): its keys, each replaced by the scene's own.
    Value merged = *parsed.value;
    if (const auto base_name = text(merged, "base"); !base_name.empty()) {
        const auto base_source = read_file(folder / base_name);
        if (!base_source) {
            result.error = "cannot read " + (folder / base_name).string();
            return result;
        }
        const auto base = core::json5::parse(*base_source);
        if (!base.ok()) {
            result.error = base_name + ": " + base.error;
            return result;
        }
        Value joined = *base.value;
        for (const auto& [key, value] : merged.members) {
            bool replaced = false;
            for (auto& [base_key, base_value] : joined.members)
                if (base_key == key) {
                    base_value = value;
                    replaced = true;
                }
            if (!replaced) joined.members.emplace_back(key, value);
        }
        merged = std::move(joined);
    }
    const Value& root = merged;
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
    if (const auto* more = root.find("stations"); more && more->is_object())
        for (const auto& [name, v] : more->members) {
            if (!v.is_string()) continue;
            auto other = diagram::load_layout(folder / v.string);
            if (!other.ok()) {
                result.error = v.string + ": " + other.error;
                return result;
            }
            scene.stations.emplace(name, std::move(*other.layout));
        }

    auto& c = scene.console;
    c.title = text(root, "window_title");
    c.area = text(root, "area");
    for (const auto& s : list(root, "status")) c.status.push_back({text(s, "text"), tone_from(text(s, "tone")), flag(s, "right")});
    for (const auto& m : list(root, "menu"))
        if (m.is_string()) scene.menu.push_back(m.string);
    for (const auto& cmd : list(root, "commands"))
        c.commands.push_back({text(cmd, "label"), text(cmd, "sub"), flag(cmd, "chosen"), flag(cmd, "responsible")});
    // command: "…" chooses a command of the bar by its name (as the bar marks the chosen one: «… · выбран»).
    if (const auto chosen = text(root, "command"); !chosen.empty())
        for (auto& cmd : c.commands) {
            const auto mark = cmd.sub.find(" · выбран");
            if (mark != std::string::npos) cmd.sub.erase(mark);
            cmd.chosen = cmd.label == chosen;
            if (cmd.chosen) cmd.sub += " · выбран";
        }
    if (flag(root, "commands_disabled"))
        for (auto& cmd : c.commands) cmd.disabled = true;
    c.mode = text(root, "mode");
    c.mode_hint = text(root, "mode_hint");
    c.mode_tone = tone_from(text(root, "mode_tone"));
    for (const auto& t : list(root, "tabs")) {
        dispatch::StationTab tab{text(t, "title"), text(t, "id")};
        if (c.station_tabs.empty()) c.station_tabs.push_back(tab);
        else scene.tabs.push_back({tab, text(t, "picture")});
    }
    c.yscale = static_cast<float>(number(root, "yscale", 1.0));
    if (const auto* v = root.find("control"); v && v->is_object()) c.control = chip_from(*v);
    if (const auto* v = root.find("bell"); v && v->is_object()) c.bell = chip_from(*v);
    for (const auto& v : list(root, "chips")) c.chips.push_back(chip_from(v));
    if (const auto* h = root.find("hint"); h && h->is_object()) {
        c.hint = text(*h, "text");
        c.hint_lead = text(*h, "lead");
        c.hint_tone = h->find("tone") ? tone_from(text(*h, "tone")) : dispatch::Tone::info;
        c.hint_items = dispatch::items_from(h->find("items"));
    }
    c.overlays = dispatch::overlays_from(root.find("overlays"));
    c.legend = dispatch::legend_from(root.find("legend"));
    c.cells = dispatch::cells_from(root.find("cells"));
    if (const auto* v = root.find("train_numbers"); v && v->is_boolean()) c.train_numbers = v->boolean;
    if (const auto* v = root.find("section_names"); v && v->is_boolean()) c.section_names = v->boolean;
    if (const auto* st = root.find("state")) dispatch::live_state_from(*st, &scene.station, c.state);
    if (const auto* o = root.find("object"); o && o->is_object()) {
        c.object = panel_of(*o);
        c.objects.push_back(c.object);
    }
    for (const auto& o : list(root, "objects")) c.objects.push_back(panel_of(o));
    for (const auto& q : list(root, "queue")) {
        dispatch::QueueRow row;
        row.route = text(q, "route");
        if (const auto* t = q.find("train"); t && t->is_object()) row.train = train_from(*t);
        if (const auto* s = q.find("state"); s && s->is_object()) row.state = chip_from(*s);
        row.why = text(q, "why");
        row.by = text(q, "by");
        c.queue.push_back(std::move(row));
    }
    c.queue_selected = static_cast<int>(number(root, "queue_selected", -1.0));
    c.date = text(root, "date");
    for (const auto& j : list(root, "journal")) c.journal.push_back({text(j, "time"), text(j, "who"), text(j, "text"), tone_from(text(j, "tone"))});
    c.journal_selected = static_cast<int>(number(root, "journal_selected", -1.0));
    c.responsible_count = static_cast<int>(number(root, "responsible", 0.0));

    for (const auto& w : list(root, "windows")) {
        PanelWindow panel;
        panel.id = text(w, "id");
        panel.title = text(w, "title");
        panel.blocks = dispatch::blocks_from(w.find("blocks"));
        panel.no_scroll = flag(w, "no_scroll");
        panel.no_padding = flag(w, "no_padding");
        panel.close = flag(w, "close");
        scene.windows.push_back(std::move(panel));
    }
    for (const auto& w : list(root, "floats")) {
        FloatWindow f;
        f.id = text(w, "id");
        if (f.id.empty()) f.id = "float" + std::to_string(scene.floats.size());
        f.title = text(w, "title");
        if (const auto* r = w.find("rect"); r && r->is_array() && r->items.size() >= 2) {
            f.place.at = ImVec2{static_cast<float>(r->items[0].number), static_cast<float>(r->items[1].number)};
            if (r->items.size() > 2) f.width = static_cast<float>(r->items[2].number);
            if (r->items.size() > 3) f.height = static_cast<float>(r->items[3].number);
        }
        if (const auto* at = w.find("at"); at && at->is_object()) f.place = place_of(*at);
        if (const auto* v = w.find("width"); v && v->is_number()) f.width = static_cast<float>(v->number);
        if (const auto* v = w.find("height"); v && v->is_number()) f.height = static_cast<float>(v->number);
        f.modal = flag(w, "modal");
        f.no_title = flag(w, "no_title");
        f.right = text(w, "right");
        if (const auto* v = w.find("close"); v && v->is_boolean()) f.close = v->boolean;
        f.collapse = flag(w, "collapse");
        f.blocks = dispatch::blocks_from(w.find("blocks"));
        if (const auto* m = w.find("menu"); m && m->is_object()) f.menu = dispatch::menu_from(*m);
        scene.floats.push_back(std::move(f));
    }
    if (const auto* d = root.find("dock")) scene.dock = node_of(*d);
    for (const auto& f : list(root, "front"))
        if (f.is_string()) scene.front.push_back(f.string);
    for (const auto& m : list(root, "marks")) {
        Mark mark;
        mark.number = static_cast<int>(number(m, "n", 0.0));
        mark.place = place_of(m);
        if (m.find("corner") == nullptr) mark.place.corner = "tl";
        mark.text = text(m, "text");
        mark.cursor = flag(m, "cursor");
        scene.marks.push_back(std::move(mark));
    }
    if (const auto* d = root.find("dim"); d && d->is_number()) scene.dim = static_cast<float>(d->number);
    scene.no_menu = flag(root, "no_menu");
    scene.no_status = flag(root, "no_status");
    if (scene.layout != "legend" && scene.layout != "panels" && c.station_tabs.empty()) c.station_tabs.push_back({"Берёзово", "station"});
    if (!scene.dock && scene.layout != "legend") scene.dock = dsp_dock(scene, root);
    result.scene = std::move(scene);
    return result;
}

DemoView::DemoView(Scene scene, dispatch::Fonts fonts, const bool caption)
    : scene_(std::move(scene)), fonts_(fonts), caption_(caption) {
    scene_.console.layout = &scene_.station;
    legend_open_ = scene_.layout == "legend";
    dispatch::register_sheet_blocks();
    context_.fonts = &fonts_;
    context_.layout = [this](const std::string_view name) -> const diagram::Layout* {
        if (name.empty()) return &scene_.station;
        if (const auto it = scene_.stations.find(name); it != scene_.stations.end()) return &it->second;
        return &scene_.station;
    };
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

std::string DemoView::name_of(const std::string& id) const {
    const auto& c = scene_.console;
    for (const auto& w : scene_.windows)
        if (w.id == id) return w.title + "###" + w.id;
    if (id == "commands") return dispatch::command_bar_name();
    if (id == "object") return dispatch::object_window_name();
    if (id == "train") return dispatch::train_window_name();
    if (id == "stretch") return dispatch::stretch_window_name();
    if (id == "queue") return dispatch::queue_window_name(c);
    if (id == "automation") return dispatch::automation_window_name();
    if (id == "journal") return dispatch::journal_window_name();
    if (id == "responsible") return dispatch::responsible_window_name(c);
    for (const auto& t : c.station_tabs)
        if (t.id == id) return dispatch::station_tab_name(t);
    for (const auto& t : scene_.tabs)
        if (t.tab.id == id) return dispatch::station_tab_name(t.tab);
    return id + "###" + id;
}

void DemoView::build(const DockNode& node, const unsigned int id, const ImVec2 size) {
    if (node.split.empty()) {
        std::string shown;
        for (const auto& w : node.windows) {
            ImGui::DockBuilderDockWindow(name_of(w).c_str(), id);
            order_.push_back(w);
            if (shown.empty() && std::find(scene_.front.begin(), scene_.front.end(), w) != scene_.front.end()) shown = w;
        }
        if (shown.empty() && !node.windows.empty()) shown = node.windows.front();
        if (!shown.empty()) front_.push_back(shown);
        if (node.no_tab_bar)
            if (auto* n = ImGui::DockBuilderGetNode(id))
                n->LocalFlags |= ImGuiDockNodeFlags_NoTabBar | ImGuiDockNodeFlags_NoWindowMenuButton | ImGuiDockNodeFlags_NoCloseButton;
        return;
    }
    ImGuiDir dir = ImGuiDir_Left;
    if (node.split == "right") dir = ImGuiDir_Right;
    else if (node.split == "up") dir = ImGuiDir_Up;
    else if (node.split == "down") dir = ImGuiDir_Down;
    const bool across = dir == ImGuiDir_Left || dir == ImGuiDir_Right;
    const float total = std::max(1.0f, across ? size.x : size.y);
    const float ratio = std::clamp(node.ratio > 0.0f ? node.ratio : node.size / total, 0.03f, 0.97f);
    ImGuiID a = 0;
    ImGuiID b = 0;
    ImGui::DockBuilderSplitNode(id, dir, ratio, &a, &b);
    ImVec2 size_a = size;
    ImVec2 size_b = size;
    (across ? size_a.x : size_a.y) = total * ratio;
    (across ? size_b.x : size_b.y) = total - total * ratio;
    build(*node.a, a, size_a);
    build(*node.b, b, size_b);
}

void DemoView::lay_out(const unsigned int dockspace) {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::DockBuilderRemoveNode(dockspace);
    ImGui::DockBuilderAddNode(dockspace, ImGuiDockNodeFlags_DockSpace);
    ImGui::DockBuilderSetNodeSize(dockspace, viewport->WorkSize);
    order_.clear();
    front_.clear();
    if (scene_.dock) build(*scene_.dock, dockspace, viewport->WorkSize);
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

ImVec2 corner_of(const ImRect& b, const std::string& corner) {
    const ImVec2 c = b.GetCenter();
    if (corner == "t") return {c.x, b.Min.y};
    if (corner == "b") return {c.x, b.Max.y};
    if (corner == "l") return {b.Min.x, c.y};
    if (corner == "r") return {b.Max.x, c.y};
    if (corner == "tl") return b.Min;
    if (corner == "tr") return {b.Max.x, b.Min.y};
    if (corner == "bl") return {b.Min.x, b.Max.y};
    if (corner == "br") return b.Max;
    return c;
}

// The panel of an object clicked on the diagram: the scene's, or an empty one.
dispatch::ObjectPanel panel_for(const dispatch::Console& console, const diagram::Pick& pick) {
    for (const auto& p : console.objects)
        if (p.object == pick) return p;
    dispatch::ObjectPanel panel;
    panel.object = pick;
    switch (pick.kind) {
    case diagram::PickKind::signal: panel.title = ui::trf("Signal head %s", pick.key.c_str()); break;
    case diagram::PickKind::switch_: panel.title = ui::trf("Switch %s", pick.key.c_str()); break;
    case diagram::PickKind::section: panel.title = ui::trf("Section %s", pick.key.c_str()); break;
    case diagram::PickKind::train: panel.title = ui::trf("Train %s", pick.key.c_str()); break;
    case diagram::PickKind::variant: panel.title = ui::trf("Variant button %s", pick.key.c_str()); break;
    case diagram::PickKind::crossing: panel.title = tr("Level crossing"); break;
    }
    panel.note = tr("The mock-up has no data of this object.");
    return panel;
}

} // namespace

std::optional<ImVec2> DemoView::point_of(const Place& place) const {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    std::optional<ImVec2> p;
    if (place.object) {
        const diagram::Geometry* geometry = &scene_.console.geometry;
        const diagram::Layout* layout = &scene_.station;
        if (!place.diagram.empty()) {
            const auto g = context_.diagrams.find(place.diagram);
            const auto l = context_.layouts.find(place.diagram);
            if (g == context_.diagrams.end() || l == context_.layouts.end()) return std::nullopt;
            geometry = &g->second;
            layout = l->second;
        }
        const auto box = diagram::object_box(*layout, *geometry, *place.object);
        if (!box) return std::nullopt;
        p = corner_of(*box, place.corner);
    } else if (!place.block.empty()) {
        const auto it = context_.rects.find(place.block);
        if (it == context_.rects.end()) return std::nullopt;
        p = corner_of(it->second, place.corner);
    } else if (place.at) {
        // A point of the 1920×1080 picture, on this window's size.
        p = ImVec2{viewport->Pos.x + place.at->x * viewport->Size.x / 1920.0f, viewport->Pos.y + place.at->y * viewport->Size.y / 1080.0f};
    }
    if (!p) return std::nullopt;
    return ImVec2{std::floor(p->x + place.dx), std::floor(p->y + place.dy)};
}

bool DemoView::menu_bar() {
    if (scene_.menu.empty()) {
        const auto actions = dispatch::menu_bar(scene_.console.area);
        if (actions.legend) legend_open_ = true;
        return !actions.quit;
    }
    bool open = true;
    if (!ImGui::BeginMainMenuBar()) return open;
    for (std::size_t i = 0; i < scene_.menu.size(); ++i) {
        if (!ImGui::BeginMenu(scene_.menu[i].c_str())) continue;
        if (i == 0) {
            if (ImGui::MenuItem(tr("Quit"))) open = false;
        } else {
            ImGui::MenuItem(tr("This menu is not drawn in ImGui yet."), nullptr, false, false);
        }
        ImGui::EndMenu();
    }
    const std::string& right = scene_.console.area;
    if (!right.empty()) {
        const float w = ImGui::CalcTextSize(right.c_str()).x;
        ImGui::SameLine(ImGui::GetWindowWidth() - w - ImGui::GetStyle().WindowPadding.x - 4.0f);
        ImGui::TextDisabled("%s", right.c_str());
    }
    ImGui::EndMainMenuBar();
    return open;
}

void DemoView::window(const std::string& id, const double time, const bool still) {
    auto& c = scene_.console;
    for (auto& w : scene_.windows)
        if (w.id == id) {
            ImGuiWindowFlags flags = ImGuiWindowFlags_None;
            if (w.no_scroll) flags |= ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;
            if (!w.open) return; // closed by its tab's cross
            if (w.no_padding) ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0.0f, 0.0f});
            dispatch::panel_window(name_of(id), w.blocks, context_, flags, w.close ? &w.open : nullptr);
            if (w.no_padding) ImGui::PopStyleVar();
            return;
        }
    if (id == "commands") {
        dispatch::command_bar(c, fonts_);
    } else if (!c.station_tabs.empty() && id == c.station_tabs.front().id) {
        dispatch::station_window(c, fonts_, time, still);
        if (c.interaction.clicked) {
            c.state.selected = {*c.interaction.clicked};
            c.object = panel_for(c, *c.interaction.clicked);
        }
    } else if (id == "object") {
        dispatch::object_window(c, fonts_, time, still);
    } else if (id == "queue") {
        dispatch::queue_window(c);
    } else if (id == "journal") {
        dispatch::journal_window(c);
    } else {
        const char* picture = nullptr;
        if (id == "train") picture = "29-gid-train-card.png";
        else if (id == "stretch") picture = "45-topo-stretch.png";
        else if (id == "automation") picture = "30-auto-station.png";
        else if (id == "responsible") picture = "07-dsp-responsible-confirm.png";
        for (const auto& t : scene_.tabs)
            if (t.tab.id == id && !t.picture.empty()) picture = t.picture.c_str();
        dispatch::later_window(name_of(id), picture);
    }
}

void DemoView::float_window(FloatWindow& w) {
    if (!w.open) return; // closed by its cross
    const std::string name = w.title + "###" + w.id;
    const ImGuiCond when = frames_ <= 6 ? ImGuiCond_Always : ImGuiCond_Appearing;
    const auto at = point_of(w.place);
    if (!at && (w.place.object || !w.place.block.empty())) return; // its anchor is not drawn yet
    ImVec2 pivot{0.0f, 0.0f};
    if (!w.place.anchor.empty() && w.place.anchor[0] == 'r') pivot.x = 1.0f;
    if (w.place.anchor.size() > 1 && w.place.anchor[1] == 'b') pivot.y = 1.0f;
    if (at) ImGui::SetNextWindowPos(*at, when, pivot);
    ImGui::SetNextWindowBgAlpha(1.0f);
    const auto keep = [&] { context_.rects["float:" + w.id] = ImRect{ImGui::GetWindowPos(), {ImGui::GetWindowPos().x + ImGui::GetWindowSize().x, ImGui::GetWindowPos().y + ImGui::GetWindowSize().y}}; };
    ImGuiWindowFlags flags = ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoSavedSettings;
    if (!w.collapse || w.menu || w.modal) flags |= ImGuiWindowFlags_NoCollapse;
    if (w.width > 0.0f && w.height > 0.0f) {
        ImGui::SetNextWindowSize({w.width, w.height}, when);
    } else {
        flags |= ImGuiWindowFlags_AlwaysAutoResize;
        if (w.width > 0.0f) ImGui::SetNextWindowSizeConstraints({w.width, 0.0f}, {w.width, FLT_MAX});
    }
    if (w.menu) {
        flags |= ImGuiWindowFlags_NoTitleBar;
        ImGui::PushStyleColor(ImGuiCol_WindowBg, ImGui::GetStyleColorVec4(ImGuiCol_PopupBg));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {4.0f, 4.0f});
        if (ImGui::Begin(name.c_str(), nullptr, flags)) dispatch::draw_menu(*w.menu, context_);
        keep();
        ImGui::End();
        ImGui::PopStyleVar();
        ImGui::PopStyleColor();
        return;
    }
    if (w.no_title) flags |= ImGuiWindowFlags_NoTitleBar;
    if (w.modal) {
        if (!ImGui::IsPopupOpen(name.c_str())) ImGui::OpenPopup(name.c_str());
        if (ImGui::BeginPopupModal(name.c_str(), nullptr, flags)) {
            dispatch::draw_blocks(w.blocks, context_);
            keep();
            ImGui::EndPopup();
        }
        return;
    }
    // Every dialog of a picture with its title lit, as the one in work.
    ImGui::PushStyleColor(ImGuiCol_TitleBg, ImGui::GetStyleColorVec4(ImGuiCol_TitleBgActive));
    ImGui::PushStyleColor(ImGuiCol_TitleBgCollapsed, ImGui::GetStyleColorVec4(ImGuiCol_TitleBgActive));
    if (ImGui::Begin(name.c_str(), w.close ? &w.open : nullptr, flags)) dispatch::draw_blocks(w.blocks, context_);
    dispatch::title_right(w.right);
    keep();
    ImGui::End();
    ImGui::PopStyleColor(2);
}

bool DemoView::frame(const double time, const bool still) {
    ++frames_;
    auto& c = scene_.console;
    context_.time = time;
    context_.still = still;
    context_.actions.clear();
    c.actions.clear();
    const bool open = scene_.no_menu ? true : menu_bar();
    if (caption_) caption_bar();
    if (!scene_.no_status) dispatch::status_bar(c.status);
    const ImGuiID dockspace = ImHashStr("arm_dockspace");
    // Laid out once the menu and the bars have taken their places (the
    // viewport's work area is right from the second frame).
    if (frames_ == 2) {
        if (scene_.layout == "legend") lay_out_legend(dockspace);
        else lay_out(dockspace);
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
        return open;
    }
    if (frames_ < 2) return open;
    // Each node's windows in their tabs' order.
    for (const auto& id : order_) window(id, time, still);
    if (legend_open_) {
        ImGui::SetNextWindowSize({1400.0f, 900.0f}, ImGuiCond_FirstUseEver);
        dispatch::switch_legend_window(scene_.station, fonts_, time, still);
    }
    // The tab of each node the scene shows, its first one focused (each
    // frame the focused window's tab wins in its node).
    if (frames_ == 3) {
        for (const auto& id : front_) select_tab(name_of(id));
        std::string focus = front_.empty() ? std::string() : front_.back();
        if (!scene_.front.empty()) focus = scene_.front.front();
        else if (!c.station_tabs.empty() && scene_.layout != "panels") focus = c.station_tabs.front().id;
        if (!focus.empty()) ImGui::SetWindowFocus(name_of(focus).c_str());
    }
    // What is behind the dialogs dimmed (two of them side by side cannot both be ImGui's modal).
    if (frames_ >= 4 && scene_.dim > 0.0f) dispatch::dim_behind(scene_.dim, false);
    if (frames_ >= 4)
        for (auto& w : scene_.floats) float_window(w);
    // The plan's numbered marks, over everything.
    if (frames_ >= 5 && !scene_.marks.empty()) {
        auto* list = ImGui::GetForegroundDrawList();
        for (const auto& m : scene_.marks) {
            const auto p = point_of(m.place);
            if (!p) continue;
            if (m.cursor) {
                const ImVec2 points[] = {{p->x, p->y},                 {p->x, p->y + 17.0f},         {p->x + 4.5f, p->y + 13.0f}, {p->x + 8.0f, p->y + 20.0f},
                                         {p->x + 11.0f, p->y + 18.5f}, {p->x + 7.5f, p->y + 12.0f}, {p->x + 13.0f, p->y + 12.0f}};
                list->AddConcavePolyFilled(points, 7, IM_COL32(245, 246, 248, 255));
                list->AddPolyline(points, 7, IM_COL32(10, 10, 12, 255), ImDrawFlags_Closed, 1.3f);
                continue;
            }
            dispatch::number_mark(list, p->x, p->y, m.number, 11.0f);
            if (!m.text.empty()) {
                const ImVec2 size = ImGui::CalcTextSize(m.text.c_str());
                const ImVec2 at{p->x + 16.0f, p->y - size.y / 2};
                list->AddRectFilled({at.x - 4.0f, at.y - 2.0f}, {at.x + size.x + 4.0f, at.y + size.y + 2.0f}, IM_COL32(24, 20, 34, 235), 3.0f);
                list->AddText(at, IM_COL32(214, 196, 255, 255), m.text.c_str());
            }
        }
    }
    return open;
}

} // namespace openrts::arm
