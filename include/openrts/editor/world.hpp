#pragma once

// The editor's live world (docs/editor.md, 3.1): the open project's scenes
// in memory over the route the game shows, its built route. Each tile's
// scene is read when first asked for; an edit goes into it at once, its
// tile's placements go to the game (RouteContent's live tiles, and the
// changes object by object for the streamer), Ctrl+S writes the changed
// scenes and the project builds them in the background.
//
// Every edit is a step of the undo: touch() each object before changing
// (or making) it, changed() after, commit() at the end of the gesture; a
// step keeps each object's state before and after (scene_file's
// object_to_json5), so undo and redo make, change or delete them alike.

#include <compare>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <openrts/editor/undo.hpp>
#include <openrts/formats/route_world.hpp>
#include <openrts/project/project.hpp>
#include <openrts/scene/scene.hpp>

namespace openrts::assets {
class RouteContent;
}
namespace openrts::track {
struct TrackPiece;
struct TrackPieceDefinition;
} // namespace openrts::track

namespace openrts::editor {

// A scene of the project: the route's (Scenes/route.scene.json5), the
// track's (Scenes/track.scene.json5, docs/editor.md stage 4: in the route's
// metres as the route's, `route` true too) or a tile's
// (Scenes/tiles/<x>_<z>.scene.json5).
struct SceneKey {
    bool route = false;
    std::int32_t tile_x = 0;
    std::int32_t tile_z = 0;
    bool track = false;
    auto operator<=>(const SceneKey&) const = default;
    [[nodiscard]] static SceneKey tile(const std::int32_t x, const std::int32_t z) { return {false, x, z}; }
    [[nodiscard]] static SceneKey route_scene() { return {true, 0, 0, false}; }
    [[nodiscard]] static SceneKey track_scene() { return {true, 0, 0, true}; }
};

struct ObjectKey {
    SceneKey scene;
    scene::ObjectId id = 0;
    auto operator<=>(const ObjectKey&) const = default;
    [[nodiscard]] bool valid() const noexcept { return id != 0; }
};

// A world object's placement as it changed, for the streamer: added or
// changed (`placement`), or removed (none); by its world file's tile and UiD.
struct PlacementChange {
    std::int32_t tile_x = 0;
    std::int32_t tile_z = 0;
    std::uint32_t uid = 0;
    std::optional<formats::WorldObjectPlacement> placement;
};

// An object as the game has it: its world file's tile and UiD (a tile
// scene's placement by its link; the track scene's own objects by a UiD
// the editor gives them in their tile's live placements).
struct GameRef {
    std::int32_t tile_x = 0;
    std::int32_t tile_z = 0;
    std::uint32_t uid = 0;
};

// Where an object is on the route: its tile and its pose in the tile's
// metres (with its parents').
struct RoutePose {
    std::int32_t tile_x = 0;
    std::int32_t tile_z = 0;
    glm::dvec3 position{0.0};
    glm::quat rotation = glm::identity<glm::quat>();
    glm::vec3 scale{1.0f};
};

enum class ChooseMode : std::uint8_t { replace, add, toggle };

// A model's lamps as the game has them (docs/editor.md 3.1): its file as the
// game found it (VFS) and its lamps (its .openrts's, else its .sd's).
struct LampSource {
    std::string shape;
    std::vector<formats::ShapeLight> lights;
};

class World {
public:
    World();
    ~World();
    World(const World&) = delete;
    World& operator=(const World&) = delete;

    // The project over the route the game shows (`content`): active when it
    // is the project's built route (its manifest's id the project's).
    bool attach(const project::Project& project, std::shared_ptr<assets::RouteContent> content, std::string& why);
    // The live tiles off: the game's tiles back as built (take_changes).
    void detach();
    [[nodiscard]] bool active() const noexcept;
    [[nodiscard]] const project::Project* project() const noexcept;
    [[nodiscard]] assets::RouteContent* content() const noexcept;

    // The route's scene, the track scene (when it has a file or is loaded),
    // then the tiles' (by x, then z).
    [[nodiscard]] std::vector<SceneKey> scenes() const;
    // Read when first asked for (null: none, or it did not load: load_error).
    [[nodiscard]] scene::Scene* scene(const SceneKey& key);
    [[nodiscard]] bool loaded(const SceneKey& key) const;
    [[nodiscard]] std::string load_error(const SceneKey& key) const;
    [[nodiscard]] scene::Object* find(const ObjectKey& key);
    // A world object of the streamer (its world file's tile and UiD).
    [[nodiscard]] std::optional<ObjectKey> by_uid(std::int32_t tile_x, std::int32_t tile_z, std::uint32_t uid);
    // And back: the game's object of an object (none: the game has none).
    [[nodiscard]] std::optional<GameRef> game_ref(const ObjectKey& key);
    [[nodiscard]] static ObjectKey key_of(const SceneKey& scene, const scene::Object& object) { return {scene, object.id()}; }
    // Its name for the lists: its own, else its model's file name, else its id.
    [[nodiscard]] static std::string label(const scene::Object& object);

    // Why it may not be moved, deleted or edited ("" it may): locked, or a
    // kind the track database refers to (till the track stages), or the
    // track scene's converted from the track database (till part 6).
    [[nodiscard]] std::string why_fixed(const ObjectKey& key);
    // A kind the track database refers to, itself or one under it (not
    // copied, not duplicated: its track links would not come along).
    [[nodiscard]] bool tied(const ObjectKey& key);
    [[nodiscard]] bool hidden(const ObjectKey& key);
    [[nodiscard]] bool locked(const ObjectKey& key);

    // The models' lamps (docs/editor.md 3.1): each placed MSTS model's lamps
    // are child objects of it (ModelLamp), made when its scene is read,
    // never written into it. Shared as a prefab's: one changed changes the
    // model's lamp at every placement; deleted, duplicated: the model loses
    // it, gains one. `source` asked once a model; `sink` given a model's lamps
    // when they change (the game shows them at once); save() writes them into
    // the model's .openrts in the project's Content.
    void set_lamps(std::function<std::optional<LampSource>(const std::string& model_file)> source,
                   std::function<void(const std::string& shape, const std::vector<formats::ShapeLight>& lights)> sink);
    // A lamp of its parent's model (made by the editor).
    [[nodiscard]] bool model_lamp(const ObjectKey& key);
    // The models whose lamps changed and are not saved (their files).
    [[nodiscard]] std::vector<std::string> unsaved_models() const;
    // A model's lamps asked of the game again (the Model window changed
    // them): its children as they say. Not while a step is open.
    void reread_lamps(const std::string& model_file);

    // The track's library pieces (the Track tool's, track::PieceSource): a
    // line of tracks' crossovers placed by them; the track placed again.
    void set_track_pieces(std::function<std::shared_ptr<const track::TrackPieceDefinition>(const track::TrackPiece&)> pieces);
    [[nodiscard]] std::function<std::shared_ptr<const track::TrackPieceDefinition>(const track::TrackPiece&)> track_pieces() const;
    // The objects on the track (docs/editor.md stage 5) at commit(): one
    // whose attachment was edited put where it says; one moved by hand
    // attached again where it stands (track/attach.hpp: reattach, within
    // this reach); those on a track object the step changed put where
    // their attachments say on it now (in the same step).
    static constexpr double reattach_reach = 10.0;

    // The undo's steps (World's and others').
    [[nodiscard]] UndoStack& undo() noexcept;
    // Before an object is changed, made or deleted: its state kept once a
    // step (a step opened by the first).
    void touch(const ObjectKey& key);
    // Its subtree too.
    void touch_tree(const ObjectKey& key);
    // After: the scene's placements go to the game at the next flush().
    void changed(const SceneKey& scene);
    // Another part of the step (the ground a brush changed): done already,
    // its undo and redo run with the objects' (cancel() runs its undo).
    void add_to_step(std::function<void()> undo, std::function<void()> redo, std::size_t bytes);
    // The step ends: on the undo stack when anything changed (false: not).
    bool commit(const std::string& name);
    // Put before each step's name ("MCP: " while a tool's call runs).
    void set_step_prefix(std::string prefix) { step_prefix_ = std::move(prefix); }
    // The step so far undone and dropped (Esc during a drag).
    void cancel();
    [[nodiscard]] bool stepping() const noexcept;

    // Whole steps.
    std::vector<ObjectKey> duplicate(std::span<const ObjectKey> keys);
    void destroy(std::span<const ObjectKey> keys);
    [[nodiscard]] std::string copy(std::span<const ObjectKey> keys);
    // Pasted into the tile of `at` (route metres from its tile), each root
    // moved by the same offset so the first stands at `at`; or where they
    // were copied, in the active choice's tile (`at` none).
    std::vector<ObjectKey> paste(std::string_view text, const std::optional<RoutePose>& at, std::string& error);
    // A parent made at their centre, they under it (in the first's scene;
    // others' left as they are).
    std::optional<ObjectKey> group(std::span<const ObjectKey> keys, const std::string& name);
    void rename(const ObjectKey& key, const std::string& name);
    void set_hidden(std::span<const ObjectKey> keys, bool hidden);
    void set_locked(std::span<const ObjectKey> keys, bool locked);
    bool set_parent(const ObjectKey& key, const std::optional<ObjectKey>& parent, std::size_t index = static_cast<std::size_t>(-1));
    // A new object with a Model (a static object of its tile); `commit_now`
    // false: the step left open (a model dragged in: moved till let go).
    std::optional<ObjectKey> create_model(const std::string& model_file, const RoutePose& at, const std::string& name, std::string& error,
                                          bool commit_now = true);
    // A new root of `scene` in the open step (its undo deletes it): the
    // caller adds its components, then changed() and commit().
    std::optional<ObjectKey> make_object(const SceneKey& scene, const std::string& name);
    // An empty object (a group, a light holder) under `parent` or a root of the tile at `at`.
    std::optional<ObjectKey> create_empty(const RoutePose& at, const std::string& name, const std::optional<ObjectKey>& parent = std::nullopt);

    // An object's place on the route, and set (in a step: touch() first);
    // a root that left its tile goes into the tile's scene at commit(), its
    // id kept (moved()). The track scene's: the tile its origin is in.
    [[nodiscard]] std::optional<RoutePose> route_pose(const ObjectKey& key);
    bool set_route_pose(const ObjectKey& key, const RoutePose& pose);
    // Objects that went to another scene in the last commit: old → new key.
    [[nodiscard]] const std::map<ObjectKey, ObjectKey>& moved() const noexcept { return moved_; }

    // The choice: the objects chosen, the active one (the last).
    [[nodiscard]] const std::vector<ObjectKey>& choice() const noexcept { return choice_; }
    [[nodiscard]] std::optional<ObjectKey> active_choice() const;
    void choose(std::span<const ObjectKey> keys, ChooseMode mode = ChooseMode::replace);
    void choose_none();
    [[nodiscard]] bool chosen(const ObjectKey& key) const;
    // Every object of the loaded tiles with the same model as the chosen ones.
    void choose_same_model();
    // Every object of the scenes the chosen ones are in.
    void choose_all();

    // Once a frame: the changed tiles' placements to the game.
    void flush();
    [[nodiscard]] std::vector<PlacementChange> take_changes();
    // Grows with every change (the windows' caches).
    [[nodiscard]] std::uint64_t revision() const noexcept { return revision_; }
    // Grows with every change of the track scene (or of the library's
    // pieces): the track's checks and its build (the Problems, the Track
    // map) run again only then.
    [[nodiscard]] std::uint64_t track_revision() const noexcept { return track_revision_; }
    // The library's pieces changed (own pieces read again): the track
    // scene placed again, nothing to save.
    void track_pieces_changed();
    // The track scene changed since the route was opened: the game's
    // network (Play) is the one loaded with the route (stage 4, part 6).
    [[nodiscard]] bool track_changed() const noexcept { return track_changed_; }

    [[nodiscard]] std::vector<SceneKey> unsaved() const;
    // The changed scenes written (atomically); false with `error`.
    bool save(std::string& error);
    // The scene's file in the project.
    [[nodiscard]] std::filesystem::path file_of(const SceneKey& key) const;

private:
    bool track_changed_ = false;
    std::uint64_t track_revision_ = 1;
    // The track scene read and placed once (its tiles then pending).
    void ensure_track();
    struct Impl;
    std::unique_ptr<Impl> impl_;
    std::vector<ObjectKey> choice_;
    std::map<ObjectKey, ObjectKey> moved_;
    std::uint64_t revision_ = 0;
    std::string step_prefix_;

    void apply_states(const std::vector<std::pair<ObjectKey, std::string>>& states);
    // An object's model's lamps as its children: made, refreshed (`keep`
    // left as they are), those no longer the model's deleted.
    void make_lamps(const SceneKey& scene, scene::Object& object, std::span<const scene::Object* const> keep = {});
    void refresh_model_lamps(const std::string& model, std::span<const scene::Object* const> keep = {});
    // The lamps changed in the open step into their models (and the game).
    void sync_lamps();
    void set_model_lights(const std::string& model, const std::vector<formats::ShapeLight>& lights);
    void remove_model_lamps(std::span<const ObjectKey> lamps);
    std::vector<ObjectKey> duplicate_model_lamps(std::span<const ObjectKey> lamps);
    void rehome_roots();
    void follow_track_edits();
    std::uint32_t new_uid(const SceneKey& tile);
    void fix_links(const SceneKey& scene, std::span<scene::Object* const> objects);
};

} // namespace openrts::editor
