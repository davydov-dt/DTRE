// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "scene_lists.hpp"

#include <cstdlib>
#include <string_view>

namespace openrts::viewer {

bool SceneLists::enabled() {
    static const bool on = [] {
        const char* value = std::getenv("OPENRTS_SCENE_LISTS");
        return value == nullptr || std::string_view{value} != "off";
    }();
    return on;
}

void SceneLists::clear() {
    for (auto* list : {&lamps_, &signals_, &crossings_, &posts_, &spawners_, &pickups_}) list->clear();
    visible_revision_ = ~std::uint64_t{0};
    library_ = {~std::uint64_t{0}, ~std::uint64_t{0}};
    ++revision_;
}

bool SceneLists::refresh(const renderer::RouteStreamer& streamer, renderer::ModelLibrary& library) {
    using namespace std::chrono_literals;
    const auto& visible = streamer.visible_instances();
    const auto changes = library.changes();
    const auto now = std::chrono::steady_clock::now();
    const bool instances_changed = streamer.visible_revision() != visible_revision_;
    const bool models_left = changes.let_go != library_.let_go;
    const bool models_came = changes.made != library_.made;
    if (!instances_changed && !models_left && !(models_came && now - built_ >= 250ms)) return false;
    visible_revision_ = streamer.visible_revision();
    library_ = changes;
    built_ = now;
    ++revision_;
    for (auto* list : {&lamps_, &signals_, &crossings_, &posts_, &spawners_, &pickups_}) list->clear();
    const auto count = static_cast<std::uint32_t>(visible.size());
    if (!enabled()) {
        // As before: every instance, each user finding its model itself.
        for (auto* list : {&lamps_, &signals_, &crossings_, &posts_, &spawners_, &pickups_}) {
            list->resize(count);
            for (std::uint32_t i = 0; i < count; ++i) (*list)[i] = {i, nullptr};
        }
        return true;
    }
    using Kind = formats::WorldObjectKind;
    ShapeModels models(streamer, library);
    for (std::uint32_t i = 0; i < count; ++i) {
        const auto& instance = visible[i];
        auto* model = models.find(instance);
        const Entry entry{i, model};
        if ((model && !model->lights().empty()) || (instance.lights && !instance.lights->empty())) lamps_.push_back(entry);
        switch (instance.kind) {
        case Kind::signal: signals_.push_back(entry); break;
        case Kind::level_crossing: crossings_.push_back(entry); break;
        case Kind::speed_post: posts_.push_back(entry); break;
        case Kind::car_spawner: spawners_.push_back(entry); break;
        // CargoView::scan: a world Pickup by its own fields; neither these
        // kinds nor a forest or a transfer by a model's ESD_Pickup_Object.
        case Kind::pickup: pickups_.push_back(entry); break;
        case Kind::forest:
        case Kind::transfer: break;
        default:
            if (model && model->pickup()) pickups_.push_back(entry);
            break;
        }
    }
    return true;
}

} // namespace openrts::viewer
