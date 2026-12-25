#pragma once

// The editor's project (docs/editor.md, 2.3): opening and making one, the
// build in the background (Ctrl+B), the hot reload's partial build when a
// source changes, the project's sources with their state in "Assets", and
// files dropped in from Explorer.

#include <openrts/core/directory_watcher.hpp>
#include <openrts/project/build.hpp>
#include <openrts/project/project.hpp>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace openrts::editor {

// How a dropped file whose name is taken is copied.
enum class Clash : std::uint8_t { replace, keep_both, skip };

// Copies `files` (folders whole) into `folder`, each with what it needs: a
// .s with its .sd, .openrts and .material.json5 beside it; a .gltf with
// the files its "uri"s name. `decide` is asked for each name taken (nullopt:
// ask later, the file waits in `waiting`). Returns the copies made
// (relative to `base`, '/'), `missing` what a file names but was not there.
struct DropResult {
    std::vector<std::filesystem::path> copied;
    std::vector<std::string> missing;
    std::vector<std::string> errors;
};
[[nodiscard]] DropResult copy_dropped(const std::vector<std::filesystem::path>& files, const std::filesystem::path& folder,
                                      const std::function<Clash(const std::filesystem::path& taken)>& decide);
// The folder kind a dropped file goes to on the game view: models,
// textures, sounds, scripts, other.
[[nodiscard]] const char* drop_kind(const std::filesystem::path& file);
// "name (2).ext", the first free one in its folder.
[[nodiscard]] std::filesystem::path numbered_copy(const std::filesystem::path& taken);

class ProjectWork {
public:
    ProjectWork() = default;
    ~ProjectWork();

    void set_installation(std::filesystem::path root) { installation_ = std::move(root); }
    [[nodiscard]] const std::filesystem::path& installation() const noexcept { return installation_; }
    void set_version(std::string version) { version_ = std::move(version); }

    [[nodiscard]] const std::optional<project::Project>& project() const noexcept { return project_; }
    bool open(const std::filesystem::path& folder, std::string& error);
    bool create(const std::filesystem::path& folder, const std::string& name, const std::string& id, std::string& error);
    void close();
    // The track's limits (the checks', stage 4 part 5) set and project.json5
    // written; false with `error`.
    bool set_track_limits(const project::TrackLimits& limits, std::string& error);
    // What "Add ground" gives a new tile set and project.json5 written.
    bool set_new_ground(const project::NewGround& ground, std::string& error);
    // project.json5's start_tile set (and written): the first ground made
    // by relief from geodata in a project with none (docs/editor.md stage 7).
    bool set_start_tile(std::int32_t tile_x, std::int32_t tile_z, std::string& error);

    // File > Convert an RTS route: the route made a project in `folder` in
    // the background (route_convert), then opened and built; with
    // `native_terrain` its terrain made openRTS's own too (3.5).
    void convert(const std::string& route, const std::filesystem::path& folder, const std::string& id, bool with_mods,
                 bool native_terrain = false);
    [[nodiscard]] bool converting() const noexcept { return converting_.load(); }
    // A conversion just ended with its project open (once).
    [[nodiscard]] bool take_converted() noexcept { return std::exchange(converted_now_, false); }
    // The installation's routes (ROUTES' folders with a .trk).
    [[nodiscard]] std::vector<std::string> installed_routes() const;

    // Starts a build (none while one runs): every source, or `only`'s.
    void build(std::vector<std::string> only = {}, bool rebuild = false);
    [[nodiscard]] bool building() const noexcept { return running_.load(); }
    // Each frame: a finished build taken in, a partial one started when
    // sources changed and settled (auto build).
    void update();
    bool auto_build = true;

    // The status bar's text, translated.
    [[nodiscard]] std::string status() const;
    // A source's state ("" none yet), and its message.
    struct SourceView {
        project::SourceState::State state{};
        bool known = false;
        bool stale = false; // changed since the last build
        std::string message;
    };
    [[nodiscard]] SourceView source(const std::string& relative) const;
    [[nodiscard]] std::optional<project::BuildReport> last_report() const;
    [[nodiscard]] std::filesystem::path output() const;

    // Files dropped: copied into `folder` (inside the project), or by kind
    // into the project's drop folders when `folder` is empty; then built.
    void drop(const std::vector<std::filesystem::path>& files, const std::filesystem::path& folder);
    // A name taken while copying: the question shown (draw_dialogs).
    void draw_dialogs();

    std::vector<std::string> recent; // project folders, the latest first
    std::vector<std::string> log;    // what the project's work said, translated (the Assets window shows the last lines)

private:
    void watch();
    void say(std::string line);

    std::filesystem::path installation_;
    std::string version_;
    std::optional<project::Project> project_;
    std::jthread thread_;
    std::atomic<bool> running_{false}, cancel_{false}, converting_{false};
    struct Converted {
        std::filesystem::path folder;
        std::string error;
        std::size_t tiles = 0, objects = 0, copied = 0;
        std::vector<std::string> carried_tiles;
        bool native_terrain = false;
        std::size_t terrain_tiles = 0;
        std::vector<std::string> terrain_failed;
        // The track scene (docs/editor.md stage 4).
        bool track_made = false;
        std::string track_error;
        std::size_t track_pieces = 0, track_alignments = 0, track_joints = 0, track_free_ends = 0;
        std::size_t track_off = 0;  // TDB sections made alignments: object missing, shape unknown, off it
        std::size_t track_left = 0; // TDB links not joined
        std::size_t track_signals = 0, track_signal_heads = 0, track_signal_heads_kept = 0, track_signal_links_not_ahead = 0;
        std::size_t track_speed_posts = 0, track_speed_post_items = 0, track_speed_post_items_kept = 0;
        std::size_t track_platforms = 0, track_sidings = 0, track_spans_kept = 0;
        std::size_t track_crossings = 0, track_crossing_items = 0, track_crossing_items_kept = 0;
    };
    std::optional<Converted> converted_;
    bool converted_now_ = false;
    std::atomic<std::size_t> done_{0}, total_{0};
    mutable std::mutex mutex_;
    std::optional<project::BuildReport> report_, finished_;
    std::map<std::string, project::SourceState> states_;
    std::set<std::string> stale_;
    std::set<std::string> changed_; // since the last partial build (watcher thread)
    std::chrono::steady_clock::time_point last_change_{};
    std::unique_ptr<core::detail::DirectoryWatcher> watcher_;
    // Terrain/'s (its tiles' descriptions and images, "Terrain/..." names).
    std::unique_ptr<core::detail::DirectoryWatcher> terrain_watcher_;
    std::vector<std::string> pending_; // a build asked while one ran

    // Dropped files waiting for an answer about a taken name.
    struct Waiting {
        std::vector<std::filesystem::path> files;
        std::filesystem::path folder;
    };
    std::deque<Waiting> waiting_;
    std::optional<Clash> for_all_;
    bool ask_open_ = false;
    std::filesystem::path asked_;
};

} // namespace openrts::editor
