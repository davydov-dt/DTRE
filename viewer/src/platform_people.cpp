// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "platform_people.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <iostream>
#include <limits>
#include <map>
#include <unordered_map>

#include <glm/ext/matrix_transform.hpp>
#include <glm/geometric.hpp>
#include <glm/vec2.hpp>

#include <openrts/assets/content_resolver.hpp>
#include <openrts/assets/route_content.hpp>
#include <openrts/core/guarded_job.hpp>
#include <openrts/core/load_budget.hpp>
#include <openrts/renderer/route_space.hpp>
#include <openrts/renderer/structures.hpp>
#include <openrts/simulation/track_geometry.hpp>

#include "cab_view.hpp"
#include "ui_text.hpp"

namespace openrts::viewer {

namespace {

constexpr float rail_head = 0.33f;     // over the TDB's line
constexpr double seen_from = 300.0;    // a person farther is not drawn
constexpr double worked_from = 420.0;  // the platform's people are worked out
constexpr double let_go_from = 900.0;
constexpr float object_reach = 160.0f; // an object's own place this far from the line may still reach the platform

[[nodiscard]] double way(const formats::RoutePosition& a, const formats::RoutePosition& b) {
    const double dx = (a.tile_x - b.tile_x) * simulation::tile_size + a.x - b.x;
    const double dz = (a.tile_z - b.tile_z) * simulation::tile_size + a.z - b.z;
    return std::sqrt(dx * dx + dz * dz);
}

// The nearest distance in the plan from `p` to the line.
[[nodiscard]] float from_line(const std::vector<glm::vec3>& axis, const float x, const float z) {
    float best = std::numeric_limits<float>::max();
    for (std::size_t k = 0; k + 1 < axis.size(); ++k) {
        const glm::vec2 a{axis[k].x, axis[k].z}, b{axis[k + 1].x, axis[k + 1].z}, p{x, z};
        const auto d = b - a;
        const float length2 = glm::dot(d, d);
        const float t = length2 > 0.0f ? std::clamp(glm::dot(p - a, d) / length2, 0.0f, 1.0f) : 0.0f;
        best = (std::min)(best, glm::distance(p, a + d * t));
    }
    return best;
}

// An object near a platform: its surfaces and where it stands.
struct Thing {
    std::shared_ptr<const CabCollision> mesh;
    glm::mat4 transform{1.0f}, inverse{1.0f};
    glm::vec2 lower{0.0f}, upper{0.0f}; // its box in the plan
};

[[nodiscard]] const std::vector<std::uint8_t>& nothing_skipped() {
    static const std::vector<std::uint8_t> none;
    return none;
}

} // namespace

std::vector<PlatformPeopleView::Platform> PlatformPeopleView::platforms_of(const simulation::TrackNetwork& network, const std::string_view route) {
    std::vector<Platform> platforms;
    const auto& items = network.database().items;
    for (std::uint32_t n = 1; n < network.node_count(); ++n) {
        const auto* node = network.node(n);
        if (!node || node->kind != formats::TrackNodeKind::vector) continue;
        for (const auto& a : node->items) {
            if (a.item >= items.size() || items[a.item].kind != formats::TrackItemKind::platform) continue;
            const auto& item = items[a.item];
            if (item.linked <= a.item || item.linked >= items.size()) continue; // the pair's lower item gives it
            const auto b = std::find_if(node->items.begin(), node->items.end(), [&](const auto& other) { return other.item == item.linked; });
            if (b == node->items.end()) continue; // its ends on two tracks
            const double from = (std::min)(a.offset, b->offset), to = (std::max)(a.offset, b->offset);
            if (to - from < 10.0 || to - from > 1500.0) continue;
            const auto middle = network.point(n, 0.5 * (from + to));
            if (!middle) continue;
            Platform platform{.marker = a.item, .name = item.station.empty() ? item.name : item.station,
                              .middle = {.tile_x = middle->tile_x, .tile_z = middle->tile_z, .x = static_cast<float>(middle->x),
                                         .y = static_cast<float>(middle->y), .z = static_cast<float>(middle->z)}};
            platform.line.seed = platform_seed(route, a.item);
            for (double s = from; s <= to; s += 1.0) {
                const auto p = network.point(n, s);
                if (!p) break;
                platform.line.axis.push_back({static_cast<float>((p->tile_x - middle->tile_x) * simulation::tile_size + p->x - middle->x),
                                              static_cast<float>(p->y - middle->y) + rail_head,
                                              static_cast<float>((p->tile_z - middle->tile_z) * simulation::tile_size + p->z - middle->z)});
            }
            if (platform.line.axis.size() > 10) platforms.push_back(std::move(platform));
        }
    }
    return platforms;
}

std::vector<std::vector<StandingPerson>> PlatformPeopleView::work_out(const core::Vfs& vfs, const core::VirtualPath& route,
                                                                      const std::vector<const Platform*>& platforms,
                                                                      const renderer::ForestClearance* ways, const PeopleAmount amount) {
    std::vector<std::vector<StandingPerson>> result(platforms.size());
    // The resolver asks only (the folders are the game's and stay).
    const assets::ContentResolver resolver(std::shared_ptr<const core::Vfs>(std::shared_ptr<const core::Vfs>{}, &vfs));
    const assets::AssetContext context{.route_name = std::string(route.filename())};
    const auto world = route.resolve(std::string_view("WORLD"));
    if (!world) return result;
    std::map<std::pair<std::int32_t, std::int32_t>, core::VirtualPath> files;
    for (const auto& entry : vfs.list(*world)) {
        if (entry.directory) continue;
        if (const auto key = formats::parse_world_file_name(entry.path.filename())) files.emplace(*key, entry.path);
    }
    std::map<std::pair<std::int32_t, std::int32_t>, formats::WorldTile> tiles;
    std::unordered_map<std::string, std::shared_ptr<const CabCollision>> meshes; // by the shape's key

    for (std::size_t which = 0; which < platforms.size(); ++which) {
        const auto& platform = *platforms[which];
        const auto& axis = platform.line.axis;
        glm::vec3 low = axis.front(), high = axis.front();
        for (const auto& p : axis) {
            low = glm::min(low, p);
            high = glm::max(high, p);
        }
        // The objects round it, of all the tiles they may be written in.
        std::vector<Thing> things;
        const auto tile_of = [](const std::int32_t middle, const double at) { return middle + static_cast<std::int32_t>(std::floor((at + 1024.0) / simulation::tile_size)); };
        const auto x0 = tile_of(platform.middle.tile_x, platform.middle.x + low.x - object_reach);
        const auto x1 = tile_of(platform.middle.tile_x, platform.middle.x + high.x + object_reach);
        const auto z0 = tile_of(platform.middle.tile_z, platform.middle.z + low.z - object_reach);
        const auto z1 = tile_of(platform.middle.tile_z, platform.middle.z + high.z + object_reach);
        for (auto tx = x0; tx <= x1; ++tx) {
            for (auto tz = z0; tz <= z1; ++tz) {
                const auto file = files.find({tx, tz});
                if (file == files.end()) continue;
                const auto [tile, fresh] = tiles.try_emplace(file->first);
                if (fresh) tile->second = assets::RouteContent::world_tile_copy(vfs, file->second);
                for (const auto& object : tile->second.objects) {
                    using Kind = formats::WorldObjectKind;
                    // The rails are no platform; trees, ground pictures, wires no surface.
                    if (object.kind == Kind::track || object.kind == Kind::dynamic_track || object.kind == Kind::forest || object.kind == Kind::transfer
                        || object.kind == Kind::car_spawner || object.catenary)
                        continue;
                    const auto transform = renderer::placement_transform(object, platform.middle);
                    const glm::vec3 at{transform[3]};
                    if (at.x < low.x - object_reach || at.x > high.x + object_reach || at.z < low.z - object_reach || at.z > high.z + object_reach) continue;
                    std::optional<core::VirtualPath> shape;
                    if (object.structure) {
                        shape = renderer::structure_path(file->second, object.uid);
                    } else if (!object.shape_file.empty()) {
                        const auto found = resolver.resolve_shape(object.shape_file, context);
                        if (found.found()) shape = *found.resolved_path;
                    }
                    if (!shape) continue;
                    const auto [mesh, unread] = meshes.try_emplace(shape->key());
                    if (unread) mesh->second = CabCollision::load(vfs, *shape, true);
                    if (!mesh->second || mesh->second->empty()) continue;
                    Thing thing{.mesh = mesh->second, .transform = transform, .inverse = glm::inverse(transform)};
                    thing.lower = glm::vec2{std::numeric_limits<float>::max()};
                    thing.upper = -thing.lower;
                    const std::array<glm::vec3, 2> corners{thing.mesh->lower(), thing.mesh->upper()};
                    for (int c = 0; c < 8; ++c) {
                        const glm::vec3 corner{transform * glm::vec4{corners[c & 1].x, corners[(c >> 1) & 1].y, corners[(c >> 2) & 1].z, 1.0f}};
                        thing.lower = glm::min(thing.lower, glm::vec2{corner.x, corner.z});
                        thing.upper = glm::max(thing.upper, glm::vec2{corner.x, corner.z});
                    }
                    constexpr float beside = 14.0f;
                    if (thing.upper.x < low.x - beside || thing.lower.x > high.x + beside || thing.upper.y < low.z - beside || thing.lower.y > high.z + beside)
                        continue;
                    things.push_back(std::move(thing));
                }
            }
        }
        if (things.empty()) continue;

        PlatformGround ground;
        ground.surface = [&](const float x, const float z, const float from, const float to) -> std::optional<float> {
            std::optional<float> best;
            for (const auto& thing : things) {
                if (x < thing.lower.x || x > thing.upper.x || z < thing.lower.y || z > thing.upper.y) continue;
                // Upright objects: the heights go with the place.
                const glm::vec3 a{thing.inverse * glm::vec4{x, from, z, 1.0f}}, b{thing.inverse * glm::vec4{x, to, z, 1.0f}};
                const auto floor = thing.mesh->floor(b.x, b.z, (std::min)(a.y, b.y), (std::max)(a.y, b.y), nothing_skipped());
                if (!floor) continue;
                const float y = glm::vec3{thing.transform * glm::vec4{b.x, *floor, b.z, 1.0f}}.y;
                if (y < from || y > to) continue;
                if (!best || y > *best) best = y;
            }
            return best;
        };
        ground.between = [&](const glm::vec3& a, const glm::vec3& b) {
            const auto low_of = glm::min(a, b), high_of = glm::max(a, b);
            for (const auto& thing : things) {
                if (high_of.x < thing.lower.x || low_of.x > thing.upper.x || high_of.z < thing.lower.y || low_of.z > thing.upper.y) continue;
                if (thing.mesh->crosses(glm::vec3{thing.inverse * glm::vec4{a, 1.0f}}, glm::vec3{thing.inverse * glm::vec4{b, 1.0f}}, nothing_skipped()))
                    return true;
            }
            return false;
        };
        // The other tracks round it: every piece that is not this line's own.
        std::vector<renderer::ForestClearance::Way> others;
        const double mx = platform.middle.tile_x * simulation::tile_size + platform.middle.x;
        const double mz = platform.middle.tile_z * simulation::tile_size + platform.middle.z;
        if (ways) {
            for (const auto& piece : ways->ways_in(mx + low.x - 25.0, mz + low.z - 25.0, mx + high.x + 25.0, mz + high.z + 25.0)) {
                const auto a = glm::vec2{static_cast<float>(piece.ax - mx), static_cast<float>(piece.az - mz)};
                const auto b = glm::vec2{static_cast<float>(piece.bx - mx), static_cast<float>(piece.bz - mz)};
                // This track's own pieces lie on the line, or go on from its ends.
                const auto middle = 0.5f * (a + b);
                const float off = (std::min)({from_line(axis, a.x, a.y), from_line(axis, b.x, b.y), from_line(axis, middle.x, middle.y)});
                if (off < 0.6f) continue;
                others.push_back(piece);
            }
        }
        ground.other_track = [&](const float x, const float z) {
            double best = 1e6;
            for (const auto& piece : others) {
                const double px = mx + x, pz = mz + z;
                const double dx = piece.bx - piece.ax, dz = piece.bz - piece.az;
                const double length2 = dx * dx + dz * dz;
                const double t = length2 > 0.0 ? std::clamp(((px - piece.ax) * dx + (pz - piece.az) * dz) / length2, 0.0, 1.0) : 0.0;
                const double ex = piece.ax + t * dx - px, ez = piece.az + t * dz - pz;
                best = (std::min)(best, std::sqrt(ex * ex + ez * ez));
            }
            return static_cast<float>(best);
        };
        result[which] = stand_people(platform.line, ground, amount);
    }
    return result;
}

PlatformPeopleView::PlatformPeopleView(std::shared_ptr<const core::Vfs> vfs, core::VirtualPath route, const simulation::TrackNetwork& network,
                                       PersonModels& models, AnimatedFigures& figures)
    : vfs_(std::move(vfs)), route_(std::move(route)), models_(models), figures_(figures) {
    auto pack = renderer::load_platform_people(*vfs_);
    if (!pack.error.empty()) std::cout << trf("people: %s: %s", "people.json5", pack.error.c_str()) << std::endl;
    people_ = std::move(pack.people);
    if (people_.empty()) return;
    of_season_.resize(4);
    for (std::size_t k = 0; k < people_.size(); ++k) {
        using Season = renderer::rts::Season;
        const auto& p = people_[k];
        const auto put = [&](const Season season, const bool wears) {
            if (wears) of_season_[static_cast<std::size_t>(season) % 4].push_back(k);
        };
        put(Season::spring, p.spring);
        put(Season::summer, p.summer);
        put(Season::autumn, p.autumn);
        put(Season::winter, p.winter);
    }
    platforms_ = platforms_of(network, route_.filename());
    shown_.resize(platforms_.size());
}

PlatformPeopleView::~PlatformPeopleView() {
    if (working_.valid()) working_.wait();
}

void PlatformPeopleView::update(const formats::RoutePosition& eye, const PeopleAmount amount) {
    near_.clear();
    if (working_.valid() && working_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        auto done = working_.get();
        for (std::size_t k = 0; k < done.platforms.size(); ++k) {
            auto& shown = shown_[done.platforms[k]];
            shown = {.people = std::move(done.people[k]), .alive = {}, .amount = done.amount, .known = true};
            shown.alive.resize(shown.people.size());
        }
    }
    if (amount == PeopleAmount::none) return;
    std::vector<std::size_t> wanted;
    for (std::size_t k = 0; k < platforms_.size(); ++k) {
        const double half = 0.5 * static_cast<double>(platforms_[k].line.axis.size());
        const double far = way(platforms_[k].middle, eye) - half;
        auto& shown = shown_[k];
        if (far > let_go_from) {
            if (shown.known) shown = {};
            continue;
        }
        if (far < worked_from && (!shown.known || shown.amount != amount)) wanted.push_back(k);
        if (far < seen_from && shown.known && !shown.people.empty()) near_.push_back(k);
    }
    if (wanted.empty() || working_.valid()) return;
    // The nearest first, a station's few together: they share the objects.
    std::sort(wanted.begin(), wanted.end(), [&](const auto a, const auto b) { return way(platforms_[a].middle, eye) < way(platforms_[b].middle, eye); });
    if (wanted.size() > 6) wanted.resize(6);
    working_ = std::async(std::launch::async, [this, wanted, amount, ways = renderer::forest_clearance_axes()] {
        const core::LoadSlot load_slot;
        Worked worked{.platforms = wanted, .amount = amount};
        std::vector<const Platform*> some;
        for (const auto k : wanted) some.push_back(&platforms_[k]);
        worked.people = core::guarded_job([&] { return work_out(*vfs_, route_, some, ways.get(), amount); },
                                          [&](const std::string&) { return std::vector<std::vector<StandingPerson>>(some.size()); });
        return worked;
    });
}

void PlatformPeopleView::submit(const renderer::rts::Season season, const formats::RoutePosition& origin, renderer::ModelRenderer& renderer,
                                renderer::ModelLibrary& library, const renderer::Frustum* frustum, const glm::vec3& eye, renderer::TaskPool* pool,
                                const bool shadows) {
    drawn_ = 0;
    if (near_.empty()) return;
    const auto& dressed = of_season_[static_cast<std::size_t>(season) % 4];
    if (dressed.empty()) return;
    drawing_.clear();
    due_.clear();
    for (const auto k : near_) {
        const auto& platform = platforms_[k];
        auto& shown = shown_[k];
        const glm::vec3 middle{static_cast<float>((platform.middle.tile_x - origin.tile_x) * simulation::tile_size + platform.middle.x - origin.x),
                               static_cast<float>(platform.middle.y - origin.y),
                               static_cast<float>((platform.middle.tile_z - origin.tile_z) * simulation::tile_size + platform.middle.z - origin.z)};
        for (std::size_t n = 0; n < shown.people.size(); ++n) {
            const auto& person = shown.people[n];
            auto& alive = shown.alive[n];
            const auto at = middle + person.at;
            const float far = glm::distance(at, eye);
            if (far > static_cast<float>(seen_from)) continue;
            const bool in_view = !frustum || frustum->intersects_sphere(at + glm::vec3{0.0f, 0.9f, 0.0f}, 1.1f);
            // Its shadow may still fall into view.
            if (!in_view && (!shadows || far >= 40.0f)) continue;
            const auto& figure = people_[dressed[person.looks % dressed.size()]];
            const auto colours = static_cast<std::uint32_t>((person.looks >> 32) % (std::max)(figure.colours, 1u));
            const auto* who = &models_.ask(figure.figure, colours);
            if (alive.who != who) alive = {.who = who};
            auto* model = PersonModels::model(library, *who);
            if (!model) continue;
            if (!alive.figure && model->skeleton() && !who->graph.empty()) {
                const auto seed = static_cast<std::uint32_t>(person.looks ^ (person.looks >> 32));
                alive.figure = figures_.make(who->graph, model->skeleton(), seed);
                // They were here before the player looked: not all at the
                // beginning of what they do.
                if (alive.figure)
                    for (std::uint32_t s = 0; s < 8 + seed % 32; ++s) alive.figure->body.animator.update(1.0f);
            }
            if (alive.figure) {
                alive.figure->body.distance = far;
                due_.push_back(alive.figure.get());
            }
            drawing_.push_back({.model = model,
                                .figure = alive.figure.get(),
                                .place = glm::rotate(glm::translate(glm::mat4{1.0f}, at), person.heading, glm::vec3{0.0f, 1.0f, 0.0f}),
                                .shadow_only = !in_view});
        }
    }
    figures_.work_out(due_, pool);
    // They move: the sun's shadow cache draws them every frame.
    renderer.set_moving(true);
    for (const auto& one : drawing_) {
        if (one.figure) figures_.submit(renderer, *one.model, *one.figure, one.place, true, one.shadow_only);
        else if (one.shadow_only) renderer.submit_shadow_caster(*one.model, one.place);
        else renderer.submit(*one.model, one.place);
        if (!one.shadow_only) ++drawn_;
    }
    renderer.set_moving(false);
}

std::string PlatformPeopleView::report() const {
    std::size_t known = 0, people = 0;
    for (const auto& shown : shown_) {
        if (!shown.known) continue;
        ++known;
        people += shown.people.size();
    }
    return trf("platform people: %zu platforms, %zu worked out, %zu people, %zu drawn", platforms_.size(), known, people, drawn_)
           + trf("; bones: %zu figures, %.2f ms", figures_.worked_out(), static_cast<double>(figures_.milliseconds()));
}

} // namespace openrts::viewer
