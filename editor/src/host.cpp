// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/editor/host.hpp>

#include "asset_import.hpp"
#include "autosave.hpp"
#include "block_edit.hpp"
#include "block_tools.hpp"
#include "assets_window.hpp"
#include "car_editor.hpp"
#include "asset_links.hpp"
#include "asset_move.hpp"
#include "objects.hpp"
#include "overlay_tools.hpp"
#include "play_start.hpp"
#include "signalling_tools.hpp"
#include "consist_window.hpp"
#include "fill_tools.hpp"
#include "graph_window.hpp"
#include "material_window.hpp"
#include "terrain_tools.hpp"
#include "track_ground_tools.hpp"
#include "track_object_tools.hpp"
#include "track_tools.hpp"
#include "track_aids.hpp"
#include "track_move.hpp"
#include "track_outline.hpp"
#include "track_parts.hpp"
#include "project_work.hpp"
#include "start_screen.hpp"

#include <openrts/assets/route_content.hpp>
#include <openrts/core/core.hpp>
#include <openrts/core/hash.hpp>
#include <openrts/core/installation.hpp>
#include <openrts/core/json5.hpp>
#include <openrts/mcp/http_server.hpp>
#include <openrts/project/materials.hpp>
#include <openrts/scene/prefab.hpp>
#include <openrts/scene/scene_file.hpp>
#include <openrts/ui/game_view.hpp>
#include <openrts/ui/layout.hpp>
#include <openrts/ui/look.hpp>
#include <openrts/ui/text.hpp>

#include <imgui_internal.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <fstream>
#include <iostream>
#include <mutex>
#include <optional>
#include <random>
#include <span>
#include <sstream>

namespace openrts::editor {

namespace json5 = core::json5;
namespace look = ui::look;
using ui::tr;
using ui::trf;

namespace {

// An editor's document for MCP (openrts://editor/docs/<name>): the release's
// sdk/editor/<name>_en.md, else docs/<name>.md of the repository the program
// was built in (a folder above it).
std::string editor_document(const std::string& name) {
    namespace fs = std::filesystem;
    const auto read = [](const fs::path& file) -> std::optional<std::string> {
        std::ifstream input(file, std::ios::binary);
        if (!input) return std::nullopt;
        std::ostringstream text;
        text << input.rdbuf();
        return text.str();
    };
    const auto here = core::program_directory();
    if (auto text = read(here / "sdk" / "editor" / (name + "_en.md"))) return *text;
    for (auto folder = here; !folder.empty(); folder = folder.parent_path()) {
        if (auto text = read(folder / "docs" / (name + ".md"))) return *text;
        if (folder == folder.parent_path()) break;
    }
    return "docs/" + name + ".md was not found beside the program.";
}


constexpr const char* edit_window = "###editor_edit";
constexpr const char* play_window = "###editor_play";
constexpr const char* assets_window = "###editor_assets";
constexpr const char* studio_window = "###editor_consist_studio"; // the consist's, or the open car's
constexpr const char* mcp_window = "###editor_mcp";
constexpr std::uint16_t default_mcp_port = 47615;

constexpr PreviewMode modes[] = {
    {0, "final", "The picture"},
    {10, "lighting", "Lighting only (grey)"},
    {1, "base_colour", "Base colour"},
    {2, "roughness", "Roughness"},
    {3, "metallic", "Metallic"},
    {4, "normals", "Normals"},
    {5, "occlusion", "Occlusion (the map's and GTAO's)"},
    {6, "emission", "Emission"},
    {7, "ray_sun", "Rays: the sun's shadows"},
    {8, "ray_lamps", "Rays: the lamps' shadows"},
    {9, "ray_owner", "Rays: whose pixel"},
    {11, "hit_albedo", "Rays meet: albedo"},
    {12, "hit_emission", "Rays meet: own light"},
    {13, "hit_normal", "Rays meet: normal"},
};

// The tools: their labels (English, for tr()), their names for MCP, their keys.
constexpr const char* tool_names[] = {"Selection", "Moving", "Turning", "Scaling", "Ground", "Track laying", "Track objects", "Fill", "Block"};
constexpr const char* tool_ids[] = {"select", "move", "rotate", "scale", "terrain", "track", "track_objects", "fill", "block"};
constexpr const char* tool_keys[] = {"Q", "W", "E", "R", "T", "Y", "U", "I", "O"};
// Their icons, in their order.
constexpr look::Icon tool_icons[] = {look::Icon::cursor,  look::Icon::move,  look::Icon::rotate, look::Icon::scale,
                                     look::Icon::terrain, look::Icon::track, look::Icon::signal, look::Icon::tree,
                                     look::Icon::block};
// What the mouse does with each, a line over the Edit picture (the track
// tools say their own there while they have one).
constexpr const char* tool_hints[] = {
    "A click chooses, Shift adds, Ctrl toggles, a drag draws a box",
    "Drag an arrow or a square; Shift copies, Ctrl flips the snapping",
    "Drag a ring; Shift copies, Ctrl flips the snapping",
    "Drag a handle; Shift copies, Ctrl flips the snapping",
    "The left button works the ground; the brushes are in the Ground window",
    "The pieces and the settings are in the Track window",
    "A click on the track places what the Track objects window has chosen",
    "The left button plants, lays rows, roads, platforms, fences: the Fill window",
    "Drag the base, then move up for the height",
};
// The tools built so far: Select .. Scale, Ground (3.3), Track laying
// (stage 4, part 2), Track objects (stage 5, part 2), Fill (stage 8), Block.
constexpr int ready_tools = 9;
// The first of them that a car's lamps and load are worked with too: Select, Move, Rotate.
constexpr int car_tools = 3;

// The interface's scales offered (View > Interface scale), per cent.
constexpr int scale_choices[] = {100, 125, 150, 175, 200};

// A scale as one of those the menu offers: the system's 1.2 is 125 %.
[[nodiscard]] float snapped_scale(const float scale) {
    const float per_cent = std::clamp(scale, 1.0f, 2.0f) * 100.0f;
    int best = scale_choices[0];
    for (const int choice : scale_choices)
        if (std::abs(static_cast<float>(choice) - per_cent) < std::abs(static_cast<float>(best) - per_cent)) best = choice;
    return static_cast<float>(best) / 100.0f;
}

[[nodiscard]] std::string random_token() {
    std::random_device device;
    std::string token;
    static constexpr char hex[] = "0123456789abcdef";
    for (int i = 0; i < 32; ++i) token += hex[device() % 16];
    return token;
}

[[nodiscard]] json5::Value number(const double value) {
    return mcp::number_value(value);
}

[[nodiscard]] double number_of(const json5::Value* value, const double otherwise) {
    return value && value->is_number() ? value->number : otherwise;
}

[[nodiscard]] bool bool_of(const json5::Value* value, const bool otherwise) {
    return value && value->is_boolean() ? value->boolean : otherwise;
}

} // namespace

std::span<const PreviewMode> preview_modes() {
    return modes;
}

std::optional<Ndc> to_ndc(const float left, const float top, const float width, const float height, const double x, const double y) {
    if (width <= 0.0f || height <= 0.0f) return std::nullopt;
    if (x < left || y < top || x >= left + width || y >= top + height) return std::nullopt;
    return Ndc{static_cast<float>((x - left) / width * 2.0 - 1.0), static_cast<float>(1.0 - (y - top) / height * 2.0)};
}

std::pair<std::uint32_t, std::uint32_t> SteadySize::update(const std::uint32_t width, const std::uint32_t height, const bool settled,
                                                          const int frames_needed) {
    if (width != seen_width_ || height != seen_height_) {
        seen_width_ = width;
        seen_height_ = height;
        same_frames_ = 0;
    } else {
        ++same_frames_;
    }
    if (used_width_ == 0 || used_height_ == 0 || settled || same_frames_ >= frames_needed) {
        used_width_ = width;
        used_height_ = height;
    }
    return {used_width_, used_height_};
}

struct Host::Impl {
    Options options;
    std::string layout_text; // ImGui's ini file name (UTF-8)
    Tab tab = Tab::edit;
    std::optional<Tab> wanted_tab;
    // The tab the viewer asked for (Play begins, it stopped): asked again
    // for some frames while it is not shown. Windows just made (the editor
    // started again into Play) take the focus after it.
    std::optional<Tab> asked_tab;
    int asked_frames = 0;
    bool wanted_map = false; // the Map tab (the viewer's window "###editor_map") to the front
    bool ask_close = false, close_confirmed = false; // Host::may_close
    std::string close_error;
    // What waits for the answer about what is not saved (let_go); none: the
    // window told to close.
    std::function<void()> ask_then;
    bool ask_ends = true;  // it ends the editor's run (closed, started again)
    bool let_gone = false; // "Do not save": the next let_go passes
    enum class ConsistPlace { own, wanted, made } consist_place = ConsistPlace::own; // place_consist()
    std::string wanted_window; // a docked window's id ("###console" ...) to the front of its tabs
    Tool tool = Tool::select;
    ShowFlags show;
    Snapping snap;
    float camera_speed = 1.0f;
    // The interface's scale (ui/look.hpp), 1 .. 2; 0: the system's.
    float ui_scale = 0.0f;
    int material_view = 0;
    bool maximized = false;
    bool reset_layout = false;
    ImVec2 game_pos{}, game_size{};
    SteadySize steady;
    std::uint32_t target_width = 0, target_height = 0;
    bool game_hovered = false;
    bool game_focused = false;
    // "Play the new track": the route opened again once its build ends.
    bool open_after_build = false;
    // Where Play puts the train.
    PlayStarter play;
    [[nodiscard]] PlayFrame play_frame() {
        return {.frame = &frame, .bridge = &bridge, .world = &objects.world(), .track_objects = &track_objects,
                .save_build_open = [this](std::string& error) { return save_build_open(error); },
                .try_consist = [this](const std::string& opened) { return consist.try_again(opened); }};
    }
    // The scenes saved, the project built, its route opened again after it.
    bool save_build_open(std::string& error) {
        if (!project.project()) {
            error = tr("No project is open.");
            return false;
        }
        if (!objects.save(error)) {
            if (!error.empty()) return false;
            // No scene open: the ground saved alone, then built.
            if (!terrain.save(error)) return false;
            if (project.building()) build_after_save = true;
            else project.build();
        }
        open_after_build = true;
        return true;
    }
    Commands commands;
    FrameState frame;
    ImGuiID dock_id = 0;
    ImGuiID dock_class = 0;
    // Windows shown.
    bool assets_open = true;
    bool mcp_open = false;
    bool help_open = false;
    AssetsBrowser assets;
    AssetLinks links; // who uses which file
    AssetMoves moves; // files moved with the references to them
    std::uint64_t moves_seen = 0;
    std::pair<std::string, std::uint64_t> builds_seen; // the project's id, its builds then: route_built
    ProjectWork project;
    std::unique_ptr<Autosave> autosave; // what is not saved, copied beside the project's files
    // File > New / Open project.
    bool new_open = false, open_open = false, convert_open = false;
    bool converted_popup = false;
    // File > Convert an RTS route.
    std::vector<std::string> convert_routes;
    int convert_route = -1;
    char convert_id[64]{}, convert_folder[512]{};
    bool convert_mods = false;
    bool convert_terrain = false;
    char new_name[128]{}, new_id[64]{}, new_folder[512]{}, open_folder[512]{};
    std::string new_id_made; // the id as the name gave it: it follows the name till the person writes their own
    std::vector<std::string> new_installed; // the installed routes, whose ids are not free
    std::string project_error;
    // Why a project did not open or was not made after the question about what
    // is not saved, or from the recent ones: its dialog comes up with it.
    std::string dialog_error;
    // The start screen (start_screen.hpp): over the Edit picture while no
    // project is open, until the route is looked at.
    StartScreen start_page;
    bool start_shown = true;
    std::string start_error;   // why the recent project clicked there did not open
    std::string start_project; // the open project's folder as last seen ("" none)
    // The open project's picture for its card there: the Edit picture once
    // its route has been shown for a while, and again after a save.
    bool thumb_wanted = false;
    double thumb_wait = 3.0;   // seconds of the route shown before it is taken
    double thumb_since = -1.0; // since when it can be taken (ImGui's time; < 0: it cannot)
    // Told over the picture as they happen (ui/look.hpp, toast): a build's
    // end, a play session's start, the camera's speed set by the wheel.
    bool was_building = false;
    std::string session_note_told;
    std::pair<std::uint64_t, std::string> trains_told{~std::uint64_t{0}, {}}; // the build and the project (tell_trains)
    int play_said = 0;
    bool speed_changed = false;

    // MCP.
    struct McpSettings {
        bool enabled = false;
        std::uint16_t port = default_mcp_port;
        std::string token;
        bool read_only = false;
    } mcp;
    McpSettings mcp_saved; // as the file had it, kept when this run's were given (Options::mcp_port)
    std::unique_ptr<mcp::Endpoint> endpoint;
    mcp::HttpServer server;
    std::string mcp_error;
    bool show_token = false;
    int port_text = default_mcp_port;
    std::mutex jobs_mutex;
    std::deque<std::function<void()>> jobs;
    Bridge bridge;
    Bridge standing; // the same, a road or a platform over the ground its surface
    // MCP's asset_picture: answered when the file's picture is made.
    struct PictureWait {
        std::string path;
        mcp::Reply reply;
        int frames = 0;
    };
    std::vector<PictureWait> pictures_waiting;

    // The project's prefab at a path of Content or of the built route ("" it
    // is none).
    [[nodiscard]] std::string prefab_source(const std::string& path) const {
        if (!scene::prefab_file(path) || !project.project()) return {};
        const auto built = "ROUTES/" + project.project()->id + "/";
        return path.starts_with(built) ? path.substr(built.size()) : path;
    }

    // A file's picture for the Assets window: the game's, a prefab's of the
    // project (it is no file of the game's) as its objects stand.
    [[nodiscard]] Thumbnail picture_of(const std::string& path) {
        if (const auto prefab = prefab_source(path); !prefab.empty()) return objects.prefab_picture(prefab);
        return bridge.thumbnail ? bridge.thumbnail(path) : Thumbnail{.state = Thumbnail::State::failed};
    }

    // Each frame: the pictures asked for (asked again, so they are made).
    void answer_pictures() {
        for (auto it = pictures_waiting.begin(); it != pictures_waiting.end();) {
            const auto shown = picture_of(it->path);
            if ((shown.state == Thumbnail::State::waiting || !shown.fresh) && ++it->frames < 1800) {
                ++it;
                continue;
            }
            if (shown.state == Thumbnail::State::ready && shown.png && !shown.png->empty()) {
                it->reply(mcp::ToolResult{.content = {mcp::image_item(mcp::base64(*shown.png), "image/png"),
                                                      mcp::text_item(it->path + ": its picture, " + std::to_string(shown.size) + " px")}});
            } else if (shown.state == Thumbnail::State::waiting) {
                it->reply(mcp::text_result(it->path + ": its picture took too long", true));
            } else {
                it->reply(mcp::text_result(it->path + ": no picture" + (shown.error.empty() ? std::string() : ": " + shown.error), true));
            }
            it = pictures_waiting.erase(it);
        }
    }
    // The live world's objects (3.1).
    ObjectsEditor objects;
    // The terrain tools (3.3): their steps on the objects' undo.
    TerrainTools terrain;
    // Track laying (stage 4): its steps on the objects' undo.
    TrackTools track;
    // Its aids: the ruler, a track beside, a curve between straights.
    TrackAids track_aids{track};
    TrackParts track_parts;
    TrackOutline track_outline;
    TrackMove track_move;
    // Objects on the track (stage 5): signals.
    TrackObjectTools track_objects{track};
    // Filling the map (stage 8): the scatter brush, rows of objects.
    FillTools fill;
    // The ground brought to the track: the terrain tools' heights, the Track window's part.
    TrackGroundTools track_ground{track, track_objects, terrain};
    // What the interlocking makes of the track (docs/editor.md, "Signalling").
    SignallingTools signalling{track, track_objects};
    OverlayTools overlays;
    // The consist editor (docs/consist-editor.md): its steps on the objects' undo.
    ConsistWindow consist;
    // The shared materials (3.1): their steps on the objects' undo.
    MaterialWindow materials;
    BlockTools blocks{objects, materials};
    BlockEdit block_edit{objects, blocks, materials};
    // The graphs' window (docs/graph-editor.md): each graph open has an undo of its own.
    GraphWindow graphs;
    // Models from the disk (2.3): their steps on the objects' undo.
    AssetImport from_disk;
    // The car editor (docs/car-editor.md): the project's data of cars.
    CarEditor cars;
    // Whose things the Inspector and the Hierarchy show: the map's, the
    // consist's chosen cars', the car's that is open. It follows the hand
    // (follow_work) and the switch at the menu's right.
    enum class Work { map, consist, car } work = Work::map;
    bool car_studio = false; // the Studio window shows the car, not the consist
    struct GaveWay {
        ImGuiID node = 0;
        float before = 0.0f, now = 0.0f;
    };
    std::vector<GaveWay> gave_way; // room_for_car()
    bool studio_roomy = false;
    const void* work_window = nullptr; // the window with the keys, last frame
    ClaimedWindows claimed;            // Host::claim_windows
    bool build_after_save = false; // Ctrl+S during a build: built again after it
    int model_tab_frames = 3;      // the viewer's Model window just come: the tab before it kept in front
    ImGuiID model_tab_before = 0;

    void load_settings() {
        std::ifstream in(options.settings_file, std::ios::binary);
        if (in) {
            std::stringstream text;
            text << in.rdbuf();
            const auto parsed = json5::parse(text.str());
            if (parsed.ok() && parsed.value->is_object()) {
                const auto& v = *parsed.value;
                camera_speed = std::clamp(static_cast<float>(number_of(v.find("camera_speed"), 1.0)), 0.05f, 50.0f);
                if (const auto* w = v.find("views"); w && w->is_object()) views = *w;
                if (const double saved = number_of(v.find("ui_scale"), 0.0); saved > 0.0) ui_scale = snapped_scale(static_cast<float>(saved));
                tool = static_cast<Tool>(std::clamp(static_cast<int>(number_of(v.find("tool"), 0)), 0, ready_tools - 1));
                if (const auto* t = v.find("terrain")) terrain.load_settings(*t);
                if (const auto* t = v.find("track")) track.load_settings(*t);
                if (const auto* t = v.find("track_aids")) track_aids.load_settings(*t);
                if (const auto* t = v.find("track_objects")) track_objects.load_settings(*t);
                if (const auto* t = v.find("fill")) fill.load_settings(*t);
                if (const auto* t = v.find("block")) block_edit.load_settings(*t);
                if (const auto* t = v.find("track_ground")) track_ground.load_settings(*t);
                if (const auto* s = v.find("show"); s && s->is_object()) {
                    show.grid = bool_of(s->find("grid"), show.grid);
                    show.tile_borders = bool_of(s->find("tile_borders"), show.tile_borders);
                    show.selection = bool_of(s->find("selection"), show.selection);
                    show.overlays = bool_of(s->find("overlays"), show.overlays);
                }
                if (const auto* s = v.find("snap"); s && s->is_object()) {
                    snap.on = bool_of(s->find("on"), snap.on);
                    snap.move = static_cast<float>(number_of(s->find("move"), snap.move));
                    snap.rotate = static_cast<float>(number_of(s->find("rotate"), snap.rotate));
                    snap.scale = static_cast<float>(number_of(s->find("scale"), snap.scale));
                    snap.space = static_cast<Space>(std::clamp(static_cast<int>(number_of(s->find("space"), 1)), 0, 1));
                    snap.pivot = static_cast<PivotMode>(std::clamp(static_cast<int>(number_of(s->find("pivot"), 0)), 0, 1));
                    snap.surface = static_cast<SurfaceSnap>(std::clamp(static_cast<int>(number_of(s->find("surface"), 0)), 0, 3));
                }
                if (const auto* m = v.find("mcp"); m && m->is_object()) {
                    mcp.enabled = bool_of(m->find("enabled"), false);
                    mcp.port = static_cast<std::uint16_t>(std::clamp(static_cast<int>(number_of(m->find("port"), default_mcp_port)), 1024, 65535));
                    if (const auto* t = m->find("token"); t && t->is_string()) mcp.token = t->string;
                    mcp.read_only = bool_of(m->find("read_only"), false);
                }
                assets_open = bool_of(v.find("assets_open"), assets_open);
                if (const auto* a = v.find("assets_preview"); a && a->is_object()) {
                    assets.previews = bool_of(a->find("on"), assets.previews);
                    assets.preview_width = static_cast<float>(number_of(a->find("width"), assets.preview_width));
                }
                if (const auto* a = v.find("assets_view"); a && a->is_object()) {
                    assets.tiles.on = bool_of(a->find("tiles"), assets.tiles.on);
                    assets.tiles.size = std::clamp(static_cast<float>(number_of(a->find("size"), assets.tiles.size)), TileView::least, TileView::most);
                }
                if (const auto* r = v.find("recent_projects"); r && r->is_array())
                    for (const auto& item : r->items)
                        if (item.is_string()) project.recent.push_back(item.string);
                if (const auto* t = v.find("recent_times")) start_page.load(*t);
                mcp_open = bool_of(v.find("mcp_open"), mcp_open);
            }
        }
        if (mcp.token.size() < 16) mcp.token = random_token();
        mcp_saved = mcp;
        if (options.mcp_port != 0) {
            mcp.enabled = true;
            mcp.port = options.mcp_port;
            if (!options.mcp_token.empty()) mcp.token = options.mcp_token;
        }
        port_text = mcp.port;
    }

    // Where the Edit camera was on each route lately open: it goes there
    // again when the route is opened next (a new track built starts the
    // editor again).
    json5::Value views = mcp::object_value({}); // by the route: as set_camera takes it; the last open last
    std::string view_route;                     // the route `view_camera` was seen on ("": not yet)
    EditCamera view_camera;
    void keep_view() {
        if (frame.loading || !frame.route_content || !frame.edit_camera.valid) return;
        const std::string route(frame.route_content->route().filename());
        if (view_route.empty() && bridge.set_camera && options.play.empty())
            if (const auto* was = views.find(route); was && was->is_object()) (void)bridge.set_camera(*was);
        view_route = route;
        view_camera = frame.edit_camera;
    }
    [[nodiscard]] json5::Value views_now() const {
        if (view_route.empty()) return views;
        const auto forward = glm::normalize(-glm::vec3(glm::inverse(view_camera.view)[2]));
        const auto& origin = view_camera.origin;
        auto now = views;
        std::erase_if(now.members, [&](const auto& member) { return member.first == view_route; });
        constexpr std::size_t most = 16;
        if (now.members.size() >= most) now.members.erase(now.members.begin(), now.members.end() - (most - 1));
        now.members.emplace_back(view_route, mcp::object_value({
                                                 {"tile_x", mcp::number_value(origin.tile_x)},
                                                 {"tile_z", mcp::number_value(origin.tile_z)},
                                                 {"x", mcp::number_value(origin.x + view_camera.eye.x)},
                                                 {"y", mcp::number_value(origin.y + view_camera.eye.y)},
                                                 {"z", mcp::number_value(origin.z + view_camera.eye.z)},
                                                 {"yaw", mcp::number_value(glm::degrees(std::atan2(forward.x, forward.z)))},
                                                 {"pitch", mcp::number_value(-glm::degrees(std::asin(std::clamp(forward.y, -1.0f, 1.0f))))},
                                             }));
        return now;
    }

    void save_settings() const {
        std::ofstream out(options.settings_file, std::ios::binary);
        if (!out) return;
        const McpSettings& mcp = options.mcp_port != 0 ? mcp_saved : this->mcp;
        out << "// The map editor's settings (openRTS, docs/editor.md). The MCP token is a password: keep it to yourself.\n"
            << "{\n"
            << "  camera_speed: " << json5::number(camera_speed, true) << ",\n"
            << "  views: " << json5::write(views_now(), {.strict = false}) << ",\n"
            << "  ui_scale: " << json5::number(ui_scale, true) << ",\n"
            << "  tool: " << static_cast<int>(tool) << ",\n"
            << "  show: {grid: " << (show.grid ? "true" : "false") << ", tile_borders: " << (show.tile_borders ? "true" : "false")
            << ", selection: " << (show.selection ? "true" : "false") << ", overlays: " << (show.overlays ? "true" : "false") << "},\n"
            << "  snap: {on: " << (snap.on ? "true" : "false") << ", move: " << json5::number(snap.move, true)
            << ", rotate: " << json5::number(snap.rotate, true) << ", scale: " << json5::number(snap.scale, true)
            << ", space: " << static_cast<int>(snap.space) << ", pivot: " << static_cast<int>(snap.pivot)
            << ", surface: " << static_cast<int>(snap.surface) << "},\n"
            << "  mcp: {enabled: " << (mcp.enabled ? "true" : "false") << ", port: " << mcp.port << ", token: " << json5::quote(mcp.token)
            << ", read_only: " << (mcp.read_only ? "true" : "false") << "},\n"
            << "  assets_open: " << (assets_open ? "true" : "false") << ",\n"
            << "  assets_preview: {on: " << (assets.previews ? "true" : "false") << ", width: " << json5::number(assets.preview_width, true) << "},\n"
            << "  assets_view: {tiles: " << (assets.tiles.on ? "true" : "false") << ", size: " << json5::number(assets.tiles.size, true) << "},\n"
            << "  mcp_open: " << (mcp_open ? "true" : "false") << ",\n"
            << "  terrain: " << json5::write(terrain.settings_json(), {.strict = false}) << ",\n"
            << "  track: " << json5::write(track.settings_json(), {.strict = false}) << ",\n"
            << "  track_aids: " << json5::write(track_aids.settings_json(), {.strict = false}) << ",\n"
            << "  track_objects: " << json5::write(track_objects.settings_json(), {.strict = false}) << ",\n"
            << "  fill: " << json5::write(fill.settings_json(), {.strict = false}) << ",\n"
            << "  block: " << json5::write(block_edit.settings_json(), {.strict = false}) << ",\n"
            << "  track_ground: " << json5::write(track_ground.settings_json(), {.strict = false}) << ",\n"
            << "  recent_projects: [" << [&] {
                   std::string list;
                   for (std::size_t i = 0; i < project.recent.size(); ++i) list += (i ? ", " : "") + json5::quote(project.recent[i]);
                   return list;
               }() << "],\n"
            << "  recent_times: " << start_page.settings_text(project.recent) << ",\n"
            << "}\n";
    }

    // MCP

    void post(std::function<void()> job) {
        const std::lock_guard lock(jobs_mutex);
        jobs.push_back(std::move(job));
    }

    void make_endpoint() {
        mcp::ServerInfo info{
            .version = options.version,
            .instructions =
                "openRTS map editor (a train simulator's map editor running inside the game). Tools show the editor's and the game's "
                "state, the log, a snapshot of the game's view, move the Edit camera (route coordinates: tile_x, tile_z, metres in "
                "the 2048 m tile, MSTS axes, y up), switch preview modes, and play, pause or stop the game session. While the game "
                "shows the open project's built route the live world's objects are edited (objects_tree, object_read, "
                "object_create, object_set, objects_edit, objects_choose, objects_history): each change one step of the undo, "
                "saved with objects_history save; asset_picture shows a model's or an image's picture before it is placed. The ground "
                "(the project's own terrain tiles): terrain_heights reads it, terrain_stroke runs a brush along route places "
                "(raise, lower, smooth, flatten, set_height, noise, ramp, paint a layer, holes), terrain_import lays a heightmap "
                "(preview, apply, cancel); each one step of the undo, saved with objects_history save. The signalling of the track laid "
                "(signalling_build, then signalling_questions, signalling_answer, signalling_edit): the stations, the routes and the blocks "
                "as the server makes them, what openRTS cannot tell by itself; signalling_check sets a route and lights the masts. "
                "signalling_station shows a station in detail, signalling_rule sets a route's or a track's own values and the author's bans, "
                "signalling_edits lists all that is set by hand.",
        };
        endpoint = std::make_unique<mcp::Endpoint>(info, mcp.token, mcp.port);
        endpoint->set_post([this](std::function<void()> job) { post(std::move(job)); });
        endpoint->set_read_only(mcp.read_only);
        endpoint->set_guard([this] { return cancel_what_begins(objects.world(), terrain, fill); });
        using mcp::enum_schema;
        using mcp::object_schema;
        using mcp::typed_schema;

        endpoint->add_tool({
            .name = "editor_state",
            .title = "Editor state",
            .description = "The editor's state: the active tab (edit or play), the tool, the preview mode, whether a play session runs or is "
                           "paused, and the game's state (route, camera place in route coordinates, the inspector's selection, FPS).",
            .input_schema = object_schema({}),
            .call = [this](const json5::Value&, const mcp::Reply& reply) { reply(mcp::text_result(state_json())); },
        });
        endpoint->add_tool({
            .name = "project_new",
            .title = "Make a new project",
            .description = "Makes a new project (its start tile flat under a grid of metres) and opens it, as File > New project does "
                           "(docs/editor.md 2.2): name (its route's, as players see it), id (the built route's folder name: letters, "
                           "digits, _ - .), folder (where the project's "
                           "folder <id> is made; default the projects folder). Refused while the open project has edits not saved "
                           "(objects_history save: another project closes its scenes). Then build_route, and open_project_route once "
                           "project.building is false: the editor starts again on the empty route.",
            .input_schema = object_schema({{"id", typed_schema("string", "The built route's id (letters, digits, _ - .).")},
                                           {"name", typed_schema("string", "The route's name (default the id).")},
                                           {"folder", typed_schema("string", "The folder the project's folder is made in.")}},
                                          {"id"}),
            .changes = true,
            .call =
                [this](const json5::Value& args, const mcp::Reply& reply) {
                    const auto text_of = [&](const char* name) {
                        const auto* v = args.find(name);
                        return v && v->is_string() ? v->string : std::string{};
                    };
                    const auto id = text_of("id"), name = text_of("name"), base = text_of("folder");
                    if (!project::valid_route_id(id)) return reply(mcp::text_result("not a valid route id (a folder name: letters, digits, _ - .): " + id, true));
                    if (project.building() || project.converting()) return reply(mcp::text_result("a build or a conversion runs: ask again when it ends", true));
                    if (unsaved_edits()) return reply(mcp::text_result("the open project has edits not saved: objects_history save first (or undo them)", true));
                    const auto folder = (base.empty() ? project::default_projects_folder() : std::filesystem::path(std::u8string(base.begin(), base.end())))
                                        / std::filesystem::path(std::u8string(id.begin(), id.end()));
                    std::string error;
                    if (!project.create(folder, name.empty() ? id : name, id, error)) return reply(mcp::text_result("not made: " + error, true));
                    project_error.clear();
                    save_settings();
                    reply(mcp::text_result(json5::write(mcp::object_value({{"project", mcp::string_value(utf8_path(folder))}, {"id", mcp::string_value(id)}}),
                                                        {.strict = true})));
                },
        });
        endpoint->add_tool({
            .name = "build_route",
            .title = "Build the project",
            .description = "Builds the open project into its route (docs/editor.md, 2.3), as Route > Build (Ctrl+B) does: in the "
                           "background, the unchanged files skipped; editor_state's project.last_build tells the result once "
                           "project.building is false: its trains say what the route carries of the project's Trains/ (consists: the "
                           "start menu shows them on this route; cars: those with data of the project's, on this route only) and "
                           "what is wrong with them (problems: a consist with cars that are nowhere is built all the same). "
                           "rebuild: true builds every file again.",
            .input_schema = object_schema({{"rebuild", typed_schema("boolean", "Build every file again.")}}),
            .call =
                [this](const json5::Value& arguments, const mcp::Reply& reply) {
                    if (!project.project()) return reply(mcp::text_result("no project is open (File > Open project)", true));
                    if (project.building()) return reply(mcp::text_result("a build runs already", true));
                    const auto* rebuild = arguments.find("rebuild");
                    project.build({}, rebuild && rebuild->is_boolean() && rebuild->boolean);
                    reply(mcp::text_result("the build started"));
                },
        });
        endpoint->add_tool({
            .name = "project_recover",
            .title = "Answer about a copy of unsaved edits",
            .description = "When the project was opened and a copy of edits not saved is there (editor_state's autosave.waiting: the "
                           "editor did not end by itself, docs/editor.md, Autosave), the user is asked whether to put them back; this "
                           "answers instead. answer: put_back (they are edits not saved again, the project's files as they were till "
                           "a save; refused while something newer is not saved) or open_saved (the project as it was saved; the copy "
                           "stays till the next one is made). Ask the user first.",
            .input_schema = object_schema({{"answer", enum_schema({"put_back", "open_saved"}, "What to do with the copy.")}}, {"answer"}),
            .changes = true,
            .call =
                [this](const json5::Value& args, const mcp::Reply& reply) {
                    const auto* answer = args.find("answer");
                    const auto text = answer && answer->is_string() ? answer->string : std::string{};
                    if (text != "put_back" && text != "open_saved") return reply(mcp::text_result("answer: put_back or open_saved", true));
                    if (const auto error = autosave->answer(text == "put_back"); !error.empty()) return reply(mcp::text_result(error, true));
                    reply(mcp::text_result("done"));
                },
        });
        endpoint->add_tool({
            .name = "pack_route",
            .title = "Pack the built route",
            .description = "Packs the open project's built route into <id>.zip beside its folder (docs/editor.md, 2.3), as Route > Pack "
                           "the built route does: the archive another installation takes in its ROUTES_OPENRTS. The route as last "
                           "built (build_route first; refused while a build runs). Answers the archive's path.",
            .input_schema = object_schema({}),
            .call =
                [this](const json5::Value&, const mcp::Reply& reply) {
                    if (!project.project()) return reply(mcp::text_result("no project is open (File > Open project)", true));
                    if (project.building()) return reply(mcp::text_result("a build runs: pack once project.building is false", true));
                    std::string error;
                    if (!project::pack_built_route(project.output(), error)) {
                        project.say(trf("packing: %s", error.c_str()));
                        return reply(mcp::text_result("not packed: " + error, true));
                    }
                    const auto archive = utf8_path(project.output()) + ".zip";
                    project.say(trf("packed: %s", archive.c_str()));
                    reply(mcp::text_result(json5::write(mcp::object_value({{"archive", mcp::string_value(archive)}}), {.strict = true})));
                },
        });
        endpoint->add_tool({
            .name = "assets_find",
            .title = "Find files",
            .description = "Files by name (docs/editor.md, 2.3). in: project (the default with a project open): the project's "
                           "Content sources, each with its state (built, carried, failed with its message, changed since the "
                           "last build, not built); game: the game's files (VFS) under folder (default: the shown route's "
                           "folder), as ROUTES/... paths for asset_picture and asset_used_by. text: a part of the path "
                           "(case-insensitive; none: every file). A page at a time (offset, limit up to 500), sorted by path.",
            .input_schema = object_schema({{"text", typed_schema("string", "A part of the file's path (case-insensitive).")},
                                           {"in", enum_schema({"project", "game"}, "Where to look.")},
                                           {"folder", typed_schema("string", "game: the VFS folder to look under; project: a folder of Content.")},
                                           {"offset", typed_schema("integer", "The first file (0 default).")},
                                           {"limit", typed_schema("integer", "How many (1..500, default 100).")}}),
            .call = [this](const json5::Value& args, const mcp::Reply& reply) { reply(find_files(args)); },
        });
        endpoint->add_tool({
            .name = "asset_reimport",
            .title = "Import files again",
            .description = "Builds these project sources again even when they have not changed (the Assets window's Import "
                           "again). sources: Content-relative paths, as assets_find in: project gives them. In the background; "
                           "editor_state's project.last_build tells the result once project.building is false.",
            .input_schema = object_schema({{"sources", typed_schema("array", "The sources: Content-relative paths.")}}, {"sources"}),
            .changes = true,
            .call =
                [this](const json5::Value& args, const mcp::Reply& reply) {
                    if (!project.project()) return reply(mcp::text_result("no project is open", true));
                    if (project.building()) return reply(mcp::text_result("a build runs already", true));
                    std::vector<project::Source> sources;
                    if (const auto* list = args.find("sources"); list && list->is_array())
                        for (const auto& item : list->items)
                            if (item.is_string() && !item.string.empty()) sources.push_back({project::Root::content, item.string});
                    if (sources.empty()) return reply(mcp::text_result("sources: the Content-relative paths to import again", true));
                    for (const auto& source : sources) {
                        std::error_code error;
                        if (!std::filesystem::is_regular_file(project::source_file(*project.project(), source), error))
                            return reply(mcp::text_result("no such source in Content: " + source.path, true));
                    }
                    const auto count = sources.size();
                    project.build(std::move(sources), true);
                    reply(mcp::text_result("the build of " + std::to_string(count) + " file(s) started"));
                },
        });
        endpoint->add_tool({
            .name = "route_convert",
            .title = "Convert an RTS route",
            .description = "Makes an openRTS project of an installed RTS route (File > Convert an RTS route..., docs/editor.md "
                           "2.5): in the background, then the project is opened and built. route: the route's folder in ROUTES; "
                           "id: the built route's folder name (default <route>_openrts); folder: where the project's folder "
                           "<id> is made (default the projects folder); with_mods: the route as the game shows it; "
                           "native_terrain: its terrain made openRTS's own 2 m tiles too (docs/editor.md 3.5). "
                           "editor_state's project tells when it is open; open_project_route then shows it.",
            .input_schema = object_schema({{"route", typed_schema("string", "The RTS route's folder in ROUTES.")},
                                           {"id", typed_schema("string", "The built route's id (letters, digits, _ -).")},
                                           {"folder", typed_schema("string", "The folder the project is made in.")},
                                           {"with_mods", typed_schema("boolean", "Convert the route as the game shows it, its mods on.")},
                                           {"native_terrain", typed_schema("boolean", "Make its terrain openRTS's own 2 m tiles too.")}},
                                          {"route"}),
            .changes = true,
            .call =
                [this](const json5::Value& args, const mcp::Reply& reply) {
                    if (project.building() || project.converting()) return reply(mcp::text_result("a build or a conversion runs already", true));
                    const auto text_of = [&](const char* name) {
                        const auto* v = args.find(name);
                        return v && v->is_string() ? v->string : std::string{};
                    };
                    const auto route = text_of("route");
                    const auto routes = project.installed_routes();
                    const auto found = std::find_if(routes.begin(), routes.end(), [&](const std::string& r) { return core::fold_case(r) == core::fold_case(route); });
                    if (found == routes.end()) return reply(mcp::text_result("no such route in ROUTES: " + route, true));
                    auto id = text_of("id");
                    if (id.empty()) id = *found + "_openrts";
                    if (!project::valid_route_id(id)) return reply(mcp::text_result("not a valid route id (a folder name: letters, digits, _ -): " + id, true));
                    auto base = text_of("folder");
                    const auto folder = (base.empty() ? project::default_projects_folder() : std::filesystem::path(std::u8string(base.begin(), base.end())))
                                        / std::filesystem::path(std::u8string(id.begin(), id.end()));
                    std::error_code error;
                    if (std::filesystem::exists(folder, error)) return reply(mcp::text_result("the folder is there already: " + utf8_path(folder), true));
                    const auto* mods = args.find("with_mods");
                    const auto* terrain = args.find("native_terrain");
                    project.convert(*found, folder, id, mods && mods->is_boolean() && mods->boolean,
                                    terrain && terrain->is_boolean() && terrain->boolean);
                    reply(mcp::text_result("the conversion started: " + utf8_path(folder)));
                },
        });
        endpoint->add_tool({
            .name = "log_tail",
            .title = "Game log",
            .description = "The last lines of the game's log (what its console shows), oldest first.",
            .input_schema = object_schema({{"lines", typed_schema("integer", "How many lines (1..500, default 50).")},
                                           {"level", enum_schema({"all", "warnings", "errors"}, "Which lines: all (default), warnings and errors, errors.")},
                                           {"filter", typed_schema("string", "Only lines containing this text (case-insensitive).")}}),
            .call =
                [this](const json5::Value& args, const mcp::Reply& reply) {
                    if (!bridge.log_tail) return reply(mcp::text_result("no log here", true));
                    const int lines = std::clamp(static_cast<int>(number_of(args.find("lines"), 50)), 1, 500);
                    const auto* level = args.find("level");
                    const int which = level && level->is_string() ? (level->string == "errors" ? 2 : level->string == "warnings" ? 1 : 0) : 0;
                    const auto* filter = args.find("filter");
                    reply(mcp::text_result(bridge.log_tail(lines, which, filter && filter->is_string() ? filter->string : std::string{})));
                },
        });
        endpoint->add_tool({
            .name = "renderer_capabilities",
            .title = "Graphics device capabilities",
            .description = "The graphics device: adapter, backend, driver; each capability (ray queries, binding arrays, subgroups, "
                           "f16, int64, ...) as the adapter offers it, as the device was made with it, and whether openRTS has seen "
                           "it work; the device's limits as the adapter has them and as the device got them.",
            .input_schema = object_schema({}),
            .call =
                [this](const json5::Value&, const mcp::Reply& reply) {
                    if (!bridge.capabilities) return reply(mcp::text_result("no graphics device here", true));
                    reply(mcp::text_result(bridge.capabilities()));
                },
        });
        // The script mods (docs/mods-api.md §1.14): their status and the
        // debugger's breakpoints; break, unbreak and run only when this
        // endpoint takes changes.
        endpoint->add_tool({
            .name = "mods",
            .title = "Script mods and their debugger",
            .description = "The game's script mods (Luau): status (each mod's state, time, memory, last error), breakpoints (each with its "
                           "passes, the last pass's stack and locals; the game never stops at one), break (mod, file as a path in the "
                           "mod such as client/main.luau, line), unbreak (mod, file, line; no mod: all), run (mod, code: Luau run in "
                           "the mod). side: player (default) or server (single player's server side, or the server's mods at this player). "
                           "break, unbreak and run are refused in the read-only mode.",
            .input_schema = object_schema({{"command", enum_schema({"status", "breakpoints", "break", "unbreak", "run"}, "What to do.")},
                                           {"side", enum_schema({"player", "server"}, "Whose mods: the player's (default) or the server's.")},
                                           {"mod", typed_schema("string", "The mod's id.")},
                                           {"file", typed_schema("string", "A file of the mod, a path in it: client/main.luau.")},
                                           {"line", typed_schema("integer", "A line from 1.")},
                                           {"code", typed_schema("string", "Luau to run in the mod (run).")}},
                                          {"command"}),
            .call =
                [this](const json5::Value& args, const mcp::Reply& reply) {
                    if (!bridge.mods) return reply(mcp::text_result("no script mods here", true));
                    const auto answer = bridge.mods(json5::write(args, {.strict = true}), !(endpoint && endpoint->read_only()));
                    reply(mcp::text_result(answer, answer.find("ok: false") != std::string::npos || answer.find("\"ok\":false") != std::string::npos));
                },
        });
        endpoint->add_tool({
            .name = "snapshot",
            .title = "Snapshot of the view",
            .description = "A PNG of the game's view as the active tab (Edit or Play) shows it, taken from the next frame drawn, "
                           "without the editor's windows; with windows true, of the whole editor window as drawn, its windows "
                           "and menus in it.",
            .input_schema = object_schema({{"windows", typed_schema("boolean", "The whole editor window, its windows in it (default false).")}}),
            .call =
                [this](const json5::Value& args, const mcp::Reply& reply) {
                    if (!bridge.snapshot) return reply(mcp::text_result("no picture here", true));
                    const auto* windows = args.find("windows");
                    bridge.snapshot(reply, windows && windows->is_boolean() && windows->boolean);
                },
        });
        endpoint->add_tool({
            .name = "set_camera",
            .title = "Move the Edit camera",
            .description = "Puts the Edit tab's camera at a route place (and switches to the Edit tab). tile_x and tile_z name the "
                           "2048 m tile; x, y, z are metres in it (MSTS axes: x east, y up, z north). yaw and pitch in degrees "
                           "(yaw 0 looks north, 90 east; pitch positive looks down).",
            .input_schema = object_schema({{"tile_x", typed_schema("integer", "The tile's X.")},
                                           {"tile_z", typed_schema("integer", "The tile's Z.")},
                                           {"x", typed_schema("number", "Metres east in the tile (-1024..1024).")},
                                           {"y", typed_schema("number", "Height, metres.")},
                                           {"z", typed_schema("number", "Metres north in the tile (-1024..1024).")},
                                           {"yaw", typed_schema("number", "Degrees, 0 north, 90 east.")},
                                           {"pitch", typed_schema("number", "Degrees, positive looks down.")}},
                                          {"tile_x", "tile_z", "x", "y", "z"}),
            .changes = true,
            .call =
                [this](const json5::Value& args, const mcp::Reply& reply) {
                    if (!bridge.set_camera) return reply(mcp::text_result("no camera here", true));
                    wanted_tab = Tab::edit;
                    const auto error = bridge.set_camera(args);
                    reply(error.empty() ? mcp::text_result("the Edit camera moved") : mcp::text_result(error, true));
                },
        });
        {
            std::vector<std::string> keys;
            for (const auto& m : modes) keys.emplace_back(m.key);
            endpoint->add_tool({
                .name = "set_preview",
                .title = "Preview mode",
                .description = "The Edit tab's preview mode: the final picture, lighting only, or a part of the materials (base colour, "
                               "roughness, metallic, normals, occlusion, emission) or the ray-traced shadows' masks. The material views "
                               "work in the experimental renderer with the HDR frame.",
                .input_schema = object_schema({{"mode", enum_schema(keys, "The mode.")}}, {"mode"}),
                .changes = true,
                .call =
                    [this](const json5::Value& args, const mcp::Reply& reply) {
                        const auto* mode = args.find("mode");
                        for (const auto& m : modes) {
                            if (mode && mode->is_string() && mode->string == m.key) {
                                material_view = m.material_view;
                                wanted_tab = Tab::edit;
                                // Said when the frame cannot show it (no new renderer: OpenGL); in
                                // the old one the view turns the new one on.
                                if (m.material_view != 0 && !frame.preview_note.empty())
                                    return reply(mcp::text_result(std::string("preview: ") + m.key
                                                                  + " (not shown: the new renderer is needed, and it does not "
                                                                    "run on OpenGL)"));
                                return reply(mcp::text_result(std::string("preview: ") + m.key));
                            }
                        }
                        reply(mcp::text_result("unknown mode", true));
                    },
            });
        }
        endpoint->add_tool({
            .name = "play_control",
            .title = "Play, pause, stop",
            .description = "play: starts the play session (the trains, the clock, the scenario) from where it was saved at the last "
                           "play and shows the Play tab; pause: pauses or resumes it; stop: ends it, puts the trains and the clock back "
                           "as they were at play, shows the Edit tab. play puts the train on the train path chosen in the editor (or `path`), "
                           "from view on the rails the Edit camera looks at, else leaves the trains as they stand (none: on the route's first "
                           "path, or by its start); the consist is the one loaded, else the last one chosen in the start menu; with consist true "
                           "the one open in the consist editor as it is now, saved or not, with the cars' changed data (its Try it button): where "
                           "it stands on the track (consist_show), else from the view. Where the track "
                           "changed since the route was loaded, it is saved, built and opened again first: the editor starts again (its MCP "
                           "server with it) and plays by itself (editor_state's play_note says so).",
            .input_schema = object_schema({{"action", enum_schema({"play", "pause", "stop"}, "What to do.")},
                                           {"path", typed_schema("integer", "play: on this train path (train_paths' id), chosen for it.")},
                                           {"from", enum_schema({"start", "view"}, "play: start (default) or view, by the Edit camera.")},
                                           {"consist", typed_schema("boolean", "play: with the consist open in the consist editor.")}},
                                          {"action"}),
            .changes = true,
            .call =
                [this](const json5::Value& args, const mcp::Reply& reply) {
                    const auto* action = args.find("action");
                    const std::string what = action && action->is_string() ? action->string : std::string{};
                    // Not while the route loads: Play would be dropped.
                    if (frame.loading && what != "stop")
                        return reply(mcp::text_result("the route is still loading: try again once editor_state says loaded", true));
                    if (const auto* path = args.find("path"); what == "play" && path && path->is_number()) {
                        const ObjectKey key{SceneKey::track_scene(), static_cast<scene::ObjectId>(path->number)};
                        const auto* object = objects.active() ? objects.world().find(key) : nullptr;
                        if (!object || !track::is_train_path_object(*object)) return reply(mcp::text_result("no train path of that id", true));
                        objects.world().choose(std::span(&key, 1));
                    }
                    if (const auto* own = args.find("consist"); what == "play" && own && own->is_boolean() && own->boolean) {
                        if (frame.session) return reply(mcp::text_result("a session runs already: stop it first", true));
                        const auto error = consist.try_it();
                        return reply(error.empty() ? mcp::text_result("asked: play with the open consist (done with the next frame)") : mcp::text_result(error, true));
                    }
                    if (const auto* from = args.find("from"); what == "play" && from && from->is_string() && from->string == "view") commands.play_here = true;
                    if (what == "play") commands.play = true;
                    else if (what == "pause") commands.pause = true;
                    else if (what == "stop") commands.stop = true;
                    else return reply(mcp::text_result("unknown action", true));
                    reply(mcp::text_result("asked: " + what + " (done with the next frame)"));
                },
        });
        endpoint->add_tool({
            .name = "show_window",
            .title = "Show a window",
            .description = "Brings a docked window to the front of its tabs (a snapshot of the whole editor window then shows it): "
                           "log (the Log, its kinds' ticks), assets (opened if closed), hierarchy, inspector, overlays (the map "
                           "overlays' window, opened if closed), track (the Track window, opened if closed), problems (the "
                           "track's Problems list, opened if closed), track_map (the Track map, opened if closed), fill (the Fill "
                           "tool's window, opened if closed), block (the Block tool's), make_prefab (\"Make a prefab\" of the chosen objects: the person names it), "
                           "materials (the project's shared materials, opened if closed), signalling (opened if closed), graph (the graphs' window, opened if closed).",
            .input_schema = object_schema({{"window", enum_schema({"log", "assets", "hierarchy", "inspector", "overlays", "track", "problems", "track_map", "consist", "fill", "block",
                                                                   "make_prefab", "materials", "signalling", "graph"},
                                                                  "Which window.")}},
                                          {"window"}),
            .changes = false,
            .call =
                [this](const json5::Value& args, const mcp::Reply& reply) {
                    const auto* which = args.find("window");
                    const std::string name = which && which->is_string() ? which->string : std::string();
                    if (name == "log") wanted_window = "###console";
                    else if (name == "assets") wanted_window = assets_window, assets_open = true;
                    else if (name == "hierarchy") wanted_window = "###inspector_tree";
                    else if (name == "inspector") wanted_window = "###inspector_properties";
                    else if (name == "overlays") wanted_window = "###editor_overlays", overlays.open_window();
                    else if (name == "track") wanted_window = "###editor_track", track.open_window();
                    else if (name == "problems") wanted_window = "###editor_track_issues", track.open_problems();
                    else if (name == "track_map") wanted_window = "###editor_track_map", track.open_track_map();
                    else if (name == "consist") wanted_window = "###editor_consist", consist.open_window();
                    else if (name == "fill") wanted_window = "###editor_fill", fill.open_window();
                    else if (name == "block") wanted_window = "###editor_block", block_edit.open_window();
                    else if (name == "make_prefab") objects.ask_prefab();
                    else if (name == "materials") wanted_window = "###editor_materials", materials.open_window();
                    else if (name == "signalling") open_signalling();
                    else if (name == "graph") wanted_window = GraphWindow::window, graphs.open_window();
                    else return reply(mcp::text_result("window: log, assets, hierarchy, inspector, overlays, track, problems, track_map, consist, fill, make_prefab, materials, signalling or graph", true));
                    reply(mcp::text_result("window: " + name + " (in front with the next frame)"));
                },
        });
        endpoint->add_tool({
            .name = "start_screen",
            .title = "Show or put away the start screen",
            .description = "The start screen covers the Edit picture while no project is open (New project, Open project, Convert "
                           "an RTS route, the recent projects). `show` false puts it away (the route is looked at, a snapshot of "
                           "the whole window shows the picture), true brings it back. editor_state says whether it is there.",
            .input_schema = object_schema({{"show", typed_schema("boolean", "Whether it is shown.")}}, {"show"}),
            .changes = false,
            .call =
                [this](const json5::Value& args, const mcp::Reply& reply) {
                    const auto* show_it = args.find("show");
                    if (!show_it || !show_it->is_boolean()) return reply(mcp::text_result("show: true or false", true));
                    start_shown = show_it->boolean;
                    reply(mcp::text_result(project.project() ? "start_screen: a project is open, it is not shown"
                                                             : start_shown ? "start_screen: shown" : "start_screen: put away"));
                },
        });
        endpoint->add_tool({
            .name = "switch_tab",
            .title = "Switch tab",
            .description = "Shows the Edit tab (the editor's camera, the world paused), the Play tab (the game's camera) or the "
                           "Map tab (the route's track map, a view only; a double click there moves the Edit camera).",
            .input_schema = object_schema({{"tab", enum_schema({"edit", "play", "map"}, "Which tab.")}}, {"tab"}),
            .changes = true,
            .call =
                [this](const json5::Value& args, const mcp::Reply& reply) {
                    const auto* which = args.find("tab");
                    if (!which || !which->is_string() || (which->string != "edit" && which->string != "play" && which->string != "map"))
                        return reply(mcp::text_result("tab: edit, play or map", true));
                    if (which->string == "map") wanted_map = true;
                    else wanted_tab = which->string == "play" ? Tab::play : Tab::edit;
                    reply(mcp::text_result("tab: " + which->string));
                },
        });
        endpoint->add_tool({
            .name = "select",
            .title = "Choose an object",
            .description = "Chooses what a click of the Select tool at x, y in the Edit picture meets (0..1 from its top left; "
                           "switches to the Edit tab), or nothing without x and y. The next frame's editor_state says what is chosen.",
            .input_schema = object_schema({{"x", typed_schema("number", "0 the picture's left edge, 1 its right.")},
                                           {"y", typed_schema("number", "0 its top edge, 1 its bottom.")}}),
            .changes = true,
            .call =
                [this](const json5::Value& args, const mcp::Reply& reply) {
                    if (!bridge.select) return reply(mcp::text_result("nothing to choose here", true));
                    const auto* x = args.find("x");
                    const auto* y = args.find("y");
                    const bool none = !x && !y;
                    if (!none && (!x || !y || !x->is_number() || !y->is_number() || x->number < 0.0 || x->number > 1.0
                                  || y->number < 0.0 || y->number > 1.0))
                        return reply(mcp::text_result("x and y: numbers 0..1, both or neither", true));
                    wanted_tab = Tab::edit;
                    // The live world: its objects by the GPU's ids.
                    if (objects.active() && bridge.pick) {
                        if (none) {
                            objects.world().choose_none();
                            return reply(mcp::text_result("nothing chosen"));
                        }
                        const auto fx = static_cast<float>(x->number), fy = static_cast<float>(y->number);
                        objects.pick_and_choose(fx - 0.004f, fy - 0.004f, fx + 0.004f, fy + 0.004f, ChooseMode::replace, false,
                                                [reply](const std::string& chosen) { reply(mcp::text_result(chosen)); });
                        return;
                    }
                    if (!none) work = Work::map; // as a click there
                    const auto error = bridge.select(none ? 0.0 : x->number, none ? 0.0 : y->number, none);
                    reply(error.empty() ? mcp::text_result(none ? "nothing chosen" : "clicked: editor_state says what is chosen")
                                        : mcp::text_result(error, true));
                },
        });
        endpoint->add_tool({
            .name = "asset_picture",
            .title = "A file's picture",
            .description = "A small picture (PNG, 256 px) of a model (.s, .gltf, .glb, .obj, .fbx) or an image (.ace, .png, .jpg, .tga, .bmp, .dds) "
                           "as the game reads it: a model drawn from the front right and above, lit, its textures on. path is the "
                           "game's file path (VFS), e.g. ROUTES/<route>/SHAPES/x.s or a project's built Models/x.glb as "
                           "ROUTES/<route id>/Models/x.glb; or a prefab's file from the project's Content: all of it. The Assets "
                           "window shows the same file chosen.",
            .input_schema = object_schema({{"path", typed_schema("string", "The file's VFS path.")}}, {"path"}),
            .call =
                [this](const json5::Value& args, const mcp::Reply& reply) {
                    const auto* path = args.find("path");
                    if (!path || !path->is_string()) return reply(mcp::text_result("path: the file's VFS path", true));
                    const auto parsed = core::VirtualPath::parse(path->string);
                    if (!parsed) return reply(mcp::text_result("not a path: " + path->string, true));
                    if (!bridge.thumbnail) return reply(mcp::text_result("no pictures here", true));
                    assets_open = true;
                    if (const auto prefab = prefab_source(parsed->str()); !prefab.empty()) assets.reveal_source = prefab;
                    else assets.reveal = parsed->str();
                    pictures_waiting.push_back({parsed->str(), reply});
                },
        });
        endpoint->add_tool({
            .name = "open_project_route",
            .title = "Open the project's route",
            .description = "When the game shows another route than the open project's built one (an RTS route after a conversion), "
                           "objects are not edited: this closes the editor and starts it again on the project's built route with the "
                           "project open (the same flags; the MCP server back on the same port and token in a few seconds).",
            .input_schema = object_schema({}),
            .changes = true,
            .call =
                [this](const json5::Value&, const mcp::Reply& reply) {
                    if (!project.project()) return reply(mcp::text_result("no project is open", true));
                    const auto* shown = frame.route_content.get();
                    if (shown && shown->manifest() && shown->manifest()->id == project.project()->id)
                        return reply(mcp::text_result("the game shows the project's route already"));
                    if (project.building()) return reply(mcp::text_result("the project is being built: ask again when it ends", true));
                    if (!project_route_built()) return reply(mcp::text_result("the project's route is not built: build_route first", true));
                    if (!open_project_route())
                        return reply(mcp::text_result("something is not saved: the user is asked in the editor (objects_history save first to go without the question)", true));
                    reply(mcp::text_result("starting again on " + project.project()->id + ": the server answers again in a few seconds"));
                },
        });
        endpoint->add_tool({
            .name = "set_tool",
            .title = "Choose the Edit tool",
            .description = "The Edit tab's tool: select, move or rotate (move and rotate work the chosen lamp's gizmo until objects "
                           "move, stage 3), scale, terrain (the ground's brushes in the picture; terrain_stroke works without it), "
                           "track (laying pieces and drawing track in the picture; track_lay_piece and track_draw work without it), "
                           "track_objects (signals placed and dragged along the track in the picture; track_place_signal and "
                           "track_object_attach work without it), fill (the scatter brush and rows of objects in the picture; "
                           "scatter_stroke and row_place work without it). terrain_mode (with terrain): the Ground window's mode, brushes, "
                           "add_tiles (a grid of the empty squares in the picture, a click makes ground), remove_tiles (a click "
                           "removes the tile under it) or geodata (a click loads the tile's relief from elevation data); "
                           "terrain_add_tiles, terrain_remove_tile and terrain_geodata work without it. fill_mode (with fill): the Fill "
                           "window's mode, brush, row, road, platform or fence. block: blocks drawn over a grid; block_mode, draw, faces, "
                           "edges, corners or cut; grid, its step in metres (0.1, 0.25, 0.5 or 1). figure_create and block_edit work without it.",
            .input_schema = object_schema({{"tool", enum_schema({"select", "move", "rotate", "scale", "terrain", "track", "track_objects", "fill", "block"}, "The tool.")},
                                           {"block_mode", enum_schema({"draw", "faces", "edges", "corners", "cut"}, "The Block window's mode.")},
                                           {"grid", typed_schema("number", "The Block tool's grid, metres.")},
                                           {"fill_mode", enum_schema({"brush", "row", "road", "platform", "fence"}, "The Fill window's mode.")},
                                           {"terrain_mode", enum_schema({"brushes", "add_tiles", "remove_tiles", "geodata"}, "The Ground window's mode.")}},
                                          {"tool"}),
            .changes = true,
            .call =
                [this](const json5::Value& args, const mcp::Reply& reply) {
                    const auto* which = args.find("tool");
                    if (const auto* mode = args.find("terrain_mode"); mode && mode->is_string()) {
                        constexpr const char* modes[] = {"brushes", "add_tiles", "remove_tiles", "geodata"};
                        for (std::size_t m = 0; m < std::size(modes); ++m)
                            if (mode->string == modes[m]) terrain.set_mode(static_cast<TerrainMode>(m));
                    }
                    if (const auto* mode = args.find("fill_mode"); mode && mode->is_string()) fill.set_mode(mode->string);
                    if (const auto* mode = args.find("block_mode"); mode && mode->is_string()) block_edit.set_mode(mode->string);
                    if (const auto* step = args.find("grid"); step && step->is_number()) block_edit.set_grid(step->number);
                    if (which && which->is_string())
                        for (int i = 0; i < ready_tools; ++i)
                            if (which->string == tool_ids[i]) {
                                tool = static_cast<Tool>(i);
                                return reply(mcp::text_result("tool: " + which->string));
                            }
                    reply(mcp::text_result("tool: select, move, rotate, scale, terrain, track, track_objects, fill or block", true));
                },
        });
        objects.add_tools(*endpoint);
        blocks.add_tools(*endpoint);
        block_edit.add_tools(*endpoint);
        links.add_tools(*endpoint);
        moves.add_tools(*endpoint);
        endpoint->add_tool({
            .name = "assets_view",
            .title = "The Assets window",
            .description = "Shows a file or a folder of the open project in the Assets window (opened, its project tab in front): the "
                           "file chosen, its picture, where it is used and what it needs beside the list. view: the list as a table or "
                           "as tiles with pictures, tile_size theirs. For the person to look at, or before a snapshot with windows.",
            .input_schema = object_schema({{"file", typed_schema("string", "A file in Content to choose (\"SHAPES/box.s\").")},
                                           {"folder", typed_schema("string", "A folder of Content to open (\"\": Content itself).")},
                                           {"game_folder", typed_schema("string", "A folder of the game's files instead (\"GLOBAL/SHAPES\").")},
                                           {"search", typed_schema("string", "Files of the whole project by a part of the name (\"\": none).")},
                                           {"view", enum_schema({"table", "tiles"}, "How the files are listed.")},
                                           {"tile_size", typed_schema("number", "A tile's side, 96..256 pixels.")}}),
            .changes = false,
            .call =
                [this](const json5::Value& args, const mcp::Reply& reply) {
                    if (!project.project()) return reply(mcp::text_result("no project is open (File > Open project)", true));
                    assets_open = true;
                    wanted_window = assets_window;
                    std::error_code ec;
                    if (const auto* folder = args.find("folder"); folder && folder->is_string()) {
                        const auto place = project::source_file(*project.project(), {project::Root::content, folder->string});
                        if (!folder->string.empty() && !std::filesystem::is_directory(place, ec)) return reply(mcp::text_result("no such folder: " + folder->string, true));
                        assets.source_folder = folder->string;
                        assets.show_sources = true;
                    }
                    if (const auto* file = args.find("file"); file && file->is_string() && !file->string.empty()) {
                        if (!std::filesystem::is_regular_file(project::source_file(*project.project(), {project::Root::content, file->string}), ec))
                            return reply(mcp::text_result("no such file: " + file->string, true));
                        assets.reveal_source = file->string;
                    }
                    if (const auto* folder = args.find("game_folder"); folder && folder->is_string()) {
                        const auto path = core::VirtualPath::parse(folder->string);
                        if (!path) return reply(mcp::text_result("not a path: " + folder->string, true));
                        assets.folder = *path;
                        assets.show_game = true;
                    }
                    if (const auto* search = args.find("search"); search && search->is_string())
                        std::snprintf(assets.source_filter, sizeof assets.source_filter, "%s", search->string.c_str());
                    if (const auto* view = args.find("view"); view && view->is_string()) assets.tiles.on = view->string == "tiles";
                    if (const auto* size = args.find("tile_size"); size && size->is_number())
                        assets.tiles.size = std::clamp(static_cast<float>(size->number), TileView::least, TileView::most);
                    reply(mcp::text_result("shown with the next frames"));
                },
        });
        terrain.add_tools(*endpoint);
        track.add_tools(*endpoint);
        track_aids.add_tools(*endpoint);
        track_parts.add_tools(*endpoint);
        track_move.add_tools(*endpoint, objects.world());
        track_objects.add_tools(*endpoint);
        fill.add_tools(*endpoint);
        track_ground.add_tools(*endpoint);
        signalling.add_tools(*endpoint);
        overlays.add_tools(*endpoint);
        consist.add_tools(*endpoint);
        materials.add_tools(*endpoint);
        graphs.add_tools(*endpoint);
        from_disk.add_tools(*endpoint);
        cars.add_tools(
            *endpoint, [this] { return work == Work::car && cars.view().item() ? std::vector<StockItem>{*cars.view().item()} : consist.chosen_files(); },
            [this](const StockItem& item) { open_car(item); });
        endpoint->add_resource({
            .uri = "openrts://editor/state",
            .name = "Editor state",
            .description = "The editor's and the game's state (as the editor_state tool).",
            .mime_type = "application/json",
            .read = [this] { return state_json(); },
        });
        endpoint->add_resource({
            .uri = "openrts://editor/log",
            .name = "Game log",
            .description = "The last 200 lines of the game's log.",
            .mime_type = "text/plain",
            .read = [this] { return bridge.log_tail ? bridge.log_tail(200, 0, {}) : std::string{}; },
        });
        // The editor's documents (English, for the model): beside the program
        // in a release (sdk/editor), the repository's docs in a build of it.
        for (const auto& [name, title] : {std::pair<std::string, std::string>{"editor", "The map editor's plan and what is built"},
                                          {"scene", "Scenes: objects and components, their files"},
                                          {"assets", "Assets: importing, building, hot reload"}}) {
            endpoint->add_resource({
                .uri = "openrts://editor/docs/" + name,
                .name = title,
                .description = "docs/" + name + ".md of openRTS.",
                .mime_type = "text/markdown",
                .read = [name] { return editor_document(name); },
            });
        }
        endpoint->add_resource_template({
            .uri_template = "openrts://editor/scene/{tile_x}/{tile_z}",
            .name = "A scene of the live world",
            .description = "A tile's scene as its file has it (JSON5), the edits not yet saved in it; "
                           "openrts://editor/scene/route is the route's scene, openrts://editor/scene/track the track scene. objects_tree lists "
                           "the scenes.",
            .mime_type = "application/json5",
            .read = [this](const std::string& uri) -> std::optional<std::string> {
                auto& world = objects.world();
                if (!world.active()) return std::nullopt;
                const auto rest = uri.substr(std::string_view("openrts://editor/scene/").size());
                SceneKey key{.route = true};
                if (rest == "track") key = SceneKey::track_scene();
                else if (rest != "route") {
                    const auto slash = rest.find('/');
                    if (slash == std::string::npos) return std::nullopt;
                    try {
                        std::size_t used_x = 0, used_z = 0;
                        const auto x = std::stoi(rest.substr(0, slash), &used_x);
                        const auto z = std::stoi(rest.substr(slash + 1), &used_z);
                        if (used_x != slash || used_z != rest.size() - slash - 1) return std::nullopt;
                        key = SceneKey::tile(x, z);
                    } catch (const std::exception&) {
                        return std::nullopt;
                    }
                }
                const auto scenes = world.scenes();
                if (std::find(scenes.begin(), scenes.end(), key) == scenes.end()) return std::nullopt;
                const auto* s = world.scene(key);
                if (!s) return std::nullopt;
                return scene::save_scene(*s);
            },
        });
    }

    void apply_mcp() {
        server.stop();
        endpoint.reset();
        mcp_error.clear();
        if (!mcp.enabled) return;
        make_endpoint();
        std::string error;
        if (!server.start(mcp.port, [this](const mcp::HttpRequest& r) { return endpoint->handle(r); }, error)) {
            mcp_error = error;
            std::cout << trf("MCP: the server did not start: %s", error.c_str()) << std::endl;
            return;
        }
        endpoint->set_port(server.port());
        std::cout << trf("MCP: the editor's server waits on http://127.0.0.1:%u/mcp", static_cast<unsigned>(server.port())) << std::endl;
    }

    // assets_find: the project's sources or the game's files by name.
    [[nodiscard]] mcp::ToolResult find_files(const json5::Value& args) const {
        namespace fs = std::filesystem;
        const auto text_of = [&](const char* name) {
            const auto* v = args.find(name);
            return v && v->is_string() ? v->string : std::string{};
        };
        const auto wanted = core::fold_case(text_of("text"));
        auto where = text_of("in");
        if (where.empty()) where = project.project() ? "project" : "game";
        auto folder = text_of("folder");
        const auto offset = static_cast<std::size_t>(std::clamp(number_of(args.find("offset"), 0.0), 0.0, 1e9));
        const auto limit = static_cast<std::size_t>(std::clamp(number_of(args.find("limit"), 100.0), 1.0, 500.0));
        // Every match by path, then the page.
        std::vector<std::pair<std::string, json5::Value>> found;
        std::vector<json5::Value> unread; // folders whose files are not known
        if (where == "project") {
            if (!project.project()) return mcp::text_result("no project is open", true);
            while (folder.ends_with('/')) folder.pop_back();
            const auto walk = project::walk_files(project::source_file(*project.project(), {project::Root::content, folder}));
            for (const auto& u : walk.unread)
                unread.push_back(mcp::object_value({{"folder", mcp::string_value(folder.empty() || u.path.empty() ? folder + u.path : folder + "/" + u.path)}, {"error", mcp::string_value(u.why)}}));
            for (const auto& file : walk.files) {
                const auto relative = folder.empty() ? file.path : folder + "/" + file.path;
                const auto folded = core::fold_case(relative);
                if (folded.ends_with(".import.json5")) continue;
                if (!wanted.empty() && folded.find(wanted) == std::string::npos) continue;
                const auto view = project.source(relative);
                using State = project::SourceState::State;
                const char* state = !view.known                       ? "not built"
                                  : view.stale                        ? "changed"
                                  : view.state == State::failed       ? "failed"
                                  : view.state == State::carried      ? "carried"
                                                                      : "built";
                std::vector<std::pair<std::string, json5::Value>> m{{"source", mcp::string_value(relative)}, {"state", mcp::string_value(state)}};
                if (!view.message.empty()) m.emplace_back("message", mcp::string_value(view.message));
                found.emplace_back(relative, mcp::object_value(std::move(m)));
            }
        } else if (where == "game") {
            const auto vfs = bridge.vfs ? bridge.vfs() : nullptr;
            if (!vfs) return mcp::text_result("the game has no files yet", true);
            if (folder.empty()) {
                if (!frame.route_content) return mcp::text_result("no route is shown: give folder", true);
                folder = frame.route_content->route().str();
            }
            const auto root = core::VirtualPath::parse(folder);
            if (!root) return mcp::text_result("not a path: " + folder, true);
            std::vector<core::VirtualPath> stack{*root};
            constexpr std::size_t most = 200000;
            std::size_t seen = 0;
            while (!stack.empty() && seen < most) {
                const auto here = stack.back();
                stack.pop_back();
                for (const auto& entry : vfs->list(here)) {
                    if (entry.directory) {
                        stack.push_back(entry.path);
                        continue;
                    }
                    ++seen;
                    auto path = entry.path.str();
                    if (!wanted.empty() && core::fold_case(path).find(wanted) == std::string::npos) continue;
                    found.emplace_back(path, mcp::object_value({{"path", mcp::string_value(path)}, {"size", number(static_cast<double>(entry.size))}}));
                }
            }
        } else {
            return mcp::text_result("in: project or game", true);
        }
        std::sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return core::fold_case(a.first) < core::fold_case(b.first); });
        std::vector<json5::Value> page;
        for (std::size_t i = offset; i < found.size() && page.size() < limit; ++i) page.push_back(std::move(found[i].second));
        std::vector<std::pair<std::string, json5::Value>> result{
            {"in", mcp::string_value(where)},
            {"matched", number(static_cast<double>(found.size()))},
            {"files", mcp::array_value(std::move(page))},
        };
        if (!unread.empty()) result.emplace_back("unread", mcp::array_value(std::move(unread)));
        return mcp::text_result(json5::write(mcp::object_value(std::move(result)), {.strict = true}));
    }

    // What the built route carries of the project's Trains/, for MCP.
    [[nodiscard]] static json5::Value built_trains_json(const project::BuiltTrains& trains) {
        const auto texts = [](const std::vector<std::string>& list) {
            auto out = mcp::array_value();
            for (const auto& text : list) out.items.push_back(mcp::string_value(text));
            return out;
        };
        auto problems = mcp::array_value();
        for (const auto& problem : trains.problems) {
            using Kind = project::TrainProblem::Kind;
            auto one = mcp::object_value({
                {"file", mcp::string_value(project::shown_name(problem.source))},
                {"kind", mcp::string_value(problem.kind == Kind::no_cars ? "no_cars" : problem.kind == Kind::unreadable ? "unreadable" : "no_car")},
                {"text", mcp::string_value(project::train_problem_text(problem))},
            });
            if (!problem.cars.empty()) mcp::set_member(one, "cars", texts(problem.cars));
            problems.items.push_back(std::move(one));
        }
        return mcp::object_value({{"files", mcp::number_value(static_cast<double>(trains.files))},
                                  {"consists", texts(trains.consists)},
                                  {"cars", texts(trains.cars)},
                                  {"problems", std::move(problems)}});
    }

    [[nodiscard]] std::string state_json() const {
        auto state = mcp::object_value({
            {"tab", mcp::string_value(tab == Tab::edit ? "edit" : "play")},
            {"work", mcp::string_value(work == Work::map ? "map" : work == Work::consist ? "consist" : "car")},
            {"tool", mcp::string_value(tool_ids[static_cast<int>(tool)])},
            {"preview", mcp::string_value([&] {
                 for (const auto& m : modes)
                     if (m.material_view == material_view) return std::string(m.key);
                 return std::string("final");
             }())},
            {"session", mcp::boolean_value(frame.session)},
            {"paused", mcp::boolean_value(frame.paused)},
            {"loading", mcp::boolean_value(frame.loading)},
            {"maximized", mcp::boolean_value(maximized)},
            {"start_screen", mcp::boolean_value(start_visible())},
            {"play_note", mcp::string_value(play.message().empty() ? frame.session_note : play.message())},
            {"view_size", mcp::array_value({number(target_width), number(target_height)})},
            {"camera_speed", number(camera_speed)},
        });
        if (const auto& p = project.project()) {
            const auto report = project.last_report();
            auto built = mcp::object_value({
                {"id", mcp::string_value(p->id)},
                {"folder", mcp::string_value(utf8_path(p->root))},
                {"output", mcp::string_value(utf8_path(project.output()))},
                {"building", mcp::boolean_value(project.building())},
                {"status", mcp::string_value(project.status())},
            });
            if (report) {
                mcp::set_member(built, "last_build", mcp::object_value({
                    {"built", number(static_cast<double>(report->built))},
                    {"unchanged", number(static_cast<double>(report->skipped))},
                    {"failed", number(static_cast<double>(report->failed))},
                    {"deleted", number(static_cast<double>(report->deleted.size()))},
                    {"error", mcp::string_value(report->error)},
                    {"trains", built_trains_json(report->trains)},
                }));
            }
            mcp::set_member(state, "project", built);
        }
        {
            auto& world = const_cast<ObjectsEditor&>(objects).world();
            mcp::set_member(state, "objects", mcp::object_value({
                {"active", mcp::boolean_value(objects.active())},
                {"status", mcp::string_value(objects.status())},
                {"chosen", number(static_cast<double>(world.choice().size()))},
                {"unsaved_scenes", number(static_cast<double>(world.unsaved().size()))},
                {"unsaved_models", number(static_cast<double>(world.unsaved_models().size()))},
                {"undo_next", mcp::string_value(world.undo().undo_name())},
            }));
            auto& ground = const_cast<TerrainTools&>(terrain);
            auto brush = ground.settings_json();
            mcp::set_member(brush, "unsaved_tiles", number(static_cast<double>(ground.unsaved())));
            mcp::set_member(brush, "previewing_heightmap", mcp::boolean_value(ground.previewing()));
            constexpr const char* modes[] = {"brushes", "add_tiles", "remove_tiles", "geodata"};
            mcp::set_member(brush, "mode", mcp::string_value(modes[static_cast<std::size_t>(ground.mode())]));
            mcp::set_member(brush, "new_tile_height", number(ground.new_tile_height));
            mcp::set_member(brush, "trash_items", number(static_cast<double>(ground.trash().size())));
            for (auto& [name, value] : brush.members)
                if (name == "geodata") mcp::set_member(value, "place", ground.geodata_place());
            mcp::set_member(state, "terrain", std::move(brush));
        }
        if (project.project()) {
            const auto& last = autosave->last();
            auto kept = mcp::object_value({
                {"time", number(static_cast<double>(last.time))},
                {"parts", number(static_cast<double>(last.parts))},
                {"files_written", number(static_cast<double>(last.files))},
                {"bytes_written", number(static_cast<double>(last.bytes))},
                {"slowest_frame_ms", number(last.slowest_ms)},
                {"copies", number(static_cast<double>(last.copies))},
                {"settled", mcp::boolean_value(autosave->settled())},
                {"error", mcp::string_value(last.error)},
            });
            if (const auto* waiting = autosave->waiting()) {
                std::vector<json5::Value> parts, newer;
                for (const auto& part : waiting->parts) parts.push_back(mcp::string_value(part.unit.kind + " " + part.unit.name));
                for (const auto& unit : waiting->newer) newer.push_back(mcp::string_value(unit.kind + " " + unit.name));
                mcp::set_member(kept, "waiting", mcp::object_value({{"time", number(static_cast<double>(waiting->time))},
                                                                    {"parts", mcp::array_value(std::move(parts))},
                                                                    {"saved_later", mcp::array_value(std::move(newer))}}));
            }
            mcp::set_member(state, "autosave", std::move(kept));
        }
        if (bridge.state) {
            const auto game = json5::parse(bridge.state());
            if (game.ok()) mcp::set_member(state, "game", *game.value);
        }
        return json5::write(state, {.strict = true});
    }

    // The windows' default places (stage 1.1): the tree on the left, the
    // inspector and the settings on the right, the log and the assets
    // below, Edit and Play in the middle.
    void build_layout(const ImGuiViewport* viewport) {
        ImGui::DockBuilderRemoveNode(dock_id);
        ImGui::DockBuilderAddNode(dock_id, ImGuiDockNodeFlags_DockSpace);
        ImGui::DockBuilderSetNodeSize(dock_id, viewport->WorkSize);
        // The windows round the picture as large as their words need, not a
        // share of the editor's: in a small one the picture keeps the room.
        // (The bars' room is off the work size from the second frame on.)
        const float wide = (std::max)(viewport->WorkSize.x, 1.0f);
        const float high =
            (std::max)(viewport->WorkSize.y < viewport->Size.y ? viewport->WorkSize.y : viewport->Size.y - ImGui::GetFrameHeight() * 4.0f, 1.0f);
        const float left_wide = std::clamp(wide * 0.16f, look::px(200.0f), look::px(340.0f));
        // (At 280 the Inspector's X, Y, Z still stand in one row.)
        const float right_wide = std::clamp(wide * 0.20f, look::px(280.0f), look::px(420.0f));
        // (The Assets window's bars and one row of its tiles.)
        const float bottom_high = std::clamp(high * 0.30f, look::px(170.0f), look::px(340.0f));
        ImGuiID centre = dock_id;
        const ImGuiID left = ImGui::DockBuilderSplitNode(centre, ImGuiDir_Left, (std::min)(left_wide / wide, 0.30f), nullptr, &centre);
        const ImGuiID right =
            ImGui::DockBuilderSplitNode(centre, ImGuiDir_Right, (std::min)(right_wide / (std::max)(wide - left_wide, 1.0f), 0.40f), nullptr, &centre);
        const ImGuiID bottom = ImGui::DockBuilderSplitNode(centre, ImGuiDir_Down, (std::min)(bottom_high / high, 0.40f), nullptr, &centre);
        ImGui::DockBuilderDockWindow(edit_window, centre);
        ImGui::DockBuilderDockWindow(play_window, centre);
        ImGui::DockBuilderDockWindow("###editor_map", centre); // the viewer's track map (track_control.cpp)
        ImGui::DockBuilderDockWindow(GraphWindow::window, centre);
        ImGui::DockBuilderDockWindow("###inspector_tree", left);
        ImGui::DockBuilderDockWindow("###inspector_properties", right);
        ImGui::DockBuilderDockWindow("###inspector_model", right);
        ImGui::DockBuilderDockWindow("###viewer", right);
        ImGui::DockBuilderDockWindow("###editor_materials", right);
        ImGui::DockBuilderDockWindow("###console", bottom);
        ImGui::DockBuilderDockWindow(assets_window, bottom);
        ImGui::DockBuilderDockWindow(mcp_window, bottom);
        ImGui::DockBuilderFinish(dock_id);
        consist_place = ConsistPlace::wanted;
        wanted_tab = Tab::edit;
    }

    // The consist's window the first time it shows, and after the layout is
    // set back: at the bottom, as wide as the editor and half as high (a
    // train, its cars and their settings side by side), the windows of the
    // strip that was there (the Log, Assets) beside it as tabs.
    void place_consist() {
        auto* window = ImGui::FindWindowByName("###editor_consist");
        if (!consist.window_open()) return;
        if (!window && !ImGui::FindWindowSettingsByID(ImHashStr("###editor_consist"))) consist_place = ConsistPlace::wanted;
        if (!window || consist_place == ConsistPlace::own) return;
        if (consist_place == ConsistPlace::made) {
            if (!window->DockNode) return; // docked with the next frame
            if (const auto* strip = ImGui::FindWindowByName(assets_window); strip && strip->DockNode && strip->DockNode != window->DockNode) {
                strip_low = strip->DockNode->Size.y;
                std::vector<std::string> names;
                for (const auto* tab : strip->DockNode->Windows) names.emplace_back(tab->Name);
                for (const auto& name : names) ImGui::DockBuilderDockWindow(name.c_str(), window->DockNode->ID);
            }
            wanted_window = "###editor_consist";
            consist_place = ConsistPlace::own;
            return;
        }
        auto* root = ImGui::DockBuilderGetNode(dock_id);
        if (!root || !root->HostWindow || root->Size.y <= 1.0f) return;
        const float full = root->Size.y, high = consist_height(full);
        // The ratio is the upper part's.
        ImGui::DockContextQueueDock(ImGui::GetCurrentContext(), root->HostWindow, root, window, ImGuiDir_Down, 1.0f - high / full, true);
        consist_place = ConsistPlace::made;
    }

    // A car's Studio is at least half as high as the screen: what stands
    // under it gives way, and has its height back once the car leaves the
    // Studio (unless it was given another by hand).
    void room_for_car() {
        const auto set_low = [](ImGuiDockNode& low, const float height) {
            low.SizeRef.y = height;
            low.ParentNode->ChildNodes[0]->SizeRef.y = low.ParentNode->Size.y - height - ImGui::GetStyle().DockingSeparatorSize;
        };
        if (!car_studio) {
            for (auto one = gave_way.rbegin(); one != gave_way.rend(); ++one)
                if (auto* low = ImGui::DockBuilderGetNode(one->node); low && low->ParentNode && std::abs(low->Size.y - one->now) < 1.5f) set_low(*low, one->before);
            gave_way.clear();
            studio_roomy = false;
            return;
        }
        const auto* window = ImGui::FindWindowByName(studio_window);
        if (studio_roomy || ImGui::IsAnyMouseDown() || !window || !window->DockNode || window->DockNode->Size.y <= 1.0f) return;
        studio_roomy = true;
        const float least = ImGui::GetFontSize() * 12.0f; // what gives way keeps
        float wanted = std::ceil(ImGui::GetMainViewport()->Size.y * 0.5f) - window->DockNode->Size.y;
        for (auto* node = window->DockNode; node->ParentNode && wanted > 0.0f; node = node->ParentNode) {
            auto* parent = node->ParentNode;
            if (parent->SplitAxis != ImGuiAxis_Y || parent->ChildNodes[0] != node) continue;
            auto& low = *parent->ChildNodes[1];
            const float given = (std::min)(wanted, low.Size.y - least);
            if (given <= 0.0f) continue;
            gave_way.push_back({.node = low.ID, .before = low.Size.y, .now = low.Size.y - given});
            set_low(low, low.Size.y - given);
            wanted -= given;
        }
    }

    // The strip under the picture (the Log, Assets) is as high as the
    // consist's window needs only while that one is open in it.
    float strip_low = 0.0f, strip_high = 0.0f; // its heights without and with it (0: not seen yet)
    bool consist_shown = false, consist_in_strip = false;
    bool consist_put_away = false; // seen closed: opened again it needs its room (open from the start it has what it was left)
    // Half the editor's height, more in a small one.
    [[nodiscard]] static float consist_height(const float full) { return (std::min)((std::max)(full * 0.5f, ImGui::GetFontSize() * 34.0f), full * 0.6f); }
    void follow_consist() {
        const auto* window = ImGui::FindWindowByName("###editor_consist");
        const auto* strip = ImGui::FindWindowByName(assets_window);
        const auto* root = ImGui::DockBuilderGetNode(dock_id);
        const bool shown = consist.window_open();
        if (!strip || !strip->DockNode || !root || consist_place != ConsistPlace::own) return;
        const auto* node = strip->DockNode;
        const auto height = [&](const float high) { ImGui::DockBuilderSetNodeSize(node->ID, {node->Size.x, high}); };
        if (shown && window && window->DockNode) {
            const bool in_strip = window->DockNode == node;
            const float needs = strip_high > 0.0f ? strip_high : consist_height(root->Size.y);
            if (in_strip && !consist_shown && consist_put_away && needs > node->Size.y) {
                strip_low = node->Size.y;
                height(needs);
            } else if (in_strip) {
                strip_high = node->Size.y;
            }
            consist_in_strip = in_strip;
            consist_shown = true;
        } else if (!shown && consist_shown) {
            const float low = strip_low > 0.0f ? strip_low : std::clamp(root->Size.y * 0.30f, look::px(170.0f), look::px(340.0f));
            if (consist_in_strip && node->Size.y > low) height(low);
            consist_shown = false;
        }
        consist_put_away = consist_put_away || !shown;
    }

    // ImGui gives the centre what the windows round it leave: in a smaller
    // editor's window (or one the places were saved in a larger one for)
    // nothing. Each of them takes half of the room at most then.
    ImVec2 room_for{};
    float room_scale = 0.0f; // the interface's scale the places are for (0: not seen yet)
    void keep_picture_room(const ImGuiViewport* viewport) {
        const ImVec2 size = viewport->WorkSize;
        const float scale = look::px(100.0f), grown = room_scale > 0.0f ? scale / room_scale : 1.0f;
        const bool same = size.x == room_for.x && size.y == room_for.y && grown == 1.0f;
        fit_floating(viewport, !same);
        if (same) return;
        room_for = size;
        room_scale = scale;
        strip_low *= grown;
        strip_high *= grown;
        // The centre and what it stands in, up to the root. Not by the root's
        // own CentralNode: a window taken out of the dock (the strip's, when
        // the consist's window comes up under it) merges two places into one
        // and frees the centre's, and the root names it till the dock space
        // is next drawn.
        std::vector<ImGuiDockNode*> path;
        const auto to_centre = [&](const auto& self, ImGuiDockNode* node) -> bool {
            if (!node) return false;
            const bool here = node->IsLeafNode() ? node->IsCentralNode() : self(self, node->ChildNodes[0]) || self(self, node->ChildNodes[1]);
            if (here) path.push_back(node);
            return here;
        };
        to_centre(to_centre, ImGui::DockBuilderGetNode(dock_id));
        ImVec2 room = size;
        for (std::size_t i = path.size(); i-- > 1;) {
            auto* split = path[i];
            if (split->SplitAxis != ImGuiAxis_X && split->SplitAxis != ImGuiAxis_Y) continue;
            const auto axis = split->SplitAxis;
            auto* beside = split->ChildNodes[split->ChildNodes[0] == path[i - 1] ? 1 : 0];
            if (!beside) continue;
            beside->SizeRef[axis] = (std::min)(beside->SizeRef[axis] * grown, room[axis] * 0.5f);
            if (beside->IsVisible) room[axis] -= beside->SizeRef[axis];
        }
    }

    // A window outside the dock whole in the editor's: as it comes up, and
    // when the editor's window becomes another size.
    void fit_floating(const ImGuiViewport* viewport, const bool all) {
        for (auto* window : ImGui::GetCurrentContext()->Windows) {
            if (!window->WasActive || window->RootWindow != window || window->DockNode || !(all || window->Appearing)) continue;
            if (window->Flags & (ImGuiWindowFlags_ChildWindow | ImGuiWindowFlags_Popup | ImGuiWindowFlags_Tooltip | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove))
                continue;
            const ImVec2 size{(std::min)(window->SizeFull.x, viewport->WorkSize.x), (std::min)(window->SizeFull.y, viewport->WorkSize.y)};
            if (size.x < window->SizeFull.x || size.y < window->SizeFull.y) ImGui::SetWindowSize(window, size, ImGuiCond_Always);
            const ImVec2 at{std::clamp(window->Pos.x, viewport->WorkPos.x, viewport->WorkPos.x + viewport->WorkSize.x - size.x),
                            std::clamp(window->Pos.y, viewport->WorkPos.y, viewport->WorkPos.y + viewport->WorkSize.y - size.y)};
            if (at.x != window->Pos.x || at.y != window->Pos.y) ImGui::SetWindowPos(window, at, ImGuiCond_Always);
        }
    }

    void menu_bar() {
        if (!ImGui::BeginMainMenuBar()) return;
        if (ImGui::BeginMenu(tr("File"))) {
            if (ImGui::MenuItem(tr("New project..."))) new_open = true;
            if (ImGui::MenuItem(tr("Open project..."))) open_open = true;
            if (ImGui::BeginMenu(tr("Recent projects"), !project.recent.empty())) {
                std::optional<std::string> chosen;
                for (const auto& r : project.recent)
                    if (ImGui::MenuItem(r.c_str())) chosen = r;
                ImGui::EndMenu();
                if (chosen) open_project_or_say(*chosen);
            }
            if (ImGui::MenuItem(tr("Close the project"), nullptr, false, project.project().has_value())) close_project();
            if (ImGui::MenuItem(tr("Convert an RTS route..."), nullptr, false, !project.building() && !project.converting())) convert_open = true;
            ImGui::Separator();
            const auto unsaved = objects.world().unsaved().size() + objects.world().unsaved_models().size() + terrain.unsaved() + fill.unsaved() + (signalling.data().unsaved() ? 1 : 0) + graphs.unsaved();
            if (ImGui::MenuItem(unsaved ? trf("Save (%zu changed)", unsaved).c_str() : tr("Save"), "Ctrl+S", false, unsaved > 0)) {
                std::string error;
                objects.save(error);
                if (graphs.unsaved() > 0 && !graphs.save_all(error)) look::toast(look::Icon::error, error, look::Tone::bad, 6.0f);
            }
            if (ImGui::MenuItem(tr("Import..."), nullptr, false, project.project().has_value())) from_disk.choose_files();
            ImGui::Separator();
            if (ImGui::MenuItem(tr("Save the windows' layout"))) ImGui::SaveIniSettingsToDisk(layout_text.c_str());
            ImGui::Separator();
            if (ImGui::MenuItem(tr("Quit"))) commands.quit = true;
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu(tr("Edit"))) {
            if (auto* own = graphs.undo()) {
                // The graph window's, while it is the one worked in.
                const std::string undo_label = own->can_undo() ? trf("Undo: %s", own->undo_name().c_str()) : std::string(tr("Undo"));
                const std::string redo_label = own->can_redo() ? trf("Redo: %s", own->redo_name().c_str()) : std::string(tr("Redo"));
                if (ImGui::MenuItem(undo_label.c_str(), "Ctrl+Z", false, own->can_undo())) own->undo();
                if (ImGui::MenuItem(redo_label.c_str(), "Ctrl+Y", false, own->can_redo())) own->redo();
            } else {
                auto& world = objects.world();
                auto& undo = world.undo();
                const std::string undo_label = undo.can_undo() ? trf("Undo: %s", undo.undo_name().c_str()) : std::string(tr("Undo"));
                const std::string redo_label = undo.can_redo() ? trf("Redo: %s", undo.redo_name().c_str()) : std::string(tr("Redo"));
                if (ImGui::MenuItem(undo_label.c_str(), "Ctrl+Z", false, undo.can_undo() && !world.stepping())) undo.undo();
                if (ImGui::MenuItem(redo_label.c_str(), "Ctrl+Y", false, undo.can_redo() && !world.stepping())) undo.redo();
            }
            ImGui::Separator();
            if (objects.active()) {
                const bool any = !objects.world().choice().empty();
                std::vector<ObjectKey> choice(objects.world().choice().begin(), objects.world().choice().end());
                if (ImGui::MenuItem(tr("Duplicate"), "Ctrl+D", false, any)) objects.world().duplicate(choice);
                if (ImGui::MenuItem(tr("Delete"), "Delete", false, any)) objects.world().destroy(choice);
                if (ImGui::MenuItem(tr("Group"), "Ctrl+G", false, any)) objects.world().group(choice);
                if (ImGui::MenuItem(tr("Make a prefab..."), nullptr, false, any)) objects.ask_prefab();
                if (ImGui::MenuItem(tr("Choose the same models"), nullptr, false, any)) objects.world().choose_same_model();
                if (ImGui::MenuItem(any ? tr("Choose all in these scenes") : tr("Choose all in the camera's tile"), "Ctrl+A", false, objects.world().active())) objects.choose_all();
                if (ImGui::MenuItem(tr("Choose nothing"), "Esc", false, any)) objects.world().choose_none();
            } else if (ImGui::MenuItem(tr("Choose nothing"), "Esc", false, tab == Tab::edit && !frame.selection.empty())) {
                commands.deselect = true;
            }
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu(tr("Create"), objects.active() && tab == Tab::edit)) {
            objects.create_menu();
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu(tr("View"))) {
            if (ImGui::MenuItem(tr("Edit tab"), nullptr, tab == Tab::edit)) wanted_tab = Tab::edit;
            if (ImGui::MenuItem(tr("Play tab"), nullptr, tab == Tab::play)) wanted_tab = Tab::play;
            if (ImGui::MenuItem(tr("Map tab"))) wanted_map = true;
            if (ImGui::MenuItem(tr("The game over the whole window"), "Shift+Space", maximized)) maximized = !maximized;
            ImGui::Separator();
            ImGui::MenuItem(tr("Assets"), nullptr, &assets_open);
            if (ImGui::MenuItem(tr("Materials"), nullptr, materials.window_open())) wanted_window = "###editor_materials", materials.open_window();
            ImGui::MenuItem(tr("MCP server"), nullptr, &mcp_open);
            if (ImGui::MenuItem(tr("Graph##window"), nullptr, graphs.window_open())) wanted_window = GraphWindow::window, graphs.open_window();
            if (ImGui::MenuItem(tr("Consist"), nullptr, consist.window_open())) wanted_window = "###editor_consist", consist.open_window();
            ImGui::Separator();
            if (ImGui::BeginMenu(tr("Interface scale"))) {
                const float system = snapped_scale(options.system_scale);
                if (ImGui::MenuItem(trf("As the system's (%d %%)", static_cast<int>(std::lround(system * 100.0f))).c_str(), nullptr, ui_scale == 0.0f))
                    set_scale(0.0f);
                for (const int choice : scale_choices) {
                    const float value = static_cast<float>(choice) / 100.0f;
                    if (ImGui::MenuItem(trf("%d %%", choice).c_str(), nullptr, ui_scale == value)) set_scale(value);
                }
                ImGui::EndMenu();
            }
            if (ImGui::MenuItem(tr("Reset the windows' layout"))) reset_layout = true;
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu(tr("Tools"))) {
            for (int i = 0; i < static_cast<int>(std::size(tool_names)); ++i) {
                const bool ready = i < ready_tools;
                const std::string name = std::string(tr(tool_names[i])) + (ready ? "" : tr(" (a later stage)"));
                if (ImGui::MenuItem(name.c_str(), tool_keys[i], tool == static_cast<Tool>(i), ready)) {
                    choose_tool(static_cast<Tool>(i));
                    if (work != Work::map && !(work == Work::car && i < car_tools)) go_to(Work::map); // it is the map's
                }
            }
            ImGui::Separator();
            if (ImGui::MenuItem(tr("Consist editor"), nullptr, consist.window_open())) wanted_window = "###editor_consist", consist.open_window();
            if (ImGui::MenuItem(tr("Signalling"), nullptr, signalling.window_open())) open_signalling();
            if (ImGui::MenuItem(tr("Graph editor"), nullptr, graphs.window_open())) wanted_window = GraphWindow::window, graphs.open_window();
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu(tr("Route"))) {
            if (ImGui::MenuItem(tr("Build"), "Ctrl+B", false, project.project() && !project.building())) project.build();
            if (ImGui::MenuItem(tr("Build everything again"), nullptr, false, project.project() && !project.building())) project.build({}, true);
            if (ImGui::MenuItem(tr("Pack the built route (.zip)"), nullptr, false, project.project() && !project.building())) project.pack();
            ImGui::MenuItem(tr("Build when a file changes"), nullptr, &project.auto_build, project.project().has_value());
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu(tr("Game"))) {
            if (ImGui::MenuItem(frame.session ? tr("Stop") : tr("Play"), "Ctrl+P")) (frame.session ? commands.stop : commands.play) = true;
            if (ImGui::MenuItem(tr("Play from here"), "Ctrl+Shift+P", false, !frame.session)) commands.play = commands.play_here = true;
            if (ImGui::MenuItem(frame.paused ? tr("Go on") : tr("Pause"), nullptr, false, frame.session)) commands.pause = true;
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu(tr("Help"))) {
            if (ImGui::MenuItem(tr("The editor's keys and mouse"))) help_open = true;
            ImGui::EndMenu();
        }
        work_switch();
        ImGui::EndMainMenuBar();
    }

    // The interface's scale in use: the chosen one, else the system's.
    [[nodiscard]] float scale_in_use() const { return ui_scale > 0.0f ? ui_scale : snapped_scale(options.system_scale); }

    // 0: the system's. The viewer makes the fonts again before the next frame.
    void set_scale(const float scale) {
        ui_scale = scale;
        commands.ui_scale = scale_in_use();
        save_settings();
    }

    // The toolbar's items, the same calls when they are measured and when
    // they are drawn (look::Flow): Play and Build, the tools, and at the
    // right edge how the gizmo and the picture are worked with; the tools
    // and the gizmo are the map's, not there while a consist is worked on;
    // what stands in a car is moved and turned with the same ones. `keys`:
    // the tools' keys beside their names.
    void toolbar_items(look::Flow& flow, const bool keys) {
        using look::Icon;
        enum : int { group_play, group_build, group_tools, group_gizmo, group_picture };
        const auto item = [&flow](const Icon icon, const char* label, const look::ButtonLook& how, const int group, const bool right = false) {
            return flow.item(look::button_width(icon, label, how), group, right) && look::button(icon, label, how);
        };
        // A button at the right edge that opens a menu under itself, their
        // right edges in line (`width` at 100 %; 0: as wide as its items).
        const auto menu = [&flow](const Icon icon, const char* label, look::ButtonLook how, const int group, const char* popup,
                                  const float width = 0.0f) {
            how.quiet = true;
            how.menu = true;
            if (!flow.item(look::button_width(icon, label, how), group, true)) return false;
            if (look::button(icon, label, how)) ImGui::OpenPopup(popup);
            const ImVec2 corner = ImGui::GetItemRectMax();
            ImGui::SetNextWindowPos({corner.x, corner.y + look::px(4.0f)}, ImGuiCond_Always, {1.0f, 0.0f});
            if (width > 0.0f) ImGui::SetNextWindowSize({look::px(width), 0.0f});
            return ImGui::BeginPopup(popup);
        };

        // Play, Pause, Stop: the labels stay, the one in force is lit.
        const bool running = frame.session && !frame.paused;
        if (item(Icon::play, tr("Play"), {.selected = running, .quiet = true, .enabled = !running}, group_play)) {
            if (frame.session) commands.pause = true;
            else commands.play = true;
        }
        if (item(Icon::pause, tr("Pause"), {.selected = frame.session && frame.paused, .quiet = true, .enabled = frame.session}, group_play))
            commands.pause = true;
        if (item(Icon::stop, tr("Stop"), {.quiet = true, .enabled = frame.session}, group_play)) commands.stop = true;

        {
            look::ButtonLook how{.quiet = true, .enabled = project.project().has_value() && !project.building()};
            // As wide with either label: nothing beside it moves when a build starts.
            how.width = (std::max)(look::button_width(Icon::build, tr("Build"), how), look::button_width(Icon::build, tr("Building..."), how));
            if (flow.item(how.width, group_build) && look::button(Icon::build, project.building() ? tr("Building...") : tr("Build"), how))
                project.build();
        }
        // The track changed since the route was loaded: Play drives the
        // track loaded with it (docs/editor.md stage 4, part 6); the new
        // one once the route is built and opened again.
        if (objects.world().track_changed() || (open_after_build && objects.active())) {
            const look::ButtonLook how{.quiet = true,
                                       .enabled = !frame.session && !open_after_build && project.project().has_value(),
                                       .tone = look::Tone::warn};
            if (item(Icon::refresh, open_after_build ? tr("Track: building...") : tr("Update the track"), how, group_build)) {
                std::string error;
                if (objects.save(error)) {
                    project.build();
                    open_after_build = true;
                } else {
                    std::fprintf(stderr, "%s\n", error.c_str());
                }
            }
        }

        // The tools: the chosen one lit. One chosen from the Play tab shows the Edit tab.
        const bool of_map = work == Work::map, of_car = work == Work::car;
        for (int i = 0; i < (of_map ? static_cast<int>(std::size(tool_names)) : of_car ? car_tools : 0); ++i) {
            const std::string label = std::string(tr(tool_names[i])) + "##tool" + std::to_string(i);
            const look::ButtonLook how{.selected = tool == static_cast<Tool>(i),
                                       .quiet = true,
                                       .enabled = i < ready_tools,
                                       .key = keys ? tool_keys[i] : nullptr};
            const look::Icon icon = i < static_cast<int>(std::size(tool_icons)) ? tool_icons[i] : look::Icon::object;
            if (item(icon, label.c_str(), how, group_tools)) {
                choose_tool(static_cast<Tool>(i));
                if (of_map && tab != Tab::edit) wanted_tab = Tab::edit;
            }
        }

        // At the right edge. The gizmo: its axes, its point, the snapping.
        if (of_map || of_car) {
            const bool local = snap.space == Space::local;
            const char* whole = of_car ? tr("Car's axes##space") : tr("World##space");
            if (item(local ? Icon::cube : of_car ? Icon::train : Icon::globe, local ? tr("Local##space") : whole, {.quiet = true}, group_gizmo, true))
                snap.space = local ? Space::world : Space::local;
            if (of_map) {
                const bool pivot = snap.pivot == PivotMode::pivot;
                look::ButtonLook how{.quiet = true};
                how.width = (std::max)(look::button_width(Icon::pivot, tr("Pivot##pivot"), how), look::button_width(Icon::centre, tr("Centre##pivot"), how));
                if (flow.item(how.width, group_gizmo, true)
                    && look::button(pivot ? Icon::pivot : Icon::centre, pivot ? tr("Pivot##pivot") : tr("Centre##pivot"), how))
                    snap.pivot = pivot ? PivotMode::centre : PivotMode::pivot;
            }
            if (item(Icon::magnet, tr("Snapping##snap"), {.selected = snap.on, .quiet = true}, group_gizmo, true)) snap.on = !snap.on;
            if (menu(Icon::ruler, tr("Steps##snap_menu"), {}, group_gizmo, "##snap_popup", 360.0f)) {
                look::begin_form("##steps", 0.56f);
                look::form_row(tr("Move step, m"));
                ImGui::DragFloat("##move", &snap.move, 0.05f, 0.01f, 100.0f, "%.2f");
                look::form_row(tr("Turn step, degrees"));
                ImGui::DragFloat("##turn", &snap.rotate, 0.5f, 1.0f, 90.0f, "%.1f");
                if (of_map) {
                    look::form_row(tr("Scale step"));
                    ImGui::DragFloat("##scale", &snap.scale, 0.01f, 0.01f, 1.0f, "%.2f");
                    const char* surfaces[] = {tr("not to a surface"), tr("to the ground"), tr("to the ground, along its normal"), tr("to the track")};
                    look::form_wide(tr("Put onto"));
                    int surface = static_cast<int>(snap.surface);
                    if (ImGui::Combo("##onto", &surface, surfaces, 4)) snap.surface = static_cast<SurfaceSnap>(surface);
                }
                look::end_form();
                look::hint(tr("Ctrl held while dragging: the snapping the other way"));
                ImGui::EndPopup();
            }
        }

        // The picture: what it shows, what is drawn over it, the camera.
        const PreviewMode* mode = &modes[0];
        for (const auto& m : modes)
            if (m.material_view == material_view) mode = &m;
        // Not the final picture: the mode's name there, in the warning's colour.
        const bool final_picture = mode->material_view == 0;
        const std::string view_label = final_picture ? std::string(tr("View##view_menu")) : std::string(tr(mode->name)) + "##view_menu";
        if (menu(Icon::eye, view_label.c_str(), {.tone = final_picture ? look::Tone::neutral : look::Tone::warn}, group_picture, "##view_popup")) {
            for (const auto& m : modes) {
                if (ImGui::MenuItem(tr(m.name), nullptr, material_view == m.material_view)) material_view = m.material_view;
            }
            if (!frame.preview_note.empty()) {
                ImGui::Separator();
                ImGui::TextDisabled("%s", frame.preview_note.c_str());
            }
            ImGui::EndPopup();
        }
        if (menu(Icon::layers, tr("Show##show_menu"), {}, group_picture, "##show_popup")) {
            ImGui::MenuItem(tr("Grid"), nullptr, &show.grid);
            ImGui::MenuItem(tr("Tile borders"), nullptr, &show.tile_borders);
            ImGui::MenuItem(tr("The chosen object's frame"), nullptr, &show.selection);
            ImGui::MenuItem(tr("Map overlays"), nullptr, &show.overlays);
            if (ImGui::MenuItem(tr("Map overlays: the window"))) overlays.open_window();
            if (ImGui::MenuItem(tr("Track: the window"))) track.open_window();
            if (ImGui::MenuItem(tr("Problems: the track checked"))) track.open_problems();
            if (ImGui::MenuItem(tr("Track map"))) track.open_track_map();
            if (ImGui::MenuItem(tr("Junction and signal names (L)"), nullptr, &show.labels)) commands.toggle_labels = true;
            ImGui::EndPopup();
        }
        if (menu(Icon::camera, tr("Camera##camera_menu"), {}, group_picture, "##camera_popup", 360.0f)) {
            look::form_wide(tr("Speed (the wheel in Edit)"));
            ImGui::SliderFloat("##speed", &camera_speed, 0.05f, 50.0f, "x%.2f", ImGuiSliderFlags_Logarithmic);
            if (objects.active()) {
                if (ImGui::MenuItem(tr("To the chosen object"), "F", false, !objects.world().choice().empty())) objects.focus();
            } else if (ImGui::MenuItem(tr("To the chosen object"), "F", false, !frame.selection.empty())) {
                commands.focus = true;
            }
            look::hint(tr("Saved views: Ctrl+F6 saves one (debug_views)"));
            ImGui::EndPopup();
        }
    }

    // The toolbar under the menu: one row where the window is wide enough
    // (1920 px at 100 %), more rows where it is not, nothing cut off.
    void toolbar(ImGuiViewport* viewport) {
        // Its buttons higher than a window's, its sides closer.
        const ImVec2 padding{look::px(8.0f), look::px(6.0f)};
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {look::px(6.0f), look::px(6.0f)});
        const float room = viewport->WorkSize.x - padding.x * 2.0f;
        bool keys = true;
        bar_flow.measure(room);
        toolbar_items(bar_flow, keys);
        bar_flow.arrange();
        // The tools' keys beside their names only while they cost no row
        // (the Tools menu and the tool's line over the picture have them).
        if (bar_flow.rows() > 1) {
            bar_flow_plain.measure(room);
            toolbar_items(bar_flow_plain, false);
            bar_flow_plain.arrange();
            keys = bar_flow_plain.rows() >= bar_flow.rows();
        }
        look::Flow& flow = keys ? bar_flow : bar_flow_plain;
        // Not higher or lower while the mouse holds something: the picture
        // under it does not move at a click that gives the map its tools.
        if (bar_height == 0.0f || !ImGui::IsAnyMouseDown()) bar_height = flow.height();
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, padding);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
        ImGui::PushStyleColor(ImGuiCol_WindowBg, look::colour::base);
        const auto flags = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoSavedSettings;
        const bool shown = ImGui::BeginViewportSideBar("##editor_toolbar", viewport, ImGuiDir_Up, bar_height + padding.y * 2.0f, flags);
        ImGui::PopStyleColor();
        ImGui::PopStyleVar(2);
        if (shown) {
            flow.draw();
            toolbar_items(flow, keys);
            flow.done();
            // A line under it, between the bar and the windows' tabs.
            const ImVec2 corner = ImGui::GetWindowPos();
            const ImVec2 size = ImGui::GetWindowSize();
            ImGui::GetWindowDrawList()->AddRectFilled({corner.x, corner.y + size.y - 1.0f}, {corner.x + size.x, corner.y + size.y},
                                                      look::u32(look::colour::border_soft));
        }
        ImGui::End();
        ImGui::PopStyleVar();
        if (open_after_build && !project.building() && !project.report_waits()) {
            open_after_build = false;
            if (const auto report = project.last_report(); report && report->ok()) open_project_route();
            else play.build_failed();
        }
    }

    // The status bar: at the left the route, what is chosen (and not
    // saved) and where the camera is; at the right the project's build,
    // MCP and the editor's rate. A narrow window drops the least needed
    // (the camera's place, the rate, MCP), nothing is cut off; the chosen
    // tool's own line is over the Edit picture (tool_line).
    void status_bar(ImGuiViewport* viewport) {
        const float height = ImGui::GetFrameHeight();
        const auto flags = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_MenuBar;
        ImGui::PushStyleColor(ImGuiCol_MenuBarBg, look::colour::base);
        const bool shown = ImGui::BeginViewportSideBar("##editor_status", viewport, ImGuiDir_Down, height, flags);
        ImGui::PopStyleColor();
        if (shown && ImGui::BeginMenuBar()) {
            std::string state;
            const bool of_car = work == Work::car && cars.view().item();
            if (of_car) state = cars.view().status();
            else if (!objects.active() && !objects.why_off().empty()) state = tr("objects: not edited here (why: over the Edit picture)");
            else if (auto objects_line = objects.status(); !objects_line.empty()) state = std::move(objects_line);
            else if (auto ground_line = terrain.status(); !ground_line.empty()) state = std::move(ground_line);
            else if (auto fill_line = fill.status(); !fill_line.empty()) state = std::move(fill_line);
            else state = frame.selection.empty() ? std::string(tr("nothing chosen")) : trf("chosen: %s", frame.selection.c_str());
            // The project's build: a mark in its state's colour before its line.
            std::string build;
            look::Tone build_tone = look::Tone::neutral;
            if (project.converting()) {
                build = project.status();
                build_tone = look::Tone::accent;
            } else if (const auto& open = project.project()) {
                build = project.status();
                const auto report = project.last_report();
                build_tone = project.building()                                ? look::Tone::accent
                             : report && !report->ok()                         ? look::Tone::bad
                             : build == trf("%s: built", open->id.c_str())     ? look::Tone::good
                                                                               : look::Tone::warn;
            }
            const auto [mcp_line, mcp_tone] = status_mcp_short();
            // The editor's windows' rate (the game's picture has its own, in its corner).
            const std::string rate = trf("editor %.0f FPS", static_cast<double>(frame.fps));
            const auto width_of = [](const std::string& text) { return text.empty() ? 0.0f : ImGui::CalcTextSize(text.c_str()).x; };
            const float gap = look::px(20.0f);
            const float mark = look::px(13.0f); // a state's round mark and the space after it
            const float left = ImGui::GetCursorPosX();
            const float right = ImGui::GetWindowWidth() - left;
            bool with_route = !frame.route.empty(), with_place = !of_car && !frame.camera_place.empty(), with_mcp = !mcp_line.empty(), with_rate = true;
            const float route_width = width_of(frame.route), state_width = width_of(state), place_width = width_of(frame.camera_place);
            const float build_width = build.empty() ? 0.0f : mark + width_of(build), mcp_width = mark + width_of(mcp_line), rate_width = width_of(rate);
            const auto needed = [&] {
                float sum = state_width;
                if (with_route) sum += route_width + gap;
                if (with_place) sum += gap + place_width;
                if (!build.empty()) sum += gap + build_width;
                if (with_mcp) sum += gap + mcp_width;
                if (with_rate) sum += gap + rate_width;
                return sum;
            };
            if (needed() > right - left) with_place = false;
            if (needed() > right - left) with_rate = false;
            if (needed() > right - left) with_mcp = false;
            if (needed() > right - left) with_route = false;
            const float line = ImGui::GetCurrentWindow()->DC.CurrLineTextBaseOffset;
            const auto put = [&](const float x, const std::string& text, const ImVec4& ink, const look::Tone* tone = nullptr) {
                ImGui::SetCursorPosX(x);
                if (tone) {
                    const ImVec2 pos = ImGui::GetCursorScreenPos();
                    ImGui::GetWindowDrawList()->AddCircleFilled({pos.x + look::px(4.0f), std::floor(pos.y + line + ImGui::GetFontSize() * 0.56f)},
                                                                look::px(3.5f), look::u32(look::tone_colour(*tone)), 16);
                    ImGui::SetCursorPosX(x + mark);
                }
                ImGui::PushStyleColor(ImGuiCol_Text, ink);
                ImGui::TextUnformatted(text.c_str());
                ImGui::PopStyleColor();
            };
            // The right side from the edge backwards.
            float x_right = right;
            float x_rate = 0.0f, x_mcp = 0.0f, x_build = 0.0f;
            if (with_rate) x_rate = x_right - rate_width, x_right = x_rate - gap;
            if (with_mcp) x_mcp = x_right - mcp_width, x_right = x_mcp - gap;
            if (!build.empty()) x_build = x_right - build_width, x_right = x_build - gap;
            float x = left;
            if (with_route) {
                put(x, frame.route, look::colour::text);
                x += route_width + gap;
            }
            // What is chosen: with dots at its end if even so it has no room.
            if (x + state_width <= x_right) {
                put(x, state, look::colour::text);
            } else {
                ImGui::SetCursorPosX(x);
                const ImVec2 pos = ImGui::GetCursorScreenPos();
                const float end = ImGui::GetWindowPos().x + (std::max)(x_right, x + look::px(40.0f));
                ImGui::RenderTextEllipsis(ImGui::GetWindowDrawList(), {pos.x, pos.y + line}, {end, pos.y + line + ImGui::GetFontSize()}, end, end,
                                          state.c_str(), nullptr, nullptr);
                ImGui::Dummy({(std::max)(end - pos.x, 1.0f), ImGui::GetFontSize()});
            }
            x += state_width + gap;
            if (with_place) put(x, frame.camera_place, look::colour::text_dim);
            if (!build.empty()) put(x_build, build, look::colour::text, &build_tone);
            if (with_mcp) put(x_mcp, mcp_line, look::colour::text_dim, &mcp_tone);
            if (with_rate) put(x_rate, rate, look::colour::text_faint);
            ImGui::EndMenuBar();
        }
        ImGui::End();
    }

    // MCP's state in a few words for the status bar ("": it is off), and
    // its colour: a client is talking, it waits, it could not start.
    [[nodiscard]] std::pair<std::string, look::Tone> status_mcp_short() const {
        if (!mcp.enabled) return {};
        if (!mcp_error.empty()) return {trf("MCP: %s", mcp_error.c_str()), look::Tone::bad};
        if (!endpoint) return {};
        const auto client = endpoint->client();
        if (client.empty() || endpoint->requests() == 0) return {trf("MCP: port %u", static_cast<unsigned>(server.port())), look::Tone::neutral};
        return {trf("MCP: %s", client.c_str()), look::Tone::good};
    }

    [[nodiscard]] std::string status_mcp() const {
        if (!mcp.enabled) return tr("MCP: off");
        if (!mcp_error.empty()) return trf("MCP: %s", mcp_error.c_str());
        if (!endpoint) return tr("MCP: off");
        const auto client = endpoint->client();
        if (client.empty() || endpoint->requests() == 0) return trf("MCP: waiting for a client (port %u)", static_cast<unsigned>(server.port()));
        return trf("MCP: %s (port %u)", client.c_str(), static_cast<unsigned>(server.port()));
    }

    // The Edit or Play panel: the game's picture, over it (Edit) why the
    // objects are not edited here.
    void game_panel(const Tab which, const char* name) {
        // No padding and no border: the picture to the panel's edges, none
        // of its pixels under the window's border line.
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0.0f, 0.0f});
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
        ImGuiWindowClass window_class;
        window_class.ClassId = dock_class;
        window_class.DockingAllowUnclassed = false;
        ImGui::SetNextWindowClass(&window_class);
        if (wanted_tab == which) ImGui::SetNextWindowFocus();
        const bool shown = ImGui::Begin(name, nullptr, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoCollapse);
        ImGui::PopStyleVar(2);
        if (shown) {
            // The visible one is the tab; side by side, the focused one.
            const bool focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
            if (wanted_tab == which || focused || !other_visible(which)) tab = which;
            if (which == Tab::edit) {
                // From the content's start: SetCursorPos counts from the
                // window's top, its tab bar included (the bar hid under it).
                const ImVec2 start = ImGui::GetCursorStartPos();
                const float left = start.x + ImGui::GetStyle().ItemSpacing.x;
                ImGui::SetCursorPos({left, start.y + ImGui::GetStyle().ItemSpacing.y * 0.5f});
                if (route_notice(left)) {
                    ImGui::SetCursorPosX(start.x);
                    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + ImGui::GetStyle().ItemSpacing.y * 0.5f);
                } else {
                    // Nothing to say: the picture from the panel's top.
                    ImGui::SetCursorPos(start);
                }
            }
            if (tab == which) {
                picture(focused, which);
                if (which == Tab::edit && start_visible()) start_screen();
            } else {
                look::empty_state(which == Tab::edit ? look::Icon::edit : look::Icon::play, nullptr,
                                  tr("The other tab is active: click here to switch."));
                if (ImGui::IsWindowHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) wanted_tab = which;
            }
        }
        visible_[static_cast<int>(which)] = shown;
        ImGui::End();
    }

    [[nodiscard]] bool other_visible(const Tab which) const { return visible_[which == Tab::edit ? 1 : 0]; }

    // Edits of the open project not in its files yet.
    [[nodiscard]] bool unsaved_edits() {
        return !objects.world().unsaved().empty() || !objects.world().unsaved_models().empty() || terrain.unsaved() > 0 || fill.unsaved() > 0 || cars.unsaved()
               || fill.drawing() || signalling.data().unsaved();
    }

    // --- The autosave (autosave.hpp): what close_dialog() names, part by part

    [[nodiscard]] AutosaveFrame autosave_frame() {
        return {.project = project.project() ? &*project.project() : nullptr,
                .live = objects.active() && !frame.session && !frame.loading,
                .busy = objects.world().stepping() || terrain.stroking() || terrain.previewing() || fill.field().stroking()};
    }
    void unsaved_parts(std::vector<UnsavedPart>& out) {
        objects.world().unsaved_parts(out);
        terrain.unsaved_parts(out);
        fill.field().unsaved_parts(out);
        cars.data().unsaved_parts(out);
        signalling.data().unsaved_parts(out);
        if (consist.unsaved()) {
            const auto& document = consist.model().document();
            auto note = mcp::object_value({{"from", mcp::string_value(consist.model().from())}});
            out.push_back({.unit = {"consist", document.name()}, .version = core::hash64(document.bytes()), .note = std::move(note)});
        }
        graphs.unsaved_parts(out);
        if (bridge.model_edits)
            for (const auto& edit : bridge.model_edits())
                out.push_back({.unit = {edit.material ? "material" : "model", edit.shape}, .version = core::hash64(edit.bytes)});
    }
    [[nodiscard]] project::AutosaveStore::Make unsaved_files(const UnsavedPart& part, const Until until) {
        const auto one = [](project::AutosaveFile file) -> project::AutosaveStore::Make {
            return [file = std::move(file)] { return std::vector<project::AutosaveFile>{file}; };
        };
        const auto& kind = part.unit.kind;
        if (kind == "terrain") return terrain.unsaved_files(part, until);
        if (kind == "scatter") return fill.field().unsaved_files(part, until);
        if (kind == "car") return cars.data().unsaved_files(part);
        if (kind == SignallingData::unit_kind) return signalling.data().unsaved_files();
        if (kind == GraphWindow::unit_kind) return graphs.unsaved_files(part);
        if (kind == "consist") {
            // Its file: in the project, elsewhere, or none yet.
            const auto& model = consist.model();
            std::string path = utf8_path(model.file());
            if (path_inside(model.file(), project.project()->root)) {
                const auto inside = model.file().lexically_relative(project.project()->root).generic_u8string();
                path.assign(inside.begin(), inside.end());
            }
            return one({.path = std::move(path), .bytes = model.document().bytes()});
        }
        if (kind == "model" || kind == "material") {
            for (auto& edit : bridge.model_edits())
                if (edit.shape == part.unit.name && edit.material == (kind == "material"))
                    return one({.path = utf8_path(edit.file), .bytes = edit.bytes, .removed = edit.bytes.empty()});
            return {};
        }
        return objects.world().unsaved_files(part, until);
    }
    // A copy put back as edits not saved: the project's files stay as they
    // are till the person saves. "" done (`whole`: all of it), else why not.
    [[nodiscard]] std::string put_back(const project::AutosaveCopy& copy, bool& whole) {
        if (unsaved_edits()) return tr("there are newer changes not saved: save them or undo them first");
        std::string error;
        if (!objects.world().restore(copy, error)) return error;
        const auto left = [&](const std::string& what) {
            whole = false;
            project.say(trf("Autosave: left in the copy: %s", what.c_str()));
        };
        if (!terrain.restore(copy, error)) left(error);
        if (!fill.field().restore(copy, error)) left(error);
        if (const auto why = cars.data().restore(copy); !why.empty()) left(why);
        if (const auto why = signalling.data().restore(copy); !why.empty()) left(why);
        for (const auto& part : copy.parts) {
            if (part.files.empty()) continue;
            const auto& file = part.files.front();
            const auto& kind = part.unit.kind;
            if (kind == "consist") {
                // (One of another project's time is being made: it is not put away for this.)
                const auto* from = part.note.find("from");
                const auto place = file.path.empty() ? std::filesystem::path() : project.project()->root / core::utf8_path(file.path);
                const auto why = consist.unsaved() ? std::string(tr("another one is open and not saved"))
                                                   : consist.restore(file.bytes, place, from && from->is_string() ? from->string : std::string());
                if (!why.empty()) left(trf("the consist \"%s\"", part.unit.name.c_str()) + ": " + why);
            } else if (kind == GraphWindow::unit_kind) {
                if (const auto why = graphs.restore(part); !why.empty()) left(trf("the graph \"%s\"", part.unit.name.c_str()) + ": " + why);
            } else if (kind == "model" || kind == "material") {
                if (!bridge.put_model_back || !bridge.put_model_back({.shape = part.unit.name, .material = kind == "material", .bytes = file.bytes}))
                    left(trf("the material of %s", part.unit.name.c_str()));
            }
        }
        return {};
    }

    // Whether the open project's built route is there to be shown.
    [[nodiscard]] bool project_route_built() const {
        std::error_code ec;
        return project.project() && std::filesystem::exists(project.output() / "route.orc", ec);
    }

    // The open project's route instead of the one shown: the editor started
    // again on it (its windows, settings and flags kept). False: not now.
    bool open_project_route() {
        if (!project.project() || !project_route_built() || project.building()) return false;
        // Changed since the save the build was of, or the consist: asked
        // first; what was saved then is built before it is shown.
        if (!let_go([this] {
                if (let_gone) open_project_route();
                else project.build(), open_after_build = true;
            }, true))
            return false;
        commands.restart_route = project.project()->id;
        commands.restart_project = utf8_path(project.project()->root);
        commands.restart_play = play.take_restart();
        return true;
    }

    // Why the objects are not edited here, in plain words, with the way to
    // edit them ("" nothing to say). `offer`: the open project's built
    // route can be shown instead.
    [[nodiscard]] std::string notice_text(bool& offer) const {
        offer = false;
        if (frame.loading || objects.active() || !frame.route_content) return {};
        const auto& manifest = frame.route_content->manifest();
        if (const auto& open = project.project()) {
            if (!manifest) {
                offer = true;
                return trf("The game shows the RTS route %s, and the project %s is open: objects are edited on the project's built route.",
                           frame.route.c_str(), open->id.c_str());
            }
            if (manifest->id != open->id) {
                offer = true;
                return trf("The game shows the route %s, and the project %s is open: objects are edited on the project's built route.",
                           manifest->id.c_str(), open->id.c_str());
            }
            if (const auto why = objects.why_off(); !why.empty()) return trf("Objects are not edited: %s", why.c_str());
            return {};
        }
        if (!manifest) return tr("An RTS route is only looked at here: to edit it, convert it into a project (File > Convert an RTS route...).");
        return tr("A built route: to edit it, open its project (File > Open project... or File > Recent projects).");
    }

    // Over the Edit picture: that line, and the way on beside it (back to
    // the start screen without a project, the project's own route with
    // one). False when there is nothing to say; the start screen says it
    // while it is there.
    bool route_notice(const float left) {
        bool offer = false;
        const std::string text = notice_text(offer);
        if (text.empty() || start_visible()) return false;
        const bool no_project = !project.project();
        const float right = ImGui::GetContentRegionMax().x - ImGui::GetStyle().ItemSpacing.x;
        // Without a project the button stands at the line's right end, the
        // words up to it; under them when the panel is narrow.
        const float button = no_project ? look::button_width(look::Icon::none, tr("Getting started")) : 0.0f;
        const bool beside = no_project && right - left - button - look::px(12.0f) >= look::px(280.0f);
        const float top = ImGui::GetCursorPosY();
        ImGui::SetCursorPosX(left);
        if (beside) ImGui::AlignTextToFramePadding();
        ImGui::PushStyleColor(ImGuiCol_Text, look::colour::warn);
        ImGui::TextUnformatted(look::glyph(look::Icon::info));
        ImGui::SameLine(0.0f, 0.0f);
        ImGui::PushTextWrapPos(beside ? right - button - look::px(12.0f) : right);
        ImGui::TextUnformatted(text.c_str());
        ImGui::PopTextWrapPos();
        ImGui::PopStyleColor();
        if (no_project) {
            const float under = ImGui::GetCursorPosY();
            if (beside) ImGui::SetCursorPos({right - button, top});
            else ImGui::SetCursorPosX(left);
            if (look::button(look::Icon::none, tr("Getting started"))) start_shown = true;
            if (beside) ImGui::SetCursorPosY((std::max)(under, ImGui::GetCursorPosY()));
            return true;
        }
        if (!offer) return true;
        ImGui::SetCursorPosX(left);
        const bool ready = project_route_built() && !project.building();
        if (look::button(look::Icon::refresh, trf("Open the project's route %s (the editor starts again)", project.project()->id.c_str()).c_str(),
                         {.primary = true, .enabled = ready}))
            open_project_route();
        if (!ready) {
            ImGui::SameLine();
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled("%s", project.building() ? tr("after the build") : tr("build the project first (Ctrl+B)"));
        }
        return true;
    }

    // The start screen is over the Edit picture: no project open, the
    // route not asked to be looked at.
    [[nodiscard]] bool start_visible() const { return start_shown && !project.project() && !maximized; }

    // The start screen over the Edit picture just drawn; what its cards ask for.
    void start_screen() {
        StartScreen::Frame shown;
        shown.pos = game_pos;
        shown.size = game_size;
        shown.picture_hovered = game_hovered;
        shown.recent = &project.recent;
        shown.bridge = &bridge;
        if (!frame.loading && frame.route_content)
            shown.why = frame.route_content->manifest() ? tr("A built route is only looked at here. To edit it, open its project.")
                                                        : tr("An RTS route is only looked at here. To edit it, convert it into a project.");
        if (project.converting()) shown.busy = project.status();
        shown.error = start_error;
        shown.can_convert = !project.building() && !project.converting();
        const auto asked = start_page.draw(shown);
        if (asked.new_project) new_open = true;
        if (asked.open_project) open_open = true;
        if (asked.convert) convert_open = true;
        if (asked.new_project || asked.open_project || asked.convert) start_error.clear();
        if (!asked.recent.empty()) {
            open_project(asked.recent);
            start_error = std::exchange(project_error, {});
        }
        if (asked.close) start_shown = false;
    }

    // The project opened or closed since the last frame: the start screen
    // comes back when it closed; an opened one's time is kept, and its
    // picture asked for when it has none.
    void follow_project() {
        const std::string now = !project.project() ? std::string()
                                : project.recent.empty() ? utf8_path(project.project()->root) : project.recent.front();
        if (now == start_project) return;
        start_project = now;
        thumb_wanted = false;
        thumb_since = -1.0;
        if (now.empty()) {
            start_shown = true;
            return;
        }
        start_error.clear();
        start_page.opened(now);
        save_settings();
        thumb_wanted = !start_page.has_picture(now);
        thumb_wait = 3.0;
    }

    // The open project's picture for the start screen: a snapshot of the
    // Edit picture once it has shown the project's own route for a while.
    void project_picture() {
        const bool can = thumb_wanted && bridge.snapshot && project.project() && objects.active() && tab == Tab::edit && !frame.loading
                         && !frame.session && game_size.x >= 64.0f && game_size.y >= 64.0f;
        if (!can) {
            thumb_since = -1.0;
            return;
        }
        const double now = ImGui::GetTime();
        if (thumb_since < 0.0) thumb_since = now;
        if (now - thumb_since < thumb_wait || start_page.keeping()) return;
        thumb_wanted = false;
        thumb_since = -1.0;
        bridge.snapshot(
            [this, folder = start_project](mcp::ToolResult result) {
                if (result.error || result.content.empty()) return;
                const auto* data = result.content.front().find("data");
                if (data && data->is_string()) (void)start_page.keep_picture(folder, data->string);
            },
            false);
    }

    // The game's picture in the window being drawn, its rectangle kept.
    void picture(const bool focused, const Tab which) {
        ImVec2 at = ImGui::GetCursorScreenPos();
        at = {std::floor(at.x), std::floor(at.y)};
        ImVec2 size = ImGui::GetContentRegionAvail();
        size = {std::floor((std::max)(size.x, 16.0f)), std::floor((std::max)(size.y, 16.0f))};
        // A button over the whole picture: the panel's window does not move
        // with a drag there, and a button held keeps the mouse the game's
        // though the cursor leaves the picture.
        ImGui::SetCursorScreenPos(at);
        ImGui::InvisibleButton("##game_picture", size,
                               ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);
        const bool held = ImGui::IsItemActive();
        game_hovered = ImGui::IsItemHovered() || held;
        // The picture 1:1 (its corners on whole pixels): the textures' pixels as drawn.
        if (frame.game_texture) ImGui::GetWindowDrawList()->AddImage(frame.game_texture, at, {at.x + size.x, at.y + size.y});
        game_focused = focused || held;
        game_pos = at;
        game_size = size;
        // In the framebuffer's pixels (a display scaled by the system).
        const auto scale = ImGui::GetIO().DisplayFramebufferScale;
        const auto wanted_w = static_cast<std::uint32_t>(std::lround(size.x * (scale.x > 0.0f ? scale.x : 1.0f)));
        const auto wanted_h = static_cast<std::uint32_t>(std::lround(size.y * (scale.y > 0.0f ? scale.y : 1.0f)));
        const bool settled = !ImGui::IsMouseDown(ImGuiMouseButton_Left);
        const auto [w, h] = steady.update(wanted_w, wanted_h, settled);
        target_width = w;
        target_height = h;
        ui::set_game_view({.pos = at, .size = size}, ImGui::GetWindowDrawList());
        // The live world's objects: the button the last item (a drop from the Assets).
        if (which == Tab::edit) {
            if (!fill.take_material(at, size)) materials.draw_in_picture(at, size);
            // The consist on the track first: a click on its car is not the objects'.
            // (A figure being put before all: the click is its.)
            const bool putting = blocks.placing();
            consist.draw_in_picture(at, size, game_hovered && !putting, tool == Tool::select);
            signalling.draw_in_picture(at, size, game_hovered && !putting && !consist.has_mouse() && tool == Tool::select);
            blocks.draw_in_picture(at, size, game_hovered && !consist.has_mouse() && !signalling.has_mouse());
            block_edit.draw_in_picture(at, size, game_hovered && !putting, ImGui::GetItemID());
            objects.draw_in_picture(at, size, game_hovered && !putting && !consist.has_mouse() && !signalling.has_mouse() && !blocks.has_mouse());
            terrain.draw_in_picture(at, size, game_hovered);
            track_outline.draw(objects.world(), frame.edit_camera, at, size);
            track.draw_in_picture(at, size, game_hovered && !track_aids.armed());
            track_aids.draw_in_picture(at, size, game_hovered);
            if (!track_aids.armed()) track_parts.draw_in_picture(at, size);
            track_objects.draw_in_picture(at, size, game_hovered);
            fill.draw_in_picture(at, size, game_hovered);
            track_ground.draw_in_picture(at, size);
            overlays.draw_in_picture(at, size);
            objects.prefab_bar(at, size);
        }
        // Over it: the compass and the chosen tool's line (Edit), the
        // messages that fade above that line.
        float bottom = at.y + size.y - look::px(10.0f);
        if (which == Tab::edit && !frame.loading && !start_visible()) {
            compass(at, size);
            bottom = tool_line(at, size) - look::px(8.0f);
        }
        look::draw_toasts(ImGui::GetWindowDrawList(), {std::floor(at.x + size.x * 0.5f), bottom}, size.x - look::px(24.0f));
    }

    // The points of the compass in the Edit picture's top right corner,
    // turned as the camera looks: the dial's top is where it looks, the
    // number its course in degrees from north.
    void compass(const ImVec2 at, const ImVec2 size) {
        const auto& camera = frame.edit_camera;
        if (!camera.valid || size.x < look::px(240.0f) || size.y < look::px(170.0f)) return;
        // The camera's axes in the world (the view's rows): right, up, back.
        const glm::vec3 right{camera.view[0][0], camera.view[1][0], camera.view[2][0]};
        const glm::vec3 up{camera.view[0][1], camera.view[1][1], camera.view[2][1]};
        const glm::vec3 back{camera.view[0][2], camera.view[1][2], camera.view[2][2]};
        // On the ground (x east, z north): ahead, which is the picture's
        // top when the camera looks straight down, and to the right.
        glm::vec2 ahead{-back.x, -back.z};
        if (glm::length(ahead) < 0.05f) ahead = back.y > 0.0f ? glm::vec2{up.x, up.z} : glm::vec2{-up.x, -up.z};
        glm::vec2 side{right.x, right.z};
        if (glm::length(ahead) < 1e-4f || glm::length(side) < 1e-4f) return;
        ahead = glm::normalize(ahead);
        side = glm::normalize(side);
        // North and east on the dial: x to the right, y up.
        const glm::vec2 north{side.y, ahead.y}, east{side.x, ahead.x};
        double course = glm::degrees(std::atan2(static_cast<double>(ahead.x), static_cast<double>(ahead.y)));
        if (course < 0.0) course += 360.0;
        const float radius = look::px(32.0f);
        const ImVec2 centre{std::floor(at.x + size.x - radius - look::px(14.0f)), std::floor(at.y + radius + look::px(14.0f))};
        ImDrawList* list = ImGui::GetWindowDrawList();
        list->AddCircleFilled(centre, radius, look::u32(look::colour::base, 0.80f), 64);
        list->AddCircle(centre, radius, look::u32(look::colour::border), 64, look::px(1.0f));
        // Short ticks between the four points.
        for (int i = 0; i < 4; ++i) {
            const float angle = glm::radians(45.0f + 90.0f * static_cast<float>(i));
            const glm::vec2 way = north * std::cos(angle) + east * std::sin(angle);
            const ImVec2 to{way.x, -way.y};
            list->AddLine({centre.x + to.x * (radius - look::px(5.0f)), centre.y + to.y * (radius - look::px(5.0f))},
                          {centre.x + to.x * (radius - look::px(1.5f)), centre.y + to.y * (radius - look::px(1.5f))},
                          look::u32(look::colour::text_faint, 0.8f), look::px(1.0f));
        }
        // North: a red pointer on the rim.
        {
            const ImVec2 to{north.x, -north.y}, across{-to.y, to.x};
            const float tip = radius + look::px(4.0f), base = radius - look::px(2.0f), half = look::px(4.0f);
            list->AddTriangleFilled({centre.x + to.x * tip, centre.y + to.y * tip},
                                    {centre.x + to.x * base + across.x * half, centre.y + to.y * base + across.y * half},
                                    {centre.x + to.x * base - across.x * half, centre.y + to.y * base - across.y * half},
                                    look::u32(look::colour::axis_x));
        }
        // The four letters inside the rim, north's the bright one.
        const struct {
            glm::vec2 way;
            const char* letter;
            bool north;
        } points[] = {{north, tr("N##compass"), true}, {east, tr("E##compass"), false}, {-north, tr("S##compass"), false}, {-east, tr("W##compass"), false}};
        const float reach = radius - look::px(13.0f);
        for (const auto& point : points) {
            ImFont* font = look::font(point.north ? look::Font::bold : look::Font::caption);
            const char* end = ImGui::FindRenderedTextEnd(point.letter);
            const ImVec2 letter = font->CalcTextSizeA(font->FontSize, FLT_MAX, 0.0f, point.letter, end);
            list->AddText(font, font->FontSize,
                          {std::floor(centre.x + point.way.x * reach - letter.x * 0.5f), std::floor(centre.y - point.way.y * reach - letter.y * 0.5f)},
                          look::u32(point.north ? look::colour::text : look::colour::text_dim), point.letter, end);
        }
        // The course in the middle.
        ImFont* font = look::font(look::Font::caption);
        char degrees[16];
        std::snprintf(degrees, sizeof degrees, "%.0f°", course >= 359.5 ? 0.0 : course);
        const ImVec2 number = font->CalcTextSizeA(font->FontSize, FLT_MAX, 0.0f, degrees);
        list->AddText(font, font->FontSize, {std::floor(centre.x - number.x * 0.5f), std::floor(centre.y - number.y * 0.5f)},
                      look::u32(look::colour::text), degrees);
    }

    // The chosen tool's line at the Edit picture's bottom left: its name,
    // its key and what the mouse does with it (the track tools' own line
    // while they have one). Returns the line's top.
    float tool_line(const ImVec2 at, const ImVec2 size) {
        const auto index = static_cast<std::size_t>(tool);
        // Not in a strip of a picture (a large window docked under it).
        if (index >= std::size(tool_names) || size.y < look::px(64.0f)) return at.y + size.y;
        std::string words;
        if (tool == Tool::track) words = track_aids.armed() ? track_aids.status() : track.status();
        else if (tool == Tool::track_objects) words = track_objects.status();
        else if (tool == Tool::terrain) words = terrain.tool_line();
        else if (tool == Tool::fill) words = fill.tool_line();
        else if (blocks.placing()) words = blocks.status();
        else if (tool == Tool::block) words = block_edit.tool_line();
        else if (const auto of_track = track_move.tool_line(objects.world(), tool); !of_track.empty()) words = of_track;
        else if ((tool == Tool::select || tool == Tool::scale) && blocks.has_handles()) words = tr("Drag a small square: its size; one more click chooses a face");
        else if (tool == Tool::select && signalling.checking()) words = tr("Click a signal, then the track: on the map or on the diagram.");
        if (words.empty() && index < std::size(tool_hints)) words = tr(tool_hints[index]);
        const float margin = look::px(10.0f);
        return look::picture_line(ImGui::GetWindowDrawList(), {at.x + margin, at.y + size.y - margin}, size.x - margin * 2.0f,
                                  index < std::size(tool_icons) ? tool_icons[index] : look::Icon::object, tr(tool_names[index]),
                                  index < std::size(tool_keys) ? tool_keys[index] : nullptr, words.c_str());
    }

    // What the last build says of the project's consists and cars: into the
    // Problems window, a click there opens the consist, or the car.
    void tell_trains() {
        const auto& open = project.project();
        const auto key = std::pair{project.builds(), open ? utf8_path(open->root) : std::string()};
        if (key == trains_told) return;
        trains_told = key;
        track.problems().set_trains(project.built_trains().problems, [this](const project::TrainProblem& problem) {
            if (!project.project() || problem.kind == project::TrainProblem::Kind::no_car) return;
            wanted_window = "###editor_consist";
            consist.open_from_disk(project::source_file(*project.project(), problem.source));
        });
    }

    // What happened since the last frame, told over the picture: a build
    // ended, a play session began, the wheel set the camera's speed.
    void tell_changes() {
        const bool building = project.building();
        if (const auto packed = project.take_packed()) {
            const bool ok = packed->error.empty();
            look::toast(ok ? look::Icon::check : look::Icon::error,
                        ok ? trf("packed: %s", utf8_path(packed->archive).c_str()) : trf("packing: %s", packed->error.c_str()),
                        ok ? look::Tone::good : look::Tone::bad, 8.0f, "build");
        } else if (was_building && !building && project.project()) {
            const auto report = project.last_report();
            const bool ok = report && report->ok();
            // Built, but some consist lacks a car: said, and longer.
            const bool lacking = ok && !report->trains.problems.empty();
            look::toast(!ok ? look::Icon::error : lacking ? look::Icon::warning : look::Icon::check, project.status(),
                        !ok ? look::Tone::bad : lacking ? look::Tone::warn : look::Tone::good, ok && !lacking ? 2.6f : 6.0f, "build");
        }
        was_building = building;
        if (frame.session_note != session_note_told) {
            session_note_told = frame.session_note;
            if (!session_note_told.empty()) look::toast(look::Icon::play, session_note_told, look::Tone::neutral, 5.0f, "session");
        }
        // Why Play waits, or did not start.
        if (std::exchange(play_said, play.said()) != play.said() && !play.message().empty())
            look::toast(play.waits() ? look::Icon::refresh : look::Icon::warning, play.message(), play.waits() ? look::Tone::accent : look::Tone::warn,
                        7.0f, "session");
        if (std::exchange(speed_changed, false))
            look::toast(look::Icon::camera, trf("Camera speed x%.2f", static_cast<double>(camera_speed)), look::Tone::neutral, 1.6f, "camera_speed");
    }

    void maximized_panel(ImGuiViewport* viewport) {
        ImGui::SetNextWindowPos(viewport->WorkPos);
        ImGui::SetNextWindowSize(viewport->WorkSize);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0.0f, 0.0f});
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
        ImGui::Begin("##editor_maximized", nullptr,
                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDocking
                         | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoScrollWithMouse);
        ImGui::PopStyleVar(2);
        picture(ImGui::IsWindowFocused(), tab);
        ImGui::End();
    }

    // A tool chosen by its button, its key or the menu. The one in use
    // chosen again: its window to the front (opened when it was closed).
    void choose_tool(const Tool chosen) {
        if (chosen == tool) {
            if (tool == Tool::terrain) wanted_window = "###editor_terrain", terrain.open_window();
            else if (tool == Tool::track) wanted_window = "###editor_track", track.open_window();
            else if (tool == Tool::track_objects) wanted_window = "###editor_track_objects", track_objects.open_window();
            else if (tool == Tool::fill) wanted_window = "###editor_fill", fill.open_window();
            else if (tool == Tool::block) wanted_window = "###editor_block", block_edit.open_window();
        } else if (chosen == Tool::terrain && terrain.mode() == TerrainMode::brushes && terrain.no_ground_near()) {
            terrain.set_mode(TerrainMode::add_tiles); // nothing in sight to brush (a new project's route)
        }
        tool = chosen;
    }

    // A platform of the track built, or its window opened (the Track objects
    // window's button).
    void build_platform(const ObjectKey& key) {
        if (const auto error = fill.platforms().make(key); !error.empty()) {
            look::toast(look::Icon::error, error.c_str(), look::Tone::bad);
            return;
        }
        fill.set_mode(FillMode::platform);
        fill.open_window();
        choose_tool(Tool::fill);
    }

    // The ground, the track and what the brush plants are the map's: such a
    // tool taken closes the open prefab, a prefab opened puts the tool down.
    bool prefab_was_open = false;
    void map_or_prefab() {
        auto& world = objects.world();
        const bool of_map = tool == Tool::terrain || tool == Tool::track || tool == Tool::track_objects || (tool == Tool::fill && fill.mode() != FillMode::row);
        if (of_map && world.open_prefab()) {
            if (prefab_was_open) {
                while (world.open_prefab()) world.close_prefab();
                look::toast(look::Icon::prefab, tr("The prefab is closed: this tool edits the map"), look::Tone::neutral, 4.0f, "map_or_prefab");
            } else {
                choose_tool(Tool::select);
            }
        }
        prefab_was_open = world.open_prefab().has_value();
    }

    // --- What is not saved, before it would be lost

    // The project's edits (its scenes, its track and prefabs with them,
    // models' lamps, the ground, the trees, its cars' data) are lost with it. The consist and
    // a model's material (saved in a mod) are no project's: they stay as they
    // are till the editor's run ends.
    [[nodiscard]] bool unsaved_work(const bool ends) { return unsaved_edits() || (ends && (consist.unsaved() || graphs.unsaved() > 0 || !unsaved_model().empty())); }
    [[nodiscard]] std::string unsaved_model() const { return bridge.unsaved_model ? bridge.unsaved_model() : std::string(); }

    // Whether what is not saved may go now: nothing is, or the person has just
    // said so. Else the question comes up, and `then` is run once it is saved
    // or let go. Every way out of a project asks here: another one opened or
    // made, a converted one, the project closed; the editor started again
    // (`ends`).
    bool let_go(std::function<void()> then, const bool ends = false) {
        if (std::exchange(let_gone, false) || !unsaved_work(ends)) return true;
        ask_then = std::move(then);
        ask_ends = ends;
        ask_close = true;
        return false;
    }

    void close_project() {
        if (let_go([this] { close_project(); })) project.close();
    }

    // Opened, or (from a menu, after the question) the Open dialog says why not.
    void open_project_or_say(const std::string& folder) {
        open_project(folder);
        if (project_error.empty()) return;
        dialog_error = project_error;
        std::snprintf(open_folder, sizeof open_folder, "%s", folder.c_str());
        open_open = true;
    }

    // File > New project's Make.
    void make_project(const std::filesystem::path& folder, const std::string& name, const std::string& id) {
        project_error.clear();
        if (!let_go([this, folder, name, id] {
                make_project(folder, name, id);
                if (project_error.empty()) return;
                dialog_error = project_error;
                new_open = true;
            }))
            return;
        std::string error;
        if (!project.create(folder, name, id, error)) {
            project_error = project_words(error);
            return;
        }
        new_name[0] = new_id[0] = 0; // the next one is another
        new_id_made.clear();
        save_settings();
        // Its empty route shown at once, to work on.
        project.build();
        open_after_build = true;
    }

    // A route just converted: its project opened and built, its route offered.
    void open_converted(const std::filesystem::path& folder) {
        if (!let_go([this, folder] { open_converted(folder); })) {
            // Not now: it waits among the recent ones.
            project.remember(folder);
            return;
        }
        std::string error;
        if (project.open(folder, error)) {
            project.build();
            converted_popup = true;
        } else {
            project.log.push_back(trf("converting: %s", error.c_str()));
        }
    }

    void open_project(const std::string& folder) {
        std::filesystem::path path(std::u8string(folder.begin(), folder.end()));
        project_error.clear();
        // The open project itself, however its folder is spelled: what is
        // changed in it stays as it is.
        std::error_code ec;
        if (project.project() && std::filesystem::equivalent(project.project()->root, path, ec)) path = project.project()->root;
        else if (!let_go([this, folder] { open_project_or_say(folder); })) return;
        std::string error;
        if (project.open(path, error)) {
            project_error.clear();
            save_settings();
            if (project.auto_build) project.build();
        } else {
            project_error = project_words(error);
        }
    }

    static std::string utf8_path(const std::filesystem::path& path) {
        const auto text = path.u8string();
        return std::string(text.begin(), text.end());
    }

    // A folder's path in a dialog: the field, and the system's folder
    // picker beside it where the viewer has one.
    void folder_field(const char* id, char* text, const std::size_t size, const char* title) {
        const bool can_browse = static_cast<bool>(bridge.pick_folder);
        const char* browse = tr("Browse...");
        const float gap = ImGui::GetStyle().ItemInnerSpacing.x;
        const float button = can_browse ? look::button_width(look::Icon::folder, browse) + gap : 0.0f;
        ImGui::SetNextItemWidth((std::max)(ImGui::GetContentRegionAvail().x - button, look::px(80.0f)));
        ImGui::InputText(id, text, size);
        if (!can_browse) return;
        ImGui::SameLine(0.0f, gap);
        ImGui::PushID(id);
        if (look::button(look::Icon::folder, browse)) {
            const std::filesystem::path start(std::u8string(text, text + std::strlen(text)));
            if (const auto chosen = bridge.pick_folder(start, title)) std::snprintf(text, size, "%s", utf8_path(*chosen).c_str());
        }
        ImGui::PopID();
    }

    // Where the project will be: a dim line that wraps.
    static void project_place(const std::filesystem::path& folder) {
        look::hint(trf("the project: %s", utf8_path(folder).c_str()).c_str());
    }

    // File > New project / Open project.
    void project_dialogs() {
        // A route just converted: its built route offered at once.
        if (const auto folder = project.take_converted()) open_converted(*folder);
        if (std::exchange(converted_popup, false)) ImGui::OpenPopup("###converted_route");
        const std::string converted_title = std::string(tr("The route is converted")) + "###converted_route";
        if (look::begin_dialog(converted_title.c_str(), 520.0f)) {
            const auto id = project.project() ? project.project()->id : std::string();
            const auto text = trf("The project %s is made. Its objects are edited on its built route: the editor opens it, starting again (a few seconds). The RTS route stays as it was.", id.c_str());
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextUnformatted(text.c_str());
            ImGui::PopTextWrapPos();
            const bool ready = project_route_built() && !project.building();
            if (!ready) look::note(look::Icon::clock, tr("Building the route..."), look::Tone::accent);
            // No keys here: it comes up by itself, minutes after it was asked for.
            switch (look::dialog_buttons(tr("Open the project's route"), tr("Later"), ready, false)) {
            case look::DialogChoice::ok:
                open_project_route();
                ImGui::CloseCurrentPopup();
                break;
            case look::DialogChoice::cancel: ImGui::CloseCurrentPopup(); break;
            default: break;
            }
            look::end_dialog();
        }
        if (std::exchange(new_open, false)) {
            if (!new_folder[0]) {
                const auto base = utf8_path(project::default_projects_folder());
                std::snprintf(new_folder, sizeof new_folder, "%s", base.c_str());
            }
            project_error = std::exchange(dialog_error, {});
            new_installed = project.installed_routes();
            ImGui::OpenPopup("###new_project");
        }
        if (std::exchange(open_open, false)) {
            project_error = std::exchange(dialog_error, {});
            ImGui::OpenPopup("###open_project");
        }
        const std::string new_title = std::string(tr("New project")) + "###new_project";
        if (look::begin_dialog(new_title.c_str())) {
            look::hint(tr("A project is a folder of sources; Build makes a route of it in ROUTES_OPENRTS."));
            if (look::begin_form("##new", 0.26f)) {
                look::form_row(tr("Name"));
                if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
                if (ImGui::InputText("##name", new_name, sizeof new_name) && new_id_made == new_id) {
                    new_id_made = project::route_id_of(new_name).substr(0, sizeof new_id - 1);
                    std::snprintf(new_id, sizeof new_id, "%s", new_id_made.c_str());
                }
                look::form_row(tr("Route id"));
                ImGui::InputTextWithHint("##id", tr("letters, digits, _ -"), new_id, sizeof new_id);
                look::form_row(tr("Folder"));
                folder_field("##folder", new_folder, sizeof new_folder, tr("The folder for the project"));
                look::end_form();
            }
            const std::string id = new_id;
            const auto folder = std::filesystem::path(std::u8string(new_folder, new_folder + std::strlen(new_folder))) / std::filesystem::path(std::u8string(id.begin(), id.end()));
            project_place(folder);
            if (!id.empty() && !project::valid_route_id(id)) look::note(look::Icon::error, tr("id: Latin letters, digits, _ - ."), look::Tone::bad);
            const bool taken = std::any_of(new_installed.begin(), new_installed.end(), [&](const auto& route) { return core::fold_case(route) == core::fold_case(id); });
            if (taken) look::note(look::Icon::error, tr("this route is installed: choose another id"), look::Tone::bad);
            if (!project_error.empty()) look::note(look::Icon::error, project_error.c_str(), look::Tone::bad);
            switch (look::dialog_buttons(tr("Make"), tr("Cancel"), project::valid_route_id(id) && !taken)) {
            case look::DialogChoice::ok:
                make_project(folder, new_name[0] ? new_name : id, id);
                if (project_error.empty()) ImGui::CloseCurrentPopup();
                break;
            case look::DialogChoice::cancel: ImGui::CloseCurrentPopup(); break;
            default: break;
            }
            look::end_dialog();
        }
        if (std::exchange(convert_open, false)) {
            convert_routes = project.installed_routes();
            if (!convert_folder[0]) {
                const auto base = utf8_path(project::default_projects_folder());
                std::snprintf(convert_folder, sizeof convert_folder, "%s", base.c_str());
            }
            project_error.clear();
            ImGui::OpenPopup("###convert_route");
        }
        const std::string convert_title = std::string(tr("Convert an RTS route")) + "###convert_route";
        if (look::begin_dialog(convert_title.c_str(), 620.0f)) {
            look::hint((std::string(tr("The route becomes an openRTS project: its world tiles scenes, its other files sources.")) + " "
                        + tr("The original is only read; then the project is opened and built."))
                           .c_str());
            if (look::begin_form("##convert", 0.26f)) {
                look::form_row(tr("Route"));
                const char* shown = convert_route >= 0 && convert_route < static_cast<int>(convert_routes.size())
                                        ? convert_routes[static_cast<std::size_t>(convert_route)].c_str()
                                        : tr("(choose)");
                if (ImGui::BeginCombo("##route", shown)) {
                    for (std::size_t i = 0; i < convert_routes.size(); ++i)
                        if (ImGui::Selectable(convert_routes[i].c_str(), static_cast<int>(i) == convert_route)) {
                            convert_route = static_cast<int>(i);
                            std::snprintf(convert_id, sizeof convert_id, "%s_openrts", convert_routes[i].c_str());
                        }
                    ImGui::EndCombo();
                }
                if (convert_routes.empty()) {
                    look::form_row("");
                    look::note(look::Icon::warning, tr("no routes in ROUTES"), look::Tone::bad);
                }
                look::form_row(tr("Route id"));
                ImGui::InputTextWithHint("##id", tr("letters, digits, _ -"), convert_id, sizeof convert_id);
                look::form_row(tr("Folder"));
                folder_field("##folder", convert_folder, sizeof convert_folder, tr("The folder for the project"));
                look::end_form();
            }
            look::checkbox(tr("With the mods (the route as the game shows it)"), &convert_mods);
            look::checkbox(tr("The terrain made openRTS's own too (2 m tiles with MSTS's holes, water and patches; takes more disk)"),
                           &convert_terrain);
            const std::string id = convert_id;
            const auto folder = std::filesystem::path(std::u8string(convert_folder, convert_folder + std::strlen(convert_folder)))
                                / std::filesystem::path(std::u8string(id.begin(), id.end()));
            project_place(folder);
            if (!id.empty() && !project::valid_route_id(id)) look::note(look::Icon::error, tr("id: Latin letters, digits, _ - ."), look::Tone::bad);
            const bool ready = convert_route >= 0 && project::valid_route_id(id);
            switch (look::dialog_buttons(tr("Convert"), tr("Cancel"), ready)) {
            case look::DialogChoice::ok:
                project.convert(convert_routes[static_cast<std::size_t>(convert_route)], folder, id, convert_mods, convert_terrain);
                ImGui::CloseCurrentPopup();
                break;
            case look::DialogChoice::cancel: ImGui::CloseCurrentPopup(); break;
            default: break;
            }
            look::end_dialog();
        }
        const std::string open_title = std::string(tr("Open project")) + "###open_project";
        if (look::begin_dialog(open_title.c_str(), 620.0f)) {
            look::form_wide(tr("The project's folder (the one with project.json5):"));
            if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
            folder_field("##open_folder", open_folder, sizeof open_folder, tr("The project's folder"));
            if (!project.recent.empty()) {
                look::section(tr("Recent projects"), look::Icon::clock);
                for (const auto& r : project.recent)
                    if (ImGui::Selectable(r.c_str())) std::snprintf(open_folder, sizeof open_folder, "%s", r.c_str());
            }
            if (!project_error.empty()) look::note(look::Icon::error, project_error.c_str(), look::Tone::bad);
            switch (look::dialog_buttons(tr("Open"), tr("Cancel"), open_folder[0] != 0)) {
            case look::DialogChoice::ok:
                open_project(open_folder);
                if (project_error.empty()) ImGui::CloseCurrentPopup();
                break;
            case look::DialogChoice::cancel: ImGui::CloseCurrentPopup(); break;
            default: break;
            }
            look::end_dialog();
        }
        project.draw_dialogs();
        close_dialog();
    }

    // The Inspector is of what was last worked on: a car chosen in the
    // consist's windows or its train on the track, an object of the map.
    // Looking round with the right button changes nothing.
    void follow_work() {
        const auto* window = ImGui::GetCurrentContext()->NavWindow;
        if (window) window = window->RootWindow;
        const bool moved = window != work_window, click = ImGui::IsMouseClicked(ImGuiMouseButton_Left);
        work_window = window;
        if (!window || (!moved && !click)) return;
        const auto is = [&](const char* id) { return std::strstr(window->Name, id) != nullptr; };
        if (is(studio_window)) work = car_studio ? Work::car : Work::consist;
        else if (is("###editor_consist")) work = Work::consist;
        else if (is("###inspector_tree") && !claimed.tree) work = Work::map;
        else if (is(edit_window) && click) work = consist.has_mouse() ? Work::consist : Work::map;
    }

    // The Signalling window in front.
    void open_signalling() {
        signalling.open_window();
        wanted_window = SignallingTools::window;
    }

    // A car into the car editor: its Studio in front.
    void open_car(const StockItem& item) {
        cars.view().open(item);
        show_car();
    }
    void show_car() {
        work = Work::car;
        car_studio = true;
        wanted_window = studio_window;
    }

    // Map, consist, car: at the right end of the menu's row, as the rest of
    // the row leaves room for them.
    void work_switch() {
        const auto& style = ImGui::GetStyle();
        const char* names[]{tr("Map"), tr("Consist"), tr("Car")};
        const look::Icon icons[]{look::Icon::map, look::Icon::train, look::Icon::cube};
        float width = 0.0f;
        look::ButtonLook looks[3];
        for (int i = 0; i < 3; ++i) {
            looks[i] = {.selected = static_cast<int>(work) == i, .quiet = true};
            width += look::button_width(icons[i], names[i], looks[i]) + (i > 0 ? style.ItemSpacing.x : 0.0f);
        }
        const float x = ImGui::GetWindowWidth() - width - style.WindowPadding.x;
        if (x < ImGui::GetCursorPosX()) return;
        ImGui::SetCursorPosX(x);
        for (int i = 0; i < 3; ++i) {
            if (i > 0) ImGui::SameLine();
            if (look::button(icons[i], (std::string(names[i]) + "##work" + std::to_string(i)).c_str(), looks[i])) go_to(static_cast<Work>(i));
        }
    }
    void go_to(const Work what) {
        if (what == Work::map) {
            work = Work::map;
            car_studio = false;
            wanted_tab = Tab::edit;
        } else if (what == Work::consist) {
            work = Work::consist;
            car_studio = false;
            consist.open_window();
            wanted_window = "###editor_consist";
        } else if (cars.view().item()) {
            show_car();
        } else if (const auto chosen = consist.chosen_files(); !chosen.empty()) {
            open_car(chosen.front());
        } else {
            look::toast(look::Icon::cube, tr("Double click a car: in Assets or in the consist's table."));
            assets_open = true;
            wanted_window = assets_window;
        }
    }

    // Every changed companion of a car, and the project's own word on it.
    [[nodiscard]] bool save_cars(std::string& error) {
        if (cars.unsaved()) error = cars.save();
        return error.empty();
    }

    // The window told to close with something not saved, or the project left
    // with it (let_go).
    void close_dialog() {
        const bool closing = !ask_then;
        const std::string title = std::string(closing ? tr("Close the editor?") : tr("Save the changes?")) + "###close_editor";
        if (ask_close) {
            ImGui::OpenPopup(title.c_str());
            close_error.clear();
        }
        ask_close = false;
        if (!look::begin_dialog(title.c_str(), 600.0f)) return;
        ImGui::TextUnformatted(tr("Not saved:"));
        if (const auto scenes = objects.world().unsaved().size() + objects.world().unsaved_models().size(); scenes > 0)
            ImGui::BulletText("%s", trf("the world's objects: files %zu", scenes).c_str());
        if (const auto tiles = terrain.unsaved(); tiles > 0) ImGui::BulletText("%s", trf("the ground: tiles %zu", tiles).c_str());
        if (const auto tiles = fill.unsaved(); tiles > 0) ImGui::BulletText("%s", trf("the trees: tiles %zu", tiles).c_str());
        if (fill.roads().busy()) ImGui::BulletText("%s", tr("the road being drawn"));
        if (fill.platforms().busy()) ImGui::BulletText("%s", tr("the platform being placed"));
        if (fill.fences().busy()) ImGui::BulletText("%s", tr("the fence being drawn"));
        if (ask_ends && consist.unsaved()) ImGui::BulletText("%s", trf("the consist \"%s\"", consist.model().document().name().c_str()).c_str());
        if (ask_ends)
            for (const auto& name : graphs.unsaved_names()) ImGui::BulletText("%s", trf("the graph \"%s\"", name.c_str()).c_str());
        if (const auto model = unsaved_model(); ask_ends && !model.empty()) ImGui::BulletText("%s", trf("the material of %s", model.c_str()).c_str());
        if (const auto files = cars.data().unsaved_files().size(); files > 0) ImGui::BulletText("%s", trf("the cars' data: files %zu", files).c_str());
        if (signalling.data().unsaved()) ImGui::BulletText("%s", tr("the signalling: signalling.json5"));
        if (!close_error.empty()) look::note(look::Icon::error, close_error.c_str(), look::Tone::bad);
        // Enter saves and goes on, Esc goes back.
        const auto choice = closing ? look::dialog_buttons(tr("Save and close"), tr("Back to the editor"), true, true, tr("Close without saving"))
                                    : look::dialog_buttons(tr("Save"), tr("Cancel"), true, true, tr("Do not save"));
        const bool save = choice == look::DialogChoice::ok;
        bool close = choice == look::DialogChoice::other;
        const bool back = choice == look::DialogChoice::cancel;
        if (save) {
            close_error.clear();
            close = objects.world().active() ? objects.save(close_error) : terrain.save(close_error);
            close = close && save_cars(close_error);
            if (close && ask_ends && !unsaved_model().empty()) {
                close_error = bridge.save_model ? bridge.save_model() : std::string();
                close = close_error.empty();
            }
            if (close && ask_ends && graphs.unsaved() > 0) close = graphs.save_all(close_error);
            // Not saved, or in no file yet: its window asks where or says why.
            if (close && ask_ends && consist.unsaved() && !consist.save()) {
                close = false;
                wanted_window = "###editor_consist";
                ask_then = {};
                ImGui::CloseCurrentPopup();
            }
        }
        // Let go: the copy of it too.
        if (choice == look::DialogChoice::other) autosave->let_go();
        if (close && closing) close_confirmed = commands.quit = true;
        if (close || back) ImGui::CloseCurrentPopup();
        look::end_dialog();
        if (back) ask_then = {}, (void)play.take_restart(); // Play's wish goes with it
        // Once this dialog is gone: what goes on may bring up one of its own.
        if (close && !closing) {
            let_gone = choice == look::DialogChoice::other;
            if (let_gone) cars.let_go();
            std::exchange(ask_then, {})();
            let_gone = false;
        }
    }

    // Ctrl+Z (`again`: Ctrl+Y) of a line being drawn: its last point taken
    // back, put again; true: a line has the key, the project's steps wait.
    // Every tool that is given one point after another has its line here.
    bool line_key(const bool again) {
        return track.line_key(again) || fill.line_key(again) || track_objects.train_paths().line_key(again)
               || track_objects.contact_lines().line_key(again);
    }

    void shortcuts() {
        const auto& io = ImGui::GetIO();
        if (io.WantTextInput) return;
        const bool back = ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_Z);
        const bool again = ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_Y) || ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_Z);
        if ((back || again) && tab == Tab::edit && !objects.world().stepping() && line_key(again))
            for (const auto key : {ImGuiKey_Z, ImGuiKey_Y}) ImGui::SetKeyOwner(key, ImHashStr("a line's key"), ImGuiInputFlags_LockThisFrame);
        if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_P, ImGuiInputFlags_RouteGlobal)) (frame.session ? commands.stop : commands.play) = true;
        if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_P, ImGuiInputFlags_RouteGlobal) && !frame.session)
            commands.play = commands.play_here = true;
        if (!graphs.has_keys() && ImGui::Shortcut(ImGuiMod_Shift | ImGuiKey_Space, ImGuiInputFlags_RouteGlobal)) maximized = !maximized;
        if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_B, ImGuiInputFlags_RouteGlobal) && project.project()) project.build();
        // The graph window has the keys: an Esc, a Delete, a Ctrl+Z are its own.
        if (graphs.has_keys()) return;
        // (With the live world its own Ctrl+S saves the cars' data too.)
        if (!objects.active() && cars.unsaved() && ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_S, ImGuiInputFlags_RouteGlobal)) (void)cars.save();
        // Esc in Edit: the choice dropped, whichever of its windows has the
        // keys (an open menu or popup takes it first, to close).
        const bool escape = tab == Tab::edit && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId) && ImGui::IsKeyPressed(ImGuiKey_Escape, false);
        // The start screen first: Esc puts it away.
        if (escape && start_visible()) start_shown = false;
        else if (escape && from_disk.escape()) {
        } else if (escape && work == Work::car) cars.view().escape();
        else if (escape && (block_edit.escape() || blocks.escape())) {
        }
        else if (escape && tool == Tool::select && signalling.escape()) {
        }
        else if (escape && (terrain.escape() || track_aids.escape() || track.escape() || track_objects.escape() || fill.escape())) {
        } else if (escape && objects.active()) objects.escape();
        else if (escape && !frame.selection.empty()) commands.deselect = true;
        objects.shortcuts(game_focused || game_hovered, [this] { return track_objects.contact_lines().delete_mast(); });
        terrain.shortcuts(tab == Tab::edit && (game_focused || game_hovered));
        track.shortcuts(tab == Tab::edit && (game_focused || game_hovered));
        track_aids.shortcuts(tab == Tab::edit && (game_focused || game_hovered));
        fill.shortcuts(tab == Tab::edit && (game_focused || game_hovered));
        block_edit.shortcuts(tab == Tab::edit && (game_focused || game_hovered));
        // The Track objects tool's Tab and F (F turns a chosen object on the
        // track round instead of showing it).
        const bool f_taken = track_objects.shortcuts(tab == Tab::edit && (game_focused || game_hovered));
        // The tools and F: in Edit, over the picture, the view not being
        // turned (then W A S D Q E fly it).
        if (tab != Tab::edit || !(game_focused || game_hovered) || ImGui::IsMouseDown(ImGuiMouseButton_Right) || io.KeyCtrl || io.KeyAlt) return;
        static constexpr ImGuiKey keys[] = {ImGuiKey_Q, ImGuiKey_W, ImGuiKey_E, ImGuiKey_R, ImGuiKey_T, ImGuiKey_Y, ImGuiKey_U, ImGuiKey_I, ImGuiKey_O};
        for (int i = 0; i < ready_tools; ++i)
            if (ImGui::IsKeyPressed(keys[i], false)) choose_tool(static_cast<Tool>(i)), work = Work::map;
        if (!f_taken && ImGui::IsKeyPressed(ImGuiKey_F, false)) {
            if (objects.active()) objects.focus();
            else if (!frame.selection.empty()) commands.focus = true;
        }
    }

    void mcp_panel() {
        ui::dockable_next_window();
        ImGui::SetNextWindowSize({look::px(480.0f), look::px(330.0f)}, ImGuiCond_FirstUseEver);
        const std::string title = std::string(tr("MCP server")) + mcp_window;
        if (!ImGui::Begin(title.c_str(), &mcp_open)) {
            ImGui::End();
            return;
        }
        look::hint(tr("An AI client works the editor through it; only from this computer, only with the token."));
        bool changed = false;
        if (look::checkbox(tr("The server is on"), &mcp.enabled)) changed = true;
        if (look::checkbox(tr("Read only: the client sees, changes nothing"), &mcp.read_only)) changed = true;
        look::begin_form("##mcp", 0.30f);
        look::form_row(tr("Port (127.0.0.1)"));
        if (ImGui::InputInt("##port", &port_text, 0, 0, ImGuiInputTextFlags_EnterReturnsTrue)) {
            port_text = std::clamp(port_text, 1024, 65535);
            mcp.port = static_cast<std::uint16_t>(port_text);
            changed = true;
        }
        look::form_row(tr("Token"));
        {
            const look::FontScope mono(look::Font::mono);
            ui::wrapped_text(show_token ? mcp.token.c_str() : "****************");
        }
        look::end_form();
        if (look::button(show_token ? look::Icon::eye_off : look::Icon::eye, show_token ? tr("Hide") : tr("Show it"))) show_token = !show_token;
        ui::same_line_if_fits(look::button_width(look::Icon::refresh, tr("New token")));
        if (look::button(look::Icon::refresh, tr("New token"))) {
            mcp.token = random_token();
            changed = true;
        }
        const auto port = server.running() ? server.port() : mcp.port;
        const std::string command = "claude mcp add --transport http openrts http://127.0.0.1:" + std::to_string(port)
                                    + "/mcp --header \"Authorization: Bearer " + mcp.token + "\"";
        if (look::button(look::Icon::copy, tr("Copy the command for Claude Code"), {.primary = true})) {
            ImGui::SetClipboardText(command.c_str());
            look::toast(look::Icon::check, tr("Copied"), look::Tone::good);
        }
        look::hint(tr("(it holds the token)"));
        ImGui::Separator();
        look::dot(!mcp.enabled ? look::Tone::neutral : mcp_error.empty() ? look::Tone::good : look::Tone::bad);
        ImGui::SameLine();
        ui::wrapped_text(status_mcp().c_str());
        if (endpoint) look::hint(trf("requests answered: %llu", static_cast<unsigned long long>(endpoint->requests())).c_str());
        if (changed) {
            apply_mcp();
            save_settings();
        }
        ImGui::End();
    }

    void help_panel() {
        if (!ImGui::Begin(tr("The editor's keys and mouse###editor_help"), &help_open, ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::End();
            return;
        }
        struct Row {
            const char* key; // nullptr: a part's title
            const char* what;
        };
        static constexpr Row left[] = {
            {nullptr, "Camera"},
            {"right button", "turns the view"},
            {"W A S D Q E", "fly, the right button held"},
            {"Shift", "faster"},
            {"wheel", "the camera's speed"},
            {"Alt + left button", "orbits"},
            {"middle button", "moves the view sideways"},
            {"F", "to the chosen object"},
            {nullptr, "Tools"},
            {"Q W E R", "select, move, rotate, scale"},
            {"T Y U I", "ground, track, track objects, fill"},
            {"[ ]", "the brush's radius"},
            {"Enter", "the line drawn is laid"},
            {"Esc", "a step back"},
        };
        static constexpr Row right[] = {
            {nullptr, "Objects"},
            {"Ctrl+Z, Ctrl+Y", "undo, redo"},
            {"Ctrl+S", "save"},
            {"Ctrl+C, Ctrl+V", "copy, paste"},
            {"Ctrl+D", "duplicate"},
            {"Ctrl+G", "group"},
            {"Ctrl+A", "all of the same scene, or of the tile under the camera"},
            {"Ctrl+H, Ctrl+L", "hide, lock"},
            {"F2", "rename"},
            {"Del", "delete"},
            {nullptr, "Game"},
            {"Ctrl+B", "build the route"},
            {"Ctrl+P", "play, stop"},
            {"Ctrl+Shift+P", "play from here"},
            {"Shift+Space", "the whole window"},
        };
        if (ImGui::BeginTable("##keys", 2, ImGuiTableFlags_None, {look::px(720.0f), 0.0f})) {
            for (const auto rows : {std::span<const Row>(left), std::span<const Row>(right)}) {
                ImGui::TableNextColumn();
                const float at = ImGui::GetCursorPosX() + look::px(140.0f);
                for (const auto& row : rows) {
                    if (!row.key) {
                        look::section(tr(row.what));
                        continue;
                    }
                    look::key_cap(tr(row.key));
                    ImGui::SameLine();
                    ImGui::SetCursorPosX(at);
                    ImGui::TextUnformatted(tr(row.what));
                }
            }
            ImGui::EndTable();
        }
        ImGui::End();
    }

    look::Flow bar_flow;       // the toolbar's rows
    float bar_height = 0.0f; // how high they are drawn
    look::Flow bar_flow_plain; // the same without the tools' keys, when that saves a row
    bool visible_[2] = {true, true};
};

Host::Host(Options options) : impl_(std::make_unique<Impl>()) {
    impl_->options = std::move(options);
    const auto text = impl_->options.layout_file.u8string();
    impl_->layout_text.assign(text.begin(), text.end());
    impl_->start_page.set_user_data(impl_->options.settings_file.parent_path());
    impl_->load_settings();
    impl_->project.set_installation(impl_->options.installation);
    impl_->project.set_version(impl_->options.version);
    impl_->project.set_game_files([impl = impl_.get()] { return impl->bridge.vfs ? impl->bridge.vfs() : nullptr; });
    if (!impl_->options.project.empty()) impl_->open_project(Impl::utf8_path(impl_->options.project));
    impl_->autosave = std::make_unique<Autosave>(
        Autosave::Work{.parts = [impl = impl_.get()](std::vector<UnsavedPart>& out) { impl->unsaved_parts(out); },
                       .files = [impl = impl_.get()](const UnsavedPart& part, const Until until) { return impl->unsaved_files(part, until); },
                       .ties = [impl = impl_.get()] { return impl->objects.world().unsaved_ties(); },
                       .restore = [impl = impl_.get()](const project::AutosaveCopy& copy, bool& whole) { return impl->put_back(copy, whole); },
                       .say = [impl = impl_.get()](const std::string& line) { impl->project.say(line); }},
        impl_->options.version, impl_->options.autosave_seconds);
    impl_->play.want(impl_->options.play);
    if (impl_->options.consist) {
        impl_->consist.open_window();
        impl_->wanted_window = "###editor_consist";
        impl_->start_shown = false; // no project needed for a consist
    }
    impl_->dock_class = ImHashStr("openrts_editor");
    // Saved scenes built (a build under way: once it ends).
    // Ctrl+S, the menu's Save, MCP's save: the ground's tiles with the scenes.
    impl_->objects.set_also_save([impl = impl_.get()](std::string& error) { return impl->terrain.save(error) && impl->fill.save(error) && impl->save_cars(error) && impl->signalling.data().save(error) && impl->graphs.save_all(error); },
                                 [impl = impl_.get()] { return impl->terrain.unsaved() + impl->fill.unsaved(); });
    impl_->objects.set_signalling_unsaved([impl = impl_.get()] { return impl->signalling.data().unsaved(); });
    impl_->assets.open_prefab = [impl = impl_.get()](const std::string& file) {
        impl->objects.open_asked(file);
        impl->wanted_tab = Tab::edit; // (why not is said over its picture)
    };
    impl_->objects.set_saved_callback([impl = impl_.get()] {
        look::toast(look::Icon::check, tr("Saved"), look::Tone::good);
        if (!impl->project.project()) return;
        // The project's picture on the start screen: as it is now.
        impl->thumb_wanted = true;
        impl->thumb_wait = 0.5;
        if (impl->project.building()) impl->build_after_save = true;
        else impl->project.build();
    });
    impl_->track.ground_ui = [impl = impl_.get()] { impl->track_ground.draw_ui(); };
    impl_->track.parts_ui = [impl = impl_.get()] {
        if (!impl->track_parts.has_ui()) return;
        ImGui::Separator();
        if (ImGui::CollapsingHeader(tr("Straights and curves"), ImGuiTreeNodeFlags_DefaultOpen)) impl->track_parts.ui();
    };
    impl_->track_parts.beside = [impl = impl_.get()](const ObjectKey& key) {
        impl->choose_tool(Tool::track);
        impl->track.open_window();
        impl->track_aids.beside_of({key});
    };
    impl_->track_move.set_magnet(&impl_->track.magnet);
    impl_->objects.set_track_move(&impl_->track_move);
    impl_->objects.set_track_ui([impl = impl_.get()] { impl->track_parts.ui(); });
    impl_->materials.set_onto_figure([impl = impl_.get()](const ObjectKey& key, const float x, const float y, const bool whole, const std::string& material, const bool drop) {
        return impl->blocks.material_over(key, x, y, whole, material, drop);
    });
    impl_->materials.set_carry_users([impl = impl_.get()](const std::string& from, const std::string& to, std::function<void(bool, const std::string&)> then) {
        impl->links.when_ready([impl, from, to, then = std::move(then)](const AssetLinks::Links& links) {
            const auto uses = links ? links->used_by(from) : std::vector<project::References::Use>{};
            if (std::all_of(uses.begin(), uses.end(), [](const auto& use) { return use.file->file.path.ends_with(project::material_file_suffix); })) return then(false, {});
            const AssetMoves::Request request{.moves = {{from, to}}};
            impl->moves.plan(request, [impl, request, then](const AssetMoves::Preview& preview) {
                std::string error = preview.plan.error;
                const bool done = preview.plan.ok() && impl->moves.apply(request, preview.plan, error);
                then(done, error);
            });
        });
    });
    impl_->objects.set_figures({
        .fields = [impl = impl_.get()](const std::span<const ObjectKey> keys, const bool read_only) { return impl->blocks.inspector(keys, read_only); },
        .menu =
            [impl = impl_.get()] {
                if (!impl->blocks.figure_menu()) return false;
                // Put with the Edit picture's own mouse, whichever tool it was.
                impl->choose_tool(Tool::select);
                impl->work = Impl::Work::map;
                if (impl->tab != Tab::edit) impl->wanted_tab = Tab::edit;
                return true;
            },
        .clicked_again =
            [impl = impl_.get()](const ObjectKey& key, const float x, const float y) {
                impl->blocks.clicked_again(key, x, y);
                impl->track_parts.clicked_again(key, x, y);
            },
        .has_handles = [impl = impl_.get()] { return impl->blocks.has_handles(); },
    });
    impl_->objects.set_signal_ui([impl = impl_.get()](const ObjectKey& signal) { impl->signalling.inspector_ui(signal); });
    impl_->signalling.choose_tool = [impl = impl_.get()](const Tool tool) { impl->choose_tool(tool); };
    impl_->track_objects.signal_ui = [impl = impl_.get()](const ObjectKey& signal) { impl->signalling.signal_ui(signal); };
    impl_->assets.show_moved = [impl = impl_.get()] { impl->moves.show_offers(); };
    impl_->assets.move = [impl = impl_.get()](const std::string& path, const bool folder) { impl->moves.ask(path, folder); };
    // "Where it is used": to the object, chosen and in the view.
    impl_->assets.show_object = [impl = impl_.get()](const project::Source& scene, const std::uint64_t object) {
        auto& world = impl->objects.world();
        // A prefab's: it opened.
        const bool prefab = scene.root == project::Root::content;
        if (prefab && !impl->objects.open_asked(scene.path)) return;
        const auto key = prefab ? world.open_prefab() : AssetLinks::scene_of(scene);
        // (A prefab open shows its own objects alone.)
        if (!prefab)
            while (world.open_prefab()) world.close_prefab();
        if (!key || !world.active() || !world.find({*key, object})) {
            impl->project.log.push_back(tr("The object is not shown: open the project's route (the button over the Edit picture)."));
            return;
        }
        const ObjectKey chosen{*key, object};
        world.choose({&chosen, 1});
        impl->wanted_tab = Tab::edit;
        impl->objects.focus();
    };
    ui::set_dock_class(impl_->dock_class);
    impl_->apply_mcp();
}

Host::~Host() {
    impl_->server.stop();
    // (The project as it is now; close_dialog() has had its answer.)
    impl_->autosave->update(impl_->autosave_frame());
    impl_->autosave->finish(impl_->autosave_frame().busy);
    impl_->save_settings();
    ui::set_dock_class(0);
    ui::clear_game_view();
}

void Host::begin_frame(const FrameState& state) {
    auto& impl = *impl_;
    // The editor's look on its menu, bars, dock space and panels; off
    // again for the game's windows drawn after (ui/look.hpp).
    const look::Scope editor_look;
    impl.frame = state;
    impl.keep_view();
    impl.map_or_prefab();
    impl.objects.update({.frame = &impl.frame,
                         .bridge = &impl.standing,
                         .project = impl.project.project() ? &*impl.project.project() : nullptr,
                         .tab = impl.tab,
                         .tool = impl.tool,
                         .snap = &impl.snap});
    const BlockFrame block_frame{.frame = &impl.frame, .bridge = &impl.standing, .snap = &impl.snap, .tab = impl.tab, .tool = impl.tool};
    impl.blocks.update(block_frame);
    impl.block_edit.update(block_frame, &impl.project);
    impl.materials.update({.frame = &impl.frame,
                           .bridge = &impl.bridge,
                           .project = impl.project.project() ? &*impl.project.project() : nullptr,
                           .world = &impl.objects.world()});
    impl.graphs.update({.bridge = &impl.bridge,
                        .vfs = impl.bridge.vfs && !impl.frame.loading ? impl.bridge.vfs() : nullptr,
                        .project = impl.project.project() ? &*impl.project.project() : nullptr,
                        .settings = impl.options.settings_file.parent_path(),
                        .seconds = ImGui::GetIO().DeltaTime,
                        .saved = [&impl] {
                            impl.assets.sources.clear(); // listed again: it may be a new one
                            if (!impl.project.project()) return;
                            if (impl.project.building()) impl.build_after_save = true;
                            else impl.project.build();
                        }});
    impl.from_disk.update({.frame = &impl.frame,
                           .bridge = &impl.standing,
                           .work = &impl.project,
                           .world = &impl.objects.world(),
                           .assets_folder = impl.assets.source_folder,
                           .take = [&impl](const std::string_view window, const std::vector<std::filesystem::path>& files) { return impl.terrain.take_files(window, files); },
                           .mast_points = [&impl](const std::string& source) { (void)impl.track_objects.contact_lines().points_ui(source); }});
    // What came in, where "Assets" shows it.
    if (const auto imported = impl.from_disk.take_imported(); !imported.empty()) {
        impl.assets.source_folder = imported.substr(0, (std::min)(imported.rfind('/'), imported.size()));
        if (impl.assets.source_folder == imported) impl.assets.source_folder.clear();
        impl.assets.chosen_source = imported;
        impl.assets_open = true;
    }
    impl.terrain.update({.frame = &impl.frame,
                         .bridge = &impl.bridge,
                         .project = impl.project.project() ? &*impl.project.project() : nullptr,
                         .world = &impl.objects.world(),
                         .tab = impl.tab,
                         .tool = impl.tool,
                         .set_new_ground = [&impl](const project::NewGround& ground, std::string& error) {
                             return impl.project.set_new_ground(ground, error);
                         },
                         .set_start_tile = [&impl](const std::int32_t tile_x, const std::int32_t tile_z, std::string& error) {
                             return impl.project.set_start_tile(tile_x, tile_z, error);
                         },
                         // Saved (the save builds it), opened again once built.
                         .save_build_open = [&impl](std::string& error) { return impl.save_build_open(error); },
                         .planted = [&impl](const std::int32_t tile_x, const std::int32_t tile_z) {
                             return impl.fill.field().standing(tile_x, tile_z);
                         },
                         .over_map = [&impl](ImDrawList* list, const MapPicture& map) { impl.overlays.draw_on_map(list, map); },
                         .files_version = impl.project.files_version(),
                         .build = [&impl](std::vector<project::Source> files) { impl.project.build(std::move(files)); }});
    impl.track.update({.frame = &impl.frame,
                       .bridge = &impl.bridge,
                       .project = impl.project.project() ? &*impl.project.project() : nullptr,
                       .world = &impl.objects.world(),
                       .tab = impl.tab,
                       .tool = impl.tool,
                       .set_track_limits = [&impl](const project::TrackLimits& limits, std::string& error) {
                           return impl.project.set_track_limits(limits, error);
                       },
                       .ground_height = [&impl](const double x, const double z) { return impl.terrain.tiles().height({x, z}); },
                       .installation = impl.project.installation(),
                       .output = impl.project.project() ? impl.project.output() : std::filesystem::path()});
    impl.track_parts.update({.frame = &impl.frame, .world = &impl.objects.world(), .tab = impl.tab, .tool = impl.tool});
    impl.track_aids.update({.frame = &impl.frame, .bridge = &impl.bridge, .world = &impl.objects.world(), .tab = impl.tab, .tool = impl.tool, .terrain = &impl.terrain});
    impl.track_objects.update({.frame = &impl.frame,
                               .bridge = &impl.bridge,
                               .project = impl.project.project() ? &*impl.project.project() : nullptr,
                               .world = &impl.objects.world(),
                               .tab = impl.tab,
                               .tool = impl.tool,
                               .set_track_limits = [&impl](const project::TrackLimits& limits, std::string& error) {
                                   return impl.project.set_track_limits(limits, error);
                               },
                               .installation = impl.project.installation(),
                               .output = impl.project.project() ? impl.project.output() : std::filesystem::path(),
                               .build_platform = [&impl](const ObjectKey& key) { impl.build_platform(key); }});
    impl.signalling.update({.frame = &impl.frame,
                            .bridge = &impl.bridge,
                            .project = impl.project.project() ? &*impl.project.project() : nullptr,
                            .world = &impl.objects.world(),
                            .tab = impl.tab,
                            .tool = impl.tool,
                            .installation = impl.project.installation(),
                            .output = impl.project.project() ? impl.project.output() : std::filesystem::path()});
    impl.fill.update({.frame = &impl.frame,
                      .bridge = &impl.bridge,
                      .project = impl.project.project() ? &*impl.project.project() : nullptr,
                      .world = &impl.objects.world(),
                      .tab = impl.tab,
                      .tool = impl.tool,
                      .terrain = &impl.terrain,
                      .picture = [&impl](const std::string& path) { return impl.picture_of(path); },
                      .track_objects = &impl.track_objects});
    impl.track_ground.update({.frame = &impl.frame,
                              .bridge = &impl.bridge,
                              .project = impl.project.project() ? &*impl.project.project() : nullptr,
                              .world = &impl.objects.world(),
                              .tab = impl.tab,
                              .tool = impl.tool,
                              .installation = impl.project.installation(),
                              .output = impl.project.project() ? impl.project.output() : std::filesystem::path()});
    impl.overlays.update({.frame = &impl.frame,
                          .bridge = &impl.bridge,
                          .project = impl.project.project() ? &*impl.project.project() : nullptr,
                          .shown = impl.show.overlays,
                          .geo = impl.terrain.route_geo(),
                          .undo = impl.objects.active() ? &impl.objects.world().undo() : nullptr,
                          .ground_version = [&impl](const TerrainKey& tile) { return impl.terrain.tiles().version(tile); },
                          .route_tiles = [&impl] { return impl.terrain.route_tiles(); },
                          .place_open = [&impl] { return impl.terrain.place_open(); },
                          .tie = [&impl](const formats::GeoPoint& at, std::string& error) { return impl.terrain.tie_start(at, error); }});
    ImGuiViewport* viewport = ImGui::GetMainViewport();
    impl.menu_bar();
    impl.toolbar(viewport);
    impl.status_bar(viewport);
    impl.dock_id = ImHashStr("openrts_editor_dock");
    if (impl.reset_layout || !ImGui::DockBuilderGetNode(impl.dock_id)) {
        impl.build_layout(viewport);
        impl.reset_layout = false;
    }
    ImGuiWindowClass window_class;
    window_class.ClassId = impl.dock_class;
    window_class.DockingAllowUnclassed = false;
    impl.keep_picture_room(viewport);
    // The graphs over the whole window till another of its windows is asked for.
    if (impl.graphs.full() && (impl.wanted_tab || impl.wanted_map || impl.maximized || (!impl.wanted_window.empty() && impl.wanted_window != GraphWindow::window))) impl.graphs.set_full(false), (void)impl.graphs.take_shown();
    ImGui::DockSpaceOverViewport(impl.dock_id, viewport, impl.maximized || impl.graphs.full() ? ImGuiDockNodeFlags_KeepAliveOnly : 0, &window_class);
    impl.game_hovered = false;
    if (impl.asked_tab && (impl.wanted_tab || impl.maximized || impl.asked_frames-- <= 0)) impl.asked_tab.reset();
    if (impl.asked_tab && !impl.visible_[static_cast<int>(*impl.asked_tab)]) impl.wanted_tab = impl.asked_tab;
    if (impl.maximized) {
        impl.maximized_panel(viewport);
    } else if (impl.graphs.full()) {
        impl.visible_[0] = impl.visible_[1] = false;
    } else {
        // The edit panel first: as tabs of one node only the shown one draws.
        const std::string edit = std::string(tr("Edit##tab")) + edit_window;
        const std::string play = std::string(tr("Play##tab")) + play_window;
        impl.game_panel(Tab::edit, edit.c_str());
        impl.game_panel(Tab::play, play.c_str());
    }
    impl.wanted_tab.reset();
    if (std::exchange(impl.wanted_map, false)) ImGui::SetWindowFocus("###editor_map");
    if (!impl.wanted_window.empty() && ImGui::FindWindowByName(impl.wanted_window.c_str())) {
        ImGui::SetWindowFocus(impl.wanted_window.c_str());
        impl.wanted_window.clear();
    }
    impl.shortcuts();
}

void Host::end_frame(const core::Vfs* vfs) {
    auto& impl = *impl_;
    const look::Scope editor_look;
    impl.project_dialogs();
    impl.project.update();
    impl.follow_project();
    impl.tell_trains();
    impl.project_picture();
    impl.tell_changes();
    if (impl.build_after_save && impl.project.project() && !impl.project.building()) {
        impl.build_after_save = false;
        impl.project.build();
    }
    impl.links.update({.work = &impl.project,
                       .world = &impl.objects.world(),
                       .ground = &impl.terrain.tiles(),
                       .scatter = &impl.fill.field(),
                       .vfs = impl.bridge.vfs ? impl.bridge.vfs() : nullptr});
    impl.moves.update({.work = &impl.project,
                       .world = &impl.objects.world(),
                       .terrain = &impl.terrain,
                       .fill = &impl.fill,
                       .track = &impl.track,
                       .cars = &impl.cars.data(),
                       .links = &impl.links,
                       .vfs = impl.bridge.vfs ? impl.bridge.vfs() : nullptr});
    impl.moves.draw();
    if (impl.moves_seen != impl.moves.version()) {
        impl.moves_seen = impl.moves.version();
        impl.assets.sources.clear(); // listed again
        impl.assets.reveal_source = impl.moves.take_shown();
        impl.autosave->hurry(); // the project's files are newer than the copy now
    }
    impl.follow_work();
    // The cars' data first: what the windows show of a car is the project's.
    const auto held = impl.bridge.vfs ? impl.bridge.vfs() : nullptr;
    const auto* files = held ? held.get() : vfs;
    if (const auto* project = impl.project.project() ? &*impl.project.project() : nullptr; project && files && !impl.frame.loading)
        if (auto seen = std::pair(project->id, impl.project.builds()); seen != impl.builds_seen) {
            impl.builds_seen = std::move(seen);
            const auto route = core::VirtualPath::parse("ROUTES/" + project->id);
            if (route && !files->is_directory(*route) && impl.bridge.route_built) impl.bridge.route_built(impl.project.installation());
        }
    impl.cars.update({.vfs = held ? held.get() : vfs,
                      .held = held,
                      .bridge = &impl.bridge,
                      .project = impl.project.project() ? &*impl.project.project() : nullptr,
                      .installation = impl.project.installation(),
                      .undo = &impl.objects.world().undo(),
                      .loading = impl.frame.loading,
                      .open_project = [&impl] { impl.open_open = true; },
                      .tool = impl.tool,
                      .snap = &impl.snap,
                      .choose_tool = [&impl](const Tool chosen) { impl.choose_tool(chosen); }});
    // The Studio is the car's while one is open and the consist's was not asked for since.
    if (impl.consist.take_studio_asked()) impl.car_studio = false, impl.work = Impl::Work::consist;
    if (!impl.cars.view().item() && std::exchange(impl.car_studio, false) && !impl.consist.studio_open()) impl.wanted_tab = Tab::edit; // closed: the World in its place
    if (impl.work == Impl::Work::car && !impl.car_studio) impl.work = impl.consist.window_open() && impl.consist.model().open() ? Impl::Work::consist : Impl::Work::map;
    // The consist editor: the game's files, the objects' undo.
    impl.consist.update({.vfs = held ? held.get() : vfs,
                         .held = held,
                         .bridge = &impl.bridge,
                         .project = impl.project.project() ? &*impl.project.project() : nullptr,
                         .installation = impl.project.installation(),
                         .user_data = impl.options.settings_file.parent_path(),
                         .undo = &impl.objects.world().undo(),
                         .cars = &impl.cars.data(),
                         .open_car = [&impl](const StockItem& item) { impl.open_car(item); },
                         .studio_taken = impl.car_studio,
                         .loading = impl.frame.loading,
                         .session = impl.frame.session,
                         .stop = [&impl] { impl.commands.stop = true; }});
    // What is not saved, as it is after all of them.
    impl.autosave->update(impl.autosave_frame());
    impl.autosave->draw(!impl.ask_close && !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup));
    // After it: its consist may be the one to play with (a route opened
    // again for "Try it").
    impl.play.update(impl.play_frame(), impl.commands);
    if (impl.maximized) return;
    if (impl.graphs.full()) {
        if (impl.graphs.take_shown()) ImGui::SetNextWindowFocus();
        impl.graphs.draw_window();
        return;
    }
    impl.objects.draw_windows(!impl.claimed.tree, !impl.claimed.properties);
    if (impl.claimed.tree) impl.cars.view().draw_tree();
    if (impl.claimed.properties) {
        if (impl.claimed.tree && impl.cars.view().item()) impl.cars.draw_inspector(std::span(&*impl.cars.view().item(), 1), true);
        else impl.cars.draw_inspector(impl.consist.chosen_files());
    }
    if (impl.car_studio) impl.cars.view().draw_studio();
    // The Ground window beside the Inspector the first time it shows.
    if (!ImGui::FindWindowByName("###editor_terrain") && !ImGui::FindWindowSettingsByID(ImHashStr("###editor_terrain")))
        if (const auto* inspector = ImGui::FindWindowByName("###inspector_properties"); inspector && inspector->DockId && impl.tool == Tool::terrain)
            ImGui::DockBuilderDockWindow("###editor_terrain", inspector->DockId);
    impl.terrain.draw_window();
    // The Track window beside the Inspector the first time it shows.
    if (!ImGui::FindWindowByName("###editor_track") && !ImGui::FindWindowSettingsByID(ImHashStr("###editor_track")))
        if (const auto* inspector = ImGui::FindWindowByName("###inspector_properties"); inspector && inspector->DockId && impl.tool == Tool::track)
            ImGui::DockBuilderDockWindow("###editor_track", inspector->DockId);
    // The Problems window beside the Log the first time it shows.
    if (!ImGui::FindWindowByName("###editor_track_issues") && !ImGui::FindWindowSettingsByID(ImHashStr("###editor_track_issues")))
        if (const auto* log = ImGui::FindWindowByName("###console"); log && log->DockId)
            ImGui::DockBuilderDockWindow("###editor_track_issues", log->DockId);
    impl.track.draw_window();
    // The Track objects window beside the Inspector the first time it shows.
    if (!ImGui::FindWindowByName("###editor_track_objects") && !ImGui::FindWindowSettingsByID(ImHashStr("###editor_track_objects")))
        if (const auto* inspector = ImGui::FindWindowByName("###inspector_properties"); inspector && inspector->DockId && impl.tool == Tool::track_objects)
            ImGui::DockBuilderDockWindow("###editor_track_objects", inspector->DockId);
    impl.track_objects.draw_window();
    // The Signalling window beside the Log, or the Assets, the first time it shows.
    if (impl.signalling.window_open() && !ImGui::FindWindowByName(SignallingTools::window) && !ImGui::FindWindowSettingsByID(ImHashStr(SignallingTools::window)))
        for (const char* name : {"###console", assets_window})
            if (const auto* beside = ImGui::FindWindowByName(name); beside && beside->DockId) {
                ImGui::DockBuilderDockWindow(SignallingTools::window, beside->DockId);
                break;
            }
    impl.signalling.draw_window();
    // The Fill window beside the Inspector the first time it shows.
    if (!ImGui::FindWindowByName("###editor_fill") && !ImGui::FindWindowSettingsByID(ImHashStr("###editor_fill")))
        if (const auto* inspector = ImGui::FindWindowByName("###inspector_properties"); inspector && inspector->DockId && impl.tool == Tool::fill)
            ImGui::DockBuilderDockWindow("###editor_fill", inspector->DockId);
    impl.fill.draw_window();
    // The Block window beside the Inspector the first time it shows.
    if (!ImGui::FindWindowByName("###editor_block") && !ImGui::FindWindowSettingsByID(ImHashStr("###editor_block")))
        if (const auto* inspector = ImGui::FindWindowByName("###inspector_properties"); inspector && inspector->DockId && impl.tool == Tool::block)
            ImGui::DockBuilderDockWindow("###editor_block", inspector->DockId);
    impl.block_edit.draw_window();
    impl.overlays.draw_window();
    impl.place_consist();
    impl.follow_consist();
    impl.room_for_car();
    impl.consist.draw_window();
    impl.cars.end_frame();
    // The Materials window beside the Inspector the first time it shows.
    if (impl.materials.take_shown()) impl.wanted_window = "###editor_materials";
    if (impl.materials.window_open() && !ImGui::FindWindowByName("###editor_materials") && !ImGui::FindWindowSettingsByID(ImHashStr("###editor_materials")))
        if (const auto* inspector = ImGui::FindWindowByName("###inspector_properties"); inspector && inspector->DockId)
            ImGui::DockBuilderDockWindow("###editor_materials", inspector->DockId);
    impl.materials.draw_window();
    // The graphs' window beside Edit the first time it shows.
    if (impl.graphs.take_shown()) impl.wanted_window = GraphWindow::window;
    if (impl.graphs.window_open() && !ImGui::FindWindowByName(GraphWindow::window) && !ImGui::FindWindowSettingsByID(ImHashStr(GraphWindow::window)))
        if (const auto* edit = ImGui::FindWindowByName(edit_window); edit && edit->DockId) ImGui::DockBuilderDockWindow(GraphWindow::window, edit->DockId);
    impl.graphs.draw_window();
    // The viewer's Model window (lamps, materials) beside the Inspector, the
    // first time it shows.
    if (impl.objects.active() && !ImGui::FindWindowByName("###inspector_model") && !ImGui::FindWindowSettingsByID(ImHashStr("###inspector_model")))
        if (const auto* inspector = ImGui::FindWindowByName("###inspector_properties"); inspector && inspector->DockId)
            ImGui::DockBuilderDockWindow("###inspector_model", inspector->DockId);
    // Its tab, each time it comes (a project opened), would take the front of
    // the tab bar it is in: the tab that was there is put back.
    if (auto* model = ImGui::FindWindowByName("###inspector_model"); !model || !model->WasActive) {
        impl.model_tab_frames = 3;
        if (const auto* inspector = ImGui::FindWindowByName("###inspector_properties"); inspector && inspector->DockNode && inspector->DockNode->TabBar)
            impl.model_tab_before = inspector->DockNode->TabBar->SelectedTabId;
    } else if (impl.model_tab_frames > 0 && model->DockNode && model->DockNode->TabBar) {
        --impl.model_tab_frames;
        auto& bar = *model->DockNode->TabBar;
        if (const auto* before = ImGui::TabBarFindTabByID(&bar, impl.model_tab_before); before && before->Window && before->Window != model) {
            bar.NextSelectedTabId = before->ID;
            if (ImGui::GetCurrentContext()->NavWindow == model) ImGui::FocusWindow(before->Window);
        }
    }
    if (impl.assets_open) {
        ui::dockable_next_window();
        const std::string title = std::string(tr("Assets")) + assets_window;
        impl.assets.thumbnail = [&impl](const std::string& path) { return impl.picture_of(path); };
        impl.assets.open_consist = [self = &impl](const std::string& path) {
            self->consist.open_from_game(path);
            self->wanted_window = "###editor_consist";
        };
        impl.assets.open_material = [&impl](const std::string& source) { impl.materials.open_material(source); };
        impl.assets.open_graph = [&impl](const std::string& path, const bool game) {
            const auto error = game ? impl.graphs.open_game(path) : impl.graphs.open_source(path);
            if (!error.empty()) look::toast(look::Icon::warning, trf("The graph does not open: %s", error.c_str()), look::Tone::warn, 6.0f);
        };
        impl.assets.make_graph = [&impl](const GraphKind& kind, const std::string& folder, const std::string& name) { impl.graphs.ask_new(kind, folder, name); };
        impl.assets.open_import = [&impl](const std::string& source) { impl.from_disk.open_model(source); };
        impl.assets.open_car = [self = &impl](const std::string& path) {
            const auto item = stock_item_of(path);
            if (item) self->open_car(*item);
            return item.has_value();
        };
        impl.assets.links = impl.links.links();
        impl.assets.moved_outside = impl.moves.offers().size();
        impl.assets.links_wanted = false;
        draw_assets_window(title.c_str(), &impl.assets_open, impl.assets, vfs, &impl.project);
        if (impl.assets.links_wanted) impl.links.want();
    }
    impl.from_disk.draw();
    if (impl.mcp_open) impl.mcp_panel();
    if (impl.help_open) impl.help_panel();
}

void Host::drop_files(const std::vector<std::filesystem::path>& files) {
    impl_->from_disk.drop(files);
    impl_->assets_open = true;
}

void Host::poll() {
    std::deque<std::function<void()>> jobs;
    {
        const std::lock_guard lock(impl_->jobs_mutex);
        jobs.swap(impl_->jobs);
    }
    for (auto& job : jobs) job();
    impl_->answer_pictures();
}

Tab Host::tab() const noexcept {
    return impl_->tab;
}

void Host::show_tab(const Tab tab) {
    impl_->wanted_tab.reset();
    impl_->asked_tab = tab;
    impl_->asked_frames = 30;
    impl_->visible_[static_cast<int>(tab)] = false; // asked for once at least
    impl_->tab = tab;
}

Tool Host::tool() const noexcept {
    return impl_->tool;
}

void Host::set_tool(const Tool tool) noexcept {
    impl_->tool = tool;
}

const ShowFlags& Host::show() const noexcept {
    return impl_->show;
}

const Snapping& Host::snapping() const noexcept {
    return impl_->snap;
}

float Host::camera_speed() const noexcept {
    return impl_->camera_speed;
}

void Host::scale_camera_speed(const float wheel_steps) noexcept {
    impl_->camera_speed = std::clamp(impl_->camera_speed * std::pow(1.25f, wheel_steps), 0.05f, 50.0f);
    impl_->speed_changed = true; // told over the picture with the next frame
}

int Host::material_view() const noexcept {
    return impl_->tab == Tab::edit ? impl_->material_view : 0;
}

ImVec2 Host::game_pos() const noexcept {
    return impl_->game_pos;
}

ImVec2 Host::game_size() const noexcept {
    return impl_->game_size;
}

std::uint32_t Host::target_width() const noexcept {
    return impl_->target_width;
}

std::uint32_t Host::target_height() const noexcept {
    return impl_->target_height;
}

bool Host::game_hovered() const noexcept {
    return impl_->game_hovered;
}

bool Host::game_focused() const noexcept {
    return impl_->game_focused;
}

bool Host::over_game(const double x, const double y) const noexcept {
    return to_ndc(impl_->game_pos.x, impl_->game_pos.y, impl_->game_size.x, impl_->game_size.y, x, y).has_value();
}

bool Host::maximized() const noexcept {
    return impl_->maximized;
}

float Host::ui_scale() const noexcept {
    return impl_->scale_in_use();
}

Commands Host::take_commands() {
    // The consist editor's "Try it": Play with its consist.
    const auto trying = impl_->consist.take_try();
    if (trying && !impl_->frame.session) impl_->commands.play = true;
    if (impl_->commands.play && !impl_->frame.session) {
        auto frame = impl_->play_frame();
        if (trying) frame.trying = &*trying;
        impl_->play.prepare(frame, impl_->commands);
    }
    // Play: its train leaves the track (the session saves and puts back the
    // game's own trains only), and comes back after Stop.
    if (impl_->commands.play) impl_->consist.leave_for_play();
    return std::exchange(impl_->commands, {});
}

bool Host::objects_active() const noexcept {
    return impl_->objects.active();
}

ClaimedWindows Host::claim_windows() {
    auto& impl = *impl_;
    impl.claimed = {};
    if (impl.work == Impl::Work::car && impl.car_studio && impl.cars.view().item()) return impl.claimed = {.tree = true, .properties = true};
    impl.claimed.properties = impl.work == Impl::Work::consist && impl.consist.window_open() && !impl.consist.chosen_files().empty();
    return impl.claimed;
}

std::vector<PlacementChange> Host::take_world_changes() {
    return impl_->objects.world().take_changes();
}

std::vector<ObjectMark> Host::object_marks() const {
    return impl_->objects.marks();
}

bool Host::objects_have_mouse() const noexcept {
    return impl_->consist.has_mouse() || impl_->objects.has_mouse() || impl_->terrain.has_mouse() || impl_->track.has_mouse() || impl_->track_objects.has_mouse()
           || impl_->fill.has_mouse() || impl_->blocks.has_mouse() || impl_->block_edit.has_mouse() || impl_->track_aids.has_mouse() || impl_->signalling.has_mouse();
}

std::vector<TerrainUpdate> Host::take_terrain_updates() {
    auto updates = impl_->terrain.take_updates();
    // What the scatter brush planted there follows the ground.
    impl_->fill.ground_changed(updates);
    return updates;
}

std::vector<TerrainUpdate> Host::edited_terrain_updates() {
    return impl_->terrain.edited_updates();
}

BrushMark Host::brush_mark() const {
    const auto mark = impl_->terrain.mark();
    return mark.shown ? mark : impl_->fill.mark();
}

std::vector<std::shared_ptr<const OverlayPicture>> Host::overlay_pictures() const {
    return impl_->overlays.pictures();
}

std::shared_ptr<const MapLines> Host::map_lines() const {
    return impl_->overlays.lines();
}

bool Host::unsaved_objects() const {
    return impl_->unsaved_edits();
}

bool Host::may_close() {
    if (impl_->close_confirmed || !impl_->unsaved_work(true)) return true;
    impl_->ask_then = {};
    impl_->ask_ends = true;
    impl_->ask_close = true;
    return false;
}

std::optional<formats::RouteGeo> Host::route_geo() const {
    if (!impl_->project.project()) return std::nullopt;
    return impl_->terrain.route_geo();
}

UndoStack* Host::shared_undo() noexcept {
    return impl_->objects.active() ? &impl_->objects.world().undo() : nullptr;
}

void Host::set_bridge(Bridge bridge) {
    impl_->bridge = std::move(bridge);
    // What things are put on: a road or a platform over the ground too. (The tools that
    // work the ground itself have `bridge`.)
    auto& stand = impl_->standing = impl_->bridge;
    if (impl_->bridge.ground_under)
        stand.ground_under = [impl = impl_.get()](const float x, const float y) {
            auto hit = impl->bridge.ground_under(x, y);
            if (hit) impl->fill.roads().raise_to_surface(*hit, impl->frame.edit_camera);
            return hit;
        };
    if (impl_->bridge.ground_at)
        stand.ground_at = [impl = impl_.get()](const formats::RoutePosition& place) {
            auto hit = impl->bridge.ground_at(place);
            if (hit) impl->fill.roads().raise_to_surface(*hit);
            return hit;
        };
}

std::string Host::mcp_status() const {
    return impl_->status_mcp();
}

std::uint16_t Host::mcp_port() const {
    return impl_->server.running() ? impl_->server.port() : 0;
}

} // namespace openrts::editor
