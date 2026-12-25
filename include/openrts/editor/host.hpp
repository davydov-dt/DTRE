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
#include <openrts/formats/route_world.hpp>
#include <openrts/mcp/endpoint.hpp>

#include <imgui.h>

#include <glm/glm.hpp>

#include <cstdint>
#include <filesystem>
#include <functional>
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

namespace openrts::editor {

enum class Tab : std::uint8_t { edit, play };
enum class Tool : std::uint8_t { select, move, rotate, scale, terrain, track, track_objects };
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
    EditCamera edit_camera;
    // The route the game shows (null: none yet): the live world works on it
    // when it is the open project's built route.
    std::shared_ptr<assets::RouteContent> route_content;
};

// What the editor asks of the viewer, taken once a frame.
struct Commands {
    bool play = false;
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
    // The picture of a VFS file (a model or an image), made in the
    // background: asked for each frame it is shown.
    std::function<Thumbnail(const std::string& path)> thumbnail;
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
    // The script mods' status and debugger: one JSON5 request, its answer
    // (GameMods::command, docs/mods-api.md §1.14); `may_change` false:
    // status and breakpoints only.
    std::function<std::string(const std::string& request, bool may_change)> mods;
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

    // Files dropped on the window from Explorer: into the project (on the
    // Assets window: the folder by kind; see docs/editor.md, 2.3).
    void drop_files(const std::vector<std::filesystem::path>& files);

    [[nodiscard]] Commands take_commands();
    void set_bridge(Bridge bridge);

    // The live world (docs/editor.md 3.1): active while the game shows the
    // open project's built route; its changes for the game's streamer (once
    // a frame), the chosen objects' frames.
    [[nodiscard]] bool objects_active() const noexcept;
    [[nodiscard]] std::vector<PlacementChange> take_world_changes();
    [[nodiscard]] std::vector<ObjectMark> object_marks() const;
    // The editor's windows have the mouse over the picture this frame (its
    // gizmo, a box being drawn): the game takes no click.
    [[nodiscard]] bool objects_have_mouse() const noexcept;
    // Unsaved scenes and ground (the window's close asks first).
    [[nodiscard]] bool unsaved_objects() const;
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
    // The undo stack, while a project is open (the inspector's lamps' steps
    // go on it too); none without one.
    [[nodiscard]] UndoStack* shared_undo() noexcept;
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
