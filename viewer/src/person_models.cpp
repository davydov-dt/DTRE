// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "person_models.hpp"

#include <algorithm>
#include <chrono>
#include <iostream>

#include <openrts/anim/schema.hpp>
#include <openrts/core/load_budget.hpp>
#include <openrts/renderer/model_assets.hpp>

#include "ui_text.hpp"

namespace openrts::viewer {

PersonModels::~PersonModels() {
    if (reading_.valid()) reading_.wait();
}

const PersonModels::Person& PersonModels::ask(const std::string_view figure, const std::uint32_t colours) {
    std::string key(figure);
    key += '.';
    key += std::to_string(colours);
    auto& person = asked_[std::move(key)];
    if (!person) {
        person = std::make_unique<Person>();
        person->path = renderer::person_path(figure, colours);
        person->figure = figure;
        queue_.push_back(person.get());
    }
    return *person;
}

void PersonModels::update(renderer::ModelLibrary& library) {
    if (reading_.valid()) {
        if (reading_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
        auto all = reading_.get();
        for (std::size_t k = 0; k < all.size() && k < read_.size(); ++k) {
            auto& [asset, graph, eye] = all[k];
            if (!asset.ok()) {
                if (!std::exchange(told_, true)) std::cout << trf("people: %s: %s", asset.source_path.str().c_str(), asset.error.c_str()) << std::endl;
                continue;
            }
            auto& person = *read_[k];
            if (!graph.empty())
                person.graph = core::VirtualPath::parse(std::string(renderer::people_folder) + "/" + graph + std::string(anim::graph_extension))
                                   .value_or(core::VirtualPath{});
            person.eye = eye;
            // Nobody waits for the people to drive.
            asset.load_rank = renderer::first_scenery_rank + 32;
            library.add(std::move(asset));
            person.given = true;
        }
        read_.clear();
    }
    if (queue_.empty()) return;
    // A few at a time: a figure's file is read once for all its colours.
    std::vector<std::pair<core::VirtualPath, std::string>> some;
    while (!queue_.empty() && some.size() < 8) {
        read_.push_back(queue_.front());
        some.emplace_back(queue_.front()->path, queue_.front()->figure);
        queue_.pop_front();
    }
    reading_ = std::async(std::launch::async, [vfs = vfs_, some = std::move(some)] {
        const core::LoadSlot load_slot;
        std::vector<Read> read;
        for (const auto& [path, name] : some) {
            read.push_back({.asset = renderer::load_model_asset(*vfs, path, {})});
            if (const auto figure = renderer::load_person_figure(*vfs, name); figure && figure->ok()) {
                read.back().graph = figure->graph;
                read.back().eye = figure->eye;
            }
        }
        return read;
    });
}

} // namespace openrts::viewer
