// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "play_start.hpp"

#include "track_object_common.hpp"
#include "track_object_tools.hpp"

#include <openrts/core/core.hpp>
#include <openrts/ui/text.hpp>

#include <cmath>
#include <cstdlib>
#include <iomanip>
#include <locale>
#include <sstream>

namespace openrts::editor {

using ui::tr;
using ui::trf;
using namespace objects_common;

namespace {

// The rails by what the middle of the picture shows, else by the camera (m).
constexpr double by_the_look = 100.0;
constexpr double by_the_camera = 2000.0;
constexpr std::chrono::seconds said_for{20};
// The frames the project's scenes may come after its route.
constexpr int scenes_within = 300;

formats::RoutePosition route_place(const glm::dvec3& p) {
    const auto tx = static_cast<std::int32_t>(std::floor((p.x + tile_size * 0.5) / tile_size));
    const auto tz = static_cast<std::int32_t>(std::floor((p.z + tile_size * 0.5) / tile_size));
    return {.tile_x = tx, .tile_z = tz, .x = p.x - tx * tile_size, .y = p.y, .z = p.z - tz * tile_size};
}

} // namespace

std::string play_place_text(const PlayStart& start) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(10) << "place " << start.place.tile_x << ' ' << start.place.tile_z << ' ' << start.place.x << ' ' << start.place.y << ' '
        << start.place.z << ' ' << start.heading;
    if (!start.consist.empty()) out << " consist " << core::path_text(start.consist);
    return out.str();
}

std::optional<PlayStart> play_place(const std::string& text) {
    std::istringstream in(text);
    in.imbue(std::locale::classic());
    std::string word;
    PlayStart start{.kind = PlayStart::Kind::place};
    if (!(in >> word >> start.place.tile_x >> start.place.tile_z >> start.place.x >> start.place.y >> start.place.z >> start.heading) || word != "place")
        return std::nullopt;
    if (in >> word && word == "consist") {
        std::string consist;
        std::getline(in >> std::ws, consist);
        start.consist = core::utf8_path(consist);
    }
    return start;
}

std::optional<PlayStart> PlayStarter::by_the_view(const PlayFrame& f) {
    const auto& camera = f.frame->edit_camera;
    if (!camera.valid || !f.bridge) return std::nullopt;
    const auto eye = route_metres(camera.origin) + glm::dvec3(camera.eye);
    // The way it looks; straight down: the way the picture's top is.
    glm::vec3 ahead{-camera.view[0][2], -camera.view[1][2], -camera.view[2][2]};
    if (std::hypot(ahead.x, ahead.z) < 0.05f) ahead = {camera.view[0][1], camera.view[1][1], camera.view[2][1]};
    const auto rails = [&](const glm::dvec3& point, const double reach) -> std::optional<glm::dvec3> {
        if (f.world && f.world->active()) {
            const auto found = f.track_objects->track_place(point, reach);
            return found ? std::optional(found->pose.position) : std::nullopt;
        }
        // An RTS route only looked at: the game's own track, by the ground.
        auto place = route_place(point);
        if (const auto ground = f.bridge->ground_at ? f.bridge->ground_at(place) : std::nullopt) place = ground->place;
        const auto found = f.bridge->track_near ? f.bridge->track_near(place, reach) : std::nullopt;
        return found ? std::optional(route_metres(found->place)) : std::nullopt;
    };
    std::optional<glm::dvec3> at;
    if (const auto seen = f.bridge->ground_under ? f.bridge->ground_under(0.5f, 0.5f) : std::nullopt) at = rails(route_metres(seen->place), by_the_look);
    if (!at) at = rails(eye, by_the_camera);
    if (!at) return std::nullopt;
    return PlayStart{.kind = PlayStart::Kind::place, .path = {}, .place = route_place(*at), .heading = std::atan2(ahead.x, ahead.z)};
}

void PlayStarter::say(std::string text) {
    message_ = std::move(text);
    ++said_;
    said_at_ = std::chrono::steady_clock::now();
}

void PlayStarter::update(const PlayFrame& f, Commands& commands) {
    if (!f.frame) return;
    // A line about Play goes once it plays, or after a while.
    if (!message_.empty() && restart_.empty() && (f.frame->session || std::chrono::steady_clock::now() - said_at_ > said_for)) message_.clear();
    if (wanted_.empty() || f.frame->loading || f.frame->session) return;
    // The project's scenes come a few frames after its route.
    if (!(f.world && f.world->active()) && ++waited_ < scenes_within) return;
    const auto text = std::exchange(wanted_, {});
    given_ = play_place(text);
    if (text.starts_with("path ") && f.world && f.world->active()) {
        const ObjectKey key{SceneKey::track_scene(), static_cast<scene::ObjectId>(std::strtoull(text.c_str() + 5, nullptr, 10))};
        if (f.world->find(key)) f.world->choose(std::span(&key, 1));
    }
    opened_again_ = true;
    if (given_ && !given_->consist.empty()) {
        // The consist editor's: its consist opened again, then tried there.
        const auto consist = core::path_text(std::exchange(given_->consist, {}));
        if (!f.try_consist || !f.try_consist(consist)) given_.reset(), opened_again_ = false;
        return;
    }
    commands.play = true;
}

void PlayStarter::prepare(const PlayFrame& f, Commands& commands) {
    const bool here = std::exchange(commands.play_here, false);
    const auto given = std::exchange(given_, std::nullopt);
    const bool built_now = std::exchange(opened_again_, false);
    commands.play_start = {};
    message_.clear();
    if (!f.frame) return;
    const bool live = f.world && f.world->active();
    std::string text = "as_is";
    if (f.trying) {
        const auto at = given ? given : f.trying->stands ? f.trying->stands : by_the_view(f);
        if (!at) {
            commands.play = false;
            return say(trf("No track within %.0f m of the view.", by_the_camera));
        }
        commands.play_start = *at;
        commands.play_start.consist = core::utf8_path(f.trying->opened);
        text = play_place_text(commands.play_start);
        commands.play_start.consist = f.trying->consist;
    } else if (given) {
        commands.play_start = *given;
        text = play_place_text(*given);
    } else if (here) {
        const auto at = by_the_view(f);
        if (!at) {
            commands.play = false;
            return say(trf("No track within %.0f m of the view.", by_the_camera));
        }
        commands.play_start = *at;
        text = play_place_text(*at);
    } else if (live) {
        auto& paths = f.track_objects->train_paths();
        if (const auto key = paths.chosen()) {
            const auto* way = paths.way(*key);
            if (!way || !way->ok()) {
                commands.play = false;
                return say(trf("No way: %s", way ? train_path_problem_text(*way->problem).c_str() : tr("the track is not built")));
            }
            commands.play_start.kind = PlayStart::Kind::path;
            commands.play_start.path = paths.file(*key);
            text = "path " + std::to_string(key->id);
        } else if (const auto first = paths.first()) {
            // Where there is no train: on the scene's first path (the
            // route as loaded may not have it yet).
            commands.play_start.path = paths.file(*first);
        }
    }
    // The game's track is the one the route was loaded with: the train goes
    // on the new one once it is built and loaded.
    if (!live || built_now || !f.world->track_changed() || (commands.play_start.kind == PlayStart::Kind::as_is && f.frame->track)) return;
    commands.play = false;
    if (f.trying && f.trying->opened.empty()) return say(tr("The new track is built first and the route opens again: save the consist, then try it"));
    std::string error;
    if (!f.save_build_open(error)) return say(error);
    restart_ = text;
    say(tr("The new track: built now, then the route opens again and plays"));
}

void PlayStarter::build_failed() {
    if (restart_.empty()) return;
    restart_.clear();
    say(tr("The route did not build: no Play (the Log says why)"));
}

} // namespace openrts::editor
