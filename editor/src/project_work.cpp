// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "project_work.hpp"

#include <openrts/assets/gltf_import.hpp>
#include <openrts/assets/model_import.hpp>
#include <openrts/project/move.hpp>

#include <openrts/route_convert/route_convert.hpp>
#include <openrts/core/virtual_path.hpp>
#include <openrts/editor/world.hpp>
#include <openrts/ui/text.hpp>

#include <imgui.h>

#include <algorithm>
#include <exception>
#include <fstream>
#include <iostream>
#include <sstream>

namespace openrts::editor {

namespace fs = std::filesystem;
using ui::tr;
using ui::trf;

namespace {

std::string utf8(const fs::path& path) {
    const auto text = path.generic_u8string();
    return std::string(text.begin(), text.end());
}

fs::path from_utf8(const std::string& text) { return fs::path(std::u8string(text.begin(), text.end())); }

// What a watcher tells of (on its own thread); "" a name that is no text:
// the build of everything says which file it is.
std::string watched_name(const core::detail::WatchEvent& event) {
    if (event.overflow) return {};
    try {
        return utf8(event.relative);
    } catch (const std::exception&) {
        return {};
    }
}

std::string lower(std::string s) {
    for (auto& c : s)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return s;
}

// What an importer says of a file, in the interface's language.
std::string words(const assets::ImportMessage& note) { return assets::fill_import_text(tr(assets::import_text(note.text)), note.values); }

// The build's plain messages, which any source may have.
std::string words(const std::string& message) {
    constexpr std::string_view unwritten = ": cannot be written", track = "the track: ";
    if (message.ends_with(unwritten)) return trf("%s: cannot be written", message.substr(0, message.size() - unwritten.size()).c_str());
    if (message.starts_with(track)) return trf("the track: %s", tr(message.c_str() + track.size()));
    return tr(message.c_str());
}

// Files to copy: (its path, the path relative to the folder it goes to).
using Copies = std::vector<std::pair<fs::path, fs::path>>;

// What goes with a file, from the file's folder.
Copies companions(const fs::path& file, std::vector<std::string>& missing) {
    Copies out;
    std::error_code ec;
    const auto extension = lower(utf8(file.extension()));
    if (extension == ".s") {
        for (const char* tail : {".sd", ".SD"}) {
            auto sd = file;
            sd.replace_extension(tail);
            if (fs::exists(sd, ec)) {
                out.emplace_back(sd, sd.filename());
                break;
            }
        }
        for (const char* tail : {".openrts", ".material.json5"}) {
            auto extra = file;
            extra += tail;
            if (fs::exists(extra, ec)) out.emplace_back(extra, extra.filename());
        }
    } else if (extension == ".gltf") {
        std::ifstream in(file, std::ios::binary);
        std::ostringstream text;
        text << in.rdbuf();
        // What is neither beside it nor in a folder there is not looked for:
        // a path may name another machine.
        auto named = assets::gltf_files(std::move(text).str());
        for (const auto& name : named.files) {
            bool found = false;
            if (!name.starts_with("../")) {
                try {
                    const auto relative = from_utf8(name);
                    found = fs::is_regular_file(file.parent_path() / relative, ec);
                    if (found) out.emplace_back(file.parent_path() / relative, relative);
                } catch (const std::exception&) {} // not a name Windows takes
            }
            if (!found) named.refused.push_back(name);
        }
        for (const auto& name : named.refused) missing.push_back(utf8(file.filename()) + ": " + name);
    }
    return out;
}

} // namespace

fs::path numbered_copy(const fs::path& taken) {
    std::error_code ec;
    const auto stem = utf8(taken.stem());
    const auto extension = utf8(taken.extension());
    for (int n = 2; n < 10000; ++n) {
        const auto candidate = taken.parent_path() / from_utf8(stem + " (" + std::to_string(n) + ")" + extension);
        if (!fs::exists(candidate, ec)) return candidate;
    }
    return taken;
}

const char* drop_kind(const fs::path& file) {
    const auto extension = lower(utf8(file.extension()));
    if (assets::model_file(extension) != assets::ModelFile::none || extension == ".sd" || extension == ".bin" || extension == ".mtl") return "models";
    if (extension == ".ace" || extension == ".png" || extension == ".jpg" || extension == ".jpeg" || extension == ".tga" || extension == ".bmp"
        || extension == ".dds")
        return "textures";
    if (extension == ".wav" || extension == ".ogg" || extension == ".sms" || extension == ".mp3" || extension == ".flac") return "sounds";
    if (extension == ".luau" || extension == ".lua") return "scripts";
    return "other";
}

DropResult copy_dropped(const std::vector<fs::path>& files, const fs::path& folder, const std::function<Clash(const fs::path&)>& decide) {
    DropResult result;
    std::error_code ec;
    fs::create_directories(folder, ec);
    const auto copy_one = [&](const fs::path& from, fs::path to) {
        if (fs::exists(to, ec)) {
            if (fs::equivalent(from, to, ec)) return; // dropped from where it is
            switch (decide(to)) {
            case Clash::skip: return;
            case Clash::keep_both: to = numbered_copy(to); break;
            case Clash::replace: break;
            }
        }
        fs::create_directories(to.parent_path(), ec);
        fs::copy_file(from, to, fs::copy_options::overwrite_existing, ec);
        if (ec) result.errors.push_back(utf8(from) + ": " + ec.message());
        else result.copied.push_back(to);
    };
    for (const auto& file : files) {
        if (fs::is_directory(file, ec)) {
            const auto base = folder / file.filename();
            for (auto it = fs::recursive_directory_iterator(file, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec))
                if (it->is_regular_file(ec)) copy_one(it->path(), base / fs::relative(it->path(), file, ec));
            continue;
        }
        copy_one(file, folder / file.filename());
        for (const auto& [from, relative] : companions(file, result.missing)) copy_one(from, folder / relative);
    }
    return result;
}

ProjectWork::~ProjectWork() {
    cancel_ = true;
    watcher_.reset();
    terrain_watcher_.reset();
}

void ProjectWork::say(std::string line) {
    std::cout << line << std::endl;
    log.push_back(std::move(line));
    if (log.size() > 200) log.erase(log.begin(), log.begin() + 50);
}

bool ProjectWork::open(const fs::path& folder, std::string& error) {
    auto loaded = project::load_project(folder, error);
    if (!loaded) return false;
    // A move of files a killed program left half done, put back first.
    const auto recovered = project::recover_move(*loaded);
    if (!recovered.empty()) loaded = project::load_project(folder, error);
    if (!loaded) return false;
    close();
    if (!recovered.empty()) say(recovered);
    project_ = std::move(*loaded);
    remember(folder);
    watch();
    say(trf("project %s opened: %s", project_->id.c_str(), utf8(folder).c_str()));
    return true;
}

void ProjectWork::remember(const fs::path& folder) {
    const auto text = utf8(folder);
    recent.erase(std::remove(recent.begin(), recent.end(), text), recent.end());
    recent.insert(recent.begin(), text);
    if (recent.size() > 8) recent.resize(8);
}

bool ProjectWork::create(const fs::path& folder, const std::string& name, const std::string& id, std::string& error) {
    auto made = project::create_project(folder, name, id, error);
    // Its route described from the start (testers 2026-12-09, v0.66.0: a
    // new project's built route had no .trk, and the editor started on it
    // closed at once).
    if (!made || !project::write_route_scene(*made, error) || !project::write_first_ground(*made, error)) return false;
    return open(folder, error);
}

bool ProjectWork::set_track_limits(const project::TrackLimits& limits, std::string& error) {
    if (!project_) {
        error = "no project open";
        return false;
    }
    if (project_->track_limits == limits) return true;
    auto changed = *project_;
    changed.track_limits = limits;
    if (!project::save_project(changed, error)) return false;
    project_->track_limits = limits;
    return true;
}

bool ProjectWork::set_new_ground(const project::NewGround& ground, std::string& error) {
    if (!project_) {
        error = "no project open";
        return false;
    }
    if (project_->new_ground == ground) return true;
    auto changed = *project_;
    changed.new_ground = ground;
    if (!project::save_project(changed, error)) return false;
    project_->new_ground = ground;
    ++files_version_;
    return true;
}

void ProjectWork::files_moved(const std::vector<project::FileMove>& asked) {
    if (!project_) return;
    std::string error;
    if (const auto now = project::load_project(project_->root, error)) {
        project_->new_ground = now->new_ground;
        project_->drop_folders = now->drop_folders;
    }
    ++files_version_;
    std::map<std::string, std::string> changed;
    for (const auto& [kind, folder] : project_->drop_folders) {
        static const std::string content = "Content/";
        std::error_code ec;
        if (!folder.starts_with(content) || fs::exists(project_->root / from_utf8(folder), ec)) continue;
        const auto name = folder.substr(content.size());
        for (const auto& m : asked) {
            if (m.from.empty() || !core::fold_case(name + "/").starts_with(core::fold_case(m.from) + "/")) continue;
            // As many folders of it as were asked for go, the ones in them stay as they are written.
            std::size_t at = 0;
            for (auto deep = std::count(m.from.begin(), m.from.end(), '/') + 1; deep > 0 && at != std::string::npos; --deep) at = name.find('/', at ? at + 1 : 0);
            changed[kind] = content + m.to + (at == std::string::npos ? std::string() : name.substr(at));
        }
    }
    if (changed.empty()) return;
    if (project::rename_drop_folders(project_->root, changed, error))
        for (auto& [kind, folder] : changed) project_->drop_folders[kind] = std::move(folder);
    else say(error);
}

bool ProjectWork::set_start_tile(const std::int32_t tile_x, const std::int32_t tile_z, std::string& error) {
    if (!project_) {
        error = "no project open";
        return false;
    }
    if (project_->start_tile_x == tile_x && project_->start_tile_z == tile_z) return true;
    auto changed = *project_;
    changed.start_tile_x = tile_x;
    changed.start_tile_z = tile_z;
    if (!project::save_project(changed, error)) return false;
    project_->start_tile_x = tile_x;
    project_->start_tile_z = tile_z;
    return true;
}

void ProjectWork::close() {
    cancel_ = true;
    if (thread_.joinable()) thread_.join();
    cancel_ = false;
    running_ = false;
    watcher_.reset();
    terrain_watcher_.reset();
    trains_watcher_.reset();
    trains_looked_ = {};
    project_.reset();
    const std::lock_guard lock(mutex_);
    report_.reset();
    finished_.reset();
    states_.clear();
    stale_.clear();
    changed_.clear();
    all_changed_ = false;
    pending_.clear();
    all_pending_ = false;
}

void ProjectWork::watch() {
    std::string error;
    const auto content = project_->content();
    watcher_ = core::detail::DirectoryWatcher::create(
        content,
        [this](const core::detail::WatchEvent& event) {
            ++files_version_;
            const std::lock_guard lock(mutex_);
            if (auto relative = watched_name(event); relative.empty()) {
                all_changed_ = true;
            } else {
                if (relative.find(".tmp-") != std::string::npos) return;
                // Import settings count as their source's.
                if (lower(relative).ends_with(".import.json5")) relative.resize(relative.size() - 13);
                changed_.insert({project::Root::content, relative});
                stale_.insert({project::Root::content, relative});
            }
            last_change_ = std::chrono::steady_clock::now();
        },
        error);
    if (!watcher_) say(trf("the project's folder is not watched (%s): build with Ctrl+B", error.c_str()));
    watch_trains();
    // Terrain/: a tile's description or one of its images edited elsewhere
    // builds the tile again (project/build.hpp, the terrain rule).
    std::error_code ec;
    if (!fs::is_directory(project_->terrain(), ec)) return;
    terrain_watcher_ = core::detail::DirectoryWatcher::create(
        project_->terrain(),
        [this](const core::detail::WatchEvent& event) {
            ++files_version_;
            const std::lock_guard lock(mutex_);
            if (const auto relative = watched_name(event); relative.empty()) {
                all_changed_ = true;
            } else {
                if (relative.find(".tmp-") != std::string::npos) return;
                changed_.insert({project::Root::terrain, relative});
            }
            last_change_ = std::chrono::steady_clock::now();
        },
        error);
}

// Trains/: a consist or a car's data saved goes into the built route too.
void ProjectWork::watch_trains() {
    trains_looked_ = std::chrono::steady_clock::now();
    std::error_code ec;
    if (!fs::is_directory(project_->trains(), ec)) return;
    std::string error;
    trains_watcher_ = core::detail::DirectoryWatcher::create(
        project_->trains(),
        [this](const core::detail::WatchEvent& event) {
            const std::lock_guard lock(mutex_);
            if (const auto relative = watched_name(event); relative.empty()) {
                all_changed_ = true;
            } else {
                if (relative.find(".tmp-") != std::string::npos) return;
                changed_.insert({project::Root::trains, relative});
            }
            last_change_ = std::chrono::steady_clock::now();
        },
        error);
}

void ProjectWork::build(std::vector<project::Source> only, const bool rebuild) {
    if (!project_) return;
    if (running_) {
        const std::lock_guard lock(mutex_);
        if (only.empty()) all_pending_ = true;
        else pending_.insert(pending_.end(), only.begin(), only.end());
        return;
    }
    if (thread_.joinable()) thread_.join();
    running_ = true;
    done_ = 0;
    total_ = 0;
    project::BuildOptions options{.installation = installation_, .version = version_, .only = std::move(only), .rebuild = rebuild};
    options.cancel = &cancel_;
    if (game_files_) options.game = game_files_();
    options.progress = [this](std::size_t done, std::size_t total) {
        done_ = done;
        total_ = total;
    };
    thread_ = std::jthread([this, project = *project_, options] {
        project::BuildReport report;
        try {
            report = project::build_project(project, options);
        } catch (const std::exception& e) {
            report.error = e.what();
        }
        const std::lock_guard lock(mutex_);
        finished_ = std::move(report);
        running_ = false;
    });
}

void ProjectWork::pack() {
    if (!project_ || running_) return;
    if (thread_.joinable()) thread_.join();
    packing_ = true;
    running_ = true;
    thread_ = std::jthread([this, built = output()] {
        Packed packed{.archive = built};
        packed.archive += ".zip";
        try {
            if (!project::pack_built_route(built, packed.error) && packed.error.empty()) packed.error = utf8(built);
        } catch (const std::exception& e) {
            packed.error = e.what();
        }
        const std::lock_guard lock(mutex_);
        packed_ = std::move(packed);
        running_ = false;
    });
}

void ProjectWork::convert(const std::string& route, const fs::path& folder, const std::string& id, const bool with_mods,
                          const bool native_terrain) {
    if (running_ || converting_) return;
    if (thread_.joinable()) thread_.join();
    converting_ = true;
    running_ = true;
    done_ = 0;
    total_ = 0;
    say(trf("converting ROUTES/%s into %s", route.c_str(), utf8(folder).c_str()));
    route_convert::Options options{
        .root = installation_, .route = route, .project = folder, .id = id, .with_mods = with_mods, .native_terrain = native_terrain};
    options.progress = [this](std::size_t done, std::size_t total) {
        done_ = done;
        total_ = total;
    };
    thread_ = std::jthread([this, options] {
        auto report = route_convert::Report{};
        try {
            report = route_convert::convert_route(options);
        } catch (const std::exception& e) {
            report.error = e.what();
        }
        const std::lock_guard lock(mutex_);
        converted_ = Converted{options.project,          report.error,         report.tiles,
                               report.objects,           report.copied,        report.carried_tiles,
                               options.native_terrain,   report.terrain_tiles, report.terrain_failed};
        converted_->track_made = report.track_made;
        converted_->track_error = report.track_error;
        converted_->track_pieces = report.track_pieces;
        converted_->track_alignments = report.track_alignments;
        converted_->track_joints = report.track_joints;
        converted_->track_free_ends = report.track_free_ends;
        converted_->track_off = report.track_missing_objects + report.track_unknown_shapes + report.track_off_objects;
        converted_->track_left = report.track_links_left;
        converted_->track_signals = report.track_signals;
        converted_->track_signal_heads = report.track_signal_heads;
        converted_->track_signal_heads_kept = report.track_signal_heads_kept;
        converted_->track_signal_links_not_ahead = report.track_signal_links_not_ahead;
        converted_->track_units = report.track_units;
        converted_->track_units_matched = report.track_units_matched;
        converted_->track_units_named = report.track_units_named;
        converted_->track_units_named_matched = report.track_units_named_matched;
        converted_->track_speed_posts = report.track_speed_posts;
        converted_->track_speed_post_items = report.track_speed_post_items;
        converted_->track_speed_post_items_kept = report.track_speed_post_items_kept;
        converted_->track_platforms = report.track_platforms;
        converted_->track_sidings = report.track_sidings;
        converted_->track_spans_kept = report.track_spans_kept;
        converted_->track_crossings = report.track_crossings;
        converted_->track_crossing_items = report.track_crossing_items;
        converted_->track_crossing_items_kept = report.track_crossing_items_kept;
        running_ = false;
    });
}

std::string project_words(const std::string& message) {
    for (const std::string_view what : {": a project is there already", ": not found"})
        if (message.ends_with(what)) return message.substr(0, message.size() - what.size()) + ": " + tr(std::string(what.substr(2)).c_str());
    return words(message);
}

std::vector<std::string> ProjectWork::installed_routes() const {
    std::vector<std::string> routes;
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(installation_ / "ROUTES", ec)) {
        if (!entry.is_directory(ec)) continue;
        bool trk = false;
        for (const auto& file : fs::directory_iterator(entry.path(), ec))
            if (file.is_regular_file(ec) && core::fold_case(utf8(file.path().extension())) == ".trk") trk = true;
        if (trk) routes.push_back(utf8(entry.path().filename()));
    }
    std::sort(routes.begin(), routes.end());
    return routes;
}

void ProjectWork::update() {
    // A conversion done: the host opens its project.
    std::optional<Converted> converted;
    {
        const std::lock_guard lock(mutex_);
        converted = std::exchange(converted_, std::nullopt);
    }
    if (converted) {
        if (thread_.joinable()) thread_.join();
        converting_ = false;
        for (const auto& t : converted->carried_tiles) say(trf("converting: carried as it is: %s", t.c_str()));
        if (!converted->error.empty()) {
            say(trf("converting: %s", converted->error.c_str()));
        } else {
            say(trf("converted: %zu tiles (%zu objects) made scenes, %zu files carried", converted->tiles, converted->objects,
                    converted->copied));
            if (converted->native_terrain) {
                say(trf("converted: %zu terrain tiles made openRTS's own", converted->terrain_tiles));
                for (const auto& t : converted->terrain_failed) say(trf("converting: a terrain tile left MSTS's: %s", t.c_str()));
            }
            if (converted->track_made) {
                say(trf("converted: the track scene: %zu pieces, %zu alignments, %zu joints, %zu free ends", converted->track_pieces,
                        converted->track_alignments, converted->track_joints, converted->track_free_ends));
                if (converted->track_off > 0)
                    say(trf("converting: %zu runs of TDB sections not on their world objects made alignments", converted->track_off));
                if (converted->track_left > 0)
                    say(trf("converting: %zu TDB links not joined (the ends over half a metre apart, or joined already)",
                            converted->track_left));
                if (converted->track_signals > 0)
                    say(trf("converted: %zu signals on the track scene's objects (%zu heads there, %zu kept as the TDB has them)",
                            converted->track_signals, converted->track_signal_heads, converted->track_signal_heads_kept));
                if (converted->track_units > 0)
                    say(trf("converted: the signals' names and flags from the .rtsdb: %zu of %zu, names %zu of %zu", converted->track_units_matched,
                            converted->track_units, converted->track_units_named_matched, converted->track_units_named));
                if (converted->track_speed_posts > 0)
                    say(trf("converted: %zu speed posts on the track scene's objects (%zu items there, %zu kept as the TDB has them)",
                            converted->track_speed_posts, converted->track_speed_post_items, converted->track_speed_post_items_kept));
                if (converted->track_platforms + converted->track_sidings > 0)
                    say(trf("converted: %zu platforms and %zu sidings on the track scene's objects (%zu kept as the TDB has them)",
                            converted->track_platforms, converted->track_sidings, converted->track_spans_kept));
                if (converted->track_crossings > 0)
                    say(trf("converted: %zu level crossings on the track scene's objects (%zu items there, %zu kept as the TDB has them)",
                            converted->track_crossings, converted->track_crossing_items, converted->track_crossing_items_kept));
                if (converted->track_signal_links_not_ahead > 0)
                    say(trf("converted: RTS's links not to a switch ahead: %zu (kept as RTS's while their heads stay)",
                            converted->track_signal_links_not_ahead));
            } else if (!converted->track_error.empty()) {
                say(trf("converting: the track scene not made: %s", converted->track_error.c_str()));
            }
            converted_now_ = converted->folder;
        }
    }
    std::vector<project::Source> next; // asked to be built while the thread was busy
    bool next_all = false;
    std::optional<Packed> packed;
    {
        const std::lock_guard lock(mutex_);
        packed = std::exchange(packed_, std::nullopt);
    }
    if (packed) {
        if (thread_.joinable()) thread_.join();
        packing_ = false;
        say(packed->error.empty() ? trf("packed: %s", utf8(packed->archive).c_str()) : trf("packing: %s", packed->error.c_str()));
        packed_told_ = std::move(packed);
        const std::lock_guard lock(mutex_);
        next = std::exchange(pending_, {});
        next_all = std::exchange(all_pending_, false);
    }
    std::optional<project::BuildReport> finished;
    {
        const std::lock_guard lock(mutex_);
        finished = std::exchange(finished_, std::nullopt);
    }
    if (finished) {
        if (thread_.joinable()) thread_.join();
        if (!finished->error.empty()) {
            say(trf("build: %s", finished->error.c_str()));
        } else {
            const std::lock_guard lock(mutex_);
            for (const auto& s : finished->sources) {
                states_[s.source] = s;
                stale_.erase(s.source);
            }
            for (const auto& d : finished->deleted) states_.erase({project::Root::content, d});
            // What the watcher named that is no file to build (a folder, a
            // file gone) is not "changed" any more.
            std::error_code ec;
            for (auto it = stale_.begin(); it != stale_.end();) {
                if (!fs::is_regular_file(project::source_file(*project_, *it), ec)) it = stale_.erase(it);
                else ++it;
            }
        }
        // What an importer has to say of the models just built too, a
        // screenful of it.
        std::size_t said = 0;
        for (const auto& s : finished->sources) {
            const auto name = project::shown_name(s.source);
            if (s.state == project::SourceState::State::failed)
                say(trf("build: %s: %s", name.c_str(), (s.notes.empty() ? s.message : words(s.notes.front())).c_str()));
            else if (s.state == project::SourceState::State::built)
                for (const auto& note : s.notes)
                    if (said++ < 20) say(trf("build: %s: %s", name.c_str(), words(note).c_str()));
        }
        if (finished->error.empty())
            say(trf("build: %zu built, %zu unchanged, %zu failed, %zu deleted", finished->built, finished->skipped, finished->failed,
                    finished->deleted.size()));
        // The project's trains: when there is something new to say of them.
        if (const auto before = built_trains(); finished->error.empty()) {
            const auto& trains = finished->trains;
            if ((!trains.consists.empty() || !trains.cars.empty()) && (trains.consists != before.consists || trains.cars != before.cars))
                say(trf("build: the project's trains in the route: %zu consists, the data of %zu cars", trains.consists.size(), trains.cars.size()));
            if (trains.problems != before.problems)
                for (const auto& problem : trains.problems) say(trf("build: %s", project::train_problem_text(problem).c_str()));
        }
        ++builds_;
        const std::lock_guard lock(mutex_);
        report_ = std::move(finished);
        next = std::exchange(pending_, {});
        next_all = std::exchange(all_pending_, false);
    }
    if ((next_all || !next.empty()) && !running_) {
        if (next_all) next.clear();
        build(std::move(next));
        return;
    }
    // Trains/ made since: watched from now on, what is in it built.
    if (project_ && !trains_watcher_ && std::chrono::steady_clock::now() - trains_looked_ > std::chrono::seconds(1)) {
        watch_trains();
        if (trains_watcher_) {
            const std::lock_guard lock(mutex_);
            changed_.insert({project::Root::trains, {}});
            last_change_ = std::chrono::steady_clock::now();
        }
    }
    // The hot reload: what changed, once it settled (300 ms, as the VFS's).
    if (!auto_build || running_ || !project_) return;
    std::vector<project::Source> changed; // none: every one
    {
        const std::lock_guard lock(mutex_);
        if ((changed_.empty() && !all_changed_) || std::chrono::steady_clock::now() - last_change_ < std::chrono::milliseconds(300)) return;
        if (!all_changed_) changed.assign(changed_.begin(), changed_.end());
        changed_.clear();
        all_changed_ = false;
    }
    build(std::move(changed));
}

std::string ProjectWork::status() const {
    if (converting_) {
        const auto total = total_.load();
        if (total == 0) return tr("converting the route");
        return trf("converting the route %zu / %zu", done_.load(), total);
    }
    if (!project_) return tr("build: no project");
    if (packing_) return trf("%s: packing", project_->id.c_str());
    if (running_) {
        const auto total = total_.load();
        if (total == 0) return trf("%s: building", project_->id.c_str());
        return trf("%s: building %zu / %zu", project_->id.c_str(), done_.load(), total);
    }
    const std::lock_guard lock(mutex_);
    if (!report_) return trf("%s: not built yet (Ctrl+B)", project_->id.c_str());
    if (!report_->error.empty()) return trf("%s: build failed", project_->id.c_str());
    if (report_->failed) return trf("%s: built, %zu failed", project_->id.c_str(), report_->failed);
    if (!stale_.empty()) return trf("%s: %zu changed since the build", project_->id.c_str(), stale_.size());
    if (!report_->trains.problems.empty()) return trf("%s: built, problems with its trains: %zu", project_->id.c_str(), report_->trains.problems.size());
    return trf("%s: built", project_->id.c_str());
}

project::BuiltTrains ProjectWork::built_trains() const {
    const std::lock_guard lock(mutex_);
    return report_ ? report_->trains : project::BuiltTrains{};
}

ProjectWork::SourceView ProjectWork::source(const std::string& relative) const {
    SourceView view;
    const std::lock_guard lock(mutex_);
    const project::Source source{project::Root::content, relative};
    if (const auto it = states_.find(source); it != states_.end()) {
        view.known = true;
        view.state = it->second.state;
        view.message = it->second.message;
        for (const auto& note : it->second.notes) view.words += (view.words.empty() ? "" : "; ") + words(note);
        if (it->second.prefab) view.words = prefab_words(*it->second.prefab);
        if (view.words.empty()) view.words = words(view.message);
    }
    view.stale = stale_.contains(source);
    return view;
}

std::optional<project::BuildReport> ProjectWork::last_report() const {
    const std::lock_guard lock(mutex_);
    return report_;
}

bool ProjectWork::report_waits() const {
    const std::lock_guard lock(mutex_);
    return finished_.has_value();
}

std::vector<project::MovedOutside> ProjectWork::moved_outside() const {
    const std::lock_guard lock(mutex_);
    return report_ ? report_->moved : std::vector<project::MovedOutside>{};
}

bool ProjectWork::forget_moved(const std::vector<std::string>& files) {
    if (!project_ || running_ || !project::forget_gone(*project_, files)) return false;
    ++builds_;
    const std::lock_guard lock(mutex_);
    if (report_)
        std::erase_if(report_->moved, [&](const project::MovedOutside& m) { return std::find(files.begin(), files.end(), m.from) != files.end(); });
    return true;
}

fs::path ProjectWork::output() const { return project_ ? project_->output_for(installation_) : fs::path{}; }

void ProjectWork::drop(const std::vector<fs::path>& files, const fs::path& folder) {
    if (!project_) {
        say(tr("files dropped with no project open: open or make one first (File)"));
        return;
    }
    if (!folder.empty()) {
        waiting_.push_back({files, folder});
        return;
    }
    // By kind, into the project's drop folders.
    std::map<std::string, std::vector<fs::path>> by_kind;
    for (const auto& file : files) by_kind[drop_kind(file)].push_back(file);
    for (auto& [kind, list] : by_kind) {
        const auto it = project_->drop_folders.find(kind);
        const auto target = project_->root / from_utf8(it != project_->drop_folders.end() ? it->second : "Content/Other");
        if (kind == "other")
            for (const auto& file : list) say(trf("%s: not a kind openRTS imports, copied as it is", utf8(file.filename()).c_str()));
        waiting_.push_back({std::move(list), target});
    }
}

void ProjectWork::draw_dialogs() {
    if (waiting_.empty() || !project_) return;
    auto& front = waiting_.front();
    // The first taken name not answered yet.
    std::error_code ec;
    std::map<fs::path, Clash> answers;
    static std::map<fs::path, Clash> given; // this batch's answers
    static std::map<fs::path, Copies> read; // and each of its files with what goes with it, read once
    bool ask = false;
    std::vector<std::string> unused;
    for (const auto& file : front.files) {
        auto known = read.find(file);
        if (known == read.end()) {
            Copies all{{file, file.filename()}};
            if (!fs::is_directory(file, ec))
                for (auto& c : companions(file, unused)) all.push_back(std::move(c));
            known = read.emplace(file, std::move(all)).first;
        }
        for (const auto& [from, relative] : known->second) {
            const auto to = front.folder / relative;
            if (!fs::exists(to, ec) || fs::equivalent(from, to, ec) || given.contains(to)) continue;
            if (for_all_) {
                given[to] = *for_all_;
                continue;
            }
            asked_ = to;
            ask = true;
            break;
        }
        if (ask) break;
    }
    if (ask) {
        if (!ImGui::IsPopupOpen("###drop_clash")) ImGui::OpenPopup("###drop_clash");
        const std::string title = std::string(tr("The name is taken")) + "###drop_clash";
        if (ImGui::BeginPopupModal(title.c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::TextUnformatted(trf("%s is in the project already.", utf8(fs::relative(asked_, project_->root, ec)).c_str()).c_str());
            static bool all = false;
            ImGui::Checkbox(tr("For all the names taken in this drop"), &all);
            std::optional<Clash> answer;
            if (ImGui::Button(tr("Replace"))) answer = Clash::replace;
            ImGui::SameLine();
            if (ImGui::Button(tr("Keep both (a number added)"))) answer = Clash::keep_both;
            ImGui::SameLine();
            if (ImGui::Button(tr("Skip"))) answer = Clash::skip;
            if (answer) {
                given[asked_] = *answer;
                if (all) for_all_ = *answer;
                all = false;
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }
        return;
    }
    // Everything answered: copied, then built.
    auto result = copy_dropped(front.files, front.folder, [&](const fs::path& to) {
        const auto it = given.find(to);
        return it != given.end() ? it->second : Clash::keep_both;
    });
    given.clear();
    read.clear();
    for_all_.reset();
    waiting_.pop_front();
    for (const auto& m : result.missing) say(trf("dropped: missing beside it: %s", m.c_str()));
    for (const auto& e : result.errors) say(trf("dropped: %s", e.c_str()));
    std::vector<project::Source> sources;
    const auto content = project_->content();
    for (const auto& copied : result.copied) {
        const auto relative = fs::relative(copied, content, ec);
        if (!ec && !relative.empty() && *relative.begin() != "..") sources.push_back({project::Root::content, utf8(relative)});
    }
    say(trf("dropped: %zu files copied into %s", result.copied.size(), utf8(fs::relative(front.folder, project_->root, ec)).c_str()));
    if (!sources.empty()) build(sources);
}

} // namespace openrts::editor
