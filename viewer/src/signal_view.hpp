#pragma once

#ifdef OPENRTS_HAS_WGPU
#include "scene_lists.hpp"
#include <functional>
#include <future>
#include <map>
#include <optional>
#include <memory>
#include <span>
#include <string>
#include <tuple>
#include <vector>

#include <glm/mat4x4.hpp>
#include <webgpu/webgpu.h>

#include <openrts/assets/route_pickups.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/formats/route_database.hpp>
#include <openrts/formats/route_world.hpp>
#include <openrts/renderer/debug_lines.hpp>
#include <openrts/renderer/glow_sprites.hpp>
#include <openrts/renderer/model_library.hpp>
#include <openrts/renderer/model_renderer.hpp>
#include <openrts/renderer/route_streamer.hpp>
#include <openrts/simulation/signals.hpp>

#include "viewer_scene.hpp"

namespace openrts::viewer {

// The route's signals in the viewer: the signal system (loaded in the
// background: sigcfg, compiled scripts, every world signal), stepped with
// the train on the 0.05 s step, lit lights on the drawn signal shapes, and a
// panel with the train's next signal and a picked head's script state.
class SignalView {
public:
    SignalView(std::shared_ptr<const core::Vfs> vfs, core::VirtualPath route, formats::RoutePosition origin,
               simulation::TrackNetwork& network, bool find_pickups = false);
    ~SignalView();

    // `find_pickups`: its walk over the route's world takes every pickup too;
    // given once, when it has ended, with the route's database.
    struct RoutePickups {
        std::shared_ptr<const formats::RouteDatabase> database;
        std::vector<assets::RoutePickup> pickups;
    };
    [[nodiscard]] std::optional<RoutePickups> take_pickups();
    // The route's database, once read; null before that and for a route without one.
    [[nodiscard]] std::shared_ptr<const formats::RouteDatabase> database() const;

    void attach(WGPUDevice device, WGPUTextureFormat target_format);
    void detach();
    // `train`: the driven train (panel: next signal); `trains`: every train
    // on the track, for occupancy and the signal chains.
    void update(float elapsed, const simulation::Train* train, std::span<const simulation::Train* const> trains,
                const glm::vec3& eye);
    // Before the trains step (TrainView's signal intake): the trains just
    // put down known to the signals at once (SignalSystem::take_new).
    void take_new_trains(std::span<const simulation::Train* const> trains);
    // Lights of the signal instances drawn this frame. `zoom`: the view's
    // zoom (ViewerCamera::view_zoom); a light far off keeps its size on the
    // screen through it.
    // `entries`: the visible signals (SceneLists).
    void collect_lights(std::span<const renderer::StreamedInstance> instances, std::span<const SceneLists::Entry> entries,
                        renderer::ModelLibrary& library, const glm::vec3& eye, float draw_distance, float zoom = 1.0f);
    // The signal lights (where RTS draws its lights: after the glass, before the cab).
    // The lights as drawn by draw_lights, into the bloom's source.
    void draw_bloom(WGPURenderPassEncoder pass, const FrameView& frame, float viewport_height);
    void draw_lights(WGPURenderPassEncoder pass, const FrameView& frame, float viewport_height, renderer::GlowBlend blend);
    // The helper markers (posts by aspect), before the glass.
    void draw(WGPURenderPassEncoder pass, const FrameView& frame, float viewport_height);
    // Optional head sub-objects a signal instance does not use (its
    // SignalSubObjs), collapsed so they are not drawn. Empty: draw as is.
    // Good till the next call for the same signal.
    [[nodiscard]] std::span<const renderer::NodeAdjustment> hidden_parts(const renderer::StreamedInstance& instance,
                                                                         const renderer::RenderModel& model);
    void draw_overlay();
    void set_origin(const formats::RoutePosition& origin) { origin_ = origin; }
    // One label per signal within `range` of `eye`, above its highest light:
    // the world UiD and, per head, its index, type, aspect and draw state.
    void collect_labels(std::vector<WorldLabel>& labels, const glm::vec3& eye, float range) const;
    [[nodiscard]] bool ready() const noexcept { return system_ != nullptr; }
    [[nodiscard]] const simulation::SignalSystem* system() const noexcept { return system_.get(); }
    // The signals passed at danger since asked: train, the head's TDB item, the aspect.
    struct DangerPass {
        std::uint64_t train{};
        std::uint32_t item{};
        std::uint8_t aspect{};
    };
    [[nodiscard]] std::vector<DangerPass> take_danger_passes() { return std::exchange(danger_passes_, {}); }
    [[nodiscard]] simulation::SignalSystem* system() noexcept { return system_.get(); }
    // Movement authority of the trains (their reserved way); passed on to
    // the signal system once it is loaded.
    void set_authority(std::function<std::optional<simulation::ReservedWay>(const simulation::Train&)> authority);
    // The player's train: signals ahead of both its ends (SignalSystem::set_player).
    void set_player(std::function<bool(const simulation::Train&)> is_player);
    // Signal names from the route database (RTS Ctrl+F7): within 150 m of
    // `eye`, 3 m above the signal, fading from 30 m on.
    void collect_names(std::vector<WorldLabel>& labels, const glm::vec3& eye) const;
    // The name of signal object `object` (empty when the database has none;
    // its heads' different names joined by " / ").
    [[nodiscard]] std::string object_name(std::uint32_t object) const;
    // The name of head `head`: its TDB item's (empty when none).
    [[nodiscard]] std::string head_name(std::uint32_t head) const;
    [[nodiscard]] std::size_t named_signals() const noexcept { return names_.size(); }
    // The TDB signal items' names from the route database (the script mods' track.Signal).
    [[nodiscard]] const std::map<std::uint32_t, std::string>& item_names() const noexcept { return item_names_; }
    // A line from every signal within `range` of `eye` down to the place on
    // the track each of its heads stands for (which track it governs).
    void collect_links(std::vector<WorldLine>& lines, const glm::vec3& eye, float range) const;

private:
    struct Loaded;
    std::shared_ptr<const core::Vfs> vfs_;
    core::VirtualPath route_;
    formats::RoutePosition origin_;
    simulation::TrackNetwork* network_;
    bool find_pickups_ = false; // asked, not taken yet
    std::future<std::unique_ptr<Loaded>> loading_;
    std::unique_ptr<Loaded> loaded_;
    std::unique_ptr<simulation::SignalSystem> system_;
    std::map<std::tuple<std::int32_t, std::int32_t, std::uint32_t>, std::uint32_t> by_world_object; // tile x, z, uid -> object
    std::unique_ptr<renderer::GlowSpriteRenderer> glows_;
    std::unique_ptr<renderer::DebugLineRenderer> markers_;
    std::map<std::string, std::uint32_t> light_textures_; // LightTex name (lower case) -> sprite texture
    std::map<std::string, std::uint32_t> light_texture_widths_; // pixels
    // What collect_lights found by names (the shape by its file, a head's
    // lens texture, its sub-object's matrix, a light's colour), kept: it
    // looked them up and lower-cased them every frame (SceneLists::enabled;
    // off: as before).
    struct ObjectNames {
        const void* rig = nullptr; // the model's rig they were found in
        const formats::SignalShape* shape = nullptr;
        std::vector<glm::vec3> head_offsets; // by the object's heads
        std::vector<std::pair<const formats::SignalLight*, float>> fronts; // lens_front of each light shown
        bool found = false;
    };
    std::vector<ObjectNames> found_names_; // by system_->objects()
    // hidden_parts by object, found by their names (lower-cased, each of the
    // shape's against each of the rig's) once a rig.
    struct HiddenParts {
        const void* rig = nullptr;
        std::vector<renderer::NodeAdjustment> parts;
    };
    std::vector<HiddenParts> hidden_parts_;
    struct LensTexture {
        std::uint32_t texture = 0;
        glm::vec4 uv{0.0f, 0.0f, 1.0f, 1.0f};
        float far_scale = 0.012f;
    };
    std::map<const formats::SignalType*, LensTexture> lens_textures_;
    std::map<const formats::SignalLight*, const formats::SignalLightColour*> light_colours_;
    bool textures_uploaded_ = false;
    bool show_markers_ = false;
    std::vector<renderer::GlowSprite> sprites_;
    // openRTS: where a light's quad goes in front of its lens. A signal
    // shape's triangles (shape root space, the nearest distance level),
    // loaded once; each light's place once (shape, type, light index).
    [[nodiscard]] float lens_front(const core::VirtualPath& shape, const std::string& type, std::uint32_t light, const glm::vec3& at);
    std::map<std::string, std::vector<glm::vec3>> lens_shapes_;
    std::map<std::tuple<std::string, std::string, std::uint32_t>, float> lens_fronts_;
    double accumulator_{};
    const simulation::Train* train_ = nullptr;
    glm::vec3 eye_{};
    std::size_t passes_ = 0, passes_at_danger_ = 0;
    std::string last_pass_;
    std::string status_ = "loading signals...";
    std::function<std::optional<simulation::ReservedWay>(const simulation::Train&)> authority_;
    std::function<bool(const simulation::Train&)> player_;
    struct Name {
        formats::RoutePosition position;
        std::string text;
    };
    std::vector<Name> names_;
    std::map<std::uint32_t, std::string> object_names_; // signal object -> name
    std::map<std::uint32_t, std::string> item_names_;   // TDB signal item -> name
    std::vector<DangerPass> danger_passes_;
};

} // namespace openrts::viewer
#endif
