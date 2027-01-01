// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The map editor's train paths (docs/editor.md stage 5, "Train paths"): the
// Track objects tool with "a train path" chosen. A click on the track
// starts a path, the next one ends it, Shift+click puts a point it runs
// through; the way between them is found on the track as the build would
// build it (project/train_paths.hpp) and shown on the rails with its
// switches while the mouse moves, or where it breaks. A chosen path's
// points are dragged along the track, its line pulled onto another one; F
// turns it round. The paths are the track scene's objects
// (track/train_paths.hpp), their steps on its undo; the build writes them
// into the route as .pat files.

#include <openrts/core/json5.hpp>
#include <openrts/editor/world.hpp>
#include <openrts/mcp/endpoint.hpp>
#include <openrts/project/train_paths.hpp>
#include <openrts/track/attach.hpp>
#include <openrts/track/train_paths.hpp>

#include <imgui.h>

#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include <glm/vec3.hpp>

namespace openrts::editor {

class TrackObjectTools;
class TrackTools;

// A path's words: its name, its start and its end.
struct TrainPathWords {
    std::string name, start, end;
    bool operator==(const TrainPathWords&) const = default;
};

class TrainPathTools {
public:
    TrainPathTools(TrackObjectTools& objects, TrackTools& track) : objects_(objects), track_(track) {}
    TrainPathTools(const TrainPathTools&) = delete;
    TrainPathTools& operator=(const TrainPathTools&) = delete;

    // The tool's parts (TrackObjectTools calls them while a path is what a
    // click places).
    void draw_in_picture(ImVec2 pos, ImVec2 size, bool hovered, const std::optional<glm::dvec3>& cursor);
    void draw_ui();
    bool turn_key(); // F: the chosen path turned round (true: there was one)
    bool escape();   // the last point taken back, a drag dropped
    // Ctrl+Z: the new path's last point taken back, a drag dropped; `again`
    // (Ctrl+Y): the point put again. True: the key is the path's own.
    bool line_key(bool again);
    void leave();  // another tool or kind: a drag is dropped, a new path's points wait
    void forget(); // another project: they go too
    [[nodiscard]] bool has_mouse() const noexcept { return has_mouse_; }
    [[nodiscard]] std::string status() const;
    void add_tools(mcp::Endpoint& endpoint);

    // The work itself (the picture, MCP, the tests).
    // The way through the points on the track as the build would build it,
    // a turn put among them where the train has to run past a switch and
    // come back (its `problem` when there is none).
    project::TrainPathWay complete(std::vector<track::TrainPathPoint>& points);
    // A path made (one step), words not given worked out of the stations
    // and sidings by its ends. None with `error` when it has no way.
    std::optional<ObjectKey> draw(std::vector<track::TrainPathPoint> points, TrainPathWords words, const std::string& step, std::string& error);
    // A path's points, words and file set (one step): "" or why not.
    std::string set_points(const ObjectKey& key, std::vector<track::TrainPathPoint> points, const std::string& step);
    std::string set_words(const ObjectKey& key, const TrainPathWords& words, const std::string& step);
    std::string set_file(const ObjectKey& key, const std::string& file, const std::string& step);
    // The way back over the same rails: in the path's place, or a path of
    // its own beside it (its key).
    std::string turn_round(const ObjectKey& key, const std::string& step);
    std::optional<ObjectKey> way_back(const ObjectKey& key, std::string name, std::string& error);
    // The scene's path chosen last.
    [[nodiscard]] std::optional<ObjectKey> chosen() const;
    // Its way on the track now (null: no such path, or the track not built).
    [[nodiscard]] const project::TrainPathWay* way(const ObjectKey& key);
    // The path as the build writes it (its way must be there): Play's.
    [[nodiscard]] formats::TrainPath file(const ObjectKey& key);
    // The first of the scene's paths with a way, by their files' names.
    [[nodiscard]] std::optional<ObjectKey> first();
    // The station, or the siding, whose platform a route place lies by ("" none near).
    [[nodiscard]] std::string name_near(const glm::dvec3& place);
    // The project's own .pat files (Content/PATHS), without their extension.
    [[nodiscard]] std::vector<std::string> own_files() const;

private:
    // Rails' lines of a way, one a run.
    using Lines = std::vector<std::vector<glm::dvec3>>;
    // What the cursor would make, found again when its place changes.
    struct Preview {
        std::vector<track::TrainPathPoint> asked, points; // as asked, and with the turns put in
        project::TrainPathWay way;
        Lines lines;
        std::uint64_t generation = 0; // the built track's
        double took_ms = 0.0;
        std::chrono::steady_clock::time_point at{};
    };
    // A chosen path's point held by the mouse, or a new one pulled out of
    // its line before point `index`.
    struct Grab {
        std::size_t index = 0;
        bool insert = false;
        ImVec2 from{};
        track::TrackPlaceFound place;
        bool dragging = false;
    };
    struct Drawn {
        std::vector<track::TrainPathPoint> points;
        std::uint64_t generation = 0;
        Lines lines;
    };
    struct Row {
        scene::ObjectId id = 0;
        std::string name;
        double length = 0.0;
        bool ok = false;
    };

    TrackObjectTools& objects_;
    TrackTools& track_;
    std::vector<track::TrainPathPoint> draft_; // a new path's points so far
    std::vector<std::vector<track::TrainPathPoint>> taken_; // as they were before each point taken back
    std::optional<Grab> grab_;
    std::optional<Preview> preview_;
    std::map<scene::ObjectId, Drawn> drawn_;
    std::vector<Row> rows_;
    std::set<scene::ObjectId> shown_; // the paths whose start the picture shows
    bool has_mouse_ = false;
    std::string line_, result_;

    // The scene's paths with their ways (the last ones while a step is open).
    const std::vector<project::TrainPathFound>& ways();
    const Lines& lines(const project::TrainPathFound& path);
    const Preview& preview(const std::vector<track::TrainPathPoint>& points);
    std::string edit(const ObjectKey& key, const std::function<void(scene::Object&, track::TrackTrainPath&)>& change, const std::string& step);
    // After a step on paths alone: the built track and the track's lines stay good.
    void rails_stay(std::uint64_t before);
    void chosen_ui(const ObjectKey& key, scene::Object& object, const track::TrackTrainPath& path);
    [[nodiscard]] core::json5::Value describe(const ObjectKey& key, bool details);
};

// A way's length and switches, and a problem, in the interface's language.
[[nodiscard]] std::string train_path_way_text(const project::TrainPathWay& way);
[[nodiscard]] std::string train_path_problem_text(const project::TrainPathProblem& problem);

} // namespace openrts::editor
