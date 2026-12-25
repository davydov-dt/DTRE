#include "scenario_editor.hpp"

#include "ui_dialog.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <future>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#define IMGUI_DEFINE_MATH_OPERATORS
#include <imgui.h>

#include <openrts/core/vfs.hpp>
#include <openrts/formats/activity.hpp>
#include <openrts/formats/route_world.hpp>
#include <openrts/formats/rolling_stock.hpp>
#include <openrts/formats/track_database.hpp>
#include <openrts/formats/train_path.hpp>
#include <openrts/simulation/track_network.hpp>
#include <openrts/simulation/train_route.hpp>
#include <openrts/simulation/speed_limits.hpp>
#include <openrts/trackmap/track_map.hpp>
#include <openrts/ui/fonts.hpp>
#include <openrts/ui/text.hpp>

namespace openrts::game {

namespace {

constexpr ImU32 colour(const int r, const int g, const int b, const int a = 255) {
    return IM_COL32(r, g, b, a);
}
constexpr ImU32 white = colour(245, 247, 250);
constexpr ImU32 grey = colour(158, 164, 176);
constexpr ImU32 dim = colour(116, 122, 134);
constexpr ImU32 accent = colour(82, 132, 255);
constexpr ImU32 panel = colour(20, 22, 26, 238);
constexpr ImU32 panel_line = colour(255, 255, 255, 28);
constexpr ImU32 row_hover = colour(32, 35, 42, 255);
constexpr ImU32 danger = colour(255, 112, 112);
constexpr ImU32 good = colour(126, 214, 148);

constexpr ImVec4 text_grey{0.62f, 0.64f, 0.69f, 1.0f};
constexpr ImVec4 text_dim{0.46f, 0.48f, 0.53f, 1.0f};
constexpr ImVec4 text_white{0.96f, 0.97f, 0.98f, 1.0f};
constexpr ImVec4 text_danger{1.0f, 0.44f, 0.44f, 1.0f};
constexpr ImVec4 text_warn{0.95f, 0.76f, 0.36f, 1.0f};
constexpr ImVec4 text_good{0.49f, 0.84f, 0.58f, 1.0f};

std::string lower(const std::string_view text) { return core::fold_case(text); }

bool has_extension(const std::string_view name, const std::string_view extension) {
    if (name.size() < extension.size()) return false;
    return lower(name.substr(name.size() - extension.size())) == extension;
}

void text_at(ImDrawList* draw, ImFont* font, const float size, const ImVec2 at, const ImU32 colour_,
             const std::string_view text) {
    draw->AddText(font, size, at, colour_, text.data(), text.data() + text.size());
}

ImVec2 text_size(ImFont* font, const float size, const std::string_view text) {
    return font->CalcTextSizeA(size, FLT_MAX, 0.0f, text.data(), text.data() + text.size());
}

bool panel_begin(const char* id, const ImVec2 size, const float radius = 16.0f, const bool scroll = false) {
    ImGui::PushStyleColor(ImGuiCol_ChildBg, panel);
    ImGui::PushStyleColor(ImGuiCol_Border, panel_line);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, radius);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, 1.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(16.0f, 14.0f));
    const ImGuiWindowFlags flags = scroll ? ImGuiWindowFlags_None : (ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    return ImGui::BeginChild(id, size, ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding, flags);
}

void panel_end() {
    ImGui::EndChild();
    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor(2);
}

bool menu_button(const char* label, const ImVec2 size = {0.0f, 0.0f}, const bool primary = false) {
    if (primary) {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4{0.32f, 0.52f, 1.0f, 1.0f});
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4{0.40f, 0.60f, 1.0f, 1.0f});
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4{0.26f, 0.44f, 0.90f, 1.0f});
        ImGui::PushStyleColor(ImGuiCol_Text, text_white);
    } else {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4{0.13f, 0.14f, 0.17f, 1.0f});
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4{0.19f, 0.21f, 0.26f, 1.0f});
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4{0.23f, 0.26f, 0.32f, 1.0f});
        ImGui::PushStyleColor(ImGuiCol_Text, text_white);
    }
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 8.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4{1.0f, 1.0f, 1.0f, 0.10f});
    const bool pressed = ImGui::Button(label, size);
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(4);
    return pressed;
}

void section(const char* text) {
    ImGui::Dummy(ImVec2{0.0f, 6.0f});
    ImGui::TextColored(text_grey, "%s", text);
    ImGui::Separator();
    ImGui::Dummy(ImVec2{0.0f, 2.0f});
}

std::string utf8_path(const std::filesystem::path& path) {
    const auto text = path.u8string();
    return std::string(text.begin(), text.end());
}

std::string virtual_text(const std::filesystem::path& path) {
    std::string text = utf8_path(path);
    std::replace(text.begin(), text.end(), '\\', '/');
    return text;
}

std::string trim(std::string text) {
    const auto not_space = [](const unsigned char c) { return c != ' ' && c != '\t' && c != '\r' && c != '\n'; };
    text.erase(text.begin(), std::find_if(text.begin(), text.end(), not_space));
    text.erase(std::find_if(text.rbegin(), text.rend(), not_space).base(), text.end());
    return text;
}

bool text_input(const char* id, std::string& value, const std::size_t capacity = 256, const ImGuiInputTextFlags flags = 0) {
    std::vector<char> buffer(capacity, '\0');
    std::snprintf(buffer.data(), capacity, "%s", value.c_str());
    if (ImGui::InputText(id, buffer.data(), capacity, flags)) {
        value.assign(buffer.data());
        return true;
    }
    return false;
}

bool text_area(const char* id, std::string& value, const std::size_t capacity = 1024) {
    std::vector<char> buffer(capacity, '\0');
    std::snprintf(buffer.data(), capacity, "%s", value.c_str());
    if (ImGui::InputTextMultiline(id, buffer.data(), capacity, ImVec2{-1.0f, 80.0f})) {
        value.assign(buffer.data());
        return true;
    }
    return false;
}

bool list_combo(const char* id, int& index, const std::vector<std::string>& items, const char* empty = "—") {
    const std::string preview = index >= 0 && static_cast<std::size_t>(index) < items.size() ? items[static_cast<std::size_t>(index)] : empty;
    bool changed = false;
    if (ImGui::BeginCombo(id, preview.c_str())) {
        for (std::size_t i = 0; i < items.size(); ++i) {
            ImGui::PushID(static_cast<int>(i));
            if (ImGui::Selectable(items[i].c_str(), static_cast<int>(i) == index)) {
                index = static_cast<int>(i);
                changed = true;
            }
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    return changed;
}

std::string time_text(const int seconds) {
    const int clamped = std::clamp(seconds, 0, 24 * 3600 - 1);
    char buffer[16];
    std::snprintf(buffer, sizeof(buffer), "%02d:%02d", clamped / 3600, (clamped / 60) % 60);
    return buffer;
}

bool time_edit(const char* id, int& seconds, const int max_hours = 23) {
    int hours = std::clamp(seconds / 3600, 0, max_hours);
    int minutes = std::clamp((seconds / 60) % 60, 0, 59);
    ImGui::PushID(id);
    ImGui::SetNextItemWidth(74.0f);
    bool changed = ImGui::DragInt("##hours", &hours, 0.2f, 0, max_hours, "%d ч");
    ImGui::SameLine(0.0f, 4.0f);
    ImGui::SetNextItemWidth(74.0f);
    changed |= ImGui::DragInt("##minutes", &minutes, 0.4f, 0, 59, "%d мин");
    ImGui::PopID();
    if (changed) seconds = std::clamp(hours, 0, max_hours) * 3600 + std::clamp(minutes, 0, 59) * 60;
    return changed;
}

bool optional_time(const char* id, std::optional<std::int32_t>& value, const int max_hours = 23) {
    bool has = value.has_value();
    bool changed = false;
    ImGui::PushID(id);
    if (ImGui::Checkbox("##given", &has)) {
        changed = true;
        if (has) value = value.value_or(0);
        else value.reset();
    }
    if (has) {
        ImGui::SameLine(0.0f, 6.0f);
        int seconds = value.value_or(0);
        if (time_edit("##at", seconds, max_hours)) {
            value = seconds;
            changed = true;
        }
    }
    ImGui::PopID();
    return changed;
}

bool optional_speed(const char* id, std::optional<float>& value) {
    bool has = value.has_value();
    bool changed = false;
    ImGui::PushID(id);
    if (ImGui::Checkbox("##given", &has)) {
        changed = true;
        if (has) value = value.value_or(0.0f);
        else value.reset();
    }
    if (has) {
        ImGui::SameLine(0.0f, 6.0f);
        float kmh = value.value_or(0.0f) * 3.6f;
        ImGui::SetNextItemWidth(120.0f);
        if (ImGui::DragFloat("##kmh", &kmh, 0.5f, 0.0f, 250.0f, "%.0f км/ч")) {
            value = std::max(0.0f, kmh) / 3.6f;
            changed = true;
        }
    }
    ImGui::PopID();
    return changed;
}

formats::ActivityPoint to_activity(const simulation::TrackPoint& point) {
    return formats::ActivityPoint{point.tile_x, point.tile_z, point.x, point.y, point.z};
}

simulation::TrackPoint to_track(const formats::ActivityPoint& point) {
    simulation::TrackPoint track;
    track.tile_x = point.tile_x;
    track.tile_z = point.tile_z;
    track.x = point.x;
    track.y = point.y;
    track.z = point.z;
    return track;
}

double world_x(const formats::ActivityPoint& point) { return static_cast<double>(point.tile_x) * formats::route_tile_size + point.x; }
double world_z(const formats::ActivityPoint& point) { return static_cast<double>(point.tile_z) * formats::route_tile_size + point.z; }

// The point on the other side of `start` from `heading`: the same train
// standing the other way round.
formats::ActivityPoint mirrored(const formats::ActivityPoint& start, const formats::ActivityPoint& heading) {
    const double x = 2.0 * world_x(start) - world_x(heading);
    const double z = 2.0 * world_z(start) - world_z(heading);
    const int tile_x = static_cast<int>(std::floor(x / formats::route_tile_size));
    const int tile_z = static_cast<int>(std::floor(z / formats::route_tile_size));
    return formats::ActivityPoint{tile_x, tile_z, x - static_cast<double>(tile_x) * formats::route_tile_size, start.y,
                                  z - static_cast<double>(tile_z) * formats::route_tile_size};
}

std::string first_letter(const std::string& text) {
    if (text.empty()) return "?";
    std::size_t length = 1;
    const unsigned char lead = static_cast<unsigned char>(text.front());
    if ((lead & 0xE0u) == 0xC0u) length = 2;
    else if ((lead & 0xF0u) == 0xE0u) length = 3;
    else if ((lead & 0xF8u) == 0xF0u) length = 4;
    return text.substr(0, std::min(length, text.size()));
}

const char* service_short(const formats::ActivityServiceType type) {
    switch (type) {
    case formats::ActivityServiceType::player: return "PLAYER";
    case formats::ActivityServiceType::standing: return "STATIC";
    case formats::ActivityServiceType::traffic: return "TRAFFIC";
    default: return "OTHER";
    }
}

const char* service_ru(const formats::ActivityServiceType type) {
    switch (type) {
    case formats::ActivityServiceType::player: return "Игровая";
    case formats::ActivityServiceType::standing: return "Стоянка";
    case formats::ActivityServiceType::traffic: return "Трафик";
    default: return "Другая";
    }
}

ImU32 service_colour(const formats::ActivityServiceType type) {
    switch (type) {
    case formats::ActivityServiceType::player: return accent;
    case formats::ActivityServiceType::standing: return good;
    case formats::ActivityServiceType::traffic: return colour(240, 170, 90);
    default: return grey;
    }
}

std::string sanitise_stem(const std::string& name) {
    std::string out;
    for (const unsigned char byte : name) {
        if (byte >= 128 || std::isalnum(byte) || byte == ' ' || byte == '-' || byte == '_') out.push_back(static_cast<char>(byte));
        else out.push_back('_');
    }
    out = trim(out);
    while (out.find("  ") != std::string::npos) out.replace(out.find("  "), 2, " ");
    if (out.empty()) out = "scenario";
    return out;
}

} // namespace

struct ScenarioEditor::Impl {
    std::shared_ptr<core::Vfs> vfs;
    std::filesystem::path root;
    bool loaded = false;
    bool active = false;
    bool back_requested = false;
    bool play_requested = false;
    std::filesystem::path play_overlay;
    std::string play_activity;

    std::vector<std::string> routes;
    std::vector<std::string> consists;
    int route_index = -1;
    std::vector<formats::TrainPath> paths;

    struct Row {
        std::string file;
        std::string name;
        formats::Activity activity;
    };
    std::vector<Row> rows;
    int scenario_index = -1;

    formats::Activity document;
    std::string file_stem;
    bool has_document = false;
    bool exists = false;
    bool dirty = false;
    std::vector<formats::Activity> undo_stack;
    std::vector<formats::Activity> redo_stack;
    formats::Activity undo_baseline;
    bool undo_ready = false;
    double undo_time = 0.0;
    std::filesystem::path autosave_path;
    std::string autosave_status;
    bool autosave_error = false;
    double last_autosave_time = 0.0;
    std::vector<std::pair<std::string, std::string>> recent;
    std::string pending_recent_scenario;

    int selected_service = -1;
    int selected_train = -1;
    int selected_stop = -1;
    int selected_global_event = -1;
    int selected_service_event = -1;
    int selected_menu = -1;
    int selected_limit = -1;
    int selected_object = -1;
    int selected_block_point = -1;
    int selected_wagon_group = -1;
    int selected_global_block_point = -1;
    int selected_path_point = -1;

    // "Взять сигнал с карты" for a SignalOverride block: the scope of the
    // event and the path to the block inside its tree.
    bool picking_signal = false;
    bool picking_location = false;
    bool picking_player = false;
    bool pick_global = true;
    int pick_service = -1;
    int pick_event = -1;
    bool pick_outcome = false;
    std::string pick_path;

    int schedule_margin = 5;
    int schedule_dwell = 120;
    struct ScheduleConflict {
        std::string text;
        int service = -1;
        int train = -1;
        int stop = -1;
        std::string station;
    };
    std::vector<ScheduleConflict> conflicts;

    bool path_editor = false;
    std::string path_editor_name;
    std::vector<simulation::TrackLocation> path_editor_points;
    std::vector<simulation::PlanPointKind> path_editor_kinds;
    std::vector<float> path_editor_waits;
    std::vector<std::map<std::uint32_t, std::uint32_t>> path_editor_branches;
    std::string scenario_search;

    struct NetworkResult {
        std::unique_ptr<simulation::TrackNetwork> network;
        std::string error;
    };
    std::unique_ptr<simulation::TrackNetwork> network;
    float route_speed_limit = 0.0f;
    std::unique_ptr<trackmap::TrackMap> map;
    std::future<NetworkResult> network_future;
    bool network_loading = false;
    bool map_fitted = false;
    bool want_fit = false;
    std::string network_error;
    std::vector<std::string> stations;

    std::string status;
    bool status_error = false;
    std::vector<std::string> problems;

    enum class Pending { none, back, route, scenario, create, duplicate, wizard, import };
    Pending pending = Pending::none;
    int pending_index = -1;
    int pending_template = 0;
    bool open_discard = false;
    bool open_delete = false;

    // The step-by-step creation wizard: a guided sequence over the fields that
    // new_document fills, without touching the open document until "Создать".
    bool wizard_open = false;
    bool wizard_active = false;
    int wizard_step = 0;
    int wizard_route = -1;
    int wizard_template = 0;
    std::string wizard_name = "Новый сценарий";
    std::string wizard_description;
    int wizard_start_time = 8 * 3600;
    int wizard_duration = 60;
    int wizard_season = 1;
    int wizard_weather = 0;
    std::string wizard_service_name = "Игровая служба";
    int wizard_consist = -1;
    std::string wizard_path;
    std::vector<formats::TrainPath> wizard_paths;
    float wizard_speed = 25.0f;

    // The timetable wizard: a list of stations turned into a .pat, a start
    // point and a calculated schedule for the selected train.
    bool timetable_open = false;
    bool timetable_active = false;
    std::vector<std::string> timetable_stations;
    int timetable_pick = 0;
    int timetable_hour = 8;
    int timetable_minute = 0;
    int timetable_dwell_min = 2;
    float timetable_speed_kmh = 60.0f;
    bool timetable_events = true;
    std::string timetable_error;

    // Importing an .act of another route: the source list, loaded lazily.
    bool import_open = false;
    bool import_active = false;
    int import_route = -1;
    int import_scenario = -1;
    std::vector<formats::ActivityFile> import_files;
    std::string import_filter;
    std::string import_error;

    // --- content -----------------------------------------------------------

    void set_content(std::shared_ptr<core::Vfs> content, std::filesystem::path installation) {
        if (loaded && vfs == content && root == installation) return;
        vfs = std::move(content);
        root = std::move(installation);
        loaded = true;
        rescan();
        load_recent();
    }

    void rescan() {
        stop_network();
        routes.clear();
        consists.clear();
        paths.clear();
        route_index = -1;
        rows.clear();
        scenario_index = -1;
        document = {};
        file_stem.clear();
        has_document = false;
        exists = false;
        dirty = false;
        selected_service = selected_train = selected_stop = -1;
        status.clear();
        status_error = false;
        if (!vfs) {
            status = "Папка игры не задана: выберите её в настройках.";
            status_error = true;
            return;
        }
        scan_routes();
        scan_consists();
        if (routes.empty()) {
            status = "В этой папке нет маршрутов (ROUTES).";
            status_error = true;
            return;
        }
    }

    void scan_routes() {
        const auto folder = core::VirtualPath::parse("ROUTES");
        if (!folder) return;
        for (const auto& entry : vfs->list(*folder)) {
            if (!entry.directory) continue;
            bool track = false;
            for (const auto& file : vfs->list(entry.path))
                if (!file.directory && has_extension(file.path.filename(), ".trk")) track = true;
            if (track) routes.emplace_back(entry.path.filename());
        }
        std::sort(routes.begin(), routes.end(),
                  [](const std::string& a, const std::string& b) { return core::fold_case(a) < core::fold_case(b); });
    }

    void scan_consists() {
        std::set<std::string> seen;
        std::vector<core::VirtualPath> stack;
        for (const auto* name : {"TRAINS/CONSISTS_RTS", "TRAINS/CONSISTS"})
            if (const auto folder = core::VirtualPath::parse(name)) stack.push_back(*folder);
        while (!stack.empty()) {
            const auto folder = stack.back();
            stack.pop_back();
            for (const auto& entry : vfs->list(folder)) {
                if (entry.directory) {
                    stack.push_back(entry.path);
                    continue;
                }
                std::string name(entry.path.filename());
                if (!has_extension(name, ".con")) continue;
                name.resize(name.size() - 4);
                if (seen.insert(core::fold_case(name)).second) consists.push_back(name);
            }
        }
        std::sort(consists.begin(), consists.end(),
                  [](const std::string& a, const std::string& b) { return core::fold_case(a) < core::fold_case(b); });
    }

    [[nodiscard]] std::optional<core::VirtualPath> route_path() const {
        if (route_index < 0 || static_cast<std::size_t>(route_index) >= routes.size()) return std::nullopt;
        return core::VirtualPath::parse("ROUTES/" + routes[static_cast<std::size_t>(route_index)]);
    }

    void select_route(const int index) {
        reset_undo();
        if (index < 0 || static_cast<std::size_t>(index) >= routes.size()) return;
        if (index == route_index) return;
        const auto route = core::VirtualPath::parse("ROUTES/" + routes[static_cast<std::size_t>(index)]);
        if (!route) return;
        stop_network();
        route_index = index;
        route_speed_limit = formats::load_route_definition(*vfs, *route).speed_limit;
        paths = formats::load_train_paths(*vfs, *route);
        refresh_scenarios();
        start_network();
    }

    std::filesystem::path recent_file() const {
#ifdef _WIN32
        if (const wchar_t* appdata = _wgetenv(L"APPDATA"); appdata && *appdata)
            return std::filesystem::path(appdata) / L"openRTS" / L"recent_scenarios.txt";
#endif
        if (const char* appdata = std::getenv("APPDATA"); appdata && *appdata)
            return std::filesystem::path(appdata) / "openRTS" / "recent_scenarios.txt";
        std::error_code error;
        return std::filesystem::temp_directory_path(error) / "openRTS" / "recent_scenarios.txt";
    }

    void load_recent() {
        recent.clear();
        std::ifstream file(recent_file());
        std::string line;
        while (std::getline(file, line) && recent.size() < 8) {
            const auto tab = line.find('\t');
            if (tab == std::string::npos) continue;
            recent.emplace_back(line.substr(0, tab), line.substr(tab + 1));
        }
    }

    void remember_scenario(const std::string& route, const std::string& scenario) {
        if (route.empty() || scenario.empty()) return;
        recent.erase(std::remove(recent.begin(), recent.end(), std::make_pair(route, scenario)), recent.end());
        recent.insert(recent.begin(), std::make_pair(route, scenario));
        if (recent.size() > 8) recent.resize(8);
        std::error_code error;
        const auto path = recent_file();
        std::filesystem::create_directories(path.parent_path(), error);
        std::ofstream file(path, std::ios::binary);
        for (const auto& entry : recent) file << entry.first << '\t' << entry.second << '\n';
    }

    void refresh_scenarios() {
        rows.clear();
        scenario_index = -1;
        document = {};
        file_stem.clear();
        has_document = false;
        exists = false;
        dirty = false;
        selected_service = selected_train = selected_stop = -1;
        selected_global_event = selected_service_event = -1;
        selected_menu = -1;
        picking_signal = false;
        const auto route = route_path();
        if (!route) return;
        for (auto& file : formats::load_activities(*vfs, *route))
            rows.push_back(Row{file.file, file.activity.name, std::move(file.activity)});
        std::sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) {
            const int by_name = core::fold_case(a.name).compare(core::fold_case(b.name));
            return by_name != 0 ? by_name < 0 : core::fold_case(a.file) < core::fold_case(b.file);
        });
        if (!rows.empty()) {
            int target = 0;
            if (!pending_recent_scenario.empty()) {
                for (std::size_t i = 0; i < rows.size(); ++i) {
                    if (rows[i].file == pending_recent_scenario) {
                        target = static_cast<int>(i);
                        break;
                    }
                }
                pending_recent_scenario.clear();
            }
            select_scenario(target);
        }
    }

    void select_scenario(const int index) {
        if (index < 0 || static_cast<std::size_t>(index) >= rows.size()) return;
        scenario_index = index;
        document = rows[static_cast<std::size_t>(index)].activity;
        file_stem = rows[static_cast<std::size_t>(index)].file;
        has_document = true;
        exists = true;
        dirty = false;
        reset_undo();
        if (route_index >= 0 && static_cast<std::size_t>(route_index) < routes.size())
            remember_scenario(routes[static_cast<std::size_t>(route_index)],
                              rows[static_cast<std::size_t>(index)].file);
        selected_service = document.services.empty() ? -1 : 0;
        selected_train = selected_service >= 0 && !document.services[static_cast<std::size_t>(selected_service)].trains.empty() ? 0 : -1;
        selected_stop = -1;
        selected_global_event = document.global_events.empty() ? -1 : 0;
        selected_service_event = -1;
        selected_menu = document.menus.empty() ? -1 : 0;
        picking_signal = false;
        status.clear();
        status_error = false;
        if (!document.ok()) {
            status = "Файл прочитан с ошибкой: " + document.error;
            status_error = true;
        }
    }

    [[nodiscard]] std::string unique_stem(const std::string& base) const {
        const auto dir = root / "ROUTES" / routes[static_cast<std::size_t>(route_index)] / "RTS_ACT";
        const auto taken = [&](const std::string& stem) {
            for (const auto& row : rows)
                if (core::fold_case(row.file) == core::fold_case(stem)) return true;
            std::error_code error;
            return std::filesystem::exists(dir / (stem + ".act"), error);
        };
        std::string stem = sanitise_stem(base);
        if (!taken(stem)) return stem;
        for (int i = 2; i < 100; ++i) {
            const std::string candidate = stem + "_" + std::to_string(i);
            if (!taken(candidate)) return candidate;
        }
        return stem + "_new";
    }

    void new_document(int preset = 0) {
        if (route_index < 0) return;
        document = {};
        document.route_id = routes[static_cast<std::size_t>(route_index)];
        document.name = "Новый сценарий";
        document.starts_in = "start";
        document.ends_in = "end";
        document.start_time = 8 * 3600;
        document.duration = 3600;
        document.season = 1;
        document.weather = 0;

        formats::ActivityService service;
        service.id = 1;
        service.name = "Игровая служба";
        service.type = formats::ActivityServiceType::player;
        service.type_name = "PLAYER";
        service.starts = "SINGLE";
        if (!paths.empty()) service.path = paths.front().file;
        formats::ActivityTrain train;
        train.id = 1;
        if (!consists.empty()) train.consist = consists.front();
        train.start_time = document.start_time;
        train.max_speed = 25.0f;
        train.service_type = "PASSENGER";
        train.state = 1;
        if (preset == 1) {
            document.name = "Пассажирский сценарий";
            document.type = "PASSENGER";
            document.duration = 2 * 3600;
            service.name = "Пассажирская служба";
            train.service_type = "PASSENGER";
            train.max_speed = 25.0f;
        } else if (preset == 2) {
            document.name = "Грузовой сценарий";
            document.type = "FREIGHT";
            document.duration = 2 * 3600;
            service.name = "Грузовая служба";
            train.service_type = "FREIGHT";
            train.max_speed = 20.0f;
        } else if (preset == 3) {
            document.name = "Манёвры";
            document.type = "SHUNTING";
            service.name = "Маневровая служба";
            train.service_type = "FREIGHT";
            train.max_speed = 10.0f;
        } else if (preset == 4) {
            document.name = "Перегон";
            document.type = "TRANSFER";
            service.name = "Перегонная служба";
            train.service_type = "PASSENGER";
            train.max_speed = 25.0f;
        }
        service.trains.push_back(train);
        document.services.push_back(service);
        document.player_train = formats::Activity::PlayerTrain{1, 1, 0, "CABIN"};

        file_stem = unique_stem("scenario");
        has_document = true;
        exists = false;
        dirty = true;
        reset_undo();
        selected_service = 0;
        selected_train = 0;
        selected_stop = -1;
        selected_global_event = -1;
        selected_service_event = -1;
        selected_menu = -1;
        picking_signal = false;
        status = "Новый сценарий: сохраните его, чтобы он появился в списке.";
        status_error = false;
    }

    void request_new(const int preset) {
        pending_template = preset;
        request(Pending::create);
    }

    // The wizard's defaults follow the chosen template, the same values
    // new_document sets, so a created scenario matches the template list.
    void wizard_defaults_for_template(const int preset) {
        wizard_template = preset;
        wizard_name = "Новый сценарий";
        wizard_service_name = "Игровая служба";
        wizard_duration = 60;
        wizard_speed = 25.0f;
        if (preset == 1) {
            wizard_name = "Пассажирский сценарий";
            wizard_service_name = "Пассажирская служба";
            wizard_duration = 120;
        } else if (preset == 2) {
            wizard_name = "Грузовой сценарий";
            wizard_service_name = "Грузовая служба";
            wizard_duration = 120;
            wizard_speed = 20.0f;
        } else if (preset == 3) {
            wizard_name = "Манёвры";
            wizard_service_name = "Маневровая служба";
            wizard_speed = 10.0f;
        } else if (preset == 4) {
            wizard_name = "Перегон";
            wizard_service_name = "Перегонная служба";
            wizard_duration = 120;
        }
    }

    void wizard_load_route() {
        wizard_paths.clear();
        wizard_path.clear();
        if (!vfs || wizard_route < 0 || wizard_route >= static_cast<int>(routes.size())) return;
        const auto route = core::VirtualPath::parse("ROUTES/" + routes[static_cast<std::size_t>(wizard_route)]);
        if (!route) return;
        wizard_paths = formats::load_train_paths(*vfs, *route);
        if (!wizard_paths.empty()) wizard_path = wizard_paths.front().file;
    }

    void start_wizard() {
        wizard_open = true;
        wizard_active = false;
        wizard_step = 0;
        wizard_route = route_index;
        wizard_description.clear();
        wizard_start_time = 8 * 3600;
        wizard_season = 1;
        wizard_weather = 0;
        wizard_consist = consists.empty() ? -1 : 0;
        wizard_defaults_for_template(0);
        wizard_load_route();
    }

    void finish_wizard() {
        if (wizard_route < 0 || wizard_route >= static_cast<int>(routes.size())) {
            wizard_step = 0;
            status = "Мастер: выберите маршрут.";
            status_error = true;
            return;
        }
        const std::string name = trim(wizard_name);
        if (name.empty()) {
            wizard_step = 1;
            status = "Мастер: задайте название сценария.";
            status_error = true;
            return;
        }
        if (wizard_route != route_index) select_route(wizard_route);
        if (route_index != wizard_route) {
            status = "Мастер: не удалось переключить маршрут.";
            status_error = true;
            return;
        }
        new_document(wizard_template);
        document.name = name;
        document.description = wizard_description;
        document.start_time = std::clamp(wizard_start_time, 0, 24 * 3600 - 1);
        document.duration = std::max(1, wizard_duration) * 60;
        document.season = std::clamp(wizard_season, 0, 3);
        document.weather = std::clamp(wizard_weather, 0, 2);
        if (!document.services.empty()) {
            auto& service = document.services.front();
            const std::string service_name = trim(wizard_service_name);
            if (!service_name.empty()) service.name = service_name;
            if (!wizard_path.empty()) service.path = wizard_path;
            if (!service.trains.empty()) {
                auto& train = service.trains.front();
                if (wizard_consist >= 0 && wizard_consist < static_cast<int>(consists.size()))
                    train.consist = consists[static_cast<std::size_t>(wizard_consist)];
                train.max_speed = std::clamp(wizard_speed, 1.0f, 120.0f);
                train.start_time = document.start_time;
            }
        }
        file_stem = unique_stem(document.name);
        reset_undo();
        touch();
        status = "Мастер создал сценарий: проверьте расстановку и сохраните.";
        status_error = false;
        wizard_active = false;
        ImGui::CloseCurrentPopup();
    }

    void duplicate_document() {
        if (!has_document) return;
        formats::Activity copy = document;
        copy.name = document.name.empty() ? "Сценарий (копия)" : document.name + " (копия)";
        document = std::move(copy);
        file_stem = unique_stem(document.name);
        exists = false;
        touch();
        status = "Копия создана: сохраните её под своим именем.";
        status_error = false;
    }

    void load_import_files() {
        import_files.clear();
        import_scenario = -1;
        import_error.clear();
        if (!vfs || import_route < 0 || import_route >= static_cast<int>(routes.size())) return;
        const auto route = core::VirtualPath::parse("ROUTES/" + routes[static_cast<std::size_t>(import_route)]);
        if (!route) {
            import_error = "Не удалось открыть маршрут.";
            return;
        }
        import_files = formats::load_activities(*vfs, *route);
        std::sort(import_files.begin(), import_files.end(), [](const formats::ActivityFile& a, const formats::ActivityFile& b) {
            const int by_name = core::fold_case(a.activity.name).compare(core::fold_case(b.activity.name));
            return by_name != 0 ? by_name < 0 : core::fold_case(a.file) < core::fold_case(b.file);
        });
        if (!import_files.empty()) import_scenario = 0;
    }

    void open_import() {
        import_open = true;
        import_active = false;
        import_filter.clear();
        import_route = route_index >= 0 ? route_index : (routes.empty() ? -1 : 0);
        load_import_files();
    }

    void apply_import() {
        if (import_scenario < 0 || static_cast<std::size_t>(import_scenario) >= import_files.size()) return;
        if (route_index < 0) {
            status = "Сначала выберите маршрут для импорта.";
            status_error = true;
            return;
        }
        const auto& source = import_files[static_cast<std::size_t>(import_scenario)];
        document = source.activity;
        document.route_id = routes[static_cast<std::size_t>(route_index)];
        file_stem = unique_stem(document.name.empty() ? source.file : document.name);
        has_document = true;
        exists = false;
        dirty = true;
        reset_undo();
        selected_service = document.services.empty() ? -1 : 0;
        selected_train = selected_service >= 0 && !document.services[static_cast<std::size_t>(selected_service)].trains.empty() ? 0 : -1;
        selected_stop = -1;
        selected_global_event = document.global_events.empty() ? -1 : 0;
        selected_service_event = -1;
        selected_menu = document.menus.empty() ? -1 : 0;
        picking_signal = false;
        status = "Импортирован сценарий «" + (document.name.empty() ? source.file : document.name) +
                 "» из маршрута " + routes[static_cast<std::size_t>(import_route)] +
                 ": проверьте пути и составы, затем сохраните.";
        status_error = false;
        import_active = false;
        ImGui::CloseCurrentPopup();
    }

    bool start_playtest() {
        if (!has_document || route_index < 0) {
            status = "Сначала выберите сценарий.";
            status_error = true;
            return false;
        }
        if (!event_names_ok()) {
            status = "В событиях есть пустые имена — проверка не запущена.";
            status_error = true;
            return false;
        }
        const std::string stem = exists && !file_stem.empty() ? file_stem : unique_stem(document.name);
        std::error_code error;
        const auto base = std::filesystem::temp_directory_path(error) / "openrts_playtest";
        if (error) {
            status = "Не удалось получить папку для проверки.";
            status_error = true;
            return false;
        }
        const auto dir =
            base / "ROUTES" / routes[static_cast<std::size_t>(route_index)] / "RTS_ACT";
        std::filesystem::create_directories(dir, error);
        if (error) {
            status = "Не удалось создать папку для проверки.";
            status_error = true;
            return false;
        }
        std::string message;
        if (!formats::save_activity(dir / (stem + ".act"), document, message)) {
            status = message.empty() ? "Не удалось записать копию для проверки." : message;
            status_error = true;
            return false;
        }
        play_overlay = base;
        play_activity = stem;
        play_requested = true;
        status = "Пробный запуск на временной копии: маршрут не изменяется.";
        status_error = false;
        return true;
    }

    bool save_document() {
        if (!has_document) return false;
        if (route_index < 0) {
            status = "Не выбран маршрут.";
            status_error = true;
            return false;
        }
        if (!event_names_ok()) {
            status = "У событий есть блоки без имени — заполните их перед сохранением.";
            status_error = true;
            return false;
        }
        if (!exists) file_stem = unique_stem(document.name);
        else if (file_stem.empty()) file_stem = unique_stem(document.name);
        const auto dir = root / "ROUTES" / routes[static_cast<std::size_t>(route_index)] / "RTS_ACT";
        std::error_code error;
        std::filesystem::create_directories(dir, error);
        const auto target = dir / (file_stem + ".act");
        std::string message;
        if (!formats::save_activity(target, document, message)) {
            status = message.empty() ? "Не удалось сохранить сценарий." : message;
            status_error = true;
            return false;
        }
        exists = true;
        dirty = false;
        status = "Сохранено: " + utf8_path(target);
        status_error = false;
        bool found = false;
        for (auto& row : rows) {
            if (core::fold_case(row.file) != core::fold_case(file_stem)) continue;
            row.name = document.name;
            row.activity = document;
            found = true;
        }
        if (!found) rows.push_back(Row{file_stem, document.name, document});
        for (std::size_t i = 0; i < rows.size(); ++i)
            if (core::fold_case(rows[i].file) == core::fold_case(file_stem)) scenario_index = static_cast<int>(i);
        return true;
    }

    void delete_document() {
        if (!exists || route_index < 0) return;
        const auto target = root / "ROUTES" / routes[static_cast<std::size_t>(route_index)] / "RTS_ACT" / (file_stem + ".act");
        std::error_code error;
        std::filesystem::remove(target, error);
        if (error) {
            status = "Не удалось удалить файл: " + error.message();
            status_error = true;
            return;
        }
        status = "Удалено: " + utf8_path(target);
        status_error = false;
        const int was = scenario_index;
        refresh_scenarios();
        if (!rows.empty()) select_scenario(std::min(was, static_cast<int>(rows.size()) - 1));
    }

    void request(const Pending action, const int index = -1) {
        if (dirty) {
            pending = action;
            pending_index = index;
            open_discard = true;
            return;
        }
        perform(action, index);
    }

    void perform(const Pending action, const int index) {
        switch (action) {
        case Pending::back:
            active = false;
            back_requested = true;
            break;
        case Pending::route: select_route(index); break;
        case Pending::scenario: select_scenario(index); break;
        case Pending::create: new_document(pending_template); pending_template = 0; break;
        case Pending::duplicate: duplicate_document(); break;
        case Pending::wizard: start_wizard(); break;
        case Pending::import: open_import(); break;
        case Pending::none: break;
        }
        pending = Pending::none;
        pending_index = -1;
    }

    void reset_undo() {
        undo_stack.clear();
        redo_stack.clear();
        undo_baseline = document;
        undo_ready = has_document;
        undo_time = 0.0;
        autosave_path.clear();
        autosave_status.clear();
        autosave_error = false;
        last_autosave_time = 0.0;
    }

    void clamp_navigation() {
        selected_global_event =
            std::clamp(selected_global_event, -1, static_cast<int>(document.global_events.size()) - 1);
        selected_menu = std::clamp(selected_menu, -1, static_cast<int>(document.menus.size()) - 1);
        if (const auto* service = selected_service_ptr(); service) {
            selected_service_event =
                std::clamp(selected_service_event, -1, static_cast<int>(service->events.size()) - 1);
        } else {
            selected_service_event = -1;
        }
    }

    void undo_document() {
        if (!has_document || undo_stack.empty()) return;
        redo_stack.push_back(document);
        if (redo_stack.size() > 32) redo_stack.erase(redo_stack.begin());
        document = std::move(undo_stack.back());
        undo_stack.pop_back();
        undo_baseline = document;
        undo_ready = true;
        undo_time = 0.0;
        dirty = true;
        clamp_selection();
        clamp_navigation();
        status = "Отменено.";
        status_error = false;
    }

    void redo_document() {
        if (!has_document || redo_stack.empty()) return;
        undo_stack.push_back(document);
        if (undo_stack.size() > 32) undo_stack.erase(undo_stack.begin());
        document = std::move(redo_stack.back());
        redo_stack.pop_back();
        undo_baseline = document;
        undo_ready = true;
        undo_time = 0.0;
        dirty = true;
        clamp_selection();
        clamp_navigation();
        status = "Возвращено.";
        status_error = false;
    }

    void touch() {
        dirty = true;
        if (!has_document) return;
        const double now = ImGui::GetTime();
        if (undo_ready && now - undo_time >= 0.4) {
            undo_stack.push_back(undo_baseline);
            if (undo_stack.size() > 32) undo_stack.erase(undo_stack.begin());
            redo_stack.clear();
            undo_time = now;
        }
        undo_baseline = document;
        undo_ready = true;
    }

    void autosave_document() {
        if (!has_document || !dirty) return;
        last_autosave_time = ImGui::GetTime();
        std::error_code error;
        const auto directory = std::filesystem::temp_directory_path(error) / "openrts_autosave";
        if (error) return;
        std::filesystem::create_directories(directory, error);
        if (error) return;
        const auto target = directory / (file_stem + ".act");
        std::string message;
        if (!formats::save_activity(target, document, message)) {
            autosave_error = true;
            autosave_status = message.empty() ? "Автосохранение не удалось." : message;
            return;
        }
        autosave_path = target;
        autosave_error = false;
        autosave_status = "Автосохранение: " + target.filename().string();
    }

    void restore_autosave() {
        if (autosave_path.empty()) return;
        std::ifstream file(autosave_path, std::ios::binary);
        if (!file) {
            autosave_error = true;
            autosave_status = "Не удалось открыть автосохранение.";
            return;
        }
        std::string bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        auto restored = formats::parse_activity(bytes);
        if (!restored.ok()) {
            autosave_error = true;
            autosave_status = "Автосохранение повреждено.";
            return;
        }
        document = std::move(restored);
        has_document = true;
        dirty = true;
        clamp_selection();
        clamp_navigation();
        touch();
        status = "Восстановлено из автосохранения.";
        status_error = false;
    }

    // --- track map ---------------------------------------------------------

    void start_network() {
        stop_network();
        const auto route = route_path();
        if (!route) return;
        const auto content = vfs;
        const std::string text = route->str();
        network_loading = true;
        network_error.clear();
        network_future = std::async(std::launch::async, [content, text]() {
            NetworkResult result;
            const auto parsed = core::VirtualPath::parse(text);
            if (!parsed) {
                result.error = "Некорректный путь маршрута.";
                return result;
            }
            result.network = simulation::TrackNetwork::load(*content, *parsed, &result.error);
            if (!result.network && result.error.empty()) result.error = "Не удалось прочитать путевую сеть.";
            return result;
        });
    }

    void stop_network() {
        if (network_future.valid()) network_future.wait();
        network_future = {};
        network_loading = false;
        map.reset();
        network.reset();
        stations.clear();
        network_error.clear();
        map_fitted = false;
        want_fit = false;
    }

    void poll_network() {
        if (!network_loading || !network_future.valid()) return;
        if (network_future.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
        auto result = network_future.get();
        network_loading = false;
        if (!result.network) {
            network_error = result.error.empty() ? "Не удалось прочитать путевую сеть." : result.error;
            return;
        }
        network = std::move(result.network);
        map = std::make_unique<trackmap::TrackMap>(*network, formats::RoutePosition{});
        map->overlay = [this](ImDrawList* draw) {
            if (!map) return;
            if (picking_signal && network) {
                for (const auto& item : network->database().items) {
                    if (item.kind != formats::TrackItemKind::signal || !item.has_position) continue;
                    const auto at = map->screen(
                        to_track(formats::ActivityPoint{item.tile_x, item.tile_z, item.x, item.y, item.z}));
                    draw->AddCircleFilled(at, 4.0f, IM_COL32(255, 190, 80, 140), 12);
                    draw->AddCircle(at, 7.0f, IM_COL32(255, 190, 80, 235), 12, 1.6f);
                }
            }
            if (path_editor && network) {
                ImVec2 previous;
                bool has_previous = false;
                for (const auto& location : path_editor_points) {
                    if (const auto point = network->point(location.node, location.offset)) {
                        const ImVec2 at = map->screen(*point);
                        if (has_previous) draw->AddLine(previous, at, IM_COL32(255, 190, 80, 220), 2.0f);
                        draw->AddCircleFilled(at, 5.0f, IM_COL32(255, 190, 80, 235), 12);
                        previous = at;
                        has_previous = true;
                    }
                }
            }
            if (document.player_position) {
                const ImVec2 at = map->screen(to_track(*document.player_position));
                draw->AddCircleFilled(at, 6.0f, IM_COL32(82, 132, 255, 235), 12);
                draw->AddCircle(at, 10.0f, IM_COL32(255, 255, 255, 220), 12, 1.5f);
                draw->AddText(ImVec2{at.x + 8.0f, at.y - 8.0f}, IM_COL32(245, 247, 250, 255), "P");
            }
            if (const auto* service = selected_service_ptr(); service && network && map && !service->path.empty()) {
                for (const auto& path : paths) {
                    if (core::fold_case(path.file) != core::fold_case(service->path)) continue;
                    ImVec2 previous;
                    ImVec2 before_previous;
                    bool has_previous = false;
                    bool has_before = false;
                    for (const auto& point : path.points) {
                        formats::ActivityPoint position;
                        position.tile_x = point.position.tile_x;
                        position.tile_z = point.position.tile_z;
                        position.x = point.position.x;
                        position.y = point.position.y;
                        position.z = point.position.z;
                        const ImVec2 at = map->screen(to_track(position));
                        if (has_previous) {
                            draw->AddLine(previous, at, IM_COL32(255, 190, 80, 160), 2.0f);
                            before_previous = previous;
                            has_before = true;
                        }
                        previous = at;
                        has_previous = true;
                    }
                    if (has_before) {
                        trackmap::draw_direction_arrow(draw, previous, before_previous, accent,
                                                       IM_COL32(0, 0, 0, 200), 6.0f);
                    }
                    break;
                }
            }
            const auto* train = selected_train_ptr();
            if (!train || !train->start || !train->heading) return;
            const ImVec2 rear = map->screen(to_track(*train->start));
            const ImVec2 front = map->screen(to_track(*train->heading));
            trackmap::draw_direction_arrow(draw, front, rear, accent, IM_COL32(0, 0, 0, 200), 6.0f);
        };
        collect_stations();
        want_fit = true;
    }

    void collect_stations() {
        stations.clear();
        if (!network) return;
        for (const auto& item : network->database().items) {
            if (item.kind != formats::TrackItemKind::platform) continue;
            const std::string name = trim(item.station);
            if (name.empty()) continue;
            const bool known = std::any_of(stations.begin(), stations.end(), [&](const std::string& station) {
                return core::fold_case(station) == core::fold_case(name);
            });
            if (!known) stations.push_back(name);
        }
        std::sort(stations.begin(), stations.end(),
                  [](const std::string& a, const std::string& b) { return core::fold_case(a) < core::fold_case(b); });
    }

    [[nodiscard]] std::vector<simulation::TrackPoint> fit_points() const {
        std::vector<simulation::TrackPoint> points;
        if (!network) return points;
        for (std::uint32_t i = 1; i < network->node_count(); ++i) {
            const auto* node = network->node(i);
            if (!node) continue;
            if (node->kind == formats::TrackNodeKind::vector) {
                if (const auto p = network->point(i, 0.0)) points.push_back(*p);
                if (const auto p = network->point(i, node->length)) points.push_back(*p);
            } else if (const auto p = network->node_position(i)) {
                points.push_back(*p);
            }
        }
        return points;
    }

    // --- selection helpers -------------------------------------------------

    [[nodiscard]] formats::ActivityService* selected_service_ptr() {
        if (selected_service < 0 || static_cast<std::size_t>(selected_service) >= document.services.size()) return nullptr;
        return &document.services[static_cast<std::size_t>(selected_service)];
    }

    [[nodiscard]] formats::ActivityTrain* selected_train_ptr() {
        auto* service = selected_service_ptr();
        if (!service || selected_train < 0 || static_cast<std::size_t>(selected_train) >= service->trains.size()) return nullptr;
        return &service->trains[static_cast<std::size_t>(selected_train)];
    }

    [[nodiscard]] formats::ActivityStop* selected_stop_ptr() {
        auto* train = selected_train_ptr();
        if (!train || selected_stop < 0 || static_cast<std::size_t>(selected_stop) >= train->schedule.size()) return nullptr;
        return &train->schedule[static_cast<std::size_t>(selected_stop)];
    }

    void clamp_selection() {
        if (document.services.empty()) {
            selected_service = selected_train = selected_stop = -1;
            return;
        }
        selected_service = std::clamp(selected_service, 0, static_cast<int>(document.services.size()) - 1);
        auto& service = document.services[static_cast<std::size_t>(selected_service)];
        if (service.trains.empty()) selected_train = selected_stop = -1;
        else {
            selected_train = std::clamp(selected_train, 0, static_cast<int>(service.trains.size()) - 1);
            auto& schedule = service.trains[static_cast<std::size_t>(selected_train)].schedule;
            if (schedule.empty()) selected_stop = -1;
            else selected_stop = std::clamp(selected_stop, 0, static_cast<int>(schedule.size()) - 1);
        }
    }

    [[nodiscard]] std::uint32_t next_service_id() const {
        std::uint32_t id = 0;
        for (const auto& service : document.services) id = std::max(id, service.id);
        return id + 1;
    }

    [[nodiscard]] std::uint32_t next_train_id(const formats::ActivityService& service) const {
        std::uint32_t id = 0;
        for (const auto& train : service.trains) id = std::max(id, train.id);
        return id + 1;
    }

    void add_service(const formats::ActivityServiceType type) {
        formats::ActivityService service;
        service.id = next_service_id();
        service.type = type;
        service.type_name = service_short(type);
        service.name = std::string("Служба ") + std::to_string(service.id);
        service.starts = type == formats::ActivityServiceType::player ? "SINGLE" : "NONE";
        if (!paths.empty()) service.path = paths.front().file;
        formats::ActivityTrain train;
        train.id = 1;
        if (!consists.empty()) train.consist = consists.front();
        if (type == formats::ActivityServiceType::player) {
            train.start_time = document.start_time;
            train.state = 1;
        }
        train.max_speed = 25.0f;
        train.service_type = type == formats::ActivityServiceType::traffic ? "FREIGHT" : "PASSENGER";
        service.trains.push_back(train);
        document.services.push_back(service);
        selected_service = static_cast<int>(document.services.size()) - 1;
        selected_train = 0;
        selected_stop = -1;
        touch();
    }

    void add_train() {
        auto* service = selected_service_ptr();
        if (!service) return;
        formats::ActivityTrain train;
        train.id = next_train_id(*service);
        if (!consists.empty()) train.consist = consists.front();
        train.max_speed = 25.0f;
        train.service_type = service->type == formats::ActivityServiceType::traffic ? "FREIGHT" : "PASSENGER";
        if (service->type == formats::ActivityServiceType::player) {
            train.start_time = document.start_time;
            train.state = 1;
        }
        service->trains.push_back(train);
        selected_train = static_cast<int>(service->trains.size()) - 1;
        selected_stop = -1;
        touch();
    }

    void add_stop() {
        auto* train = selected_train_ptr();
        if (!train) return;
        formats::ActivityStop stop;
        if (!stations.empty()) stop.station = stations.front();
        stop.arrival = document.start_time;
        stop.departure = document.start_time;
        train->schedule.push_back(stop);
        selected_stop = static_cast<int>(train->schedule.size()) - 1;
        touch();
    }

    void open_timetable() {
        auto* train = selected_train_ptr();
        if (!train) {
            status = "Сначала выберите поезд.";
            status_error = true;
            return;
        }
        timetable_open = true;
        timetable_active = false;
        timetable_error.clear();
        timetable_stations.clear();
        for (const auto& stop : train->schedule) {
            if (!trim(stop.station).empty()) timetable_stations.push_back(stop.station);
        }
        timetable_pick = 0;
        const int start = train->start_time.value_or(document.start_time);
        timetable_hour = std::clamp(start / 3600, 0, 23);
        timetable_minute = std::clamp((start / 60) % 60, 0, 59);
        timetable_dwell_min = std::clamp(schedule_dwell / 60, 0, 60);
        timetable_speed_kmh = std::clamp(train->max_speed.value_or(25.0f) * 3.6f, 1.0f, 120.0f);
        timetable_events = true;
    }

    void apply_timetable() {
        timetable_error.clear();
        auto* service = selected_service_ptr();
        auto* train = selected_train_ptr();
        if (!service || !train) {
            timetable_error = "Сначала выберите службу и поезд.";
            return;
        }
        if (timetable_stations.size() < 2) {
            timetable_error = "Нужны минимум две станции.";
            return;
        }
        if (!network || !vfs || route_index < 0) {
            timetable_error = "Путевая сеть или папка игры не загружены.";
            return;
        }
        std::vector<simulation::TrackLocation> locations;
        for (const auto& name : timetable_stations) {
            std::optional<simulation::TrackLocation> found;
            for (const auto& item : network->database().items) {
                if (item.kind != formats::TrackItemKind::platform || !item.has_position) continue;
                if (core::fold_case(item.station) != core::fold_case(name)) continue;
                simulation::TrackPoint point;
                point.tile_x = item.tile_x;
                point.tile_z = item.tile_z;
                point.x = item.x;
                point.y = item.y;
                point.z = item.z;
                const auto located = network->locate(point, 30.0);
                if (located) {
                    found = simulation::TrackLocation{located->node, located->offset, true};
                    break;
                }
            }
            if (!found) {
                timetable_error = "Станция «" + name + "»: платформа не найдена у путей.";
                return;
            }
            locations.push_back(*found);
        }
        simulation::PathPlan plan;
        plan.name = timetable_stations.front() + " — " + timetable_stations.back();
        plan.start = locations.front();
        plan.start.forward = true;
        for (std::size_t i = 1; i < locations.size(); ++i) {
            simulation::PlanPoint point;
            point.kind = i + 1 == locations.size() ? simulation::PlanPointKind::end : simulation::PlanPointKind::via;
            point.node = locations[i].node;
            point.offset = locations[i].offset;
            plan.points.push_back(point);
        }
        auto route = simulation::build_route(*network, plan);
        if (!route.ok()) {
            plan.start.forward = false;
            route = simulation::build_route(*network, plan);
        }
        if (!route.ok()) {
            timetable_error = "Путь между станциями не строится: проверьте связность путей.";
            return;
        }
        auto path = simulation::path_from_route(*network, plan, route);
        std::string stem = sanitise_stem("schedule " + plan.name);
        const auto taken = [&](const std::string& name) {
            return std::any_of(paths.begin(), paths.end(), [&](const formats::TrainPath& candidate) {
                return core::fold_case(candidate.file) == core::fold_case(name);
            });
        };
        std::string unique = stem;
        for (int suffix = 2; taken(unique); ++suffix) unique = stem + "_" + std::to_string(suffix);
        stem = unique;
        path.file = stem;
        path.id = stem;
        path.name = "Расписание: " + plan.name;
        std::string error;
        const auto directory = root / "ROUTES" /
                               std::filesystem::u8path(routes[static_cast<std::size_t>(route_index)]) / "PATHS";
        if (!write_utf16(directory / std::filesystem::u8path(stem + ".pat"), formats::write_train_path(path), error)) {
            timetable_error = error;
            return;
        }
        if (const auto route_path =
                core::VirtualPath::parse("ROUTES/" + routes[static_cast<std::size_t>(route_index)]))
            paths = formats::load_train_paths(*vfs, *route_path);
        service->path = stem;
        if (const auto start = network->point(locations.front().node, locations.front().offset)) {
            train->start = to_activity(*start);
            const double step = locations.front().forward ? 20.0 : -20.0;
            if (const auto ahead = network->point(locations.front().node, locations.front().offset + step))
                train->heading = to_activity(*ahead);
        }
        train->start_time = timetable_hour * 3600 + timetable_minute * 60;
        train->max_speed = std::clamp(timetable_speed_kmh, 1.0f, 120.0f) / 3.6f;
        train->schedule.clear();
        for (const auto& name : timetable_stations) {
            formats::ActivityStop stop;
            stop.station = name;
            train->schedule.push_back(stop);
        }
        schedule_dwell = std::clamp(timetable_dwell_min, 0, 60) * 60;
        selected_stop = 0;
        calculate_schedule();
        if (timetable_events) generate_schedule_events(*service);
        touch();
        status = "Мастер построил путь «" + stem + "» и рассчитал расписание: " +
                 std::to_string(train->schedule.size()) + " остановок.";
        status_error = false;
        timetable_open = false;
        timetable_active = false;
        ImGui::CloseCurrentPopup();
    }

    // --- map actions -------------------------------------------------------

    void place_selected(const simulation::TrackLocation& location) {
        auto* train = selected_train_ptr();
        if (!train || !network) {
            status = "Сначала выберите поезд в списке служб.";
            status_error = true;
            return;
        }
        const auto start = network->point(location.node, location.offset);
        if (!start) return;
        const double step = location.forward ? 20.0 : -20.0;
        std::optional<simulation::TrackPoint> ahead = network->point(location.node, location.offset + step);
        if (!ahead) ahead = network->point(location.node, location.offset - step);
        if (!ahead) ahead = network->point(location.node, location.offset + step * 0.25);
        if (!ahead) {
            status = "Не удалось определить направление пути в этой точке.";
            status_error = true;
            return;
        }
        train->start = to_activity(*start);
        train->heading = to_activity(*ahead);
        touch();
        status = "Поезд " + std::to_string(train->id) + " поставлен на путь. Развернуть можно кнопкой в свойствах.";
        status_error = false;
    }

    void flip_selected() {
        auto* train = selected_train_ptr();
        if (!train || !train->start || !train->heading) return;
        train->heading = mirrored(*train->start, *train->heading);
        touch();
    }

    void clear_selected() {
        auto* train = selected_train_ptr();
        if (!train) return;
        train->start.reset();
        train->heading.reset();
        touch();
    }

    // --- validation --------------------------------------------------------

    void validate() {
        problems.clear();
        if (route_index < 0) problems.emplace_back("Не выбран маршрут.");
        if (!has_document) {
            problems.emplace_back("Сценарий не открыт.");
            return;
        }
        if (trim(document.name).empty()) problems.emplace_back("У сценария нет названия.");
        if (document.services.empty()) problems.emplace_back("В сценарии нет ни одной службы.");
        bool player_service = false;
        std::set<std::uint32_t> service_ids;
        for (std::size_t s = 0; s < document.services.size(); ++s) {
            const auto& service = document.services[s];
            const std::string prefix = "Служба " + std::to_string(service.id) + ": ";
            if (service.id == 0) problems.emplace_back(prefix + "ID не может быть 0.");
            if (!service_ids.insert(service.id).second) problems.emplace_back(prefix + "повторяющийся ID службы.");
            if (trim(service.name).empty()) problems.emplace_back(prefix + "нет названия.");
            if (service.type == formats::ActivityServiceType::player) player_service = true;
            if (service.type == formats::ActivityServiceType::traffic && trim(service.path).empty())
                problems.emplace_back(prefix + "трафику нужен путь (.pat).");
            if (service.trains.empty()) {
                problems.emplace_back(prefix + "нет поездов.");
                continue;
            }
            std::set<std::uint32_t> train_ids;
            for (const auto& train : service.trains) {
                const std::string who = "поезд " + std::to_string(train.id) + ": ";
                if (train.id == 0) problems.emplace_back(prefix + who + "ID не может быть 0.");
                if (!train_ids.insert(train.id).second) problems.emplace_back(prefix + who + "повторяющийся ID.");
                if (trim(train.consist).empty()) problems.emplace_back(prefix + who + "не выбран состав.");
                else if (!consists.empty()) {
                    const bool known = std::any_of(consists.begin(), consists.end(), [&](const std::string& name) {
                        return core::fold_case(name) == core::fold_case(train.consist);
                    });
                    if (!known) problems.emplace_back(prefix + who + "состав «" + train.consist + "» не найден в TRAINS.");
                }
                if (service.type != formats::ActivityServiceType::traffic && (!train.start || !train.heading))
                    problems.emplace_back(prefix + who + "не расставлен на карте.");
                if (train.start_time && train.remove_time && *train.start_time >= *train.remove_time)
                    problems.emplace_back(prefix + who + "время снятия не позже времени появления.");
                for (const auto& stop : train.schedule)
                    if (stop.departure < stop.arrival) problems.emplace_back(prefix + who + "остановка «" + stop.station + "»: уход раньше прихода.");
            }
        }
        struct ScopedEvent {
            const formats::ActivityEvent* event = nullptr;
            bool global = false;
            const formats::ActivityService* service = nullptr;
        };
        std::vector<ScopedEvent> scoped_events;
        std::set<std::uint32_t> global_event_ids;
        std::map<std::uint32_t, std::set<std::uint32_t>> service_event_ids;
        for (const auto& event : document.global_events) {
            scoped_events.push_back({&event, true, nullptr});
            const std::string prefix = "Событие " + std::to_string(event.id) + ": ";
            if (event.id == 0) problems.emplace_back(prefix + "ID не может быть 0.");
            if (!global_event_ids.insert(event.id).second) problems.emplace_back(prefix + "повторяющийся ID события.");
            if (event.conditions.empty()) problems.emplace_back(prefix + "нет условия.");
            if (event.outcomes.empty()) problems.emplace_back(prefix + "нет результата.");
            if (!nodes_named(event.conditions) || !nodes_named(event.outcomes)) problems.emplace_back(prefix + "блок без имени.");
        }
        for (const auto& service : document.services) {
            std::set<std::uint32_t> event_ids;
            for (const auto& event : service.events) {
                scoped_events.push_back({&event, false, &service});
                service_event_ids[service.id].insert(event.id);
                const std::string prefix =
                    "Служба " + std::to_string(service.id) + ", событие " + std::to_string(event.id) + ": ";
                if (!event_ids.insert(event.id).second) problems.emplace_back(prefix + "повторяющийся ID события.");
                if (event.conditions.empty()) problems.emplace_back(prefix + "нет условия.");
                if (event.outcomes.empty()) problems.emplace_back(prefix + "нет результата.");
                if (!nodes_named(event.conditions) || !nodes_named(event.outcomes))
                    problems.emplace_back(prefix + "блок без имени.");
            }
        }
        for (const auto& scope : scoped_events) {
            const std::string prefix =
                scope.global ? "Событие " + std::to_string(scope.event->id) + ": "
                             : "Служба " + std::to_string(scope.service ? scope.service->id : 0) + ", событие " +
                                   std::to_string(scope.event->id) + ": ";
            std::vector<const formats::ActivityNode*> train_refs;
            collect_named(scope.event->conditions, "TrainID", train_refs);
            collect_named(scope.event->conditions, "ConjTrainID", train_refs);
            collect_named(scope.event->outcomes, "TrainID", train_refs);
            for (const auto* ref : train_refs) {
                int service = 0;
                int train = 0;
                if (!int_value(*ref, 0, service) || !int_value(*ref, 1, train)) {
                    problems.emplace_back(prefix + "TrainID: нужны ServiceID и TrainID.");
                    continue;
                }
                if (service <= 0) continue;
                const auto* entry = document.service(static_cast<std::uint32_t>(service));
                if (!entry) {
                    problems.emplace_back(prefix + "TrainID ссылается на службу " + std::to_string(service) +
                                          ", которой нет.");
                } else if (train > 0 && !entry->train(static_cast<std::uint32_t>(train))) {
                    problems.emplace_back(prefix + "TrainID ссылается на поезд " + std::to_string(train) +
                                          ", которого нет в службе " + std::to_string(service) + ".");
                }
            }
            std::vector<const formats::ActivityNode*> wagon_lists;
            collect_named(scope.event->conditions, "WagonList", wagon_lists);
            for (const auto* list : wagon_lists) {
                for (const auto& wagon : list->children) {
                    const std::string id = wagon.values.empty() ? std::string() : wagon.values.front();
                    if (id.size() != 14)
                        problems.emplace_back(prefix + "WagonList: ID вагона «" + id + "» должен быть 14 символов.");
                }
            }
            const std::array<const char*, 6> continuations{"EnableEvent",     "DisableEvent", "ActivateEvent",
                                                           "SetActivationLevel", "IncreaseActivationLevel",
                                                           "SetEventCompletion"};
            for (const char* name : continuations) {
                std::vector<const formats::ActivityNode*> nodes;
                collect_named(scope.event->outcomes, name, nodes);
                for (const auto* node : nodes) {
                    int service = 0;
                    int target = 0;
                    if (!int_value(*node, 0, service) || !int_value(*node, 1, target)) {
                        problems.emplace_back(prefix + name + ": нужны ServiceID и EventID.");
                        continue;
                    }
                    if (target == static_cast<int>(scope.event->id))
                        problems.emplace_back(prefix + name + ": событие ссылается на себя.");
                    const std::set<std::uint32_t>* ids = nullptr;
                    if (service == -1) {
                        ids = &global_event_ids;
                    } else if (service == -2) {
                        ids = scope.global ? &global_event_ids : &service_event_ids[scope.service->id];
                    } else if (service > 0) {
                        const auto found = service_event_ids.find(static_cast<std::uint32_t>(service));
                        if (found != service_event_ids.end()) ids = &found->second;
                    }
                    if (!ids) {
                        problems.emplace_back(prefix + name + ": служба " + std::to_string(service) + " не найдена.");
                    } else if (!ids->count(static_cast<std::uint32_t>(target))) {
                        problems.emplace_back(prefix + name + ": событие " + std::to_string(target) + " не найдено.");
                    }
                }
            }
        }
        std::set<std::int32_t> menu_ids;
        for (const auto& menu : document.menus) {
            const std::string prefix = "Меню " + std::to_string(menu.id) + ": ";
            if (menu.id <= 0) problems.emplace_back(prefix + "ID должен быть положительным.");
            else if (!menu_ids.insert(menu.id).second) problems.emplace_back(prefix + "повторяющийся ID.");
            if (trim(menu.name).empty()) problems.emplace_back(prefix + "нет названия.");
            std::set<std::int32_t> item_ids;
            for (const auto& item : menu.items) {
                const std::string who = "пункт " + std::to_string(item.id) + ": ";
                if (item.id <= 0) problems.emplace_back(prefix + who + "ID должен быть положительным.");
                else if (!item_ids.insert(item.id).second) problems.emplace_back(prefix + who + "повторяющийся ID.");
                if (trim(item.label).empty()) problems.emplace_back(prefix + who + "нет текста.");
            }
        }

        std::vector<const formats::ActivityNode*> menu_selects;
        std::vector<const formats::ActivityNode*> signal_overrides;
        std::vector<const formats::ActivityNode*> show_menus;
        const auto scan_event = [&](const formats::ActivityEvent& event) {
            collect_named(event.conditions, "OnMenuSelect", menu_selects);
            collect_named(event.outcomes, "SignalOverride", signal_overrides);
            collect_named(event.outcomes, "ShowActivityMenu", show_menus);
        };
        for (const auto& event : document.global_events) scan_event(event);
        for (const auto& service : document.services)
            for (const auto& event : service.events) scan_event(event);

        const auto has_menu = [&](const int id) {
            return std::any_of(document.menus.begin(), document.menus.end(),
                               [&](const formats::ActivityMenu& menu) { return menu.id == id; });
        };
        for (const auto* node : menu_selects) {
            int menu_id = 0;
            int item_id = 0;
            if (!int_value(*node, 0, menu_id) || !int_value(*node, 1, item_id)) {
                problems.emplace_back("OnMenuSelect: нужны MenuID и MenuItemID.");
                continue;
            }
            const auto menu = std::find_if(document.menus.begin(), document.menus.end(),
                                           [&](const formats::ActivityMenu& entry) { return entry.id == menu_id; });
            if (menu == document.menus.end()) {
                problems.emplace_back("OnMenuSelect ссылается на меню " + std::to_string(menu_id) + ", которого нет.");
                continue;
            }
            const bool item_known = std::any_of(menu->items.begin(), menu->items.end(),
                                                [&](const formats::ActivityMenuItem& item) { return item.id == item_id; });
            if (!item_known)
                problems.emplace_back("OnMenuSelect: в меню " + std::to_string(menu_id) + " нет пункта " +
                                      std::to_string(item_id) + ".");
        }
        for (const auto* node : signal_overrides) {
            const formats::ActivityNode* position = nullptr;
            for (const auto& child : node->children)
                if (core::fold_case(child.name) == "position") position = &child;
            if (!position || position->values.size() < 5)
                problems.emplace_back("SignalOverride: нет точки Position с пятью координатами.");
        }
        for (const auto* node : show_menus) {
            int menu_id = 0;
            if (!int_value(*node, 0, menu_id) || !has_menu(menu_id))
                problems.emplace_back("ShowActivityMenu ссылается на меню, которого нет.");
        }
        validate_conflicts();
        if (!player_service) problems.emplace_back("Нет игровой (PLAYER) службы.");
        if (document.player_train) {
            const auto* service = document.service(document.player_train->service);
            if (!service) problems.emplace_back("Игрок должен ехать в службе, которой нет.");
            else if (!service->train(document.player_train->train)) problems.emplace_back("Игрок должен ехать в поезде, которого нет.");
        }
        if (!document.route_id.empty() && route_index >= 0 &&
            core::fold_case(document.route_id) != core::fold_case(routes[static_cast<std::size_t>(route_index)]))
            problems.emplace_back("RouteID сценария не совпадает с выбранным маршрутом.");
    }

    // Two trains on one path with overlapping times: a possible jam, or an
    // oncoming movement when their directions differ. A heuristic, but it
    // points at the pairs worth checking in the schedule.
    void validate_conflicts() {
        conflicts.clear();
        struct Window {
            int service = -1;
            int train = -1;
            std::string path;
            int start = 0;
            int end = 0;
            bool forward = true;
            std::string name;
        };
        const auto world_distance = [](const auto& a, const auto& b) {
            const double dx = (static_cast<double>(a.tile_x) - static_cast<double>(b.tile_x)) * 2048.0 + (a.x - b.x);
            const double dz = (static_cast<double>(a.tile_z) - static_cast<double>(b.tile_z)) * 2048.0 + (a.z - b.z);
            return std::sqrt(dx * dx + dz * dz);
        };
        std::vector<Window> windows;
        for (std::size_t s = 0; s < document.services.size(); ++s) {
            const auto& service = document.services[s];
            if (service.path.empty()) continue;
            const formats::TrainPath* path = nullptr;
            for (const auto& candidate : paths) {
                if (core::fold_case(candidate.file) == core::fold_case(service.path)) {
                    path = &candidate;
                    break;
                }
            }
            for (std::size_t t = 0; t < service.trains.size(); ++t) {
                const auto& train = service.trains[t];
                int start = train.start_time.value_or(document.start_time);
                int end = train.remove_time.value_or(0);
                if (end <= start) {
                    end = start + 3600;
                    for (const auto& stop : train.schedule) end = std::max(end, stop.departure);
                }
                bool forward = true;
                if (path && train.start && !path->points.empty()) {
                    const auto& front = path->points.front().position;
                    const auto& back = path->points.back().position;
                    forward = world_distance(*train.start, front) <= world_distance(*train.start, back);
                }
                windows.push_back({static_cast<int>(s), static_cast<int>(t), service.path, start, end, forward,
                                   "служба " + std::to_string(service.id) + ", поезд " + std::to_string(train.id)});
            }
        }
        for (std::size_t i = 0; i < windows.size(); ++i) {
            for (std::size_t j = i + 1; j < windows.size(); ++j) {
                const auto& a = windows[i];
                const auto& b = windows[j];
                if (core::fold_case(a.path) != core::fold_case(b.path)) continue;
                if (a.end <= b.start || b.end <= a.start) continue;
                ScheduleConflict conflict;
                conflict.service = a.service;
                conflict.train = a.train;
                conflict.text = (a.forward != b.forward ? "Возможное встречное движение: " : "Возможная пробка: ") +
                                a.name + " и " + b.name + ".";
                conflicts.push_back(std::move(conflict));
            }
        }

        struct StopWindow {
            int service = -1;
            int train = -1;
            int stop = -1;
            std::string station;
            int arrival = 0;
            int departure = 0;
            std::string name;
        };
        std::vector<StopWindow> stops;
        for (std::size_t s = 0; s < document.services.size(); ++s) {
            const auto& service = document.services[s];
            for (std::size_t t = 0; t < service.trains.size(); ++t) {
                const auto& train = service.trains[t];
                for (std::size_t k = 0; k < train.schedule.size(); ++k) {
                    const auto& stop = train.schedule[k];
                    if (trim(stop.station).empty()) continue;
                    if (stop.arrival <= 0 && stop.departure <= 0) continue;
                    stops.push_back({static_cast<int>(s), static_cast<int>(t), static_cast<int>(k), stop.station,
                                     stop.arrival, stop.departure,
                                     "служба " + std::to_string(service.id) + ", поезд " + std::to_string(train.id)});
                }
            }
        }
        for (std::size_t i = 0; i < stops.size(); ++i) {
            for (std::size_t j = i + 1; j < stops.size(); ++j) {
                const auto& a = stops[i];
                const auto& b = stops[j];
                if (a.service == b.service && a.train == b.train) continue;
                if (core::fold_case(a.station) != core::fold_case(b.station)) continue;
                if (a.departure <= b.arrival || b.departure <= a.arrival) continue;
                const bool delay_a = a.arrival >= b.arrival;
                ScheduleConflict conflict;
                conflict.service = delay_a ? a.service : b.service;
                conflict.train = delay_a ? a.train : b.train;
                conflict.stop = delay_a ? a.stop : b.stop;
                conflict.station = a.station;
                conflict.text = "Возможная занятость платформы «" + a.station + "»: " + a.name + " и " + b.name + ".";
                conflicts.push_back(std::move(conflict));
            }
        }
    }

    void delay_conflict(const ScheduleConflict& conflict) {
        if (conflict.service < 0 || conflict.service >= static_cast<int>(document.services.size())) return;
        auto& service = document.services[static_cast<std::size_t>(conflict.service)];
        if (conflict.train < 0 || conflict.train >= static_cast<int>(service.trains.size())) return;
        auto& train = service.trains[static_cast<std::size_t>(conflict.train)];
        if (conflict.stop < 0 || conflict.stop >= static_cast<int>(train.schedule.size())) return;
        constexpr int delay = 300;
        for (std::size_t i = static_cast<std::size_t>(conflict.stop); i < train.schedule.size(); ++i) {
            train.schedule[i].arrival += delay;
            train.schedule[i].departure += delay;
        }
        touch();
        status = "Поезд сдвинут на 5 минут: стоянка «" +
                 train.schedule[static_cast<std::size_t>(conflict.stop)].station + "».";
        status_error = false;
    }

    int problem_service(const std::string& text) {
        const auto find = [&](const char* key) -> int {
            const auto at = text.find(key);
            if (at == std::string::npos) return -1;
            std::size_t i = at + std::strlen(key);
            while (i < text.size() && text[i] == ' ') ++i;
            if (i >= text.size() || text[i] < '0' || text[i] > '9') return -1;
            int value = 0;
            while (i < text.size() && text[i] >= '0' && text[i] <= '9') {
                value = value * 10 + (text[i] - '0');
                ++i;
            }
            return value;
        };
        const int id = find("Служба ");
        return id >= 0 ? id : find("служба ");
    }

    void jump_to_problem(const std::string& text) {
        const auto find_id = [&](const char* key) -> std::optional<int> {
            const auto at = text.find(key);
            if (at == std::string::npos) return std::nullopt;
            std::size_t i = at + std::strlen(key);
            while (i < text.size() && text[i] == ' ') ++i;
            if (i >= text.size() || text[i] < '0' || text[i] > '9') return std::nullopt;
            int value = 0;
            while (i < text.size() && text[i] >= '0' && text[i] <= '9') {
                value = value * 10 + (text[i] - '0');
                ++i;
            }
            return value;
        };
        auto service_id = find_id("Служба ");
        if (!service_id) service_id = find_id("служба ");
        if (!service_id) return;
        for (std::size_t s = 0; s < document.services.size(); ++s) {
            if (document.services[s].id != static_cast<std::uint32_t>(*service_id)) continue;
            selected_service = static_cast<int>(s);
            selected_train = document.services[s].trains.empty() ? -1 : 0;
            selected_stop = -1;
            selected_service_event = -1;
            auto train_id = find_id("поезд ");
            if (!train_id) train_id = find_id("Поезд ");
            if (train_id) {
                for (std::size_t t = 0; t < document.services[s].trains.size(); ++t) {
                    if (document.services[s].trains[t].id == static_cast<std::uint32_t>(*train_id)) {
                        selected_train = static_cast<int>(t);
                        break;
                    }
                }
            }
            status = "Переход к проблеме.";
            status_error = false;
            return;
        }
    }

    bool problem_fixable(const std::string& text) {
        if (text.find("состав") != std::string::npos) return !consists.empty();
        if (text.find("путь") != std::string::npos) return !paths.empty();
        if (text.find("игровой службы") != std::string::npos) return true;
        if (text.find("RouteID") != std::string::npos) return route_index >= 0;
        if (text.find("player_train") != std::string::npos || text.find("Игрок") != std::string::npos) return true;
        return false;
    }

    bool fix_problem(const std::string& text) {
        jump_to_problem(text);
        bool changed = false;
        const auto find_player = [&]() -> formats::ActivityService* {
            for (auto& service : document.services)
                if (service.type == formats::ActivityServiceType::player) return &service;
            return nullptr;
        };
        if (text.find("состав") != std::string::npos) {
            if (auto* train = selected_train_ptr(); train && !consists.empty()) {
                train->consist = consists.front();
                changed = true;
            }
        }
        if (text.find("путь") != std::string::npos) {
            if (auto* service = selected_service_ptr(); service && !paths.empty()) {
                service->path = paths.front().file;
                changed = true;
            }
        }
        if (text.find("RouteID") != std::string::npos && route_index >= 0) {
            document.route_id = routes[static_cast<std::size_t>(route_index)];
            changed = true;
        }
        if (text.find("игровой службы") != std::string::npos) {
            auto* player = find_player();
            if (!player) {
                formats::ActivityService service;
                service.id = 1;
                for (const auto& other : document.services) service.id = std::max(service.id, other.id + 1);
                service.name = "Игровая служба";
                service.type = formats::ActivityServiceType::player;
                service.type_name = "PLAYER";
                service.starts = "SINGLE";
                if (!paths.empty()) service.path = paths.front().file;
                formats::ActivityTrain train;
                train.id = 1;
                if (!consists.empty()) train.consist = consists.front();
                train.start_time = document.start_time;
                train.max_speed = 25.0f;
                train.service_type = "PASSENGER";
                train.state = 1;
                service.trains.push_back(train);
                document.services.push_back(std::move(service));
                player = &document.services.back();
                selected_service = static_cast<int>(document.services.size()) - 1;
                selected_train = 0;
                changed = true;
            } else if (player->trains.empty()) {
                formats::ActivityTrain train;
                train.id = 1;
                if (!consists.empty()) train.consist = consists.front();
                train.start_time = document.start_time;
                train.max_speed = 25.0f;
                train.service_type = "PASSENGER";
                train.state = 1;
                player->trains.push_back(train);
                changed = true;
            }
            if (player && !player->trains.empty()) {
                document.player_train =
                    formats::Activity::PlayerTrain{player->id, player->trains.front().id, 0, "CABIN"};
                changed = true;
            }
        }
        if (text.find("player_train") != std::string::npos || text.find("Игрок") != std::string::npos) {
            if (auto* player = find_player(); player && !player->trains.empty()) {
                document.player_train =
                    formats::Activity::PlayerTrain{player->id, player->trains.front().id, 0, "CABIN"};
                changed = true;
            }
        }
        if (changed) {
            touch();
            status = "Проблема исправлена.";
            status_error = false;
        }
        return changed;
    }

    // --- drawing -----------------------------------------------------------

    void draw_header(const ImVec2 display) {
        ImGui::SetCursorScreenPos(ImVec2{24.0f, 24.0f});
        if (menu_button("<", ImVec2{36.0f, 36.0f})) request(Pending::back);

        auto* draw = ImGui::GetWindowDrawList();
        text_at(draw, ui::heading_font(), 29.0f, ImVec2{74.0f, 22.0f}, white, "Редактор сценариев");
        text_at(draw, ui::small_font(), 13.0f, ImVec2{76.0f, 57.0f}, dim,
                "Службы, поезда и расстановка на карте маршрута");
        if (has_document && dirty) {
            const auto size = text_size(ui::heading_font(), 29.0f, "Редактор сценариев");
            text_at(draw, ui::small_font(), 13.0f, ImVec2{76.0f + size.x + 18.0f, 58.0f}, accent, "● не сохранено");
        }

        float right = display.x - 24.0f;
        const auto place = [&](const char* label, const float width, const bool primary, const bool enabled) {
            right -= width;
            ImGui::SetCursorScreenPos(ImVec2{right, 24.0f});
            ImGui::BeginDisabled(!enabled);
            const bool pressed = menu_button(label, ImVec2{width, 32.0f}, primary);
            ImGui::EndDisabled();
            right -= 8.0f;
            return pressed;
        };
        if (place("Сохранить", 100.0f, true, has_document)) save_document();
        if (place("Новый", 86.0f, false, true)) request_new(0);
        if (place("Дублировать", 116.0f, false, has_document)) request(Pending::duplicate);
        if (place("Удалить", 88.0f, false, has_document && exists)) open_delete = true;
        if (place("Проверить", 96.0f, false, has_document)) start_playtest();
        if (place("Мастер", 84.0f, false, true)) request(Pending::wizard);
    }

    void draw_left(const ImVec2 display, const float top, const float height) {
        if (!panel_begin("##scenario_left", ImVec2{320.0f, height})) {
            panel_end();
            return;
        }
        ImGui::TextColored(text_grey, "Маршрут");
        int route = route_index;
        ImGui::SetNextItemWidth(-1.0f);
        if (list_combo("##route", route, routes, "нет маршрутов") && route != route_index) {
            pending_recent_scenario.clear();
            request(Pending::route, route);
        }
        std::vector<std::string> recent_labels;
        recent_labels.reserve(recent.size());
        for (const auto& entry : recent) recent_labels.push_back(entry.first + " / " + entry.second);
        int recent_choice = -1;
        ImGui::SetNextItemWidth(-1.0f);
        if (list_combo("##recent_scenarios", recent_choice, recent_labels, "Недавние сценарии") &&
            recent_choice >= 0) {
            const auto& entry = recent[static_cast<std::size_t>(recent_choice)];
            const auto found = std::find(routes.begin(), routes.end(), entry.first);
            if (found == routes.end()) {
                status = "Маршрут недавнего сценария не найден.";
                status_error = true;
            } else {
                pending_recent_scenario = entry.second;
                request(Pending::route, static_cast<int>(std::distance(routes.begin(), found)));
            }
        }

        ImGui::Dummy(ImVec2{0.0f, 8.0f});
        ImGui::TextColored(text_grey, "Сценарии  (%d)", static_cast<int>(rows.size()));
        ImGui::Separator();
        ImGui::SetNextItemWidth(-1.0f);
        text_input("##scenario_search", scenario_search, 64);
        const float list_height = std::max(80.0f, height - 170.0f);
        ImGui::BeginChild("##scenario_list", ImVec2{0.0f, list_height}, ImGuiChildFlags_None, ImGuiWindowFlags_None);
        if (has_document && !exists) {
            ImGui::TextColored(text_good, "● %s", document.name.c_str());
            ImGui::TextColored(text_dim, "не сохранён");
            ImGui::Separator();
        }
        if (rows.empty() && !has_document) ImGui::TextColored(text_dim, "В RTS_ACT нет сценариев.");
        const std::string query = ui::search_form(scenario_search);
        for (std::size_t i = 0; i < rows.size(); ++i) {
            if (!query.empty() && ui::search_form(rows[i].name).find(query) == std::string::npos &&
                ui::search_form(rows[i].file).find(query) == std::string::npos)
                continue;
            ImGui::PushID(static_cast<int>(i));
            const bool selected = static_cast<int>(i) == scenario_index;
            if (ImGui::Selectable(rows[i].name.empty() ? rows[i].file.c_str() : rows[i].name.c_str(), selected,
                                  ImGuiSelectableFlags_None, ImVec2{0.0f, 36.0f}))
                request(Pending::scenario, static_cast<int>(i));
            if (ImGui::IsItemHovered()) {
                ImGui::BeginTooltip();
                ImGui::TextUnformatted(rows[i].file.c_str());
                ImGui::EndTooltip();
            }
            ImGui::PopID();
        }
        ImGui::EndChild();
        ImGui::Dummy(ImVec2{0.0f, 6.0f});
        if (menu_button("Новый сценарий", ImVec2{-1.0f, 34.0f})) ImGui::OpenPopup("##new_scenario_template");
        if (ImGui::BeginPopup("##new_scenario_template")) {
            ImGui::TextColored(text_dim, "Шаблон сценария");
            if (ImGui::Selectable("Мастер создания…")) {
                request(Pending::wizard);
                ImGui::CloseCurrentPopup();
            }
            if (ImGui::Selectable("Импорт .act…")) {
                request(Pending::import);
                ImGui::CloseCurrentPopup();
            }
            ImGui::Separator();
            if (ImGui::Selectable("Обычный сценарий")) {
                request_new(0);
                ImGui::CloseCurrentPopup();
            }
            if (ImGui::Selectable("Пассажирский")) {
                request_new(1);
                ImGui::CloseCurrentPopup();
            }
            if (ImGui::Selectable("Грузовой")) {
                request_new(2);
                ImGui::CloseCurrentPopup();
            }
            if (ImGui::Selectable("Манёвры")) {
                request_new(3);
                ImGui::CloseCurrentPopup();
            }
            if (ImGui::Selectable("Перегон")) {
                request_new(4);
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }

        if (network_loading) ImGui::TextColored(text_dim, "Загрузка путевой сети…");
        else if (!network_error.empty()) ImGui::TextColored(text_danger, "Карта: %s", network_error.c_str());
        else if (map) ImGui::TextColored(text_dim, "Станций на карте: %d", static_cast<int>(stations.size()));
        panel_end();
        (void)display;
        (void)top;
    }

    void draw_scenario_fields() {
        section("Сценарий");
        ImGui::TextColored(text_dim, "Название");
        ImGui::SetNextItemWidth(-1.0f);
        if (text_input("##name", document.name, 160)) touch();
        ImGui::TextColored(text_dim, "Описание");
        ImGui::SetNextItemWidth(-1.0f);
        if (text_area("##description", document.description, 1024)) touch();

        if (ImGui::BeginTable("##scenario_grid", 2, ImGuiTableFlags_SizingStretchSame)) {
            ImGui::TableNextColumn();
            ImGui::TextColored(text_dim, "Начало");
            ImGui::SetNextItemWidth(-1.0f);
            if (text_input("##starts", document.starts_in, 64)) touch();
            ImGui::TableNextColumn();
            ImGui::TextColored(text_dim, "Конец");
            ImGui::SetNextItemWidth(-1.0f);
            if (text_input("##ends", document.ends_in, 64)) touch();

            ImGui::TableNextColumn();
            ImGui::TextColored(text_dim, "Время начала");
            if (time_edit("##start_time", document.start_time)) touch();
            ImGui::TableNextColumn();
            ImGui::TextColored(text_dim, "Длительность");
            int duration_minutes = std::max(0, document.duration / 60);
            ImGui::SetNextItemWidth(110.0f);
            if (ImGui::DragInt("##duration", &duration_minutes, 1.0f, 0, 24 * 60, "%d мин")) {
                document.duration = duration_minutes * 60;
                touch();
            }

            ImGui::TableNextColumn();
            ImGui::TextColored(text_dim, "Сезон");
            int season = std::clamp(document.season, 0, 3);
            ImGui::SetNextItemWidth(-1.0f);
            if (ImGui::Combo("##season", &season, "Весна\0Лето\0Осень\0Зима\0")) {
                document.season = season;
                touch();
            }
            ImGui::TableNextColumn();
            ImGui::TextColored(text_dim, "Погода");
            int weather = std::clamp(document.weather, 0, 2);
            ImGui::SetNextItemWidth(-1.0f);
            if (ImGui::Combo("##weather", &weather, "Ясно\0Снег\0Дождь\0")) {
                document.weather = weather;
                touch();
            }
            ImGui::EndTable();
        }
        ImGui::TextColored(text_dim, "Тип (ActivityType)");
        ImGui::SetNextItemWidth(-1.0f);
        if (text_input("##type", document.type, 96)) touch();
        section("Ограничения скорости (TrafficLimitsTable)");
        if (document.traffic_limits) {
            auto& limits = *document.traffic_limits;
            const float list_height =
                std::min(110.0f, std::max(44.0f, static_cast<float>(limits.size()) * 26.0f + 4.0f));
            ImGui::BeginChild("##traffic_limits", ImVec2{0.0f, list_height}, ImGuiChildFlags_Borders,
                              ImGuiWindowFlags_None);
            for (std::size_t i = 0; i < limits.size(); ++i) {
                ImGui::PushID(static_cast<int>(i));
                char row[128];
                std::snprintf(row, sizeof(row), "R %.0f м   V %.0f км/ч", limits[i].radius, limits[i].speed * 3.6f);
                if (ImGui::Selectable(row, static_cast<int>(i) == selected_limit, ImGuiSelectableFlags_None,
                                      ImVec2{0.0f, 24.0f}))
                    selected_limit = static_cast<int>(i);
                ImGui::PopID();
            }
            if (limits.empty()) ImGui::TextColored(text_dim, "Ограничений нет.");
            ImGui::EndChild();
        } else {
            ImGui::TextColored(text_dim, "Ограничения не заданы — RTS берёт значения по умолчанию.");
        }
        if (menu_button("+ Ограничение", {140.0f, 28.0f})) {
            if (!document.traffic_limits) document.traffic_limits.emplace();
            document.traffic_limits->push_back(formats::ActivityTrafficLimit{1000.0f, 20.0f});
            selected_limit = static_cast<int>(document.traffic_limits->size()) - 1;
            touch();
        }
        ImGui::SameLine();
        ImGui::BeginDisabled(!document.traffic_limits || selected_limit < 0);
        if (menu_button("Удалить##traffic_limits", {86.0f, 28.0f})) {
            auto& limits = *document.traffic_limits;
            limits.erase(limits.begin() + selected_limit);
            selected_limit = limits.empty() ? -1 : std::min(selected_limit, static_cast<int>(limits.size()) - 1);
            touch();
        }
        ImGui::EndDisabled();
        if (document.traffic_limits && selected_limit >= 0 &&
            selected_limit < static_cast<int>(document.traffic_limits->size())) {
            auto& limit = (*document.traffic_limits)[static_cast<std::size_t>(selected_limit)];
            ImGui::SetNextItemWidth(200.0f);
            if (ImGui::DragFloat("##traffic_radius", &limit.radius, 10.0f, 1.0f, 100000.0f, "R %.0f м")) touch();
            ImGui::SameLine();
            float speed_kmh = limit.speed * 3.6f;
            ImGui::SetNextItemWidth(200.0f);
            if (ImGui::DragFloat("##traffic_speed", &speed_kmh, 0.5f, 1.0f, 300.0f, "V %.0f км/ч")) {
                limit.speed = speed_kmh / 3.6f;
                touch();
            }
        }

        section("Статические объекты (StaticObjects)");
        const float object_height =
            std::min(110.0f, std::max(44.0f, static_cast<float>(document.objects.size()) * 26.0f + 4.0f));
        ImGui::BeginChild("##static_objects", ImVec2{0.0f, object_height}, ImGuiChildFlags_Borders,
                          ImGuiWindowFlags_None);
        for (std::size_t i = 0; i < document.objects.size(); ++i) {
            const auto& object = document.objects[i];
            ImGui::PushID(static_cast<int>(i));
            char row[256];
            std::snprintf(row, sizeof(row), "%s  %s", object.type.empty() ? "(тип)" : object.type.c_str(),
                          object.file.empty() ? "(файл)" : object.file.c_str());
            if (ImGui::Selectable(row, static_cast<int>(i) == selected_object, ImGuiSelectableFlags_None,
                                  ImVec2{0.0f, 24.0f}))
                selected_object = static_cast<int>(i);
            ImGui::PopID();
        }
        if (document.objects.empty()) ImGui::TextColored(text_dim, "Объектов нет.");
        ImGui::EndChild();
        if (menu_button("+ Объект", {120.0f, 28.0f})) {
            formats::ActivityObject object;
            object.type = "SOUND";
            object.file = "cab_sounds.sms";
            document.objects.push_back(std::move(object));
            selected_object = static_cast<int>(document.objects.size()) - 1;
            touch();
        }
        ImGui::SameLine();
        ImGui::BeginDisabled(selected_object < 0);
        if (menu_button("Удалить##object", {86.0f, 28.0f})) {
            document.objects.erase(document.objects.begin() + selected_object);
            selected_object = document.objects.empty()
                                  ? -1
                                  : std::min(selected_object, static_cast<int>(document.objects.size()) - 1);
            touch();
        }
        ImGui::EndDisabled();
        if (selected_object >= 0 && selected_object < static_cast<int>(document.objects.size())) {
            auto& object = document.objects[static_cast<std::size_t>(selected_object)];
            ImGui::TextColored(text_dim, "Тип");
            ImGui::SetNextItemWidth(-1.0f);
            if (text_input("##object_type", object.type, 64)) touch();
            ImGui::TextColored(text_dim, "Файл (Shape)");
            ImGui::SetNextItemWidth(-1.0f);
            if (text_input("##object_file", object.file, 256)) touch();
            ImGui::TextColored(text_dim, "Расположение (Location)");
            int location = object.location;
            ImGui::SetNextItemWidth(120.0f);
            if (ImGui::DragInt("##object_location", &location, 0.1f, 1, 3)) {
                object.location = location;
                touch();
            }
            if (ImGui::Checkbox("Видимый##object_visible", &object.visible)) touch();
            ImGui::TextColored(text_dim, "SoundType");
            ImGui::SetNextItemWidth(-1.0f);
            if (text_input("##object_sound_type", object.sound_type, 64)) touch();
            ImGui::TextColored(text_dim, "SoundWagonID");
            ImGui::SetNextItemWidth(-1.0f);
            if (text_input("##object_wagon_id", object.wagon_id, 64)) touch();
        }

        section("Глобальные блок-посты (GlobalBlockPoints)");
        const float gbp_height =
            std::min(90.0f, std::max(40.0f, static_cast<float>(document.global_block_points.size()) * 22.0f + 4.0f));
        ImGui::BeginChild("##global_block_points", ImVec2{0.0f, gbp_height}, ImGuiChildFlags_Borders,
                          ImGuiWindowFlags_None);
        for (std::size_t i = 0; i < document.global_block_points.size(); ++i) {
            const auto& point = document.global_block_points[i];
            ImGui::PushID(static_cast<int>(i));
            char row[96];
            std::snprintf(row, sizeof(row), "#%d  passed %d", point.id, point.passed);
            if (ImGui::Selectable(row, static_cast<int>(i) == selected_global_block_point, ImGuiSelectableFlags_None,
                                  ImVec2{0.0f, 22.0f}))
                selected_global_block_point = static_cast<int>(i);
            ImGui::PopID();
        }
        if (document.global_block_points.empty()) ImGui::TextColored(text_dim, "Блок-постов нет.");
        ImGui::EndChild();
        if (menu_button("+ Блок-пост", {130.0f, 28.0f})) {
            formats::ActivityBlockPoint point;
            point.id = 0;
            for (const auto& other : document.global_block_points) point.id = std::max(point.id, other.id);
            ++point.id;
            point.enabled = true;
            document.global_block_points.push_back(std::move(point));
            selected_global_block_point = static_cast<int>(document.global_block_points.size()) - 1;
            touch();
        }
        ImGui::SameLine();
        ImGui::BeginDisabled(selected_global_block_point < 0);
        if (menu_button("Удалить##global_block", {86.0f, 28.0f})) {
            document.global_block_points.erase(document.global_block_points.begin() + selected_global_block_point);
            selected_global_block_point =
                document.global_block_points.empty()
                    ? -1
                    : std::min(selected_global_block_point,
                               static_cast<int>(document.global_block_points.size()) - 1);
            touch();
        }
        ImGui::EndDisabled();
        if (selected_global_block_point >= 0 &&
            selected_global_block_point < static_cast<int>(document.global_block_points.size())) {
            auto& point = document.global_block_points[static_cast<std::size_t>(selected_global_block_point)];
            int id = point.id;
            ImGui::SetNextItemWidth(100.0f);
            if (ImGui::DragInt("##gbp_id", &id, 0.1f, 0, 9999)) {
                point.id = id;
                touch();
            }
            ImGui::SameLine();
            if (ImGui::Checkbox("Включён##gbp_enabled", &point.enabled)) touch();
            int passed = point.passed;
            ImGui::SetNextItemWidth(100.0f);
            if (ImGui::DragInt("##gbp_passed", &passed, 0.1f, 0, 100)) {
                point.passed = passed;
                touch();
            }
            if (ImGui::Checkbox("Ручной выпуск##gbp_manual", &point.release_manual)) touch();
            ImGui::SameLine();
            if (ImGui::Checkbox("Без ошибок##gbp_suppress", &point.suppress_errors)) touch();
            ImGui::TextColored(text_dim, "Точка (Location)");
            if (!point.location) {
                if (menu_button("Задать точку", {130.0f, 26.0f})) {
                    point.location = formats::ActivityPoint{};
                    touch();
                }
                ImGui::SameLine();
                if (menu_button("Из поезда", {120.0f, 26.0f})) {
                    if (const auto* train = selected_train_ptr(); train && train->start) {
                        point.location = *train->start;
                        touch();
                    }
                }
            } else {
                int tile_x = point.location->tile_x;
                int tile_z = point.location->tile_z;
                float x = static_cast<float>(point.location->x);
                float y = static_cast<float>(point.location->y);
                float z = static_cast<float>(point.location->z);
                ImGui::SetNextItemWidth(90.0f);
                if (ImGui::DragInt("##gbp_tile_x", &tile_x, 0.1f)) {
                    point.location->tile_x = tile_x;
                    touch();
                }
                ImGui::SameLine();
                ImGui::SetNextItemWidth(90.0f);
                if (ImGui::DragInt("##gbp_tile_z", &tile_z, 0.1f)) {
                    point.location->tile_z = tile_z;
                    touch();
                }
                ImGui::SameLine();
                if (menu_button("Из поезда", {110.0f, 26.0f})) {
                    if (const auto* train = selected_train_ptr(); train && train->start) {
                        point.location = *train->start;
                        touch();
                    }
                }
                ImGui::SetNextItemWidth(110.0f);
                if (ImGui::DragFloat("##gbp_x", &x, 0.1f)) {
                    point.location->x = x;
                    touch();
                }
                ImGui::SameLine();
                ImGui::SetNextItemWidth(110.0f);
                if (ImGui::DragFloat("##gbp_y", &y, 0.1f)) {
                    point.location->y = y;
                    touch();
                }
                ImGui::SameLine();
                ImGui::SetNextItemWidth(110.0f);
                if (ImGui::DragFloat("##gbp_z", &z, 0.1f)) {
                    point.location->z = z;
                    touch();
                }
            }
        }
    }

    void draw_services() {
        section("Службы");
        const float list_height = std::min(132.0f, std::max(52.0f, static_cast<float>(document.services.size()) * 30.0f + 4.0f));
        ImGui::BeginChild("##service_list", ImVec2{0.0f, list_height}, ImGuiChildFlags_Borders, ImGuiWindowFlags_None);
        for (std::size_t i = 0; i < document.services.size(); ++i) {
            const auto& service = document.services[i];
            ImGui::PushID(static_cast<int>(i));
            char text[256];
            std::snprintf(text, sizeof(text), "%u  %s  [%s]", service.id, service.name.c_str(), service_short(service.type));
            if (ImGui::Selectable(text, static_cast<int>(i) == selected_service, ImGuiSelectableFlags_None, ImVec2{0.0f, 26.0f})) {
                selected_service = static_cast<int>(i);
                selected_train = service.trains.empty() ? -1 : 0;
                selected_stop = -1;
                selected_service_event = -1;
            }
            ImGui::PopID();
        }
        if (document.services.empty()) ImGui::TextColored(text_dim, "Служб пока нет.");
        ImGui::EndChild();

        if (menu_button("+ Игровая", ImVec2{110.0f, 30.0f})) add_service(formats::ActivityServiceType::player);
        ImGui::SameLine(0.0f, 6.0f);
        if (menu_button("+ Стоянка", ImVec2{110.0f, 30.0f})) add_service(formats::ActivityServiceType::standing);
        ImGui::SameLine(0.0f, 6.0f);
        if (menu_button("+ Трафик", ImVec2{104.0f, 30.0f})) add_service(formats::ActivityServiceType::traffic);
        ImGui::SameLine(0.0f, 6.0f);
        ImGui::BeginDisabled(selected_service < 0);
        if (menu_button("Удалить##service", ImVec2{92.0f, 30.0f})) {
            document.services.erase(document.services.begin() + selected_service);
            clamp_selection();
            touch();
        }
        ImGui::EndDisabled();
    }

    void draw_service_fields() {
        auto* service = selected_service_ptr();
        if (!service) return;
        section("Служба");
        if (ImGui::BeginTable("##service_grid", 2, ImGuiTableFlags_SizingStretchSame)) {
            ImGui::TableNextColumn();
            ImGui::TextColored(text_dim, "ID");
            int id = static_cast<int>(service->id);
            ImGui::SetNextItemWidth(-1.0f);
            if (ImGui::DragInt("##service_id", &id, 0.2f, 0, 9999)) {
                service->id = static_cast<std::uint32_t>(std::max(0, id));
                touch();
            }
            ImGui::TableNextColumn();
            ImGui::TextColored(text_dim, "Тип");
            int type = static_cast<int>(service->type);
            ImGui::SetNextItemWidth(-1.0f);
            if (ImGui::Combo("##service_type", &type, "Игровая\0Стоянка\0Трафик\0Другая\0")) {
                service->type = static_cast<formats::ActivityServiceType>(type);
                service->type_name = service_short(service->type);
                touch();
            }
            ImGui::EndTable();
        }
        ImGui::TextColored(text_dim, "Название");
        ImGui::SetNextItemWidth(-1.0f);
        if (text_input("##service_name", service->name, 128)) touch();

        ImGui::TextColored(text_dim, "Путь (.pat)");
        std::vector<std::string> options;
        for (const auto& path : paths) options.push_back(path.file);
        int path_index = -1;
        for (std::size_t i = 0; i < options.size(); ++i)
            if (core::fold_case(options[i]) == core::fold_case(service->path)) path_index = static_cast<int>(i);
        if (!service->path.empty() && path_index < 0) options.push_back(service->path);
        ImGui::SetNextItemWidth(-1.0f);
        if (list_combo("##service_path", path_index, options, "нет пути") && path_index >= 0) {
            service->path = options[static_cast<std::size_t>(path_index)];
            touch();
        }
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextColored(text_dim, "Path задаёт маршрут поезда; сигналы на нём открывают события SignalOverride.");
        ImGui::PopTextWrapPos();
        if (!path_editor) {
            if (menu_button("Новый путь", {120.0f, 26.0f})) start_path_edit();
            ImGui::SameLine(0.0f, 6.0f);
            if (menu_button("Загрузить путь", {140.0f, 26.0f})) load_path_edit();
        } else {
            ImGui::SetNextItemWidth(180.0f);
            text_input("##path_name", path_editor_name, 64);
            ImGui::SameLine(0.0f, 6.0f);
            if (menu_button("Сохранить путь", {140.0f, 26.0f})) save_path_edit();
            ImGui::SameLine(0.0f, 6.0f);
            if (menu_button("Отмена", {80.0f, 26.0f})) cancel_path_edit();
            if (!path_editor_points.empty()) {
                const float points_height = std::min(
                    88.0f, std::max(40.0f, static_cast<float>(path_editor_points.size()) * 22.0f + 4.0f));
                ImGui::BeginChild("##path_points", ImVec2{0.0f, points_height}, ImGuiChildFlags_Borders,
                                  ImGuiWindowFlags_None);
                for (std::size_t i = 0; i < path_editor_points.size(); ++i) {
                    ImGui::PushID(static_cast<int>(i));
                    char row[64];
                    std::snprintf(row, sizeof(row), "Точка %d", static_cast<int>(i) + 1);
                    if (ImGui::Selectable(row, static_cast<int>(i) == selected_path_point,
                                          ImGuiSelectableFlags_None, ImVec2{0.0f, 20.0f}))
                        selected_path_point = static_cast<int>(i);
                    ImGui::PopID();
                }
                ImGui::EndChild();
                ImGui::BeginDisabled(selected_path_point < 0 ||
                                     selected_path_point >= static_cast<int>(path_editor_points.size()));
                if (menu_button("Удалить точку", {120.0f, 26.0f})) {
                    path_editor_points.erase(path_editor_points.begin() + selected_path_point);
                    if (selected_path_point < static_cast<int>(path_editor_kinds.size()))
                        path_editor_kinds.erase(path_editor_kinds.begin() + selected_path_point);
                    if (selected_path_point < static_cast<int>(path_editor_waits.size()))
                        path_editor_waits.erase(path_editor_waits.begin() + selected_path_point);
                    if (selected_path_point < static_cast<int>(path_editor_branches.size()))
                        path_editor_branches.erase(path_editor_branches.begin() + selected_path_point);
                    selected_path_point = path_editor_points.empty()
                                              ? -1
                                              : std::min(selected_path_point,
                                                         static_cast<int>(path_editor_points.size()) - 1);
                    status = "Точек пути: " + std::to_string(path_editor_points.size()) + ".";
                    status_error = false;
                }
                ImGui::SameLine(0.0f, 6.0f);
                ImGui::BeginDisabled(selected_path_point <= 0);
                if (menu_button("Вверх", {70.0f, 26.0f})) {
                    const auto index = static_cast<std::size_t>(selected_path_point);
                    std::swap(path_editor_points[index], path_editor_points[index - 1]);
                    if (index < path_editor_kinds.size() && index - 1 < path_editor_kinds.size())
                        std::swap(path_editor_kinds[index], path_editor_kinds[index - 1]);
                    if (index < path_editor_waits.size() && index - 1 < path_editor_waits.size())
                        std::swap(path_editor_waits[index], path_editor_waits[index - 1]);
                    if (index < path_editor_branches.size() && index - 1 < path_editor_branches.size())
                        std::swap(path_editor_branches[index], path_editor_branches[index - 1]);
                    --selected_path_point;
                }
                ImGui::EndDisabled();
                ImGui::SameLine(0.0f, 6.0f);
                ImGui::BeginDisabled(selected_path_point < 0 ||
                                     selected_path_point + 1 >= static_cast<int>(path_editor_points.size()));
                if (menu_button("Вниз", {70.0f, 26.0f})) {
                    const auto index = static_cast<std::size_t>(selected_path_point);
                    std::swap(path_editor_points[index], path_editor_points[index + 1]);
                    if (index < path_editor_kinds.size() && index + 1 < path_editor_kinds.size())
                        std::swap(path_editor_kinds[index], path_editor_kinds[index + 1]);
                    if (index < path_editor_waits.size() && index + 1 < path_editor_waits.size())
                        std::swap(path_editor_waits[index], path_editor_waits[index + 1]);
                    if (index < path_editor_branches.size() && index + 1 < path_editor_branches.size())
                        std::swap(path_editor_branches[index], path_editor_branches[index + 1]);
                    ++selected_path_point;
                }
                ImGui::EndDisabled();
                ImGui::SameLine(0.0f, 6.0f);
                if (menu_button("Вставить", {90.0f, 26.0f})) {
                    if (selected_path_point >= 0 &&
                        selected_path_point < static_cast<int>(path_editor_points.size())) {
                        const auto index = static_cast<std::size_t>(selected_path_point);
                        const simulation::TrackLocation copy = path_editor_points[index];
                        path_editor_points.insert(path_editor_points.begin() + selected_path_point + 1, copy);
                        if (index < path_editor_kinds.size()) {
                            const auto kind = path_editor_kinds[index];
                            path_editor_kinds.insert(path_editor_kinds.begin() + index + 1, kind);
                        }
                        if (index < path_editor_waits.size()) {
                            const auto wait = path_editor_waits[index];
                            path_editor_waits.insert(path_editor_waits.begin() + index + 1, wait);
                        }
                        if (index < path_editor_branches.size()) {
                            const auto branches = path_editor_branches[index];
                            path_editor_branches.insert(path_editor_branches.begin() + index + 1, branches);
                        }
                        ++selected_path_point;
                        status = "Точек пути: " + std::to_string(path_editor_points.size()) + ".";
                        status_error = false;
                    }
                }
                ImGui::EndDisabled();
                if (selected_path_point >= 0 &&
                    selected_path_point < static_cast<int>(path_editor_points.size())) {
                    auto& location = path_editor_points[static_cast<std::size_t>(selected_path_point)];
                    int node = static_cast<int>(location.node);
                    ImGui::SetNextItemWidth(110.0f);
                    if (ImGui::DragInt("##pp_node", &node, 0.1f, 0, 1000000)) {
                        location.node = static_cast<std::uint32_t>(std::max(0, node));
                    }
                    ImGui::SameLine(0.0f, 6.0f);
                    float offset = static_cast<float>(location.offset);
                    ImGui::SetNextItemWidth(120.0f);
                    if (ImGui::DragFloat("##pp_offset", &offset, 0.5f)) {
                        location.offset = offset;
                    }
                    const auto index = static_cast<std::size_t>(selected_path_point);
                    if (index < path_editor_kinds.size()) {
                        int kind = path_editor_kinds[index] == simulation::PlanPointKind::wait
                                       ? 1
                                       : path_editor_kinds[index] == simulation::PlanPointKind::reverse
                                             ? 2
                                             : path_editor_kinds[index] == simulation::PlanPointKind::end ? 3 : 0;
                        ImGui::SetNextItemWidth(150.0f);
                        if (ImGui::Combo("##pp_kind", &kind, "Через\0Ожидание\0Разворот\0Конец\0")) {
                            path_editor_kinds[index] =
                                kind == 1 ? simulation::PlanPointKind::wait
                                : kind == 2 ? simulation::PlanPointKind::reverse
                                : kind == 3 ? simulation::PlanPointKind::end
                                            : simulation::PlanPointKind::via;
                            if (path_editor_kinds[index] != simulation::PlanPointKind::wait &&
                                index < path_editor_waits.size())
                                path_editor_waits[index] = 0.0f;
                        }
                        if (path_editor_kinds[index] == simulation::PlanPointKind::wait &&
                            index < path_editor_waits.size()) {
                            ImGui::SameLine(0.0f, 6.0f);
                            float wait = path_editor_waits[index];
                            ImGui::SetNextItemWidth(110.0f);
                            if (ImGui::DragFloat("##pp_wait", &wait, 1.0f, 0.0f, 3600.0f, "%.0f с"))
                                path_editor_waits[index] = wait;
                        }
                    }
                    if (index < path_editor_branches.size() && network) {
                        if (const auto at = network->point(location.node, location.offset)) {
                            if (const auto junction = simulation::junction_near(*network, *at, 3.0)) {
                                const auto* junction_node = network->node(*junction);
                                const int branch_count =
                                    junction_node ? static_cast<int>(junction_node->pins.size()) - 1 : 0;
                                if (branch_count > 0) {
                                    std::vector<std::string> options{"Авто"};
                                    for (int b = 0; b < branch_count; ++b)
                                        options.push_back("Ветвь " + std::to_string(b + 1));
                                    const auto found = path_editor_branches[index].find(*junction);
                                    int selection = found == path_editor_branches[index].end()
                                                        ? 0
                                                        : static_cast<int>(found->second) + 1;
                                    ImGui::TextColored(text_dim, "Ветвь стрелки");
                                    ImGui::SetNextItemWidth(160.0f);
                                    if (list_combo("##pp_branch", selection, options)) {
                                        if (selection == 0)
                                            path_editor_branches[index].erase(*junction);
                                        else
                                            path_editor_branches[index][*junction] =
                                                static_cast<std::uint32_t>(selection - 1);
                                    }
                                }
                            }
                        }
                    }
                }
            }
            ImGui::BeginDisabled(path_editor_points.empty());
            if (menu_button("Убрать точку", {120.0f, 26.0f})) {
                path_editor_points.pop_back();
                if (!path_editor_kinds.empty()) path_editor_kinds.pop_back();
                if (!path_editor_waits.empty()) path_editor_waits.pop_back();
                if (!path_editor_branches.empty()) path_editor_branches.pop_back();
                if (selected_path_point >= static_cast<int>(path_editor_points.size()))
                    selected_path_point = static_cast<int>(path_editor_points.size()) - 1;
                status = "Точек пути: " + std::to_string(path_editor_points.size()) + ".";
                status_error = false;
            }
            ImGui::SameLine(0.0f, 6.0f);
            if (menu_button("Очистить", {90.0f, 26.0f})) {
                path_editor_points.clear();
                path_editor_kinds.clear();
                path_editor_waits.clear();
                path_editor_branches.clear();
                selected_path_point = -1;
                status = "Точки пути очищены.";
                status_error = false;
            }
            ImGui::EndDisabled();
            if (menu_button("Проверить путь", {140.0f, 26.0f})) {
                if (!network) {
                    status = "Путевая сеть не загружена.";
                    status_error = true;
                } else if (path_editor_points.size() < 2) {
                    status = "Нужны минимум начало и конец пути.";
                    status_error = true;
                } else {
                    simulation::PathPlan plan;
                    plan.name = path_editor_name;
                    plan.start = path_editor_points.front();
                    plan.start.forward = true;
                    for (std::size_t i = 1; i < path_editor_points.size(); ++i) {
                        const auto& location = path_editor_points[i];
                        simulation::PlanPoint point;
                        point.kind = i < path_editor_kinds.size() ? path_editor_kinds[i]
                                                                  : simulation::PlanPointKind::via;
                        point.wait = i < path_editor_waits.size() ? path_editor_waits[i] : 0.0f;
                        if (i < path_editor_branches.size()) point.branches = path_editor_branches[i];
                        if (i + 1 == path_editor_points.size() && point.kind == simulation::PlanPointKind::via)
                            point.kind = simulation::PlanPointKind::end;
                        point.node = location.node;
                        point.offset = location.offset;
                        plan.points.push_back(point);
                    }
                    auto route = simulation::build_route(*network, plan);
                    if (!route.ok()) {
                        plan.start.forward = false;
                        route = simulation::build_route(*network, plan);
                    }
                    if (route.ok()) {
                        double total = 0.0;
                        for (const auto& leg : route.legs) total += leg.length();
                        status = "Путь строится: " + std::to_string(static_cast<int>(total)) + " м.";
                        status_error = false;
                    } else {
                        status = "Путь по этим точкам не строится.";
                        status_error = true;
                    }
                }
            }
            ImGui::PushTextWrapPos(0.0f);
            ImGui::PopTextWrapPos();
        }

        const std::vector<std::string> starts{"NONE", "SINGLE", "SERIAL"};
        int starts_index = 0;
        for (std::size_t i = 0; i < starts.size(); ++i)
            if (core::fold_case(starts[i]) == core::fold_case(service->starts)) starts_index = static_cast<int>(i);
        ImGui::TextColored(text_dim, "Появление (ServiceStarts)");
        ImGui::SetNextItemWidth(-1.0f);
        if (list_combo("##service_starts", starts_index, starts)) {
            service->starts = starts[static_cast<std::size_t>(starts_index)];
            touch();
        }

        section("Блок-посты (ServiceBlockPoints)");
        const float bp_height =
            std::min(100.0f, std::max(44.0f, static_cast<float>(service->block_points.size()) * 24.0f + 4.0f));
        ImGui::BeginChild("##service_block_points", ImVec2{0.0f, bp_height}, ImGuiChildFlags_Borders,
                          ImGuiWindowFlags_None);
        for (std::size_t i = 0; i < service->block_points.size(); ++i) {
            const auto& point = service->block_points[i];
            ImGui::PushID(static_cast<int>(i));
            char row[96];
            std::snprintf(row, sizeof(row), "#%d  passed %d", point.id, point.passed);
            if (ImGui::Selectable(row, static_cast<int>(i) == selected_block_point, ImGuiSelectableFlags_None,
                                  ImVec2{0.0f, 22.0f}))
                selected_block_point = static_cast<int>(i);
            ImGui::PopID();
        }
        if (service->block_points.empty()) ImGui::TextColored(text_dim, "Блок-постов нет.");
        ImGui::EndChild();
        if (menu_button("+ Блок-пост", {130.0f, 28.0f})) {
            formats::ActivityBlockPoint point;
            point.id = 0;
            for (const auto& other : service->block_points) point.id = std::max(point.id, other.id);
            ++point.id;
            point.enabled = true;
            service->block_points.push_back(std::move(point));
            selected_block_point = static_cast<int>(service->block_points.size()) - 1;
            touch();
        }
        ImGui::SameLine();
        ImGui::BeginDisabled(selected_block_point < 0);
        if (menu_button("Удалить##service_block", {86.0f, 28.0f})) {
            service->block_points.erase(service->block_points.begin() + selected_block_point);
            selected_block_point =
                service->block_points.empty()
                    ? -1
                    : std::min(selected_block_point, static_cast<int>(service->block_points.size()) - 1);
            touch();
        }
        ImGui::EndDisabled();
        if (selected_block_point >= 0 &&
            selected_block_point < static_cast<int>(service->block_points.size())) {
            auto& point = service->block_points[static_cast<std::size_t>(selected_block_point)];
            int id = point.id;
            ImGui::SetNextItemWidth(100.0f);
            if (ImGui::DragInt("##block_id", &id, 0.1f, 0, 9999)) {
                point.id = id;
                touch();
            }
            ImGui::SameLine();
            if (ImGui::Checkbox("Включён##block_enabled", &point.enabled)) touch();
            int passed = point.passed;
            ImGui::SetNextItemWidth(100.0f);
            if (ImGui::DragInt("##block_passed", &passed, 0.1f, 0, 100)) {
                point.passed = passed;
                touch();
            }
            if (ImGui::Checkbox("Ручной выпуск##block_manual", &point.release_manual)) touch();
            ImGui::SameLine();
            if (ImGui::Checkbox("Без ошибок##block_suppress", &point.suppress_errors)) touch();
            ImGui::TextColored(text_dim, "Точка (Location)");
            if (!point.location) {
                if (menu_button("Задать точку", {130.0f, 26.0f})) {
                    point.location = formats::ActivityPoint{};
                    touch();
                }
                ImGui::SameLine();
                if (menu_button("Из поезда", {120.0f, 26.0f})) {
                    if (const auto* train = selected_train_ptr(); train && train->start) {
                        point.location = *train->start;
                        touch();
                    }
                }
            } else {
                int tile_x = point.location->tile_x;
                int tile_z = point.location->tile_z;
                float x = static_cast<float>(point.location->x);
                float y = static_cast<float>(point.location->y);
                float z = static_cast<float>(point.location->z);
                ImGui::SetNextItemWidth(90.0f);
                if (ImGui::DragInt("##bp_tile_x", &tile_x, 0.1f)) {
                    point.location->tile_x = tile_x;
                    touch();
                }
                ImGui::SameLine();
                ImGui::SetNextItemWidth(90.0f);
                if (ImGui::DragInt("##bp_tile_z", &tile_z, 0.1f)) {
                    point.location->tile_z = tile_z;
                    touch();
                }
                ImGui::SameLine();
                if (menu_button("Из поезда", {110.0f, 26.0f})) {
                    if (const auto* train = selected_train_ptr(); train && train->start) {
                        point.location = *train->start;
                        touch();
                    }
                }
                ImGui::SetNextItemWidth(110.0f);
                if (ImGui::DragFloat("##bp_x", &x, 0.1f)) {
                    point.location->x = x;
                    touch();
                }
                ImGui::SameLine();
                ImGui::SetNextItemWidth(110.0f);
                if (ImGui::DragFloat("##bp_y", &y, 0.1f)) {
                    point.location->y = y;
                    touch();
                }
                ImGui::SameLine();
                ImGui::SetNextItemWidth(110.0f);
                if (ImGui::DragFloat("##bp_z", &z, 0.1f)) {
                    point.location->z = z;
                    touch();
                }
            }
        }
    }

    void draw_trains() {
        auto* service = selected_service_ptr();
        if (!service) return;
        section("Поезда");
        std::vector<std::string> labels;
        for (const auto& train : service->trains) labels.push_back("#" + std::to_string(train.id) + "  " + train.consist);
        int train = selected_train;
        ImGui::SetNextItemWidth(-1.0f);
        if (list_combo("##train_pick", train, labels, "нет поездов") && train != selected_train) {
            selected_train = train;
            selected_stop = -1;
        }
        if (menu_button("+ Поезд", ImVec2{100.0f, 30.0f})) add_train();
        ImGui::SameLine(0.0f, 6.0f);
        ImGui::BeginDisabled(selected_train < 0);
        if (menu_button("Удалить поезд", ImVec2{136.0f, 30.0f})) {
            service->trains.erase(service->trains.begin() + selected_train);
            clamp_selection();
            touch();
        }
        ImGui::EndDisabled();

        auto* edited = selected_train_ptr();
        if (!edited) {
            ImGui::TextColored(text_dim, "Выберите поезд, чтобы задать состав и время.");
            return;
        }
        if (ImGui::BeginTable("##train_grid", 2, ImGuiTableFlags_SizingStretchSame)) {
            ImGui::TableNextColumn();
            ImGui::TextColored(text_dim, "ID поезда");
            int id = static_cast<int>(edited->id);
            ImGui::SetNextItemWidth(-1.0f);
            if (ImGui::DragInt("##train_id", &id, 0.2f, 0, 9999)) {
                edited->id = static_cast<std::uint32_t>(std::max(0, id));
                touch();
            }
            ImGui::TableNextColumn();
            ImGui::TextColored(text_dim, "Состояние");
            int state = edited->state.value_or(-1) + 1;
            ImGui::SetNextItemWidth(-1.0f);
            if (ImGui::Combo("##train_state", &state, "по умолчанию\0холодный (0)\0включён (1)\0работает (2)\0работает (3)\0")) {
                if (state == 0) edited->state.reset();
                else edited->state = state - 1;
                touch();
            }
            ImGui::EndTable();
        }

        ImGui::TextColored(text_dim, "Состав (.con)");
        int consist_index = -1;
        for (std::size_t i = 0; i < consists.size(); ++i)
            if (core::fold_case(consists[i]) == core::fold_case(edited->consist)) consist_index = static_cast<int>(i);
        std::vector<std::string> options = consists;
        if (!edited->consist.empty() && consist_index < 0) options.push_back(edited->consist);
        ImGui::SetNextItemWidth(-1.0f);
        if (list_combo("##train_consist", consist_index, options, "нет состава") && consist_index >= 0) {
            edited->consist = options[static_cast<std::size_t>(consist_index)];
            touch();
        }

        ImGui::TextColored(text_dim, "Максимальная скорость");
        if (optional_speed("##train_speed", edited->max_speed)) touch();
        ImGui::TextColored(text_dim, "Время появления");
        if (optional_time("##train_start", edited->start_time)) touch();
        ImGui::TextColored(text_dim, "Время снятия");
        if (optional_time("##train_remove", edited->remove_time)) touch();

        ImGui::TextColored(text_dim, "Расстановка (TrainPlacement)");
        if (edited->start && edited->heading) ImGui::TextColored(text_good, "задана на карте");
        else ImGui::TextColored(text_danger, "не задана: кликните по пути на карте ниже");
        ImGui::BeginDisabled(!edited->start);
        if (menu_button("Развернуть", ImVec2{104.0f, 28.0f})) flip_selected();
        ImGui::SameLine(0.0f, 6.0f);
        if (menu_button("Сбросить", ImVec2{96.0f, 28.0f})) clear_selected();
        ImGui::EndDisabled();
    }

    // Fills the stop times from the path's distance, the train's speed and
    // acceleration, a margin and the dwell. Stations are found by their
    // platforms on the route; if one is missing, distances are spread evenly.
    void calculate_schedule(const int anchor = -1) {
        auto* service = selected_service_ptr();
        auto* train = selected_train_ptr();
        if (!service || !train) {
            status = "Выберите службу и поезд.";
            status_error = true;
            return;
        }
        if (!network) {
            status = "Путевая сеть не загружена.";
            status_error = true;
            return;
        }
        if (train->schedule.empty()) {
            status = "Сначала добавьте остановки.";
            status_error = true;
            return;
        }
        const formats::TrainPath* path = nullptr;
        for (const auto& candidate : paths) {
            if (core::fold_case(candidate.file) == core::fold_case(service->path)) {
                path = &candidate;
                break;
            }
        }
        if (!path) {
            status = "У службы не выбран путь (.pat).";
            status_error = true;
            return;
        }
        std::string error;
        const auto plan = simulation::plan_from_path(*network, *path, &error);
        if (!plan) {
            status = "Путь не разобран: " + (error.empty() ? std::string("неизвестная ошибка") : error);
            status_error = true;
            return;
        }
        const auto route = simulation::build_route(*network, *plan);
        if (!route.ok()) {
            status = "Маршрут по пути не строится.";
            status_error = true;
            return;
        }
        double total = 0.0;
        for (const auto& leg : route.legs) total += leg.length();
        if (total < 1.0) {
            status = "Длина маршрута нулевая.";
            status_error = true;
            return;
        }
        const auto station_distance = [&](const std::string& station) -> std::optional<double> {
            for (const auto& item : network->database().items) {
                if (item.kind != formats::TrackItemKind::platform || !item.has_position) continue;
                if (core::fold_case(item.station) != core::fold_case(station)) continue;
                simulation::TrackPoint point;
                point.tile_x = item.tile_x;
                point.tile_z = item.tile_z;
                point.x = item.x;
                point.y = item.y;
                point.z = item.z;
                const auto location = network->locate(point, 30.0);
                if (!location) continue;
                double base = 0.0;
                for (const auto& leg : route.legs) {
                    if (const auto distance = leg.locate(location->node, location->offset)) return base + *distance;
                    base += leg.length();
                }
            }
            return std::nullopt;
        };
        std::vector<double> distances;
        bool found_all = true;
        for (const auto& stop : train->schedule) {
            const auto distance = station_distance(stop.station);
            if (!distance) {
                found_all = false;
                break;
            }
            distances.push_back(*distance);
        }
        if (!found_all) {
            distances.clear();
            const double step = total / static_cast<double>(train->schedule.size() + 1);
            for (std::size_t i = 0; i < train->schedule.size(); ++i)
                distances.push_back(step * static_cast<double>(i + 1));
        }
        const auto travel = [](const double metres, const double vmax, const double a, const double b) {
            if (metres <= 0.0) return 0.0;
            const double da = vmax * vmax / (2.0 * a);
            const double db = vmax * vmax / (2.0 * b);
            if (da + db <= metres) return vmax / a + vmax / b + (metres - da - db) / vmax;
            const double peak = std::sqrt(2.0 * metres * a * b / (a + b));
            return peak / a + peak / b;
        };
        const double vmax = std::clamp(static_cast<double>(train->max_speed.value_or(25.0f)), 1.0, 120.0);
        const simulation::SpeedLimits limits(*network, route_speed_limit);
        simulation::TrainCategory category = simulation::TrainCategory::other;
        const std::string service_kind = core::fold_case(train->service_type);
        if (service_kind == "passenger") category = simulation::TrainCategory::passenger;
        else if (service_kind == "freight") category = simulation::TrainCategory::freight;
        const auto segment_limit = [&](const double from, const double to) {
            double cap = vmax;
            double base = 0.0;
            for (const auto& leg : route.legs) {
                for (const auto& span : leg.spans) {
                    const double span_start = base + span.start;
                    const double span_end = span_start + span.length();
                    const double a = std::max(from, span_start);
                    const double b = std::min(to, span_end);
                    if (b > a) {
                        constexpr int samples = 4;
                        for (int k = 0; k <= samples; ++k) {
                            const double d = a + (b - a) * static_cast<double>(k) / samples;
                            const double offset = span.forward ? span.from + (d - span_start)
                                                               : span.from - (d - span_start);
                            const float post = limits.limit_at(span.node, offset, span.forward, category);
                            if (post > 0.0f) cap = std::min(cap, static_cast<double>(post));
                        }
                    }
                }
                base += leg.length();
            }
            return cap;
        };
        double consist_mass = 0.0;
        double engine_force = 0.0;
        double engine_power = 0.0;
        if (vfs && !train->consist.empty()) {
            const auto consist = formats::load_consist(*vfs, train->consist);
            if (consist.ok()) {
                for (const auto& entry : consist.entries) {
                    const auto wagon = formats::load_wagon(*vfs, entry.folder, entry.name, entry.engine);
                    if (!wagon.ok()) continue;
                    consist_mass += wagon.mass;
                    if (wagon.engine) {
                        engine_force += wagon.engine->max_force;
                        engine_power += wagon.engine->max_power;
                    }
                }
            }
        }
        double traction_accel = 0.0;
        if (consist_mass > 1000.0 && engine_force > 0.0) {
            const double force_accel = engine_force / consist_mass;
            const double power_accel = engine_power > 0.0 ? engine_power / (consist_mass * 10.0) : force_accel;
            traction_accel = std::clamp(std::min(force_accel, std::max(power_accel, 0.05)), 0.05, 1.5);
        }
        const double configured_accel = static_cast<double>(train->acceleration.value_or(0.5f));
        const double accel = std::clamp(
            (traction_accel > 0.0 ? std::min(configured_accel, traction_accel) : configured_accel) * train->efficiency,
            0.05, 5.0);
        const double decel = std::clamp(
            static_cast<double>(train->deceleration.value_or(train->acceleration.value_or(0.5f))), 0.05, 5.0);
        int clock = train->start_time.value_or(document.start_time);
        double previous = 0.0;
        if (anchor >= 0) {
            if (anchor >= static_cast<int>(train->schedule.size())) {
                status = "Выбранная остановка вне расписания.";
                status_error = true;
                return;
            }
            auto& stop = train->schedule[static_cast<std::size_t>(anchor)];
            if (stop.departure <= 0)
                stop.departure = stop.arrival > 0
                                     ? stop.arrival + std::max(0, schedule_dwell)
                                     : train->start_time.value_or(document.start_time) + std::max(0, schedule_dwell);
            clock = stop.departure;
            previous = distances[static_cast<std::size_t>(anchor)];
        }
        for (std::size_t i = 0; i < train->schedule.size(); ++i) {
            if (anchor >= 0 && i <= static_cast<std::size_t>(anchor)) continue;
            auto& stop = train->schedule[i];
            double distance = distances[i];
            if (distance < previous) distance = previous;
            const int arrival =
                clock + static_cast<int>(std::lround(
                             travel(distance - previous, segment_limit(previous, distance), accel, decel) *
                             (1.0 + static_cast<double>(schedule_margin) / 100.0)));
            const int dwell =
                stop.departure > stop.arrival ? stop.departure - stop.arrival : std::max(0, schedule_dwell);
            stop.arrival = arrival;
            stop.departure = arrival + dwell;
            clock = stop.departure;
            previous = distance;
        }
        touch();
        status = "График рассчитан: " + std::to_string(train->schedule.size()) + " остановок" +
                 (found_all ? "." : " (станции не найдены — расстояния распределены равномерно).");
        status_error = false;
    }

    void draw_schedule() {
        auto* train = selected_train_ptr();
        if (!train) return;
        section("Остановки (TrainSchedule)");
        const float list_height = std::min(126.0f, std::max(46.0f, static_cast<float>(train->schedule.size()) * 28.0f + 4.0f));
        ImGui::BeginChild("##stop_list", ImVec2{0.0f, list_height}, ImGuiChildFlags_Borders, ImGuiWindowFlags_None);
        for (std::size_t i = 0; i < train->schedule.size(); ++i) {
            const auto& stop = train->schedule[i];
            ImGui::PushID(static_cast<int>(i));
            char text[256];
            std::snprintf(text, sizeof(text), "%d. %s   %s – %s", static_cast<int>(i) + 1,
                          stop.station.empty() ? "(станция)" : stop.station.c_str(), time_text(stop.arrival).c_str(),
                          time_text(stop.departure).c_str());
            if (ImGui::Selectable(text, static_cast<int>(i) == selected_stop, ImGuiSelectableFlags_None, ImVec2{0.0f, 24.0f}))
                selected_stop = static_cast<int>(i);
            ImGui::PopID();
        }
        if (train->schedule.empty()) ImGui::TextColored(text_dim, "Остановок нет.");
        ImGui::EndChild();
        if (menu_button("+ Остановка", ImVec2{118.0f, 28.0f})) add_stop();
        ImGui::SameLine(0.0f, 6.0f);
        ImGui::BeginDisabled(selected_stop < 0);
        if (menu_button("Удалить##stop", ImVec2{86.0f, 28.0f})) {
            train->schedule.erase(train->schedule.begin() + selected_stop);
            clamp_selection();
            touch();
        }
        ImGui::SameLine(0.0f, 6.0f);
        ImGui::BeginDisabled(selected_stop <= 0);
        if (menu_button("Вверх", ImVec2{76.0f, 28.0f})) {
            std::swap(train->schedule[static_cast<std::size_t>(selected_stop)],
                      train->schedule[static_cast<std::size_t>(selected_stop) - 1]);
            --selected_stop;
            touch();
        }
        ImGui::EndDisabled();
        ImGui::SameLine(0.0f, 6.0f);
        ImGui::BeginDisabled(selected_stop < 0 || selected_stop + 1 >= static_cast<int>(train->schedule.size()));
        if (menu_button("Вниз", ImVec2{70.0f, 28.0f})) {
            std::swap(train->schedule[static_cast<std::size_t>(selected_stop)],
                      train->schedule[static_cast<std::size_t>(selected_stop) + 1]);
            ++selected_stop;
            touch();
        }
        ImGui::EndDisabled();
        ImGui::EndDisabled();

        ImGui::TextColored(text_dim, "Автограф");
        ImGui::SetNextItemWidth(92.0f);
        ImGui::DragInt("##schedule_margin", &schedule_margin, 0.2f, 0, 50, "запас %d%%");
        ImGui::SameLine(0.0f, 6.0f);
        ImGui::SetNextItemWidth(104.0f);
        ImGui::DragInt("##schedule_dwell", &schedule_dwell, 1.0f, 0, 3600, "стоянка %d с");
        ImGui::SameLine(0.0f, 6.0f);
        if (menu_button("Рассчитать", {110.0f, 26.0f})) calculate_schedule();
        ImGui::SameLine(0.0f, 6.0f);
        if (menu_button("От стоянки", {110.0f, 26.0f})) {
            if (selected_stop >= 0) {
                calculate_schedule(selected_stop);
            } else {
                status = "Выберите остановку-якорь.";
                status_error = true;
            }
        }
        ImGui::SameLine(0.0f, 6.0f);
        if (menu_button("Мастер…", {96.0f, 26.0f})) open_timetable();
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Мастер расписания: станции, путь и время — автоматически.");
        ImGui::TextColored(text_dim, "Категория поезда для ограничений");
        int category = 0;
        const std::string service_kind = core::fold_case(train->service_type);
        if (service_kind == "passenger") category = 1;
        else if (service_kind == "freight") category = 2;
        ImGui::SetNextItemWidth(180.0f);
        if (ImGui::Combo("##schedule_category", &category, "Другой\0Пассажирский\0Грузовой\0")) {
            train->service_type = category == 1 ? "PASSENGER" : category == 2 ? "FREIGHT" : "";
            touch();
        }

        section("Группы вагонов (WagonParameters)");
        const float wg_height =
            std::min(80.0f, std::max(40.0f, static_cast<float>(train->wagon_groups.size()) * 22.0f + 4.0f));
        ImGui::BeginChild("##wagon_groups", ImVec2{0.0f, wg_height}, ImGuiChildFlags_Borders,
                          ImGuiWindowFlags_None);
        for (std::size_t i = 0; i < train->wagon_groups.size(); ++i) {
            const auto& group = train->wagon_groups[i];
            ImGui::PushID(static_cast<int>(i));
            char row[80];
            std::snprintf(row, sizeof(row), "Вагоны %d..%d", group.first, group.last);
            if (ImGui::Selectable(row, static_cast<int>(i) == selected_wagon_group, ImGuiSelectableFlags_None,
                                  ImVec2{0.0f, 22.0f}))
                selected_wagon_group = static_cast<int>(i);
            ImGui::PopID();
        }
        if (train->wagon_groups.empty()) ImGui::TextColored(text_dim, "Групп нет.");
        ImGui::EndChild();
        if (menu_button("+ Группа", {110.0f, 28.0f})) {
            train->wagon_groups.push_back(formats::ActivityWagonGroup{});
            selected_wagon_group = static_cast<int>(train->wagon_groups.size()) - 1;
            touch();
        }
        ImGui::SameLine();
        ImGui::BeginDisabled(selected_wagon_group < 0);
        if (menu_button("Удалить##wagon_group", {86.0f, 28.0f})) {
            train->wagon_groups.erase(train->wagon_groups.begin() + selected_wagon_group);
            selected_wagon_group =
                train->wagon_groups.empty()
                    ? -1
                    : std::min(selected_wagon_group, static_cast<int>(train->wagon_groups.size()) - 1);
            touch();
        }
        ImGui::EndDisabled();
        if (selected_wagon_group >= 0 &&
            selected_wagon_group < static_cast<int>(train->wagon_groups.size())) {
            auto& group = train->wagon_groups[static_cast<std::size_t>(selected_wagon_group)];
            int first = group.first;
            ImGui::SetNextItemWidth(90.0f);
            if (ImGui::DragInt("##wg_first", &first, 0.1f, -1, 999)) {
                group.first = first;
                touch();
            }
            ImGui::SameLine();
            int last = group.last;
            ImGui::SetNextItemWidth(90.0f);
            if (ImGui::DragInt("##wg_last", &last, 0.1f, -1, 999)) {
                group.last = last;
                touch();
            }
            int drag = group.place_drag;
            ImGui::SetNextItemWidth(150.0f);
            if (ImGui::Combo("##wg_drag", &drag, "Без башмаков\0Передний\0Задний\0Оба\0")) {
                group.place_drag = static_cast<std::uint8_t>(std::clamp(drag, 0, 3));
                touch();
            }
            bool handbrake = group.handbrake.has_value();
            if (ImGui::Checkbox("Ручной тормоз##wg_handbrake", &handbrake)) {
                group.handbrake = handbrake ? std::optional<float>(1.0f) : std::nullopt;
                touch();
            }
            if (group.handbrake) {
                ImGui::SameLine();
                float percent = *group.handbrake * 100.0f;
                ImGui::SetNextItemWidth(110.0f);
                if (ImGui::DragFloat("##wg_handbrake_value", &percent, 0.5f, 0.0f, 100.0f, "%.0f %%")) {
                    *group.handbrake = percent / 100.0f;
                    touch();
                }
            }
            int cold = group.cold ? (*group.cold ? 1 : 2) : 0;
            ImGui::SetNextItemWidth(150.0f);
            if (ImGui::Combo("##wg_cold", &cold, "Не задано\0Холодный\0Горячий\0")) {
                if (cold == 0) group.cold.reset();
                else group.cold = cold == 1;
                touch();
            }
        }

        auto* stop = selected_stop_ptr();
        if (!stop) return;
        ImGui::TextColored(text_dim, "Станция");
        ImGui::SetNextItemWidth(-92.0f);
        if (text_input("##stop_station", stop->station, 96)) touch();
        ImGui::SameLine(0.0f, 6.0f);
        if (ImGui::Button("Станции##pick", ImVec2{86.0f, 0.0f})) ImGui::OpenPopup("##station_pick");
        if (ImGui::BeginPopup("##station_pick")) {
            if (stations.empty()) ImGui::TextColored(text_dim, "На маршруте нет платформ.");
            for (const auto& station : stations)
                if (ImGui::Selectable(station.c_str())) {
                    stop->station = station;
                    touch();
                }
            ImGui::EndPopup();
        }
        ImGui::TextColored(text_dim, "Приход");
        if (time_edit("##stop_arrival", stop->arrival)) touch();
        ImGui::TextColored(text_dim, "Уход");
        if (time_edit("##stop_departure", stop->departure)) touch();
        if (ImGui::BeginTable("##stop_grid", 2, ImGuiTableFlags_SizingStretchSame)) {
            ImGui::TableNextColumn();
            ImGui::TextColored(text_dim, "Пропусков");
            int skipped = stop->skipped;
            ImGui::SetNextItemWidth(-1.0f);
            if (ImGui::DragInt("##stop_skipped", &skipped, 0.1f, 0, 99)) {
                stop->skipped = std::max(0, skipped);
                touch();
            }
            ImGui::TableNextColumn();
            ImGui::TextColored(text_dim, "Пассажиров");
            float passengers = stop->passengers;
            ImGui::SetNextItemWidth(-1.0f);
            if (ImGui::DragFloat("##stop_passengers", &passengers, 0.5f, 0.0f, 5000.0f, "%.0f")) {
                stop->passengers = std::max(0.0f, passengers);
                touch();
            }
            ImGui::EndTable();
        }
        if (ImGui::Checkbox("Не сообщать, если станция не найдена", &stop->suppress_errors)) touch();
    }

    // --- events ------------------------------------------------------------

    static constexpr std::array<const char*, 14> condition_names{
        "OnStart",      "ActivityStarts",  "OnActivationLevel", "ReachLocation", "ReachVelocity", "CoupleCars",
        "ReachReversePoint", "ActivateOnTime", "ActivateByTimer", "PlayerBoardsTrain", "WagonState", "UncoupleCars",
        "OnMenuSelect",     "OnCloseMessageBox"};
    static constexpr std::array<const char*, 22> outcome_names{
        "ShowMessage",   "PostMessage",     "ShowHint",        "Suspend",         "SetSpeedLimit",     "AssignService",
        "EnableEvent",   "DisableEvent",    "ActivateEvent",   "SetActivationLevel", "IncreaseActivationLevel",
        "SuccessfullyCompleteActivity",      "ActivityFailed",  "SendSoundTrigger", "WaitHere",          "ModifyWagons",
        "ModifyVelocity",    "SignalOverride", "SetSignalMode", "ShowActivityMenu", "SetMainMenu",   "ModifyMenuItem"};

    static bool nodes_named(const std::vector<formats::ActivityNode>& nodes) {
        for (const auto& node : nodes) {
            if (trim(node.name).empty()) return false;
            if (!nodes_named(node.children)) return false;
        }
        return true;
    }

    static void collect_named(const std::vector<formats::ActivityNode>& nodes, const std::string_view name,
                              std::vector<const formats::ActivityNode*>& out) {
        for (const auto& node : nodes) {
            if (core::fold_case(node.name) == core::fold_case(name)) out.push_back(&node);
            collect_named(node.children, name, out);
        }
    }

    static bool int_value(const formats::ActivityNode& node, const std::size_t index, int& value) {
        if (index >= node.values.size()) return false;
        try {
            std::size_t used = 0;
            value = std::stoi(node.values[index], &used);
            return used > 0;
        } catch (...) {
            return false;
        }
    }

    [[nodiscard]] bool event_names_ok() const {
        for (const auto& event : document.global_events)
            if (!nodes_named(event.conditions) || !nodes_named(event.outcomes)) return false;
        for (const auto& service : document.services)
            for (const auto& event : service.events)
                if (!nodes_named(event.conditions) || !nodes_named(event.outcomes)) return false;
        return true;
    }

    static std::string node_caption(const formats::ActivityNode& node) {
        std::string text = node.name.empty() ? "(без имени)" : node.name;
        if (!node.values.empty()) {
            text += " (";
            for (std::size_t i = 0; i < node.values.size(); ++i) {
                if (i > 0) text += " ";
                text += node.values[i];
            }
            text += ")";
        }
        return text;
    }

    // Finds or creates a child block and sets its values (SignalOverride presets).
    static void set_node_values(formats::ActivityNode& node, const char* name, const std::initializer_list<const char*> values) {
        for (auto& child : node.children) {
            if (core::fold_case(child.name) == core::fold_case(name)) {
                child.values.assign(values.begin(), values.end());
                return;
            }
        }
        formats::ActivityNode child;
        child.name = name;
        child.values.assign(values.begin(), values.end());
        node.children.push_back(std::move(child));
    }

    static formats::ActivityNode* find_node_child(formats::ActivityNode& node, const std::string_view name) {
        for (auto& child : node.children)
            if (core::fold_case(child.name) == core::fold_case(name)) return &child;
        return nullptr;
    }

    static formats::ActivityNode& ensure_node_child(formats::ActivityNode& node, const std::string& name,
                                                    const std::initializer_list<const char*> values = {}) {
        if (auto* child = find_node_child(node, name)) return *child;
        formats::ActivityNode child;
        child.name = name;
        child.values.assign(values.begin(), values.end());
        node.children.push_back(std::move(child));
        return node.children.back();
    }

    static bool node_present(const formats::ActivityNode& node, const std::string_view name) {
        for (const auto& child : node.children)
            if (core::fold_case(child.name) == core::fold_case(name)) return true;
        return false;
    }

    static void set_node_present(formats::ActivityNode& node, const std::string_view name, const bool present) {
        node.children.erase(std::remove_if(node.children.begin(), node.children.end(),
                                           [&](const formats::ActivityNode& child) {
                                               return core::fold_case(child.name) == core::fold_case(name);
                                           }),
                            node.children.end());
        if (present) {
            formats::ActivityNode child;
            child.name = std::string(name);
            node.children.push_back(std::move(child));
        }
    }

    // TrainID / ConjTrainID ( ServiceID TrainID ): a service and a train, with
    // the document's special values (-1 any, -2 current, -3 uncoupled consist).
    void draw_train_reference(formats::ActivityNode& node, const char* child_name, const std::string& id,
                              const int default_service) {
        formats::ActivityNode* reference = find_node_child(node, child_name);
        if (!reference) {
            formats::ActivityNode child;
            child.name = child_name;
            child.values = {std::to_string(default_service), "-1"};
            node.children.push_back(std::move(child));
            reference = &node.children.back();
        }
        while (reference->values.size() < 2) reference->values.push_back("-1");
        int service = std::atoi(reference->values[0].c_str());
        int train = std::atoi(reference->values[1].c_str());

        std::vector<std::string> service_labels{"Любая служба (-1)", "Текущая служба (-2)"};
        std::vector<int> service_values{-1, -2};
        for (const auto& entry : document.services) {
            service_labels.push_back("#" + std::to_string(entry.id) + " " + entry.name);
            service_values.push_back(static_cast<int>(entry.id));
        }
        int service_index = -1;
        for (std::size_t i = 0; i < service_values.size(); ++i)
            if (service_values[i] == service) service_index = static_cast<int>(i);
        if (service_index < 0) {
            service_labels.push_back("Служба " + std::to_string(service));
            service_values.push_back(service);
            service_index = static_cast<int>(service_labels.size()) - 1;
        }
        ImGui::TextColored(text_dim, "Служба");
        ImGui::SetNextItemWidth(-1.0f);
        if (list_combo(("##" + id + "_service").c_str(), service_index, service_labels, "служба") &&
            service_index >= 0) {
            service = service_values[static_cast<std::size_t>(service_index)];
            reference->values[0] = std::to_string(service);
            reference->values[1] = "-1";
            train = -1;
            touch();
        }

        std::vector<std::string> train_labels{"Любой поезд (-1)", "Поезд события (-2)", "Отцепленный состав (-3)"};
        std::vector<int> train_values{-1, -2, -3};
        const formats::ActivityService* scope = nullptr;
        for (const auto& entry : document.services)
            if (static_cast<int>(entry.id) == service) scope = &entry;
        if (scope) {
            for (const auto& entry : scope->trains) {
                train_labels.push_back("#" + std::to_string(entry.id) +
                                       (entry.consist.empty() ? std::string() : " " + entry.consist));
                train_values.push_back(static_cast<int>(entry.id));
            }
        }
        int train_index = -1;
        for (std::size_t i = 0; i < train_values.size(); ++i)
            if (train_values[i] == train) train_index = static_cast<int>(i);
        if (train_index < 0) {
            train_labels.push_back("Поезд " + std::to_string(train));
            train_values.push_back(train);
            train_index = static_cast<int>(train_labels.size()) - 1;
        }
        ImGui::TextColored(text_dim, "Поезд");
        ImGui::SetNextItemWidth(-1.0f);
        if (list_combo(("##" + id + "_train").c_str(), train_index, train_labels, "поезд") && train_index >= 0) {
            reference->values[1] = std::to_string(train_values[static_cast<std::size_t>(train_index)]);
            touch();
        }
    }

    void draw_wagon_id(formats::ActivityNode& node, const std::string& id) {
        const auto* child = find_node_child(node, "WagonID");
        std::string value = child && !child->values.empty() ? child->values[0] : "";
        ImGui::TextColored(text_dim, "ID вагона (ssss-tttt-nnnn)");
        ImGui::SetNextItemWidth(-1.0f);
        if (text_input(("##" + id + "_wagon_id").c_str(), value, 14)) {
            set_node_values(node, "WagonID", {value.c_str()});
            touch();
        }
        if (!value.empty() && value.size() != 14)
            ImGui::TextColored(text_danger, "ID вагона должен содержать 14 символов.");
    }

    void draw_wagon_list(formats::ActivityNode& node, const std::string& id) {
        formats::ActivityNode* list = find_node_child(node, "WagonList");
        if (!list) {
            if (!menu_button("Указать вагоны списком", {220.0f, 26.0f})) return;
            list = &ensure_node_child(node, "WagonList");
            touch();
        }
        int erase = -1;
        for (std::size_t i = 0; i < list->children.size(); ++i) {
            auto& wagon = list->children[i];
            ImGui::PushID(static_cast<int>(i));
            std::string value = wagon.values.empty() ? std::string() : wagon.values[0];
            ImGui::SetNextItemWidth(-44.0f);
            if (text_input("##wagon_list_id", value, 14)) {
                while (wagon.values.empty()) wagon.values.emplace_back();
                wagon.values[0] = value;
                touch();
            }
            ImGui::SameLine();
            if (ImGui::SmallButton("×")) erase = static_cast<int>(i);
            ImGui::PopID();
        }
        if (erase >= 0) {
            list->children.erase(list->children.begin() + erase);
            touch();
        }
        if (menu_button("+ вагон", {110.0f, 24.0f})) {
            list->children.push_back(formats::ActivityNode{"Wagon", {""}, {}});
            touch();
        }
    }

    // Resolves a condition/outcome tree path (e.g. "global_outcomes/0/1") to its node.
    formats::ActivityNode* node_at_path(const std::string& path) {
        const auto slash = path.find('/');
        if (slash == std::string::npos) return nullptr;
        const auto scope = path.substr(0, slash);
        std::vector<formats::ActivityNode>* nodes = nullptr;
        if (scope == "global_conditions" || scope == "global_outcomes") {
            if (selected_global_event < 0 || static_cast<std::size_t>(selected_global_event) >= document.global_events.size())
                return nullptr;
            auto& event = document.global_events[static_cast<std::size_t>(selected_global_event)];
            nodes = scope == "global_conditions" ? &event.conditions : &event.outcomes;
        } else if (scope == "service_conditions" || scope == "service_outcomes") {
            auto* service = selected_service_ptr();
            if (!service || selected_service_event < 0 ||
                static_cast<std::size_t>(selected_service_event) >= service->events.size())
                return nullptr;
            auto& event = service->events[static_cast<std::size_t>(selected_service_event)];
            nodes = scope == "service_conditions" ? &event.conditions : &event.outcomes;
        } else {
            return nullptr;
        }
        std::size_t at = slash + 1;
        formats::ActivityNode* node = nullptr;
        while (at < path.size()) {
            const auto next = path.find('/', at);
            const auto index = static_cast<std::size_t>(std::stoul(path.substr(at, next == std::string::npos ? std::string::npos : next - at)));
            if (index >= nodes->size()) return nullptr;
            node = &(*nodes)[index];
            if (next == std::string::npos) return node;
            nodes = &node->children;
            at = next + 1;
        }
        return node;
    }

    static std::string point_number(const float value) {
        char buffer[32];
        std::snprintf(buffer, sizeof(buffer), "%.4f", value);
        return buffer;
    }

    // One condition/outcome block.  Returns true when it should be removed.
    bool draw_node(formats::ActivityNode& node, const std::string& path) {
        ImGui::PushID(path.c_str());
        bool remove = false;
        const ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_SpanAvailWidth |
                                         (node.children.empty() ? ImGuiTreeNodeFlags_Leaf : 0);
        const auto caption = node_caption(node);
        const bool open = ImGui::TreeNodeEx("##node", flags, "%s", caption.c_str());
        ImGui::SameLine();
        if (ImGui::SmallButton("×")) remove = true;
        if (open) {
            ImGui::TextColored(text_dim, "Имя блока");
            ImGui::SetNextItemWidth(-1.0f);
            if (text_input("##node_name", node.name, 64)) touch();
            if (node.name == "ReachLocation") {
                ImGui::TextColored(text_dim, "Точка срабатывания ReachLocation.");
                if (menu_button("Взять точку с карты", {200.0f, 26.0f})) {
                    picking_location = true;
                    pick_path = path;
                    status = "Кликните по пути на карте для ReachLocation.";
                    status_error = false;
                }
            }
            if (node.name == "SignalOverride") {
                ImGui::TextColored(text_dim, "Сигнал задаётся точкой Position — её можно взять с карты.");
                if (menu_button("Взять сигнал с карты", ImVec2{200.0f, 26.0f})) {
                    picking_signal = true;
                    pick_path = path;
                    status = "Кликните по сигналу на карте маршрута.";
                    status_error = false;
                }
                ImGui::SameLine(0.0f, 6.0f);
                if (menu_button("Вернуть сигнал", ImVec2{150.0f, 26.0f})) {
                    set_node_values(node, "Cancel", {});
                    touch();
                }
                if (menu_button("Открыть", ImVec2{110.0f, 26.0f})) {
                    set_node_values(node, "SignalMode", {"NORMAL"});
                    set_node_values(node, "SetAspect", {"-1", "CLEAR_1"});
                    set_node_values(node, "SetDrawState", {"-1", "-2"});
                    touch();
                }
                ImGui::SameLine(0.0f, 6.0f);
                if (menu_button("Маневровый", ImVec2{130.0f, 26.0f})) {
                    set_node_values(node, "SignalMode", {"SHUNTING"});
                    set_node_values(node, "SetAspect", {"-1", "RESTRICTING"});
                    set_node_values(node, "SetDrawState", {"-1", "-2"});
                    touch();
                }
                ImGui::SameLine(0.0f, 6.0f);
                if (menu_button("Красно-жёлтый", ImVec2{140.0f, 26.0f})) {
                    set_node_values(node, "SignalMode", {"NORMAL"});
                    set_node_values(node, "SetAspect", {"-1", "STOP_AND_PROCEED"});
                    set_node_values(node, "SetDrawState", {"-1", "-2"});
                    touch();
                }
                ImGui::PushTextWrapPos(0.0f);
                ImGui::TextColored(text_dim,
                                   "Открыть — разрешающий CLEAR_1; Маневровый — SHUNTING + RESTRICTING; "
                                   "Красно-жёлтый — запрещающий STOP_AND_PROCEED.");
                ImGui::PopTextWrapPos();
                const formats::ActivityNode* mode_node = nullptr;
                const formats::ActivityNode* aspect_node = nullptr;
                for (const auto& child : node.children) {
                    if (core::fold_case(child.name) == "signalmode") mode_node = &child;
                    if (core::fold_case(child.name) == "setaspect") aspect_node = &child;
                }
                int mode = 0;
                if (mode_node && !mode_node->values.empty()) {
                    const std::string value = core::fold_case(mode_node->values[0]);
                    if (value == "shunting" || value == "shunt") mode = 1;
                    else if (value == "failed") mode = 2;
                    else if (value == "excluded") mode = 3;
                }
                ImGui::SetNextItemWidth(180.0f);
                if (ImGui::Combo("##signal_mode", &mode, "NORMAL\0SHUNTING\0FAILED\0EXCLUDED\0")) {
                    set_node_values(node, "SignalMode",
                                    {mode == 1 ? "SHUNTING" : mode == 2 ? "FAILED" : mode == 3 ? "EXCLUDED" : "NORMAL"});
                    touch();
                }
                const char* aspects[] = {"STOP", "STOP_AND_PROCEED", "RESTRICTING", "APPROACH_1", "APPROACH_2",
                                         "APPROACH_3", "CLEAR_1", "CLEAR_2", "BLOCK_OBSTRUCTED", "FAILED"};
                int aspect = 1;
                if (aspect_node && aspect_node->values.size() > 1) {
                    for (int i = 0; i < 10; ++i)
                        if (aspect_node->values[1] == aspects[i]) aspect = i;
                }
                ImGui::SetNextItemWidth(200.0f);
                if (ImGui::Combo("##signal_aspect", &aspect, aspects, 10)) {
                    set_node_values(node, "SetAspect", {"-1", aspects[aspect]});
                    touch();
                }
            }
            if (node.name == "OnMenuSelect") {
                int menu_id = node.values.empty() ? 0 : std::atoi(node.values[0].c_str());
                int menu_index = -1;
                std::vector<std::string> menus;
                for (std::size_t i = 0; i < document.menus.size(); ++i) {
                    menus.push_back("#" + std::to_string(document.menus[i].id) + " " + document.menus[i].name);
                    if (document.menus[i].id == menu_id) menu_index = static_cast<int>(i);
                }
                ImGui::SetNextItemWidth(-1.0f);
                if (list_combo("##onmenu_menu", menu_index, menus, "нет меню") && menu_index >= 0) {
                    while (node.values.size() < 2) node.values.push_back("0");
                    node.values[0] = std::to_string(document.menus[static_cast<std::size_t>(menu_index)].id);
                    node.values[1] =
                        document.menus[static_cast<std::size_t>(menu_index)].items.empty()
                            ? "0"
                            : std::to_string(document.menus[static_cast<std::size_t>(menu_index)].items.front().id);
                    touch();
                }
                if (menu_index >= 0 && menu_index < static_cast<int>(document.menus.size())) {
                    const auto& menu = document.menus[static_cast<std::size_t>(menu_index)];
                    const int item_id = node.values.size() > 1 ? std::atoi(node.values[1].c_str()) : 0;
                    int item_index = -1;
                    std::vector<std::string> items;
                    for (std::size_t i = 0; i < menu.items.size(); ++i) {
                        items.push_back("#" + std::to_string(menu.items[i].id) + " " + menu.items[i].label);
                        if (menu.items[i].id == item_id) item_index = static_cast<int>(i);
                    }
                    ImGui::SetNextItemWidth(-1.0f);
                    if (list_combo("##onmenu_item", item_index, items, "нет пункта") && item_index >= 0) {
                        node.values[1] = std::to_string(menu.items[static_cast<std::size_t>(item_index)].id);
                        touch();
                    }
                }
            }
            if (node.name == "ShowMessage") {
                const formats::ActivityNode* text_node = nullptr;
                const formats::ActivityNode* title_node = nullptr;
                const formats::ActivityNode* modal_node = nullptr;
                for (const auto& child : node.children) {
                    if (core::fold_case(child.name) == "text") text_node = &child;
                    if (core::fold_case(child.name) == "title") title_node = &child;
                    if (core::fold_case(child.name) == "showmodal") modal_node = &child;
                }
                std::string text = text_node && !text_node->values.empty() ? text_node->values[0] : "";
                std::string title = title_node && !title_node->values.empty() ? title_node->values[0] : "";
                bool modal = modal_node && !modal_node->values.empty() && modal_node->values[0] != "0";
                ImGui::TextColored(text_dim, "Текст");
                ImGui::SetNextItemWidth(-1.0f);
                if (text_input("##msg_text", text, 512)) {
                    set_node_values(node, "Text", {text.c_str()});
                    touch();
                }
                ImGui::TextColored(text_dim, "Заголовок");
                ImGui::SetNextItemWidth(-1.0f);
                if (text_input("##msg_title", title, 128)) {
                    set_node_values(node, "Title", {title.c_str()});
                    touch();
                }
                if (ImGui::Checkbox("Модальное##msg_modal", &modal)) {
                    set_node_values(node, "ShowModal", {modal ? "1" : "0"});
                    touch();
                }
                const auto message_value = [&](const char* name) {
                    for (const auto& child : node.children)
                        if (core::fold_case(child.name) == name)
                            return child.values.empty() ? std::string() : child.values[0];
                    return std::string();
                };
                std::string buttons = message_value("buttons");
                std::string colour = message_value("colour");
                ImGui::TextColored(text_dim, "Кнопки");
                ImGui::SetNextItemWidth(-1.0f);
                if (text_input("##msg_buttons", buttons, 64)) {
                    set_node_values(node, "Buttons", {buttons.c_str()});
                    touch();
                }
                ImGui::TextColored(text_dim, "Цвет");
                ImGui::SetNextItemWidth(-1.0f);
                if (text_input("##msg_colour", colour, 32)) {
                    set_node_values(node, "Colour", {colour.c_str()});
                    touch();
                }
            }
            if (node.name == "CoupleCars" || node.name == "UncoupleCars" || node.name == "WagonState" ||
                node.name == "ModifyWagons") {
                const int default_service = path.rfind("global", 0) == 0 ? -1 : -2;
                if (node.name == "CoupleCars") {
                    ImGui::TextColored(text_dim, "Сцепка: состав и состав, с которым сцепляемся.");
                    draw_train_reference(node, "TrainID", path + "_train", default_service);
                    draw_train_reference(node, "ConjTrainID", path + "_conj", default_service);
                    auto& direction = ensure_node_child(node, "Direction", {"0"});
                    int side = direction.values.empty() ? 0 : std::atoi(direction.values[0].c_str());
                    ImGui::TextColored(text_dim, "Сторона состава (Direction)");
                    ImGui::SetNextItemWidth(220.0f);
                    if (ImGui::Combo(("##" + path + "_direction").c_str(), &side, "0 — по умолчанию\0"
                                                                                 "1 — другая сторона\0")) {
                        direction.values.assign(1, std::to_string(side));
                        touch();
                    }
                    bool valves = node_present(node, "OpenValves");
                    if (ImGui::Checkbox(("Открыть концевые краны##" + path).c_str(), &valves)) {
                        set_node_present(node, "OpenValves", valves);
                        touch();
                    }
                } else if (node.name == "UncoupleCars") {
                    ImGui::TextColored(text_dim, "Отцепка: какие вагоны отцепить и что сделать с кранами.");
                    draw_train_reference(node, "TrainID", path + "_train", default_service);
                    auto& range = ensure_node_child(node, "WagonRange", {"1", "1"});
                    while (range.values.size() < 2) range.values.push_back("0");
                    int first = std::atoi(range.values[0].c_str());
                    int last = std::atoi(range.values[1].c_str());
                    ImGui::TextColored(text_dim, "Диапазон вагонов (StartNum EndNum, -1 — крайний)");
                    ImGui::SetNextItemWidth(110.0f);
                    if (ImGui::DragInt(("##" + path + "_range_first").c_str(), &first, 0.2f, -1, 999)) {
                        range.values[0] = std::to_string(first);
                        touch();
                    }
                    ImGui::SameLine(0.0f, 8.0f);
                    ImGui::SetNextItemWidth(110.0f);
                    if (ImGui::DragInt(("##" + path + "_range_last").c_str(), &last, 0.2f, -1, 999)) {
                        range.values[1] = std::to_string(last);
                        touch();
                    }
                    draw_wagon_list(node, path);
                    bool shut = node_present(node, "ShutValves");
                    if (ImGui::Checkbox(("Закрыть краны##" + path).c_str(), &shut)) {
                        set_node_present(node, "ShutValves", shut);
                        touch();
                    }
                    ImGui::SameLine();
                    bool lock = node_present(node, "LockCouplings");
                    if (ImGui::Checkbox(("Закрыть замки##" + path).c_str(), &lock)) {
                        set_node_present(node, "LockCouplings", lock);
                        touch();
                    }
                    ImGui::SameLine();
                    bool prevent = node_present(node, "PreventRecoupling");
                    if (ImGui::Checkbox(("Не сцеплять обратно##" + path).c_str(), &prevent)) {
                        set_node_present(node, "PreventRecoupling", prevent);
                        touch();
                    }
                } else if (node.name == "WagonState") {
                    ImGui::TextColored(text_dim, "Состояние вагона: проверяется в условии события.");
                    draw_train_reference(node, "TrainID", path + "_train", default_service);
                    draw_wagon_id(node, path);
                    auto& number = ensure_node_child(node, "WagonNum", {"0"});
                    int wagon = number.values.empty() ? 0 : std::atoi(number.values[0].c_str());
                    ImGui::TextColored(text_dim, "Номер вагона (WagonNum, 0 — не задан)");
                    ImGui::SetNextItemWidth(140.0f);
                    if (ImGui::DragInt(("##" + path + "_wagon_num").c_str(), &wagon, 0.2f, 0, 999)) {
                        number.values.assign(1, std::to_string(wagon));
                        touch();
                    }
                    bool all = node_present(node, "All");
                    if (ImGui::Checkbox(("Все вагоны (All)##" + path).c_str(), &all)) {
                        set_node_present(node, "All", all);
                        if (all) set_node_present(node, "Any", false);
                        touch();
                    }
                    ImGui::SameLine();
                    bool any = node_present(node, "Any");
                    if (ImGui::Checkbox(("Любой вагон (Any)##" + path).c_str(), &any)) {
                        set_node_present(node, "Any", any);
                        if (any) set_node_present(node, "All", false);
                        touch();
                    }
                    ImGui::TextColored(text_dim, "Проверки Equal / Above / Below и другие — блоками ниже.");
                } else {
                    ImGui::TextColored(text_dim, "Быстрые настройки первой WagonGroup; остальные группы правятся ниже.");
                    const auto group = [&]() -> formats::ActivityNode& {
                        auto& parameters = ensure_node_child(node, "WagonParameters");
                        for (auto& child : parameters.children)
                            if (core::fold_case(child.name) == "wagongroup") return child;
                        parameters.children.push_back(formats::ActivityNode{"WagonGroup", {}, {}});
                        return parameters.children.back();
                    };
                    const auto set_valves = [&](const char* name) {
                        auto& wagon_group = group();
                        wagon_group.children.erase(
                            std::remove_if(wagon_group.children.begin(), wagon_group.children.end(),
                                           [](const formats::ActivityNode& child) {
                                               const auto key = core::fold_case(child.name);
                                               return key == "closeendvalves" || key == "openendvalves";
                                           }),
                            wagon_group.children.end());
                        wagon_group.children.push_back(formats::ActivityNode{name, {"3"}, {}});
                        touch();
                    };
                    if (menu_button("Закрыть концевые краны", {200.0f, 26.0f})) set_valves("CloseEndValves");
                    ImGui::SameLine(0.0f, 6.0f);
                    if (menu_button("Открыть концевые краны", {200.0f, 26.0f})) set_valves("OpenEndValves");
                }
            }
            if (node.name == "OnActivationLevel") {
                std::string threshold = "1";
                bool above = false;
                for (const auto& child : node.children) {
                    if (core::fold_case(child.name) == "whenabove") {
                        above = true;
                        if (!child.values.empty()) threshold = child.values[0];
                    } else if (core::fold_case(child.name) == "whenbelow") {
                        above = false;
                        if (!child.values.empty()) threshold = child.values[0];
                    }
                }
                const auto rewrite = [&]() {
                    node.children.erase(std::remove_if(node.children.begin(), node.children.end(),
                                                       [](const formats::ActivityNode& child) {
                                                           const auto name = core::fold_case(child.name);
                                                           return name == "whenabove" || name == "whenbelow";
                                                       }),
                                        node.children.end());
                    node.children.push_back({above ? "WhenAbove" : "WhenBelow", {threshold}, {}});
                    touch();
                };
                int mode = above ? 0 : 1;
                ImGui::SetNextItemWidth(160.0f);
                if (ImGui::Combo("##onlevel_mode", &mode, "WhenAbove\0WhenBelow\0")) {
                    above = mode == 0;
                    rewrite();
                }
                ImGui::SetNextItemWidth(100.0f);
                if (text_input("##onlevel_value", threshold, 32)) rewrite();
            }
            int erase_value = -1;
            for (std::size_t i = 0; i < node.values.size(); ++i) {
                ImGui::PushID(static_cast<int>(i));
                ImGui::SetNextItemWidth(-44.0f);
                if (text_input("##value", node.values[i], 256)) touch();
                ImGui::SameLine();
                if (ImGui::SmallButton("×")) erase_value = static_cast<int>(i);
                ImGui::PopID();
            }
            if (erase_value >= 0) {
                node.values.erase(node.values.begin() + erase_value);
                touch();
            }
            if (ImGui::SmallButton("+ значение")) {
                node.values.emplace_back();
                touch();
            }
            std::vector<int> erase_children;
            for (std::size_t i = 0; i < node.children.size(); ++i) {
                if (draw_node(node.children[i], path + "/" + std::to_string(i))) erase_children.push_back(static_cast<int>(i));
            }
            for (auto it = erase_children.rbegin(); it != erase_children.rend(); ++it) {
                node.children.erase(node.children.begin() + *it);
                touch();
            }
            if (ImGui::SmallButton("+ дочерний блок")) {
                formats::ActivityNode child;
                child.name = "Text";
                node.children.push_back(std::move(child));
                touch();
            }
            ImGui::TreePop();
        }
        ImGui::PopID();
        return remove;
    }

    void draw_node_list(std::vector<formats::ActivityNode>& nodes, const std::string& id, const char* button,
                        const char* const* names, const int count) {
        std::vector<int> erase;
        for (std::size_t i = 0; i < nodes.size(); ++i) {
            if (draw_node(nodes[i], id + "/" + std::to_string(i))) erase.push_back(static_cast<int>(i));
        }
        for (auto it = erase.rbegin(); it != erase.rend(); ++it) {
            nodes.erase(nodes.begin() + *it);
            touch();
        }
        ImGui::PushID(id.c_str());
        if (menu_button(button, ImVec2{150.0f, 28.0f})) ImGui::OpenPopup("##add_node");
        if (ImGui::BeginPopup("##add_node")) {
            for (int i = 0; i < count; ++i) {
                if (ImGui::Selectable(names[i])) {
                    nodes.emplace_back();
                    nodes.back().name = names[i];
                    touch();
                }
            }
            ImGui::Separator();
            if (ImGui::Selectable("Другой блок…")) {
                nodes.emplace_back();
                touch();
            }
            ImGui::EndPopup();
        }
        ImGui::PopID();
    }

    // Ready-made events for the scenarios' usual jobs: menus and signals.
    void add_event_template(std::vector<formats::ActivityEvent>& events, int& selected, const int kind) {
        formats::ActivityEvent event;
        event.id = 0;
        for (const auto& other : events) event.id = std::max(event.id, other.id);
        ++event.id;
        event.activation_level = 1;
        event.enabled = true;
        const int menu_id = document.menus.empty() ? 1 : document.menus.front().id;
        const int item_id = document.menus.empty() || document.menus.front().items.empty()
                                ? 1
                                : document.menus.front().items.front().id;
        int default_service = -1;
        int default_train = -1;
        for (const auto& service : document.services) {
            if (service.trains.empty()) continue;
            default_service = static_cast<int>(service.id);
            default_train = static_cast<int>(service.trains.front().id);
            break;
        }
        switch (kind) {
        case 1: // Show a menu: the DSP/DNC talks begin here.
            event.conditions.push_back(formats::ActivityNode{"OnStart", {}, {}});
            event.outcomes.push_back(
                formats::ActivityNode{"ShowActivityMenu", {std::to_string(menu_id)}, {}});
            break;
        case 2: { // The player picked an item: answer with a message.
            event.conditions.push_back(
                formats::ActivityNode{"OnMenuSelect", {std::to_string(menu_id), std::to_string(item_id)}, {}});
            formats::ActivityNode message{"ShowMessage", {}, {}};
            message.children.push_back(formats::ActivityNode{"Text", {"Ответ дежурного."}, {}});
            message.children.push_back(formats::ActivityNode{"Title", {"ДСП"}, {}});
            event.outcomes.push_back(std::move(message));
            break;
        }
        case 3: { // Open the signal the player's route needs.
            event.conditions.push_back(formats::ActivityNode{"OnStart", {}, {}});
            formats::ActivityNode signal{"SignalOverride", {}, {}};
            signal.children.push_back(formats::ActivityNode{"SetAspect", {"-1", "CLEAR_1"}, {}});
            signal.children.push_back(formats::ActivityNode{"SetDrawState", {"-1", "-2"}, {}});
            event.outcomes.push_back(std::move(signal));
            break;
        }
        case 4: { // Return the signal to its own logic.
            event.conditions.push_back(formats::ActivityNode{"OnStart", {}, {}});
            formats::ActivityNode signal{"SignalOverride", {}, {}};
            signal.children.push_back(formats::ActivityNode{"Cancel", {}, {}});
            event.outcomes.push_back(std::move(signal));
            break;
        }
        case 5: { // A shunting signal: SHUNTING + RESTRICTING.
            event.conditions.push_back(formats::ActivityNode{"OnStart", {}, {}});
            formats::ActivityNode signal{"SignalOverride", {}, {}};
            signal.children.push_back(formats::ActivityNode{"SignalMode", {"SHUNTING"}, {}});
            signal.children.push_back(formats::ActivityNode{"SetAspect", {"-1", "RESTRICTING"}, {}});
            signal.children.push_back(formats::ActivityNode{"SetDrawState", {"-1", "-2"}, {}});
            event.outcomes.push_back(std::move(signal));
            break;
        }
        case 6: { // The red ground signal with the red-yellow cab order.
            event.conditions.push_back(formats::ActivityNode{"OnStart", {}, {}});
            formats::ActivityNode signal{"SignalOverride", {}, {}};
            signal.children.push_back(formats::ActivityNode{"SignalMode", {"NORMAL"}, {}});
            signal.children.push_back(formats::ActivityNode{"SetAspect", {"-1", "STOP_AND_PROCEED"}, {}});
            signal.children.push_back(formats::ActivityNode{"SetDrawState", {"-1", "-2"}, {}});
            event.outcomes.push_back(std::move(signal));
            break;
        }
        case 7: { // Coupling: the other train is named explicitly.
            formats::ActivityNode couple{"CoupleCars", {}, {}};
            couple.children.push_back(formats::ActivityNode{"TrainID", {"-2", "-2"}, {}});
            couple.children.push_back(formats::ActivityNode{
                "ConjTrainID", {std::to_string(default_service), std::to_string(default_train)}, {}});
            couple.children.push_back(formats::ActivityNode{"Direction", {"0"}, {}});
            event.conditions.push_back(std::move(couple));
            formats::ActivityNode message{"ShowMessage", {}, {}};
            message.children.push_back(formats::ActivityNode{"Text", {"Сцепка выполнена."}, {}});
            message.children.push_back(formats::ActivityNode{"Title", {"Сцепка"}, {}});
            event.outcomes.push_back(std::move(message));
            break;
        }
        case 8: { // Uncoupling: the first car of the train by default.
            formats::ActivityNode uncouple{"UncoupleCars", {}, {}};
            uncouple.children.push_back(formats::ActivityNode{"TrainID", {"-2", "-2"}, {}});
            uncouple.children.push_back(formats::ActivityNode{"WagonRange", {"1", "1"}, {}});
            event.conditions.push_back(std::move(uncouple));
            formats::ActivityNode message{"ShowMessage", {}, {}};
            message.children.push_back(formats::ActivityNode{"Text", {"Вагоны отцеплены."}, {}});
            message.children.push_back(formats::ActivityNode{"Title", {"Отцепка"}, {}});
            event.outcomes.push_back(std::move(message));
            break;
        }
        case 9: { // A car's state changed: the checks are added below the block.
            formats::ActivityNode state{"WagonState", {}, {}};
            state.children.push_back(formats::ActivityNode{"TrainID", {"-2", "-2"}, {}});
            state.children.push_back(formats::ActivityNode{"WagonNum", {"0"}, {}});
            event.conditions.push_back(std::move(state));
            formats::ActivityNode message{"ShowMessage", {}, {}};
            message.children.push_back(formats::ActivityNode{"Text", {"Состояние вагона изменилось."}, {}});
            message.children.push_back(formats::ActivityNode{"Title", {"Вагон"}, {}});
            event.outcomes.push_back(std::move(message));
            break;
        }
        default:
            event.conditions.push_back(formats::ActivityNode{"OnStart", {}, {}});
            event.outcomes.push_back(formats::ActivityNode{"ShowMessage", {}, {}});
            break;
        }
        events.push_back(std::move(event));
        selected = static_cast<int>(events.size()) - 1;
        touch();
    }

    void draw_event_block(std::vector<formats::ActivityEvent>& events, int& selected, const std::string& id) {
        const float list_height = std::min(150.0f, std::max(54.0f, static_cast<float>(events.size()) * 27.0f + 4.0f));
        const std::string list_id = "##" + id + "_events";
        ImGui::BeginChild(list_id.c_str(), ImVec2{0.0f, list_height}, ImGuiChildFlags_Borders, ImGuiWindowFlags_None);
        for (std::size_t i = 0; i < events.size(); ++i) {
            const auto& event = events[i];
            const auto condition = event.conditions.empty() ? std::string("—") : node_caption(event.conditions.front());
            const auto outcome = event.outcomes.empty() ? std::string("—") : node_caption(event.outcomes.front());
            char text[512];
            std::snprintf(text, sizeof(text), "%u  %s → %s%s", event.id, condition.c_str(), outcome.c_str(),
                          event.enabled ? "" : "  (выкл)");
            ImGui::PushID(static_cast<int>(i));
            if (ImGui::Selectable(text, static_cast<int>(i) == selected, ImGuiSelectableFlags_None, ImVec2{0.0f, 25.0f}))
                selected = static_cast<int>(i);
            ImGui::PopID();
        }
        if (events.empty()) ImGui::TextColored(text_dim, "Событий нет.");
        ImGui::EndChild();

        if (selected < 0 || static_cast<std::size_t>(selected) >= events.size()) selected = events.empty() ? -1 : 0;
        ImGui::BeginDisabled(events.empty());
        if (menu_button("Удалить событие", ImVec2{140.0f, 28.0f})) {
            events.erase(events.begin() + selected);
            selected = events.empty() ? -1 : std::min(selected, static_cast<int>(events.size()) - 1);
            touch();
        }
        ImGui::EndDisabled();
        ImGui::SameLine(0.0f, 6.0f);
        const std::string template_popup = "##event_template_" + id;
        if (menu_button("+ Событие", ImVec2{116.0f, 28.0f})) ImGui::OpenPopup(template_popup.c_str());
        if (ImGui::BeginPopup(template_popup.c_str())) {
            if (ImGui::Selectable("Пустое событие (OnStart → ShowMessage)")) {
                add_event_template(events, selected, 0);
                ImGui::CloseCurrentPopup();
            }
            if (ImGui::Selectable("Переговоры: показать меню ДСП")) {
                add_event_template(events, selected, 1);
                ImGui::CloseCurrentPopup();
            }
            if (ImGui::Selectable("Переговоры: ответ на пункт меню")) {
                add_event_template(events, selected, 2);
                ImGui::CloseCurrentPopup();
            }
            ImGui::Separator();
            if (ImGui::Selectable("Открыть сигнал (CLEAR_1)")) {
                add_event_template(events, selected, 3);
                ImGui::CloseCurrentPopup();
            }
            if (ImGui::Selectable("Маневровый (SHUNTING + RESTRICTING)")) {
                add_event_template(events, selected, 5);
                ImGui::CloseCurrentPopup();
            }
            if (ImGui::Selectable("Красно-жёлтый (STOP_AND_PROCEED)")) {
                add_event_template(events, selected, 6);
                ImGui::CloseCurrentPopup();
            }
            if (ImGui::Selectable("Вернуть сигнал (Cancel)")) {
                add_event_template(events, selected, 4);
                ImGui::CloseCurrentPopup();
            }
            ImGui::Separator();
            if (ImGui::Selectable("Сцепка с составом (CoupleCars)")) {
                add_event_template(events, selected, 7);
                ImGui::CloseCurrentPopup();
            }
            if (ImGui::Selectable("Отцепка вагонов (UncoupleCars)")) {
                add_event_template(events, selected, 8);
                ImGui::CloseCurrentPopup();
            }
            if (ImGui::Selectable("Состояние вагона (WagonState)")) {
                add_event_template(events, selected, 9);
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }
        if (selected < 0) return;

        auto& event = events[static_cast<std::size_t>(selected)];
        ImGui::Dummy(ImVec2{0.0f, 4.0f});
        if (ImGui::BeginTable(("##" + id + "_event_grid").c_str(), 2, ImGuiTableFlags_SizingStretchSame)) {
            ImGui::TableNextColumn();
            ImGui::TextColored(text_dim, "ID");
            int event_id = static_cast<int>(event.id);
            ImGui::SetNextItemWidth(-1.0f);
            if (ImGui::DragInt(("##" + id + "_event_id").c_str(), &event_id, 0.2f, 1, 9999)) {
                event.id = static_cast<std::uint32_t>(std::max(1, event_id));
                touch();
            }
            ImGui::TableNextColumn();
            ImGui::TextColored(text_dim, "Уровень (ActivationLevel)");
            int level = event.activation_level;
            ImGui::SetNextItemWidth(-1.0f);
            if (ImGui::DragInt(("##" + id + "_event_level").c_str(), &level, 0.2f, 0, 99)) {
                event.activation_level = std::max(0, level);
                touch();
            }
            ImGui::EndTable();
        }
        if (ImGui::Checkbox(("Включено##" + id).c_str(), &event.enabled)) touch();
        ImGui::SameLine();
        if (ImGui::Checkbox(("Постоянное##" + id).c_str(), &event.permanent)) touch();

        ImGui::Dummy(ImVec2{0.0f, 2.0f});
        ImGui::TextColored(text_grey, "Условия (Action)");
        draw_node_list(event.conditions, id + "_conditions", "+ условие", condition_names.data(),
                       static_cast<int>(condition_names.size()));
        ImGui::Dummy(ImVec2{0.0f, 2.0f});
        ImGui::TextColored(text_grey, "Результаты (Outcome)");
        draw_node_list(event.outcomes, id + "_outcomes", "+ результат", outcome_names.data(),
                       static_cast<int>(outcome_names.size()));

        const int continuation_service = id == "global" ? -1 : -2;
        const auto add_continuation = [&](const char* name, const std::uint32_t target, const char* extra) {
            formats::ActivityNode node;
            node.name = name;
            node.values = {std::to_string(continuation_service), std::to_string(target)};
            if (extra) node.values.push_back(extra);
            event.outcomes.push_back(std::move(node));
            touch();
        };
        ImGui::Dummy(ImVec2{0.0f, 2.0f});
        ImGui::TextColored(text_grey, "Продолжение");
        ImGui::SameLine(0.0f, 8.0f);
        const std::string continuation_popup = "##continuation_" + id;
        if (menu_button("+ Продолжение…", {160.0f, 26.0f})) ImGui::OpenPopup(continuation_popup.c_str());
        if (ImGui::BeginPopup(continuation_popup.c_str())) {
            bool any_target = false;
            for (auto& target : events) {
                if (&target == &event) continue;
                any_target = true;
                const auto caption = target.conditions.empty() ? std::string("—") : node_caption(target.conditions.front());
                const std::string label = std::to_string(target.id) + "  " + caption + "###target" +
                                          std::to_string(target.id);
                if (ImGui::BeginMenu(label.c_str())) {
                    if (ImGui::Selectable("Включить (EnableEvent)")) add_continuation("EnableEvent", target.id, nullptr);
                    if (ImGui::Selectable("Выключить (DisableEvent)")) add_continuation("DisableEvent", target.id, nullptr);
                    if (ImGui::Selectable("Активировать (ActivateEvent)")) add_continuation("ActivateEvent", target.id, nullptr);
                    if (ImGui::Selectable("Уровень +1 (IncreaseActivationLevel)"))
                        add_continuation("IncreaseActivationLevel", target.id, "1");
                    if (ImGui::Selectable("Уровень −1 (IncreaseActivationLevel)"))
                        add_continuation("IncreaseActivationLevel", target.id, "-1");
                    if (ImGui::Selectable("Завершить (SetEventCompletion)"))
                        add_continuation("SetEventCompletion", target.id, "1");
                    ImGui::EndMenu();
                }
            }
            if (!any_target) ImGui::TextDisabled("Других событий в этом списке нет.");
            ImGui::EndPopup();
        }
        ImGui::SameLine(0.0f, 8.0f);
        ImGui::TextColored(text_dim, "включить или выключить событие этого списка");
    }

    // Events for every scheduled stop: the train reaching the platform shows
    // a message. Existing ReachLocation events at the same point are kept.
    void generate_schedule_events(formats::ActivityService& service) {
        if (!network) {
            status = "Путевая сеть не загружена — события не создать.";
            status_error = true;
            return;
        }
        int added = 0;
        for (const auto& train : service.trains) {
            for (const auto& stop : train.schedule) {
                if (trim(stop.station).empty()) continue;
                const formats::TrackItem* platform = nullptr;
                for (const auto& item : network->database().items) {
                    if (item.kind != formats::TrackItemKind::platform || !item.has_position) continue;
                    if (core::fold_case(item.station) == core::fold_case(stop.station)) {
                        platform = &item;
                        break;
                    }
                }
                if (!platform) continue;
                const std::array<std::string, 5> point{std::to_string(platform->tile_x), std::to_string(platform->tile_z),
                                                       point_number(platform->x), point_number(platform->y),
                                                       point_number(platform->z)};
                bool exists = false;
                for (const auto& event : service.events) {
                    for (const auto& condition : event.conditions) {
                        if (core::fold_case(condition.name) != "reachlocation") continue;
                        for (const auto& child : condition.children) {
                            if (core::fold_case(child.name) != "location" || child.values.size() < 5) continue;
                            bool same = true;
                            for (std::size_t k = 0; k < 5 && same; ++k) same = child.values[k] == point[k];
                            if (same) exists = true;
                        }
                    }
                }
                if (exists) continue;

                formats::ActivityEvent event;
                event.id = 0;
                for (const auto& other : service.events) event.id = std::max(event.id, other.id);
                ++event.id;
                event.activation_level = 1;
                event.enabled = true;

                formats::ActivityNode location;
                location.name = "Location";
                location.values.assign(point.begin(), point.end());
                formats::ActivityNode condition;
                condition.name = "ReachLocation";
                condition.children.push_back(std::move(location));
                condition.children.push_back(formats::ActivityNode{"Radius", {"20"}, {}});
                event.conditions.push_back(std::move(condition));

                formats::ActivityNode text;
                text.name = "Text";
                text.values.push_back("Прибытие: " + stop.station);
                formats::ActivityNode title;
                title.name = "Title";
                title.values.push_back(service.name);
                formats::ActivityNode message;
                message.name = "ShowMessage";
                message.children.push_back(std::move(text));
                message.children.push_back(std::move(title));
                event.outcomes.push_back(std::move(message));

                const formats::TrackItem* signal = nullptr;
                double best = 500.0 * 500.0;
                for (const auto& item : network->database().items) {
                    if (item.kind != formats::TrackItemKind::signal || !item.has_position) continue;
                    const double dx =
                        (static_cast<double>(item.tile_x) - platform->tile_x) * 2048.0 + (item.x - platform->x);
                    const double dz =
                        (static_cast<double>(item.tile_z) - platform->tile_z) * 2048.0 + (item.z - platform->z);
                    const double d2 = dx * dx + dz * dz;
                    if (d2 < best) {
                        best = d2;
                        signal = &item;
                    }
                }
                if (signal) {
                    formats::ActivityNode position;
                    position.name = "Position";
                    position.values = {std::to_string(signal->tile_x), std::to_string(signal->tile_z),
                                       point_number(signal->x), point_number(signal->y), point_number(signal->z)};
                    formats::ActivityNode override;
                    override.name = "SignalOverride";
                    override.children.push_back(std::move(position));
                    override.children.push_back(formats::ActivityNode{"SignalMode", {"NORMAL"}, {}});
                    override.children.push_back(formats::ActivityNode{"SetAspect", {"-1", "CLEAR_1"}, {}});
                    override.children.push_back(formats::ActivityNode{"SetDrawState", {"-1", "-2"}, {}});
                    event.outcomes.push_back(std::move(override));
                }

                service.events.push_back(std::move(event));
                ++added;
            }
        }
        if (added > 0) {
            selected_service_event = static_cast<int>(service.events.size()) - 1;
            touch();
            status = "Добавлено событий прибытия: " + std::to_string(added) + ".";
            status_error = false;
        } else {
            status = "Новых событий нет: остановки не найдены или события уже созданы.";
            status_error = true;
        }
    }

    void draw_events() {
        section("События сценария (GlobalEvents)");
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextColored(text_dim,
                           "SignalOverride открывает сигналы, ShowActivityMenu и OnMenuSelect ведут переговоры с ДСП/ДНЦ.");
        ImGui::PopTextWrapPos();
        ImGui::PushID("global_events");
        draw_event_block(document.global_events, selected_global_event, "global");
        ImGui::PopID();
        if (auto* service = selected_service_ptr()) {
            section("События службы (ServiceEvents)");
            if (menu_button("Сгенерировать из расписания", {220.0f, 26.0f})) generate_schedule_events(*service);
            ImGui::SameLine();
            ImGui::TextColored(text_dim, "прибытие на остановки");
            ImGui::PushID("service_events");
            draw_event_block(service->events, selected_service_event, "service");
            ImGui::PopID();
        }
    }

    void draw_menus() {
        section("Меню F8 и переговоры (ActivityMenus)");
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextColored(text_dim,
                           "Пункты меню — переговоры с ДСП/ДНЦ. ShowActivityMenu открывает меню, выбор ловит условие "
                           "OnMenuSelect, ответы показывают ShowMessage/PostMessage.");
        ImGui::PopTextWrapPos();
        const float list_height = std::min(120.0f, std::max(52.0f, static_cast<float>(document.menus.size()) * 30.0f + 4.0f));
        ImGui::BeginChild("##menu_list", ImVec2{0.0f, list_height}, ImGuiChildFlags_Borders, ImGuiWindowFlags_None);
        for (std::size_t i = 0; i < document.menus.size(); ++i) {
            const auto& menu = document.menus[i];
            ImGui::PushID(static_cast<int>(i));
            char text[256];
            std::snprintf(text, sizeof(text), "%d  %s%s", menu.id, menu.name.c_str(), menu.main ? "  [главное]" : "");
            if (ImGui::Selectable(text, static_cast<int>(i) == selected_menu, ImGuiSelectableFlags_None, ImVec2{0.0f, 25.0f}))
                selected_menu = static_cast<int>(i);
            ImGui::PopID();
        }
        if (document.menus.empty()) ImGui::TextColored(text_dim, "Меню пока нет.");
        ImGui::EndChild();

        if (selected_menu < 0 || static_cast<std::size_t>(selected_menu) >= document.menus.size())
            selected_menu = document.menus.empty() ? -1 : 0;
        ImGui::BeginDisabled(document.menus.empty());
        if (menu_button("Удалить меню", ImVec2{130.0f, 28.0f})) {
            document.menus.erase(document.menus.begin() + selected_menu);
            selected_menu = document.menus.empty() ? -1 : std::min(selected_menu, static_cast<int>(document.menus.size()) - 1);
            touch();
        }
        ImGui::EndDisabled();
        ImGui::SameLine(0.0f, 6.0f);
        if (menu_button("+ Меню", ImVec2{110.0f, 28.0f})) {
            formats::ActivityMenu menu;
            menu.id = 1;
            for (const auto& other : document.menus) menu.id = std::max(menu.id, other.id + 1);
            menu.name = "Меню ДСП";
            document.menus.push_back(std::move(menu));
            selected_menu = static_cast<int>(document.menus.size()) - 1;
            touch();
        }
        if (selected_menu < 0) return;

        auto& menu = document.menus[static_cast<std::size_t>(selected_menu)];
        ImGui::Dummy(ImVec2{0.0f, 4.0f});
        if (ImGui::BeginTable("##menu_grid", 2, ImGuiTableFlags_SizingStretchSame)) {
            ImGui::TableNextColumn();
            ImGui::TextColored(text_dim, "MenuID");
            int id = menu.id;
            ImGui::SetNextItemWidth(-1.0f);
            if (ImGui::DragInt("##menu_id", &id, 0.2f, 1, 9999)) {
                menu.id = std::max(1, id);
                touch();
            }
            ImGui::TableNextColumn();
            ImGui::TextColored(text_dim, "Название");
            ImGui::SetNextItemWidth(-1.0f);
            if (text_input("##menu_name", menu.name, 96)) touch();
            ImGui::EndTable();
        }
        if (ImGui::Checkbox("Главное меню (MainActivityMenu)", &menu.main)) touch();

        ImGui::TextColored(text_dim, "Пункты меню");
        int erase_item = -1;
        for (std::size_t i = 0; i < menu.items.size(); ++i) {
            auto& item = menu.items[i];
            ImGui::PushID(static_cast<int>(i));
            ImGui::SetNextItemWidth(-132.0f);
            if (text_input("##item_label", item.label, 96)) touch();
            ImGui::SameLine();
            ImGui::SetNextItemWidth(54.0f);
            int item_id = item.id;
            if (ImGui::DragInt("##item_id", &item_id, 0.2f, 1, 9999)) {
                item.id = std::max(1, item_id);
                touch();
            }
            ImGui::SameLine();
            if (ImGui::Checkbox("вкл", &item.enabled)) touch();
            ImGui::SameLine();
            if (ImGui::Checkbox("вид", &item.visible)) touch();
            ImGui::SameLine();
            if (ImGui::SmallButton("×")) erase_item = static_cast<int>(i);
            ImGui::PopID();
        }
        if (erase_item >= 0) {
            menu.items.erase(menu.items.begin() + erase_item);
            touch();
        }
        if (menu_button("+ Пункт", ImVec2{100.0f, 26.0f})) {
            formats::ActivityMenuItem item;
            item.id = 1;
            for (const auto& other : menu.items) item.id = std::max(item.id, other.id + 1);
            item.label = "Пункт";
            menu.items.push_back(std::move(item));
            touch();
        }
    }

    void draw_centre(const ImVec2 display, const float top, const float height, const float width) {
        if (!panel_begin("##scenario_centre", ImVec2{width, height}, 16.0f, true)) {
            panel_end();
            return;
        }
        if (!has_document) {
            ImGui::Dummy(ImVec2{0.0f, 20.0f});
            ImGui::TextColored(text_dim, "Выберите сценарий слева или создайте новый.");
            ImGui::Dummy(ImVec2{0.0f, 10.0f});
            ImGui::TextColored(text_grey, "Быстрый старт");
            ImGui::TextColored(text_dim, "1. Выберите маршрут слева.");
            ImGui::TextColored(text_dim, "2. Нажмите «Новый сценарий».");
            ImGui::TextColored(text_dim, "3. Поставьте поезд на карту внизу и нажмите «Сохранить».");
            panel_end();
            return;
        }
        draw_scenario_fields();
        draw_services();
        draw_service_fields();
        draw_trains();
        draw_schedule();
        draw_events();
        draw_menus();
        panel_end();
        (void)display;
        (void)top;
    }

    void draw_player_and_rules() {
        section("Старт игрока на карте");
        bool has_position = document.player_position.has_value();
        if (ImGui::Checkbox("PlayerStartsInTile", &has_position)) {
            if (has_position) {
                if (const auto* train = selected_train_ptr(); train && train->start)
                    document.player_position = *train->start;
                else
                    document.player_position = formats::ActivityPoint{};
            } else {
                document.player_position.reset();
            }
            touch();
        }
        if (document.player_position) {
            const auto& point = *document.player_position;
            ImGui::TextColored(text_dim, "Точка: %d %d  %.1f %.1f %.1f", point.tile_x, point.tile_z, point.x,
                               point.y, point.z);
            if (menu_button("Взять с карты", {140.0f, 26.0f})) {
                picking_player = true;
                status = "Кликните точку старта игрока на карте.";
                status_error = false;
            }
            ImGui::SameLine(0.0f, 6.0f);
            if (menu_button("Сбросить", {90.0f, 26.0f})) {
                document.player_position.reset();
                touch();
            }
        }
        section("Игрок в поезде");
        bool has_player = document.player_train.has_value();
        if (ImGui::Checkbox("PlayerStartsInTrain", &has_player)) {
            if (has_player) {
                formats::Activity::PlayerTrain player;
                if (!document.services.empty()) {
                    player.service = document.services.front().id;
                    if (!document.services.front().trains.empty()) player.train = document.services.front().trains.front().id;
                }
                player.area = "CABIN";
                document.player_train = player;
            } else {
                document.player_train.reset();
            }
            touch();
        }
        if (document.player_train) {
            std::vector<std::string> labels;
            int service_index = -1;
            for (std::size_t i = 0; i < document.services.size(); ++i) {
                labels.push_back("#" + std::to_string(document.services[i].id) + " " + document.services[i].name);
                if (document.services[i].id == document.player_train->service) service_index = static_cast<int>(i);
            }
            ImGui::TextColored(text_dim, "Служба");
            ImGui::SetNextItemWidth(-1.0f);
            if (list_combo("##player_service", service_index, labels) && service_index >= 0) {
                document.player_train->service = document.services[static_cast<std::size_t>(service_index)].id;
                touch();
            }
            std::vector<std::string> trains;
            int train_index = -1;
            const auto* service = document.service(document.player_train->service);
            if (service)
                for (std::size_t i = 0; i < service->trains.size(); ++i) {
                    trains.push_back("#" + std::to_string(service->trains[i].id));
                    if (service->trains[i].id == document.player_train->train) train_index = static_cast<int>(i);
                }
            ImGui::TextColored(text_dim, "Поезд");
            ImGui::SetNextItemWidth(-1.0f);
            if (list_combo("##player_train", train_index, trains) && service && train_index >= 0) {
                document.player_train->train = service->trains[static_cast<std::size_t>(train_index)].id;
                touch();
            }
            int wagon = static_cast<int>(document.player_train->wagon);
            ImGui::TextColored(text_dim, "Вагон (с 0)");
            ImGui::SetNextItemWidth(90.0f);
            if (ImGui::DragInt("##player_wagon", &wagon, 0.1f, 0, 99)) {
                document.player_train->wagon = static_cast<std::uint32_t>(std::max(0, wagon));
                touch();
            }
            ImGui::TextColored(text_dim, "Место (CABIN)");
            ImGui::SetNextItemWidth(-1.0f);
            if (text_input("##player_area", document.player_train->area, 32)) touch();
        }

        section("Правила отказа");
        const char* tri[] = {"по умолчанию", "да", "нет"};
        const auto rule = [&](const char* label, std::optional<bool>& flag) {
            int value = !flag ? 0 : (*flag ? 1 : 2);
            ImGui::TextColored(text_dim, "%s", label);
            ImGui::SetNextItemWidth(-1.0f);
            if (ImGui::Combo((std::string("##rule_") + label).c_str(), &value, tri, 3)) {
                if (value == 0) flag.reset();
                else flag = value == 1;
                touch();
            }
        };
        rule("Сход с рельсов", document.fail_on_derail);
        rule("Разрыв сцепки", document.fail_on_coupling_break);
        rule("Проезд стрелки против", document.fail_on_forcing_junction);
        rule("Проезд красного", document.fail_on_passing_red_signal);
        rule("Проезд запрещающего", document.fail_on_passing_stop_signal);
    }

    void draw_right(const ImVec2 display, const float top, const float height, const float width) {
        if (!panel_begin("##scenario_right", ImVec2{width, height}, 16.0f, true)) {
            panel_end();
            return;
        }
        if (!has_document) {
            ImGui::TextColored(text_dim, "Сценарий не открыт.");
            panel_end();
            return;
        }
        section("Порядок действий");
        const auto* player = document.player_service();
        const formats::ActivityTrain* train = nullptr;
        if (document.player_train) {
            if (const auto* service = document.service(document.player_train->service))
                train = service->train(document.player_train->train);
        }
        if (!train && player && !player->trains.empty()) train = &player->trains.front();
        bool consist_ok = false;
        if (train && !trim(train->consist).empty()) {
            consist_ok = consists.empty() || std::any_of(consists.begin(), consists.end(), [&](const std::string& name) {
                return core::fold_case(name) == core::fold_case(train->consist);
            });
        }
        const bool has_path = player && !trim(player->path).empty();
        const bool placed = train && train->start && train->heading;
        const bool has_stops = train && !train->schedule.empty();
        struct ChecklistStep {
            const char* text;
            bool done;
        };
        const ChecklistStep steps[] = {
            {"Маршрут выбран", route_index >= 0},
            {"У сценария есть название", !trim(document.name).empty()},
            {"Есть игровая служба (PLAYER)", player != nullptr},
            {"У поезда выбран состав", consist_ok},
            {"У службы выбран путь (.pat)", has_path},
            {"Поезд поставлен на карту", placed},
            {"Добавлены остановки", has_stops},
            {"Сценарий сохранён", exists && !dirty},
        };
        bool marked = false;
        for (const auto& step : steps) {
            const bool current = !step.done && !marked;
            if (current) marked = true;
            ImGui::TextColored(step.done ? text_good : (current ? text_white : text_dim), "• %s", step.text);
        }
        if (!has_stops) ImGui::TextColored(text_dim, "Остановки можно добавить позже.");
        draw_player_and_rules();
        section("Проверка");
        if (problems.empty()) {
            ImGui::TextColored(text_good, "Проблем не найдено.");
        } else {
            int last_service = -2;
            ImGui::PushTextWrapPos(0.0f);
            for (std::size_t i = 0; i < problems.size(); ++i) {
                const int service = problem_service(problems[i]);
                if (service >= 0 && service != last_service) {
                    if (last_service != -2) ImGui::Dummy(ImVec2{0.0f, 2.0f});
                    ImGui::TextColored(text_grey, "Служба %d", service);
                    last_service = service;
                }
                ImGui::PushID(static_cast<int>(i));
                ImGui::TextColored(text_danger, "• %s", problems[i].c_str());
                ImGui::SameLine();
                if (ImGui::SmallButton(">")) jump_to_problem(problems[i]);
                if (problem_fixable(problems[i])) {
                    ImGui::SameLine();
                    if (ImGui::SmallButton("Испр.")) fix_problem(problems[i]);
                }
                ImGui::PopID();
            }
            ImGui::PopTextWrapPos();
        }
        if (!conflicts.empty()) {
            ImGui::Dummy(ImVec2{0.0f, 4.0f});
            ImGui::TextColored(text_danger, "Конфликты:");
            for (std::size_t i = 0; i < conflicts.size(); ++i) {
                const auto& conflict = conflicts[i];
                ImGui::PushID(static_cast<int>(i));
                ImGui::PushTextWrapPos(0.0f);
                ImGui::TextColored(text_danger, "• %s", conflict.text.c_str());
                ImGui::PopTextWrapPos();
                if (ImGui::SmallButton("Перейти")) {
                    selected_service = conflict.service;
                    selected_train = conflict.train;
                    selected_stop = conflict.stop;
                    selected_service_event = -1;
                }
                if (conflict.stop >= 0) {
                    ImGui::SameLine();
                    if (ImGui::SmallButton("Развести")) delay_conflict(conflict);
                }
                ImGui::PopID();
            }
        }
        section("Файл");
        if (route_index >= 0) ImGui::TextWrapped("Маршрут: %s", routes[static_cast<std::size_t>(route_index)].c_str());
        ImGui::TextWrapped("Файл: %s.act", file_stem.c_str());
        if (exists) ImGui::TextColored(text_dim, "Сохранён в RTS_ACT (UTF-16LE, .bak рядом).");
        else ImGui::TextColored(text_dim, "Ещё не сохранён.");
        if (!autosave_status.empty())
            ImGui::TextColored(autosave_error ? text_danger : text_dim, "%s", autosave_status.c_str());
        std::error_code autosave_ec;
        if (!autosave_path.empty() && std::filesystem::exists(autosave_path, autosave_ec)) {
            if (menu_button("Восстановить автосохранение", ImVec2{-1.0f, 26.0f})) restore_autosave();
        }
        if (!status.empty()) {
            ImGui::Dummy(ImVec2{0.0f, 6.0f});
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextColored(status_error ? text_danger : text_grey, "%s", status.c_str());
            ImGui::PopTextWrapPos();
        }
        panel_end();
        (void)display;
        (void)top;
    }

    void fill_marks() {
        if (!map) return;
        map->marks.clear();
        for (std::size_t s = 0; s < document.services.size(); ++s) {
            const auto& service = document.services[s];
            for (std::size_t t = 0; t < service.trains.size(); ++t) {
                const auto& train = service.trains[t];
                if (!train.start) continue;
                trackmap::MapMark mark;
                mark.at = to_track(*train.start);
                mark.letter = std::to_string(train.id);
                mark.colour = service_colour(service.type);
                mark.letter_colour = colour(12, 14, 18);
                const bool selected = static_cast<int>(s) == selected_service && static_cast<int>(t) == selected_train;
                mark.radius = selected ? 11.0f : 7.0f;
                mark.ring = selected;
                map->marks.push_back(std::move(mark));
            }
        }
    }

    // The TDB signal nearest to a map point (for SignalOverride's Position).
    const formats::TrackItem* nearest_signal_item(const ImVec2 mouse) {
        if (!network || !map) return nullptr;
        const formats::TrackItem* best = nullptr;
        float best_distance = 20.0f;
        for (const auto& item : network->database().items) {
            if (item.kind != formats::TrackItemKind::signal || !item.has_position) continue;
            const auto at = map->screen(
                to_track(formats::ActivityPoint{item.tile_x, item.tile_z, item.x, item.y, item.z}));
            const float dx = at.x - mouse.x;
            const float dy = at.y - mouse.y;
            const float distance = std::sqrt(dx * dx + dy * dy);
            if (distance < best_distance) {
                best_distance = distance;
                best = &item;
            }
        }
        return best;
    }

    void take_signal(const formats::TrackItem& item) {
        auto* node = node_at_path(pick_path);
        picking_signal = false;
        pick_path.clear();
        if (!node) {
            status = "Не удалось найти блок SignalOverride — выберите его заново.";
            status_error = true;
            return;
        }
        formats::ActivityNode position;
        position.name = "Position";
        position.values = {std::to_string(item.tile_x), std::to_string(item.tile_z), point_number(item.x),
                           point_number(item.y), point_number(item.z)};
        bool replaced = false;
        for (auto& child : node->children) {
            if (core::fold_case(child.name) == "position") {
                child = std::move(position);
                replaced = true;
                break;
            }
        }
        if (!replaced) node->children.insert(node->children.begin(), std::move(position));
        touch();
        status = "Сигнал взят с карты: " + (item.name.empty() ? std::string("сигнал") : item.name) + ".";
        status_error = false;
    }

    // UTF-16LE with a BOM (the .pat files' encoding), plus a .bak of the old
    // file and a .tmp write: the same contract as the scenario writer.
    static bool write_utf16(const std::filesystem::path& path, const std::string& text, std::string& error) {
        std::string bytes;
        bytes.reserve(text.size() * 2 + 2);
        bytes.push_back(static_cast<char>(0xFF));
        bytes.push_back(static_cast<char>(0xFE));
        for (std::size_t i = 0; i < text.size();) {
            const unsigned char c = static_cast<unsigned char>(text[i]);
            std::uint32_t code = 0;
            int extra = 0;
            if (c < 0x80) {
                code = c;
            } else if ((c & 0xE0) == 0xC0) {
                code = c & 0x1F;
                extra = 1;
            } else if ((c & 0xF0) == 0xE0) {
                code = c & 0x0F;
                extra = 2;
            } else {
                code = c & 0x07;
                extra = 3;
            }
            ++i;
            for (int k = 0; k < extra && i < text.size(); ++k, ++i)
                code = (code << 6) | (static_cast<unsigned char>(text[i]) & 0x3F);
            if (code >= 0x10000) {
                code -= 0x10000;
                const std::uint16_t high = static_cast<std::uint16_t>(0xD800 + (code >> 10));
                const std::uint16_t low = static_cast<std::uint16_t>(0xDC00 + (code & 0x3FF));
                bytes.push_back(static_cast<char>(high & 0xFF));
                bytes.push_back(static_cast<char>(high >> 8));
                bytes.push_back(static_cast<char>(low & 0xFF));
                bytes.push_back(static_cast<char>(low >> 8));
            } else {
                const std::uint16_t unit = static_cast<std::uint16_t>(code);
                bytes.push_back(static_cast<char>(unit & 0xFF));
                bytes.push_back(static_cast<char>(unit >> 8));
            }
        }
        std::error_code code;
        std::filesystem::create_directories(path.parent_path(), code);
        if (std::filesystem::exists(path)) {
            auto backup = path;
            backup += ".bak";
            std::filesystem::copy_file(path, backup, std::filesystem::copy_options::overwrite_existing, code);
        }
        auto temp = path;
        temp += ".tmp";
        {
            std::ofstream file(temp, std::ios::binary);
            if (!file) {
                error = "Не удалось открыть файл пути.";
                return false;
            }
            file.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        }
        std::filesystem::remove(path, code);
        std::filesystem::rename(temp, path, code);
        if (code) {
            error = "Не удалось сохранить файл пути.";
            return false;
        }
        return true;
    }

    void load_path_edit() {
        auto* service = selected_service_ptr();
        if (!service || !network) {
            status = "Сначала выберите службу и маршрут.";
            status_error = true;
            return;
        }
        const formats::TrainPath* path = nullptr;
        for (const auto& candidate : paths) {
            if (core::fold_case(candidate.file) == core::fold_case(service->path)) {
                path = &candidate;
                break;
            }
        }
        if (!path) {
            status = "У службы не выбран путь (.pat).";
            status_error = true;
            return;
        }
        std::string error;
        const auto plan = simulation::plan_from_path(*network, *path, &error);
        if (!plan) {
            status = "Путь не разобран: " + (error.empty() ? std::string("неизвестная ошибка") : error);
            status_error = true;
            return;
        }
        path_editor = true;
        path_editor_points.clear();
        path_editor_kinds.clear();
        path_editor_waits.clear();
        path_editor_branches.clear();
        path_editor_points.push_back(plan->start);
        path_editor_kinds.push_back(simulation::PlanPointKind::via);
        path_editor_waits.push_back(0.0f);
        path_editor_branches.emplace_back();
        for (const auto& point : plan->points) {
            simulation::TrackLocation location;
            location.node = point.node;
            location.offset = point.offset;
            path_editor_points.push_back(location);
            path_editor_kinds.push_back(point.kind);
            path_editor_waits.push_back(point.wait);
            path_editor_branches.push_back(point.branches);
        }
        path_editor_name = path->name.empty() ? path->file : path->name;
        status = "Путь " + path->file + " загружен. Сохраните его как новый путь; ветви стрелок пересоберутся.";
        status_error = false;
    }

    void start_path_edit() {
        if (!network) {
            status = "Путевая сеть не загружена.";
            status_error = true;
            return;
        }
        path_editor = true;
        path_editor_points.clear();
        path_editor_kinds.clear();
        path_editor_waits.clear();
        path_editor_branches.clear();
        path_editor_name = "path_" + std::to_string(paths.size() + 1);
        status = "Кликните начальную точку пути на карте.";
        status_error = false;
    }

    void cancel_path_edit() {
        path_editor = false;
        path_editor_points.clear();
        status = "Создание пути отменено.";
        status_error = false;
    }

    void add_path_point(const simulation::TrackLocation& location) {
        path_editor_points.push_back(location);
        path_editor_kinds.push_back(simulation::PlanPointKind::via);
        path_editor_waits.push_back(0.0f);
        path_editor_branches.emplace_back();
        status = "Точек пути: " + std::to_string(path_editor_points.size()) +
                 ". Сохраните путь в свойствах службы.";
        status_error = false;
    }

    void save_path_edit() {
        auto* service = selected_service_ptr();
        if (!service) {
            status = "Сначала выберите службу.";
            status_error = true;
            return;
        }
        if (path_editor_points.size() < 2) {
            status = "Нужны минимум начало и конец пути.";
            status_error = true;
            return;
        }
        if (!network || !vfs || route_index < 0) {
            status = "Путевая сеть или папка игры не загружены.";
            status_error = true;
            return;
        }
        simulation::PathPlan plan;
        plan.name = path_editor_name;
        plan.start = path_editor_points.front();
        plan.start.forward = true;
        for (std::size_t i = 1; i < path_editor_points.size(); ++i) {
            const auto& location = path_editor_points[i];
            simulation::PlanPoint point;
            point.kind = i < path_editor_kinds.size() ? path_editor_kinds[i] : simulation::PlanPointKind::via;
            point.wait = i < path_editor_waits.size() ? path_editor_waits[i] : 0.0f;
            if (i < path_editor_branches.size()) point.branches = path_editor_branches[i];
            if (i + 1 == path_editor_points.size() && point.kind == simulation::PlanPointKind::via)
                point.kind = simulation::PlanPointKind::end;
            point.node = location.node;
            point.offset = location.offset;
            plan.points.push_back(point);
        }
        auto route = simulation::build_route(*network, plan);
        if (!route.ok()) {
            plan.start.forward = false;
            route = simulation::build_route(*network, plan);
        }
        if (!route.ok()) {
            status = "Путь по этим точкам не строится.";
            status_error = true;
            return;
        }
        auto path = simulation::path_from_route(*network, plan, route);
        std::string stem = sanitise_stem(path_editor_name);
        if (stem.empty()) stem = "path";
        const auto taken = [&](const std::string& name) {
            return std::any_of(paths.begin(), paths.end(), [&](const formats::TrainPath& candidate) {
                return core::fold_case(candidate.file) == core::fold_case(name);
            });
        };
        std::string unique = stem;
        for (int suffix = 2; taken(unique); ++suffix) unique = stem + "_" + std::to_string(suffix);
        stem = unique;
        path.file = stem;
        path.id = stem;
        path.name = path_editor_name;
        std::string error;
        const auto directory = root / "ROUTES" /
                               std::filesystem::u8path(routes[static_cast<std::size_t>(route_index)]) / "PATHS";
        if (!write_utf16(directory / std::filesystem::u8path(stem + ".pat"), formats::write_train_path(path), error)) {
            status = error;
            status_error = true;
            return;
        }
        if (const auto route_path =
                core::VirtualPath::parse("ROUTES/" + routes[static_cast<std::size_t>(route_index)]))
            paths = formats::load_train_paths(*vfs, *route_path);
        service->path = stem;
        path_editor = false;
        path_editor_points.clear();
        touch();
        status = "Путь сохранён: " + stem + ".pat";
        status_error = false;
    }

    void draw_map(const ImVec2 display, const float y, const float height) {
        if (!panel_begin("##scenario_map", ImVec2{display.x - 48.0f, height})) {
            panel_end();
            return;
        }
        ImGui::TextColored(text_grey, "Карта маршрута");
        if (map) {
            ImGui::SameLine(0.0f, 8.0f);
            if (menu_button("Слои", ImVec2{64.0f, 26.0f})) ImGui::OpenPopup("##map_layers");
            if (ImGui::BeginPopup("##map_layers")) {
                ImGui::Checkbox("Сигналы", &map->layers.signals);
                ImGui::Checkbox("Платформы", &map->layers.platforms);
                ImGui::Checkbox("Съезды", &map->layers.sidings);
                ImGui::Checkbox("Станции", &map->layers.station_names);
                ImGui::Checkbox("Имена сигналов", &map->layers.signal_names);
                ImGui::Checkbox("Номера стрелок", &map->layers.junction_ids);
                ImGui::EndPopup();
            }
            ImGui::SameLine(0.0f, 6.0f);
            char rotate_label[48];
            std::snprintf(rotate_label, sizeof(rotate_label), "Поворот %d°##map_rotate", (map->rotation & 3) * 90);
            if (menu_button(rotate_label, ImVec2{96.0f, 26.0f})) map->rotation = (map->rotation + 1) & 3;
            ImGui::SameLine(0.0f, 6.0f);
            ImGui::SetNextItemWidth(150.0f);
            if (ImGui::BeginCombo("##map_station", "Станция", ImGuiComboFlags_HeightLarge)) {
                const auto names = map->station_names();
                if (names.empty()) ImGui::TextColored(text_dim, "Станции не найдены.");
                for (const auto& name : names)
                    if (ImGui::Selectable(name.c_str())) {
                        map->focus_station(name);
                        status = "Показана станция " + name + ".";
                        status_error = false;
                    }
                ImGui::EndCombo();
            }
            ImGui::SameLine(0.0f, 6.0f);
            if (menu_button("К поезду", ImVec2{88.0f, 26.0f})) {
                if (const auto* train = selected_train_ptr(); train && train->start) {
                    map->fit({to_track(*train->start)}, 2.0f);
                    map_fitted = true;
                } else {
                    status = "У выбранного поезда нет точки на карте.";
                    status_error = true;
                }
            }
        }
        ImGui::SameLine();
        if (status.empty()) {
            ImGui::TextColored(text_dim, "— клик по пути ставит выбранный поезд; колесо — масштаб, правая кнопка — сдвиг");
        } else {
            ImGui::TextColored(status_error ? text_danger : text_good, "%s", status.c_str());
        }
        if (map) {
            ImGui::SameLine(std::max(0.0f, ImGui::GetWindowContentRegionMax().x - 176.0f));
            if (menu_button("Показать весь маршрут", ImVec2{168.0f, 26.0f})) want_fit = true;
        }
        ImGui::Separator();
        if (network_loading) {
            ImGui::Dummy(ImVec2{0.0f, 12.0f});
            ImGui::TextColored(text_grey, "Чтение путевой сети маршрута…");
        } else if (!network_error.empty()) {
            ImGui::TextColored(text_danger, "Карта недоступна: %s", network_error.c_str());
            if (menu_button("Повторить", ImVec2{110.0f, 28.0f})) start_network();
        } else if (map) {
            fill_marks();
            ImGui::BeginChild("##map_canvas", ImVec2{0.0f, 0.0f}, ImGuiChildFlags_None,
                              ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
            const auto frame = map->draw(nullptr);
            ImGui::EndChild();
            if (want_fit) {
                map->fit(fit_points(), 2.0);
                want_fit = false;
            }
            if (frame.left_click) {
                if (picking_signal) {
                    if (const auto* signal = nearest_signal_item(frame.mouse)) {
                        take_signal(*signal);
                    } else {
                        status = "Рядом с кликом нет сигнала — кликните ближе к оранжевой отметке.";
                        status_error = true;
                    }
                } else if (picking_location) {
                    if (const auto track = map->nearest_track(frame.mouse, 14.0)) {
                        if (const auto point = network->point(track->node, track->offset)) {
                            if (auto* node = node_at_path(pick_path)) {
                                const std::string tile_x = std::to_string(point->tile_x);
                                const std::string tile_z = std::to_string(point->tile_z);
                                const std::string x = point_number(point->x);
                                const std::string y = point_number(point->y);
                                const std::string z = point_number(point->z);
                                set_node_values(*node, "Location",
                                                {tile_x.c_str(), tile_z.c_str(), x.c_str(), y.c_str(), z.c_str()});
                                set_node_values(*node, "Radius", {"20"});
                                touch();
                                status = "Точка ReachLocation задана.";
                                status_error = false;
                            }
                            picking_location = false;
                            pick_path.clear();
                        }
                    }
                } else if (picking_player) {
                    if (const auto track = map->nearest_track(frame.mouse, 14.0)) {
                        if (const auto point = network->point(track->node, track->offset)) {
                            document.player_position = to_activity(*point);
                            picking_player = false;
                            touch();
                            status = "Точка старта игрока задана.";
                            status_error = false;
                        }
                    }
                } else if (path_editor) {
                    if (const auto track = map->nearest_track(frame.mouse, 14.0)) add_path_point(*track);
                } else if (const auto track = map->nearest_track(frame.mouse, 14.0)) {
                    place_selected(*track);
                }
            }
            if (frame.active && ImGui::IsMouseDown(ImGuiMouseButton_Left) && !picking_signal &&
                !picking_location && !picking_player && !path_editor) {
                if (const auto track = map->nearest_track(frame.mouse, 14.0)) place_selected(*track);
            }
        } else {
            ImGui::TextColored(text_dim, "Путевая сеть не загружена.");
        }
        panel_end();
        (void)y;
    }

    void draw_wizard() {
        if (wizard_open) {
            ImGui::OpenPopup("Мастер сценария##wizard");
            wizard_open = false;
            wizard_active = true;
        }
        if (!wizard_active) return;
        constexpr ImVec2 size{760.0f, 580.0f};
        bool closed = false;
        if (!dialogs::begin_dialogue("Мастер сценария##wizard", "Мастер сценария", size, closed)) return;
        if (closed) {
            wizard_active = false;
            ImGui::EndPopup();
            return;
        }

        const char* step_names[] = {"Маршрут", "Сценарий", "Поезд", "Проверка"};
        constexpr int step_count = 4;
        ImDrawList* draw = ImGui::GetWindowDrawList();
        const ImVec2 body = ImGui::GetCursorScreenPos();
        const float span = size.x - 48.0f;
        const float column = span / static_cast<float>(step_count);
        const float line_y = body.y + 12.0f;
        for (int i = 0; i < step_count - 1; ++i) {
            const float from = body.x + column * (static_cast<float>(i) + 0.5f) + 16.0f;
            const float to = body.x + column * (static_cast<float>(i) + 1.5f) - 16.0f;
            draw->AddLine(ImVec2{from, line_y}, ImVec2{to, line_y}, i < wizard_step ? good : panel_line, 1.5f);
        }
        for (int i = 0; i < step_count; ++i) {
            const float centre = body.x + column * (static_cast<float>(i) + 0.5f);
            const bool done = i < wizard_step;
            const bool current = i == wizard_step;
            draw->AddCircleFilled(ImVec2{centre, line_y}, 13.0f,
                                  current ? accent : (done ? good : colour(46, 50, 60)));
            char number[4];
            std::snprintf(number, sizeof(number), "%d", i + 1);
            const auto number_size = text_size(ui::small_font(), 12.0f, number);
            draw->AddText(ui::small_font(), 12.0f, ImVec2{centre - number_size.x * 0.5f, line_y - 7.0f},
                          current ? white : (done ? colour(16, 24, 18) : grey), number);
            const auto name_size = text_size(ui::small_font(), 12.0f, step_names[i]);
            draw->AddText(ui::small_font(), 12.0f, ImVec2{centre - name_size.x * 0.5f, line_y + 18.0f},
                          current ? white : dim, step_names[i]);
        }
        ImGui::SetCursorScreenPos(ImVec2{body.x, body.y + 54.0f});

        ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4{0.0f, 0.0f, 0.0f, 0.0f});
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2{0.0f, 0.0f});
        ImGui::BeginChild("##wizard_body", ImVec2{size.x - 48.0f, 368.0f}, ImGuiChildFlags_None);

        if (wizard_step == 0) {
            section("Маршрут");
            ImGui::SetNextItemWidth(-1.0f);
            if (list_combo("##wizard_route", wizard_route, routes, "нет маршрутов")) wizard_load_route();
            if (routes.empty()) ImGui::TextColored(text_danger, "В папке игры нет маршрутов (ROUTES).");
            section("Шаблон");
            int preset = wizard_template;
            ImGui::SetNextItemWidth(-1.0f);
            if (ImGui::Combo("##wizard_template", &preset,
                             "Обычный сценарий\0Пассажирский\0Грузовой\0Манёвры\0Перегон\0") &&
                preset != wizard_template)
                wizard_defaults_for_template(preset);
            const char* descriptions[] = {
                "Свободный сценарий: игровая служба с одним поездом без остановок.",
                "Пассажирский: две остановки задаются в расписании после создания.",
                "Грузовой: ниже скорость и больше время в пути.",
                "Манёвры: малая скорость и короткие перегоны.",
                "Перегон: доставка состава из одной точки в другую.",
            };
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextColored(text_dim, "%s", descriptions[std::clamp(wizard_template, 0, 4)]);
            ImGui::PopTextWrapPos();
            ImGui::Dummy(ImVec2{0.0f, 10.0f});
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextColored(text_dim, "Мастер задаёт основу сценария за четыре шага. "
                                         "Расстановку на карте, остановки и события можно доработать в редакторе.");
            ImGui::PopTextWrapPos();
        } else if (wizard_step == 1) {
            section("Название и описание");
            ImGui::TextColored(text_dim, "Название");
            ImGui::SetNextItemWidth(-1.0f);
            text_input("##wizard_name", wizard_name, 160);
            if (trim(wizard_name).empty()) ImGui::TextColored(text_danger, "Название обязательно.");
            ImGui::TextColored(text_dim, "Описание");
            ImGui::SetNextItemWidth(-1.0f);
            text_area("##wizard_description", wizard_description, 1024);
            section("Время и погода");
            if (ImGui::BeginTable("##wizard_time", 2, ImGuiTableFlags_SizingStretchSame)) {
                ImGui::TableNextColumn();
                ImGui::TextColored(text_dim, "Время начала");
                time_edit("##wizard_start", wizard_start_time);
                ImGui::TableNextColumn();
                ImGui::TextColored(text_dim, "Длительность");
                ImGui::SetNextItemWidth(130.0f);
                ImGui::DragInt("##wizard_duration", &wizard_duration, 1.0f, 5, 24 * 60, "%d мин");
                ImGui::TableNextColumn();
                ImGui::TextColored(text_dim, "Сезон");
                ImGui::SetNextItemWidth(-1.0f);
                int season = std::clamp(wizard_season, 0, 3);
                if (ImGui::Combo("##wizard_season", &season, "Весна\0Лето\0Осень\0Зима\0")) wizard_season = season;
                ImGui::TableNextColumn();
                ImGui::TextColored(text_dim, "Погода");
                ImGui::SetNextItemWidth(-1.0f);
                int weather = std::clamp(wizard_weather, 0, 2);
                if (ImGui::Combo("##wizard_weather", &weather, "Ясно\0Снег\0Дождь\0")) wizard_weather = weather;
                ImGui::EndTable();
            }
        } else if (wizard_step == 2) {
            section("Игровой поезд");
            ImGui::TextColored(text_dim, "Название службы");
            ImGui::SetNextItemWidth(-1.0f);
            text_input("##wizard_service", wizard_service_name, 128);
            ImGui::TextColored(text_dim, "Состав (.con)");
            ImGui::SetNextItemWidth(-1.0f);
            list_combo("##wizard_consist", wizard_consist, consists, "нет составов");
            if (consists.empty())
                ImGui::TextColored(text_danger, "В CON не найдено ни одного состава — выберите его позже.");
            ImGui::TextColored(text_dim, "Путь (.pat)");
            std::vector<std::string> path_names;
            for (const auto& path : wizard_paths) path_names.push_back(path.file);
            int path_index = -1;
            for (std::size_t i = 0; i < path_names.size(); ++i)
                if (core::fold_case(path_names[i]) == core::fold_case(wizard_path)) path_index = static_cast<int>(i);
            ImGui::SetNextItemWidth(-1.0f);
            if (list_combo("##wizard_path", path_index, path_names, "нет путей") && path_index >= 0)
                wizard_path = path_names[static_cast<std::size_t>(path_index)];
            if (wizard_paths.empty())
                ImGui::TextColored(text_dim, "Путь можно создать в редакторе после мастера.");
            ImGui::TextColored(text_dim, "Максимальная скорость");
            float kmh = wizard_speed * 3.6f;
            ImGui::SetNextItemWidth(180.0f);
            if (ImGui::DragFloat("##wizard_speed", &kmh, 0.5f, 0.0f, 250.0f, "%.0f км/ч"))
                wizard_speed = std::clamp(kmh / 3.6f, 1.0f, 120.0f);
            ImGui::Dummy(ImVec2{0.0f, 8.0f});
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextColored(text_dim, "Мастер создаёт игровую службу и поезд. Расстановку на карте и "
                                         "расписание остановок задайте в редакторе.");
            ImGui::PopTextWrapPos();
        } else {
            section("Что будет создано");
            if (ImGui::BeginTable("##wizard_summary", 2, ImGuiTableFlags_SizingStretchProp)) {
                ImGui::TableSetupColumn("##label", ImGuiTableColumnFlags_WidthFixed, 150.0f);
                ImGui::TableSetupColumn("##value", ImGuiTableColumnFlags_WidthStretch);
                const auto line = [](const char* label, const std::string& value) {
                    ImGui::TableNextColumn();
                    ImGui::TextColored(text_dim, "%s", label);
                    ImGui::TableNextColumn();
                    ImGui::PushTextWrapPos(0.0f);
                    ImGui::TextColored(text_white, "%s", value.empty() ? "—" : value.c_str());
                    ImGui::PopTextWrapPos();
                };
                const char* templates[] = {"Обычный", "Пассажирский", "Грузовой", "Манёвры", "Перегон"};
                const char* seasons[] = {"Весна", "Лето", "Осень", "Зима"};
                const char* weather[] = {"Ясно", "Снег", "Дождь"};
                const std::string route_name =
                    wizard_route >= 0 && wizard_route < static_cast<int>(routes.size())
                        ? routes[static_cast<std::size_t>(wizard_route)]
                        : std::string();
                const std::string consist_name =
                    wizard_consist >= 0 && wizard_consist < static_cast<int>(consists.size())
                        ? consists[static_cast<std::size_t>(wizard_consist)]
                        : std::string();
                char speed_text[48];
                std::snprintf(speed_text, sizeof(speed_text), "%.0f км/ч", static_cast<double>(wizard_speed * 3.6f));
                line("Маршрут", route_name);
                line("Тип", templates[std::clamp(wizard_template, 0, 4)]);
                line("Название", trim(wizard_name));
                line("Описание", trim(wizard_description));
                line("Начало", time_text(wizard_start_time));
                line("Длительность", std::to_string(std::max(1, wizard_duration)) + " мин");
                line("Сезон", seasons[std::clamp(wizard_season, 0, 3)]);
                line("Погода", weather[std::clamp(wizard_weather, 0, 2)]);
                line("Служба", trim(wizard_service_name));
                line("Состав", consist_name);
                line("Путь", wizard_path);
                line("Скорость", speed_text);
                ImGui::EndTable();
            }
            section("Проверка");
            bool ready = true;
            if (trim(wizard_name).empty()) {
                ImGui::TextColored(text_danger, "Нет названия сценария.");
                ready = false;
            }
            if (consists.empty() || wizard_consist < 0) {
                ImGui::TextColored(text_danger, "Состав не выбран: сценарий откроется с пустым составом.");
                ready = false;
            }
            if (wizard_paths.empty() || wizard_path.empty())
                ImGui::TextColored(text_dim, "Путь не задан: поезд можно расставить на карте вручную.");
            if (ready && !wizard_path.empty())
                ImGui::TextColored(text_good, "Основа готова: сценарий будет создан в памяти и открыт в редакторе.");
            else if (ready)
                ImGui::TextColored(text_dim, "Сценарий будет создан в памяти; сохраните его в редакторе.");
        }
        ImGui::EndChild();
        ImGui::PopStyleVar();
        ImGui::PopStyleColor();

        constexpr float cancel_width = 110.0f;
        constexpr float back_width = 110.0f;
        constexpr float next_width = 140.0f;
        constexpr float gap = 16.0f;
        dialogs::dialogue_actions(size, cancel_width + gap + back_width + gap + next_width);
        if (menu_button("Отмена", {cancel_width, 44.0f})) {
            wizard_active = false;
            wizard_step = 0;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine(0.0f, gap);
        ImGui::BeginDisabled(wizard_step == 0);
        if (menu_button("Назад", {back_width, 44.0f}) && wizard_step > 0) --wizard_step;
        ImGui::EndDisabled();
        ImGui::SameLine(0.0f, gap);
        const bool last = wizard_step == step_count - 1;
        const bool can_advance = wizard_step != 0 || wizard_route >= 0;
        const bool name_given = wizard_step != 1 || !trim(wizard_name).empty();
        ImGui::BeginDisabled(!can_advance || !name_given);
        if (menu_button(last ? "Создать" : "Далее", {next_width, 44.0f}, true)) {
            if (last) finish_wizard();
            else ++wizard_step;
        }
        ImGui::EndDisabled();
        ImGui::EndPopup();
    }

    void draw_import() {
        if (import_open) {
            ImGui::OpenPopup("Импорт сценария##import");
            import_open = false;
            import_active = true;
        }
        if (!import_active) return;
        constexpr ImVec2 dialogue_size{760.0f, 560.0f};
        bool closed = false;
        if (!dialogs::begin_dialogue("Импорт сценария##import", "Импорт сценария", dialogue_size, closed)) return;
        if (closed) {
            import_active = false;
            ImGui::EndPopup();
            return;
        }

        ImGui::TextColored(text_grey, "Исходный маршрут");
        int route = import_route;
        ImGui::SetNextItemWidth(-1.0f);
        if (list_combo("##import_route", route, routes, "нет маршрутов") && route != import_route) {
            import_route = route;
            load_import_files();
        }
        ImGui::Dummy(ImVec2{0.0f, 6.0f});
        ImGui::TextColored(text_grey, "Поиск по названию или файлу");
        ImGui::SetNextItemWidth(-1.0f);
        text_input("##import_search", import_filter, 64);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Русское или латинское написание: «2ТЭ10» найдётся и как «2te10».");
        const std::string import_query = ui::search_form(import_filter);
        const auto import_matches = [&](const formats::ActivityFile& file) {
            if (import_query.empty()) return true;
            return ui::search_form(file.activity.name).find(import_query) != std::string::npos ||
                   ui::search_form(file.file).find(import_query) != std::string::npos;
        };
        if (import_scenario >= 0 && static_cast<std::size_t>(import_scenario) < import_files.size() &&
            !import_matches(import_files[static_cast<std::size_t>(import_scenario)]))
            import_scenario = -1;
        int import_visible = 0;
        for (const auto& file : import_files) {
            if (import_matches(file)) ++import_visible;
        }
        ImGui::Dummy(ImVec2{0.0f, 6.0f});
        ImGui::TextColored(text_grey, "Сценарий  (%d из %d)", import_visible, static_cast<int>(import_files.size()));
        ImGui::Separator();
        if (!import_error.empty()) {
            ImGui::TextColored(text_danger, "%s", import_error.c_str());
        } else if (import_files.empty()) {
            ImGui::TextColored(text_dim, "В RTS_ACT этого маршрута нет сценариев.");
        } else {
            ImGui::BeginChild("##import_list", ImVec2{0.0f, 190.0f}, ImGuiChildFlags_Borders);
            if (import_visible == 0) ImGui::TextColored(text_dim, "Нет совпадений.");
            for (std::size_t i = 0; i < import_files.size(); ++i) {
                const auto& file = import_files[i];
                if (!import_matches(file)) continue;
                const std::string label = file.activity.name.empty() ? file.file : file.activity.name;
                ImGui::PushID(static_cast<int>(i));
                if (ImGui::Selectable(label.c_str(), static_cast<int>(i) == import_scenario, ImGuiSelectableFlags_None,
                                      ImVec2{0.0f, 30.0f}))
                    import_scenario = static_cast<int>(i);
                if (ImGui::IsItemHovered()) {
                    ImGui::BeginTooltip();
                    ImGui::TextUnformatted(file.file.c_str());
                    if (!file.activity.route_id.empty())
                        ImGui::TextColored(text_dim, "Маршрут: %s", file.activity.route_id.c_str());
                    ImGui::EndTooltip();
                }
                ImGui::PopID();
            }
            ImGui::EndChild();
        }

        ImGui::Dummy(ImVec2{0.0f, 6.0f});
        if (import_scenario >= 0 && static_cast<std::size_t>(import_scenario) < import_files.size()) {
            const auto& file = import_files[static_cast<std::size_t>(import_scenario)];
            const auto& activity = file.activity;
            int trains = 0;
            for (const auto& service : activity.services) trains += static_cast<int>(service.trains.size());
            ImGui::TextColored(text_grey, "Что будет импортировано");
            ImGui::Separator();
            ImGui::Text("Название: %s", activity.name.empty() ? file.file.c_str() : activity.name.c_str());
            if (!activity.description.empty()) {
                ImGui::PushTextWrapPos(dialogue_size.x - 48.0f);
                ImGui::TextColored(text_dim, "%s", activity.description.c_str());
                ImGui::PopTextWrapPos();
            }
            ImGui::Text("Служб: %d    Поездов: %d    Событий: %d    Меню: %d",
                        static_cast<int>(activity.services.size()), trains,
                        static_cast<int>(activity.event_count()), static_cast<int>(activity.menus.size()));
            if (!activity.route_id.empty() && route_index >= 0 &&
                core::fold_case(activity.route_id) != core::fold_case(routes[static_cast<std::size_t>(route_index)]))
                ImGui::TextColored(text_warn, "Сценарий из маршрута %s: ID маршрута будет заменён на %s.",
                                   activity.route_id.c_str(), routes[static_cast<std::size_t>(route_index)].c_str());
            ImGui::PushTextWrapPos(dialogue_size.x - 48.0f);
            ImGui::TextColored(text_dim,
                               "Копируется только .act. Файлы путей (.pat) и составы (.con) должны уже быть в текущем маршруте.");
            ImGui::PopTextWrapPos();
        }

        constexpr float cancel_width = 140.0f;
        constexpr float import_width = 190.0f;
        constexpr float gap = 16.0f;
        dialogs::dialogue_actions(dialogue_size, cancel_width + gap + import_width);
        if (menu_button("Отмена##import", {cancel_width, 44.0f})) {
            import_active = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine(0.0f, gap);
        ImGui::BeginDisabled(import_scenario < 0 || static_cast<std::size_t>(import_scenario) >= import_files.size());
        if (menu_button("Импортировать", {import_width, 44.0f}, true)) apply_import();
        ImGui::EndDisabled();
        ImGui::EndPopup();
    }

    void draw_timetable() {
        if (timetable_open) {
            ImGui::OpenPopup("Мастер расписания##timetable");
            timetable_open = false;
            timetable_active = true;
        }
        if (!timetable_active) return;
        constexpr ImVec2 size{720.0f, 540.0f};
        bool closed = false;
        if (!dialogs::begin_dialogue("Мастер расписания##timetable", "Мастер расписания", size, closed)) return;
        if (closed) {
            timetable_active = false;
            ImGui::EndPopup();
            return;
        }
        auto* service = selected_service_ptr();
        auto* train = selected_train_ptr();
        if (!service || !train) {
            dialogs::dialogue_text_wrap(size);
            ImGui::TextColored(text_danger, "Сначала выберите службу и поезд.");
            ImGui::PopTextWrapPos();
            dialogs::dialogue_actions(size, 120.0f);
            if (menu_button("Закрыть", {120.0f, 44.0f})) {
                timetable_active = false;
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
            return;
        }
        dialogs::dialogue_text_wrap(size);
        ImGui::TextColored(text_dim, "Служба: %s   Поезд: %u", service->name.c_str(), train->id);
        ImGui::PopTextWrapPos();

        section("Время и ход");
        ImGui::SetNextItemWidth(76.0f);
        ImGui::DragInt("##tt_hour", &timetable_hour, 0.2f, 0, 23, "%d ч");
        ImGui::SameLine(0.0f, 6.0f);
        ImGui::SetNextItemWidth(76.0f);
        ImGui::DragInt("##tt_minute", &timetable_minute, 0.2f, 0, 59, "%d мин");
        ImGui::SameLine(0.0f, 10.0f);
        ImGui::SetNextItemWidth(96.0f);
        ImGui::DragInt("##tt_dwell", &timetable_dwell_min, 0.2f, 0, 60, "стоянка %d мин");
        ImGui::SameLine(0.0f, 10.0f);
        ImGui::SetNextItemWidth(116.0f);
        ImGui::DragFloat("##tt_speed", &timetable_speed_kmh, 0.5f, 1.0f, 120.0f, "%.0f км/ч");
        ImGui::SameLine(0.0f, 12.0f);
        ImGui::Checkbox("События прибытия", &timetable_events);

        section("Станции по порядку");
        const bool has_choice = !stations.empty();
        ImGui::BeginDisabled(!has_choice);
        ImGui::SetNextItemWidth(320.0f);
        if (ImGui::BeginCombo("##tt_pick", has_choice ? stations[static_cast<std::size_t>(
                                                           std::clamp(timetable_pick, 0,
                                                                      static_cast<int>(stations.size()) - 1))]
                                                         .c_str()
                                                     : "Станции не загружены")) {
            for (std::size_t i = 0; i < stations.size(); ++i) {
                if (ImGui::Selectable(stations[i].c_str(), static_cast<int>(i) == timetable_pick))
                    timetable_pick = static_cast<int>(i);
            }
            ImGui::EndCombo();
        }
        ImGui::EndDisabled();
        ImGui::SameLine(0.0f, 8.0f);
        ImGui::BeginDisabled(!has_choice);
        if (menu_button("Добавить", {110.0f, 28.0f}) && has_choice) {
            timetable_pick = std::clamp(timetable_pick, 0, static_cast<int>(stations.size()) - 1);
            const auto& name = stations[static_cast<std::size_t>(timetable_pick)];
            const bool known = std::any_of(timetable_stations.begin(), timetable_stations.end(),
                                           [&](const std::string& station) {
                                               return core::fold_case(station) == core::fold_case(name);
                                           });
            if (!known) timetable_stations.push_back(name);
        }
        ImGui::EndDisabled();
        ImGui::BeginChild("##tt_list", ImVec2{0.0f, 210.0f}, ImGuiChildFlags_Borders);
        for (std::size_t i = 0; i < timetable_stations.size(); ++i) {
            ImGui::PushID(static_cast<int>(i));
            ImGui::Text("%d. %s", static_cast<int>(i) + 1, timetable_stations[i].c_str());
            ImGui::SameLine(std::max(0.0f, ImGui::GetContentRegionAvail().x - 96.0f));
            bool move_up = false;
            bool move_down = false;
            bool remove = false;
            ImGui::BeginDisabled(i == 0);
            move_up = ImGui::SmallButton("↑");
            ImGui::EndDisabled();
            ImGui::SameLine(0.0f, 2.0f);
            ImGui::BeginDisabled(i + 1 == timetable_stations.size());
            move_down = ImGui::SmallButton("↓");
            ImGui::EndDisabled();
            ImGui::SameLine(0.0f, 2.0f);
            remove = ImGui::SmallButton("×");
            ImGui::PopID();
            if (move_up) std::swap(timetable_stations[i], timetable_stations[i - 1]);
            if (move_down) std::swap(timetable_stations[i], timetable_stations[i + 1]);
            if (remove) timetable_stations.erase(timetable_stations.begin() + static_cast<std::ptrdiff_t>(i));
            if (move_up || move_down || remove) break;
        }
        if (timetable_stations.empty())
            ImGui::TextColored(text_dim, "Добавьте станции из списка маршрута: путь и время построятся сами.");
        ImGui::EndChild();
        if (!timetable_error.empty()) ImGui::TextColored(text_danger, "%s", timetable_error.c_str());

        constexpr float cancel_width = 110.0f;
        constexpr float build_width = 260.0f;
        constexpr float gap = 16.0f;
        dialogs::dialogue_actions(size, cancel_width + gap + build_width);
        if (menu_button("Отмена", {cancel_width, 44.0f})) {
            timetable_active = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine(0.0f, gap);
        ImGui::BeginDisabled(timetable_stations.size() < 2);
        if (menu_button("Построить путь и расписание", {build_width, 44.0f}, true)) apply_timetable();
        ImGui::EndDisabled();
        ImGui::EndPopup();
    }

    void draw_modals() {
        draw_wizard();
        draw_import();
        draw_timetable();
        constexpr ImVec2 dialogue_size{780.0f, 300.0f};
        if (open_discard) {
            ImGui::OpenPopup("Несохранённые изменения");
            open_discard = false;
        }
        bool discard_closed = false;
        if (dialogs::begin_dialogue("Несохранённые изменения", "Несохранённые изменения", dialogue_size, discard_closed)) {
            if (discard_closed) pending = Pending::none;
            dialogs::dialogue_text_wrap(dialogue_size);
            ImGui::TextUnformatted("В сценарии есть несохранённые изменения.");
            ImGui::PopTextWrapPos();
            constexpr float cancel_width = 140.0f;
            constexpr float discard_width = 170.0f;
            constexpr float save_width = 180.0f;
            constexpr float gap = 16.0f;
            dialogs::dialogue_actions(dialogue_size, cancel_width + gap + discard_width + gap + save_width);
            if (menu_button("Отмена", {cancel_width, 44.0f})) {
                pending = Pending::none;
                ImGui::CloseCurrentPopup();
            }
            ImGui::SameLine(0.0f, gap);
            if (menu_button("Не сохранять", {discard_width, 44.0f})) {
                dirty = false;
                ImGui::CloseCurrentPopup();
                perform(pending, pending_index);
            }
            ImGui::SameLine(0.0f, gap);
            if (menu_button("Сохранить", {save_width, 44.0f}, true)) {
                if (save_document()) {
                    ImGui::CloseCurrentPopup();
                    perform(pending, pending_index);
                }
            }
            ImGui::EndPopup();
        }

        if (open_delete) {
            ImGui::OpenPopup("Удалить сценарий");
            open_delete = false;
        }
        bool delete_closed = false;
        if (dialogs::begin_dialogue("Удалить сценарий", "Удаление сценария", dialogue_size, delete_closed)) {
            (void)delete_closed;
            dialogs::dialogue_text_wrap(dialogue_size);
            ImGui::Text("Удалить «%s» и файл %s.act?", document.name.c_str(), file_stem.c_str());
            ImGui::TextColored(text_danger, "Предыдущая версия останется в .bak, но в списке сценария не будет.");
            ImGui::PopTextWrapPos();
            constexpr float cancel_width = 180.0f;
            constexpr float delete_width = 190.0f;
            constexpr float gap = 16.0f;
            dialogs::dialogue_actions(dialogue_size, cancel_width + gap + delete_width);
            if (menu_button("Отмена", {cancel_width, 44.0f})) ImGui::CloseCurrentPopup();
            ImGui::SameLine(0.0f, gap);
            if (menu_button("Удалить##scenario", {delete_width, 44.0f}, true)) {
                delete_document();
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }
    }

    void draw() {
        active = true;
        poll_network();
        validate();

        ImGui::PushFont(ui::body_font());
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 8.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 14.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, 14.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_GrabRounding, 8.0f);
        ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4{0.12f, 0.13f, 0.16f, 1.0f});
        ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, ImVec4{0.15f, 0.16f, 0.20f, 1.0f});
        ImGui::PushStyleColor(ImGuiCol_FrameBgActive, ImVec4{0.18f, 0.19f, 0.24f, 1.0f});
        ImGui::PushStyleColor(ImGuiCol_Header, ImVec4{0.15f, 0.16f, 0.20f, 1.0f});
        ImGui::PushStyleColor(ImGuiCol_HeaderHovered, ImVec4{0.19f, 0.21f, 0.26f, 1.0f});
        ImGui::PushStyleColor(ImGuiCol_HeaderActive, ImVec4{0.22f, 0.25f, 0.31f, 1.0f});
        ImGui::PushStyleColor(ImGuiCol_PopupBg, ImVec4{0.09f, 0.10f, 0.12f, 0.99f});
        ImGui::PushStyleColor(ImGuiCol_TitleBg, ImVec4{0.09f, 0.10f, 0.12f, 1.0f});
        ImGui::PushStyleColor(ImGuiCol_TitleBgActive, ImVec4{0.12f, 0.13f, 0.16f, 1.0f});
        ImGui::PushStyleColor(ImGuiCol_ModalWindowDimBg, ImVec4{0.02f, 0.02f, 0.03f, 0.75f});
        ImGui::PushStyleColor(ImGuiCol_Border, ImVec4{1.0f, 1.0f, 1.0f, 0.13f});

        const ImVec2 display = ImGui::GetIO().DisplaySize;
        auto* draw_list = ImGui::GetWindowDrawList();
        draw_list->AddRectFilledMultiColor(ImVec2{0.0f, 0.0f}, ImVec2{display.x, display.y}, colour(9, 10, 13),
                                           colour(12, 14, 19), colour(8, 9, 12), colour(11, 12, 16));

        constexpr float top = 108.0f;
        constexpr float margin = 24.0f;
        constexpr float left_width = 320.0f;
        constexpr float right_width = 380.0f;
        constexpr float gap = 16.0f;
        constexpr float map_height = 300.0f;
        const float panels_bottom = std::max(top + 260.0f, display.y - margin - map_height - gap);
        const float height = panels_bottom - top;
        const float centre_x = margin + left_width + gap;
        const float right_x = std::max(centre_x + 380.0f, display.x - margin - right_width);
        const float centre_width = std::max(360.0f, right_x - gap - centre_x);

        draw_header(display);
        ImGui::SetCursorScreenPos(ImVec2{margin, top});
        draw_left(display, top, height);
        ImGui::SetCursorScreenPos(ImVec2{centre_x, top});
        draw_centre(display, top, height, centre_width);
        if (right_x + right_width <= display.x - margin + 1.0f) {
            ImGui::SetCursorScreenPos(ImVec2{right_x, top});
            draw_right(display, top, height, right_width);
        }
        ImGui::SetCursorScreenPos(ImVec2{margin, display.y - margin - map_height});
        draw_map(display, display.y - margin - map_height, map_height);

        draw_modals();

        const auto& io = ImGui::GetIO();
        if (!io.WantTextInput && !ImGui::IsAnyItemActive() &&
            !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId)) {
            if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
                if (picking_location) {
                    picking_location = false;
                    pick_path.clear();
                    status = "Выбор точки ReachLocation отменён.";
                    status_error = false;
                } else if (picking_player) {
                    picking_player = false;
                    status = "Выбор старта игрока отменён.";
                    status_error = false;
                } else if (path_editor) {
                    cancel_path_edit();
                } else if (picking_signal) {
                    picking_signal = false;
                    pick_path.clear();
                    status = "Выбор сигнала отменён.";
                    status_error = false;
                } else {
                    request(Pending::back);
                }
            }
            if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_S, false)) save_document();
            if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_N, false)) request_new(0);
            if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_D, false)) request(Pending::duplicate);
            if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Z, false)) {
                if (io.KeyShift) redo_document();
                else undo_document();
            }
            if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Y, false)) redo_document();
        }

        if (has_document && dirty) {
            const double now = ImGui::GetTime();
            if (last_autosave_time <= 0.0) last_autosave_time = now;
            if (now - last_autosave_time >= 60.0) autosave_document();
        }

        ImGui::PopStyleColor(11);
        ImGui::PopStyleVar(5);
        ImGui::PopFont();
    }
};

ScenarioEditor::ScenarioEditor() : impl_(std::make_unique<Impl>()) {}
ScenarioEditor::~ScenarioEditor() = default;

void ScenarioEditor::set_content(std::shared_ptr<core::Vfs> vfs, std::filesystem::path root) {
    impl_->set_content(std::move(vfs), std::move(root));
}

void ScenarioEditor::open() {
    impl_->active = true;
    impl_->back_requested = false;
    if (!impl_->vfs) {
        impl_->status = "Папка игры не задана: выберите её в настройках.";
        impl_->status_error = true;
        return;
    }
    if (impl_->routes.empty()) impl_->rescan();
    if (impl_->route_index < 0 && !impl_->routes.empty()) impl_->select_route(0);
    if (impl_->route_index >= 0 && impl_->rows.empty() && !impl_->network_loading) impl_->refresh_scenarios();
    if (impl_->route_index >= 0 && !impl_->map && !impl_->network_loading && impl_->network_error.empty())
        impl_->start_network();
}

bool ScenarioEditor::take_back_request() {
    if (!impl_->back_requested) return false;
    impl_->back_requested = false;
    impl_->active = false;
    return true;
}

std::optional<ScenarioEditor::PlayRequest> ScenarioEditor::take_play_request() {
    if (!impl_->play_requested) return std::nullopt;
    impl_->play_requested = false;
    if (impl_->route_index < 0 || impl_->play_activity.empty()) return std::nullopt;
    PlayRequest request;
    request.route = impl_->routes[static_cast<std::size_t>(impl_->route_index)];
    request.activity = impl_->play_activity;
    request.overlay = impl_->play_overlay;
    request.minutes = std::clamp(impl_->document.start_time / 60, 0, 24 * 60 - 1);
    request.season = std::clamp(impl_->document.season, 0, 3);
    request.weather = std::clamp(impl_->document.weather, 0, 3);
    impl_->play_overlay.clear();
    impl_->play_activity.clear();
    return request;
}

void ScenarioEditor::draw() { impl_->draw(); }

bool ScenarioEditor::active() const { return impl_->active; }

} // namespace openrts::game
