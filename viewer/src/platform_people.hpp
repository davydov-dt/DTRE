// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The people of the platforms (docs/passengers.md): each client works out
// the same ones by the platform's seed (people_places.hpp) from the surfaces
// of the world's objects round it, off the frame, near the camera only. They
// stand and wait: breathe, change the leg, look about, each at its own pace
// (docs/animation.md); what one of them does at a moment is each client's.

#include <cstdint>
#include <future>
#include <memory>
#include <string>
#include <vector>

#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>

#include <openrts/core/vfs.hpp>
#include <openrts/core/virtual_path.hpp>
#include <openrts/formats/route_world.hpp>
#include <openrts/renderer/forest_clearance.hpp>
#include <openrts/renderer/frustum.hpp>
#include <openrts/renderer/model_library.hpp>
#include <openrts/renderer/model_renderer.hpp>
#include <openrts/renderer/person_shape.hpp>
#include <openrts/renderer/rts_season.hpp>
#include <openrts/renderer/task_pool.hpp>
#include <openrts/simulation/track_network.hpp>

#include "animated_figures.hpp"
#include "people_places.hpp"
#include "person_models.hpp"

namespace openrts::viewer {

class PlatformPeopleView {
public:
    PlatformPeopleView(std::shared_ptr<const core::Vfs> vfs, core::VirtualPath route, const simulation::TrackNetwork& network, PersonModels& models,
                       AnimatedFigures& figures);
    ~PlatformPeopleView();
    PlatformPeopleView(const PlatformPeopleView&) = delete;
    PlatformPeopleView& operator=(const PlatformPeopleView&) = delete;

    [[nodiscard]] bool ready() const noexcept { return !platforms_.empty() && !people_.empty(); }
    // Each frame: the platforms that came near are worked out, those left far let go.
    void update(const formats::RoutePosition& eye, PeopleAmount amount);
    // `shadows`: those near but out of view too, whose shadows may fall into it.
    void submit(renderer::rts::Season season, const formats::RoutePosition& origin, renderer::ModelRenderer& renderer, renderer::ModelLibrary& library,
                const renderer::Frustum* frustum, const glm::vec3& eye, renderer::TaskPool* pool, bool shadows = true);
    [[nodiscard]] std::size_t drawn() const noexcept { return drawn_; }
    // The platforms near and their people, for the log.
    [[nodiscard]] std::string report() const;

    // A platform's marks on the track and the people found for it.
    struct Platform {
        std::uint32_t marker = 0;
        std::string name;
        formats::RoutePosition middle; // of `line`, whose space is metres round it
        PlatformLine line;
    };
    // The platforms of a route: its markers' pairs on one stretch of track.
    [[nodiscard]] static std::vector<Platform> platforms_of(const simulation::TrackNetwork& network, std::string_view route);
    // The people of some of them (their objects' surfaces read: long; off the frame).
    [[nodiscard]] static std::vector<std::vector<StandingPerson>> work_out(const core::Vfs& vfs, const core::VirtualPath& route,
                                                                           const std::vector<const Platform*>& platforms,
                                                                           const renderer::ForestClearance* ways, PeopleAmount amount);

private:
    // One of them as it is dressed for the season, playing its graph.
    struct Alive {
        const PersonModels::Person* who = nullptr;
        std::shared_ptr<AnimatedFigure> figure; // null: not begun, its graph does not do (then it stands still)
    };
    struct Shown {
        std::vector<StandingPerson> people; // of `amount`
        std::vector<Alive> alive;           // as people
        PeopleAmount amount = PeopleAmount::none;
        bool known = false;
    };

    std::shared_ptr<const core::Vfs> vfs_;
    core::VirtualPath route_;
    PersonModels& models_;
    AnimatedFigures& figures_;
    std::vector<Platform> platforms_;
    std::vector<Shown> shown_; // as platforms_
    std::vector<std::size_t> near_;
    std::vector<renderer::PlatformPerson> people_;
    std::vector<std::vector<std::size_t>> of_season_; // people_ by season
    struct Worked {
        std::vector<std::size_t> platforms;
        std::vector<std::vector<StandingPerson>> people;
        PeopleAmount amount = PeopleAmount::none;
    };
    std::future<Worked> working_;
    // This frame's, in submit().
    struct Drawn {
        renderer::RenderModel* model = nullptr;
        AnimatedFigure* figure = nullptr;
        glm::mat4 place{1.0f};
        bool shadow_only = false;
    };
    std::vector<Drawn> drawing_;
    std::vector<AnimatedFigure*> due_;
    std::size_t drawn_ = 0;
};

} // namespace openrts::viewer
