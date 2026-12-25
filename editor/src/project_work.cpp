#include "project_work.hpp"

#include <openrts/route_convert/route_convert.hpp>
#include <openrts/core/json5.hpp>
#include <openrts/core/virtual_path.hpp>
#include <openrts/ui/text.hpp>

#include <imgui.h>

#include <algorithm>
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

std::string lower(std::string s) {
    for (auto& c : s)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return s;
}

// The files a .gltf names by "uri" (not data: ones), relative to it.
std::vector<std::string> gltf_uris(const fs::path& file) {
    std::vector<std::string> uris;
    std::ifstream in(file, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    const auto parsed = core::json5::parse(text.str());
    if (!parsed.ok()) return uris;
    for (const char* list : {"buffers", "images"}) {
        const auto* items = parsed.value->find(list);
        if (!items || !items->is_array()) continue;
        for (const auto& item : items->items) {
            const auto* uri = item.find("uri");
            if (!uri || !uri->is_string() || uri->string.rfind("data:", 0) == 0) continue;
            // %20 and the like.
            std::string decoded;
            for (std::size_t i = 0; i < uri->string.size(); ++i) {
                if (uri->string[i] == '%' && i + 2 < uri->string.size()) {
                    decoded += static_cast<char>(std::stoi(uri->string.substr(i + 1, 2), nullptr, 16));
                    i += 2;
                } else {
                    decoded += uri->string[i];
                }
            }
            uris.push_back(decoded);
        }
    }
    return uris;
}

// What goes with a file: (its path, the path relative to the file's folder).
std::vector<std::pair<fs::path, fs::path>> companions(const fs::path& file, std::vector<std::string>& missing) {
    std::vector<std::pair<fs::path, fs::path>> out;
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
        for (const auto& uri : gltf_uris(file)) {
            const auto relative = from_utf8(uri).lexically_normal();
            const auto source = file.parent_path() / relative;
            if (relative.empty() || *relative.begin() == "..") {
                missing.push_back(utf8(file.filename()) + ": " + uri);
                continue;
            }
            if (fs::exists(source, ec)) out.emplace_back(source, relative);
            else missing.push_back(utf8(file.filename()) + ": " + uri);
        }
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
    if (extension == ".s" || extension == ".sd" || extension == ".gltf" || extension == ".glb" || extension == ".bin") return "models";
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
    close();
    project_ = std::move(*loaded);
    const auto text = utf8(folder);
    recent.erase(std::remove(recent.begin(), recent.end(), text), recent.end());
    recent.insert(recent.begin(), text);
    if (recent.size() > 8) recent.resize(8);
    watch();
    say(trf("project %s opened: %s", project_->id.c_str(), text.c_str()));
    return true;
}

bool ProjectWork::create(const fs::path& folder, const std::string& name, const std::string& id, std::string& error) {
    const auto made = project::create_project(folder, name, id, error);
    // Its route described from the start (testers 2026-12-09, v0.66.0: a
    // new project's built route had no .trk, and the editor started on it
    // closed at once).
    if (!made || !project::write_route_scene(*made, error)) return false;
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
    return true;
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
    project_.reset();
    const std::lock_guard lock(mutex_);
    report_.reset();
    finished_.reset();
    states_.clear();
    stale_.clear();
    changed_.clear();
    pending_.clear();
}

void ProjectWork::watch() {
    std::string error;
    const auto content = project_->content();
    watcher_ = core::detail::DirectoryWatcher::create(
        content,
        [this](const core::detail::WatchEvent& event) {
            const std::lock_guard lock(mutex_);
            if (event.overflow) {
                changed_.insert({}); // everything
            } else {
                auto relative = utf8(event.relative);
                if (relative.find(".tmp-") != std::string::npos) return;
                // Import settings count as their source's.
                if (lower(relative).ends_with(".import.json5")) relative.resize(relative.size() - 13);
                changed_.insert(relative);
                stale_.insert(relative);
            }
            last_change_ = std::chrono::steady_clock::now();
        },
        error);
    if (!watcher_) say(trf("the project's folder is not watched (%s): build with Ctrl+B", error.c_str()));
    // Terrain/: a tile's description or one of its images edited elsewhere
    // builds the tile again (project/build.hpp, the terrain rule).
    std::error_code ec;
    if (!fs::is_directory(project_->terrain(), ec)) return;
    terrain_watcher_ = core::detail::DirectoryWatcher::create(
        project_->terrain(),
        [this](const core::detail::WatchEvent& event) {
            const std::lock_guard lock(mutex_);
            if (event.overflow) {
                changed_.insert({});
            } else {
                const auto relative = "Terrain/" + utf8(event.relative);
                if (relative.find(".tmp-") != std::string::npos) return;
                changed_.insert(relative);
            }
            last_change_ = std::chrono::steady_clock::now();
        },
        error);
}

void ProjectWork::build(std::vector<std::string> only, const bool rebuild) {
    if (!project_) return;
    if (running_) {
        const std::lock_guard lock(mutex_);
        if (only.empty()) pending_ = {""};
        else pending_.insert(pending_.end(), only.begin(), only.end());
        return;
    }
    if (thread_.joinable()) thread_.join();
    running_ = true;
    done_ = 0;
    total_ = 0;
    project::BuildOptions options{.installation = installation_, .version = version_, .only = std::move(only), .rebuild = rebuild};
    options.cancel = &cancel_;
    options.progress = [this](std::size_t done, std::size_t total) {
        done_ = done;
        total_ = total;
    };
    thread_ = std::jthread([this, project = *project_, options] {
        auto report = project::build_project(project, options);
        const std::lock_guard lock(mutex_);
        finished_ = std::move(report);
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
        const auto report = route_convert::convert_route(options);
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
    // A conversion done: its project opened and built.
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
            std::string error;
            if (open(converted->folder, error)) {
                build();
                converted_now_ = true;
            } else {
                say(trf("converting: %s", error.c_str()));
            }
        }
    }
    std::optional<project::BuildReport> finished;
    std::vector<std::string> next;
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
            for (const auto& d : finished->deleted) states_.erase(d);
            // What the watcher named that is no file to build (a folder, a
            // file gone) is not "changed" any more.
            std::error_code ec;
            const auto content = project_->content();
            for (auto it = stale_.begin(); it != stale_.end();) {
                if (!fs::is_regular_file(content / from_utf8(*it), ec)) it = stale_.erase(it);
                else ++it;
            }
        }
        for (const auto& s : finished->sources)
            if (s.state == project::SourceState::State::failed) say(trf("build: %s: %s", s.source.c_str(), s.message.c_str()));
        if (finished->error.empty())
            say(trf("build: %zu built, %zu unchanged, %zu failed, %zu deleted", finished->built, finished->skipped, finished->failed,
                    finished->deleted.size()));
        const std::lock_guard lock(mutex_);
        report_ = std::move(finished);
        next = std::exchange(pending_, {});
    }
    if (!next.empty() && !running_) {
        if (std::find(next.begin(), next.end(), std::string{}) != next.end()) build();
        else build(next);
        return;
    }
    // The hot reload: what changed, once it settled (300 ms, as the VFS's).
    if (!auto_build || running_ || !project_) return;
    std::vector<std::string> changed;
    {
        const std::lock_guard lock(mutex_);
        if (changed_.empty() || std::chrono::steady_clock::now() - last_change_ < std::chrono::milliseconds(300)) return;
        const bool all = changed_.contains(std::string{});
        if (!all) changed.assign(changed_.begin(), changed_.end());
        changed_.clear();
        if (all) changed.clear();
    }
    build(changed);
}

std::string ProjectWork::status() const {
    if (converting_) {
        const auto total = total_.load();
        if (total == 0) return tr("converting the route");
        return trf("converting the route %zu / %zu", done_.load(), total);
    }
    if (!project_) return tr("build: no project");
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
    return trf("%s: built", project_->id.c_str());
}

ProjectWork::SourceView ProjectWork::source(const std::string& relative) const {
    SourceView view;
    const std::lock_guard lock(mutex_);
    if (const auto it = states_.find(relative); it != states_.end()) {
        view.known = true;
        view.state = it->second.state;
        view.message = it->second.message;
    }
    view.stale = stale_.contains(relative);
    return view;
}

std::optional<project::BuildReport> ProjectWork::last_report() const {
    const std::lock_guard lock(mutex_);
    return report_;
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
    bool ask = false;
    std::vector<std::string> unused;
    for (const auto& file : front.files) {
        std::vector<std::pair<fs::path, fs::path>> all{{file, file.filename()}};
        if (!fs::is_directory(file, ec))
            for (auto& c : companions(file, unused)) all.push_back(std::move(c));
        for (const auto& [from, relative] : all) {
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
    for_all_.reset();
    waiting_.pop_front();
    for (const auto& m : result.missing) say(trf("dropped: missing beside it: %s", m.c_str()));
    for (const auto& e : result.errors) say(trf("dropped: %s", e.c_str()));
    std::vector<std::string> sources;
    const auto content = project_->content();
    for (const auto& copied : result.copied) {
        const auto relative = fs::relative(copied, content, ec);
        if (!ec && !relative.empty() && *relative.begin() != "..") sources.push_back(utf8(relative));
    }
    say(trf("dropped: %zu files copied into %s", result.copied.size(), utf8(fs::relative(front.folder, project_->root, ec)).c_str()));
    if (!sources.empty()) build(sources);
}

} // namespace openrts::editor
