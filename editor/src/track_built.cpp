#include "track_built.hpp"

#include "track_tools.hpp"

#include <openrts/core/core.hpp>
#include <openrts/editor/world.hpp>

namespace openrts::editor {

void TrackBuilt::reset() {
    project_.clear();
    inputs_.reset();
    ids_stamp_ = {};
    revision_ = 0;
    built_.reset();
    network_.reset();
    network_made_ = false;
    finder_.reset();
    paths_.clear();
    paths_found_ = false;
    ways_.clear();
    error_.clear();
    took_ms_ = 0.0;
    ++generation_;
}

const track::BuiltTrack* TrackBuilt::get(const TrackFrame& frame) {
    namespace fs = std::filesystem;
    if (!frame.project || !frame.world || !frame.world->active()) {
        if (!project_.empty()) reset();
        error_ = "no project open";
        return nullptr;
    }
    // The project and where its inputs come from.
    const auto root = core::path_text(frame.project->root) + "|" + core::path_text(frame.installation) + "|" + core::path_text(frame.output);
    if (root != project_) {
        reset();
        project_ = root;
    }
    // The inputs again when a build wrote the numbers.
    std::error_code ec;
    const auto ids = frame.project->scenes() / track::track_ids_file_name;
    const auto stamp = fs::exists(ids, ec) ? fs::last_write_time(ids, ec) : fs::file_time_type{};
    bool stale = frame.world->track_revision() != revision_;
    if (!inputs_ || stamp != ids_stamp_) {
        inputs_ = project::read_track_inputs(*frame.project, frame.installation, frame.output);
        ids_stamp_ = stamp;
        stale = true;
    }
    if (!stale) return built_ ? &*built_ : nullptr;
    revision_ = frame.world->track_revision();
    built_.reset();
    network_.reset();
    network_made_ = false;
    finder_.reset();
    paths_.clear();
    paths_found_ = false;
    ways_.clear();
    ++generation_;
    error_.clear();
    if (!inputs_->ok()) {
        error_ = inputs_->error;
        return nullptr;
    }
    const auto* scene = frame.world->scene(SceneKey::track_scene());
    if (!scene) {
        error_ = "the track scene did not read";
        return nullptr;
    }
    const auto started = std::chrono::steady_clock::now();
    auto built = project::build_project_track(*scene, *inputs_);
    took_ms_ = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
    if (!built.ok()) {
        error_ = built.error;
        return nullptr;
    }
    built_ = std::move(built);
    return &*built_;
}

std::shared_ptr<simulation::TrackNetwork> TrackBuilt::network(const TrackFrame& frame) {
    const auto* built = get(frame);
    if (!built) return nullptr;
    if (!network_made_) {
        network_made_ = true;
        network_ = project::built_track_network(*inputs_, *built);
    }
    return network_;
}

std::shared_ptr<const project::TrainPathFinder> TrackBuilt::path_finder(const TrackFrame& frame) {
    const auto network = this->network(frame);
    if (!network) return nullptr;
    if (!finder_) finder_ = std::make_shared<const project::TrainPathFinder>(network, *built_);
    return finder_;
}

const std::vector<project::TrainPathFound>& TrackBuilt::train_paths(const TrackFrame& frame) {
    if (!get(frame)) return paths_; // empty: no build
    if (paths_found_) return paths_;
    paths_found_ = true;
    paths_.clear();
    auto before = std::move(ways_);
    ways_.clear();
    const auto* scene = frame.world->scene(SceneKey::track_scene());
    // A track with no paths needs no network for them.
    const auto finder = scene && project::has_train_paths(*scene) ? path_finder(frame) : nullptr;
    if (!finder) return paths_;
    const auto pieces = track::library_piece_source(inputs_->sections, inputs_->pieces);
    for (const auto* object : scene->ordered()) {
        const auto* path = object->get<track::TrackTrainPath>();
        if (!path || !object->active_in_hierarchy()) continue;
        auto was = before.find(object->id());
        auto way = was != before.end() && was->second.first == path->points ? std::move(was->second.second)
                                                                           : finder->find(*scene, pieces, path->points, object->name);
        paths_.push_back({object->id(), object->name, way});
        ways_.emplace(object->id(), std::pair{path->points, std::move(way)});
    }
    return paths_;
}

void TrackBuilt::train_paths_changed(const std::uint64_t from, const std::uint64_t to) {
    if (!built_ || revision_ != from) return;
    revision_ = to;
    paths_found_ = false;
}

} // namespace openrts::editor
