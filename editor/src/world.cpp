#include <openrts/editor/world.hpp>

#include <openrts/assets/route_content.hpp>
#include <openrts/assets/world_scene.hpp>
#include <openrts/core/json5.hpp>
#include <openrts/project/build.hpp>
#include <openrts/scene/components.hpp>
#include <openrts/scene/scene_file.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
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
    std::set<ObjectKey> touched;
    std::set<SceneKey> pending; // changed since the last flush
    // What the game has of the tiles the editor changed: their placements
    // by UiD (the live tiles').
    std::map<std::pair<std::int32_t, std::int32_t>, std::map<std::uint32_t, formats::WorldObjectPlacement>> emitted;
    std::vector<PlacementChange> changes;
    std::map<SceneKey, std::uint32_t> next_uid;

    [[nodiscard]] const scene::Registry& registry() const { return assets::world_registry(); }

    // A tile's placements as the game shows them in the editor: the hidden
    // ones left out.
    [[nodiscard]] formats::WorldTile live_tile(const scene::Scene& s, const SceneKey& key) const {
        formats::WorldTile tile;
        tile.tile_x = key.tile_x;
        tile.tile_z = key.tile_z;
        for (const auto* object : s.ordered()) {
            if (hidden_in_editor(*object)) continue;
            if (auto p = assets::placement_of(*object, key.tile_x, key.tile_z)) tile.objects.push_back(std::move(*p));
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
        if (a.route != b.route) return a.route;
        return std::pair{a.tile_x, a.tile_z} < std::pair{b.tile_x, b.tile_z};
    });
    return out;
}

fs::path World::file_of(const SceneKey& key) const {
    if (!impl_->project) return {};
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
    // Hidden objects: the game shows the tile without them.
    if (!key.route)
        for (const auto* object : loaded.scene->ordered())
            if (const auto* state = object->get<scene::EditorState>(); state && state->hidden) {
                impl.pending.insert(key);
                break;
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

std::optional<ObjectKey> World::by_uid(const std::int32_t tile_x, const std::int32_t tile_z, const std::uint32_t uid) {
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
    if (key.scene.route) return {};
    for (const scene::Object* up = object; up; up = up->parent())
        if (const auto* state = up->get<scene::EditorState>(); state && state->locked) return tr("locked");
    for (const auto* o : object->scene().ordered()) {
        // Itself or one under it.
        bool under = false;
        for (const scene::Object* up = o; up; up = up->parent())
            if (up == object) under = true;
        if (!under) continue;
        if (const auto* msts = o->get<assets::MstsObject>(); msts && assets::tied_to_track(msts->kind))
            return trf("the track database refers to it (%s): it stays till the track stages", formats::to_string(msts->kind));
    }
    return {};
}

bool World::tied(const ObjectKey& key) {
    const auto* object = find(key);
    if (!object || key.scene.route) return false;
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

// Steps

void World::touch(const ObjectKey& key) {
    auto& impl = *impl_;
    if (!impl.touched.insert(key).second) return;
    impl.before.emplace_back(key, state_of(find(key)));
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
        touch({key.scene, o->id()});
        const auto children = o->children();
        stack.insert(stack.end(), children.rbegin(), children.rend());
    }
}

void World::changed(const SceneKey& scene_key) {
    auto& impl = *impl_;
    impl.pending.insert(scene_key);
    if (auto it = impl.scenes.find(scene_key); it != impl.scenes.end()) {
        it->second.dirty = true;
        it->second.uids_valid = false;
    }
    ++revision_;
}

bool World::stepping() const noexcept { return !impl_->before.empty(); }

bool World::commit(const std::string& name) {
    auto& impl = *impl_;
    moved_.clear();
    if (impl.before.empty()) return false;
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
    for (const auto& [key, state] : before) {
        auto now = state_of(find(key));
        any = any || now != state;
        bytes += state.size() + now.size() + 64;
        after.emplace_back(key, std::move(now));
    }
    if (!any) return false;
    auto shared_before = std::make_shared<const std::vector<std::pair<ObjectKey, std::string>>>(std::move(before));
    auto shared_after = std::make_shared<const std::vector<std::pair<ObjectKey, std::string>>>(std::move(after));
    impl.undo.push({.name = step_prefix_ + name,
                    .undo = [this, shared_before] { apply_states(*shared_before); },
                    .redo = [this, shared_after] { apply_states(*shared_after); },
                    .bytes = bytes});
    return true;
}

void World::cancel() {
    auto& impl = *impl_;
    auto before = std::move(impl.before);
    impl.before.clear();
    impl.touched.clear();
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
    // The choice keeps what is there.
    std::erase_if(choice_, [&](const ObjectKey& key) { return !find(key); });
    // Whole objects back where they were: their tiles' links as they were.
    ++revision_;
}

std::uint32_t World::new_uid(const SceneKey& tile) {
    auto& next = impl_->next_uid[tile];
    if (auto* s = scene(tile))
        for (const auto* object : s->ordered())
            if (const auto* link = object->get<scene::MstsLink>()) next = (std::max)(next, link->uid + 1);
    if (next == 0) next = 1;
    return next++;
}

// Objects that are placements in a tile's scene: their link that tile's,
// their UiD their own there.
void World::fix_links(const SceneKey& key, const std::span<scene::Object* const> objects) {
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
    std::vector<ObjectKey> made;
    for (const auto& key : keys) {
        auto* object = find(key);
        if (!object || !why_fixed(key).empty()) continue;
        // One whose parent is chosen too goes with it.
        bool with_parent = false;
        for (const scene::Object* up = object->parent(); up; up = up->parent())
            if (std::find(keys.begin(), keys.end(), ObjectKey{key.scene, up->id()}) != keys.end()) with_parent = true;
        if (with_parent) continue;
        const scene::Object* one[] = {object};
        const auto list = scene::objects_to_json5(one);
        auto pasted = scene::paste_objects(object->scene(), list, impl_->registry(), object->parent(), object->index() + 1);
        fix_links(key.scene, pasted.all);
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
    std::vector<ObjectKey> gone;
    for (const auto& key : keys)
        if (find(key) && why_fixed(key).empty()) gone.push_back(key);
    for (const auto& key : gone) {
        auto* object = find(key);
        if (!object) continue; // under another deleted one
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
        if (tied(key)) continue;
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
        if (key.scene != scene_key || !why_fixed(key).empty()) continue;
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
    if (!object || (parent && parent->scene != key.scene) || !why_fixed(key).empty()) return false;
    auto* up = parent ? find(*parent) : nullptr;
    if (parent && !up) return false;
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
    if (key.scene.route) return std::nullopt;
    const auto* object = find(key);
    if (!object) return std::nullopt;
    const auto pose = scene::world_pose(*object);
    return RoutePose{key.scene.tile_x, key.scene.tile_z, pose.position, pose.rotation, pose.scale};
}

bool World::set_route_pose(const ObjectKey& key, const RoutePose& pose) {
    if (key.scene.route) return false;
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
    if (!impl.content || impl.pending.empty()) return;
    const auto pending = std::move(impl.pending);
    impl.pending.clear();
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
    ++revision_;
    return ok;
}

} // namespace openrts::editor
