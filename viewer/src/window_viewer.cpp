// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "window_viewer.hpp"
#include "vr_session.hpp"
#include "inspector.hpp"
#include "editor_pick.hpp"
#include "editor_brush_decal.hpp"
#include "editor_overlay_decal.hpp"
#include "editor_map_lines.hpp"
#include "editor_thumbnails.hpp"
#include "consist_pictures.hpp"
#include "bones_studio.hpp"
#include "consist_studio.hpp"
#include "file_dialog.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <openrts/core/installation.hpp>
#include <openrts/core/load_budget.hpp>
#include <openrts/core/profile.hpp>

#ifdef OPENRTS_HAS_WGPU
#include <openrts/renderer/depth.hpp>
#include <openrts/renderer/bc7.hpp>
#include <openrts/renderer/forest_clearance.hpp>
#include <openrts/renderer/hdr_output.hpp>
#include <openrts/renderer/glow_sprites.hpp>
#include <openrts/renderer/native_sky.hpp>
#include <openrts/renderer/lightning.hpp>
#include <openrts/renderer/terrain_renderer.hpp>
#include <openrts/renderer/webgpu_texture.hpp>
#include <openrts/renderer/model_library.hpp>
#include <openrts/assets/texture.hpp>
#include <openrts/formats/block_compression.hpp>
#include <openrts/renderer/screen_quads.hpp>
#include <openrts/renderer/auto_exposure.hpp>
#include <openrts/renderer/motion_vectors.hpp>
#include "dlss_upscaler.hpp"
#include <openrts/renderer/temporal_aa.hpp>
#include <openrts/renderer/fsr_upscaler.hpp>
#include <openrts/renderer/frame_generator.hpp>
#include <openrts/renderer/thin_wires.hpp>
#include <openrts/renderer/tone_map.hpp>
#include <openrts/renderer/bloom.hpp>
#include <openrts/renderer/light_shafts.hpp>
#include <openrts/renderer/depth_export.hpp>
#include <algorithm>
#include <random>
#include <array>
#include <cfloat>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <ctime>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <utility>
#include <set>
#include <vector>

#include <glm/ext/matrix_clip_space.hpp>

#include <openrts/renderer/route_space.hpp>
#include <openrts/renderer/scene_effects.hpp>
#include <openrts/renderer/ray_scene.hpp>
#include <openrts/renderer/renderer_capabilities.hpp>
#include <openrts/renderer/webgpu_context.hpp>
#include <openrts/renderer/gpu_ledger.hpp>

#include "controls_help.hpp"
#include "discord_status.hpp"
#include "frame_limiter.hpp"
#include "game_menu.hpp"
#include "graphics_presets_ui.hpp"
#include "atmosphere_ui.hpp"
#include "side_mirror_views.hpp"
#include "sound_extras_ui.hpp"
#include "sound_mixer.hpp"
#include "sound_watch.hpp"
#include "graphics_settings.hpp"
#include "weather_cycle.hpp"
#include <openrts/renderer/gpu_pass_timer.hpp>
#include <openrts/renderer/video_memory.hpp>
#include <openrts/renderer/weather_particles.hpp>
#include "key_layout.hpp"
#include "mouse_look.hpp"
#include "ui_fonts.hpp"
#include "ui_slider.hpp"
#include "ui_text.hpp"
#include "log_console.hpp"
#include "arm_console.hpp"
#include "game_mods.hpp"
#include "mod_shader_passes.hpp"
#include "game_mods_world.hpp"
#include "mod_ui.hpp"
#include "rts_config.hpp"
#include "thunder_view.hpp"
#include "brake_settings_ui.hpp"
#include "viewer_state.hpp"

#include <webgpu/wgpu.h>

#include "exit_codes.hpp"
#include "file_dialog.hpp"
#include "gamepad.hpp"
#include "update_parts.hpp"
#include "hang_watch.hpp"
#include "benchmark.hpp"
#include <openrts/renderer/benchmark_overrides.hpp>
#include "benchmark_graph.hpp"

#if defined(OPENRTS_HAS_GLFW) && defined(_WIN32)
#include <GLFW/glfw3.h>
#define GLFW_EXPOSE_NATIVE_WIN32
#include <GLFW/glfw3native.h>

#ifdef OPENRTS_HAS_IMGUI
#include <imgui.h>
#include <ImGuizmo.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_wgpu.h>
#include <openrts/assets/terrain_tile.hpp>
#include <openrts/editor/host.hpp>
#include <openrts/ui/game_view.hpp>
#include <openrts/ui/layout.hpp>
#include <openrts/ui/look.hpp>
#endif
#include <openrts/core/core.hpp>
#include <openrts/core/json5.hpp>
#include <openrts/formats/png_file.hpp>
#include <openrts/platform/event_pump.hpp>

namespace openrts::viewer {
namespace {

// The gamepad as the keyboard and the mouse (gamepad.hpp): its keys held
// count as the keyboard's wherever the keys are read as they stand.
Gamepad* gamepad = nullptr;
// The settings' "Gamepad" (viewer_state.ini's gamepad=0: not read; a
// keyboard with a gamepad mode, as Wooting's, is an XInput pad to Windows
// all the time) and the pad found now (GLFW's name; empty: none).
bool gamepad_on = true;
std::string gamepad_found;
[[nodiscard]] bool key_down(GLFWwindow* window, const int key) {
    return glfwGetKey(window, key) == GLFW_PRESS || (gamepad && gamepad->holds_key(key));
}

#ifdef OPENRTS_HAS_IMGUI
// The map editor round the game (--editor, docs/editor.md): null without it.
editor::Host* editor_host = nullptr;
// Its Edit tab is shown: the editor's camera, the world standing.
[[nodiscard]] bool editing() {
    return editor_host && editor_host->tab() == editor::Tab::edit;
}
#else
[[nodiscard]] constexpr bool editing() {
    return false;
}
#endif

// Where the game's picture lies in the window, its pixels: the whole
// window, or the map editor's panel.
struct GameRect {
    double left = 0.0, top = 0.0, width = 0.0, height = 0.0;
};

// A greyed note under a setting, wrapped at the window's (or the column's)
// edge: the long ones ran past it (testers 2026-11-30, the start menu and
// the settings cut at their edges).
void disabled_note(const char* text) {
#ifdef OPENRTS_HAS_IMGUI
    // Not ImGui's own (0): in a window that scrolls sideways it follows the
    // widest item, past the shown edge.
    ui::wrapped_hint(text);
#else
    (void)text;
#endif
}

// The tone-mapped frame FSR reads before it makes the window's picture.
struct FsrTarget {
    WGPUTexture texture = nullptr;
    WGPUTextureView view = nullptr;
    std::uint32_t width = 0, height = 0;

    FsrTarget() = default;
    FsrTarget(const FsrTarget&) = delete;
    FsrTarget& operator=(const FsrTarget&) = delete;
    ~FsrTarget() { release(); }

    void release() {
        if (view) wgpuTextureViewRelease(view);
        if (texture) wgpuTextureRelease(texture);
        view = nullptr;
        texture = nullptr;
        width = height = 0;
    }

    bool ensure(const WGPUDevice device, const std::uint32_t w, const std::uint32_t h, const WGPUTextureFormat format) {
        if (view && w == width && h == height) return true;
        release();
        const WGPUTextureDescriptor descriptor{
            .usage = WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_TextureBinding,
            .dimension = WGPUTextureDimension_2D,
            .size = {w, h, 1},
            .format = format,
            .mipLevelCount = 1,
            .sampleCount = 1,
        };
        texture = wgpuDeviceCreateTexture(device, &descriptor);
        if (texture) view = wgpuTextureCreateView(texture, nullptr);
        width = texture ? w : 0;
        height = texture ? h : 0;
        return view != nullptr;
    }
};

// The scene's depth and MSAA colour at a size of their own (an upscaler's
// internal size), and its HDR frame when asked (TAAU; DLSS draws into its
// shared texture), made again when the size changes.
struct SceneTargets {
    WGPUTexture depth = nullptr, msaa = nullptr, colour = nullptr;
    WGPUTextureView depth_view = nullptr, msaa_view = nullptr, colour_view = nullptr;
    std::uint32_t width = 0, height = 0, samples = 0;
    bool with_colour = false;

    SceneTargets() = default;
    SceneTargets(const SceneTargets&) = delete;
    SceneTargets& operator=(const SceneTargets&) = delete;
    ~SceneTargets() { release(); }

    void release() {
        if (depth_view) wgpuTextureViewRelease(depth_view);
        if (msaa_view) wgpuTextureViewRelease(msaa_view);
        if (colour_view) wgpuTextureViewRelease(colour_view);
        if (depth) wgpuTextureRelease(depth);
        if (msaa) wgpuTextureRelease(msaa);
        if (colour) wgpuTextureRelease(colour);
        depth_view = msaa_view = colour_view = nullptr;
        depth = msaa = colour = nullptr;
        width = height = samples = 0;
        with_colour = false;
    }

    bool ensure(const WGPUDevice device, const std::uint32_t w, const std::uint32_t h, const std::uint32_t sample_count,
                const bool colour_too = false) {
        if (w == width && h == height && sample_count == samples && colour_too == with_colour && depth_view) return true;
        release();
        if (colour_too) {
            const WGPUTextureDescriptor colour_descriptor{
                .usage = WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_TextureBinding,
                .dimension = WGPUTextureDimension_2D,
                .size = {w, h, 1},
                .format = renderer::hdr_format,
                .mipLevelCount = 1,
                .sampleCount = 1,
            };
            colour = wgpuDeviceCreateTexture(device, &colour_descriptor);
            if (colour) colour_view = wgpuTextureCreateView(colour, nullptr);
            renderer::clear_new_targets(device, {colour_view});
            with_colour = true;
        }
        const WGPUTextureDescriptor depth_descriptor{
            .usage = WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_TextureBinding,
            .dimension = WGPUTextureDimension_2D,
            .size = {w, h, 1},
            .format = renderer::depth_format,
            .mipLevelCount = 1,
            .sampleCount = sample_count,
        };
        depth = wgpuDeviceCreateTexture(device, &depth_descriptor);
        if (depth) depth_view = wgpuTextureCreateView(depth, nullptr);
        if (sample_count > 1) {
            const WGPUTextureDescriptor msaa_descriptor{
                .usage = WGPUTextureUsage_RenderAttachment,
                .dimension = WGPUTextureDimension_2D,
                .size = {w, h, 1},
                .format = renderer::hdr_format,
                .mipLevelCount = 1,
                .sampleCount = sample_count,
            };
            msaa = wgpuDeviceCreateTexture(device, &msaa_descriptor);
            if (msaa) msaa_view = wgpuTextureCreateView(msaa, nullptr);
        }
        width = w;
        height = h;
        samples = sample_count;
        return depth_view && (sample_count <= 1 || msaa_view) && (!colour_too || colour_view);
    }
};

// The map editor's game picture (docs/editor.md, stage 1): the frame drawn
// as into the window, but into textures of its panel's size; the panel
// shows the colour one (ImGui's image, 1:1), captures copy it. Made again
// when the size, the samples or the depth's use change.
struct GameViewTarget {
    WGPUTexture colour = nullptr, hdr = nullptr, depth = nullptr, msaa = nullptr;
    WGPUTextureView colour_view = nullptr, hdr_view = nullptr, depth_view = nullptr, msaa_view = nullptr;
    std::uint32_t width = 0, height = 0, samples = 0;
    bool with_hdr = false, depth_sampled = false;

    GameViewTarget() = default;
    GameViewTarget(const GameViewTarget&) = delete;
    GameViewTarget& operator=(const GameViewTarget&) = delete;
    ~GameViewTarget() { release(); }

    void release() {
        for (auto* view : {&colour_view, &hdr_view, &depth_view, &msaa_view}) {
            if (*view) wgpuTextureViewRelease(*view);
            *view = nullptr;
        }
        for (auto* texture : {&colour, &hdr, &depth, &msaa}) {
            if (*texture) wgpuTextureRelease(*texture);
            *texture = nullptr;
        }
        width = height = samples = 0;
    }

    // `format`: the window's; `scene_format`: what the scene draws in (HDR or the window's).
    bool ensure(const WGPUDevice device, const std::uint32_t w, const std::uint32_t h, const WGPUTextureFormat format,
                const WGPUTextureFormat scene_format, const std::uint32_t sample_count, const bool hdr_frame, const bool sampled_depth) {
        if (w == 0 || h == 0) return false;
        if (w == width && h == height && sample_count == samples && hdr_frame == with_hdr && sampled_depth == depth_sampled && colour_view)
            return true;
        release();
        const auto make = [&](WGPUTexture& texture, WGPUTextureView& view, const WGPUTextureFormat texture_format,
                              const WGPUTextureUsage usage, const std::uint32_t count) {
            const WGPUTextureDescriptor descriptor{
                .usage = usage,
                .dimension = WGPUTextureDimension_2D,
                .size = {w, h, 1},
                .format = texture_format,
                .mipLevelCount = 1,
                .sampleCount = count,
            };
            texture = wgpuDeviceCreateTexture(device, &descriptor);
            if (texture) view = wgpuTextureCreateView(texture, nullptr);
        };
        make(colour, colour_view, format, WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopySrc, 1);
        if (hdr_frame)
            make(hdr, hdr_view, renderer::hdr_format,
                 WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopySrc, 1);
        make(depth, depth_view, renderer::depth_format,
             WGPUTextureUsage_RenderAttachment | (sampled_depth ? WGPUTextureUsage_TextureBinding : WGPUTextureUsage_None), sample_count);
        if (sample_count > 1) {
            make(msaa, msaa_view, scene_format, WGPUTextureUsage_RenderAttachment, sample_count);
            renderer::clear_new_targets(device, {colour_view, hdr_view});
        }
        width = w;
        height = h;
        samples = sample_count;
        with_hdr = hdr_frame;
        depth_sampled = sampled_depth;
        return colour_view && depth_view && (!hdr_frame || hdr_view) && (sample_count <= 1 || msaa_view);
    }
};

// The game's picture made opaque before the editor's panel shows it: the
// scene leaves alpha under 1 at the edges of alpha-tested and blended
// things (grass, sleepers, poles), and ImGui's image blends, so the panel's
// dark background showed through there (0.4 % of the pixels darker than
// the picture captured, 2026-12-05). One triangle over the target writes
// alpha 1 only; the colour stays as drawn.
class OpaquePicture {
public:
    OpaquePicture() = default;
    OpaquePicture(const OpaquePicture&) = delete;
    OpaquePicture& operator=(const OpaquePicture&) = delete;
    ~OpaquePicture() {
        if (pipeline_) wgpuRenderPipelineRelease(pipeline_);
    }

    void draw(const WGPUDevice device, const WGPUCommandEncoder encoder, const WGPUTextureView target, const WGPUTextureFormat format) {
        if (!target) return;
        if (!pipeline_ || format_ != format) make(device, format);
        if (!pipeline_) return;
        const WGPURenderPassColorAttachment colour{
            .view = target, .depthSlice = WGPU_DEPTH_SLICE_UNDEFINED, .loadOp = WGPULoadOp_Load, .storeOp = WGPUStoreOp_Store};
        const WGPURenderPassDescriptor descriptor{.colorAttachmentCount = 1, .colorAttachments = &colour};
        const auto pass = wgpuCommandEncoderBeginRenderPass(encoder, &descriptor);
        wgpuRenderPassEncoderSetPipeline(pass, pipeline_);
        wgpuRenderPassEncoderDraw(pass, 3, 1, 0, 0);
        wgpuRenderPassEncoderEnd(pass);
        wgpuRenderPassEncoderRelease(pass);
    }

private:
    void make(const WGPUDevice device, const WGPUTextureFormat format) {
        if (pipeline_) wgpuRenderPipelineRelease(pipeline_);
        pipeline_ = nullptr;
        format_ = format;
        static constexpr const char* code = R"(
@vertex fn vs_main(@builtin(vertex_index) i: u32) -> @builtin(position) vec4f {
    let p = vec2f(f32((i << 1u) & 2u), f32(i & 2u));
    return vec4f(p * 2.0 - 1.0, 0.0, 1.0);
}
@fragment fn fs_main() -> @location(0) vec4f {
    return vec4f(0.0, 0.0, 0.0, 1.0);
}
)";
        const auto name = [](const char* value) { return WGPUStringView{.data = value, .length = WGPU_STRLEN}; };
        const WGPUShaderSourceWGSL source{.chain = {.sType = WGPUSType_ShaderSourceWGSL}, .code = name(code)};
        const WGPUShaderModuleDescriptor shader_descriptor{.nextInChain = &source.chain};
        const auto shader = wgpuDeviceCreateShaderModule(device, &shader_descriptor);
        if (!shader) return;
        const WGPUColorTargetState target{.format = format, .blend = nullptr, .writeMask = WGPUColorWriteMask_Alpha};
        const WGPUFragmentState fragment{.module = shader, .entryPoint = name("fs_main"), .targetCount = 1, .targets = &target};
        const WGPURenderPipelineDescriptor descriptor{
            .vertex = {.module = shader, .entryPoint = name("vs_main")},
            .primitive = {.topology = WGPUPrimitiveTopology_TriangleList},
            .multisample = {.count = 1, .mask = ~0u},
            .fragment = &fragment,
        };
        pipeline_ = wgpuDeviceCreateRenderPipeline(device, &descriptor);
        wgpuShaderModuleRelease(shader);
    }

    WGPURenderPipeline pipeline_ = nullptr;
    WGPUTextureFormat format_ = WGPUTextureFormat_Undefined;
};

constexpr int initial_width = 1280;
constexpr int initial_height = 720;
#ifdef OPENRTS_HAS_IMGUI
// The mark of a setting that waits for a restart (the only kind marked).
constexpr ImVec4 restart_colour{1.00f, 0.72f, 0.30f, 1.0f};
#endif
// The vertical field of view, degrees, when neither the panel nor RTS's
// config (FOV) gives one.
constexpr float default_fov_degrees = 48.7f;
constexpr double max_frame_seconds = 0.1;

class GlfwSession {
public:
    GlfwSession() : initialized_(glfwInit() == GLFW_TRUE) {}
    ~GlfwSession() {
        if (initialized_) glfwTerminate();
    }
    GlfwSession(const GlfwSession&) = delete;
    GlfwSession& operator=(const GlfwSession&) = delete;

    [[nodiscard]] bool ok() const noexcept { return initialized_; }

private:
    bool initialized_;
};

// Where a window was left, as viewer_state.ini keeps it ("x y width height
// maximized"): its restored rectangle (the content area, screen
// coordinates) and whether it was maximized. The game and the start menu
// keep one each (window_game, window_menu).
struct WindowPlacement {
    int x = 0;
    int y = 0;
    int width = initial_width;
    int height = initial_height;
    bool positioned = false; // x and y are known
    bool maximized = false;
    bool operator==(const WindowPlacement&) const = default;
};

[[nodiscard]] std::optional<WindowPlacement> remembered_placement(const std::string_view key) {
    const auto value = remembered(key);
    if (!value) return std::nullopt;
    std::istringstream fields(*value);
    WindowPlacement placement;
    int maximized = 0;
    if (!(fields >> placement.x >> placement.y >> placement.width >> placement.height >> maximized)) return std::nullopt;
    placement.width = std::clamp(placement.width, 320, 16384);
    placement.height = std::clamp(placement.height, 200, 16384);
    placement.positioned = true;
    placement.maximized = maximized != 0;
    return placement;
}

// Whether the title bar of a window placed so stays on a screen: a monitor
// unplugged since leaves the window where the system puts it.
[[nodiscard]] bool on_a_monitor(const WindowPlacement& placement) {
    int count = 0;
    GLFWmonitor** monitors = glfwGetMonitors(&count);
    for (int i = 0; i < count; ++i) {
        int x = 0, y = 0, width = 0, height = 0;
        glfwGetMonitorWorkarea(monitors[i], &x, &y, &width, &height);
        const int left = (std::max)(placement.x, x);
        const int right = (std::min)(placement.x + placement.width, x + width);
        const int top = (std::max)(placement.y - 30, y);
        const int bottom = (std::min)(placement.y, y + height);
        if (right - left >= 100 && bottom - top >= 15) return true;
    }
    return false;
}

// The monitor the window is on: its own when full screen, else the one that
// holds the window's centre, else the primary.
[[nodiscard]] GLFWmonitor* monitor_of(GLFWwindow* window) {
    if (auto* own = glfwGetWindowMonitor(window)) return own;
    int x = 0, y = 0, width = 0, height = 0;
    glfwGetWindowPos(window, &x, &y);
    glfwGetWindowSize(window, &width, &height);
    const int cx = x + width / 2;
    const int cy = y + height / 2;
    int count = 0;
    GLFWmonitor** monitors = glfwGetMonitors(&count);
    for (int i = 0; i < count; ++i) {
        const GLFWvidmode* video = glfwGetVideoMode(monitors[i]);
        int mx = 0, my = 0;
        glfwGetMonitorPos(monitors[i], &mx, &my);
        if (video && cx >= mx && cx < mx + video->width && cy >= my && cy < my + video->height) return monitors[i];
    }
    return glfwGetPrimaryMonitor();
}

// Shows the window as the window mode asks (window_mode.hpp): full screen in
// the monitor's own mode, borderless over the monitor, or back in the window
// at the place it had.
class WindowModeKeeper {
public:
    [[nodiscard]] WindowMode applied() const noexcept { return applied_; }

    void apply(GLFWwindow* window, const WindowMode mode) {
        if (mode == applied_) return;
        if (applied_ == WindowMode::windowed) {
            maximized_ = glfwGetWindowAttrib(window, GLFW_MAXIMIZED) != 0;
            if (maximized_) glfwRestoreWindow(window); // the place to come back to
            glfwGetWindowPos(window, &x_, &y_);
            glfwGetWindowSize(window, &width_, &height_);
        }
        GLFWmonitor* monitor = monitor_of(window);
        const GLFWvidmode* video = monitor ? glfwGetVideoMode(monitor) : nullptr;
        if (mode != WindowMode::windowed && !video) return;
        int mx = 0, my = 0;
        if (monitor) glfwGetMonitorPos(monitor, &mx, &my);
        switch (mode) {
        case WindowMode::fullscreen:
            glfwSetWindowMonitor(window, monitor, 0, 0, video->width, video->height, video->refreshRate);
            break;
        case WindowMode::borderless:
            // Out of full screen first (if it was), then without its frame
            // over the whole monitor.
            glfwSetWindowMonitor(window, nullptr, mx, my, video->width, video->height, GLFW_DONT_CARE);
            glfwSetWindowAttrib(window, GLFW_DECORATED, GLFW_FALSE);
            glfwSetWindowPos(window, mx, my);
            glfwSetWindowSize(window, video->width, video->height);
            break;
        case WindowMode::windowed:
            glfwSetWindowAttrib(window, GLFW_DECORATED, GLFW_TRUE);
            glfwSetWindowMonitor(window, nullptr, x_, y_, width_, height_, GLFW_DONT_CARE);
            if (maximized_) glfwMaximizeWindow(window);
            break;
        }
        applied_ = mode;
    }

private:
    WindowMode applied_ = WindowMode::windowed;
    int x_ = 100, y_ = 100, width_ = 1280, height_ = 720;
    bool maximized_ = false;
};

// Follows the window's place and size and writes them a second after they
// settle, and when the window goes (a crash later keeps them too).
class PlacementKeeper {
public:
    PlacementKeeper(std::string key, const WindowPlacement& start) : key_(std::move(key)), last_(start) {}
    ~PlacementKeeper() {
        if (dirty_) save();
    }
    PlacementKeeper(const PlacementKeeper&) = delete;
    PlacementKeeper& operator=(const PlacementKeeper&) = delete;

    void update(GLFWwindow* window, const double now) {
        if (glfwGetWindowAttrib(window, GLFW_ICONIFIED)) return;
        auto placement = last_;
        placement.maximized = glfwGetWindowAttrib(window, GLFW_MAXIMIZED) != 0;
        // Maximized, the restored rectangle stays the one seen last.
        if (!placement.maximized) {
            glfwGetWindowPos(window, &placement.x, &placement.y);
            glfwGetWindowSize(window, &placement.width, &placement.height);
            placement.positioned = true;
        }
        if (placement.width <= 0 || placement.height <= 0) return;
        if (placement != last_) {
            last_ = placement;
            changed_at_ = now;
            dirty_ = true;
        }
        if (dirty_ && now - changed_at_ > 1.0) save();
    }

private:
    void save() {
        dirty_ = false;
        if (!last_.positioned) return;
        remember(key_, std::to_string(last_.x) + ' ' + std::to_string(last_.y) + ' ' + std::to_string(last_.width) + ' '
                           + std::to_string(last_.height) + ' ' + (last_.maximized ? '1' : '0'));
    }

    std::string key_;
    WindowPlacement last_;
    double changed_at_ = 0.0;
    bool dirty_ = false;
};

class Window {
public:
    // Hidden until shown (glfwShowWindow): the viewer shows it once its
    // first frame is drawn, never Windows's white of a window not yet drawn.
    Window(const int width, const int height, const char* title) {
        glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
        glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
        handle_ = glfwCreateWindow(width, height, title, nullptr, nullptr);
        glfwWindowHint(GLFW_VISIBLE, GLFW_TRUE);
    }
    ~Window() {
        if (handle_) glfwDestroyWindow(handle_);
    }
    Window(const Window&) = delete;
    Window& operator=(const Window&) = delete;

    [[nodiscard]] GLFWwindow* get() const noexcept { return handle_; }

private:
    GLFWwindow* handle_ = nullptr;
};

// Swap chain surface plus the matching depth buffer; both follow window size.
class PresentationSurface {
public:
    // copy_source: the frame copied out (a capture; drawn into a texture of
    // its own where the surface cannot be copied). window_copy: copied out
    // where it can be (the map editor's snapshot of the whole window).
    PresentationSurface(const renderer::WgpuDeviceContext& context, GLFWwindow* window, const bool copy_source = false, const bool window_copy = false)
        : device_(context.device()), instance_(context.instance()) {
        const WGPUSurfaceSourceWindowsHWND source{
            .chain = {.sType = WGPUSType_SurfaceSourceWindowsHWND},
            .hinstance = GetModuleHandle(nullptr),
            .hwnd = glfwGetWin32Window(window),
        };
        const WGPUSurfaceDescriptor descriptor{.nextInChain = &source.chain};
        surface_ = wgpuInstanceCreateSurface(context.instance(), &descriptor);
        if (!surface_) return;

        WGPUSurfaceCapabilities capabilities{};
        wgpuSurfaceGetCapabilities(surface_, context.adapter(), &capabilities);
        // A capture copies the frame out; where the surface cannot be a copy
        // source (OpenGL), the frame is drawn into a texture of its own.
        const bool copy_supported = (capabilities.usages & WGPUTextureUsage_CopySrc) != 0;
        offscreen_capture_ = copy_source && !copy_supported;
        // Fifo (vsync) is always available; without vsync prefer Immediate,
        // then Mailbox (no tearing, still uncapped).
        for (std::size_t i = 0; i < capabilities.presentModeCount; ++i) {
            const auto mode = capabilities.presentModes[i];
            if (mode == WGPUPresentMode_Immediate) uncapped_mode_ = mode;
            if (mode == WGPUPresentMode_Mailbox && uncapped_mode_ != WGPUPresentMode_Immediate) uncapped_mode_ = mode;
        }
        if (capabilities.formatCount > 0 && capabilities.alphaModeCount > 0) {
            // A plain (non-sRGB) target: the shaders write display values
            // as RTS's GL framebuffer took them; an sRGB surface (often the
            // first offered, e.g. Vulkan on NVIDIA) would encode them again
            // and brighten everything.
            WGPUTextureFormat format = capabilities.formats[0];
            // HDR output: the float swap chain (scRGB on DirectX 12 and Vulkan).
            if (renderer::hdr_output()) {
                bool offered = false;
                for (std::size_t i = 0; i < capabilities.formatCount; ++i) offered = offered || capabilities.formats[i] == WGPUTextureFormat_RGBA16Float;
                if (!offered) {
                    std::cout << tr("HDR output: the surface offers no RGBA16Float, SDR output") << std::endl;
                    renderer::hdr_output() = false;
                }
            }
            if (renderer::hdr_output()) format = WGPUTextureFormat_RGBA16Float;
            for (const auto wanted : {WGPUTextureFormat_BGRA8Unorm, WGPUTextureFormat_RGBA8Unorm}) {
                if (renderer::hdr_output()) break;
                bool offered = false;
                for (std::size_t i = 0; i < capabilities.formatCount; ++i) offered = offered || capabilities.formats[i] == wanted;
                if (offered) {
                    format = wanted;
                    break;
                }
            }
            std::cout << "surface format: " << static_cast<int>(format) << " (first offered "
                      << static_cast<int>(capabilities.formats[0]) << ")" << std::endl;
            config_ = {
                .device = device_,
                .format = format,
                .usage = WGPUTextureUsage_RenderAttachment
                    | ((copy_source || window_copy) && copy_supported ? WGPUTextureUsage_CopySrc : WGPUTextureUsage_None),
                .width = initial_width,
                .height = initial_height,
                .alphaMode = capabilities.alphaModes[0],
                .presentMode = WGPUPresentMode_Fifo,
            };
            configured_ = true;
        }
        wgpuSurfaceCapabilitiesFreeMembers(capabilities);

        if (configured_) {
            wgpuSurfaceConfigure(surface_, &config_);
            recreate_depth();
        }
    }

    ~PresentationSurface() {
        release_depth();
        if (configured_ && !renderer::device_lost()) wgpuSurfaceUnconfigure(surface_);
        if (surface_) wgpuSurfaceRelease(surface_);
    }

    PresentationSurface(const PresentationSurface&) = delete;
    PresentationSurface& operator=(const PresentationSurface&) = delete;

    [[nodiscard]] bool ok() const noexcept { return surface_ && configured_; }
    [[nodiscard]] WGPUTextureFormat format() const noexcept { return config_.format; }
    // The frame can be copied out (its texture a copy source).
    [[nodiscard]] bool copyable() const noexcept { return offscreen_capture_ || (config_.usage & WGPUTextureUsage_CopySrc) != 0; }
    [[nodiscard]] WGPUTextureView depth_view() const noexcept { return depth_view_; }
    // The multisampled colour target (resolved into the frame), or nullptr
    // without multisampling.
    [[nodiscard]] WGPUTextureView msaa_view() const noexcept { return msaa_view_; }

    // False when the surface only offers Fifo, so vsync cannot be turned off.
    [[nodiscard]] bool vsync_optional() const noexcept { return uncapped_mode_ != WGPUPresentMode_Fifo; }
    [[nodiscard]] bool vsync() const noexcept { return config_.presentMode == WGPUPresentMode_Fifo; }
    [[nodiscard]] const char* present_mode_name() const noexcept {
        switch (config_.presentMode) {
        case WGPUPresentMode_Immediate:
            return "Immediate";
        case WGPUPresentMode_Mailbox:
            return "Mailbox";
        default:
            return "Fifo";
        }
    }

    void set_vsync(const bool enabled) {
        const auto mode = enabled ? WGPUPresentMode_Fifo : uncapped_mode_;
        if (!configured_ || config_.presentMode == mode || renderer::device_lost()) return;
        config_.presentMode = mode;
        wgpuSurfaceConfigure(surface_, &config_);
    }

    void resize(const std::uint32_t width, const std::uint32_t height) {
        if (config_.width == width && config_.height == height) return;
        if (renderer::device_lost()) return;
        config_.width = width;
        config_.height = height;
        wgpuSurfaceConfigure(surface_, &config_);
        recreate_depth();
    }

    // The scene depth stays after the frame and can be sampled (the copy for
    // ReShade, renderer::DepthExport); remakes the depth buffer when it changes.
    void set_depth_export(const bool on) {
        if (depth_export_ == on) return;
        depth_export_ = on;
        recreate_depth();
    }
    [[nodiscard]] bool depth_export() const noexcept { return depth_export_; }

    // The images are to be made anew before the next frame: the window is back from being minimised (the full
    // screen's old images never became ready again on Vulkan) or has changed its mode. `settle`: a frame is
    // left out first, for the window to take its messages.
    void renew(const char* why, const bool settle = false) {
        if (offscreen_) return;
        renew_ = why;
        settle_ = settle;
    }
    [[nodiscard]] bool settling() noexcept { return std::exchange(settle_, false); }

    // Returns the frame texture, or nullptr when the surface has nothing to draw into.
    [[nodiscard]] WGPUTexture acquire() {
        if (offscreen_) {
            wgpuTextureAddRef(offscreen_);
            return offscreen_;
        }
        // The lost callback is delivered on process-events / poll: do it
        // before the next surface call, which itself aborts in wgpu-native
        // once the parent device is gone.
        wgpuDevicePoll(device_, false, nullptr);
        wgpuInstanceProcessEvents(instance_);
        // Lost, the surface's calls abort in wgpu-native: nothing drawn.
        if (renderer::device_lost()) return nullptr;
        if (const char* why = std::exchange(renew_, nullptr)) {
            std::cout << trf("the window: its images are made anew (%s)", why) << std::endl;
            wgpuSurfaceConfigure(surface_, &config_);
            renewed_ = glfwGetTime();
        }
        WGPUSurfaceTexture frame{};
        wgpuSurfaceGetCurrentTexture(surface_, &frame);
        const bool usable = frame.status == WGPUSurfaceGetCurrentTextureStatus_SuccessOptimal
            || frame.status == WGPUSurfaceGetCurrentTextureStatus_SuccessSuboptimal;
        if (usable) {
            late_ = 0;
            return frame.texture;
        }
        if (frame.texture) wgpuTextureRelease(frame.texture);
        // Not ready within a second, twice over: these images may never be. Once is enough just after they
        // were made: the window was still on its way to its new mode then.
        if (frame.status == WGPUSurfaceGetCurrentTextureStatus_Timeout && ++late_ >= (glfwGetTime() - renewed_ < 5.0 ? 1 : 2)) {
            late_ = 0;
            renew_ = tr("they were late");
        }
        if (frame.status == WGPUSurfaceGetCurrentTextureStatus_DeviceLost) renderer::note_device_lost("the window's frame was refused");
        // Outdated or lost: the window minimised and given back at the same size, which resize() does not
        // configure, or the full screen taken from it. An error: the last configure was refused. Configured
        // again, drawn the next frame; refused again and again, at most four times a second.
        const bool stale = frame.status == WGPUSurfaceGetCurrentTextureStatus_Outdated || frame.status == WGPUSurfaceGetCurrentTextureStatus_Lost
            || frame.status == WGPUSurfaceGetCurrentTextureStatus_Error;
        if (const double now = glfwGetTime(); stale && !renderer::device_lost() && now - configured_again_ >= 0.25) {
            configured_again_ = now;
            wgpuSurfaceConfigure(surface_, &config_);
        }
        return nullptr;
    }

    void present() const {
        if (!offscreen_ && !renderer::device_lost()) wgpuSurfacePresent(surface_);
    }

private:
    void recreate_depth() {
        release_depth();
        const auto samples = renderer::render_sample_count();
        const WGPUTextureDescriptor descriptor{
            .usage = WGPUTextureUsage_RenderAttachment | (depth_export_ ? WGPUTextureUsage_TextureBinding : WGPUTextureUsage_None),
            .dimension = WGPUTextureDimension_2D,
            .size = {.width = config_.width, .height = config_.height, .depthOrArrayLayers = 1},
            .format = renderer::depth_format,
            .mipLevelCount = 1,
            .sampleCount = samples,
        };
        depth_ = wgpuDeviceCreateTexture(device_, &descriptor);
        if (offscreen_capture_) {
            const WGPUTextureDescriptor frame{
                .usage = WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_CopySrc,
                .dimension = WGPUTextureDimension_2D,
                .size = {.width = config_.width, .height = config_.height, .depthOrArrayLayers = 1},
                .format = config_.format,
                .mipLevelCount = 1,
                .sampleCount = 1,
            };
            offscreen_ = wgpuDeviceCreateTexture(device_, &frame);
        }
        if (depth_) depth_view_ = wgpuTextureCreateView(depth_, nullptr);
        if (samples > 1) {
            const WGPUTextureDescriptor colour{
                .usage = WGPUTextureUsage_RenderAttachment,
                .dimension = WGPUTextureDimension_2D,
                .size = {.width = config_.width, .height = config_.height, .depthOrArrayLayers = 1},
                .format = scene_format(),
                .mipLevelCount = 1,
                .sampleCount = samples,
            };
            msaa_ = wgpuDeviceCreateTexture(device_, &colour);
            if (msaa_) msaa_view_ = wgpuTextureCreateView(msaa_, nullptr);
        }
        if (renderer::scene_hdr()) {
            const WGPUTextureDescriptor hdr{
                .usage = WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopySrc,
                .dimension = WGPUTextureDimension_2D,
                .size = {.width = config_.width, .height = config_.height, .depthOrArrayLayers = 1},
                .format = renderer::hdr_format,
                .mipLevelCount = 1,
                .sampleCount = 1,
            };
            hdr_ = wgpuDeviceCreateTexture(device_, &hdr);
            if (hdr_) hdr_view_ = wgpuTextureCreateView(hdr_, nullptr);
            renderer::clear_new_targets(device_, {hdr_view_});
        }
    }

public:
    // The format the scene is drawn in: the screen's, or HDR.
    [[nodiscard]] WGPUTextureFormat scene_format() const noexcept {
        return renderer::scene_hdr() ? renderer::hdr_format : config_.format;
    }
    // The HDR frame the scene resolves into (null without HDR).
    [[nodiscard]] std::uint32_t width() const noexcept { return config_.width; }
    [[nodiscard]] std::uint32_t height() const noexcept { return config_.height; }
    [[nodiscard]] WGPUTextureView hdr_view() const noexcept { return hdr_view_; }
    [[nodiscard]] WGPUTexture hdr_texture() const noexcept { return hdr_; }

private:

    void release_depth() {
        if (depth_view_) wgpuTextureViewRelease(depth_view_);
        if (depth_) wgpuTextureRelease(depth_);
        if (msaa_view_) wgpuTextureViewRelease(msaa_view_);
        if (msaa_) wgpuTextureRelease(msaa_);
        if (hdr_view_) wgpuTextureViewRelease(hdr_view_);
        if (hdr_) wgpuTextureRelease(hdr_);
        if (offscreen_) wgpuTextureRelease(offscreen_);
        offscreen_ = nullptr;
        depth_view_ = nullptr;
        depth_ = nullptr;
        msaa_view_ = nullptr;
        msaa_ = nullptr;
        hdr_view_ = nullptr;
        hdr_ = nullptr;
    }

    WGPUTexture hdr_ = nullptr;
    WGPUTextureView hdr_view_ = nullptr;
    WGPUTexture offscreen_ = nullptr; // the frame of a capture the surface cannot copy
    bool offscreen_capture_ = false;
    bool depth_export_ = false;
    WGPUDevice device_ = nullptr;
    WGPUInstance instance_ = nullptr;
    WGPUSurface surface_ = nullptr;
    WGPUSurfaceConfiguration config_{};
    bool configured_ = false;
    double configured_again_ = -1.0; // when acquire() last did it
    const char* renew_ = nullptr;    // renew()'s reason
    double renewed_ = -100.0;        // when it was done
    bool settle_ = false;
    int late_ = 0;                   // frames in a row whose image was not ready in time
    WGPUPresentMode uncapped_mode_ = WGPUPresentMode_Fifo;
    WGPUTexture depth_ = nullptr;
    WGPUTextureView depth_view_ = nullptr;
    WGPUTexture msaa_ = nullptr;
    WGPUTextureView msaa_view_ = nullptr;
};

// CPU stages of one frame, in loop order.
enum class FrameStage { update, panel, wait, mirrors, begin, background, cull, prepare, effects, models, foreground, end, post, encode, join, submit, count };
constexpr std::size_t frame_stage_count = static_cast<std::size_t>(FrameStage::count);
constexpr std::array<const char*, frame_stage_count> frame_stage_names{
    "update",  // input, camera, scene update (streaming, track, later simulation)
    "panel",   // ImGui panel
    "wait",    // waiting for the swap chain image (vsync and GPU back-pressure)
    "mirrors", // the scene in the trains' side mirrors: its models, its recording, its submit
    "begin",   // frame view, encoder and main pass
    "backgr",  // sky and terrain
    "cull",    // scene culling and model submission
    "prepare", // model batching and the frame's uploads
    "effects", // recording the shadow cascades, the depth pre-pass, GTAO and the clusters
    "models",  // model batching and draw recording
    "foregr",  // scene overlays (track lines) and the panel
    "end",     // the main pass ended (wgpu takes its commands)
    "post",    // after it: the depth copy for ReShade, the HDR tone pass and the panel, the GPU timer
    "encode",  // the command buffer finished
    "join",    // waiting for the workers' passes (the shadows, the depth pre-pass)
    "submit",  // queue submit, present, retired resource collection
};
using StageTimes = std::array<double, frame_stage_count>;

// Splits the frame into stages on the CPU clock.
// Each stage is a Tracy zone too (core/profile.hpp), opened under the
// stage that came next the frame before; between frames: the FPS limit's
// wait (and the perf line).
class StageClock {
public:
    StageClock() { next_.fill(between); }
    void start() {
        zone(between);
        last_ = std::chrono::steady_clock::now();
    }
    void mark(const FrameStage stage, StageTimes& times) {
        const auto now = std::chrono::steady_clock::now();
        times[static_cast<std::size_t>(stage)] += std::chrono::duration<double>(now - last_).count();
        last_ = now;
        zone(static_cast<std::size_t>(stage));
    }

private:
    static constexpr std::size_t between = frame_stage_count;
    static const char* name(const std::size_t stage) { return stage < frame_stage_count ? frame_stage_names[stage] : "FPS limit"; }
    // The open zone was `done`: closed under it, and the next is opened.
    void zone(const std::size_t done) {
        zone_.close(name(done));
        next_[previous_] = done;
        previous_ = done;
        zone_.open(name(next_[done]));
    }

    std::chrono::steady_clock::time_point last_;
    core::SequentialZone zone_;
    std::array<std::size_t, frame_stage_count + 1> next_{};
    std::size_t previous_ = between;
};

// Frame rate over the last half second: average FPS and frame time, the
// slowest frame (stutter shows there first), the average of each CPU stage
// and the GPU time of each pass (renderer::GpuPassTimer; a pass drawn every
// other frame or fourth counts at its share of a frame).
class FrameStats {
public:
    void add(const double seconds, const StageTimes& stages, const renderer::GpuPassTimes& gpu) {
        window_ += seconds;
        worst_ = (std::max)(worst_, seconds);
        for (std::size_t i = 0; i < frame_stage_count; ++i) stage_sum_[i] += stages[i];
        for (std::size_t i = 0; i < renderer::gpu_pass_count; ++i) {
            gpu_sum_.ms[i] += gpu.ms[i];
            gpu_sum_.seen[i] = gpu_sum_.seen[i] || gpu.seen[i];
        }
        gpu_sum_.frame_ms += gpu.frame_ms;
        gpu_sum_.frames += gpu.frames;
        ++frames_;
        if (window_ < 0.5) return;
        fps_ = frames_ / window_;
        average_ms_ = window_ * 1000.0 / frames_;
        worst_ms_ = worst_ * 1000.0;
        for (std::size_t i = 0; i < frame_stage_count; ++i) stage_ms_[i] = stage_sum_[i] * 1000.0 / frames_;
        if (gpu_sum_.frames > 0) {
            for (std::size_t i = 0; i < renderer::gpu_pass_count; ++i) gpu_pass_ms_[i] = gpu_sum_.ms[i] / gpu_sum_.frames;
            gpu_seen_ = gpu_sum_.seen;
            gpu_frame_ms_ = gpu_sum_.frame_ms / gpu_sum_.frames;
        }
        window_ = 0.0;
        worst_ = 0.0;
        stage_sum_ = {};
        gpu_sum_ = {};
        frames_ = 0;
    }

    [[nodiscard]] double fps() const noexcept { return fps_; }
    [[nodiscard]] double average_ms() const noexcept { return average_ms_; }
    [[nodiscard]] double worst_ms() const noexcept { return worst_ms_; }
    [[nodiscard]] const StageTimes& stage_ms() const noexcept { return stage_ms_; }
    // The main pass's GPU time (the log's "gpu main pass").
    [[nodiscard]] double gpu_ms() const noexcept { return gpu_pass_ms_[static_cast<std::size_t>(renderer::GpuPass::main)]; }
    [[nodiscard]] double gpu_frame_ms() const noexcept { return gpu_frame_ms_; }
    [[nodiscard]] const std::array<double, renderer::gpu_pass_count>& gpu_pass_ms() const noexcept { return gpu_pass_ms_; }
    [[nodiscard]] const std::array<bool, renderer::gpu_pass_count>& gpu_seen() const noexcept { return gpu_seen_; }
    // "name ms, name ms ..." of the passes seen (the log).
    [[nodiscard]] std::string gpu_report() const {
        std::string text;
        char number[32];
        for (std::size_t i = 0; i < renderer::gpu_pass_count; ++i) {
            if (!gpu_seen_[i]) continue;
            std::snprintf(number, sizeof number, " %.3f", gpu_pass_ms_[i]);
            text += (text.empty() ? "" : ", ") + std::string(renderer::gpu_pass_name(static_cast<renderer::GpuPass>(i))) + number;
        }
        return text;
    }

private:
    double window_{};
    double worst_{};
    int frames_{};
    StageTimes stage_sum_{};
    renderer::GpuPassTimes gpu_sum_{};
    double fps_{};
    double average_ms_{};
    double worst_ms_{};
    StageTimes stage_ms_{};
    std::array<double, renderer::gpu_pass_count> gpu_pass_ms_{};
    std::array<bool, renderer::gpu_pass_count> gpu_seen_{};
    double gpu_frame_ms_{};
};

// Panel controls that the main loop acts on after the panel is built.
struct PanelState {
    FrameStats stats;
    const char* present_mode = "Fifo";
    bool vsync = true;
    bool vsync_optional = false;
    int fps_limit = 0; // 0: none, else 30..500
    double game_fps = 0.0; // the map editor: its game picture's frames a second (0: the window's)
    // Another window in front or minimised: the frames held to 30 a second
    // (the counter and the perf lines say so: such a 30 read as a slowdown).
    bool background = false;
    bool gpu_timing = false;
    renderer::VideoMemory video_memory; // the card's memory, read twice a second
    audio::AudioEngine* sound = nullptr;
    bool save_view = false;
    std::string save_status;
    // RTS's Pause key (0x402FC3): the world stands still, the camera moves.
    bool paused = false;
    // Saved games (ViewerScene::save_game / load_game): the panel asks, the
    // frame loop does it (the scene is not changed while the panel is drawn).
    std::array<char, 96> save_name{};
    int save_choice = -1;
    std::string save_request;                 // a name to save as
    std::optional<std::filesystem::path> load_request;
    std::string game_status;                  // the last save's or load's outcome
    double game_status_until = 0.0;
    // The field of view's plate at the top while Num+ / Num- change it: the
    // last value shown and the seconds of the plate's fade left.
    float fov_shown = -1.0f;
    float fov_banner = 0.0f;    bool quick_save_key_down = false;         // F2
    // The panel's tab (testers, 2026-11-14: the sections one under another
    // lost what one looked for): general, graphics, train, world,
    // performance, the keys.
    enum class Tab : std::uint8_t { general, graphics, train, world, performance, controls };
    Tab tab = Tab::general;
    bool select_train_tab = false; // the Esc menu's Train: its tab once
    LogConsole console; // F2: the game's messages (log_console.hpp)
    // The player's script mods (game_mods.hpp) and their "Scripts" window.
    GameMods* mods = nullptr;
    bool scripts_open = false;
    // The frame rate in a corner of the screen, the panel shown or not
    // (remembered as fps_counter).
    bool fps_counter = false;
    // The benchmark's course at the screen's top (--benchmark), empty: none.
    std::string benchmark_note;
    bool benchmark_running = false; // a benchmark not done yet: the menu's exit stops it
    // RTS's clock (Num4 / Shift+-, 0x402C88 byte_61D55C): the world's time
    // in the top right corner; shown too while time runs faster (0x408574).
    bool show_clock = false;
    // Until when the hint "Esc: the panels" shows while they are hidden
    // (set when a scene has loaded and when Esc hides them; ImGui time).
    double panels_hint_until = -1.0;
    // The window (window_mode.hpp): the mode wanted, which the main loop
    // applies; the full screen kind Alt+Enter goes to; fixed: always a
    // window (a capture, the start menu).
    WindowMode window_mode = WindowMode::fullscreen;
    WindowMode full_mode = WindowMode::fullscreen;
    bool window_mode_fixed = false;
    bool menu = false; // the scene draws the whole interface
    // The mouse lock in force this frame: the dot in the middle, the
    // panels without the mouse; its switch's note until then (ImGui time).
    bool mouse_locked = false;
    double lock_note_until = -1.0;
    // The textures made smaller for want of video memory: the player told
    // on the screen until then (ImGui time; testers 2026-12-21).
    std::string memory_note;
    double memory_note_until = -1.0;
    bool hdr = false;  // the frame is HDR: the tone curve and exposure apply
    std::string_view backend_now = "-"; // the graphics API this run draws through
    bool reshade_depth = false;         // keep the depth and copy it single-sample (INSTALL.md, ReShade)
    // False on OpenGL: the experimental path's compute shaders read depth
    // textures with textureLoad, which wgpu's GLSL output does not support.
    bool experimental_supported = true;
    int backend_choice = 0;             // the remembered one: auto, vulkan, dx12, opengl
    // 0 none (RTS look), 1 Khronos PBR Neutral, 2 AgX, 3 ACES, 4 Khronos by
    // day and AgX by night: in the experimental path.
    int tone_curve = 4;
    float exposure = 1.0f;
    float night_exposure = 1.5f;
    renderer::AutoExposureSettings auto_exposure; // PBR stage 3
    float auto_exposure_factor = 1.0f;            // its factor now, for the panel
    float night = 0.0f; // 0 day .. 1 night, from the sun (shown)
    float saturation = 1.0f;
    bool physical_light = false; // physical falloff of headlights and lamps (experimental renderer)
    bool pbr = true;             // physically based light (experimental renderer, HDR; renderer::pbr_shading)
    float night_ambient = 1.0f;  // sky light at night, a factor (experimental renderer)
    float light_range = 0.0f;    // lamps lit within this distance, m; 0: RTS's MaxLightDistance (experimental renderer)
    float headlight_reach = 1.0f; // the trains' headlights reach this many times the .eng's (experimental renderer)
    bool lamp_own_model = true;    // a scenery lamp throws no shadow of its own model (experimental)
    double loaded_at = -1.0;       // ImGui time the loading screen went (its fade); -1 while it shows
    // Forests keep their trees off tracks and roads (openRTS; RTS plants them
    // over the whole area): the crown this far from the way's edge, m.
    bool forest_clearance = true;
    float forest_clearance_distance = 3.0f;
    bool grass = true;
    float grass_density = 0.25f;
    float grass_reach = 120.0f;
    float world_draw_distance = 1800.0f;
    int platform_people = -1;
    int side_mirrors = -1; // the trains' side mirrors (GraphicsSettings::side_mirrors)
    int hdr_calibration = 0; // the HDR calibration's step shown (0: closed)
    bool native_water = true; // the openRTS water instead of the environment's layers
    bool native_sky = true;   // openRTS's own sky (atmosphere, volumetric clouds) instead of RTS's dome
    bool signal_lights_real_size = true; // signal lights at the lens's size however far (not RTS's far angle)
    bool night_textures = true;          // the models' NIGHT textures at night (as RTS)
    bool night_over_day = false;         // over the day's, their lights alone (the experimental path)
    // The trains' DXT1 textures without the blocks' squares, kept in BC7
    // (renderer/bc7.hpp; openRTS's own; remembered as smooth_train_textures).
    bool smooth_train_textures = false;
    int compress_textures = 2; // renderer/bc7.hpp: 0 not, 1 in memory, 2 kept on disk
    int texture_size = 0;      // renderer::texture_size_limit: 0 as the files, 1 1024, 2 512, 3 256
    bool texture_size_lowered = false; // by the video memory short in this run (not remembered)
    bool screen_supersampling = true;    // the cab screens supersampled (renderer::cab_screens_supersampled)
    int taa_view = 0;                    // the temporal AA's preview (TemporalAAFrame::view), not kept
    int taa_scale = 0;                   // TAAU: the scene drawn at taau_scales[] of the window's size, upscaled by the TAA
    int dlss_mode = 0;                   // DlssMode: NVIDIA DLSS (DLAA or upscaling) instead of the temporal AA (dlss_upscaler.hpp)
    std::string dlss_error;              // why DLSS is not available (empty: it is, or not tried)
    // 0 off; 1..4 FSR 1 (spatial); 5..8 FSR 2 (temporal);
    // 9..12 FSR 3 (temporal upscaling, its frame generation too).
    int fsr_mode = 0;
    bool fsr_frame_generation = false; // FSR 3: a generated frame between rendered ones
    int dlss_failures = 0;               // DLSS's evaluate failed this many frames in a row (dlss_give_up: off)
    float cab_near_plane = 0.0f;         // m, seated in a cab (experiment); 0: as anywhere else
    bool cloud_cover_weather = true; // its clouds' cover by the weather, else cloud_cover
    float cloud_cover = 42.0f;       // %
    bool cloud_shadows = true;       // its clouds' shadows on the ground (the experimental path)
    float cloud_shadow_darkness = 85.0f; // % of the sun a thick cloud's shadow takes
    float cloud_shadow_sharpness = 3.0f; // their edges: the clouds' density in them times this
    renderer::Atmosphere atmosphere;     // its air (atmosphere_ui.hpp): the colours of the sky and sunsets
    float fov = default_fov_degrees; // vertical field of view, degrees
    // The experimental path's effects (renderer::SceneEffects).
    renderer::SceneEffectSettings effects;
    // Shadow cascades and the depth pre-pass recorded on worker threads.
    bool parallel_recording = true;
    bool multi_draw = true;
    // The graphics settings as kept when the game started (MSAA, the
    // renderer and HDR are the start's), for the presets.
    GraphicsSettings kept_graphics;
    OwnPresetsUi own_presets; // the presets of one's own (graphics_presets_ui.hpp)
    // The MSAA samples this start asked for (the device may draw with
    // fewer: renderer::render_sample_count()).
    std::uint32_t msaa_asked = 4;
    // The menu on Esc (game_menu.hpp) and what it asked the frame loop for.
    GameMenuState game_menu;
    bool track_control_request = false;
    bool desks_request = false;
    bool tape_request = false;
    std::optional<BrakeSettings> brake_request;
    GameMenuResult::Exit exit_request = GameMenuResult::Exit::none;
    std::optional<int> exit_code; // the window closed by the menu: the run's code
};

// The local time, "14:02" (the menu's last save).
std::string local_clock_text() {
    const std::time_t now = std::time(nullptr);
    std::tm at{};
#ifdef _WIN32
    localtime_s(&at, &now);
#else
    localtime_r(&now, &at);
#endif
    char text[8];
    std::snprintf(text, sizeof text, "%02d:%02d", at.tm_hour, at.tm_min);
    return text;
}

// The panel's graphics settings from and to the start menu's
// (graphics_settings.hpp): at the start, and for a preset.
void set_panel_graphics(PanelState& panel, const GraphicsSettings& g) {
    panel.tone_curve = g.tone_curve;
    panel.exposure = g.exposure;
    panel.night_exposure = g.night_exposure;
    panel.auto_exposure = g.auto_exposure;
    panel.saturation = g.saturation;
    const bool show_occlusion = panel.effects.show_occlusion;
    const int material_view = panel.effects.material_view;
    panel.effects = g.effects;
    panel.effects.show_occlusion = show_occlusion;
    panel.effects.material_view = material_view;
    panel.physical_light = g.physical_light;
    panel.pbr = g.pbr;
    panel.light_range = g.light_range;
    panel.headlight_reach = g.headlight_reach;
    panel.night_ambient = g.night_ambient;
    panel.lamp_own_model = g.lamp_own_model;
    panel.native_sky = g.native_sky;
    panel.cloud_cover_weather = g.cloud_cover_weather;
    panel.cloud_cover = g.cloud_cover;
    panel.cloud_shadows = g.cloud_shadows;
    panel.cloud_shadow_darkness = g.cloud_shadow_darkness;
    panel.cloud_shadow_sharpness = g.cloud_shadow_sharpness;
    panel.atmosphere = g.atmosphere;
    panel.native_water = g.native_water;
    panel.forest_clearance = g.forest_clearance;
    panel.forest_clearance_distance = g.forest_clearance_distance;
    panel.grass = g.grass;
    panel.grass_density = g.grass_density;
    panel.grass_reach = g.grass_reach;
    panel.world_draw_distance = g.world_draw_distance;
    panel.platform_people = g.platform_people;
    panel.side_mirrors = g.side_mirrors;
    panel.signal_lights_real_size = g.signal_lights_real_size;
    panel.night_textures = g.night_textures;
    panel.night_over_day = g.night_over_day;
    panel.screen_supersampling = g.screen_supersampling;
    panel.reshade_depth = g.reshade_depth;
    panel.smooth_train_textures = g.smooth_train_textures;
    panel.compress_textures = g.compress_textures;
    panel.texture_size = g.texture_size;
}

[[nodiscard]] GraphicsSettings panel_graphics(const PanelState& panel) {
    auto g = panel.kept_graphics;
    g.tone_curve = panel.tone_curve;
    g.exposure = panel.exposure;
    g.night_exposure = panel.night_exposure;
    g.auto_exposure = panel.auto_exposure;
    g.saturation = panel.saturation;
    g.effects = panel.effects;
    g.effects.show_occlusion = false;
    g.effects.material_view = 0;
    g.physical_light = panel.physical_light;
    g.pbr = panel.pbr;
    g.light_range = panel.light_range;
    g.headlight_reach = panel.headlight_reach;
    g.night_ambient = panel.night_ambient;
    g.lamp_own_model = panel.lamp_own_model;
    g.native_sky = panel.native_sky;
    g.cloud_cover_weather = panel.cloud_cover_weather;
    g.cloud_cover = panel.cloud_cover;
    g.cloud_shadows = panel.cloud_shadows;
    g.cloud_shadow_darkness = panel.cloud_shadow_darkness;
    g.cloud_shadow_sharpness = panel.cloud_shadow_sharpness;
    g.atmosphere = panel.atmosphere;
    g.native_water = panel.native_water;
    g.forest_clearance = panel.forest_clearance;
    g.forest_clearance_distance = panel.forest_clearance_distance;
    g.grass = panel.grass;
    g.grass_density = panel.grass_density;
    g.grass_reach = panel.grass_reach;
    g.world_draw_distance = panel.world_draw_distance;
    g.platform_people = panel.platform_people;
    g.side_mirrors = panel.side_mirrors;
    g.signal_lights_real_size = panel.signal_lights_real_size;
    g.night_textures = panel.night_textures;
    g.night_over_day = panel.night_over_day;
    g.screen_supersampling = panel.screen_supersampling;
    g.reshade_depth = panel.reshade_depth;
    g.smooth_train_textures = panel.smooth_train_textures;
    g.compress_textures = panel.compress_textures;
    g.texture_size = panel.texture_size;
    return g;
}

// World clock: time of day advanced by real frame time times `speed`.
struct ClockControls {
    double time_of_day = 12.0 * 3600.0;
    float speed = 1.0f;
    // The whole game so many times as fast, its trains too (`speed` is the
    // day's alone): RTS's Ctrl+= and Ctrl+-; and as fast as it has gone
    // lately, slower than asked where the PC has no time for the steps.
    int pace = 1;
    double reached = 1.0;
    int reached_for = 1; // the pace `reached` was counted at
    float shown_for = 0.0f; // s the clock stays on the screen after it was wound
    int season = static_cast<int>(renderer::rts::Season::summer);
    // The RTS weather's order, then 3: a thunderstorm (rain with lightning).
    int weather = static_cast<int>(renderer::rts::Weather::clear);

    [[nodiscard]] SceneClock advance(const float elapsed) {
        constexpr double day = renderer::rts::seconds_per_day;
        time_of_day = std::fmod(time_of_day + static_cast<double>(elapsed) * speed, day);
        if (time_of_day < 0.0) time_of_day += day;
        return {
            .time_of_day = static_cast<std::int32_t>(time_of_day),
            .time_of_day_exact = time_of_day,
            .elapsed = elapsed,
            .time_speed = speed * static_cast<float>(pace),
            .pace = pace,
            .season = static_cast<renderer::rts::Season>(season),
            .weather = weather == 3 ? renderer::rts::Weather::rain : static_cast<renderer::rts::Weather>(weather),
            .storm = weather == 3,
        };
    }

    // The clock alone wound on or back, `steps` of RTS's 150 s (its = and -
    // without a scenario, 0x44DCB6).
    void wind(const int steps) {
        constexpr double day = renderer::rts::seconds_per_day;
        time_of_day = std::fmod(time_of_day + 150.0 * steps, day);
        if (time_of_day < 0.0) time_of_day += day;
        shown_for = 2.0f;
    }

    // What the trains ran beyond a frame of `elapsed` s.
    void run_ahead(const double ahead, const float elapsed) {
        time_of_day = std::fmod(time_of_day + ahead * speed, static_cast<double>(renderer::rts::seconds_per_day));
        // Just asked for, or the game waits (a scenario's message): not slow.
        if (pace == 1 || elapsed <= 0.0f || std::exchange(reached_for, pace) != pace) reached = pace;
        else reached += (1.0 + ahead / elapsed - reached) * (1.0 - std::exp(-2.0 * elapsed));
    }
};

#ifdef OPENRTS_HAS_IMGUI
class DebugOverlay {
    // The route's picture (its load.ace) under the loading screen: made at
    // its first frame, let go when the screen's fade is over.
    struct LoadingPicture {
        std::string path; // its virtual path
        renderer::WgpuTexture texture;
        WGPUTextureView view = nullptr;
        ImVec2 size{};
        bool tried = false; // made, or failed, for `path`
    };

public:
    // own_pass: drawn in a pass of its own, without the scene's depth and
    // multisampling (the HDR frame; VR, where it goes over the window's
    // mirror of the headset).
    DebugOverlay(GLFWwindow* window, const WGPUDevice device, const WGPUTextureFormat target_format, const bool menu, const bool own_pass,
                 const bool editor = false)
        : device_(device) {
        IMGUI_CHECKVERSION();
        ImGui::CreateContext();
        // The map editor's windows dock (docs/editor.md); its layout is a
        // file of its own (the game's windows stay as they were).
        if (editor) ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_DockingEnable;
        // A dispatcher's console: the АРМ's windows dock inside its own window
        // (arm_console.hpp). The game's windows dock only with Shift held, so
        // none of them is docked by a careless drag.
        if (ArmConsole::mode()) {
            ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_DockingEnable;
            ImGui::GetIO().ConfigDockingWithShift = true;
        }
        // Where the windows were left: imgui.ini beside the settings (UTF-8,
        // as ImGui opens files). The start menu keeps a file of its own:
        // it stays open while the game runs, and ImGui writes its whole
        // layout when it closes, which would put back the game's windows
        // as they were before the game moved them.
        layout_file_ = [menu, editor] {
            const auto text = (user_data_directory() / (editor ? "editor_layout.ini" : menu ? "imgui_menu.ini" : "imgui.ini")).u8string();
            return std::string(text.begin(), text.end());
        }();
        ImGui::GetIO().IniFilename = layout_file_.c_str();
        ImGui::StyleColorsDark();
        ImGui::GetStyle().Colors[ImGuiCol_ModalWindowDimBg] = {0.0f, 0.0f, 0.0f, 0.55f};
        load_font();
        // The map editor's own look (ui/look.hpp): its fonts and icons beside
        // the game's, put on round the editor's windows only.
        if (editor) ui::look::install(1.0f);
        // Callbacks are forwarded by the viewer's own GLFW handlers.
        ImGui_ImplGlfw_InitForOther(window, false);

        ImGui_ImplWGPU_InitInfo info{};
        info.Device = device;
        info.NumFramesInFlight = 3;
        info.RenderTargetFormat = target_format;
        // In the main pass it shares the scene's depth; with HDR or in VR it
        // draws in a pass of its own (testers 2026-12-01: VR without the HDR
        // frame failed on its first frame, the panels' pipeline with the
        // scene's depth in the mirror's pass without one).
        info.DepthStencilFormat = own_pass ? WGPUTextureFormat_Undefined : renderer::depth_format;
        info.PipelineMultisampleState.count = own_pass ? 1u : renderer::render_sample_count();
        initialized_ = ImGui_ImplWGPU_Init(&info);
    }

    ~DebugOverlay() {
        if (picture_.view) wgpuTextureViewRelease(picture_.view);
        if (initialized_) ImGui_ImplWGPU_Shutdown();
        ImGui_ImplGlfw_Shutdown();
        ImGui::DestroyContext();
    }

    // The map editor's interface at this scale (1 .. 2) from the next frame.
    void set_look_scale(const float scale) const { look_scale_wanted_ = scale; }

    DebugOverlay(const DebugOverlay&) = delete;
    DebugOverlay& operator=(const DebugOverlay&) = delete;
    DebugOverlay(DebugOverlay&&) = delete;
    DebugOverlay& operator=(DebugOverlay&&) = delete;

    [[nodiscard]] bool ok() const noexcept { return initialized_; }

    // A frame of the loading screen while the viewer starts, before the
    // scene's own: `title` (the route and the train, may be empty) and
    // `stage` (English, for tr()) under an empty bar, over the route's
    // `picture` (SceneLoading::picture).
    void build_startup(const std::string& title, const std::string& picture, const core::Vfs* vfs, const char* stage) const {
        new_frame();
        ImGui_ImplGlfw_NewFrame();
        ui::narrow_collapsed_windows();
        ImGui::NewFrame();
        ImGuizmo::BeginFrame();
        draw_loading_screen({.done = false, .progress = 0.0f, .stage = stage, .title = title}, loading_picture(vfs, picture));
        ImGui::Render();
    }

    // A frame of the interface; in the map editor (`host`) its shell round
    // it: the menu, the dock space, the Edit and Play panels with the game's
    // picture (`game`), its own windows.
    void build(const ViewerScene& scene,
               const ViewerCamera& camera,
               renderer::ModelRenderer& renderer,
               ClockControls& clock,
               const bool time_of_day_applies,
               PanelState& panel,
               editor::Host* host = nullptr,
               const editor::FrameState* game = nullptr) const {
        new_frame();
        ImGui_ImplGlfw_NewFrame();
        // In the mouse lock the panels get no mouse: the hidden cursor is
        // nowhere for them (on_cursor_moved does not pass its moves on).
        if (panel.mouse_locked) ImGui::GetIO().AddMousePosEvent(-FLT_MAX, -FLT_MAX);
        ui::narrow_collapsed_windows();
        ImGui::NewFrame();
        ImGuizmo::BeginFrame();
        if (host && game) {
            host->begin_frame(*game);
            // The mouse is the game's over its picture (no window of the
            // game's over it), the keys while its panel has them in Play.
            auto& io = ImGui::GetIO();
            if (host->game_hovered() && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId)) {
                io.WantCaptureMouse = false;
                io.WantCaptureMouseUnlessPopupClose = false;
            }
            io.WantCaptureKeyboard = !(host->tab() == editor::Tab::play && host->game_focused() && !io.WantTextInput);
        } else {
            ui::clear_game_view();
        }
        panel.console.editor = host != nullptr;
        const int game_windows = ui::game_windows_start();
        if (panel.game_menu.open) ui::set_game_covered();
        build_panels(scene, camera, renderer, clock, time_of_day_applies, panel, host != nullptr);
        if (!host) build_game_menu(scene, renderer, panel, clock, time_of_day_applies);
        // The editor's Map tab in front: the game's windows not over it.
        ui::game_windows_end(game_windows);
        if (host) host->end_frame(scene.vfs());
        ImGui::Render();
    }

private:
    // The backend's frame. Its bind groups of images are kept by the view's
    // address until it drops them all: a picture let go, they go (they hold
    // its memory, and a new view at the same address would show the old
    // picture); remade at the next draw.
    void new_frame() const {
        // The editor's interface at another scale: the fonts made again at
        // it (the game's with them: the atlas is one), then the backend's
        // texture of them.
        if (const float scale = std::exchange(look_scale_wanted_, 0.0f); scale > 0.0f && scale != ui::look::scale()) {
            ImGui::GetIO().Fonts->Clear();
            load_font();
            ui::look::install(scale);
            drop_image_bind_groups_ = true;
        }
        if (std::exchange(drop_image_bind_groups_, false)) ImGui_ImplWGPU_InvalidateDeviceObjects();
        ImGui_ImplWGPU_NewFrame();
    }

    // The picture of `path` for the loading screen, made at its first ask;
    // nullptr when there is none or it could not be read.
    const LoadingPicture* loading_picture(const core::Vfs* vfs, const std::string& path) const {
        if (path.empty() || !vfs) return nullptr;
        if (picture_.path != path) {
            drop_picture();
            picture_.path = path;
        }
        if (!picture_.tried) {
            picture_.tried = true;
            make_picture(*vfs);
        }
        return picture_.view ? &picture_ : nullptr;
    }

    void make_picture(const core::Vfs& vfs) const {
        const auto path = core::VirtualPath::parse(picture_.path);
        if (!path) return;
        const auto image = assets::load_texture_image(vfs, *path);
        if (!image.ok() || image.image->width == 0 || image.image->height == 0) {
            std::cerr << trf("loading screen: %s not read: %s", picture_.path.c_str(), image.error.c_str()) << '\n';
            return;
        }
        // Level 0 as RGBA8 (decoded from its blocks when it kept none).
        const auto& ace = *image.image;
        std::vector<std::uint8_t> decoded;
        const std::vector<std::uint8_t>* pixels = &ace.pixels;
        if (ace.pixels.empty()) {
            if (!ace.blocks.empty())
                decoded = formats::decode_blocks(ace.block_format, ace.width, ace.height, ace.blocks[0].data(), ace.blocks[0].size());
            else if (!ace.bc1.empty())
                decoded = formats::decode_blocks(formats::BlockFormat::bc1, ace.width, ace.height, ace.bc1[0].data(), ace.bc1[0].size());
            pixels = &decoded;
        }
        if (pixels->size() != std::size_t{ace.width} * ace.height * 4) return;
        auto uploaded = renderer::upload_rgba8_texture(device_, {.width = ace.width, .height = ace.height, .pixels = pixels}, "loading-picture");
        if (!uploaded.ok()) {
            std::cerr << trf("loading screen: %s not read: %s", picture_.path.c_str(), uploaded.error.c_str()) << '\n';
            return;
        }
        picture_.texture = std::move(uploaded.texture);
        picture_.view = wgpuTextureCreateView(picture_.texture.get(), nullptr);
        picture_.size = {static_cast<float>(ace.width), static_cast<float>(ace.height)};
    }

    void drop_picture() const {
        if (picture_.view) {
            wgpuTextureViewRelease(picture_.view);
            drop_image_bind_groups_ = true;
        }
        picture_.view = nullptr;
        picture_.texture = {};
        picture_.path.clear();
        picture_.size = {};
        picture_.tried = false;
    }

    // The picture over the whole game view, its middle kept (another
    // shape's edges cut), `alpha` of it over what is there.
    static void draw_picture(const LoadingPicture& picture, const float alpha) {
        const auto view = ui::game_view();
        if (view.size.x <= 0.0f || view.size.y <= 0.0f || picture.size.x <= 0.0f || picture.size.y <= 0.0f) return;
        const float view_aspect = view.size.x / view.size.y;
        const float picture_aspect = picture.size.x / picture.size.y;
        ImVec2 uv0{0.0f, 0.0f}, uv1{1.0f, 1.0f};
        if (picture_aspect > view_aspect) {
            uv0.x = 0.5f * (1.0f - view_aspect / picture_aspect);
            uv1.x = 1.0f - uv0.x;
        } else {
            uv0.y = 0.5f * (1.0f - picture_aspect / view_aspect);
            uv1.y = 1.0f - uv0.y;
        }
        ui::game_foreground()->AddImage(static_cast<ImTextureID>(reinterpret_cast<std::uintptr_t>(picture.view)), view.pos, view.bottom_right(), uv0,
                                        uv1, IM_COL32(255, 255, 255, static_cast<int>(std::clamp(alpha, 0.0f, 1.0f) * 255.0f)));
    }

    // The menu on Esc (game_menu.hpp) over the game, and what it changed:
    // the graphics and the screen as the panel's controls change them, the
    // rest asked of the frame loop (the scene is not changed here).
    void build_game_menu(const ViewerScene& scene, renderer::ModelRenderer& renderer, PanelState& panel, ClockControls& clock,
                         const bool time_of_day_applies) const {
        if (panel.menu || !scene.loading().done) return;
        if (const auto page = capture_game_menu()) {
            panel.game_menu.open = true;
            panel.game_menu.page = *page;
        }
        const bool experimental_now = renderer.shading_path() == renderer::ShadingPath::experimental;
        GameMenuFrame frame;
        frame.pauses = menu_pauses() && !scene.networked();
        frame.benchmark = panel.benchmark_running;
        if (ImGui::GetTime() < panel.game_status_until) frame.status = panel.game_status;
        auto graphics = panel_graphics(panel);
        graphics.experimental = experimental_now;
        frame.graphics = graphics;
        frame.renderer_choice = panel.experimental_supported;
        auto& screen = frame.screen;
        screen.window_mode = panel.window_mode;
        screen.window_mode_fixed = panel.window_mode_fixed;
        screen.vsync = panel.vsync;
        screen.vsync_optional = panel.vsync_optional;
        screen.fps_limit = panel.fps_limit;
        screen.msaa = panel.kept_graphics.msaa;
        screen.msaa_now = panel.msaa_asked;
        screen.temporal_possible = panel.hdr && experimental_now;
        screen.taa = panel.effects.temporal_aa;
        screen.taa_scale = panel.taa_scale;
        screen.dlss = panel.dlss_mode;
        screen.dlss_error = panel.dlss_error;
        screen.fov = panel.fov;
        screen.backend = panel.backend_choice;
        screen.backend_now = std::string(panel.backend_now);
        const MenuScreen before = screen;
        frame.sound = panel.sound;
        frame.environment = {.time_of_day = clock.time_of_day,
                             .speed = clock.speed,
                             .season = clock.season,
                             .weather = clock.weather,
                             .networked = scene.networked(),
                             .fixed_light = !time_of_day_applies};
        const auto result = draw_game_menu(panel.game_menu, scene, frame);
        if (result.environment && !scene.networked()) {
            clock.time_of_day = frame.environment.time_of_day;
            clock.speed = frame.environment.speed;
            clock.season = frame.environment.season;
            clock.weather = frame.environment.weather;
        }
        if (result.graphics) {
            // As a preset of the panel's: kept for the next start too.
            save_graphics_settings(frame.graphics, graphics);
            set_panel_graphics(panel, frame.graphics);
            panel.kept_graphics = frame.graphics;
            panel.kept_graphics.msaa = before.msaa;
            if (panel.experimental_supported && frame.graphics.experimental != experimental_now)
                renderer.set_shading_path(frame.graphics.experimental ? renderer::ShadingPath::experimental : renderer::ShadingPath::rts_compatible);
        }
        if (result.screen) {
            if (screen.window_mode != before.window_mode) {
                panel.window_mode = screen.window_mode;
                if (panel.window_mode != WindowMode::windowed) panel.full_mode = panel.window_mode;
                remember("window_mode", window_mode_key(panel.window_mode));
            }
            if (screen.vsync != before.vsync) {
                panel.vsync = screen.vsync;
                remember("launcher_vsync", screen.vsync ? "1" : "0"); // the start menu passes it on
            }
            if (screen.fps_limit != before.fps_limit) {
                panel.fps_limit = screen.fps_limit;
                remember("fps_limit", std::to_string(panel.fps_limit));
            }
            if (screen.msaa != before.msaa) {
                auto now = panel_graphics(panel);
                now.msaa = screen.msaa;
                save_graphics_settings(now, panel_graphics(panel));
                panel.kept_graphics.msaa = screen.msaa;
            }
            if (screen.taa != before.taa) {
                panel.effects.temporal_aa = screen.taa;
                remember("effect_taa", screen.taa ? "1" : "0");
            }
            if (screen.taa_scale != before.taa_scale) {
                panel.taa_scale = screen.taa_scale;
                remember("effect_taa_scale", std::to_string(panel.taa_scale));
            }
            if (screen.dlss != before.dlss) {
                panel.dlss_mode = screen.dlss;
                panel.dlss_failures = 0; // another try
                remember("effect_dlss", std::to_string(panel.dlss_mode));
            }
            if (screen.fov != before.fov) {
                panel.fov = screen.fov;
                remember("fov", std::to_string(panel.fov));
            }
            if (screen.backend != before.backend) {
                panel.backend_choice = screen.backend;
                remember("backend", renderer::graphics_backend_key(static_cast<renderer::GraphicsBackend>(panel.backend_choice)));
            }
        }
        if (result.brakes) panel.brake_request = *result.brakes;
        if (result.track_control) panel.track_control_request = true;
        if (result.tape) panel.tape_request = true;
        if (result.desks) panel.desks_request = true;
        if (result.panel) set_panels_shown(true);
        if (result.train_panel) {
            set_panels_shown(true);
            panel.select_train_tab = true;
        }
        if (result.load) panel.load_request = *result.load;
        if (!result.save.empty()) panel.save_request = result.save;
        if (result.exit != GameMenuResult::Exit::none) {
            panel.exit_request = result.exit;
            // Saved first: one name, kept over (a network game keeps its own train).
            if (result.exit == GameMenuResult::Exit::save_and_menu) panel.save_request = tr("saved on exit");
        }
    }

    void build_panels(const ViewerScene& scene,
                      const ViewerCamera& camera,
                      renderer::ModelRenderer& renderer,
                      ClockControls& clock,
                      const bool time_of_day_applies,
                      PanelState& panel,
                      const bool editor) const {
        // The console (F2): the game's messages, on every screen (the
        // loading's too).
        draw_log_console(panel.console);
        if (panel.mods && panel.scripts_open) panel.mods->draw(panel.scripts_open);

        if (panel.menu) {
            scene.draw_overlay(camera);
            return;
        }
        if (const auto loading = scene.loading(); !loading.done) {
            draw_loading_screen(loading, loading_picture(scene.vfs(), loading.picture));
            panel.loaded_at = -1.0;
            panel.panels_hint_until = -1.0;
            return;
        }
        if (scene.photo_mode()) {
            // The picture alone; the game shell has already stopped the
            // world and hidden its HUD. A small reminder is all that stays.
            auto* list = ImGui::GetForegroundDrawList();
            const auto view = ui::game_view();
            const char* text = tr("PHOTO MODE   F1 / Esc: leave");
            const auto size = ImGui::CalcTextSize(text);
            const ImVec2 at = view.offset((view.size.x - size.x) * 0.5f, view.size.y * 0.045f);
            list->AddRectFilled({at.x - 12.0f, at.y - 6.0f}, {at.x + size.x + 12.0f, at.y + size.y + 6.0f},
                                IM_COL32(10, 12, 16, 150), 5.0f);
            list->AddText(at, IM_COL32(235, 238, 242, 235), text);
            return;
        }
        {
            // After the loading screen its colour fades away (0.5 s,
            // smoothly) instead of the scene cutting in.
            constexpr double fade_time = 0.5;
            if (panel.loaded_at < 0.0) panel.loaded_at = ImGui::GetTime();
            const float left = 1.0f - static_cast<float>(std::clamp((ImGui::GetTime() - panel.loaded_at) / fade_time, 0.0, 1.0));
            if (left > 0.0f) {
                const float alpha = left * left * (3.0f - 2.0f * left);
                ui::game_foreground()->AddRectFilled(ui::game_view().pos, ui::game_view().bottom_right(),
                                                     IM_COL32(22, 24, 29, static_cast<int>(alpha * 255.0f)));
                if (picture_.view) draw_picture(picture_, alpha * loading_picture_alpha);
            } else if (picture_.view) {
                drop_picture();
            }
        }
        // The script mods' windows, HUDs, messages and debug drawing (mod_ui.hpp).
        if (panel.mods) panel.mods->draw_ui();
        if (panel.paused && !editor && !panel.game_menu.open) {
            // As RTS writes it over the picture (the map editor's toolbar says it there).
            const char* text = tr("PAUSE (Pause)");
            const auto view = ui::game_view();
            const auto size = ImGui::CalcTextSize(text);
            auto* list = ui::game_foreground();
            const ImVec2 at = view.offset((view.size.x - size.x) * 0.5f, view.size.y * 0.12f);
            list->AddRectFilled({at.x - 10.0f, at.y - 6.0f}, {at.x + size.x + 10.0f, at.y + size.y + 6.0f}, 0xb0000000u, 4.0f);
            list->AddText(at, 0xff40e0ffu, text);
        }
        // The field of view: while Num+ / Num- (or the reset) move it, a plate
        // at the top names it, in the menus' style, and fades a moment later.
        {
            const float now_fov = panel.fov;
            if (panel.fov_shown < 0.0f) panel.fov_shown = now_fov;
            if (std::abs(now_fov - panel.fov_shown) > 0.03f) {
                panel.fov_shown = now_fov;
                panel.fov_banner = 1.0f;
            } else {
                panel.fov_banner = (std::max)(0.0f, panel.fov_banner - static_cast<float>(ImGui::GetIO().DeltaTime) / 0.9f);
            }
            if (panel.fov_banner > 0.0f) {
                char text[48];
                std::snprintf(text, sizeof text, "FOV: %.0f\u00b0", static_cast<double>(now_fov));
                ImFont* font = ui::heading_font() ? ui::heading_font() : title_font();
                if (!font) font = ImGui::GetFont();
                const float left = (std::min)(1.0f, panel.fov_banner / 0.35f);
                const float alpha = left * left * (3.0f - 2.0f * left);
                const ImVec2 size = font->CalcTextSizeA(font->FontSize, FLT_MAX, 0.0f, text);
                const ImVec2 display = ImGui::GetIO().DisplaySize;
                const ImVec2 at{(display.x - size.x) * 0.5f, 14.0f};
                const float pad_x = 20.0f, pad_y = 8.0f;
                auto* list = ImGui::GetForegroundDrawList();
                const ImVec2 tl{at.x - pad_x, at.y - pad_y};
                const ImVec2 br{at.x + size.x + pad_x, at.y + size.y + pad_y};
                list->AddRectFilled(tl, br, IM_COL32(22, 24, 28, static_cast<int>(alpha * 235.0f)), 8.0f);
                list->AddRect(tl, br, IM_COL32(255, 255, 255, static_cast<int>(alpha * 30.0f)), 8.0f);
                list->AddText(font, font->FontSize, at, IM_COL32(235, 238, 242, static_cast<int>(alpha * 255.0f)), text);
            }
        }
        draw_lock_dot(panel);
        draw_lock_note(panel);
        draw_memory_note(panel);
        // Esc: the menu (game_menu.hpp; a page of it back to its tiles, the
        // tiles closed). Shift+Esc shows and hides this panel and the DLL cab
        // window, hidden at the start (testers: they cluttered the picture);
        // Esc hides them too. Not while Esc closes something of the
        // scene's, nor in a text field.
        if (!editor && ImGui::IsKeyPressed(ImGuiKey_Escape, false) && !ImGui::GetIO().WantTextInput) {
            if (ImGui::GetIO().KeyShift) {
                panel.game_menu.open = false;
                set_panels_shown(!panels_shown());
                if (!panels_shown()) panel.panels_hint_until = ImGui::GetTime() + 8.0;
            } else if (panel.game_menu.open) {
                game_menu_escape(panel.game_menu);
            } else if (!scene.escape_taken()) {
                if (panels_shown()) {
                    set_panels_shown(false);
                    panel.panels_hint_until = ImGui::GetTime() + 8.0;
                } else {
                    open_game_menu(panel.game_menu);
                }
            }
        }
        if (capture_panel() >= 0) set_panels_shown(true);
        // The map editor's windows are always there (docked).
        if (!panels_shown() && !editor) {
            // The scene's own windows and HUD as ever; its lines for the
            // panel go nowhere.
            // Wholly off the screen (ImGui makes it at least WindowMinSize).
            ImGui::SetNextWindowPos({-200.0f, -200.0f});
            ImGui::SetNextWindowSize({1.0f, 1.0f});
            ImGui::Begin("##viewer_hidden", nullptr,
                         ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoBackground
                             | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing
                             | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoMove);
            draw_scene_unseen(scene, camera);
            ImGui::End();
            if (panel.panels_hint_until < 0.0) panel.panels_hint_until = ImGui::GetTime() + 10.0;
            draw_fps_counter(panel);
            draw_world_clock(panel, clock);
            if (key_hints() && ImGui::GetTime() < panel.panels_hint_until && !panel.game_menu.open) {
                const char* text = tr("Esc: the menu; Shift+Esc: the openRTS panel and the DLL cab window");
                auto* list = ImGui::GetForegroundDrawList();
                const auto size = ImGui::CalcTextSize(text);
                list->AddRectFilled({6.0f, 6.0f}, {14.0f + size.x, 14.0f + size.y}, 0x90000000u, 3.0f);
                list->AddText({10.0f, 10.0f}, 0xffd0d0d0u, text);
            }
            return;
        }
        draw_fps_counter(panel);
        draw_world_clock(panel, clock);
        if (capture_panel() >= 0) {
            ImGui::SetNextWindowPos({8.0f, 8.0f}, ImGuiCond_Always);
            ImGui::SetNextWindowSize({680.0f, ImGui::GetIO().DisplaySize.y - 16.0f}, ImGuiCond_Always);
        }
        // In the map editor: its Settings window, docked, in the editor's look.
        std::optional<ui::look::Scope> settings_look;
        if (editor) {
            ui::dockable_next_window();
            settings_look.emplace();
        }
        // Its text wraps at its shown edge; what cannot (a row of buttons, a
        // wide table) scrolls sideways (2026-12-06: text ran past the edges).
        ImGui::Begin(editor ? tr("Settings###viewer") : tr("openRTS viewer###viewer"), nullptr, ImGuiWindowFlags_HorizontalScrollbar);
        ImGui::PushTextWrapPos(ui::wrap_pos_here());
        // What is open and how fast it runs; then a tab each: general,
        // graphics, the train, the world, performance, the keys.
        // Scene titles are literals: their text is NUL-terminated.
        ImGui::TextUnformatted(tr(scene.title().data()));
        ImGui::Text(tr("FPS %.0f  |  %.2f ms avg, %.2f ms worst"), panel.stats.fps(), panel.stats.average_ms(),
                    panel.stats.worst_ms());
        const char* fps_shown = panel.fps_counter ? tr("FPS on screen: on") : tr("FPS on screen: off");
        ui::same_line_if_fits(ImGui::CalcTextSize(fps_shown).x + ImGui::GetStyle().FramePadding.x * 2.0f);
        if (ImGui::SmallButton(fps_shown)) {
            panel.fps_counter = !panel.fps_counter;
            remember("fps_counter", panel.fps_counter ? "1" : "0");
        }
        if (ImGui::BeginTabBar("##panel_tabs")) {
            const auto tab = [&](const char* name, const PanelState::Tab which) {
                const bool captured = capture_panel() == static_cast<int>(which) ||
                                      (panel.select_train_tab && which == PanelState::Tab::train);
                if (ImGui::BeginTabItem(name, nullptr, captured ? ImGuiTabItemFlags_SetSelected : 0)) {
                    panel.tab = which;
                    ImGui::EndTabItem();
                }
            };
            tab(tr("General"), PanelState::Tab::general);
            tab(tr("Graphics"), PanelState::Tab::graphics);
            if (scene.has_train_panel()) tab(tr("Train"), PanelState::Tab::train);
            tab(tr("World"), PanelState::Tab::world);
            if (developer_mode()) tab(tr("Performance"), PanelState::Tab::performance);
            tab(tr("Controls"), PanelState::Tab::controls);
            ImGui::EndTabBar();
            panel.select_train_tab = false;
        }
        if (panel.tab == PanelState::Tab::train && !scene.has_train_panel()) panel.tab = PanelState::Tab::general;
        if (panel.tab == PanelState::Tab::performance && !developer_mode()) panel.tab = PanelState::Tab::general;
        if (panel.tab == PanelState::Tab::controls) {
            draw_controls_help();
            draw_scene_unseen(scene, camera);
            ImGui::PopTextWrapPos();
            ImGui::End();
            return;
        }
        if (panel.tab == PanelState::Tab::train) {
            // The buttons and switches on top, the train's state below.
            scene.draw_train_panel();
            draw_scene_unseen(scene, camera);
            ImGui::PopTextWrapPos();
            ImGui::End();
            return;
        }

        if (panel.tab == PanelState::Tab::general) {
            // "For developers" (also F12): the debug settings and readouts.
            bool developer = developer_mode();
            if (ImGui::Checkbox(tr("Settings for developers (F12)"), &developer)) set_developer_mode(developer);
            // The console: the game's messages (also F2).
            if (ImGui::Button(panel.console.open ? tr("Console (Ctrl+F2): close") : tr("Console (Ctrl+F2): the game's messages, warnings, errors")))
                panel.console.open = !panel.console.open;
            {
                const auto counts = log_counts();
                if (counts.errors > 0 || counts.warnings > 0) {
                    ImGui::SameLine();
                    ImGui::TextColored(counts.errors > 0 ? ImVec4{1.0f, 0.45f, 0.40f, 1.0f} : ImVec4{1.0f, 0.82f, 0.35f, 1.0f},
                                       tr("%llu errors, %llu warnings"), static_cast<unsigned long long>(counts.errors),
                                       static_cast<unsigned long long>(counts.warnings));
                }
            }
            // The script mods (docs/mods-api.md): their window.
            if (panel.mods) {
                const auto label = panel.scripts_open ? std::string(tr("Scripts (mods): close"))
                                                      : trf("Scripts (mods): %zu loaded, their state and errors", panel.mods->count());
                if (ImGui::Button((label + "###scripts_button").c_str())) panel.scripts_open = !panel.scripts_open;
            }
            // A network game's server mods: downloaded as one joins, or asked first.
            bool ask_mods = remembered("ask_server_mods").value_or("0") == "1";
            if (ImGui::Checkbox(tr("Ask before downloading the server's mods"), &ask_mods)) remember("ask_server_mods", ask_mods ? "1" : "0");
            disabled_note(ask_mods ? tr("(their list with the sizes first: \"Download them\" or \"Refuse them\"; refused, the game goes on without them)")
                                   : tr("(off: their parts for the players are downloaded as you join a server)"));
            // The mods' post effects (render.PostEffect): in the tone curve's own pass.
            bool mods_post = GameMods::post_effects_allowed();
            if (ImGui::Checkbox(tr("The mods' post effects: colour and vignette"), &mods_post)) GameMods::allow_post_effects(mods_post);
            disabled_note(mods_post ? tr("(only from mods installed here, never a server's; in the tone curve's pass, no picture drawn more)")
                                    : tr("(off: the picture as the game draws it, whatever the mods ask)"));
            // The mods' own shader passes (render.PostEffect "Shader", §1.17): off by default.
            bool mods_shaders = GameMods::shaders_allowed();
            if (ImGui::Checkbox(tr("Mods' shaders: their own passes over the picture"), &mods_shaders)) GameMods::allow_shaders(mods_shaders);
            disabled_note(mods_shaders ? tr("(the mods installed here; each pass checked, timed, switched off past 2 ms)")
                                       : tr("(off: their passes are not drawn, the picture as the game draws it)"));
            bool server_shaders = GameMods::server_shaders_allowed();
            if (ImGui::Checkbox(tr("Shaders from the server's mods"), &server_shaders)) GameMods::allow_server_shaders(server_shaders);
            disabled_note(server_shaders ? tr("(a server's mods' passes loaded and drawn, checked the same way)")
                                         : tr("(off: a server's mods' shaders are not loaded)"));
            // Language of the interface (Russian by default), remembered.
            int language = ui_language() == UiLanguage::russian ? 0 : 1;
            const char* languages[] = {"Русский", "English"};
            ImGui::SetNextItemWidth(220.0f);
            if (ImGui::Combo("Язык / Language", &language, languages, 2)) {
                set_ui_language(language == 0 ? UiLanguage::russian : UiLanguage::english);
                remember("language", language == 0 ? "ru" : "en");
            }
            // The engineer's keys: RTS's (numeric keypad) or openRTS's.
            int layout = key_layout() == KeyLayout::rts ? 0 : 1;
            const char* layouts[] = {tr("RTS (Num0 / Num1)"), tr("openRTS (no numeric keypad)")};
            ImGui::SetNextItemWidth(220.0f);
            if (ImGui::Combo(tr("Keys"), &layout, layouts, 2)) {
                set_key_layout(layout == 0 ? KeyLayout::rts : KeyLayout::openrts);
                remember("key_layout", layout == 0 ? "rts" : "openrts");
            }
            bool hints = key_hints();
            if (ImGui::Checkbox(tr("Key hints at the bottom of the screen"), &hints)) {
                set_key_hints(hints);
                remember("key_hints", hints ? "1" : "0");
            }
            bool klub_keypad = klub_numpad();
            if (ImGui::Checkbox(tr("The КЛУБ on the numeric keypad while NumLock is on"), &klub_keypad)) {
                set_klub_numpad(klub_keypad);
                remember("klub_numpad", klub_keypad ? "1" : "0");
            }
            disabled_note(tr("Digits, П on *, К on /, ВВОД on Enter; the keypad's own keys wait while NumLock is on."));
            bool wasd = wasd_walking();
            if (ImGui::Checkbox(tr("Walk on W A S D while standing (seated: the cab's keys)"), &wasd)) {
                set_wasd_walking(wasd);
                remember("wasd_walk", wasd ? "1" : "0");
            }
            float sensitivity = mouse_sensitivity();
            ImGui::SetNextItemWidth(220.0f);
            if (slider_with_input(tr("Mouse sensitivity"), &sensitivity, min_mouse_sensitivity, max_mouse_sensitivity, "%.2f", "%.2f")) {
                set_mouse_sensitivity(sensitivity);
                remember("mouse_sensitivity", std::to_string(mouse_sensitivity()));
            }
            float smooth = mouse_smoothing();
            ImGui::SetNextItemWidth(220.0f);
            if (slider_with_input(tr("Mouse smoothing, ms"), &smooth, 0.0f, max_mouse_smoothing, "%.0f", "%.0f")) {
                set_mouse_smoothing(smooth);
                remember("mouse_smoothing_ms", std::to_string(mouse_smoothing()));
            }
            disabled_note(tr("(0: the view turns at once with the mouse; more: smoother, a little behind it)"));
            bool lock = mouse_lock();
            if (ImGui::Checkbox(tr("Mouse lock (the side mouse button or Caps Lock)"), &lock)) {
                set_mouse_lock(lock);
                remember("mouse_lock", lock ? "1" : "0");
            }
            disabled_note(tr("(the view always turns with the mouse, the cursor hidden; a dot in the middle clicks the cab's controls; while the menu (Esc) or the panel (Shift+Esc) is shown the cursor is free)"));
            if (ImGui::Checkbox(tr("Gamepad as the keyboard and the mouse (its buttons: F1)"), &gamepad_on)) remember("gamepad", gamepad_on ? "1" : "0");
            if (gamepad_found.empty()) {
                disabled_note(tr("(no gamepad connected now)"));
            } else {
                disabled_note(trf("(connected: %s; a keyboard with a gamepad mode, as Wooting's, counts as one too)", gamepad_found.c_str()).c_str());
            }
            float head = head_motion();
            ImGui::SetNextItemWidth(220.0f);
            if (slider_with_input(tr("Head motion in the cab"), &head, 0.0f, max_head_motion, "%.2f", "%.2f")) {
                set_head_motion(head);
                remember("head_motion", std::to_string(head_motion()));
            }
            disabled_note(tr("(the head nods with speeding up, braking and rail joints and leans in curves; 0: as RTS, the cab only sways)"));
            float curve_lean = head_curve_lean() * 100.0f;
            ImGui::SetNextItemWidth(220.0f);
            if (slider_with_input(tr("Head lean in curves, %"), &curve_lean, 0.0f, max_head_curve_lean * 100.0f, "%.0f", "%.0f")) {
                set_head_curve_lean(curve_lean / 100.0f);
                remember("head_curve_lean", std::to_string(head_curve_lean()));
            }
            disabled_note(tr("(the share of a curve's or a switch's sideways push the head leans by: 0 none, 100 the whole push as on a track without cant; 50 by default; the nods above stay as they are)"));
            int joints = rail_joint_layout() == simulation::RailJointLayout::rts ? 1 : 0;
            const char* joint_layouts[] = {"openRTS", "RTS"};
            ImGui::SetNextItemWidth(220.0f);
            if (ImGui::Combo(tr("Rail joints"), &joints, joint_layouts, 2)) {
                set_rail_joint_layout(joints == 1 ? simulation::RailJointLayout::rts : simulation::RailJointLayout::openrts);
                remember("rail_joints", joints == 1 ? "rts" : "openrts");
            }
            disabled_note(joints == 1 ? tr("(as RTS: a joint every 50 m; on stretches over 2 km four joints 12.5 m apart every 600 m)")
                                                  : tr("(25 m rails; on stretches of 1 km or more between switches welded strings of about 800 m with 3 or 4 joints 12.5 m apart between them)"));
            int bodies = body_motion_model() == simulation::BodyMotionModel::rts ? 1 : 0;
            const char* body_models[] = {"openRTS", "RTS"};
            ImGui::SetNextItemWidth(220.0f);
            if (ImGui::Combo(tr("Body motion"), &bodies, body_models, 2)) {
                set_body_motion_model(bodies == 1 ? simulation::BodyMotionModel::rts : simulation::BodyMotionModel::openrts);
                remember("body_motion", bodies == 1 ? "rts" : "openrts");
            }
            disabled_note(bodies == 1 ? tr("(as RTS: one swing that grows with the speed, sideways, up and down)")
                                                  : tr("(each body on its own springs over its bogies: the track's errors under each bogie, rail joints and switches, hunting, curves; bounce, pitch, sway, yaw and roll)"));
            int crossings = crossing_mode() == simulation::CrossingMode::rts ? 1 : 0;
            const char* crossing_modes[] = {"openRTS", "RTS"};
            ImGui::SetNextItemWidth(220.0f);
            if (ImGui::Combo(tr("Level crossings"), &crossings, crossing_modes, 2)) {
                set_crossing_mode(crossings == 1 ? simulation::CrossingMode::rts : simulation::CrossingMode::approach);
                remember("level_crossings", crossings == 1 ? "rts" : "openrts");
            }
            disabled_note(crossings == 1 ? tr("(as RTS: the route's LevelCrParameters and LevelCrTiming every step; a stopped train opens the crossing unless it stands on it)")
                                                  : tr("(openRTS: a fixed approach section; a train entering it closes the crossing, and a stopped train holds it closed)"));
            if (bodies == 0) {
                float throws = switch_throws();
                ImGui::SetNextItemWidth(220.0f);
                if (slider_with_input(tr("Throws aside at switches"), &throws, 0.0f, 2.0f, "%.2f", "%.2f")) {
                    set_switch_throws(throws);
                    remember("switch_throws", std::to_string(switch_throws()));
                }
                disabled_note(tr("(1: a smooth push of the bogie, harder with the speed and on the diverging route; 0: none)"));
            }
            if (scene.networked()) {
                disabled_note(tr("No pause in a network game: the others play on."));
                // The network game's save: the player's train (its place and
                // the rest are the server's placements).
                if (ImGui::Button(tr("Save my train (F2)"))) panel.save_request = tr("quick save");
                disabled_note(tr("Its cab, brakes and devices go to the server and are kept here; when the train is yours again they are offered back."));
            }
            else ImGui::Checkbox(tr("Pause (Pause)"), &panel.paused);
            if (const auto folder = scene.saves_folder(); !folder.empty()) {
                // Saved games: as RTS, F2 saves at once (the quick save).
                ImGui::SeparatorText(tr("Saved games"));
                ImGui::SetNextItemWidth(220.0f);
                ImGui::InputTextWithHint("##save_name", tr("save name"), panel.save_name.data(), panel.save_name.size());
                ImGui::SameLine();
                if (ImGui::Button(tr("Save##game"))) panel.save_request = panel.save_name.data();
                ImGui::SameLine();
                disabled_note(tr("(F2: quick save)"));
                const auto saves = scene.saved_games();
                if (saves.empty()) {
                    disabled_note(tr("(no saves on this route yet)"));
                } else {
                    panel.save_choice = std::clamp(panel.save_choice, 0, static_cast<int>(saves.size()) - 1);
                    ImGui::SetNextItemWidth(220.0f);
                    if (ImGui::BeginCombo("##saves", saves[static_cast<std::size_t>(panel.save_choice)].c_str())) {
                        for (std::size_t i = 0; i < saves.size(); ++i) {
                            if (ImGui::Selectable(saves[i].c_str(), static_cast<int>(i) == panel.save_choice)) panel.save_choice = static_cast<int>(i);
                        }
                        ImGui::EndCombo();
                    }
                    ImGui::SameLine();
                    if (ImGui::Button(tr("Load##game"))) {
                        const auto& name = saves[static_cast<std::size_t>(panel.save_choice)];
                        panel.load_request = folder / std::filesystem::path(std::u8string(name.begin(), name.end())).replace_extension(".save");
                    }
                }
                if (!panel.game_status.empty() && ImGui::GetTime() < panel.game_status_until) ImGui::TextWrapped("%s", panel.game_status.c_str());
            }
        }

        if (panel.tab == PanelState::Tab::graphics) {
            {
                // A preset: the costly settings together, as in the start menu.
                const auto current = panel_graphics(panel);
                const auto preset = matching_graphics_preset(current);
                ImGui::SetNextItemWidth(220.0f);
                if (ImGui::BeginCombo(tr("Graphics preset"), preset ? tr(graphics_preset_name(*preset)) : tr("Custom"))) {
                    for (int i = 0; i < graphics_preset_count; ++i) {
                        const auto which = static_cast<GraphicsPreset>(i);
                        // The last, everything at its most: its name bold and red.
                        const bool warns = graphics_preset_warns(which);
                        if (warns) {
                            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4{1.0f, 0.22f, 0.18f, 1.0f});
                            if (bold_font()) ImGui::PushFont(bold_font());
                        }
                        const bool picked = ImGui::Selectable(tr(graphics_preset_name(which)), preset && *preset == which);
                        if (warns) {
                            if (bold_font()) ImGui::PopFont();
                            ImGui::PopStyleColor();
                        }
                        if (picked) {
                            auto now = current;
                            apply_graphics_preset(now, which);
                            save_graphics_settings(now, current);
                            set_panel_graphics(panel, now);
                            panel.kept_graphics = now;
                        }
                    }
                    ImGui::EndCombo();
                }
                ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
                ImGui::TextWrapped("%s", preset ? tr(graphics_preset_note(*preset)) : tr("Custom (changed by hand)"));
                ImGui::PopStyleColor();
            }
            {
                // The presets of one's own, to pass to other players: the
                // renderer as it draws now (F10), the rest as the panel has it.
                ImGui::SeparatorText(tr("Your presets (to share with other players)"));
                auto current = panel_graphics(panel);
                current.experimental = renderer.shading_path() == renderer::ShadingPath::experimental;
                auto now = current;
                if (draw_own_graphics_presets(panel.own_presets, now, 220.0f)) {
                    save_graphics_settings(now, load_graphics_settings());
                    set_panel_graphics(panel, now);
                    panel.kept_graphics = now;
                    if (panel.experimental_supported)
                        renderer.set_shading_path(now.experimental ? renderer::ShadingPath::experimental : renderer::ShadingPath::rts_compatible);
                }
            }
            {
                // MSAA: its own choice, from the next start (the scene's
                // targets and pipelines are made with the samples).
                constexpr std::uint32_t counts[] = {1, 2, 4, 8};
                const char* names[] = {tr("no anti-aliasing"), "2x", "4x", "8x"};
                int index = 2;
                for (int i = 0; i < 4; ++i) {
                    if (counts[i] == panel.kept_graphics.msaa) index = i;
                }
                ImGui::SetNextItemWidth(220.0f);
                if (ImGui::Combo(tr("Anti-aliasing (MSAA)"), &index, names, 4)) {
                    auto now = panel_graphics(panel);
                    now.msaa = counts[index];
                    save_graphics_settings(now, panel_graphics(panel));
                    panel.kept_graphics.msaa = now.msaa;
                }
                // Only what waits for a restart is marked (2026-11-22, the
                // settings redesign): everything else applies at once.
                ImGui::SameLine();
                ImGui::TextColored(restart_colour, "%s", tr("after a restart"));
                const auto drawn = renderer::render_sample_count();
                if (panel.kept_graphics.msaa != panel.msaa_asked) {
                    ImGui::TextDisabled(tr("(now %ux; the chosen one after a restart)"), panel.msaa_asked);
                } else if (drawn != panel.msaa_asked) {
                    ImGui::TextDisabled(tr("(%ux: this video card does not take it here, drawn with %ux)"), panel.msaa_asked, drawn);
                } else if (drawn <= 1) {
                    disabled_note(tr("(off: RTS's content loses its alpha to coverage, thin wires break up)"));
                }
            }
            // The lighting: RTS's or the experimental one (R); not on OpenGL.
            auto path = renderer.shading_path();
            int path_index = path == renderer::ShadingPath::experimental ? 1 : 0;
            const char* paths[] = {tr("RTS"), tr("Experimental")};
            ImGui::BeginDisabled(!panel.experimental_supported);
            ImGui::SetNextItemWidth(220.0f);
            if (ImGui::Combo(tr("Renderer (F10)"), &path_index, paths, 2))
                path = path_index == 1 ? renderer::ShadingPath::experimental : renderer::ShadingPath::rts_compatible;
            ImGui::EndDisabled();
            if (!panel.experimental_supported && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("%s", tr("Not available on OpenGL: choose Vulkan or DirectX 12 (Graphics API) and restart."));
            renderer.set_shading_path(path);
            // The graphics API, from the next start (the device is made once).
            const char* backends[] = {tr("Automatic"), "Vulkan", "DirectX 12", "OpenGL"};
            ImGui::SetNextItemWidth(220.0f);
            if (ImGui::Combo(tr("Graphics API"), &panel.backend_choice, backends, 4))
                remember("backend", renderer::graphics_backend_key(static_cast<renderer::GraphicsBackend>(panel.backend_choice)));
            ImGui::SameLine();
            ImGui::TextColored(restart_colour, "%s", tr("after a restart"));
            disabled_note(trf("now: %s", std::string(panel.backend_now).c_str()).c_str());
            ImGui::BeginDisabled(!panel.vsync_optional);
            const auto vsync_label = std::string(tr("VSync")) + " (" + panel.present_mode + ")###vsync";
            ImGui::Checkbox(vsync_label.c_str(), &panel.vsync);
            ImGui::EndDisabled();
            {
                // One slider: 30..500, its right end "no limit".
                int shown = panel.fps_limit == 0 ? max_fps_limit + 1 : panel.fps_limit;
                const std::string format = shown > max_fps_limit ? std::string(tr("no limit")) : std::string(tr("%d frames/s"));
                ImGui::SetNextItemWidth(220.0f);
                if (ImGui::SliderInt(tr("FPS limit"), &shown, min_fps_limit, max_fps_limit + 1, format.c_str(), ImGuiSliderFlags_AlwaysClamp)) {
                    panel.fps_limit = shown > max_fps_limit ? 0 : shown;
                    remember("fps_limit", std::to_string(panel.fps_limit));
                }
                disabled_note(tr("In the background (another window in front, or minimised): at most 30 frames/s."));
            }
            if (!panel.window_mode_fixed) {
                // In a window, borderless or full screen (Alt+Enter: the window
                // or the full screen kind chosen last).
                int mode = static_cast<int>(panel.window_mode);
                const char* modes[] = {window_mode_name(WindowMode::windowed), window_mode_name(WindowMode::borderless),
                                       window_mode_name(WindowMode::fullscreen)};
                ImGui::SetNextItemWidth(220.0f);
                if (ImGui::Combo(tr("Window (Alt+Enter)"), &mode, modes, window_mode_count)) {
                    panel.window_mode = static_cast<WindowMode>(mode);
                    if (panel.window_mode != WindowMode::windowed) panel.full_mode = panel.window_mode;
                    remember("window_mode", window_mode_key(panel.window_mode));
                }
            }
            ImGui::SetNextItemWidth(220.0f);
            if (slider_with_input(tr("Field of view (Num+ / Num-)"), &panel.fov, 15.0f, 100.0f, tr("%.1f degrees"), "%.1f"))
                remember("fov", std::to_string(panel.fov));
            ImGui::BeginDisabled(!panel.experimental_supported);
            if (ImGui::Checkbox(tr("Depth for ReShade"), &panel.reshade_depth))
                remember("reshade_depth", panel.reshade_depth ? "1" : "0");
            ImGui::EndDisabled();
            if (!panel.experimental_supported && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("%s", tr("Not available on OpenGL: choose Vulkan or DirectX 12 (Graphics API) and restart."));
            else if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", tr("Keeps the scene depth to the end of the frame and, with anti-aliasing, adds a copy ReShade can take. In ReShade: RESHADE_DEPTH_INPUT_IS_REVERSED 1, RESHADE_DEPTH_MULTIPLIER 20 (see INSTALL.md)."));
            if (ImGui::Checkbox(tr("Keep trees off tracks and roads (not as in RTS)"), &panel.forest_clearance))
                remember("forest_clearance", panel.forest_clearance ? "1" : "0");
            ImGui::BeginDisabled(!panel.forest_clearance);
            ImGui::SetNextItemWidth(220.0f);
            if (slider_with_input(tr("Trees from the track's or road's edge"), &panel.forest_clearance_distance, 0.5f, 20.0f, tr("%.1f m"), "%.1f"))
                remember("forest_clearance_distance", std::to_string(panel.forest_clearance_distance));
            ImGui::EndDisabled();
            ImGui::SetNextItemWidth(220.0f);
            if (slider_with_input(tr("World draw distance"), &panel.world_draw_distance, 500.0f, 4000.0f, tr("%.0f m"), "%.0f"))
                remember("world_draw_distance", std::to_string(panel.world_draw_distance));
            disabled_note(tr("(objects as far as this; 1800 m as RTS; over 1900 m the next ring of tiles loads too, from the route's next load, heavier)"));
            ImGui::BeginDisabled(!panel.experimental_supported);
            if (ImGui::Checkbox(tr("openRTS grass near the eye (experimental path, not as in RTS)"), &panel.grass))
                remember("grass", panel.grass ? "1" : "0");
            ImGui::BeginDisabled(!panel.grass);
            ImGui::SetNextItemWidth(220.0f);
            if (slider_with_input(tr("Grass density"), &panel.grass_density, 0.1f, 2.0f, "%.2f", "%.2f"))
                remember("grass_density", std::to_string(panel.grass_density));
            ImGui::SetNextItemWidth(220.0f);
            if (slider_with_input(tr("Grass reach"), &panel.grass_reach, 20.0f, 200.0f, tr("%.0f m"), "%.0f"))
                remember("grass_reach", std::to_string(panel.grass_reach));
            ImGui::EndDisabled();
            ImGui::EndDisabled();
            if (ImGui::Checkbox(tr("openRTS water: waves, sky reflection, soft shores (not as in RTS)"), &panel.native_water))
                remember("native_water", panel.native_water ? "1" : "0");
            if (ImGui::Checkbox(tr("Signal lights at the lens's size, far off a dot (not as in RTS)"), &panel.signal_lights_real_size))
                remember("signal_lights_real_size", panel.signal_lights_real_size ? "1" : "0");
            {
                const char* modes[] = {tr("Off: the day's textures"), tr("As in RTS: the whole building glows"),
                                       tr("Only the windows and lamps glow (new renderer)")};
                int mode = !panel.night_textures ? 0 : panel.night_over_day ? 2 : 1;
                ImGui::SetNextItemWidth(360.0f);
                if (ImGui::Combo(tr("Night textures of the models"), &mode, modes, 3)) {
                    panel.night_textures = mode != 0;
                    panel.night_over_day = mode == 2;
                    remember("night_textures", panel.night_textures ? "1" : "0");
                    remember("night_over_day", panel.night_over_day ? "1" : "0");
                }
            }
            if (ImGui::Checkbox(tr("Smooth the compression blocks of the trains' textures (BC7, not as in RTS)"), &panel.smooth_train_textures))
                remember("smooth_train_textures", panel.smooth_train_textures ? "1" : "0");
            disabled_note(tr("(the DXT1 of cars and cabs: the squares of its 4x4 blocks smoothed where they meet, kept in BC7, twice the video memory of the trains; a train loaded after: the first time some seconds longer, then from the cache)"));
            {
                const char* modes[] = {tr("Don't compress (as in RTS)"), tr("Compress, not kept on disk"), tr("Compress and keep on disk")};
                ImGui::SetNextItemWidth(260.0f);
                if (ImGui::Combo(tr("Uncompressed textures and PBR maps (BC7, normals BC5)"), &panel.compress_textures, modes, 3))
                    remember("compress_textures", std::to_string(panel.compress_textures));
                disabled_note(tr("(compressed: a quarter of their video memory, barely seen; on disk: the first load longer, then read from the cache; not kept: each load longer, nothing written; textures loaded after the change)"));
                const char* sizes[] = {tr("as the files give them (as in RTS)"), "1024", "512", "256"};
                ImGui::SetNextItemWidth(260.0f);
                if (ImGui::Combo(tr("Textures' largest side##texture_size"), &panel.texture_size, sizes, 4))
                    remember("texture_size", std::to_string(panel.texture_size));
                disabled_note(tr(panel.texture_size == 0   ? "(full size: as much video memory as the content takes)"
                                             : panel.texture_size == 1 ? "(2048 ones at 1024: a quarter of their memory, near objects a little softer)"
                                             : panel.texture_size == 2 ? "(at 512: a quarter of 1024's; cabs and near cars blurred)"
                                                                       : "(at 256: the least memory; everything near blurred)"));
                if (panel.texture_size_lowered) disabled_note(tr("(lowered in this run: the video memory was short)"));
                // The disk cache: counted every 2 s while shown, cleared on the button.
                static renderer::TextureCacheSize cache_size;
                static double counted_at = -100.0;
                if (ImGui::GetTime() - counted_at > 2.0) {
                    cache_size = renderer::texture_cache_size(renderer::texture_cache_directory());
                    counted_at = ImGui::GetTime();
                }
                ImGui::Text(tr("The compressed textures' cache on disk: %.0f MB, %llu files"), static_cast<double>(cache_size.bytes) / 1048576.0,
                            static_cast<unsigned long long>(cache_size.files));
                ImGui::SameLine();
                if (ImGui::Button(tr("Clear the cache"))) {
                    const auto removed = renderer::clear_texture_cache(renderer::texture_cache_directory());
                    std::cout << trf("texture cache: removed %llu files, %llu MB", static_cast<unsigned long long>(removed.files),
                                     static_cast<unsigned long long>(removed.bytes / 1048576))
                              << std::endl;
                    counted_at = -100.0;
                }
                disabled_note(tr("(the textures already loaded stay; the next loads compress theirs again)"));
            }
            // The materials' height maps (SceneEffectSettings::parallax).
            if (ImGui::Checkbox(tr("Relief by the materials' height maps (parallax, not as in RTS)"), &panel.effects.parallax))
                remember("parallax", panel.effects.parallax ? "1" : "0");
            if (panel.effects.parallax) {
                ImGui::SetNextItemWidth(220.0f);
                if (slider_with_input(tr("Relief out to"), &panel.effects.parallax_distance, 5.0f, 100.0f, tr("%.0f m"), "%.0f"))
                    remember("parallax_distance", std::to_string(panel.effects.parallax_distance));
            }
            disabled_note(tr("(only materials with a height map: the image shifts where the eye's ray meets the relief; the outline stays flat)"));
            if (ImGui::Checkbox(tr("Sharp cab screens: drawn at a higher resolution (not as in RTS)"), &panel.screen_supersampling))
                remember("screen_supersampling", panel.screen_supersampling ? "1" : "0");
            disabled_note(tr("(each screen drawn into an image of its own and blended in linear light: thin lines keep their brightness, no steps on edges and needles)"));
            ImGui::SetNextItemWidth(220.0f);
            if (slider_with_input(tr("Near plane seated in the cab (experiment)"), &panel.cab_near_plane, 0.0f, 0.3f, tr("%.2f m"), "%.2f"))
                remember("cab_near_plane", std::to_string(panel.cab_near_plane));
            disabled_note(tr("(0: as anywhere else, 1 cm; RTS draws with 0.2 m: what is nearer the eye is cut away)"));
            if (ImGui::Checkbox(tr("openRTS sky: atmosphere, volumetric clouds (not as in RTS)"), &panel.native_sky))
                remember("native_sky", panel.native_sky ? "1" : "0");
            if (panel.native_sky) {
                ImGui::Indent();
                if (ImGui::Checkbox(tr("Cloud cover by the weather (clear 42 %, snow 95 %, rain 92 %, thunderstorm 97 %)"), &panel.cloud_cover_weather))
                    remember("cloud_cover_weather", panel.cloud_cover_weather ? "1" : "0");
                ImGui::BeginDisabled(panel.cloud_cover_weather);
                ImGui::SetNextItemWidth(220.0f);
                if (slider_with_input(tr("Cloud cover"), &panel.cloud_cover, 0.0f, 100.0f, "%.0f %%", "%.0f"))
                    remember("cloud_cover", std::to_string(panel.cloud_cover));
                ImGui::EndDisabled();
                if (ImGui::Checkbox(tr("Cloud shadows on the ground (experimental renderer)"), &panel.cloud_shadows))
                    remember("cloud_shadows", panel.cloud_shadows ? "1" : "0");
                ImGui::BeginDisabled(!panel.cloud_shadows);
                ImGui::SetNextItemWidth(220.0f);
                if (slider_with_input(tr("Cloud shadow darkness (the sun a thick cloud takes)"), &panel.cloud_shadow_darkness, 0.0f, 100.0f, "%.0f %%", "%.0f"))
                    remember("cloud_shadow_darkness", std::to_string(panel.cloud_shadow_darkness));
                ImGui::SetNextItemWidth(220.0f);
                if (slider_with_input(tr("Cloud shadow sharpness (1: soft, as the clouds)"), &panel.cloud_shadow_sharpness, 1.0f, 10.0f, "%.1f", "%.1f"))
                    remember("cloud_shadow_sharpness", std::to_string(panel.cloud_shadow_sharpness));
                ImGui::EndDisabled();
                // The sky's air (atmosphere_ui.hpp): its keys as the
                // graphics settings write them (each value exact).
                if (const auto before = panel.atmosphere; draw_atmosphere_settings(panel.atmosphere)) {
                    GraphicsSettings now, was;
                    now.atmosphere = panel.atmosphere;
                    was.atmosphere = before;
                    save_graphics_settings(now, was);
                }
                ImGui::Unindent();
            }
            bool batching = renderer.batching();
            if (ImGui::Checkbox(tr("Merge identical primitives (instancing)"), &batching)) renderer.set_batching(batching);
            bool culling = renderer.face_culling();
            if (ImGui::Checkbox(tr("Cull back faces (RTS)"), &culling)) renderer.set_face_culling(culling);
            if (panel.hdr) {
                ImGui::SeparatorText("HDR");
                const char* curves[] = {tr("none (as RTS)"), "Khronos PBR Neutral", "AgX (punchy)", "ACES",
                                        tr("auto: Khronos by day, AgX by night"), tr("auto: ACES by day, AgX by night")};
                ImGui::SetNextItemWidth(220.0f);
                if (ImGui::Combo(tr("Tone curve (experimental renderer)"), &panel.tone_curve, curves, 6))
                    remember("tone_mode", std::to_string(panel.tone_curve));
                // Stage 0 of PBR (docs/experimental-effects.md, "The frame's
                // encoding"): the experimental HDR frame linear or as before.
                ImGui::Checkbox(tr("HDR frame in linear light (off: gamma 2.2, as before; a check)"), &renderer::linear_hdr());
                ImGui::TextDisabled(renderer::frame_linear() ? tr("this frame: linear light") : tr("this frame: gamma 2.2"));
                ImGui::SetNextItemWidth(220.0f);
                if (slider_with_input(panel.auto_exposure.on ? tr("Exposure correction (with the auto exposure)") : tr("Exposure"), &panel.exposure,
                                      0.25f, 4.0f, "%.2f", "%.2f", ImGuiSliderFlags_Logarithmic))
                    remember("exposure", std::to_string(panel.exposure));
                // PBR stage 3 (docs/experimental-effects.md, "Auto exposure").
                if (ImGui::Checkbox(tr("Auto exposure (the picture gets used to the light, as an eye)"), &panel.auto_exposure.on))
                    remember("auto_exposure", panel.auto_exposure.on ? "1" : "0");
                if (panel.auto_exposure.on) {
                    auto& a = panel.auto_exposure;
                    ImGui::Indent();
                    ImGui::SetNextItemWidth(200.0f);
                    if (slider_with_input(tr("How far it follows the light (1: all the way)"), &a.strength, 0.0f, 1.0f, "%.2f", "%.2f"))
                        remember("auto_exposure_strength", std::to_string(a.strength));
                    ImGui::SetNextItemWidth(200.0f);
                    if (slider_with_input(tr("Darkens a bright scene by at most, stops"), &a.down, 0.0f, 3.0f, "%.1f", "%.1f"))
                        remember("auto_exposure_down", std::to_string(a.down));
                    ImGui::SetNextItemWidth(200.0f);
                    if (slider_with_input(tr("Brightens a dark scene by at most, stops"), &a.up, 0.0f, 3.0f, "%.1f", "%.1f"))
                        remember("auto_exposure_up", std::to_string(a.up));
                    ImGui::SetNextItemWidth(200.0f);
                    if (slider_with_input(tr("How fast it gets used to the light"), &a.speed, 0.1f, 5.0f, "%.1f", "%.1f", ImGuiSliderFlags_Logarithmic))
                        remember("auto_exposure_speed", std::to_string(a.speed));
                    if (renderer.shading_path() != renderer::ShadingPath::experimental) {
                        disabled_note(tr("(in effect in the experimental renderer)"));
                    } else {
                        const float stops = std::log2((std::max)(panel.auto_exposure_factor, 1e-3f));
                        ImGui::TextDisabled(tr("now: x %.2f (%+.1f stops)"), panel.auto_exposure_factor, stops);
                        // At a limit: the setting holding it, named (it reads as "not changing" else).
                        const auto& ae = panel.auto_exposure;
                        if (ae.up > 0.0f && stops >= ae.up - 0.02f) {
                            ImGui::SameLine();
                            ImGui::TextColored({1.0f, 0.82f, 0.35f, 1.0f}, "%s", tr("at the limit of \"brightens a dark scene\""));
                        } else if (ae.down > 0.0f && stops <= -ae.down + 0.02f) {
                            ImGui::SameLine();
                            ImGui::TextColored({1.0f, 0.82f, 0.35f, 1.0f}, "%s", tr("at the limit of \"darkens a bright scene\""));
                        }
                    }
                    ImGui::Unindent();
                }
                if (renderer::hdr_output()) {
                    ImGui::SetNextItemWidth(220.0f);
                    if (slider_with_input(tr("Paper white"), &renderer::hdr_paper_white(), 80.0f, 600.0f, tr("%.0f nits"), "%.0f"))
                        remember("hdr_paper_white", std::to_string(renderer::hdr_paper_white()));
                    ImGui::SetNextItemWidth(220.0f);
                    if (slider_with_input(tr("Monitor peak"), &renderer::hdr_peak(), 200.0f, 4000.0f, tr("%.0f nits"), "%.0f", ImGuiSliderFlags_Logarithmic))
                        remember("hdr_peak", std::to_string(renderer::hdr_peak()));
                    disabled_note(tr("(HDR output: the paper white is the panels' and an ordinary white's brightness, the peak the brightest highlights)"));
                    if (ImGui::Button(tr("HDR calibration"))) panel.hdr_calibration = 1;
                }
                if (panel.tone_curve == 4 || panel.tone_curve == 5) {
                    ImGui::SetNextItemWidth(220.0f);
                    if (slider_with_input(tr("Night exposure"), &panel.night_exposure, 0.5f, 6.0f, "%.2f", "%.2f", ImGuiSliderFlags_Logarithmic))
                        remember("night_exposure", std::to_string(panel.night_exposure));
                    ImGui::TextDisabled(tr("night %.0f %%"), panel.night * 100.0f);
                }
                ImGui::SetNextItemWidth(220.0f);
                if (slider_with_input(tr("Saturation"), &panel.saturation, 0.5f, 1.8f, "%.2f", "%.2f"))
                    remember("saturation", std::to_string(panel.saturation));
            }
        }

        if (panel.tab == PanelState::Tab::graphics) {
            ImGui::SeparatorText(tr("Experimental renderer"));
            if (!panel.experimental_supported)
                disabled_note(tr("Not available on OpenGL: choose Vulkan or DirectX 12 (Graphics API) and restart."));
            ImGui::BeginDisabled(!panel.experimental_supported);
            // PBR stage 1 (docs/experimental-effects.md, "Physically based
            // light"): it needs the HDR frame in linear light, so without it
            // the choice is kept but greyed, the reason beside it.
            {
                const bool can_pbr = panel.hdr && renderer::linear_hdr();
                ImGui::BeginDisabled(!can_pbr);
                if (ImGui::Checkbox(tr("Physically based light (PBR: GGX reflections; off: as before)"), &panel.pbr))
                    remember("pbr", panel.pbr ? "1" : "0");
                ImGui::EndDisabled();
                if (can_pbr && panel.pbr) {
                    // PBR stage 2: the sky's light from its probe, or the old
                    // one (a check, not kept).
                    ImGui::Indent();
                    ImGui::Checkbox(tr("Sky light from the sky itself (IBL; off: the old sky light, a check)"), &renderer::sky_light_from_probe());
                    if (renderer::sky_light_from_probe()) {
                        // Its tuning (SceneEffectSettings), kept.
                        auto& e = panel.effects;
                        ImGui::SetNextItemWidth(200.0f);
                        if (slider_with_input(tr("Sky light strength (1: as the sky gives it)"), &e.sky_light_strength, 0.0f, 2.0f, "%.2f", "%.2f"))
                            remember("sky_light_strength", std::to_string(e.sky_light_strength));
                        ImGui::SetNextItemWidth(200.0f);
                        if (slider_with_input(tr("Sky reflections strength (1: as the sky gives them)"), &e.sky_reflection_strength, 0.0f, 2.0f,
                                              "%.2f", "%.2f"))
                            remember("sky_reflection_strength", std::to_string(e.sky_reflection_strength));
                        ImGui::SetNextItemWidth(200.0f);
                        if (slider_with_input(tr("Sky reflections in the cab and salon (their share)"), &e.sky_reflection_indoors, 0.0f, 1.0f,
                                              "%.2f", "%.2f"))
                            remember("sky_reflection_indoors", std::to_string(e.sky_reflection_indoors));
                        ImGui::SetNextItemWidth(200.0f);
                        if (slider_with_input(tr("Sky light in a tunnel, at least (its share)"), &e.sky_light_tunnel, 0.0f, 0.5f, "%.2f", "%.2f"))
                            remember("sky_light_tunnel", std::to_string(e.sky_light_tunnel));
                        if (ImGui::Button(tr("Sky light: defaults"))) {
                            const renderer::SceneEffectSettings defaults;
                            e.sky_light_strength = defaults.sky_light_strength;
                            e.sky_reflection_strength = defaults.sky_reflection_strength;
                            e.sky_reflection_indoors = defaults.sky_reflection_indoors;
                            e.sky_light_tunnel = defaults.sky_light_tunnel;
                            remember("sky_light_strength", std::to_string(e.sky_light_strength));
                            remember("sky_reflection_strength", std::to_string(e.sky_reflection_strength));
                            remember("sky_reflection_indoors", std::to_string(e.sky_reflection_indoors));
                            remember("sky_light_tunnel", std::to_string(e.sky_light_tunnel));
                        }
                    }
                    // openRTS's materials (PBR stage 4, docs/pbr-materials.md):
                    // a part of the models' material as the colour, a check.
                    // 7 .. 9: the shadows by rays' mask (common/ray_shadow's effects_ray_debug).
                    const char* material_views[] = {tr("the picture"), tr("base colour"), tr("roughness"), tr("metallic"),
                                                    tr("normals"), tr("occlusion (the map's and GTAO's)"), tr("emission"),
                                                    tr("rays: the sun (purple: not traced, the maps')"),
                                                    tr("rays: the lamps (a colour each, dim in shadow)"),
                                                    tr("rays: whose pixel (green own, yellow a neighbour's, red none)"),
                                                    tr("the light alone (grey base colour)"),
                                                    tr("rays meet: albedo (magenta: not known)"),
                                                    tr("rays meet: own light (magenta: not known)"),
                                                    tr("rays meet: normal (magenta: not known)"),
                                                    tr("reflections by rays (dark purple: none traced)")};
                    ImGui::SetNextItemWidth(200.0f);
                    ImGui::Combo(tr("Show the material (a check)"), &panel.effects.material_view, material_views, 15);
                    ImGui::Unindent();
                }
                if (!panel.hdr) {
                    disabled_note(tr("(needs HDR: turn it on in the start menu)"));
                } else if (!renderer::linear_hdr()) {
                    disabled_note(tr("(needs the HDR frame in linear light, below)"));
                } else if (renderer.shading_path() != renderer::ShadingPath::experimental) {
                    disabled_note(tr("(in effect in the experimental renderer)"));
                }
            }
            ImGui::SeparatorText(tr("Sun"));
            if (ImGui::Checkbox(tr("Sun shadows"), &panel.effects.shadows)) remember("effect_shadows", panel.effects.shadows ? "1" : "0");
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", tr("Cascaded shadow maps of the sun, as far from the camera as set below."));
            if (panel.effects.shadows) {
                ImGui::Indent();
                ImGui::SetNextItemWidth(200.0f);
                if (slider_with_input(tr("Shadow distance"), &panel.effects.shadow_distance, 100.0f, 1000.0f, tr("%.0f m"), "%.0f"))
                    remember("shadow_distance", std::to_string(panel.effects.shadow_distance));
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("%s", tr("How far from the camera things cast shadows; farther makes the far cascade coarser."));
                const char* sizes[] = {"1024", "2048", "4096"};
                int quality = panel.effects.shadow_map_size <= 1024 ? 0 : panel.effects.shadow_map_size >= 4096 ? 2 : 1;
                ImGui::SetNextItemWidth(200.0f);
                if (ImGui::Combo(tr("Shadow quality"), &quality, sizes, 3)) {
                    panel.effects.shadow_map_size = 1024u << quality;
                    remember("shadow_quality", std::to_string(panel.effects.shadow_map_size));
                }
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("%s", tr("Texels a side of each cascade's map: sharper shadows, more video memory (4096: 64 MB a cascade)."));
                int cascades = static_cast<int>(panel.effects.shadow_cascades);
                ImGui::SetNextItemWidth(200.0f);
                if (ImGui::SliderInt(tr("Shadow cascades"), &cascades, 2, 4)) {
                    panel.effects.shadow_cascades = static_cast<std::uint32_t>(cascades);
                    remember("shadow_cascades", std::to_string(cascades));
                }
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("%s", tr("Pieces the shadow distance is split into: more keeps the middle distance sharp, each one more pass."));
                ImGui::SetNextItemWidth(200.0f);
                if (slider_with_input(tr("Shadow softness"), &panel.effects.shadow_softness, 0.5f, 4.0f, "%.1f", "%.1f"))
                    remember("shadow_softness", std::to_string(panel.effects.shadow_softness));
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("How blurred shadow edges are, in shadow map texels."));
                if (ImGui::Checkbox(tr("Shadow cache (what stays still)"), &panel.effects.cache_far_cascades))
                    remember("shadow_cache", panel.effects.cache_far_cascades ? "1" : "0");
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("%s", tr("The terrain, trees and buildings are drawn into the sun's shadows once and kept, only the strips the view moves into again; trains, cars and moving parts every frame. Video memory: a map a cascade more (64 MB at 4096)."));
                if (ImGui::Checkbox(tr("Sharp shadows in the cab"), &panel.effects.cab_shadows))
                    remember("shadow_cab", panel.effects.cab_shadows ? "1" : "0");
                {
                    // Ray-traced shadows (ray_scene.hpp): only where the GPU has ray queries.
                    ImGui::BeginDisabled(!renderer::ray_queries());
                    if (ImGui::Checkbox(renderer::ray_queries() ? tr("Shadows by rays") : tr("Shadows by rays (this graphics card has no ray tracing)"),
                                        &panel.effects.ray_shadows))
                        remember("shadow_rays", panel.effects.ray_shadows ? "1" : "0");
                    ImGui::EndDisabled();
                }
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("%s", tr("A shadow map of its own around the cab: sharp edges on the desk, one more pass."));
                ImGui::Unindent();
            }

            ImGui::SeparatorText(tr("Lamps"));
            if (ImGui::Checkbox(tr("Every lamp, clustered"), &panel.effects.clustered_lights))
                remember("effect_clusters", panel.effects.clustered_lights ? "1" : "0");
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", tr("Every lamp and headlight near the camera lights the scene, not RTS's nine a ring."));
            // The lamps a point takes at most, the brightest there (testers
            // 2026-12-04: a station of floodlights, 101 ms on an RX 580).
            if (panel.effects.clustered_lights) {
                int lamps = static_cast<int>(panel.effects.lamps_per_cluster);
                ImGui::SetNextItemWidth(200.0f);
                if (ImGui::SliderInt(tr("Lamps a point takes, the brightest (fewer: faster)"), &lamps, 4, 64)) {
                    panel.effects.lamps_per_cluster = static_cast<std::uint32_t>(lamps);
                    remember("lamps_per_cluster", std::to_string(lamps));
                }
            }
            if (panel.effects.clustered_lights) {
                if (ImGui::Checkbox(tr("Signals light the track and their hoods (experimental renderer)"), &panel.effects.signal_lamps))
                    remember("signal_lamps", panel.effects.signal_lamps ? "1" : "0");
            }
            if (ImGui::Checkbox(tr("Signal lamps light up and go out gradually (experimental renderer)"), &panel.effects.gradual_signals))
                remember("gradual_signals", panel.effects.gradual_signals ? "1" : "0");
            if (ImGui::Checkbox(tr("Lamps' light in the air (experimental renderer)"), &panel.effects.lamp_air))
                remember("lamp_air", panel.effects.lamp_air ? "1" : "0");
            if (panel.effects.lamp_air) {
                ImGui::Indent();
                ImGui::SetNextItemWidth(200.0f);
                if (slider_with_input(tr("Strength of the light in the air"), &panel.effects.lamp_air_strength, 0.0f, 4.0f, "%.2f", "%.2f"))
                    remember("lamp_air_strength", std::to_string(panel.effects.lamp_air_strength));
                ImGui::Unindent();
            }
            {
                int lamp_shadows = static_cast<int>(panel.effects.lamp_shadows);
                ImGui::SetNextItemWidth(200.0f);
                if (ImGui::SliderInt(tr("Lamp shadows"), &lamp_shadows, 0, static_cast<int>(renderer::SceneEffects::max_lamp_shadows))) {
                    panel.effects.lamp_shadows = static_cast<std::uint32_t>(lamp_shadows);
                    remember("lamp_shadows", std::to_string(lamp_shadows));
                }
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("%s", tr("Lamps that throw shadows: those lighting the cab (or the view) most, by power, direction and reach, so a floodlight does not shine through the roof. Each is one more pass."));
            }
            ImGui::SetNextItemWidth(200.0f);
            // It picks which lamps light the scene (2026-12-21; it stretched
            // every lamp's Distance before): the label says so.
            if (slider_with_input(tr("Lamps lit within"), &panel.light_range, 0.0f, 3000.0f, panel.light_range < 1.0f ? tr("as RTS") : tr("%.0f m"), "%.0f"))
                remember("light_range", std::to_string(panel.light_range));
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", tr("Only the lamps of objects this near the camera light the scene; each lamp keeps its own reach and its own Distance. 0: as RTS's MaxLightDistance."));
            ImGui::SetNextItemWidth(200.0f);
            if (slider_with_input(tr("Headlight reach"), &panel.headlight_reach, 1.0f, 5.0f, "x%.1f", "%.1f"))
                remember("headlight_reach", std::to_string(panel.headlight_reach));
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", tr("How far the trains' headlights and searchlights reach, as a factor of their .eng; 1 as RTS."));
            if (ImGui::Checkbox(tr("Physical light falloff"), &panel.physical_light))
                remember("light_falloff", panel.physical_light ? "physical" : "rts");
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", tr("Headlights and lamps fall off as 1/distance squared with a soft cone edge; off: the RTS light shapes."));
            ImGui::SetNextItemWidth(200.0f);
            if (slider_with_input(tr("Lamps in daylight"), &panel.effects.lamps_in_daylight, 0.0f, 1.0f, "%.2f", "%.2f"))
                remember("lamps_daylight", std::to_string(panel.effects.lamps_in_daylight));
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", tr("How strong lamps are in full daylight against the night: an eye used to the sun hardly sees a cab lamp. 1: as at night."));

            ImGui::SeparatorText(tr("Sky and surroundings"));
            if (ImGui::Checkbox(tr("Ambient occlusion, GTAO"), &panel.effects.ambient_occlusion))
                remember("effect_ao", panel.effects.ambient_occlusion ? "1" : "0");
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("Darkens the sky light in corners and creases, from the depth of the scene."));
            if (panel.effects.ambient_occlusion) {
                ImGui::Indent();
                ImGui::TextUnformatted(tr("Occlusion quality:"));
                ImGui::SameLine();
                if (ImGui::RadioButton(tr("low (half resolution, several times faster)"), panel.effects.occlusion_low)) {
                    panel.effects.occlusion_low = true;
                    remember("effect_ao_quality", "low");
                }
                ImGui::SameLine();
                if (ImGui::RadioButton(tr("high##occlusion"), !panel.effects.occlusion_low)) {
                    panel.effects.occlusion_low = false;
                    remember("effect_ao_quality", "high");
                }
                ImGui::Unindent();
            }
            {
                // The sky seen by rays (effects/ray_sky): only where the GPU has ray queries.
                ImGui::BeginDisabled(!renderer::ray_queries());
                ImGui::TextUnformatted(renderer::ray_queries() ? tr("The sky's light by rays:") : tr("The sky's light by rays (this graphics card has no ray tracing):"));
                for (const std::uint32_t count : {0u, 1u, 2u, 4u}) {
                    ImGui::SameLine();
                    const char* names[] = {"off##sky_rays", "1 ray a pixel", "2 rays a pixel", "", "4 rays a pixel"};
                    if (ImGui::RadioButton(tr(names[count]), panel.effects.ray_sky == count)) {
                        panel.effects.ray_sky = count;
                        remember("sky_rays", std::to_string(count));
                    }
                }
                if (panel.effects.ray_sky > 0) {
                    ImGui::Indent();
                    ImGui::SetNextItemWidth(220.0f);
                    if (slider_with_input(tr("Sky rays' reach, m"), &panel.effects.ray_sky_reach, 10.0f, 400.0f, "%.0f", "%.0f"))
                        remember("sky_rays_reach", std::to_string(panel.effects.ray_sky_reach));
                    if (ImGui::Checkbox(tr("Denoise the rays (SVGF): even light without grain and blotches"), &panel.effects.ray_sky_denoise))
                        remember("sky_denoise", panel.effects.ray_sky_denoise ? "1" : "0");
                    if (ImGui::Checkbox(tr("Sky rays at half resolution (faster)"), &panel.effects.ray_sky_half))
                        remember("sky_half", panel.effects.ray_sky_half ? "1" : "0");
                    if (ImGui::Checkbox(tr("Light thrown back by rays (lamps, sun, sky)"), &panel.effects.ray_bounce))
                        remember("sky_bounce", panel.effects.ray_bounce ? "1" : "0");
                    if (panel.effects.ray_bounce) {
                        ImGui::SetNextItemWidth(220.0f);
                        if (slider_with_input(tr("Light thrown back's strength"), &panel.effects.ray_bounce_strength, 0.0f, 2.0f, "%.2f", "%.2f"))
                            remember("sky_bounce_strength", std::to_string(panel.effects.ray_bounce_strength));
                        if (ImGui::Checkbox(tr("Light from what is off the screen or hidden (kept in the world)"), &panel.effects.ray_bounce_world))
                            remember("sky_bounce_world", panel.effects.ray_bounce_world ? "1" : "0");
                        if (ImGui::Checkbox(tr("Reflections by rays: on the screen, then through the scene (PBR)"), &panel.effects.ray_reflections))
                            remember("sky_reflect", panel.effects.ray_reflections ? "1" : "0");
                    }
                    ImGui::Unindent();
                }
                ImGui::EndDisabled();
            }
            if (ImGui::Checkbox(tr("Aerial perspective"), &panel.effects.aerial_perspective))
                remember("effect_aerial", panel.effects.aerial_perspective ? "1" : "0");
            if (panel.effects.aerial_perspective) {
                ImGui::Indent();
                ImGui::SetNextItemWidth(200.0f);
                if (slider_with_input(tr("Mist (experimental renderer)"), &panel.effects.mist, 0.0f, 3.0f,
                                      panel.effects.mist <= 0.0f ? tr("no mist") : "x%.2f", "%.2f"))
                    remember("mist", std::to_string(panel.effects.mist));
                ImGui::BeginDisabled(panel.effects.mist <= 0.0f);
                if (ImGui::Checkbox(tr("Morning mist and dew (experimental renderer)"), &panel.effects.ground_mist))
                    remember("ground_mist", panel.effects.ground_mist ? "1" : "0");
                ImGui::EndDisabled();
                ImGui::Unindent();
            }
            // Wet by the physically based light alone.
            ImGui::BeginDisabled(!panel.pbr);
            if (ImGui::Checkbox(tr("Wet surfaces (experimental renderer)"), &panel.effects.wet_surfaces))
                remember("wet_surfaces", panel.effects.wet_surfaces ? "1" : "0");
            if (panel.effects.wet_surfaces) {
                ImGui::Indent();
                if (ImGui::Checkbox(tr("Puddles (experimental renderer)"), &panel.effects.puddles))
                    remember("puddles", panel.effects.puddles ? "1" : "0");
                ImGui::Unindent();
            }
            ImGui::EndDisabled();
            if (ImGui::Checkbox(tr("Temporal anti-aliasing (TAA): smooth edges, wires and foliage from frame to frame, over the MSAA (HDR)"),
                                &panel.effects.temporal_aa))
                remember("effect_taa", panel.effects.temporal_aa ? "1" : "0");
            if (panel.effects.temporal_aa) {
                ImGui::Indent();
                const char* views[] = {tr("TAA shows: the result"), tr("TAA shows: the motion (red, green), the trains (blue)"),
                                       tr("TAA shows: the depth it reads (trains blue)"), tr("TAA shows: the history alone"),
                                       tr("TAA shows: the history let go (white)")};
                ImGui::SetNextItemWidth(420.0f);
                ImGui::Combo("##taa_view", &panel.taa_view, views, 5);
                const char* scales[] = {tr("Render resolution: 100 % (no upscaling)"), tr("Render resolution: 77 % (TAAU)"),
                                        tr("Render resolution: 67 % (TAAU)"), tr("Render resolution: 58 % (TAAU)"),
                                        tr("Render resolution: 50 % (TAAU)")};
                ImGui::SetNextItemWidth(420.0f);
                if (ImGui::Combo("##taa_scale", &panel.taa_scale, scales, 5)) remember("effect_taa_scale", std::to_string(panel.taa_scale));
                ImGui::Unindent();
            }
            if (ui::wrapped_checkbox(tr("Thin wires without ripple: no thinner than a pixel, as faint as they are thin (not as in RTS)"),
                                     &panel.effects.thin_wires))
                remember("thin_wires", panel.effects.thin_wires ? "1" : "0");
            {
                const char* modes[] = {tr("NVIDIA DLSS: off"), tr("NVIDIA DLSS: DLAA (full resolution)"),
                                       tr("NVIDIA DLSS: Quality (67 %)"), tr("NVIDIA DLSS: Balanced (58 %)"),
                                       tr("NVIDIA DLSS: Performance (50 %)"), tr("NVIDIA DLSS: Ultra Performance (33 %)")};
                ImGui::SetNextItemWidth(320.0f);
                if (ImGui::Combo(tr("instead of TAA (RTX video cards; HDR)"), &panel.dlss_mode, modes, 6)) {
                    remember("effect_dlss", std::to_string(panel.dlss_mode));
                    panel.dlss_failures = 0; // another try
                }
            }
            if (panel.dlss_mode != 0 && !panel.dlss_error.empty()) {
                ImGui::Indent();
                ImGui::TextWrapped(tr("DLSS is not available: %s"), panel.dlss_error.c_str());
                ImGui::Unindent();
            }
            {
                const char* modes[] = {tr("FSR: off"),
                                       tr("FSR 1: Quality (67 %)"), tr("FSR 1: Balanced (58 %)"),
                                       tr("FSR 1: Performance (50 %)"), tr("FSR 1: Ultra Performance (33 %)"),
                                       tr("FSR 2: Quality (67 %)"), tr("FSR 2: Balanced (58 %)"),
                                       tr("FSR 2: Performance (50 %)"), tr("FSR 2: Ultra Performance (33 %)"),
                                       tr("FSR 3: Quality (67 %)"), tr("FSR 3: Balanced (58 %)"),
                                       tr("FSR 3: Performance (50 %)"), tr("FSR 3: Ultra Performance (33 %)")};
                ImGui::SetNextItemWidth(320.0f);
                if (ImGui::Combo(tr("FSR: Vulkan or Direct3D 12 (HDR renderer)"), &panel.fsr_mode, modes,
                                 static_cast<int>(std::size(modes)))) {
                    remember("effect_fsr", std::to_string(panel.fsr_mode));
                    // FSR reads the tone curve's HDR frame: choosing it turns
                    // the experimental path on rather than doing nothing.
                    if (panel.fsr_mode != 0 && panel.experimental_supported &&
                        renderer.shading_path() != renderer::ShadingPath::experimental)
                        renderer.set_shading_path(renderer::ShadingPath::experimental);
                }
                if (panel.fsr_mode != 0 && !panel.experimental_supported)
                    disabled_note(tr("FSR needs the experimental renderer: choose Vulkan or Direct3D 12 (Graphics API)."));
                if (panel.fsr_mode >= 5)
                    disabled_note(tr("FSR 2 and 3 are temporal: the scene is drawn smaller and the history upscales it."));
                if (panel.fsr_mode >= 9) {
                    ImGui::Indent();
                    if (ImGui::Checkbox(tr("Frame generation: a picture made between two drawn ones"), &panel.fsr_frame_generation))
                        remember("effect_fsr_fg", panel.fsr_frame_generation ? "1" : "0");
                    if (panel.fsr_frame_generation)
                        disabled_note(tr("Each drawn frame is presented with one made from the two around it; the simulation and the camera advance every other display frame. Off when capturing or in the editors."));
                    ImGui::Unindent();
                }
            }
            if (ImGui::Checkbox(tr("Bloom: light spreads round lamps, signals and the sun (HDR)"), &panel.effects.bloom))
                remember("effect_bloom", panel.effects.bloom ? "1" : "0");
            if (panel.effects.bloom) {
                ImGui::Indent();
                ImGui::SetNextItemWidth(200.0f);
                if (slider_with_input(tr("Bloom strength"), &panel.effects.bloom_strength, 0.0f, 3.0f, "%.2f", "%.2f"))
                    remember("bloom_strength", std::to_string(panel.effects.bloom_strength));
                if (ImGui::Checkbox(tr("At night from the textures' brightest too (lamps' bulbs, lit windows, signs)"),
                                    &panel.effects.bloom_textures))
                    remember("bloom_textures", panel.effects.bloom_textures ? "1" : "0");
                ImGui::Unindent();
            }
            if (ImGui::Checkbox(tr("Light shafts: the sun's beams in the air through trees, windows and clouds (HDR, not as in RTS)"),
                                &panel.effects.light_shafts))
                remember("effect_shafts", panel.effects.light_shafts ? "1" : "0");
            if (panel.effects.light_shafts) {
                ImGui::Indent();
                ImGui::SetNextItemWidth(200.0f);
                if (slider_with_input(tr("Light shafts' strength"), &panel.effects.light_shafts_strength, 0.0f, 4.0f, "%.2f", "%.2f"))
                    remember("shafts_strength", std::to_string(panel.effects.light_shafts_strength));
                disabled_note(tr("(the dust in the air: stronger in haze and fog, and in the cab, where a beam through a window shows)"));
                if (!panel.effects.shadows) disabled_note(tr("(they need the sun shadows on)"));
                ImGui::Unindent();
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", tr("Distance haze thinning with height and brighter towards the sun, instead of RTS's linear fog."));
            ImGui::SetNextItemWidth(200.0f);
            if (slider_with_input(tr("Night sky light"), &panel.night_ambient, 0.5f, 8.0f, "%.2f", "%.2f", ImGuiSliderFlags_Logarithmic))
                remember("night_ambient", std::to_string(panel.night_ambient));
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", tr("The environment's ambient light at night, as a factor: the unlit surroundings brighter, the lamps as they are. No effect by day."));
            ImGui::SetNextItemWidth(200.0f);
            if (slider_with_input(tr("Ground bounce"), &panel.effects.ground_bounce, 0.0f, 0.5f, "%.2f", "%.2f"))
                remember("ground_bounce", std::to_string(panel.effects.ground_bounce));
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", tr("Light the sunlit ground throws back onto bogies and the underframe, as the ground's reflectance (ballast and grass about 0.2). 0: none."));
            ImGui::SetNextItemWidth(200.0f);
            if (slider_with_input(tr("Light in the cab by day"), &panel.effects.indoor_light, 0.0f, 1.0f, "%.2f", "%.2f"))
                remember("indoor_light", std::to_string(panel.effects.indoor_light));
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("The sun through the windows and the sky's light thrown about the cab or salon you are in, which the shadows alone leave dark. 0: none."));
            if (ImGui::Checkbox(tr("A lamp throws no shadow of its own model"), &panel.lamp_own_model))
                remember("lamp_own_model", panel.lamp_own_model ? "1" : "0");
            ImGui::EndDisabled();
        }

        if (panel.tab == PanelState::Tab::general) {
            ImGui::SeparatorText(tr("Sound"));
            if (panel.sound) {
                float volume = panel.sound->volume();
                ImGui::SetNextItemWidth(220.0f);
                if (slider_with_input(tr("Overall sound volume"), &volume, 0.0f, 1.0f, "%.2f", "%.2f")) {
                    panel.sound->set_volume(volume);
                    remember("volume", std::to_string(volume)); // the next run starts with it
                }
                ImGui::TextDisabled(tr("%zu voices, %zu heard"), panel.sound->active_voices(), panel.sound->audible_voices());
                // The mixer: each kind of sound's volume under the overall one.
                if (ImGui::TreeNodeEx(tr("Mixer: the volume of each kind of sound"), ImGuiTreeNodeFlags_DefaultOpen)) {
                    draw_sound_mixer(panel.sound, false, 220.0f);
                    ImGui::TreePop();
                }
                int quiet = static_cast<int>(background_sound());
                const char* choices[] = {tr("plays as in front"), tr("quieter"), tr("silent")};
                ImGui::SetNextItemWidth(220.0f);
                if (ImGui::Combo(tr("Sound in the background (minimised or behind another window)"), &quiet, choices, 3)) {
                    set_background_sound(static_cast<BackgroundSound>(quiet));
                    remember("background_sound", background_sound_key(background_sound()));
                }
                draw_sound_extras();
            } else {
                disabled_note(tr("Sound: off"));
            }
        }

        if (panel.tab == PanelState::Tab::general) {
            ImGui::SeparatorText(tr("Time and weather"));
            draw_clock(clock, time_of_day_applies, scene.networked());
        }

        if (panel.tab == PanelState::Tab::world) {
            if (developer_mode()) ImGui::Text(tr("Camera: %s"), camera.fly ? "fly" : "orbit");
            scene.draw_overlay(camera);
            if (developer_mode()) {
                if (ImGui::Button(tr("Save debug view (Ctrl+F6)"))) panel.save_view = true;
                if (!panel.save_status.empty()) ImGui::TextWrapped("%s", panel.save_status.c_str());
            }
        } else {
            draw_scene_unseen(scene, camera);
        }

        if (panel.tab == PanelState::Tab::performance) {
            const auto& stages = panel.stats.stage_ms();
            double cpu = 0.0;
            for (std::size_t i = 0; i < frame_stage_count; ++i) {
                // "wait" is idle time, not work.
                if (static_cast<FrameStage>(i) != FrameStage::wait) cpu += stages[i];
                ImGui::Text("%-7s %6.2f ms", frame_stage_names[i], stages[i]);
            }
            ImGui::Text(tr("CPU work %5.2f ms (without wait)"), cpu);
            if (panel.gpu_timing) {
                // Each pass's GPU time, coloured by its share of the GPU's frame.
                const double frame = panel.stats.gpu_frame_ms();
                ImGui::Text(tr("GPU frame %5.2f ms (the first pass's start to the last one's end)"), frame);
                if (ImGui::BeginTable("##gpu_passes", 2, ImGuiTableFlags_SizingFixedFit)) {
                    for (std::size_t i = 0; i < renderer::gpu_pass_count; ++i) {
                        if (!panel.stats.gpu_seen()[i]) continue;
                        const double ms = panel.stats.gpu_pass_ms()[i];
                        const double share = frame > 0.0 ? ms / frame : 0.0;
                        const ImVec4 colour = share >= 0.4   ? ImVec4{1.00f, 0.40f, 0.32f, 1.0f}
                                              : share >= 0.2 ? ImVec4{1.00f, 0.64f, 0.28f, 1.0f}
                                              : share >= 0.1 ? ImVec4{0.92f, 0.84f, 0.36f, 1.0f}
                                                             : ImGui::GetStyleColorVec4(ImGuiCol_Text);
                        ImGui::TableNextRow();
                        ImGui::TableNextColumn();
                        ImGui::TextUnformatted(tr(renderer::gpu_pass_name(static_cast<renderer::GpuPass>(i))));
                        ImGui::TableNextColumn();
                        ImGui::TextColored(colour, "%6.2f ms  %3.0f %%", ms, share * 100.0);
                    }
                    ImGui::EndTable();
                }
            } else {
                disabled_note(tr("GPU pass: no timestamp queries on this device"));
            }
            const auto gpu = renderer.stats();
            ImGui::Text(tr("GPU: %zu textures, %zu retired waiting, frame %llu done"), gpu.cached_textures, gpu.retired_pending,
                        static_cast<unsigned long long>(gpu.completed_frame));
            ImGui::Text(tr("Textures on the GPU: %.0f MB, the trains' %.0f MB, uncompressed %.0f MB"),
                        static_cast<double>(gpu.texture_bytes) / 1048576.0, static_cast<double>(gpu.train_texture_bytes) / 1048576.0,
                        static_cast<double>(gpu.rgba8_texture_bytes) / 1048576.0);
            // The card's memory as Windows counts it (renderer/video_memory.hpp).
            if (const auto memory = panel.video_memory; memory.known) {
                ImGui::Text(tr("Video memory: %.0f MB of the %.0f MB Windows lets the game keep (the card has %.0f MB), %.0f MB in shared memory"),
                            static_cast<double>(memory.usage) / 1048576.0, static_cast<double>(memory.budget) / 1048576.0,
                            static_cast<double>(memory.total) / 1048576.0, static_cast<double>(memory.shared_usage) / 1048576.0);
                if (memory.over_budget()) {
                    ImGui::TextColored(ImVec4{1.0f, 0.45f, 0.35f, 1.0f}, "%s",
                                       tr("Video memory over its budget: part of it is moved to system memory and the frame slows down many "
                                          "times. Lower the shadows' quality, the lamp shadows or the anti-aliasing."));
                }
            }
            ImGui::Text(tr("Models: %zu instances, %zu primitives, %zu draw calls"), gpu.instances, gpu.primitives, gpu.draw_calls);
            ImGui::Text(tr("Commands in the main pass: %zu"), gpu.draw_commands);
            ImGui::BeginDisabled(!renderer.multi_draw_supported());
            const auto multi_label = std::string(tr("Multi-draw indirect: a model's parts with one texture in one call"))
                + (renderer.multi_draw_supported() ? "" : std::string(tr(" (not on this device)")));
            if (ImGui::Checkbox(multi_label.c_str(), &panel.multi_draw)) remember("multi_draw", panel.multi_draw ? "1" : "0");
            ImGui::EndDisabled();
            if (ImGui::Checkbox(tr("Parallel recording"), &panel.parallel_recording))
                remember("parallel_recording", panel.parallel_recording ? "1" : "0");
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", tr("The shadow cascades and the depth pre-pass are recorded on worker threads while the main pass is."));
        }

        ImGui::PopTextWrapPos();
        ImGui::End();
        settings_look.reset();

        // The HDR calibration (its patterns drawn under the panels).
        if (panel.hdr_calibration > 0 && renderer::hdr_output()) {
            const auto* viewport = ImGui::GetMainViewport();
            ImGui::SetNextWindowPos({viewport->WorkPos.x + viewport->WorkSize.x * 0.5f, viewport->WorkPos.y + viewport->WorkSize.y - 20.0f},
                                    ImGuiCond_Always, {0.5f, 1.0f});
            ImGui::SetNextWindowSize({620.0f, 0.0f}, ImGuiCond_Always);
            // Opaque: the pattern's thousands of nits through a translucent
            // window bleached it white.
            ImGui::SetNextWindowBgAlpha(1.0f);
            bool open = true;
            if (ImGui::Begin(tr("HDR calibration"), &open, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize)) {
                if (panel.hdr_calibration == 1) {
                    ImGui::TextWrapped("%s", tr("Step 1 of 2: the monitor's peak. Move the slider until the square in the middle just disappears into the bright field around it."));
                    ImGui::SetNextItemWidth(380.0f);
                    if (slider_with_input(tr("Monitor peak"), &renderer::hdr_peak(), 200.0f, 4000.0f, tr("%.0f nits"), "%.0f", ImGuiSliderFlags_Logarithmic))
                        remember("hdr_peak", std::to_string(renderer::hdr_peak()));
                    if (ImGui::Button(tr("Next"))) panel.hdr_calibration = 2;
                } else {
                    ImGui::TextWrapped("%s", tr("Step 2 of 2: the white. The top bar is an ordinary white (the panels, a white wall), the bottom the brightest highlights. Choose a white comfortable to look at, so that the greys between are all told apart; 150 .. 250 nits in a lit room."));
                    ImGui::SetNextItemWidth(380.0f);
                    if (slider_with_input(tr("Paper white"), &renderer::hdr_paper_white(), 80.0f, 600.0f, tr("%.0f nits"), "%.0f"))
                        remember("hdr_paper_white", std::to_string(renderer::hdr_paper_white()));
                    if (ImGui::Button(tr("Back"))) panel.hdr_calibration = 1;
                    ImGui::SameLine();
                    if (ImGui::Button(tr("Done"))) panel.hdr_calibration = 0;
                }
            }
            ImGui::End();
            if (!open) panel.hdr_calibration = 0;
        }

    }

public:
    void render(const WGPURenderPassEncoder pass) const { ImGui_ImplWGPU_RenderDrawData(ImGui::GetDrawData(), pass); }

private:
    // The scene's own windows (the train, Track control) and its HUD stay
    // whatever the panel shows; its lines for the panel go to a region no
    // one sees (the Controls tab, the Scene section folded).
    // The start's loading screen over the whole window. The scene is drawn
    // under it all the same: its models and textures go to the GPU and its
    // pipelines are made meanwhile. With the route's picture (its load.ace,
    // as RTS shows it) the picture fills it and the loading is a dark strip
    // at the bottom (the testers' choice, 2026-12-12); without one, the
    // texts and the bar in the middle of the dark.
    static void draw_loading_screen(const SceneLoading& loading, const LoadingPicture* picture) {
        // Over the game's picture (the window, or the map editor's panel).
        const auto view = ui::game_view();
        const auto display = view.size;
        auto* list = ui::game_foreground();
        list->AddRectFilled(view.pos, view.bottom_right(), IM_COL32(22, 24, 29, 255));
        ImFont* normal = ImGui::GetFont();
        const float normal_size = ImGui::GetFontSize();
        ImFont* big = title_font() ? title_font() : normal;
        const float big_size = title_font() ? title_font()->FontSize : normal_size * 2.0f;
        ImFont* medium = large_font() ? large_font() : normal;
        const float medium_size = large_font() ? large_font()->FontSize : normal_size * 1.3f;
        constexpr ImU32 heading_colour = IM_COL32(230, 235, 242, 255);
        constexpr ImU32 title_colour = IM_COL32(200, 206, 216, 255);
        constexpr ImU32 stage_colour = IM_COL32(140, 148, 163, 255);
        const char* heading = tr("Loading");
        const char* title = loading.title.empty() ? nullptr : loading.title.c_str();
        const char* stage = loading.stage && *loading.stage ? tr(loading.stage) : nullptr;
        const float share = std::clamp(loading.progress, 0.0f, 1.0f);
        const auto bar = [&](const ImVec2 from, const float width) {
            const ImVec2 to{from.x + width, from.y + 10.0f};
            list->AddRectFilled(from, to, IM_COL32(43, 48, 59, 255), 5.0f);
            if (share > 0.0f) list->AddRectFilled(from, {from.x + width * share, to.y}, IM_COL32(92, 148, 230, 255), 5.0f);
        };
        if (picture) {
            draw_picture(*picture, loading_picture_alpha);
            const float side = (std::max)(24.0f, display.x * 0.042f);
            const float width = (std::max)(display.x - 2.0f * side, 1.0f);
            // From the bottom up: the stage and the share under the bar,
            // "Loading" and the title over it (the title on lines of its own
            // when the two do not fit one).
            char percent[16] = "";
            if (share > 0.0f) std::snprintf(percent, sizeof percent, "%d %%", static_cast<int>(share * 100.0f + 0.5f));
            const float percent_width = normal->CalcTextSizeA(normal_size, FLT_MAX, 0.0f, percent).x;
            const float stage_wrap = (std::max)(width - percent_width - 24.0f, 1.0f);
            const float stage_height = stage ? normal->CalcTextSizeA(normal_size, FLT_MAX, stage_wrap, stage).y : normal_size;
            const float stage_y = display.y - (std::max)(24.0f, display.y * 0.04f) - stage_height;
            const float bar_y = stage_y - 12.0f - 10.0f;
            const float heading_width = big->CalcTextSizeA(big_size, FLT_MAX, 0.0f, heading).x;
            constexpr float gap = 28.0f;
            const float title_width = title ? medium->CalcTextSizeA(medium_size, FLT_MAX, 0.0f, title).x : 0.0f;
            const bool one_line = !title || heading_width + gap + title_width <= width;
            const float title_height = title && !one_line ? medium->CalcTextSizeA(medium_size, FLT_MAX, width, title).y : 0.0f;
            const float title_y = bar_y - 18.0f - title_height;
            const float heading_y = (one_line ? bar_y - 18.0f : title_y - 6.0f) - big_size;
            // The strip: clear above, dark from a little over "Loading" down.
            constexpr ImU32 clear = IM_COL32(12, 13, 16, 0), dark = IM_COL32(12, 13, 16, 225);
            const float solid = heading_y - 24.0f;
            list->AddRectFilledMultiColor(view.offset(0.0f, solid - 120.0f), view.offset(display.x, solid), clear, clear, dark, dark);
            list->AddRectFilled(view.offset(0.0f, solid), view.bottom_right(), dark);
            list->AddText(big, big_size, view.offset(side, heading_y), heading_colour, heading);
            if (title && one_line)
                list->AddText(medium, medium_size, view.offset(side + heading_width + gap, heading_y + (big_size - medium_size) * 0.75f), title_colour, title);
            else if (title)
                list->AddText(medium, medium_size, view.offset(side, title_y), title_colour, title, nullptr, width);
            bar(view.offset(side, bar_y), width);
            if (stage) list->AddText(normal, normal_size, view.offset(side, stage_y), stage_colour, stage, nullptr, stage_wrap);
            if (*percent) list->AddText(normal, normal_size, view.offset(side + width - percent_width, stage_y), stage_colour, percent);
            return;
        }
        const auto centred = [&](ImFont* font, const float size, const float y, const ImU32 colour, const char* text) {
            const auto extent = font->CalcTextSizeA(size, FLT_MAX, 0.0f, text);
            list->AddText(font, size, view.offset((display.x - extent.x) * 0.5f, y), colour, text);
        };
        const float middle = display.y * 0.5f;
        centred(big, big_size, middle - big_size - 48.0f, heading_colour, heading);
        if (title) centred(medium, medium_size, middle - 36.0f, title_colour, title);
        const float width = (std::min)(display.x * 0.5f, 640.0f);
        bar(view.offset((display.x - width) * 0.5f, middle + 4.0f), width);
        if (stage) centred(normal, normal_size, middle + 4.0f + 10.0f + 14.0f, stage_colour, stage);
    }

    // The frame rate in the screen's top right corner (the panel's "FPS on
    // screen"), whether the panel shows or not.
    static void draw_fps_counter(const PanelState& panel) {
        if (!panel.benchmark_note.empty()) {
            // The benchmark's course, at the top in the middle.
            const char* note = panel.benchmark_note.c_str();
            auto* list = ui::game_foreground();
            const auto view = ui::game_view();
            // Wrapped to the picture (a narrow window: more lines).
            const float wrap = (std::max)((std::min)(view.size.x - 48.0f, 900.0f), 120.0f);
            const auto size = ImGui::CalcTextSize(note, nullptr, false, wrap);
            const ImVec2 at = view.offset((view.size.x - size.x) * 0.5f, 8.0f);
            list->AddRectFilled({at.x - 8.0f, at.y - 4.0f}, {at.x + size.x + 8.0f, at.y + size.y + 4.0f}, 0xb0000000u, 3.0f);
            list->AddText(ImGui::GetFont(), ImGui::GetFontSize(), at, 0xff80e0ffu, note, nullptr, wrap);
        }
        if (!panel.fps_counter) return;
        char text[160];
        // The map editor: the game picture's rate, not its windows'.
        const double fps = panel.game_fps > 0.0 ? panel.game_fps : panel.stats.fps();
        const double ms = panel.game_fps > 0.0 ? 1000.0 / panel.game_fps : panel.stats.average_ms();
        // In the background the frames are held to 30 (a screenshot tool or
        // another window in front): said, not taken for a slowdown.
        if (panel.background)
            std::snprintf(text, sizeof text, "%.0f FPS  %.1f ms  %s", fps, ms, trf("(in the background: at most %d)", background_fps_limit).c_str());
        else
            std::snprintf(text, sizeof text, "%.0f FPS  %.1f ms", fps, ms);
        auto* list = ui::game_foreground();
        const auto size = ImGui::CalcTextSize(text);
        const auto view = ui::game_view();
        const ImVec2 at = view.offset(view.size.x - size.x - 12.0f, 8.0f);
        list->AddRectFilled({at.x - 6.0f, at.y - 3.0f}, {at.x + size.x + 6.0f, at.y + size.y + 3.0f}, 0x90000000u, 3.0f);
        list->AddText(at, 0xff80ff80u, text);
    }

    // The mouse lock's dot in the screen's middle: what a click works.
    static void draw_lock_dot(const PanelState& panel) {
        if (!panel.mouse_locked) return;
        const ImVec2 at = ui::game_view().at(0.5f, 0.5f);
        const float radius = (std::max)(2.0f, ImGui::GetFontSize() * 0.12f);
        auto* list = ui::game_foreground();
        list->AddCircleFilled(at, radius + 1.25f, IM_COL32(0, 0, 0, 150));
        list->AddCircleFilled(at, radius, IM_COL32(255, 255, 255, 235));
    }

    // A few seconds after the side button or Caps Lock: the lock on or off, and how to
    // switch it back.
    static void draw_lock_note(const PanelState& panel) {
        if (ImGui::GetTime() >= panel.lock_note_until) return;
        const char* text = !mouse_lock()     ? tr("Mouse lock off (the side button or Caps Lock: on)")
                           : panels_shown() ? tr("Mouse lock on: in force once the panel (Shift+Esc) is hidden")
                                            : tr("Mouse lock on: the view turns with the mouse, a click works what the dot is on (the side button or Caps Lock: off)");
        const auto view = ui::game_view();
        const auto size = ImGui::CalcTextSize(text);
        auto* list = ui::game_foreground();
        const ImVec2 at = view.offset((view.size.x - size.x) * 0.5f, view.size.y * 0.18f);
        list->AddRectFilled({at.x - 10.0f, at.y - 6.0f}, {at.x + size.x + 10.0f, at.y + size.y + 6.0f}, 0xb0000000u, 4.0f);
        list->AddText(at, 0xffe0e0e0u, text);
    }

    // The textures made smaller for want of video memory: a few seconds'
    // note under the screen's top, wrapped to the picture.
    static void draw_memory_note(const PanelState& panel) {
        if (panel.memory_note.empty() || ImGui::GetTime() >= panel.memory_note_until) return;
        const char* text = panel.memory_note.c_str();
        const auto view = ui::game_view();
        const float wrap = (std::max)((std::min)(view.size.x - 48.0f, 760.0f), 120.0f);
        const auto size = ImGui::CalcTextSize(text, nullptr, false, wrap);
        auto* list = ui::game_foreground();
        const ImVec2 at = view.offset((view.size.x - size.x) * 0.5f, view.size.y * 0.24f);
        list->AddRectFilled({at.x - 10.0f, at.y - 6.0f}, {at.x + size.x + 10.0f, at.y + size.y + 6.0f}, 0xc0000000u, 4.0f);
        list->AddText(ImGui::GetFont(), ImGui::GetFontSize(), at, 0xff60c0ffu, text, nullptr, wrap);
    }

    // RTS's clock (0x408574): the world's time as H:MM:SS (0x45CA30) in the
    // top right corner, white, with " x60" while time runs faster, which
    // shows it as well; below the FPS counter when that is on.
    static void draw_world_clock(const PanelState& panel, const ClockControls& clock) {
        const float faster = clock.speed * static_cast<float>(clock.pace);
        if (!panel.show_clock && faster <= 1.0f && clock.shown_for <= 0.0f) return;
        const auto seconds = static_cast<long long>(clock.time_of_day) % 86400;
        char text[48];
        int length = std::snprintf(text, sizeof text, "%lld:%02lld:%02lld", seconds / 3600, seconds % 3600 / 60, seconds % 60);
        if (faster > 1.0f && length > 0) length += std::snprintf(text + length, sizeof text - static_cast<std::size_t>(length), " x%.0f", faster);
        // The PC has no time for so many steps: as fast as it goes.
        if (clock.pace > 1 && clock.reached < 0.9 * clock.pace && length > 0)
            std::snprintf(text + length, sizeof text - static_cast<std::size_t>(length), " (x%.0f)", clock.reached * clock.speed);
        auto* list = ui::game_foreground();
        const auto size = ImGui::CalcTextSize(text);
        const auto view = ui::game_view();
        const float top = panel.fps_counter ? 8.0f + size.y + 12.0f : 8.0f;
        const ImVec2 at = view.offset(view.size.x - size.x - 12.0f, top);
        list->AddRectFilled({at.x - 6.0f, at.y - 3.0f}, {at.x + size.x + 6.0f, at.y + size.y + 3.0f}, 0x90000000u, 3.0f);
        list->AddText(at, 0xffffffffu, text);
    }

    static void draw_scene_unseen(const ViewerScene& scene, const ViewerCamera& camera) {
        // The scene's lines for the panel go nowhere (its own windows and
        // HUD as ever): clipped to an empty rectangle off the screen. Drawn
        // into the 1 x 1 child alone, its first pixel showed: a white dot
        // at the panel's end, or with the panel hidden at the screen's
        // top-left corner (testers, 2026-11-14).
        ImGui::BeginChild("##scene_unseen", {1.0f, 1.0f}, ImGuiChildFlags_None,
                          ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoBackground);
        ImGui::PushClipRect({-16.0f, -16.0f}, {-16.0f, -16.0f}, false);
        scene.draw_overlay(camera);
        ImGui::PopClipRect();
        ImGui::EndChild();
    }

    static void draw_clock(ClockControls& clock, const bool time_of_day_applies, const bool networked) {
        // A network game: the server sets them; shown, not changed here.
        if (networked) ImGui::TextWrapped("%s", tr("In a network game the server sets the time, its speed, the season and the weather."));
        ImGui::BeginDisabled(networked);
        auto hours = static_cast<float>(clock.time_of_day / 3600.0);
        const auto seconds = static_cast<int>(clock.time_of_day);
        ImGui::Text(tr("Time %02d:%02d:%02d"), seconds / 3600, seconds / 60 % 60, seconds % 60);
        if (!time_of_day_applies) {
            ImGui::SameLine();
            ImGui::TextUnformatted(tr("(no environment: fixed light)"));
        }
        if (ImGui::SliderFloat("##time", &hours, 0.0f, 24.0f, "%.2f h")) clock.time_of_day = hours * 3600.0;

        ImGui::TextUnformatted(tr("Speed:"));
        for (const float speed : {0.0f, 1.0f, 60.0f, 600.0f, 3600.0f}) {
            ImGui::SameLine();
            const auto label = speed == 0.0f ? std::string(tr("pause")) : "x" + std::to_string(static_cast<int>(speed));
            if (ImGui::RadioButton(label.c_str(), clock.speed == speed)) clock.speed = speed;
        }
        ImGui::SliderInt(tr("The whole game faster, times (in a scenario Ctrl+ +/-)"), &clock.pace, 1, game_pace_limit, "x%d", ImGuiSliderFlags_AlwaysClamp);

        const char* seasons[] = {tr("Spring"), tr("Summer"), tr("Autumn"), tr("Winter")};
        ImGui::Combo(tr("Season"), &clock.season, seasons, 4);
        // Order of the RTS weather variable: clear, snow, rain; then openRTS's thunderstorm.
        const char* weathers[] = {tr("Clear"), tr("Snow"), tr("Rain"), tr("Thunderstorm")};
        auto& cycle = weather_cycle();
        ImGui::BeginDisabled(cycle.settings.dynamic);
        ImGui::Combo(tr("Weather"), &clock.weather, weathers, 4);
        ImGui::EndDisabled();
        if (cycle.settings.dynamic) {
            ImGui::SameLine();
            disabled_note(tr("(the dynamic weather began from it)"));
        }
        draw_dynamic_weather(clock.season);
        ImGui::EndDisabled();
        if (clock.weather == 3 || (cycle.settings.dynamic && cycle.settings.by_season ? clock.season != 3 : cycle.settings.dynamic && cycle.settings.climate.storms > 0.0f)) {
            if (ImGui::SliderFloat(tr("Lightning strikes a minute"), &renderer::lightning_rate(), 0.0f, 30.0f, "%.0f"))
                remember("lightning_rate", std::to_string(renderer::lightning_rate()));
            if (ImGui::SliderFloat(tr("Lightning brightness"), &renderer::lightning_brightness(), 0.0f, 3.0f, "%.1f"))
                remember("lightning_brightness", std::to_string(renderer::lightning_brightness()));
            if (ImGui::SliderFloat(tr("Thunder volume"), &thunder_volume(), 0.0f, 2.0f, "%.1f"))
                remember("thunder_volume", std::to_string(thunder_volume()));
            // A strike to try the light and the thunder at a distance.
            static float test_distance = 2000.0f;
            ImGui::SliderFloat(tr("Test lightning distance, m"), &test_distance, 100.0f, 12000.0f, "%.0f", ImGuiSliderFlags_Logarithmic);
            if (ImGui::Button(tr("Strike lightning ahead"))) renderer::lightning_test_request() = test_distance;
            if (clock.speed <= 0.0f || clock.speed > 16.0f) {
                ImGui::SameLine();
                disabled_note(tr("(no lightning while the clock stands or runs faster than x16)"));
            }
        }
    }

    // The dynamic weather (weather_cycle.hpp, docs/weather.md): on or off,
    // what it is now and what comes, its climate (the season's or the
    // sliders'), how long a weather lasts and turns, and a change by hand.
    static void draw_dynamic_weather(const int season) {
        auto& cycle = weather_cycle();
        auto& s = cycle.settings;
        if (ImGui::Checkbox(tr("Dynamic weather (openRTS)"), &s.dynamic)) remember("weather_dynamic", s.dynamic ? "1" : "0");
        ImGui::SameLine();
        disabled_note(tr(s.dynamic ? "(clouds, rain or snow and thunderstorms change by themselves; not in network games, where the server's weather stands)"
                                               : "(off: the weather chosen stays, as in RTS)"));
        if (!s.dynamic) return;
        if (cycle.shown_valid) {
            const auto& m = cycle.shown;
            ImGui::Text(tr("Now: clouds %.0f %%, %s %.0f %%, thunderstorm %.0f %%"), m.cloud * 100.0f, m.snow ? tr("snow") : tr("rain"),
                        m.precipitation * 100.0f, m.storm * 100.0f);
            if (const auto next = cycle.next_change()) {
                ImGui::SameLine();
                ImGui::TextDisabled(tr("(the next weather begins to come in %.0f game minutes)"), *next / 60.0);
            } else if (cycle.forced) {
                ImGui::SameLine();
                disabled_note(tr("(changed by hand: it holds a spell, then the weather goes on by itself)"));
            }
        }
        if (ImGui::Checkbox(tr("By the season##weather"), &s.by_season)) remember("weather_by_season", s.by_season ? "1" : "0");
        ImGui::SameLine();
        disabled_note(tr(s.by_season ? "(winter overcast with snow; spring and autumn rainy; summer clearer, with thunderstorms)"
                                                 : "(the climate below)"));
        ImGui::BeginDisabled(s.by_season);
        float cloudiness = s.climate.cloudiness * 100.0f, wet = s.climate.wet * 100.0f, storms = s.climate.storms * 100.0f;
        ImGui::SetNextItemWidth(220.0f);
        if (ImGui::SliderFloat(tr("Usual cloud cover"), &cloudiness, 0.0f, 100.0f, "%.0f %%")) {
            s.climate.cloudiness = cloudiness / 100.0f;
            remember("weather_cloudiness", std::to_string(s.climate.cloudiness));
        }
        ImGui::SetNextItemWidth(220.0f);
        if (ImGui::SliderFloat(tr("Spells with rain or snow"), &wet, 0.0f, 100.0f, "%.0f %%")) {
            s.climate.wet = wet / 100.0f;
            remember("weather_wet", std::to_string(s.climate.wet));
        }
        ImGui::SetNextItemWidth(220.0f);
        if (ImGui::SliderFloat(tr("Thunderstorms among the rains"), &storms, 0.0f, 100.0f, "%.0f %%")) {
            s.climate.storms = storms / 100.0f;
            remember("weather_storms", std::to_string(s.climate.storms));
        }
        ImGui::EndDisabled();
        ImGui::SetNextItemWidth(220.0f);
        if (ImGui::SliderFloat(tr("A weather lasts, game minutes"), &s.spell_minutes, 10.0f, 240.0f, "%.0f"))
            remember("weather_spell", std::to_string(s.spell_minutes));
        ImGui::SetNextItemWidth(220.0f);
        if (ImGui::SliderFloat(tr("Turns into the next over, game minutes"), &s.change_minutes, 1.0f, 60.0f, "%.0f"))
            remember("weather_change", std::to_string(s.change_minutes));
        disabled_note(tr("(at most half a weather's time; the clock's x60 runs it 60 times as fast)"));
        // A change by hand: to it over a change, held a spell.
        const bool winter = season == static_cast<int>(renderer::rts::Season::winter);
        ImGui::TextUnformatted(tr("Change now to:"));
        const auto button = [&](const char* label, const WeatherMix& mix) {
            ImGui::SameLine();
            if (ImGui::SmallButton(label)) cycle.force(mix);
        };
        button(tr("clear##now"), {.cloud = 0.15f, .precipitation = 0.0f, .storm = 0.0f, .snow = winter});
        button(tr("cloudy##now"), {.cloud = 0.8f, .precipitation = 0.0f, .storm = 0.0f, .snow = winter});
        button(winter ? tr("snow##now") : tr("rain##now"), {.cloud = 0.92f, .precipitation = 0.6f, .storm = 0.0f, .snow = winter});
        if (!winter) button(tr("thunderstorm##now"), {.cloud = 0.97f, .precipitation = 0.9f, .storm = 0.9f, .snow = false});
        ImGui::SameLine();
        if (ImGui::SmallButton(tr("another weather##now"))) {
            cycle.seed = static_cast<std::uint64_t>(std::random_device{}()) << 32 | std::random_device{}();
            cycle.forced.reset();
        }
    }

    // A dispatcher's console has the АРМ's fonts too (the diagram's, the titles').
    static void load_font() {
        if (ArmConsole::mode()) {
            ArmConsole::load_fonts();
            return;
        }
        // The menu's Montserrat and Onest faces: beside the viewer (the
        // game's folder) or in a sibling game folder of a build tree.
        std::error_code error;
        const auto exe = core::program_directory();
        const std::filesystem::path candidates[] = {
            exe / "menu",
            exe.parent_path() / "game" / "menu",
            exe / "assets" / "menu",
            exe.parent_path().parent_path() / "game" / "assets" / "menu",
        };
        for (const auto& folder : candidates) {
            if (std::filesystem::is_regular_file(folder / "Montserrat-SemiBold.ttf", error)) {
                ui::set_font_folder(folder);
                break;
            }
        }
        ui::load_fonts();
    }

    // How bright the route's picture shows on the loading screen (over its dark).
    static constexpr float loading_picture_alpha = 0.85f;

    std::string layout_file_; // ImGui keeps the pointer until the context goes
    bool initialized_ = false;
    WGPUDevice device_ = nullptr;
    mutable LoadingPicture picture_;
    mutable bool drop_image_bind_groups_ = false;
    mutable float look_scale_wanted_ = 0.0f; // the editor's interface scale asked for (0: none)
};
#endif

// `left`: for the left button (the lamp gizmo's square takes only that one;
// the right and middle buttons and the wheel stay the camera's there).
[[nodiscard]] bool overlay_wants_mouse(const bool left = true) {
#ifdef OPENRTS_HAS_IMGUI
    if (!left && lamp_gizmo_square_hovered() && !lamp_gizmo_wants_mouse()) return false;
    return ImGui::GetIO().WantCaptureMouse || lamp_gizmo_wants_mouse();
#else
    return false;
#endif
}

// Mouse/keyboard state that drives the camera between GLFW callbacks.
struct CameraInput {
    ViewerCamera* camera = nullptr;
    bool orbit_dragging = false;
    bool fly_looking = false;
    // Which buttons turn the orbit: orbit_dragging is either.
    bool orbit_left = false;
    bool orbit_right = false;
    bool toggle_key_down = false;
    bool shading_key_down = false;
    bool pause_key_down = false;
    bool photo_key_down = false;
    bool photo_escape_down = false;
    bool screenshot_key_down = false;
    // Scene keys, for press edges.
    bool follow_key_down = false;
    bool track_key_down = false;
    bool labels_key_down = false;
    bool track_control_key_down = false;
    bool info_key_down = false;
    bool stations_key_down = false;
    bool drive_key_down = false;
    bool journal_key_down = false; // F11
    bool menu_key_down = false;    // F8
    bool car_view_key_down = false;
    bool save_key_down = false;
    bool window_mode_key_down = false; // Alt+Enter
    bool enter_key_down = false;
    bool kp0_down = false;
    bool kp1_down = false;
    bool kp3_down = false;
    bool kp2_down = false;
    bool kp5_down = false;
    bool kp4_down = false;
    bool kp7_down = false;
    bool kp_divide_down = false;
    bool kp_multiply_down = false; // Ctrl+Num*: the objects' bounds
    bool inspector_key_down = false;
    bool tape_window_key_down = false; // F9
    bool free_camera_key_down = false; // Ctrl+F
    bool r_down = false;               // Ctrl+R
    int clicks = 0;            // left clicks in fly mode since the last scene_input()
    int releases = 0;          // left button let go (anywhere, over a panel too)
    double scroll = 0.0;       // wheel since the last scene_input()
    bool scene_takes_scroll = false;
    std::array<bool, 14> train_keys_down{};
    std::vector<KeyEvent> key_events; // since the last scene_input()
    std::set<int> keys_held;          // pressed by the events, not yet released by them
    std::set<int> window_keys;        // pressed with Ctrl over a window, not yet let go: the DLLs' keyboard is off
    bool keyboard_captured = false;   // the scene takes the keyboard (cab keys)
    bool on_foot = false;             // the engineer stands or walks (not in a chair): W A S D walk
    bool action_at_hand = false;      // on foot, something for Enter where he stands (E does it, key_layout.hpp)
    bool use_key_down = false;        // E
    // Where the mouse points, window pixels: the cursor; in the mouse lock
    // the screen's middle, or where a control in hand was moved from it.
    double cursor_x = 0.0;
    double cursor_y = 0.0;
    // GLFW's cursor at its last move (a captured cursor's virtual one).
    double last_x = 0.0;
    double last_y = 0.0;
    MouseLook look; // the mouse's moves the view has yet to take (apply_look())
    // The mouse lock (key_layout.hpp) in force this frame: wanted, and
    // neither the panel (Esc) nor the start menu shown.
    bool locked = false;
    bool lock_toggled = false;    // the side button or Caps Lock: the main loop switches the lock
    bool zoom_held = false;       // the wheel held down: it zooms (ViewerCamera::hold_zoom)
    bool control_in_hand = false; // a cab control is dragged: in the lock the mouse moves it, not the view
    bool cursor_captured = false; // hidden and held in the window (set_cursor_captured)
    // The cursor was captured or let go in this poll: its moves do not turn
    // the camera till the next (set_cursor_captured).
    bool skip_motion = false;
    // The map editor's Edit tab (docs/editor.md): Alt and the left button
    // orbit the view, the middle button moves it sideways; the mouse's
    // moves for them since the last frame (window pixels).
    bool editor_orbit = false;
    bool editor_pan = false;
    double editor_dx = 0.0, editor_dy = 0.0;
};

[[nodiscard]] CameraInput* camera_input(GLFWwindow* window) {
    return static_cast<CameraInput*>(glfwGetWindowUserPointer(window));
}

// The right button's look: the cursor hidden and held in the window, the
// mouse's raw motion where the system gives it. Without it GLFW turns the
// cursor's moves into steps from the window's middle, where it puts the
// cursor on capturing: a move still queued from before (the mouse moving
// as the button went down) became a step from the middle to where the
// button was pressed, and the camera turned at random.
void set_cursor_captured(GLFWwindow* window, CameraInput& input, const bool captured) {
    if (captured && glfwRawMouseMotionSupported()) glfwSetInputMode(window, GLFW_RAW_MOUSE_MOTION, GLFW_TRUE);
    glfwSetInputMode(window, GLFW_CURSOR, captured ? GLFW_CURSOR_DISABLED : GLFW_CURSOR_NORMAL);
    input.cursor_captured = captured;
    input.skip_motion = true;
    glfwGetCursorPos(window, &input.last_x, &input.last_y);
    // Out of the lock the mouse points where the cursor came back, not at
    // the middle till it moves.
    if (!input.locked) {
        input.cursor_x = input.last_x;
        input.cursor_y = input.last_y;
    }
}

// The cursor captured while the lock is in force or a button turns the view.
void update_cursor_capture(GLFWwindow* window, CameraInput& input) {
    const bool wanted = input.locked || input.fly_looking || input.orbit_right;
    if (wanted != input.cursor_captured) set_cursor_captured(window, input, wanted);
}

// The mouse's moves since the last frame turn the view, smoothed
// (mouse_smoothing(), key_layout.hpp; mouse_look.hpp): each frame's move
// spread over that many milliseconds.
void apply_look(CameraInput& input, const float seconds) {
    if (input.look.idle()) return;
    const auto turn = input.look.take(seconds, mouse_smoothing() * 0.001f);
    input.camera->rotate(static_cast<float>(turn.x), static_cast<float>(turn.y));
}

// In the lock the mouse points at the screen's middle (the dot), but for a
// control in hand, which moves with it from there.
void center_locked_cursor(GLFWwindow* window, CameraInput& input) {
    if (!input.locked || input.control_in_hand) return;
    int width = 0, height = 0;
    glfwGetWindowSize(window, &width, &height);
    input.cursor_x = width * 0.5;
    input.cursor_y = height * 0.5;
}

void on_mouse_button(GLFWwindow* window, const int button, const int action, [[maybe_unused]] const int mods) {
#ifdef OPENRTS_HAS_IMGUI
    ImGui_ImplGlfw_MouseButtonCallback(window, button, action, mods);
#endif
    // A held cab button comes back wherever the mouse is let go.
    if (button == GLFW_MOUSE_BUTTON_LEFT && action == GLFW_RELEASE) {
        if (auto* held = camera_input(window)) ++held->releases;
    }
    // A release always reaches the camera: a turn begun outside a panel and
    // let go over one (the lamp gizmo's square) went on turning.
    if (action == GLFW_PRESS && overlay_wants_mouse(button == GLFW_MOUSE_BUTTON_LEFT)) return;
    auto* input = camera_input(window);
    if (!input) return;

    const bool pressed = action == GLFW_PRESS;
    // The map editor's Edit tab: its own camera's buttons (the right one
    // turns it as the free camera's does, below).
    if (editing()) {
        const bool alt = (mods & GLFW_MOD_ALT) != 0;
        if (button == GLFW_MOUSE_BUTTON_LEFT) {
            input->editor_orbit = pressed && alt;
            if (pressed && !alt) ++input->clicks;
        }
        if (button == GLFW_MOUSE_BUTTON_MIDDLE) input->editor_pan = pressed;
        if (button == GLFW_MOUSE_BUTTON_RIGHT) {
            input->fly_looking = pressed;
            input->orbit_right = false;
        }
        input->orbit_left = false;
        input->orbit_dragging = false;
        input->zoom_held = false;
        update_cursor_capture(window, *input);
        glfwGetCursorPos(window, &input->last_x, &input->last_y);
        input->cursor_x = input->last_x;
        input->cursor_y = input->last_y;
        return;
    }
    input->editor_orbit = input->editor_pan = false;
    // A press starts the look of the camera as it is; a release ends
    // whatever its press started, though the camera changed meanwhile (F3 or
    // F with the button held left the look on for good).
    if (button == GLFW_MOUSE_BUTTON_LEFT) {
        if (pressed && input->camera->fly) ++input->clicks;
        input->orbit_left = pressed && !input->camera->fly;
    }
    if (button == GLFW_MOUSE_BUTTON_RIGHT) {
        if (pressed) {
            // The orbit (the car view too) turns with the right button as
            // well, as the look does elsewhere.
            input->fly_looking = input->camera->fly;
            input->orbit_right = !input->camera->fly;
        } else if (action == GLFW_RELEASE) {
            input->fly_looking = false;
            input->orbit_right = false;
        }
    }
    // The side button (back) switches the mouse lock (the main loop, next
    // frame), as Caps Lock does; the wheel held down zooms while it turns,
    // let go the view comes back (2026-11-21; the wheel's click was the lock).
    if (button == GLFW_MOUSE_BUTTON_4 && pressed) input->lock_toggled = true;
    if (button == GLFW_MOUSE_BUTTON_MIDDLE) {
        if (pressed) {
            input->zoom_held = true;
        } else if (action == GLFW_RELEASE) {
            input->zoom_held = false;
            input->camera->hold_zoom.reset();
        }
    }
    input->orbit_dragging = input->orbit_left || input->orbit_right;
    update_cursor_capture(window, *input);
    glfwGetCursorPos(window, &input->last_x, &input->last_y);
    if (!input->locked) {
        input->cursor_x = input->last_x;
        input->cursor_y = input->last_y;
    }
}

void on_cursor_moved(GLFWwindow* window, const double x, const double y) {
    auto* input = camera_input(window);
    // In the lock the panels get no mouse (DebugOverlay::build): a hidden
    // cursor's wandering would hover them and stop the view.
    const bool locked = input && input->locked;
#ifdef OPENRTS_HAS_IMGUI
    if (!locked) ImGui_ImplGlfw_CursorPosCallback(window, x, y);
#endif
    // A turn under way goes on over a panel too (the editor's orbit and move too).
    const bool turning = input && (input->orbit_dragging || input->fly_looking || input->editor_orbit || input->editor_pan);
    if (!input || (!locked && !turning && overlay_wants_mouse())) return;

    const double dx = x - input->last_x;
    const double dy = y - input->last_y;
    input->last_x = x;
    input->last_y = y;
    if (input->skip_motion) {
        if (!locked) {
            input->cursor_x = x;
            input->cursor_y = y;
        }
        return;
    }
    if (locked) {
        // A control in hand follows the mouse from the dot; else the view turns.
        if (input->control_in_hand) {
            input->cursor_x += dx;
            input->cursor_y += dy;
        } else {
            input->look.add(dx, dy);
        }
        return;
    }
    if (input->orbit_dragging || input->fly_looking) input->look.add(dx, dy);
    if (input->editor_orbit || input->editor_pan) {
        input->editor_dx += dx;
        input->editor_dy += dy;
    }
    input->cursor_x = x;
    input->cursor_y = y;
}

void on_scroll(GLFWwindow* window, [[maybe_unused]] const double x, const double y) {
#ifdef OPENRTS_HAS_IMGUI
    ImGui_ImplGlfw_ScrollCallback(window, x, y);
#endif
    if (overlay_wants_mouse(false)) return;
#ifdef OPENRTS_HAS_IMGUI
    // The map editor's Edit tab: the wheel sets its camera's speed.
    if (editing()) {
        editor_host->scale_camera_speed(static_cast<float>(y));
        return;
    }
#endif
    if (auto* input = camera_input(window)) {
        // Ctrl and the wheel zoom the view (the field of view), in the cab
        // too (its controls then keep still); else outside the cab the wheel
        // brings the camera nearer, in it the cab has it.
        const bool ctrl = key_down(window, GLFW_KEY_LEFT_CONTROL) || key_down(window, GLFW_KEY_RIGHT_CONTROL);
        if (input->zoom_held) {
            // The wheel held down: the held zoom, nothing else.
            input->camera->zoom_hold(static_cast<float>(y));
        } else if (ctrl) {
            input->camera->zoom_view(static_cast<float>(y));
        } else if (input->camera->fly && !input->scene_takes_scroll) {
            // In flight the wheel sets the free camera's speed: the route
            // is crossed quickly or the cab passed slowly without the
            // camera leaving the fly mode. The scene's own wheel keeps the
            // cab's controls, as before.
            input->camera->fly_speed_wheel(static_cast<float>(y));
        } else {
            input->scroll += y;
            if (!input->scene_takes_scroll) input->camera->zoom(static_cast<float>(y));
        }
    }
}

void on_key([[maybe_unused]] GLFWwindow* window,
            [[maybe_unused]] const int key,
            [[maybe_unused]] const int scancode,
            [[maybe_unused]] const int action,
            [[maybe_unused]] const int mods) {
#ifdef OPENRTS_HAS_IMGUI
    ImGui_ImplGlfw_KeyCallback(window, key, scancode, action, mods);
    // A key pressed with Ctrl over a window is the window's (Track control's
    // Ctrl+T teleport): the locomotives' DLLs, which read the keyboard
    // themselves, do not see it till it is let go (testers 2026-12-04: a
    // teleport by Ctrl+T switched the cab's T switch over unseen).
    // Nor do the cab's keys (a cab's own Ctrl+T).
    if (auto* input = camera_input(window)) {
        if (action == GLFW_PRESS && (mods & GLFW_MOD_CONTROL) != 0 && ImGui::GetIO().WantCaptureMouse) {
            input->window_keys.insert(key);
            return;
        }
        if (action == GLFW_RELEASE) input->window_keys.erase(key);
    }
    if (ImGui::GetIO().WantCaptureKeyboard) return;
#endif
    if (action == GLFW_REPEAT) return;
    if (auto* input = camera_input(window)) {
        if (key == GLFW_KEY_CAPS_LOCK && action == GLFW_PRESS) input->lock_toggled = true;
        input->key_events.push_back({.key = key,
                                     .down = action == GLFW_PRESS,
                                     .shift = (mods & GLFW_MOD_SHIFT) != 0,
                                     .ctrl = (mods & GLFW_MOD_CONTROL) != 0,
                                     .alt = (mods & GLFW_MOD_ALT) != 0});
    }
}

void on_char([[maybe_unused]] GLFWwindow* window, [[maybe_unused]] const unsigned codepoint) {
#ifdef OPENRTS_HAS_IMGUI
    ImGui_ImplGlfw_CharCallback(window, codepoint);
#endif
}

// The gamepad each frame (gamepad.hpp): the first one GLFW knows the
// buttons of, while the game's window is in front, its events through the
// window's own callbacks as the keyboard's and the mouse's.
void pad_frame(GLFWwindow* window, Gamepad& pad, CameraInput& input, const double now) {
    static double carry_x = 0.0, carry_y = 0.0;
    static int found_at = -1; // the joystick `gamepad_found` names
    std::optional<PadState> state;
    std::string name;
    for (int j = GLFW_JOYSTICK_1; j <= GLFW_JOYSTICK_LAST; ++j) {
        // Each of GLFW's questions reads the pad anew (some 5 us): its state
        // alone says too whether it is a gamepad; its name once.
        GLFWgamepadstate s{};
        if (glfwGetGamepadState(j, &s) != GLFW_TRUE) continue;
        if (j == found_at && !gamepad_found.empty()) name = gamepad_found;
        else if (const char* n = glfwGetGamepadName(j)) name = n;
        if (name.empty()) name = "?";
        found_at = j;
        PadState p;
        for (std::size_t i = 0; i < p.buttons.size(); ++i) p.buttons[i] = s.buttons[i] == GLFW_PRESS;
        for (std::size_t i = 0; i < p.axes.size(); ++i) p.axes[i] = s.axes[i];
        state = p;
        break;
    }
    if (name != gamepad_found) {
        if (name.empty()) std::cout << tr("gamepad: gone") << std::endl;
        else if (gamepad_on) std::cout << trf("gamepad: %s, as the keyboard and the mouse (F1: its keys)", name.c_str()) << std::endl;
        else std::cout << trf("gamepad: %s, off in the settings", name.c_str()) << std::endl;
        gamepad_found = name;
    }
    if (!gamepad_on || glfwGetWindowAttrib(window, GLFW_FOCUSED) != GLFW_TRUE || glfwGetWindowAttrib(window, GLFW_ICONIFIED) == GLFW_TRUE)
        state.reset();
    int width = 0, height = 0;
    glfwGetWindowSize(window, &width, &height);
    const auto aim = !input.locked ? PadAim::cursor : input.control_in_hand ? PadAim::drag : PadAim::look;
    const auto real = [window](const int a, const int b) { return glfwGetKey(window, a) == GLFW_PRESS || glfwGetKey(window, b) == GLFW_PRESS; };
    const int mods = (real(GLFW_KEY_LEFT_SHIFT, GLFW_KEY_RIGHT_SHIFT) ? GLFW_MOD_SHIFT : 0)
                     | (real(GLFW_KEY_LEFT_CONTROL, GLFW_KEY_RIGHT_CONTROL) ? GLFW_MOD_CONTROL : 0)
                     | (real(GLFW_KEY_LEFT_ALT, GLFW_KEY_RIGHT_ALT) ? GLFW_MOD_ALT : 0);
    for (const auto& e : pad.update(state, now, aim, static_cast<double>(height), mods)) {
        switch (e.kind) {
        case PadEvent::Kind::key:
            on_key(window, e.code, glfwGetKeyScancode(e.code), e.down ? GLFW_PRESS : GLFW_RELEASE, e.mods);
            break;
        case PadEvent::Kind::mouse_button:
            on_mouse_button(window, e.code, e.down ? GLFW_PRESS : GLFW_RELEASE, e.mods);
            break;
        case PadEvent::Kind::scroll:
            on_scroll(window, 0.0, e.y);
            break;
        case PadEvent::Kind::move: {
            double x = 0.0, y = 0.0;
            glfwGetCursorPos(window, &x, &y);
            if (input.cursor_captured) {
                // Hidden (the lock, a turn): GLFW's own position, unbounded.
                x += e.x;
                y += e.y;
            } else {
                // The cursor on the screen moves by whole pixels: the rest is kept.
                carry_x += e.x;
                carry_y += e.y;
                const double wx = std::trunc(carry_x), wy = std::trunc(carry_y);
                carry_x -= wx;
                carry_y -= wy;
                if (wx == 0.0 && wy == 0.0) break;
                x = std::clamp(x + wx, 0.0, (std::max)(width - 1, 0) * 1.0);
                y = std::clamp(y + wy, 0.0, (std::max)(height - 1, 0) * 1.0);
            }
            glfwSetCursorPos(window, x, y);
            on_cursor_moved(window, x, y);
            break;
        }
        }
    }
}

// The scene whose window is closing: the game asks before it goes, the
// tools close at once (ViewerScene::request_close).
ViewerScene* close_target = nullptr;

void on_window_close(GLFWwindow* window) {
    if (close_target && close_target->request_close()) {
        // GLFW marks the window to close before calling this: hand it back
        // until the scene confirms (the game asks and wants_close() says so).
        glfwSetWindowShouldClose(window, GLFW_FALSE);
        return;
    }
    glfwSetWindowShouldClose(window, GLFW_TRUE);
}

// OPENRTS_TEST_POINTER=<file> (automated runs, the window off the screen): the
// pointer's events through the window's own callbacks, a line of the file a
// frame: "move <x> <y>" (the window's pixels), "down <button>", "up <button>",
// "wait". Read when the file is there, then deleted: the next may be written.
void test_pointer(GLFWwindow* window) {
    static const char* const path = std::getenv("OPENRTS_TEST_POINTER");
    if (!path) return;
    static std::vector<std::string> lines;
    static std::size_t next = 0;
    if (next == lines.size()) {
        lines.clear();
        next = 0;
        std::error_code ec;
        const auto file = core::utf8_path(path);
        if (std::ifstream in(file); in)
            for (std::string line; std::getline(in, line);) lines.push_back(line);
        if (lines.empty()) return;
        std::filesystem::remove(file, ec);
    }
    std::istringstream line(lines[next++]);
    std::string what;
    double x = 0.0, y = 0.0;
    line >> what >> x >> y;
    if (what == "move") on_cursor_moved(window, x, y);
    else if (what == "down" || what == "up") on_mouse_button(window, static_cast<int>(x), what == "down" ? GLFW_PRESS : GLFW_RELEASE, 0);
}

void install_input_callbacks(GLFWwindow* window, CameraInput& input) {
    glfwSetWindowUserPointer(window, &input);
    glfwSetMouseButtonCallback(window, on_mouse_button);
    glfwSetCursorPosCallback(window, on_cursor_moved);
    glfwSetScrollCallback(window, on_scroll);
    glfwSetKeyCallback(window, on_key);
    glfwSetCharCallback(window, on_char);
    glfwSetWindowCloseCallback(window, on_window_close);
}

// RTS's field of view keys (rts1.exe 0x403715, WM_KEYDOWN): Num+ narrows it
// by half a degree while above 15, Num- widens it while below 90, on the
// press and on each of the key's repeats (here: after 0.5 s, 30 a second);
// with Ctrl RTS does something else with them, so they do nothing here.
struct FovKeys {
    int key = 0;        // 1 narrower, -1 wider, 0 none
    double held = 0.0;  // s since the press
    double next = 0.0;  // s at the next repeat
    bool changed = false;
};

// Num*: the field of view easing back to its start, smoothstep, not a jump
// (our tester's request): the view slides to where it began.
struct FovReturn {
    static constexpr float seconds = 0.35f;
    bool active = false;
    float t = 0.0f;
    float from = 0.0f;
    float to = 0.0f;
    float zoom_from = 1.0f;
};

// True when the key that changed the field of view was let go (remember it).
[[nodiscard]] bool update_fov_keys(GLFWwindow* window, FovKeys& state, float& fov, const float seconds, const bool keyboard_free) {
    const auto down = [window](const int key) { return key_down(window, key); };
    const bool ctrl = down(GLFW_KEY_LEFT_CONTROL) || down(GLFW_KEY_RIGHT_CONTROL);
    int key = 0;
    if (keyboard_free && !ctrl) key = down(GLFW_KEY_KP_ADD) ? 1 : down(GLFW_KEY_KP_SUBTRACT) ? -1 : 0;
    if (key == 0) {
        const bool let_go = state.changed;
        state = {};
        return let_go;
    }
    if (key != state.key) {
        state.key = key;
        state.held = 0.0;
    }
    state.held += seconds;
    // Smooth, frame by frame: 9 degrees a second at first, up to 28 as the key
    // is kept down (it was 0.5 degree jumps every repeat, which read as steps).
    const float speed = 9.0f + 19.0f * (std::min)(1.0f, static_cast<float>(state.held));
    const float step = speed * seconds;
    if (key > 0 && fov > 15.0f) {
        fov = (std::max)(15.0f, fov - step);
        state.changed = true;
    }
    if (key < 0 && fov < 90.0f) {
        fov = (std::min)(90.0f, fov + step);
        state.changed = true;
    }
    return false;
}

// RTS's faster time (rts1.exe 0x4038A1, WM_KEYDOWN; not in a network game):
// Ctrl and + a step faster, Ctrl and - a step slower, on the press and on the
// key's repeats. The whole game's in a scenario; without one the clock alone
// goes on or back by them (ClockControls::wind). The top row's as there, and the keypad's. In openRTS's keys
// Ctrl+= is a scenario's boarding: + is with Shift there, as it is written.
[[nodiscard]] int pace_steps(GLFWwindow* window, FovKeys& state, const float seconds, const bool rts_keys) {
    const auto down = [window](const int key) { return key_down(window, key); };
    const bool ctrl = down(GLFW_KEY_LEFT_CONTROL) || down(GLFW_KEY_RIGHT_CONTROL);
    const bool alt = down(GLFW_KEY_LEFT_ALT) || down(GLFW_KEY_RIGHT_ALT);
    const bool shift = down(GLFW_KEY_LEFT_SHIFT) || down(GLFW_KEY_RIGHT_SHIFT);
    int key = 0;
    if (ctrl && !alt) key = down(GLFW_KEY_KP_ADD) || (down(GLFW_KEY_EQUAL) && (rts_keys || shift)) ? 1 : down(GLFW_KEY_KP_SUBTRACT) || down(GLFW_KEY_MINUS) ? -1 : 0;
    if (key == 0 || key != state.key) {
        state = {.key = key, .next = 0.5};
        return key;
    }
    int steps = 0;
    for (state.held += seconds; state.held >= state.next && steps < 8; state.next += 1.0 / 15.0) ++steps;
    return steps * key;
}

// Polled keyboard handling: WASD/QE move the free camera.
// The keyboard is ImGui's while one of its text boxes takes it (the console's
// message, a filter): the keys polled here stay out of the game then, as the
// key callback's do (on_key).
[[nodiscard]] bool imgui_has_keyboard() {
#ifdef OPENRTS_HAS_IMGUI
    // The map editor: the game's only in its Play tab with the focus there
    // (DebugOverlay::build sets it so).
    return ImGui::GetIO().WantCaptureKeyboard;
#else
    return false;
#endif
}

void update_camera_from_keyboard(GLFWwindow* window, CameraInput& input, const float seconds) {
    auto& camera = *input.camera;
#ifdef OPENRTS_HAS_IMGUI
    // The map editor's Edit tab: its camera flies with W A S D, Q and E
    // while the right button turns it, at its speed (the wheel's).
    if (editing()) {
        if (!input.fly_looking || ImGui::GetIO().WantTextInput) return;
        const auto held = [window](const int key) { return key_down(window, key); };
        camera.fly = true;
        camera.move(
            {
                .forward = held(GLFW_KEY_W),
                .backward = held(GLFW_KEY_S),
                .left = held(GLFW_KEY_A),
                .right = held(GLFW_KEY_D),
                .up = held(GLFW_KEY_E),
                .down = held(GLFW_KEY_Q),
                .boost = held(GLFW_KEY_LEFT_SHIFT) || held(GLFW_KEY_RIGHT_SHIFT),
                .speed = editor_host->camera_speed(),
            },
            seconds);
        return;
    }
#endif
    const bool typing = imgui_has_keyboard();
    const auto down = [window, typing](const int key) { return !typing && key_down(window, key); };

    // F alone no longer turns the free camera into the orbit (2026-11-25:
    // not wanted any more); Ctrl+F is the scene's (SceneInput::free_camera).
    if (input.keyboard_captured) return; // the cab has the letter keys
    if (input.on_foot && wasd_walking()) return; // W A S D walk the engineer

    camera.move(
        {
            .forward = down(GLFW_KEY_W),
            .backward = down(GLFW_KEY_S),
            .left = down(GLFW_KEY_A),
            .right = down(GLFW_KEY_D),
            .up = down(GLFW_KEY_E),
            .down = down(GLFW_KEY_Q),
            .boost = down(GLFW_KEY_LEFT_SHIFT) || down(GLFW_KEY_RIGHT_SHIFT),
        },
        seconds);
}

[[nodiscard]] GameRect game_rect(GLFWwindow* window) {
#ifdef OPENRTS_HAS_IMGUI
    if (editor_host) {
        const auto pos = editor_host->game_pos();
        const auto size = editor_host->game_size();
        return {pos.x, pos.y, size.x, size.y};
    }
#endif
    int width = 0, height = 0;
    glfwGetWindowSize(window, &width, &height);
    return {0.0, 0.0, static_cast<double>(width), static_cast<double>(height)};
}

// Probe and track keys: P place, Up/Down drive, J throw a junction, V follow,
// T track overlay.
[[nodiscard]] SceneInput scene_input(GLFWwindow* window, CameraInput& input) {
    const bool typing = imgui_has_keyboard();
    const auto down = [window, typing](const int key) { return !typing && key_down(window, key); };
    // A key the events left down that is up now (its release lost: taken by
    // a window, or two keys at once on some keyboards) is let go, as RTS
    // reads the keys' state each frame: a whistle and a horn pressed
    // together stuck on (testers 2026-11-26).
    for (const auto& e : input.key_events) {
        if (e.down) input.keys_held.insert(e.key);
        else input.keys_held.erase(e.key);
    }
    for (auto it = input.keys_held.begin(); it != input.keys_held.end();) {
        if (!key_down(window, *it)) {
            input.key_events.push_back({.key = *it, .down = false});
            it = input.keys_held.erase(it);
        } else {
            ++it;
        }
    }
    const auto pressed = [&](const int key, bool& was_down) {
        const bool now = down(key);
        const bool edge = now && !was_down;
        was_down = now;
        return edge;
    };
    const bool ctrl = down(GLFW_KEY_LEFT_CONTROL) || down(GLFW_KEY_RIGHT_CONTROL);
    const bool shift = down(GLFW_KEY_LEFT_SHIFT) || down(GLFW_KEY_RIGHT_SHIFT);
    const bool alt = down(GLFW_KEY_LEFT_ALT) || down(GLFW_KEY_RIGHT_ALT);
    const bool f5 = pressed(GLFW_KEY_F5, input.info_key_down);
    const bool f4 = pressed(GLFW_KEY_F4, input.drive_key_down);
    const bool f7 = pressed(GLFW_KEY_F7, input.track_control_key_down);
    // OPENRTS_TEST_CAR_VIEW=<s>[,<s>...] (automated runs): F3 pressed at
    // those seconds from the start, each once.
    const bool f3 = pressed(GLFW_KEY_F3, input.car_view_key_down) || [] {
        static std::vector<double> at = [] {
            std::vector<double> times;
            if (const char* text = std::getenv("OPENRTS_TEST_CAR_VIEW")) {
                std::string rest = text;
                while (!rest.empty()) {
                    times.push_back(std::atof(rest.c_str()));
                    const auto comma = rest.find(',');
                    rest = comma == std::string::npos ? std::string{} : rest.substr(comma + 1);
                }
            }
            return times;
        }();
        static const auto start = std::chrono::steady_clock::now();
        if (at.empty()) return false;
        const double now = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        if (now < at.front()) return false;
        at.erase(at.begin());
        std::fprintf(stderr, "[test] F3 at %.3f s (wall %.3f)\n", now,
                     std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count());
        return true;
    }();
    const bool f12 = pressed(GLFW_KEY_F12, input.inspector_key_down);
    // F11 the scenario's window (RTS); Ctrl+F11 the САВПЭ's timetable (openRTS).
    const bool f11 = pressed(GLFW_KEY_F11, input.journal_key_down);
    // Ctrl+F9 the tape window (F9 alone is RTS's objectives, 0x402C88).
    const bool f9 = pressed(GLFW_KEY_F9, input.tape_window_key_down);
    // Ctrl+F: no cab of the installed content assigns it (their letters,
    // F among them, may all be the cab's; testers 2026-11-18).
    const bool free_camera = pressed(GLFW_KEY_F, input.free_camera_key_down) && ctrl && !alt;
    // Ctrl+R: insert or extract the registration cassette.
    const bool cassette = ctrl && pressed(GLFW_KEY_R, input.r_down);
    // The keypad the КЛУБ's (key_layout.hpp, klub_numpad: NumLock on, in a
    // cab): its own keys wait, the openRTS layout's do their work.
    const bool keypad_klub = klub_numpad_active() && input.keyboard_captured;
    const bool enter_now = down(GLFW_KEY_ENTER) || (!keypad_klub && down(GLFW_KEY_KP_ENTER));
    const bool enter = enter_now && !input.enter_key_down;
    input.enter_key_down = enter_now;
    // The engineer's window and head out (key_layout.hpp): RTS's keypad
    // keys, or - and = on the top row.
    const bool rts_keys = key_layout() == KeyLayout::rts && !keypad_klub;
    // - alone the window, Shift+- the clock (RTS: Num0 and Num4).
    const bool minus = pressed(rts_keys ? GLFW_KEY_KP_0 : GLFW_KEY_MINUS, input.kp0_down);
    const bool kp0 = minus && (rts_keys || (!shift && !ctrl)); // Ctrl+-: slower time
    const bool kp4 = rts_keys ? pressed(GLFW_KEY_KP_4, input.kp4_down) : minus && shift && !ctrl;
    // Ctrl+= is the boarding's in openRTS's layout, not the head out.
    const bool equal = pressed(rts_keys ? GLFW_KEY_KP_1 : GLFW_KEY_EQUAL, input.kp1_down);
    const bool kp1 = equal && (rts_keys || (!ctrl && !shift));
    // On foot outside, collide with objects or not (Shift+= in openRTS's keys).
    const bool walk_collision = rts_keys ? pressed(GLFW_KEY_KP_DIVIDE, input.kp_divide_down) && !ctrl && !alt : equal && shift && !ctrl && !alt;
    // ` alone the car menu, Shift+` the flashlight, Ctrl+` the tape (RTS:
    // Num3, Num2 and Ctrl+Num5).
    const bool grave = !rts_keys && pressed(GLFW_KEY_GRAVE_ACCENT, input.kp3_down);
    const bool kp3 = rts_keys ? pressed(GLFW_KEY_KP_3, input.kp3_down) : grave && !shift && !ctrl;
    // Ctrl+Num3 (Alt+`): a pickup's unloading (rts1.exe 0x4121BC).
    const bool unload_key = rts_keys ? kp3 && ctrl : grave && alt && !shift && !ctrl;
    const bool kp2 = rts_keys ? pressed(GLFW_KEY_KP_2, input.kp2_down) : grave && shift && !ctrl;
    const bool kp5 = rts_keys && pressed(GLFW_KEY_KP_5, input.kp5_down);
    const bool tape = rts_keys ? kp5 && ctrl : grave && ctrl;
    // E on foot in openRTS's keys (key_layout.hpp): Enter's action where
    // he stands, Shift+E Ctrl+Enter's; with nothing for Enter the car menu.
    const bool use_now = !rts_keys && input.on_foot && down(GLFW_KEY_E) && !ctrl && !alt;
    const bool use = use_now && !input.use_key_down;
    input.use_key_down = use_now;
    // The boarding at a scenario's stop (RTS: Ctrl+Num7, 0x403208).
    const bool board = rts_keys ? pressed(GLFW_KEY_KP_7, input.kp7_down) && ctrl : equal && ctrl && !shift;
    // The objects' bounds and the pickups' loading zones, as RTS's Ctrl+Num*
    // (testers 2026-12-13), in either layout; not while the keypad is the
    // КЛУБ's (Num* its П). Num* alone is the field of view's reset.
    const bool object_bounds = pressed(GLFW_KEY_KP_MULTIPLY, input.kp_multiply_down) && ctrl && !alt && !keypad_klub;
    // The game's picture: the window, or the map editor's panel; the
    // cursor from its top left corner.
    const GameRect rect = game_rect(window);
    const double width = rect.width, height = rect.height;
    const double cursor_x = input.cursor_x - rect.left, cursor_y = input.cursor_y - rect.top;
    // In the lock: the dot in the middle (the panels get no mouse then).
    const bool in_window = cursor_x >= 0.0 && cursor_y >= 0.0 && cursor_x < width && cursor_y < height;
    const bool pointer = !input.fly_looking && !input.editor_orbit && !input.editor_pan && width > 0 && height > 0
                         && (input.locked || (!overlay_wants_mouse() && in_window));
    const int clicks = std::exchange(input.clicks, 0);
    const int releases = std::exchange(input.releases, 0);
    const double scroll = std::exchange(input.scroll, 0.0);
    // W A S D walk the engineer on his feet (key_layout.hpp): not the cab's
    // then, nor the free camera's.
    const bool wasd = wasd_walking() && input.on_foot && !ctrl && !alt;
    // E too in openRTS's keys (the engineer's use, above).
    const auto walk_keys_out = [&](std::vector<KeyEvent>& keys) {
        if (!input.on_foot) return;
        const bool wasd_out = wasd_walking();
        std::erase_if(keys, [&](const KeyEvent& e) {
            if (e.ctrl || e.alt) return false;
            if (!rts_keys && e.key == GLFW_KEY_E) return true;
            if (e.key == GLFW_KEY_C) return true;
            return wasd_out && (e.key == GLFW_KEY_W || e.key == GLFW_KEY_A || e.key == GLFW_KEY_S || e.key == GLFW_KEY_D);
        });
    };
    const auto engineer = [&](SceneInput& in) {
        in.cab_window = kp0;
        in.head_out = kp1;
        in.car_menu = kp3 || unload_key || (use && !shift && !input.action_at_hand);
        in.car_menu_unload = unload_key;
        in.flashlight = kp2;
        in.clock = kp4;
        in.tape = tape;
        in.tape_which = kp5 && !ctrl;
        in.cassette = cassette;
        in.board = board;
        in.walk_collision = walk_collision;
        in.object_bounds = object_bounds;
        // F12: "for developers" on or off (viewer_state.hpp), the inspector with it.
        if (f12) set_developer_mode(!developer_mode());
        in.inspector = f12;
        in.pointer = pointer;
        in.pointer_x = static_cast<float>(cursor_x / width * 2.0 - 1.0);
        in.pointer_y = static_cast<float>(1.0 - cursor_y / height * 2.0);
        in.click = clicks > 0 && pointer;
        in.release = releases > 0;
        in.held = glfwGetMouseButton(window, GLFW_MOUSE_BUTTON_LEFT) == GLFW_PRESS || (gamepad && gamepad->holds_mouse(GLFW_MOUSE_BUTTON_LEFT));
        in.cursor_x = static_cast<float>(cursor_x);
        in.cursor_y = static_cast<float>(cursor_y);
        in.click_shift = shift;
        in.click_ctrl = ctrl;
        in.scroll = pointer ? static_cast<float>(scroll) : 0.0f;
        in.walk_forward = down(GLFW_KEY_UP) || (wasd && down(GLFW_KEY_W));
        in.walk_back = down(GLFW_KEY_DOWN) || (wasd && down(GLFW_KEY_S));
        in.walk_left = down(GLFW_KEY_LEFT) || (wasd && down(GLFW_KEY_A));
        in.walk_right = down(GLFW_KEY_RIGHT) || (wasd && down(GLFW_KEY_D));
        in.walk_run = shift;
        in.walk_slow = down(GLFW_KEY_END);
        in.walk_crouch = input.on_foot && down(GLFW_KEY_C) && !ctrl && !alt;
        // Alt+Enter is the window's (full screen / window), not a door.
        in.engineer_action = (enter && !alt) || (use && (shift || input.action_at_hand));
        in.engineer_action_ctrl = (enter && ctrl && !alt) || (use && shift);
        in.cab_labels = alt;
    };
    if (input.keyboard_captured) {
        // Only the function keys keep their viewer meaning; the rest is the cab's.
        SceneInput captured{
            .toggle_track_control = f7 && ctrl && alt,
            .place_names = f7 && !ctrl && !alt,
            .car_info = f5 && !ctrl,
            .car_info_shift = shift,
            .limits_panel = f5 && ctrl,
            .stations_panel = pressed(GLFW_KEY_F6, input.stations_key_down) && !ctrl,
            .drive_panel = f4 && !ctrl,
            .profile_strip = f4 && ctrl,
            .car_view = f3,
            .signal_names = f7 && ctrl && !alt,
            .activity_journal = f11 && !ctrl,
            .savpe_timetable = f11 && ctrl,
            .activity_menu = pressed(GLFW_KEY_F8, input.menu_key_down),
            .tape_window = f9 && ctrl,
            .free_camera = free_camera,
        };
        engineer(captured);
        captured.keys = std::exchange(input.key_events, {});
        walk_keys_out(captured.keys);
        return captured;
    }
    SceneInput result{
        .step_up = down(GLFW_KEY_UP),
        .step_down = down(GLFW_KEY_DOWN),
        .toggle_follow = pressed(GLFW_KEY_V, input.follow_key_down),
        // Not with Ctrl: Ctrl+T is Track control's teleport.
        .toggle_track = pressed(GLFW_KEY_T, input.track_key_down) && !ctrl,
        .toggle_labels = pressed(GLFW_KEY_L, input.labels_key_down),
        .throttle_up = pressed(GLFW_KEY_HOME, input.train_keys_down[1]),
        .throttle_down = pressed(GLFW_KEY_END, input.train_keys_down[2]),
        .reverser_forward = pressed(GLFW_KEY_PAGE_UP, input.train_keys_down[3]),
        .reverser_back = pressed(GLFW_KEY_PAGE_DOWN, input.train_keys_down[4]),
        .brake_more = pressed(GLFW_KEY_RIGHT_BRACKET, input.train_keys_down[5]),
        .brake_less = pressed(GLFW_KEY_LEFT_BRACKET, input.train_keys_down[6]),
        .brake_less_held = down(GLFW_KEY_LEFT_BRACKET),
        .independent_more = pressed(GLFW_KEY_PERIOD, input.train_keys_down[7]),
        .independent_less = pressed(GLFW_KEY_COMMA, input.train_keys_down[8]),
        .toggle_ep = pressed(GLFW_KEY_K, input.train_keys_down[9]),
        .horn = down(GLFW_KEY_SPACE),
        .sander = down(GLFW_KEY_X),
        .bell = pressed(GLFW_KEY_B, input.train_keys_down[10]),
        .pantographs = pressed(GLFW_KEY_P, input.train_keys_down[11]),
        .doors_left = pressed(GLFW_KEY_Y, input.train_keys_down[12]),
        .doors_right = pressed(GLFW_KEY_U, input.train_keys_down[13]),
        .toggle_track_control = f7 && ctrl && alt,
        .place_names = f7 && !ctrl && !alt,
        .car_info = f5 && !ctrl,
        .car_info_shift = shift,
        .limits_panel = f5 && ctrl,
        .stations_panel = pressed(GLFW_KEY_F6, input.stations_key_down) && !ctrl,
        .drive_panel = f4 && !ctrl,
        .profile_strip = f4 && ctrl,
        .car_view = f3,
        .signal_names = f7 && ctrl && !alt,
        .activity_journal = f11 && !ctrl,
        .savpe_timetable = f11 && ctrl,
        .activity_menu = pressed(GLFW_KEY_F8, input.menu_key_down),
        .tape_window = f9 && ctrl,
        .free_camera = free_camera,
    };
    engineer(result);
    result.keys = std::exchange(input.key_events, {});
    walk_keys_out(result.keys);
    return result;
}

// F10 (until 2026-11-14 R, which cabs take too: both went at once).
void toggle_shading_from_keyboard(GLFWwindow* window, CameraInput& input, renderer::ModelRenderer& renderer) {
    const bool down = key_down(window, GLFW_KEY_F10);
    if (down && !input.shading_key_down) {
        renderer.set_shading_path(renderer.shading_path() == renderer::ShadingPath::rts_compatible
                                      ? renderer::ShadingPath::experimental
                                      : renderer::ShadingPath::rts_compatible);
    }
    input.shading_key_down = down;
}

// Route coordinates <-> scene-local coordinates (identity for shape scenes).
[[nodiscard]] glm::vec3 to_local(const std::optional<formats::RoutePosition>& origin, const std::int32_t tile_x,
                                 const std::int32_t tile_z, const double x, const double y, const double z) {
    if (!origin) return {static_cast<float>(x), static_cast<float>(y), static_cast<float>(z)};
    constexpr double tile = formats::route_tile_size;
    return {
        static_cast<float>((tile_x - origin->tile_x) * tile + x - origin->x),
        static_cast<float>(y - origin->y),
        static_cast<float>((tile_z - origin->tile_z) * tile + z - origin->z),
    };
}

void apply_view(const DebugView& view, const std::optional<formats::RoutePosition>& origin, ViewerCamera& camera) {
    camera.fly = view.fly;
    camera.yaw = view.yaw;
    camera.pitch = view.pitch;
    if (view.distance > 0.0f) camera.distance = view.distance;
    camera.position = to_local(origin, view.tile_x, view.tile_z, view.x, view.y, view.z);
    camera.target = to_local(origin, view.tile_x, view.tile_z, view.target_x, view.target_y, view.target_z);
}

// Writes debug_views/last.view and a timestamped copy; returns a status line.
[[nodiscard]] std::string save_view(DebugView view, ViewerScene& scene, const std::optional<formats::RoutePosition>& origin,
                                    const ViewerCamera& camera, const ClockControls& clock,
                                    const renderer::ShadingPath shading) {
    const auto absolute = [&](const glm::vec3& local) {
        if (!origin) return formats::RoutePosition{.x = local.x, .y = local.y, .z = local.z};
        return renderer::route_position(local, *origin);
    };
    const auto eye = absolute(camera.eye());
    // The target is stored in the eye's tile frame.
    const auto target_local = camera.fly ? camera.eye() + camera.forward() * camera.distance : camera.target;
    const auto target = to_local(origin, eye.tile_x, eye.tile_z, 0.0, 0.0, 0.0);
    view.tile_x = eye.tile_x;
    view.tile_z = eye.tile_z;
    view.x = eye.x;
    view.y = eye.y;
    view.z = eye.z;
    view.target_x = target_local.x - target.x;
    view.target_y = target_local.y - target.y;
    view.target_z = target_local.z - target.z;
    view.yaw = camera.yaw;
    view.pitch = camera.pitch;
    view.distance = camera.distance;
    view.fly = camera.fly;
    view.time_of_day = static_cast<std::int32_t>(clock.time_of_day);
    view.season = clock.season;
    view.weather = clock.weather;
    view.experimental = shading == renderer::ShadingPath::experimental;

    const auto now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
    std::tm local{};
    localtime_s(&local, &now);
    char stamp[32];
    std::strftime(stamp, sizeof(stamp), "%Y%m%d_%H%M%S", &local);
    auto name = view.content.substr(view.content.find_last_of('/') + 1);
    std::string error;
    const auto directory = debug_view_directory();
    const auto copy = directory / (name + "_" + stamp + ".view");
    // A train (single player): its saved game beside the view, the cab and
    // where the engineer is in it with it (testers 2026-11-30: a cab's
    // picture reopened as it was).
    std::error_code made;
    std::filesystem::create_directories(directory, made);
    const auto save_name = copy.stem().string() + ".save";
    if (scene.save_game_file(directory / save_name).empty()) {
        std::error_code copy_error;
        std::filesystem::copy_file(directory / save_name, directory / "last.save", std::filesystem::copy_options::overwrite_existing, copy_error);
        view.cab = scene.viewing_cab();
        view.save = save_name;
        auto last = view;
        last.save = "last.save";
        if (!save_debug_view(directory / "last.view", last, error) || !save_debug_view(copy, view, error)) return error;
    } else if (!save_debug_view(directory / "last.view", view, error) || !save_debug_view(copy, view, error)) {
        return error;
    }
    std::cout << trf("debug view saved: %s", core::path_text(copy).c_str()) << std::endl;
    return "saved " + core::path_text(copy.filename()) + " (and last.view)";
}

// Prints the adapter and the optional features GPU-driven rendering would
// use (compute culling with indirect draws). Returns the API and the card
// ("OpenGL, AMD Radeon HD 7520G") for the hang watch.
// The adapter's names: the graphics API, the card, its driver as the API
// tells it (Vulkan's driver version; empty where none is given).
struct AdapterNames {
    std::string api, device, driver;
    bool integrated = false; // an integrated card (the benchmark's memory line)
    std::uint32_t vendor_id = 0, device_id = 0; // PCI's
    [[nodiscard]] std::string graphics() const { return api + ", " + device; }
};

AdapterNames report_adapter(const WGPUAdapter adapter) {
    WGPUAdapterInfo info{};
    wgpuAdapterGetInfo(adapter, &info);
    const auto text = [](const WGPUStringView view) { return std::string(view.data ? view.data : "", view.data ? view.length : 0); };
    const char* backend = info.backendType == WGPUBackendType_Vulkan ? "Vulkan"
        : info.backendType == WGPUBackendType_D3D12                   ? "D3D12"
        : info.backendType == WGPUBackendType_Metal                   ? "Metal"
        : info.backendType == WGPUBackendType_OpenGL                  ? "OpenGL"
                                                                      : "other";
    std::cout << trf("GPU: %s (%s, %s)", text(info.device).c_str(), backend, text(info.description).c_str()) << '\n';
    AdapterNames names{.api = backend,
                       .device = text(info.device),
                       .driver = text(info.description),
                       .integrated = info.adapterType == WGPUAdapterType_IntegratedGPU,
                       .vendor_id = info.vendorID,
                       .device_id = info.deviceID};
    wgpuAdapterInfoFreeMembers(info);
    const auto has = [&](const WGPUFeatureName feature) { return wgpuAdapterHasFeature(adapter, feature) ? "yes" : "no"; };
    std::cout << "  compute shaders: " << (backend[0] == 'O' ? "GLES 3.1+ only" : "yes")
              << ", indirect first instance: " << has(WGPUFeatureName_IndirectFirstInstance)
              << ", multi-draw indirect count: " << has(static_cast<WGPUFeatureName>(WGPUNativeFeature_MultiDrawIndirectCount))
              << ", texture binding arrays: " << has(static_cast<WGPUFeatureName>(WGPUNativeFeature_TextureBindingArray))
              << ", non-uniform indexing: "
              << has(static_cast<WGPUFeatureName>(WGPUNativeFeature_SampledTextureAndStorageBufferArrayNonUniformIndexing))
              << ", timestamps: " << has(WGPUFeatureName_TimestampQuery)
              << ", BC textures: " << has(WGPUFeatureName_TextureCompressionBC) << std::endl;
    return names;
}

// The experiment (the panel's "Near plane seated in the cab"): the near
// plane while the engineer sits in a cab, 0: as anywhere else. Set each frame.
float seated_cab_near = 0.0f;

[[nodiscard]] float near_plane_of(const ViewerCamera& camera) {
    if (seated_cab_near > 0.0f) return seated_cab_near;
    // At most 5 cm: the route camera keeps distance 1000 (the far plane at
    // 20 km), which made the near plane 2 m and cut the cab's walls and floor
    // away. Reversed Z on Depth32Float keeps the far precision anyway.
    return std::clamp(camera.distance * 0.002f, 0.01f, 0.05f);
}

[[nodiscard]] glm::mat4 projection(const ViewerCamera& camera, const float aspect, const float vertical_fov) {
    return renderer::reversed_z_perspective(vertical_fov, aspect, near_plane_of(camera), camera.far_plane());
}

// The frame's camera for the script mods (render.Camera, the debug
// drawing, the sounds' places): in the world, from the scene's origin.
void set_mods_camera(ModUi& ui, const ViewerScene& scene, const ViewerCamera& camera, GLFWwindow* window, const float fov_degrees) {
    int width = 0, height = 0;
    glfwGetFramebufferSize(window, &width, &height);
    const float fov = camera.vertical_fov(glm::radians(fov_degrees));
    const float aspect = width > 0 && height > 0 ? static_cast<float>(width) / static_cast<float>(height) : 16.0f / 9.0f;
    mods::Point origin{};
    if (const auto o = scene.origin()) {
        constexpr double tile = formats::route_tile_size;
        origin = {static_cast<double>(o->tile_x) * tile + o->x, o->y, static_cast<double>(o->tile_z) * tile + o->z};
    }
    const auto view = camera.view();
    const auto eye = camera.eye();
    const auto forward = camera.forward();
    const auto up = glm::normalize(glm::vec3(glm::inverse(view)[1]));
    ui.set_camera(mods::CameraData{.position = {origin.x + eye.x, origin.y + eye.y, origin.z + eye.z},
                                   .forward = {forward.x, forward.y, forward.z},
                                   .up = {up.x, up.y, up.z},
                                   .fov = static_cast<double>(glm::degrees(fov))},
                  projection(camera, aspect, fov) * view, origin);
}

// An eye's projection (VR): its field's tangents, reversed Z as
// renderer::reversed_z_perspective.
[[nodiscard]] glm::mat4 eye_projection(const float left, const float right, const float up, const float down, const float near_plane,
                                       const float far_plane) {
    glm::mat4 m{0.0f};
    m[0][0] = 2.0f / (right - left);
    m[1][1] = 2.0f / (up - down);
    m[2][0] = (right + left) / (right - left);
    m[2][1] = (up + down) / (up - down);
    m[2][2] = near_plane / (far_plane - near_plane);
    m[2][3] = -1.0f;
    m[3][2] = near_plane * far_plane / (far_plane - near_plane);
    return m;
}

struct FrameTargets {
    WGPUTextureView color;   // the frame
    WGPUTextureView depth;
    WGPUTextureView msaa = nullptr; // multisampled colour, resolved into `color`
    bool keep_depth = false;        // the depth stays after the pass (for ReShade)
};

[[nodiscard]] WGPURenderPassEncoder begin_main_pass(const WGPUCommandEncoder encoder,
                                                    const FrameTargets& targets,
                                                    const glm::vec4& clear_colour,
                                                    const std::optional<WGPURenderPassTimestampWrites>& timestamps,
                                                    const WGPUQuerySet occlusion) {
    const WGPURenderPassColorAttachment color{
        .view = targets.msaa ? targets.msaa : targets.color,
        .depthSlice = WGPU_DEPTH_SLICE_UNDEFINED,
        .resolveTarget = targets.msaa ? targets.color : nullptr,
        .loadOp = WGPULoadOp_Clear,
        .storeOp = targets.msaa ? WGPUStoreOp_Discard : WGPUStoreOp_Store,
        .clearValue = {.r = clear_colour.r, .g = clear_colour.g, .b = clear_colour.b, .a = clear_colour.a},
    };
    const WGPURenderPassDepthStencilAttachment depth{
        .view = targets.depth,
        .depthLoadOp = WGPULoadOp_Clear,
        .depthStoreOp = targets.keep_depth ? WGPUStoreOp_Store : WGPUStoreOp_Discard,
        .depthClearValue = renderer::depth_clear_value,
        .depthReadOnly = false,
        .stencilLoadOp = WGPULoadOp_Undefined,
        .stencilStoreOp = WGPUStoreOp_Undefined,
        .stencilReadOnly = true,
    };
    const WGPURenderPassDescriptor descriptor{
        .colorAttachmentCount = 1,
        .colorAttachments = &color,
        .depthStencilAttachment = &depth,
        .occlusionQuerySet = occlusion,
        .timestampWrites = timestamps ? &*timestamps : nullptr,
    };
    return wgpuCommandEncoderBeginRenderPass(encoder, &descriptor);
}

// Releases a scene's GPU resources before the renderer and device are destroyed.
class SceneAttachment {
public:
    explicit SceneAttachment(ViewerScene& scene) : scene_(scene) {}
    ~SceneAttachment() { scene_.detach(); }
    SceneAttachment(const SceneAttachment&) = delete;
    SceneAttachment& operator=(const SceneAttachment&) = delete;

private:
    ViewerScene& scene_;
};

} // namespace

// One frame of the swap chain to a file (--capture).
struct FrameCapture {
    WGPUBuffer buffer = nullptr;
    std::uint32_t width = 0, height = 0, row_bytes = 0;
};

[[nodiscard]] FrameCapture begin_capture(const WGPUDevice device, const WGPUCommandEncoder encoder, const WGPUTexture texture,
                                         std::uint32_t width, std::uint32_t height, const std::uint32_t texel_bytes = 4) {
    // No more than the texture has (an upscaler's frame is smaller than the window's).
    if (texture) {
        width = (std::min)(width, wgpuTextureGetWidth(texture));
        height = (std::min)(height, wgpuTextureGetHeight(texture));
    }
    FrameCapture shot{.width = width, .height = height, .row_bytes = (width * texel_bytes + 255) / 256 * 256};
    const WGPUBufferDescriptor descriptor{.usage = WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst,
                                          .size = static_cast<std::uint64_t>(shot.row_bytes) * height};
    shot.buffer = wgpuDeviceCreateBuffer(device, &descriptor);
    if (!shot.buffer) return shot;
    const WGPUTexelCopyTextureInfo source{.texture = texture};
    const WGPUTexelCopyBufferInfo target{.layout = {.bytesPerRow = shot.row_bytes, .rowsPerImage = height}, .buffer = shot.buffer};
    const WGPUExtent3D size{.width = width, .height = height, .depthOrArrayLayers = 1};
    wgpuCommandEncoderCopyTextureToBuffer(encoder, &source, &target, &size);
    return shot;
}

// Waits for the copy: the frame as a binary PPM's bytes, none if not mapped.
[[nodiscard]] std::vector<char> capture_ppm(const renderer::WgpuDeviceContext& context, const FrameCapture& shot, const WGPUTextureFormat format) {
    std::vector<char> ppm;
    bool mapped = false;
    bool done = false;
    struct State {
        bool* mapped;
        bool* done;
    } state{&mapped, &done};
    const WGPUBufferMapCallbackInfo callback{
        .mode = WGPUCallbackMode_AllowProcessEvents,
        .callback = [](const WGPUMapAsyncStatus status, WGPUStringView, void* data, void*) {
            auto* s = static_cast<State*>(data);
            *s->mapped = status == WGPUMapAsyncStatus_Success;
            *s->done = true;
        },
        .userdata1 = &state,
    };
    wgpuBufferMapAsync(shot.buffer, WGPUMapMode_Read, 0, static_cast<std::size_t>(shot.row_bytes) * shot.height, callback);
    for (int i = 0; i < 1000 && !done; ++i) {
        wgpuDevicePoll(context.device(), true, nullptr);
        wgpuInstanceProcessEvents(context.instance());
    }
    if (mapped) {
        const auto* bytes = static_cast<const std::uint8_t*>(
            wgpuBufferGetConstMappedRange(shot.buffer, 0, static_cast<std::size_t>(shot.row_bytes) * shot.height));
        if (bytes) {
            const auto header = "P6\n" + std::to_string(shot.width) + ' ' + std::to_string(shot.height) + "\n255\n";
            ppm.reserve(header.size() + static_cast<std::size_t>(shot.width) * shot.height * 3);
            ppm.insert(ppm.end(), header.begin(), header.end());
            const bool bgra = format == WGPUTextureFormat_BGRA8Unorm || format == WGPUTextureFormat_BGRA8UnormSrgb;
            for (std::uint32_t y = 0; y < shot.height; ++y) {
                const auto* line = bytes + static_cast<std::size_t>(y) * shot.row_bytes;
                for (std::uint32_t x = 0; x < shot.width; ++x) {
                    ppm.push_back(static_cast<char>(line[x * 4 + (bgra ? 2 : 0)]));
                    ppm.push_back(static_cast<char>(line[x * 4 + 1]));
                    ppm.push_back(static_cast<char>(line[x * 4 + (bgra ? 0 : 2)]));
                }
            }
        }
        wgpuBufferUnmap(shot.buffer);
    }
    wgpuBufferRelease(shot.buffer);
    return ppm;
}

[[nodiscard]] bool write_ppm(const std::vector<char>& ppm, const std::string& path) {
    if (ppm.empty()) return false;
    std::ofstream out(path, std::ios::binary);
    out.write(ppm.data(), static_cast<std::streamsize>(ppm.size()));
    return static_cast<bool>(out);
}

[[nodiscard]] bool write_png_file(const std::string& png, const std::filesystem::path& path) {
    if (png.empty()) return false;
    std::error_code error;
    std::filesystem::create_directories(path.parent_path(), error);
    std::ofstream out(path, std::ios::binary);
    out.write(png.data(), static_cast<std::streamsize>(png.size()));
    return static_cast<bool>(out);
}

// Waits for the copy and writes a binary PPM.
[[nodiscard]] bool finish_capture(const renderer::WgpuDeviceContext& context, const FrameCapture& shot, const WGPUTextureFormat format,
                                  const std::string& path) {
    return write_ppm(capture_ppm(context, shot, format), path);
}

// --capture-series: frame `index`'s path, -000... before the extension.
[[nodiscard]] std::string series_path(const std::string& path, const std::uint32_t index) {
    char number[16];
    std::snprintf(number, sizeof(number), "-%03u", index);
    const auto dot = path.find_last_of('.');
    const auto slash = path.find_last_of("/\\");
    if (dot == std::string::npos || (slash != std::string::npos && dot < slash)) return path + number;
    return path.substr(0, dot) + number + path.substr(dot);
}

// The light shafts' image of a captured frame (RGBA16Float, scene-linear):
// how bright they are, for tuning them by numbers.
// The HDR frame's light (--capture with --hdr): its luminance in linear
// light (a gamma 2.2 frame decoded, so the two encodings compare), over the
// whole frame and its regions: the mean, the median, the 10th, 90th and 99th
// percentiles and the most.
void report_hdr_frame(const renderer::WgpuDeviceContext& context, const FrameCapture& shot, const bool linear) {
    bool mapped = false, done = false;
    struct State {
        bool* mapped;
        bool* done;
    } state{&mapped, &done};
    const WGPUBufferMapCallbackInfo callback{
        .mode = WGPUCallbackMode_AllowProcessEvents,
        .callback = [](const WGPUMapAsyncStatus status, WGPUStringView, void* data, void*) {
            auto* s = static_cast<State*>(data);
            *s->mapped = status == WGPUMapAsyncStatus_Success;
            *s->done = true;
        },
        .userdata1 = &state,
    };
    const auto size = static_cast<std::size_t>(shot.row_bytes) * shot.height;
    wgpuBufferMapAsync(shot.buffer, WGPUMapMode_Read, 0, size, callback);
    for (int i = 0; i < 1000 && !done; ++i) {
        wgpuDevicePoll(context.device(), true, nullptr);
        wgpuInstanceProcessEvents(context.instance());
    }
    if (mapped) {
        const auto* bytes = static_cast<const std::uint8_t*>(wgpuBufferGetConstMappedRange(shot.buffer, 0, size));
        const auto half = [](const std::uint16_t h) {
            const std::uint32_t sign = (h >> 15) & 1u, exponent = (h >> 10) & 31u, mantissa = h & 1023u;
            float v = 0.0f;
            if (exponent == 0) v = std::ldexp(static_cast<float>(mantissa), -24);
            else if (exponent < 31) v = std::ldexp(static_cast<float>(mantissa | 1024u), static_cast<int>(exponent) - 25);
            else v = 65504.0f;
            return sign ? -v : v;
        };
        // Regions: the frame, its top, middle and bottom thirds, its middle ninth.
        constexpr const char* names[] = {"frame", "top", "middle", "bottom", "centre"};
        std::array<std::vector<float>, 5> values;
        for (auto& v : values) v.reserve(static_cast<std::size_t>(shot.width) * shot.height / 3);
        for (std::uint32_t y = 0; y < shot.height; ++y) {
            const auto* line = bytes + static_cast<std::size_t>(y) * shot.row_bytes;
            const std::size_t third = (std::min)(static_cast<std::size_t>(y) * 3 / shot.height, std::size_t{2});
            for (std::uint32_t x = 0; x < shot.width; ++x) {
                std::uint16_t c[3];
                std::memcpy(c, line + static_cast<std::size_t>(x) * 8u, sizeof c);
                float rgb[3];
                for (int k = 0; k < 3; ++k) {
                    const float stored = (std::max)(half(c[k]), 0.0f);
                    rgb[k] = linear ? stored : std::pow(stored, 2.2f);
                }
                const float luma = 0.2126f * rgb[0] + 0.7152f * rgb[1] + 0.0722f * rgb[2];
                values[0].push_back(luma);
                values[1 + third].push_back(luma);
                if (x * 3 / shot.width == 1 && third == 1) values[4].push_back(luma);
            }
        }
        std::cout << "hdr frame (" << (linear ? "linear" : "gamma 2.2, decoded") << ", linear luminance):";
        for (std::size_t r = 0; r < values.size(); ++r) {
            auto& v = values[r];
            if (v.empty()) continue;
            double sum = 0.0;
            for (const float l : v) sum += l;
            const auto at = [&v](const double share) {
                const auto k = static_cast<std::size_t>(share * static_cast<double>(v.size() - 1));
                std::nth_element(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(k), v.end());
                return v[k];
            };
            const double mean = sum / static_cast<double>(v.size());
            const float p10 = at(0.10), median = at(0.50), p90 = at(0.90), p99 = at(0.99);
            const float most = *std::max_element(v.begin(), v.end());
            std::printf(" %s mean %.4f median %.4f p10 %.4f p90 %.4f p99 %.4f max %.3f;", names[r], mean, median, p10, p90, p99, most);
        }
        std::cout << std::endl;
        wgpuBufferUnmap(shot.buffer);
    }
    wgpuBufferRelease(shot.buffer);
}

void report_light_shafts(const renderer::WgpuDeviceContext& context, const FrameCapture& shot) {
    bool mapped = false, done = false;
    struct State {
        bool* mapped;
        bool* done;
    } state{&mapped, &done};
    const WGPUBufferMapCallbackInfo callback{
        .mode = WGPUCallbackMode_AllowProcessEvents,
        .callback = [](const WGPUMapAsyncStatus status, WGPUStringView, void* data, void*) {
            auto* s = static_cast<State*>(data);
            *s->mapped = status == WGPUMapAsyncStatus_Success;
            *s->done = true;
        },
        .userdata1 = &state,
    };
    const auto size = static_cast<std::size_t>(shot.row_bytes) * shot.height;
    wgpuBufferMapAsync(shot.buffer, WGPUMapMode_Read, 0, size, callback);
    for (int i = 0; i < 1000 && !done; ++i) {
        wgpuDevicePoll(context.device(), true, nullptr);
        wgpuInstanceProcessEvents(context.instance());
    }
    if (mapped) {
        const auto* bytes = static_cast<const std::uint8_t*>(wgpuBufferGetConstMappedRange(shot.buffer, 0, size));
        const auto half = [](const std::uint16_t h) {
            const std::uint32_t sign = (h >> 15) & 1u, exponent = (h >> 10) & 31u, mantissa = h & 1023u;
            float v = 0.0f;
            if (exponent == 0) v = std::ldexp(static_cast<float>(mantissa), -24);
            else if (exponent < 31) v = std::ldexp(static_cast<float>(mantissa | 1024u), static_cast<int>(exponent) - 25);
            else v = 65504.0f;
            return sign ? -v : v;
        };
        double sum = 0.0, top = 0.0;
        std::size_t over = 0, strong = 0;
        std::array<double, 3> rows{}; // the top, middle and bottom thirds
        for (std::uint32_t y = 0; y < shot.height; ++y) {
            const auto* line = bytes + static_cast<std::size_t>(y) * shot.row_bytes;
            for (std::uint32_t x = 0; x < shot.width; ++x) {
                std::uint16_t c[3];
                std::memcpy(c, line + static_cast<std::size_t>(x) * 8u, sizeof c);
                const double luma = 0.2126 * half(c[0]) + 0.7152 * half(c[1]) + 0.0722 * half(c[2]);
                sum += luma;
                top = (std::max)(top, luma);
                over += luma > 0.01;
                strong += luma > 0.05;
                rows[(std::min)(static_cast<std::size_t>(y) * 3 / shot.height, std::size_t{2})] += luma;
            }
        }
        const double count = static_cast<double>(shot.width) * shot.height;
        std::cout << "light shafts: mean " << sum / count << ", max " << top << ", over 0.01 " << 100.0 * static_cast<double>(over) / count
                  << " %, over 0.05 " << 100.0 * static_cast<double>(strong) / count << " %; thirds top / middle / bottom "
                  << rows[0] / (count / 3) << " / " << rows[1] / (count / 3) << " / " << rows[2] / (count / 3) << std::endl;
        wgpuBufferUnmap(shot.buffer);
    }
    wgpuBufferRelease(shot.buffer);
}

// What ReShade makes of the exported depth with RESHADE_DEPTH_INPUT_IS_REVERSED 1,
// RESHADE_DEPTH_MULTIPLIER 1/near and RESHADE_DEPTH_LINEARIZATION_FAR_PLANE
// 1000 (ReShade.fxh GetLinearizedDepth), against the true distance.
void report_reshade_depth(const renderer::WgpuDeviceContext& context, const FrameCapture& shot, const float near_plane,
                          const float far_plane) {
    bool mapped = false, done = false;
    struct State {
        bool* mapped;
        bool* done;
    } state{&mapped, &done};
    const WGPUBufferMapCallbackInfo callback{
        .mode = WGPUCallbackMode_AllowProcessEvents,
        .callback = [](const WGPUMapAsyncStatus status, WGPUStringView, void* data, void*) {
            auto* s = static_cast<State*>(data);
            *s->mapped = status == WGPUMapAsyncStatus_Success;
            *s->done = true;
        },
        .userdata1 = &state,
    };
    const auto size = static_cast<std::size_t>(shot.row_bytes) * shot.height;
    wgpuBufferMapAsync(shot.buffer, WGPUMapMode_Read, 0, size, callback);
    for (int i = 0; i < 1000 && !done; ++i) {
        wgpuDevicePoll(context.device(), true, nullptr);
        wgpuInstanceProcessEvents(context.instance());
    }
    if (mapped) {
        const auto* bytes = static_cast<const std::uint8_t*>(wgpuBufferGetConstMappedRange(shot.buffer, 0, size));
        const auto at = [&](const std::uint32_t x, const std::uint32_t y) {
            float d = 0.0f;
            std::memcpy(&d, bytes + static_cast<std::size_t>(y) * shot.row_bytes + x * 4u, 4);
            return d;
        };
        constexpr float far_reshade = 1000.0f;
        const auto reshade_metres = [&](const float d) {
            const float x = 1.0f - d / near_plane;
            return x / (far_reshade - x * (far_reshade - 1.0f)) * far_reshade;
        };
        // Reversed Z (glm perspectiveRH_ZO with near and far swapped).
        const auto true_metres = [&](const float d) { return near_plane * far_plane / (d * (far_plane - near_plane) + near_plane); };
        std::size_t sky = 0;
        for (std::uint32_t y = 0; y < shot.height; ++y)
            for (std::uint32_t x = 0; x < shot.width; ++x) sky += at(x, y) <= 0.0f;
        std::cout << "reshade depth: " << shot.width << "x" << shot.height << ", sky "
                  << 100.0 * static_cast<double>(sky) / (static_cast<double>(shot.width) * shot.height) << " %";
        for (const auto& [name, fy] : {std::pair{"centre", 0.5f}, std::pair{"lower", 0.8f}, std::pair{"bottom", 0.97f}}) {
            const float d = at(shot.width / 2, static_cast<std::uint32_t>(fy * static_cast<float>(shot.height - 1)));
            std::cout << ", " << name << ' ';
            if (d <= 0.0f)
                std::cout << "sky";
            else
                std::cout << reshade_metres(d) << " m (true " << true_metres(d) << " m)";
        }
        std::cout << std::endl;
        wgpuBufferUnmap(shot.buffer);
    } else {
        std::cout << "reshade depth: readback failed" << std::endl;
    }
    wgpuBufferRelease(shot.buffer);
}

// A binary PPM's picture (capture_ppm) as a PNG's bytes, "" when it is not one.
[[nodiscard]] std::string ppm_to_png(const std::vector<char>& ppm) {
    unsigned width = 0, height = 0, most = 0;
    int header = 0;
    if (ppm.size() < 11 || std::sscanf(std::string(ppm.data(), (std::min)(ppm.size(), std::size_t{64})).c_str(), "P6 %u %u %u%n", &width, &height,
                                       &most, &header)
                               != 3)
        return {};
    const std::size_t start = static_cast<std::size_t>(header) + 1; // one white space after the maximum
    if (most != 255 || width == 0 || height == 0 || ppm.size() < start + static_cast<std::size_t>(width) * height * 3) return {};
    std::vector<std::uint8_t> rgba(static_cast<std::size_t>(width) * height * 4);
    for (std::size_t i = 0; i < static_cast<std::size_t>(width) * height; ++i) {
        for (std::size_t c = 0; c < 3; ++c) rgba[i * 4 + c] = static_cast<std::uint8_t>(ppm[start + i * 3 + c]);
        rgba[i * 4 + 3] = 255;
    }
    return formats::encode_png(width, height, rgba);
}

#ifdef OPENRTS_HAS_IMGUI
// The map editor's side of the viewer (docs/editor.md, stage 1).

// The camera's look as a compass (degrees: 0 north, 90 east), MCP's.
[[nodiscard]] double compass_degrees(const ViewerCamera& camera) {
    // forward() is (-sin yaw, ., -cos yaw) in x east, z north: yaw + 180 degrees.
    double degrees = std::fmod(static_cast<double>(glm::degrees(camera.yaw)) + 180.0, 360.0);
    if (degrees < 0.0) degrees += 360.0;
    return degrees;
}

// Where the camera is, a line of the status bar.
[[nodiscard]] std::string editor_camera_place(const ViewerScene& scene, const ViewerCamera& camera) {
    const auto origin = scene.origin();
    if (!origin) return {};
    const auto at = renderer::route_position(camera.eye(), *origin);
    return trf("tile %d %d, x %.1f z %.1f, height %.1f m, looking %.0f degrees", at.tile_x, at.tile_z, at.x, at.z, at.y,
               compass_degrees(camera));
}

// The live world's points (docs/editor.md 3.1): a route place in the scene's
// metres from its origin.
[[nodiscard]] glm::vec3 editor_scene_point(const formats::RoutePosition& origin, const formats::RoutePosition& place) {
    constexpr double tile_size = formats::route_tile_size;
    return {static_cast<float>((place.tile_x - origin.tile_x) * tile_size + place.x - origin.x), static_cast<float>(place.y - origin.y),
            static_cast<float>((place.tile_z - origin.tile_z) * tile_size + place.z - origin.z)};
}

// The ground at a scene point: its height and normal (by its heights half a
// metre round it).
[[nodiscard]] std::optional<editor::SurfaceHit> editor_ground_hit(const ViewerScene& scene, const formats::RoutePosition& origin,
                                                                  const glm::vec3& local) {
    const auto height = scene.editor_ground(local);
    if (!height) return std::nullopt;
    editor::SurfaceHit hit;
    hit.place = renderer::route_position({local.x, *height, local.z}, origin);
    const auto east = scene.editor_ground(local + glm::vec3{0.5f, 0.0f, 0.0f});
    const auto west = scene.editor_ground(local - glm::vec3{0.5f, 0.0f, 0.0f});
    const auto north = scene.editor_ground(local + glm::vec3{0.0f, 0.0f, 0.5f});
    const auto south = scene.editor_ground(local - glm::vec3{0.0f, 0.0f, 0.5f});
    if (east && west && north && south) hit.normal = glm::normalize(glm::vec3{*west - *east, 1.0f, *south - *north});
    return hit;
}

// The ground under a point of the Edit picture (0..1 from its top left): its
// ray from the Edit camera as last drawn, marched to the ground and halved.
[[nodiscard]] std::optional<editor::SurfaceHit> editor_ground_under(const ViewerScene& scene, const editor::EditCamera& camera, const float x,
                                                                    const float y) {
    if (!camera.valid) return std::nullopt;
    const float half = std::tan(camera.fov * 0.5f);
    const glm::vec3 seen{(x * 2.0f - 1.0f) * half * camera.aspect, (1.0f - y * 2.0f) * half, -1.0f};
    const glm::mat4 to_scene = glm::inverse(camera.view);
    const glm::vec3 eye{to_scene[3]};
    const glm::vec3 direction = glm::normalize(glm::vec3{to_scene * glm::vec4{seen, 0.0f}});
    const auto above = [&](const float t) -> std::optional<bool> {
        const auto at = eye + direction * t;
        const auto ground = scene.editor_ground(at);
        if (!ground) return std::nullopt;
        return at.y > *ground;
    };
    float last = 0.0f;
    for (float t = 0.25f; t < 6000.0f; t += 0.25f + t * 0.02f) {
        const auto over = above(t);
        if (!over) {
            last = t;
            continue;
        }
        if (*over) {
            last = t;
            continue;
        }
        // Between `last` (over or unknown) and `t` (under): halved.
        float a = last, b = t;
        for (int i = 0; i < 24; ++i) {
            const float m = (a + b) * 0.5f;
            const auto o = above(m);
            if (o && !*o) b = m;
            else a = m;
        }
        return editor_ground_hit(scene, camera.origin, eye + direction * b);
    }
    return std::nullopt;
}

// The game's state for MCP (a JSON object): the route, the cameras' places,
// the inspector's choice, the clock.
[[nodiscard]] std::string editor_game_state(const ViewerScene& scene, const ViewerCamera& shown, const ViewerCamera& edit_camera,
                                            const ClockControls& clock, const PanelState& panel, const bool session) {
    namespace json5 = core::json5;
    const auto place_of = [&](const ViewerCamera& camera) {
        const auto origin = scene.origin();
        if (!origin) return mcp::null_value();
        const auto at = renderer::route_position(camera.eye(), *origin);
        return mcp::object_value({
            {"tile_x", mcp::number_value(at.tile_x)},
            {"tile_z", mcp::number_value(at.tile_z)},
            {"x", mcp::number_value(std::round(at.x * 100.0) / 100.0)},
            {"y", mcp::number_value(std::round(at.y * 100.0) / 100.0)},
            {"z", mcp::number_value(std::round(at.z * 100.0) / 100.0)},
            {"yaw", mcp::number_value(std::round(compass_degrees(camera) * 10.0) / 10.0)},
            {"pitch", mcp::number_value(std::round(static_cast<double>(glm::degrees(camera.pitch)) * 10.0) / 10.0)},
        });
    };
    const auto loading = scene.loading();
    const auto seconds = static_cast<long long>(clock.time_of_day) % 86400;
    char time[16];
    std::snprintf(time, sizeof time, "%02lld:%02lld:%02lld", seconds / 3600, seconds % 3600 / 60, seconds % 60);
    const auto state = mcp::object_value({
        {"route", mcp::string_value(loading.title)},
        {"loaded", mcp::boolean_value(loading.done)},
        {"view_camera", place_of(shown)},
        {"edit_camera", place_of(edit_camera)},
        {"selection", mcp::string_value(scene.editor_selection())},
        {"session", mcp::boolean_value(session)},
        {"time_of_day", mcp::string_value(time)},
        {"time_speed", mcp::number_value(clock.speed)},
        {"game_pace", mcp::number_value(clock.pace)},
        {"fps", mcp::number_value(std::round(panel.stats.fps()))},
    });
    return json5::write(state, {.strict = true});
}

// The log's last lines (level 0 all, 1 warnings and errors, 2 errors),
// those with `filter` in them (any case), oldest first.
[[nodiscard]] std::string editor_log_tail(const int lines, const int level, const std::string& filter) {
    const auto lower = [](std::string text) {
        for (auto& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return text;
    };
    const auto needle = lower(filter);
    const auto kept = log_lines_from(0);
    std::vector<const LogLine*> chosen;
    for (auto it = kept.lines.rbegin(); it != kept.lines.rend() && static_cast<int>(chosen.size()) < lines; ++it) {
        if (level == 1 && it->level == LogLevel::info) continue;
        if (level == 2 && it->level != LogLevel::error) continue;
        if (!needle.empty() && lower(it->text).find(needle) == std::string::npos) continue;
        chosen.push_back(&*it);
    }
    std::string out;
    for (auto it = chosen.rbegin(); it != chosen.rend(); ++it) {
        char at[32];
        std::snprintf(at, sizeof at, "%9.2f  ", (*it)->seconds);
        out += at;
        out += (*it)->text;
        out += '\n';
    }
    return out.empty() ? std::string("(no such lines)") : out;
}

// MCP's set_camera: the Edit camera at a route place ("" done, else why not).
[[nodiscard]] std::string editor_set_camera(ViewerCamera& camera, const formats::RoutePosition& origin, const core::json5::Value& place) {
    const auto get = [&](const char* name) -> std::optional<double> {
        const auto* value = place.find(name);
        if (value && value->is_number() && std::isfinite(value->number)) return value->number;
        return std::nullopt;
    };
    const auto tile_x = get("tile_x"), tile_z = get("tile_z"), x = get("x"), y = get("y"), z = get("z");
    if (!tile_x || !tile_z || !x || !y || !z) return "tile_x, tile_z, x, y and z are wanted, as numbers";
    constexpr double tile = formats::route_tile_size;
    const glm::dvec3 local{(*tile_x - origin.tile_x) * tile + *x - origin.x, *y - origin.y, (*tile_z - origin.tile_z) * tile + *z - origin.z};
    if (std::abs(local.x) > 500000.0 || std::abs(local.z) > 500000.0) return "the place is more than 500 km from the view";
    camera.fly = true;
    camera.position = glm::vec3(local);
    if (const auto yaw = get("yaw")) camera.yaw = static_cast<float>(glm::radians(*yaw - 180.0));
    if (const auto pitch = get("pitch")) camera.pitch = std::clamp(static_cast<float>(glm::radians(*pitch)), -1.55f, 1.55f);
    camera.target = camera.position + camera.forward() * camera.distance;
    return {};
}

// The Edit tab's mouse: `orbit` (Alt and the left button) turns the view
// round a point 20 m ahead, `pan` (the middle button) moves it sideways and
// up, the world following the cursor.
void editor_orbit_pan(ViewerCamera& camera, const bool orbit, const bool pan, const float dx, const float dy, const float speed) {
    if (dx == 0.0f && dy == 0.0f) return;
    camera.fly = true;
    if (orbit) {
        constexpr float reach = 20.0f;
        const glm::vec3 pivot = camera.position + camera.forward() * reach;
        camera.rotate(dx, dy);
        camera.position = pivot - camera.forward() * reach;
    } else if (pan) {
        // As the free camera's D moves it (ViewerCamera::move): the screen's right.
        const glm::vec3 right{-std::cos(camera.yaw), 0.0f, std::sin(camera.yaw)};
        const glm::vec3 up = glm::cross(camera.forward(), right);
        const float step = 0.03f * speed;
        camera.position += (up * dy - right * dx) * step;
    }
    camera.target = camera.position + camera.forward() * camera.distance;
}
#endif

namespace {
std::optional<EditorRestart> editor_restart_wanted;
bool benchmark_msaa_part_wanted = false; // the A/B run's first start written
} // namespace

std::optional<EditorRestart> take_editor_restart() {
    return std::exchange(editor_restart_wanted, std::nullopt);
}

bool take_benchmark_msaa_part() { return std::exchange(benchmark_msaa_part_wanted, false); }

int run_window_viewer(ViewerScene& scene, const WindowOptions& options) {
    // The interface language chosen last time (Russian by default), before
    // the log's first line: the log is in it too.
    set_ui_language(remembered("language").value_or("ru") == "en" ? UiLanguage::english : UiLanguage::russian);
    // The graphics API: --backend for this run, else the remembered choice.
    // The menu always on the automatic choice: an API chosen for the game
    // that fails (its driver crashes, the window stays black) must not lock
    // the player out of the menu where it is changed.
    auto backend = options.backend;
    if (!backend && !options.menu) {
        if (const auto key = remembered("backend")) backend = renderer::parse_graphics_backend(*key);
    }
    // VR: the eyes' textures are shared with Vulkan only.
    if (options.vr && !options.editor) backend = renderer::GraphicsBackend::vulkan;
    // Said, so a log shows a chosen API apart from the automatic one (a
    // tester's log had OpenGL and no word of the others: chosen, not tried).
    {
        const auto key = renderer::graphics_backend_key(backend.value_or(renderer::GraphicsBackend::automatic));
        std::cout << trf("Graphics API asked: %s (%s)", std::string(key).c_str(),
                         options.vr && !options.editor ? "VR"
                         : options.backend            ? tr("--backend")
                         : backend                    ? tr("chosen in the settings")
                                                      : tr("the automatic choice"))
                  << std::endl;
    }
    auto context = renderer::create_wgpu_device(backend.value_or(renderer::GraphicsBackend::automatic));
    if (!context.ok()) {
        std::cerr << trf("WebGPU device failed: %s", context.error.c_str()) << '\n';
        return exit_code::device_failed;
    }
    const auto device = context.context.device();
    const auto adapter_names = report_adapter(context.context.adapter());
    const std::string graphics_name = adapter_names.graphics();
    // The card's memory budget (DXGI; Windows only).
    std::unique_ptr<renderer::VideoMemoryProbe> video_memory_probe;
    {
        WGPUAdapterInfo info{};
        wgpuAdapterGetInfo(context.context.adapter(), &info);
        video_memory_probe = std::make_unique<renderer::VideoMemoryProbe>(info.vendorID, info.deviceID);
        wgpuAdapterInfoFreeMembers(info);
    }
    // The driver's version for the benchmark: the API's own text where it
    // has a number, else Windows's (Intel's Vulkan says "Intel driver",
    // Direct3D 12 nothing; testers 2026-12-21).
    const std::string driver_shown = renderer::shown_driver_version(adapter_names.driver, video_memory_probe->driver_version());
    double video_memory_at = 0.0;
    // The use a second or so before (texture_step: how fast it fills).
    std::uint64_t video_memory_sample = 0, video_memory_second_ago = 0;
    double video_memory_sample_at = -1.0e9;
    // OpenGL: the experimental path's compute shaders read depth textures
    // with textureLoad, which wgpu's GLSL output cannot do.
    const bool experimental_supported = renderer::adapter_backend_name(context.context.adapter()).substr(0, 6) != "OpenGL";
    // Its pipelines left unmade there (they would not link on some drivers).
    renderer::experimental_path_possible() = experimental_supported;
    renderer::texture_kinds_by_layers() = !experimental_supported;

    const GlfwSession glfw;
    if (!glfw.ok()) {
        std::cerr << tr("GLFW initialization failed.") << '\n';
        return exit_code::platform_failed;
    }
    const bool capture = !options.capture_path.empty();
    // The main thread watched from the start's steps on (hang_watch.hpp): a
    // step stuck in the video card's driver is said in the log, before the
    // first frames are shown also in a window.
    HangWatch hang_watch(graphics_name, !capture);
    if (capture) {
        // Off the screen and without focus: the user's desktop stays as it is.
        glfwWindowHint(GLFW_FOCUSED, GLFW_FALSE);
        glfwWindowHint(GLFW_FOCUS_ON_SHOW, GLFW_FALSE);
    }
    // The size and place it was left at (not for a capture: its frame is 1280 x 720).
    const std::string placement_key = !options.placement_key.empty() ? options.placement_key : options.menu ? "window_menu" : "window_game";
    WindowPlacement placement;
    if (!capture) {
        if (const auto saved = remembered_placement(placement_key)) {
            placement = *saved;
            if (on_a_monitor(placement)) {
                glfwWindowHint(GLFW_POSITION_X, placement.x);
                glfwWindowHint(GLFW_POSITION_Y, placement.y);
            } else {
                placement.positioned = false;
            }
            glfwWindowHint(GLFW_MAXIMIZED, placement.maximized ? GLFW_TRUE : GLFW_FALSE);
        }
    } else if (options.capture_size) {
        placement.width = options.capture_size->first;
        placement.height = options.capture_size->second;
    }
    const Window window(placement.width, placement.height, options.title.c_str());
    if (!window.get()) return exit_code::window_failed;
    // The window's messages: dragged or sized, it does not stop the frames.
    platform::EventPump events(glfwGetWin32Window(window.get()));
    if (capture) glfwSetWindowPos(window.get(), -20000, -20000);
    std::optional<PlacementKeeper> placement_keeper;
    if (!capture) placement_keeper.emplace(placement_key, placement);

    ViewerCamera camera;
    CameraInput input{.camera = &camera};
    close_target = &scene;
    struct CloseTargetGone {
        ~CloseTargetGone() { close_target = nullptr; }
    } close_target_gone;
    install_input_callbacks(window.get(), input);
    // The gamepad (gamepad.hpp), its keys as viewer_state.ini's gamepad_* give them.
    Gamepad game_pad(remembered_pad_bindings());
    gamepad = &game_pad;
    struct GamepadGone {
        ~GamepadGone() { gamepad = nullptr; }
    } gamepad_gone;

    // The map editor on OpenGL draws without MSAA: wgpu gives a multisampled
    // texture that is read no storage there, so a frame with such a depth
    // stays black, and the marks on the ground (the brush, the overlays, the
    // map's lines) read the depth.
    const bool editor_without_msaa = options.editor && !experimental_supported && options.msaa > 1;
    renderer::render_sample_count() = editor_without_msaa ? 1u : renderer::supported_sample_count(context.context, options.msaa);
    if (editor_without_msaa) std::cout << tr("OpenGL: the map editor draws without MSAA") << std::endl;
    // The map editor always with the HDR frame: its material views
    // (docs/editor.md, 1.9) read it.
    renderer::scene_hdr() = (options.hdr || options.editor) && !options.menu;
    if (options.hdr_linear) renderer::linear_hdr() = *options.hdr_linear;
    if (renderer::scene_hdr()) std::cout << tr("HDR frame: Rgba16Float, tone curve (AgX in the experimental path)") << std::endl;
    const std::uint32_t samples = renderer::render_sample_count();
    if (samples > 1)
        std::cout << trf("antialiasing: %ux MSAA, alpha-to-coverage", samples);
    else
        std::cout << tr("antialiasing: off");
    if (samples != options.msaa && !editor_without_msaa) std::cout << trf(" (%ux asked: not offered by this device)", options.msaa);
    std::cout << trf(", anisotropy %ux", static_cast<unsigned>(renderer::max_anisotropy)) << std::endl;
    // HDR output (renderer/hdr_output.hpp): with the HDR frame, on DirectX 12
    // or Vulkan (scRGB), not in VR, the menu or a capture.
    // Not in the map editor (its panels show the picture as an image).
    renderer::hdr_output() = options.hdr_output && options.hdr && !options.menu && !capture && !options.vr && !options.editor;
    if (renderer::hdr_output()) {
        // A float swap chain is scRGB on DirectX 12 and on Vulkan (wgpu
        // makes its RGBA16Float one EXTENDED_SRGB_LINEAR, the surface
        // offering it only so: PresentationSurface's check); OpenGL's stays SDR.
        WGPUAdapterInfo info{};
        wgpuAdapterGetInfo(context.context.adapter(), &info);
        const bool scrgb = info.backendType == WGPUBackendType_D3D12 || info.backendType == WGPUBackendType_Vulkan;
        wgpuAdapterInfoFreeMembers(info);
        if (!scrgb) {
            std::cout << tr("HDR output: DirectX 12 or Vulkan only (the graphics API in the launcher), SDR output") << std::endl;
            renderer::hdr_output() = false;
        }
    }
    if (options.hdr_paper_white) renderer::hdr_paper_white() = std::clamp(*options.hdr_paper_white, 80.0f, 600.0f);
    if (options.hdr_peak) renderer::hdr_peak() = std::clamp(*options.hdr_peak, 200.0f, 10000.0f);
    PresentationSurface surface(context.context, window.get(), capture, options.editor);
    if (renderer::hdr_output())
        std::cout << trf("HDR output: scRGB, paper white %g nits, peak %g nits", static_cast<double>(renderer::hdr_paper_white()),
                         static_cast<double>(renderer::hdr_peak()))
                  << std::endl;
    std::unique_ptr<renderer::UiCompositor> ui_compositor;
    std::unique_ptr<renderer::HdrCalibration> hdr_calibration;
    if (renderer::hdr_output()) {
        ui_compositor = std::make_unique<renderer::UiCompositor>(device, surface.format());
        hdr_calibration = std::make_unique<renderer::HdrCalibration>(device, surface.format());
    }
    if (!surface.ok()) return exit_code::surface_failed;
#ifdef OPENRTS_HAS_XR
    std::unique_ptr<VrSession> vr;
    if (options.vr && !options.editor) {
        std::string error;
        if (options.vr_fake) {
            // A Quest 3's recommended eye (2064 x 2208) times the scale.
            const auto w = options.vr_fake_width ? options.vr_fake_width : static_cast<std::uint32_t>(2064.0f * options.vr_scale);
            const auto h = options.vr_fake_height ? options.vr_fake_height : static_cast<std::uint32_t>(2208.0f * options.vr_scale);
            vr = VrSession::start_fake(device, surface.format(), w, h, 3);
        } else {
            vr = VrSession::start(context.context.instance(), device, surface.format(), options.vr_scale, error);
        }
        if (!vr) std::cerr << trf("VR off: %s", error.c_str()) << std::endl;
    }
    bool vr_recenter_down = false;
#else
    if (options.vr) std::cerr << tr("VR off: this build has no OpenXR (openRTS's wgpu-native, docs/vr.md)") << std::endl;
#endif

#ifdef OPENRTS_HAS_IMGUI
    // The map editor's interface goes over the window in a pass of its own
    // too (the game's picture is drawn into the panel's textures).
#ifdef OPENRTS_HAS_XR
    const bool overlay_own_pass = renderer::scene_hdr() || vr != nullptr || options.editor;
#else
    const bool overlay_own_pass = renderer::scene_hdr() || options.editor;
#endif
    const DebugOverlay overlay(window.get(), device, renderer::hdr_output() ? renderer::hdr_ui_format : surface.format(), options.menu,
                               overlay_own_pass, options.editor);
    if (!overlay.ok()) {
        std::cerr << tr("ImGui initialization failed.") << '\n';
        return exit_code::renderer_failed;
    }
    // The loading screen while the viewer starts (the renderer's pipelines,
    // the effects, the sound, the scene's GPU side: seconds on a cold
    // shader cache) until the scene's own: the window, made hidden, shows
    // with it, not white as Windows leaves a window not yet drawn (it
    // dazzled, 2026-11-20). `stage`: English, for tr().
    const std::string startup_title = scene.loading().title;
    const std::string startup_picture = scene.loading().picture;
    const auto startup_frame = [&](const char* stage) {
        hang_watch.beat(stage, 120);
        events.poll(glfwPollEvents);
        int width = 0, height = 0;
        glfwGetFramebufferSize(window.get(), &width, &height);
        if (width <= 0 || height <= 0) return;
        surface.resize(static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height));
        const auto texture = surface.acquire();
        if (!texture) return;
        overlay.build_startup(startup_title, startup_picture, scene.vfs(), stage);
        const auto view = wgpuTextureCreateView(texture, nullptr);
        const auto encoder = wgpuDeviceCreateCommandEncoder(device, nullptr);
        constexpr glm::vec4 dark{22.0f / 255.0f, 24.0f / 255.0f, 29.0f / 255.0f, 1.0f};
        WGPURenderPassEncoder pass = nullptr;
        if (ui_compositor) {
            // HDR output: black, the panels into their own target, laid over.
            const WGPURenderPassColorAttachment clear_colour{
                .view = view,
                .depthSlice = WGPU_DEPTH_SLICE_UNDEFINED,
                .loadOp = WGPULoadOp_Clear,
                .storeOp = WGPUStoreOp_Store,
                .clearValue = {.r = 0.0, .g = 0.0, .b = 0.0, .a = 1.0},
            };
            const WGPURenderPassDescriptor clear_descriptor{.colorAttachmentCount = 1, .colorAttachments = &clear_colour};
            const auto clear = wgpuCommandEncoderBeginRenderPass(encoder, &clear_descriptor);
            wgpuRenderPassEncoderEnd(clear);
            wgpuRenderPassEncoderRelease(clear);
            const WGPURenderPassColorAttachment colour{
                .view = ui_compositor->target(surface.width(), surface.height()),
                .depthSlice = WGPU_DEPTH_SLICE_UNDEFINED,
                .loadOp = WGPULoadOp_Clear,
                .storeOp = WGPUStoreOp_Store,
                .clearValue = {.r = dark.r, .g = dark.g, .b = dark.b, .a = 1.0},
            };
            const WGPURenderPassDescriptor descriptor{.colorAttachmentCount = 1, .colorAttachments = &colour};
            pass = wgpuCommandEncoderBeginRenderPass(encoder, &descriptor);
        } else if (overlay_own_pass) {
            // ImGui draws in a pass of its own then (HDR, VR): no depth, one sample.
            const WGPURenderPassColorAttachment colour{
                .view = view,
                .depthSlice = WGPU_DEPTH_SLICE_UNDEFINED,
                .loadOp = WGPULoadOp_Clear,
                .storeOp = WGPUStoreOp_Store,
                .clearValue = {.r = dark.r, .g = dark.g, .b = dark.b, .a = 1.0},
            };
            const WGPURenderPassDescriptor descriptor{.colorAttachmentCount = 1, .colorAttachments = &colour};
            pass = wgpuCommandEncoderBeginRenderPass(encoder, &descriptor);
        } else {
            pass = begin_main_pass(encoder, {.color = view, .depth = surface.depth_view(), .msaa = surface.msaa_view()}, dark, std::nullopt,
                                   nullptr);
        }
        overlay.render(pass);
        wgpuRenderPassEncoderEnd(pass);
        wgpuRenderPassEncoderRelease(pass);
        if (ui_compositor) ui_compositor->compose(encoder, view, renderer::hdr_paper_white());
        const auto commands = renderer::finish_commands(encoder);
        const auto queue = wgpuDeviceGetQueue(device);
        if (commands) wgpuQueueSubmit(queue, 1, &commands);
        wgpuQueueRelease(queue);
        if (commands) wgpuCommandBufferRelease(commands);
        wgpuCommandEncoderRelease(encoder);
        surface.present();
        wgpuTextureViewRelease(view);
        wgpuTextureRelease(texture);
    };
#else
    const auto startup_frame = [&](const char* stage) { hang_watch.beat(stage, 120); };
#endif
    // Drawn, shown, drawn again (what a hidden window was given may not stay).
    startup_frame("Starting the graphics");
    glfwShowWindow(window.get());
    startup_frame("Starting the graphics");

    // The shaders' pipelines take long on some drivers (a Radeon's D3D12 sat
    // minutes here): the log says how long.
    const auto shaders_started = std::chrono::steady_clock::now();
    const auto seconds_since = [](const std::chrono::steady_clock::time_point from) {
        return std::chrono::duration<double>(std::chrono::steady_clock::now() - from).count();
    };
    renderer::ModelRenderer renderer(device, surface.scene_format());
    std::cout << trf("graphics: the models' shaders ready in %.2f s", seconds_since(shaders_started)) << std::endl;
    std::unique_ptr<renderer::ToneMapper> tone;
    std::unique_ptr<renderer::TemporalAA> temporal_aa;
    SideMirrorViews side_mirrors(device, surface.scene_format()); // the trains' side mirrors
    std::unique_ptr<renderer::MotionVectors> motion_vectors; // the jitter and the screen's motion (TAA, the upscalers)
    renderer::MovingCars moving_cars;                        // the trains' cars' moves frame to frame (motion, the rays' light kept)
    std::unique_ptr<DlssUpscaler> dlss;                    // made when DLSS is first chosen
    std::unique_ptr<renderer::FsrUpscaler> fsr;            // made when FSR is first chosen
    std::unique_ptr<renderer::FrameGenerator> frame_generator; // FSR 3: the frames it pairs
    // The drawn frame of an FSR 3 pair waits one iteration: the surface takes
    // one acquire and one present a frame, and a second acquire in the same
    // iteration makes wgpu-native panic.
    bool fg_real_pending = false;
    FsrTarget fsr_target;                                  // the low-resolution tone-mapped frame FSR reads
    SceneTargets dlss_targets;                             // the depth and MSAA at DLSS's internal size
    SceneTargets taau_targets;                             // the frame, depth and MSAA at TAAU's or FSR's internal size
    SceneTargets fixed_targets;                            // the benchmark's A/B parts at a fixed render size
    std::unique_ptr<renderer::AutoExposure> auto_exposure; // made on first use
    bool auto_exposure_was_on = false;
    if (renderer::scene_hdr()) tone = std::make_unique<renderer::ToneMapper>(device, surface.format());
    // The HDR frame's bloom (the experimental path; made on first use).
    std::unique_ptr<renderer::BloomRenderer> bloom;
    std::unique_ptr<renderer::LightShaftRenderer> shafts;
    std::unique_ptr<renderer::GroundMistRenderer> low_mist; // the morning's mist on the ground
    renderer::GroundMistRenderer::Bare bare_frame; // this frame's before the mist, for the auto exposure
    std::unique_ptr<renderer::DepthExport> depth_export;
    if (!renderer.ready()) {
        std::cerr << tr("Model renderer initialization failed.") << '\n';
        return exit_code::renderer_failed;
    }
    // The new renderer as a default the player never changed: not on
    // graphics built into the processor (it draws about twice as slowly as
    // RTS's way there); switched on by hand it is used all the same.
    bool shading_integrated = false;
    if (options.shading_auto && options.shading == renderer::ShadingPath::experimental) {
        WGPUAdapterInfo info{};
        wgpuAdapterGetInfo(context.context.adapter(), &info);
        shading_integrated = info.adapterType == WGPUAdapterType_IntegratedGPU;
        wgpuAdapterInfoFreeMembers(info);
        if (shading_integrated)
            std::cout << tr("graphics: the video card is built into the processor: drawn as RTS draws (the experimental renderer is "
                            "on there only when switched on in the start menu's graphics)")
                      << std::endl;
    }
    renderer.set_shading_path(experimental_supported && !shading_integrated ? options.shading : renderer::ShadingPath::rts_compatible);
    if (options.benchmark_full && experimental_supported) {
        // The full benchmark: the new renderer's resources (its material
        // maps) loaded with the scene, its RTS part drawn first all the
        // same; the new renderer's parts then wait for no second loading
        // (it took over 20 s on a fast computer, docs/benchmark.md).
        renderer.set_shading_path(renderer::ShadingPath::experimental);
        renderer.set_shading_path(renderer::ShadingPath::rts_compatible);
    }
    renderer.set_batching(options.batching);
    startup_frame("Preparing the shaders");
    // The experimental path's shadows, lamps, occlusion and haze.
    renderer::SceneEffects effects(device);
    effects.set_shadow_cache_check(options.shadow_cache_check);
    // The sky's light from its probe (PBR stage 2).
    renderer::SkyLight sky_light(device);
    if (!sky_light.ready() && renderer::experimental_path_possible())
        std::cerr << tr("The sky's light could not be made: the physically based light keeps the old sky light.") << '\n';
    // Workers for the parallel recording: a cascade or the pre-pass each.
    // The processors this process may run on (its affinity: a process held
    // to two of them has two, whatever the machine's count).
    renderer::TaskPool recording_pool((std::min)((std::max)(static_cast<unsigned>(core::available_processors()), 2u) - 1u, 5u));
    if (const auto budget = core::load_budget(); budget.legacy) {
        std::cout << trf("loading threads: %zu logical processors; OPENRTS_LOAD_THREADS=legacy: each loader by its old limits", budget.processors)
                  << std::endl;
    } else if (budget.game_low_priority) {
        std::cout << trf("loading threads: %zu logical processors; %zu jobs at once while loading, %zu in the game (below normal priority)",
                         budget.processors, budget.loading_slots, budget.game_slots)
                  << std::endl;
    } else {
        std::cout << trf("loading threads: %zu logical processors; %zu jobs at once while loading, %zu in the game (normal priority: "
                         "too few processors to lower it)",
                         budget.processors, budget.loading_slots, budget.game_slots)
                  << std::endl;
    }
    renderer.set_task_pool(&recording_pool);
    std::cout << trf("graphics: the effects' shaders ready, %.2f s from the start of the graphics", seconds_since(shaders_started)) << std::endl;
    if (!effects.ready()) {
        std::cerr << tr("Scene effects initialization failed.") << '\n';
        return exit_code::renderer_failed;
    }

    // The keys chosen last time (RTS's, with the keypad, by default since
    // 2026-11-14: most players come from RTS; openRTS's for laptops).
    set_key_layout(remembered("key_layout").value_or("rts") == "openrts" ? KeyLayout::openrts : KeyLayout::rts);
    if (const auto throws = remembered("switch_throws")) set_switch_throws(std::strtof(throws->c_str(), nullptr));
    // A thunderstorm's lightning as last set.
    if (const auto rate = remembered("lightning_rate")) renderer::lightning_rate() = std::clamp(std::strtof(rate->c_str(), nullptr), 0.0f, 30.0f);
    {
        // The dynamic weather's settings, and a seed of its own each run.
        auto& weather = weather_cycle();
        const auto number = [](const char* key, float& out, const float least, const float most) {
            if (const auto value = remembered(key)) out = std::clamp(std::strtof(value->c_str(), nullptr), least, most);
        };
        weather.settings.dynamic = remembered("weather_dynamic").value_or("0") == "1";
        weather.settings.by_season = remembered("weather_by_season").value_or("1") == "1";
        number("weather_cloudiness", weather.settings.climate.cloudiness, 0.0f, 1.0f);
        number("weather_wet", weather.settings.climate.wet, 0.0f, 1.0f);
        number("weather_storms", weather.settings.climate.storms, 0.0f, 1.0f);
        number("weather_spell", weather.settings.spell_minutes, 10.0f, 240.0f);
        number("weather_change", weather.settings.change_minutes, 1.0f, 60.0f);
        weather.seed = static_cast<std::uint64_t>(std::random_device{}()) << 32 | std::random_device{}();
    }
    if (const auto brightness = remembered("lightning_brightness"))
        renderer::lightning_brightness() = std::clamp(std::strtof(brightness->c_str(), nullptr), 0.0f, 3.0f);
    if (const auto volume = remembered("thunder_volume")) thunder_volume() = std::clamp(std::strtof(volume->c_str(), nullptr), 0.0f, 2.0f);
    set_key_hints(remembered("key_hints").value_or("1") != "0");
    set_wasd_walking(remembered("wasd_walk").value_or("1") != "0");
    set_klub_numpad(remembered("klub_numpad").value_or("0") == "1");
    set_mouse_sensitivity(parse_mouse_sensitivity(remembered("mouse_sensitivity").value_or("1").c_str()));
    set_mouse_smoothing(parse_mouse_smoothing(remembered("mouse_smoothing_ms").value_or("").c_str()));
    set_mouse_lock(remembered("mouse_lock").value_or("0") == "1");
    gamepad_on = remembered("gamepad").value_or("1") != "0";
    set_head_motion(parse_head_motion(remembered("head_motion").value_or("").c_str()));
    set_head_curve_lean(parse_head_curve_lean(remembered("head_curve_lean").value_or("").c_str()));
    set_background_sound(parse_background_sound(remembered("background_sound").value_or("").c_str()));
    set_rail_joint_layout(parse_rail_joint_layout(remembered("rail_joints").value_or("openrts").c_str()));
    set_body_motion_model(parse_body_motion_model(remembered("body_motion").value_or("openrts").c_str()));
    set_crossing_mode(parse_crossing_mode(remembered("level_crossings").value_or("openrts").c_str()));
    // Sound is optional: without a device the viewer runs silent.
    std::unique_ptr<audio::AudioEngine> sound;
    SoundWatch sound_watch;
    if (options.sound) {
        sound = std::make_unique<audio::AudioEngine>(audio::AudioEngineOptions{.device = !options.sound_offline});
        if (!sound->ok()) {
            std::cout << trf("sound: %s, running silent", sound->error().c_str()) << '\n';
            sound.reset();
        } else {
            sound->set_volume(options.sound_volume);
            apply_sound_mixer(*sound);
            log_sound_output(*sound);
        }
    }

    // The player's script mods (game_mods.hpp). Made before the scene is
    // attached: the scene's first train is made there, and in single player
    // the mods have their say on a train before it is built
    // (trains.Spawning). They end where they always did (game_mods_end
    // below), before the scene lets go of its world.
    auto game_mods_owner = std::make_unique<GameMods>();
    GameMods& game_mods = *game_mods_owner;
    if (!options.menu && !options.editor) {
        scene.set_train_spawning([&options, &game_mods](GameModWorld* world, const bool networked, mods::TrainDraft& draft) {
            const auto& root = options.identity.root; // UTF-8
            game_mods.train_spawning(std::filesystem::path(std::u8string(root.begin(), root.end())), world, networked,
                                     static_cast<double>(options.time_of_day), draft);
        });
    }

    startup_frame("Preparing the scene");
    const SceneAttachment attachment(scene);
    if (const auto error = scene.attach(
            {.device = device, .target_format = surface.scene_format(), .models = renderer, .audio = sound.get()}, camera);
        !error.empty()) {
        std::cerr << error << '\n';
        // The mods a train made on the way may have started: ended before the scene detaches.
        scene.set_train_spawning({});
        game_mods_owner.reset();
        return exit_code::renderer_failed;
    }

    // A view from the cab: the engineer's camera, put back with the save.
    if (options.view && !options.view->cab) apply_view(*options.view, scene.origin(), camera);
    // From the end of the start's loading (moved on while it lasts).
    double capture_start = glfwGetTime();
    // The camera as the scene left it while it loads: no input moves it.
    ViewerCamera loading_camera = camera;
    // A capture from a saved view (--view, no --capture-camera) keeps that
    // camera: the scene's own (the engineer's cab) is put back after it,
    // from the view each frame, as the scene moves its origin along with a
    // camera far from it (rebase_near): a copy of the camera would be left
    // behind and the origin would run away.
    // --capture-camera's pose; OPENRTS_TEST_CAMERA_LATER="<s> ex ey ez tx ty tz"
    // (automated runs, the light kept in the world's check): from that many
    // seconds after the start's loading on, another (a lit platform seen
    // first, then turned from).
    const auto capture_pose = [&]() -> std::array<float, 6> {
        static const auto later = []() -> std::optional<std::pair<double, std::array<float, 6>>> {
            const char* text = std::getenv("OPENRTS_TEST_CAMERA_LATER");
            if (!text) return std::nullopt;
            double at = 0.0;
            std::array<float, 6> pose{};
            if (std::sscanf(text, "%lf %f %f %f %f %f %f", &at, &pose[0], &pose[1], &pose[2], &pose[3], &pose[4], &pose[5]) != 7) return std::nullopt;
            return std::pair{at, pose};
        }();
        if (later && glfwGetTime() - capture_start >= later->first) return later->second;
        return *options.capture_camera;
    };
    const auto capture_view = [&]() -> std::optional<ViewerCamera> {
        if (!capture || !options.view || options.view->cab || options.capture_camera) return std::nullopt;
        ViewerCamera view_camera = camera;
        apply_view(*options.view, scene.origin(), view_camera);
        return view_camera;
    };
    bool capture_switched = false;
    std::size_t capture_switch_next = 0; // the next --capture-switch to make
    std::size_t capture_timed_next = 0;  // the next --capture-switch-at to make
    double capture_air_printed = -1.0;   // --capture-air: the last line's time
    bool capture_menu_picked = false;
    std::size_t capture_menu_next = 0; // of capture_menu_more: the next to open and pick
    bool capture_menu_open = false;
    bool capture_uncoupled = false;
    bool capture_coupled = false;
    int capture_inspect_step = 0; // --capture-inspect: 1 opened, 2 clicked
    bool capture_driven = false;
    // --capture-series: the frames taken (kept, written at the end) and when.
    std::uint32_t capture_series_taken = 0;
    std::vector<std::vector<char>> capture_series_frames;
    double capture_series_last = 0.0;
    bool capture_turned = false; // --capture-turn: the view round now
    bool capture_taped = false;
    bool capture_air_inspected = false;
    bool capture_profiled = false;
    bool capture_boarded = false;
    int capture_minimise_step = 0; // --capture-minimise: 1 minimised, 2 back
    double capture_minimise_log = 0.0;
    int capture_minimise_frames = 0;
    double capture_minimise_clock = 0.0;
    int capture_board_step = 0; // --capture-board: 1 at the door, then the presses of Enter
    bool capture_screen_clicked = false;
    bool capture_display_clicked = false;
    bool displays_watched = false; // --watch-displays given to the scene
    int capture_hand_step = 0;  // --capture-hand-switch: 1 by it, 2 reported, 3 Enter, 4 reported
    bool capture_passed = false; // --capture-passage done
    double capture_reported = 0.0; // --capture-report: the last pick
    int capture_path_switches = 0; // --capture-switch-path: switches made
    FrameLimiter limiter;

    ClockControls clock{
        .time_of_day = static_cast<double>(options.time_of_day),
        .speed = options.time_speed,
        .season = static_cast<int>(options.season),
        .weather = options.storm ? 3 : static_cast<int>(options.weather),
    };
    surface.set_vsync(options.vsync);
    // Each pass's GPU time (renderer::GpuPassTimer): the renderer's passes
    // ask it for their timestamps.
    const auto timer_queue = wgpuDeviceGetQueue(device);
    renderer::GpuPassTimer pass_timer(device, timer_queue);
    wgpuQueueRelease(timer_queue);
    renderer::gpu_pass_timer() = pass_timer.available() ? &pass_timer : nullptr;
    PanelState panel{
        .vsync = surface.vsync(), .vsync_optional = surface.vsync_optional(), .gpu_timing = pass_timer.available()};
    // The player's script mods end here in the order things are destroyed
    // (they were made above, before the scene was attached).
    struct ModsEnd {
        std::unique_ptr<GameMods>& mods;
        ViewerScene& scene;
        ~ModsEnd() {
            scene.set_train_spawning({});
            mods.reset();
        }
    } game_mods_end{game_mods_owner, scene};
    std::unique_ptr<ModShaderPasses> mod_shaders; // their shader passes, made when one is first asked for
    panel.mods = &game_mods;
    panel.scripts_open = options.capture_scripts;
    if (options.capture_scripts) game_mods.open_settings_windows();
    panel.menu = options.menu;
    panel.fps_limit = clamp_fps_limit(options.fps_limit);
    WindowModeKeeper window_mode;
    panel.window_mode_fixed = capture;
    if (!panel.window_mode_fixed) {
        panel.window_mode = options.window_mode.value_or(WindowMode::fullscreen);
        if (panel.window_mode != WindowMode::windowed) panel.full_mode = panel.window_mode;
    }
    panel.hdr = renderer::scene_hdr();
    panel.backend_now = renderer::adapter_backend_name(context.context.adapter());
    panel.experimental_supported = experimental_supported;
    // Models made on loading threads; not on OpenGL (one context under a lock).
    renderer::models_made_off_thread() = experimental_supported;
    if (!panel.experimental_supported)
        std::cout << tr("OpenGL: the experimental renderer and the depth copy for ReShade are not available "
                        "(wgpu cannot read depth textures with textureLoad in GLSL); the RTS path only.")
                  << std::endl;
    if (const auto key = remembered("backend"))
        panel.backend_choice = static_cast<int>(renderer::parse_graphics_backend(*key).value_or(renderer::GraphicsBackend::automatic));
    // The graphics settings as the start menu keeps them, its defaults
    // (graphics_settings.hpp); the command line's options over them.
    panel.kept_graphics = load_graphics_settings();
    panel.msaa_asked = options.msaa;
    panel.fps_counter = remembered("fps_counter").value_or("0") == "1";
    panel.smooth_train_textures = remembered("smooth_train_textures").value_or("0") == "1";
    // Tests: OPENRTS_SMOOTH_TRAIN_TEXTURES turns it on for the run, not remembered.
    {
        char* forced = nullptr;
        std::size_t length = 0;
        if (_dupenv_s(&forced, &length, "OPENRTS_SMOOTH_TRAIN_TEXTURES") == 0 && forced && *forced == '1') panel.smooth_train_textures = true;
        std::free(forced);
    }
    renderer::texture_cache_directory() = user_data_directory() / "texture_cache" / "bc7";
    if (const auto kept = remembered("cab_near_plane")) panel.cab_near_plane = std::clamp(std::strtof(kept->c_str(), nullptr), 0.0f, 0.3f);
    set_panel_graphics(panel, panel.kept_graphics);
    world_draw_distance() = panel.world_draw_distance; // before the route loads (its tiles by it)
    if (options.reshade_depth) panel.reshade_depth = *options.reshade_depth;
    if (options.pbr) panel.pbr = *options.pbr;
    if (options.sky_light) renderer::sky_light_from_probe() = *options.sky_light;
    if (options.native_sky) panel.native_sky = *options.native_sky;
    if (options.cloud_cover) {
        panel.cloud_cover_weather = false;
        panel.cloud_cover = std::clamp(*options.cloud_cover, 0.0f, 100.0f);
    }
    renderer::set_forest_clearance_distance(panel.forest_clearance ? panel.forest_clearance_distance : 0.0f);
    if (options.light_range) panel.light_range = std::clamp(*options.light_range, 0.0f, 3000.0f);
    if (options.headlight_reach) panel.headlight_reach = std::clamp(*options.headlight_reach, 1.0f, 5.0f);
    if (options.lamps_daylight) panel.effects.lamps_in_daylight = std::clamp(*options.lamps_daylight, 0.0f, 1.0f);
    if (options.ground_bounce) panel.effects.ground_bounce = std::clamp(*options.ground_bounce, 0.0f, 0.5f);
    if (options.auto_exposure) panel.auto_exposure.on = *options.auto_exposure;
    if (options.material_view) panel.effects.material_view = std::clamp(*options.material_view, 0, 14);
    if (options.auto_exposure_strength) panel.auto_exposure.strength = std::clamp(*options.auto_exposure_strength, 0.0f, 1.0f);
    if (options.sky_light_strength) panel.effects.sky_light_strength = std::clamp(*options.sky_light_strength, 0.0f, 2.0f);
    if (options.sky_reflections) panel.effects.sky_reflection_strength = std::clamp(*options.sky_reflections, 0.0f, 2.0f);
    if (options.sky_reflections_indoors) panel.effects.sky_reflection_indoors = std::clamp(*options.sky_reflections_indoors, 0.0f, 1.0f);
    if (options.sky_light_tunnel) panel.effects.sky_light_tunnel = std::clamp(*options.sky_light_tunnel, 0.0f, 0.5f);
    constexpr int most_lamp_shadows = static_cast<int>(renderer::SceneEffects::max_lamp_shadows);
    if (options.lamp_shadows) panel.effects.lamp_shadows = static_cast<std::uint32_t>(std::clamp(*options.lamp_shadows, 0, most_lamp_shadows));
    if (const auto on = remembered("parallel_recording")) panel.parallel_recording = *on == "1";
    if (options.shadow_cache) panel.effects.cache_far_cascades = *options.shadow_cache;
    if (options.parallax) panel.effects.parallax = *options.parallax;
    if (options.compress_textures) panel.compress_textures = *options.compress_textures;
    if (options.texture_size) panel.texture_size = *options.texture_size;
    if (options.cab_shadows) panel.effects.cab_shadows = *options.cab_shadows;
    if (options.parallel_recording) panel.parallel_recording = *options.parallel_recording;
    if (options.start_paused) panel.paused = true;
    if (const auto on = remembered("multi_draw")) panel.multi_draw = *on == "1";
    if (options.multi_draw) panel.multi_draw = *options.multi_draw;
    if (options.shadow_settings) {
        // distance,size,cascades,softness
        std::array<double, 4> values{};
        const char* at = options.shadow_settings->c_str();
        std::size_t read = 0;
        for (; read < values.size() && *at; ++read) {
            char* end = nullptr;
            values[read] = std::strtod(at, &end);
            if (end == at) break;
            at = *end == ',' ? end + 1 : end;
        }
        const auto distance = static_cast<float>(values[0]);
        const auto size = static_cast<int>(values[1]);
        const auto cascades = static_cast<int>(values[2]);
        const auto softness = static_cast<float>(values[3]);
        if (read == values.size()) {
            panel.effects.shadow_distance = std::clamp(distance, 100.0f, 1000.0f);
            panel.effects.shadow_map_size = size <= 1024 ? 1024u : size >= 4096 ? 4096u : 2048u;
            panel.effects.shadow_cascades = static_cast<std::uint32_t>(std::clamp(cascades, 2, 4));
            panel.effects.shadow_softness = std::clamp(softness, 0.5f, 4.0f);
        }
    }
    // An --effects list into the panel's effects (also --effects-later's,
    // in the loop).
    const auto apply_effects = [&panel](const std::string& list) {
        const auto has = [&](const char* name) { return list.find(name) != std::string::npos; };
        panel.effects.shadows = has("shadows");
        panel.effects.clustered_lights = has("clusters");
        // lamps4..lamps64: the lamps a point takes at most.
        if (const auto at = list.find("lamps"); at != std::string::npos)
            panel.effects.lamps_per_cluster = static_cast<std::uint32_t>(std::clamp(std::atoi(list.c_str() + at + 5), 4, 64));
        panel.effects.ambient_occlusion = has("ao");
        panel.effects.aerial_perspective = has("aerial");
        panel.effects.show_occlusion = has("show-ao");
        panel.effects.light_shafts = has("shafts");
        // lampair: the lamps' light in the air; nomist: no mist; nolowmist:
        // no morning mist on the ground; nosignals: the signals' lenses
        // light nothing.
        panel.effects.lamp_air = has("lampair");
        if (has("nomist")) panel.effects.mist = 0.0f;
        panel.effects.ground_mist = !has("nolowmist");
        panel.effects.wet_surfaces = !has("nowet");
        panel.effects.puddles = !has("nopuddles");
        panel.effects.signal_lamps = !has("nosignals");
        // atonce: the signals' lamps on and off at once.
        panel.effects.gradual_signals = !has("atonce");
        panel.effects.temporal_aa = has("taa");
        // nowires: thin wires as they are (not widened to a pixel).
        panel.effects.thin_wires = !has("nowires");
        // mirrors0 .. mirrors2: the trains' side mirrors off, ordinary, detailed.
        if (const auto at = list.find("mirrors"); at != std::string::npos && at + 7 < list.size() && list[at + 7] >= '0' && list[at + 7] <= '2')
            panel.side_mirrors = list[at + 7] - '0';
        panel.effects.ray_shadows = has("rays");
        // gi: the light thrown back by the sky's rays.
        panel.effects.ray_bounce = has("gi");
        // giscreen: the light thrown back from the last frame's screen alone
        // (without the light kept in the world).
        panel.effects.ray_bounce_world = !has("giscreen");
        // reflect: the reflections by rays (with gi: they read its light).
        panel.effects.ray_reflections = has("reflect");
        // nohit: the surfaces the rays meet not read (their normals,
        // materials: effects/ray_hit), a check.
        panel.effects.ray_hit_surfaces = !has("nohit");
        // nodenoise: the sky's rays' frames averaged alone, without the filter.
        panel.effects.ray_sky_denoise = !has("nodenoise");
        // skyfull: the sky's rays on every pixel (not at half the size).
        panel.effects.ray_sky_half = !has("skyfull");
        // history<N>: the sky's rays' frames averaged at most N (a check: a
        // still view as N frames after a fast turn).
        if (const auto at = list.find("history"); at != std::string::npos)
            panel.effects.ray_sky_frames = static_cast<std::uint32_t>(std::clamp(std::atoi(list.c_str() + at + 7), 0, 128));
        // sky1, sky2 or sky4: the sky by rays, its rays a pixel.
        if (const auto at = list.find("sky"); at != std::string::npos && at + 3 < list.size() && list[at + 3] >= '0' && list[at + 3] <= '4')
            panel.effects.ray_sky = static_cast<std::uint32_t>(list[at + 3] - '0');
        if (const auto at = list.find("taau"); at != std::string::npos && at + 4 < list.size() && list[at + 4] >= '0' && list[at + 4] <= '4')
            panel.taa_scale = list[at + 4] - '0';
        if (const auto at = list.find("taa-view"); at != std::string::npos && at + 8 < list.size())
            panel.taa_view = std::clamp(list[at + 8] - '0', 0, 4);
    };
    if (options.effects) apply_effects(*options.effects);
    if (const auto scale = remembered("effect_taa_scale"); scale && !options.effects) panel.taa_scale = std::clamp(std::atoi(scale->c_str()), 0, 4);
    // DLSS's mode (effect_dlaa "1": DLAA, as v0.43 kept it).
    if (const auto mode = remembered("effect_dlss")) {
        panel.dlss_mode = std::clamp(std::atoi(mode->c_str()), 0, 5);
    } else if (remembered("effect_dlaa").value_or("0") == "1") {
        panel.dlss_mode = 1;
    }
    if (const auto mode = remembered("effect_fsr")) panel.fsr_mode = std::clamp(std::atoi(mode->c_str()), 0, 12);
    if (const auto on = remembered("effect_fsr_fg")) panel.fsr_frame_generation = *on != "0";
    if (options.effects) {
        // --effects ...,dlaa or dlss1..dlss5 (DlssMode).
        const auto& list = *options.effects;
        panel.dlss_mode = list.find("dlaa") != std::string::npos ? 1 : 0;
        if (const auto at = list.find("dlss"); at != std::string::npos && at + 4 < list.size() && list[at + 4] >= '0' && list[at + 4] <= '5')
            panel.dlss_mode = list[at + 4] - '0';
        // fsr1 .. fsr12: FSR 1's, 2's and 3's scales.
        if (const auto at = list.find("fsr"); at != std::string::npos && at + 3 < list.size()) {
            const int first = list[at + 3] >= '1' && list[at + 3] <= '9' ? list[at + 3] - '0' : 0;
            const int second = at + 4 < list.size() && list[at + 4] >= '0' && list[at + 4] <= '9' ? list[at + 4] - '0' : -1;
            const int value = second >= 0 ? first * 10 + second : first;
            if (value >= 1 && value <= 12) panel.fsr_mode = value;
        }
    }
    // The field of view: the panel's, else RTS's (config.ini FOV, vertical, degrees).
    // Num* brings back RTS's (else the default).
    float base_fov = default_fov_degrees;
    if (const auto rts = rts_config_value(read_rts_config(options.identity.root), "fov")) base_fov = std::clamp(*rts, 15.0f, 100.0f);
    if (const auto fov = remembered("fov")) {
        panel.fov = std::clamp(static_cast<float>(std::atof(fov->c_str())), 15.0f, 100.0f);
    } else {
        panel.fov = base_fov;
    }
    bool fov_reset_down = false; // Num* held
    StageClock stage_clock;
    StageTimes stages{};
    std::unique_ptr<std::ofstream> frame_log;
    const double frame_log_start = glfwGetTime();
    // The benchmark (--benchmark, docs/benchmark.md): its frames, and the
    // anti-aliasing the frames were drawn with (the result says it).
    std::optional<BenchmarkRecorder> benchmark;
    std::string benchmark_aa = "msaa-" + std::to_string(renderer::render_sample_count());
    // The full one (--benchmark-full): its parts, those measured, the
    // flight's start (the camera, the clock) each part goes back to, the
    // player's settings the parts keep the textures' of.
    std::vector<BenchmarkSegmentPlan> benchmark_plan;
    std::vector<BenchmarkResult> benchmark_parts;
    std::optional<ViewerCamera> benchmark_camera;
    double benchmark_time_of_day = clock.time_of_day;
    GraphicsSettings benchmark_player;
    // The passes, then the main pass's groups (renderer::GpuGroup).
    std::array<double, renderer::gpu_pass_count + renderer::gpu_group_count> benchmark_pass_ms{};
    // The A/B run (--benchmark-ab): its parts (the second start's: the one
    // without MSAA); the part's render size (lines, 0: the window's).
    std::vector<AbPartPlan> ab_plan;
    int benchmark_render_height = 0;
    // Other programs' load on the video card through each measure
    // (gpu_busy.hpp): read on a thread of its own from the start on.
    std::unique_ptr<GpuLoadWatch> benchmark_gpu_watch;
    // The study of the cut-outs (--benchmark-ab-study): the fragments the
    // main pass shaded through a part's measure, by group, and the frames.
    std::array<double, renderer::gpu_group_count> benchmark_fragments{};
    int benchmark_fragment_frames = 0;
    if (const auto* bench_scene = benchmark_scene(options.benchmark_scene); bench_scene && !options.benchmark_file.empty()) {
        if (options.benchmark_ab) {
            if (options.benchmark_ab_msaa) {
                if (const auto* part = ab_part("no-msaa")) ab_plan.push_back(*part);
            } else {
                ab_plan = options.benchmark_ab_study ? ab_study_plan() : ab_benchmark_plan(false);
            }
            // The warm-up lap first (benchmark.hpp: ab_warm_up_key), with the
            // first part's change; its result is dropped.
            if (!ab_plan.empty()) ab_plan.insert(ab_plan.begin(), AbPartPlan{ab_warm_up_key, ab_plan.front().change});
            benchmark.emplace(options.benchmark_seconds > 0 ? options.benchmark_seconds : ab_benchmark_seconds, ab_plan.size(), true);
        } else if (options.benchmark_full) {
            benchmark_plan = full_benchmark_plan(panel.experimental_supported);
            benchmark.emplace(options.benchmark_seconds > 0 ? options.benchmark_seconds : full_benchmark_seconds, benchmark_plan.size(), true);
        } else {
            benchmark.emplace(options.benchmark_seconds > 0 ? options.benchmark_seconds : bench_scene->seconds);
        }
        std::vector<std::string> names;
        for (std::size_t i = 0; i < renderer::gpu_pass_count; ++i) names.emplace_back(renderer::gpu_pass_name(static_cast<renderer::GpuPass>(i)));
        for (std::size_t i = 0; i < renderer::gpu_group_count; ++i) names.emplace_back(renderer::gpu_group_name(static_cast<renderer::GpuGroup>(i)));
        benchmark->set_pass_names(std::move(names));
        benchmark->set_stage_names(std::vector<std::string>(frame_stage_names.begin(), frame_stage_names.end()));
        // The main pass timed by its groups (terrain, models, trains ...)
        // where the video card times inside a pass (Vulkan, Direct3D 12).
        pass_timer.set_split(true);
        static_cast<void>(renderer::take_gpu_work()); // counted from here on
        benchmark_gpu_watch = std::make_unique<GpuLoadWatch>();
    }
    // The update stage's parts summed since the last perf line (update_parts.hpp):
    // the scene's parts, the window's own, the grass's ms and rebuilds, the lamps.
    std::array<double, update_part_count + 4> update_sums{};
    std::size_t update_frames = 0;
    auto effects_later = options.effects_later;
    auto experimental_later = options.experimental_later;
    if (!options.frame_log.empty()) {
        frame_log = std::make_unique<std::ofstream>(std::filesystem::path(std::u8string(options.frame_log.begin(), options.frame_log.end())));
        *frame_log << "t,frame_ms";
        for (const auto* name : frame_stage_names) *frame_log << ',' << name;
        *frame_log << ",gpu_ms,lights,lamp_shadows,instances,ray_shadows_ms,ray_sky_ms,ray_sky_denoise_ms,ray_reflect_ms,light_cache_ms";
        // The stages above in seconds; the update's parts in milliseconds.
        for (const auto* name : update_part_names) *frame_log << ",upd_" << name << "_ms";
        *frame_log << ",upd_window_ms,grass_ms,grass_rebuilds,lamps\n";
    }
    FovKeys fov_keys, pace_keys;
    FovReturn fov_return;
    double last_time = glfwGetTime();
    // Every 10 s the frame's breakdown goes to the console (openrts.log when
    // the menu runs the game): what a frame waits on, without the panel.
    double perf_at = last_time + 10.0;
    // OPENRTS_TEST_WET_TURNS=<s> (timings): the wet surfaces on and off in turn,
    // so many seconds each, within one run (docs/experimental-effects.md).
    const char* const wet_turns_asked = std::getenv("OPENRTS_TEST_WET_TURNS");
    const double wet_turns = wet_turns_asked ? (std::max)(std::atof(wet_turns_asked), 0.0) : 0.0;
    double wet_turn_said = 0.0;
    // OPENRTS_TEST_MIRROR_TURNS=<s> (timings): the side mirrors in the same way.
    const char* const mirror_turns_asked = std::getenv("OPENRTS_TEST_MIRROR_TURNS");
    const double mirror_turns = mirror_turns_asked ? (std::max)(std::atof(mirror_turns_asked), 0.0) : 0.0;
    double mirror_turn_said = 0.0;
    // After the rays' textures are made again (a setting, the frame's size),
    // the GPU's passes every second for 15 s: what the switch costs.
    std::uint32_t ray_textures_seen = 0;
    double ray_burst_until = 0.0;
    double ray_burst_at = 0.0;
    DiscordStatus discord(options.discord && !capture);
    double scripted_save_loaded_at = -1.0; // --save-game-after, --save-view-after
    bool scripted_view_saved = false;
    bool scripted_save_done = false;
    bool lost = false;
#ifdef OPENRTS_HAS_IMGUI
    // The map editor (--editor, docs/editor.md, stage 1): its shell round
    // the game, the game drawn into its panel's textures.
    std::unique_ptr<editor::Host> editor;
    GameViewTarget game_target;
    OpaquePicture opaque_picture; // the picture's alpha 1 before the panel shows it
    // The camera of the tab not shown: the Play tab's while Edit shows (the
    // trains drive it), the Edit tab's while Play shows; the cameras swap
    // with the tabs, `camera` is always the one drawn.
    ViewerCamera other_camera;
    bool cameras_swapped = false; // `camera` is the Edit tab's
    bool edit_camera_made = false;
    // The play session: Play saves the game into `session_file`, Stop puts
    // it back (the trains, the clock, the scenario as they were at Play).
    const auto session_file = user_data_directory() / "editor_session.save";
    bool session = false;
    bool session_saved = false;
    std::string session_note;
    bool editor_focus = false, editor_labels = false, editor_deselect = false; // asked by the editor, for the next update
    std::optional<glm::vec2> editor_select_at; // MCP's select: a Select click there (NDC), in the Edit tab
    // The live world (3.1): the GPU's pick of the Edit picture, the Edit
    // camera as its last frame drew it.
    std::unique_ptr<EditorPick> editor_pick;
    std::unique_ptr<EditorThumbnails> editor_thumbnails;
    // The consist editor's pictures of its train (docs/consist-editor.md, "The 3D view").
    std::unique_ptr<ConsistStudio> consist_studio;
    // The car editor's (docs/car-editor.md): the same studio with its one car, its models its own.
    std::unique_ptr<ConsistStudio> car_studio;
    // The graph window's model (docs/graph-editor.md).
    std::unique_ptr<BonesStudio> bones_studio;
    std::unique_ptr<ConsistPictures> consist_pictures;
    // The terrain tools' brush over the picture (3.3), by the main pass's depth.
    std::unique_ptr<BrushDecal> brush_decal;
    std::optional<BrushDecalShape> brush_shape; // this frame's
    // The map overlays over the Edit picture (3.4), by the same depth.
    std::unique_ptr<OverlayDecal> overlay_decal;
    std::optional<OverlayDecalOrigin> overlay_origin; // this frame's: drawn
    std::unique_ptr<EditorMapLines> map_lines;        // its layers of marks' lines
    std::optional<formats::RoutePosition> lines_origin; // this frame's: drawn
    WGPUTextureView brush_depth = nullptr;
    bool brush_depth_multisampled = false;
    std::uint32_t brush_depth_width = 0, brush_depth_height = 0;
    glm::mat4 brush_view_projection{1.0f};
    editor::EditCamera edit_camera_seen;
    std::vector<mcp::Reply> snapshots_waiting;        // MCP's snapshot tool: the next frame's picture
    std::vector<mcp::Reply> window_snapshots_waiting; // the same of the whole window, the editor's windows in it
    // Its pace (docs/editor.md, 1.3): its windows at the screen's refresh
    // rate (--editor-fps), the game's picture in the Play tab at the game's
    // FPS limit; between the game's frames only the windows are drawn, over
    // its last picture, and the game's input waits for its next frame.
    int editor_fps = options.editor_fps;
    if (editor_fps == 0) {
        editor_fps = 60;
        if (auto* monitor = glfwGetPrimaryMonitor())
            if (const auto* mode = glfwGetVideoMode(monitor)) editor_fps = clamp_fps_limit((std::max)(mode->refreshRate, min_fps_limit));
    }
    double next_game_frame = 0.0, last_game_frame = 0.0;
    if (options.editor) {
        editor = std::make_unique<editor::Host>(editor::Options{
            .layout_file = user_data_directory() / "editor_layout.ini",
            .settings_file = user_data_directory() / "editor.json5",
            .version = std::string(core::version()),
            .mcp_port = options.editor_mcp_port,
            .mcp_token = options.editor_mcp_token,
            .installation = options.identity.root,
            .project = options.editor_project,
            .system_scale = [&] {
                float x = 1.0f, y = 1.0f;
                glfwGetWindowContentScale(window.get(), &x, &y);
                return x;
            }(),
            .play = options.editor_play,
            .consist = options.editor_consist,
        });
        overlay.set_look_scale(editor->ui_scale());
        // Files dropped from Explorer go into the project.
        glfwSetDropCallback(window.get(), [](GLFWwindow*, const int count, const char** paths) {
            if (!editor_host) return;
            std::vector<std::filesystem::path> files;
            for (int i = 0; i < count; ++i) files.emplace_back(std::u8string(reinterpret_cast<const char8_t*>(paths[i])));
            editor_host->drop_files(files);
        });
        editor_host = editor.get();
        editor_pick = std::make_unique<EditorPick>(device);
        editor_thumbnails = std::make_unique<EditorThumbnails>(device);
        consist_studio = std::make_unique<ConsistStudio>(device);
        car_studio = std::make_unique<ConsistStudio>(device);
        bones_studio = std::make_unique<BonesStudio>(device);
        consist_pictures = std::make_unique<ConsistPictures>(device);
        brush_decal = std::make_unique<BrushDecal>(device);
        overlay_decal = std::make_unique<OverlayDecal>(device);
        map_lines = std::make_unique<EditorMapLines>(device);
        // The world stands till Play.
        panel.paused = false;
        editor->set_bridge({
            .state = [&] { return editor_game_state(scene, camera, cameras_swapped ? camera : other_camera, clock, panel, session); },
            .log_tail = [](const int lines, const int level, const std::string& filter) { return editor_log_tail(lines, level, filter); },
            .capabilities = [] { return renderer::capabilities_json(renderer::renderer_capabilities()); },
            .snapshot =
                [&](mcp::Reply reply, const bool whole) {
                    if (whole && !surface.copyable()) return reply(mcp::text_result("the window cannot be copied out with this graphics API", true));
                    (whole ? window_snapshots_waiting : snapshots_waiting).push_back(std::move(reply));
                },
            .set_camera =
                [&](const core::json5::Value& place) {
                    const auto origin = scene.origin();
                    if (!origin) return std::string("this scene has no route place");
                    if (!edit_camera_made) {
                        other_camera = camera;
                        edit_camera_made = true;
                    }
                    return editor_set_camera(cameras_swapped ? camera : other_camera, *origin, place);
                },
            .select =
                [&](const double x, const double y, const bool none) {
                    if (!scene.loading().done) return std::string("the route is still loading");
                    if (none) {
                        editor_deselect = true;
                    } else {
                        editor_select_at = glm::vec2{static_cast<float>(x * 2.0 - 1.0), static_cast<float>(1.0 - y * 2.0)};
                    }
                    return std::string{};
                },
            .pick =
                [&](const float x0, const float y0, const float x1, const float y1, editor::PickReply reply) {
                    if (!editor_pick || !scene.loading().done) {
                        if (reply) reply({});
                        return;
                    }
                    editor_pick->ask(x0, y0, x1, y1, [reply = std::move(reply)](const PickAnswer& answer) {
                        editor::PickResult result{.done = answer.done, .ground = answer.ground};
                        for (const auto& o : answer.objects) result.objects.push_back({o.tile_x, o.tile_z, o.uid});
                        if (reply) reply(result);
                    });
                },
            .ground_under = [&](const float x, const float y) { return editor_ground_under(scene, edit_camera_seen, x, y); },
            .ground_at =
                [&](const formats::RoutePosition& place) -> std::optional<editor::SurfaceHit> {
                    const auto origin = scene.origin();
                    if (!origin) return std::nullopt;
                    return editor_ground_hit(scene, *origin, editor_scene_point(*origin, place));
                },
            .track_near =
                [&](const formats::RoutePosition& place, const double metres) -> std::optional<editor::SurfaceHit> {
                    const auto origin = scene.origin();
                    if (!origin) return std::nullopt;
                    const auto found = scene.editor_track_near(editor_scene_point(*origin, place), static_cast<float>(metres));
                    if (!found) return std::nullopt;
                    editor::SurfaceHit hit;
                    hit.place = renderer::route_position(found->first, *origin);
                    hit.heading = found->second;
                    hit.track = true;
                    return hit;
                },
            .model_box = [&](const editor::PickedObject& object) { return scene.editor_model_box({object.tile_x, object.tile_z, object.uid}); },
            .show_signals = [&](std::shared_ptr<const editor::SignalsShown> signals) { scene.show_signals(std::move(signals)); },
            .thumbnail = [&](const std::string& path) { return editor_thumbnails->get(path); },
            .scene_thumbnail = [&](const std::string& name, const std::function<editor::ThumbnailScene()>& scene) { return editor_thumbnails->get(name, scene); },
            .picture = [&](const std::string& key, const std::uint32_t width, const std::uint32_t height, const std::vector<std::uint8_t>& rgba) {
                return editor_thumbnails->picture(key, width, height, rgba);
            },
            .vfs = [&] { return scene.shared_vfs(); },
            .model_lamps = [&](const std::string& model) -> std::optional<editor::LampSource> {
                auto found = scene.editor_model_lamps(model);
                if (!found) return std::nullopt;
                return editor::LampSource{.shape = std::move(found->first), .lights = std::move(found->second)};
            },
            .set_model_lamps = [&](const std::string& shape, const std::vector<formats::ShapeLight>& lights) { scene.editor_set_model_lamps(shape, lights); },
            .unsaved_model = [&] { return scene.editor_unsaved_model(); },
            .save_model = [&] { return scene.editor_save_model(); },
            .model_edits = [&] { return scene.editor_model_edits(); },
            .put_model_back = [&](const editor::ModelEdit& edit) { return scene.editor_put_model_back(edit); },
            .show_consist =
                [&](const std::filesystem::path& file) {
                    if (!edit_camera_made) {
                        other_camera = camera;
                        edit_camera_made = true;
                    }
                    auto& edit = cameras_swapped ? camera : other_camera;
                    std::optional<std::pair<glm::vec3, glm::vec3>> look;
                    const auto error = scene.editor_show_consist(file, edit.eye(), look);
                    // Seen whole from its side when first put down.
                    if (error.empty() && look) {
                        const auto ahead = glm::normalize(look->second - look->first);
                        edit.fly = true;
                        edit.position = look->first;
                        edit.pitch = -std::asin(std::clamp(ahead.y, -1.0f, 1.0f));
                        edit.yaw = std::atan2(-ahead.x, -ahead.z);
                        edit.target = edit.position + edit.forward() * edit.distance;
                    }
                    return error;
                },
            .hide_consist = [&] { scene.editor_hide_consist(); },
            .consist_place = [&]() -> std::optional<editor::PlayStart> {
                editor::PlayStart start;
                return scene.editor_consist_place(start) ? std::optional(start) : std::nullopt;
            },
            .consist_car_at = [&](const float x, const float y, const bool through) { return scene.editor_consist_car_at(x, y, through); },
            .mark_consist = [&](const std::vector<std::size_t>& cars) { scene.editor_mark_consist(cars); },
            .consist_view =
                [&](const editor::ConsistViewAsk& ask) {
                    return (ask.kind == editor::ConsistViewAsk::Kind::car ? car_studio : consist_studio)->view(ask, scene.shared_vfs());
                },
            .consist_views_close =
                    [&] {
                        consist_studio->close();
                        consist_pictures->close();
                        return consist_studio->memory() + consist_pictures->memory();
                    },
            .car_view_close = [&] { car_studio->close(); },
            .consist_car_picture = [&](const std::string& folder, const std::string& name, const bool engine) { return consist_pictures->get(folder, name, engine); },
            .open_files = [](const std::string& description, const std::string& pattern) {
                return open_files_dialog({}, core::utf8_path(description).wstring(), core::utf8_path(pattern).wstring());
            },
            .car_companions =
                [&](const std::map<std::string, std::string>& companions, const std::string& route) {
                    scene.editor_car_companions(companions, route);
                    consist_studio->set_companions(companions, route);
                    car_studio->set_companions(companions, route);
                },
            .route_built = [&](const std::filesystem::path& installation) { scene.editor_route_built(installation); },
            .car_lamp = [&](const std::string& folder, const std::string& name, const bool engine,
                            const std::int32_t lamp) { scene.editor_car_lamp(folder, name, engine, lamp); },
            .train_settings = [] { return remembered_train_settings(); },
            .mods = [&](const std::string& request, const bool may_change) { return game_mods.command(request, may_change); },
            .bones_models = &BonesStudio::people,
            .bones_rig = &BonesStudio::rig,
            .bones_view = [&](const editor::BonesViewAsk& ask) { return bones_studio->view(ask, scene.shared_vfs()); },
            .bones_view_close = [&] { bones_studio->close(); },
#ifdef _WIN32
            .pick_folder =
                [](const std::filesystem::path& start, const std::string& title) {
                    return open_folder_dialog(start, std::filesystem::path(std::u8string(title.begin(), title.end())).wstring());
                },
#endif
        });
    }
    struct EditorGone {
        ~EditorGone() { editor_host = nullptr; }
    } editor_gone;
#endif
    // Told to close: by its cross, a menu, the system. The editor asks first
    // about what is not saved.
    const auto closing = [&] {
        if (!glfwWindowShouldClose(window.get())) return false;
#ifdef OPENRTS_HAS_IMGUI
        if (editor && !editor_restart_wanted && !editor->may_close()) {
            glfwSetWindowShouldClose(window.get(), GLFW_FALSE);
            return false;
        }
#endif
        return true;
    };
    while (!closing()) {
        hang_watch.frame_step("the frame: input and the scene's update");
        // OPENRTS_TEST_DEVICE_LOST=<s> (automated runs): the device taken away at that second, the card itself untouched.
        if (static const char* test = std::getenv("OPENRTS_TEST_DEVICE_LOST"); test && glfwGetTime() >= std::atof(test)) {
            static bool done = false;
            if (!std::exchange(done, true)) wgpuDeviceDestroy(device);
        }
        // Deliver a device-lost callback before any surface call of this span
        // (wgpu-native panics inside the call once the device is gone).
        wgpuDevicePoll(device, false, nullptr);
        wgpuInstanceProcessEvents(context.context.instance());
        // The device lost (renderer::device_lost: the driver reset it, as a
        // full screen switch did on Vulkan with DLSS, testers 2026-11-28):
        // the game ends here with its own code, the menu says why, instead
        // of wgpu-native aborting at the surface's next call.
        if (renderer::device_lost()) {
            std::cerr << trf("openRTS: the graphics device was lost (%s); the game ends. Another graphics API may hold it.",
                             renderer::device_lost_reason().c_str())
                      << std::endl;
            lost = true;
            break;
        }
        if (fg_real_pending && frame_generator) {
            // The drawn frame of the pair, one display frame after the made
            // one. It waits for this iteration because a surface has one
            // acquire and one present a frame; a second acquire of the same
            // surface in one iteration panics in wgpu-native.
            //
            // The size comes first: a window resized since the made frame
            // leaves the surface out of date, and acquiring that would be
            // the panic's "surface image is already acquired" at the next,
            // main, acquire. Minimised, there is nothing to show.
            int pending_width = 0, pending_height = 0;
            glfwGetFramebufferSize(window.get(), &pending_width, &pending_height);
            if (pending_width > 0 && pending_height > 0) surface.resize(static_cast<std::uint32_t>(pending_width),
                                                                        static_cast<std::uint32_t>(pending_height));
            if (pending_width > 0 && pending_height > 0) {
                if (const auto texture = surface.acquire()) {
                    const auto view = wgpuTextureCreateView(texture, nullptr);
                    auto hold_encoder = wgpuDeviceCreateCommandEncoder(device, nullptr);
                    frame_generator->copy(hold_encoder, view);
                    const auto hold_commands = wgpuCommandEncoderFinish(hold_encoder, nullptr);
                    const auto queue = wgpuDeviceGetQueue(device);
                    wgpuQueueSubmit(queue, 1, &hold_commands);
                    wgpuQueueRelease(queue);
                    surface.present();
                    wgpuCommandBufferRelease(hold_commands);
                    wgpuCommandEncoderRelease(hold_encoder);
                    wgpuTextureViewRelease(view);
                    wgpuTextureRelease(texture);
                }
            }
            frame_generator->finish_frame();
            fg_real_pending = false;
            continue;
        }
        // The start's loading (as the last update left it): its screen, no
        // input for the scene, and for a start in the cab no time passing.
        const auto loading = scene.loading();
        // The FPS limit: the wait comes before the input is read. None while
        // the start loads: the world streams in a step a frame.
        // In the background (another window in front, or minimised): at most
        // 30 frames/s; in front again, the setting.
        const bool background = !options.fps_background
                                && (glfwGetWindowAttrib(window.get(), GLFW_FOCUSED) == GLFW_FALSE
                                    || glfwGetWindowAttrib(window.get(), GLFW_ICONIFIED) == GLFW_TRUE);
        // VR: the headset paces the frames (xrWaitFrame), never the limit
        // (openRTS's fake headset does not).
        const bool vr_paced =
#ifdef OPENRTS_HAS_XR
            vr != nullptr && !vr->fake();
#else
            false;
#endif
        limiter.set(vr_paced ? 0 : frame_limit(options.editor ? editor_fps : panel.fps_limit, !loading.done, background));
        panel.background = background && !vr_paced && loading.done;
        limiter.wait();
        stage_clock.start();
#ifdef OPENRTS_HAS_IMGUI
        if (editor) {
            // MCP's calls, between frames.
            editor->poll();
            // The tab shown has its camera in `camera` (once loaded).
            const bool edit_view = editor->tab() == editor::Tab::edit && loading.done;
            if (edit_view != cameras_swapped) {
                if (edit_view && !edit_camera_made) {
                    // The Edit tab's first camera: where the game's view is, flying.
                    other_camera = camera;
                    edit_camera_made = true;
                }
                if (!other_camera.fly && edit_view) {
                    const auto eye = other_camera.eye();
                    other_camera.fly = true;
                    other_camera.position = eye;
                }
                std::swap(camera, other_camera);
                if (edit_view) {
                    camera.set_zoom(1.0f);
                    camera.min_far = 0.0f;
                }
                cameras_swapped = edit_view;
                scene.show_bare_ground(edit_view);
                // Whatever the buttons were doing ends with the tab.
                input.fly_looking = input.orbit_left = input.orbit_right = input.orbit_dragging = false;
                input.editor_orbit = input.editor_pan = false;
                input.editor_dx = input.editor_dy = 0.0;
                input.look = {};
            }
        }
#endif
        // The mouse lock: the wheel's click switches it; in force but over
        // the panel (Esc), the start menu, the loading and a capture.
        if (std::exchange(input.lock_toggled, false)) {
            set_mouse_lock(!mouse_lock());
            remember("mouse_lock", mouse_lock() ? "1" : "0");
            panel.lock_note_until = ImGui::GetTime() + 3.0;
        }
        input.locked = mouse_lock() && !capture && !panel.menu && loading.done && !panels_shown() && !panel.game_menu.open && !options.editor
                       && !scene.desks_open();
        input.control_in_hand = scene.control_in_hand();
        update_cursor_capture(window.get(), input);
        center_locked_cursor(window.get(), input);
        panel.mouse_locked = input.locked;
        events.poll(glfwPollEvents);
        input.skip_motion = false;
        const double now = glfwGetTime();
        pad_frame(window.get(), game_pad, input, now);
        test_pointer(window.get());
        if (effects_later && now - frame_log_start >= effects_later->first) {
            apply_effects(effects_later->second);
            std::fprintf(stderr, "[test] effects %s at %.2f s\n", effects_later->second.c_str(), now - frame_log_start);
            effects_later.reset();
        }
        if (experimental_later && now - frame_log_start >= *experimental_later) {
            if (panel.experimental_supported) renderer.set_shading_path(renderer::ShadingPath::experimental);
            std::fprintf(stderr, "[test] experimental path at %.2f s\n", now - frame_log_start);
            experimental_later.reset();
        }
        if (!panel.window_mode_fixed) {
            // Alt+Enter: the window, or the full screen kind chosen last.
            const auto down = [&window](const int key) { return key_down(window.get(), key); };
            // OPENRTS_TEST_ALT_ENTER=<s>[,<s>...] (automated runs): Alt+Enter held for a frame at those seconds.
            static std::vector<double> test_at = [] {
                std::vector<double> times;
                if (const char* text = std::getenv("OPENRTS_TEST_ALT_ENTER")) {
                    for (std::string rest = text; !rest.empty();) {
                        times.push_back(std::atof(rest.c_str()));
                        const auto comma = rest.find(',');
                        rest = comma == std::string::npos ? std::string{} : rest.substr(comma + 1);
                    }
                }
                return times;
            }();
            bool test_press = false;
            if (!test_at.empty() && now >= test_at.front()) {
                test_at.erase(test_at.begin());
                test_press = !input.window_mode_key_down;
                std::fprintf(stderr, "[test] Alt+Enter at %.2f s\n", now);
            }
            const bool switch_keys =
                test_press || ((down(GLFW_KEY_LEFT_ALT) || down(GLFW_KEY_RIGHT_ALT)) && (down(GLFW_KEY_ENTER) || down(GLFW_KEY_KP_ENTER)));
            if (switch_keys && !input.window_mode_key_down) {
                panel.window_mode = panel.window_mode == WindowMode::windowed ? panel.full_mode : WindowMode::windowed;
                remember("window_mode", window_mode_key(panel.window_mode));
            }
            input.window_mode_key_down = switch_keys;
            if (window_mode.applied() != panel.window_mode) surface.renew(tr("the window's mode"), true);
            window_mode.apply(window.get(), panel.window_mode);
        }
        // The place and size in a window only (not the monitor's when full).
        if (placement_keeper && window_mode.applied() == WindowMode::windowed) placement_keeper->update(window.get(), now);
        {
            const auto gpu_times = pass_timer.take();
            if (frame_log) {
                // t, frame ms, the stages, the GPU's frame (blank: not read
                // this frame), the lamps and their shadows, the instances.
                *frame_log << now - frame_log_start << ',' << (now - last_time) * 1000.0;
                for (const double ms : stages) *frame_log << ',' << ms;
                *frame_log << ',';
                if (gpu_times.frames > 0) *frame_log << gpu_times.frame_ms / gpu_times.frames;
                const auto effect_stats = effects.stats();
                *frame_log << ',' << effect_stats.lights << ',' << effect_stats.lamp_shadows << ',' << renderer.frame_counts().instances;
                // The shadows' rays pass (GPU ms; blank: not read this frame).
                *frame_log << ',';
                if (const auto rays = static_cast<std::size_t>(renderer::GpuPass::ray_shadows); gpu_times.frames > 0 && gpu_times.seen[rays])
                    *frame_log << gpu_times.ms[rays] / gpu_times.frames;
                // The sky's rays pass (as above).
                *frame_log << ',';
                if (const auto sky = static_cast<std::size_t>(renderer::GpuPass::ray_sky); gpu_times.frames > 0 && gpu_times.seen[sky])
                    *frame_log << gpu_times.ms[sky] / gpu_times.frames;
                // Their denoiser's filter (as above).
                *frame_log << ',';
                if (const auto filter = static_cast<std::size_t>(renderer::GpuPass::ray_sky_denoise); gpu_times.frames > 0 && gpu_times.seen[filter])
                    *frame_log << gpu_times.ms[filter] / gpu_times.frames;
                // The reflections by rays, then the light kept in the world (as above).
                for (const auto pass : {renderer::GpuPass::ray_reflect, renderer::GpuPass::light_cache}) {
                    *frame_log << ',';
                    if (const auto at = static_cast<std::size_t>(pass); gpu_times.frames > 0 && gpu_times.seen[at])
                        *frame_log << gpu_times.ms[at] / gpu_times.frames;
                }
                // The update's parts (update_parts.hpp), the window's own, the grass, the lamps.
                const auto& parts = update_parts();
                for (const double ms : parts.ms) *frame_log << ',' << ms;
                *frame_log << ',' << (std::max)(stages[static_cast<std::size_t>(FrameStage::update)] * 1000.0 - parts.sum(), 0.0) << ','
                           << parts.grass_ms << ',' << parts.grass_rebuilds << ',' << parts.lamps;
                *frame_log << '\n';
            }
            if (benchmark) {
                // The frame to the benchmark; its course on the screen; at
                // its end the result written and the game closed.
                double cpu_seconds = 0.0;
                for (const double seconds : stages) cpu_seconds += seconds;
                const double wait_seconds = stages[static_cast<std::size_t>(FrameStage::wait)];
                const bool behind = glfwGetWindowAttrib(window.get(), GLFW_FOCUSED) == GLFW_FALSE
                                    || glfwGetWindowAttrib(window.get(), GLFW_ICONIFIED) == GLFW_TRUE;
                // The passes' times this frame (their mean over the frames
                // read), what was drawn, uploaded and compiled.
                std::span<const double> pass_ms;
                if (gpu_times.fragment_frames > 0 && benchmark->phase() == BenchmarkRecorder::Phase::measuring) {
                    for (std::size_t i = 0; i < renderer::gpu_group_count; ++i) benchmark_fragments[i] += gpu_times.group_fragments[i];
                    benchmark_fragment_frames += gpu_times.fragment_frames;
                }
                if (gpu_times.frames > 0) {
                    for (std::size_t i = 0; i < renderer::gpu_pass_count; ++i)
                        benchmark_pass_ms[i] = gpu_times.seen[i] ? gpu_times.ms[i] / gpu_times.frames : 0.0;
                    for (std::size_t i = 0; i < renderer::gpu_group_count; ++i)
                        benchmark_pass_ms[renderer::gpu_pass_count + i] = gpu_times.group_seen[i] ? gpu_times.group_ms[i] / gpu_times.frames : 0.0;
                    pass_ms = benchmark_pass_ms;
                }
                const auto budget = core::load_budget();
                std::array<double, frame_stage_count> stage_ms{};
                for (std::size_t i = 0; i < frame_stage_count; ++i) stage_ms[i] = stages[i] * 1000.0;
                const auto event = benchmark->frame({
                    .now = now,
                    .loaded = loading.done,
                    .frame_ms = static_cast<float>((now - last_time) * 1000.0),
                    .cpu_ms = (cpu_seconds - wait_seconds) * 1000.0,
                    .update_ms = stages[static_cast<std::size_t>(FrameStage::update)] * 1000.0,
                    .wait_ms = wait_seconds * 1000.0,
                    .gpu_ms = gpu_times.frames > 0 ? gpu_times.frame_ms / gpu_times.frames : -1.0,
                    .stage_ms = stage_ms,
                    .background = behind,
                    .vram_mb = panel.video_memory.known ? panel.video_memory.usage / 1048576 : 0,
                    .pass_ms = pass_ms,
                    .work = renderer::take_gpu_work(),
                    .loading_busy = !loading.done || budget.busy > 0 || budget.waiting > 0,
                });
                static constexpr const char* preset_keys[] = {"low", "medium", "high", "ultra", "watt_burning"};
                // The full benchmark's part: its name as shown, and its result's
                // renderer and preset.
                const auto plan_result = [&](const std::size_t segment) {
                    BenchmarkResult part;
                    if (!ab_plan.empty()) {
                        part.segment = ab_plan[(std::min)(segment, ab_plan.size() - 1)].key;
                        part.renderer = "new";
                        part.preset = "high";
                    } else if (segment < benchmark_plan.size()) {
                        const auto& plan = benchmark_plan[segment];
                        part.segment = plan.key;
                        part.renderer = plan.new_renderer ? "new" : "rts";
                        part.preset = plan.preset >= 0 && plan.preset < 5 ? preset_keys[plan.preset] : "default";
                    }
                    return part;
                };
                // A part measured (the ordinary benchmark's one) as its result.
                const auto measured = [&](const std::size_t segment) {
                    BenchmarkResult result = benchmark->full() ? plan_result(segment) : BenchmarkResult{};
                    result.scene = options.benchmark_scene;
                    result.version = core::version_text();
                    {
                        const std::time_t at = std::time(nullptr);
                        std::tm local{};
#ifdef _WIN32
                        localtime_s(&local, &at);
#else
                        localtime_r(&at, &local);
#endif
                        char date[32];
                        std::strftime(date, sizeof date, "%Y-%m-%d %H:%M", &local);
                        result.date = date;
                    }
                    const auto computer = computer_info();
                    result.cpu = computer.cpu;
                    result.processors = computer.processors;
                    result.ram_mb = computer.ram_mb;
                    result.os = computer.os;
                    result.gpu = adapter_names.device;
                    result.api = adapter_names.api;
                    result.driver = driver_shown;
                    result.power = computer.power;
                    result.cpu_vendor = computer.cpu_vendor;
                    result.cpu_family = computer.cpu_family;
                    result.cpu_model = computer.cpu_model;
                    result.cpu_stepping = computer.cpu_stepping;
                    result.gpu_vendor_id = adapter_names.vendor_id;
                    result.gpu_device_id = adapter_names.device_id;
                    if (auto* monitor = monitor_of(window.get()))
                        if (const auto* mode = glfwGetVideoMode(monitor)) result.refresh_hz = mode->refreshRate;
                    result.gpu_integrated = adapter_names.integrated;
                    result.shared_mb = panel.video_memory.known ? panel.video_memory.shared_total / 1048576 : 0;
                    // The route as measured (benchmark.hpp: route_version_of),
                    // read once: its .trk and .tdb through the game's files.
                    static std::string route_version;
                    static bool route_read = false;
                    if (!route_read) {
                        route_read = true;
                        const auto* bench = benchmark_scene(options.benchmark_scene);
                        const auto folder = bench ? core::VirtualPath::parse(std::string("ROUTES/") + bench->route) : std::nullopt;
                        const auto world = folder ? folder->resolve("WORLD") : std::nullopt;
                        if (folder && world && scene.vfs()) {
                            const auto& vfs = *scene.vfs();
                            std::vector<RouteFile> files;
                            for (const auto& entry : vfs.list(*folder)) {
                                if (entry.directory) continue;
                                std::string name(entry.path.filename());
                                std::transform(name.begin(), name.end(), name.begin(), [](const unsigned char c) { return static_cast<char>(std::tolower(c)); });
                                if (!name.ends_with(".trk") && !name.ends_with(".tdb")) continue;
                                files.push_back({.name = name, .content = vfs.read(entry.path).value_or(std::string{}), .size = entry.size});
                            }
                            for (const auto& entry : vfs.list(*world))
                                if (!entry.directory) {
                                    std::string name(entry.path.filename());
                                    std::transform(name.begin(), name.end(), name.begin(), [](const unsigned char c) { return static_cast<char>(std::tolower(c)); });
                                    files.push_back({.name = "world/" + name, .content = {}, .size = entry.size});
                                }
                            route_version = route_version_of(std::move(files));
                            if (!route_version.empty()) std::cout << trf("benchmark: the route %s, version %s", bench->route, route_version.c_str()) << std::endl;
                        }
                    }
                    result.route_version = route_version;
                    result.vram_mb = panel.video_memory.known ? panel.video_memory.total / 1048576 : 0;
                    result.vram_budget_mb = panel.video_memory.known ? panel.video_memory.budget / 1048576 : 0;
                    glfwGetFramebufferSize(window.get(), &result.width, &result.height);
                    // An A/B part at a fixed render size: the size drawn.
                    if (benchmark_render_height > 0 && fixed_targets.width > 0) {
                        result.width = static_cast<int>(fixed_targets.width);
                        result.height = static_cast<int>(fixed_targets.height);
                    }
                    result.window = window_mode_key(window_mode.applied());
                    const bool new_renderer = renderer.shading_path() == renderer::ShadingPath::experimental;
                    result.renderer = new_renderer ? "new" : "rts";
                    // The settings drawn with: the full one's part's, else the player's.
                    const auto settings = benchmark->full() ? panel_graphics(panel) : load_graphics_settings();
                    if (!benchmark->full()) {
                        const auto preset = matching_graphics_preset(settings);
                        result.preset = preset ? preset_keys[static_cast<int>(*preset)] : "custom";
                    }
                    result.aa = benchmark_aa;
                    result.hdr = options.hdr;
                    // Grass is the new renderer's.
                    result.grass = new_renderer && settings.grass;
                    result.draw_distance = static_cast<int>(settings.world_draw_distance);
                    benchmark->fill(result, segment);
                    const auto peaks = process_peaks();
                    result.peak_commit_mb = peaks.commit_mb;
                    result.peak_working_set_mb = peaks.working_set_mb;
                    // What the part could not use.
                    const auto& e = settings.effects;
                    if (new_renderer && !renderer::ray_queries() && (e.ray_shadows || e.ray_sky > 0 || e.ray_bounce || e.ray_reflections))
                        result.notes.emplace_back("This video card has no ray tracing here: the preset's ray effects were not drawn.");
                    if (benchmark->full() && segment == 0 && !panel.experimental_supported)
                        result.notes.emplace_back("The new renderer does not draw with OpenGL: the RTS renderer alone was measured.");
                    else if (benchmark->full() && !new_renderer)
                        result.notes.emplace_back("The RTS renderer's video memory includes the new renderer's textures, loaded for the parts after it.");
                    // The main pass's split (renderer::GpuGroup): timestamps
                    // inside a pass, which not every graphics API has.
                    if (result.gpu_timers && !pass_timer.can_split_passes())
                        result.notes.emplace_back("The video card cannot time inside a pass here: the main pass is not split into its groups.");
                    // The study of the cut-outs: the fragments shaded per pixel
                    // drawn, in all and by group; the cut-outs drawn.
                    if (benchmark_fragment_frames > 0 && result.width > 0 && result.height > 0) {
                        const double pixels = static_cast<double>(result.width) * static_cast<double>(result.height);
                        const double frames = static_cast<double>(benchmark_fragment_frames);
                        double total = 0.0;
                        for (const double f : benchmark_fragments) total += f;
                        result.fragments.emplace_back(renderer::gpu_pass_name(renderer::GpuPass::main), total / frames / pixels);
                        for (std::size_t i = 0; i < renderer::gpu_group_count; ++i)
                            if (benchmark_fragments[i] > 0.0)
                                result.fragments.emplace_back(renderer::gpu_group_name(static_cast<renderer::GpuGroup>(i)), benchmark_fragments[i] / frames / pixels);
                        std::cout << "benchmark: " << result.segment << ": fragments shaded per pixel " << total / frames / pixels << std::endl;
                    }
                    if (renderer::benchmark_cutout_study()) {
                        const auto cut = renderer.cutout_stats();
                        std::cout << "benchmark: " << result.segment << ": cut-outs drawn " << cut.batches << " (" << cut.instances << " instances), never cut "
                                  << cut.never_cut_batches << " (" << cut.never_cut_instances << " instances); made " << cut.made << ", never cut "
                                  << cut.never_cut_made << std::endl;
                    }
                    // The window out of focus through the part's measure: the
                    // pause (benchmark.hpp: focus_unfit), or Windows may have
                    // slowed it (behind_distorts).
                    if (result.paused_seconds > 0.0)
                        std::cout << trf("benchmark: the measure paused for %.1f s with the window out of focus", result.paused_seconds) << std::endl;
                    if (focus_unfit(result)) {
                        std::cout << tr("benchmark: the window was out of focus for more than a tenth of the measure: the result is not for the channel; "
                                        "restart the measure and do not switch to other windows")
                                  << std::endl;
                    } else if (behind_distorts(result)) {
                        result.notes.emplace_back(behind_note);
                        std::cout << trf("benchmark: %s", behind_text(result).c_str()) << std::endl;
                    }
                    // The frames held to the monitor by the video card's
                    // settings (benchmark.hpp: vsync_capped).
                    if (vsync_capped(result)) {
                        result.notes.emplace_back(vsync_note);
                        std::cout << trf("benchmark: %s: the FPS held at the monitor's %d Hz", result.segment.c_str(), result.refresh_hz) << std::endl;
                    }
                    // Other programs on the video card through the part's measure.
                    if (benchmark_gpu_watch) {
                        result.foreign_gpu = benchmark_gpu_watch->end_part();
                        if (foreign_load_distorts(result.foreign_gpu)) {
                            result.notes.emplace_back(foreign_load_note);
                            std::cout << trf("benchmark: %s", foreign_load_text(result.foreign_gpu, true).c_str()) << std::endl;
                        }
                    }
                    if (!ab_plan.empty()) {
                        switch (ab_plan[(std::min)(segment, ab_plan.size() - 1)].change) {
                        case AbChange::no_textures:
                            result.notes.emplace_back("Every texture read at its smallest mip: the cut-outs' edges (trees, fences) change with it.");
                            break;
                        case AbChange::no_prepass:
                            result.notes.emplace_back("Without the depth pre-pass there is no ambient occlusion either.");
                            break;
                        case AbChange::render_height:
                            result.notes.emplace_back("Drawn at a fixed size, whatever the window's, and stretched to the window: the size here is the drawn one.");
                            break;
                        case AbChange::no_msaa:
                            result.notes.emplace_back("Measured in a second start: MSAA is set when the game starts.");
                            break;
                        default: break;
                        }
                    }
                    return result;
                };
                if (event == BenchmarkRecorder::Event::next) {
                    auto part = measured(benchmark->segment() - 1);
                    if (part.segment != ab_warm_up_key) benchmark_parts.push_back(std::move(part));
                }
                if (event == BenchmarkRecorder::Event::settle || event == BenchmarkRecorder::Event::next) {
                    // A part's wait: its settings in place (never saved: the
                    // state is frozen), the camera and the clock back at the
                    // flight's start and held there.
                    if (!benchmark_camera) {
                        benchmark_camera = camera;
                        benchmark_time_of_day = clock.time_of_day;
                        benchmark_player = panel_graphics(panel);
                    }
                    if (!ab_plan.empty()) {
                        // An A/B part: High with its one change; those the
                        // settings do not hold set here for the part.
                        const auto& part = ab_plan[(std::min)(benchmark->segment(), ab_plan.size() - 1)];
                        const auto settings = ab_benchmark_settings(part, benchmark_player);
                        set_panel_graphics(panel, settings);
                        panel.effects.material_view = settings.effects.material_view;
                        panel.kept_graphics = settings;
                        panel.kept_graphics.msaa = benchmark_player.msaa;
                        panel.dlss_mode = 0;
                        panel.taa_scale = 0;
                        renderer.set_shading_path(renderer::ShadingPath::experimental);
                        renderer::benchmark_texture_bias() = part.change == AbChange::no_textures ? 15.0f : 0.0f;
                        renderer::benchmark_no_camera_depth() = part.change == AbChange::no_prepass || part.change == AbChange::no_gtao_no_prepass;
                        renderer::benchmark_cutouts_as_opaque() = part.change == AbChange::cutouts_opaque;
                        renderer::benchmark_early_alpha_test() = part.change == AbChange::early_alpha;
                        // The study measures the cut-outs' depth first
                        // against the way before it (off but in its part).
                        if (renderer::benchmark_cutout_study()) renderer::cutout_depth_first() = part.change == AbChange::cutout_prepass;
                        benchmark_render_height = part.change == AbChange::render_height ? part.render_height : options.benchmark_ab_height;
                    } else {
                        const auto& plan = benchmark_plan[(std::min)(benchmark->segment(), benchmark_plan.size() - 1)];
                        const auto settings = full_benchmark_settings(plan, benchmark_player);
                        set_panel_graphics(panel, settings);
                        panel.kept_graphics = settings;
                        panel.kept_graphics.msaa = benchmark_player.msaa;
                        panel.dlss_mode = 0;
                        panel.taa_scale = 0;
                        if (panel.experimental_supported)
                            renderer.set_shading_path(plan.new_renderer ? renderer::ShadingPath::experimental : renderer::ShadingPath::rts_compatible);
                    }
                    camera = *benchmark_camera;
                    clock.time_of_day = benchmark_time_of_day;
                    std::cout << trf("benchmark: part %d of %d, %s: waiting for the loading to settle", static_cast<int>(benchmark->segment() + 1),
                                     static_cast<int>(benchmark->segments()), benchmark_segment_label(plan_result(benchmark->segment())).c_str())
                              << std::endl;
                }
                if (event == BenchmarkRecorder::Event::measure) {
                    if (!benchmark_gpu_watch) benchmark_gpu_watch = std::make_unique<GpuLoadWatch>();
                    benchmark_gpu_watch->begin_part();
                    benchmark_fragments = {};
                    benchmark_fragment_frames = 0;
                }
                if (event == BenchmarkRecorder::Event::measure && benchmark->full()) {
                    // The measure flies from the start, at the start's time.
                    camera = *benchmark_camera;
                    clock.time_of_day = benchmark_time_of_day;
                    std::cout << (benchmark->settle_cut()
                                      ? trf("benchmark: part %d of %d measured after %.1f s of waiting (the loading had not settled)",
                                            static_cast<int>(benchmark->segment() + 1), static_cast<int>(benchmark->segments()), benchmark->settled_for())
                                      : trf("benchmark: part %d of %d measured after %.1f s of waiting", static_cast<int>(benchmark->segment() + 1),
                                            static_cast<int>(benchmark->segments()), benchmark->settled_for()))
                              << std::endl;
                }
                const std::string part_text = !ab_plan.empty() ? trf("A/B run, part %d of %d: %s.", static_cast<int>(benchmark->segment() + 1),
                                                                    static_cast<int>(benchmark->segments()),
                                                                    benchmark_segment_label(plan_result(benchmark->segment())).c_str())
                                              : benchmark->full() ? trf("Full benchmark, part %d of %d: %s.", static_cast<int>(benchmark->segment() + 1),
                                                                      static_cast<int>(benchmark->segments()),
                                                                      benchmark_segment_label(plan_result(benchmark->segment())).c_str())
                                                                : std::string{};
                switch (benchmark->phase()) {
                case BenchmarkRecorder::Phase::loading: panel.benchmark_note = tr("Benchmark: loading the scene"); break;
                case BenchmarkRecorder::Phase::warming: panel.benchmark_note = tr("Benchmark: warming up"); break;
                case BenchmarkRecorder::Phase::settling:
                    panel.benchmark_note = part_text + " " + trf("Waiting at the start until the loading and the shaders' compiling settle: %.0f s (at most %.0f).",
                                                                 benchmark->settling_for(now), benchmark_settle_max_seconds);
                    break;
                case BenchmarkRecorder::Phase::measuring:
                    // Out of focus: paused, then measured past the pause's share.
                    if (benchmark->paused())
                        panel.benchmark_note = part_text + (part_text.empty() ? "" : " ") +
                                               tr("Benchmark: paused while the window is out of focus. Come back to the game's window: the measure goes on.");
                    else if (benchmark->pause_spent() && behind)
                        panel.benchmark_note = part_text + (part_text.empty() ? "" : " ") +
                                               tr("Benchmark: the window has been out of focus too long, this measure is not for the channel. Restart it and do not "
                                                  "switch to other windows.");
                    else if (benchmark->full())
                        panel.benchmark_note = part_text + " " + trf("Measuring, %d of %d s.", static_cast<int>(benchmark->progress(now) * benchmark->seconds()),
                                                                     benchmark->seconds());
                    else
                        panel.benchmark_note = trf("Benchmark: measuring, %d of %d s", static_cast<int>(benchmark->progress(now) * benchmark->seconds()),
                                                   benchmark->seconds());
                    break;
                case BenchmarkRecorder::Phase::done: panel.benchmark_note = tr("Benchmark: done"); break;
                }
                panel.benchmark_running = benchmark->phase() != BenchmarkRecorder::Phase::done;
                if (event == BenchmarkRecorder::Event::done) {
                    BenchmarkRun run{.full = benchmark->full(), .ab = !ab_plan.empty(), .seconds = benchmark->seconds()};
                    if (benchmark->full()) {
                        benchmark_parts.push_back(measured(benchmark->segment()));
                        run.segments = std::move(benchmark_parts);
                    } else {
                        run.segments.push_back(measured(0));
                    }
                    const std::filesystem::path file(std::u8string(options.benchmark_file.begin(), options.benchmark_file.end()));
                    // The A/B run's second start (the part without MSAA):
                    // the first start's parts before it, the files again.
                    if (options.benchmark_ab_msaa) {
                        if (auto first = read_benchmark_json(benchmark_sibling(file, ".json")); first && first->ab && !first->segments.empty()) {
                            auto parts = std::move(first->segments);
                            for (auto& part : run.segments) parts.push_back(std::move(part));
                            run.segments = std::move(parts);
                        } else {
                            std::cerr << tr("benchmark: the A/B run's first parts were not found: the part without MSAA written alone") << std::endl;
                        }
                    }
                    const bool written = write_benchmark_files(file, run);
                    const auto graph = benchmark_sibling(file, "-graph.png");
                    if (!write_benchmark_graph(graph, run))
                        std::cerr << trf("benchmark: the graph could not be written to %s", core::path_text(graph).c_str()) << std::endl;
                    if (written) {
                        for (const auto& result : run.segments)
                            std::cout << trf("benchmark: %s%.0f FPS, 1%% low %.0f, 0.1%% low %.0f, P99 %.1f ms", run.full ? (benchmark_segment_label(result) + ": ").c_str() : "",
                                             result.frames.fps, result.frames.low1, result.frames.low01, result.frames.p99)
                                      << std::endl;
                        std::cout << trf("benchmark: the result in %s", core::path_text(file).c_str()) << std::endl;
                    } else {
                        std::cerr << trf("benchmark: the result could not be written to %s", core::path_text(file).c_str()) << std::endl;
                    }
                    // The A/B run's part without MSAA: a second start after
                    // this one (main.cpp), MSAA being set at the start.
                    if (written && !ab_plan.empty() && !options.benchmark_ab_msaa && !options.benchmark_ab_study) {
                        benchmark_msaa_part_wanted = true;
                        std::cout << tr("benchmark: the part without MSAA in a second start") << std::endl;
                    }
                    glfwSetWindowShouldClose(window.get(), GLFW_TRUE);
                }
            }
            panel.stats.add(now - last_time, stages, gpu_times);
        }
        stages = {};
        const auto elapsed = static_cast<float>((std::min)(now - last_time, max_frame_seconds));
        // The map editor's pace: this frame the game's, or its windows' only
        // (the Play tab between the game's frames, by its FPS limit)?
        [[maybe_unused]] bool editor_windows_only = false;
        float scene_elapsed = elapsed;
#ifdef OPENRTS_HAS_IMGUI
        if (editor) {
            const bool paced = loading.done && !cameras_swapped && panel.fps_limit > 0 && panel.fps_limit < editor_fps && !capture
                               && snapshots_waiting.empty();
            if (paced && now < next_game_frame - 0.5 / editor_fps) {
                editor_windows_only = true;
            } else {
                const double period = paced ? 1.0 / panel.fps_limit : 0.0;
                // On time: the next a period on (no drift); late: a period from now.
                next_game_frame = now - next_game_frame < period ? next_game_frame + period : now + period;
                if (last_game_frame > 0.0) {
                    // The game's time since its last frame (the windows' frames between).
                    scene_elapsed = static_cast<float>((std::min)(now - last_game_frame, max_frame_seconds));
                    const double rate = 1.0 / (std::max)(now - last_game_frame, 1e-4);
                    panel.game_fps = panel.game_fps > 0.0 ? panel.game_fps * 0.9 + rate * 0.1 : rate;
                }
                last_game_frame = now;
            }
        }
#endif
        input.keyboard_captured = scene.keyboard_captured();
        input.on_foot = scene.engineer_on_foot();
        input.action_at_hand = scene.engineer_action_at_hand();
        if (scene.wants_close()) glfwSetWindowShouldClose(window.get(), GLFW_TRUE);
        input.scene_takes_scroll = scene.takes_scroll();
        apply_look(input, elapsed);
        update_camera_from_keyboard(window.get(), input, elapsed);
#ifdef OPENRTS_HAS_IMGUI
        // The Edit tab: Alt and the left button orbit round a point ahead,
        // the middle button moves the view sideways and up.
        if (editor && cameras_swapped) {
            const double dx = std::exchange(input.editor_dx, 0.0), dy = std::exchange(input.editor_dy, 0.0);
            editor_orbit_pan(camera, input.editor_orbit, input.editor_pan, static_cast<float>(dx), static_cast<float>(dy),
                             editor->camera_speed());
        }
#endif
#ifdef OPENRTS_HAS_IMGUI
        // Not while the keypad is the КЛУБ's (Num* its П).
        const bool fov_keyboard_free = !ImGui::GetIO().WantCaptureKeyboard && !(klub_numpad_active() && input.keyboard_captured);
#else
        const bool fov_keyboard_free = !(klub_numpad_active() && input.keyboard_captured);
#endif
        if (update_fov_keys(window.get(), fov_keys, panel.fov, elapsed, fov_keyboard_free)) remember("fov", std::to_string(panel.fov));
        camera.ease_zoom(elapsed);
        {
            // Num*, or Ctrl+0 without a keypad (no cab assigns it): the field
            // of view back to where it starts and Ctrl+wheel's zoom off
            // (testers 2026-11-18; Num+ / Num- move it, as in RTS).
            const auto held = [&](const int key) { return key_down(window.get(), key); };
            // Ctrl+Num* is the objects' bounds (scene_input), not the reset.
            const bool ctrl_held = held(GLFW_KEY_LEFT_CONTROL) || held(GLFW_KEY_RIGHT_CONTROL);
            const bool reset = fov_keyboard_free && ((held(GLFW_KEY_KP_MULTIPLY) && !ctrl_held) || (ctrl_held && held(GLFW_KEY_0)));
            if (reset && !fov_reset_down) {
                fov_return.active = true;
                fov_return.t = 0.0f;
                fov_return.from = panel.fov;
                fov_return.to = base_fov;
                fov_return.zoom_from = camera.view_zoom;
                scene.restore_screen_focus();
            }
            fov_reset_down = reset;
            // The wheel (or Num+ / Num-) meanwhile: the view is taken by hand,
            // the ease lets go.
            if (fov_keys.changed) fov_return.active = false;
            if (fov_return.active) {
                fov_return.t = (std::min)(1.0f, fov_return.t + elapsed / FovReturn::seconds);
                const float t = fov_return.t * fov_return.t * (3.0f - 2.0f * fov_return.t);
                panel.fov = fov_return.from + (fov_return.to - fov_return.from) * t;
                camera.set_zoom(fov_return.zoom_from + (1.0f - fov_return.zoom_from) * t);
                if (fov_return.t >= 1.0f) {
                    fov_return.active = false;
                    remember("fov", std::to_string(panel.fov));
                }
            }
        }
        last_time = now;

        toggle_shading_from_keyboard(window.get(), input, renderer);
        if (!panel.experimental_supported) renderer.set_shading_path(renderer::ShadingPath::rts_compatible);
        {
            // Pause: trains, DLLs, the clock and the sound stop; the free
            // camera still flies. F1 is the game's photo mode, not a pause:
            // the pause is Esc (the shell's menu) or the Pause key.
            const bool shift = key_down(window.get(), GLFW_KEY_LEFT_SHIFT)
                               || key_down(window.get(), GLFW_KEY_RIGHT_SHIFT);
            const bool pause_key = !imgui_has_keyboard() && key_down(window.get(), GLFW_KEY_PAUSE);
            if (pause_key && !input.pause_key_down) panel.paused = !panel.paused;
            input.pause_key_down = pause_key;
            const bool photo_key = !imgui_has_keyboard() && key_down(window.get(), GLFW_KEY_F1) && !shift;
            if (photo_key && !input.photo_key_down) scene.toggle_photo_mode();
            input.photo_key_down = photo_key;
            const bool photo_escape = key_down(window.get(), GLFW_KEY_ESCAPE);
            if (scene.photo_mode() && photo_escape && !input.photo_escape_down) scene.toggle_photo_mode();
            input.photo_escape_down = photo_escape;
            // A network game has none of its own: the engineer's or the
            // dispatcher's clock would stand while the others' run on.
            if (scene.networked()) panel.paused = false;
        }
        // The map editor: the world stands but in a play session (Play).
#ifdef OPENRTS_HAS_IMGUI
        const bool menu_stands = panel.game_menu.open && menu_pauses() && !scene.networked() && !editor;
        const bool world_stands = panel.paused || scene.photo_mode() || menu_stands || (editor && !session);
#else
        const bool world_stands = panel.paused || scene.photo_mode();
#endif
        if (sound) {
            sound->set_paused(world_stands || !loading.done);
            // Not silent in the background unless so chosen (key_layout.hpp).
            sound->set_background_gain(background ? background_sound_gain(background_sound()) : 1.0f);
        }
        renderer::physical_light_falloff() = panel.physical_light;
        renderer::pbr_shading() = panel.pbr;
        renderer::native_water() = panel.native_water;
        renderer::native_sky() = panel.native_sky;
        renderer::signal_lights_real_size() = panel.signal_lights_real_size;
        renderer::cab_screens_supersampled() = panel.screen_supersampling;
        renderer::cloud_cover() = panel.cloud_cover_weather ? -1.0f : panel.cloud_cover / 100.0f;
        // Only the experimental path reads the clouds' shadow map
        // (SceneEffects): the RTS-like one does not draw it (every fourth
        // frame, 1.4 ms of a GTX 750 Ti's time).
        renderer::cloud_shadows() = panel.cloud_shadows && renderer.shading_path() == renderer::ShadingPath::experimental;
        renderer::cloud_shadow_darkness() = panel.cloud_shadow_darkness / 100.0f;
        renderer::cloud_shadow_sharpness() = panel.cloud_shadow_sharpness;
        renderer::atmosphere() = panel.atmosphere;
        renderer::night_ambient_scale() = panel.night_ambient;
        renderer::light_range() = panel.light_range;
        renderer::headlight_reach() = panel.headlight_reach;
        renderer::night_textures() = panel.night_textures;
        renderer::night_over_day() = panel.night_over_day && renderer.shading_path() == renderer::ShadingPath::experimental;
        renderer::smooth_train_textures() = panel.smooth_train_textures;
        renderer::texture_compression() = static_cast<renderer::TextureCompression>(std::clamp(panel.compress_textures, 0, 2));
        {
            constexpr std::uint32_t sides[] = {0, 1024, 512, 256};
            renderer::texture_size_limit() = sides[std::clamp(panel.texture_size, 0, 3)];
        }
        renderer::lamp_skips_own_model() = panel.lamp_own_model;
        renderer::set_forest_clearance_distance(panel.forest_clearance ? panel.forest_clearance_distance : 0.0f);
        renderer::grass_density() = panel.grass ? panel.grass_density : 0.0f;
        renderer::grass_reach() = panel.grass_reach;
        world_draw_distance() = panel.world_draw_distance;
        platform_people_setting() = panel.platform_people;
#ifdef OPENRTS_HAS_IMGUI
        // The map editor's windows for this frame, the game's picture in its
        // panel; `follow_panel`: its target made at the panel's size (not
        // between the game's frames: the last picture is shown as it is).
        // The live world's picks read back; none drawn while the Edit tab is
        // not shown or the route still loads.
        if (editor_pick) {
            editor_pick->poll();
            if (editor_thumbnails) editor_thumbnails->poll(loading.done ? scene.shared_vfs() : nullptr);
            if (consist_pictures) consist_pictures->poll(loading.done ? scene.shared_vfs() : nullptr, user_data_directory() / "consist_pictures");
            if (editor_pick->wanted() && (!cameras_swapped || !loading.done)) editor_pick->fail_waiting();
        }
        const auto editor_windows = [&](const bool follow_panel, const bool time_of_day_applies) {
            // The picture's textures at the size its panel asked last frame:
            // drawn into below, shown by this frame's panel.
            const auto w = editor->target_width() ? editor->target_width() : 1280u;
            const auto h = editor->target_height() ? editor->target_height() : 720u;
            // Its depth read by the terrain brush's mark (BrushDecal).
            if (follow_panel)
                game_target.ensure(device, w, h, surface.format(), surface.scene_format(), renderer::render_sample_count(), renderer::scene_hdr(),
                                   true);
            editor::FrameState game{
                .game_texture = static_cast<ImTextureID>(reinterpret_cast<std::uintptr_t>(game_target.colour_view)),
                .texture_width = static_cast<float>(game_target.width),
                .texture_height = static_cast<float>(game_target.height),
                .loading = !loading.done,
                .paused = panel.paused,
                .session = session,
                .fps = static_cast<float>(panel.stats.fps()),
                .route = loading.title.empty() ? std::string(tr(scene.title().data())) : loading.title,
                .camera_place = editor_camera_place(scene, camera),
                .selection = scene.editor_selection(),
                .session_note = session_note,
                .preview_note = !tone || !panel.experimental_supported
                                    ? std::string(tr("The material views need the new renderer, and it does not run on OpenGL: choose Vulkan or DirectX 12 (Graphics API) and restart."))
                                    : std::string{},
                .rts_shading = renderer.shading_path() != renderer::ShadingPath::experimental,
                .edit_camera = edit_camera_seen,
                .route_content = loading.done ? scene.editor_route_content() : nullptr,
                .track = !loading.done || scene.editor_has_track(),
            };
            overlay.build(scene, camera, renderer, clock, time_of_day_applies, panel, editor.get(), &game);
            // The consist editor's pictures asked for by its windows: drawn
            // now, before the windows are.
            if (consist_studio) consist_studio->draw();
            if (car_studio) car_studio->draw();
            if (bones_studio) bones_studio->draw();
            // What the editor asked: play, pause, stop (docs/editor.md, 1.7).
            const auto commands = editor->take_commands();
            if (commands.quit) glfwSetWindowShouldClose(window.get(), GLFW_TRUE);
            if (commands.ui_scale > 0.0f) overlay.set_look_scale(commands.ui_scale);
            // The open project's built route: the editor closes and starts
            // again on it (main.cpp, once everything here is let go).
            if (!commands.restart_route.empty()) {
                editor_restart_wanted = EditorRestart{commands.restart_route, commands.restart_project, commands.restart_play};
                glfwSetWindowShouldClose(window.get(), GLFW_TRUE);
            }
            if (commands.play && loading.done) {
                if (!session) {
                    // The game as it is now saved: Stop puts it back.
                    const auto error = scene.save_game_file(session_file);
                    session_saved = error.empty();
                    session_note = session_saved ? std::string(tr("Playing: Stop puts the trains and the clock back as they were"))
                                                 : trf("Playing: Stop cannot put the game back (%s)", error.c_str());
                    session = true;
                    // The cars' data changed in the editor since its trains
                    // were made: made again with them, where they stand.
                    if (session_saved && scene.editor_cars_outdated())
                        if (const auto again = scene.load_game(session_file, true); !again.empty())
                            std::cout << trf("editor: the trains could not be made again with the cars' new data: %s", again.c_str()) << std::endl;
                    std::cout << tr("editor: the play session started") << std::endl;
                    // Its train where it was asked for, or where the game
                    // puts one; none: on from the Edit tab's view.
                    if (const auto why = scene.editor_play(commands.play_start); !why.empty()) {
                        session_note = trf("Playing with no train: %s", why.c_str());
                        std::cout << "editor: " << session_note << std::endl;
                        if (edit_camera_made) (cameras_swapped ? other_camera : camera) = cameras_swapped ? camera : other_camera;
                    }
                }
                panel.paused = false;
                editor->show_tab(editor::Tab::play);
            }
            if (commands.pause && session) panel.paused = !panel.paused;
            if (commands.stop && session) {
                session = false;
                panel.paused = false;
                if (session_saved) {
                    if (const auto error = scene.load_game(session_file, true); !error.empty())
                        std::cout << trf("editor: the game as it was at Play could not be put back: %s", error.c_str()) << std::endl;
                }
                session_note.clear();
                editor->show_tab(editor::Tab::edit);
                std::cout << tr("editor: the play session stopped") << std::endl;
            }
            if (commands.focus) editor_focus = true;
            if (commands.deselect) editor_deselect = true;
            if (commands.toggle_labels) editor_labels = true;
        };
        // Between the game's frames: the windows alone, over its last picture.
        if (editor_windows_only) {
            editor_windows(false, scene.environment().time_of_day_applies);
            surface.set_vsync(panel.vsync);
            int ui_width = 0, ui_height = 0;
            glfwGetFramebufferSize(window.get(), &ui_width, &ui_height);
            if (ui_width <= 0 || ui_height <= 0) {
                surface.renew(tr("the window is back"), true);
                continue;
            }
            surface.resize(static_cast<std::uint32_t>(ui_width), static_cast<std::uint32_t>(ui_height));
            const auto ui_texture = surface.acquire();
            stage_clock.mark(FrameStage::wait, stages);
            if (!ui_texture) continue;
            const auto ui_view = wgpuTextureCreateView(ui_texture, nullptr);
            const auto ui_encoder = wgpuDeviceCreateCommandEncoder(device, nullptr);
            const WGPURenderPassColorAttachment ui_colour{.view = ui_view,
                                                          .depthSlice = WGPU_DEPTH_SLICE_UNDEFINED,
                                                          .loadOp = WGPULoadOp_Clear,
                                                          .storeOp = WGPUStoreOp_Store,
                                                          .clearValue = {.r = 0.086, .g = 0.094, .b = 0.114, .a = 1.0}};
            const WGPURenderPassDescriptor ui_descriptor{.colorAttachmentCount = 1, .colorAttachments = &ui_colour};
            const auto ui_pass = wgpuCommandEncoderBeginRenderPass(ui_encoder, &ui_descriptor);
            overlay.render(ui_pass);
            wgpuRenderPassEncoderEnd(ui_pass);
            wgpuRenderPassEncoderRelease(ui_pass);
            const auto ui_commands = renderer::finish_commands(ui_encoder);
            const auto queue = wgpuDeviceGetQueue(device);
            if (ui_commands) wgpuQueueSubmit(queue, 1, &ui_commands);
            wgpuQueueRelease(queue);
            if (ui_commands) wgpuCommandBufferRelease(ui_commands);
            wgpuCommandEncoderRelease(ui_encoder);
            wgpuTextureViewRelease(ui_view);
            surface.present();
            wgpuTextureRelease(ui_texture);
            stage_clock.mark(FrameStage::submit, stages);
            OPENRTS_FRAME();
            continue;
        }
#endif
        auto frame_input = scene_input(window.get(), input);
        if (frame_input.clock) panel.show_clock = !panel.show_clock;
        clock.shown_for = (std::max)(clock.shown_for - elapsed, 0.0f);
        const auto faster_by = [&](const int steps) {
            if (scene.in_scenario()) clock.pace = std::clamp(clock.pace + steps, 1, game_pace_limit);
            else if (!scene.networked() && loading.done) clock.wind(steps);
        };
        if (const int steps = pace_steps(window.get(), pace_keys, elapsed, key_layout() == KeyLayout::rts); steps != 0 && fov_keyboard_free) faster_by(steps);
        // OPENRTS_TEST_PACE=<n>[@<s>] (automated runs): so many times as fast, from then on;
        // with a sign (+3@10) as many presses of the keys, once.
        if (static const char* test = std::getenv("OPENRTS_TEST_PACE"); test && loading.done) {
            static double since = 0.0;
            static bool pressed = false;
            int asked = 1;
            double at = 0.0;
            if (std::sscanf(test, "%d@%lf", &asked, &at) >= 1 && since >= at) {
                if (*test != '+' && *test != '-') clock.pace = std::clamp(asked, 1, game_pace_limit);
                else if (!std::exchange(pressed, true)) faster_by(asked);
            }
            since += elapsed;
        }
        // A network game's time is the server's; the editor's session goes as it is.
        if (scene.networked() || !loading.done) clock.pace = 1;
        if (!loading.done) {
            // The keys were read (their edges stay right) and are dropped;
            // the camera stays where the scene put it.
            frame_input = SceneInput{};
            camera = loading_camera;
            capture_start = glfwGetTime();
        }
        if (capture && options.capture_camera) {
            if (const auto car = scene.train_car_transform(options.capture_car)) {
                const auto c = capture_pose();
                frame_input.light_eye = glm::vec3{*car * glm::vec4{c[0], c[1], c[2], 1.0f}};
            }
        }
        if (const auto view_camera = capture_view()) frame_input.light_eye = view_camera->eye();
        std::erase_if(input.window_keys, [&](const int key) { return !key_down(window.get(), key); });
        frame_input.keyboard = glfwGetWindowAttrib(window.get(), GLFW_FOCUSED) == GLFW_TRUE && glfwGetWindowAttrib(window.get(), GLFW_ICONIFIED) == GLFW_FALSE
                               && !ImGui::GetIO().WantTextInput && input.window_keys.empty() && !panel.game_menu.open;
        if (frame_input.keyboard) frame_input.pad_keys = game_pad.virtual_keys();
        if (capture && !capture_switched && glfwGetTime() - capture_start >= options.capture_at * 0.5) {
            if (options.capture_cab) scene.enter_cab();
            if (options.capture_menu) frame_input.car_menu = true;
            capture_switched = true;
        } else if (capture && capture_switched && options.capture_menu && *options.capture_menu > 0 && !capture_menu_picked
                   && glfwGetTime() - capture_start >= options.capture_at * 0.6) {
            scene.choose_car_menu_item(*options.capture_menu);
            capture_menu_picked = true;
        } else if (capture && capture_menu_picked && capture_menu_next < options.capture_menu_more.size()) {
            // The next items: opened and picked in turn over 0.65..0.95 of capture_at.
            const double slot = 0.3 / static_cast<double>(options.capture_menu_more.size());
            const double at = 0.65 + slot * static_cast<double>(capture_menu_next);
            const double since = glfwGetTime() - capture_start;
            if (!capture_menu_open && since >= options.capture_at * at) {
                frame_input.car_menu = true;
                capture_menu_open = true;
            } else if (capture_menu_open && since >= options.capture_at * (at + slot * 0.5)) {
                scene.choose_car_menu_item(options.capture_menu_more[capture_menu_next++]);
                capture_menu_open = false;
            }
        }
        if (capture && options.capture_inspect && capture_inspect_step < 2 && glfwGetTime() - capture_start >= options.capture_at * 0.5) {
            if (capture_inspect_step == 0) {
                frame_input.inspector = true;
            } else {
                frame_input.pointer = true;
                frame_input.pointer_x = 0.0f;
                frame_input.pointer_y = 0.0f;
                frame_input.click = true;
            }
            ++capture_inspect_step;
        }
        if (capture && options.capture_uncouple && !capture_uncoupled && glfwGetTime() - capture_start >= options.capture_at * 0.6) {
            scene.uncouple_driven(*options.capture_uncouple);
            capture_uncoupled = true;
        }
        if (capture && options.capture_couple && !capture_coupled && glfwGetTime() - capture_start >= options.capture_at * 0.6) {
            scene.couple_driven(*options.capture_couple);
            capture_coupled = true;
        }
        if (capture && options.capture_passage && !capture_passed && glfwGetTime() - capture_start >= options.capture_at * 0.3) {
            scene.stand_at_passage(*options.capture_passage);
            capture_passed = true;
        }
        // Then a walk through the door into the next car (0.6 .. 0.75), and
        // back to look into the room left (the capture).
        if (capture && options.capture_passage && capture_passed) {
            const double since = glfwGetTime() - capture_start;
            if (since >= options.capture_at * 0.6 && since < options.capture_at * 0.75) frame_input.walk_forward = true;
        }
        // Tests: on foot ahead between two seconds ("20:35"), for other players' pictures of the steps.
        if (static const char* walk = std::getenv("OPENRTS_TEST_WALK"); walk && capture) {
            const double since = glfwGetTime() - capture_start;
            double from = 0.0, to = 0.0;
            if (std::sscanf(walk, "%lf:%lf", &from, &to) == 2 && since >= from && since < to) frame_input.walk_forward = true;
        }
        if (capture && !options.capture_board.empty()) {
            const double since = glfwGetTime() - capture_start;
            const auto boards = options.capture_board.size();
            const auto board = static_cast<std::size_t>(capture_board_step / 3);
            const int phase = capture_board_step % 3;
            const double slot = 0.6 / static_cast<double>(boards);
            // OPENRTS_TEST_BOARD_AT=<s>: at that second instead, 6 s for each cab (long runs of a scenario).
            static const char* board_at = std::getenv("OPENRTS_TEST_BOARD_AT");
            const double due = board_at ? std::atof(board_at) + 6.0 * (static_cast<double>(board) + phase / 3.0)
                                        : options.capture_at * (0.3 + slot * (static_cast<double>(board) + phase / 3.0));
            if (board < boards && since >= due) {
                if (phase == 0) {
                    scene.stand_at_cab_door(options.capture_board[board]);
                } else {
                    // Again before Enter: a salon's model is in by now (its
                    // place in the car with it).
                    if (phase == 1) scene.stand_at_cab_door(options.capture_board[board]);
                    // Enter (to that cab, its door opened), then Ctrl+Enter (up the steps).
                    frame_input.engineer_action = true;
                    frame_input.engineer_action_ctrl = phase == 2;
                }
                ++capture_board_step;
            }
        }
        if (capture && options.capture_hand_switch && capture_hand_step < 4) {
            const double since = glfwGetTime() - capture_start;
            static constexpr double at[] = {0.3, 0.45, 0.5, 0.7};
            if (since >= options.capture_at * at[capture_hand_step]) {
                switch (capture_hand_step++) {
                case 0: scene.stand_at_hand_switch(); break;
                case 2: frame_input.engineer_action = true; break;
                default: scene.report_hand_switch(); break;
                }
            }
        }
        if (capture && options.capture_screen_click && !capture_screen_clicked &&
            glfwGetTime() - capture_start >= (std::max)(options.capture_at - 10.0, 0.0)) {
            scene.click_screen(options.capture_screen_click->first, options.capture_screen_click->second);
            capture_screen_clicked = true;
        }
        if (options.watch_displays && !displays_watched) {
            scene.set_watch_displays(true);
            displays_watched = true;
        }
        if (capture && options.capture_display_click && !capture_display_clicked &&
            glfwGetTime() - capture_start >= (std::max)(options.capture_at - 10.0, 0.0)) {
            scene.click_display(options.capture_display_click->display, options.capture_display_click->x, options.capture_display_click->y);
            capture_display_clicked = true;
        }
        if (capture && options.capture_ok) scene.close_activity_message();
        if (capture && options.capture_report && glfwGetTime() - capture_start >= options.capture_at * 0.5
            && glfwGetTime() - capture_reported >= 2.0) {
            capture_reported = glfwGetTime();
            scene.report_activity();
        }
        if (capture && options.capture_profile && !capture_profiled && glfwGetTime() - capture_start >= options.capture_at * 0.2) {
            frame_input.profile_strip = true;
            capture_profiled = true;
        }
        if (capture && options.capture_air_inspector && !capture_air_inspected && glfwGetTime() - capture_start >= options.capture_at * 0.2) {
            scene.open_air_inspector(*options.capture_air_inspector);
            capture_air_inspected = true;
        }
        if (capture && options.capture_tape && !capture_taped && glfwGetTime() - capture_start >= options.capture_at * 0.2) {
            frame_input.tape = true;
            frame_input.tape_window = true;
            capture_taped = true;
        }
        if (capture && options.capture_minimise) {
            const double since = glfwGetTime() - capture_start;
            if (capture_minimise_step == 0 && since >= options.capture_at * 0.3) {
                glfwIconifyWindow(window.get());
                capture_minimise_step = 1;
                capture_minimise_log = glfwGetTime();
                capture_minimise_clock = clock.time_of_day;
                std::cout << "minimise: the window minimised" << std::endl;
            } else if (capture_minimise_step == 1 && since >= options.capture_at * 0.7) {
                glfwRestoreWindow(window.get());
                capture_minimise_step = 2;
                std::cout << "minimise: the window back" << std::endl;
            }
            if (capture_minimise_step == 1) {
                ++capture_minimise_frames;
                if (glfwGetTime() - capture_minimise_log >= 1.0) {
                    std::cout << "minimise: iconified " << glfwGetWindowAttrib(window.get(), GLFW_ICONIFIED) << ", "
                              << capture_minimise_frames << " frames in " << glfwGetTime() - capture_minimise_log << " s, the clock +"
                              << clock.time_of_day - capture_minimise_clock << " s, sound "
                              << (sound ? std::to_string(sound->active_voices()) + " voices, " + std::to_string(sound->audible_voices())
                                              + " heard, output at frame " + std::to_string(sound->played_frames())
                                              + (sound->paused() ? ", paused" : "")
                                        : std::string("off"))
                              << std::endl;
                    capture_minimise_log = glfwGetTime();
                    capture_minimise_clock = clock.time_of_day;
                    capture_minimise_frames = 0;
                }
            }
        }
        if (capture && options.capture_boarding && !capture_boarded && glfwGetTime() - capture_start >= options.capture_at * 0.4) {
            frame_input.board = true;
            capture_boarded = true;
        }
        if (capture && options.capture_drive && !capture_driven && glfwGetTime() - capture_start >= options.capture_at * 0.8) {
            scene.drive_unit(*options.capture_drive);
            capture_driven = true;
        }
        // The switches one after another, half a second apart, as a hand
        // would (a DLL checks the others' State, which follows SetState
        // after the animation).
        if (capture_switched && capture_switch_next < options.capture_switches.size()
            && glfwGetTime() - capture_start >= options.capture_at * 0.5 + 0.5 * static_cast<double>(capture_switch_next)) {
            const auto [id, state] = options.capture_switches[capture_switch_next++];
            scene.set_cab_switch(id, state);
        }
        if (capture) {
            const double since = glfwGetTime() - capture_start;
            while (capture_timed_next < options.capture_timed_switches.size() && since >= options.capture_timed_switches[capture_timed_next].at) {
                const auto& s = options.capture_timed_switches[capture_timed_next++];
                scene.set_cab_switch(s.id, s.state);
                std::cout << "capture: " << since << " s: cab switch " << s.id << " -> " << s.state << std::endl;
            }
            if (options.capture_air && since - capture_air_printed >= 1.0) {
                capture_air_printed = since;
                if (const auto air = scene.air_report(); !air.empty()) std::cout << "air " << since << " s: " << air << std::endl;
            }
        }
        if (capture && options.capture_switch_path && panel.experimental_supported) {
            const double since = glfwGetTime() - capture_start;
            const int wanted = since >= options.capture_at * (2.0 / 3.0) ? 2 : since >= options.capture_at / 3.0 ? 1 : 0;
            if (wanted > capture_path_switches) {
                capture_path_switches = wanted;
                renderer.set_shading_path(renderer.shading_path() == renderer::ShadingPath::rts_compatible ? renderer::ShadingPath::experimental
                                                                                                          : renderer::ShadingPath::rts_compatible);
                std::cout << "capture: the rendering path switched to "
                          << (renderer.shading_path() == renderer::ShadingPath::experimental ? "experimental" : "RTS") << std::endl;
            }
        }
#ifdef OPENRTS_HAS_IMGUI
        if (editor) {
            if (cameras_swapped) {
                // The Edit tab: none of the game's keys; a click chooses
                // (the Select tool); the trains drive the Play tab's camera.
                SceneInput edit;
                // A lamp is seen from its front: by this picture's eye, not the
                // Play tab's (in the cab, behind every headlight).
                edit.light_eye = frame_input.light_eye ? frame_input.light_eye : std::optional{camera.eye()};
                edit.pointer = frame_input.pointer;
                edit.pointer_x = frame_input.pointer_x;
                edit.pointer_y = frame_input.pointer_y;
                edit.cursor_x = frame_input.cursor_x;
                edit.cursor_y = frame_input.cursor_y;
                edit.held = frame_input.held;
                edit.release = frame_input.release;
                edit.click_shift = frame_input.click_shift;
                edit.click_ctrl = frame_input.click_ctrl;
                edit.editor_pick = editor->tool() == editor::Tool::select;
                // MCP's select: the Select tool's click at its point.
                if (const auto at = std::exchange(editor_select_at, std::nullopt)) {
                    edit.pointer = true;
                    edit.pointer_x = at->x;
                    edit.pointer_y = at->y;
                    frame_input.click = true;
                    edit.editor_pick = true;
                }
                edit.editor_lamp_gizmo = editor->tool() == editor::Tool::move ? 1 : editor->tool() == editor::Tool::rotate ? 0 : -1;
                edit.editor_world_axes = editor->snapping().space == editor::Space::world;
                // The live world: the editor's own choice, gizmo and clicks.
                if (editor->objects_active()) {
                    edit.editor_pick = false;
                    edit.editor_lamp_gizmo = -1;
                    edit.held = false;
                    edit.release = false;
                }
                if (editor->objects_have_mouse()) frame_input.click = false;
                edit.click = frame_input.click && edit.editor_pick;
                edit.keyboard = false;
                edit.editor_edit = true;
                edit.game_camera = &other_camera;
                frame_input = std::move(edit);
            } else {
                // The Play tab: the game's keys while its panel has them.
                frame_input.keyboard = frame_input.keyboard && editor->game_focused();
                if (edit_camera_made) frame_input.edit_camera = &other_camera;
            }
            frame_input.editor = true;
            frame_input.editor_focus = std::exchange(editor_focus, false);
            frame_input.editor_deselect = std::exchange(editor_deselect, false);
            if (std::exchange(editor_labels, false)) frame_input.toggle_labels = true;
            frame_input.editor_grid = editor->show().grid;
            frame_input.editor_tile_borders = editor->show().tile_borders;
            frame_input.editor_selection = editor->show().selection;
            // The live world (3.1): its changes to the streamer, its chosen
            // objects' frames, the Model window of its active one.
            if (const auto changes = editor->take_world_changes(); !changes.empty()) {
                std::vector<renderer::StreamedChange> streamed;
                streamed.reserve(changes.size());
                for (const auto& change : changes) streamed.push_back({change.tile_x, change.tile_z, change.uid, change.placement});
                scene.apply_editor_changes(streamed);
            }
            if (const auto geo = editor->route_geo()) scene.set_route_geo(*geo);
            // The ground (3.3): its tiles as the terrain tools have them,
            // given again after the route's files were read again (a build).
            for (const auto& update : editor->take_terrain_updates()) scene.apply_editor_terrain(update);
            if (scene.take_terrain_files_changed())
                for (const auto& update : editor->edited_terrain_updates()) scene.apply_editor_terrain(update);
            brush_shape.reset();
            // The map overlays' pictures (those new sent to the card), drawn
            // over the Edit camera's picture.
            overlay_origin.reset();
            if (overlay_decal) {
                std::vector<OverlayDecalPicture> pictures;
                for (const auto& picture : editor->overlay_pictures())
                    pictures.push_back({.tile_x = picture->tile_x, .tile_z = picture->tile_z, .size = picture->size, .levels = &picture->levels, .owner = picture});
                overlay_decal->set_pictures(pictures);
                if (!overlay_decal->empty() && scene.origin() && editor->tab() == editor::Tab::edit) {
                    const auto origin = *scene.origin();
                    overlay_origin = OverlayDecalOrigin{.tile_x = origin.tile_x,
                                                        .tile_z = origin.tile_z,
                                                        .x = static_cast<float>(origin.x),
                                                        .z = static_cast<float>(origin.z)};
                }
            }
            lines_origin.reset();
            if (map_lines) {
                map_lines->set(editor->map_lines());
                if (!map_lines->empty() && editor->tab() == editor::Tab::edit) lines_origin = scene.origin();
            }
            if (const auto mark = editor->brush_mark(); mark.shown && scene.origin()) {
                const auto origin = *scene.origin();
                brush_shape = BrushDecalShape{.centre = editor_scene_point(origin, mark.centre),
                                              .radius = mark.radius,
                                              .inner = mark.inner,
                                              .ramp = mark.ramp,
                                              .start = editor_scene_point(origin, mark.start),
                                              .half_width = mark.width * 0.5f,
                                              .colour = mark.colour,
                                              .active = mark.active};
            }
            frame_input.editor_objects = editor->objects_active();
            const auto claimed = editor->claim_windows();
            frame_input.editor_tree = claimed.tree;
            frame_input.editor_properties = claimed.properties;
            frame_input.editor_undo = editor->shared_undo();
            if (frame_input.editor_objects) {
                for (const auto& mark : editor->object_marks()) {
                    EditorMark m;
                    m.tile_x = mark.tile_x;
                    m.tile_z = mark.tile_z;
                    m.uid = mark.uid;
                    m.place = {mark.pose.tile_x, mark.pose.tile_z, mark.pose.position.x, mark.pose.position.y, mark.pose.position.z};
                    m.rotation = mark.pose.rotation;
                    m.scale = mark.pose.scale;
                    m.active = mark.active;
                    m.whole = mark.whole;
                    m.within = mark.within;
                    m.open = mark.open;
                    if (m.active && m.uid != 0) frame_input.editor_active_object = std::tuple{m.tile_x, m.tile_z, m.uid};
                    if (mark.framed) continue;
                    frame_input.editor_marks.push_back(m);
                }
            }
        }
#endif
        if (const auto time = scene.take_time_of_day()) clock.time_of_day = *time;
        // A network game: the server's pace and season (its time comes above).
        if (const auto server = scene.server_clock()) {
            clock.speed = server->speed;
            if (server->season) clock.season = *server->season;
        }
        if (const auto saved = scene.take_saved_clock()) {
            // A loaded game's clock, season and weather.
            clock.time_of_day = saved->time_of_day;
            clock.pace = 1;
            clock.season = std::clamp(saved->season, 0, 3);
            clock.weather = saved->storm ? 3 : std::clamp(saved->weather, 0, 2);
        }
        {
            // Saved games: the panel's requests and F2 (RTS: F2 saves the game).
            // Ctrl+F2 is the console's.
            const bool ctrl_down = key_down(window.get(), GLFW_KEY_LEFT_CONTROL) || key_down(window.get(), GLFW_KEY_RIGHT_CONTROL);
            const bool f2 = !imgui_has_keyboard() && !ctrl_down && key_down(window.get(), GLFW_KEY_F2);
            if (f2 && !panel.quick_save_key_down && (!scene.saves_folder().empty() || scene.networked())) panel.save_request = tr("quick save");
            panel.quick_save_key_down = f2;
            // --save-game-after: once, that long after the loading ended.
            if (scene.loading().done && scripted_save_loaded_at < 0.0) scripted_save_loaded_at = now;
            if (options.save_game_after && !scripted_save_done && scripted_save_loaded_at >= 0.0
                && now - scripted_save_loaded_at >= options.save_game_after->first) {
                panel.save_request = options.save_game_after->second;
                scripted_save_done = true;
            }
            if (!panel.save_request.empty()) {
                const auto name = std::exchange(panel.save_request, {});
                const auto error = scene.save_game(name);
                panel.game_status = !error.empty() ? error
                                    : scene.networked() ? std::string(tr("your train saved: on the server and here (offered back when you join again)"))
                                                        : trf("saved: %s", name.c_str());
                panel.game_status_until = ImGui::GetTime() + 8.0;
                if (error.empty()) {
                    panel.save_choice = 0;
                    panel.game_menu.last_saved = local_clock_text();
                    panel.game_menu.saves_read = false;
                }
                // "Save and exit": out once saved; a failed save keeps the
                // menu (its Exit page says why).
                if (panel.exit_request == GameMenuResult::Exit::save_and_menu) {
                    if (error.empty()) {
                        panel.exit_code = exit_code::success;
                        glfwSetWindowShouldClose(window.get(), GLFW_TRUE);
                    }
                    panel.exit_request = GameMenuResult::Exit::none;
                }
            }
            // The menu's exit without a save.
            if (panel.exit_request == GameMenuResult::Exit::to_menu || panel.exit_request == GameMenuResult::Exit::quit) {
                panel.exit_code = panel.exit_request == GameMenuResult::Exit::quit ? exit_code::quit_game : exit_code::success;
                glfwSetWindowShouldClose(window.get(), GLFW_TRUE);
                panel.exit_request = GameMenuResult::Exit::none;
            }
            // The menu's track map and brakes (the scene changed out of the panels).
            if (std::exchange(panel.track_control_request, false)) scene.open_track_control();
            if (std::exchange(panel.desks_request, false)) scene.open_desks();
            if (std::exchange(panel.tape_request, false)) scene.tape_row_chosen();
            if (panel.brake_request) scene.apply_brake_settings(*std::exchange(panel.brake_request, std::nullopt));
            if (panel.load_request) {
                const auto file = *std::exchange(panel.load_request, std::nullopt);
                const auto error = scene.load_game(file);
                const auto stem = file.stem().u8string();
                panel.game_status = error.empty() ? trf("loading: %s", std::string(stem.begin(), stem.end()).c_str()) : error;
                panel.game_status_until = ImGui::GetTime() + 8.0;
            }
        }
        bool screenshot_requested = false;
        {
            // Ctrl+S in the game's photo mode: a PNG into the content
            // root's DTRE_SCREENSHOTS, with no HUD in it.
            const bool ctrl_now = key_down(window.get(), GLFW_KEY_LEFT_CONTROL)
                                  || key_down(window.get(), GLFW_KEY_RIGHT_CONTROL);
            const bool s_now = ctrl_now && key_down(window.get(), GLFW_KEY_S) && !key_down(window.get(), GLFW_KEY_LEFT_ALT)
                               && !key_down(window.get(), GLFW_KEY_RIGHT_ALT);
            screenshot_requested = scene.photo_mode() && s_now && !input.screenshot_key_down;
            input.screenshot_key_down = s_now;
        }
#ifdef OPENRTS_HAS_IMGUI
        // The player's script mods (docs/mods-api.md): the game's, not the
        // start menu's or the map editor's; loaded once the scene is there.
        if (!game_mods.started() && loading.done && !options.menu && !editor) {
            const auto& root = options.identity.root; // UTF-8
            game_mods.start(std::filesystem::path(std::u8string(root.begin(), root.end())), scene.networked());
        }
        if (game_mods.started()) {
            // Stage 3: their documents in the trains' displays' RmlUi, their
            // sounds, the cars' centres for CarUnderCursor and the sounds on cars.
            game_mods.ui().begin_frame({.rml = scene.mod_displays(), .sound = sound.get(), .cars = [&scene] {
                                            std::vector<std::pair<std::uint64_t, mods::Point>> out;
                                            if (auto* world = scene.mod_world()) {
                                                for (const auto& train : world->trains())
                                                    for (const auto& car : train.cars)
                                                        if (car.place && car.place->position) out.emplace_back(car.id, *car.place->position);
                                            }
                                            return out;
                                        },
                                        .cab_keys = [&scene] { return scene.cab_keys(); }});
            game_mods.frame({.time_of_day = clock.time_of_day, .speed = clock.speed, .paused = panel.paused,
                             .standing = world_stands || scene.paused() || loading.hold_time,
                             .data = scene.mod_world(), .season = &clock.season, .weather = &clock.weather,
                             .from_server = scene.take_mods_messages(),
                             .to_server = [&scene](const std::uint32_t type, const std::vector<std::uint8_t>& body) { return scene.send_mods_message(type, body); }},
                            scene_elapsed);
            // Their world objects with a model (stage 4), drawn with the
            // route's; what those with bones did in the last frame.
            game_mods.animations_said(scene.take_mod_animations());
            scene.set_mod_objects(game_mods.drawn_objects());
            // Their lights (stage 6), with the scene's further lights.
            scene.set_mod_lights(game_mods.drawn_lights());
            // The cars' nodes they posed (car.Visual:Node).
            scene.set_mod_cars(game_mods.drawn_cars());
        }
#endif
        auto scene_clock = clock.advance(world_stands || scene.paused() || loading.hold_time ? 0.0f : scene_elapsed);
        scene_clock.background = background;
        camera.head_nod = camera.head_tilt = 0.0f;
        // The frame's encoding (renderer::frame_encoding()), before any pass
        // writes its uniforms: linear light on the experimental path's HDR
        // frame, gamma 2.2 on the RTS path's and without HDR.
        renderer::frame_encoding() = tone && surface.hdr_view() && renderer.shading_path() == renderer::ShadingPath::experimental
                                             && renderer::linear_hdr()
                                         ? renderer::FrameEncoding::linear
                                         : renderer::FrameEncoding::gamma;
#ifdef OPENRTS_HAS_IMGUI
        const auto origin_before = scene.origin();
#endif
        if (options.snow_eddies) renderer::snow_eddies() = true;
        if (options.snow_volume) renderer::snow_eddies() = renderer::snow_wind_volume() = true;
        if (options.wind >= 0.0f) renderer::wind_override() = options.wind;
        frame_input.lamp_strength = effects.stats().lamp_strength;
        frame_input.signal_lamps = panel.effects.signal_lamps && panel.effects.clustered_lights;
        frame_input.light_on_ground = effects.stats().light;
        frame_input.gradual_signals = panel.effects.gradual_signals;
        update_parts().clear();
        update_parts().start();
        scene.update(renderer, camera, scene_clock, frame_input);
        clock.run_ahead(scene.time_ahead(), scene_clock.elapsed);
#ifdef OPENRTS_HAS_IMGUI
        // The Play tab shown: the Edit tab's camera kept, moved with the
        // scene's origin (in Edit the scene moves the Play tab's itself).
        if (editor && !cameras_swapped) {
            if (const auto after = scene.origin(); origin_before && after) {
                constexpr double tile = formats::route_tile_size;
                const glm::vec3 shift{static_cast<float>((after->tile_x - origin_before->tile_x) * tile + after->x - origin_before->x),
                                      static_cast<float>(after->y - origin_before->y),
                                      static_cast<float>((after->tile_z - origin_before->tile_z) * tile + after->z - origin_before->z)};
                if (shift != glm::vec3{0.0f}) {
                    other_camera.position -= shift;
                    other_camera.target -= shift;
                }
            }
        }
        // The Map tab's double click: the Edit camera 30 m back and 25 m up
        // from the point along its heading, looking down at it; the Edit tab shown.
        if (editor) {
            if (const auto to = scene.take_editor_teleport()) {
                if (!edit_camera_made && !cameras_swapped) {
                    other_camera = camera;
                    edit_camera_made = true;
                }
                ViewerCamera& edit_camera = cameras_swapped ? camera : other_camera;
                const glm::vec3 ahead{-std::sin(edit_camera.yaw), 0.0f, -std::cos(edit_camera.yaw)};
                edit_camera.fly = true;
                edit_camera.position = *to - ahead * 30.0f + glm::vec3{0.0f, 25.0f, 0.0f};
                edit_camera.pitch = std::atan2(25.0f, 30.0f);
                edit_camera.target = edit_camera.position + edit_camera.forward() * edit_camera.distance;
                editor->show_tab(editor::Tab::edit);
            }
        }
#endif
#ifdef OPENRTS_HAS_XR
        // VR: the head is the player's own; the game's nods and tilts make sick.
        if (vr) camera.head_nod = camera.head_tilt = 0.0f;
#endif
        discord.update(scene);
        if (!scene.loading().done) loading_camera = camera;
        if (capture && options.capture_camera) {
            if (const auto car = scene.train_car_transform(options.capture_car)) {
                const auto c = capture_pose();
                const glm::vec3 eye{*car * glm::vec4{c[0], c[1], c[2], 1.0f}};
                const glm::vec3 target{*car * glm::vec4{c[3], c[4], c[5], 1.0f}};
                const auto direction = glm::normalize(target - eye);
                camera.fly = true;
                camera.position = eye;
                camera.pitch = std::asin(std::clamp(-direction.y, -1.0f, 1.0f));
                camera.yaw = std::atan2(-direction.x, -direction.z);
            }
        }
        if (const auto view_camera = capture_view()) camera = *view_camera;
        if (capture && options.capture_turn != 0.0f) {
            const double since = glfwGetTime() - capture_start;
            const bool away = since >= options.capture_at - 0.4 && since < options.capture_at;
            if (away != capture_turned) {
                camera.yaw += glm::radians(away ? options.capture_turn : -options.capture_turn);
                capture_turned = away;
            }
        }
        // --fly-test: the free camera flies on level at a speed and turns (a
        // moving view without a driver: the shadow cache's check, benchmarks).
        // The full benchmark's wait: the camera held at the flight's start.
        // Held while a part settles and while the measure is paused (the
        // window out of focus: the flight goes on from there).
        if (options.fly_speed > 0.0f && scene.loading().done
            && !(benchmark && (benchmark->phase() == BenchmarkRecorder::Phase::settling || benchmark->paused()))) {
            camera.fly = true;
            const auto ahead = camera.forward();
            const auto level = glm::length(glm::vec2{ahead.x, ahead.z}) > 1e-4f ? glm::normalize(glm::vec3{ahead.x, 0.0f, ahead.z})
                                                                               : glm::vec3{0.0f, 0.0f, -1.0f};
            camera.position += level * options.fly_speed * elapsed;
            camera.yaw += glm::radians(options.fly_turn) * elapsed;
        }
        if (sound) {
            sound->set_listener(camera.eye(), camera.forward(), scene.listener_velocity());
            sound->set_doppler(sound_extras().doppler);
            sound->set_echo(sound_extras().echo ? scene.echo_amount() : 0.0f);
            sound->update();
            sound_watch.look(*sound, glfwGetTime());
            // Without a device (--sound-offline) the mix is made all the
            // same, the frame's time of it: voices play on and end as heard,
            // its level measured (the САВПЭ's trace, docs/savpe.md).
            if (options.sound_offline) sound->advance(elapsed);
        }
        const auto environment = scene.environment();
        stage_clock.mark(FrameStage::update, stages);
        {
            // The update's parts (perf update:, the frame log): the grass's
            // from the renderer, the window's own as the rest of the stage.
            auto& parts = update_parts();
            auto& grass = renderer::grass_update_stats();
            parts.grass_ms = grass.ms;
            parts.grass_rebuilds = grass.rebuilds;
            grass = {};
            for (std::size_t i = 0; i < update_part_count; ++i) update_sums[i] += parts.ms[i];
            // The stages in seconds, the parts in milliseconds.
            update_sums[update_part_count] += (std::max)(stages[static_cast<std::size_t>(FrameStage::update)] * 1000.0 - parts.sum(), 0.0);
            update_sums[update_part_count + 1] += parts.grass_ms;
            update_sums[update_part_count + 2] += parts.grass_rebuilds;
            update_sums[update_part_count + 3] += parts.lamps;
            ++update_frames;
        }
#ifdef OPENRTS_HAS_IMGUI
        // Ctrl+F6 (F6 alone is RTS's stations-ahead panel).
        const bool save_keys = key_down(window.get(), GLFW_KEY_F6)
            && (key_down(window.get(), GLFW_KEY_LEFT_CONTROL) || key_down(window.get(), GLFW_KEY_RIGHT_CONTROL));
        panel.save_view = save_keys && !input.save_key_down;
        if (options.save_view_after && !scripted_view_saved && scripted_save_loaded_at >= 0.0
            && glfwGetTime() - scripted_save_loaded_at >= *options.save_view_after) {
            panel.save_view = true;
            scripted_view_saved = true;
        }
        input.save_key_down = save_keys;
        panel.present_mode = surface.present_mode_name();
        panel.sound = sound.get();
        if (editor) {
            editor_windows(true, environment.time_of_day_applies);
        } else {
            if (game_mods.started()) set_mods_camera(game_mods.ui(), scene, camera, window.get(), panel.fov);
            overlay.build(scene, camera, renderer, clock, environment.time_of_day_applies, panel);
        }
        if (panel.save_view) {
            panel.save_status = save_view(options.identity, scene, scene.origin(), camera, clock, renderer.shading_path());
        }
        surface.set_vsync(panel.vsync);
#endif
        stage_clock.mark(FrameStage::panel, stages);

        int width = 0;
        int height = 0;
        glfwGetFramebufferSize(window.get(), &width, &height);
        if (width <= 0 || height <= 0) {
            surface.renew(tr("the window is back"), true);
            continue;
        }
        if (surface.settling()) continue;
        surface.resize(static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height));

        const bool capture_now = capture && glfwGetTime() - capture_start >= options.capture_at;
        // The series' last frame (or the only one): the reports and the end.
        const bool capture_last = capture_now && capture_series_taken + 1 >= (std::max)(options.capture_series, 1u);
        // Not on OpenGL: no copy there, and a kept, sampled multisampled
        // depth makes wgpu's GL frame several times slower.
        const bool reshade_depth = panel.reshade_depth && panel.experimental_supported && !options.editor;
        surface.set_depth_export(reshade_depth);
        hang_watch.frame_step("the frame: waiting for the window's image");
        const auto frame_texture = surface.acquire();
        stage_clock.mark(FrameStage::wait, stages);
        if (!frame_texture) continue;
        pass_timer.begin_frame();
        const auto window_view = wgpuTextureCreateView(frame_texture, nullptr);
        const int window_width = width, window_height = height;
        // What the frame is drawn with, for the wheel on a cab's screen: the
        // eye fits the screen into the frame with it (cab_screen_focus).
        const auto aspect = static_cast<float>(window_width) / static_cast<float>(window_height);
        camera.aspect = aspect;
        camera.frame_fov = camera.vertical_fov(glm::radians(panel.fov));
        seated_cab_near = panel.cab_near_plane > 0.0f && scene.seated_in_cab() ? panel.cab_near_plane : 0.0f;
        // VR (docs/vr.md): the frame once per eye into the headset, the
        // window then shows the left eye and the panels.
#ifdef OPENRTS_HAS_XR
        if (vr) {
            // Insert or the keypad's point (the controller's button: VrSession).
            const bool keys = key_down(window.get(), GLFW_KEY_INSERT) || key_down(window.get(), GLFW_KEY_KP_DECIMAL);
            if (keys && !vr_recenter_down) vr->recenter();
            vr_recenter_down = keys;
        }
        // A capture draws the window alone, but with openRTS's fake headset
        // (the VR path's check): the window then shows the mirror.
        const bool vr_frame = vr && (!capture || vr->fake()) && vr->begin_frame();
        const std::size_t view_count = vr_frame ? vr->eye_count() : 1;
#else
        constexpr bool vr_frame = false;
        constexpr std::size_t view_count = 1;
#endif
        WGPURenderPassEncoder pass = nullptr;
        WGPUCommandEncoder encoder = nullptr;
        WGPUCommandBuffer commands = nullptr;
        bool parallel = false;
        bool depth_copy = false;
        bool hdr = false;
        // FSR 3's frame generation for this frame (see below): its motion and
        // whether the present is the pair of pictures.
        bool fg_active = false;
        WGPUTextureView fg_motion = nullptr;
        FrameCapture shot, depth_shot, hdr_shot, shafts_shot;
        FrameCapture editor_shot; // MCP's snapshot (the map editor)
        FrameCapture window_shot; // its snapshot of the whole window
        bool hdr_linear = false;
        // The map editor: the picture's textures stand for the window's; a
        // preview mode (a part of the materials, the light alone) bypasses
        // the temporal AA and DLSS and the tone curve, its values exact.
        [[maybe_unused]] bool editor_frame = false;
        WGPUTexture capture_texture = frame_texture;
        WGPUTexture capture_hdr_texture = surface.hdr_texture();
        int editor_view = 0;
#ifdef OPENRTS_HAS_IMGUI
        if (editor && game_target.colour_view) {
            editor_frame = true;
            capture_texture = game_target.colour;
            capture_hdr_texture = game_target.hdr;
            editor_view = editor->material_view();
            // A material view is the new renderer's: chosen in the old one,
            // it turns the new one on (said in the log; F10 turns it back).
            if (editor_view != 0 && tone && panel.experimental_supported && renderer.shading_path() != renderer::ShadingPath::experimental) {
                renderer.set_shading_path(renderer::ShadingPath::experimental);
                std::cout << tr("editor: a material view turned the new renderer on (F10 turns it back)") << std::endl;
            }
        }
#endif
        for (std::size_t view_index = 0; view_index < view_count; ++view_index) {
        if (encoder) {
            // The eye before: its own submit (the frame's uniforms are one set).
            wgpuRenderPassEncoderRelease(pass);
            wgpuCommandEncoderRelease(encoder);
        }
        encoder = wgpuDeviceCreateCommandEncoder(device, nullptr);
        WGPUTextureView frame_view = window_view;
        WGPUTextureView hdr_view = surface.hdr_view();
        WGPUTextureView depth_view = surface.depth_view();
        WGPUTextureView msaa_view = surface.msaa_view();
        glm::mat4 view_matrix = camera.view();
        glm::vec3 view_eye = camera.eye();
        float vertical_fov = camera.vertical_fov(glm::radians(panel.fov));
        float aspect = static_cast<float>(window_width) / static_cast<float>(window_height);
        glm::mat4 projection_matrix = projection(camera, aspect, vertical_fov);
        width = window_width;
        height = window_height;
#ifdef OPENRTS_HAS_IMGUI
        if (editor_frame) {
            frame_view = game_target.colour_view;
            hdr_view = game_target.hdr_view;
            depth_view = game_target.depth_view;
            msaa_view = game_target.msaa_view;
            width = static_cast<int>(game_target.width);
            height = static_cast<int>(game_target.height);
            aspect = static_cast<float>(width) / static_cast<float>(height);
            projection_matrix = projection(camera, aspect, vertical_fov);
        }
#endif
#ifdef OPENRTS_HAS_XR
        if (vr_frame) {
            const auto& e = vr->eye(view_index);
            frame_view = e.colour;
            hdr_view = e.hdr;
            depth_view = e.depth;
            msaa_view = e.msaa;
            width = static_cast<int>(e.width);
            height = static_cast<int>(e.height);
            // The head's pose in the seat's view space, after MSTS's mirrored
            // X (camera.view() is mirror * look-at): the head turns and the
            // eyes sit as the player's, on the screen's side of the mirror.
            view_matrix = glm::inverse(e.pose) * camera.view();
            view_eye = glm::vec3(glm::inverse(view_matrix)[3]);
            projection_matrix = eye_projection(e.left, e.right, e.up, e.down, near_plane_of(camera), camera.far_plane());
            // A symmetric field round it for the shadows' fit and the occlusion.
            const float half_up = (std::max)(e.up, -e.down), half_side = (std::max)(e.right, -e.left);
            vertical_fov = 2.0f * std::atan(half_up);
            aspect = half_side / half_up;
        }
#endif
        hdr = tone && hdr_view;
        // The temporal AA (the experimental path's HDR frame, not in VR):
        // the frame drawn a sub-pixel apart each time.
        const glm::mat4 steady_projection = projection_matrix;
        const bool experimental_frame = hdr && !vr_frame && renderer.shading_path() == renderer::ShadingPath::experimental && editor_view == 0;
        // NVIDIA DLSS (DLAA, or upscaling from a smaller internal size) in
        // place of the temporal AA when it works: the scene drawn at its
        // size straight into the textures DLSS shares (the frame, the
        // motion), its output at the window's.
        if (experimental_frame && panel.dlss_mode != 0 && !dlss) {
            dlss = std::make_unique<DlssUpscaler>(device, context.context.adapter());
            panel.dlss_error = dlss->available() ? std::string() : dlss->error();
            if (dlss->available())
                std::cout << tr("DLSS: available") << std::endl;
            else
                std::cout << "DLSS: " << dlss->error() << std::endl;
        }
        const int output_width = width, output_height = height;
        // DLSS failing frame after frame: the frame drawn at its smaller
        // size stayed in the window's corner, the rest black (testers
        // 2026-12-17). After dlss_give_up such frames in a row it is off
        // until the mode is chosen again; the TAA or MSAA in its place.
        static constexpr int dlss_give_up = 30;
        bool dlss_frame = experimental_frame && panel.dlss_mode != 0 && dlss && dlss->available() && panel.dlss_failures < dlss_give_up
                          && dlss->prepare(static_cast<DlssMode>(panel.dlss_mode), static_cast<std::uint32_t>(width),
                                           static_cast<std::uint32_t>(height));
        if (dlss_frame) {
            const auto w = dlss->render_width(), h = dlss->render_height();
            if (dlss_targets.ensure(device, w, h, renderer::render_sample_count())) {
                width = static_cast<int>(w);
                height = static_cast<int>(h);
                hdr_view = dlss->colour_view();
                depth_view = dlss_targets.depth_view;
                msaa_view = dlss_targets.msaa_view;
            } else {
                dlss_frame = false;
            }
        }
        // AMD FSR 1: the scene at a part of the window's size, a spatial
        // upscale after the tone curve. It works on every wgpu backend; the
        // experimental path is needed because that is where the HDR frame
        // the tone curve reads exists.
        // FSR 1: spatial. FSR 2 and 3: the temporal path (jitter, motion
        // vectors and a history at the window's size), as FSR's temporal
        // upscalers are; FSR 3's frame generation is a separate present
        // layer and is not enabled here.
        const bool fsr_temporal_frame = experimental_frame && panel.fsr_mode >= 5 && !dlss_frame;
        bool fsr_frame = experimental_frame && panel.fsr_mode >= 1 && panel.fsr_mode <= 4 && !dlss_frame;
        if (fsr_frame) {
            static constexpr float fsr_scales[] = {1.0f, 0.67f, 0.58f, 0.50f, 0.33f};
            const float scale = fsr_scales[std::clamp(panel.fsr_mode, 1, 4)];
            const auto w = static_cast<std::uint32_t>((std::max)(1.0f, std::round(static_cast<float>(width) * scale)));
            const auto h = static_cast<std::uint32_t>((std::max)(1.0f, std::round(static_cast<float>(height) * scale)));
            fsr_frame = taau_targets.ensure(device, w, h, renderer::render_sample_count(), true);
            if (fsr_frame) {
                width = static_cast<int>(w);
                height = static_cast<int>(h);
                hdr_view = taau_targets.colour_view;
                depth_view = taau_targets.depth_view;
                msaa_view = taau_targets.msaa_view;
            }
        }
        const bool taa_frame = experimental_frame && (panel.effects.temporal_aa || fsr_temporal_frame) && !dlss_frame &&
                               !fsr_frame;
        if (benchmark) {
            static constexpr const char* dlss_keys[] = {"msaa", "dlaa", "dlss-quality", "dlss-balanced", "dlss-performance", "dlss-ultra-performance"};
            static constexpr const char* taa_keys[] = {"taa", "taau-77", "taau-67", "taau-58", "taau-50"};
            if (dlss_frame) {
                benchmark_aa = dlss_keys[std::clamp(panel.dlss_mode, 0, 5)];
            } else if (taa_frame) {
                benchmark_aa = taa_keys[std::clamp(panel.taa_scale, 0, 4)];
            } else if (!benchmark_aa.starts_with("msaa-")) {
                benchmark_aa = "msaa-" + std::to_string(renderer::render_sample_count());
            }
        }
        // TAAU: the scene at a part of the window's size in a frame of its
        // own, the TAA upscaling it into its history at the window's. FSR 2
        // and 3 choose the part from their own modes.
        if (taa_frame) {
            float scale = 0.0f;
            if (fsr_temporal_frame) {
                static constexpr float fsr_scales[] = {0.67f, 0.58f, 0.50f, 0.33f};
                scale = fsr_scales[(panel.fsr_mode - 5) % 4];
            } else if (panel.taa_scale > 0) {
                static constexpr float taau_scales[] = {1.0f, 0.77f, 0.67f, 0.58f, 0.5f};
                scale = taau_scales[std::clamp(panel.taa_scale, 0, 4)];
            }
            if (scale > 0.0f) {
                const auto w = static_cast<std::uint32_t>((std::max)(1.0f, std::round(static_cast<float>(width) * scale)));
                const auto h = static_cast<std::uint32_t>((std::max)(1.0f, std::round(static_cast<float>(height) * scale)));
                if (taau_targets.ensure(device, w, h, renderer::render_sample_count(), true)) {
                    width = static_cast<int>(w);
                    height = static_cast<int>(h);
                    hdr_view = taau_targets.colour_view;
                    depth_view = taau_targets.depth_view;
                    msaa_view = taau_targets.msaa_view;
                }
            }
        }
        // The benchmark's A/B parts at a fixed render size (720p, 1080p,
        // 1440p: that many lines, the window's shape): the scene drawn at it
        // whatever the window's, the tone pass stretching it to the window
        // (each pixel the nearest one's), the same numbers on any monitor.
        bool fixed_frame = false;
        if (benchmark_render_height > 0 && hdr && !dlss_frame && !taa_frame && !vr_frame && height > 0) {
            const auto h = static_cast<std::uint32_t>(benchmark_render_height);
            const auto w = static_cast<std::uint32_t>((std::max)(1.0, std::round(static_cast<double>(width) * h / static_cast<double>(height))));
            if (fixed_targets.ensure(device, w, h, renderer::render_sample_count(), true)) {
                width = static_cast<int>(w);
                height = static_cast<int>(h);
                hdr_view = fixed_targets.colour_view;
                depth_view = fixed_targets.depth_view;
                msaa_view = fixed_targets.msaa_view;
                fixed_frame = true;
            }
        }
        const glm::vec2 frame_jitter = motion_vectors ? motion_vectors->jitter() : glm::vec2{0.0f};
        if (taa_frame || dlss_frame) {
            if (!temporal_aa) temporal_aa = std::make_unique<renderer::TemporalAA>(device);
            if (!motion_vectors) motion_vectors = std::make_unique<renderer::MotionVectors>(device);
            // The jitter's phases: 8, times the upscaling ratio squared (DLSS's guide).
            const float ratio = static_cast<float>(output_width) / static_cast<float>((std::max)(width, 1));
            motion_vectors->set_jitter_phases(static_cast<std::uint32_t>(std::ceil(8.0f * ratio * ratio)));
            if (temporal_aa->ready() && motion_vectors->ready())
                projection_matrix =
                    motion_vectors->jittered(projection_matrix, static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height));
        } else {
            if (temporal_aa) temporal_aa->reset();
            if (motion_vectors) motion_vectors->reset();
        }
        // The trains' side mirrors, before anything of the frame is written.
        stage_clock.mark(FrameStage::begin, stages);
        {
            const bool experimental = renderer.shading_path() == renderer::ShadingPath::experimental;
            const bool wires = panel.effects.thin_wires && !vr_frame;
            const bool turned_off = mirror_turns > 0.0 && std::fmod(now, 2.0 * mirror_turns) >= mirror_turns;
            side_mirrors.draw({.scene = scene,
                               .renderer = renderer,
                               .effects = effects,
                               .environment = environment,
                               .quality = editor_view != 0 || turned_off
                                              ? renderer::SideMirrorQuality::off
                                              : static_cast<renderer::SideMirrorQuality>(side_mirrors_shown(panel.side_mirrors, experimental)),
                               .view = view_matrix,
                               .projection = steady_projection,
                               .eye = view_eye,
                               .far_plane = camera.far_plane(),
                               .height = static_cast<float>(height),
                               .cull_ranges = !experimental_supported,
                               .thin_wires = wires,
                               .both_eyes = view_count > 1,
                               .pool = &recording_pool});
        }
        stage_clock.mark(FrameStage::mirrors, stages);
        // Without MSAA the alpha test's edge by noise, which the temporal AA
        // blends into a soft edge (alpha to coverage under MSAA). DLSS: not
        // the trains', whose depth for the motion vectors keeps the test at
        // its cut: through a lit cab glass (its dirt around the cut) the
        // noise's pixels had the cab's motion over the ground's or the other
        // way round, and DLSS trailed them (testers 2026-11-30); the TAA's
        // clamp hides it.
        {
            static std::uint32_t stochastic_frame = 0;
            renderer.set_stochastic_alpha((taa_frame || dlss_frame) && renderer::render_sample_count() <= 1, ++stochastic_frame, dlss_frame);
            // Upscaling: the textures' detail as at the window's size.
            // Not at the benchmark's fixed render size: its textures as at it.
            renderer.set_texture_lod_bias(width < output_width && !fixed_frame
                                              ? std::log2(static_cast<float>(width) / static_cast<float>(output_width))
                                              : 0.0f);
            // Thin wires no thinner than a pixel of the frame drawn
            // (renderer/thin_wires.hpp; testers 2026-12-20: wires rippled
            // under the TAA and DLAA), blended by their share of it; in the
            // RTS path openRTS's own contact line's alone; not in VR (an
            // eye's own projection).
            // OPENRTS_THIN_WIRE_PIXELS: another least width (checks).
            static const float wire_pixels = [] {
                const char* value = std::getenv("OPENRTS_THIN_WIRE_PIXELS");
                const float pixels = value ? std::strtof(value, nullptr) : 1.0f;
                return pixels > 0.0f ? (std::min)(pixels, 4.0f) : 1.0f;
            }();
            const bool wires = panel.effects.thin_wires && !vr_frame;
            renderer.set_thin_wires(wires ? renderer::thin_wire_half_width(projection_matrix[1][1], static_cast<float>(height), wire_pixels) : 0.0f);
        }
        FrameView frame{
            .eye = view_eye,
            .view = view_matrix,
            .projection = projection_matrix,
            .steady_projection = steady_projection,
            .vertical_fov = vertical_fov,
            .view_zoom = camera.view_zoom,
            .aspect = aspect,
            .viewport_height = static_cast<float>(height),
            .viewport_width = static_cast<float>(width),
        };
        // The experimental path's effects: shadow cascades, the depth
        // pre-pass with its occlusion and the lamp clusters, before the
        // main pass (renderer::SceneEffects).
        const bool experimental = renderer.shading_path() == renderer::ShadingPath::experimental;
        // The lamps' beams in snow or rain go through the light shafts'
        // pass (its depth pre-pass wanted too), the sun's shafts or not.
        // All the lamps' and the signals' light in the air instead, when the
        // player has it on.
        const float lamp_air = experimental && panel.effects.lamp_air && panel.effects.lamp_air_strength > 0.0f ? scene.lamp_air(panel.effects.mist) : 0.0f;
        const auto beams = lamp_air > 0.0f ? renderer::LightShaftBeams{} : scene.light_shaft_beams();
        const bool low_mist_on = experimental_frame && hdr && renderer::frame_linear() && panel.effects.aerial_perspective && panel.effects.ground_mist
                                 && panel.effects.mist > 0.0f && (scene.mist().mist.patches > 0.0f || scene.mist().mist.dew > 0.0f);
        {
            auto settings = panel.effects;
            if (wet_turns > 0.0 && std::fmod(now, 2.0 * wet_turns) >= wet_turns) settings.wet_surfaces = false;
            if (beams.any() || lamp_air > 0.0f || low_mist_on) settings.light_shafts = true; // the camera's depth
            if (editor_view != 0) settings.material_view = editor_view;
            // DLAA reads the camera's depth and the trains' as the TAA does.
            if (dlss_frame) settings.temporal_aa = true;
            effects.set_settings(settings);
        }
        effects.begin_frame({.view = frame.view,
                             .projection = frame.projection,
                             .eye = frame.eye,
                             .vertical_fov = frame.vertical_fov,
                             .aspect = aspect,
                             .near_plane = near_plane_of(camera),
                             .far_plane = camera.far_plane(),
                             .width = static_cast<std::uint32_t>(width),
                             .height = static_cast<std::uint32_t>(height),
                             .riding = scene.riding_body(),
                             .origin = [&] {
                                 // The space's origin in the route's metres (the
                                 // light kept in the world's cells by them).
                                 const auto origin = scene.origin();
                                 if (!origin) return glm::dvec3{0.0};
                                 constexpr double tile = formats::route_tile_size;
                                 return glm::dvec3{origin->tile_x * tile + origin->x, origin->y, origin->tile_z * tile + origin->z};
                             }()},
                            environment.lighting, experimental, environment.cloud_shadow, [&] {
                                 // The sky's light, made last frame (PBR only).
                                 renderer::SkyLightView sky{};
                                 if (renderer::frame_sky_light()) {
                                     sky = sky_light.view();
                                     sky.openness = environment.sky_openness;
                                 }
                                 return sky;
                             }());
        frame.effects = effects.bind_group();
        frame.shadow_range = effects.shadow_range();
        frame.cover_range = effects.cover_range();
        frame.pool = &recording_pool;
        renderer.set_effects(frame.effects, effects.ordinary());
        renderer.set_depth_passes(effects.wants_depth());
#ifdef OPENRTS_HAS_IMGUI
        renderer.set_pick(editor_pick && editor_pick->wanted() && cameras_swapped);
#endif
        renderer.begin_frame({
            .view_projection = frame.projection * frame.view,
            .camera_position = frame.eye,
            .lighting = environment.lighting,
            .cull_ranges = !experimental_supported,
        });
        scene.submit(renderer, frame);
        // The cab or salon as this frame drew it (the environment's room was
        // the last frame's, behind the moving cab).
        if (const auto room = scene.light_shaft_room()) {
            renderer.set_room(renderer::ModelRoom{room->to_room, room->lower, room->upper});
            effects.set_room(renderer::ModelRoom{room->to_room, room->lower, room->upper});
        } else {
            renderer.set_room(std::nullopt);
            effects.set_room(std::nullopt);
        }
        effects.set_focus(scene.shadow_focus(), scene.lamp_shadow_focus(camera));
        stage_clock.mark(FrameStage::cull, stages);
        renderer.prepare();
        stage_clock.mark(FrameStage::prepare, stages);
        const renderer::SceneEffects::DepthDraw depth_draw = [&](const WGPURenderPassEncoder depth_pass, const std::uint32_t slot,
                                                                  const glm::mat4& view_projection, const renderer::DepthPassKind kind,
                                                                  const renderer::DepthCasters casters) {
            // The terrain stays where it is.
            if (casters == renderer::DepthCasters::all || casters == renderer::DepthCasters::still)
                scene.draw_depth(depth_pass, slot, view_projection, kind);
            renderer.render_depth(depth_pass, slot, view_projection, kind,
                                  renderer::lamp_skips_own_model() ? effects.depth_slot_owner(slot) : 0u, casters);
        };
        scene.prepare_depth();
        // The snow's shelters from above when due (renderer::snow_wind_volume):
        // the still world's depth, once a frame.
        if (view_index == 0) {
            scene.draw_cover(encoder, [&](const WGPURenderPassEncoder cover_pass, const glm::mat4& view_projection) {
                depth_draw(cover_pass, renderer::ModelRenderer::cover_slot, view_projection, renderer::DepthPassKind::shadow,
                           renderer::DepthCasters::still);
            });
        }
#ifdef OPENRTS_HAS_IMGUI
        // The map editor's pick (3.1): what a rectangle of the Edit picture
        // shows, by the instances' ids; the Edit camera as drawn.
        if (editor && cameras_swapped && view_index == 0) {
            const glm::mat4 steady = frame.steady_projection.value_or(frame.projection);
            edit_camera_seen = {.valid = true,
                                .view = frame.view,
                                .fov = 2.0f * std::atan(1.0f / steady[1][1]),
                                .aspect = steady[1][1] / steady[0][0],
                                .eye = frame.eye,
                                .origin = scene.origin().value_or(formats::RoutePosition{})};
            if (editor_pick && editor_pick->wanted())
                editor_pick->draw(encoder, renderer, scene, steady * frame.view, static_cast<std::uint32_t>(output_width),
                                  static_cast<std::uint32_t>(output_height));
        }
#endif
        // Nothing moving moved: the shadow maps may stay as they are.
        effects.set_moving_signature(renderer.moving_signature(), renderer.moving_signature(false));
        // The trains' cars as drawn: their moves since the last frame (once
        // a frame: the second eye's would see the first's as the last).
        if (view_index == 0) moving_cars.update(scene.moving_cars(), frame.eye);
        effects.set_moving_cars(moving_cars.boxes());
        // In parallel the workers record and finish a command buffer each
        // (the cascades, the pre-pass) while this thread records the main pass.
        renderer.set_multi_draw(panel.multi_draw);
        parallel = panel.parallel_recording && experimental;
        if (parallel) {
            effects.record_parallel(device, recording_pool, depth_draw);
        } else {
            effects.record(encoder, depth_draw);
        }
        effects.record_check(encoder);
        // DLSS: the rain and snow over its output, after it, at the window's
        // size (draw_precipitation_late): DLAA against the camera's
        // pre-pass, the upscaling against the pre-pass taken to the
        // window's size (SceneEffects::camera_depth_at; testers 2026-12-05:
        // with the upscaling the flakes were smeared and fewer).
        const bool dlaa_size = dlss_frame && dlss->render_width() == static_cast<std::uint32_t>(output_width)
                               && dlss->render_height() == static_cast<std::uint32_t>(output_height);
        const bool precipitation_late = dlss_frame && effects.camera_depth();
        scene.set_precipitation_late(precipitation_late);
        // The cab screens likewise over DLAA's output, or over the temporal
        // AA's at the window's size (not TAAU's: the depth is smaller): their
        // text sharp, without the jitter and the history (testers
        // 2026-12-02: "the text is smeared").
        const bool taa_resolves = taa_frame && temporal_aa && temporal_aa->ready() && motion_vectors && motion_vectors->ready();
        // FSR 3's frame generation needs the motion of a temporal frame and
        // reads the finished picture: it is composed into a texture of ours,
        // then a picture half way to the last one is presented before it.
        // A capture or a screenshot reads the swapchain's texture, so it must
        // see the drawn frame alone.
        const bool fg_wanted = experimental_frame && panel.fsr_mode >= 9 && panel.fsr_frame_generation && !dlss_frame
                               && !capture_now && !screenshot_requested && !vr_frame && !editor_frame;
        fg_active = fg_wanted && taa_resolves;
        if (fg_active) {
            if (!frame_generator) frame_generator = std::make_unique<renderer::FrameGenerator>(device, surface.format());
            fg_active = frame_generator->ensure(static_cast<std::uint32_t>(output_width), static_cast<std::uint32_t>(output_height));
        }
        if (fg_active) frame_view = frame_generator->display_view();
        const bool screens_late = effects.camera_depth()
                                  && ((precipitation_late && dlaa_size)
                                      || (taa_resolves && width == output_width && height == output_height));
        scene.set_screens_late(screens_late);
        scene.before_main_pass(encoder, frame);
        stage_clock.mark(FrameStage::effects, stages);
        bool brush_wants_depth = false;
#ifdef OPENRTS_HAS_IMGUI
        brush_wants_depth = editor_frame && (brush_shape.has_value() || overlay_origin.has_value() || lines_origin.has_value());
#endif
        pass =
            begin_main_pass(encoder,
                            {.color = hdr ? hdr_view : frame_view,
                             .depth = depth_view,
                             .msaa = msaa_view,
                             .keep_depth = (reshade_depth || brush_wants_depth) && !vr_frame},
                            renderer::frame_linear()
                                ? glm::vec4{glm::pow((glm::max)(glm::vec3{environment.clear_colour}, glm::vec3{0.0f}), glm::vec3{2.2f}),
                                            environment.clear_colour.a}
                                : environment.clear_colour,
                            renderer::render_pass_timestamps(renderer::GpuPass::main), scene.occlusion_query_set());
        // Its groups timed (the benchmark's split of the main pass).
        if (auto* timer = renderer::gpu_pass_timer()) timer->begin_groups(pass);
        stage_clock.mark(FrameStage::begin, stages);
        // The cab's depth before anything else (the new renderer's; the
        // world behind the cab then not shaded, ModelRenderer::render_cab_depth).
        renderer.render_cab_depth(pass);
        scene.draw_background(pass, frame);
        stage_clock.mark(FrameStage::background, stages);
        // RTS's own order (its path draws the ground first) is left as it is.
        std::function<void()> after_solids;
        if (renderer.shading_path() == renderer::ShadingPath::experimental) after_solids = [&] { scene.draw_after_solids(pass, frame); };
        renderer.render(pass,
                        [&] {
                            scene.draw_before_translucent(pass, frame);
                            side_mirrors.lay_on(pass, frame.projection * frame.view, frame.eye);
                        },
                        [&] { scene.draw_after_translucent(pass, frame); }, after_solids);
        stage_clock.mark(FrameStage::models, stages);
        scene.draw_foreground(pass, frame);
#ifdef OPENRTS_HAS_IMGUI
        if (!hdr && !vr_frame && !overlay_own_pass && (!capture || options.capture_ui)) {
            renderer::gpu_group_mark(pass, renderer::GpuGroup::rest);
            overlay.render(pass);
        }
#endif
        stage_clock.mark(FrameStage::foreground, stages);
        if (auto* timer = renderer::gpu_pass_timer()) timer->end_groups(pass);
        wgpuRenderPassEncoderEnd(pass);
        stage_clock.mark(FrameStage::end, stages);
#ifdef OPENRTS_HAS_IMGUI
        // The terrain brush's mark reads this depth after the tone curve.
        brush_depth = editor_frame && (brush_shape || overlay_origin || lines_origin) && !vr_frame ? depth_view : nullptr;
        brush_depth_multisampled = renderer::render_sample_count() > 1;
        brush_depth_width = static_cast<std::uint32_t>(width);
        brush_depth_height = static_cast<std::uint32_t>(height);
        brush_view_projection = frame.steady_projection.value_or(frame.projection) * frame.view;
#endif
        // The depth for ReShade: a single-sample copy of a multisampled one
        // (a single-sample depth is kept as it is, keep_depth above).
        depth_copy = reshade_depth && !vr_frame && renderer::render_sample_count() > 1;
        if (depth_copy) {
            // Made on first use: its pipeline does not exist on OpenGL.
            if (!depth_export) depth_export = std::make_unique<renderer::DepthExport>(device);
            depth_export->record(encoder, depth_view, static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height));
        }
        if (hdr) {
            // The tone curve to the screen, then the panels over it.
            // The RTS path stays as RTS drew it; the curve is the experimental path's.
            // Night from the sun's direct light (display-encoded RTS colour):
            // full day from 0.55, full night at 0.15 and below.
            const auto direct = glm::vec3(environment.lighting.sun_diffuse);
            const auto luma = glm::dot(direct, glm::vec3(0.2126f, 0.7152f, 0.0722f));
            const auto day = std::clamp((luma - 0.15f) / 0.4f, 0.0f, 1.0f);
            panel.night = 1.0f - day * day * (3.0f - 2.0f * day);
            // Material views 11-13 (the surfaces the rays meet): their values
            // as they are, without the curve, the bloom or the shafts (worked
            // out from the frame under them).
            const int shown_view = editor_view != 0 ? editor_view : panel.effects.material_view;
            const bool hits_view = shown_view >= 11 && shown_view <= 13;
            renderer::ToneSettings settings{
                .curve = renderer.shading_path() == renderer::ShadingPath::experimental && editor_view == 0 && !hits_view
                             ? static_cast<renderer::ToneCurve>(panel.tone_curve)
                             : renderer::ToneCurve::none,
                .exposure = panel.exposure,
                .night = panel.night,
                .night_exposure = panel.night_exposure * panel.exposure,
                .saturation = panel.saturation,
                .linear_scene = renderer::frame_linear(),
                .paper_white = renderer::hdr_output() ? renderer::hdr_paper_white() : 0.0f,
                .peak = renderer::hdr_peak(),
            };
            // The benchmark's fixed render size: the scene stretched to the window.
            if (fixed_frame) {
                settings.scene_scale[0] = static_cast<float>(width) / static_cast<float>((std::max)(output_width, 1));
                settings.scene_scale[1] = static_cast<float>(height) / static_cast<float>((std::max)(output_height, 1));
            }
            // The script mods' post effects (render.PostEffect), not over a material view.
            if (editor_view == 0 && !hits_view) {
                const auto post = game_mods.drawn_post();
                settings.saturation *= post.saturation;
                settings.exposure *= post.brightness;
                settings.night_exposure *= post.brightness;
                settings.contrast = post.contrast;
                settings.vignette = post.vignette;
                settings.vignette_radius = post.vignette_radius;
                for (int k = 0; k < 3; ++k) {
                    settings.tint[k] = post.tint[static_cast<std::size_t>(k)];
                    settings.vignette_colour[k] = post.vignette_colour[static_cast<std::size_t>(k)];
                }
            }
            // The rain's and snow's mask for the temporal AA: they have no
            // motion of their own, and the history smoothed them away
            // (testers 2026-11-30); there this frame is taken over it. DLSS
            // has such a mask (its bias-current-colour hint), but its
            // current models do not take it (its guide, 3.15): there the
            // rain is drawn after it (precipitation_late).
            bool reactive = false;
            if (taa_frame && temporal_aa && effects.camera_depth()) {
                const auto target = temporal_aa->reactive_target(static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height));
                if (target) {
                    const WGPURenderPassColorAttachment mask_colour{.view = target,
                                                                    .depthSlice = WGPU_DEPTH_SLICE_UNDEFINED,
                                                                    .loadOp = WGPULoadOp_Clear,
                                                                    .storeOp = WGPUStoreOp_Store,
                                                                    .clearValue = {0.0, 0.0, 0.0, 0.0}};
                    const WGPURenderPassDepthStencilAttachment mask_depth{.view = effects.camera_depth(),
                                                                          .depthLoadOp = WGPULoadOp_Undefined,
                                                                          .depthStoreOp = WGPUStoreOp_Undefined,
                                                                          .depthReadOnly = true,
                                                                          .stencilLoadOp = WGPULoadOp_Undefined,
                                                                          .stencilStoreOp = WGPUStoreOp_Undefined,
                                                                          .stencilReadOnly = true};
                    const WGPURenderPassDescriptor mask_descriptor{.colorAttachmentCount = 1,
                                                                   .colorAttachments = &mask_colour,
                                                                   .depthStencilAttachment = &mask_depth};
                    const auto mask_pass = wgpuCommandEncoderBeginRenderPass(encoder, &mask_descriptor);
                    reactive = scene.draw_reactive_mask(mask_pass);
                    if (side_mirrors.mask(mask_pass)) reactive = true;
                    wgpuRenderPassEncoderEnd(mask_pass);
                    wgpuRenderPassEncoderRelease(mask_pass);
                }
            }
            // Drawn over an output (DLAA's, the temporal AA's): one sample,
            // the camera's pre-pass for what stands in front, without the
            // jitter (the encoder as it is then: DLSS begins a new one).
            // Over `target` of the window's size (an AA's output) or the
            // frame's: the camera's pre-pass at that size.
            const auto draw_late = [&](const WGPUTextureView target, const auto& draw, const bool output_size = false) {
                const auto depth = output_size ? effects.camera_depth_at(encoder, static_cast<std::uint32_t>(output_width),
                                                                         static_cast<std::uint32_t>(output_height))
                                               : effects.camera_depth();
                if (!depth) return;
                const WGPURenderPassColorAttachment late_colour{.view = target,
                                                                .depthSlice = WGPU_DEPTH_SLICE_UNDEFINED,
                                                                .loadOp = WGPULoadOp_Load,
                                                                .storeOp = WGPUStoreOp_Store};
                const WGPURenderPassDepthStencilAttachment late_depth{.view = depth,
                                                                      .depthLoadOp = WGPULoadOp_Undefined,
                                                                      .depthStoreOp = WGPUStoreOp_Undefined,
                                                                      .depthReadOnly = true,
                                                                      .stencilLoadOp = WGPULoadOp_Undefined,
                                                                      .stencilStoreOp = WGPUStoreOp_Undefined,
                                                                      .stencilReadOnly = true};
                const WGPURenderPassDescriptor late_descriptor{.colorAttachmentCount = 1,
                                                               .colorAttachments = &late_colour,
                                                               .depthStencilAttachment = &late_depth};
                const auto late_pass = wgpuCommandEncoderBeginRenderPass(encoder, &late_descriptor);
                FrameView steady = frame;
                steady.projection = steady_projection;
                if (output_size) {
                    steady.viewport_width = static_cast<float>(output_width);
                    steady.viewport_height = static_cast<float>(output_height);
                }
                draw(late_pass, steady);
                wgpuRenderPassEncoderEnd(late_pass);
                wgpuRenderPassEncoderRelease(late_pass);
            };
            // The morning's mist on the ground over the frame, before the AA;
            // before it the frame without any mist, for the auto exposure.
            const bool bare_wanted = experimental_frame && hdr && renderer::frame_linear() && panel.effects.aerial_perspective && panel.effects.mist > 0.0f
                                     && scene.mist().mist.any() && panel.auto_exposure.on && effects.camera_depth() != nullptr;
            bare_frame = {};
            if (low_mist_on || bare_wanted) {
                if (!low_mist) low_mist = std::make_unique<renderer::GroundMistRenderer>(device);
                const auto strengthened = renderer::scaled_mist(scene.mist(), panel.effects.mist).mist;
                renderer::GroundMistFrame ground{.view = frame.view,
                                                 .projection = frame.projection,
                                                 .eye = frame.eye,
                                                 .width = static_cast<std::uint32_t>(width),
                                                 .height = static_cast<std::uint32_t>(height),
                                                 .thickness = strengthened.patches,
                                                 .glow = strengthened.glow,
                                                 .dew = strengthened.dew,
                                                 .room = scene.light_shaft_room()};
                scene.fill_ground_mist(ground);
                if (bare_wanted) bare_frame = low_mist->bare(encoder, hdr_view, effects.bind_group(), effects.camera_depth(), ground);
                if (low_mist_on) (void)low_mist->render(encoder, hdr_view, effects.bind_group(), effects.camera_depth(), ground);
            }
            // The temporal AA over the resolved frame, before the tone curve.
            WGPUTextureView toned = hdr_view;
            // The frame's motion when an AA drew it (the light shafts' history).
            WGPUTextureView frame_motion = nullptr;
            // What moves of itself in it: figures held by bones.
            std::function<void(WGPURenderPassEncoder, const glm::mat4&, const glm::mat4&, const glm::mat4&)> posed_motion;
            if (renderer.has_posed())
                posed_motion = [&](const WGPURenderPassEncoder pass, const glm::mat4& now, const glm::mat4& steady, const glm::mat4& last) {
                    renderer.render_motion(pass, now, steady, last);
                };
            if (taa_resolves) {
                // The screen's motion since the last frame, then the blend.
                const auto motion = motion_vectors->compute(encoder, effects.camera_depth(), effects.moving_depth(),
                                                            {.view_projection = frame.projection * frame.view,
                                                             .steady_view_projection = steady_projection * frame.view,
                                                             .eye = frame.eye,
                                                             .train = scene.player_train_place(),
                                                             .riding = scene.riding_body(),
                                                             .cars = moving_cars.boxes(),
                                                             .over = posed_motion,
                                                             .width = static_cast<std::uint32_t>(width),
                                                             .height = static_cast<std::uint32_t>(height)});
                fg_motion = motion;
                frame_motion = motion;
                toned = temporal_aa->resolve(encoder, hdr_view, effects.camera_depth(), motion,
                                             {.width = static_cast<std::uint32_t>(output_width),
                                              .height = static_cast<std::uint32_t>(output_height),
                                              .input_width = static_cast<std::uint32_t>(width),
                                              .input_height = static_cast<std::uint32_t>(height),
                                              .jitter = frame_jitter,
                                              .view = panel.taa_view,
                                              .reactive = reactive,
                                              // The tone curve's exposure (last frame's auto
                                              // exposure: measured after this): blended as shown.
                                              .exposure = settings.curve != renderer::ToneCurve::none && settings.linear_scene ? panel.exposure : 1.0f,
                                              .exposure_state = settings.curve != renderer::ToneCurve::none && settings.linear_scene &&
                                                                        panel.auto_exposure.on && auto_exposure_was_on && auto_exposure &&
                                                                        auto_exposure->ready()
                                                                    ? auto_exposure->state()
                                                                    : nullptr});
                if (screens_late && toned != hdr_view) draw_late(toned, [&](const WGPURenderPassEncoder late, const FrameView& steady) {
                    (void)scene.draw_screens_late(late, steady, false);
                });
            }
            // DLSS: the motion into its shared texture and the depth into
            // its own (the frame is drawn there already), the submission,
            // DLSS on its D3D11 device in step with it, then the tone curve
            // from its output (the window's size) in a new encoder.
            if (dlss_frame && motion_vectors && motion_vectors->ready()) {
                const bool reset = !motion_vectors->has_last();
                const auto last = motion_vectors->last_view_projection();
                const auto motion = motion_vectors->compute(encoder, effects.camera_depth(), effects.moving_depth(),
                                                            {.view_projection = frame.projection * frame.view,
                                                             .steady_view_projection = steady_projection * frame.view,
                                                             .eye = frame.eye,
                                                             .train = scene.player_train_place(),
                                                             .riding = scene.riding_body(),
                                                             .cars = moving_cars.boxes(),
                                                             .over = posed_motion,
                                                             .width = static_cast<std::uint32_t>(width),
                                                             .height = static_cast<std::uint32_t>(height)},
                                                            dlss->motion_view());
                frame_motion = motion;
                if (motion && dlss->record_inputs(encoder, effects.camera_depth())) {
                    const auto inputs = renderer::finish_commands(encoder);
                    auto early = parallel ? effects.finish_parallel(recording_pool) : std::vector<WGPUCommandBuffer>{};
                    if (inputs) early.push_back(inputs);
                    const auto queue = wgpuDeviceGetQueue(device);
                    const WGPUSubmissionIndex index = wgpuQueueSubmitForIndex(queue, early.size(), early.data());
                    for (const auto buffer : early) wgpuCommandBufferRelease(buffer);
                    parallel = false;
                    wgpuCommandEncoderRelease(encoder);
                    encoder = wgpuDeviceCreateCommandEncoder(device, nullptr);
                    // DLSS in step with this submission (on the GPU on D3D12).
                    const auto output = dlss->evaluate({.projection = steady_projection,
                                                            .view = frame.view,
                                                            .previous_view_projection = last,
                                                            .jitter = frame_jitter,
                                                            .eye = frame.eye,
                                                            .near_plane = near_plane_of(camera),
                                                            .far_plane = camera.far_plane(),
                                                            .vertical_fov = frame.vertical_fov,
                                                            .aspect = frame.aspect,
                                                            .reset = reset,
                                                            // The tone curve's exposure (0: DLSS's own guess).
                                                            .exposure = settings.curve != renderer::ToneCurve::none && settings.linear_scene
                                                                            ? panel.exposure * (panel.auto_exposure.on && auto_exposure_was_on && auto_exposure &&
                                                                                                        auto_exposure->latest().valid
                                                                                                    ? auto_exposure->latest().factor
                                                                                                    : 1.0f)
                                                                            : 0.0f},
                                                       queue, index);
                    wgpuQueueRelease(queue);
                    if (output) {
                        toned = output;
                        panel.dlss_failures = 0;
                        panel.dlss_error.clear(); // it works (again)
                    } else if (++panel.dlss_failures == dlss_give_up) {
                        panel.dlss_error = tr("it failed frame after frame; off until the mode is chosen again");
                        std::cout << trf("DLSS: %d frames in a row failed; off until the mode is chosen again", dlss_give_up) << std::endl;
                    }
                    // The rain and snow over DLAA's output (one sample, the
                    // camera's pre-pass for what stands in front), without
                    // the jitter: its models smoothed them away.
                    // The cab screens over it too.
                    if (output && (precipitation_late || screens_late)) {
                        draw_late(
                            output,
                            [&](const WGPURenderPassEncoder late, const FrameView& steady) {
                                (void)scene.draw_precipitation_late(late, steady);
                                (void)scene.draw_screens_late(late, steady, false);
                            },
                            true);
                    }
                }
            }
            // The cab screens drawn over the AA's output (screens_late) go
            // into the frame too, once the AA has read it: the bloom below,
            // the auto exposure and the light kept for the rays see their
            // glow (testers 2026-12-02: with DLAA or the TAA the screens lost
            // their bloom, and the light thrown back by rays their light).
            // Where the AA did not run this frame, they are seen from here.
            // So the bloom, the light shafts, the exposure and the kept light
            // come after the AA (DLSS: in the encoder after it, the queue
            // waiting for it on the GPU before writing its input).
            if (screens_late) draw_late(hdr_view, [&](const WGPURenderPassEncoder late, const FrameView& steady) {
                (void)scene.draw_screens_late(late, steady, true);
            });
            // The bloom (the experimental path): the scene's lights drawn once
            // more into its source against the camera's depth pre-pass, then
            // taken down and up; the tone curve adds it. From the AA's output
            // (`toned`, any size: the bloom samples it by uv), not the frame
            // before it: that one is drawn a sub-pixel apart each time, and a
            // wire or a railing against the sun made the bloom ripple with
            // the TAA and DLAA (the developer, 2026-12-20). The late cab
            // screens are in it too.
            WGPUTextureView bloom_view = nullptr;
            if (experimental && settings.curve != renderer::ToneCurve::none && panel.effects.bloom && panel.effects.bloom_strength > 0.0f) {
                if (!bloom) bloom = std::make_unique<renderer::BloomRenderer>(device);
                if (bloom->ready()) {
                    const auto w = static_cast<std::uint32_t>(width), h = static_cast<std::uint32_t>(height);
                    if (const auto depth = effects.camera_depth()) {
                        if (const auto source = bloom->begin_sources(encoder, w, h, depth)) {
                            scene.draw_bloom_sources(source, frame);
                            wgpuRenderPassEncoderEnd(source);
                            wgpuRenderPassEncoderRelease(source);
                        }
                    }
                    bloom_view = bloom->build(encoder, toned, w, h,
                                              {.textures = panel.effects.bloom_textures, .night = panel.night, .linear = renderer::frame_linear()});
                    settings.bloom = 0.15f * panel.effects.bloom_strength;
                }
            }
            // The light shafts (the experimental path): the sun's beams
            // marched through the effects' shadows to the camera's depth.
            WGPUTextureView shafts_view = nullptr;
            const bool sun_shafts = panel.effects.light_shafts && panel.effects.light_shafts_strength > 0.0f;
            if (experimental && settings.curve != renderer::ToneCurve::none && (sun_shafts || beams.any() || lamp_air > 0.0f)) {
                if (!shafts) shafts = std::make_unique<renderer::LightShaftRenderer>(device);
                if (const auto depth = effects.camera_depth(); depth && shafts->ready()) {
                    shafts_view = shafts->render(encoder, effects.bind_group(), depth,
                                                 {.view = frame.view,
                                                  .projection = frame.projection,
                                                  .eye = frame.eye,
                                                  .width = static_cast<std::uint32_t>(width),
                                                  .height = static_cast<std::uint32_t>(height),
                                                  .strength = sun_shafts ? panel.effects.light_shafts_strength : 0.0f,
                                                  .shadow_distance = panel.effects.shadow_distance,
                                                  .fog_end = environment.lighting.fog_end,
                                                  .room = scene.light_shaft_room(),
                                                  .beams = beams,
                                                  .lamps = lamp_air > 0.0f ? std::span<const renderer::SceneLight>(environment.lighting.light_rings.all)
                                                                           : std::span<const renderer::SceneLight>{},
                                                  .air = lamp_air,
                                                  .mist = renderer::scaled_mist(scene.mist(), panel.effects.aerial_perspective ? panel.effects.mist : 0.0f),
                                                  .air_strength = std::clamp(panel.effects.lamp_air_strength, 0.0f, 4.0f),
                                                  .lamp_strength = effects.stats().lamp_strength,
                                                  .daylight = effects.stats().daylight,
                                                  .motion = frame_motion});
                    settings.shafts = shafts_view != nullptr;
                }
            }
            // The auto exposure (PBR stage 3): the frame's light measured on
            // the GPU, the tone curve reads its factor from there.
            WGPUBuffer exposure_state = nullptr;
            if (experimental && settings.curve != renderer::ToneCurve::none && panel.auto_exposure.on) {
                if (!auto_exposure) auto_exposure = std::make_unique<renderer::AutoExposure>(device);
                if (auto_exposure->ready()) {
                    // From the frame's light at once: turned on, or still loading
                    // (no adapting from the loading screen's dark).
                    if (!auto_exposure_was_on || !loading.done) auto_exposure->reset();
                    auto_exposure->measure(encoder, bare_frame.view ? bare_frame.view : hdr_view,
                                           bare_frame.view ? bare_frame.width : static_cast<std::uint32_t>(width),
                                           bare_frame.view ? bare_frame.height : static_cast<std::uint32_t>(height),
                                           renderer::frame_linear(), elapsed, panel.auto_exposure);
                    exposure_state = auto_exposure->state();
                    settings.auto_exposure = true;
                    auto_exposure->copy_for_panel(encoder);
                    panel.auto_exposure_factor = auto_exposure->latest().valid ? auto_exposure->latest().factor : 1.0f;
                }
            }
            auto_exposure_was_on = exposure_state != nullptr;
            // The frame's light kept for the next one's light thrown back by
            // rays (the frame the AA read, before the tone curve; not in VR).
            if (experimental_frame) effects.keep_frame(encoder, hdr_view);
            // Material views 11-13: the surfaces the rays meet, over the frame
            // (after it was kept: never taken as the scene's light).
            // In the map editor's preview too (its frame not the experimental
            // one's: no kept light, no AA).
            if (hits_view && !vr_frame) effects.show_hits(encoder, hdr_view);
            // The mods' shader passes (docs/mods-api.md §1.17): the tone
            // curve into their picture, each pass into the next, the last
            // into the frame; before the panels. Not in VR, not with HDR
            // output, not in a material view.
            bool mod_shading = false;
            if (!vr_frame && editor_view == 0 && !renderer::hdr_output()) {
                auto wanted = game_mods.shader_passes();
                if (!wanted.empty() && !mod_shaders && game_mods.shader_guard())
                    mod_shaders = std::make_unique<ModShaderPasses>(device, wgpuDeviceGetQueue(device), surface.format(), *game_mods.shader_guard());
                if (mod_shaders) {
                    std::vector<ModShaderPasses::Pass> passes;
                    passes.reserve(wanted.size());
                    for (auto& w : wanted) passes.push_back({std::move(w.shader), w.servers});
                    mod_shaders->set(std::move(passes), [&game_mods](const ModShaderPasses::Pass& p, const std::string& why) {
                        game_mods.shader_failed(p.shader.id, p.servers, why);
                    });
                    mod_shading = mod_shaders->active();
                }
            }
            WGPUTextureView toned_target = frame_view;
            bool fsr_ready_frame = false;
            if (fsr_frame && fsr_target.ensure(device, static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height),
                                               surface.format())) {
                toned_target = fsr_target.view;
                fsr_ready_frame = true;
            }
            const std::uint32_t tone_width =
                fsr_ready_frame ? static_cast<std::uint32_t>(width) : static_cast<std::uint32_t>(output_width);
            const std::uint32_t tone_height =
                fsr_ready_frame ? static_cast<std::uint32_t>(height) : static_cast<std::uint32_t>(output_height);
            if (mod_shading) toned_target = mod_shaders->input(tone_width, tone_height);
            tone->render(encoder, toned, toned_target, settings, bloom_view, shafts_view, exposure_state);
            if (mod_shading) {
                if (fsr_ready_frame)
                    mod_shaders->apply(encoder, fsr_target.view, tone_width, tone_height, glfwGetTime());
                else
                    mod_shaders->apply(encoder, frame_view, tone_width, tone_height, glfwGetTime());
            }
            if (fsr_ready_frame) {
                if (!fsr) fsr = std::make_unique<renderer::FsrUpscaler>(device, surface.format());
                if (fsr->ready())
                    fsr->upscale(encoder, fsr_target.view, static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height),
                                 frame_view, static_cast<std::uint32_t>(output_width),
                                 static_cast<std::uint32_t>(output_height));
            }
            if (hdr_calibration && panel.hdr_calibration > 0)
                hdr_calibration->draw(encoder, frame_view, panel.hdr_calibration, renderer::hdr_peak(), renderer::hdr_paper_white(),
                                      static_cast<std::uint32_t>(output_width), static_cast<std::uint32_t>(output_height));
            // The window's size again for the panels and the captures.
            width = output_width;
            height = output_height;
#ifdef OPENRTS_HAS_IMGUI
            if (editor_frame && overlay_decal && overlay_origin && brush_depth)
                overlay_decal->draw(encoder, game_target.colour_view, surface.format(), game_target.width, game_target.height, brush_depth,
                                    brush_depth_multisampled, brush_depth_width, brush_depth_height, brush_view_projection, *overlay_origin);
            if (editor_frame && map_lines && lines_origin && brush_depth)
                map_lines->draw(encoder, game_target.colour_view, surface.format(), game_target.width, game_target.height, brush_depth,
                                brush_depth_multisampled, brush_depth_width, brush_depth_height, brush_view_projection, *lines_origin, editor->ui_scale());
            if (editor_frame && brush_decal && brush_shape && brush_depth)
                brush_decal->draw(encoder, game_target.colour_view, surface.format(), game_target.width, game_target.height, brush_depth,
                                  brush_depth_multisampled, brush_depth_width, brush_depth_height, brush_view_projection, *brush_shape);
            if (editor_frame) opaque_picture.draw(device, encoder, game_target.colour_view, surface.format());
            if (!vr_frame) {
            // HDR output: the panels into their own target (cleared), laid over below.
            // The map editor: its interface over the whole window, cleared (the
            // game's picture is an image in it).
            const WGPURenderPassColorAttachment ui_colour{
                .view = ui_compositor ? ui_compositor->target(static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height))
                        : editor_frame ? window_view
                                       : frame_view,
                .depthSlice = WGPU_DEPTH_SLICE_UNDEFINED,
                .loadOp = ui_compositor || editor_frame ? WGPULoadOp_Clear : WGPULoadOp_Load,
                .storeOp = WGPUStoreOp_Store,
                .clearValue = editor_frame ? WGPUColor{.r = 0.086, .g = 0.094, .b = 0.114, .a = 1.0} : WGPUColor{.r = 0.0, .g = 0.0, .b = 0.0, .a = 0.0},
            };
            const auto ui_timestamps = renderer::render_pass_timestamps(renderer::GpuPass::overlay);
            const WGPURenderPassDescriptor ui_descriptor{
                .colorAttachmentCount = 1, .colorAttachments = &ui_colour, .timestampWrites = ui_timestamps ? &*ui_timestamps : nullptr};
            const auto ui = wgpuCommandEncoderBeginRenderPass(encoder, &ui_descriptor);
            if (!capture || options.capture_ui || editor_frame) overlay.render(ui);
            wgpuRenderPassEncoderEnd(ui);
            wgpuRenderPassEncoderRelease(ui);
            if (ui_compositor) ui_compositor->compose(encoder, frame_view, renderer::hdr_paper_white());
            }
#endif
        }
#ifdef OPENRTS_HAS_IMGUI
        // VR without the HDR frame, the headset not drawn this frame: the
        // panels over the window in their own pass, as the pipeline is made.
        if (!hdr && !vr_frame && overlay_own_pass && (!capture || options.capture_ui || editor_frame)) {
            if (editor_frame && overlay_decal && overlay_origin && brush_depth)
                overlay_decal->draw(encoder, game_target.colour_view, surface.format(), game_target.width, game_target.height, brush_depth,
                                    brush_depth_multisampled, brush_depth_width, brush_depth_height, brush_view_projection, *overlay_origin);
            if (editor_frame && map_lines && lines_origin && brush_depth)
                map_lines->draw(encoder, game_target.colour_view, surface.format(), game_target.width, game_target.height, brush_depth,
                                brush_depth_multisampled, brush_depth_width, brush_depth_height, brush_view_projection, *lines_origin, editor->ui_scale());
            if (editor_frame && brush_decal && brush_shape && brush_depth)
                brush_decal->draw(encoder, game_target.colour_view, surface.format(), game_target.width, game_target.height, brush_depth,
                                  brush_depth_multisampled, brush_depth_width, brush_depth_height, brush_view_projection, *brush_shape);
            if (editor_frame) opaque_picture.draw(device, encoder, game_target.colour_view, surface.format());
            // The map editor: over the whole window, cleared (as above).
            const WGPURenderPassColorAttachment ui_colour{.view = editor_frame ? window_view : frame_view,
                                                          .depthSlice = WGPU_DEPTH_SLICE_UNDEFINED,
                                                          .loadOp = editor_frame ? WGPULoadOp_Clear : WGPULoadOp_Load,
                                                          .storeOp = WGPUStoreOp_Store,
                                                          .clearValue = {.r = 0.086, .g = 0.094, .b = 0.114, .a = 1.0}};
            const WGPURenderPassDescriptor ui_descriptor{.colorAttachmentCount = 1, .colorAttachments = &ui_colour};
            const auto ui = wgpuCommandEncoderBeginRenderPass(encoder, &ui_descriptor);
            overlay.render(ui);
            wgpuRenderPassEncoderEnd(ui);
            wgpuRenderPassEncoderRelease(ui);
        }
#endif
        scene.after_main_pass(encoder);
        // The sky's light from the probe the scene has just drawn (PBR stage
        // 2), for the next frame: the sun (linear) and the ground's
        // reflectance light the ground under the horizon.
        if (renderer::frame_sky_light() && environment.sky_probe) {
            const glm::vec3 sun = glm::pow((glm::max)(glm::vec3{environment.lighting.sun_diffuse}, glm::vec3{0.0f}), glm::vec3{2.2f});
            sky_light.update(encoder, environment.sky_probe,
                             {.to_sun = -glm::normalize(environment.lighting.sun_direction),
                              .sun = sun,
                              .ground_albedo = std::clamp(panel.effects.ground_bounce, 0.0f, 0.5f),
                              // A lightning's flash: the clouds lit for a few frames.
                              .flashing = environment.lighting.flash.x + environment.lighting.flash.y + environment.lighting.flash.z > 0.0f});
        }

        shot = {};
        depth_shot = {};
        // A VR frame: the window's shot after the mirror (below), none of an eye.
        if ((capture_now || screenshot_requested) && !vr_frame)
            shot = begin_capture(device, encoder, capture_texture, static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height));
#ifdef OPENRTS_HAS_IMGUI
        // MCP's snapshot once the picture is the tab's as it is now: its
        // camera swapped in, its target at the panel's size (a tab or a
        // size changed takes a frame or two).
        if (editor_frame && !snapshots_waiting.empty()
            && (!loading.done
                || ((editor->tab() == editor::Tab::edit) == cameras_swapped && game_target.width == editor->target_width()
                    && game_target.height == editor->target_height())))
            editor_shot = begin_capture(device, encoder, game_target.colour, game_target.width, game_target.height);
        // The whole window as drawn, the editor's windows in it (their pass
        // above, into the window's texture).
        if (editor_frame && !window_snapshots_waiting.empty())
            window_shot = begin_capture(device, encoder, frame_texture, wgpuTextureGetWidth(frame_texture), wgpuTextureGetHeight(frame_texture));
#endif
        if (capture_last && !vr_frame && depth_copy && depth_export->texture())
            depth_shot = begin_capture(device, encoder, depth_export->texture(), static_cast<std::uint32_t>(width),
                                       static_cast<std::uint32_t>(height));
        hdr_shot = {};
        hdr_linear = renderer::frame_linear();
        if (capture_last && !vr_frame && hdr && capture_hdr_texture)
            hdr_shot = begin_capture(device, encoder, capture_hdr_texture, static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height), 8);
        shafts_shot = {};
        if (capture_last && !vr_frame && shafts && shafts->texture() && panel.effects.light_shafts)
            shafts_shot = begin_capture(device, encoder, shafts->texture(), static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height), 8);
        stage_clock.mark(FrameStage::post, stages);
#ifdef OPENRTS_HAS_XR
        if (vr_frame) {
            const auto eye_commands = renderer::finish_commands(encoder);
            auto eye_submitted = parallel ? effects.finish_parallel(recording_pool) : std::vector<WGPUCommandBuffer>{};
            if (eye_commands) eye_submitted.push_back(eye_commands);
            const auto queue = wgpuDeviceGetQueue(device);
            const auto index = wgpuQueueSubmitForIndex(queue, eye_submitted.size(), eye_submitted.data());
            for (const auto buffer : eye_submitted) wgpuCommandBufferRelease(buffer);
            scene.frame_submitted();
            renderer.frame_submitted(queue);
            wgpuQueueRelease(queue);
            vr->eye_done(view_index, index);
            parallel = false;
            if (view_index + 1 < view_count) continue;
            vr->end_frame();
            // The window: the left eye and the panels over it.
            wgpuRenderPassEncoderRelease(pass);
            wgpuCommandEncoderRelease(encoder);
            encoder = wgpuDeviceCreateCommandEncoder(device, nullptr);
            vr->mirror(encoder, window_view);
#ifdef OPENRTS_HAS_IMGUI
            const WGPURenderPassColorAttachment ui_colour{
                .view = window_view, .depthSlice = WGPU_DEPTH_SLICE_UNDEFINED, .loadOp = WGPULoadOp_Load, .storeOp = WGPUStoreOp_Store};
            const WGPURenderPassDescriptor ui_descriptor{.colorAttachmentCount = 1, .colorAttachments = &ui_colour};
            pass = wgpuCommandEncoderBeginRenderPass(encoder, &ui_descriptor);
            overlay.render(pass);
            wgpuRenderPassEncoderEnd(pass);
#else
            pass = nullptr;
#endif
            frame_view = window_view;
            width = window_width;
            height = window_height;
            hdr = false;
            if (capture_now) shot = begin_capture(device, encoder, frame_texture, static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height));
        }
#endif
        }
        const auto frame_view = window_view;
        // Null when invalid (a resource in them not made: the video memory
        // short): not submitted, the frame left out (wgpu-native aborts on it).
        commands = renderer::finish_commands(encoder);
        if (!commands) {
            static int told = 0;
            if (told++ < 5) std::cout << tr("the frame's commands are invalid (see the WebGPU error above): the frame is left out") << std::endl;
        }
        stage_clock.mark(FrameStage::encode, stages);
        // The workers' command buffers first: the shadows and the occlusion
        // the main pass reads.
        auto submitted = parallel ? effects.finish_parallel(recording_pool) : std::vector<WGPUCommandBuffer>{};
        stage_clock.mark(FrameStage::join, stages);
        if (commands) submitted.push_back(commands);
        // The passes' timestamps resolved last, the workers' passes with them.
        if (const auto timing = pass_timer.finish()) submitted.push_back(timing);
        const auto queue = wgpuDeviceGetQueue(device);
        hang_watch.frame_step("the frame: handing the commands to the video card");
        wgpuQueueSubmit(queue, submitted.size(), submitted.data());
#ifdef OPENRTS_HAS_IMGUI
        if (editor_pick) editor_pick->submitted();
#endif
        if (const auto report = effects.shadow_cache_check_report(context.context.instance()); !report.empty()) std::cout << report << std::flush;
        for (const auto buffer : submitted)
            if (buffer != commands) wgpuCommandBufferRelease(buffer);
        pass_timer.submitted();
        if (auto_exposure) auto_exposure->submitted();
        scene.frame_submitted();
        renderer.frame_submitted(queue);
        wgpuQueueRelease(queue);
        if (commands) wgpuCommandBufferRelease(commands);
        if (pass) wgpuRenderPassEncoderRelease(pass);
        wgpuCommandEncoderRelease(encoder);
        wgpuTextureViewRelease(frame_view);
#ifdef OPENRTS_HAS_IMGUI
        if (editor_shot.buffer) {
            // MCP's snapshot: the picture as a PNG.
            const auto png = ppm_to_png(capture_ppm(context.context, editor_shot, surface.format()));
            for (auto& reply : std::exchange(snapshots_waiting, {})) {
                if (png.empty()) {
                    reply(mcp::text_result("the picture could not be read", true));
                } else {
                    reply(mcp::ToolResult{.content = {mcp::image_item(mcp::base64(png), "image/png")}});
                }
            }
        }
        if (window_shot.buffer) {
            const auto png = ppm_to_png(capture_ppm(context.context, window_shot, surface.format()));
            for (auto& reply : std::exchange(window_snapshots_waiting, {})) {
                if (png.empty()) {
                    reply(mcp::text_result("the picture could not be read", true));
                } else {
                    reply(mcp::ToolResult{.content = {mcp::image_item(mcp::base64(png), "image/png")}});
                }
            }
        }
#endif
        if (screenshot_requested && shot.buffer) {
            auto folder = scene.screenshot_folder();
            if (folder.empty()) folder = std::filesystem::current_path() / "DTRE_SCREENSHOTS";
            std::time_t now = std::time(nullptr);
            std::tm local{};
#ifdef _WIN32
            localtime_s(&local, &now);
#else
            localtime_r(&now, &local);
#endif
            char name[64]{};
            std::strftime(name, sizeof name, "DTRE-%Y%m%d-%H%M%S.png", &local);
            const auto path = folder / name;
            const auto png = ppm_to_png(capture_ppm(context.context, shot, surface.format()));
            std::cout << (write_png_file(png, path) ? "screenshot: " : "screenshot failed: ") << path.string() << std::endl;
            shot = {};
        }
        if (shot.buffer && !capture_last) {
            // A series' frame: kept in memory (no file written between frames).
            const double at = glfwGetTime();
            std::cout << "series frame " << capture_series_taken << ": "
                      << (capture_series_taken == 0 ? 0.0 : (at - capture_series_last) * 1000.0) << " ms after the last" << std::endl;
            capture_series_last = at;
            capture_series_frames.push_back(capture_ppm(context.context, shot, surface.format()));
            ++capture_series_taken;
            shot = {};
        }
        if (shot.buffer) {
            bool written = true;
            if (options.capture_series > 1) {
                capture_series_frames.push_back(capture_ppm(context.context, shot, surface.format()));
                for (std::uint32_t i = 0; i < capture_series_frames.size(); ++i)
                    written = write_ppm(capture_series_frames[i], series_path(options.capture_path, i)) && written;
                std::cout << (written ? "captured: " : "capture failed: ") << capture_series_frames.size() << " frames, "
                          << series_path(options.capture_path, 0) << " on" << std::endl;
            } else {
                written = finish_capture(context.context, shot, surface.format(), options.capture_path);
                std::cout << (written ? "captured: " : "capture failed: ") << options.capture_path << std::endl;
            }
            // The frame times before it, for comparing settings (--no-vsync).
            std::cout << "frame times: " << panel.stats.average_ms() << " ms avg, " << panel.stats.worst_ms() << " ms worst" << std::endl;
            std::cout << renderer.draw_report(25) << std::flush;
            for (const auto& [id, asked] : options.capture_switches) {
                if (const auto where = scene.cab_switch_state(id)) {
                    std::cout << "cab switch " << id << ": asked " << asked << ", State " << where->first << ", SetState " << where->second << std::endl;
                }
            }
            if (sound) std::cout << "sound: " << sound->active_voices() << " voices, " << sound->audible_voices() << " heard" << std::endl;
            const auto model_stats = renderer.stats();
            std::cout << "models: " << model_stats.instances << " instances, " << model_stats.draw_calls << " draw calls, " << model_stats.primitives
                      << " primitives (" << model_stats.plain_primitives << " plain)" << std::endl;
            if (const auto world = scene.world_report(); !world.empty()) std::cout << "world: " << world << std::endl;
            if (options.capture_menu) std::cout << "car menu: " << scene.car_menu_report() << std::endl;
            // OPENRTS_TEST_SAVE=<file>: the game saved there with the picture.
            if (const char* save = std::getenv("OPENRTS_TEST_SAVE")) std::cout << "test save: " << scene.save_game_file(core::utf8_path(save)) << std::endl;
            if (options.capture_inspect) std::cout << "inspector: " << scene.inspector_report() << std::endl;
            if (options.capture_tape) std::cout << "tape window: " << scene.tape_report() << std::endl;
            if (options.capture_air_inspector) std::cout << "air inspector: " << scene.air_inspector_report() << std::endl;
            if (options.capture_boarding) std::cout << "timetable: " << scene.timetable_report() << std::endl;
            const auto effect_stats = effects.stats();
            std::cout << "effects: " << effect_stats.cascades << " cascades (" << effect_stats.cascades_drawn << " drawn, nearest texel "
                      << effect_stats.near_texel * 1000.0f << " mm), cab map " << (effect_stats.focus ? "on" : "off");
            if (effect_stats.focus) std::cout << " (texel " << effect_stats.focus_texel * 1000.0f << " mm)";
            std::cout << ", daylight " << effect_stats.daylight << " (light " << effect_stats.light << "), lamps x" << effect_stats.lamp_strength << ", " << effect_stats.lamp_shadows
                      << " lamp shadows (of " << effect_stats.lamps_lighting << " lamps lighting " << effect_stats.lamp_radius << " m around)";
            std::cout << ", " << effect_stats.lights << " lights; workers' passes (ms):";
            for (std::uint32_t i = 0; i < effect_stats.cascades; ++i) std::cout << " cascade" << i << ' ' << effect_stats.record_cascade_ms[i];
            std::cout << " focus " << effect_stats.record_focus_ms << " lamps " << effect_stats.record_lamps_ms << " camera "
                      << effect_stats.record_camera_ms << std::endl;
            if (const auto in_air = shafts ? shafts->lamp_air() : renderer::LightShaftRenderer::LampAirStats{}; in_air.lamps > 0)
                std::cout << "lamps in the air: " << in_air.lamps << ", " << in_air.covered << " images covered, " << scene.lamp_air(panel.effects.mist)
                          << " scattered a metre" << std::endl;
            if (const auto mist = renderer::scaled_mist(scene.mist(), panel.effects.mist); mist.mist.any())
                std::cout << "mist: " << mist.mist.air << " a metre in the air, " << mist.mist.ground << " on the ground at " << mist.base << " m, "
                          << mist.mist.height << " m high, at most " << mist.mist.most << " deep; the morning's patches " << mist.mist.patches << ", the dew " << mist.mist.dew << std::endl;
            std::cout << "cpu stages (ms):";
            for (std::size_t i = 0; i < frame_stage_count; ++i) std::cout << ' ' << frame_stage_names[i] << ' ' << panel.stats.stage_ms()[i];
            std::cout << "; gpu main pass " << panel.stats.gpu_ms() << " ms" << std::endl;
            std::cout << "gpu frame " << panel.stats.gpu_frame_ms() << " ms: " << panel.stats.gpu_report() << std::endl;
#ifdef OPENRTS_HAS_RAY_QUERY
            if (renderer::ray_queries()) {
                using Rays = renderer::detail::RayScene;
                const auto use = Rays::get().table_use();
                std::cout << trf("rays: tables in use: entries %u of %u, cut-outs' UVs %u of %u, normals %u of %u, materials %u of %u", use.entries,
                                 Rays::max_entries, use.uvs, Rays::max_uvs, use.normals, Rays::max_normals, use.materials, Rays::max_materials)
                          << std::endl;
            }
#endif
            {
                const auto gpu = renderer.stats();
                if (video_memory_probe) {
                    const auto memory = video_memory_probe->query();
                    if (memory.known)
                        std::cout << "video memory: " << memory.usage / 1048576 << " of " << memory.budget / 1048576 << " MB budget, shared "
                                  << memory.shared_usage / 1048576 << " MB" << std::endl;
                }
                std::cout << "textures on the GPU: " << gpu.cached_textures << ", " << gpu.texture_bytes / 1048576 << " MB (uncompressed "
                          << gpu.rgba8_texture_bytes / 1048576 << " MB), the trains' "
                          << gpu.train_texture_bytes / 1048576 << " MB; model geometry " << gpu.geometry_bytes / 1048576
                          << " MB, the trains' " << gpu.train_geometry_bytes / 1048576 << " MB; all uploaded textures "
                          << renderer::uploaded_texture_bytes() / 1048576 << " MB; terrain tiles' buffers "
                          << renderer::terrain_tile_buffer_bytes() / 1048576 << " MB" << std::endl;
            }
            if (depth_shot.buffer) {
                const auto near_plane = near_plane_of(camera);
                report_reshade_depth(context.context, depth_shot, near_plane, camera.far_plane());
            }
            if (shafts_shot.buffer) report_light_shafts(context.context, shafts_shot);
            if (hdr_shot.buffer) report_hdr_frame(context.context, hdr_shot, hdr_linear);
            if (auto_exposure && auto_exposure_was_on) {
                const auto state = auto_exposure->read_state(context.context.instance());
                std::cout << "auto exposure: measured log2 " << state.measured << ", adapted " << state.adapted << ", factor " << state.factor
                          << (state.valid ? "" : " (not measured yet)") << std::endl;
            }
            if (renderer::frame_sky_light())
                std::cout << "sky light: " << (sky_light.view().on() ? "from the probe" : "not made yet") << ", the sky open round the eye "
                          << environment.sky_openness << std::endl;
            wgpuTextureRelease(frame_texture);
            return written ? exit_code::success : exit_code::device_failed;
        }
        hang_watch.frame_step("the frame: showing the image");
        if (fg_active) {
            // The pair: the picture half way to the last frame first, the
            // drawn frame after it, so each present is one step forward in
            // time and Fifo paces the two at consecutive refreshes.
            static bool frame_generation_reported = false;
            if (!frame_generation_reported) {
                frame_generation_reported = true;
                std::cout << "frame generation: on (FSR 3)" << std::endl;
            }
            const auto queue = wgpuDeviceGetQueue(device);
            const auto present_picture = [&](WGPUCommandEncoder pair_encoder, const WGPUTextureView target) {
                if (frame_generator->has_previous())
                    frame_generator->generate(pair_encoder, fg_motion, target);
                else
                    frame_generator->copy(pair_encoder, target);
                const auto pair_commands = wgpuCommandEncoderFinish(pair_encoder, nullptr);
                wgpuQueueSubmit(queue, 1, &pair_commands);
                wgpuCommandBufferRelease(pair_commands);
                wgpuCommandEncoderRelease(pair_encoder);
                surface.present();
            };
            const auto first_view = wgpuTextureCreateView(frame_texture, nullptr);
            present_picture(wgpuDeviceCreateCommandEncoder(device, nullptr), first_view);
            wgpuTextureViewRelease(first_view);
            wgpuTextureRelease(frame_texture);
            wgpuQueueRelease(queue);
            if (frame_generator->has_previous())
                fg_real_pending = true; // the drawn frame: the next iteration's first present
            else
                frame_generator->finish_frame();
        } else {
            // Turning frame generation off and on again must not pair this
            // picture with one from before the pause.
            if (frame_generator) frame_generator->reset();
            surface.present();
            wgpuTextureRelease(frame_texture);
        }
        renderer.collect_retired();
        stage_clock.mark(FrameStage::submit, stages);
        OPENRTS_FRAME();
        {
            const auto models = renderer.frame_counts();
            OPENRTS_PLOT("draw calls", static_cast<std::int64_t>(models.draw_calls));
            OPENRTS_PLOT("draw commands", static_cast<std::int64_t>(models.draw_commands));
            OPENRTS_PLOT("model instances", static_cast<std::int64_t>(models.instances));
        }
        if (video_memory_probe && now >= video_memory_at) {
            video_memory_at = now + 0.5;
            panel.video_memory = video_memory_probe->query();
            if (now - video_memory_sample_at >= 1.0) {
                video_memory_second_ago = video_memory_sample;
                video_memory_sample = panel.video_memory.known ? panel.video_memory.usage : 0;
                video_memory_sample_at = now;
            }
        }
        // The video memory short (a texture or buffer not made, or the
        // system's budget all but used: an integrated card's share of the
        // memory): the models' textures a size down for this run (the
        // panel's choice not remembered), every 10 s at most, to 256 texels
        // (testers 2026-12-08: an Intel HD 620 with 8 GB crashed loading a
        // cab's textures). The budget nearly used steps only while the
        // models' textures are a quarter of what is used at least: a 4 GB
        // laptop card had 2.7 GB of the frame's targets, the effects and the
        // models', each step took its textures down to 256 for nothing, the
        // cars blurred and the memory as short (testers 2026-12-10). Not
        // again while the models are still reloaded at the last size, and
        // looked at 10 s after they are in: while they reload, the old ones
        // and the new are both on the card, so the memory looks shorter than
        // it is, and a 4 GB card went down to 256 in half a minute, then
        // crashed (testers 2026-12-15). A small card (a budget of 4.5 GB or
        // less) steps earlier: at 88 % of its budget, or when this second's
        // rise would take it there within 3 s (renderer::texture_step; testers
        // 2026-12-21: a 4 GB laptop card filled in ten seconds of loading,
        // then 900 out-of-memory errors). The player is told on the screen.
        {
            static double stepped_at = -1.0e9;
            static bool told_not_textures = false;
            const bool reloading = renderer::texture_size_reloads_left() > 0;
            if (reloading) stepped_at = now;
            const auto& memory = panel.video_memory;
            const bool ran_out = renderer::video_memory_ran_out();
            renderer::TextureStepInput step_input{.memory = memory,
                                                  .usage_second_ago = video_memory_second_ago,
                                                  .ran_out = ran_out,
                                                  .model_textures = 0,
                                                  .level = panel.texture_size,
                                                  .reloading = reloading,
                                                  .since_step = now - stepped_at};
            // The models' textures counted only when it is short: it walks
            // the cache under its lock.
            auto step = renderer::texture_step(step_input);
            if (step.reason != renderer::TextureStepReason::none) {
                step_input.model_textures = renderer.stats().texture_bytes;
                step = renderer::texture_step(step_input);
                stepped_at = now; // looked at again in 10 s, stepped or not
                if (step.step) {
                    ++panel.texture_size;
                    panel.texture_size_lowered = true;
                    constexpr unsigned sides[] = {0, 1024, 512, 256};
                    const char* why = step.reason == renderer::TextureStepReason::ran_out       ? tr("a texture or buffer not made")
                                      : step.reason == renderer::TextureStepReason::over_budget ? tr("more in use than its budget")
                                      : step.reason == renderer::TextureStepReason::filling_fast ? tr("it fills fast while loading")
                                                                                                 : tr("its budget nearly used");
                    std::cout << trf("video memory short (%s): the textures at most %u texels a side in this run", why, sides[panel.texture_size])
                              << std::endl;
                    panel.memory_note = trf("Not enough video memory: the textures are made smaller (at most %u points a side) so the game goes on "
                                            "without errors. Lower graphics settings or compressed textures keep them sharp.",
                                            sides[panel.texture_size]);
                    panel.memory_note_until = ImGui::GetTime() + 12.0;
                } else if (step.reason == renderer::TextureStepReason::textures_small && !told_not_textures) {
                    told_not_textures = true;
                    std::cout << trf("video memory short: %u of %u MB used, the models' textures only %u MB of it: their size left as it is "
                                     "(less anti-aliasing, a lower shadows' quality or no ray shadows free more)",
                                     static_cast<unsigned>(memory.usage / 1048576), static_cast<unsigned>(memory.budget / 1048576),
                                     static_cast<unsigned>(step_input.model_textures / 1048576))
                              << std::endl;
                }
            }
        }
        if (const auto made = effects.stats().ray_textures_made; made != ray_textures_seen) {
            // Not the first time (the start).
            if (ray_textures_seen != 0) {
                ray_burst_until = now + 15.0;
                ray_burst_at = now + 1.0;
            }
            ray_textures_seen = made;
        }
        if (!capture && !options.menu && panel.gpu_timing && now < ray_burst_until && now >= ray_burst_at) {
            std::cout << "perf gpu " << static_cast<int>(now - ray_burst_until + 15.0 + 0.5) << " s after the rays' textures were made: "
                      << static_cast<int>(panel.stats.fps() + 0.5) << " fps"
                      << (panel.background ? " " + trf("(in the background: at most %d)", background_fps_limit) : std::string())
                      << ", frame " << panel.stats.gpu_frame_ms() << " ms; "
                      << panel.stats.gpu_report() << std::endl;
            ray_burst_at = now + 1.0;
        }
        // Wet and dry in turn: each turn's frames, just before it ends.
        if (wet_turns > 0.0 && std::fmod(now, wet_turns) > wet_turns - 0.2 && now > wet_turn_said + 0.5 * wet_turns) {
            wet_turn_said = now;
            std::cout << "wet turns: " << (std::fmod(now, 2.0 * wet_turns) >= wet_turns ? "dry " : "wet ") << panel.stats.average_ms() << " ms, gpu frame "
                      << panel.stats.gpu_frame_ms() << " ms: " << panel.stats.gpu_report() << std::endl;
        }
        if (mirror_turns > 0.0 && std::fmod(now, mirror_turns) > mirror_turns - 0.2 && now > mirror_turn_said + 0.5 * mirror_turns) {
            mirror_turn_said = now;
            std::cout << "mirror turns: " << (std::fmod(now, 2.0 * mirror_turns) >= mirror_turns ? "off " : "on ") << panel.stats.average_ms()
                      << " ms, gpu frame " << panel.stats.gpu_frame_ms() << " ms, their CPU "
                      << panel.stats.stage_ms()[static_cast<std::size_t>(FrameStage::mirrors)] << " ms: " << panel.stats.gpu_report() << std::endl;
        }
        if (!capture && !options.menu && now >= perf_at) {
            perf_at = now + 10.0;
            if (const auto& memory = panel.video_memory; memory.known) {
                std::cout << "perf memory: " << memory.usage / 1048576 << " of " << memory.budget / 1048576 << " MB budget (card "
                          << memory.total / 1048576 << " MB), shared " << memory.shared_usage / 1048576 << " MB"
                          << (memory.over_budget() ? " OVER BUDGET" : "") << "; textures " << renderer.stats().texture_bytes / 1048576
                          << " MB, uncompressed " << renderer.stats().rgba8_texture_bytes / 1048576 << " MB, all textures "
                          << renderer::uploaded_texture_bytes() / 1048576 << " MB; model geometry " << renderer.stats().geometry_bytes / 1048576
                          << " MB, terrain buffers " << renderer::terrain_tile_buffer_bytes() / 1048576 << " MB; meshes kept to choose by "
                          << renderer.stats().pick_mesh_bytes / 1048576 << " MB" << std::endl;
            }
            // The models made in these 10 s and what their making cost
            // (docs/profiling.md): loading's share of the CPU.
            if (const auto made = renderer::take_model_making_times(); made.made > 0) {
                std::cout << "perf models: " << made.made << " made in 10 s, " << made.ms << " ms of making (" << made.ms / static_cast<double>(made.made)
                          << " ms each, longest " << made.longest_ms << " ms; geometry " << made.geometry_ms << ", textures "
                          << made.textures_ms << ", draws " << made.draws_ms << " ms: material maps " << made.maps_ms << ", labels "
                          << made.labels_ms << ", bind groups " << made.bindings_ms << ", texels " << made.texels_ms << " (train cut-outs' far levels "
                          << made.mip_cut_ms << "))" << std::endl;
            }
            // The study of the cut-outs (OPENRTS_CUTOUT_STUDY, docs/benchmark.md):
            // the cut-outs drawn in the last frame, those whose texture never
            // goes below the cut-off, the made ones since the start.
            if (renderer::benchmark_cutout_study()) {
                const auto cut = renderer.cutout_stats();
                std::cout << "perf cut-outs: drawn " << cut.batches << " (" << cut.instances << " instances), never cut " << cut.never_cut_batches << " ("
                          << cut.never_cut_instances << " instances); made " << cut.made << ", never cut " << cut.never_cut_made << std::endl;
            }
            // Who holds the video memory (docs/profiling.md): what openRTS asked
            // for, what wgpu took from the API for it, the rest of the usage.
            {
                constexpr std::uint64_t mb = 1048576;
                const auto asked = renderer::ledger::totals();
                const auto blocks = renderer::ledger::allocator_report(device);
                std::cout << "perf vram: openRTS asked buffers " << asked.buffer_bytes / mb << " MB (" << asked.buffers << "), textures "
                          << asked.texture_bytes / mb << " MB (" << asked.textures << ")";
                if (blocks.known) {
                    const bool by_heap = blocks.local_blocks + blocks.host_blocks > 0;
                    std::cout << "; wgpu blocks " << blocks.reserved_bytes / mb << " MB in " << blocks.blocks << " (largest "
                              << blocks.largest_block / mb << " MB";
                    if (by_heap) std::cout << "; in video memory " << blocks.local_blocks / mb << " MB, host " << blocks.host_blocks / mb << " MB";
                    std::cout << ") holding " << blocks.allocated_bytes / mb << " MB";
                    if (by_heap) {
                        std::cout << " (buffers " << blocks.buffers / mb << ", textures " << blocks.textures / mb << ", acceleration structures "
                                  << blocks.acceleration_structures / mb << ", micromaps " << blocks.micromaps / mb << ")";
                    }
                    if (const auto& memory = panel.video_memory; memory.known) {
                        const auto in_video = static_cast<long long>(by_heap ? blocks.local_blocks : blocks.reserved_bytes);
                        std::cout << "; usage beyond the blocks " << (static_cast<long long>(memory.usage) - in_video) / static_cast<long long>(mb)
                                  << " MB (the driver, swap chain, pipelines, descriptors)";
                    }
                }
                std::cout << std::endl;
                static const std::size_t ledger_top = [] {
                    const char* value = std::getenv("OPENRTS_GPU_LEDGER");
                    return value != nullptr ? static_cast<std::size_t>((std::max)(0, std::atoi(value))) : std::size_t{0};
                }();
                if (ledger_top > 0)
                    for (const auto& line : renderer::ledger::report(ledger_top)) std::cout << "perf vram " << line << '\n';
            }
            if (update_frames > 0) {
                // The update stage's parts, ms a frame since the last line
                // (update_parts.hpp): where `update` goes.
                const double n = static_cast<double>(update_frames);
                std::cout << "perf update:";
                for (std::size_t i = 0; i < update_part_count; ++i) std::cout << ' ' << update_part_names[i] << ' ' << update_sums[i] / n;
                std::cout << " window " << update_sums[update_part_count] / n << " ms; grass " << update_sums[update_part_count + 1] / n
                          << " ms, " << update_sums[update_part_count + 2] << " rebuilds in " << update_frames << " frames; "
                          << update_sums[update_part_count + 3] / n << " lamps" << std::endl;
                update_sums = {};
                update_frames = 0;
            }
            const auto& times = panel.stats.stage_ms();
            double work = 0.0;
            for (std::size_t i = 0; i < frame_stage_count; ++i)
                if (static_cast<FrameStage>(i) != FrameStage::wait) work += times[i];
            const auto gpu = renderer.stats();
            const auto effect_stats = effects.stats();
            std::cout << "perf: " << static_cast<int>(panel.stats.fps() + 0.5) << " fps"
                      << (panel.background ? " " + trf("(in the background: at most %d)", background_fps_limit) : std::string()) << ", "
                      << panel.stats.average_ms() << " ms avg, "
                      << panel.stats.worst_ms() << " ms worst; cpu work " << work << " ms:";
            for (std::size_t i = 0; i < frame_stage_count; ++i) std::cout << ' ' << frame_stage_names[i] << ' ' << times[i];
            std::cout << "; gpu main pass " << (panel.gpu_timing ? panel.stats.gpu_ms() : -1.0) << " ms; " << gpu.instances
                      << " instances, " << gpu.draw_calls << " draw calls in " << gpu.draw_commands << " commands (multi-draw "
                      << (renderer.multi_draw() ? "on" : "off") << "), " << gpu.primitives << " primitives (" << gpu.plain_primitives
                      << " plain); "
                      << effect_stats.cascades << " cascades (" << effect_stats.cascades_drawn << " drawn), "
                      << effect_stats.lamp_shadows << " lamp shadows (" << effect_stats.lamp_shadows_drawn << " drawn), " << effect_stats.lights
                      << " lights; workers' passes (ms):";
            for (std::uint32_t i = 0; i < effect_stats.cascades; ++i) std::cout << " cascade" << i << ' ' << effect_stats.record_cascade_ms[i];
            std::cout << " focus " << effect_stats.record_focus_ms << " lamps " << effect_stats.record_lamps_ms << " camera "
                      << effect_stats.record_camera_ms;
            if (effect_stats.still_cache)
                std::cout << ", shadow cache " << effect_stats.still_full << " whole " << effect_stats.still_pieces << " pieces "
                          << effect_stats.still_share * 100.0f << " % " << effect_stats.maps_kept << " kept";
            std::cout << "; renderer "
                      << (renderer.shading_path() == renderer::ShadingPath::experimental ? "experimental" : "RTS") << std::endl;
            if (panel.gpu_timing)
                std::cout << "perf gpu: frame " << panel.stats.gpu_frame_ms() << " ms; " << panel.stats.gpu_report() << std::endl;
            if (auto_exposure && auto_exposure_was_on && auto_exposure->latest().valid) {
                const auto state = auto_exposure->latest();
                std::cout << "perf exposure: measured " << state.measured << " adapted " << state.adapted << " (key " << renderer::auto_exposure_key
                          << ", log2 luminance), factor x" << state.factor << std::endl;
            }
        }
    }
    hang_watch.beat("closing the game", 120);
    // A full or A/B run left before its end (the menu's "Stop the benchmark",
    // the window closed): the parts measured so far written, marked stopped
    // (docs/benchmark.md); nothing measured, nothing written: the start menu
    // says so. A killed game writes nothing.
    if (benchmark && benchmark->full() && benchmark->phase() != BenchmarkRecorder::Phase::done && !benchmark_parts.empty() &&
        !options.benchmark_ab_msaa) {
        BenchmarkRun run{.full = true, .ab = !ab_plan.empty(), .seconds = benchmark->seconds()};
        run.interrupted = true;
        run.planned = ab_plan.empty()                  ? static_cast<int>(benchmark_plan.size())
                      : options.benchmark_ab_study ? static_cast<int>(ab_study_plan().size())
                                                   : static_cast<int>(ab_benchmark_plan().size());
        run.segments = std::move(benchmark_parts);
        const std::filesystem::path file(std::u8string(options.benchmark_file.begin(), options.benchmark_file.end()));
        if (write_benchmark_files(file, run)) {
            static_cast<void>(write_benchmark_graph(benchmark_sibling(file, "-graph.png"), run));
            std::cout << trf("benchmark: stopped after %d of %d parts: the parts measured are in %s", static_cast<int>(run.segments.size()),
                             run.planned, core::path_text(file).c_str())
                      << std::endl;
        }
    }
    // The A/B run's second start (without MSAA) left: the first start's
    // parts stay, marked stopped (its last part missing).
    if (benchmark && options.benchmark_ab_msaa && benchmark->phase() != BenchmarkRecorder::Phase::done) {
        const std::filesystem::path file(std::u8string(options.benchmark_file.begin(), options.benchmark_file.end()));
        if (auto first = read_benchmark_json(benchmark_sibling(file, ".json")); first && first->ab && !first->interrupted) {
            first->interrupted = true;
            first->planned = static_cast<int>(ab_benchmark_plan().size());
            if (write_benchmark_files(file, *first))
                std::cout << trf("benchmark: stopped after %d of %d parts: the parts measured are in %s", static_cast<int>(first->segments.size()),
                                 first->planned, core::path_text(file).c_str())
                          << std::endl;
        }
    }
    if (lost) {
        // The device itself is left as it is, nothing more asked of a broken one (the server's window does the same).
        (void)new renderer::WgpuDeviceContextResult(std::move(context));
        return exit_code::device_lost;
    }
#ifdef OPENRTS_HAS_IMGUI
    if (panel.exit_code) return *panel.exit_code;
#endif
    return scene.close_code();
}

} // namespace openrts::viewer

#else // windowed viewer unavailable

namespace openrts::viewer {

int run_window_viewer(ViewerScene&, const WindowOptions&) {
    auto context = renderer::create_headless_wgpu_device();
    if (!context.ok()) {
        std::cerr << trf("WebGPU device failed: %s", context.error.c_str()) << '\n';
        return exit_code::device_failed;
    }
    std::cerr << tr("Windowed viewer requires GLFW on Windows.") << '\n';
    return exit_code::platform_failed;
}

} // namespace openrts::viewer

#endif
#endif
