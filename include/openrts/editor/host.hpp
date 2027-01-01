// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The map editor's shell (docs/editor.md, stage 1): docked windows round
// the game, the game drawn into the Edit and Play panels, a menu, a
// toolbar (play, pause, stop), a status bar, the Assets window and the
// MCP server. The viewer runs it with --editor through this one class:
// it hands over the game's picture each frame and takes the editor's
// commands; the windows it has itself (the inspector's tree and
// properties, its console, its settings) it makes dockable
// (ui::dockable_next_window).

#include <openrts/editor/world.hpp>
#include <openrts/formats/car_place.hpp>
#include <openrts/formats/route_geo.hpp>
#include <openrts/formats/route_world.hpp>
#include <openrts/formats/train_path.hpp>
#include <openrts/mcp/endpoint.hpp>
#include <openrts/simulation/train.hpp>

#include <imgui.h>

#include <glm/glm.hpp>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace openrts::core {
class Vfs;
}
namespace openrts::assets {
class RouteContent;
struct TerrainTile;
}
namespace openrts::simulation {
class SignalSystem;
}
namespace openrts::anim {
struct Rig;
struct Matrix34;
}

namespace openrts::editor {

enum class Tab : std::uint8_t { edit, play };
enum class Tool : std::uint8_t { select, move, rotate, scale, terrain, track, track_objects, fill, block };
enum class Space : std::uint8_t { local, world };
enum class PivotMode : std::uint8_t { pivot, centre };
enum class SurfaceSnap : std::uint8_t { none, ground, ground_normal, track };

// The preview modes (stage 1.9): the experimental renderer's material
// views (renderer::SceneEffectSettings::material_view), `key` MCP's name.
struct PreviewMode {
    int material_view;
    const char* key;
    const char* name; // English, for tr()
};
[[nodiscard]] std::span<const PreviewMode> preview_modes();

// What the Edit panel's "Show" menu shows over the picture.
struct ShowFlags {
    bool grid = true;
    bool tile_borders = true;
    bool labels = false;   // the junctions' and signals' names (the scene's L)
    bool selection = true; // the chosen object's frame
    bool overlays = true;  // the map overlays (3.4)
};

struct Snapping {
    bool on = false;
    float move = 1.0f;    // m
    float rotate = 15.0f; // degrees
    float scale = 0.1f;
    Space space = Space::world;
    PivotMode pivot = PivotMode::pivot;
    SurfaceSnap surface = SurfaceSnap::none;
};

// The Edit camera as the last frame drew it (docs/editor.md 3.1: the
// gizmo, the pick, the ground under the cursor): the scene's space is
// metres from `origin` on the route, MSTS axes (x east, y up, z north).
struct EditCamera {
    bool valid = false;
    glm::mat4 view{1.0f};
    float fov = 1.0f;    // vertical, radians
    float aspect = 1.0f; // width / height
    glm::vec3 eye{0.0f};
    formats::RoutePosition origin;
};

// A world object the game draws (its world file's tile and UiD).
struct PickedObject {
    std::int32_t tile_x = 0;
    std::int32_t tile_z = 0;
    std::uint32_t uid = 0;
    auto operator<=>(const PickedObject&) const = default;
};
// What a rectangle of the Edit picture shows (the GPU's ids, docs/editor.md
// 3.1): its objects, the one at the centre first; whether the ground shows.
struct PickResult {
    bool done = false; // false: not drawn (the route not loaded, no GPU pick)
    std::vector<PickedObject> objects;
    bool ground = false;
};
using PickReply = std::function<void(const PickResult&)>;

// A point on the ground or the track (the surface snapping, a paste under
// the cursor): its place, the ground's normal (y up), the track's heading
// (radians from north towards east).
struct SurfaceHit {
    formats::RoutePosition place;
    glm::vec3 normal{0.0f, 1.0f, 0.0f};
    float heading = 0.0f;
    bool track = false;
};

// A chosen object's frame for the viewer to draw: a world object's (tile,
// UiD) by its model's box, else a small cross at its pose.
struct ObjectMark {
    std::int32_t tile_x = 0;
    std::int32_t tile_z = 0;
    std::uint32_t uid = 0; // 0: not a world object
    RoutePose pose;
    bool active = false;
    // A prefab's copy: one box round what stands in it, the marks after it
    // that are `within` (their tile and UiD only).
    bool whole = false;
    bool within = false;
    bool open = false; // the copy the open prefab is edited at
    bool framed = false; // the editor draws its frame itself (a block's edges)
};

// The ground the editor changed (docs/editor.md 3.3), for the game: a tile
// of its own (in memory, the editor's) whose cells (row0, column0) ..
// (row0 + rows, column0 + columns) changed their heights and/or their
// layers' weights and holes; all of it (`whole`: the stroke's end, an
// undo); or none there (`tile` null: no ground, a made tile undone or a
// tile removed; the route's files have none, or will have after a save
// and a build).
struct TerrainUpdate {
    std::int32_t tile_x = 0;
    std::int32_t tile_z = 0;
    std::shared_ptr<const assets::TerrainTile> tile;
    bool whole = false;
    bool heights = false;
    bool cells = false;
    std::uint32_t row0 = 0, column0 = 0, rows = 0, columns = 0;
};

// The Ground tool's brush under the cursor, for the game to draw over the
// ground (a decal by the depth): its circle `radius` metres round
// `centre`, full strength within `inner`; a ramp from `start` to `centre`,
// its top `width` wide, its sides falling off over the radius.
struct BrushMark {
    bool shown = false;
    bool active = false; // a stroke under way
    formats::RoutePosition centre;
    float radius = 0.0f;
    float inner = 0.0f;
    bool ramp = false;
    formats::RoutePosition start;
    float width = 0.0f;
    glm::vec4 colour{1.0f};
};

// A map overlay's picture of a terrain tile (docs/editor.md 3.4), for the
// game to draw over the ground: `size` x `size` texels (rows from the
// north), premultiplied RGBA8 in sRGB, its mip levels down to 1 x 1.
struct OverlayPicture {
    std::int32_t tile_x = 0;
    std::int32_t tile_z = 0;
    std::uint32_t size = 0;
    std::vector<std::vector<std::uint8_t>> levels;
};

// The marks' layers' lines round the camera (docs/editor.md 3.4), for the
// game to draw over the ground: runs of points, metres from tile (tile_x,
// tile_z)'s centre (x east, y up, z north). A point's colour with an alpha
// above 0 has a line from it to the next one; before and after a run stands
// one point more, its end again (the line ends there) or a place straight
// ahead (cut at a tile's edge, it goes on in another run), so that four
// points in a row are a line, the one before it and the one after.
struct MapLines {
    struct Point {
        float x = 0.0f, y = 0.0f, z = 0.0f;
        std::array<std::uint8_t, 4> colour{}; // straight sRGB, alpha the layer's opacity
    };
    std::int32_t tile_x = 0;
    std::int32_t tile_z = 0;
    float reach = 10000.0f; // metres from the camera: gone there
    std::vector<Point> points;
};

// What the viewer tells the editor each frame.
struct FrameState {
    ImTextureID game_texture = 0; // the game's picture (the last frame drawn)
    float texture_width = 0.0f;
    float texture_height = 0.0f;
    bool loading = false;
    bool paused = false;
    bool session = false;      // a play session runs (after Play)
    float fps = 0.0f;
    std::string route;         // its title
    std::string camera_place;  // where the view is, a line
    std::string selection;     // what the inspector has chosen ("" nothing)
    std::string session_note;  // what Play starts
    std::string preview_note;  // why the preview modes do nothing now ("" they work)
    bool rts_shading = false;  // RTS's own lighting draws: of a material only its colour shows
    EditCamera edit_camera;
    // The route the game shows (null: none yet): the live world works on it
    // when it is the open project's built route.
    std::shared_ptr<assets::RouteContent> route_content;
    bool track = true;         // the route as loaded has track for trains
};

// Where Play puts the train.
struct PlayStart {
    enum class Kind : std::uint8_t {
        as_is, // the trains as they stand; none: on `path`, else the route's first one, or by its start
        path,  // on `path`, its rear at the path's start
        place, // on the rails nearest `place`, its front there, running the way `heading` looks
    } kind = Kind::as_is;
    formats::TrainPath path;
    formats::RoutePosition place;
    double heading = 0.0; // radians from north towards east
    // The .con of its train, the trains there are giving way to it until Stop
    // (the consist editor's "Try it"); "": the trains there are, else the
    // consist chosen last.
    std::filesystem::path consist;
};

// What the editor asks of the viewer, taken once a frame.
struct Commands {
    bool play = false;
    bool play_here = false; // with play: by the Edit camera, not the chosen train path or as the trains stand
    PlayStart play_start;   // with play, as taken
    bool pause = false; // pause or go on
    bool stop = false;
    bool focus = false;          // F: the view to the chosen object
    bool deselect = false;       // Esc in Edit: nothing chosen
    bool quit = false;
    bool toggle_labels = false;  // the Show menu's names
    // The editor started again on this route with this project (UTF-8): the
    // open project's built route, when the game shows another.
    std::string restart_route;
    std::string restart_project;
    // The interface's scale changed (View > Interface scale): the editor's
    // fonts and style made again at it (ui/look.hpp, install). 0: as it is.
    float ui_scale = 0.0f;
    std::string restart_play; // and Play from there (Options::play)
};

// The windows the viewer's own inspector shares its places with, taken by
// the editor for a car (docs/car-editor.md): the Hierarchy, the Inspector.
struct ClaimedWindows {
    bool tree = false;
    bool properties = false;
};

// The viewer's side of MCP's tools (called on the main thread).
// A file's picture for the Assets window (Bridge::thumbnail).
struct Thumbnail {
    enum class State : std::uint8_t { waiting, ready, failed } state = State::waiting;
    ImTextureID texture{};
    std::string error; // failed: why
    // ready: the same picture as a PNG (size x size), for MCP.
    std::shared_ptr<const std::string> png;
    std::uint32_t size = 0;
    bool fresh = true; // false: its file may have changed since, a new one is being made
};

// A car's picture from its side for the consist editor's catalogue
// (Bridge::consist_car_picture): made in the background, kept in the
// user's data folder.
struct CarPicture {
    enum class State : std::uint8_t { waiting, ready, failed } state = State::waiting;
    ImTextureID texture{};
    std::uint32_t width = 0, height = 0; // ready: the picture's size, px
};

// The consist editor's pictures of its train (docs/consist-editor.md, "The
// 3D view"): the cars' own models on a track in a studio's light, drawn by
// the viewer (viewer/src/consist_studio.hpp). Asked for each frame a
// picture is shown.
struct ConsistScene;
// The car editor's picture of its car (docs/car-editor.md): the scene's
// one car, in the same studio. In the car's own space, seen from car_eye.
struct CarViewAsk {
    // section: the body seen through, what is in it and the running gear whole.
    enum class Shown : std::uint8_t { outside, cab, section } shown = Shown::outside;
    glm::vec3 target{0.0f, 2.0f, 0.0f}; // yaw, pitch and distance: the ask's (distance 0: the eye at it)
    float body = 0.30f;                 // section: how much of the body is seen
    std::size_t index = 0;              // which of the scene's cars it is; the others are coupled to it
    std::span<const std::int32_t> gear; // section: the body's nodes left whole
    // Outlined, through whatever stands before it: nodes of the body's
    // model, or of the cab's (`in_cab`), of the load's (`in_load`), of the
    // one on a point (`in_point`: its part's key, "attach:<name>"); a box
    // where there are none (low > high: no box). `key`: another one when
    // any of this is another.
    bool in_cab = false, in_load = false;
    std::string in_point;
    std::span<const std::int32_t> outlined;
    glm::vec3 low{1.0f}, high{-1.0f};
    std::uint64_t key = 0;
    // A thing of the car while it is dragged: drawn there, whatever the
    // car's data say ("load": the car's own second model, "attach:<name>"
    // the one on a point; "" nothing).
    std::string moved;
    formats::CarPlace moved_at;
};
struct ConsistViewAsk {
    // side: the train from its side, flat (ConsistStrip: `start` metres at
    // the left edge, `scale` pixels a metre). studio: round a point of it.
    // car: the car editor's, as `car` says.
    enum class Kind : std::uint8_t { side, studio, car } kind = Kind::side;
    const CarViewAsk* car = nullptr;
    const ConsistScene* scene = nullptr; // the train, as of this call
    int width = 0, height = 0;           // the picture, px
    float start = 0.0f, scale = 8.0f;
    // side: the rails' foot this many px above the picture's bottom edge
    // (0: the usual part of its height, consist_side_ground).
    float ground = 0.0f;
    // studio: the eye turns round the point `target` metres behind the
    // head's front end, `target_height` above the rails, `distance` away.
    float yaw = 0.7f, pitch = 0.22f, distance = 30.0f;
    float target = 0.0f, target_height = 2.0f;
    // The cars marked on the ground (the chosen ones).
    std::span<const std::size_t> chosen;
    // The pointer in the picture, px from its top left (negative: not over
    // it): the answer names the car under it.
    float pointer_x = -1.0f, pointer_y = -1.0f;
    // The editor's own colours (its theme's), display RGB: the window's
    // background the studio's backdrop is made from, the mark's.
    float background[3] = {0.09f, 0.10f, 0.12f};
    float accent[3] = {0.26f, 0.59f, 0.98f};
};
struct ConsistViewShown {
    ImTextureID texture{}; // null: no picture here
    int loading = 0;       // models still on the way
    int car_under = -1;    // the car under the pointer
    // The card's memory the pictures and their models hold, bytes; the
    // last frame's time on the processor, ms; that of the last frame a
    // picture was drawn anew in, and how many such frames there were.
    std::uint64_t memory = 0;
    float draw_ms = 0.0f, redraw_ms = 0.0f;
    std::uint64_t redraws = 0;
};

// The graph window's preview (docs/graph-editor.md): a figure of the
// game's people, or any model with bones, by what the bridge calls it.
struct BonesModel {
    std::string id;            // for bones_rig and bones_view
    std::string name;
    std::string graph;         // the graph that plays it: a file's name without the folder and the extension
    std::uint32_t colours = 1; // the sets of colours it has
};
// Its picture as its bones stand now, on a floor: the model's own space, m.
struct BonesViewAsk {
    std::string model;          // BonesModel::id, or a model's path in the game's files
    std::filesystem::path file; // or a model on the disk; then `model` is not looked at
    std::uint64_t version = 0;  // the file's: another one, it is read again
    std::uint32_t colours = 0;
    std::span<const anim::Matrix34> bones, before; // as its rig's; a frame ago
    std::uint64_t stamp = 0;                       // another one for another pose
    int width = 0, height = 0;                     // px
    glm::vec3 eye{0.0f}, target{0.0f};
    float fov = 0.6f;         // radians, from its top to its bottom
    float floor_shift = 0.0f; // how far the floor went back under it, m
    float background[3] = {0.09f, 0.10f, 0.12f};
};
struct BonesViewShown {
    ImTextureID texture{}; // null: no picture yet, or none here
    bool loading = false;
    std::string error;     // why there will be none
    float draw_ms = 0.0f;  // the last one's, on the processor
};

// Several models as they stand together, for one picture (a prefab's:
// Bridge::scene_thumbnail): their files as the route's scenes name them,
// MSTS axes, metres.
struct ThumbnailScene {
    struct Model {
        std::string file;
        std::shared_ptr<const formats::StructureShape> figure; // instead of a file: a figure's
        glm::mat4 place{1.0f};
    };
    struct Lamp {
        glm::vec3 position{0.0f};
        glm::vec3 colour{1.0f};
    };
    std::string route; // its folder's name
    std::vector<Model> models;
    std::vector<Lamp> lamps;
};

// Signals lit by the editor in place of the game's own (a station tried out:
// «Check» of the signalling window): the lamps drawn on the masts of these.
struct SignalsShown {
    std::shared_ptr<const simulation::SignalSystem> system;
    std::shared_ptr<const void> track; // what the system refers to, kept with it
    std::map<PickedObject, std::uint32_t> objects; // the game's object -> the system's
};

struct Bridge {
    std::function<std::string()> state; // the game's state, a JSON object
    std::function<std::string(int lines, int level, const std::string& filter)> log_tail;
    // The graphics device: its features (offered, enabled, seen to work)
    // and limits, a JSON object (renderer::capabilities_json).
    std::function<std::string()> capabilities;
    // The next frame's picture of the game, a PNG; `whole`: of the whole
    // window, the editor's windows in it.
    std::function<void(mcp::Reply, bool whole)> snapshot;
    std::function<std::string(const mcp::json5::Value& place)> set_camera; // "" done, else why not
    // A click of the Select tool in the Edit picture at x, y (0..1 from its
    // top left), or (`none`) nothing chosen; "" done, else why not.
    std::function<std::string(double x, double y, bool none)> select;
    // The live world (3.1). What a rectangle of the Edit picture shows (0..1
    // from its top left), answered a frame or two later on the main thread.
    std::function<void(float x0, float y0, float x1, float y1, PickReply reply)> pick;
    // The ground under a point of the Edit picture (0..1), or nothing.
    std::function<std::optional<SurfaceHit>(float x, float y)> ground_under;
    // The ground under a route point (its height and normal), or nothing.
    std::function<std::optional<SurfaceHit>(const formats::RoutePosition& place)> ground_at;
    // The track nearest a route point within `metres`, or nothing.
    std::function<std::optional<SurfaceHit>(const formats::RoutePosition& place, double metres)> track_near;
    // A world object's model box in its own axes (min, max), if it is drawn.
    std::function<std::optional<std::pair<glm::vec3, glm::vec3>>(const PickedObject& object)> model_box;
    // The lamps of these signals drawn in the Edit picture till others, or
    // none (null), are given.
    std::function<void(std::shared_ptr<const SignalsShown>)> show_signals;
    // The picture of a VFS file (a model or an image), made in the
    // background: asked for each frame it is shown.
    std::function<Thumbnail(const std::string& path)> thumbnail;
    // The same of several models together, by a name of its own (what is in
    // it changed: another name): `scene` is asked when it is not made yet;
    // none given: only what is made already.
    std::function<Thumbnail(const std::string& name, const std::function<ThumbnailScene()>& scene)> scene_thumbnail;
    // A picture the editor made (RGBA8, straight alpha, rows from the top)
    // put on the card for ImGui, kept by `key` while asked for each frame
    // (the geodata map's tiles, docs/editor.md stage 7): `rgba` empty only
    // asks whether it is there (0: not yet); with its pixels it is put there.
    std::function<ImTextureID(const std::string& key, std::uint32_t width, std::uint32_t height, const std::vector<std::uint8_t>& rgba)> picture;
    // The game's files (MCP's assets_find in: game); null before a route.
    std::function<std::shared_ptr<const core::Vfs>()> vfs;
    // A model's lamps as the game has them, and the lamps the editor gave a
    // model (World::set_lamps, docs/editor.md 3.1).
    std::function<std::optional<LampSource>(const std::string& model_file)> model_lamps;
    std::function<void(const std::string& shape, const std::vector<formats::ShapeLight>& lights)> set_model_lamps;
    // A model whose material was changed in the Model window and not saved
    // (its file; "" none), and those changes saved as the window's own
    // buttons do ("" done, else why not).
    std::function<std::string()> unsaved_model;
    std::function<std::string()> save_model;
    // The same changes one by one, for the autosave, and one put back, not
    // saved (false: that shape has newer ones, or the game cannot read it).
    std::function<std::vector<ModelEdit>()> model_edits;
    std::function<bool(const ModelEdit&)> put_model_back;
    // The consist editor's "Show on the track" (docs/consist-editor.md): the
    // .con at `file` put down as a standing, sleeping train on the track
    // nearest the Edit camera, the camera moved to its side; put down again
    // in the same place when it is shown already. An empty path: taken off.
    // "" done, else why not.
    std::function<std::string(const std::filesystem::path& file)> show_consist;
    // Taken off for a play session, its place kept: show_consist puts it
    // there again. Where it stands (Kind::place; none: not on the track).
    std::function<void()> hide_consist;
    std::function<std::optional<PlayStart>()> consist_place;
    // That train's cars in the Edit picture: the one under a point (0..1 from
    // its top left), its place in the train and how far along it from its
    // front end (0..1), the ground and the objects before it hiding it
    // unless `through`; and those outlined, the active one the last.
    std::function<std::optional<std::pair<std::size_t, float>>(float x, float y, bool through)> consist_car_at;
    std::function<void(const std::vector<std::size_t>& cars)> mark_consist;
    // The consist editor's pictures of its train (ConsistViewAsk), and all
    // of them let go with their models (its window closed).
    std::function<ConsistViewShown(const ConsistViewAsk& ask)> consist_view;
    // Lets the pictures and the models loaded for them go (the window
    // closed); the card's memory they still hold, bytes.
    std::function<std::uint64_t()> consist_views_close;
    // The same for the car editor's picture (its models are its own).
    std::function<void()> car_view_close;
    // A car's picture for its card in the catalogue, asked for again each
    // frame the card is shown (TRAINS/TRAINSET/<folder>/<name>.eng or .wag).
    std::function<CarPicture(const std::string& folder, const std::string& name, bool engine)> consist_car_picture;
    // The system's "Open" dialog for several files (File > Import...),
    // showing those that match `pattern` ("*.fbx;*.obj") as `description`;
    // none when it is cancelled.
    std::function<std::vector<std::filesystem::path>(const std::string& description, const std::string& pattern)> open_files;
    // The open project's data of cars (docs/car-editor.md): their
    // companions' bytes by their paths in the game's files ("" none), read
    // in place of those there by every car made or drawn from now on, the
    // trains there put back with them at Play. All of them each time.
    // `route`: the project's built route ("ROUTES/<id>"), whose models the
    // cars' points name ("" no project).
    std::function<void(const std::map<std::string, std::string>& companions, const std::string& route)> car_companions;
    // A route built since the game's files were read (a project's first
    // build) joins them: what stands on its cars is looked for there.
    std::function<void(const std::filesystem::path& installation)> route_built;
    // The lamp chosen in the car editor, told every frame a car is open
    // (`lamp`: its number in the car's data, -1 none): it burns on the
    // consist shown on the track, whatever its conditions say, so that its
    // place is seen there by day too.
    std::function<void(const std::string& folder, const std::string& name, bool engine, std::int32_t lamp)> car_lamp;
    // How the game's trains brake now (the player's settings), asked every
    // frame: what a car's data are checked and drawn with.
    std::function<simulation::TrainSettings()> train_settings;
    // The script mods' status and debugger: one JSON5 request, its answer
    // (GameMods::command, docs/mods-api.md §1.14); `may_change` false:
    // status and breakpoints only.
    std::function<std::string(const std::string& request, bool may_change)> mods;
    // The people the game's files have, and the bones and the clips of one
    // (both on any thread; null with why not); a model's picture, asked for
    // in each frame it is shown; the picture and its model let go.
    std::function<std::vector<BonesModel>(const core::Vfs& vfs)> bones_models;
    std::function<std::shared_ptr<const anim::Rig>(const core::Vfs& vfs, const std::string& id, std::string& error)> bones_rig;
    std::function<BonesViewShown(const BonesViewAsk& ask)> bones_view;
    std::function<void()> bones_view_close;
    // The system's folder picker, starting in `start`, titled `title`
    // (UTF-8); blocks until it closes. Nothing when cancelled; not set
    // where the system has none.
    std::function<std::optional<std::filesystem::path>(const std::filesystem::path& start, const std::string& title)> pick_folder;
};

struct Options {
    std::filesystem::path layout_file;   // the windows' places (ImGui's ini)
    std::filesystem::path settings_file; // the editor's settings (JSON5)
    std::string version;                 // openRTS's
    // The MCP server on for this run at this port (0: as the settings
    // say), with this token (empty: the settings'); not saved.
    std::uint16_t mcp_port = 0;
    std::string mcp_token;
    // The installation built routes go to (ROUTES_OPENRTS), and the
    // project opened at start (--project).
    std::filesystem::path installation;
    std::filesystem::path project;
    // The system's scale of the editor's window (1: 96 dpi): the
    // interface's scale until the user chooses one.
    float system_scale = 1.0f;
    // Play once the route is loaded (--editor-play): "path <id>" (a train
    // path of the track scene), "place ..." (play_start.hpp) or "as_is".
    std::string play;
    // The consist editor's window in front from the start (--editor-consist).
    bool consist = false;
    // How long a change not saved waits for its copy at most
    // (docs/editor.md, "Autosave"); no setting: the tests' only.
    double autosave_seconds = 120.0;
};

class Host {
public:
    explicit Host(Options options);
    ~Host();
    Host(const Host&) = delete;
    Host& operator=(const Host&) = delete;

    // After ImGui::NewFrame: the menu, the toolbar and the status bar, the
    // dock space, the Edit and Play panels with the game's picture; the
    // game's place set for its interface (ui::set_game_view).
    void begin_frame(const FrameState& state);
    // Before ImGui::Render: the editor's own windows (Assets, MCP, help).
    void end_frame(const core::Vfs* vfs);
    // What MCP's thread left for the main thread, run.
    void poll();

    [[nodiscard]] Tab tab() const noexcept;
    void show_tab(Tab tab);
    [[nodiscard]] Tool tool() const noexcept;
    void set_tool(Tool tool) noexcept;
    [[nodiscard]] const ShowFlags& show() const noexcept;
    [[nodiscard]] const Snapping& snapping() const noexcept;
    // The Edit camera's speed factor (the wheel in Edit), 0.05 .. 50.
    [[nodiscard]] float camera_speed() const noexcept;
    void scale_camera_speed(float wheel_steps) noexcept;
    // The preview mode's material view (0: the picture), Edit only.
    [[nodiscard]] int material_view() const noexcept;

    // The game's picture this frame, window pixels.
    [[nodiscard]] ImVec2 game_pos() const noexcept;
    [[nodiscard]] ImVec2 game_size() const noexcept;
    // The size the game's target should have: the panel's once it stayed
    // two frames, or the mouse was let go (meanwhile the last picture is
    // stretched).
    [[nodiscard]] std::uint32_t target_width() const noexcept;
    [[nodiscard]] std::uint32_t target_height() const noexcept;
    // The mouse over the picture, no window over it (last frame).
    [[nodiscard]] bool game_hovered() const noexcept;
    // The picture's panel has the keyboard (last frame), no text typed.
    [[nodiscard]] bool game_focused() const noexcept;
    // A window point inside the picture (input between frames).
    [[nodiscard]] bool over_game(double x, double y) const noexcept;
    // Shift+Space: the game over the whole window.
    [[nodiscard]] bool maximized() const noexcept;
    // The interface's scale in use (1 .. 2): the user's choice, else the
    // system's. The viewer installs the editor's look at it (ui/look.hpp).
    [[nodiscard]] float ui_scale() const noexcept;

    // Files dropped on the window from Explorer: into the project (over the
    // Assets window: into the folder open in it; a model over the Edit
    // picture: onto the map too; docs/editor.md, 2.3).
    void drop_files(const std::vector<std::filesystem::path>& files);

    [[nodiscard]] Commands take_commands();
    void set_bridge(Bridge bridge);

    // The live world (docs/editor.md 3.1): active while the game shows the
    // open project's built route; its changes for the game's streamer (once
    // a frame), the chosen objects' frames.
    [[nodiscard]] bool objects_active() const noexcept;
    [[nodiscard]] std::vector<PlacementChange> take_world_changes();
    [[nodiscard]] std::vector<ObjectMark> object_marks() const;
    // Which of the shared windows show a car from now on (once a frame, the
    // viewer's inspector told the same: one window is one's).
    [[nodiscard]] ClaimedWindows claim_windows();
    // The editor's windows have the mouse over the picture this frame (its
    // gizmo, a box being drawn): the game takes no click.
    [[nodiscard]] bool objects_have_mouse() const noexcept;
    // Unsaved scenes and ground.
    [[nodiscard]] bool unsaved_objects() const;
    // The window told to close (its cross, File > Quit): true, it may;
    // false: something is not saved (the scenes, the ground, the consist, a
    // model's material), the editor asks, and its "Close without saving"
    // quits.
    [[nodiscard]] bool may_close();
    // The terrain tools (docs/editor.md 3.3): the tiles' changes for the
    // game (once a frame), the tiles edited and not saved, each whole (a
    // removed one's: none; given again after the game read the route's
    // files again), the brush's mark.
    [[nodiscard]] std::vector<TerrainUpdate> take_terrain_updates();
    [[nodiscard]] std::vector<TerrainUpdate> edited_terrain_updates();
    [[nodiscard]] BrushMark brush_mark() const;
    // The map overlays' pictures of the terrain tiles round the Edit camera
    // (3.4; none while Show > Map overlays is off).
    [[nodiscard]] std::vector<std::shared_ptr<const OverlayPicture>> overlay_pictures() const;
    // The lines of its layers of marks round the Edit camera (nullptr: none).
    [[nodiscard]] std::shared_ptr<const MapLines> map_lines() const;
    // The undo stack, while a project is open (the inspector's lamps' steps
    // go on it too); none without one.
    [[nodiscard]] UndoStack* shared_undo() noexcept;
    // Where the open project is on the globe, as it is edited (nullopt: no
    // project is open).
    [[nodiscard]] std::optional<formats::RouteGeo> route_geo() const;
    // "MCP: off" / "MCP: waiting for a client (port N)" / ..., translated.
    [[nodiscard]] std::string mcp_status() const;
    [[nodiscard]] std::uint16_t mcp_port() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// A window point in the picture's normalised device coordinates (x to
// the right, y up, -1 .. 1), or nothing outside it.
struct Ndc {
    float x = 0.0f;
    float y = 0.0f;
};
[[nodiscard]] std::optional<Ndc> to_ndc(float left, float top, float width, float height, double x, double y);

// The steady size of the game's target: the wanted one once it stayed
// `frames_needed` frames (or at once when `settled`: the mouse let go).
class SteadySize {
public:
    // Returns the size to use this frame.
    std::pair<std::uint32_t, std::uint32_t> update(std::uint32_t width, std::uint32_t height, bool settled, int frames_needed = 2);

private:
    std::uint32_t used_width_ = 0, used_height_ = 0;
    std::uint32_t seen_width_ = 0, seen_height_ = 0;
    int same_frames_ = 0;
};

} // namespace openrts::editor
