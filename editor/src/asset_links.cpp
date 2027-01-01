// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "asset_links.hpp"

#include "project_work.hpp"
#include "scatter.hpp"

#include <openrts/assets/model_loader.hpp>
#include <openrts/assets/world_scene.hpp>
#include <openrts/core/json5.hpp>
#include <openrts/core/load_budget.hpp>
#include <openrts/editor/terrain_edit.hpp>
#include <openrts/scene/prefab.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <chrono>
#include <exception>
#include <map>

namespace openrts::editor {

namespace json5 = core::json5;

namespace {

double seconds_now() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

std::string utf8(const std::filesystem::path& path) {
    const auto text = path.generic_u8string();
    return std::string(text.begin(), text.end());
}

} // namespace

std::vector<project::FileReferences> AssetLinks::unsaved(const Frame& frame) {
    std::vector<project::FileReferences> out;
    const auto* project = frame.world ? frame.world->project() : nullptr;
    if (!project) return out;
    for (const auto& key : frame.world->unsaved()) {
        const auto* scene = frame.world->scene(key);
        if (!scene) continue;
        out.push_back(project::scene_references(source_of(*frame.world, key), *scene));
    }
    if (frame.ground)
        for (const auto& [x, z] : frame.ground->unsaved()) {
            const auto* tile = frame.ground->loaded(x, z);
            if (tile) out.push_back(project::ground_references(source_of(x, z), *tile));
        }
    if (frame.scatter)
        for (const auto& key : frame.scatter->unsaved_tiles())
            if (const auto* tile = frame.scatter->loaded(key)) {
                auto& file = out.emplace_back(project::scatter_references(scatter_source_of(key.first, key.second), *tile));
                std::erase_if(file.references, [](const project::Reference& r) { return r.what == project::unused_model_name; });
            }
    return out;
}

project::ContentFiles::InGame AssetLinks::in_game(std::shared_ptr<const core::Vfs> vfs, std::filesystem::path root) {
    return [vfs = std::move(vfs), root = std::move(root)](const core::VirtualPath& path) {
        if (vfs) return assets::exists(*vfs, path);
        std::error_code ec;
        return std::filesystem::is_regular_file(root / path.to_filesystem(), ec);
    };
}

AssetLinks::~AssetLinks() {
    cancel_ = true;
    if (thread_.joinable()) thread_.join();
}

std::optional<SceneKey> AssetLinks::scene_of(const project::Source& source) {
    if (source.root != project::Root::scenes) return std::nullopt;
    const auto key = core::fold_case(source.path);
    if (key == "route.scene.json5") return SceneKey::route_scene();
    if (key == "track.scene.json5") return SceneKey::track_scene();
    if (key.rfind("tiles/", 0) != 0) return std::nullopt;
    const auto tile = assets::parse_tile_scene_name(std::string_view(source.path).substr(6));
    return tile ? std::optional(SceneKey::tile(tile->first, tile->second)) : std::nullopt;
}

project::Source AssetLinks::source_of(const World& world, const SceneKey& scene) {
    if (scene.prefab) return {project::Root::content, world.prefab_path(scene)};
    return {project::Root::scenes, utf8(world.file_of(scene).lexically_relative(world.project()->scenes()))};
}

project::Source AssetLinks::source_of(const std::int32_t tile_x, const std::int32_t tile_z) {
    return {project::Root::terrain, std::to_string(tile_x) + "_" + std::to_string(tile_z) + ".terrain.json5"};
}

project::Source AssetLinks::scatter_source_of(const std::int32_t tile_x, const std::int32_t tile_z) {
    return {project::Root::scatter, assets::scatter_tile_name(tile_x, tile_z)};
}

std::string AssetLinks::state_of(const Frame& frame) {
    const auto& project = frame.work ? frame.work->project() : std::optional<project::Project>{};
    if (!project) return {};
    std::string state = utf8(project->root) + "|" + std::to_string(frame.work->files_version());
    if (frame.world && frame.world->active()) state += "|" + std::to_string(frame.world->undo().revision());
    state += frame.vfs ? "|v" : "|"; // GLOBAL's files known, or not yet
    return state;
}

void AssetLinks::start(const Frame& frame, const std::string& state) {
    started_state_ = state;
    done_ = false;
    cancel_ = false;
    project::ScanOptions options;
    options.unsaved = unsaved(frame);
    options.cancel = &cancel_;
    options.jobs = 4;
    options.in_game = in_game(frame.vfs, frame.work->installation());
    thread_ = std::jthread([this, project = *frame.work->project(), options = std::move(options), before = links_] {
        const core::LoadSlot load_slot;
        try {
            finished_ = project::References::scan(project, options, before.get());
        } catch (const std::exception& e) {
            failed_ = e.what();
        }
        done_ = true;
    });
}

void AssetLinks::update(const Frame& frame) {
    route_id_ = frame.work && frame.work->project() ? frame.work->project()->id : std::string();
    const auto state = state_of(frame);
    if (thread_.joinable()) {
        // Another project: not wanted any more.
        if (state.substr(0, state.find('|')) != started_state_.substr(0, started_state_.find('|'))) cancel_ = true;
        if (done_) {
            thread_.join();
            if (const auto why = std::exchange(failed_, {}); !why.empty() && !cancel_) { // not tried again till something changes
                links_.reset();
                links_state_ = started_state_;
                if (frame.work) frame.work->say(std::string(ui::tr("the project's files could not be read")) + ": " + why);
            }
            if (auto links = std::exchange(finished_, nullptr); links && !cancel_) {
                links_ = std::move(links);
                links_state_ = started_state_;
            }
        }
    }
    if (state.empty()) {
        links_.reset();
        links_state_.clear();
        for (auto& then : std::exchange(waiting_, {})) then(nullptr);
        return;
    }
    if (!thread_.joinable() && state == links_state_) {
        for (auto& then : std::exchange(waiting_, {})) then(links_);
    } else if (!thread_.joinable() && (wanted_ || !waiting_.empty())) {
        // A window's: once the changes settled (a brush, a copy of many files).
        const auto now = seconds_now();
        if (settling_ != state) {
            settling_ = state;
            settle_ = now;
        }
        if (!waiting_.empty() || !links_ || now - settle_ > 0.5) start(frame, state);
    }
    wanted_ = false;
}

void AssetLinks::when_ready(std::function<void(const Links&)> then) { waiting_.push_back(std::move(then)); }

// ---- MCP -------------------------------------------------------------------

namespace {

json5::Value text_value(std::string text) { return mcp::string_value(std::move(text)); }
json5::Value count_value(const std::size_t n) { return mcp::number_value(static_cast<double>(n)); }

// A file of the project, or (`game`) the installation's by its path.
struct Named {
    project::Source file;
    bool game = false;
    [[nodiscard]] bool content() const { return !game && file.root == project::Root::content; }
    [[nodiscard]] std::string shown() const { return game ? file.path : project::shown_name(file); }
};

// The file an argument names: a path in Content, "Scenes/...", "Terrain/...",
// "Scatter/...", ROUTES/<id>/..., a game's GLOBAL/..., or a file name alone (the one of that
// name).
std::optional<Named> file_named(const project::References& links, const std::string& route, std::string text, std::string& error) {
    std::replace(text.begin(), text.end(), '\\', '/');
    const auto prefix = core::fold_case("ROUTES/" + route + "/");
    if (core::fold_case(text).rfind(prefix, 0) == 0) text = text.substr(prefix.size());
    if (core::fold_case(text).ends_with(".orc")) text.resize(text.size() - 4);
    using Where = project::Found::Where;
    const auto source = project::source_named(text);
    if (source.root != project::Root::content && links.file(source)) return Named{links.file(source)->file};
    for (const auto& path : {source.path, text})
        if (auto there = links.content().spelled(path)) return Named{{project::Root::content, *there}};
    if (!links.used_by(text, true).empty()) return Named{{project::Root::content, text}, true};
    if (text.find('/') == std::string::npos) {
        const auto named = links.named(text);
        if (named.size() == 1) return Named{{project::Root::content, named.front().path}, named.front().where == Where::game};
        if (named.size() > 1) {
            error = "several files of that name, give the path:";
            for (std::size_t i = 0; i < named.size() && i < 20; ++i) error += "\n" + named[i].path;
            return std::nullopt;
        }
    }
    error = "no such file in the project, and nothing refers to it: " + text;
    return std::nullopt;
}

json5::Value names_value(const std::vector<std::string>& names) {
    std::vector<json5::Value> items;
    for (const auto& n : names) items.push_back(text_value(n));
    return mcp::array_value(std::move(items));
}

// The files whose references could not be read: their uses are not known.
json5::Value unread_value(const project::References& links) {
    std::vector<json5::Value> items;
    for (const auto& u : links.unread())
        if (items.size() < 50) items.push_back(text_value(u.path + ": " + u.why));
    for (const auto* f : links.files())
        if (!f->error.empty() && items.size() < 50) items.push_back(text_value(project::shown_name(f->file) + ": " + f->error));
    return mcp::array_value(std::move(items));
}

} // namespace

void AssetLinks::add_tools(mcp::Endpoint& endpoint) {
    using mcp::object_schema;
    using mcp::typed_schema;
    const auto with_file = [this](const json5::Value& args, const mcp::Reply& reply,
                                  std::function<json5::Value(const project::References&, const Named&, std::size_t limit)> answer) {
        const auto* file = args.find("file");
        if (!file || !file->is_string() || file->string.empty()) return reply(mcp::text_result("file: a file's path or name", true));
        const auto* most = args.find("limit");
        const auto limit = static_cast<std::size_t>(std::clamp(most && most->is_number() ? most->number : 200.0, 1.0, 5000.0));
        when_ready([this, reply, name = file->string, limit, answer = std::move(answer)](const Links& links) {
            if (!links) return reply(mcp::text_result("no project is open (File > Open project)", true));
            std::string error;
            const auto found = file_named(*links, route_id_, name, error);
            if (!found) return reply(mcp::text_result(error, true));
            reply(mcp::text_result(json5::write(answer(*links, *found, limit), {.strict = true})));
        });
    };
    endpoint.add_tool({
        .name = "asset_used_by",
        .title = "Where a file is used",
        .description = "Where a file is used in the open project (docs/editor.md, \"Asset references\"): every reference to it in "
                       "openRTS's files (scenes, prefabs, materials, terrain, scattered instances, track pieces, .openrts, .rml, project.json5), in "
                       "glTF, OBJ and MTL, and in FBX and the MSTS files carried in Content (.s, .w, .t, .trk, .env, .sms, .dat: read_only, a move "
                       "does not rewrite them). file: its path in Content (\"SHAPES/box.s\"), a ROUTES/... or GLOBAL/... path, or its name alone. "
                       "Answers files: each with its uses (the field, the line, a scene's object with the key for object_read, planted: how many "
                       "instances the scatter brush planted on that tile), belongs_to: the files it goes with by its name (a shape's .sd, an "
                       "OBJ's .mtl, an image's material), unread: files whose references are not known. Changes not saved yet are counted.",
        .input_schema = object_schema({{"file", typed_schema("string", "The file's path or name.")},
                                       {"limit", typed_schema("integer", "How many uses at most (1..5000, default 200).")}},
                                      {"file"}),
        .call =
            [with_file](const json5::Value& args, const mcp::Reply& reply) {
                with_file(args, reply, [](const project::References& links, const Named& found, const std::size_t limit) {
                    // A scene or a ground tile: nobody names it.
                    const auto uses = found.game || found.content() ? links.used_by(found.file.path, found.game) : std::vector<project::References::Use>{};
                    std::map<const project::FileReferences*, std::vector<const project::Reference*>> by_file;
                    std::vector<const project::FileReferences*> order;
                    for (const auto& use : uses) {
                        auto& list = by_file[use.file];
                        if (list.empty()) order.push_back(use.file);
                        list.push_back(use.reference);
                    }
                    std::vector<json5::Value> files;
                    std::size_t shown = 0;
                    for (const auto* file : order) {
                        const auto scene = scene_of(file->file);
                        const bool prefab = file->file.root == project::Root::content && scene::prefab_file(file->file.path);
                        std::vector<json5::Value> list;
                        for (const auto* r : by_file[file]) {
                            if (shown >= limit) break;
                            ++shown;
                            auto item = mcp::object_value({});
                            if (!r->what.empty()) mcp::set_member(item, "field", text_value(r->what));
                            if (r->line > 0) mcp::set_member(item, "line", count_value(static_cast<std::size_t>(r->line)));
                            mcp::set_member(item, "written", text_value(r->text));
                            if (r->planted > 0) mcp::set_member(item, "planted", count_value(r->planted));
                            if (r->object != 0 && (scene || prefab)) {
                                auto key = mcp::object_value({});
                                if (prefab) mcp::set_member(key, "prefab", text_value(file->file.path));
                                else if (scene->track) mcp::set_member(key, "track", mcp::boolean_value(true));
                                else if (!scene->route) {
                                    mcp::set_member(key, "tile_x", mcp::number_value(scene->tile_x));
                                    mcp::set_member(key, "tile_z", mcp::number_value(scene->tile_z));
                                }
                                mcp::set_member(key, "id", mcp::number_value(static_cast<double>(r->object)));
                                mcp::set_member(item, "object", std::move(key));
                                mcp::set_member(item, "label", text_value(r->object_name));
                            } else if (r->object != 0) {
                                mcp::set_member(item, "uid", mcp::number_value(static_cast<double>(r->object)));
                            }
                            list.push_back(std::move(item));
                        }
                        files.push_back(mcp::object_value({{"file", text_value(project::shown_name(file->file))},
                                                           {"read_only", mcp::boolean_value(!file->own)},
                                                           {"count", count_value(by_file[file].size())},
                                                           // A model's: how many times it is placed itself.
                                                           {"used", count_value(file->file.root == project::Root::content ? links.used_by(file->file.path).size() : 0)},
                                                           {"uses", mcp::array_value(std::move(list))}}));
                        if (shown >= limit) break;
                    }
                    return mcp::object_value({{"file", text_value(found.shown())},
                                              {"uses", count_value(uses.size())},
                                              {"files_using", count_value(order.size())},
                                              {"files", mcp::array_value(std::move(files))},
                                              {"belongs_to", names_value(found.content() ? links.content().owners(found.file.path) : std::vector<std::string>{})},
                                              {"unread", unread_value(links)}});
                });
            },
    });
    endpoint.add_tool({
        .name = "asset_needs",
        .title = "What a file needs",
        .description = "The files a project's file names (docs/editor.md, \"Asset references\"): a model's images, a material's maps, a glTF's "
                       "buffers, an OBJ's .mtl and its maps, a scene's models. file: as asset_used_by's (\"Scenes/tiles/<x>_<z>.scene.json5\", "
                       "\"Terrain/<x>_<z>.terrain.json5\", \"Scatter/<x>_<z>.scatter.json5\" too). Each with where it leads: content (its path in the project), game (the "
                       "installation's), missing. goes_with: what goes by the file's name (its .sd, .openrts, material, seasons' variants).",
        .input_schema = object_schema({{"file", typed_schema("string", "The file's path or name.")},
                                       {"limit", typed_schema("integer", "How many at most (1..5000, default 200).")}},
                                      {"file"}),
        .call =
            [with_file](const json5::Value& args, const mcp::Reply& reply) {
                with_file(args, reply, [](const project::References& links, const Named& found, const std::size_t limit) {
                    // The same file named many times (a scene's trees): once.
                    std::vector<json5::Value> list;
                    std::map<std::string, std::size_t> counts;
                    const auto needs = found.game ? std::vector<project::References::Use>{} : links.needs(found.file);
                    for (const auto& need : needs) ++counts[std::to_string(static_cast<int>(need.found->where)) + need.found->path];
                    std::size_t missing = 0;
                    const auto names = counts.size();
                    for (const auto& need : needs) {
                        auto it = counts.find(std::to_string(static_cast<int>(need.found->where)) + need.found->path);
                        if (it == counts.end()) continue;
                        const auto where = need.found->where;
                        if (where == project::Found::Where::missing) ++missing;
                        if (list.size() < limit)
                            list.push_back(mcp::object_value(
                                {{"where", text_value(where == project::Found::Where::content ? "content" : where == project::Found::Where::game ? "game" : "missing")},
                                 {"path", text_value(need.found->path)},
                                 {"written", text_value(need.reference->text)},
                                 {"field", text_value(need.reference->what)},
                                 {"count", count_value(it->second)}}));
                        counts.erase(it);
                    }
                    const auto* read = found.game ? nullptr : links.file(found.file);
                    return mcp::object_value({{"file", text_value(found.shown())},
                                              {"names", count_value(names)},
                                              {"missing", count_value(missing)},
                                              {"needs", mcp::array_value(std::move(list))},
                                              {"goes_with", names_value(found.content() ? links.content().belongings(found.file.path) : std::vector<std::string>{})},
                                              {"error", text_value(read ? read->error : std::string())}});
                });
            },
    });
}

} // namespace openrts::editor
