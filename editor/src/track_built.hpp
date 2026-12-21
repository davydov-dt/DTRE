#pragma once

// The track scene built as the project's build would build it
// (docs/editor.md stage 4, parts 6 and 7; project/build.hpp), for the
// Problems window (the build's notes) and the Track map (its network):
// the inputs read once per project (again when the last build's numbers,
// Scenes/track_ids.json5, change), the track built again only when the
// track scene changed (World::track_revision), on the editor's thread
// (about 50 to 120 ms on Kuban's track).

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>

#include <openrts/project/build.hpp>
#include <openrts/simulation/track_network.hpp>
#include <openrts/track/build.hpp>

namespace openrts::editor {

struct TrackFrame;

class TrackBuilt {
public:
    // The track built for the track scene as it is now (built again when
    // it changed); null with error() when it cannot be.
    const track::BuiltTrack* get(const TrackFrame& frame);
    // The game's network of it (made when first asked after a build; kept
    // by whoever holds it past the next build); null without a build.
    std::shared_ptr<simulation::TrackNetwork> network(const TrackFrame& frame);
    [[nodiscard]] const std::string& error() const noexcept { return error_; }
    [[nodiscard]] double took_ms() const noexcept { return took_ms_; }
    // Grows with every build (the windows' caches).
    [[nodiscard]] std::uint64_t generation() const noexcept { return generation_; }
    void reset();
    // The inputs read again with the next build (own pieces' files changed).
    void read_inputs_again() noexcept { inputs_.reset(); }

private:
    std::string project_;
    std::optional<project::TrackInputs> inputs_;
    std::filesystem::file_time_type ids_stamp_{};
    std::uint64_t revision_ = 0;
    std::optional<track::BuiltTrack> built_;
    std::shared_ptr<simulation::TrackNetwork> network_;
    bool network_made_ = false;
    std::string error_;
    double took_ms_ = 0.0;
    std::uint64_t generation_ = 0;
};

} // namespace openrts::editor
