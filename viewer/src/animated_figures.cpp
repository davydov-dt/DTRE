// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "animated_figures.hpp"

#include <algorithm>
#include <chrono>
#include <functional>
#include <iostream>
#include <optional>
#include <utility>

#include <openrts/anim/clip.hpp>
#include <openrts/anim/program.hpp>
#include <openrts/anim/schema.hpp>
#include <openrts/core/profile.hpp>

#include "ui_text.hpp"

namespace openrts::viewer {

void AnimatedFigures::read(Graph& graph) const {
    const auto text = graph.files->read(graph.path);
    graph.there = text.has_value();
    if (!text) return;
    std::vector<graph::Message> messages;
    const auto document = graph::read(*text, messages);
    auto program = document && !graph::has_errors(messages) ? anim::make_program(*document, graph.rig, messages) : nullptr;
    // All of them at once: a file is put right in one go.
    for (const auto& message : messages) std::cout << trf("animation graph %s: %s", graph.path.str().c_str(), message.shown().c_str()) << std::endl;
    if (program) graph.program = std::move(program);
}

AnimatedFigures::Graph& AnimatedFigures::graph_of(const core::VirtualPath& path, const std::shared_ptr<const anim::Rig>& rig,
                                                  const std::shared_ptr<const core::Vfs>& files) {
    // A mod's own files are apart from the game's.
    auto key = files && files != vfs_ ? std::to_string(reinterpret_cast<std::uintptr_t>(files.get())) + "|" + path.key() : path.key();
    const auto [it, fresh] = graphs_.try_emplace({std::move(key), rig.get()});
    auto& graph = it->second;
    if (fresh) {
        graph.path = path;
        graph.key = path.key();
        graph.files = files ? files : vfs_;
        graph.rig = rig;
        read(graph);
    }
    return graph;
}

std::shared_ptr<AnimatedFigure> AnimatedFigures::play(Graph& graph, const std::uint32_t seed) const {
    if (!graph.program) return nullptr;
    auto figure = std::make_shared<AnimatedFigure>(graph.program, seed);
    figure->time = time_;
    std::erase_if(graph.players, [](const auto& player) { return player.expired(); });
    graph.players.push_back(figure);
    return figure;
}

std::shared_ptr<AnimatedFigure> AnimatedFigures::make(const core::VirtualPath& path, const std::shared_ptr<const anim::Rig>& rig, const std::uint32_t seed,
                                                      const std::shared_ptr<const core::Vfs>& files) {
    if (!rig) return nullptr;
    auto& graph = graph_of(path, rig, files);
    if (!graph.there && !graph.program && !std::exchange(graph.told, true))
        std::cout << trf("animation graph %s: no such file", path.str().c_str()) << std::endl;
    return play(graph, seed);
}

std::shared_ptr<AnimatedFigure> AnimatedFigures::make_beside(const core::VirtualPath& model, const std::shared_ptr<const anim::Rig>& rig, const std::uint32_t seed,
                                                             const std::shared_ptr<const core::Vfs>& files) {
    if (!rig || rig->clips.empty()) return nullptr;
    const auto beside = core::VirtualPath::parse(std::string(model.with_extension("").str()) + std::string(anim::graph_extension));
    if (!beside) return nullptr;
    auto& graph = graph_of(*beside, rig, files);
    if (!graph.program && !graph.there) graph.program = anim::play_one(rig, rig->clips.front());
    return play(graph, seed);
}

void AnimatedFigures::work_out(const std::span<AnimatedFigure* const> figures, renderer::TaskPool* pool) {
    OPENRTS_ZONE("animated figures: bones");
    due_.clear();
    for (auto* figure : figures) {
        if (figure->frame == frame_) continue;
        figure->frame = frame_;
        // The frames nobody asked for it in.
        figure->body.missed = static_cast<float>((std::max)(time_ - figure->time - seconds_, 0.0));
        figure->time = time_;
        due_.push_back(&figure->body);
    }
    if (due_.empty()) return;
    const auto began = std::chrono::steady_clock::now();
    anim::Spread spread;
    if (pool && pool->threads() > 1 && due_.size() >= 24) {
        spread = [pool](const std::size_t count, const std::function<void(std::size_t, std::size_t)>& work) {
            const auto pieces = (std::min)(pool->threads() + 1, (count + 7) / 8);
            std::vector<std::function<void()>> tasks;
            for (std::size_t k = 0; k < pieces; ++k)
                tasks.emplace_back([&work, from = count * k / pieces, to = count * (k + 1) / pieces] { work(from, to); });
            pool->start(std::move(tasks));
            pool->wait();
        };
    }
    anim::update(due_, seconds_, spread);
    if (count_frame_ != frame_) {
        count_frame_ = frame_;
        count_ = 0;
        milliseconds_ = 0.0f;
    }
    count_ += due_.size();
    milliseconds_ += std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - began).count();
}

void AnimatedFigures::submit(renderer::ModelRenderer& renderer, renderer::RenderModel& model, AnimatedFigure& figure, const glm::mat4& place, const bool steady,
                             const bool shadow_only) const {
    renderer::BonePose pose{.bones = figure.body.bones(), .before = figure.body.bones_before(), .stamp = figure.body.stamp()};
    // Not drawn a frame ago, or put elsewhere at once: no way of its own.
    if (!steady && figure.stood_frame + 1 == frame_) {
        const glm::vec3 way = glm::vec3{place[3]} - glm::vec3{figure.stood[3]};
        if (glm::dot(way, way) < 25.0f) pose.stood = figure.stood;
    }
    if (shadow_only) renderer.submit_shadow_caster(model, place, pose);
    else renderer.submit(model, place, pose);
    if (figure.stood_frame != frame_) {
        figure.stood = place;
        figure.stood_frame = frame_;
    }
}

void AnimatedFigures::notify_changes(const std::span<const core::VirtualPath> changed) {
    for (auto& [_, graph] : graphs_) {
        if (std::none_of(changed.begin(), changed.end(), [&](const auto& path) { return path.key() == graph.key; })) continue;
        const auto before = graph.program;
        read(graph);
        if (graph.program == before) continue;
        std::cout << trf("animation graph %s: read again", graph.path.str().c_str()) << std::endl;
        std::erase_if(graph.players, [](const auto& player) { return player.expired(); });
        for (const auto& player : graph.players)
            if (const auto figure = player.lock()) figure->body.change(graph.program);
    }
}

} // namespace openrts::viewer
