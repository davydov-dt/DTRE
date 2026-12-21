#include <openrts/editor/world.hpp>

#include <openrts/assets/route_content.hpp>
#include <openrts/assets/world_scene.hpp>
#include <openrts/core/json5.hpp>
#include <openrts/core/virtual_path.hpp>
#include <openrts/formats/shape_override.hpp>
#include <openrts/project/build.hpp>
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
#include <openrts/track/placements.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <fstream>
#include <iterator>
#include <system_error>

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

struct World::Impl {
    struct Loaded {
        std::unique_ptr<scene::Scene> scene;
        std::string error;
        bool dirty = false;
        // UiD → object, for the streamer's instances (made when asked).
        std::map<std::uint32_t, scene::ObjectId> uids;
        bool uids_valid = false;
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
    // The objects on the track touched in the open step, as they were.
    std::map<ObjectKey, AttachedBefore> attached_before;
    std::set<SceneKey> pending; // changed since the last flush
    // What the game has of the tiles the editor changed: their placements
    // by UiD (the live tiles').
    std::map<std::pair<std::int32_t, std::int32_t>, std::map<std::uint32_t, formats::WorldObjectPlacement>> emitted;
    std::vector<PlacementChange> changes;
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

World::World() : impl_(std::make_unique<Impl>()) {}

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
    impl.pending.clear();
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
        if (!impl_->listed.contains(key)) out.push_back(key);
    std::sort(out.begin(), out.end(), [](const SceneKey& a, const SceneKey& b) {
        const auto rank = [](const SceneKey& k) { return k.route ? (k.track ? 1 : 0) : 2; };
        if (rank(a) != rank(b)) return rank(a) < rank(b);
        return std::pair{a.tile_x, a.tile_z} < std::pair{b.tile_x, b.tile_z};
    });
    return out;
}

fs::path World::file_of(const SceneKey& key) const {
    if (!impl_->project) return {};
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
    std::ifstream input(file, std::ios::binary);
    if (!input) {
        // No file: an empty scene (a tile the editor is the first to fill).
        loaded.scene = std::make_unique<scene::Scene>();
        return loaded.scene.get();
    }
    const std::string text((std::istreambuf_iterator<char>(input)), {});
    auto result = scene::load_scene(text, impl.registry());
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
    if (!key.route)
        for (const auto* object : loaded.scene->ordered())
            if (const auto* state = object->get<scene::EditorState>(); state && state->hidden) {
                impl.pending.insert(key);
                break;
            }
    // The models' lamps as their children.
    for (auto* object : loaded.scene->ordered()) make_lamps(key, *object);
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
    return ObjectKey{key, it->second};
}

std::optional<GameRef> World::game_ref(const ObjectKey& key) {
    const auto* object = find(key);
    if (!object) return std::nullopt;
    if (key.scene.track) {
        flush();
        if (const auto it = impl_->track_refs.find(key.id); it != impl_->track_refs.end()) return it->second;
        return std::nullopt;
    }
    if (key.scene.route || !object->get<assets::MstsObject>()) return std::nullopt;
    if (const auto* link = object->get<scene::MstsLink>()) return GameRef{link->tile_x, link->tile_z, link->uid};
    return std::nullopt;
}

std::string World::label(const scene::Object& object) {
    if (!object.name.empty()) return object.name;
    if (const auto* model = object.get<scene::Model>(); model && !model->file.path.empty()) {
        const auto& path = model->file.path;
        const auto slash = path.find_last_of("/\\");
        return slash == std::string::npos ? path : path.substr(slash + 1);
    }
    return "#" + std::to_string(object.id());
}

std::string World::why_fixed(const ObjectKey& key) {
    auto* object = find(key);
    if (!object) return tr("not found");
    if (key.scene.route && !key.scene.track) return {};
    for (const scene::Object* up = object; up; up = up->parent())
        if (const auto* state = up->get<scene::EditorState>(); state && state->locked) return tr("locked");
    if (key.scene.track) return {};
    if (scene::derived(*object)) {
        const auto* model = object->parent() ? object->parent()->get<scene::Model>() : nullptr;
        const auto* entry = model ? impl_->lamps_of(model->file.path) : nullptr;
        if (!entry) return tr("a lamp of a model the game did not find");
        if (!impl_->editable(*entry))
            return trf("a lamp of %s, a model outside the project: its lamps are edited in the window Model: lamps and materials", entry->source->shape.c_str());
        return {};
    }
    for (const auto* o : object->scene().ordered()) {
        // Itself or one under it.
        bool under = false;
        for (const scene::Object* up = o; up; up = up->parent())
            if (up == object) under = true;
        if (!under) continue;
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
    // The track objects the step changed: the objects on them follow.
    std::set<scene::ObjectId> tracks;
    for (const auto& [key, state] : impl.before) {
        if (!key.scene.track) continue;
        const auto* object = find(key);
        if (object && track::is_track_object(*object) && state_of(object) != state) tracks.insert(key.id);
    }
    if (tracks.empty()) return;
    auto* s = scene(SceneKey::track_scene());
    if (!s) return;
    for (auto* object : s->ordered()) {
        const auto* a = object->get<track::TrackAttachment>();
        if (!a || done.contains(object->id()) || !tracks.contains(a->track.id)) continue;
        const ObjectKey key{SceneKey::track_scene(), object->id()};
        touch(key);
        impl.attached_before.erase(key);
        if (track::follow_track(*object, impl.pieces)) changed(key.scene);
    }
}

void World::set_lamps(std::function<std::optional<LampSource>(const std::string& model_file)> source,
                      std::function<void(const std::string& shape, const std::vector<formats::ShapeLight>& lights)> sink) {
    impl_->lamp_source = std::move(source);
    impl_->lamp_sink = std::move(sink);
}

bool World::model_lamp(const ObjectKey& key) {
    const auto* object = find(key);
    return object && scene::derived(*object);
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
    if (scene::derived(object)) return;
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
    if (const auto* object = find(key); object && scene::derived(*object)) {
        if (const auto* model = object->parent() ? object->parent()->get<scene::Model>() : nullptr)
            if (const auto* entry = impl.lamps_of(model->file.path)) impl.lamps_before.try_emplace(core::fold_case(model->file.path), entry->lights);
        if (const auto it = impl.scenes.find(key.scene); it != impl.scenes.end() && !it->second.dirty) impl.lamp_clean.insert(key.scene);
        impl.lamps_touched.insert(key);
        return;
    }
    if (!impl.touched.insert(key).second) return;
    const auto* object = find(key);
    impl.before.emplace_back(key, state_of(object));
    if (const auto* a = object && key.scene.track ? object->get<track::TrackAttachment>() : nullptr)
        impl.attached_before.emplace(key,
                                     AttachedBefore{object->transform().position, object->transform().rotation, attachment_text(*a), track::spot_of(*a)});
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
    impl.pending.insert(scene_key);
    if (scene_key.track) {
        track_changed_ = true;
        ++track_revision_;
    }
    if (auto it = impl.scenes.find(scene_key); it != impl.scenes.end()) {
        it->second.dirty = true;
        it->second.uids_valid = false;
    }
    ++revision_;
}

bool World::stepping() const noexcept { return !impl_->before.empty() || !impl_->extras.empty(); }

void World::add_to_step(std::function<void()> undo, std::function<void()> redo, const std::size_t bytes) {
    impl_->extras.push_back({std::move(undo), std::move(redo), bytes});
}

bool World::commit(const std::string& name) {
    auto& impl = *impl_;
    moved_.clear();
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
    follow_track_edits();
    rehome_roots();
    // A placement made in this step without its link (a light, a component
    // added): its UiD in its tile.
    for (const auto& [key, _] : std::vector(impl.before)) {
        if (key.scene.route) continue;
        auto* object = find(key);
        if (!object || object->get<scene::MstsLink>() || (!object->get<assets::MstsObject>() && !object->get<scene::Light>())) continue;
        scene::Object* one[]{object};
        fix_links(key.scene, one);
    }
    std::vector<std::pair<ObjectKey, std::string>> before = std::move(impl.before), after;
    impl.before.clear();
    impl.touched.clear();
    bool any = false;
    std::size_t bytes = 0;
    after.reserve(before.size());
    // The models placed or changed in it: their lamps.
    for (const auto& [key, state] : before) {
        const auto there = moved_.contains(key) ? moved_.at(key) : key;
        if (auto* object = find(there)) make_lamps(there.scene, *object);
    }
    for (const auto& [key, state] : before) {
        auto now = state_of(find(key));
        any = any || now != state;
        bytes += state.size() + now.size() + 64;
        after.emplace_back(key, std::move(now));
    }
    if (!any && lamp_steps.empty() && extras->empty()) return false;
    for (const auto& [model, was, now] : lamp_steps) bytes += (was.size() + now.size()) * sizeof(formats::ShapeLight) + 64;
    for (const auto& extra : *extras) bytes += extra.bytes;
    auto shared_before = std::make_shared<const std::vector<std::pair<ObjectKey, std::string>>>(std::move(before));
    auto shared_after = std::make_shared<const std::vector<std::pair<ObjectKey, std::string>>>(std::move(after));
    auto shared_lamps = std::make_shared<const std::vector<std::tuple<std::string, Lights, Lights>>>(std::move(lamp_steps));
    impl.undo.push({.name = step_prefix_ + name,
                    .undo =
                        [this, shared_before, shared_lamps, extras] {
                            apply_states(*shared_before);
                            for (const auto& [model, was, now] : *shared_lamps) set_model_lights(model, was);
                            for (auto it = extras->rbegin(); it != extras->rend(); ++it)
                                if (it->undo) it->undo();
                        },
                    .redo =
                        [this, shared_after, shared_lamps, extras] {
                            for (const auto& extra : *extras)
                                if (extra.redo) extra.redo();
                            apply_states(*shared_after);
                            for (const auto& [model, was, now] : *shared_lamps) set_model_lights(model, now);
                        },
                    .bytes = bytes});
    return true;
}

void World::cancel() {
    auto& impl = *impl_;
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
    auto before = std::move(impl.before);
    impl.before.clear();
    impl.touched.clear();
    impl.attached_before.clear();
    apply_states(before);
}

// Each object as its state says: those there made or changed (a parent
// before its children), then those without one deleted.
void World::apply_states(const std::vector<std::pair<ObjectKey, std::string>>& states) {
    auto& impl = *impl_;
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
            changed(key.scene);
            done[i] = true;
            progress = true;
        }
    }
    for (auto it = absent.rbegin(); it != absent.rend(); ++it) {
        auto* s = scene(it->scene);
        if (!s) continue;
        if (auto* object = s->find(it->id)) {
            s->destroy(*object);
            changed(it->scene);
        }
    }
    // Objects made again: their models' lamps.
    for (const auto& [key, state] : present)
        if (auto* object = find(key)) make_lamps(key.scene, *object);
    // The choice keeps what is there.
    std::erase_if(choice_, [&](const ObjectKey& key) { return !find(key); });
    // Whole objects back where they were: their tiles' links as they were.
    ++revision_;
}

std::uint32_t World::new_uid(const SceneKey& tile) {
    ensure_track();
    auto& next = impl_->next_uid[tile];
    if (auto* s = scene(tile))
        for (const auto* object : s->ordered())
            if (const auto* link = object->get<scene::MstsLink>()) next = (std::max)(next, link->uid + 1);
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
        if (key.scene.route) continue;
        auto* object = find(key);
        if (!object || object->parent()) continue;
        const auto& p = object->transform().position;
        const auto dx = tiles_off(p.x), dz = tiles_off(p.z);
        if (dx == 0 && dz == 0) continue;
        const auto target = SceneKey::tile(key.scene.tile_x + dx, key.scene.tile_z + dz);
        auto* to = scene(target);
        if (!to) continue;
        // The subtree's states, the root moved into its new tile's metres.
        std::vector<scene::Object*> subtree;
        std::vector<scene::Object*> stack{object};
        while (!stack.empty()) {
            auto* o = stack.back();
            stack.pop_back();
            subtree.push_back(o);
            const auto children = o->children();
            stack.insert(stack.end(), children.rbegin(), children.rend());
        }
        touch_tree(key);
        std::vector<scene::Object*> made;
        std::map<scene::ObjectId, scene::ObjectId> ids;
        for (auto* o : subtree) {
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
            if (auto* m = scene::object_from_json5(*to, state, impl.registry())) made.push_back(m);
        }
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

std::vector<ObjectKey> World::duplicate(const std::span<const ObjectKey> keys) {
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
        if (!object || !why_fixed(key).empty() || scene::derived(*object)) continue;
        // One whose parent is chosen too goes with it.
        bool with_parent = false;
        for (const scene::Object* up = object->parent(); up; up = up->parent())
            if (std::find(keys.begin(), keys.end(), ObjectKey{key.scene, up->id()}) != keys.end()) with_parent = true;
        if (with_parent) continue;
        const scene::Object* one[] = {object};
        const auto list = scene::objects_to_json5(one);
        auto pasted = scene::paste_objects(object->scene(), list, impl_->registry(), object->parent(), object->index() + 1);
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
                if (auto* signal = o->get<track::TrackSignal>())
                    for (auto& head : signal->heads) {
                        head.item.reset();
                        head.kept = false;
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
    commit(tr("Duplicate"));
    for (auto& key : made)
        if (const auto it = moved_.find(key); it != moved_.end()) key = it->second;
    if (!made.empty()) choose(made);
    return made;
}

void World::destroy(const std::span<const ObjectKey> keys) {
    std::vector<ObjectKey> gone, lamps;
    for (const auto& key : keys) {
        if (!find(key) || !why_fixed(key).empty()) continue;
        if (!model_lamp(key)) gone.push_back(key);
        // A model's lamp: not with its model (the model goes, not its lamp).
        else if (const auto* up = find(key)->parent(); !up || std::find(keys.begin(), keys.end(), ObjectKey{key.scene, up->id()}) == keys.end())
            lamps.push_back(key);
    }
    // A model's lamps deleted: the model loses them.
    remove_model_lamps(lamps);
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
    std::erase_if(choice_, [&](const ObjectKey& key) { return !find(key); });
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
    if (at) into = SceneKey::tile(at->tile_x, at->tile_z);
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
    // Where they go: the first root at `at`, the others as far from it as
    // they were; from their own tile's metres into this tile's.
    glm::dvec3 shift{0.0};
    if (from) shift += glm::dvec3((from->tile_x - into.tile_x) * tile_size, 0.0, (from->tile_z - into.tile_z) * tile_size);
    if (at) shift = at->position - pasted.roots.front()->transform().position;
    for (auto* root : pasted.roots) root->transform().position += shift;
    fix_links(into, pasted.all);
    for (auto* o : pasted.all) touch({into, o->id()});
    for (auto& [k, state] : impl_->before)
        if (k.scene == into && std::any_of(pasted.all.begin(), pasted.all.end(), [&](auto* o) { return o->id() == k.id; })) state.clear();
    changed(into);
    std::vector<ObjectKey> made;
    for (auto* root : pasted.roots) made.push_back({into, root->id()});
    commit(tr("Paste"));
    for (auto& key : made)
        if (const auto it = moved_.find(key); it != moved_.end()) key = it->second;
    choose(made);
    return made;
}

std::optional<ObjectKey> World::group(const std::span<const ObjectKey> keys, const std::string& name) {
    if (keys.empty()) return std::nullopt;
    const auto scene_key = keys.front().scene;
    auto* s = scene(scene_key);
    if (!s) return std::nullopt;
    std::vector<scene::Object*> members;
    for (const auto& key : keys) {
        if (key.scene != scene_key || !why_fixed(key).empty() || model_lamp(key)) continue;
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
    commit(tr("Group"));
    const ObjectKey key{scene_key, made.id()};
    choose(std::span(&key, 1));
    return key;
}

void World::rename(const ObjectKey& key, const std::string& name) {
    auto* object = find(key);
    if (!object || object->name == name) return;
    touch(key);
    object->name = name;
    changed(key.scene);
    commit(tr("Rename"));
}

void World::set_hidden(const std::span<const ObjectKey> keys, const bool hidden) {
    for (const auto& key : keys) {
        auto* object = find(key);
        if (!object) continue;
        touch(key);
        object->add<scene::EditorState>().hidden = hidden;
        changed(key.scene);
    }
    commit(hidden ? tr("Hide") : tr("Show"));
}

void World::set_locked(const std::span<const ObjectKey> keys, const bool locked) {
    for (const auto& key : keys) {
        auto* object = find(key);
        if (!object) continue;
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
    const auto key = SceneKey::tile(at.tile_x, at.tile_z);
    auto* s = scene(key);
    if (!s) {
        error = load_error(key);
        return std::nullopt;
    }
    auto& object = s->create(name);
    touch({key, object.id()});
    impl_->before.back().second.clear();
    object.transform().position = at.position;
    object.transform().rotation = at.rotation;
    object.transform().scale = at.scale;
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
    const auto key = parent ? parent->scene : SceneKey::tile(at.tile_x, at.tile_z);
    auto* s = scene(key);
    if (!s) return std::nullopt;
    auto* up = parent ? s->find(parent->id) : nullptr;
    auto& object = s->create(name, up);
    touch({key, object.id()});
    impl_->before.back().second.clear();
    if (!up) {
        object.transform().position = at.position;
        object.transform().rotation = at.rotation;
    }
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
    std::set<std::string> models;
    for (const auto& key : choice_)
        if (const auto* object = find(key))
            if (const auto* model = object->get<scene::Model>()) models.insert(model->file.path);
    if (models.empty()) return;
    std::vector<ObjectKey> keys;
    for (const auto& [key, loaded] : impl_->scenes) {
        if (!loaded.scene) continue;
        for (const auto* object : loaded.scene->ordered())
            if (const auto* model = object->get<scene::Model>(); model && models.contains(model->file.path)) keys.push_back({key, object->id()});
    }
    choose(keys);
}

void World::choose_all() {
    std::set<SceneKey> scenes;
    for (const auto& key : choice_) scenes.insert(key.scene);
    std::vector<ObjectKey> keys;
    for (const auto& key : scenes)
        if (auto* s = scene(key))
            for (const auto* object : s->ordered()) keys.push_back({key, object->id()});
    choose(keys);
}

// To the game

void World::flush() {
    auto& impl = *impl_;
    // A lamp being moved: the model's at every placement, and the game's.
    sync_lamps();
    // The track scene placed before any tile shows again: the tiles' track
    // is its.
    ensure_track();
    if (!impl.content || impl.pending.empty()) return;
    auto pending = std::move(impl.pending);
    impl.pending.clear();
    // The track scene's own objects: the tiles they are in, or were.
    if (pending.contains(SceneKey::track_scene()))
        if (auto* track_scene = scene(SceneKey::track_scene()))
            for (const auto& [x, z] : impl.place_track(*track_scene)) pending.insert(SceneKey::tile(x, z));
    for (const auto& key : pending) {
        if (key.route) continue;
        auto* s = scene(key);
        if (!s) continue;
        const std::pair tile{key.tile_x, key.tile_z};
        // What the game has of it: the built tile's at the first change.
        auto emitted = impl.emitted.find(tile);
        if (emitted == impl.emitted.end()) {
            emitted = impl.emitted.emplace(tile, std::map<std::uint32_t, formats::WorldObjectPlacement>{}).first;
            if (const auto built = impl.content->world_tile(key.tile_x, key.tile_z))
                for (const auto& p : built->objects) emitted->second.emplace(p.uid, p);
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
        for (const auto& [uid, p] : now) {
            const auto it = had.find(uid);
            if (it != had.end() && assets::same_placement(it->second, *p)) continue;
            impl.changes.push_back({key.tile_x, key.tile_z, uid, *p});
            had.insert_or_assign(uid, *p);
        }
        impl.content->set_live_tile(key.tile_x, key.tile_z, std::move(live));
    }
}

std::vector<PlacementChange> World::take_changes() {
    flush();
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
    bool ok = true;
    for (auto& [key, loaded] : impl.scenes) {
        if (!loaded.dirty || !loaded.scene) continue;
        const auto file = file_of(key);
        std::error_code ec;
        fs::create_directories(file.parent_path(), ec);
        if (!project::write_file_atomically(file, scene::save_scene(*loaded.scene))) {
            error = trf("%s: cannot be written", utf8(file).c_str());
            ok = false;
            continue;
        }
        loaded.dirty = false;
        impl.listed.insert(key);
    }
    // The models' lamps changed: into their .openrts in Content (what else
    // it holds kept), the build taking it to the route.
    for (auto& [key, entry] : impl.lamps) {
        if (!entry.source || entry.lights == entry.saved || !impl.editable(entry) || !impl.project) continue;
        const auto relative = entry.source->shape.substr(("ROUTES/" + impl.project->id + "/").size()) + ".openrts";
        const auto file = impl.project->content() / fs::path(std::u8string(relative.begin(), relative.end()));
        formats::ShapeOverride over;
        if (std::ifstream input(file, std::ios::binary); input)
            over = formats::parse_shape_override(std::string((std::istreambuf_iterator<char>(input)), {}));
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
    ++revision_;
    return ok;
}

} // namespace openrts::editor
