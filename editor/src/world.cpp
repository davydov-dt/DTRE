// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/editor/world.hpp>

#include <openrts/assets/route_content.hpp>
#include <openrts/assets/scatter.hpp>
#include <openrts/assets/world_scene.hpp>
#include <openrts/core/hash.hpp>
#include <openrts/core/json5.hpp>
#include <openrts/core/virtual_path.hpp>
#include <openrts/formats/shape_override.hpp>
#include <openrts/project/build.hpp>
#include <openrts/project/files.hpp>
#include <openrts/scene/block.hpp>
#include <openrts/scene/components.hpp>
#include <openrts/scene/scene_file.hpp>
#include <openrts/track/attach.hpp>
#include <openrts/track/chainage.hpp>
#include <openrts/track/build.hpp>
#include <openrts/track/bundle.hpp>
#include <openrts/track/components.hpp>
#include <openrts/track/drawing.hpp>
#include <openrts/track/formula.hpp>
#include <openrts/track/items.hpp>
#include <openrts/track/network.hpp>
#include <openrts/track/parts.hpp>
#include <openrts/track/placements.hpp>
#include <openrts/track/road.hpp>
#include <openrts/track/train_paths.hpp>
#include <openrts/ui/text.hpp>

#include <glm/common.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <fstream>
#include <iterator>
#include <limits>
#include <numeric>
#include <stdexcept>
#include <system_error>
#include <unordered_map>

namespace openrts::editor {

namespace fs = std::filesystem;
namespace json5 = core::json5;
using ui::tr;
using ui::trf;

namespace {

constexpr double tile_size = formats::route_tile_size;
constexpr double tile_half = tile_size * 0.5;

std::string utf8(const fs::path& path) {
    const auto text = path.u8string();
    return {text.begin(), text.end()};
}

// An object's state as the undo keeps it ("" none).
std::string state_of(const scene::Object* object) {
    return object ? json5::write(scene::object_to_json5(*object)) : std::string();
}

bool hidden_in_editor(const scene::Object& object) {
    for (const scene::Object* up = &object; up; up = up->parent())
        if (const auto* state = up->get<scene::EditorState>(); state && state->hidden) return true;
    return false;
}

// The tile a point of a tile's metres is in, counted from that tile.
std::int32_t tiles_off(const double metres) {
    return static_cast<std::int32_t>(std::floor((metres + tile_half) / tile_size));
}

// A pose in the space of an object at `base` put into the route's, and back
// (as scene::world_pose and set_world_pose have a parent's).
scene::Pose pose_out(const scene::Pose& base, const scene::Pose& pose) {
    return {base.position + glm::dquat(base.rotation) * (glm::dvec3(base.scale) * pose.position), base.rotation * pose.rotation,
            base.scale * pose.scale};
}

scene::Pose pose_in(const scene::Pose& base, const scene::Pose& pose) {
    const glm::dvec3 scale(base.scale);
    return {(glm::inverse(glm::dquat(base.rotation)) * (pose.position - base.position)) / glm::max(glm::abs(scale), glm::dvec3(1e-9)) * glm::sign(scale),
            glm::normalize(glm::inverse(base.rotation) * pose.rotation),
            pose.scale / glm::max(glm::abs(base.scale), glm::vec3(1e-6f)) * glm::sign(base.scale)};
}

// An object on the track before a step: its place and its attachment.
struct AttachedBefore {
    glm::dvec3 position{0.0};
    glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
    std::string attachment; // the component's fields as JSON5
    track::TrackSpot spot;  // its place on the track (its items follow from it)
};

std::string attachment_text(const track::TrackAttachment& a) {
    return json5::write(reflect::to_json5(a));
}

} // namespace

std::string prefab_words(const scene::PrefabProblem& problem) {
    const auto name = scene::prefab_shown(problem.prefab);
    switch (problem.kind) {
    case scene::PrefabProblem::Kind::missing: return trf("the prefab %s is not in the project's Content", name.c_str());
    case scene::PrefabProblem::Kind::broken: return trf("the prefab %s does not read: %s", name.c_str(), problem.detail.c_str());
    case scene::PrefabProblem::Kind::loop: return trf("the prefab %s is inside itself: %s", name.c_str(), problem.detail.c_str());
    case scene::PrefabProblem::Kind::deep: return trf("the prefab %s has more than %d prefabs one inside another", name.c_str(), scene::prefab_depth_limit);
    case scene::PrefabProblem::Kind::large: return trf("the prefab %s has more than %zu objects", name.c_str(), scene::prefab_parts_limit);
    }
    return {};
}

namespace {

// What a step may not make of a prefab.
bool past_limits(const scene::PrefabProblem& problem) {
    using Kind = scene::PrefabProblem::Kind;
    return problem.kind == Kind::loop || problem.kind == Kind::deep || problem.kind == Kind::large;
}

} // namespace

struct World::Impl {
    struct Loaded {
        std::unique_ptr<scene::Scene> scene;
        std::string error;
        bool dirty = false;
        // UiD → object, for the streamer's instances (made when asked).
        std::map<std::uint32_t, scene::ObjectId> uids;
        bool uids_valid = false;
        std::uint64_t version = 0; // another with every change (unsaved_parts)
        bool missing = false; // a prefab's: it has no file
        bool undone = false;  // and it was made here (make_prefab's undo)
    };

    std::optional<project::Project> project;
    std::shared_ptr<assets::RouteContent> content;
    std::map<SceneKey, Loaded> scenes;
    std::set<SceneKey> listed;
    UndoStack undo;
    // The open step: each object's state before it (in the order touched).
    std::vector<std::pair<ObjectKey, std::string>> before;
    // Others' parts of the step (the ground's: add_to_step).
    struct Extra {
        std::function<void()> undo, redo;
        std::size_t bytes = 0;
    };
    std::vector<Extra> extras;
    std::set<ObjectKey> touched;
    // The parent of each object touched in the open step (0: a root), and
    // all that parent's in their order, before the step changed them.
    std::map<ObjectKey, scene::ObjectId> parent_before;
    std::map<std::pair<SceneKey, scene::ObjectId>, std::vector<scene::ObjectId>> siblings_before;
    // The objects on the track touched in the open step, as they were.
    std::map<ObjectKey, AttachedBefore> attached_before;
    std::set<SceneKey> pending; // changed since the last flush
    // The tiles the open step changed, what the game was told of each while
    // it lasts (UiDs): whole at its end.
    std::map<SceneKey, std::set<std::uint32_t>> partly;
    // What the game has of the tiles the editor changed: their placements
    // by UiD (the live tiles').
    std::map<std::pair<std::int32_t, std::int32_t>, std::map<std::uint32_t, formats::WorldObjectPlacement>> emitted;
    std::vector<PlacementChange> changes;
    World::TileExtras tile_extras; // another tool's placements in a tile (set_tile_extras)
    std::map<SceneKey, std::uint32_t> next_uid;

    // The track scene's objects as the game shows them (docs/editor.md
    // stage 4, part 6: track/placements.hpp, as the built route places
    // them): their placements in each tile's live placements, their UiDs
    // there; the world objects they stand for (the tiles' copies of the
    // converted TrackObj and Dyntrack: the TDB's, and every converted
    // object's link) left out of the tiles.
    using Tile = std::pair<std::int32_t, std::int32_t>;
    std::map<Tile, std::vector<formats::WorldObjectPlacement>> track_placements;
    std::map<Tile, std::map<std::uint32_t, scene::ObjectId>> track_uids;
    std::map<scene::ObjectId, GameRef> track_refs;
    std::set<std::tuple<std::int32_t, std::int32_t, std::uint32_t>> stood_for, replaced;
    bool track_placed = false; // the first placing: against the built route's
    bool track_tried = false;
    // The objects a change is of when the step's own list does not say (an
    // undo's, a redo's): train paths alone, or others too.
    std::optional<bool> paths_alone;
    // An object of the track scene that is no track: a train path, a road,
    // or one just made with nothing on it yet.
    [[nodiscard]] static bool no_track(const scene::Object& object) {
        return track::is_train_path_object(object) || track::is_road_object(object)
            || std::all_of(object.components().begin(), object.components().end(), [](const auto& c) { return c->type_name() == "Transform"; });
    }
    // Whether the step changed nothing in the track scene but these
    // (the game is given a path itself: its track stays as it was loaded).
    [[nodiscard]] bool only_train_paths() const {
        if (paths_alone) return *paths_alone;
        bool any = false;
        for (const auto& [key, state] : before) {
            if (!key.scene.track) continue;
            any = true;
            const auto it = scenes.find(key.scene);
            const auto* object = it != scenes.end() && it->second.scene ? it->second.scene->find(key.id) : nullptr;
            if (object ? !no_track(*object) : state.find("TrackTrainPath") == std::string::npos && state.find("TrackRoad") == std::string::npos) return false;
        }
        return any;
    }
    track::TrackPlacer placer;
    track::PieceSource pieces;

    // The track scene into the tiles' placements; the tiles whose
    // placements changed (the first time: those the built route has
    // otherwise).
    std::set<Tile> place_track(const scene::Scene& s) {
        auto placed = placer.place(s, pieces);
        std::map<Tile, std::vector<formats::WorldObjectPlacement>> now;
        std::map<Tile, std::map<std::uint32_t, scene::ObjectId>> uids;
        std::map<scene::ObjectId, GameRef> refs;
        for (auto& [tile, list] : placed.tiles)
            for (auto& p : list) {
                uids[tile].emplace(p.part.uid, p.part.object);
                refs.try_emplace(p.part.object, GameRef{tile.first, tile.second, p.part.uid});
                const auto* object = s.find(p.part.object);
                if (object && hidden_in_editor(*object)) continue;
                now[tile].push_back(std::move(p.placement));
            }
        const auto same = [](const std::vector<formats::WorldObjectPlacement>& a, const std::vector<formats::WorldObjectPlacement>& b) {
            if (a.size() != b.size()) return false;
            for (std::size_t i = 0; i < a.size(); ++i)
                if (a[i].uid != b[i].uid || !assets::same_placement(a[i], b[i])) return false;
            return true;
        };
        std::set<Tile> changed;
        if (!track_placed && content) {
            // What the built route shows of it.
            std::set<Tile> tiles;
            for (const auto& [tile, _] : now) tiles.insert(tile);
            for (const auto& [tile, _] : content->world_tiles()) tiles.insert(tile);
            for (const auto& tile : tiles) {
                const auto it = now.find(tile);
                if (!same(it == now.end() ? std::vector<formats::WorldObjectPlacement>{} : it->second, content->track_placements(tile.first, tile.second)))
                    changed.insert(tile);
            }
        } else {
            for (const auto& [tile, list] : now) {
                const auto it = track_placements.find(tile);
                if (it == track_placements.end() || !same(it->second, list)) changed.insert(tile);
            }
            for (const auto& [tile, list] : track_placements)
                if (!now.contains(tile)) changed.insert(tile);
        }
        // The tiles whose copies are now shown or not.
        for (const auto& key : placed.parts.replaced)
            if (!replaced.contains(key) && !stood_for.contains(key)) changed.emplace(std::get<0>(key), std::get<1>(key));
        for (const auto& key : replaced)
            if (!placed.parts.replaced.contains(key) && !stood_for.contains(key)) changed.emplace(std::get<0>(key), std::get<1>(key));
        track_placed = true;
        track_placements = std::move(now);
        track_uids = std::move(uids);
        track_refs = std::move(refs);
        replaced = std::move(placed.parts.replaced);
        return changed;
    }
    // A tile's world object the track scene stands for.
    [[nodiscard]] bool stands_for(const std::int32_t tile_x, const std::int32_t tile_z, const formats::WorldObjectPlacement& p) const {
        const std::tuple key{tile_x, tile_z, p.uid};
        // A signal, a speed post or a level crossing the track scene holds
        // (docs/editor.md stage 5).
        if (p.kind == formats::WorldObjectKind::signal || p.kind == formats::WorldObjectKind::speed_post
            || p.kind == formats::WorldObjectKind::level_crossing)
            return replaced.contains(key);
        if (p.kind != formats::WorldObjectKind::track && p.kind != formats::WorldObjectKind::dynamic_track) return false;
        return stood_for.contains(key) || replaced.contains(key);
    }

    // The models' lamps (docs/editor.md 3.1), by the model's file folded.
    struct ModelLamps {
        std::optional<LampSource> source;        // none: the game has none for it
        std::vector<formats::ShapeLight> lights; // as edited
        std::vector<formats::ShapeLight> saved;  // as the files have them
    };
    std::map<std::string, ModelLamps> lamps;
    std::map<std::string, std::set<ObjectKey>> lamp_parents; // the objects showing a model's lamps
    std::function<std::optional<LampSource>(const std::string&)> lamp_source;
    std::function<void(const std::string&, const std::vector<formats::ShapeLight>&)> lamp_sink;
    // The open step's: each model's lamps before it, the lamps touched.
    std::map<std::string, std::vector<formats::ShapeLight>> lamps_before;
    std::set<ObjectKey> lamps_touched;
    // The scenes not changed before a lamp of theirs was: a lamp is its
    // model's, not written into them, so they stay saved if nothing else
    // of theirs changes in the step.
    std::set<SceneKey> lamp_clean;
    void keep_clean() {
        for (const auto& key : lamp_clean) {
            const bool other = std::any_of(before.begin(), before.end(), [&](const auto& b) { return b.first.scene == key; });
            if (const auto it = scenes.find(key); it != scenes.end() && !other) it->second.dirty = false;
        }
        lamp_clean.clear();
    }
    // The prefabs met (SceneKey::prefab: a place here, from 1), and what
    // their copies are made of.
    std::vector<std::string> prefab_paths;
    std::map<std::string, std::uint32_t> prefab_numbers; // by scene::prefab_key
    // Its file as the disk spells it, as far as it is there: a scene, or one
    // who types a name, may have other letters.
    [[nodiscard]] std::string spelled(const std::string& name) const {
        const auto path = scene::prefab_path(name);
        if (!project || !scene::prefab_file(path)) return path;
        std::error_code no_folder, no_file;
        const auto content = project->content();
        const auto folder = fs::canonical(content, no_folder), file = fs::weakly_canonical(content / fs::path(std::u8string(path.begin(), path.end())), no_file);
        if (no_folder || no_file) return path;
        const auto text = file.lexically_relative(folder).generic_u8string();
        std::string own(text.begin(), text.end());
        return scene::prefab_key(own) == scene::prefab_key(path) ? own : path;
    }
    std::optional<scene::PrefabLibrary> prefabs;
    // While it reads a prefab's scene: the parts of the copies there wait
    // (parts_later) till all it needs is read, so prefabs one inside another
    // are not read one inside another (prefab_objects).
    bool reading_prefab = false, making_later = false;
    struct Raised { // a flag of these, down again whatever happens
        bool& flag;
        ~Raised() { flag = false; }
    };
    std::vector<SceneKey> parts_later;
    // The open step's parts of copies: into their overrides at its end.
    std::set<ObjectKey> parts_touched;
    // The prefabs whose objects the open step touched: what was wrong with
    // each before it (past_limits).
    std::map<std::uint32_t, std::vector<scene::PrefabProblem>> step_prefabs;
    // The scenes steps changed together since they were saved (tie).
    std::set<std::set<SceneKey>> ties;
    // Those open, the last one edited: its scene, and the copy it is shown
    // at in a tile's scene (`own`: the editor's, there only for it).
    struct OpenPrefab {
        SceneKey scene;
        ObjectKey anchor;
        bool own = false;
    };
    std::vector<OpenPrefab> open;
    std::set<std::uint32_t> prefabs_edited; // since the project was opened
    std::set<SceneKey> looked_for_copies;   // tiles near the camera, not read: no copies in them
    std::optional<std::pair<std::int32_t, std::int32_t>> view; // the camera's tile
    std::uint64_t saves = 0;

    // The scenes' texts for the copy being made (autosave), object by object.
    struct CopyText {
        using Text = std::shared_ptr<const std::string>;
        std::unordered_map<scene::ObjectId, Text> objects; // those not changed since theirs was made
        // The walk through the hierarchy, of this version of the scene.
        std::optional<std::uint64_t> version;
        std::size_t root = 0;               // the next one
        std::vector<scene::ObjectId> under; // the walked ones' children, the next one last
        std::vector<Text> order;            // as the file has them
    };
    std::map<SceneKey, CopyText> copy_texts;
    std::uint64_t versions = 0;
    bool restating = false; // apply_states() says itself what it changes
    void stale(const ObjectKey& key) {
        if (const auto it = copy_texts.find(key.scene); it != copy_texts.end()) it->second.objects.erase(key.id);
    }
    // Scenes read from a copy in place of their files (restore()).
    std::map<SceneKey, std::string> restored;

    [[nodiscard]] const OpenPrefab* opened(const SceneKey& key) const {
        const auto it = std::find_if(open.begin(), open.end(), [&](const OpenPrefab& o) { return o.scene == key; });
        return it == open.end() ? nullptr : &*it;
    }

    scene::Scene scratch;
    scene::Object* scratch_object = nullptr;

    [[nodiscard]] scene::Object& scratch_lamp() {
        if (!scratch_object) scratch_object = &scratch.create("lamp");
        return *scratch_object;
    }
    // A model's lamps (asked of the game once); null: none known.
    ModelLamps* lamps_of(const std::string& model_file) {
        const auto key = core::fold_case(model_file);
        auto it = lamps.find(key);
        if (it == lamps.end()) {
            ModelLamps entry;
            if (lamp_source && key.ends_with(".s")) entry.source = lamp_source(model_file);
            if (entry.source) entry.lights = entry.saved = entry.source->lights;
            it = lamps.emplace(key, std::move(entry)).first;
        }
        return it->second.source ? &it->second : nullptr;
    }
    // A model of the project's own route: its lamps go to its .openrts.
    [[nodiscard]] bool editable(const ModelLamps& entry) const {
        return project && entry.source && core::fold_case(entry.source->shape).starts_with(core::fold_case("ROUTES/" + project->id + "/"));
    }

    [[nodiscard]] const scene::Registry& registry() const { return assets::world_registry(); }

    // A tile's placements as the game shows them in the editor: the hidden
    // ones left out.
    [[nodiscard]] formats::WorldTile live_tile(const scene::Scene& s, const SceneKey& key) const {
        formats::WorldTile tile;
        tile.tile_x = key.tile_x;
        tile.tile_z = key.tile_z;
        for (const auto* object : s.ordered()) {
            if (hidden_in_editor(*object)) continue;
            if (auto p = assets::placement_of(*object, key.tile_x, key.tile_z); p && !stands_for(key.tile_x, key.tile_z, *p))
                tile.objects.push_back(std::move(*p));
        }
        // The track scene's objects in it (the built route's while the
        // track scene could not be read).
        if (!track_placed && content) {
            const auto built = content->track_placements(key.tile_x, key.tile_z);
            tile.objects.insert(tile.objects.end(), built.begin(), built.end());
        } else if (const auto it = track_placements.find({key.tile_x, key.tile_z}); it != track_placements.end()) {
            tile.objects.insert(tile.objects.end(), it->second.begin(), it->second.end());
        }
        return tile;
    }
};

World::World() : impl_(std::make_unique<Impl>()) {
    // A prefab's scene is the World's: its copies are made of it as edited.
    impl_->prefabs.emplace(impl_->registry(), [this](const std::string& path) {
        const auto key = prefab_scene(path);
        const auto* s = [&] {
            impl_->reading_prefab = true;
            const Impl::Raised raised{impl_->reading_prefab};
            return scene(key);
        }();
        const auto& loaded = impl_->scenes[key];
        return scene::PrefabLibrary::Source{.scene = loaded.missing ? nullptr : s, .missing = loaded.missing, .error = loaded.error};
    });
}

World::~World() {
    detach();
}

bool World::attach(const project::Project& project, std::shared_ptr<assets::RouteContent> content, std::string& why) {
    detach();
    if (!content) {
        why = tr("no route is shown");
        return false;
    }
    const auto& manifest = content->manifest();
    if (!manifest) {
        why = tr("the game shows a route not built from a project (RTS routes are not edited; File > Convert an RTS route)");
        return false;
    }
    if (manifest->id != project.id) {
        why = trf("the game shows the route %s, the project builds %s: start the editor on %s", manifest->id.c_str(), project.id.c_str(),
                  project.id.c_str());
        return false;
    }
    auto& impl = *impl_;
    impl.project = project;
    impl.content = std::move(content);
    impl.content->set_live(true);
    impl.listed.clear();
    impl.listed.insert(SceneKey{.route = true});
    std::error_code ec;
    if (fs::exists(project.scenes() / "track.scene.json5", ec)) {
        impl.listed.insert(SceneKey::track_scene());
        // A converted route's TDB: the world objects its track scene stands for.
        fs::path tdb;
        for (const auto& entry : fs::directory_iterator(project.content(), ec)) {
            auto extension = utf8(entry.path().extension());
            for (auto& c : extension) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            if (!entry.is_regular_file(ec) || extension != ".tdb") continue;
            // The route's own name first (project/build.hpp's rule).
            auto stem = utf8(entry.path().stem()), from = utf8(fs::path(project.converted_from).filename());
            for (auto* text : {&stem, &from})
                for (auto& c : *text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            if (tdb.empty() || stem == from) tdb = entry.path();
        }
        if (!tdb.empty()) {
            std::ifstream input(tdb, std::ios::binary);
            const std::string bytes((std::istreambuf_iterator<char>(input)), {});
            if (const auto parsed = formats::parse_track_database(bytes); parsed.ok()) impl.stood_for = track::track_database_objects(parsed);
        }
    }
    for (const auto& entry : fs::directory_iterator(project.scenes() / "tiles", ec)) {
        if (!entry.is_regular_file(ec)) continue;
        if (const auto tile = assets::parse_tile_scene_name(utf8(entry.path().filename()))) impl.listed.insert(SceneKey::tile(tile->first, tile->second));
    }
    ++revision_;
    return true;
}

void World::detach() {
    auto& impl = *impl_;
    if (!impl.content) return;
    // The game's tiles back as built.
    const auto emitted = std::move(impl.emitted);
    impl.emitted.clear();
    impl.content->clear_live();
    for (const auto& [tile, placements] : emitted) {
        const auto built = impl.content->world_tile(tile.first, tile.second);
        std::map<std::uint32_t, const formats::WorldObjectPlacement*> now;
        if (built)
            for (const auto& p : built->objects) now[p.uid] = &p;
        for (const auto& [uid, p] : placements)
            if (!now.contains(uid)) impl.changes.push_back({tile.first, tile.second, uid, std::nullopt});
        for (const auto& [uid, p] : now) {
            if (uid >= assets::scatter_uid_base) continue; // their tool's (set_tile_extras)
            const auto had = placements.find(uid);
            if (had == placements.end() || !assets::same_placement(had->second, *p)) impl.changes.push_back({tile.first, tile.second, uid, *p});
        }
    }
    impl.content.reset();
    impl.project.reset();
    impl.scenes.clear();
    impl.listed.clear();
    impl.before.clear();
    impl.touched.clear();
    impl.parent_before.clear();
    impl.siblings_before.clear();
    impl.pending.clear();
    impl.partly.clear();
    impl.next_uid.clear();
    impl.track_placements.clear();
    impl.track_uids.clear();
    impl.track_refs.clear();
    impl.placer.clear();
    impl.replaced.clear();
    impl.stood_for.clear();
    impl.track_placed = false;
    impl.track_tried = false;
    track_changed_ = false;
    ++track_revision_;
    impl.lamps.clear();
    impl.lamp_parents.clear();
    impl.lamps_before.clear();
    impl.lamps_touched.clear();
    impl.lamp_clean.clear();
    impl.extras.clear();
    impl.undo.clear();
    impl.prefabs->clear();
    impl.prefab_paths.clear();
    impl.prefab_numbers.clear();
    impl.parts_later.clear();
    impl.parts_touched.clear();
    impl.step_prefabs.clear();
    impl.ties.clear();
    impl.open.clear();
    impl.prefabs_edited.clear();
    impl.looked_for_copies.clear();
    impl.view.reset();
    impl.copy_texts.clear();
    choice_.clear();
    moved_.clear();
    ++revision_;
}

bool World::active() const noexcept { return impl_->content != nullptr; }
const project::Project* World::project() const noexcept { return impl_->project ? &*impl_->project : nullptr; }
assets::RouteContent* World::content() const noexcept { return impl_->content.get(); }
UndoStack& World::undo() noexcept { return impl_->undo; }

std::vector<SceneKey> World::scenes() const {
    std::vector<SceneKey> out(impl_->listed.begin(), impl_->listed.end());
    for (const auto& [key, _] : impl_->scenes)
        if (!impl_->listed.contains(key) && !key.prefab) out.push_back(key);
    std::sort(out.begin(), out.end(), [](const SceneKey& a, const SceneKey& b) {
        const auto rank = [](const SceneKey& k) { return k.route ? (k.track ? 1 : 0) : 2; };
        if (rank(a) != rank(b)) return rank(a) < rank(b);
        return std::pair{a.tile_x, a.tile_z} < std::pair{b.tile_x, b.tile_z};
    });
    return out;
}

fs::path World::file_of(const SceneKey& key) const {
    if (!impl_->project) return {};
    if (key.prefab) {
        const auto path = prefab_path(key);
        return scene::prefab_file(path) ? impl_->project->content() / fs::path(std::u8string(path.begin(), path.end())) : fs::path();
    }
    if (key.track) return impl_->project->scenes() / "track.scene.json5";
    if (key.route) return impl_->project->scenes() / "route.scene.json5";
    return impl_->project->scenes() / "tiles" / fs::path(std::u8string(
                                                     reinterpret_cast<const char8_t*>(assets::tile_scene_name(key.tile_x, key.tile_z).c_str())));
}

scene::Scene* World::scene(const SceneKey& key) {
    auto& impl = *impl_;
    if (!impl.project) return nullptr;
    if (const auto it = impl.scenes.find(key); it != impl.scenes.end()) return it->second.scene.get();
    auto& loaded = impl.scenes[key];
    const auto file = file_of(key);
    const auto restored = impl.restored.find(key);
    const auto read = restored != impl.restored.end() ? project::FileText{.text = restored->second, .there = true} : project::read_file_text(file);
    if (read.unreadable()) {
        // Never an empty scene in its place: that would be saved over it.
        loaded.error = trf("%s is there but cannot be read: does another program hold it? Nothing is written over it. Open the project again.",
                           utf8(file.filename()).c_str());
        std::fprintf(stderr, "%s\n", loaded.error.c_str());
        return nullptr;
    }
    if (!read.text) {
        // No file: an empty scene (a tile the editor is the first to fill).
        loaded.scene = std::make_unique<scene::Scene>();
        loaded.missing = key.prefab != 0;
        return loaded.scene.get();
    }
    auto result = scene::load_scene(*read.text, impl.registry());
    if (!result.ok()) {
        loaded.error = utf8(file.filename()) + ": " + result.error;
        return nullptr;
    }
    loaded.scene = std::move(result.scene);
    // The track scene's objects: placed as the game shows them.
    if (key.track) {
        const auto all = loaded.scene->ordered();
        if (std::any_of(all.begin(), all.end(), [](const scene::Object* o) { return track::is_track_object(*o) || track::is_track_item_object(*o); }))
            impl.pending.insert(key);
    }
    // Hidden objects: the game shows the tile without them.
    if (key.is_tile())
        for (const auto* object : loaded.scene->ordered())
            if (const auto* state = object->get<scene::EditorState>(); state && state->hidden) {
                impl.pending.insert(key);
                break;
            }
    // The copies' parts, then the models' lamps, as their children.
    std::vector<scene::Object*> copies;
    for (auto* object : loaded.scene->ordered())
        if (object->get<scene::Prefab>()) copies.push_back(object);
    if (!copies.empty() && impl.reading_prefab) impl.parts_later.push_back(key);
    else if (!copies.empty()) make_parts(key, copies);
    for (auto* object : loaded.scene->ordered()) make_lamps(key, *object);
    // Blocks: each its own here, the built tile has models of many of them.
    if (key.is_tile()) {
        const auto all = loaded.scene->ordered();
        if (std::any_of(all.begin(), all.end(), [](const scene::Object* o) { return o->get<scene::Block>() != nullptr; })) impl.pending.insert(key);
    }
    ++revision_;
    return loaded.scene.get();
}

bool World::loaded(const SceneKey& key) const {
    const auto it = impl_->scenes.find(key);
    return it != impl_->scenes.end() && it->second.scene;
}

std::string World::load_error(const SceneKey& key) const {
    const auto it = impl_->scenes.find(key);
    return it == impl_->scenes.end() ? std::string() : it->second.error;
}

scene::Object* World::find(const ObjectKey& key) {
    auto* s = scene(key.scene);
    return s ? s->find(key.id) : nullptr;
}

void World::ensure_track() {
    auto& impl = *impl_;
    if (!impl.content || impl.track_placed || impl.track_tried || !impl.listed.contains(SceneKey::track_scene())) return;
    impl.track_tried = true;
    if (auto* track_scene = scene(SceneKey::track_scene()))
        for (const auto& [x, z] : impl.place_track(*track_scene)) impl.pending.insert(SceneKey::tile(x, z));
}

std::optional<ObjectKey> World::by_uid(const std::int32_t tile_x, const std::int32_t tile_z, const std::uint32_t uid) {
    ensure_track();
    // The track scene's (a converted piece keeps its world file's UiD).
    if (const auto tile = impl_->track_uids.find({tile_x, tile_z}); tile != impl_->track_uids.end())
        if (const auto it = tile->second.find(uid); it != tile->second.end()) return ObjectKey{SceneKey::track_scene(), it->second};
    const auto key = SceneKey::tile(tile_x, tile_z);
    auto* s = scene(key);
    if (!s) return std::nullopt;
    auto& loaded = impl_->scenes[key];
    if (!loaded.uids_valid) {
        loaded.uids.clear();
        for (const auto* object : s->ordered())
            if (object->get<assets::MstsObject>())
                if (const auto* link = object->get<scene::MstsLink>()) loaded.uids.emplace(link->uid, object->id());
        loaded.uids_valid = true;
    }
    const auto it = loaded.uids.find(uid);
    if (it == loaded.uids.end()) return std::nullopt;
    const ObjectKey found{key, it->second};
    // One of the open prefab's.
    if (const auto inside = open_object(found)) return inside;
    return found;
}

std::optional<GameRef> World::game_ref(const ObjectKey& key) {
    const auto* object = find(key);
    if (!object) return std::nullopt;
    if (key.scene.track) {
        flush();
        if (const auto it = impl_->track_refs.find(key.id); it != impl_->track_refs.end()) return it->second;
        return std::nullopt;
    }
    if (key.scene.prefab) object = shown_part(key);
    if (!object || key.scene.route || !object->get<assets::MstsObject>()) return std::nullopt;
    if (const auto* link = object->get<scene::MstsLink>()) return GameRef{link->tile_x, link->tile_z, link->uid};
    return std::nullopt;
}

namespace {

[[nodiscard]] bool drawn_track(const scene::Object& object) {
    return object.get<track::TrackAlignment>() || object.get<track::TrackFormula>();
}
// Nothing but a place in the hierarchy, with others under it.
[[nodiscard]] bool plain_group(const scene::Object& object) {
    if (object.children().empty()) return false;
    return std::all_of(object.components().begin(), object.components().end(), [](const auto& c) {
        const auto type = c->type_name();
        return type == "Transform" || type == "EditorState";
    });
}
// These words, or one of the interface's translations of them.
[[nodiscard]] bool step_words(const std::string& name, const std::initializer_list<std::string_view> english) {
    if (std::find(english.begin(), english.end(), name) != english.end()) return true;
    static const auto russian = [] {
        std::unordered_multimap<std::string_view, std::string_view> out;
        for (const auto& [key, text] : ui::russian_texts())
            for (const std::string_view one : {"Draw track", "Track beside", "Curve between straights", "Group"})
                if (key == one) out.emplace(text, one);
        return out;
    }();
    const auto [from, to] = russian.equal_range(name);
    return std::any_of(from, to, [&](const auto& one) { return std::find(english.begin(), english.end(), one.second) != english.end(); });
}
// A drawn track's length; kept while its plan is the same (the lists ask for
// it every frame).
[[nodiscard]] double drawn_length(const scene::Object& object) {
    if (const auto* formula = object.get<track::TrackFormula>()) return formula->length;
    const auto& points = object.get<track::TrackAlignment>()->points;
    static std::unordered_map<scene::ObjectId, std::pair<std::vector<track::AlignmentPoint>, double>> kept;
    if (const auto it = kept.find(object.id()); it != kept.end() && it->second.first == points) return it->second.second;
    if (kept.size() > 20000) kept.clear();
    const double length = track::AlignmentShape(*object.get<track::TrackAlignment>()).plan.length;
    kept[object.id()] = {points, length};
    return length;
}

// Its one part, when a track is no more than that.
[[nodiscard]] std::optional<track::CurvePart> lone_part(const scene::Object& object) {
    const auto* alignment = object.get<track::TrackAlignment>();
    if (!alignment || alignment->points.size() < 3 || alignment->points.size() > 4 || object.get<track::TrackBundle>()) return std::nullopt;
    static std::unordered_map<scene::ObjectId, std::pair<std::vector<track::AlignmentPoint>, std::optional<track::CurvePart>>> kept;
    if (const auto it = kept.find(object.id()); it != kept.end() && it->second.first == alignment->points) return it->second.second;
    if (kept.size() > 20000) kept.clear();
    const auto parts = track::alignment_parts(track::plan_alignment(alignment->points));
    const auto one = parts.size() == 1 ? std::optional(parts.front()) : std::nullopt;
    kept[object.id()] = {alignment->points, one};
    return one;
}

} // namespace

std::string World::own_name(const scene::Object& object) {
    if (object.name.empty()) return {};
    if (drawn_track(object) && step_words(object.name, {"Draw track", "Track beside", "Curve between straights", "formula"})) return {};
    if (plain_group(object) && step_words(object.name, {"Group"})) return {};
    return object.name;
}

std::string World::track_label(const scene::Object* const track, const std::uint32_t path) {
    if (!track) return tr("(its track is gone)");
    if (drawn_track(*track) && !track->get<track::TrackBundle>()) return label(*track);
    return trf("%s, path %u", label(*track).c_str(), path);
}

namespace {

std::string block_label(const scene::BlockShape& block) {
    const auto figure = scene::figure_of(block);
    if (!figure) return tr("Block");
    switch (*figure) {
    case scene::Figure::box: return tr("Cube");
    case scene::Figure::plane: return tr("Plane");
    case scene::Figure::wedge: return tr("Wedge");
    case scene::Figure::cylinder: return tr("Cylinder");
    case scene::Figure::ball: return tr("Sphere");
    }
    return tr("Block");
}

} // namespace

std::string World::label(const scene::Object& object) {
    if (auto name = own_name(object); !name.empty()) return name;
    if (drawn_track(object)) {
        // One laid in parts: a transition and an arc by their names.
        if (const auto part = lone_part(object)) {
            if (part->kind == track::CurvePartKind::transition) return trf("Transition, %.0f m", part->length());
            if (part->kind == track::CurvePartKind::arc) return trf("Arc R %.0f, %.0f m", part->radius, part->length());
        }
        return trf("Track, %.0f m", drawn_length(object));
    }
    if (plain_group(object)) return trf("Group, objects: %zu", object.children().size());
    if (const auto* model = object.get<scene::Model>(); model && !model->file.path.empty()) {
        const auto& path = model->file.path;
        const auto slash = path.find_last_of("/\\");
        return slash == std::string::npos ? path : path.substr(slash + 1);
    }
    if (const auto* prefab = object.get<scene::Prefab>(); prefab && !prefab->file.path.empty()) return scene::prefab_name(prefab->file.path);
    if (const auto* block = object.get<scene::Block>()) return block_label(*block);
    return "#" + std::to_string(object.id());
}

std::string World::why_fixed(const ObjectKey& key) {
    auto* object = find(key);
    if (!object) return tr("not found");
    if (key.scene.route && !key.scene.track) return {};
    for (const scene::Object* up = object; up; up = up->parent())
        if (const auto* state = up->get<scene::EditorState>(); state && state->locked) return tr("locked");
    if (key.scene.track) return {};
    if (prefab_open_at(key)) return tr("a prefab is open at this copy: close it first");
    if (object->get<scene::ModelLamp>()) {
        const auto* model = object->parent() ? object->parent()->get<scene::Model>() : nullptr;
        const auto* entry = model ? impl_->lamps_of(model->file.path) : nullptr;
        if (!entry) return tr("a lamp of a model the game did not find");
        if (!impl_->editable(*entry))
            return trf("a lamp of %s, a model outside the project: its lamps are edited in the Model window", entry->source->shape.c_str());
        return {};
    }
    // Itself or one under it.
    std::vector<const scene::Object*> under{object};
    while (!under.empty()) {
        const auto* o = under.back();
        under.pop_back();
        const auto children = o->children();
        under.insert(under.end(), children.rbegin(), children.rend());
        if (const auto* msts = o->get<assets::MstsObject>(); msts && assets::tied_to_track(msts->kind)) {
            // A converted TrackObj or Dyntrack: the track scene's object is it.
            if (const auto* link = o->get<scene::MstsLink>();
                link && (msts->kind == formats::WorldObjectKind::track || msts->kind == formats::WorldObjectKind::dynamic_track)
                && (impl_->stood_for.contains({link->tile_x, link->tile_z, link->uid}) || impl_->replaced.contains({link->tile_x, link->tile_z, link->uid})))
                return tr("the track scene's object stands for it (the game shows that one): edit the track there");
            if (const auto* link = o->get<scene::MstsLink>();
                link && msts->kind == formats::WorldObjectKind::signal && impl_->replaced.contains({link->tile_x, link->tile_z, link->uid}))
                return tr("the track scene's signal stands for it (the game shows that one): edit it there");
            if (const auto* link = o->get<scene::MstsLink>();
                link && msts->kind == formats::WorldObjectKind::speed_post && impl_->replaced.contains({link->tile_x, link->tile_z, link->uid}))
                return tr("the track scene's speed post stands for it (the game shows that one): edit it there");
            if (const auto* link = o->get<scene::MstsLink>();
                link && msts->kind == formats::WorldObjectKind::level_crossing && impl_->replaced.contains({link->tile_x, link->tile_z, link->uid}))
                return tr("the track scene's level crossing stands for it (the game shows that one): edit it there");
            return trf("the track database refers to it (%s): it stays till the track stages", formats::to_string(msts->kind));
        }
    }
    return {};
}

bool World::tied(const ObjectKey& key) {
    const auto* object = find(key);
    if (!object) return false;
    // The track's joints would not come along.
    if (key.scene.track) return true;
    if (key.scene.route) return false;
    std::vector<const scene::Object*> stack{object};
    while (!stack.empty()) {
        const auto* o = stack.back();
        stack.pop_back();
        if (const auto* msts = o->get<assets::MstsObject>(); msts && assets::tied_to_track(msts->kind)) return true;
        for (const auto* child : o->children()) stack.push_back(child);
    }
    return false;
}

bool World::hidden(const ObjectKey& key) {
    const auto* object = find(key);
    return object && hidden_in_editor(*object);
}

bool World::locked(const ObjectKey& key) {
    for (const scene::Object* up = find(key); up; up = up->parent())
        if (const auto* state = up->get<scene::EditorState>(); state && state->locked) return true;
    return false;
}

// Models' lamps (docs/editor.md 3.1)

void World::set_track_pieces(std::function<std::shared_ptr<const track::TrackPieceDefinition>(const track::TrackPiece&)> pieces) {
    impl_->pieces = std::move(pieces);
    impl_->pending.insert(SceneKey::track_scene());
}

std::function<std::shared_ptr<const track::TrackPieceDefinition>(const track::TrackPiece&)> World::track_pieces() const { return impl_->pieces; }

void World::follow_track_edits() {
    auto& impl = *impl_;
    auto attached = std::move(impl.attached_before);
    impl.attached_before.clear();
    // The objects on the track touched: an attachment edited, put where it
    // says; moved by hand, attached again where it stands.
    std::set<scene::ObjectId> done;
    for (const auto& [key, was] : attached) {
        auto* object = find(key);
        const auto* a = object ? object->get<track::TrackAttachment>() : nullptr;
        if (!a) continue;
        done.insert(key.id);
        const auto& t = object->transform();
        if (attachment_text(*a) != was.attachment) {
            if (track::follow_track(*object, impl.pieces)) changed(key.scene);
        } else if (glm::length(t.position - was.position) > 1e-6 || std::abs(glm::dot(t.rotation, was.rotation)) < 1.0f - 1e-7f) {
            if (track::reattach(*object, impl.pieces, reattach_reach)) changed(key.scene);
        }
        // A speed post's items with it.
        if (track::move_items(*object, impl.pieces, was.spot)) changed(key.scene);
    }
    // The track objects the step changed: the objects on them follow; the
    // train paths and the contact lines too, and those whose rails it took
    // away.
    std::set<scene::ObjectId> tracks, gone, paths;
    for (const auto& [key, state] : impl.before) {
        if (!key.scene.track) continue;
        const auto* object = find(key);
        if (!object) gone.insert(key.id);
        else if (track::is_train_path_object(*object) || track::is_catenary_object(*object)) paths.insert(key.id);
        else if (track::is_track_object(*object) && state_of(object) != state) tracks.insert(key.id);
    }
    if (tracks.empty() && gone.empty() && paths.empty()) return;
    auto* s = scene(SceneKey::track_scene());
    if (!s) return;
    for (auto* object : s->ordered()) {
        const auto* path = object->get<track::TrackTrainPath>();
        const auto* line = object->get<track::TrackCatenary>();
        if (path || line) {
            // Its points put on the rails there now (a point whose rails
            // went before gets those just laid there).
            const auto on_them = [&](const auto& points) {
                return std::any_of(points.begin(), points.end(), [&](const auto& point) {
                    return tracks.contains(point.track.id) || gone.contains(point.track.id) || (!tracks.empty() && !s->find(point.track.id));
                });
            };
            if (!paths.contains(object->id()) && !(path ? on_them(path->points) : on_them(line->supports))) continue;
            const ObjectKey key{SceneKey::track_scene(), object->id()};
            touch(key);
            if (path ? track::follow_train_path(*object, impl.pieces) : track::follow_catenary(*object, impl.pieces)) changed(key.scene);
            continue;
        }
        const auto* a = object->get<track::TrackAttachment>();
        if (!a || done.contains(object->id()) || !tracks.contains(a->track.id)) continue;
        const ObjectKey key{SceneKey::track_scene(), object->id()};
        touch(key);
        impl.attached_before.erase(key);
        if (track::follow_track(*object, impl.pieces)) changed(key.scene);
    }
}

void World::rename_files(const std::function<std::vector<std::optional<std::string>>(const SceneKey&, const std::vector<project::Reference>&)>& names,
                         const std::function<std::string(const std::string&)>& file) {
    auto& impl = *impl_;
    // The models' lamps are kept by the name their models are placed by.
    std::map<std::string, std::string> models; // folded: before, after
    std::map<std::string, std::set<ObjectKey>> parents;
    bool track = false;
    for (auto& [key, loaded] : impl.scenes) {
        if (!loaded.scene) continue;
        const auto references = project::scene_references({}, *loaded.scene).references;
        const auto now = names(key, references);
        if (std::none_of(now.begin(), now.end(), [](const auto& n) { return n.has_value(); })) continue;
        const auto by_place = project::names_by_place(references, now);
        const auto renamed = project::rename_in_scene(*loaded.scene, [&](const project::Reference& r) {
            auto name = by_place(r);
            if (name && r.look == project::LookIn::shapes) {
                const auto before = core::fold_case(r.text), after = core::fold_case(*name);
                models[before] = after;
                // The object alone: another may keep the name it had.
                if (const auto it = impl.lamp_parents.find(before); it != impl.lamp_parents.end() && it->second.erase({key, r.object}) > 0) {
                    parents[after].insert({key, r.object});
                    if (it->second.empty()) impl.lamp_parents.erase(it);
                }
            }
            return name;
        });
        if (renamed.empty()) continue;
        impl.pending.insert(key);
        impl.copy_texts.erase(key);
        loaded.version = ++impl.versions;
        if (key.track) track = true;
    }
    std::set<std::string> went; // the models whose files did
    if (impl.project) {
        const auto route = "ROUTES/" + impl.project->id + "/";
        for (auto& [name, entry] : impl.lamps) {
            if (!entry.source || !core::fold_case(entry.source->shape).starts_with(core::fold_case(route))) continue;
            auto now = route + file(entry.source->shape.substr(route.size()));
            if (now == entry.source->shape) continue;
            entry.source->shape = std::move(now);
            went.insert(name);
        }
    }
    std::map<std::string, Impl::ModelLamps> lamps;
    for (const auto& [before, after] : models) {
        const auto it = impl.lamps.find(before);
        // Still the model of others placed by that name.
        if (it == impl.lamps.end() || (!went.contains(before) && impl.lamp_parents.contains(before))) continue;
        lamps.insert_or_assign(after, std::move(it->second));
        impl.lamps.erase(it);
    }
    for (auto& [key, entry] : lamps) {
        // Changed and not saved: the game shows them under the new name too.
        if (entry.source && entry.lights != entry.saved && impl.lamp_sink) impl.lamp_sink(entry.source->shape, entry.lights);
        impl.lamps.insert_or_assign(key, std::move(entry));
    }
    for (auto& [key, objects] : parents) impl.lamp_parents[key].merge(objects);
    follow_moved_prefabs(file);
    if (track) ++track_revision_;
    ++revision_;
}

void World::set_lamps(std::function<std::optional<LampSource>(const std::string& model_file)> source,
                      std::function<void(const std::string& shape, const std::vector<formats::ShapeLight>& lights)> sink) {
    impl_->lamp_source = std::move(source);
    impl_->lamp_sink = std::move(sink);
}

bool World::model_lamp(const ObjectKey& key) {
    const auto* object = find(key);
    return object && object->get<scene::ModelLamp>();
}

std::vector<std::string> World::unsaved_models() const {
    std::vector<std::string> out;
    for (const auto& [key, entry] : impl_->lamps)
        if (entry.source && entry.lights != entry.saved) out.push_back(entry.source->shape);
    return out;
}

void World::reread_lamps(const std::string& model_file) {
    auto& impl = *impl_;
    if (!impl.lamp_source || !impl.lamps_before.empty() || !impl.lamps_touched.empty()) return;
    const auto key = core::fold_case(model_file);
    const auto it = impl.lamps.find(key);
    if (it == impl.lamps.end() || !it->second.source) return;
    const auto now = impl.lamp_source(model_file);
    if (!now || now->lights == it->second.lights) return;
    it->second.lights = now->lights;
    refresh_model_lamps(key);
}

void World::make_lamps(const SceneKey& scene_key, scene::Object& object, const std::span<const scene::Object* const> keep) {
    auto& impl = *impl_;
    if (object.get<scene::ModelLamp>()) return;
    const auto* model = object.get<scene::Model>();
    const auto* entry = model && object.get<assets::MstsObject>() ? impl.lamps_of(model->file.path) : nullptr;
    static const std::vector<formats::ShapeLight> none;
    const auto& lights = entry ? entry->lights : none;
    // Its lamps' children by index; any other (another model's, one too
    // many) deleted.
    std::vector<scene::Object*> have(lights.size(), nullptr);
    std::vector<scene::Object*> extra;
    const std::vector<scene::Object*> children(object.children().begin(), object.children().end());
    for (auto* child : children) {
        const auto* lamp = child->get<scene::ModelLamp>();
        if (!lamp) continue;
        if (lamp->index < have.size() && !have[lamp->index]) have[lamp->index] = child;
        else extra.push_back(child);
    }
    for (auto* child : extra) object.scene().destroy(*child);
    if (!extra.empty()) std::erase_if(choice_, [&](const ObjectKey& key) { return !find(key); });
    for (std::uint32_t k = 0; k < lights.size(); ++k) {
        auto* child = have[k];
        if (child && std::find(keep.begin(), keep.end(), child) != keep.end()) continue;
        const auto name = lights[k].name.empty() ? trf("Lamp %u", k + 1) : lights[k].name;
        if (!child) child = &object.scene().create(name, &object);
        else child->name = name;
        assets::set_model_lamp(*child, lights[k], k);
    }
    if (!lights.empty()) impl.lamp_parents[core::fold_case(model->file.path)].insert({scene_key, object.id()});
}

void World::refresh_model_lamps(const std::string& model, const std::span<const scene::Object* const> keep) {
    auto& impl = *impl_;
    const auto it = impl.lamp_parents.find(model);
    if (it == impl.lamp_parents.end()) return;
    const auto parents = it->second;
    for (const auto& key : parents) {
        auto* object = find(key);
        const auto* m = object ? object->get<scene::Model>() : nullptr;
        if (!m || core::fold_case(m->file.path) != model) {
            impl.lamp_parents[model].erase(key);
            continue;
        }
        make_lamps(key.scene, *object, keep);
    }
    ++revision_;
}

void World::set_model_lights(const std::string& model, const std::vector<formats::ShapeLight>& lights) {
    auto& impl = *impl_;
    const auto it = impl.lamps.find(model);
    if (it == impl.lamps.end() || !it->second.source) return;
    it->second.lights = lights;
    if (impl.lamp_sink) impl.lamp_sink(it->second.source->shape, lights);
    refresh_model_lamps(model);
}

void World::sync_lamps() {
    auto& impl = *impl_;
    if (impl.lamps_touched.empty()) return;
    std::set<std::string> changed_models;
    std::vector<const scene::Object*> keep;
    for (const auto& key : impl.lamps_touched) {
        const auto* lamp = find(key);
        const auto* m = lamp ? lamp->get<scene::ModelLamp>() : nullptr;
        const auto* model = m && lamp->parent() ? lamp->parent()->get<scene::Model>() : nullptr;
        auto* entry = model ? impl.lamps_of(model->file.path) : nullptr;
        if (!entry || m->index >= entry->lights.size()) continue;
        keep.push_back(lamp);
        const auto now = assets::model_lamp_light(*lamp);
        // As the lamp itself comes out through its object: one not changed
        // stays as it was (no drift of its last bits).
        auto& scratch = impl.scratch_lamp();
        assets::set_model_lamp(scratch, entry->lights[m->index], m->index);
        if (now == assets::model_lamp_light(scratch)) continue;
        entry->lights[m->index] = now;
        changed_models.insert(core::fold_case(model->file.path));
    }
    for (const auto& model : changed_models) {
        const auto& entry = impl.lamps.at(model);
        if (impl.lamp_sink) impl.lamp_sink(entry.source->shape, entry.lights);
        refresh_model_lamps(model, keep);
    }
}

void World::remove_model_lamps(const std::span<const ObjectKey> lamps) {
    auto& impl = *impl_;
    // Each model's lamps taken out (the highest index first), the objects
    // chosen deleted and their brothers renumbered, then every placement's.
    std::map<std::string, std::set<std::uint32_t>> gone;
    std::set<scene::Object*> parents;
    for (const auto& key : lamps) {
        auto* lamp = find(key);
        const auto* m = lamp ? lamp->get<scene::ModelLamp>() : nullptr;
        const auto* model = m && lamp->parent() ? lamp->parent()->get<scene::Model>() : nullptr;
        auto* entry = model ? impl.lamps_of(model->file.path) : nullptr;
        if (!entry || m->index >= entry->lights.size()) continue;
        const auto name = core::fold_case(model->file.path);
        impl.lamps_before.try_emplace(name, entry->lights);
        gone[name].insert(m->index);
        parents.insert(lamp->parent());
        lamp->scene().destroy(*lamp);
    }
    for (auto* parent : parents) {
        std::vector<scene::Object*> left;
        for (auto* child : parent->children())
            if (child->get<scene::ModelLamp>()) left.push_back(child);
        std::sort(left.begin(), left.end(), [](const scene::Object* a, const scene::Object* b) {
            return a->get<scene::ModelLamp>()->index < b->get<scene::ModelLamp>()->index;
        });
        for (std::uint32_t k = 0; k < left.size(); ++k) left[k]->get<scene::ModelLamp>()->index = k;
    }
    for (const auto& [model, indices] : gone) {
        auto& entry = impl.lamps.at(model);
        for (auto it = indices.rbegin(); it != indices.rend(); ++it) entry.lights.erase(entry.lights.begin() + *it);
        if (impl.lamp_sink) impl.lamp_sink(entry.source->shape, entry.lights);
        refresh_model_lamps(model);
    }
    std::erase_if(choice_, [&](const ObjectKey& key) { return !find(key); });
}

std::vector<ObjectKey> World::duplicate_model_lamps(const std::span<const ObjectKey> lamps) {
    auto& impl = *impl_;
    std::vector<ObjectKey> made;
    for (const auto& key : lamps) {
        auto* lamp = find(key);
        const auto* m = lamp ? lamp->get<scene::ModelLamp>() : nullptr;
        auto* parent = m ? lamp->parent() : nullptr;
        const auto* model = parent ? parent->get<scene::Model>() : nullptr;
        auto* entry = model ? impl.lamps_of(model->file.path) : nullptr;
        if (!entry || m->index >= entry->lights.size()) continue;
        const auto name = core::fold_case(model->file.path);
        impl.lamps_before.try_emplace(name, entry->lights);
        // The copy where the lamp is, as the object shows it now.
        entry->lights.push_back(assets::model_lamp_light(*lamp));
        const auto index = static_cast<std::uint32_t>(entry->lights.size() - 1);
        if (impl.lamp_sink) impl.lamp_sink(entry->source->shape, entry->lights);
        refresh_model_lamps(name);
        for (const auto* child : parent->children())
            if (const auto* l = child->get<scene::ModelLamp>(); l && l->index == index) made.push_back({key.scene, child->id()});
    }
    return made;
}

// Steps

void World::touch(const ObjectKey& key) {
    auto& impl = *impl_;
    // A model's lamp: its model's lamps before, once a step.
    if (const auto* object = find(key); object && object->get<scene::ModelLamp>()) {
        if (const auto* model = object->parent() ? object->parent()->get<scene::Model>() : nullptr)
            if (const auto* entry = impl.lamps_of(model->file.path)) impl.lamps_before.try_emplace(core::fold_case(model->file.path), entry->lights);
        if (const auto it = impl.scenes.find(key.scene); it != impl.scenes.end() && !it->second.dirty) impl.lamp_clean.insert(key.scene);
        impl.lamps_touched.insert(key);
        return;
    }
    const auto* object = find(key);
    // A copy's part: what is changed goes into its copy's overrides.
    if (const auto* part = object ? object->get<scene::PrefabPart>() : nullptr) {
        if (impl.parts_touched.insert(key).second) touch({key.scene, part->copy});
        return;
    }
    if (!impl.touched.insert(key).second) return;
    if (key.scene.prefab && !impl.step_prefabs.contains(key.scene.prefab)) {
        auto problems = prefab_objects(prefab_path(key.scene))->problems;
        std::erase_if(problems, [](const scene::PrefabProblem& problem) { return !past_limits(problem); });
        impl.step_prefabs.emplace(key.scene.prefab, std::move(problems));
    }
    // A step begins: the tiles of the last one whole.
    if (impl.before.empty())
        for (const auto& [tile, _] : impl.partly) impl.pending.insert(tile);
    impl.before.emplace_back(key, state_of(object));
    if (object) {
        const auto* parent = object->parent();
        const auto parent_id = parent ? parent->id() : scene::ObjectId{0};
        impl.parent_before.emplace(key, parent_id);
        if (const auto [order, first] = impl.siblings_before.try_emplace({key.scene, parent_id}); first) {
            const std::span<scene::Object* const> siblings = parent ? parent->children() : object->scene().roots();
            order->second.reserve(siblings.size());
            for (const auto* sibling : siblings) order->second.push_back(sibling->id());
        }
    }
    if (const auto* a = object && key.scene.track ? object->get<track::TrackAttachment>() : nullptr)
        impl.attached_before.emplace(key,
                                     AttachedBefore{object->transform().position, object->transform().rotation, attachment_text(*a), track::spot_of(*a)});
}

void World::carried(const ObjectKey& key) {
    const auto it = impl_->attached_before.find(key);
    const auto* object = it != impl_->attached_before.end() ? find(key) : nullptr;
    if (const auto* a = object ? object->get<track::TrackAttachment>() : nullptr) it->second.spot = track::spot_of(*a);
}

void World::touch_tree(const ObjectKey& key) {
    auto* object = find(key);
    if (!object) {
        touch(key);
        return;
    }
    std::vector<scene::Object*> stack{object};
    while (!stack.empty()) {
        auto* o = stack.back();
        stack.pop_back();
        if (scene::derived(*o) && o != object) continue; // made again with its parent
        touch({key.scene, o->id()});
        const auto children = o->children();
        stack.insert(stack.end(), children.rbegin(), children.rend());
    }
}

void World::track_pieces_changed() {
    auto& impl = *impl_;
    if (!impl.listed.contains(SceneKey::track_scene())) return;
    impl.pending.insert(SceneKey::track_scene());
    ++revision_;
    ++track_revision_;
}

void World::changed(const SceneKey& scene_key) {
    auto& impl = *impl_;
    // (In a step what changes was touched: flush_touched.)
    if (scene_key.is_tile() && !impl.before.empty()) impl.partly.try_emplace(scene_key);
    else impl.pending.insert(scene_key);
    if (scene_key.track) {
        if (!impl.only_train_paths()) track_changed_ = true;
        ++track_revision_;
    }
    if (auto it = impl.scenes.find(scene_key); it != impl.scenes.end()) {
        it->second.dirty = true;
        it->second.version = ++impl.versions;
        // In a step what changes was touched (commit()); else nobody says what did.
        if (impl.before.empty() && !impl.restating) impl.copy_texts.erase(scene_key);
        it->second.uids_valid = false;
        // A prefab made object by object: there is one now.
        if (it->second.missing && !it->second.undone && it->second.scene && it->second.scene->size() > 0) it->second.missing = false;
    }
    ++revision_;
}

bool World::stepping() const noexcept { return !impl_->before.empty() || !impl_->extras.empty(); }

const std::vector<std::pair<ObjectKey, std::string>>& World::open_step() const noexcept { return impl_->before; }

void World::drop(const ObjectKey& key) {
    auto* object = find(key);
    if (!object) return;
    touch_tree(key);
    object->scene().destroy(*object);
    changed(key.scene);
    std::erase_if(choice_, [&](const ObjectKey& chosen) { return !find(chosen); });
}

void World::add_to_step(std::function<void()> undo, std::function<void()> redo, const std::size_t bytes) {
    impl_->extras.push_back({std::move(undo), std::move(redo), bytes});
}

bool World::commit(const std::string& name) {
    auto& impl = *impl_;
    end_step_ = {};
    moved_.clear();
    refusal_.clear();
    spell_prefabs();
    keep_places();
    if (auto why = prefab_refusal(); !why.empty()) {
        cancel();
        refusal_ = std::move(why);
        return false;
    }
    if (before_commit_ && !following_ && (!impl.before.empty() || !impl.extras.empty())) {
        following_ = true;
        before_commit_();
        following_ = false;
    }
    // The models whose lamps changed: their lamps before and after.
    sync_lamps();
    using Lights = std::vector<formats::ShapeLight>;
    std::vector<std::tuple<std::string, Lights, Lights>> lamp_steps;
    for (auto& [model, before] : impl.lamps_before)
        if (const auto it = impl.lamps.find(model); it != impl.lamps.end() && it->second.lights != before)
            lamp_steps.emplace_back(model, std::move(before), it->second.lights);
    impl.lamps_before.clear();
    impl.lamps_touched.clear();
    impl.keep_clean();
    auto extras = std::make_shared<const std::vector<Impl::Extra>>(std::move(impl.extras));
    impl.extras.clear();
    if (impl.before.empty() && lamp_steps.empty() && extras->empty()) return false;
    keep_parts();
    follow_track_edits();
    rehome_roots();
    // A placement made in this step without its link (a light, a component
    // added): its UiD in its tile.
    for (const auto& [key, _] : std::vector(impl.before)) {
        if (!key.scene.is_tile()) continue;
        auto* object = find(key);
        if (!object || object->get<scene::MstsLink>() || (!object->get<assets::MstsObject>() && !object->get<scene::Light>())) continue;
        scene::Object* one[]{object};
        fix_links(key.scene, one);
    }
    for (const auto& [key, _] : impl.before) impl.stale(key);
    auto places = places_before();
    std::vector<std::pair<ObjectKey, std::string>> before = std::move(impl.before), after;
    impl.before.clear();
    impl.touched.clear();
    impl.parent_before.clear();
    impl.siblings_before.clear();
    impl.step_prefabs.clear();
    bool any = false;
    std::size_t bytes = 0;
    after.reserve(before.size());
    // The models placed or changed in it: their lamps.
    for (const auto& [key, state] : before) {
        const auto there = moved_.contains(key) ? moved_.at(key) : key;
        if (auto* object = find(there)) make_lamps(there.scene, *object);
    }
    // The prefabs changed in it: every copy of them follows; the copies
    // placed or changed in it.
    std::set<std::uint32_t> prefabs;
    std::vector<ObjectKey> copies;
    std::set<SceneKey> scenes;
    for (const auto& [key, state] : before) {
        auto now = state_of(find(key));
        if (now != state) scenes.insert(key.scene);
        if (now != state && key.scene.prefab) prefabs.insert(key.scene.prefab);
        copies.push_back(moved_.contains(key) ? moved_.at(key) : key);
        any = any || now != state;
        bytes += state.size() + now.size() + 128;
        after.emplace_back(key, std::move(now));
    }
    refresh_copies(prefabs);
    make_parts(copies);
    // A part chosen, its copy now in another tile's scene.
    for (auto& chosen : choice_)
        if (!moved_.empty() && !find(chosen))
            for (const auto& [was, now] : moved_)
                if (was.scene == chosen.scene && prefab_part({now.scene, chosen.id})) chosen.scene = now.scene;
    if (!any && lamp_steps.empty() && extras->empty()) return false;
    // What went from one file to another, saved in both or in neither.
    std::set<std::set<SceneKey>> together;
    if (!prefabs.empty() && scenes.size() > 1) together.insert(std::move(scenes));
    for (const auto& [was, now] : moved_)
        if (was.scene != now.scene) together.insert({was.scene, now.scene});
    tie(together);
    auto shared_ties = std::make_shared<const std::set<std::set<SceneKey>>>(std::move(together));
    for (const auto& [model, was, now] : lamp_steps) bytes += (was.size() + now.size()) * sizeof(formats::ShapeLight) + 64;
    for (const auto& extra : *extras) bytes += extra.bytes;
    auto were = std::make_shared<const Places>(std::move(places));
    auto are = std::make_shared<const Places>(places_now(after));
    auto shared_before = std::make_shared<const std::vector<std::pair<ObjectKey, std::string>>>(std::move(before));
    auto shared_after = std::make_shared<const std::vector<std::pair<ObjectKey, std::string>>>(std::move(after));
    auto shared_lamps = std::make_shared<const std::vector<std::tuple<std::string, Lights, Lights>>>(std::move(lamp_steps));
    impl.undo.push({.name = step_prefix_ + name,
                    .undo =
                        [this, shared_before, were, shared_lamps, shared_ties, extras] {
                            apply_states(*shared_before, *were);
                            tie(*shared_ties);
                            for (const auto& [model, was, now] : *shared_lamps) set_model_lights(model, was);
                            for (auto it = extras->rbegin(); it != extras->rend(); ++it)
                                if (it->undo) it->undo();
                        },
                    .redo =
                        [this, shared_after, are, shared_lamps, shared_ties, extras] {
                            for (const auto& extra : *extras)
                                if (extra.redo) extra.redo();
                            apply_states(*shared_after, *are);
                            tie(*shared_ties);
                            for (const auto& [model, was, now] : *shared_lamps) set_model_lights(model, now);
                        },
                    .bytes = bytes});
    return true;
}

void World::cancel() {
    auto& impl = *impl_;
    end_step_ = {};
    // The models' lamps as they were.
    const auto lamps_before = std::move(impl.lamps_before);
    impl.lamps_before.clear();
    impl.lamps_touched.clear();
    for (const auto& [model, lights] : lamps_before) set_model_lights(model, lights);
    impl.keep_clean();
    const auto extras = std::move(impl.extras);
    impl.extras.clear();
    for (auto it = extras.rbegin(); it != extras.rend(); ++it)
        if (it->undo) it->undo();
    const auto places = places_before();
    auto before = std::move(impl.before);
    impl.before.clear();
    impl.touched.clear();
    impl.parent_before.clear();
    impl.siblings_before.clear();
    impl.step_prefabs.clear();
    impl.attached_before.clear();
    // The parts changed: made again as their copies' overrides have them.
    for (const auto& key : std::exchange(impl.parts_touched, {}))
        if (auto* object = find(key))
            if (auto* part = object->get<scene::PrefabPart>()) part->made = 0;
    apply_states(before, places);
}

World::Places World::places_before() const {
    const auto& impl = *impl_;
    // One made in the step was nowhere before it; one brought here by it
    // was elsewhere.
    std::set<ObjectKey> made;
    for (const auto& [key, state] : impl.before)
        if (state.empty()) made.insert(key);
    Places places;
    for (const auto& [at, siblings] : impl.siblings_before) {
        std::size_t index = 0;
        for (const auto id : siblings) {
            const ObjectKey key{at.first, id};
            const auto touched = impl.parent_before.find(key);
            if (made.contains(key) || (touched != impl.parent_before.end() && touched->second != at.second)) continue;
            if (touched != impl.parent_before.end()) places[at].emplace_back(index, id);
            ++index;
        }
    }
    return places;
}

World::Places World::places_now(const std::vector<std::pair<ObjectKey, std::string>>& states) {
    std::map<std::pair<SceneKey, scene::ObjectId>, std::set<scene::ObjectId>> ids;
    for (const auto& [key, state] : states)
        if (const auto* object = state.empty() ? nullptr : find(key)) ids[{key.scene, object->parent() ? object->parent()->id() : 0}].insert(key.id);
    Places places;
    for (const auto& [at, those] : ids) {
        const auto* first = find({at.first, *those.begin()});
        const std::span<scene::Object* const> siblings = first->parent() ? first->parent()->children() : first->scene().roots();
        for (std::size_t i = 0; i < siblings.size(); ++i)
            if (those.contains(siblings[i]->id())) places[at].emplace_back(i, siblings[i]->id());
    }
    return places;
}

// Each object as its state says: those there made or changed (a parent
// before its children), then those without one deleted, then each where it
// was among its parent's.
void World::apply_states(const std::vector<std::pair<ObjectKey, std::string>>& states, const Places& places) {
    auto& impl = *impl_;
    impl.restating = true;
    const Impl::Raised restating{impl.restating};
    for (const auto& [key, _] : states) impl.stale(key);
    std::vector<std::pair<ObjectKey, json5::Value>> present;
    std::vector<ObjectKey> absent;
    for (const auto& [key, text] : states) {
        if (text.empty()) {
            absent.push_back(key);
            continue;
        }
        auto parsed = json5::parse(text);
        if (parsed.ok()) present.emplace_back(key, std::move(*parsed.value));
    }
    // A parent first: those whose parent is there (or none), again and
    // again; the rest (a parent never made) as roots.
    std::vector<bool> done(present.size(), false);
    for (bool progress = true; progress;) {
        progress = false;
        for (std::size_t i = 0; i < present.size(); ++i) {
            if (done[i]) continue;
            const auto& [key, state] = present[i];
            auto* s = scene(key.scene);
            if (!s) {
                done[i] = true;
                continue;
            }
            const auto* parent = state.find("parent");
            if (parent && parent->is_number() && !s->find(static_cast<scene::ObjectId>(parent->number))) {
                // Its parent comes later in this list?
                bool later = false;
                for (std::size_t j = 0; j < present.size(); ++j)
                    if (!done[j] && j != i && present[j].first.scene == key.scene
                        && static_cast<double>(present[j].first.id) == parent->number)
                        later = true;
                if (later) continue;
            }
            scene::object_from_json5(*s, state, impl.registry());
            if (const auto* object = s->find(key.id)) impl.paths_alone = Impl::no_track(*object);
            changed(key.scene);
            impl.paths_alone.reset();
            done[i] = true;
            progress = true;
        }
    }
    for (auto it = absent.rbegin(); it != absent.rend(); ++it) {
        auto* s = scene(it->scene);
        if (!s) continue;
        if (auto* object = s->find(it->id)) {
            impl.paths_alone = Impl::no_track(*object);
            s->destroy(*object);
            changed(it->scene);
            impl.paths_alone.reset();
        }
    }
    // Copies made again, and every copy of a prefab whose own scene changed.
    std::set<std::uint32_t> prefabs;
    std::vector<ObjectKey> copies;
    for (const auto& [key, _] : states) {
        if (key.scene.prefab) prefabs.insert(key.scene.prefab);
        copies.push_back(key);
    }
    refresh_copies(prefabs);
    make_parts(copies);
    // Objects made again: their models' lamps.
    for (const auto& [key, state] : present)
        if (auto* object = find(key)) make_lamps(key.scene, *object);
    for (const auto& [at, order] : places) {
        auto* s = scene(at.first);
        auto* parent = s && at.second ? s->find(at.second) : nullptr;
        if (!s || (at.second && !parent)) continue;
        std::vector<std::pair<std::size_t, scene::Object*>> put;
        for (const auto& [index, id] : order)
            if (auto* object = s->find(id); object && object->parent() == parent) put.emplace_back(index, object);
        if (s->arrange(parent, put)) changed(at.first);
    }
    // The choice keeps what is there.
    std::erase_if(choice_, [&](const ObjectKey& key) { return !find(key); });
    // Whole objects back where they were: their tiles' links as they were.
    ++revision_;
}

std::uint32_t World::new_uid(const SceneKey& tile) {
    ensure_track();
    auto& next = impl_->next_uid[tile];
    // (The copies' parts have theirs from prefab_uid_base up.)
    if (auto* s = scene(tile))
        for (const auto* object : s->ordered())
            if (const auto* link = object->get<scene::MstsLink>(); link && link->uid < assets::prefab_uid_base) next = (std::max)(next, link->uid + 1);
    // Nor one the track scene's converted objects keep there.
    if (const auto it = impl_->track_uids.find({tile.tile_x, tile.tile_z}); it != impl_->track_uids.end())
        for (const auto& [uid, _] : it->second)
            if (uid < track::track_uid_base) next = (std::max)(next, uid + 1);
    if (next == 0) next = 1;
    return next++;
}

// Objects that are placements in a tile's scene: their link that tile's,
// their UiD their own there.
void World::fix_links(const SceneKey& key, const std::span<scene::Object* const> objects) {
    // A copy in the track scene is no converted object: its world file's
    // link and the converter's note go (track/build.hpp would take it for
    // the TDB's).
    if (key.track) {
        for (auto* object : objects) {
            if (const auto* link = object->get<scene::MstsLink>()) object->remove(*link);
            if (const auto* note = object->get<track::TrackConversionNote>()) object->remove(*note);
        }
        return;
    }
    if (key.route) return;
    // A prefab's objects are linked where its copies stand.
    if (key.prefab) {
        for (auto* object : objects)
            if (const auto* link = object->get<scene::MstsLink>()) object->remove(*link);
        return;
    }
    auto* s = scene(key);
    if (!s) return;
    std::map<std::uint32_t, int> used;
    const auto placed = [](const scene::Object& object) { return object.get<assets::MstsObject>() || object.get<scene::Light>(); };
    for (const auto* object : s->ordered())
        if (const auto* link = object->get<scene::MstsLink>(); link && placed(*object)) ++used[link->uid];
    for (auto* object : objects) {
        if (!placed(*object)) continue;
        auto& link = object->add<scene::MstsLink>();
        const bool moved_tile = link.tile_x != key.tile_x || link.tile_z != key.tile_z;
        link.tile_x = key.tile_x;
        link.tile_z = key.tile_z;
        if (link.uid == 0 || used[link.uid] > 1 || moved_tile) {
            if (used[link.uid] > 0) --used[link.uid];
            link.uid = new_uid(key);
            ++used[link.uid];
        }
    }
}

// Roots touched in this step whose place left their tile: into the scene of
// the tile they are in now, with their subtrees, the same ids.
void World::rehome_roots() {
    auto& impl = *impl_;
    const auto keys = impl.before; // touch() below adds to it
    for (const auto& [key, _] : keys) {
        if (!key.scene.is_tile()) continue;
        auto* object = find(key);
        if (!object || object->parent()) continue;
        const auto& p = object->transform().position;
        const auto dx = tiles_off(p.x), dz = tiles_off(p.z);
        if (dx == 0 && dz == 0) continue;
        const auto target = SceneKey::tile(key.scene.tile_x + dx, key.scene.tile_z + dz);
        if (!scene(target)) continue;
        // The root moved into its new tile's metres.
        touch_tree(key);
        const auto made = copy_tree(key, target);
        if (made.empty()) continue;
        auto& t = made.front()->transform();
        t.position.x -= dx * tile_size;
        t.position.z -= dz * tile_size;
        fix_links(target, made);
        object->scene().destroy(*object);
        changed(key.scene);
        changed(target);
        const ObjectKey now{target, made.front()->id()};
        moved_[key] = now;
        for (auto& chosen : choice_)
            if (chosen == key) chosen = now;
    }
}

std::vector<scene::Object*> World::copy_tree(const ObjectKey& key, const SceneKey& target) {
    std::vector<scene::Object*> made;
    auto* object = find(key);
    auto* to = scene(target);
    if (!object || !to) return made;
    std::map<scene::ObjectId, scene::ObjectId> ids;
    std::vector<scene::Object*> stack{object};
    while (!stack.empty()) {
        auto* o = stack.back();
        stack.pop_back();
        // (A copy's parts are made there again.)
        if (o->get<scene::PrefabPart>()) continue;
        const auto children = o->children();
        stack.insert(stack.end(), children.rbegin(), children.rend());
        auto state = scene::object_to_json5(*o);
        auto id = o->id();
        if (to->find(id)) id = to->new_id();
        ids[o->id()] = id;
        for (auto& [name, value] : state.members) {
            if (name == "id") value.number = static_cast<double>(id);
            if (name == "parent" && value.is_number()) value.number = static_cast<double>(ids[static_cast<scene::ObjectId>(value.number)]);
        }
        if (o == object) std::erase_if(state.members, [](const auto& m) { return m.first == "parent" || m.first == "index"; });
        touch({target, id});
        if (auto* m = scene::object_from_json5(*to, state, impl_->registry())) made.push_back(m);
    }
    return made;
}

std::vector<ObjectKey> World::duplicate(const std::span<const ObjectKey> keys, const bool commit_now) {
    // A model's lamps duplicated: the model gains them.
    // (One whose model is chosen too goes with it.)
    const auto with_model = [&](const ObjectKey& key) {
        const auto* up = find(key)->parent();
        return up && std::find(keys.begin(), keys.end(), ObjectKey{key.scene, up->id()}) != keys.end();
    };
    std::vector<ObjectKey> lamps;
    for (const auto& key : keys)
        if (model_lamp(key) && why_fixed(key).empty() && !with_model(key)) lamps.push_back(key);
    std::vector<ObjectKey> made = duplicate_model_lamps(lamps);
    for (const auto& key : keys) {
        auto* object = find(key);
        if (!object || !why_fixed(key).empty() || object->get<scene::ModelLamp>()) continue;
        // One whose parent is chosen too goes with it.
        bool with_parent = false;
        for (const scene::Object* up = object->parent(); up; up = up->parent())
            if (std::find(keys.begin(), keys.end(), ObjectKey{key.scene, up->id()}) != keys.end()) with_parent = true;
        if (with_parent) continue;
        const scene::Object* one[] = {object};
        scene::PasteResult pasted;
        if (auto* copy = object->get<scene::PrefabPart>() ? scene::prefab_copy(*object) : nullptr) {
            // A copy's part: an object of its own beside the parts.
            const auto plain = plain_objects(one);
            const std::vector<const scene::Object*> roots(plain->roots().begin(), plain->roots().end());
            pasted = scene::paste_objects(object->scene(), scene::objects_to_json5(roots), impl_->registry(), copy);
            if (!pasted.roots.empty()) scene::set_world_pose(*pasted.roots.front(), scene::world_pose(*object));
        } else {
            pasted = scene::paste_objects(object->scene(), scene::objects_to_json5(one), impl_->registry(), object->parent(), object->index() + 1);
        }
        fix_links(key.scene, pasted.all);
        // Track: a copy joined to nothing (its neighbours are the original's).
        if (key.scene.track)
            for (auto* o : pasted.all) {
                if (auto* piece = o->get<track::TrackPiece>())
                    for (auto& joint : piece->joints) joint = {};
                if (auto* alignment = o->get<track::TrackAlignment>()) alignment->start = alignment->end = {};
                if (auto* formula = o->get<track::TrackFormula>()) formula->start = formula->end = {};
                if (auto* bundle = o->get<track::TrackBundle>())
                    for (auto& t : bundle->tracks) t.start = t.end = {};
                // A signal's copy: its heads' items new ones (the build's);
                // a speed post's likewise.
                if (auto* signal = o->get<track::TrackSignal>()) {
                    for (auto& head : signal->heads) {
                        head.item.reset();
                        head.kept = false;
                    }
                    // Its letter is the original's.
                    signal->unit.name = std::string();
                    if (signal->unit_back.name) signal->unit_back.name = std::string();
                }
                if (auto* post = o->get<track::TrackSpeedPost>())
                    for (auto& item : post->items) {
                        item.item.reset();
                        item.kept = false;
                    }
                if (auto* crossing = o->get<track::TrackLevelCrossing>())
                    for (auto& item : crossing->items) {
                        item.item.reset();
                        item.kept = false;
                    }
                const auto new_ends = [](auto& span) {
                    span.first_item.reset();
                    span.last_item.reset();
                    span.kept = false;
                };
                if (auto* platform = o->get<track::TrackPlatform>()) new_ends(*platform);
                if (auto* siding = o->get<track::TrackSiding>()) new_ends(*siding);
                // A train path's copy: a file of its own.
                if (auto* path = o->get<track::TrackTrainPath>()) path->file = track::free_train_path_file(o->scene(), path->file, {}, o->id());
                // A generated post's copy: the user's own (its generator's
                // next making does not delete it).
                if (const auto* generated = o->get<track::TrackGenerated>()) o->remove(*generated);
            }
        for (auto* o : pasted.all) touch({key.scene, o->id()});
        for (auto& [k, state] : impl_->before)
            if (k.scene == key.scene && std::any_of(pasted.all.begin(), pasted.all.end(), [&](auto* o) { return o->id() == k.id; }))
                state.clear(); // there was none before
        if (!pasted.roots.empty()) made.push_back({key.scene, pasted.roots.front()->id()});
        changed(key.scene);
    }
    if (commit_now) {
        commit(tr("Duplicate"));
        for (auto& key : made)
            if (const auto it = moved_.find(key); it != moved_.end()) key = it->second;
        std::erase_if(made, [&](const ObjectKey& key) { return !find(key); }); // (the step refused)
    }
    if (!made.empty()) choose(made);
    return made;
}

void World::destroy(const std::span<const ObjectKey> keys) {
    std::vector<ObjectKey> gone, lamps, off;
    for (const auto& key : keys) {
        if (!find(key) || !why_fixed(key).empty()) continue;
        if (prefab_part(key)) off.push_back(key);
        else if (!model_lamp(key)) gone.push_back(key);
        // A model's lamp: not with its model (the model goes, not its lamp).
        else if (const auto* up = find(key)->parent(); !up || std::find(keys.begin(), keys.end(), ObjectKey{key.scene, up->id()}) == keys.end())
            lamps.push_back(key);
    }
    // A copy's part is its prefab's: this copy goes without it.
    for (const auto& key : off) {
        auto* object = find(key);
        bool with_parent = false;
        for (const scene::Object* up = object->parent(); up; up = up->parent())
            if (std::find(keys.begin(), keys.end(), ObjectKey{key.scene, up->id()}) != keys.end()) with_parent = true;
        if (with_parent || !object->active) continue;
        touch(key);
        object->active = false;
        changed(key.scene);
    }
    // A model's lamps deleted: the model loses them.
    remove_model_lamps(lamps);
    for (const auto& key : gone) touch_tree(key); // (their order kept for the undo)
    for (const auto& key : gone) {
        auto* object = find(key);
        if (!object) continue; // under another deleted one
        // Track: its neighbours' joints to it made free.
        if (key.scene.track)
            for (std::uint32_t c = 0; c < 64; ++c) {
                const auto* joint = track::joint_of(static_cast<const scene::Object&>(*object), c);
                if (!joint) break;
                if (!joint->joined()) continue;
                if (find({key.scene, joint->object.id})) touch({key.scene, joint->object.id});
                touch(key);
                track::unjoin(object->scene(), *object, c);
                changed(key.scene);
            }
        touch_tree(key);
        object->scene().destroy(*object);
        changed(key.scene);
    }
    commit(tr("Delete"));
    std::erase_if(choice_, [&](const ObjectKey& key) { return !find(key) || std::find(off.begin(), off.end(), key) != off.end(); });
    ++revision_;
}

std::string World::copy(const std::span<const ObjectKey> keys) {
    std::vector<const scene::Object*> objects;
    std::optional<SceneKey> from;
    for (const auto& key : keys) {
        if (key.scene.route) continue;
        if (from && *from != key.scene) continue; // one scene's objects
        if (tied(key) || model_lamp(key)) continue;
        if (const auto* object = find(key)) {
            objects.push_back(object);
            from = key.scene;
        }
    }
    if (objects.empty()) return {};
    // Of a prefab's copy, or of a prefab: plain objects where they are on
    // the route.
    std::unique_ptr<scene::Scene> plain;
    if (from->prefab || std::any_of(objects.begin(), objects.end(), [](const scene::Object* o) { return o->get<scene::PrefabPart>(); })) {
        plain = plain_objects(objects);
        if (const auto* open = impl_->opened(*from))
            if (const auto base = route_pose(open->anchor)) {
                for (auto* root : plain->roots())
                    scene::set_world_pose(*root, pose_out({base->position, base->rotation, base->scale}, scene::world_pose(*root)));
                from = open->anchor.scene;
            }
        objects.assign(plain->roots().begin(), plain->roots().end());
    }
    auto list = scene::objects_to_json5(objects);
    json5::Value x, z;
    x.kind = z.kind = json5::Kind::number;
    x.number = from->tile_x;
    z.number = from->tile_z;
    list.members.emplace_back("tile_x", x);
    list.members.emplace_back("tile_z", z);
    return json5::write(list) + "\n";
}

std::vector<ObjectKey> World::paste(const std::string_view text, const std::optional<RoutePose>& at, std::string& error) {
    const auto parsed = json5::parse(text);
    if (!parsed.ok()) {
        error = parsed.error;
        return {};
    }
    const auto& list = *parsed.value;
    std::optional<SceneKey> from;
    if (const auto* x = list.is_object() ? list.find("tile_x") : nullptr; x && x->is_number())
        if (const auto* z = list.find("tile_z"); z && z->is_number())
            from = SceneKey::tile(static_cast<std::int32_t>(x->number), static_cast<std::int32_t>(z->number));
    SceneKey into;
    const auto open = open_prefab();
    if (open) into = *open;
    else if (at) into = SceneKey::tile(at->tile_x, at->tile_z);
    else if (from) into = *from;
    else if (const auto active = active_choice()) into = active->scene;
    else {
        error = tr("no place to paste: choose an object or point at the ground");
        return {};
    }
    auto* s = scene(into);
    if (!s) {
        error = load_error(into);
        return {};
    }
    auto pasted = scene::paste_objects(*s, list, impl_->registry(), nullptr);
    if (!pasted.ok()) {
        error = pasted.error;
        return {};
    }
    if (pasted.roots.empty()) return {};
    if (open) {
        const std::vector<const scene::Object*> roots(pasted.roots.begin(), pasted.roots.end());
        if (has_copy_of(roots, prefab_path(*open))) {
            error = trf("%s is open and would be inside itself.", scene::prefab_name(prefab_path(*open)).c_str());
            for (auto* root : pasted.roots) s->destroy(*root);
            return {};
        }
    }
    // Where they go: the first root at `at`, the others as far from it as
    // they were; from their own tile's metres into this tile's.
    glm::dvec3 shift{0.0};
    if (from && !open) shift += glm::dvec3((from->tile_x - into.tile_x) * tile_size, 0.0, (from->tile_z - into.tile_z) * tile_size);
    if (at) shift = at->position - pasted.roots.front()->transform().position;
    for (auto* root : pasted.roots) root->transform().position += shift;
    // Into the open prefab: from the route's metres into its own.
    if (open && (at || from))
        for (auto* root : pasted.roots) {
            const auto& t = root->transform();
            set_route_pose({into, root->id()}, {at ? at->tile_x : from->tile_x, at ? at->tile_z : from->tile_z, t.position, t.rotation, t.scale});
        }
    fix_links(into, pasted.all);
    for (auto* o : pasted.all) touch({into, o->id()});
    for (auto& [k, state] : impl_->before)
        if (k.scene == into && std::any_of(pasted.all.begin(), pasted.all.end(), [&](auto* o) { return o->id() == k.id; })) state.clear();
    changed(into);
    std::vector<ObjectKey> made;
    for (auto* root : pasted.roots) made.push_back({into, root->id()});
    commit(tr("Paste"));
    if (error = take_refusal(); !error.empty()) return {};
    for (auto& key : made)
        if (const auto it = moved_.find(key); it != moved_.end()) key = it->second;
    choose(made);
    return made;
}

std::optional<ObjectKey> World::group(const std::span<const ObjectKey> keys, const std::string& name, const bool commit_now) {
    if (keys.empty()) return std::nullopt;
    const auto scene_key = keys.front().scene;
    auto* s = scene(scene_key);
    if (!s) return std::nullopt;
    std::vector<scene::Object*> members;
    for (const auto& key : keys) {
        if (key.scene != scene_key || !why_fixed(key).empty() || model_lamp(key) || prefab_part(key)) continue;
        auto* object = s->find(key.id);
        if (!object) continue;
        bool with_parent = false;
        for (const scene::Object* up = object->parent(); up; up = up->parent())
            if (std::find(keys.begin(), keys.end(), ObjectKey{scene_key, up->id()}) != keys.end()) with_parent = true;
        if (!with_parent) members.push_back(object);
    }
    if (members.empty()) return std::nullopt;
    glm::dvec3 centre{0.0};
    for (const auto* m : members) centre += scene::world_pose(*m).position;
    centre /= static_cast<double>(members.size());
    auto* parent = members.front()->parent();
    auto& made = s->create(name, parent);
    s->set_parent(made, parent, members.front()->index());
    touch({scene_key, made.id()});
    impl_->before.back().second.clear();
    scene::set_world_pose(made, {centre, glm::identity<glm::quat>(), glm::vec3(1.0f)});
    for (auto* m : members) {
        touch({scene_key, m->id()});
        const auto pose = scene::world_pose(*m);
        s->set_parent(*m, &made);
        scene::set_world_pose(*m, pose);
    }
    changed(scene_key);
    if (commit_now) commit(tr("Group"));
    const ObjectKey key{scene_key, made.id()};
    choose(std::span(&key, 1));
    return key;
}

void World::rename(const ObjectKey& key, const std::string& name) {
    auto* object = find(key);
    if (!object || object->name == name || prefab_open_at(key)) return;
    touch(key);
    object->name = name;
    changed(key.scene);
    commit(tr("Rename"));
}

void World::set_hidden(const std::span<const ObjectKey> keys, const bool hidden) {
    for (const auto& key : keys) {
        auto* object = find(key);
        if (!object || prefab_open_at(key)) continue;
        touch(key);
        object->add<scene::EditorState>().hidden = hidden;
        changed(key.scene);
    }
    commit(hidden ? tr("Hide") : tr("Show"));
}

void World::set_locked(const std::span<const ObjectKey> keys, const bool locked) {
    for (const auto& key : keys) {
        auto* object = find(key);
        if (!object || prefab_open_at(key)) continue;
        touch(key);
        object->add<scene::EditorState>().locked = locked;
        changed(key.scene);
    }
    commit(locked ? tr("Lock") : tr("Unlock"));
}

bool World::set_parent(const ObjectKey& key, const std::optional<ObjectKey>& parent, const std::size_t index) {
    auto* object = find(key);
    if (!object || (parent && parent->scene != key.scene) || !why_fixed(key).empty() || scene::derived(*object)) return false;
    auto* up = parent ? find(*parent) : nullptr;
    // Onto a copy's part: under the copy.
    if (up && up->get<scene::PrefabPart>()) up = scene::prefab_copy(*up);
    if ((parent && !up) || (up && scene::derived(*up))) return false;
    touch(key);
    const auto pose = scene::world_pose(*object);
    if (!object->scene().set_parent(*object, up, index)) {
        cancel();
        return false;
    }
    scene::set_world_pose(*object, pose);
    changed(key.scene);
    commit(tr("Move in the hierarchy"));
    return true;
}

std::optional<ObjectKey> World::create_model(const std::string& model_file, const RoutePose& at, const std::string& name, std::string& error,
                                            const bool commit_now) {
    const auto key = open_prefab().value_or(SceneKey::tile(at.tile_x, at.tile_z));
    auto* s = scene(key);
    if (!s) {
        error = load_error(key);
        return std::nullopt;
    }
    auto& object = s->create(name);
    touch({key, object.id()});
    impl_->before.back().second.clear();
    set_route_pose({key, object.id()}, at);
    object.add<scene::Model>().file.path = model_file;
    object.add<assets::MstsObject>().kind = formats::WorldObjectKind::static_object;
    scene::Object* one[] = {&object};
    fix_links(key, one);
    changed(key);
    ObjectKey made{key, object.id()};
    if (!commit_now) return made;
    commit(tr("Place a model"));
    if (const auto it = moved_.find(made); it != moved_.end()) made = it->second;
    choose(std::span(&made, 1));
    return made;
}

std::optional<ObjectKey> World::create_figure(const std::span<const FigurePart> parts, const RoutePose& at, const std::string& name, std::string& error,
                                              const bool commit_now) {
    if (parts.empty()) return std::nullopt;
    const auto key = open_prefab().value_or(SceneKey::tile(at.tile_x, at.tile_z));
    auto* s = scene(key);
    if (!s) {
        error = load_error(key);
        return std::nullopt;
    }
    auto& object = s->create(name);
    touch({key, object.id()});
    impl_->before.back().second.clear();
    set_route_pose({key, object.id()}, at);
    std::vector<scene::Object*> made_of;
    for (const auto& part : parts) {
        auto* one = parts.size() == 1 ? &object : &s->create({}, &object);
        if (one != &object) {
            touch({key, one->id()});
            impl_->before.back().second.clear();
            one->transform().position = part.place;
        }
        static_cast<scene::BlockShape&>(one->add<scene::Block>()) = part.shape;
        one->add<assets::MstsObject>().kind = formats::WorldObjectKind::static_object;
        made_of.push_back(one);
    }
    fix_links(key, made_of);
    changed(key);
    ObjectKey made{key, object.id()};
    if (!commit_now) return made;
    commit(tr("Place a figure"));
    if (const auto it = moved_.find(made); it != moved_.end()) made = it->second;
    choose(std::span(&made, 1));
    return made;
}

std::optional<ObjectKey> World::make_object(const SceneKey& scene_key, const std::string& name) {
    auto* s = scene(scene_key);
    if (!s) return std::nullopt;
    auto& object = s->create(name);
    const ObjectKey key{scene_key, object.id()};
    touch(key);
    impl_->before.back().second.clear(); // there was none
    changed(scene_key);
    return key;
}

std::optional<ObjectKey> World::create_empty(const RoutePose& at, const std::string& name, const std::optional<ObjectKey>& parent) {
    const auto key = parent ? parent->scene : open_prefab().value_or(SceneKey::tile(at.tile_x, at.tile_z));
    auto* s = scene(key);
    if (!s) return std::nullopt;
    auto* up = parent ? s->find(parent->id) : nullptr;
    if (up && up->get<scene::PrefabPart>()) up = scene::prefab_copy(*up);
    auto& object = s->create(name, up);
    touch({key, object.id()});
    impl_->before.back().second.clear();
    if (!up) set_route_pose({key, object.id()}, {at.tile_x, at.tile_z, at.position, at.rotation});
    changed(key);
    commit(tr("Make an object"));
    ObjectKey made{key, object.id()};
    choose(std::span(&made, 1));
    return made;
}

std::optional<RoutePose> World::route_pose(const ObjectKey& key) {
    if (key.scene.route && !key.scene.track) return std::nullopt;
    const auto* object = find(key);
    if (!object) return std::nullopt;
    const auto pose = scene::world_pose(*object);
    if (key.scene.prefab) {
        // Where the prefab is open.
        const auto* open = impl_->opened(key.scene);
        const auto base = open ? route_pose(open->anchor) : std::nullopt;
        if (!base) return std::nullopt;
        const auto there = pose_out({base->position, base->rotation, base->scale}, pose);
        return RoutePose{base->tile_x, base->tile_z, there.position, there.rotation, there.scale};
    }
    if (key.scene.track) {
        // In the route's metres: the tile its origin is in.
        const auto tx = tiles_off(pose.position.x), tz = tiles_off(pose.position.z);
        return RoutePose{tx, tz, {pose.position.x - tx * tile_size, pose.position.y, pose.position.z - tz * tile_size}, pose.rotation, pose.scale};
    }
    return RoutePose{key.scene.tile_x, key.scene.tile_z, pose.position, pose.rotation, pose.scale};
}

bool World::set_route_pose(const ObjectKey& key, const RoutePose& pose) {
    if (key.scene.route && !key.scene.track) return false;
    auto* object = find(key);
    if (!object) return false;
    scene::Pose p{pose.position, pose.rotation, pose.scale};
    if (key.scene.prefab) {
        const auto* open = impl_->opened(key.scene);
        const auto base = open ? route_pose(open->anchor) : std::nullopt;
        if (!base) return false;
        p.position.x += (pose.tile_x - base->tile_x) * tile_size;
        p.position.z += (pose.tile_z - base->tile_z) * tile_size;
        scene::set_world_pose(*object, pose_in({base->position, base->rotation, base->scale}, p));
        changed(key.scene);
        return true;
    }
    p.position.x += (pose.tile_x - key.scene.tile_x) * tile_size;
    p.position.z += (pose.tile_z - key.scene.tile_z) * tile_size;
    scene::set_world_pose(*object, p);
    changed(key.scene);
    return true;
}

// The choice

std::optional<ObjectKey> World::active_choice() const {
    if (choice_.empty()) return std::nullopt;
    return choice_.back();
}

void World::choose(const std::span<const ObjectKey> keys, const ChooseMode mode) {
    if (mode == ChooseMode::replace) choice_.clear();
    for (const auto& key : keys) {
        const auto it = std::find(choice_.begin(), choice_.end(), key);
        if (it != choice_.end()) {
            if (mode == ChooseMode::toggle) {
                choice_.erase(it);
                continue;
            }
            choice_.erase(it); // the active one: last
        }
        choice_.push_back(key);
    }
    ++revision_;
}

void World::choose_none() {
    if (choice_.empty()) return;
    choice_.clear();
    ++revision_;
}

bool World::chosen(const ObjectKey& key) const {
    return std::find(choice_.begin(), choice_.end(), key) != choice_.end();
}

void World::choose_same_model() {
    std::set<std::string> models, prefabs;
    for (const auto& key : choice_)
        if (const auto* object = find(key)) {
            if (const auto* model = object->get<scene::Model>()) models.insert(model->file.path);
            if (const auto* prefab = object->get<scene::Prefab>()) prefabs.insert(scene::prefab_key(prefab->file.path));
        }
    if (models.empty() && prefabs.empty()) return;
    std::vector<ObjectKey> keys;
    const auto open = open_prefab();
    for (const auto& [key, loaded] : impl_->scenes) {
        if (!loaded.scene || (open ? key != *open : key.prefab != 0)) continue;
        for (const auto* object : loaded.scene->ordered()) {
            const auto* model = object->get<scene::Model>();
            const auto* prefab = object->get<scene::Prefab>();
            if ((model && models.contains(model->file.path)) || (prefab && prefabs.contains(scene::prefab_key(prefab->file.path)))) keys.push_back({key, object->id()});
        }
    }
    choose(keys);
}

void World::choose_all(const SceneKey& in) {
    std::vector<ObjectKey> keys;
    if (auto* s = scene(in))
        for (const auto* object : s->ordered())
            if (!object->get<scene::PrefabPart>()) keys.push_back({in, object->id()}); // (with their copies)
    choose(keys);
}

void World::choose_all() {
    std::set<SceneKey> scenes;
    for (const auto& key : choice_) scenes.insert(key.scene);
    std::vector<ObjectKey> keys;
    for (const auto& key : scenes)
        if (auto* s = scene(key))
            for (const auto* object : s->ordered())
                if (!object->get<scene::PrefabPart>()) keys.push_back({key, object->id()}); // (with their copies)
    choose(keys);
}

// To the game

void World::flush() {
    auto& impl = *impl_;
    // A lamp being moved: the model's at every placement, and the game's.
    sync_lamps();
    // The open prefab's objects being moved: its copy in the picture.
    if (take_prefab_edits()) show_open_prefab();
    // The track scene placed before any tile shows again: the tiles' track
    // is its.
    ensure_track();
    if (!impl.content || held_) return;
    // In the middle of a step its objects alone.
    for (const auto& [key, _] : impl.partly)
        if (impl.before.empty() || !flush_touched(key)) impl.pending.insert(key);
    if (impl.pending.empty()) return;
    auto pending = std::move(impl.pending);
    impl.pending.clear();
    // The track scene's own objects: the tiles they are in, or were.
    if (pending.contains(SceneKey::track_scene()))
        if (auto* track_scene = scene(SceneKey::track_scene()))
            for (const auto& [x, z] : impl.place_track(*track_scene)) pending.insert(SceneKey::tile(x, z));
    for (const auto& key : pending) {
        if (!key.is_tile()) continue;
        auto* s = scene(key);
        if (!s) continue;
        const std::pair tile{key.tile_x, key.tile_z};
        // What the game has of it: the built tile's at the first change.
        auto emitted = impl.emitted.find(tile);
        if (emitted == impl.emitted.end()) {
            emitted = impl.emitted.emplace(tile, std::map<std::uint32_t, formats::WorldObjectPlacement>{}).first;
            if (const auto built = impl.content->world_tile(key.tile_x, key.tile_z))
                for (const auto& p : built->objects)
                    if (p.uid < assets::scatter_uid_base) emitted->second.emplace(p.uid, p);
        }
        auto live = std::make_shared<formats::WorldTile>(impl.live_tile(*s, key));
        std::map<std::uint32_t, const formats::WorldObjectPlacement*> now;
        for (const auto& p : live->objects) now[p.uid] = &p;
        auto& had = emitted->second;
        for (auto it = had.begin(); it != had.end();) {
            if (now.contains(it->first)) {
                ++it;
                continue;
            }
            impl.changes.push_back({key.tile_x, key.tile_z, it->first, std::nullopt});
            it = had.erase(it);
        }
        // (Those told during a step once more: the game may have been reading
        // the tile meanwhile.)
        std::set<std::uint32_t> told;
        if (auto partly = impl.partly.extract(key)) told = std::move(partly.mapped());
        for (const auto& [uid, p] : now) {
            const auto it = had.find(uid);
            if (it != had.end() && !told.contains(uid) && assets::same_placement(it->second, *p)) continue;
            impl.changes.push_back({key.tile_x, key.tile_z, uid, *p});
            had.insert_or_assign(uid, *p);
        }
        for (const auto uid : told)
            if (!now.contains(uid)) impl.changes.push_back({key.tile_x, key.tile_z, uid, std::nullopt});
        // Another tool's placements there: in the tile the game reads, not
        // compared here.
        if (impl.tile_extras) impl.tile_extras(key.tile_x, key.tile_z, live->objects);
        impl.content->set_live_tile(key.tile_x, key.tile_z, std::move(live));
    }
}

void World::set_tile_extras(TileExtras extras) {
    impl_->tile_extras = std::move(extras);
}

void World::push_changes(std::vector<PlacementChange> changes) {
    auto& all = impl_->changes;
    if (all.empty()) all = std::move(changes);
    else all.insert(all.end(), std::make_move_iterator(changes.begin()), std::make_move_iterator(changes.end()));
}

void World::touch_tile(const std::int32_t tile_x, const std::int32_t tile_z) {
    if (impl_->content) impl_->pending.insert(SceneKey::tile(tile_x, tile_z));
}

bool World::flush_touched(const SceneKey& key) {
    auto& impl = *impl_;
    const auto emitted = impl.emitted.find({key.tile_x, key.tile_z});
    auto* s = scene(key);
    if (!s || emitted == impl.emitted.end()) return false;
    std::vector<const scene::Object*> stack;
    for (const auto& one : impl.touched) {
        if (one.scene != key) continue;
        const auto* object = s->find(one.id);
        if (!object) return false; // deleted
        stack.push_back(object);
    }
    // The open prefab's edits show on the copy it is open at.
    if (!impl.open.empty() && impl.open.back().anchor.scene == key)
        if (const auto* anchor = s->find(impl.open.back().anchor.id))
            if (const auto* copy = scene::prefab_copy(*anchor)) stack.push_back(copy);
    auto& had = emitted->second;
    auto& told = impl.partly[key];
    while (!stack.empty()) {
        const auto* object = stack.back();
        stack.pop_back();
        const auto children = object->children();
        stack.insert(stack.end(), children.begin(), children.end());
        auto p = hidden_in_editor(*object) ? std::nullopt : assets::placement_of(*object, key.tile_x, key.tile_z);
        if (p && impl.stands_for(key.tile_x, key.tile_z, *p)) p.reset();
        const auto* link = object->get<scene::MstsLink>();
        if (!p && !link) continue;
        const auto uid = p ? p->uid : link->uid;
        const auto it = had.find(uid);
        if (p ? it != had.end() && assets::same_placement(it->second, *p) : it == had.end()) continue;
        told.insert(uid);
        if (p) had.insert_or_assign(uid, *p);
        else had.erase(it);
        impl.content->set_live_structure(key.tile_x, key.tile_z, uid, p ? p->structure : nullptr);
        impl.changes.push_back({key.tile_x, key.tile_z, uid, std::move(p)});
    }
    return true;
}

std::vector<PlacementChange> World::take_changes() {
    flush();
    if (held_) return {}; // the tools' own (push_changes) too
    return std::exchange(impl_->changes, {});
}

std::vector<SceneKey> World::unsaved() const {
    std::vector<SceneKey> out;
    for (const auto& [key, loaded] : impl_->scenes)
        if (loaded.dirty) out.push_back(key);
    return out;
}

bool World::save(std::string& error) {
    auto& impl = *impl_;
    if (step_held()) std::exchange(end_step_, {})();
    bool ok = true;
    ++impl.saves;
    // The prefabs first, one before those it is in; the files of those whose
    // making was undone go at the end (a scene that names them still may not
    // be written).
    std::vector<std::pair<std::size_t, SceneKey>> order;
    std::vector<SceneKey> undone;
    for (const auto& key : unsaved()) {
        auto& loaded = impl.scenes[key];
        if (!loaded.scene) continue;
        // (Another prefab has taken its name since: the file is that one's.)
        if (key.prefab && prefab_scene(prefab_path(key)) != key) loaded.dirty = false;
        else if (loaded.missing && loaded.undone && !file_of(key).empty()) undone.push_back(key);
        else if (loaded.missing) loaded.dirty = false;
        // What was made there undone, and no file yet: none is written.
        else if (!key.prefab && loaded.scene->size() == 0 && !impl.listed.contains(key)) loaded.dirty = false;
        else order.emplace_back(key.prefab ? prefab_objects(prefab_path(key))->uses.size() : std::numeric_limits<std::size_t>::max(), key);
    }
    std::sort(order.begin(), order.end());
    // Those changed together: one group, in both files or in neither.
    std::vector<std::size_t> group(order.size());
    std::iota(group.begin(), group.end(), std::size_t{0});
    for (const auto& scenes : impl.ties) {
        std::set<std::size_t> groups;
        for (std::size_t i = 0; i < order.size(); ++i)
            if (scenes.contains(order[i].second)) groups.insert(group[i]);
        for (auto& one : group)
            if (groups.contains(one)) one = *groups.begin();
    }
    for (std::size_t first = 0; first < order.size(); ++first) {
        if (group[first] != first) continue; // written with an earlier one
        const auto others = std::count(group.begin(), group.end(), first) > 1;
        std::vector<std::pair<fs::path, project::FileText>> written; // with what was there
        bool whole = true;
        for (std::size_t i = first; whole && i < order.size(); ++i) {
            if (group[i] != first) continue;
            const auto file = file_of(order[i].second);
            std::error_code ec;
            fs::create_directories(file.parent_path(), ec);
            auto was = others ? project::read_file_text(file) : project::FileText{};
            whole = !was.unreadable() && project::write_file_text(file, scene::save_scene(*impl.scenes[order[i].second].scene));
            if (whole) written.emplace_back(file, std::move(was));
            else error = others ? trf("%s: cannot be written; what was changed together with it is not saved either", utf8(file).c_str())
                                : trf("%s: cannot be written", utf8(file).c_str());
        }
        if (!whole) {
            ok = false;
            for (auto it = written.rbegin(); it != written.rend(); ++it) {
                if (it->second.text) (void)project::write_file_text(it->first, *it->second.text);
                else (void)project::remove_file(it->first);
            }
            continue;
        }
        for (std::size_t i = first; i < order.size(); ++i) {
            if (group[i] != first) continue;
            const auto& key = order[i].second;
            impl.scenes[key].dirty = false;
            if (!key.prefab) impl.listed.insert(key);
        }
    }
    // The models' lamps changed: into their .openrts in Content (what else
    // it holds kept), the build taking it to the route.
    for (auto& [key, entry] : impl.lamps) {
        if (!entry.source || entry.lights == entry.saved || !impl.editable(entry) || !impl.project) continue;
        const auto relative = entry.source->shape.substr(("ROUTES/" + impl.project->id + "/").size()) + ".openrts";
        const auto file = impl.project->content() / fs::path(std::u8string(relative.begin(), relative.end()));
        formats::ShapeOverride over;
        const auto read = project::read_file_text(file);
        if (read.unreadable()) {
            // What else it holds would be lost.
            error = trf("%s: cannot be read", utf8(file).c_str());
            ok = false;
            continue;
        }
        if (read.text) over = formats::parse_shape_override(*read.text);
        over.lights = entry.lights;
        std::error_code ec;
        fs::create_directories(file.parent_path(), ec);
        if (!project::write_file_atomically(file, formats::write_shape_override(over))) {
            error = trf("%s: cannot be written", utf8(file).c_str());
            ok = false;
            continue;
        }
        entry.saved = entry.lights;
    }
    for (const auto& key : undone) {
        if (!ok) break; // the next save's
        if (project::remove_file(file_of(key))) {
            impl.scenes[key].dirty = false;
            continue;
        }
        error = trf("%s: cannot be deleted", utf8(file_of(key)).c_str());
        ok = false;
    }
    std::erase_if(impl.ties, [&](const std::set<SceneKey>& scenes) {
        return std::none_of(scenes.begin(), scenes.end(), [&](const SceneKey& key) {
            const auto it = impl.scenes.find(key);
            return it != impl.scenes.end() && it->second.dirty;
        });
    });
    ++revision_;
    return ok;
}

// The autosave (docs/editor.md, "Autosave")

namespace {

const std::string scene_kind = "scene", lamps_kind = "lamps";

std::string in_project(const project::Project& project, const fs::path& file) {
    const auto text = file.lexically_relative(project.root).generic_u8string();
    return {text.begin(), text.end()};
}

} // namespace

std::optional<UnsavedPart> World::unsaved_scene(const SceneKey& key) const {
    const auto& impl = *impl_;
    const auto it = impl.scenes.find(key);
    if (!impl.project || it == impl.scenes.end() || !it->second.dirty || !it->second.scene) return std::nullopt;
    const auto file = file_of(key);
    if (file.empty()) return std::nullopt;
    if (key.prefab) {
        const auto own = impl.prefab_numbers.find(scene::prefab_key(prefab_path(key)));
        if (own == impl.prefab_numbers.end() || own->second != key.prefab) return std::nullopt;
    }
    if (it->second.missing && !it->second.undone) return std::nullopt;
    return UnsavedPart{.unit = {scene_kind, in_project(*impl.project, file)}, .version = it->second.version};
}

void World::unsaved_parts(std::vector<UnsavedPart>& out) const {
    const auto& impl = *impl_;
    if (!impl.project) return;
    for (const auto& [key, loaded] : impl.scenes)
        if (loaded.dirty)
            if (auto part = unsaved_scene(key)) out.push_back(std::move(*part));
    for (const auto& [model, entry] : impl.lamps) {
        if (!entry.source || entry.lights == entry.saved || !impl.editable(entry)) continue;
        formats::ShapeOverride lights;
        lights.lights = entry.lights;
        json5::Value note, name;
        name.kind = json5::Kind::string;
        name.string = model;
        note.kind = json5::Kind::object;
        note.members.emplace_back("model", std::move(name));
        out.push_back({.unit = {lamps_kind, "Content/" + entry.source->shape.substr(("ROUTES/" + impl.project->id + "/").size()) + ".openrts"},
                       .version = core::hash64(formats::write_shape_override(lights)),
                       .note = std::move(note)});
    }
}

project::AutosaveStore::Make World::unsaved_files(const UnsavedPart& part, const Until until) {
    auto& impl = *impl_;
    if (!impl.project) return {};
    if (part.unit.kind == lamps_kind) {
        const auto* model = part.note.find("model");
        const auto entry = impl.lamps.find(model ? model->string : std::string());
        if (entry == impl.lamps.end()) return {};
        // What else its file holds stays, as save() keeps it.
        return [path = part.unit.name, file = impl.project->root / fs::path(std::u8string(part.unit.name.begin(), part.unit.name.end())), lights = entry->second.lights] {
            const auto read = project::read_file_text(file);
            if (read.unreadable()) throw std::runtime_error(trf("%s: cannot be read", path.c_str()));
            formats::ShapeOverride over;
            if (read.text) over = formats::parse_shape_override(*read.text);
            over.lights = lights;
            return std::vector<project::AutosaveFile>{{.path = path, .bytes = formats::write_shape_override(over)}};
        };
    }
    const auto key = scene_named(part.unit.name);
    const auto it = key ? impl.scenes.find(*key) : impl.scenes.end();
    if (it == impl.scenes.end() || !it->second.scene) return {};
    if (it->second.missing) return [path = part.unit.name] { return std::vector<project::AutosaveFile>{{.path = path, .removed = true}}; };
    auto& text = impl.copy_texts[*key];
    if (text.version != it->second.version) {
        text.version = it->second.version;
        text.root = 0;
        text.under.clear();
        text.order.clear();
        // (Grown on the way they would take a frame's time at once.)
        text.objects.reserve(it->second.scene->size());
        text.order.reserve(it->second.scene->size());
    }
    // As save_scene(): Scene::ordered() without the derived ones.
    const auto roots = it->second.scene->roots();
    while (!text.under.empty() || text.root < roots.size()) {
        const scene::Object* object = nullptr;
        if (text.under.empty()) {
            object = roots[text.root++];
        } else {
            object = it->second.scene->find(text.under.back());
            text.under.pop_back();
        }
        if (!object) continue; // (never: another version)
        const auto children = object->children();
        for (auto child = children.rbegin(); child != children.rend(); ++child) text.under.push_back((*child)->id());
        if (!scene::derived(*object)) {
            auto& made = text.objects[object->id()];
            if (!made) made = std::make_shared<const std::string>(scene::scene_text_object(*object));
            text.order.push_back(made);
        }
        if (std::chrono::steady_clock::now() >= until && (!text.under.empty() || text.root < roots.size())) return {};
    }
    // Its texts served this copy only, the next one makes them afresh; and
    // they go on the thread that is through with them.
    auto whole = std::make_shared<const Impl::CopyText>(std::move(text));
    impl.copy_texts.erase(*key);
    return [path = part.unit.name, whole = std::move(whole)] {
        std::string bytes = scene::scene_text_head();
        std::size_t size = bytes.size() + 16;
        for (const auto& object : whole->order) size += object->size();
        bytes.reserve(size);
        for (const auto& object : whole->order) bytes += *object;
        bytes += scene::scene_text_foot();
        return std::vector<project::AutosaveFile>{{.path = path, .bytes = std::move(bytes)}};
    };
}

std::vector<std::vector<project::AutosaveUnit>> World::unsaved_ties() const {
    std::vector<std::vector<project::AutosaveUnit>> out;
    for (const auto& scenes : impl_->ties) {
        std::vector<project::AutosaveUnit> tie;
        for (const auto& key : scenes)
            if (const auto part = unsaved_scene(key)) tie.push_back(part->unit);
        if (tie.size() > 1) out.push_back(std::move(tie));
    }
    return out;
}

std::optional<SceneKey> World::scene_named(const std::string& file) {
    constexpr std::string_view tiles = "Scenes/tiles/", content = "Content/";
    if (file == "Scenes/route.scene.json5") return SceneKey::route_scene();
    if (file == "Scenes/track.scene.json5") return SceneKey::track_scene();
    if (file.starts_with(tiles)) {
        const auto tile = assets::parse_tile_scene_name(file.substr(tiles.size()));
        return tile ? std::optional(SceneKey::tile(tile->first, tile->second)) : std::nullopt;
    }
    if (file.starts_with(content) && scene::prefab_file(file.substr(content.size()))) return prefab_scene(file.substr(content.size()));
    return std::nullopt;
}

bool World::restore(const project::AutosaveCopy& copy, std::string& error) {
    auto& impl = *impl_;
    if (!impl.content || !impl.project) {
        error = tr("no route is shown");
        return false;
    }
    if (stepping() || !unsaved().empty() || !unsaved_models().empty()) {
        error = tr("there are newer changes not saved: save them or undo them first");
        return false;
    }
    // As the project is opened, with the copy's scenes in place of the files'.
    const auto project = *impl.project;
    const auto content = impl.content;
    std::string why;
    if (!attach(project, content, why)) {
        error = why;
        return false;
    }
    std::map<project::AutosaveUnit, SceneKey> keys;
    std::vector<SceneKey> undone;
    for (const auto& part : copy.parts) {
        if (part.unit.kind != scene_kind || part.files.empty()) continue;
        const auto key = scene_named(part.unit.name);
        if (!key) continue;
        keys.emplace(part.unit, *key);
        if (part.files.front().removed) undone.push_back(*key);
        else impl.restored.emplace(*key, part.files.front().bytes);
    }
    for (const auto& key : undone) {
        // A prefab whose making was undone: its file goes at the next save.
        auto& loaded = impl.scenes[key];
        loaded.scene = std::make_unique<scene::Scene>();
        loaded.missing = loaded.undone = true;
    }
    for (const auto& [unit, key] : keys) {
        if (scene(key)) continue;
        error = load_error(key);
        impl.restored.clear();
        (void)attach(project, content, why);
        return false;
    }
    for (const auto& [_, key] : keys) {
        if (key.prefab) impl.prefabs_edited.insert(key.prefab);
        changed(key);
    }
    impl.restored.clear();
    for (const auto& tie : copy.ties) {
        std::set<SceneKey> scenes;
        for (const auto& unit : tie)
            if (const auto it = keys.find(unit); it != keys.end()) scenes.insert(it->second);
        if (scenes.size() > 1) impl.ties.insert(std::move(scenes));
    }
    read_copies_near();
    for (const auto& part : copy.parts) {
        const auto* model = part.unit.kind == lamps_kind ? part.note.find("model") : nullptr;
        if (!model || part.files.empty()) continue;
        if (impl.lamps_of(model->string)) set_model_lights(model->string, formats::parse_shape_override(part.files.front().bytes).lights.value_or(std::vector<formats::ShapeLight>{}));
        else std::fprintf(stderr, "%s\n", trf("Autosave: the lamps of %s are not put back, the game does not have the model", model->string.c_str()).c_str());
    }
    ++revision_;
    return true;
}

// Prefabs (docs/scene.md, "Prefabs")

SceneKey World::prefab_scene(const std::string& path) {
    auto& impl = *impl_;
    const auto [it, fresh] = impl.prefab_numbers.try_emplace(scene::prefab_key(path), static_cast<std::uint32_t>(impl.prefab_paths.size() + 1));
    if (fresh) impl.prefab_paths.push_back(impl.spelled(path));
    SceneKey key;
    key.prefab = it->second;
    return key;
}

std::string World::prefab_path(const SceneKey& key) const {
    return key.prefab > 0 && key.prefab <= impl_->prefab_paths.size() ? impl_->prefab_paths[key.prefab - 1] : std::string();
}

std::optional<ObjectKey> World::prefab_copy(const ObjectKey& key) {
    const auto* object = find(key);
    const auto* copy = object ? scene::prefab_copy(*object) : nullptr;
    if (!copy) return std::nullopt;
    return ObjectKey{key.scene, copy->id()};
}

bool World::prefab_part(const ObjectKey& key) {
    const auto* object = find(key);
    return object && object->get<scene::PrefabPart>();
}

std::string World::prefab_problem(const std::string& path) {
    if (path.empty()) return tr("no prefab is given");
    const auto objects = prefab_objects(path);
    return objects->problems.empty() ? std::string() : prefab_words(objects->problems.front());
}

std::string World::prefab_unread(const std::string& path) {
    if (path.empty()) return tr("no prefab is given");
    using Kind = scene::PrefabProblem::Kind;
    for (const auto& problem : prefab_objects(path)->problems)
        if ((problem.kind == Kind::missing || problem.kind == Kind::broken) && scene::prefab_key(problem.prefab) == scene::prefab_key(path))
            return prefab_words(problem);
    return {};
}

std::shared_ptr<const scene::PrefabObjects> World::prefab_objects(const std::string& path) {
    auto& impl = *impl_;
    auto objects = impl.prefabs->get(path);
    // The parts of the copies in the prefabs' own scenes read for it: one
    // scene after another.
    if (impl.making_later || impl.parts_later.empty()) return objects;
    impl.making_later = true;
    const Impl::Raised raised{impl.making_later};
    while (!impl.parts_later.empty()) {
        const auto key = impl.parts_later.back();
        impl.parts_later.pop_back();
        auto* s = scene(key);
        std::vector<scene::Object*> copies;
        for (auto* object : s ? s->ordered() : std::vector<scene::Object*>())
            if (object->get<scene::Prefab>() && !object->get<scene::PrefabPart>()) copies.push_back(object);
        make_parts(key, copies);
    }
    return objects;
}

std::unique_ptr<scene::Scene> World::plain_objects(const std::span<const scene::Object* const> objects) {
    return scene::plain_objects(objects, [this](const std::string& path) { return prefab_objects(path); }, impl_->registry());
}

bool World::make_parts(const SceneKey& key, const std::span<scene::Object* const> copies) {
    auto& impl = *impl_;
    const auto get = [&](const std::string& path) { return prefab_objects(path); };
    std::vector<scene::Object*> made;
    std::size_t gone = 0;
    for (auto* copy : copies) {
        auto done = scene::expand_prefab(*copy, get, impl.registry());
        made.insert(made.end(), done.made.begin(), done.made.end());
        gone += done.gone;
    }
    if (made.empty() && gone == 0) return false;
    link_parts(key, made);
    for (auto* part : made) make_lamps(key, *part);
    if (auto it = impl.scenes.find(key); it != impl.scenes.end()) it->second.uids_valid = false;
    if (gone > 0) std::erase_if(choice_, [&](const ObjectKey& chosen) { return !find(chosen); });
    ++revision_;
    return true;
}

void World::link_parts(const SceneKey& key, const std::span<scene::Object* const> made) {
    if (!key.is_tile()) return;
    const bool fresh = std::any_of(made.begin(), made.end(), [&](const scene::Object* part) {
        const auto* link = part->get<scene::MstsLink>();
        return (part->get<assets::MstsObject>() || part->get<scene::Light>()) && (!link || link->tile_x != key.tile_x || link->tile_z != key.tile_z);
    });
    if (fresh) assets::link_prefab_parts(made.front()->scene(), key.tile_x, key.tile_z);
}

void World::make_parts(const std::span<const ObjectKey> copies) {
    auto& impl = *impl_;
    std::map<SceneKey, std::vector<scene::Object*>> by_scene;
    std::set<ObjectKey> seen;
    for (const auto& key : copies) {
        auto* object = find(key);
        if (!object || object->get<scene::PrefabPart>() || !seen.insert(key).second) continue;
        // One that is a copy, or was one a moment ago.
        const auto children = object->children();
        if (object->get<scene::Prefab>()
            || std::any_of(children.begin(), children.end(), [&](const scene::Object* child) {
                   const auto* part = child->get<scene::PrefabPart>();
                   return part && part->copy == object->id();
               }))
            by_scene[key.scene].push_back(object);
    }
    if (by_scene.empty()) return;
    for (const auto& [key, objects] : by_scene)
        if (make_parts(key, objects) && key.is_tile()) impl.pending.insert(key);
    show_open_prefab();
}

void World::keep_parts() {
    auto& impl = *impl_;
    const auto get = [&](const std::string& path) { return prefab_objects(path); };
    for (const auto& key : std::exchange(impl.parts_touched, {})) {
        auto* object = find(key);
        auto* part = object ? object->get<scene::PrefabPart>() : nullptr;
        if (!part) continue;
        // (One shown without what its copy has of its own says nothing of it.)
        if (!prefab_open_at(key) && scene::keep_part_changes(*object, get)) changed(key.scene);
        part->made = 0; // made again of what was kept
    }
}

void World::spell_prefabs() {
    for (const auto& [key, _] : impl_->before) {
        auto* object = find(key);
        auto* prefab = object && !object->get<scene::PrefabPart>() ? object->get<scene::Prefab>() : nullptr;
        if (!prefab || !scene::prefab_file(prefab->file.path)) continue;
        auto own = prefab_path(prefab_scene(prefab->file.path));
        if (own == prefab->file.path) continue;
        prefab->file.path = std::move(own);
        changed(key.scene);
    }
}

std::string World::prefab_refusal() {
    auto& impl = *impl_;
    // A copy put into a prefab, or another's now, is what can do it.
    std::set<std::uint32_t> with_copies;
    for (const auto& [key, _] : impl.before)
        if (const auto* object = key.scene.prefab ? find(key) : nullptr; object && object->get<scene::Prefab>()) with_copies.insert(key.scene.prefab);
    for (const auto number : with_copies) {
        const auto path = prefab_path({.prefab = number});
        impl.prefabs->changed(path);
        const auto& had = impl.step_prefabs[number];
        for (const auto& problem : prefab_objects(path)->problems) {
            if (!past_limits(problem) || std::any_of(had.begin(), had.end(), [&](const scene::PrefabProblem& p) {
                    return p.kind == problem.kind && p.prefab == problem.prefab && p.detail == problem.detail;
                }))
                continue;
            if (problem.kind == scene::PrefabProblem::Kind::loop && scene::prefab_key(problem.prefab) == scene::prefab_key(path))
                return trf("%s would be inside itself.", scene::prefab_name(path).c_str());
            return prefab_words(problem);
        }
    }
    return {};
}

void World::keep_places() {
    auto& impl = *impl_;
    std::map<std::uint32_t, std::vector<scene::ObjectId>> went; // by their prefab
    for (const auto& [key, state] : impl.before) {
        const auto* object = key.scene.prefab && !state.empty() ? find(key) : nullptr;
        if (!object) continue;
        const auto was = json5::parse(state);
        const auto* parent = was.ok() ? was.value->find("parent") : nullptr;
        if ((parent && parent->is_number() ? static_cast<scene::ObjectId>(parent->number) : 0) != (object->parent() ? object->parent()->id() : 0))
            went[key.scene.prefab].push_back(key.id);
    }
    if (went.empty()) return;
    // The copies near the camera too, read while the prefabs are as they were.
    for (const auto& [number, _] : went) impl.prefabs_edited.insert(number);
    read_copies_near();
    const auto before = *impl.prefabs;
    for (const auto& [number, _] : went) impl.prefabs->changed(prefab_path({.prefab = number}));
    // A prefab before those it is in: their copies are made of it. The tiles last.
    std::vector<std::pair<std::size_t, SceneKey>> scenes;
    for (const auto& [key, loaded] : impl.scenes)
        if (loaded.scene) scenes.emplace_back(key.prefab ? prefab_objects(prefab_path(key))->uses.size() : std::numeric_limits<std::size_t>::max(), key);
    std::sort(scenes.begin(), scenes.end());
    for (const auto& [_, key] : scenes) {
        bool any = false;
        for (auto* object : impl.scenes[key].scene->ordered()) {
            auto* prefab = object->get<scene::Prefab>();
            if (!prefab || object->get<scene::PrefabPart>() || prefab->unknown.empty()) continue;
            const auto had = before.made(prefab->file.path);
            if (!had) continue;
            for (const auto& [number, ids] : went) {
                scene::Prefab own;
                own.file = prefab->file;
                own.unknown = prefab->unknown;
                if (!scene::keep_part_places(own, *had, *prefab_objects(prefab->file.path), prefab_path({.prefab = number}), ids, impl.registry())) continue;
                touch({key, object->id()});
                prefab->unknown = std::move(own.unknown);
                any = true;
            }
        }
        if (!any) continue;
        changed(key);
        if (key.prefab) impl.prefabs->changed(prefab_path(key));
    }
}

void World::tie(const std::set<std::set<SceneKey>>& scenes) {
    impl_->ties.insert(scenes.begin(), scenes.end());
}

void World::refresh_copies(const std::set<std::uint32_t>& prefabs) {
    auto& impl = *impl_;
    if (prefabs.empty()) return;
    std::set<std::string> changed_ones;
    for (const auto number : prefabs) {
        const auto path = prefab_path({.prefab = number});
        impl.prefabs->changed(path);
        impl.prefabs_edited.insert(number);
        changed_ones.insert(scene::prefab_key(path));
    }
    read_copies_near();
    // A copy of one of them, or of one they are in.
    std::map<std::string, bool> concerned;
    const auto follows = [&](const std::string& path) {
        const auto [it, fresh] = concerned.try_emplace(scene::prefab_key(path), false);
        if (fresh)
            for (const auto& used : prefab_objects(path)->uses)
                if (changed_ones.contains(scene::prefab_key(used))) it->second = true;
        return it->second;
    };
    remake_copies(follows);
}

void World::remake_copies(const std::function<bool(const std::string&)>& of) {
    auto& impl = *impl_;
    for (auto& [key, loaded] : impl.scenes) {
        if (!loaded.scene) continue;
        std::vector<scene::Object*> copies;
        for (auto* object : loaded.scene->ordered())
            if (const auto* prefab = object->get<scene::Prefab>(); prefab && !object->get<scene::PrefabPart>() && of(prefab->file.path)) copies.push_back(object);
        if (!copies.empty() && make_parts(key, copies) && key.is_tile()) impl.pending.insert(key);
    }
    show_open_prefab();
}

// A prefab keeps its number (the undo's steps know it by that), its path
// changes.
void World::follow_moved_prefabs(const std::function<std::string(const std::string&)>& file) {
    auto& impl = *impl_;
    if (impl.prefab_paths.empty()) return;
    std::set<std::uint32_t> moved;
    for (const auto& [_, number] : impl.prefab_numbers) {
        auto& path = impl.prefab_paths[number - 1];
        const auto now = file(path);
        if (now == path) continue;
        path = impl.spelled(now);
        moved.insert(number);
    }
    // One looked for in vain may be there now. One whose making was undone
    // after a save had its file still: it is wanted, and is as the file has it.
    std::erase_if(impl.scenes, [&](const auto& item) {
        const auto& [key, loaded] = item;
        return key.prefab && (loaded.undone ? moved.contains(key.prefab) : !loaded.dirty && (loaded.missing || !loaded.scene));
    });
    // Two of one name (one of them is gone): the file is the one's that went
    // there, or that is there.
    const auto rank = [&](const std::uint32_t number) {
        const auto it = impl.scenes.find(SceneKey{.prefab = number});
        return moved.contains(number) ? 0 : it == impl.scenes.end() || !it->second.missing ? 1 : 2;
    };
    impl.prefab_numbers.clear();
    for (std::uint32_t number = 1; number <= impl.prefab_paths.size(); ++number) {
        const auto [it, fresh] = impl.prefab_numbers.try_emplace(scene::prefab_key(impl.prefab_paths[number - 1]), number);
        if (!fresh && rank(number) < rank(it->second)) it->second = number;
    }
    impl.prefabs->clear();
    // The editor's own copies name them too (rename_in_scene leaves parts).
    for (const auto& open : impl.open)
        if (auto* anchor = open.own ? find(open.anchor) : nullptr) anchor->get<scene::Prefab>()->file.path = prefab_path(open.scene);
    remake_copies([](const std::string&) { return true; });
}

void World::set_view(const std::int32_t tile_x, const std::int32_t tile_z) {
    auto& impl = *impl_;
    if (impl.view == std::pair{tile_x, tile_z}) return;
    impl.view = {tile_x, tile_z};
    read_copies_near();
    read_blocks_near();
}

// The tiles near the camera whose blocks the game shows as the build's
// models: read, so that each block is one to choose.
void World::read_blocks_near() {
    auto& impl = *impl_;
    if (!impl.content || !impl.view) return;
    constexpr std::int32_t near_tiles = 2;
    for (const auto& [x, z] : impl.content->block_tiles())
        if (std::abs(x - impl.view->first) <= near_tiles && std::abs(z - impl.view->second) <= near_tiles) static_cast<void>(scene(SceneKey::tile(x, z)));
}

// The tiles the game shows near the camera have a changed prefab's copies as
// they were built: their scenes read, the copies follow (at most a look into
// each tile's file, once).
void World::read_copies_near() {
    auto& impl = *impl_;
    constexpr std::int32_t near_tiles = 2;
    if (!impl.project || impl.prefabs_edited.empty()) return;
    const auto view = impl.view.value_or(std::pair{0, 0});
    for (auto z = view.second - near_tiles; z <= view.second + near_tiles; ++z)
        for (auto x = view.first - near_tiles; x <= view.first + near_tiles; ++x) {
            const auto key = SceneKey::tile(x, z);
            if (!impl.listed.contains(key) || impl.scenes.contains(key) || !impl.looked_for_copies.insert(key).second) continue;
            std::ifstream input(file_of(key), std::ios::binary);
            const std::string text((std::istreambuf_iterator<char>(input)), {});
            if (text.find("prefab.json5") == std::string::npos) continue;
            if (scene(key)) impl.pending.insert(key);
        }
}

std::optional<ObjectKey> World::create_prefab_copy(const std::string& path, const RoutePose& at, const std::string& name, std::string& error,
                                                   const bool commit_now) {
    auto& impl = *impl_;
    // One that was not there may be now.
    const auto prefab = prefab_scene(path);
    if (const auto it = impl.scenes.find(prefab); it != impl.scenes.end() && it->second.missing && !it->second.undone && !it->second.dirty) {
        impl.scenes.erase(it);
        impl.prefabs->changed(path);
    }
    if (error = prefab_problem(path); !error.empty()) return std::nullopt;
    const auto open = open_prefab();
    if (open) {
        const auto inside = scene::prefab_key(prefab_path(*open));
        for (const auto& used : prefab_objects(path)->uses)
            if (scene::prefab_key(used) == inside) {
                error = trf("%s is open and would be inside itself.", scene::prefab_name(prefab_path(*open)).c_str());
                return std::nullopt;
            }
    }
    const auto key = open.value_or(SceneKey::tile(at.tile_x, at.tile_z));
    auto* s = scene(key);
    if (!s) {
        error = load_error(key);
        return std::nullopt;
    }
    auto& object = s->create(name);
    ObjectKey made{key, object.id()};
    touch(made);
    impl.before.back().second.clear();
    set_route_pose(made, at);
    object.add<scene::Prefab>().file.path = prefab_path(prefab);
    make_parts(std::span(&made, 1));
    changed(key);
    if (!commit_now) return made;
    commit(tr("Place a prefab"));
    if (error = take_refusal(); !error.empty()) return std::nullopt;
    if (const auto it = moved_.find(made); it != moved_.end()) made = it->second;
    choose(std::span(&made, 1));
    return made;
}

std::optional<ObjectKey> World::make_prefab(const std::span<const ObjectKey> keys, const std::string& path, std::string& error) {
    auto& impl = *impl_;
    if (!impl.project || stepping()) return std::nullopt;
    // What goes into it: objects of the tiles (or of the prefab open).
    std::vector<ObjectKey> members;
    for (const auto& key : keys) {
        const auto* object = find(key);
        if (!object || object->get<scene::ModelLamp>()) continue;
        bool with_parent = false;
        for (const scene::Object* up = object->parent(); up; up = up->parent())
            if (std::find(keys.begin(), keys.end(), ObjectKey{key.scene, up->id()}) != keys.end()) with_parent = true;
        if (with_parent) continue;
        const auto who = label(*object);
        if (object->get<scene::PrefabPart>()) {
            error = trf("%s is a part of a prefab's copy: choose the whole copy.", who.c_str());
            return std::nullopt;
        }
        if (key.scene.route || tied(key)) {
            error = trf("%s is on the track: a prefab does not hold such objects yet.", who.c_str());
            return std::nullopt;
        }
        if (const auto why = why_fixed(key); !why.empty()) {
            error = who + ": " + why;
            return std::nullopt;
        }
        members.push_back(key);
    }
    if (members.empty()) {
        error = tr("Nothing is chosen.");
        return std::nullopt;
    }
    const auto prefab = prefab_scene(path);
    impl.prefab_paths[prefab.prefab - 1] = impl.spelled(path); // (a scene may have asked for it in vain)
    const auto file = file_of(prefab);
    std::error_code ec;
    if (file.empty()) {
        error = trf("%s: not a prefab's name", path.c_str());
        return std::nullopt;
    }
    auto* into = scene(prefab);
    if (fs::exists(file, ec) || !into || into->size() > 0) {
        error = trf("%s is there already: give another name.", prefab_path(prefab).c_str());
        return std::nullopt;
    }
    // Its origin on the route.
    std::vector<RoutePose> poses;
    for (const auto& key : members) {
        const auto pose = route_pose(key);
        if (!pose) {
            error = tr("Open the prefab first: its objects have no place on the route.");
            return std::nullopt;
        }
        poses.push_back(*pose);
    }
    RoutePose origin = poses.front();
    const auto in_first = [&](const RoutePose& pose) {
        return pose.position + glm::dvec3((pose.tile_x - origin.tile_x) * tile_size, 0.0, (pose.tile_z - origin.tile_z) * tile_size);
    };
    if (poses.size() > 1) {
        auto low = in_first(poses.front()), high = low;
        for (const auto& pose : poses) {
            low = glm::min(low, in_first(pose));
            high = glm::max(high, in_first(pose));
        }
        origin.position = {(low.x + high.x) * 0.5, low.y, (low.z + high.z) * 0.5};
        // Upright, turned as the last chosen.
        const auto ahead = poses.back().rotation * glm::vec3{0.0f, 0.0f, 1.0f};
        origin.rotation = std::hypot(ahead.x, ahead.z) > 1e-4f ? glm::angleAxis(std::atan2(ahead.x, ahead.z), glm::vec3{0.0f, 1.0f, 0.0f})
                                                               : glm::identity<glm::quat>();
    }
    origin.scale = glm::vec3(1.0f);
    const scene::Pose base{origin.position, origin.rotation, origin.scale};
    // One under something switched off is off in the prefab, and the copy goes
    // where the first that is not was: as much is seen of them as before. All
    // of them so: it is off with what is above it, they stay as they are.
    const auto under_off = [&](const ObjectKey& key) {
        const auto* up = find(key)->parent();
        return up && !up->active_in_hierarchy();
    };
    const auto on = std::find_if_not(members.begin(), members.end(), under_off);
    const auto& stood = on == members.end() ? members.front() : *on;
    // The objects into it, the same ids; the copy where the first was.
    const auto from = stood.scene;
    auto* first = find(stood);
    auto* parent = first->parent();
    const auto index = first->index();
    auto& made_there = impl.scenes[prefab];
    made_there.missing = made_there.undone = false;
    for (std::size_t i = 0; i < members.size(); ++i) {
        const auto made = copy_tree(members[i], prefab);
        if (made.empty()) continue;
        for (auto* object : made)
            if (const auto* link = object->get<scene::MstsLink>()) object->remove(*link);
        // (To a hundredth of a millimetre: a route's metres and turns leave
        // dust in the last digits.)
        auto pose = pose_in(base, {in_first(poses[i]), poses[i].rotation, poses[i].scale});
        pose.position = glm::round(pose.position * 1e5) / 1e5 + 0.0; // (no -0)
        auto& turn = pose.rotation;
        const float sign = turn.w < 0.0f ? -1.0f : 1.0f;
        for (auto* part : {&turn.x, &turn.y, &turn.z, &turn.w}) *part = std::abs(*part) < 1e-6f ? 0.0f : *part * sign;
        scene::set_world_pose(*made.front(), pose);
        if (on != members.end() && under_off(members[i])) made.front()->active = false;
    }
    changed(prefab);
    auto& copy = scene(from)->create({}, parent);
    scene(from)->set_parent(copy, parent, index);
    ObjectKey copy_key{from, copy.id()};
    touch(copy_key);
    impl.before.back().second.clear();
    set_route_pose(copy_key, origin);
    copy.add<scene::Prefab>().file.path = prefab_path(prefab);
    for (const auto& key : members) touch_tree(key); // (their order kept for the undo)
    for (const auto& key : members) {
        auto* object = find(key);
        object->scene().destroy(*object);
        changed(key.scene);
    }
    // Its file at once: the Assets window has it. Undone, it goes again,
    // unless a scene saved since may name it (then the next save does it).
    const auto text = scene::save_scene(*into);
    fs::create_directories(file.parent_path(), ec);
    if (!project::write_file_text(file, text)) {
        error = trf("%s: cannot be written", utf8(file).c_str());
        cancel();
        impl.scenes.erase(prefab);
        impl.prefabs->changed(path);
        return std::nullopt;
    }
    add_to_step(
        [this, prefab, file, saves = impl.saves] {
            auto& loaded = impl_->scenes[prefab];
            loaded.missing = loaded.undone = true;
            impl_->prefabs->changed(prefab_path(prefab));
            // (Held by another program all the while: the next save does it.)
            if (impl_->saves != saves || !project::remove_file(file)) return;
            loaded.dirty = false;
        },
        [this, prefab, file, text] {
            auto& loaded = impl_->scenes[prefab];
            loaded.missing = loaded.undone = false;
            std::error_code error_code;
            if (!fs::exists(file, error_code)) (void)project::write_file_text(file, text);
        },
        text.size());
    commit(tr("Make a prefab"));
    if (error = take_refusal(); !error.empty()) {
        impl.scenes.erase(prefab);
        impl.prefabs->changed(path);
        return std::nullopt;
    }
    impl.scenes[prefab].dirty = false;
    if (const auto it = moved_.find(copy_key); it != moved_.end()) copy_key = it->second;
    choose(std::span(&copy_key, 1));
    return copy_key;
}

std::vector<scene::PrefabOverride> World::prefab_changes(const ObjectKey& copy) {
    const auto* object = find(copy);
    const auto* prefab = object && !object->get<scene::PrefabPart>() ? object->get<scene::Prefab>() : nullptr;
    if (!prefab) return {};
    auto out = scene::overrides_of(*prefab);
    std::erase_if(out, [](const scene::PrefabOverride& change) { return change.kept || change.component == "EditorState"; });
    return out;
}

std::vector<ObjectKey> World::prefab_additions(const ObjectKey& copy) {
    std::vector<ObjectKey> out;
    const auto* object = find(copy);
    if (!object || object->get<scene::PrefabPart>() || !object->get<scene::Prefab>()) return out;
    for (const auto* child : object->children())
        if (!scene::derived(*child)) out.push_back({copy.scene, child->id()});
    return out;
}

bool World::take_apart(const std::span<const ObjectKey> copies) {
    auto& impl = *impl_;
    if (stepping()) return false;
    std::vector<ObjectKey> done;
    for (const auto& key : copies) {
        auto* copy = find(key);
        const auto* prefab = copy && !copy->get<scene::PrefabPart>() ? copy->get<scene::Prefab>() : nullptr;
        if (!prefab || !why_fixed(key).empty()) continue;
        std::vector<const scene::Object*> parts;
        for (const auto* child : copy->children())
            if (child->get<scene::PrefabPart>()) parts.push_back(child);
        if (parts.empty()) continue; // (its prefab is missing: nothing to make them of)
        touch(key);
        const auto plain = plain_objects(parts);
        const std::vector<const scene::Object*> roots(plain->roots().begin(), plain->roots().end());
        const auto made = scene::paste_objects(copy->scene(), scene::objects_to_json5(roots), impl.registry(), copy);
        // Under it as the parts were (these go with the prefab: make_parts).
        for (std::size_t i = 0; i < made.roots.size() && i < parts.size(); ++i) {
            const auto& was = parts[i]->transform();
            auto& now = made.roots[i]->transform();
            now.position = was.position;
            now.rotation = was.rotation;
            now.scale = was.scale;
        }
        if (copy->name.empty()) copy->name = scene::prefab_name(prefab->file.path);
        copy->remove(*prefab);
        fix_links(key.scene, made.all);
        for (const auto* object : made.all) {
            touch({key.scene, object->id()});
            impl.before.back().second.clear(); // there was none
        }
        changed(key.scene);
        done.push_back(key);
    }
    if (done.empty()) return false;
    commit(tr("Take apart into objects"));
    choose(done);
    return true;
}

bool World::apply_to_prefab(const ObjectKey& copy, std::string& error) {
    auto& impl = *impl_;
    auto* object = find(copy);
    auto* prefab = object && !object->get<scene::PrefabPart>() ? object->get<scene::Prefab>() : nullptr;
    if (!prefab || stepping()) return false;
    if (error = prefab_unread(prefab->file.path); !error.empty()) return false;
    const auto added = prefab_additions(copy);
    if (prefab_changes(copy).empty() && added.empty()) return false;
    const auto key = prefab_scene(prefab->file.path);
    auto* into = scene(key);
    touch(copy);
    const auto left = scene::apply_to_prefab(*into, scene::overrides_of(*prefab), impl.registry(), [&](scene::Object& changing) { touch({key, changing.id()}); });
    scene::set_overrides(*prefab, left);
    // What stands under the copy stands in the prefab as far from its origin
    // (but for a copy of the prefab itself).
    for (const auto& child : added) touch_tree(child);
    for (const auto& child : added) {
        auto* object_added = find(child);
        const scene::Object* one[]{object_added};
        if (tied(child) || has_copy_of(one, prefab_path(key))) continue;
        const auto made = copy_tree(child, key);
        fix_links(key, made);
        if (!made.empty()) object_added->scene().destroy(*object_added);
    }
    changed(copy.scene);
    changed(key);
    commit(tr("Apply to the prefab"));
    error = take_refusal();
    return error.empty();
}

bool World::has_copy_of(const std::span<const scene::Object* const> objects, const std::string& prefab) {
    const auto wanted = scene::prefab_key(prefab);
    std::vector<const scene::Object*> stack(objects.begin(), objects.end());
    while (!stack.empty()) {
        const auto* object = stack.back();
        stack.pop_back();
        if (const auto* copy = object->get<scene::Prefab>())
            for (const auto& used : prefab_objects(copy->file.path)->uses)
                if (scene::prefab_key(used) == wanted) return true;
        stack.insert(stack.end(), object->children().begin(), object->children().end());
    }
    return false;
}

bool World::revert_to_prefab(const std::span<const ObjectKey> copies) {
    bool any = false;
    for (const auto& key : copies) {
        if (prefab_changes(key).empty()) continue;
        auto* prefab = find(key)->get<scene::Prefab>();
        touch(key);
        auto left = scene::overrides_of(*prefab);
        std::erase_if(left, [](const scene::PrefabOverride& change) { return !change.kept && change.component != "EditorState"; });
        scene::set_overrides(*prefab, left);
        changed(key.scene);
        any = true;
    }
    if (any) commit(tr("Revert to the prefab"));
    return any;
}

bool World::revert_to_prefab(const ObjectKey& copy, const std::span<const scene::PrefabOverride> changes) {
    auto* object = find(copy);
    auto* prefab = object && !object->get<scene::PrefabPart>() ? object->get<scene::Prefab>() : nullptr;
    if (!prefab || stepping()) return false;
    auto left = scene::overrides_of(*prefab);
    const auto had = left.size();
    std::erase_if(left, [&](const scene::PrefabOverride& o) {
        return !o.kept && std::any_of(changes.begin(), changes.end(), [&](const scene::PrefabOverride& change) {
            return o.object == change.object && o.component == change.component && o.field == change.field;
        });
    });
    if (left.size() == had) return false;
    touch(copy);
    scene::set_overrides(*prefab, left);
    changed(copy.scene);
    commit(tr("Revert to the prefab"));
    return true;
}

// A prefab open for editing

std::optional<SceneKey> World::open_prefab() const {
    if (impl_->open.empty()) return std::nullopt;
    return impl_->open.back().scene;
}

std::vector<SceneKey> World::open_prefabs() const {
    std::vector<SceneKey> out;
    for (const auto& open : impl_->open) out.push_back(open.scene);
    return out;
}

std::optional<RoutePose> World::open_prefab_place() {
    if (impl_->open.empty()) return std::nullopt;
    return route_pose(ObjectKey(impl_->open.back().anchor));
}

std::optional<ObjectKey> World::open_prefab_copy() const {
    if (impl_->open.empty()) return std::nullopt;
    return impl_->open.back().anchor;
}

bool World::open_prefab(const std::string& path, const std::optional<ObjectKey>& copy, const std::optional<RoutePose>& at, std::string& error) {
    auto& impl = *impl_;
    if (!impl.project) return false;
    if (stepping()) {
        error = tr("an edit is under way: finish or cancel it");
        return false;
    }
    if (error = prefab_unread(path); !error.empty()) return false;
    const auto key = prefab_scene(path);
    if (impl.opened(key)) {
        // Open already: those opened from it closed.
        while (impl.open.back().scene != key) close_prefab();
        return true;
    }
    Impl::OpenPrefab open{.scene = key, .anchor = {}, .own = false};
    // Where the copy stands: in a tile's scene (one inside the prefab open
    // now: the part standing for it there).
    const auto* object = copy ? (copy->scene.prefab ? shown_part(*copy) : find(*copy)) : nullptr;
    const auto* prefab = object ? object->get<scene::Prefab>() : nullptr;
    if (prefab && scene::prefab_key(prefab->file.path) == scene::prefab_key(path)) {
        open.anchor = {copy->scene.prefab ? impl.opened(copy->scene)->anchor.scene : copy->scene, object->id()};
    } else if (at) {
        const auto tile = SceneKey::tile(at->tile_x, at->tile_z);
        auto* s = scene(tile);
        if (!s) {
            error = load_error(tile);
            return false;
        }
        // The editor's own copy: a part of itself, so it is never written.
        auto& own = s->create({});
        own.transform().position = at->position;
        own.transform().rotation = at->rotation;
        own.add<scene::Prefab>().file.path = prefab_path(key);
        auto& part = own.add<scene::PrefabPart>();
        part.copy = own.id();
        part.made = 1;
        open.anchor = {tile, own.id()};
        open.own = true;
        impl.pending.insert(tile);
    } else {
        error = tr("Look at the ground: the prefab is shown there.");
        return false;
    }
    impl.open.push_back(open);
    choose_none();
    show_open_prefab();
    ++revision_;
    return true;
}

bool World::prefab_open_at(const ObjectKey& key) {
    if (impl_->open.empty() || !key.scene.is_tile()) return false;
    const auto* object = find(key);
    const auto* copy = object ? scene::prefab_copy(*object) : nullptr;
    return copy && std::any_of(impl_->open.begin(), impl_->open.end(), [&](const Impl::OpenPrefab& open) {
        const auto* anchor = open.anchor.scene == key.scene ? find(open.anchor) : nullptr;
        return anchor && scene::prefab_copy(*anchor) == copy;
    });
}

void World::close_prefab() {
    auto& impl = *impl_;
    if (impl.open.empty()) return;
    if (stepping()) cancel();
    if (impl.open.empty()) return;
    const auto open = impl.open.back();
    impl.open.pop_back();
    choice_.clear();
    if (auto* anchor = find(open.anchor)) {
        if (open.own) {
            anchor->scene().destroy(*anchor);
            impl.scenes[open.anchor.scene].uids_valid = false;
        } else if (auto* copy = scene::prefab_copy(*anchor)) {
            // As its overrides have it again.
            scene::Object* one[]{copy};
            make_parts(open.anchor.scene, one);
        }
        impl.pending.insert(open.anchor.scene);
    }
    show_open_prefab();
    if (!open.own)
        if (const auto chosen = impl.open.empty() ? prefab_copy(open.anchor) : open_object(open.anchor)) choose(std::span(&*chosen, 1));
    ++revision_;
}

// The open prefab's object as the picture has it: the part it is of the copy
// the prefab is open at.
scene::Object* World::shown_part(const ObjectKey& in_prefab) {
    const auto* open = impl_->opened(in_prefab.scene);
    auto* anchor = open ? find(open->anchor) : nullptr;
    auto* copy = anchor ? scene::prefab_copy(*anchor) : nullptr;
    const auto* object = find(in_prefab);
    if (!copy || !object) return nullptr;
    std::vector<scene::ObjectId> path;
    if (const auto* part = anchor->get<scene::PrefabPart>()) path = part->object;
    if (const auto* part = object->get<scene::PrefabPart>()) {
        path.push_back(part->copy);
        path.insert(path.end(), part->object.begin(), part->object.end());
    } else {
        path.push_back(object->id());
    }
    return scene::prefab_part(*copy, path);
}

// And back: the open prefab's object a tile's part is made of (none: it is
// not of the copy the prefab is open at).
std::optional<ObjectKey> World::open_object(const ObjectKey& in_tile) {
    if (impl_->open.empty()) return std::nullopt;
    const auto& open = impl_->open.back();
    if (open.anchor.scene != in_tile.scene) return std::nullopt;
    const auto* anchor = find(open.anchor);
    const auto* copy = anchor ? scene::prefab_copy(*anchor) : nullptr;
    const auto* object = find(in_tile);
    const auto* part = object ? object->get<scene::PrefabPart>() : nullptr;
    if (!copy || !part || part->copy != copy->id()) return std::nullopt;
    std::vector<scene::ObjectId> path;
    if (const auto* above = anchor->get<scene::PrefabPart>()) path = above->object;
    if (part->object.size() <= path.size() || !std::equal(path.begin(), path.end(), part->object.begin())) return std::nullopt;
    const std::vector<scene::ObjectId> inside(part->object.begin() + static_cast<std::ptrdiff_t>(path.size()), part->object.end());
    auto* s = scene(open.scene);
    auto* first = s ? s->find(inside.front()) : nullptr;
    if (!first) return std::nullopt;
    if (inside.size() == 1) return ObjectKey{open.scene, first->id()};
    const auto* deeper = scene::prefab_part(*first, {inside.begin() + 1, inside.end()});
    if (!deeper) return std::nullopt;
    return ObjectKey{open.scene, deeper->id()};
}

bool World::take_prefab_edits() {
    auto& impl = *impl_;
    bool any = false;
    for (auto it = impl.pending.begin(); it != impl.pending.end();) {
        if (!it->prefab) {
            ++it;
            continue;
        }
        impl.prefabs->changed(prefab_path(*it));
        it = impl.pending.erase(it);
        any = true;
    }
    return any;
}

// (During a drag only this copy follows at once, the others at the step's
// end: refresh_copies.)
void World::show_open_prefab() {
    auto& impl = *impl_;
    // One whose copy is gone (undone): closed, with those opened from it.
    for (std::size_t i = 0; i < impl.open.size(); ++i) {
        const auto* anchor = find(impl.open[i].anchor);
        const auto* prefab = anchor ? anchor->get<scene::Prefab>() : nullptr;
        if (prefab && scene::prefab_key(prefab->file.path) == scene::prefab_key(prefab_path(impl.open[i].scene))) continue;
        std::erase_if(choice_, [&](const ObjectKey& key) { return key.scene.prefab != 0; });
        impl.open.resize(i);
        ++revision_;
        break;
    }
    if (impl.open.empty()) return;
    const auto& open = impl.open.back();
    auto* anchor = find(open.anchor);
    auto* copy = scene::prefab_copy(*anchor);
    if (!copy) return;
    scene::Object* one[]{copy};
    bool any = make_parts(open.anchor.scene, one);
    // What this copy (or the prefab it is in) has otherwise is not the
    // prefab's: shown without it.
    std::vector<scene::ObjectId> path;
    anchor = find(open.anchor);
    if (!anchor) return;
    if (const auto* part = anchor->get<scene::PrefabPart>()) path = part->object;
    const auto depth = path.size();
    std::vector<scene::Object*> made;
    const auto as_it_is = prefab_objects(prefab_path(open.scene));
    for (const auto& part : as_it_is->parts) {
        path.resize(depth);
        path.insert(path.end(), part.object.begin(), part.object.end());
        auto* shown = scene::prefab_part(*copy, path);
        const auto* mark = shown ? shown->get<scene::PrefabPart>() : nullptr;
        if (!mark || mark->made == part.hash) continue;
        scene::set_part(*shown, part.state, *copy, path, part.hash, impl.registry());
        made.push_back(shown);
    }
    if (!made.empty()) {
        link_parts(open.anchor.scene, made);
        for (auto* part : made) make_lamps(open.anchor.scene, *part);
        any = true;
    }
    if (!any) return;
    impl.scenes[open.anchor.scene].uids_valid = false;
    if (impl.before.empty()) impl.pending.insert(open.anchor.scene);
    else impl.partly.try_emplace(open.anchor.scene);
    ++revision_;
}

} // namespace openrts::editor
