// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// What bones move in the scene (docs/animation.md): the animation graphs
// read from their files, and again when these change; everybody who plays
// one; their bones worked out once a frame, for all those to be drawn at
// once, on the frame's workers.

#include <cstdint>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include <glm/mat4x4.hpp>

#include <openrts/anim/crowd.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/core/virtual_path.hpp>
#include <openrts/graph/document.hpp>
#include <openrts/renderer/model_renderer.hpp>
#include <openrts/renderer/task_pool.hpp>

namespace openrts::viewer {

// One of them.
struct AnimatedFigure {
    explicit AnimatedFigure(std::shared_ptr<const anim::Program> program, const std::uint32_t seed) : body(std::move(program), seed) {}

    anim::Figure body;
    std::uint64_t frame = 0; // AnimatedFigures::frame() it was last worked out in
    double time = 0.0;       // AnimatedFigures::time() then
    // Where it stood when it was last submitted, and in which frame.
    glm::mat4 stood{1.0f};
    std::uint64_t stood_frame = 0;
};

class AnimatedFigures {
public:
    explicit AnimatedFigures(std::shared_ptr<const core::Vfs> vfs) : vfs_(std::move(vfs)) {}

    // Somebody who plays the graph of a file on a rig, `seed` its own
    // chance. Null: the file is not there or does not do (said in the log
    // once; asked again it may be right by then).
    [[nodiscard]] std::shared_ptr<AnimatedFigure> make(const core::VirtualPath& graph, const std::shared_ptr<const anim::Rig>& rig, std::uint32_t seed,
                                                       const std::shared_ptr<const core::Vfs>& files = nullptr);
    // As a model with bones does by itself: by the graph beside it
    // (MAN.glb, MAN.animgraph.json5), else its first clip over and over.
    // Null: it has no clips.
    [[nodiscard]] std::shared_ptr<AnimatedFigure> make_beside(const core::VirtualPath& model, const std::shared_ptr<const anim::Rig>& rig, std::uint32_t seed,
                                                              const std::shared_ptr<const core::Vfs>& files = nullptr);

    // A new frame, `seconds` after the last one.
    void begin(float seconds) noexcept {
        ++frame_;
        seconds_ = seconds;
        time_ += seconds;
    }
    // The bones of these as they are in this frame (their `distance` set);
    // for one that was worked out in it already nothing.
    void work_out(std::span<AnimatedFigure* const> figures, renderer::TaskPool* pool);
    // Then drawn, the model standing at `place`. `steady`: it stood there a
    // frame ago too, whatever the scene's origin did.
    void submit(renderer::ModelRenderer& renderer, renderer::RenderModel& model, AnimatedFigure& figure, const glm::mat4& place, bool steady,
                bool shadow_only = false) const;

    // Files that changed: their graphs are read again, and everybody goes on
    // by the new one; one that is wrong now is said, the old one stays.
    void notify_changes(std::span<const core::VirtualPath> changed);

    [[nodiscard]] std::uint64_t frame() const noexcept { return frame_; }
    [[nodiscard]] float seconds() const noexcept { return seconds_; }
    // How many were worked out in this frame, and in what time.
    [[nodiscard]] std::size_t worked_out() const noexcept { return count_frame_ == frame_ ? count_ : 0; }
    [[nodiscard]] float milliseconds() const noexcept { return count_frame_ == frame_ ? milliseconds_ : 0.0f; }

private:
    struct Graph {
        core::VirtualPath path;
        std::shared_ptr<const core::Vfs> files;
        std::shared_ptr<const anim::Rig> rig;
        std::shared_ptr<const anim::Program> program; // null: none that does
        bool there = false;                           // the file
        bool told = false;                            // that it is not
        std::string key;                              // the file's, any case
        std::vector<std::weak_ptr<AnimatedFigure>> players;
    };
    void read(Graph& graph) const;
    [[nodiscard]] Graph& graph_of(const core::VirtualPath& path, const std::shared_ptr<const anim::Rig>& rig, const std::shared_ptr<const core::Vfs>& files);
    [[nodiscard]] std::shared_ptr<AnimatedFigure> play(Graph& graph, std::uint32_t seed) const;

    std::shared_ptr<const core::Vfs> vfs_;
    std::map<std::pair<std::string, const anim::Rig*>, Graph> graphs_; // by the file and the rig (kept by Graph::rig)
    std::vector<anim::Figure*> due_;
    std::uint64_t frame_ = 1, count_frame_ = 0;
    float seconds_ = 0.0f;
    double time_ = 0.0;
    std::size_t count_ = 0;
    float milliseconds_ = 0.0f;
};

} // namespace openrts::viewer
