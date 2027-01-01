#ifdef OPENRTS_HAS_WGPU
#include "signal_view.hpp"
#include <openrts/core/guarded_job.hpp>

#include <openrts/core/load_budget.hpp>
#include <openrts/assets/route_content.hpp>
#include <openrts/assets/texture.hpp>
#include <openrts/assets/model_loader.hpp>

#include "ui_text.hpp"

#include <openrts/core/core.hpp>
#include <openrts/formats/route_database.hpp>

#include <algorithm>
#include <cmath>
#include <iostream>

#include <glm/geometric.hpp>
#include <glm/trigonometric.hpp>
#include <glm/vec4.hpp>

#include <openrts/formats/ace_file.hpp>
#include <openrts/formats/shape_binary.hpp>
#include <openrts/formats/shape_file.hpp>
#include <openrts/formats/signal_config.hpp>
#include <openrts/formats/signal_script.hpp>
#include <openrts/simulation/train.hpp>

#ifdef OPENRTS_HAS_IMGUI
#include <imgui.h>
#endif

namespace openrts::viewer {
namespace {

[[nodiscard]] const char* aspect_name(const float state) {
    return formats::to_string(static_cast<formats::SignalAspect>(std::clamp(static_cast<int>(state), 0, 9)));
}

} // namespace

struct SignalView::Loaded {
    std::shared_ptr<const formats::RouteDatabase> database;
    std::vector<assets::RoutePickup> pickups;
    std::shared_ptr<formats::SignalConfig> config;
    std::map<std::string, formats::AceRgbaImage> light_images; // LightTex name (lower case)
    std::shared_ptr<formats::SignalScriptFile> scripts;
    std::vector<formats::WorldObjectPlacement> signals;
    std::string error;
};

SignalView::SignalView(std::shared_ptr<const core::Vfs> vfs, core::VirtualPath route, const formats::RoutePosition origin,
                       simulation::TrackNetwork& network, const bool find_pickups)
    : vfs_(std::move(vfs)), route_(std::move(route)), origin_(origin), network_(&network), find_pickups_(find_pickups) {
    loading_ = std::async(std::launch::async, [vfs = vfs_, route = route_, find_pickups] {
        const core::LoadSlot load_slot; // the loading threads' budget
        auto loaded = std::make_unique<Loaded>();
        loaded->database = std::make_shared<const formats::RouteDatabase>(formats::load_route_database(*vfs, route));
        loaded->config = std::make_shared<formats::SignalConfig>(formats::load_signal_config(*vfs, route));
        if (!loaded->config->ok()) {
            loaded->error = loaded->config->error;
            if (find_pickups) loaded->pickups = assets::route_pickups(*vfs, route);
            return loaded;
        }
        loaded->scripts = std::make_shared<formats::SignalScriptFile>(formats::load_signal_scripts(*vfs, route, *loaded->config));
        // LightTex images, from the route's TEXTURES (then GLOBAL/TEXTURES).
        for (const auto& texture : loaded->config->light_textures) {
            std::string key = texture.name;
            for (auto& c : key) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            for (const auto* folder : {"TEXTURES", "../../GLOBAL/TEXTURES"}) {
                const auto directory = route.resolve(std::string_view(folder));
                const auto path = directory ? directory->resolve(texture.file) : std::nullopt;
                if (!path || !assets::exists(*vfs, *path)) continue;
                auto decoded = assets::load_texture_image(*vfs, *path);
                if (decoded.ok()) loaded->light_images[key] = std::move(*decoded.image);
                break;
            }
        }
        // Every world signal of the route (the streamer only loads tiles near the camera).
        // Through the route's content: a built route's tiles are scenes.
        // Its pickups on the way (take_pickups).
        {
            assets::PickupWalk pickups(*vfs, route);
            const auto content = assets::RouteContent::open(*vfs, route);
            for (const auto& [_, file] : content->world_tiles()) {
                const auto tile = content->read_world_tile(file);
                for (const auto& object : tile.objects) {
                    if (object.kind == formats::WorldObjectKind::signal) loaded->signals.push_back(object);
                }
                if (find_pickups) pickups.add(tile);
            }
            loaded->pickups = pickups.take();
        }
        return loaded;
    });
}

std::optional<SignalView::RoutePickups> SignalView::take_pickups() {
    if (!find_pickups_ || !loaded_ || !loaded_->database) return std::nullopt;
    find_pickups_ = false;
    return RoutePickups{.database = loaded_->database, .pickups = std::move(loaded_->pickups)};
}

std::shared_ptr<const formats::RouteDatabase> SignalView::database() const { return loaded_ ? loaded_->database : nullptr; }

SignalView::~SignalView() {
    if (loading_.valid()) loading_.wait();
}

void SignalView::attach(const WGPUDevice device, const WGPUTextureFormat target_format) {
    glows_ = std::make_unique<renderer::GlowSpriteRenderer>(device, target_format);
    if (!glows_->ready()) glows_.reset();
    markers_ = std::make_unique<renderer::DebugLineRenderer>(device, target_format);
    if (!markers_->ready()) markers_.reset();
}

void SignalView::detach() {
    glows_.reset();
    markers_.reset();
    light_textures_.clear();
    lens_textures_.clear(); // their sprites' numbers, made again
    textures_uploaded_ = false;
}

void SignalView::collect_names(std::vector<WorldLabel>& labels, const glm::vec3& eye) const {
    constexpr float range = 150.0f;
    for (const auto& name : names_) {
        const glm::vec3 at{static_cast<float>((name.position.tile_x - origin_.tile_x) * 2048.0 + name.position.x - origin_.x),
                           static_cast<float>(name.position.y - origin_.y) + 3.0f,
                           static_cast<float>((name.position.tile_z - origin_.tile_z) * 2048.0 + name.position.z - origin_.z)};
        const float d = glm::distance(at, eye);
        if (d > range) continue;
        // Full up to 30 m, then fading out by 150 m; colour (1, 0.9, 0.25).
        const float alpha = d <= 30.0f ? 1.0f : 1.0f - (d - 30.0f) / 120.0f;
        const auto a = static_cast<std::uint32_t>(std::clamp(alpha, 0.0f, 1.0f) * 255.0f);
        WorldLabel label{at, name.text, (a << 24) | (64u << 16) | (230u << 8) | 255u};
        label.hint = true;
        labels.push_back(label);
    }
}

void SignalView::collect_links(std::vector<WorldLine>& lines, const glm::vec3& eye, const float range) const {
    if (!system_) return;
    const auto local = [&](const double tile_x, const double tile_z, const double x, const double y, const double z) {
        return glm::vec3{static_cast<float>((tile_x - origin_.tile_x) * 2048.0 + x - origin_.x), static_cast<float>(y - origin_.y),
                         static_cast<float>((tile_z - origin_.tile_z) * 2048.0 + z - origin_.z)};
    };
    const auto& objects = system_->objects();
    for (const auto& head : system_->heads()) {
        if (!head.placed || head.object >= objects.size()) continue;
        const auto& p = objects[head.object].placement.position;
        const auto mast = local(p.tile_x, p.tile_z, p.x, p.y, p.z) + glm::vec3{0.0f, 1.0f, 0.0f};
        if (glm::distance(mast, eye) > range) continue;
        const auto track = network_->point(head.node, head.offset);
        if (!track) continue;
        const auto on_track = local(track->tile_x, track->tile_z, track->x, track->y, track->z) + glm::vec3{0.0f, 0.4f, 0.0f};
        lines.push_back({mast, on_track, 0xe0ffffffu, 2.0f});
        // A short mark along the track at that place, pointing the way the
        // head protects.
        const float heading = track->heading + (head.forward ? 0.0f : 3.14159265f);
        const glm::vec3 along{std::sin(heading), 0.0f, std::cos(heading)};
        lines.push_back({on_track - along * 1.5f, on_track + along * 1.5f, 0xffffffffu, 5.0f});
    }
}

std::string SignalView::object_name(const std::uint32_t object) const {
    const auto it = object_names_.find(object);
    return it == object_names_.end() ? std::string{} : it->second;
}

std::string SignalView::head_name(const std::uint32_t head) const {
    if (!system_ || head >= system_->heads().size()) return {};
    const auto it = item_names_.find(system_->heads()[head].track_item);
    return it == item_names_.end() ? std::string{} : it->second;
}

void SignalView::set_authority(std::function<std::optional<simulation::ReservedWay>(const simulation::Train&)> authority) {
    authority_ = std::move(authority);
    if (system_) system_->set_authority(authority_);
}

void SignalView::set_player(std::function<bool(const simulation::Train&)> is_player) {
    player_ = std::move(is_player);
    if (system_) system_->set_player(player_);
}

namespace {

std::vector<const simulation::Train*> placed_trains(const std::span<const simulation::Train* const> trains) {
    std::vector<const simulation::Train*> placed;
    for (const auto* each : trains) {
        if (each && each->placed()) placed.push_back(each);
    }
    return placed;
}

} // namespace

void SignalView::take_new_trains(const std::span<const simulation::Train* const> trains) {
    if (system_) system_->take_new(placed_trains(trains));
}

void SignalView::update(const float elapsed, const simulation::Train* train,
                        const std::span<const simulation::Train* const> trains, const glm::vec3& eye) {
    eye_ = eye;
    train_ = train && train->placed() ? train : nullptr;
    if (!system_ && loading_.valid() && loading_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        // A throw while it read (core/guarded_job.hpp): the signals' error.
        loaded_ = core::guarded_job([&] { return loading_.get(); }, [](const std::string& what) {
            auto failed = std::make_unique<Loaded>();
            failed->error = "exception: " + what;
            return failed;
        });
        if (!loaded_->error.empty()) {
            status_ = trf("signals: %s", loaded_->error.c_str());
            std::cout << status_ << '\n';
            return;
        }
        system_ = std::make_unique<simulation::SignalSystem>(*network_, loaded_->config, loaded_->scripts, loaded_->signals);
        if (authority_) system_->set_authority(authority_);
        if (player_) system_->set_player(player_);
        // Names: each named unit of the route database belongs to a signal
        // object of rts_server.exe (simulation::rts_signal_name_items: the
        // TDB signal items of one place and way; one moved 20 m stands at
        // that place in the file), the name to every item of it, so to their
        // heads; it stands over its first item's place. A unit with no
        // object keeps its own position, as RTS draws it.
        const auto& items = network_->database().items;
        const auto& units = loaded_->database->signal_units;
        const auto named = simulation::rts_signal_name_items(*network_, *loaded_->database, network_);
        for (std::size_t u = 0; u < units.size(); ++u) {
            if (units[u].name.empty()) continue;
            const auto first = u < named.size() && !named[u].empty() ? named[u].front() : 0xFFFFFFFFu;
            if (first < items.size() && items[first].has_position) {
                const auto& at = items[first];
                names_.push_back({formats::RoutePosition{.tile_x = at.tile_x, .tile_z = at.tile_z, .x = at.x, .y = at.y, .z = at.z},
                                  units[u].name});
            } else {
                names_.push_back({units[u].position, units[u].name});
            }
            if (u < named.size()) {
                for (const auto item : named[u]) item_names_[item] = units[u].name;
            }
        }
        for (std::uint32_t o = 0; o < system_->objects().size(); ++o) {
            if (auto name = simulation::signal_object_name(*system_, o, item_names_); !name.empty()) object_names_[o] = std::move(name);
        }
        for (std::uint32_t i = 0; i < system_->objects().size(); ++i) {
            const auto& placement = system_->objects()[i].placement;
            by_world_object[{placement.position.tile_x, placement.position.tile_z, placement.uid}] = i;
        }
        status_ = trf("signals: %zu objects, %zu heads, %zu scripts", system_->objects().size(), system_->heads().size(),
                      loaded_->scripts->scripts.size());
        std::cout << status_ << '\n';
        for (const auto& message : loaded_->scripts->messages) std::cout << "  " << message << '\n';
        std::cout.flush();
        system_->update({}, simulation::train_step);
    }
    if (!system_) return;
    if (glows_ && !textures_uploaded_ && loaded_) {
        textures_uploaded_ = true;
        for (const auto& [name, image] : loaded_->light_images) {
            light_textures_[name] =
                glows_->add_texture({.width = image.width, .height = image.height, .pixels = &image.pixels, .mips = &image.mips}, true);
            light_texture_widths_[name] = image.width;
        }
    }
    accumulator_ += (std::min)(elapsed, 0.25f * game_pace_limit); // a hitch is cut by the caller
    const auto placed = placed_trains(trains);
    while (accumulator_ >= simulation::train_step) {
        accumulator_ -= simulation::train_step;
        system_->update(placed, simulation::train_step);
        for (const auto& pass : system_->take_passes()) {
            ++passes_;
            if (pass.at_danger()) ++passes_at_danger_;
            last_pass_ = std::string(formats::to_string(pass.aspect)) + (pass.at_danger() ? " (passed at danger)" : "");
            if (pass.at_danger()) {
                std::cout << trf("train passed a signal at %s", formats::to_string(pass.aspect)) << '\n';
                std::uint32_t item = 0xFFFFFFFFu;
                if (pass.object < system_->objects().size()) {
                    const auto& heads = system_->objects()[pass.object].heads;
                    if (!heads.empty() && heads.front() < system_->heads().size()) item = system_->heads()[heads.front()].track_item;
                }
                danger_passes_.push_back({.train = pass.train, .item = item, .aspect = static_cast<std::uint8_t>(pass.aspect)});
            }
        }
    }
}

std::span<const renderer::NodeAdjustment> SignalView::hidden_parts(const renderer::StreamedInstance& instance,
                                                                   const renderer::RenderModel& model) {
    if (!system_ || instance.kind != formats::WorldObjectKind::signal) return {};
    const auto found = by_world_object.find({instance.world_tile_x, instance.world_tile_z, instance.uid});
    const auto* rig = model.rig();
    if (found == by_world_object.end() || !rig) return {};
    if (hidden_parts_.size() != system_->objects().size()) hidden_parts_.assign(system_->objects().size(), {});
    auto& kept = hidden_parts_[found->second];
    if (kept.rig == rig) return kept.parts;
    kept.rig = rig;
    auto& hidden = kept.parts;
    hidden.clear();
    const auto& object = system_->objects()[found->second];
    const auto* shape = system_->config().find_shape(core::path_text(object.placement.shape_file.filename()));
    if (!shape) return {};
    // RTS 0x4491E8 (CONFIRMED): a DECOR sub-object whose bit is clear in
    // the world's SignalSubObjs hides the shape matrix of that name (matrix
    // flag 1). Heads are never hidden, OPTIONAL plays no part. Collapsing
    // the matrix also hides its children (PROBABLE: decor matrices are leaves).
    const auto lower = [](std::string s) {
        for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return s;
    };
    for (const auto& sub : shape->sub_objects) {
        if (sub.kind != formats::SignalSubObjectKind::decor) continue;
        if (sub.index < 32 && (object.placement.signal_sub_objects & (1u << sub.index))) continue;
        const auto name = lower(sub.name);
        for (std::size_t m = 0; m < rig->nodes.size(); ++m) {
            if (lower(rig->nodes[m].name) == name) {
                hidden.push_back({.matrix = static_cast<std::int32_t>(m), .local = glm::mat4{0.0f}});
            }
        }
    }
    return hidden;
}

void SignalView::collect_lights(const std::span<const renderer::StreamedInstance> instances,
                                const std::span<const SceneLists::Entry> entries, renderer::ModelLibrary& library,
                                const glm::vec3& eye, const float draw_distance, const float zoom) {
    sprites_.clear();
    if (!system_) return;
    const auto& config = system_->config();
    const auto& heads = system_->heads();
    const bool keep_names = SceneLists::enabled();
    if (keep_names && found_names_.size() != system_->objects().size()) found_names_.assign(system_->objects().size(), {});
    // RTS 0x408574: far, distance * 0.012 * LightsScale * |u1 - u0|,
    // times width / 512 for an ACE texture (PROBABLE: flag +13).
    const auto lens_texture = [&](const formats::SignalType& type, bool& complete) {
        LensTexture lens;
        complete = true;
        if (const auto* light_texture = config.find_texture(type.light_texture)) {
            std::string key = light_texture->name;
            for (auto& c : key) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            if (const auto it = light_textures_.find(key); it != light_textures_.end()) lens.texture = it->second;
            else complete = false; // its sprite not made yet
            lens.uv = {light_texture->uv[0], light_texture->uv[1], light_texture->uv[2], light_texture->uv[3]};
            lens.far_scale = 0.012f * std::abs(light_texture->uv[0] - light_texture->uv[2]);
            if (const auto width = light_texture_widths_.find(key); width != light_texture_widths_.end()) {
                lens.far_scale *= static_cast<float>(width->second / 512);
            }
        }
        return lens;
    };
    // RTS 0x4491E8: the light's Position plus the translation (not the
    // rotation) of the head sub-object's matrix (below).
    const auto head_offset = [](const assets::Model* rig, const formats::SignalShape* shape, const std::uint32_t sub_object) {
        glm::vec3 offset{0.0f};
        if (!rig || !shape) return offset;
        for (const auto& sub : shape->sub_objects) {
            if (sub.index != sub_object) continue;
            for (const auto& matrix : rig->nodes) {
                std::string a = matrix.name;
                std::string b = sub.name;
                for (auto& c : a) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                for (auto& c : b) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                if (a == b) {
                    offset = {matrix.values[9], matrix.values[10], matrix.values[11]};
                    break;
                }
            }
        }
        return offset;
    };
    for (const auto& entry : entries) {
        if (entry.index >= instances.size()) break;
        const auto& instance = instances[entry.index];
        if (instance.kind != formats::WorldObjectKind::signal) continue;
        const auto position = glm::vec3{instance.transform[3]};
        if (glm::distance(position, eye) > draw_distance) continue;
        const auto found = by_world_object.find({instance.world_tile_x, instance.world_tile_z, instance.uid});
        if (found == by_world_object.end()) continue;
        const auto& object = system_->objects()[found->second];
        const auto* model = entry.model ? entry.model : library.find(instance.source_path);
        const auto* rig = model ? model->rig() : nullptr;
        // The names found once an object and its model's rig (a reload
        // makes another rig: found again).
        ObjectNames* names = keep_names ? &found_names_[found->second] : nullptr;
        if (names && (!names->found || names->rig != rig)) {
            names->shape = config.find_shape(core::path_text(object.placement.shape_file.filename()));
            names->rig = rig;
            names->head_offsets.clear();
            names->fronts.clear();
            for (const auto h : object.heads) names->head_offsets.push_back(head_offset(rig, names->shape, heads[h].sub_object));
            names->found = true;
        }
        const auto* shape = names ? names->shape : config.find_shape(core::path_text(object.placement.shape_file.filename()));
        for (std::size_t head_at = 0; head_at < object.heads.size(); ++head_at) {
            const auto h = object.heads[head_at];
            const auto& head = heads[h];
            if (!head.type) continue;
            const auto& type = *head.type;
            LensTexture lens;
            if (keep_names) {
                if (const auto kept = lens_textures_.find(&type); kept != lens_textures_.end()) {
                    lens = kept->second;
                } else {
                    bool complete = false;
                    lens = lens_texture(type, complete);
                    if (complete) lens_textures_.emplace(&type, lens);
                }
            } else {
                bool complete = false;
                lens = lens_texture(type, complete);
            }
            const std::uint32_t texture = lens.texture;
            const glm::vec4 uv = lens.uv;
            float far_scale = lens.far_scale;
            // A negative draw state lights nothing (RTS: a FAILED head with no
            // override, 0x499948).
            // openRTS: the far size is an angle (distance times the scale),
            // so a zoomed view (Ctrl and the wheel) made the lights that many
            // times bigger on the screen; it is divided by the zoom, and the
            // lights keep the size they have unzoomed. Near, the lens's own
            // Radius (a real size) is seen zoomed like the signal itself.
            // Only signals: the trains' lights stay as they are.
            far_scale /= (std::max)(zoom, 1.0f);
            // openRTS (a setting, not as in RTS): the lens's own size however
            // far, a dot of 2 pixels at least, as a far signal is seen.
            // A dot made bigger than the lens keeps half of its light spread
            // over it: far off the dot was as bright as the whole lens near
            // (testers 2026-12-05: a little too strong far off).
            float min_pixels = 0.0f;
            float spread_light = 0.0f;
            if (renderer::signal_lights_real_size()) {
                far_scale = 0.0f;
                min_pixels = 2.0f;
                spread_light = 0.5f;
            }
            if (head.draw_state < 0.0f) continue;
            const auto draw = static_cast<std::uint32_t>(head.draw_state);
            const formats::SignalDrawState* state = nullptr;
            for (const auto& candidate : type.draw_states) {
                if (candidate.index == draw) state = &candidate;
            }
            if (!state) continue;
            // RTS 0x4491E8: the light's Position plus the translation (not
            // the rotation) of the head sub-object's matrix. Position is
            // turned 180 degrees about the vertical against the shape (X and
            // Z flipped), so in shape space a light is at (tx - x, ty + y,
            // tz - z). Checked: TestRoute_RTS lenses face -Z (z flip); Kuban
            // T_Small_YGW_Rx-new has its red lens column at shape x +0.28
            // for Position x -0.28 (x flip).
            const glm::vec3 offset = names ? names->head_offsets[head_at] : head_offset(rig, shape, head.sub_object);
            const glm::mat4& frame = instance.transform;
            for (const auto& lit : state->lights) {
                if (lit.flashing && !(head.flash_timer < type.flash_on)) continue;
                const formats::SignalLight* light = nullptr;
                for (const auto& candidate : type.lights) {
                    if (candidate.index == lit.light) light = &candidate;
                }
                if (!light) continue;
                const formats::SignalLightColour* colour = nullptr;
                if (keep_names) {
                    const auto kept = light_colours_.try_emplace(light, nullptr);
                    if (kept.second) kept.first->second = config.find_colour(light->colour);
                    colour = kept.first->second;
                } else {
                    colour = config.find_colour(light->colour);
                }
                if (!colour || colour->argb[0] == 0 || (colour->argb[1] | colour->argb[2] | colour->argb[3]) == 0) continue;
                // RTS 0x449818: a quad of half size Radius in the signal's
                // own XY plane (identity light rotation), so it lies on the
                // lens: seen from the side it is edge-on, from behind the
                // housing hides it. openRTS puts it 1 cm in front of the
                // lens's glass (lens_front).
                const float z = offset.z - light->position[2];
                const glm::vec3 at{offset.x - light->position[0], light->position[1] + offset.y, z};
                float front = 0.0f;
                if (names) {
                    // By its shape's and its type's names: once an object's light.
                    auto kept = std::find_if(names->fronts.begin(), names->fronts.end(), [&](const auto& each) { return each.first == light; });
                    if (kept == names->fronts.end())
                        kept = names->fronts.insert(kept, {light, lens_front(instance.source_path, type.name, light->index, at)});
                    front = kept->second;
                } else {
                    front = lens_front(instance.source_path, type.name, light->index, at);
                }
                const auto world = glm::vec3{frame * glm::vec4{at.x, at.y, front, 1.0f}};
                const auto axis_x = glm::normalize(glm::vec3{frame[0]});
                const auto axis_y = glm::normalize(glm::vec3{frame[1]});
                // RTS keeps GL_CULL_FACE on (enabled in create_game_window,
                // default back faces): the one-sided quad is not drawn from
                // behind the lens plane. Its winding is fixed, so every lens
                // faces -Z in shape space wherever its Position lies. openRTS
                // took the side of z until 2026-11-15: a Position a little
                // behind the head's origin (Lviv's mast heads at -0.03, the
                // DZHD's t_head_yg_rx, 560 lights) was lit from behind only
                // (testers 2026-11-15; openrts-signal-check --lenses).
                const auto facing = -glm::normalize(glm::vec3{frame[2]});
                if (glm::dot(eye - world, facing) <= 0.0f) continue;
                // openRTS with the lens-sized lights: a lens throws its light
                // along its axis, its spreading glass a little to the sides;
                // off the axis the light falls off: full within 8 degrees,
                // about half at 25, a tenth at 45, a glint of 4 % from the
                // side. RTS lights the quad the same from any angle (testers
                // 2026-12-05: the lights were seen too strongly from the side).
                float glow = 1.0f;
                if (renderer::signal_lights_real_size()) {
                    const float along = glm::dot(glm::normalize(eye - world), facing);
                    const float off = glm::degrees(std::acos(std::clamp(along, -1.0f, 1.0f)));
                    const float t = (std::max)(off - 8.0f, 0.0f) / 25.0f;
                    glow = 0.04f + 0.96f * std::exp(-t * t);
                }
                const auto alpha = static_cast<std::uint32_t>(std::lround(static_cast<float>(colour->argb[0]) * glow));
                const auto packed = static_cast<std::uint32_t>(colour->argb[1]) | (static_cast<std::uint32_t>(colour->argb[2]) << 8)
                    | (static_cast<std::uint32_t>(colour->argb[3]) << 16) | (alpha << 24);
                // openRTS: the light texture's bright core is about a fifth of
                // the quad, right for a lens (Radius 0.49: a core of some
                // 20 cm), not for a route indicator's dots (Kuban's
                // T_Head_YR_Gx_N, 0.048: a core of 2 cm, a pixel or two
                // near, its letter seen only far, where the quad grows with
                // the distance; testers 2026-11-27). A light under 10 cm is
                // drawn 2.5 times bigger: its core the LED's size.
                const float radius = light->radius < 0.1f ? light->radius * 2.5f : light->radius;
                sprites_.push_back({.position = world,
                                    .radius = radius,
                                    .uv = uv,
                                    .colour = packed,
                                    .texture = texture,
                                    .far_scale = far_scale,
                                    .axis_x = axis_x,
                                    .axis_y = axis_y,
                                    .min_pixels = min_pixels,
                                    .spread_light = spread_light});
            }
        }
    }
}

float SignalView::lens_front(const core::VirtualPath& shape, const std::string& type, const std::uint32_t light, const glm::vec3& at) {
    // Every lens faces -Z (RTS's one-sided quad, see above).
    constexpr float toward = -1.0f;
    const auto key = std::tuple{shape.key(), type, light};
    if (const auto it = lens_fronts_.find(key); it != lens_fronts_.end()) return it->second;

    auto [geometry, inserted] = lens_shapes_.try_emplace(shape.key());
    if (inserted && vfs_) {
        // The shape's triangles in its root space (through the matrix
        // hierarchy, row vectors), the nearest distance level only.
        if (const auto model = assets::load_msts_shape(*vfs_, shape).model; model.ok()) {
            const auto to_root = [&](std::int32_t m, glm::vec3 p) {
                for (int guard = 0; m >= 0 && static_cast<std::size_t>(m) < model.nodes.size() && guard < 64; ++guard) {
                    const auto& v = model.nodes[static_cast<std::size_t>(m)].values;
                    p = {p.x * v[0] + p.y * v[3] + p.z * v[6] + v[9], p.x * v[1] + p.y * v[4] + p.z * v[7] + v[10],
                         p.x * v[2] + p.y * v[5] + p.z * v[8] + v[11]};
                    m = static_cast<std::size_t>(m) < model.parents.size() ? model.parents[static_cast<std::size_t>(m)] : -1;
                }
                return p;
            };
            for (const auto& draw : model.draws) {
                if (draw.level != 0) continue;
                for (std::uint32_t k = 0; k < draw.index_count; ++k) {
                    const auto index = model.indices[draw.first_index + k];
                    if (index >= model.vertices.size()) break;
                    const auto& p = model.vertices[index].position;
                    geometry->second.push_back(to_root(draw.node, {p[0], p[1], p[2]}));
                }
                geometry->second.resize(geometry->second.size() / 3 * 3);
            }
        }
    }

    // openRTS (RTS draws the quad at Position, depth tested against the
    // signal, 0x40C097): a ray from the light towards where its lens faces;
    // the frontmost surface it meets within 15 cm (the lens's glass, its
    // rim) is what the quad goes 1 cm in front of. Some heads give a
    // Position inside the lens (Novokuznetsk's -new heads: the glass 4.7 cm
    // in front of it), where RTS's own rule leaves the lens unlit and only
    // the glow's edge past the housing seen.
    float front = at.z;
    const auto& triangles = geometry->second;
    for (std::size_t t = 0; t + 2 < triangles.size(); t += 3) {
        const auto& a = triangles[t];
        const auto& b = triangles[t + 1];
        const auto& c = triangles[t + 2];
        const float det = (b.x - a.x) * (c.y - a.y) - (c.x - a.x) * (b.y - a.y);
        if (std::fabs(det) < 1e-9f) continue;
        const float wb = ((at.x - a.x) * (c.y - a.y) - (c.x - a.x) * (at.y - a.y)) / det;
        const float wc = ((b.x - a.x) * (at.y - a.y) - (at.x - a.x) * (b.y - a.y)) / det;
        const float wa = 1.0f - wb - wc;
        if (wa < 0.0f || wb < 0.0f || wc < 0.0f) continue;
        const float z = wa * a.z + wb * b.z + wc * c.z;
        const float ahead = (z - at.z) * toward; // > 0: in front of the light
        if (ahead > 0.0f && ahead <= 0.15f && (z - front) * toward > 0.0f) front = z;
    }
    if (front != at.z) {
        std::cout << trf("signal light %s %u (%s): %ld mm behind its lens's glass, drawn in front of it", type.c_str(), light,
                         std::string(shape.filename()).c_str(), std::lround(std::fabs(front - at.z) * 1000.0f))
                  << std::endl;
    }
    front += 0.01f * toward;
    lens_fronts_.emplace(key, front);
    return front;
}

void SignalView::draw_lights(const WGPURenderPassEncoder pass, const FrameView& frame, const float viewport_height,
                             const renderer::GlowBlend blend) {
    if (!glows_) return;
    glows_->set_sprites(sprites_);
    glows_->render(pass, frame.projection, frame.view, viewport_height, blend);
}

void SignalView::draw_bloom(const WGPURenderPassEncoder pass, const FrameView& frame, const float viewport_height) {
    if (!glows_ || sprites_.empty()) return;
    glows_->render_bloom(pass, frame.projection, frame.view, viewport_height);
}

void SignalView::draw(const WGPURenderPassEncoder pass, const FrameView& frame, const float viewport_height) {
    (void)viewport_height;
    if (markers_ && system_ && show_markers_) {
        // A post per head, coloured by its aspect, within 3 km.
        std::vector<renderer::DebugVertex> lines;
        for (const auto& head : system_->heads()) {
            if (!head.placed) continue;
            const auto point = network_->point(head.node, head.offset);
            if (!point) continue;
            const glm::vec3 base{
                static_cast<float>((point->tile_x - origin_.tile_x) * simulation::tile_size + point->x - origin_.x),
                static_cast<float>(point->y - origin_.y) + 0.5f,
                static_cast<float>((point->tile_z - origin_.tile_z) * simulation::tile_size + point->z - origin_.z)};
            if (glm::distance(base, frame.eye) > 3000.0f) continue;
            const auto aspect = static_cast<int>(head.aspect());
            const auto colour = aspect == 0 ? renderer::debug_colour(255, 30, 30)
                : aspect <= 2              ? renderer::debug_colour(255, 120, 0)
                : aspect <= 5              ? renderer::debug_colour(255, 230, 0)
                : aspect <= 7              ? renderer::debug_colour(0, 230, 60)
                                           : renderer::debug_colour(160, 160, 160);
            lines.push_back({base, colour});
            lines.push_back({base + glm::vec3{0.0f, 6.0f, 0.0f}, colour});
        }
        markers_->set_lines(lines);
        markers_->render(pass, frame.projection * frame.view);
    }
}

void SignalView::collect_labels(std::vector<WorldLabel>& labels, const glm::vec3& eye, const float range) const {
    if (!system_) return;
    const auto& heads = system_->heads();
    const auto& objects = system_->objects();
    for (std::uint32_t o = 0; o < objects.size(); ++o) {
        const auto& object = objects[o];
        const auto& placement = object.placement;
        const glm::vec3 base{
            static_cast<float>((placement.position.tile_x - origin_.tile_x) * formats::route_tile_size + placement.position.x - origin_.x),
            static_cast<float>(placement.position.y - origin_.y),
            static_cast<float>((placement.position.tile_z - origin_.tile_z) * formats::route_tile_size + placement.position.z - origin_.z)};
        if (glm::distance(base, eye) > range) continue;
        // Above the highest light of its heads (lights below the ground are
        // the "no light" placeholders).
        float top = 1.0f;
        std::string text = "signal uid " + std::to_string(placement.uid);
        bool danger = false;
        for (const auto h : object.heads) {
            const auto& head = heads[h];
            if (head.type) {
                for (const auto& light : head.type->lights) top = (std::max)(top, light.position[1]);
            }
            text += "\n#" + std::to_string(h) + " " + (head.type ? head.type->name : std::string{"?"}) + "  "
                + aspect_name(head.state) + " (" + std::to_string(static_cast<int>(head.draw_state)) + ")";
            // `enabled` (script variable): the head is in a train's chain of
            // signals ahead; the others run free every frame (RTS 0x479AFC).
            if (head.enabled != 0.0f) text += "  [train]";
            danger = danger || head.state <= static_cast<float>(formats::SignalAspect::stop_and_proceed);
        }
        labels.push_back({.position = base + glm::vec3{0.0f, top + 1.2f, 0.0f},
                          .text = std::move(text),
                          .colour = danger ? 0xff6060ffu : 0xff80ff80u});
    }
}

void SignalView::draw_overlay() {
#ifdef OPENRTS_HAS_IMGUI
    if (!ImGui::CollapsingHeader(tr("Signals"), ImGuiTreeNodeFlags_DefaultOpen)) return;
    if (system_ && loaded_ && loaded_->scripts) {
        ImGui::Text(tr("Signals: %zu objects, %zu heads, %zu scripts"), system_->objects().size(), system_->heads().size(),
                    loaded_->scripts->scripts.size());
    } else {
        ImGui::TextUnformatted(status_.c_str()); // loading, or the error (as in the log)
    }
    if (!system_) return;
    const auto& stats = system_->stats();
    ImGui::Text(tr("Last step: %zu chain runs, %zu free runs; %zu heads run every step"), stats.chain_runs, stats.free_runs,
                stats.always_run_heads);
    ImGui::Text(tr("Lights drawn: %zu"), sprites_.size());
    // The lights are always drawn (2026-12-01: the "Lights" tick, unticked by
    // chance in this panel, left the signals dark).
    ImGui::SameLine();
    ImGui::Checkbox(tr("Aspect posts"), &show_markers_);
    if (train_) {
        const auto ahead = system_->ahead(*train_);
        if (ahead.valid) {
            ImGui::Text(tr("Next signal: %s in %.0f m%s"), formats::to_string(ahead.aspect), ahead.distance,
                        ahead.speed >= 0.0f ? (" (limit " + std::to_string(static_cast<int>(ahead.speed * 3.6f)) + " km/h)").c_str() : "");
        } else {
            ImGui::TextUnformatted(tr("Next signal: none ahead"));
        }
        ImGui::Text(tr("Passed %zu signals, %zu at danger%s%s"), passes_, passes_at_danger_, last_pass_.empty() ? "" : tr("; last: "),
                    last_pass_.c_str());
    }
    if (ImGui::TreeNode(tr("Nearest head"))) {
        // The head nearest to the camera.
        const auto& heads = system_->heads();
        std::optional<std::uint32_t> best;
        float best_distance = 1e9f;
        for (std::uint32_t h = 0; h < heads.size(); ++h) {
            const auto& placement = system_->objects()[heads[h].object].placement;
            const glm::vec3 local{
                static_cast<float>((placement.position.tile_x - origin_.tile_x) * formats::route_tile_size + placement.position.x - origin_.x),
                static_cast<float>(placement.position.y - origin_.y),
                static_cast<float>((placement.position.tile_z - origin_.tile_z) * formats::route_tile_size + placement.position.z - origin_.z)};
            const float d = glm::distance(local, eye_);
            if (d < best_distance) {
                best_distance = d;
                best = h;
            }
        }
        if (best) {
            const auto& head = heads[*best];
            ImGui::Text(tr("Head %u, %.0f m away: %s, item %u, node %u at %.1f m %s"), *best, best_distance,
                        head.type ? head.type->display_name.c_str() : "?", head.track_item, head.node, head.offset,
                        head.forward ? tr("forward") : tr("backward"));
            ImGui::Text(tr("Aspect %s, draw state %.0f, speed %.1f, mode %.0f"), aspect_name(head.state), head.draw_state,
                        head.speed, head.mode);
            ImGui::Text(tr("block_state %d, route_set %d%s"), system_->block_state(*best), system_->route_set(*best),
                        system_->reads_stale(*best) ? ", reads a stale local" : "");
            for (const auto& [name, value] : system_->locals(*best)) ImGui::Text("  local %s = %g", name.c_str(), value);
        }
        ImGui::TreePop();
    }
#endif
}

} // namespace openrts::viewer
#endif
