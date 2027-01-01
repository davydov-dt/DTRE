// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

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
#include <utility>
#include <vector>

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <openrts/editor/undo.hpp>
#include <openrts/editor/unsaved.hpp>
#include <openrts/formats/route_world.hpp>
#include <openrts/project/project.hpp>
#include <openrts/project/references.hpp>
#include <openrts/scene/block.hpp>
#include <openrts/scene/prefab.hpp>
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
// metres as the route's, `route` true too), a tile's
// (Scenes/tiles/<x>_<z>.scene.json5) or a prefab's (Content's
// *.prefab.json5, in metres of its own: World::prefab_scene).
struct SceneKey {
    bool route = false;
    std::int32_t tile_x = 0;
    std::int32_t tile_z = 0;
    bool track = false;
    std::uint32_t prefab = 0; // which prefab the World knows (0: no prefab's)
    auto operator<=>(const SceneKey&) const = default;
    [[nodiscard]] static SceneKey tile(const std::int32_t x, const std::int32_t z) { return {false, x, z}; }
    [[nodiscard]] static SceneKey route_scene() { return {true, 0, 0, false}; }
    [[nodiscard]] static SceneKey track_scene() { return {true, 0, 0, true}; }
    [[nodiscard]] bool is_tile() const noexcept { return !route && prefab == 0; }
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

// What is wrong with a prefab, in the interface's language.
[[nodiscard]] std::string prefab_words(const scene::PrefabProblem& problem);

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
    // then the tiles' (by x, then z). The prefabs' are not among them.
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
    // Its name for the lists: its own, else its model's or prefab's file
    // name, a track's length, a group's count, else its id.
    [[nodiscard]] static std::string label(const scene::Object& object);
    // The name it was given. Tracks and groups made before 2026-12-26 were
    // named by their undo step ("Draw track", in that editor's language):
    // that is none.
    [[nodiscard]] static std::string own_name(const scene::Object& object);
    // A track as an item on it names it, with the path where it has several
    // (null: it is gone).
    [[nodiscard]] static std::string track_label(const scene::Object* track, std::uint32_t path);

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

    // Prefabs (docs/scene.md, "Prefabs"). A copy's parts are child objects of
    // it (scene::PrefabPart), made when its scene is read, never written into
    // it; one moved or edited is kept in its copy's overrides at commit().
    // A prefab's scene is edited as any other: at commit() every copy
    // follows.
    // The scene of a prefab's file in Content ("Prefabs/lamp.prefab.json5").
    [[nodiscard]] SceneKey prefab_scene(const std::string& path);
    // And back ("": not a prefab's).
    [[nodiscard]] std::string prefab_path(const SceneKey& key) const;
    // The copy an object is a part of, or itself when it is one.
    [[nodiscard]] std::optional<ObjectKey> prefab_copy(const ObjectKey& key);
    [[nodiscard]] bool prefab_part(const ObjectKey& key);
    // Why a prefab's copies are not whole ("" they are), to be shown: itself,
    // or a prefab inside it.
    [[nodiscard]] std::string prefab_problem(const std::string& path);
    // Why its own scene does not open ("" it does: what is wrong with a
    // prefab inside is put right there).
    [[nodiscard]] std::string prefab_unread(const std::string& path);
    // What a copy of it is made of, with the edits not saved yet.
    [[nodiscard]] std::shared_ptr<const scene::PrefabObjects> prefab_objects(const std::string& path);
    // A copy placed (in the prefab open, when one is).
    std::optional<ObjectKey> create_prefab_copy(const std::string& path, const RoutePose& at, const std::string& name, std::string& error,
                                                bool commit_now = true);
    // The objects made a prefab, its file written, and a copy of it put in
    // their place: everything stays where it was. One object: the prefab's
    // origin is its own; several: the middle of them, at the lowest's
    // height, turned as the last of them.
    std::optional<ObjectKey> make_prefab(std::span<const ObjectKey> keys, const std::string& path, std::string& error);
    // What a copy has otherwise than its prefab (the editor's own marks
    // aside), and the objects put under it by hand.
    [[nodiscard]] std::vector<scene::PrefabOverride> prefab_changes(const ObjectKey& copy);
    [[nodiscard]] std::vector<ObjectKey> prefab_additions(const ObjectKey& copy);
    // They go into the prefab: every copy has them.
    bool apply_to_prefab(const ObjectKey& copy, std::string& error);
    // They go: the copy as its prefab is (what was put under it stays);
    // some of them only.
    bool revert_to_prefab(std::span<const ObjectKey> copies);
    bool revert_to_prefab(const ObjectKey& copy, std::span<const scene::PrefabOverride> changes);
    // Copies taken apart: what each is made of becomes objects of their own
    // under it, it their group; the prefab stays as it is, and a copy inside
    // it a copy.
    bool take_apart(std::span<const ObjectKey> copies);
    // A prefab open: its own objects chosen and edited where one copy of it
    // stands (that copy shown as the prefab is, its overrides aside), so
    // their route_pose() is there; new objects go into it. Without a copy it
    // is shown at `at` till it is closed. One inside an open one may be
    // opened too: the last opened is the one edited.
    bool open_prefab(const std::string& path, const std::optional<ObjectKey>& copy, const std::optional<RoutePose>& at, std::string& error);
    void close_prefab();
    [[nodiscard]] std::optional<SceneKey> open_prefab() const;
    // Those open, the first opened first; where the last one is shown.
    [[nodiscard]] std::vector<SceneKey> open_prefabs() const;
    [[nodiscard]] std::optional<RoutePose> open_prefab_place();
    // The copy it shows on (a part, when it was opened inside another).
    [[nodiscard]] std::optional<ObjectKey> open_prefab_copy() const;
    // Of the copy a prefab is open at (it, or a part of it): not edited, for
    // it is shown as the prefab is, without what it has of its own.
    [[nodiscard]] bool prefab_open_at(const ObjectKey& key);
    // Where the Edit camera is: the copies of a changed prefab there follow
    // though their tiles' scenes were not read yet.
    void set_view(std::int32_t tile_x, std::int32_t tile_z);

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
    // An object on the track given a new place on it in the open step
    // together with its items (track/parts.hpp: carry_on_track): the end of
    // the step does not move them again after it.
    void carried(const ObjectKey& key);
    // The step ends: on the undo stack when anything changed (false: not).
    // One that puts a prefab inside itself, or past the limits of
    // scene/prefab.hpp, is undone instead: take_refusal().
    bool commit(const std::string& name);
    // Why the last step was undone at its end, told once ("": it was not).
    [[nodiscard]] std::string take_refusal() { return std::exchange(refusal_, {}); }
    // Put before each step's name ("MCP: " while a tool's call runs).
    void set_step_prefix(std::string prefix) { step_prefix_ = std::move(prefix); }
    // The step so far undone and dropped (Esc during a drag).
    void cancel();
    [[nodiscard]] bool stepping() const noexcept;
    // The open step's objects, each with its state before it ("": there was
    // none), in the order touched.
    [[nodiscard]] const std::vector<std::pair<ObjectKey, std::string>>& open_step() const noexcept;
    // Asked at the start of every commit() with the step still open: what
    // follows the step's objects is put into it too (the roads).
    void set_before_commit(std::function<void()> follow) { before_commit_ = std::move(follow); }
    // An object and all under it gone, in the open step.
    void drop(const ObjectKey& key);
    // The open step goes on over several clicks (a road being drawn): the
    // windows do not end it; `end` ends it before the scenes are saved.
    void hold_step(std::function<void()> end) { end_step_ = std::move(end); }
    [[nodiscard]] bool step_held() const noexcept { return stepping() && end_step_; }

    // Whole steps.
    // (`commit_now` false: the step left open, the copies dragged on in it.)
    std::vector<ObjectKey> duplicate(std::span<const ObjectKey> keys, bool commit_now = true);
    void destroy(std::span<const ObjectKey> keys);
    [[nodiscard]] std::string copy(std::span<const ObjectKey> keys);
    // Pasted into the tile of `at` (route metres from its tile), each root
    // moved by the same offset so the first stands at `at`; or where they
    // were copied, in the active choice's tile (`at` none).
    std::vector<ObjectKey> paste(std::string_view text, const std::optional<RoutePose>& at, std::string& error);
    // A parent made at their centre, they under it (in the first's scene;
    // others' left as they are).
    std::optional<ObjectKey> group(std::span<const ObjectKey> keys, const std::string& name = {}, bool commit_now = true);
    void rename(const ObjectKey& key, const std::string& name);
    void set_hidden(std::span<const ObjectKey> keys, bool hidden);
    void set_locked(std::span<const ObjectKey> keys, bool locked);
    bool set_parent(const ObjectKey& key, const std::optional<ObjectKey>& parent, std::size_t index = static_cast<std::size_t>(-1));
    // A new object with a Model (a static object of its tile); `commit_now`
    // false: the step left open (a model dragged in: moved till let go).
    std::optional<ObjectKey> create_model(const std::string& model_file, const RoutePose& at, const std::string& name, std::string& error,
                                          bool commit_now = true);
    // A figure (scene/block.hpp), its origin at `at`: one block an object,
    // several (stairs) under one that holds them, each at its place in it.
    struct FigurePart {
        glm::dvec3 place{0.0};
        scene::BlockShape shape;
    };
    std::optional<ObjectKey> create_figure(std::span<const FigurePart> parts, const RoutePose& at, const std::string& name, std::string& error,
                                           bool commit_now = true);
    // A new root of `scene` in the open step (its undo deletes it): the
    // caller adds its components, then changed() and commit().
    std::optional<ObjectKey> make_object(const SceneKey& scene, const std::string& name);
    // An empty object (a group, a light holder) under `parent` or a root of the tile at `at`.
    std::optional<ObjectKey> create_empty(const RoutePose& at, const std::string& name, const std::optional<ObjectKey>& parent = std::nullopt);

    // An object's place on the route, and set (in a step: touch() first);
    // a root that left its tile goes into the tile's scene at commit(), its
    // id kept (moved()). The track scene's: the tile its origin is in; a
    // prefab's: where it is open (none when it is not).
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
    void choose_all(const SceneKey& in);

    // Files of the project moved (docs/editor.md, "Moving assets"): the
    // names in the scenes read already given anew, a scene that was saved
    // staying so (its file was rewritten the same way). `names`: the new
    // name of each of a scene's references (nullopt: it stays); `file`: a
    // file of Content's new name.
    void rename_files(const std::function<std::vector<std::optional<std::string>>(const SceneKey& scene, const std::vector<project::Reference>& references)>& names,
                      const std::function<std::string(const std::string& file)>& file);
    // The game keeps what it shows (flush does nothing, the changes wait)
    // while the files moved are built: it would not find them yet.
    void hold(const bool held) noexcept { held_ = held; }

    // Once a frame: the changed tiles' placements to the game. While a step
    // is open (something dragged) only those of the objects it touched, the
    // tiles whole at its end: a tile of thousands does not slow the drag.
    void flush();
    [[nodiscard]] std::vector<PlacementChange> take_changes();
    // Placements another tool keeps in a tile besides its scene's objects
    // (the scatter brush's instances, assets/scatter.hpp: their UiDs from
    // assets::scatter_uid_base up): asked for when a tile is made for the
    // game, which reads it when the tile comes near again. The World does
    // not compare them: their tool tells the game of each change itself
    // (push_changes) and names the tile to be made again (touch_tile).
    using TileExtras = std::function<void(std::int32_t tile_x, std::int32_t tile_z, std::vector<formats::WorldObjectPlacement>& out)>;
    void set_tile_extras(TileExtras extras);
    void push_changes(std::vector<PlacementChange> changes);
    void touch_tile(std::int32_t tile_x, std::int32_t tile_z);
    // Grows with every change (the windows' caches).
    [[nodiscard]] std::uint64_t revision() const noexcept { return revision_; }
    // Grows with every change of the track scene (or of the library's
    // pieces): the track's checks and its build (the Problems, the Track
    // map) run again only then.
    [[nodiscard]] std::uint64_t track_revision() const noexcept { return track_revision_; }
    // The library's pieces changed (own pieces read again): the track
    // scene placed again, nothing to save.
    void track_pieces_changed();
    // The track scene changed since the route was opened (its train paths
    // apart: Play gives the game the chosen one itself): the game's
    // network (Play) is the one loaded with the route (stage 4, part 6).
    [[nodiscard]] bool track_changed() const noexcept { return track_changed_; }

    [[nodiscard]] std::vector<SceneKey> unsaved() const;
    // The changed scenes written (atomically); false with `error`. What a
    // step moved from one file to another (a copy's changes applied to its
    // prefab, an object gone to the next tile) is written in both or in
    // neither; the file of a prefab whose making was undone goes last, when
    // all the others were written.
    bool save(std::string& error);
    // The scene's file in the project.
    [[nodiscard]] std::filesystem::path file_of(const SceneKey& key) const;

    // What save() would write, for the autosave (editor/unsaved.hpp): the
    // changed scenes ("scene", by their files in the project) and models'
    // lamps ("lamps").
    void unsaved_parts(std::vector<UnsavedPart>& out) const;
    // One of them as its files, made when they are asked for; null: its text
    // is not whole yet, call again. An object's text is kept till the object
    // changes, so only what was edited is made anew. Not while stepping().
    [[nodiscard]] project::AutosaveStore::Make unsaved_files(const UnsavedPart& part, Until until);
    // Those save() has in both files or in neither.
    [[nodiscard]] std::vector<std::vector<project::AutosaveUnit>> unsaved_ties() const;
    // The scenes and the lamps of a copy put back as they were then, not
    // saved; the project's files stay as they are. Before anything is edited:
    // refused with changes not saved. False with `error`: as the files have it.
    bool restore(const project::AutosaveCopy& copy, std::string& error);

private:
    bool track_changed_ = false;
    bool held_ = false;
    std::uint64_t track_revision_ = 1;
    // The track scene read and placed once (its tiles then pending).
    void ensure_track();
    // A scene as save() writes it: its unit; none: save() leaves it.
    [[nodiscard]] std::optional<UnsavedPart> unsaved_scene(const SceneKey& key) const;
    [[nodiscard]] std::optional<SceneKey> scene_named(const std::string& file);
    struct Impl;
    std::unique_ptr<Impl> impl_;
    std::vector<ObjectKey> choice_;
    std::map<ObjectKey, ObjectKey> moved_;
    std::uint64_t revision_ = 0;
    std::string step_prefix_;
    std::string refusal_;
    std::function<void()> before_commit_;
    std::function<void()> end_step_; // hold_step's
    bool following_ = false;

    // Where a step's objects are among their parent's: the indices and the
    // ids in their order, by the scene and the parent (0: the roots).
    using Places = std::map<std::pair<SceneKey, scene::ObjectId>, std::vector<std::pair<std::size_t, scene::ObjectId>>>;
    void apply_states(const std::vector<std::pair<ObjectKey, std::string>>& states, const Places& places);
    // The open step's objects as they were before it, and as they are now.
    [[nodiscard]] Places places_before() const;
    [[nodiscard]] Places places_now(const std::vector<std::pair<ObjectKey, std::string>>& states);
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
    // An object with all under it made in another scene too, by the same ids
    // where they are free there: the objects made, it first.
    std::vector<scene::Object*> copy_tree(const ObjectKey& key, const SceneKey& target);
    void follow_track_edits();
    // The parts of a scene's copies as their prefabs and overrides say now
    // (true: some were not).
    bool make_parts(const SceneKey& key, std::span<scene::Object* const> copies);
    void make_parts(std::span<const ObjectKey> copies);
    // The step's parts edited by hand into their copies' overrides.
    void keep_parts();
    // The copies' prefabs named as their files are.
    void spell_prefabs();
    // Why the step may not be ("" it may): a prefab of it inside itself now,
    // or past the limits.
    [[nodiscard]] std::string prefab_refusal();
    // The step put objects of prefabs under other parents: the places the
    // copies in the scenes read have of their own for them made anew.
    void keep_places();
    // A step changed these scenes together: save() has them all or none.
    void tie(const std::set<std::set<SceneKey>>& scenes);
    // Prefabs changed: every copy of them in the scenes read (and near the
    // camera).
    void refresh_copies(const std::set<std::uint32_t>& prefabs);
    // The parts of every copy of these prefabs made again.
    void remake_copies(const std::function<bool(const std::string& prefab)>& of);
    // Files of Content moved: the prefabs among them under their new names.
    void follow_moved_prefabs(const std::function<std::string(const std::string& file)>& file);
    void read_copies_near();
    void read_blocks_near();
    // The prefabs' scenes changed since the last frame (true: some were).
    bool take_prefab_edits();
    // The open step's objects in this tile told to the game; false: the
    // tile is to be told whole.
    bool flush_touched(const SceneKey& tile);
    // The parts made (again) in a tile given their UiDs, where they have none.
    void link_parts(const SceneKey& key, std::span<scene::Object* const> made);
    // The open prefab's copy as the prefab is; one whose copy is gone closed.
    void show_open_prefab();
    // A copy of `prefab`, or of one it is in, among these objects and all
    // under them.
    [[nodiscard]] bool has_copy_of(std::span<const scene::Object* const> objects, const std::string& prefab);
    [[nodiscard]] std::unique_ptr<scene::Scene> plain_objects(std::span<const scene::Object* const> objects);
    [[nodiscard]] scene::Object* shown_part(const ObjectKey& in_prefab);
    [[nodiscard]] std::optional<ObjectKey> open_object(const ObjectKey& in_tile);
    std::uint32_t new_uid(const SceneKey& tile);
    void fix_links(const SceneKey& scene, std::span<scene::Object* const> objects);
};

} // namespace openrts::editor
