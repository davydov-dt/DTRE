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
        // GLOBAL's and the route's sections with the build's own over them.
        auto sections = *inputs_->sections;
        auto own = formats::parse_track_sections(built->sections_text);
        if (own.ok()) sections.merge(std::move(own));
        network_ = std::make_shared<simulation::TrackNetwork>(built->database, std::move(sections));
    }
    return network_;
}

} // namespace openrts::editor
