// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "server_window.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <ctime>
#include <iostream>
#include <map>
#include <mutex>
#include <set>
#include <thread>
#include <utility>

#include <webgpu/wgpu.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#endif
#include <GLFW/glfw3.h>
#ifdef _WIN32
#define GLFW_EXPOSE_NATIVE_WIN32
#include <GLFW/glfw3native.h>
#include <shellapi.h>
#endif

#include <imgui.h>
#include <imgui_internal.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_wgpu.h>

#include <openrts/net/placement.hpp>
#include <openrts/core/core.hpp>
#include <openrts/core/installation.hpp>
#include <openrts/core/user_data.hpp>
#include <openrts/core/virtual_path.hpp>
#include <openrts/mods/panel.hpp>
#include <openrts/net/wire.hpp>
#include <openrts/renderer/webgpu_context.hpp>
#include <openrts/renderer/renderer_capabilities.hpp>
#include <openrts/server/console.hpp>
#include <openrts/server/exit_points.hpp>
#include <openrts/server/packet_dump.hpp>
#include <openrts/server/server_log.hpp>
#include <openrts/server/signalling_route_host.hpp>
#include <openrts/server/spawn_points.hpp>
#include <openrts/signalling/explain.hpp>
#include <openrts/simulation/electrification.hpp>
#include <openrts/simulation/track_traveller.hpp>
#include <openrts/tape/files.hpp>
#include <openrts/tape/report_view.hpp>
#include <openrts/trackmap/track_map.hpp>
#include <openrts/ui/cargo_text.hpp>
#include <openrts/ui/fonts.hpp>
#include <openrts/ui/layout.hpp>
#include <openrts/ui/station_route_text.hpp>
#include <openrts/ui/weather_controls.hpp>
#include <openrts/ui/text.hpp>

namespace openrts::server {
namespace {

namespace fs = std::filesystem;
using ui::tr;
using ui::trf;

constexpr std::uint16_t kind_static = 0, kind_player = 1, kind_traffic = 2;

[[nodiscard]] std::string clock_text(const double seconds) {
    const auto s = static_cast<long long>(seconds);
    char text[16];
    std::snprintf(text, sizeof text, "%02lld:%02lld:%02lld", s / 3600 % 24, s / 60 % 60, s % 60);
    return text;
}

// A route given up as its train approached: what it still holds, how long.
[[nodiscard]] std::string releasing_text(const GameServer::ReleasingSummary& r) {
    std::string junctions;
    for (const auto j : r.junctions) junctions += (junctions.empty() ? "" : ", ") + std::to_string(j);
    if (junctions.empty()) junctions = "-";
    const auto left = static_cast<int>(std::ceil(r.left));
    return trf("Route given up as the train approached: junctions %s held %d:%02d more", junctions.c_str(), left / 60, left % 60);
}

[[nodiscard]] std::string stamp() {
    const auto now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &now);
#else
    localtime_r(&now, &tm);
#endif
    char text[16];
    std::strftime(text, sizeof text, "%H:%M:%S", &tm);
    return text;
}

// The distance from (px, py) to the segment a-b; `t` where along it (0..1).
[[nodiscard]] double segment_distance(const double px, const double py, const double ax, const double ay, const double bx, const double by,
                                      double& t) {
    const double dx = bx - ax, dy = by - ay;
    const double span = dx * dx + dy * dy;
    t = span > 1e-12 ? std::clamp(((px - ax) * dx + (py - ay) * dy) / span, 0.0, 1.0) : 0.0;
    return std::hypot(px - (ax + dx * t), py - (ay + dy * t));
}

[[nodiscard]] std::string utf8_path(const fs::path& path) {
    const auto text = path.u8string();
    return {text.begin(), text.end()};
}

[[nodiscard]] fs::path path_of(const char* utf8) {
    const std::string text(utf8);
    return fs::path(std::u8string(text.begin(), text.end()));
}

// ---- the window's picture -------------------------------------------------------

#ifdef _WIN32
// The swap chain of the window (a plain BGRA8 / RGBA8 target, Fifo).
class Surface {
public:
    Surface(const renderer::WgpuDeviceContext& context, GLFWwindow* window) : device_(context.device()) {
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
        if (capabilities.formatCount > 0 && capabilities.alphaModeCount > 0) {
            WGPUTextureFormat format = capabilities.formats[0];
            for (const auto wanted : {WGPUTextureFormat_BGRA8Unorm, WGPUTextureFormat_RGBA8Unorm}) {
                for (std::size_t i = 0; i < capabilities.formatCount; ++i) {
                    if (capabilities.formats[i] == wanted) format = wanted;
                }
                if (format == wanted) break;
            }
            int width = 0, height = 0;
            glfwGetFramebufferSize(window, &width, &height);
            config_ = {.device = device_,
                       .format = format,
                       .usage = WGPUTextureUsage_RenderAttachment,
                       .width = static_cast<std::uint32_t>((std::max)(width, 1)),
                       .height = static_cast<std::uint32_t>((std::max)(height, 1)),
                       .alphaMode = capabilities.alphaModes[0],
                       .presentMode = WGPUPresentMode_Fifo};
            wgpuSurfaceConfigure(surface_, &config_);
            configured_ = true;
        }
        wgpuSurfaceCapabilitiesFreeMembers(capabilities);
    }
    ~Surface() {
        if (configured_) wgpuSurfaceUnconfigure(surface_);
        if (surface_) wgpuSurfaceRelease(surface_);
    }
    Surface(const Surface&) = delete;
    Surface& operator=(const Surface&) = delete;

    [[nodiscard]] bool ok() const noexcept { return configured_; }
    [[nodiscard]] WGPUTextureFormat format() const noexcept { return config_.format; }
    [[nodiscard]] std::uint32_t width() const noexcept { return config_.width; }
    [[nodiscard]] std::uint32_t height() const noexcept { return config_.height; }
    void resize(const int width, const int height) {
        if (width <= 0 || height <= 0) return;
        if (config_.width == static_cast<std::uint32_t>(width) && config_.height == static_cast<std::uint32_t>(height)) return;
        config_.width = static_cast<std::uint32_t>(width);
        config_.height = static_cast<std::uint32_t>(height);
        wgpuSurfaceConfigure(surface_, &config_);
    }
    // The frame; none this time; or `refused` set: the video card refused it
    // (the device lost, out of memory, an error: openRTS's wgpu-native tells
    // it by the status, its own panicked and ended the program).
    [[nodiscard]] WGPUTexture acquire(const char*& refused) {
        refused = nullptr;
        WGPUSurfaceTexture frame{};
        wgpuSurfaceGetCurrentTexture(surface_, &frame);
        const bool usable = frame.status == WGPUSurfaceGetCurrentTextureStatus_SuccessOptimal ||
                            frame.status == WGPUSurfaceGetCurrentTextureStatus_SuccessSuboptimal;
        if (usable) return frame.texture;
        if (frame.texture) wgpuTextureRelease(frame.texture);
        if (frame.status == WGPUSurfaceGetCurrentTextureStatus_DeviceLost) refused = "the device lost";
        else if (frame.status == WGPUSurfaceGetCurrentTextureStatus_OutOfMemory) refused = "out of video memory";
        else if (frame.status == WGPUSurfaceGetCurrentTextureStatus_Error) refused = "an error";
        if (refused) return nullptr;
        // Outdated or lost (minimised, the window given back at the same
        // size, which configures nothing): configured again, drawn the next
        // frame. Until 2026-12-05 it was never drawn again till its size
        // changed (testers: the console stood frozen after it had been
        // minimised or covered, till it was maximised).
        if (frame.status == WGPUSurfaceGetCurrentTextureStatus_Outdated || frame.status == WGPUSurfaceGetCurrentTextureStatus_Lost)
            wgpuSurfaceConfigure(surface_, &config_);
        return nullptr;
    }
    void present() const { wgpuSurfacePresent(surface_); }
    // A check (--crash-test window): the next frame asked of a surface not
    // configured, which wgpu takes for a fatal error, as a card's refusal.
    void unconfigure() {
        if (configured_) wgpuSurfaceUnconfigure(surface_);
        configured_ = false;
    }
    // The window's surface let go, free for a new one.
    void let_go() {
        const auto surface = std::exchange(surface_, nullptr);
        const bool configured = std::exchange(configured_, false);
        if (configured) wgpuSurfaceUnconfigure(surface);
        if (surface) wgpuSurfaceRelease(surface);
    }

private:
    WGPUDevice device_ = nullptr;
    WGPUSurface surface_ = nullptr;
    WGPUSurfaceConfiguration config_{};
    bool configured_ = false;
};

// ImGui's frame into `target`, cleared first.
void render_frame(const WGPUDevice device, const WGPUTexture target, const WGPUCommandEncoder encoder) {
    const auto view = wgpuTextureCreateView(target, nullptr);
    const WGPURenderPassColorAttachment colour{
        .view = view,
        .depthSlice = WGPU_DEPTH_SLICE_UNDEFINED,
        .loadOp = WGPULoadOp_Clear,
        .storeOp = WGPUStoreOp_Store,
        .clearValue = {.r = 0.09, .g = 0.1, .b = 0.12, .a = 1.0},
    };
    const WGPURenderPassDescriptor descriptor{.colorAttachmentCount = 1, .colorAttachments = &colour};
    const auto pass = wgpuCommandEncoderBeginRenderPass(encoder, &descriptor);
    ImGui_ImplWGPU_RenderDrawData(ImGui::GetDrawData(), pass);
    wgpuRenderPassEncoderEnd(pass);
    wgpuRenderPassEncoderRelease(pass);
    wgpuTextureViewRelease(view);
    (void)device;
}

// The window's picture to a binary PPM (--capture): drawn into a texture of
// its own and read back.
bool capture_frame(const renderer::WgpuDeviceContext& context, const WGPUTextureFormat format, const std::uint32_t width,
                   const std::uint32_t height, const fs::path& file) {
    const auto device = context.device();
    const WGPUTextureDescriptor texture_descriptor{
        .usage = WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_CopySrc,
        .dimension = WGPUTextureDimension_2D,
        .size = {.width = width, .height = height, .depthOrArrayLayers = 1},
        .format = format,
        .mipLevelCount = 1,
        .sampleCount = 1,
    };
    const auto texture = wgpuDeviceCreateTexture(device, &texture_descriptor);
    if (!texture) return false;
    const std::uint32_t row_bytes = (width * 4 + 255) / 256 * 256;
    const WGPUBufferDescriptor buffer_descriptor{.usage = WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst,
                                                 .size = static_cast<std::uint64_t>(row_bytes) * height};
    const auto buffer = wgpuDeviceCreateBuffer(device, &buffer_descriptor);
    const auto encoder = wgpuDeviceCreateCommandEncoder(device, nullptr);
    render_frame(device, texture, encoder);
    const WGPUTexelCopyTextureInfo source{.texture = texture};
    const WGPUTexelCopyBufferInfo target{.layout = {.bytesPerRow = row_bytes, .rowsPerImage = height}, .buffer = buffer};
    const WGPUExtent3D size{.width = width, .height = height, .depthOrArrayLayers = 1};
    wgpuCommandEncoderCopyTextureToBuffer(encoder, &source, &target, &size);
    const auto commands = wgpuCommandEncoderFinish(encoder, nullptr);
    const auto queue = wgpuDeviceGetQueue(device);
    wgpuQueueSubmit(queue, 1, &commands);
    wgpuCommandBufferRelease(commands);
    wgpuCommandEncoderRelease(encoder);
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
    wgpuBufferMapAsync(buffer, WGPUMapMode_Read, 0, static_cast<std::size_t>(row_bytes) * height, callback);
    for (int i = 0; i < 1000 && !done; ++i) {
        wgpuDevicePoll(device, true, nullptr);
        wgpuInstanceProcessEvents(context.instance());
    }
    bool written = false;
    if (mapped) {
        const auto* bytes = static_cast<const std::uint8_t*>(wgpuBufferGetConstMappedRange(buffer, 0, static_cast<std::size_t>(row_bytes) * height));
        std::ofstream out(file, std::ios::binary);
        if (bytes && out) {
            out << "P6\n" << width << ' ' << height << "\n255\n";
            const bool bgra = format == WGPUTextureFormat_BGRA8Unorm || format == WGPUTextureFormat_BGRA8UnormSrgb;
            std::vector<char> row(static_cast<std::size_t>(width) * 3);
            for (std::uint32_t y = 0; y < height; ++y) {
                const auto* line = bytes + static_cast<std::size_t>(y) * row_bytes;
                for (std::uint32_t x = 0; x < width; ++x) {
                    row[x * 3 + 0] = static_cast<char>(line[x * 4 + (bgra ? 2 : 0)]);
                    row[x * 3 + 1] = static_cast<char>(line[x * 4 + 1]);
                    row[x * 3 + 2] = static_cast<char>(line[x * 4 + (bgra ? 0 : 2)]);
                }
                out.write(row.data(), static_cast<std::streamsize>(row.size()));
            }
            written = static_cast<bool>(out);
        }
        wgpuBufferUnmap(buffer);
    }
    wgpuQueueRelease(queue);
    wgpuBufferRelease(buffer);
    wgpuTextureRelease(texture);
    return written;
}
#endif

// ---- the start form (rts_server.exe's: route, season, weather, time, port) ----------

struct StartForm {
    char root[512]{};
    char data[512]{};
    std::vector<std::string> routes;
    int route = -1;
    int season = 1;
    int weather = 0;
    char time[16] = "12:00";
    int port = 800;
    bool admit = true;
    bool old_versions = false;    // SessionSettings::old_versions (--old-versions)
    char password[64]{}; // the dispatcher's, for a console from another computer
    int places = 16;      // ServerOptions::max_players, 0 no limit
    bool weather_dynamic = false; // openRTS's dynamic weather from the start
    // How hard the rain and snow fall and the wind (openrts_weather_effects):
    // the Time and weather tab's, kept here as it changes.
    net::OpenrtsWeatherEffects weather_effects;
    bool discord = false; // the players' Discord "Join"
    char address[128]{};  // the address it hands over (empty: the one each connected to)
    bool fast_positions = true; // ServerOptions::fast_positions
    // ServerOptions::server_runs_trains: off at every start, not
    // remembered (2026-12-23: the trains' DLLs on the server gave many
    // bugs; on by default 2026-12-14 .. 12-23). --server-runs-trains on.
    bool server_runs_trains = false;
    bool physical_air = false;       // ServerOptions::physical_air (experimental)
    bool derailment = true;          // ServerOptions::derailment (--no-derail: off)
    bool release_delay = true;       // ServerOptions::release_delay (--no-release-delay: off)
    bool signalling_route = false;   // SessionSettings::signalling_route (experimental)
    bool signalling_compare = false; // SessionSettings::signalling_compare
    bool signalling_lights = true;   // SessionSettings::signalling_lights
    bool udp_positions = false; // ServerOptions::udp_positions (experimental)
    bool voice = true; // ServerOptions::voice
    bool record_voice = false; // SessionSettings::record_voice
    bool tapes = true;         // SessionSettings::tapes
    bool packet_dump = false;  // SessionSettings::packet_dump
    bool protocol2 = true;     // SessionSettings::protocol 2 (off: 1, RTS's)
    char mods[512]{};          // SessionSettings::mods: the script mods' ids, by spaces
    bool mods_watch = true;    // SessionSettings::mods_watch
    bool native_modules = false; // SessionSettings::native_modules
    std::string error;
    int loading = 0; // frames since "Start": the load runs after "Loading" is shown

    // The routes as the game's start menu lists them: from ROUTES on disk,
    // and from packs and mods too (testers 2026-12-21: a route in a pack
    // was missing here, though the server loads it).
    void list_routes() {
        routes.clear();
        std::error_code failed;
        if (!fs::is_directory(path_of(root) / "ROUTES", failed)) return;
        routes = core::installation_routes(path_of(root));
    }
    void pick_route(const std::string& name) {
        for (std::size_t i = 0; i < routes.size(); ++i) {
            if (core::fold_case(routes[i]) == core::fold_case(name)) route = static_cast<int>(i);
        }
    }

    // The form as it was last started (server_window.ini in the server's
    // folder): key=value lines.
    void load(const fs::path& file) {
        std::ifstream in(file);
        std::string line, route_name;
        while (std::getline(in, line)) {
            const auto eq = line.find('=');
            if (eq == std::string::npos) continue;
            const auto key = line.substr(0, eq);
            const auto value = line.substr(eq + 1);
            try {
                if (key == "root") std::snprintf(root, sizeof root, "%s", value.c_str());
                else if (key == "route") route_name = value;
                else if (key == "season") season = std::clamp(std::stoi(value), 0, 3);
                else if (key == "weather") weather = std::clamp(std::stoi(value), 0, 3);
                else if (key == "time") std::snprintf(time, sizeof time, "%s", value.c_str());
                else if (key == "port") port = std::clamp(std::stoi(value), 0, 65535);
                else if (key == "admit") admit = value == "1";
                else if (key == "old_versions") old_versions = value == "1";
                else if (key == "dispatcher_password") std::snprintf(password, sizeof password, "%s", value.c_str());
                else if (key == "discord_join") discord = value == "1";
                else if (key == "places") places = std::clamp(std::stoi(value), 0, 999);
                else if (key == "weather_dynamic") weather_dynamic = value == "1";
                else if (key == "precipitation") weather_effects.strength = static_cast<std::uint8_t>(std::clamp(std::stoi(value), 0, 5));
                else if (key == "precipitation_amount") weather_effects.amount = std::clamp(std::stof(value), 0.1f, 3.0f);
                else if (key == "wind") weather_effects.wind = value == "1" ? 1 : 0;
                else if (key == "wind_speed") weather_effects.wind_speed = std::clamp(std::stof(value), 0.0f, 40.0f);
                else if (key == "wind_from") weather_effects.wind_from = std::clamp(std::stof(value), 0.0f, 360.0f);
                else if (key == "public_address") std::snprintf(address, sizeof address, "%s", value.c_str());
                else if (key == "fast_positions") fast_positions = value == "1";
                else if (key == "physical_air") physical_air = value == "1";
                else if (key == "derailment") derailment = value != "0";
                else if (key == "release_delay") release_delay = value != "0";
                else if (key == "signalling_route") signalling_route = value == "1";
                else if (key == "signalling_compare") signalling_compare = value == "1";
                else if (key == "signalling_lights") signalling_lights = value != "0";
                else if (key == "udp_positions") udp_positions = value == "1";
                else if (key == "voice") voice = value == "1";
                else if (key == "record_voice") record_voice = value == "1";
                else if (key == "tapes") tapes = value != "0";
                else if (key == "packet_dump") packet_dump = value == "1";
                else if (key == "protocol") protocol2 = value != "1";
                else if (key == "mods") std::snprintf(mods, sizeof mods, "%s", value.c_str());
                else if (key == "mods_watch") mods_watch = value != "0";
                else if (key == "native_modules") native_modules = value == "1";
            } catch (const std::exception&) {
                // a number spoilt by hand: the default kept
            }
        }
        list_routes();
        pick_route(route_name);
    }
    void save(const fs::path& file) const {
        std::ofstream out(file);
        out << "root=" << root << "\nroute=" << (route >= 0 ? routes[static_cast<std::size_t>(route)] : std::string()) << "\nseason=" << season
            << "\nweather=" << weather << "\ntime=" << time << "\nport=" << port << "\nadmit=" << (admit ? 1 : 0)
            << "\nold_versions=" << (old_versions ? 1 : 0)
            << "\ndispatcher_password=" << password << "\nplaces=" << places << "\ndiscord_join=" << (discord ? 1 : 0) << "\npublic_address=" << address
            << "\nweather_dynamic=" << (weather_dynamic ? 1 : 0) << "\nfast_positions=" << (fast_positions ? 1 : 0) 
            << "\nphysical_air=" << (physical_air ? 1 : 0) << "\nderailment=" << (derailment ? 1 : 0) << "\nrelease_delay=" << (release_delay ? 1 : 0) << "\nsignalling_route=" << (signalling_route ? 1 : 0) << "\nsignalling_compare=" << (signalling_compare ? 1 : 0) << "\nsignalling_lights=" << (signalling_lights ? 1 : 0)
            << "\nudp_positions=" << (udp_positions ? 1 : 0) << "\nvoice=" << (voice ? 1 : 0)
            << "\nrecord_voice=" << (record_voice ? 1 : 0) << "\ntapes=" << (tapes ? 1 : 0) << "\npacket_dump=" << (packet_dump ? 1 : 0) << "\nprotocol=" << (protocol2 ? 2 : 1)
            << "\nmods=" << mods << "\nmods_watch=" << (mods_watch ? 1 : 0) << "\nnative_modules=" << (native_modules ? 1 : 0)
            << "\nprecipitation=" << static_cast<int>(weather_effects.strength) << "\nprecipitation_amount=" << weather_effects.amount
            << "\nwind=" << static_cast<int>(weather_effects.wind) << "\nwind_speed=" << weather_effects.wind_speed << "\nwind_from=" << weather_effects.wind_from << '\n';
    }
};

// ---- the console: the map and the dispatcher's tabs ------------------------------------

// A station route as picked in a list: the route (in StationRoutes::routes())
// and whether it is run from its end.
struct RouteChoice {
    std::size_t route{};
    bool reverse = false;
    bool operator==(const RouteChoice&) const = default;
};

class Console {
public:
    explicit Console(ServerSession& session) : s_(session), map_(session.route().network(), origin_of(session.route().network())) {
        auto& route = s_.route();
        // The signals' names (the route database's on rts_server.exe's signal
        // objects, by TDB item): by head, and a world signal's its heads'
        // (testers 2026-12-13: Uspensk's М26 had gone to М28's mast).
        if (const auto* signals = route.signals()) {
            const auto& objects = signals->objects();
            for (std::uint32_t o = 0; o < objects.size(); ++o) {
                if (auto name = simulation::signal_object_name(*signals, o, route.signal_item_names()); !name.empty()) names_[o] = std::move(name);
            }
            std::set<std::string> types;
            for (const auto& head : signals->heads()) {
                if (head.type) types.insert(head.type->name);
            }
            types_.assign(types.begin(), types.end());
        }
        map_.signal_name = [this](const std::uint32_t object) {
            const auto it = names_.find(object);
            return it == names_.end() ? std::string() : it->second;
        };
        map_.signal_head_name = [this](const std::uint32_t head) {
            const auto* signals = s_.route().signals();
            if (!signals || head >= signals->heads().size()) return std::string();
            const auto& names = s_.route().signal_item_names();
            const auto it = names.find(signals->heads()[head].track_item);
            return it == names.end() ? std::string() : it->second;
        };
        map_.signal_notes = [this](const std::uint32_t object) {
            std::vector<std::string> notes;
            if (const auto item = first_item(object)) notes.push_back(s_.game().signal_report(*item));
            return notes;
        };
        consists_ = route.consist_names();
        const auto stations = route.station_routes().stations();
        for (const auto& [name, count] : stations) stations_.push_back(name);
        // The map on the first path's start, else the middle of the first track.
        std::optional<simulation::TrackPoint> at;
        if (!route.paths().empty()) {
            if (const auto front = route.path_front(route.paths().front(), 0.0)) at = front->pose();
        }
        if (!at) {
            if (const auto* node = route.network().node(1)) at = route.network().point(1, node->length * 0.5);
        }
        if (at) map_.centre_on(*at, 0.5);
        std::snprintf(time_, sizeof time_, "%s", clock_text(s_.game().time_of_day()).substr(0, 5).c_str());
    }

    // A line into the window's journal and the console behind it; into the
    // server's journal file too (server_log.hpp), but for the game's own
    // lines (`noted`): the game writes those there as they happen.
    void log(std::string line, const bool noted = false) {
        if (!noted) server_log(line);
        log_.push_back(stamp() + ' ' + std::move(line));
        std::cout << log_.back() << std::endl; // the console behind the window too
        while (log_.size() > 3000) log_.pop_front();
        log_scroll_ = true;
    }

    // A console line, its answer into the log line by line. "quit" stops
    // the server as its button does.
    void run(const std::string& line) {
        log("> " + line);
        bool quit = false;
        const auto answer = s_.command(line, quit);
        std::size_t start = 0;
        while (start < answer.size()) {
            auto end = answer.find('\n', start);
            if (end == std::string::npos) end = answer.size();
            if (end > start) log(answer.substr(start, end - start));
            start = end + 1;
        }
        if (quit) quit_ = true;
    }

    // The whole window; false when the operator stops the server.
    bool draw() {
        for (auto& line : s_.game().take_log()) log(std::move(line), true);
        routes_tab_open_ = false;
        hovered_.reset();
        // A train gone (removed here, by a command or a console) is no
        // longer the selected one.
        if (selected_train_) {
            const auto trains = s_.game().trains();
            if (std::none_of(trains.begin(), trains.end(), [&](const TrainSummary& t) { return t.id == selected_train_; })) selected_train_ = 0;
        }
        const auto& io = ImGui::GetIO();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(io.DisplaySize);
        bool running = !quit_;
        ImGui::Begin("##server", nullptr,
                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus |
                         ImGuiWindowFlags_NoDocking);
        top_bar(running);
        // Setting a route: the panels greyed under what is being asked, the
        // map free for the clicks.
        const bool routing = routing_.active;
        if (routing) {
            ImGui::PushTextWrapPos(ui::wrap_pos_here());
            routing_banner();
            ImGui::PopTextWrapPos();
        }
        // The panels and the map dock where the operator puts them (the
        // user 2026-12-19: the panel's scrollbar moved its tabs' row, not
        // the page); kept in server_imgui.ini, "Default layout" puts them
        // back: the panels as tabs on the left, the map on the right.
        const ImGuiID dock = ImGui::GetID("##dock");
        if (relayout_ || !ImGui::DockBuilderGetNode(dock)) {
            relayout_ = false;
            lay_out(dock, ImGui::GetContentRegionAvail());
        }
        ImGui::DockSpace(dock, ImVec2(0.0f, 0.0f));
        ImGui::End();
        // Each panel: its text wraps at its shown edge; what cannot wrap (a
        // row of buttons, a wide table) scrolls sideways in the panel alone
        // (2026-12-06: text ran past the edges).
        const auto panel = [&](const char* title, const char* id, auto&& body) {
            const std::string name = std::string(title) + "###" + id;
            if (ImGui::Begin(name.c_str(), nullptr, ImGuiWindowFlags_HorizontalScrollbar | ImGuiWindowFlags_NoCollapse)) {
                if (routing) ImGui::BeginDisabled();
                ImGui::PushTextWrapPos(ui::wrap_pos_here());
                body();
                ImGui::PopTextWrapPos();
                if (routing) ImGui::EndDisabled();
            }
            ImGui::End();
        };
        panel(tr("Trains"), "trains", [&] { trains_tab(); });
        panel(tr("Station routes"), "routes", [&] { routes_tab(); });
        panel(tr("Signals"), "signals", [&] { signals_tab(); });
        panel(tr("Players"), "players", [&] { players_tab(); });
        panel(tr("Industry"), "industry", [&] { industry_tab(); });
        // A layout kept from before these panels were: beside the industry's.
        const auto beside_industry = [] {
            if (const auto* beside = ImGui::FindWindowByName(window_name("industry").c_str()); beside && beside->DockId != 0)
                ImGui::SetNextWindowDockID(beside->DockId, ImGuiCond_FirstUseEver);
        };
        beside_industry();
        panel(tr("Train points"), "spawn", [&] { spawn_tab(); });
        beside_industry();
        panel(tr("Tapes"), "tapes", [&] { tapes_tab(); });
        panel(tr("Time and weather"), "clock", [&] { clock_tab(); });
        // OPENRTS_SERVER_TAB=power|mods|clock|spawn|tapes|industry|routes (automated captures): that panel
        // shown first (the line on the map; the mods' settings open; routes:<train's id>: it picked).
        static const std::string first_tab = [] {
            const char* tab = std::getenv("OPENRTS_SERVER_TAB");
            return std::string(tab ? tab : "");
        }();
        if (frames_ == 0 && first_tab == "power") show_power_ = true;
        if (frames_ == 0 && first_tab == "mods") mods_panel_.open_all_settings = true;
        if (frames_ == 1 && first_tab == "exits") show_tab("spawn");
        panel(tr("Power supply"), "power", [&] { power_tab(); });
        if (s_.route().network().retarders()) panel(tr("Track retarders"), "retarders", [&] { retarders_tab(); });
        panel(tr("Mods"), "mods", [&] { mods_tab(); });
        panel(tr("Log"), "log", [&] { log_tab(); });
        // The default layout's first tabs, chosen once the panels are in
        // their nodes' tab bars (a frame after the layout).
        if (tabs_pending_ > 0 && --tabs_pending_ == 0) {
            show_tab("trains");
            show_tab("log");
        }
        // OPENRTS_TEST_PLACE (automated captures; simulation::TestPlace): a
        // consist being placed there, put with "put".
        if (const char* text = frames_ == 1 ? std::getenv("OPENRTS_TEST_PLACE") : nullptr) {
            if (const auto test = simulation::read_test_place(text)) {
                start_placement(test->consist, {.node = test->node, .offset = test->offset, .forward = true}, true);
                if (!placing_.cars.empty()) map_.centre_on(placing_.cars.front().first, 1.0);
                placing_.own_cargo = test->cargo;
                if (test->put) finish_placement();
            }
        }
        if (frames_ == 1 && (first_tab == "power" || first_tab == "mods" || first_tab == "clock" || first_tab == "spawn" || first_tab == "tapes" || first_tab == "industry")) show_tab(first_tab);
        if (first_tab.rfind("routes", 0) == 0) {
            if (frames_ == 1) show_tab("routes");
            if (selected_train_ == 0 && first_tab.size() > 7) selected_train_ = static_cast<std::uint32_t>(std::atoi(first_tab.c_str() + 7));
        }
        const std::string map_name = std::string(tr("Map")) + "###map";
        if (ImGui::Begin(map_name.c_str(), nullptr, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoCollapse)) {
            map_layers_bar();
            draw_map();
        }
        ImGui::End();
        ++frames_;
        return running;
    }

    // The default layout: the trains' and the signalling panels as tabs on
    // the left (460 px, as the panel was), the rest as tabs under the map,
    // where their names fit; the map without a tab bar.
    void lay_out(const ImGuiID dock, const ImVec2 size) {
        ImGui::DockBuilderRemoveNode(dock);
        ImGui::DockBuilderAddNode(dock, ImGuiDockNodeFlags_DockSpace);
        ImGui::DockBuilderSetNodeSize(dock, size);
        ImGuiID left = 0;
        ImGuiID right = 0;
        ImGui::DockBuilderSplitNode(dock, ImGuiDir_Left, std::clamp(460.0f / std::max(1.0f, size.x), 0.2f, 0.8f), &left, &right);
        ImGuiID bottom = 0;
        ImGuiID map = 0;
        ImGui::DockBuilderSplitNode(right, ImGuiDir_Down, 0.32f, &bottom, &map);
        for (const char* id : {"trains", "routes", "signals", "players"}) ImGui::DockBuilderDockWindow(window_name(id).c_str(), left);
        for (const char* id : {"log", "clock", "industry", "spawn", "tapes", "power", "retarders", "mods"}) ImGui::DockBuilderDockWindow(window_name(id).c_str(), bottom);
        ImGui::DockBuilderDockWindow(window_name("map").c_str(), map);
        if (auto* node = ImGui::DockBuilderGetNode(map))
            node->LocalFlags |= ImGuiDockNodeFlags_NoTabBar | ImGuiDockNodeFlags_NoWindowMenuButton | ImGuiDockNodeFlags_NoCloseButton;
        ImGui::DockBuilderFinish(dock);
        tabs_pending_ = 2;
    }

    // A panel's window name as Begin gets it (its title is the language's).
    [[nodiscard]] static std::string window_name(const std::string& id) {
        const char* title = id == "trains"      ? tr("Trains")
                            : id == "routes"    ? tr("Station routes")
                            : id == "signals"   ? tr("Signals")
                            : id == "players"   ? tr("Players")
                            : id == "industry"  ? tr("Industry")
                            : id == "spawn"     ? tr("Train points")
                            : id == "tapes"     ? tr("Tapes")
                            : id == "clock"     ? tr("Time and weather")
                            : id == "power"     ? tr("Power supply")
                            : id == "retarders" ? tr("Track retarders")
                            : id == "mods"      ? tr("Mods")
                            : id == "log"       ? tr("Log")
                                                : tr("Map");
        return std::string(title) + "###" + id;
    }

    // A docked panel's tab chosen (focusing a docked window does not choose
    // its tab in ImGui 1.91).
    static void show_tab(const std::string& id) {
        ImGuiWindow* window = ImGui::FindWindowByName(window_name(id).c_str());
        if (window && window->DockNode && window->DockNode->TabBar) window->DockNode->TabBar->NextSelectedTabId = window->TabId;
    }

private:
    [[nodiscard]] static formats::RoutePosition origin_of(const simulation::TrackNetwork& network) {
        for (std::uint32_t n = 1; n < network.node_count(); ++n) {
            if (const auto at = network.point(n, 0.0)) return {.tile_x = at->tile_x, .tile_z = at->tile_z, .x = at->x, .y = at->y, .z = at->z};
        }
        return {};
    }

    // A signal object's first TDB item (what the game's signal commands take).
    [[nodiscard]] static ImU32 free_route_colour(const GameServer::RouteKind kind) {
        return kind == GameServer::RouteKind::shunting     ? IM_COL32(230, 230, 230, 220)
               : kind == GameServer::RouteKind::invitation ? IM_COL32(170, 190, 255, 220)
                                                           : IM_COL32(0, 190, 0, 200);
    }
    [[nodiscard]] std::string free_route_text(const GameServer::FreeRouteSummary& f) const {
        const char* kind = f.kind == GameServer::RouteKind::shunting     ? tr("shunting order")
                           : f.kind == GameServer::RouteKind::invitation ? tr("by the invitation signal")
                                                                         : tr("train order");
        return f.train ? trf("Route %s (%s), taken by train %u", f.label.c_str(), kind, f.train)
                       : trf("Route %s (%s), no train yet", f.label.c_str(), kind);
    }
    [[nodiscard]] std::optional<std::uint32_t> first_item(const std::uint32_t object) const {
        const auto* signals = s_.route().signals();
        if (!signals || object >= signals->objects().size() || signals->objects()[object].heads.empty()) return std::nullopt;
        return signals->heads()[signals->objects()[object].heads.front()].track_item;
    }

    void report(const bool ok, const std::string& what, const std::string& error) {
        set_status(ok ? what : tr("error: ") + error, !ok);
        log(status_);
    }

    // The line under the top bar: what was last done, for a few seconds
    // (an error longer).
    void set_status(std::string text, const bool error = false) {
        status_ = std::move(text);
        status_error_ = error;
        status_until_ = ImGui::GetTime() + (error ? 10.0 : 5.0);
    }

    void top_bar(bool& running) {
        auto& game = s_.game();
        ImGui::Text("%s", trf("Route %s, port %u", s_.route().folder().c_str(), static_cast<unsigned>(s_.port())).c_str());
        ImGui::SameLine();
        ImGui::TextDisabled("|");
        ImGui::SameLine();
        ImGui::Text("%s", trf("Time %s", clock_text(game.time_of_day()).c_str()).c_str());
        ImGui::SameLine();
        ImGui::SetNextItemWidth(70.0f);
        ImGui::InputText("##time", time_, sizeof time_);
        ImGui::SameLine();
        if (ImGui::Button(tr("Set the time"))) {
            if (const auto t = parse_time_of_day(time_)) {
                game.set_time(*t);
                report(true, trf("time set to %s", clock_text(*t).c_str()), {});
            } else {
                report(false, {}, tr("the time is HH:MM or HH:MM:SS"));
            }
        }
        ImGui::SameLine();
        bool paused = game.paused();
        if (ImGui::Checkbox(tr("Pause"), &paused)) game.set_paused(paused);
        // The weather while the game runs (openRTS's players and consoles):
        // one that stands, or openRTS's dynamic one.
        {
            auto weather = game.weather();
            ImGui::SameLine();
            const char* weathers[] = {tr("clear"), tr("snow"), tr("rain"), tr("thunderstorm")};
            int kind = weather.weather < 4 ? weather.weather : 0;
            ImGui::SetNextItemWidth(110.0f);
            ImGui::BeginDisabled(weather.dynamic != 0);
            if (ImGui::Combo("##weather", &kind, weathers, 4)) {
                weather.weather = static_cast<std::uint8_t>(kind);
                game.set_weather(weather);
            }
            ImGui::EndDisabled();
            ImGui::SameLine();
            bool dynamic = weather.dynamic != 0;
            if (ImGui::Checkbox(tr("Dynamic weather"), &dynamic)) {
                weather.dynamic = dynamic ? 1 : 0;
                game.set_weather(weather);
            }
            if (dynamic) {
                ImGui::SameLine();
                if (ImGui::SmallButton(tr("Another"))) {
                    weather.seed = weather.seed * 6364136223846793005ull + 1442695040888963407ull;
                    weather.clock = 0.0;
                    game.set_weather(weather);
                }
            }
        }
        ImGui::SameLine();
        bool admit = game.admits();
        if (ImGui::Checkbox(tr("Take new players"), &admit)) game.set_admit(admit);
        // The packet dump (packet_dump.hpp): every package, for taking a game
        // apart; its size while it writes.
        if (auto* dump = game.packet_dump()) {
            ImGui::SameLine();
            bool dumping = dump->active();
            if (ImGui::Checkbox(tr("Packet dump"), &dumping)) {
                std::string error;
                if (dumping) {
                    const bool ok = dump->start({}, error);
                    report(ok, trf("packet dump: writing %s", core::path_text(dump->file()).c_str()), error);
                } else {
                    const double mb = static_cast<double>(dump->bytes()) / (1024.0 * 1024.0);
                    dump->stop(tr("stopped in the window"));
                    report(true, trf("packet dump stopped: %s, %.1f MB, %llu packages", core::path_text(dump->file()).c_str(), mb,
                                     static_cast<unsigned long long>(dump->frames())),
                           {});
                }
            }
            if (dump->active()) {
                ImGui::SameLine();
                ImGui::TextDisabled("%s", trf("%.0f MB", static_cast<double>(dump->bytes()) / (1024.0 * 1024.0)).c_str());
            }
        }
        ImGui::SameLine();
        ImGui::TextDisabled("|");
        ImGui::SameLine();
        std::size_t playing = 0;
        for (const auto& user : game.users()) playing += user.connected ? 1 : 0;
        const auto places = s_.settings().max_players;
        ImGui::Text("%s", places > 0 ? trf("players: %zu of %u", playing, places).c_str() : trf("players: %zu", playing).c_str());
        ImGui::SameLine();
        ImGui::TextDisabled("|");
        ImGui::SameLine();
        ImGui::TextUnformatted(s_.settings().dispatcher_password.empty() ? tr("dispatcher: this computer only")
                                                                         : tr("dispatcher: from anywhere, by password"));
        // At the right edge, after the line's text; on a line of its own when
        // the window is too narrow for both (it overlapped the text). Before
        // it the panels' default layout (they dock where the operator puts
        // them).
        {
            const char* reset = tr("Default layout");
            const char* stop = tr("Stop the server");
            const float spacing = ImGui::GetStyle().ItemSpacing.x;
            const float width = ImGui::CalcTextSize(reset).x + ImGui::CalcTextSize(stop).x + ImGui::GetStyle().FramePadding.x * 4.0f + spacing;
            ImGui::SameLine();
            const float after = ImGui::GetCursorPosX();
            const float right = ImGui::GetWindowContentRegionMax().x - width;
            if (right >= after) ImGui::SetCursorPosX(right);
            else ImGui::NewLine();
            if (ImGui::Button(reset)) relayout_ = true;
        }
        {
            const char* stop = tr("Stop the server");
            const float width = ImGui::CalcTextSize(stop).x + ImGui::GetStyle().FramePadding.x * 2.0f;
            ImGui::SameLine();
            const float after = ImGui::GetCursorPosX();
            const float right = ImGui::GetWindowContentRegionMax().x - width;
            if (right >= after) ImGui::SetCursorPosX(right);
            else ImGui::NewLine();
            if (ImGui::Button(stop)) running = false;
        }
        // The line stays, empty when nothing is shown: the panels below keep their place.
        if (ImGui::GetTime() < status_until_) {
            ImGui::TextColored(status_error_ ? ImVec4(1.0f, 0.4f, 0.4f, 1.0f) : ImGui::GetStyleColorVec4(ImGuiCol_Text), "%s", status_.c_str());
        } else {
            ImGui::TextUnformatted("");
        }
        ImGui::Separator();
    }

    // ---- the map ----
    // What the map shows (the user 2026-12-19: the sidings' and the
    // platforms' bands hid the wire's colours): a button over it, the
    // layers' list under it; its label counts the hidden ones.
    void map_layers_bar() {
        const bool retarders = s_.route().network().retarders() != nullptr;
        bool* layers[] = {&map_.layers.signals,       &map_.layers.signal_names, &map_.layers.platforms, &map_.layers.sidings,
                          &map_.layers.station_names, &show_routes_,             &show_power_,           &map_.layers.retarders};
        const char* names[] = {tr("Signals"), tr("Signal names"), tr("Platforms"),     tr("Sidings"),
                               tr("Stations"), tr("Station routes"), tr("Electrification"), tr("Track retarders")};
        const std::size_t count = retarders ? std::size(layers) : std::size(layers) - 1;
        int hidden = 0;
        for (std::size_t i = 0; i < count; ++i) hidden += *layers[i] ? 0 : 1;
        const std::string label = (hidden > 0 ? trf("Map layers (hidden: %d)", hidden) : std::string(tr("Map layers"))) + "###map_layers";
        if (ImGui::SmallButton(label.c_str())) ImGui::OpenPopup("##map_layers_list");
        if (ImGui::BeginPopup("##map_layers_list")) {
            for (std::size_t i = 0; i < count; ++i) ImGui::Checkbox(names[i], layers[i]);
            ImGui::Separator();
            ImGui::Checkbox(tr("Junction numbers"), &map_.layers.junction_ids);
            ImGui::Checkbox(tr("Signal names on white plates"), &map_.layers.signal_name_plates);
            ImGui::EndPopup();
        }
    }

    void draw_map() {
        auto& game = s_.game();
        auto& route = s_.route();
        map_.trains.clear();
        map_.lines.clear();
        map_.marks.clear();
        map_.selected_train = selected_train_;
        // The line (the Power supply tab's "on the map"): each stretch in
        // its supply type's colour (the .electrotype's), dead wire grey;
        // track without wire as it is. Read again every second (a section
        // switched here or at the console).
        if (const auto* electro = game.electrification(); show_power_ && electro) {
            const auto& network = route.network();
            if (ImGui::GetTime() - power_built_at_ >= 1.0 || power_stretches_.size() != network.node_count()) {
                power_built_at_ = ImGui::GetTime();
                power_stretches_.assign(network.node_count(), {});
                for (std::uint32_t n = 1; n < network.node_count(); ++n) {
                    const auto* node = network.node(n);
                    if (node && node->kind == formats::TrackNodeKind::vector) power_stretches_[n] = electro->stretches(n);
                }
            }
            for (std::uint32_t n = 1; n < power_stretches_.size(); ++n) {
                for (const auto& piece : power_stretches_[n]) {
                    if (piece.state == simulation::LineState::no_wire) continue;
                    // The current it carries: a piece a route switched its
                    // own (2026-12-21), a little wider; the section's else.
                    ImU32 colour = IM_COL32(150, 150, 150, 255);
                    if (piece.state == simulation::LineState::live && piece.type) {
                        const auto c = piece.type->colour;
                        colour = IM_COL32((c >> 16) & 0xff, (c >> 8) & 0xff, c & 0xff, 255);
                    }
                    map_.lines.push_back({.points = map_.along(n, piece.from, piece.to), .colour = colour, .width = piece.own ? 4.5f : 3.0f});
                }
            }
        }
        // The segments' ways: waiting grey, set green, the train on it dark green.
        const auto& station_routes = route.station_routes();
        for (const auto& segment : show_routes_ ? game.segments() : decltype(game.segments()){}) {
            const auto index = station_routes.route_index(segment.route);
            if (!index) continue;
            const auto* path = station_routes.path_of(station_routes.routes()[*index], segment.reverse);
            const auto& leg = path ? (segment.reverse ? path->backward : path->forward) : std::nullopt;
            if (!leg) continue;
            const ImU32 colour = segment.state == 0 ? IM_COL32(120, 120, 120, 200)
                               : segment.state == 3 ? IM_COL32(0, 120, 0, 220)
                                                    : IM_COL32(0, 200, 60, 200);
            map_.lines.push_back({.points = map_.along(*leg, 0.0, leg->length()), .colour = colour, .width = 6.0f, .over = true});
        }
        // The routes by signals waiting for their junctions (orange).
        for (const auto& w : game.waiting_routes())
            if (show_routes_) map_.lines.push_back({.points = map_.along(w.leg, 0.0, w.leg.length()), .colour = IM_COL32(255, 140, 0, 210), .width = 5.0f, .over = true});
        // The routes given up as their train approached, their junctions
        // still held (red).
        for (const auto& r : game.releasing_routes())
            if (show_routes_) map_.lines.push_back({.points = map_.along(r.leg, r.from, r.to), .colour = IM_COL32(230, 60, 50, 220), .width = 5.0f, .over = true});
        // The routes without a train (2026-12-03): green as a train's, white
        // a shunting one, pale blue by the invitation signal.
        for (const auto& f : game.free_routes())
            if (show_routes_) map_.lines.push_back({.points = map_.along(f.leg, f.from, f.leg.length()), .colour = free_route_colour(f.kind), .width = 5.0f, .over = true});
        for (const auto& t : game.trains()) {
            if (const auto leg = show_routes_ ? game.route_leg(t.id) : std::nullopt) {
                map_.lines.push_back({.points = map_.along(*leg, 0.0, leg->length()), .colour = IM_COL32(0, 190, 0, 160), .width = 4.0f, .over = true});
            }
            const auto cars = game.train_cars(t.id);
            if (cars.empty()) continue;
            // The first train on the track brings the map to it once.
            if (!seen_train_) {
                seen_train_ = true;
                map_.centre_on(cars.front().front, 1.0);
            }
            trackmap::MapTrain train{.id = t.id, .rear_first = t.rear_first};
            train.colour = t.kind == kind_player    ? IM_COL32(200, 30, 200, 255)
                         : t.kind == kind_traffic   ? IM_COL32(40, 60, 220, 255)
                         : t.kind == kind_static    ? IM_COL32(140, 120, 20, 255)
                                                    : IM_COL32(120, 120, 120, 255);
            for (const auto& car : cars) train.cars.emplace_back(car.front, car.rear);
            if (t.engines.size() == cars.size()) train.engines = t.engines;
            // Its label by the car its driver sits in (2026-12-20: at its
            // first car's end whatever its head).
            if (const auto head = game.head_of(t.id); head && head->cab_car < cars.size()) train.label_car = head->cab_car;
            // Its number and name, as the players' and dispatchers' maps
            // show them (testers 2026-12-13: the server's map had the
            // number alone), then its owners.
            train.label = t.number ? "№" + std::to_string(t.number) : std::string();
            if (const auto name = net::to_utf8(game.names(t.id).first); !name.empty()) train.label += (train.label.empty() ? "" : " ") + name;
            if (!t.owner.empty()) train.label += ' ' + t.owner;
            for (const auto& o : t.owners) train.label += '+' + o;
            train.label += ' ' + trf("%.0f km/h", std::abs(t.speed) * 3.6);
            map_.trains.push_back(std::move(train));
        }
        route_lines();
        if (placing_.active) placement_bar();
        if (routing_.active) {
            refresh_routing();
            if (routing_.preview.ok)
                map_.lines.push_back({.points = map_.along(routing_.preview.leg, 0.0, routing_.preview.leg.length()),
                                      .colour = routing_.request.shunting     ? IM_COL32(230, 230, 230, 230)
                                              : routing_.request.invitation ? IM_COL32(170, 190, 255, 230)
                                                                            : IM_COL32(0, 120, 255, 220),
                                      .width = 7.0f, .over = true});
        }
        map_.overlay = [this](ImDrawList* draw) {
            draw_route_marks(draw);
            draw_spawn_points(draw);
            draw_exits(draw);
            if (placing_.active) draw_placement(draw);
            if (routing_.active) draw_routing(draw);
        };
        const bool menu_open = ImGui::IsPopupOpen("map_menu");
        map_.retarders_editable = !placing_.active && !routing_.active;
        const auto frame = map_.draw(route.signals(), menu_open);
        map_.overlay = nullptr;
        if (frame.retarder) set_retarder(frame.retarder->retarder, frame.retarder->point, frame.retarder->setting, frame.retarder->done);
        if (placing_.active) {
            // The consist being placed: drag a car along the track; a click
            // on another track moves its front there.
            const auto& io = ImGui::GetIO();
            if (frame.left_click) {
                placing_.grabbed = placement_car_at(frame.mouse);
                if (placing_.grabbed < 0) {
                    if (const auto where = map_.nearest_track(frame.mouse, 14.0)) move_placement(*where);
                }
            }
            if (placing_.grabbed >= 0) {
                if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                    placing_.grabbed = -1;
                } else if (!placing_.cars.empty() && (io.MouseDelta.x != 0.0f || io.MouseDelta.y != 0.0f)) {
                    // Along the grabbed car on the screen, its front the positive way.
                    const auto index = (std::min)(static_cast<std::size_t>(placing_.grabbed), placing_.cars.size() - 1);
                    const auto a = map_.screen(placing_.cars[index].first), b = map_.screen(placing_.cars[index].second);
                    const double dx = a.x - b.x, dy = a.y - b.y;
                    const double span = std::hypot(dx, dy);
                    if (span > 1e-6) slide_placement((io.MouseDelta.x * dx + io.MouseDelta.y * dy) / span / map_.scale());
                }
            }
            if (!io.WantTextInput && !menu_open) {
                const double step = io.KeyShift ? 10.0 : 1.0;
                if (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false)) finish_placement();
                else if (ImGui::IsKeyPressed(ImGuiKey_Space, false)) turn_placement();
                else if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) cancel_placement();
                else if (ImGui::IsKeyPressed(ImGuiKey_RightArrow)) slide_placement(step);
                else if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow)) slide_placement(-step);
            }
        } else if (routing_.active) {
            const auto& io = ImGui::GetIO();
            if (!io.WantTextInput && !menu_open && ImGui::IsKeyPressed(ImGuiKey_Escape, false)) routing_.active = false;
        } else if (const auto point = frame.left_click ? spawn_point_at(frame.mouse) : 0u; point != 0) {
            selected_point_ = point;
            show_tab("spawn");
        } else if (const auto exit = frame.left_click ? exit_at(frame.mouse) : 0u; exit != 0) {
            selected_exit_ = exit;
            show_tab("spawn");
        } else if (frame.left_click && frame.left_click->kind == trackmap::PickKind::train) {
            selected_train_ = static_cast<std::uint32_t>(frame.left_click->train);
        }
        if (frame.right_click) {
            menu_ = *frame.right_click;
            menu_point_ = routing_.active || placing_.active ? 0u : spawn_point_at(frame.mouse);
            menu_exit_ = routing_.active || placing_.active || menu_point_ != 0 ? 0u : exit_at(frame.mouse);
            std::memset(menu_filter_, 0, sizeof menu_filter_);
            ImGui::OpenPopup("map_menu");
        }
        shown_signal();
        map_menu();
    }

    // OPENRTS_SERVER_SIGNAL=<item of the track database> (automated captures): that signal's menu open on the map,
    // its "Why so?" unfolded.
    void shown_signal() {
        static const char* const given = std::getenv("OPENRTS_SERVER_SIGNAL");
        const auto* signals = given ? s_.route().signals() : nullptr;
        if (!signals || frames_ < 3) return;
        const auto item = static_cast<std::uint32_t>(std::strtoul(given, nullptr, 10));
        const auto head = std::find_if(signals->heads().begin(), signals->heads().end(), [&](const auto& h) { return h.track_item == item && h.placed; });
        if (head == signals->heads().end()) return;
        if (!ImGui::IsPopupOpen("map_menu")) {
            if (const auto at = s_.route().network().point(head->node, head->offset)) map_.centre_on(*at, 1.0);
            menu_ = {.kind = trackmap::PickKind::signal, .signal = head->object};
            menu_point_ = menu_exit_ = 0;
            ImGui::OpenPopup("map_menu");
        }
        why_shown_ = true;
        ImGui::SetNextWindowPos({ImGui::GetIO().DisplaySize.x * 0.3f, ImGui::GetIO().DisplaySize.y * 0.25f});
    }

    // ---- placing a consist: seen on the map first, put when confirmed ----
    void start_placement(const std::string& consist, simulation::TrackLocation where, const bool exact) {
        auto made = s_.route().consist(consist, 0);
        if (!made.ok()) {
            report(false, {}, made.error.empty() ? "consist " + consist + " has no cars" : made.error);
            return;
        }
        Placement p;
        p.active = true;
        p.consist = consist;
        for (std::size_t i = 0; i < made.cars.size(); ++i) {
            const double length = made.cars[i].definition ? made.cars[i].definition->length : 0.0;
            p.fronts.push_back(p.length);
            p.lengths.push_back(length);
            p.engines.push_back(i < made.records.size() && made.records[i].kind != 0);
            p.length += length;
        }
        p.own_kinds = s_.route().own_cargo_kinds(made);
        placing_ = std::move(p);
        // The front where it was asked, the cars behind it: exactly so at a
        // path's start, else whichever way they fit, along the node first.
        if (exact) {
            placing_.head = where;
            lay_placement();
        } else {
            for (const bool forward : {true, false}) {
                where.forward = forward;
                placing_.head = where;
                lay_placement();
                if (placing_.fits) break;
            }
            if (!placing_.fits) {
                where.forward = true;
                placing_.head = where;
                lay_placement();
            }
        }
        if (!placing_.cars.empty()) map_.centre_on(placing_.cars.front().first);
        seen_train_ = true; // the map stays on it, not on the first train
        set_status(trf("placing %s: check where it stands, then put it", consist.c_str()));
    }

    // The train menu's "Move it": the preview from the train's cars, its
    // front where the train's is; put, the server puts the train again there.
    void start_moving(const std::uint32_t id) {
        const auto standing = s_.game().standing_trains();
        const auto it = std::find_if(standing.begin(), standing.end(), [&](const StandingTrain& t) { return t.id == id; });
        if (it == standing.end() || it->cars.empty()) {
            report(false, {}, trf("train %u is not on the track", id));
            return;
        }
        Placement p;
        p.active = true;
        p.moving = id;
        p.consist = trf("train %u (№%u)", id, it->number);
        for (const auto& car : it->cars) {
            p.fronts.push_back(p.length);
            p.lengths.push_back(car.length);
            p.engines.push_back(car.kind != 0);
            p.length += car.length;
        }
        p.head = {it->node, it->offset, it->forward};
        placing_ = std::move(p);
        lay_placement();
        set_status(trf("moving %s: drag it along the track, click another track to move it there", placing_.consist.c_str()));
    }

    void lay_placement() {
        auto& p = placing_;
        auto& network = s_.route().network();
        p.cars.clear();
        p.fits = true;
        p.overlaps.clear();
        for (std::size_t i = 0; i < p.lengths.size(); ++i) {
            simulation::TrackTraveller front(network, p.head.node, p.head.offset, p.head.forward);
            const auto to_front = front.move(-p.fronts[i]);
            simulation::TrackTraveller rear = front;
            const auto to_rear = rear.move(-p.lengths[i]);
            if (!to_front.ok() || !to_rear.ok()) {
                p.fits = false;
                if (to_front.ok()) p.cars.emplace_back(front.pose(), rear.pose());
                break;
            }
            p.cars.emplace_back(front.pose(), rear.pose());
        }
        // Another train in the way: a car end or middle of the consist within
        // 1.6 m of one of its cars (tracks lie 4 m and more apart). The
        // server decides when it is put.
        double t = 0.0;
        for (const auto& train : s_.game().trains()) {
            if (train.id == p.moving) continue;
            for (const auto& car : s_.game().train_cars(train.id)) {
                const double ax = map_.world_x(car.front), az = map_.world_z(car.front);
                const double bx = map_.world_x(car.rear), bz = map_.world_z(car.rear);
                for (const auto& [front, rear] : p.cars) {
                    const double fx = map_.world_x(front), fz = map_.world_z(front), rx = map_.world_x(rear), rz = map_.world_z(rear);
                    const double points[3][2] = {{fx, fz}, {(fx + rx) * 0.5, (fz + rz) * 0.5}, {rx, rz}};
                    for (const auto& point : points) {
                        if (segment_distance(point[0], point[1], ax, az, bx, bz, t) < 1.6) {
                            p.overlaps = trf("train %u", train.number);
                            return;
                        }
                    }
                }
            }
        }
    }

    void slide_placement(const double metres) {
        if (!placing_.active || metres == 0.0) return;
        const auto previous = placing_.head;
        const bool fitted = placing_.fits;
        simulation::TrackTraveller head(s_.route().network(), previous.node, previous.offset, previous.forward);
        head.move(metres);
        placing_.head = {head.node(), head.offset(), head.forward()};
        lay_placement();
        if (fitted && !placing_.fits) {
            // The front ran off the track or the rear would: it stays.
            placing_.head = previous;
            lay_placement();
        }
    }

    void move_placement(simulation::TrackLocation where) {
        if (!placing_.active) return;
        // Facing the way it faced on the screen as far as the new track allows.
        auto& network = s_.route().network();
        simulation::TrackTraveller old(network, placing_.head.node, placing_.head.offset, placing_.head.forward);
        const float facing = old.pose().heading;
        simulation::TrackTraveller along(network, where.node, where.offset, true);
        where.forward = std::cos(along.pose().heading - facing) >= 0.0f;
        placing_.head = where;
        lay_placement();
    }

    void turn_placement() {
        if (!placing_.active) return;
        simulation::TrackTraveller tail(s_.route().network(), placing_.head.node, placing_.head.offset, placing_.head.forward);
        if (!tail.move(-placing_.length).ok()) {
            report(false, {}, tr("turning needs the whole consist on the track"));
            return;
        }
        tail.reverse();
        placing_.head = {tail.node(), tail.offset(), tail.forward()};
        lay_placement();
    }

    void cancel_placement() {
        placing_ = {};
        set_status(tr("placing dropped"));
    }

    void finish_placement() {
        if (!placing_.active) return;
        if (!placing_.fits) {
            report(false, {}, tr("does not fit: not enough track"));
            return;
        }
        auto& game = s_.game();
        std::string error;
        if (placing_.moving != 0) {
            std::uint32_t placed = 0;
            const auto answer = replace_train(game, s_.route(), placing_.moving, placing_.head, std::nullopt, &placed);
            const bool ok = !is_error_answer(answer);
            report(ok, answer, answer);
            if (placed) selected_train_ = placed;
            if (ok) placing_ = {};
            return;
        }
        const auto number = new_number_[0] ? static_cast<std::uint32_t>(std::strtoul(new_number_, nullptr, 10)) : game.free_number();
        auto made = train_at(s_.route(), placing_.consist, placing_.head, number, error);
        if (made) {
            static constexpr std::uint16_t kinds[] = {kind_static, kind_player, 3, kind_traffic}; // STATIC, PLAYER, LOOSE, TRAFFIC
            s_.route().name_own_cargo(made->cars, made->records, made->cargo, placing_.own_cargo, number);
            made->name = net::from_utf8(new_name_);
            made->kind = kinds[std::clamp(new_kind_, 0, 3)];
            made->state = static_cast<std::uint8_t>(std::clamp(new_state_, 0, 2));
            // Chocks under its head and tail (the records' 0x100 / 0x200).
            if (!made->records.empty()) {
                if (new_chocks_ & 1) made->records.front().flags |= 0x100u;
                if (new_chocks_ & 2) made->records.back().flags |= 0x200u;
            }
        }
        const auto id = made ? game.add_train(std::move(*made), error) : std::nullopt;
        if (id) new_number_[0] = 0;
        report(id.has_value(), trf("train %u (№%u) placed", id.value_or(0), number), error);
        if (!id) return;
        selected_train_ = *id;
        placing_ = {};
    }

    // The car of the consist being placed under the mouse, -1 none.
    [[nodiscard]] int placement_car_at(const ImVec2 mouse) const {
        const double reach = (std::max)(8.0, map_.scale() * 3.2 * 0.5 + 4.0);
        double best = reach, t = 0.0;
        int found = -1;
        for (std::size_t i = 0; i < placing_.cars.size(); ++i) {
            const auto a = map_.screen(placing_.cars[i].first), b = map_.screen(placing_.cars[i].second);
            const double d = segment_distance(mouse.x, mouse.y, a.x, a.y, b.x, b.y, t);
            if (d < best) {
                best = d;
                found = static_cast<int>(i);
            }
        }
        return found;
    }

    // Over the map while placing: what it is, whether it fits, the buttons.
    void placement_bar() {
        const bool trouble = !placing_.fits || !placing_.overlaps.empty();
        ImGui::TextUnformatted(trf("Placing %s: %zu cars, %.0f m", placing_.consist.c_str(), placing_.lengths.size(), placing_.length).c_str());
        if (!placing_.fits) {
            ImGui::SameLine();
            ImGui::TextColored(ImVec4(1.0f, 0.35f, 0.35f, 1.0f), "%s", tr("does not fit: not enough track"));
        } else if (!placing_.overlaps.empty()) {
            ImGui::SameLine();
            ImGui::TextColored(ImVec4(1.0f, 0.35f, 0.35f, 1.0f), "%s", trf("runs into %s", placing_.overlaps.c_str()).c_str());
        }
        ImGui::BeginDisabled(!placing_.fits);
        if (ImGui::Button(tr("Put it here (Enter)"))) finish_placement();
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button(tr("Turn it around (Space)"))) turn_placement();
        ImGui::SameLine();
        if (ImGui::Button(tr("Cancel (Esc)"))) cancel_placement();
        // Which cargo its loaded cars have (docs/cargo.md): one for all that
        // take such a kind, or a mix, and on how many of them.
        if (!placing_.own_kinds.empty()) {
            auto& own = placing_.own_cargo;
            const auto name = [&](const std::uint16_t code) {
                for (const auto* kind : placing_.own_kinds)
                    if (kind->code == code) return s_.game().cargo_name(kind->id);
                return std::string(tr("not named"));
            };
            const auto chosen = own.mixed ? std::string(tr("a mix")) : name(own.kind);
            // Beside the buttons, or under them in a narrow window.
            ImGui::SameLine();
            if (ImGui::GetContentRegionAvail().x < 330.0f + 60.0f + ImGui::CalcTextSize(tr("cars")).x + 2.0f * ImGui::GetStyle().ItemSpacing.x) ImGui::NewLine();
            ImGui::SetNextItemWidth(330.0f);
            if (ImGui::BeginCombo("##own_cargo", trf("cars' cargo: %s", chosen.c_str()).c_str())) {
                if (ImGui::Selectable(tr("not named"), !own.named())) own = {.cars = own.cars};
                if (ImGui::Selectable(tr("a mix"), own.mixed)) own = {.mixed = true, .cars = own.cars};
                for (const auto* kind : placing_.own_kinds)
                    if (ImGui::Selectable((name(kind->code) + "##own" + std::to_string(kind->code)).c_str(), !own.mixed && own.kind == kind->code))
                        own = {.kind = kind->code, .cars = own.cars};
                ImGui::EndCombo();
            }
            char cars[8]{};
            if (own.cars) std::snprintf(cars, sizeof cars, "%u", static_cast<unsigned>(own.cars));
            ImGui::SameLine();
            ImGui::BeginDisabled(!own.named());
            ImGui::SetNextItemWidth(60.0f);
            if (ImGui::InputTextWithHint((std::string(tr("cars")) + "##own_cars").c_str(), tr("all"), cars, sizeof cars, ImGuiInputTextFlags_CharsDecimal))
                own.cars = static_cast<std::uint32_t>(std::clamp(std::atoi(cars), 0, 9999));
            ImGui::EndDisabled();
        }
        ImGui::TextDisabled("%s", tr("drag it along the track; a click on another track moves it there; Left / Right: 1 m, with Shift 10 m"));
        (void)trouble;
    }

    // The consist being placed: outlined cars, the front one orange with an
    // arrow the way it faces; a red outline where it does not fit or runs
    // into a train.
    void draw_placement(ImDrawList* draw) const {
        if (placing_.cars.empty()) return;
        const float width = std::clamp(static_cast<float>(map_.scale() * 3.2), 5.0f, 14.0f);
        const bool trouble = !placing_.fits || !placing_.overlaps.empty();
        const ImU32 outline = trouble ? IM_COL32(220, 0, 0, 255) : IM_COL32(20, 20, 20, 255);
        for (std::size_t i = 0; i < placing_.cars.size(); ++i) {
            auto a = map_.screen(placing_.cars[i].first), b = map_.screen(placing_.cars[i].second);
            const float dx = b.x - a.x, dy = b.y - a.y;
            const float span = std::sqrt(dx * dx + dy * dy);
            if (span > 8.0f) {
                const float gap = 1.5f / span;
                a = ImVec2(a.x + dx * gap, a.y + dy * gap);
                b = ImVec2(b.x - dx * gap, b.y - dy * gap);
            }
            const ImU32 fill = i == 0 ? IM_COL32(255, 120, 0, 255) : placing_.engines[i] ? IM_COL32(255, 200, 120, 235) : IM_COL32(250, 250, 250, 235);
            draw->AddLine(a, b, outline, width + 3.0f);
            draw->AddLine(a, b, fill, width);
        }
        const auto front = map_.screen(placing_.cars.front().first);
        auto rear = map_.screen(placing_.cars.front().second);
        if (std::hypot(front.x - rear.x, front.y - rear.y) < 3.0f) rear = map_.screen(placing_.cars.back().second);
        trackmap::draw_direction_arrow(draw, front, rear, IM_COL32(255, 120, 0, 255), outline, std::clamp(width * 2.2f, 18.0f, 30.0f));
        draw->AddText(ImVec2(front.x + 10.0f, front.y + 8.0f), trouble ? IM_COL32(200, 0, 0, 255) : IM_COL32(0, 0, 0, 255), placing_.consist.c_str());
    }

    // Why a signal shows that, in its menu (signalling/explain.hpp): the interlocking's conditions where one runs on
    // the route, and what is known of what the route's own script went by.
    void why_menu(const std::uint32_t item) {
        auto* signals = s_.route().signals();
        const auto script = signals ? server::script_why(*signals, item) : std::nullopt;
        auto* host = s_.signalling_route();
        const auto native = host ? host->map_why(item) : std::nullopt;
        if (why_shown_) ImGui::OpenPopup(tr("Why so?"));
        if (!ImGui::BeginMenu(tr("Why so?"), script || native)) return;
        const auto show = [](const std::string& summary, const std::vector<signalling::WhyLine>& lines) {
            using signalling::Verdict;
            const float width = 34.0f * ImGui::GetFontSize();
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width);
            ImGui::TextUnformatted(summary.c_str());
            for (const auto& l : lines) {
                const float from = ImGui::GetCursorPosX();
                const auto colour = l.verdict == Verdict::met ? ImVec4(0.32f, 0.79f, 0.46f, 1.0f) : l.verdict == Verdict::unmet ? ImVec4(0.94f, 0.36f, 0.32f, 1.0f) : ImVec4(0.92f, 0.73f, 0.30f, 1.0f);
                if (l.verdict != Verdict::note) ImGui::TextColored(colour, "%s", l.verdict == Verdict::met ? "+" : l.verdict == Verdict::unmet ? "−" : "?");
                else ImGui::TextUnformatted(" ");
                ImGui::SameLine(from + 1.2f * ImGui::GetFontSize());
                ImGui::TextUnformatted((std::string(signalling::part_text(l.part)) + ": " + l.text).c_str());
            }
            ImGui::PopTextWrapPos();
        };
        if (native) {
            ImGui::TextDisabled("%s", tr("Interlocking"));
            show(native->summary, native->lines);
        }
        if (native && script) ImGui::Separator();
        if (script) show(script->summary, script->lines);
        ImGui::EndMenu();
    }

    // The consists to put at a place, in the map's menu: the one picked in
    // "Поезда" first, then any found by part of its name.
    void consist_menu(const simulation::TrackLocation& location) {
        if (consist_ >= 0 && consist_ < static_cast<int>(consists_.size())) {
            const auto& picked = consists_[static_cast<std::size_t>(consist_)];
            if (ImGui::MenuItem(trf("%s (picked in Trains)", picked.c_str()).c_str())) start_placement(picked, location, false);
            ImGui::Separator();
        }
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        ImGui::SetNextItemWidth(320.0f);
        ImGui::InputTextWithHint("##menu_filter", tr("consist: part of its name"), menu_filter_, sizeof menu_filter_);
        const auto filter = ui::search_form(menu_filter_);
        std::vector<std::size_t> found;
        for (std::size_t i = 0; i < consists_.size(); ++i) {
            if (filter.empty() || ui::search_form(consists_[i]).find(filter) != std::string::npos) found.push_back(i);
        }
        ImGui::BeginChild("menu_consists", ImVec2(320.0f, 280.0f), ImGuiChildFlags_Borders);
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(found.size()));
        while (clipper.Step()) {
            for (int k = clipper.DisplayStart; k < clipper.DisplayEnd; ++k) {
                const auto& name = consists_[found[static_cast<std::size_t>(k)]];
                if (ImGui::Selectable(name.c_str())) {
                    start_placement(name, location, false);
                    ImGui::CloseCurrentPopup();
                }
            }
        }
        ImGui::EndChild();
    }

    // ---- setting a route on the map ----
    void start_routing(const std::uint32_t train, const bool edit) {
        routing_ = {};
        routing_.active = true;
        routing_.train = train;
        selected_train_ = train;
        if (edit) {
            if (const auto request = s_.game().route_request(train)) routing_.request = *request;
        }
    }
    // A route without a train from a signal (2026-12-03): its first
    // placed head, facing the way it protects.
    // Its kind from the start (the signal's menu's "Open for a train
    // route...", "...shunting route...", "...by the invitation signal..."):
    // `shunting`, `invitation`, else a train route; the banner's radio
    // buttons change it.
    void start_free_routing(const std::uint32_t object, const std::string& name, const bool shunting = false, const bool invitation = false) {
        const auto* signals = s_.route().signals();
        if (!signals || object >= signals->objects().size()) return;
        for (const auto h : signals->objects()[object].heads) {
            const auto& head = signals->heads()[h];
            if (!head.placed) continue;
            routing_ = {};
            routing_.active = true;
            routing_.train = 0;
            routing_.from_name = name.empty() ? trf("signal %u", head.track_item) : name;
            routing_.request.from = simulation::TrackLocation{head.node, head.offset, head.forward};
            routing_.request.shunting = shunting;
            routing_.request.invitation = invitation && !shunting;
            return;
        }
    }
    void refresh_routing() {
        const double now = ImGui::GetTime();
        if (!routing_.dirty && now - routing_.at < 1.0) return;
        routing_.preview = s_.game().preview_route(routing_.train, routing_.request);
        routing_.dirty = false;
        routing_.at = now;
    }
    void confirm_routing() {
        std::string result;
        // The way shown is the way set, or nothing ("the way changed").
        const auto* shown = routing_.preview.ok ? &routing_.preview.leg : nullptr;
        const GameServer::RouteOrigin origin(s_.game(), tr("the server's map"));
        const bool ok = routing_.train == 0 ? s_.game().set_free_route(routing_.request, result, shown).has_value()
                                            : s_.game().set_requested_route(routing_.train, routing_.request, result, shown);
        report(ok, result, result);
        if (ok) routing_.active = false;
        else routing_.dirty = true; // the way as it is now, at once
    }
    // Over the greyed panel: what is asked, the way's state, the actions.
    void routing_banner() {
        auto& r = routing_;
        const bool free = r.train == 0;
        ImGui::TextColored(ImVec4(1.0f, 0.65f, 0.1f, 1.0f), "%s",
                           (free ? trf("Setting a route from signal %s (no train: the first train onto it takes it)", r.from_name.c_str())
                                 : trf("Setting a route for train %u", r.train))
                               .c_str());
        ImGui::TextWrapped("%s", tr("Right-click the track: the end, then points to pass; a junction: the branch to take; anywhere: confirm."));
        ImGui::TextUnformatted(trf("End: %s, points to pass: %zu, junctions chosen: %zu, from: %s", r.request.end ? tr("set") : tr("none"),
                                   r.request.via.size(), r.request.branches.size(),
                                   free ? r.from_name.c_str() : r.request.rear_first ? tr("the rear") : tr("the head"))
                                   .c_str());
        refresh_routing();
        if (r.preview.ok) {
            ImGui::TextUnformatted(trf("The way: %.0f m, %zu junctions", r.preview.leg.length(), r.preview.leg.junctions.size()).c_str());
            if (!r.preview.warning.empty()) ImGui::TextColored(ImVec4(1.0f, 0.65f, 0.1f, 1.0f), "%s", r.preview.warning.c_str());
        } else if (r.request.end) {
            ImGui::TextColored(ImVec4(1.0f, 0.35f, 0.3f, 1.0f), "%s", r.preview.error.c_str());
        }
        // Its kind first: the way shown is the kind's (2026-12-03: a train
        // route is refused onto an occupied track, a shunting order or a
        // reception by the invitation signal stops 5 m short of the cars).
        const auto kind = [&](const char* label, const bool shunting, const bool invitation) {
            if (ImGui::RadioButton(label, r.request.shunting == shunting && r.request.invitation == invitation)) {
                r.request.shunting = shunting;
                r.request.invitation = invitation;
                r.dirty = true;
            }
        };
        kind(tr("Train order"), false, false);
        ImGui::SameLine();
        kind(tr("Shunting order"), true, false);
        ImGui::SameLine();
        kind(tr("By the invitation signal"), false, true);
        if (!free) {
            if (ImGui::Button(tr("Turn the direction"))) {
                r.request.rear_first = !r.request.rear_first;
                r.dirty = true;
            }
            ImGui::SameLine();
        }
        ImGui::BeginDisabled(!r.preview.ok);
        if (ImGui::Button(r.request.shunting ? tr("Set the shunting order") : r.request.invitation ? tr("Set the reception by the invitation signal")
                                                                                                : tr("Set the train order")))
            confirm_routing();
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button(tr("Cancel"))) r.active = false;
        ImGui::Separator();
    }
    // The map's menu while a route is set: the end, points to pass, a
    // junction's branch, confirming.
    void routing_menu() {
        auto& r = routing_;
        auto& network = s_.route().network();
        ImGui::TextDisabled("%s", (r.train == 0 ? trf("Route from signal %s (no train)", r.from_name.c_str()) : trf("Route for train %u", r.train)).c_str());
        if (menu_.kind == trackmap::PickKind::track) {
            const auto at = menu_.location;
            if (!r.request.end) {
                if (ImGui::MenuItem(tr("The route's end here"))) {
                    r.request.end = at;
                    r.dirty = true;
                }
            } else {
                if (ImGui::MenuItem(tr("A point to pass here"))) {
                    r.request.via.push_back(at);
                    r.dirty = true;
                }
                if (ImGui::MenuItem(tr("Move the end here"))) {
                    r.request.end = at;
                    r.dirty = true;
                }
            }
        } else if (menu_.kind == trackmap::PickKind::junction) {
            const auto node = menu_.junction;
            const auto* info = network.node(node);
            const auto chosen = r.request.branches.find(node);
            for (std::uint32_t b = 0; info && b < info->branch_count(); ++b) {
                if (ImGui::MenuItem(trf("Take branch %u", b).c_str(), nullptr, chosen != r.request.branches.end() && chosen->second == b)) {
                    r.request.branches[node] = b;
                    r.dirty = true;
                }
            }
            if (chosen != r.request.branches.end() && ImGui::MenuItem(tr("Any branch (the shortest way)"))) {
                r.request.branches.erase(node);
                r.dirty = true;
            }
        }
        ImGui::Separator();
        // The last one marked, by its number on the map.
        if (!r.request.via.empty() &&
            ImGui::MenuItem(trf("Remove the point to pass %zu", simulation::passing_numbers(r.preview.leg, r.request.via).back()).c_str())) {
            r.request.via.pop_back();
            r.dirty = true;
        }
        if (r.train != 0 && ImGui::MenuItem(tr("Turn the direction"))) {
            r.request.rear_first = !r.request.rear_first;
            r.dirty = true;
        }
        // Its kind (the way shown is the kind's), then confirm.
        const auto kind = [&](const char* label, const bool shunting, const bool invitation) {
            if (ImGui::MenuItem(label, nullptr, r.request.shunting == shunting && r.request.invitation == invitation)) {
                r.request.shunting = shunting;
                r.request.invitation = invitation;
                r.dirty = true;
            }
        };
        kind(tr("Train order"), false, false);
        kind(tr("Shunting order"), true, false);
        kind(tr("By the invitation signal"), false, true);
        refresh_routing();
        if (ImGui::MenuItem(r.request.shunting ? tr("Set the shunting order") : r.request.invitation ? tr("Set the reception by the invitation signal")
                                                                                                   : tr("Set the train order"),
                            nullptr, false, r.preview.ok))
            confirm_routing();
        if (ImGui::MenuItem(tr("Cancel setting the route"))) r.active = false;
    }
    // The end, the points to pass, the chosen junctions and where it starts.
    void draw_routing(ImDrawList* draw) const {
        const auto& r = routing_;
        auto& network = s_.route().network();
        const auto dot = [&](const simulation::TrackLocation& at, const ImU32 colour, const char* text) {
            const auto pose = network.point(at.node, at.offset);
            if (!pose) return;
            const auto p = map_.screen(*pose);
            draw->AddCircleFilled(p, 9.0f, colour);
            draw->AddCircle(p, 9.0f, IM_COL32(255, 255, 255, 255), 0, 2.0f);
            const auto size = ImGui::CalcTextSize(text);
            draw->AddText(ImVec2(p.x - size.x * 0.5f, p.y - size.y * 0.5f), IM_COL32(255, 255, 255, 255), text);
        };
        // Numbered as the way passes them (marked in any order).
        const auto numbers = simulation::passing_numbers(r.preview.leg, r.request.via);
        for (std::size_t i = 0; i < numbers.size(); ++i) dot(r.request.via[i], IM_COL32(0, 110, 255, 255), std::to_string(numbers[i]).c_str());
        if (r.request.end) dot(*r.request.end, IM_COL32(220, 30, 30, 255), "K");
        for (const auto& [node, branch] : r.request.branches) {
            if (const auto pose = network.point(node, 0.0)) {
                const auto p = map_.screen(*pose);
                draw->AddRectFilled(ImVec2(p.x - 9.0f, p.y - 9.0f), ImVec2(p.x + 9.0f, p.y + 9.0f), IM_COL32(255, 150, 0, 255), 3.0f);
                const auto text = std::to_string(branch);
                draw->AddText(ImVec2(p.x - 4.0f, p.y - 7.0f), IM_COL32(0, 0, 0, 255), text.c_str());
            }
        }
        // Where the way starts and which way.
        if (r.preview.ok && r.preview.leg.length() > 1.0) {
            const auto points = map_.along(r.preview.leg, 0.0, (std::min)(12.0, r.preview.leg.length()));
            if (points.size() >= 2)
                trackmap::draw_direction_arrow(draw, map_.screen(points.back()), map_.screen(points.front()), IM_COL32(0, 110, 255, 255),
                                               IM_COL32(255, 255, 255, 255), 20.0f);
        }
    }

    // A train's kind changed where it stands (as RTS's console's "Cast to
    // ..."): menu items in the map's menu, radio buttons in the panel.
    void kind_controls(GameServer& game, const std::uint32_t id, const std::uint16_t now, const bool menu) {
        static constexpr std::uint16_t kinds[] = {kind_static, kind_player, kind_traffic, 3};
        static constexpr const char* names[] = {"STATIC", "PLAYER", "TRAFFIC", "LOOSE"};
        std::string error;
        if (!menu) ImGui::TextUnformatted(tr("Kind:"));
        for (int k = 0; k < 4; ++k) {
            const bool is = now == kinds[k];
            bool picked = false;
            if (menu) {
                picked = ImGui::MenuItem(names[k], nullptr, is, !is);
            } else {
                ImGui::SameLine();
                ImGui::BeginDisabled(is);
                picked = ImGui::RadioButton(names[k], is);
                ImGui::EndDisabled();
            }
            if (picked) report(game.set_kind(id, kinds[k], error), trf("train %u is %s now", id, names[k]), error);
        }
    }

    // Its category, the speed limits it obeys (testers 2026-12-21: a
    // locomotive coupled to passenger cars kept freight limits): by hand, or
    // by its number and cars. Menu items in the map's menu, radio buttons in
    // the panel.
    void category_controls(GameServer& game, const TrainSummary& t, const bool menu) {
        std::string error;
        const char* names[] = {tr("Other"), tr("Passenger"), tr("Freight")};
        static constexpr const char* words[] = {"other", "passenger", "freight"};
        const auto set = [&](const std::optional<std::uint16_t> subtype) {
            const bool ok = game.set_category(t.id, subtype, error);
            report(ok, subtype ? trf("train %u: category %s (set by hand)", t.id, tr(words[*subtype])) : trf("train %u: category by its number and cars", t.id),
                   error);
        };
        if (!menu) ImGui::TextUnformatted(tr("Category (speed limits):"));
        for (const std::uint16_t k : {std::uint16_t{1}, std::uint16_t{2}, std::uint16_t{0}}) {
            const bool is = t.category_by_hand && t.subtype == k;
            bool picked = false;
            if (menu) {
                picked = ImGui::MenuItem(names[k], nullptr, is);
            } else {
                same_line_radio(names[k]);
                picked = ImGui::RadioButton(names[k], is);
            }
            if (picked) set(k);
        }
        const std::string automatic = trf("By its number and cars (now %s)", tr(words[t.subtype < 3 ? t.subtype : 0]));
        bool picked = false;
        if (menu) {
            picked = ImGui::MenuItem(automatic.c_str(), nullptr, !t.category_by_hand);
        } else {
            same_line_radio(automatic.c_str());
            picked = ImGui::RadioButton(automatic.c_str(), !t.category_by_hand);
        }
        if (picked) set(std::nullopt);
    }

    // A radio button beside the last item when it fits in the row, else a
    // row lower: no row past the panel's edge.
    static void same_line_radio(const char* label) {
        ui::same_line_if_fits(ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x + ImGui::CalcTextSize(label, nullptr, true).x);
    }

    // Its kept state dropped (testers 2026-12-21: a VL10's battery ran flat,
    // only putting it again helped): its next driver gets it as chosen, as
    // a train just put down; a player's taken back first.
    void reset_controls(GameServer& game, const TrainSummary& t, const bool menu) {
        auto& route = s_.route();
        const char* states[] = {tr("Cold, everything off"), tr("Switched on, standing"), tr("Running")};
        const bool free = t.owner.empty();
        const auto reset = [&](const std::uint8_t state) {
            std::uint32_t placed = 0;
            const auto answer = reset_train_state(game, route, t.id, state, &placed);
            report(!is_error_answer(answer), answer, answer);
            if (placed) selected_train_ = placed;
        };
        if (menu) {
            const std::string label = (free ? std::string(tr("Reset its state")) : trf("Reset its state (take it back from %s first)", t.owner.c_str())) +
                                      "###reset_state_menu";
            if (!ImGui::BeginMenu(label.c_str(), free)) return;
            ImGui::PushTextWrapPos(ImGui::GetFontSize() * 22.0f);
            ImGui::TextDisabled("%s", tr("What was kept of it (air, devices, the DLLs' memory) is dropped; its number and place stay. It starts anew:"));
            ImGui::PopTextWrapPos();
            for (std::uint8_t s = 0; s < 3; ++s)
                if (ImGui::MenuItem(states[s])) reset(s);
            ImGui::EndMenu();
            return;
        }
        ImGui::TextUnformatted(tr("Reset its state:"));
        ImGui::BeginDisabled(!free);
        for (std::uint8_t s = 0; s < 3; ++s) {
            ui::same_line_for(states[s]);
            if (ImGui::SmallButton((std::string(states[s]) + "##reset_state").c_str())) reset(s);
        }
        ImGui::EndDisabled();
        if (!free) ImGui::TextDisabled("%s", trf("Take it back from %s first.", t.owner.c_str()).c_str());
    }

    // A TRAFFIC train the server drives (RTS's ДСП menu for it: "Начать
    // движение" / "Остановить", "Изменить направление", "Задать скорость",
    // "Разрешить прицепку"): menu items in the map's menu, buttons in the
    // panel; what it does said in the labels.
    void traffic_controls(GameServer& game, const std::uint32_t id, const bool menu) {
        const auto s = game.traffic_of(id);
        if (!s) return;
        std::string error;
        const std::string state = !s->driven ? std::string(tr("TRAFFIC: not driven (only nobody's and on the track)"))
                                  : s->going ? trf("TRAFFIC: goes by the signals, the way the junctions lie; up to %.0f km/h here",
                                                   static_cast<double>(s->target_speed) * 3.6)
                                             : std::string(tr("TRAFFIC: stands till it is told to go"));
        ImGui::TextWrapped("%s", state.c_str());
        const char* go_label = s->going ? tr("Stop it") : tr("Start moving");
        const std::string turn_label = s->rear_first ? std::string(tr("Change direction (now: its last car leading)"))
                                                     : std::string(tr("Change direction (now: its first car leading)"));
        const char* couple_label = tr("Couple to cars standing on its way");
        bool go = false, turn = false, couple = false;
        if (menu) {
            go = ImGui::MenuItem(go_label);
            turn = ImGui::MenuItem(turn_label.c_str());
            couple = ImGui::MenuItem(couple_label, nullptr, s->couples);
        } else {
            go = ImGui::Button(go_label);
            ImGui::SameLine();
            turn = ImGui::Button(turn_label.c_str());
            bool on = s->couples;
            couple = ImGui::Checkbox(couple_label, &on);
        }
        if (go) report(game.traffic_go(id, !s->going, error), s->going ? trf("train %u stops", id) : trf("train %u goes", id), error);
        if (turn) report(game.traffic_turn(id, error), trf("train %u goes the other way next", id), error);
        if (couple)
            report(game.traffic_couple(id, !s->couples, error),
                   s->couples ? trf("train %u stops short of cars on its way", id) : trf("train %u couples to cars standing on its way", id), error);
        // Its speed and rates: the form starts from those in force.
        if (traffic_form_ != id) {
            traffic_form_ = id;
            traffic_kmh_ = s->top_speed * 3.6f;
            traffic_up_ = s->acceleration;
            traffic_down_ = s->deceleration;
        }
        const std::string speeds = trf("Speed: up to %.0f km/h, speeding up %.2f, slowing down %.2f m/s2%s", static_cast<double>(s->top_speed) * 3.6,
                                       static_cast<double>(s->acceleration), static_cast<double>(s->deceleration),
                                       s->own_speeds ? tr(" (its own)") : tr(" (set by the dispatcher)"));
        const auto form = [&] {
            ImGui::SetNextItemWidth(140.0f);
            ImGui::DragFloat(tr("Top speed, km/h##traffic"), &traffic_kmh_, 0.5f, 5.0f, 300.0f, "%.0f");
            ImGui::SetNextItemWidth(140.0f);
            ImGui::DragFloat(tr("Speeding up, m/s2##traffic"), &traffic_up_, 0.01f, 0.05f, 3.0f, "%.2f");
            ImGui::SetNextItemWidth(140.0f);
            ImGui::DragFloat(tr("Slowing down, m/s2##traffic"), &traffic_down_, 0.01f, 0.05f, 3.0f, "%.2f");
            if (ImGui::Button(tr("Set the speed")))
                report(game.traffic_speed(id, traffic_kmh_ / 3.6f, traffic_up_, traffic_down_, error),
                       trf("train %u: top speed %.0f km/h", id, static_cast<double>(traffic_kmh_)), error);
            ImGui::SameLine();
            if (ImGui::Button(tr("Its own speed"))) {
                report(game.traffic_speed(id, 0.0f, 0.0f, 0.0f, error), trf("train %u: its own top speed", id), error);
                traffic_form_ = 0;
            }
        };
        if (menu) {
            if (ImGui::BeginMenu(speeds.c_str())) {
                form();
                ImGui::EndMenu();
            }
        } else {
            ImGui::TextWrapped("%s", speeds.c_str());
            form();
        }
    }

    // Uncoupling a train (the console's "cut"): the cars after the coupling
    // become a train of their own. Each coupling named by its two cars: in
    // the map's menu its items, in the panel a list and a button.
    void cut_controls(GameServer& game, const std::uint32_t id, const bool menu) {
        const auto cars = game.car_names(id);
        if (cars.size() < 2) return;
        const auto label = [&](const std::size_t i) {
            return trf("between cars %zu and %zu: %s | %s", i, i + 1, cars[i - 1].c_str(), cars[i].c_str());
        };
        const char* what = tr("The cars after the coupling (to the last one) become a train of their own, of the same kind and owner; a TRAFFIC "
                              "one stands till it is told to go.");
        std::size_t picked = 0;
        if (menu) {
            if (!ImGui::BeginMenu(tr("Uncouple cars"))) return;
            ImGui::PushTextWrapPos(ImGui::GetFontSize() * 28.0f);
            ImGui::TextDisabled("%s", what);
            ImGui::PopTextWrapPos();
            for (std::size_t i = 1; i < cars.size(); ++i)
                if (ImGui::MenuItem(label(i).c_str())) picked = i;
            ImGui::EndMenu();
        } else {
            if (cut_train_ != id || cut_at_ == 0 || cut_at_ >= cars.size()) {
                cut_train_ = id;
                cut_at_ = 1;
            }
            ImGui::TextUnformatted(tr("Uncouple cars:"));
            ImGui::SameLine();
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 24.0f);
            if (ImGui::BeginCombo("##cut_at", label(cut_at_).c_str())) {
                for (std::size_t i = 1; i < cars.size(); ++i)
                    if (ImGui::Selectable(label(i).c_str(), i == cut_at_)) cut_at_ = i;
                ImGui::EndCombo();
            }
            ImGui::SameLine();
            if (ImGui::Button(tr("Uncouple"))) picked = cut_at_;
            ImGui::TextWrapped("%s", what);
        }
        std::string error;
        if (picked) report(game.cut(id, static_cast<std::uint32_t>(picked), error), trf("train %u uncoupled between cars %zu and %zu", id, picked, picked + 1), error);
    }

    // Where the train's cars go to be loaded and unloaded, another place for
    // them by hand (the console's "destination"; docs/cargo.md).
    void destination_controls(GameServer& game, const std::uint32_t id) {
        if (!game.has_destinations()) return;
        ImGui::TextUnformatted(tr("Where its cars go"));
        const auto going = game.cars_going(id);
        for (const auto& g : going)
            ImGui::TextWrapped("%s", ui::cars_going_text(static_cast<int>(g.action), g.name, g.tracks, g.cars, g.by_hand).c_str());
        if (going.empty()) ImGui::TextDisabled("%s", tr("no destination"));
        using Order = GameServer::DestinationOrder;
        std::optional<Order> order;
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 24.0f);
        if (ImGui::BeginCombo("##destination", tr("Send elsewhere..."), ImGuiComboFlags_HeightLarge)) {
            if (ImGui::IsWindowAppearing()) places_ = game.places_for_cars(id);
            for (std::size_t k = 0; k < places_.size(); ++k) {
                const auto& p = places_[k];
                const auto text = ui::work_choice_text({.action = static_cast<int>(p.action), .name = p.name, .tracks = p.tracks, .purpose = p.purpose,
                                                        .km = p.distance * 0.001, .other_cargo = p.fit == industry::Fit::other});
                if (ImGui::Selectable((text + "##place" + std::to_string(k)).c_str())) order = Order{.what = Order::What::place, .place = p.key, .action = p.action};
            }
            if (places_.empty()) ImGui::TextDisabled("%s", tr("nothing suits now"));
            ImGui::Separator();
            if (ImGui::Selectable(tr("Nowhere"))) order = Order{.what = Order::What::nowhere};
            if (ImGui::Selectable(tr("Chosen by the server"))) order = Order{.what = Order::What::by_itself};
            ImGui::EndCombo();
        }
        if (!order) return;
        std::string error;
        const auto cars = game.order_destination(id, *order, tr("the server's console"), error);
        report(cars > 0, trf("train %u: the destination changed, cars: %u", id, static_cast<unsigned>(cars)), error);
    }
    std::vector<PlaceForCars> places_; // as that list opened

    void map_menu() {
        if (!ImGui::BeginPopup("map_menu")) return;
        if (routing_.active) {
            routing_menu();
            ImGui::EndPopup();
            return;
        }
        if (menu_point_ != 0) {
            spawn_point_menu();
            ImGui::EndPopup();
            return;
        }
        if (menu_exit_ != 0) {
            exit_menu();
            ImGui::EndPopup();
            return;
        }
        auto& game = s_.game();
        auto& route = s_.route();
        std::string error;
        switch (menu_.kind) {
        case trackmap::PickKind::train: {
            const auto id = static_cast<std::uint32_t>(menu_.train);
            selected_train_ = id;
            const auto trains = game.trains();
            const auto it = std::find_if(trains.begin(), trains.end(), [&](const auto& t) { return t.id == id; });
            if (it == trains.end()) {
                ImGui::TextDisabled("%s", tr("nothing here"));
                break;
            }
            ImGui::TextDisabled("%s", trf("Train %u (№%u), %zu cars", id, it->number, it->cars).c_str());
            // Its number and name (0x4605, 0x461A to everyone).
            if (ImGui::BeginMenu(tr("Number and name"))) {
                if (form_train_ != id || ImGui::IsWindowAppearing()) {
                    form_train_ = id;
                    std::snprintf(form_number_, sizeof form_number_, "%u", it->number);
                    std::snprintf(form_name_, sizeof form_name_, "%s", net::to_utf8(game.names(id).first).c_str());
                }
                ImGui::SetNextItemWidth(90.0f);
                ImGui::InputTextWithHint("##form_number", tr("number"), form_number_, sizeof form_number_, ImGuiInputTextFlags_CharsDecimal);
                ImGui::SetNextItemWidth(220.0f);
                ImGui::InputTextWithHint("##form_name", tr("name (the map shows it)"), form_name_, sizeof form_name_);
                if (ImGui::Button(tr("Apply"))) {
                    const auto number = static_cast<std::uint32_t>(std::strtoul(form_number_, nullptr, 10));
                    bool ok = true;
                    if (number && number != it->number) ok = game.set_number(id, number, error);
                    auto [old_name, notes] = game.names(id);
                    if (ok && net::from_utf8(form_name_) != old_name) ok = game.set_names(id, net::from_utf8(form_name_), std::move(notes), error);
                    report(ok, trf("train %u: №%s, %s", id, form_number_, form_name_), error);
                    ImGui::CloseCurrentPopup();
                }
                ImGui::EndMenu();
            }
            if (it->owner.empty()) {
                if (ImGui::BeginMenu(tr("Give it to a player"))) {
                    for (const auto& user : game.users()) {
                        if (user.console || !user.connected) continue;
                        if (ImGui::MenuItem(user.nick.c_str())) report(game.assign(id, user.nick, error), trf("train %u given to %s", id, user.nick.c_str()), error);
                    }
                    ImGui::EndMenu();
                }
            } else if (ImGui::MenuItem(trf("Take it back from %s", it->owner.c_str()).c_str())) {
                report(game.unassign(id, error), trf("train %u taken back", id), error);
            }
            // Its other owners (docs/train-owners.md): at its controls with
            // its player (or the server); a player added, one taken off.
            if (!it->owner.empty() || it->by_server) {
                std::string owners;
                for (const auto& o : it->owners) owners += (owners.empty() ? "" : ", ") + o;
                if (ImGui::BeginMenu(trf("Other owners: %s", owners.empty() ? tr("none") : owners.c_str()).c_str())) {
                    for (const auto& user : game.users()) {
                        if (user.console || !user.connected || user.nick == it->owner) continue;
                        const bool owns = std::find(it->owners.begin(), it->owners.end(), user.nick) != it->owners.end();
                        // One driving a train of their own sits at these
                        // controls only once off it (GameServer::
                        // check_helpers): said by his name, not hidden
                        // (players 2026-12-04: "nothing happens").
                        const std::string label = user.trains.empty()
                                                      ? user.nick
                                                      : trf("%s (drives own train %u: at these controls once off it)", user.nick.c_str(),
                                                            user.trains.front());
                        if (ImGui::MenuItem(label.c_str(), nullptr, owns))
                            report(game.add_owner(id, user.nick, !owns, error),
                                   owns                  ? trf("%s owns train %u no more", user.nick.c_str(), id)
                                   : user.trains.empty() ? trf("%s owns train %u too", user.nick.c_str(), id)
                                                         : trf("%s owns train %u too; drives own train %u: at its controls once off that",
                                                               user.nick.c_str(), id, user.trains.front()),
                                   error);
                    }
                    ImGui::TextDisabled("%s", tr("A tick: that player owns it too and sits at its controls."));
                    ImGui::EndMenu();
                }
            }
            cut_controls(game, id, true);
            // Its kind, and a TRAFFIC train's going, way, speed and coupling.
            if (ImGui::BeginMenu(trf("Kind: %s", it->kind == kind_traffic ? "TRAFFIC" : it->kind == kind_player ? "PLAYER"
                                                 : it->kind == kind_static                                    ? "STATIC"
                                                                                                              : "LOOSE")
                                     .c_str())) {
                kind_controls(game, id, it->kind, true);
                ImGui::EndMenu();
            }
            const auto category_label = trf("Category: %s%s", it->subtype == 1 ? tr("Passenger") : it->subtype == 2 ? tr("Freight") : tr("Other"),
                                            it->category_by_hand ? tr(" (set by hand)") : tr(" (by its number and cars)")) +
                                        "###category_menu";
            if (ImGui::BeginMenu(category_label.c_str())) {
                category_controls(game, *it, true);
                ImGui::EndMenu();
            }
            if (it->kind == kind_traffic) {
                ImGui::Separator();
                traffic_controls(game, id, true);
                ImGui::Separator();
            }
            // Who runs it (docs/car-architecture.md step 5 part 6): the server
            // (its physics and DLLs here, its player its engineer at the
            // controls) or its player's openRTS (given to him at once).
            if (it->kind != kind_traffic) {
                const bool by_server = game.server_runs(id);
                if (ImGui::BeginMenu(trf("Runs it: %s", by_server ? tr("the server") : tr("its player's openRTS")).c_str())) {
                    if (ImGui::MenuItem(tr("The server (experimental)"), nullptr, by_server, by_server || it->owner.empty()))
                        report(game.run_by_server(id, true, error), trf("train %u run by the server", id), error);
                    if (ImGui::MenuItem(tr("Its player's openRTS"), nullptr, !by_server))
                        report(game.run_by_server(id, false, error), trf("train %u run by its player's openRTS", id), error);
                    ImGui::EndMenu();
                }
            }
            // Its head and its way, two things (2026-11-29; RTS's ТЧД "Голова
            // сзади"): the head as its driver's cab says or as set here.
            if (const auto h = game.head_of(id)) {
                const std::string head = h->head_at_rear ? (*h->head_at_rear ? tr("at its last car") : tr("at its first car")) : tr("unknown");
                if (ImGui::BeginMenu(trf("Head: %s%s", head.c_str(), h->head_by_dispatcher ? tr(" (set here)") : "").c_str())) {
                    if (ImGui::MenuItem(tr("At the first car"), nullptr, h->head_by_dispatcher && h->head_at_rear == false))
                        report(game.set_head(id, false, error), trf("train %u: head at its first car", id), error);
                    if (ImGui::MenuItem(tr("At the last car (head at the rear)"), nullptr, h->head_by_dispatcher && h->head_at_rear == true))
                        report(game.set_head(id, true, error), trf("train %u: head at its last car", id), error);
                    if (ImGui::MenuItem(tr("By the driver's cab"), nullptr, !h->head_by_dispatcher))
                        report(game.set_head(id, std::nullopt, error), trf("train %u: head by its driver's cab", id), error);
                    ImGui::EndMenu();
                }
                const char* way = h->motion == 1 ? tr("runs head first") : h->motion == 2 ? tr("backs (away from its head)")
                                : h->motion == 3 ? tr("moves (its head unknown)") : h->backing_set == true ? tr("stands; goes back next (set here)")
                                : h->backing_set == false ? tr("stands; goes head first next (set here)") : tr("stands; goes head first next");
                if (ImGui::BeginMenu(trf("Way: %s", way).c_str())) {
                    if (ImGui::MenuItem(tr("Head first"), nullptr, h->backing_set == false))
                        report(game.set_way(id, false, error), trf("train %u: head first", id), error);
                    if (ImGui::MenuItem(tr("Backing"), nullptr, h->backing_set == true))
                        report(game.set_way(id, true, error), trf("train %u: backing", id), error);
                    if (ImGui::MenuItem(tr("As it goes"), nullptr, !h->backing_set))
                        report(game.set_way(id, std::nullopt, error), trf("train %u: its way as it goes", id), error);
                    ImGui::EndMenu();
                }
            }
            // A route by signals waiting for its junctions (orange on the map).
            for (const auto& w : game.waiting_routes()) {
                if (w.train != id) continue;
                ImGui::TextColored(ImVec4(1.0f, 0.55f, 0.0f, 1.0f), "%s", trf("Its route waits: %s", w.why.c_str()).c_str());
                if (ImGui::MenuItem(tr("Stop waiting"))) report(game.cancel_route(id, error), trf("train %u's waiting route dropped", id), error);
            }
            // A route given up as it approached: its junctions held a while
            // more (red on the map).
            for (const auto& r : game.releasing_routes()) {
                if (r.train != id) continue;
                ImGui::TextColored(ImVec4(1.0f, 0.35f, 0.3f, 1.0f), "%s", releasing_text(r).c_str());
            }
            if (ImGui::MenuItem(tr("Set a route"))) start_routing(id, false);
            if (game.route_request(id) && ImGui::MenuItem(tr("Edit the route"))) start_routing(id, true);
            if (ImGui::MenuItem(tr("Cancel the route"), nullptr, false, !game.route_junctions(id).empty() || game.route_leg(id).has_value())) {
                const bool ok = game.cancel_route(id, error);
                report(ok, route_cancelled_text(game, id), error);
            }
            // Put again (a new id): elsewhere, or with chocks; nobody's train.
            if (ImGui::MenuItem(tr("Move it (on the map)"), nullptr, false, it->owner.empty())) start_moving(id);
            if (ImGui::BeginMenu(tr("Chocks"), it->owner.empty())) {
                const auto now = train_chocks(game, id);
                const char* labels[] = {tr("none"), tr("under the head"), tr("under the tail"), tr("under both ends")};
                for (std::uint8_t mask = 0; mask < 4; ++mask) {
                    if (!ImGui::MenuItem(labels[mask], nullptr, now == mask)) continue;
                    std::uint32_t placed = 0;
                    const auto answer = replace_train(game, route, id, std::nullopt, mask, &placed);
                    report(!is_error_answer(answer), answer, answer);
                    if (placed) selected_train_ = placed;
                }
                ImGui::EndMenu();
            }
            reset_controls(game, *it, true);
            // Off the track, its state kept, put again later (2026-12-12;
            // the list under Placements).
            if (ImGui::MenuItem(tr("Lift it off the track (its state kept, to put it again)"))) {
                const auto answer = lift_train(game, s_.route(), id);
                report(!is_error_answer(answer), answer, answer);
                lifted_read_at_ = -10.0;
            }
            if (ImGui::MenuItem(tr("Remove train"))) report(game.remove_train(id, error), trf("train %u removed", id), error);
            break;
        }
        case trackmap::PickKind::junction: {
            const auto node = menu_.junction;
            const auto* info = route.network().node(node);
            const auto* state = route.network().junction(node);
            ImGui::TextDisabled("%s", trf("Junction %u", node).c_str());
            // The interlocking on the route (--signalling-route): the switch is its own, thrown by its command.
            if (auto* host = s_.signalling_route())
                if (const auto sw = host->map_switch(node)) {
                    ImGui::TextUnformatted(trf("Interlocking: %s", sw->title.c_str()).c_str());
                    if (ImGui::MenuItem(tr("Interlocking: throw to plus"), nullptr, false, sw->minus)) report(true, host->map_throw(node, false), {});
                    if (ImGui::MenuItem(tr("Interlocking: throw to minus"), nullptr, false, !sw->minus)) report(true, host->map_throw(node, true), {});
                    ImGui::Separator();
                }
            for (std::uint32_t b = 0; info && b < info->branch_count(); ++b) {
                if (ImGui::MenuItem(trf("Branch %u", b).c_str(), nullptr, state && state->selected == b)) {
                    report(game.set_junction(node, b, std::nullopt, error), trf("junction %u to branch %u", node, b), error);
                }
            }
            ImGui::Separator();
            if (ImGui::MenuItem(tr("Lock against players"))) report(game.set_junction(node, std::nullopt, true, error), trf("junction %u locked", node), error);
            if (ImGui::MenuItem(tr("Unlock"))) report(game.set_junction(node, std::nullopt, false, error), trf("junction %u unlocked", node), error);
            break;
        }
        case trackmap::PickKind::signal: {
            const auto item = first_item(menu_.signal);
            if (!item) break;
            const auto name = map_.signal_name(menu_.signal);
            const auto heading = (name.empty() ? std::string() : name + ": ") + game.signal_report(*item);
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + 34.0f * ImGui::GetFontSize());
            ImGui::TextDisabled("%s", heading.c_str());
            ImGui::PopTextWrapPos();
            // The interlocking on the route (--signalling-route): its routes from this signal, the commands
            // the dispatchers' consoles give.
            if (auto* host = s_.signalling_route())
                if (const auto sig = host->map_signal(*item)) {
                    ImGui::TextUnformatted(sig->set.empty() ? trf("Interlocking: %s, no route is set", sig->title.c_str()).c_str()
                                                            : trf("Interlocking: %s, route %s is set", sig->title.c_str(), sig->set.c_str()).c_str());
                    for (const bool shunting : {false, true}) {
                        const auto any = std::any_of(sig->routes.begin(), sig->routes.end(), [&](const auto& r) { return r.shunting == shunting; });
                        if (!ImGui::BeginMenu(shunting ? tr("Interlocking: a shunting route") : tr("Interlocking: a train route"), any)) continue;
                        for (const auto& r : sig->routes)
                            if (r.shunting == shunting && ImGui::MenuItem(r.label.c_str())) report(true, host->map_route(r.route), {});
                        ImGui::EndMenu();
                    }
                    if (ImGui::MenuItem(tr("Interlocking: cancel the route"), nullptr, false, !sig->set.empty())) report(true, host->map_cancel(*item), {});
                    ImGui::Separator();
                }
            why_menu(*item);
            if (ImGui::BeginMenu(tr("Set the aspect"))) {
                for (int a = 0; a <= 7; ++a) {
                    const auto aspect = static_cast<formats::SignalAspect>(a);
                    if (ImGui::MenuItem(formats::to_string(aspect))) {
                        const bool ok = game.set_signal(*item, aspect, error);
                        report(ok, game.signal_report(*item), error);
                    }
                }
                ImGui::EndMenu();
            }
            const auto act = [&](const char* label, const GameServer::SignalAction action) {
                if (!ImGui::MenuItem(label)) return;
                const bool ok = game.control_signal(*item, action, error);
                report(ok, game.signal_report(*item), error);
            };
            // A route from it without a train, of its kind at once (testers
            // 2026-12-21: the kind was only in the route's banner, not
            // found): its end then picked on the map; the first train onto
            // it takes it.
            if (ImGui::MenuItem(tr("Open for a train route..."))) start_free_routing(menu_.signal, name, false);
            if (ImGui::MenuItem(tr("Open for a shunting route..."))) start_free_routing(menu_.signal, name, true);
            // No white lens on the mast: nothing to show the invitation by, the order is refused there; the
            // row says why (its right-hand text).
            if (const bool light = game.invitation_light(*item);
                ImGui::MenuItem(tr("Open by the invitation signal..."), light ? nullptr : tr("no invitation light"), false, light))
                start_free_routing(menu_.signal, name, false, true);
            ImGui::Separator();
            // Its mode as RTS's console sets it: open for one train along the
            // junctions as they stand (till a train passes it), automatic
            // block, closed, its default.
            act(tr("Open for one train, along the junctions as they stand"), GameServer::SignalAction::open);
            act(tr("Automatic block"), GameServer::SignalAction::automatic);
            act(tr("Close"), GameServer::SignalAction::close);
            act(tr("Back to its default"), GameServer::SignalAction::defaults);
            break;
        }
        case trackmap::PickKind::track: {
            const auto location = menu_.location;
            if (placing_.active && ImGui::MenuItem(trf("Move %s here", placing_.consist.c_str()).c_str())) move_placement(location);
            if (ImGui::BeginMenu(tr("Put a train"))) {
                consist_menu(location);
                ImGui::EndMenu();
            }
            if (selected_train_ && ImGui::MenuItem(trf("Route for train %u to here", selected_train_).c_str())) {
                route_to(selected_train_, location);
            }
            if (ImGui::MenuItem(tr("Point where trains appear"))) add_spawn_point(location);
            if (const auto chosen = spawn_row(selected_point_); chosen && ImGui::MenuItem(trf("Move \"%s\" here", chosen->title.c_str()).c_str())) {
                auto moved = chosen->point;
                moved.node = location.node;
                moved.offset = location.offset;
                change_spawn_point(moved);
            }
            if (ImGui::MenuItem(tr("Point where trains leave"))) add_exit(location);
            if (const auto chosen = exit_row(selected_exit_); chosen && chosen->point.label.empty() && ImGui::MenuItem(trf("Move \"%s\" here", chosen->title.c_str()).c_str())) {
                auto moved = chosen->point;
                moved.node = location.node;
                moved.offset = location.offset;
                moved.forward = way_out(s_.route().network(), moved.node, moved.offset).value_or(moved.forward);
                change_exit(moved);
            }
            // A route without a train over this track: who took it, cancel.
            for (const auto& f : game.free_routes()) {
                if (!f.leg.locate(location.node, location.offset)) continue;
                ImGui::Separator();
                ImGui::TextDisabled("%s", free_route_text(f).c_str());
                if (ImGui::MenuItem(trf("Cancel route %s", f.label.c_str()).c_str())) {
                    std::string result;
                    const bool ok = game.cancel_free_route(f.number, result);
                    report(ok, result, result);
                }
            }
            break;
        }
        default:
            ImGui::TextDisabled("%s", tr("nothing here"));
            break;
        }
        ImGui::EndPopup();
    }

    // The selected train's route from its head to a place; from its rear
    // when the place is behind it.
    void route_to(const std::uint32_t train, const simulation::TrackLocation& to) {
        auto& game = s_.game();
        std::string result;
        const GameServer::RouteOrigin origin(game, tr("the server's map"));
        for (const bool facing : {to.forward, !to.forward}) {
            const simulation::TrackLocation target{to.node, to.offset, facing};
            for (const bool rear_first : {false, true}) {
                if (game.lay_free_route_to(train, target, rear_first, result)) {
                    report(true, result, {});
                    return;
                }
            }
        }
        report(false, {}, result);
    }

    // ---- the tabs ----
    void trains_tab() {
        auto& game = s_.game();
        auto& route = s_.route();
        std::string error;
        static constexpr const char* kinds[] = {"STATIC", "PLAYER", "TRAFFIC", "LOOSE"};
        // Its name as the map writes it, the columns sorted by a click on
        // their heads (the user 2026-12-19: the map had the name, the table
        // not; the heads did not sort).
        if (ImGui::BeginTable("trains", 7,
                              ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_ScrollX | ImGuiTableFlags_SizingFixedFit |
                                  ImGuiTableFlags_Sortable | ImGuiTableFlags_Resizable,
                              ImVec2(0.0f, 220.0f))) {
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableSetupColumn(tr("No."), ImGuiTableColumnFlags_DefaultSort);
            ImGui::TableSetupColumn(tr("id"));
            ImGui::TableSetupColumn(tr("train's name"));
            ImGui::TableSetupColumn(tr("kind"));
            ImGui::TableSetupColumn(tr("driver"));
            ImGui::TableSetupColumn(tr("cars"));
            ImGui::TableSetupColumn(tr("km/h"));
            ImGui::TableHeadersRow();
            struct Row {
                TrainSummary t;
                std::string name;
                std::string who;
            };
            std::vector<Row> rows;
            for (auto& t : game.trains()) {
                // Its player (the server when it runs it), then its other owners.
                std::string who = t.owner.empty() ? (t.by_server ? std::string(tr("the server")) : std::string("-")) : t.owner;
                for (const auto& o : t.owners) who += " + " + o;
                std::string name = net::to_utf8(game.names(t.id).first);
                rows.push_back({.t = std::move(t), .name = std::move(name), .who = std::move(who)});
            }
            if (const ImGuiTableSortSpecs* sort = ImGui::TableGetSortSpecs(); sort && sort->SpecsCount > 0) {
                const ImGuiTableColumnSortSpecs spec = sort->Specs[0];
                const auto order = [](const auto& a, const auto& b) { return a < b ? -1 : b < a ? 1 : 0; };
                std::stable_sort(rows.begin(), rows.end(), [&](const Row& a, const Row& b) {
                    int c = 0;
                    switch (spec.ColumnIndex) {
                    case 0: c = order(a.t.number, b.t.number); break;
                    case 1: c = order(a.t.id, b.t.id); break;
                    case 2: c = order(ui::search_form(a.name.c_str()), ui::search_form(b.name.c_str())); break;
                    case 3: c = order(a.t.kind, b.t.kind); break;
                    case 4: c = order(ui::search_form(a.who.c_str()), ui::search_form(b.who.c_str())); break;
                    case 5: c = order(a.t.cars, b.t.cars); break;
                    default: c = order(std::abs(a.t.speed), std::abs(b.t.speed)); break;
                    }
                    if (c == 0) c = order(a.t.id, b.t.id);
                    return spec.SortDirection == ImGuiSortDirection_Descending ? c > 0 : c < 0;
                });
            }
            for (const auto& row : rows) {
                const auto& t = row.t;
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                char label[32];
                std::snprintf(label, sizeof label, "%u##train%u", t.number, t.id);
                if (ImGui::Selectable(label, selected_train_ == t.id, ImGuiSelectableFlags_SpanAllColumns)) {
                    selected_train_ = t.id;
                    if (const auto cars = game.train_cars(t.id); !cars.empty()) map_.centre_on(cars.front().front, 1.0);
                }
                ImGui::TableNextColumn();
                ImGui::Text("%u", t.id);
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(row.name.empty() ? "-" : row.name.c_str());
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(t.kind < 4 ? kinds[t.kind] : "?");
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(row.who.c_str());
                ImGui::TableNextColumn();
                ImGui::Text("%zu", t.cars);
                ImGui::TableNextColumn();
                ImGui::Text("%.0f", std::abs(t.speed) * 3.6);
            }
            ImGui::EndTable();
        }
        if (selected_train_) {
            ImGui::SeparatorText(trf("Train %u", selected_train_).c_str());
            if (ImGui::Button(tr("Take it back"))) report(game.unassign(selected_train_, error), trf("train %u taken back", selected_train_), error);
            ImGui::SameLine();
            if (ImGui::Button(tr("Cancel the route"))) {
                const bool ok = game.cancel_route(selected_train_, error);
                report(ok, route_cancelled_text(game, selected_train_), error);
            }
            ImGui::SameLine();
            if (ImGui::Button(tr("Remove train"))) {
                report(game.remove_train(selected_train_, error), trf("train %u removed", selected_train_), error);
                selected_train_ = 0;
            }
            if (selected_train_ && ImGui::BeginCombo(tr("Give it to"), tr("a player..."))) {
                for (const auto& user : game.users()) {
                    if (user.console || !user.connected) continue;
                    if (ImGui::Selectable(user.nick.c_str())) {
                        report(game.assign(selected_train_, user.nick, error), trf("train %u given to %s", selected_train_, user.nick.c_str()), error);
                    }
                }
                ImGui::EndCombo();
            }
            const auto listed = game.trains();
            const auto picked = std::find_if(listed.begin(), listed.end(), [&](const auto& t) { return t.id == selected_train_; });
            if (selected_train_ && picked != listed.end()) {
                cut_controls(game, selected_train_, false);
                destination_controls(game, selected_train_);
                kind_controls(game, selected_train_, picked->kind, false);
                category_controls(game, *picked, false);
                reset_controls(game, *picked, false);
                if (picked->kind == kind_traffic) traffic_controls(game, selected_train_, false);
            }
        }
        ImGui::SeparatorText(tr("A new train"));
        ImGui::InputTextWithHint("##consist_filter", tr("consist: part of its name"), consist_filter_, sizeof consist_filter_);
        if (ImGui::BeginListBox("##consists", ImVec2(-1.0f, 150.0f))) {
            const auto filter = ui::search_form(consist_filter_);
            for (std::size_t i = 0; i < consists_.size(); ++i) {
                if (!filter.empty() && ui::search_form(consists_[i]).find(filter) == std::string::npos) continue;
                // A click on the picked one unpicks it.
                const bool picked = consist_ == static_cast<int>(i);
                if (ImGui::Selectable(consists_[i].c_str(), picked)) consist_ = picked ? -1 : static_cast<int>(i);
            }
            ImGui::EndListBox();
        }
        if (consist_ >= 0 && consist_ < static_cast<int>(consists_.size())) {
            ImGui::TextUnformatted(trf("Picked: %s", consists_[static_cast<std::size_t>(consist_)].c_str()).c_str());
            ImGui::SameLine();
            if (ImGui::SmallButton(tr("Unpick"))) consist_ = -1;
        }
        const auto& paths = route.paths();
        const char* path_name = path_ >= 0 && path_ < static_cast<int>(paths.size()) ? paths[static_cast<std::size_t>(path_)].name.c_str() : tr("no path");
        if (ImGui::BeginCombo(tr("Path"), path_name)) {
            if (ImGui::Selectable(tr("no path"), path_ < 0)) path_ = -1;
            for (std::size_t i = 0; i < paths.size(); ++i) {
                const auto& name = paths[i].name.empty() ? paths[i].file : paths[i].name;
                if (ImGui::Selectable((name + "##path" + std::to_string(i)).c_str(), path_ == static_cast<int>(i))) path_ = static_cast<int>(i);
            }
            ImGui::EndCombo();
        }
        // The new train's number, name, kind and state (here and on the map).
        ImGui::SetNextItemWidth(90.0f);
        ImGui::InputTextWithHint("##new_number", tr("number"), new_number_, sizeof new_number_, ImGuiInputTextFlags_CharsDecimal);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(-1.0f);
        ImGui::InputTextWithHint("##new_name", tr("name (the map shows it)"), new_name_, sizeof new_name_);
        {
            static constexpr const char* kind_names[] = {"STATIC", "PLAYER", "LOOSE", "TRAFFIC"};
            const char* states[] = {tr("Cold"), tr("Switched on"), tr("Running")};
            ImGui::SetNextItemWidth(110.0f);
            ImGui::Combo("##new_kind", &new_kind_, kind_names, 4);
            ImGui::SameLine();
            ImGui::SetNextItemWidth(130.0f);
            ImGui::Combo("##new_state", &new_state_, states, 3);
            const char* chocks[] = {tr("no chocks"), tr("chocks under the head"), tr("chocks under the tail"), tr("chocks under both ends")};
            ImGui::SetNextItemWidth(190.0f);
            ImGui::Combo("##new_chocks", &new_chocks_, chocks, 4);
        }
        const bool ready = consist_ >= 0 && path_ >= 0;
        ImGui::BeginDisabled(!ready);
        if (ImGui::Button(tr("At the path's start (preview)"))) {
            const auto& consist = consists_[static_cast<std::size_t>(consist_)];
            const auto& path = paths[static_cast<std::size_t>(path_)];
            auto made = route.consist(consist, 0);
            double length = 0.0;
            for (const auto& car : made.cars) length += car.definition ? car.definition->length : 0.0;
            if (const auto front = made.ok() ? route.path_front(path, length) : std::nullopt) {
                start_placement(consist, {front->node(), front->offset(), front->forward()}, true);
            } else {
                report(false, {}, made.ok() ? tr("the path's start has no track") : made.error);
            }
        }
        ImGui::EndDisabled();
        ImGui::TextWrapped("%s", tr("Or right-click the track on the map: \"Put a train\". The consist shows where it will stand; it is put when "
                                    "confirmed. Right-click a train, a junction or a signal for what can be done with it; the wheel zooms, a "
                                    "right drag moves the map."));
        placements_ui();
    }

    // Placements: every train on the track saved under a name (the route's
    // placements folder, the dispatchers' consoles take the same files),
    // put back the trains there removed first, or added to them.
    // A placement opened: as saved, its trains with those it includes.
    void open_placement(const std::string& name) {
        auto& route = s_.route();
        opened_ = name;
        opened_trains_.clear();
        opened_problems_.clear();
        std::string error;
        auto placement = placement_file_read(route, name, error);
        if (!placement) {
            report(false, {}, error);
            opened_.clear();
            return;
        }
        opened_placement_ = std::move(*placement);
        opened_trains_ = placement_resolved(route, opened_placement_, name, opened_problems_);
        opened_picked_.assign(opened_trains_.size(), 1);
    }

    // The placement generator (testers 2026-11-29): trains by rules on the
    // station tracks, the engines alone on the depots', each electric engine
    // under its line; then saved as any placement.
    void generator_ui() {
        // OPENRTS_SERVER_TAB=generator (automated captures): open, scrolled to.
        static bool generator_first = [] {
            const char* tab = std::getenv("OPENRTS_SERVER_TAB");
            return tab && std::string(tab) == "generator";
        }();
        if (generator_first) ImGui::SetNextItemOpen(true, ImGuiCond_Always);
        if (!ImGui::CollapsingHeader(tr("Placement generator"))) return;
        if (generator_first) {
            ImGui::SetScrollHereY(0.0f);
            generator_first = false;
        }
        auto& rules = generate_rules_;
        int count = static_cast<int>(rules.trains);
        ImGui::SetNextItemWidth(120.0f);
        if (ImGui::InputInt(tr("trains##generate"), &count)) rules.trains = static_cast<std::uint32_t>(std::clamp(count, 1, 500));
        const char* kinds[] = {tr("any trains"), tr("passenger trains"), tr("freight trains"), tr("engines alone")};
        int kind = static_cast<int>(rules.kind);
        ImGui::SetNextItemWidth(180.0f);
        if (ImGui::Combo(tr("kind##generate"), &kind, kinds, 4)) rules.kind = static_cast<server::GenerateRules::Kind>(kind);
        ImGui::SetNextItemWidth(220.0f);
        ImGui::InputFloat2(tr("mass, t (from, to; 0 any)"), &rules.mass_min, "%.0f");
        ImGui::SetNextItemWidth(220.0f);
        ImGui::InputFloat2(tr("length, m (from, to; 0 any)"), &rules.length_min, "%.0f");
        ImGui::SetNextItemWidth(-FLT_MIN);
        ImGui::InputTextWithHint("##generate_at", tr("stations whose name has (empty: every one)"), generate_at_, sizeof generate_at_);
        ImGui::Checkbox(tr("the engines alone on the depots' tracks (\"депо\", \"ТЧ\", \"отстой\")"), &rules.depots);
        ImGui::Checkbox(tr("an electric engine only under its line (DC or AC)"), &rules.by_line);
        ImGui::Checkbox(tr("a rake of cars on a station track gets an engine at its head"), &rules.engine);
        if (ImGui::Button(tr("Generate"))) {
            rules.at = generate_at_;
            rules.seed = 0;
            generate_report_ = server::generate_placement(s_.game(), s_.route(), rules);
            log(generate_report_.substr(0, generate_report_.find('\n')));
        }
        ImGui::SameLine();
        ImGui::TextDisabled("%s", tr("then save it under Placements"));
        if (!generate_report_.empty()) ImGui::TextUnformatted(generate_report_.c_str());
    }

    // Trains lifted off the track (console.hpp, lift_train): the file read
    // again every 2 s while shown.
    void lifted_ui(GameServer& game, ServerRoute& route) {
        if (ImGui::GetTime() - lifted_read_at_ >= 2.0) {
            lifted_ = lifted_trains(route);
            lifted_read_at_ = ImGui::GetTime();
        }
        ImGui::SeparatorText((trf("Lifted off the track (%zu)", lifted_.size()) + "###lifted_trains").c_str());
        ImGui::TextWrapped("%s", tr("Kept with their state (the player's, the cargo) till put again: where they stood, or elsewhere from "
                                    "a dispatcher's console (right-click the track) or \"lifted put <key> <node> <offset> <0|1>\"."));
        if (lifted_.empty()) ImGui::TextDisabled("%s", tr("none"));
        std::optional<std::uint32_t> put, forget;
        for (const auto& t : lifted_) {
            ImGui::PushID(static_cast<int>(t.lifted_key));
            if (ImGui::SmallButton(tr("Put where it stood"))) put = t.lifted_key;
            ImGui::SameLine();
            if (ImGui::SmallButton(tr("Delete for good"))) forget = t.lifted_key;
            ImGui::SameLine();
            auto label = std::to_string(t.lifted_key) + ": " + (t.number ? "№" + std::to_string(t.number) : std::string(tr("no number")));
            if (!t.name.empty()) label += " " + net::to_utf8(t.name);
            label += trf(", %zu cars", t.cars.size());
            if (!t.owner.empty()) label += trf(", %s's", t.owner.c_str());
            if (!t.lifted_by.empty()) label += trf("; lifted by %s", t.lifted_by.c_str());
            ImGui::TextWrapped("%s", label.c_str());
            ImGui::PopID();
        }
        if (put) {
            std::uint32_t placed = 0;
            const auto answer = put_lifted(game, route, *put, std::nullopt, &placed);
            report(!is_error_answer(answer), answer, answer);
            if (placed) selected_train_ = placed;
            lifted_read_at_ = -10.0;
        }
        if (forget) {
            const auto answer = forget_lifted(game, route, *forget);
            report(!is_error_answer(answer), answer, answer);
            lifted_read_at_ = -10.0;
        }
    }

    void placements_ui() {
        auto& game = s_.game();
        auto& route = s_.route();
        generator_ui();
        lifted_ui(game, route);
        ImGui::SeparatorText(tr("Placements"));
        ImGui::SetNextItemWidth(220.0f);
        ImGui::InputTextWithHint("##placement_name", tr("placement's name"), placement_name_, sizeof placement_name_);
        ImGui::SameLine();
        ImGui::BeginDisabled(!net::placement_name_ok(placement_name_));
        if (ImGui::Button(tr("Save every train"))) {
            const auto answer = save_placement(game, route, placement_name_);
            report(!is_error_answer(answer), answer, answer);
            placements_listed_ = false;
        }
        ImGui::EndDisabled();
        if (s_.settings().autosave_minutes > 0.0) {
            ImGui::TextDisabled("%s", trf("autosave: every %.0f min and at the stop; autosave-previous: the last run's (after a crash or a restart)",
                                          s_.settings().autosave_minutes).c_str());
        }
        if (!placements_listed_) {
            placements_ = placement_names(route);
            placements_listed_ = true;
        }
        if (ImGui::SmallButton(tr("Refresh##placements"))) placements_listed_ = false;
        if (placements_.empty()) {
            ImGui::TextDisabled("%s", tr("none saved yet"));
            return;
        }
        if (ImGui::BeginTable("placements", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
            for (const auto& name : placements_) {
                ImGui::PushID(name.c_str());
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                const bool autosave = name == autosave_name || name == autosave_previous_name;
                ImGui::TextUnformatted(autosave ? (name + " " + tr(name == autosave_name ? "(autosave)" : "(the last run's autosave)")).c_str() : name.c_str());
                ImGui::TableNextColumn();
                if (ImGui::SmallButton(tr("Put (the trains now removed)"))) {
                    const auto answer = load_placement(game, route, name, false);
                    report(!is_error_answer(answer), answer, answer);
                }
                ImGui::SameLine();
                if (ImGui::SmallButton(tr("Add"))) {
                    const auto answer = load_placement(game, route, name, true);
                    report(!is_error_answer(answer), answer, answer);
                }
                ImGui::SameLine();
                if (ImGui::SmallButton(tr(opened_ == name ? "Close##open" : "Open: includes, trains"))) {
                    if (opened_ == name) opened_.clear();
                    else open_placement(name);
                }
                ImGui::SameLine();
                if (ImGui::SmallButton(tr("Delete"))) {
                    std::error_code error;
                    std::filesystem::remove(route.placements_folder() / std::filesystem::path(std::u8string(name.begin(), name.end()) + u8".placement"), error);
                    if (opened_ == name) opened_.clear();
                    placements_listed_ = false;
                }
                ImGui::PopID();
            }
            ImGui::EndTable();
        }
        if (opened_.empty()) return;
        // The one opened: the placements it includes, its trains.
        ImGui::SeparatorText(opened_.c_str());
        ImGui::TextUnformatted(trf("Includes (%zu):", opened_placement_.includes.size()).c_str());
        for (std::size_t i = 0; i < opened_placement_.includes.size(); ++i) {
            ImGui::SameLine();
            const auto other = opened_placement_.includes[i];
            if (ImGui::SmallButton(trf("%s ×##inc%zu", other.c_str(), i).c_str())) {
                const auto answer = placement_include(route, opened_, other, false);
                report(!is_error_answer(answer), answer, answer);
                open_placement(opened_);
                break;
            }
        }
        ImGui::SetNextItemWidth(240.0f);
        if (ImGui::BeginCombo("##include_other", tr("include another placement"))) {
            for (const auto& other : placements_) {
                const auto& includes = opened_placement_.includes;
                if (other == opened_ || std::find(includes.begin(), includes.end(), other) != includes.end()) continue;
                if (ImGui::Selectable(other.c_str())) {
                    const auto answer = placement_include(route, opened_, other, true);
                    report(!is_error_answer(answer), answer, answer);
                    open_placement(opened_);
                    break;
                }
            }
            ImGui::EndCombo();
        }
        for (const auto& problem : opened_problems_) ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.3f, 1.0f), "%s", problem.c_str());
        if (opened_.empty()) return;
        if (ImGui::SmallButton(tr("All"))) std::fill(opened_picked_.begin(), opened_picked_.end(), 1);
        ImGui::SameLine();
        if (ImGui::SmallButton(tr("None"))) std::fill(opened_picked_.begin(), opened_picked_.end(), 0);
        static constexpr const char* kinds[] = {"STATIC", "PLAYER", "TRAFFIC", "LOOSE"};
        const char* states[] = {tr("Cold"), tr("Switched on"), tr("Running")};
        if (ImGui::BeginTable("##opened_trains", 6, ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders | ImGuiTableFlags_ScrollY, ImVec2(0.0f, 180.0f))) {
            ImGui::TableSetupColumn("");
            ImGui::TableSetupColumn(tr("No."));
            ImGui::TableSetupColumn(tr("Name"));
            ImGui::TableSetupColumn(tr("Kind"));
            ImGui::TableSetupColumn(tr("Cars"));
            ImGui::TableSetupColumn(tr("From"));
            ImGui::TableHeadersRow();
            for (std::size_t i = 0; i < opened_trains_.size(); ++i) {
                const auto& t = opened_trains_[i];
                ImGui::PushID(static_cast<int>(i));
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                bool on = opened_picked_[i] != 0;
                if (ImGui::Checkbox("##pick", &on)) opened_picked_[i] = on ? 1 : 0;
                ImGui::TableNextColumn();
                ImGui::Text("%u", t.number);
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(net::to_utf8(t.name).c_str());
                ImGui::TableNextColumn();
                ImGui::Text("%s, %s", t.kind < 4 ? kinds[t.kind] : "?", t.state < 3 ? states[t.state] : "?");
                ImGui::TableNextColumn();
                const bool chocked = std::any_of(t.cars.begin(), t.cars.end(), [](const net::PlacementCar& c) { return c.chocks() != 0; });
                ImGui::Text("%zu%s", t.cars.size(), chocked ? tr(", chocks") : "");
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(t.from.empty() ? tr("its own") : t.from.c_str());
                ImGui::PopID();
            }
            ImGui::EndTable();
        }
        const auto count = static_cast<std::size_t>(std::count(opened_picked_.begin(), opened_picked_.end(), 1));
        ImGui::BeginDisabled(count == 0);
        if (ImGui::Button(trf("Put the %zu picked", count).c_str())) {
            std::size_t put = 0;
            std::string problems;
            for (std::size_t i = 0; i < opened_trains_.size(); ++i) {
                if (!opened_picked_[i]) continue;
                const auto answer = place_cars(game, route, net::place_of(opened_trains_[i]));
                if (is_error_answer(answer)) problems += (problems.empty() ? "" : "; ") + answer;
                else ++put;
            }
            report(problems.empty(), trf("%zu of %zu trains put", put, count), problems);
        }
        ImGui::SameLine();
        ImGui::SetNextItemWidth(200.0f);
        ImGui::InputTextWithHint("##subset_name", tr("another placement's name"), subset_name_, sizeof subset_name_);
        ImGui::SameLine();
        ImGui::BeginDisabled(!net::placement_name_ok(subset_name_));
        if (ImGui::Button(tr("Save the picked as it"))) {
            net::Placement subset{.route = route.folder()};
            for (std::size_t i = 0; i < opened_trains_.size(); ++i) {
                if (!opened_picked_[i]) continue;
                auto t = opened_trains_[i];
                t.from.clear();
                subset.trains.push_back(std::move(t));
            }
            const auto written = placement_file_write(route, subset_name_, subset);
            report(written.empty(), trf("placement %s: %zu trains saved", subset_name_, subset.trains.size()), written);
            placements_listed_ = false;
        }
        ImGui::EndDisabled();
        ImGui::EndDisabled();
    }

    // The point a train's next station route is looked for from (rts_server.exe's
    // "Собрать маршрут": the last route of its queue, else the train itself),
    // the way chosen with "Направление".
    void update_current_point() {
        auto& game = s_.game();
        const auto& station_routes = s_.route().station_routes();
        current_at_.reset();
        current_rear_first_ = false;
        current_text_.clear();
        if (!selected_train_) return;
        std::optional<GameServer::SegmentSummary> last;
        for (const auto& segment : game.segments()) {
            if (segment.train == selected_train_) last = segment;
        }
        // A new train or a new end of its queue: the direction as it goes.
        const auto key = std::to_string(selected_train_) + "/" + (last ? std::to_string(last->id) : std::string("-"));
        if (key != flip_key_) {
            flip_key_ = key;
            flip_ = false;
            flip_by_hand_ = false;
            picked_.reset();
        }
        // Rear first while it runs so (driven from its rear cab), till the
        // button turns it by hand (organisers 2026-11-28). Only with nothing
        // queued: from a queue's end "back" means reversing there.
        if (!flip_by_hand_ && !last) {
            for (const auto& t : game.trains()) {
                if (t.id == selected_train_ && t.rear_first != flip_) {
                    flip_ = t.rear_first;
                    picked_.reset();
                }
            }
        }
        if (const auto from = game.next_from(selected_train_, flip_)) {
            // Those that stand set already ahead of it (from the АРМ, on a map): looked at again once a
            // second, the interlocking sets and releases them by itself.
            char place[96];
            std::snprintf(place, sizeof place, "%s %u %.1f %d", key.c_str(), from->at.node, from->at.offset, from->at.forward ? 1 : 0);
            if (const double now = ImGui::GetTime(); standing_key_ != place || now - standing_at_ >= 1.0) {
                standing_key_ = place;
                standing_at_ = now;
                standing_ = game.standing_chain(selected_train_, *from);
                avail_key_.clear();
            }
            const auto& place_from = go_on() ? standing_.end : *from;
            current_at_ = place_from.at;
            current_rear_first_ = place_from.rear_first;
            behind_ = place_from.behind;
        } else {
            standing_ = {};
        }
        if (go_on()) {
            current_text_ = trf("From the end of %s", station_routes.routes()[standing_.routes.back().route].data->name.c_str());
        } else if (last) {
            current_text_ = flip_ ? trf("From the end of %s, back (it reverses there)", last->name.c_str()) : trf("From the end of %s", last->name.c_str());
        } else {
            current_text_ = flip_ ? tr("From the train's rear (it goes rear first)") : tr("From the train's head");
        }
        // The routes from there, looked for again when the point changes.
        char text[96] = "";
        if (current_at_) std::snprintf(text, sizeof text, "%u %.1f %d %.0f", current_at_->node, current_at_->offset, current_at_->forward ? 1 : 0, behind_);
        if (text != avail_key_) {
            avail_key_ = text;
            avail_ = current_at_ ? station_routes.available(s_.route().network(), *current_at_, 60000.0, behind_) : std::vector<StationRoutes::Choice>{};
            // Main tracks first, onto a wrong track last (rts_server.exe's
            // list: green, lilac), the nearest first between.
            const auto rank = [&](const StationRoutes::Choice& c) {
                const auto& r = station_routes.routes()[c.route];
                const auto last_point = c.reverse ? r.start : r.end;
                if (last_point && (station_routes.points()[*last_point].data->flags & point_flag::wrong_way)) return 2;
                return (r.data->flags & route_flag::main_track) ? 0 : 1;
            };
            std::stable_sort(avail_.begin(), avail_.end(), [&](const auto& a, const auto& b) { return rank(a) < rank(b); });
            avail_standing_.clear();
            for (const auto& c : avail_) {
                const auto* leg = station_routes.leg_of(station_routes.routes()[c.route], c.reverse);
                avail_standing_.push_back(leg ? game.route_stands(selected_train_, *leg) : GameServer::StandsBy::nobody);
            }
        }
    }
    // The list goes on from the end of the routes standing set already ahead of the train.
    [[nodiscard]] bool go_on() const { return from_standing_ && !standing_.routes.empty(); }

    // A station route's line in the list: its station and name, from its
    // end, onto a platform track and its length, how far its start is.
    [[nodiscard]] std::string route_label(const StationRoutes::Route& r, const bool reverse, const std::optional<double> distance) const {
        const auto& station_routes = s_.route().station_routes();
        std::string label = r.data->station + ": " + r.data->name;
        if (reverse) label += tr(" (from its end)");
        const auto last_point = reverse ? r.start : r.end;
        if (last_point) {
            const auto& point = station_routes.points()[*last_point];
            if (point.data->flags & point_flag::platform) label += " [П]";
            if (point.length > 0.0) label += ' ' + trf("%.0f m", point.length);
        }
        if (distance && *distance > 50.0) label += "  " + trf("in %.1f km", *distance / 1000.0);
        return label;
    }

    // How many of the routes standing set already go before the one picked: all of them when it is
    // offered from their end (one of any station's list is queued alone).
    [[nodiscard]] std::size_t standing_before() const {
        if (!go_on() || !picked_) return 0;
        const bool offered = std::any_of(avail_.begin(), avail_.end(), [&](const auto& c) { return *picked_ == RouteChoice{c.route, c.reverse}; });
        return offered ? standing_.routes.size() : 0;
    }
    void add_picked() {
        if (picked_) queue_routes(standing_before(), true);
    }
    // Queued for the train: the first `standing` of the routes set already ahead of it, then the one
    // picked; the last holds the next one if asked.
    void queue_routes(const std::size_t standing, const bool picked) {
        if (!selected_train_) return;
        auto& game = s_.game();
        const auto& routes = s_.route().station_routes().routes();
        std::vector<GameServer::SegmentRequest> asked;
        const auto add = [&](const std::size_t route, const bool reverse) {
            asked.push_back({.train = selected_train_,
                             .route = routes[route].data->id,
                             .reverse = reverse,
                             .reversed = current_rear_first_,
                             .priority = static_cast<std::uint32_t>(priority_)});
        };
        std::string name;
        for (std::size_t k = 0; k < standing && k < standing_.routes.size(); ++k) {
            add(standing_.routes[k].route, standing_.routes[k].reverse);
            name = routes[standing_.routes[k].route].data->name;
        }
        if (picked && picked_) {
            add(picked_->route, picked_->reverse);
            name = routes[picked_->route].data->name;
        }
        if (asked.empty()) return;
        asked.back().hold = hold_;
        std::string error;
        const auto made = game.add_segments(asked, error);
        report(made.has_value(), trf("segment %u queued: %s", made.value_or(0), name.c_str()), error);
        if (made) picked_.reset();
        queued_at_ = ImGui::GetTime();
        standing_key_.clear();
    }

    // A route picked in a list: the map shows all of it and where the
    // routes are looked for from (unchanged when they are on it already).
    void pick_route(const RouteChoice choice) {
        picked_ = choice;
        const auto& station_routes = s_.route().station_routes();
        const auto* leg = station_routes.leg_of(station_routes.routes()[choice.route], choice.reverse);
        if (!leg) return;
        auto points = map_.along(*leg, 0.0, leg->length());
        if (current_at_) {
            if (const auto here = s_.route().network().point(current_at_->node, current_at_->offset)) points.push_back(*here);
        }
        map_.fit(points);
    }

    void routes_tab() {
        auto& game = s_.game();
        const auto& station_routes = s_.route().station_routes();
        std::string error;
        if (station_routes.routes().empty()) {
            ImGui::TextWrapped("%s", tr("The route database has no station routes."));
            return;
        }
        routes_tab_open_ = true;
        // The train: picked here, in "Поезда" or on the map.
        const auto trains = game.trains();
        std::string train_name = tr("a train...");
        for (const auto& t : trains) {
            if (t.id == selected_train_) train_name = trf("%u (id %u)", t.number, t.id) + (t.owner.empty() ? "" : ", " + t.owner);
        }
        if (ImGui::BeginCombo(tr("Train"), train_name.c_str())) {
            for (const auto& t : trains) {
                const auto label = trf("%u (id %u)", t.number, t.id) + (t.owner.empty() ? "" : ", " + t.owner) + "##pick" + std::to_string(t.id);
                if (ImGui::Selectable(label.c_str(), t.id == selected_train_)) selected_train_ = t.id;
            }
            ImGui::EndCombo();
        }
        update_current_point();
        static constexpr const char* states[] = {"waiting", "set", "set part of the way", "the train on it", "left"};
        // Why it waits, under it (2026-12-05): something in its way in
        // orange, its turn not come yet in grey.
        const auto wait_line = [](const GameServer::SegmentSummary& segment) {
            if ((segment.state != 0 && segment.state != 2) || segment.waits_kind == 0 || segment.waits.empty()) return;
            ImGui::PushStyleColor(ImGuiCol_Text,
                                  segment.waits_kind == 3 ? ImVec4(1.0f, 0.55f, 0.0f, 1.0f) : ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
            ui::wrapped_text(trf("waits: %s", segment.waits.c_str()).c_str());
            ImGui::PopStyleColor();
        };
        if (selected_train_) {
            // Its queue (rts_server.exe's upper list).
            ImGui::SeparatorText(tr("Its queue"));
            bool any = false;
            for (const auto& segment : game.segments()) {
                if (segment.train != selected_train_) continue;
                any = true;
                char label[32];
                std::snprintf(label, sizeof label, "%s##cancel%u", tr("Cancel"), segment.id);
                if (ImGui::SmallButton(label)) report(game.cancel_segment(segment.id, error), trf("segment %u cancelled", segment.id), error);
                ImGui::SameLine();
                ImGui::TextWrapped("%s: %s%s, %s %u/%zu", segment.station.c_str(), segment.name.c_str(), segment.reverse ? tr(" (from its end)") : "",
                                   tr(segment.state < 5 ? states[segment.state] : "?"), static_cast<unsigned>(segment.thrown), segment.junctions);
                wait_line(segment);
            }
            if (!any) ImGui::TextDisabled("%s", tr("nothing queued"));
            // What can be set next, from there, the way chosen.
            ImGui::SeparatorText(tr("Routes it can take"));
            ImGui::TextUnformatted(current_text_.c_str());
            if (ImGui::Button(flip_ ? tr("Direction: back (change)") : tr("Direction: ahead (change)"))) {
                flip_ = !flip_;
                flip_by_hand_ = true;
                picked_.reset();
            }
            if (!standing_.routes.empty() && ui::wrapped_checkbox(tr("Go on from the routes set already"), &from_standing_)) picked_.reset();
            ImGui::TextDisabled("%s", tr("green: main track; lilac: onto a wrong track; [П] a platform, then the track's length"));
            if (!standing_.routes.empty()) ImGui::TextDisabled("%s", tr("blue: set already, a click gives it to the train"));
            // The second click of a double one: the list under it is another by then.
            const bool quiet = ImGui::GetTime() - queued_at_ < 0.6;
            if (!current_at_) {
                ImGui::TextDisabled("%s", tr("the train is not on the server's track"));
            } else if (ImGui::BeginListBox("##available", ImVec2(-1.0f, 190.0f))) {
                const auto standing_row = [&](const RouteChoice& here, const GameServer::StandsBy by, const std::string& id) {
                    const auto& r = station_routes.routes()[here.route];
                    const auto label = r.data->station + ": " + r.data->name + (here.reverse ? tr(" (from its end)") : "");
                    const bool clicked = ui::standing_route_row(label.c_str(), ui::standing_route_words(static_cast<unsigned>(by)), id.c_str(), picked_ == here);
                    if (ImGui::IsItemHovered()) hovered_ = here;
                    return clicked && !quiet;
                };
                std::size_t taken = 0; // of the routes standing set already, by a click on the last of them
                for (std::size_t k = 0; go_on() && k < standing_.routes.size(); ++k) {
                    const auto& s = standing_.routes[k];
                    if (standing_row({s.route, s.reverse}, s.by, "chain" + std::to_string(k))) taken = k + 1;
                }
                if (avail_.empty()) ImGui::TextDisabled("%s", tr("none from here this way"));
                for (std::size_t n = 0; n < avail_.size(); ++n) {
                    const auto& choice = avail_[n];
                    if (n < avail_standing_.size() && avail_standing_[n] != GameServer::StandsBy::nobody) {
                        // The first one ahead of the train: a click gives it to it. Another (behind another
                        // train): as any route.
                        const RouteChoice here{choice.route, choice.reverse};
                        if (!standing_row(here, avail_standing_[n], "avail" + std::to_string(choice.route) + (choice.reverse ? "r" : ""))) continue;
                        if (!go_on() && !standing_.routes.empty() && here == RouteChoice{standing_.routes.front().route, standing_.routes.front().reverse}) {
                            taken = 1;
                        } else {
                            pick_route(here);
                            if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) add_picked();
                        }
                        continue;
                    }
                    const auto& r = station_routes.routes()[choice.route];
                    const auto last_point = choice.reverse ? r.start : r.end;
                    const bool wrong = last_point && (station_routes.points()[*last_point].data->flags & point_flag::wrong_way);
                    const bool main = (r.data->flags & route_flag::main_track) != 0;
                    const RouteChoice here{choice.route, choice.reverse};
                    if (wrong) ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.8f, 0.55f, 1.0f, 1.0f));
                    else if (main) ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.45f, 0.95f, 0.45f, 1.0f));
                    const auto label = route_label(r, choice.reverse, choice.distance) + "##avail" + std::to_string(choice.route) + (choice.reverse ? "r" : "");
                    if (ImGui::Selectable(label.c_str(), picked_ == here, ImGuiSelectableFlags_AllowDoubleClick) && !quiet) {
                        pick_route(here);
                        if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) add_picked();
                    }
                    if (ImGui::IsItemHovered()) hovered_ = here;
                    if (wrong || main) ImGui::PopStyleColor();
                }
                ImGui::EndListBox();
                if (taken != 0) queue_routes(taken, false);
            }
        } else {
            ImGui::TextDisabled("%s", tr("pick a train here, in Trains or on the map"));
        }
        ImGui::Checkbox(tr("hold the next"), &hold_);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(110.0f);
        ImGui::InputInt(tr("priority"), &priority_);
        priority_ = (std::max)(priority_, 0);
        ImGui::BeginDisabled(!picked_ || !selected_train_);
        const auto before = standing_before();
        const auto set_label = !picked_   ? std::string(tr("Set the route picked"))
                               : before ? trf("Set: %s (and those set before it: %zu)", station_routes.routes()[picked_->route].data->name.c_str(), before)
                                        : trf("Set: %s", station_routes.routes()[picked_->route].data->name.c_str());
        if (ui::wrapped_button((set_label + "##set_route").c_str())) add_picked();
        ImGui::EndDisabled();
        if (!picked_) ImGui::TextDisabled("%s", tr("pick a route in the list (the map shows it; a double click sets it)"));
        // Any route of a station, wherever the train is (a check then decides).
        if (ImGui::CollapsingHeader(tr("Every route of a station"))) {
            const char* station = station_ >= 0 && station_ < static_cast<int>(stations_.size()) ? stations_[static_cast<std::size_t>(station_)].c_str()
                                                                                              : tr("a station...");
            if (ImGui::BeginCombo(tr("Station"), station)) {
                for (std::size_t i = 0; i < stations_.size(); ++i) {
                    if (ImGui::Selectable(stations_[i].c_str(), station_ == static_cast<int>(i))) station_ = static_cast<int>(i);
                }
                ImGui::EndCombo();
            }
            ImGui::InputTextWithHint("##route_filter", tr("part of its name"), route_filter_, sizeof route_filter_);
            ImGui::Checkbox(tr("from its end"), &back_);
            if (ImGui::BeginListBox("##routes", ImVec2(-1.0f, 160.0f))) {
                const auto filter = ui::search_form(route_filter_);
                for (std::size_t i = 0; i < station_routes.routes().size(); ++i) {
                    const auto& r = station_routes.routes()[i];
                    if (station_ < 0 || r.data->station != stations_[static_cast<std::size_t>(station_)]) continue;
                    if (!filter.empty() && ui::search_form(r.data->name).find(filter) == std::string::npos) continue;
                    const bool laid = station_routes.leg_of(r, back_) != nullptr;
                    const RouteChoice here{i, back_};
                    const auto label = std::to_string(r.data->id) + "  " + route_label(r, back_, std::nullopt) + (laid ? "" : tr(" (not laid)")) + "##all" +
                                       std::to_string(i);
                    if (ImGui::Selectable(label.c_str(), picked_ == here)) pick_route(here);
                    if (ImGui::IsItemHovered()) hovered_ = here;
                }
                ImGui::EndListBox();
            }
        }
        // Every train's queue (rts_server.exe's lower list).
        ImGui::SeparatorText(tr("Every train's queue"));
        if (ImGui::BeginTable("segments", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit, ImVec2(0.0f, 0.0f))) {
            ImGui::TableSetupColumn(tr("train"));
            ImGui::TableSetupColumn(tr("station route"), ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn(tr("state"));
            ImGui::TableSetupColumn("");
            ImGui::TableHeadersRow();
            for (const auto& segment : game.segments()) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::Text("%u", segment.train);
                ImGui::TableNextColumn();
                ui::wrapped_text((segment.station + ": " + segment.name).c_str());
                wait_line(segment);
                ImGui::TableNextColumn();
                ImGui::Text("%s, %u/%zu", tr(segment.state < 5 ? states[segment.state] : "?"), static_cast<unsigned>(segment.thrown), segment.junctions);
                ImGui::TableNextColumn();
                char label[32];
                std::snprintf(label, sizeof label, "%s##cancel_all%u", tr("Cancel"), segment.id);
                if (ImGui::SmallButton(label)) report(game.cancel_segment(segment.id, error), trf("segment %u cancelled", segment.id), error);
            }
            ImGui::EndTable();
        }
    }

    // On the map while "Станционные маршруты" is open: the route picked and
    // the one under the mouse in its lists, each with an arrow at its end
    // and its name, and the point the routes are looked for from.
    void route_lines() {
        if (!routes_tab_open_) return;
        const auto& station_routes = s_.route().station_routes();
        const auto add = [&](const std::optional<RouteChoice>& choice, const ImU32 colour) {
            if (!choice) return;
            const auto* leg = station_routes.leg_of(station_routes.routes()[choice->route], choice->reverse);
            if (!leg) return;
            map_.lines.push_back({.points = map_.along(*leg, 0.0, leg->length()), .colour = colour, .width = 8.0f, .over = true});
            // And the way to it from where the routes are looked for from, thin.
            if (const auto* way = way_to(*choice)) {
                map_.lines.push_back({.points = map_.along(*way, 0.0, way->length()), .colour = (colour & 0x00FFFFFFu) | 0x90000000u, .width = 4.0f, .over = true});
            }
        };
        add(picked_, IM_COL32(230, 0, 200, 230));
        if (hovered_ != picked_) add(hovered_, IM_COL32(255, 140, 0, 230));
    }

    // The way from the point the routes are looked for from to a route's
    // start (as the walk found it, junctions any way); kept while the point
    // stays.
    const simulation::RouteLeg* way_to(const RouteChoice& choice) {
        if (!current_at_) return nullptr;
        if (ways_key_ != avail_key_) {
            ways_key_ = avail_key_;
            ways_.clear();
        }
        const auto key = std::pair{choice.route, choice.reverse};
        auto found = ways_.find(key);
        if (found == ways_.end()) {
            std::optional<simulation::RouteLeg> way;
            const auto& station_routes = s_.route().station_routes();
            const auto* leg = station_routes.leg_of(station_routes.routes()[choice.route], choice.reverse);
            const auto start = leg ? leg->at(0.0) : std::nullopt;
            if (start) {
                simulation::PathPlan plan;
                plan.name = "way to a station route";
                plan.start = *current_at_;
                plan.points = {{.kind = simulation::PlanPointKind::end, .node = start->node, .offset = start->offset}};
                auto built = simulation::build_route(s_.route().network(), plan);
                if (built.ok() && built.legs.size() == 1 && built.legs[0].length() > 1.0) way = std::move(built.legs[0]);
            }
            found = ways_.emplace(key, std::move(way)).first;
        }
        return found->second ? &*found->second : nullptr;
    }

    void draw_route_marks(ImDrawList* draw) const {
        if (!routes_tab_open_) return;
        const auto& station_routes = s_.route().station_routes();
        auto& network = s_.route().network();
        const auto mark = [&](const std::optional<RouteChoice>& choice, const ImU32 colour) {
            if (!choice) return;
            const auto& r = station_routes.routes()[choice->route];
            const auto* leg = station_routes.leg_of(r, choice->reverse);
            if (!leg || leg->length() < 1.0) return;
            const auto points = map_.along(*leg, (std::max)(0.0, leg->length() - 8.0), leg->length());
            if (points.size() < 2) return;
            const auto front = map_.screen(points.back()), rear = map_.screen(points.front());
            trackmap::draw_direction_arrow(draw, front, rear, colour, IM_COL32(20, 20, 20, 255), 20.0f);
            const auto name = r.data->station + ": " + r.data->name;
            draw->AddText(ImVec2(front.x + 14.0f, front.y - 8.0f), IM_COL32(20, 20, 20, 255), name.c_str());
        };
        mark(picked_, IM_COL32(230, 0, 200, 255));
        if (hovered_ != picked_) mark(hovered_, IM_COL32(255, 140, 0, 255));
        // Where the routes are looked for from, and which way.
        if (current_at_) {
            if (const auto pose = network.point(current_at_->node, current_at_->offset)) {
                const auto p = map_.screen(*pose);
                const float heading = pose->heading + (current_at_->forward ? 0.0f : 3.14159265f);
                const ImVec2 along(std::sin(heading), -std::cos(heading));
                draw->AddCircleFilled(p, 7.0f, IM_COL32(0, 110, 255, 255));
                draw->AddCircle(p, 7.0f, IM_COL32(255, 255, 255, 255), 0, 2.0f);
                trackmap::draw_direction_arrow(draw, ImVec2(p.x + along.x * 8.0f, p.y + along.y * 8.0f), p, IM_COL32(0, 110, 255, 255),
                                               IM_COL32(255, 255, 255, 255), 18.0f);
            }
        }
    }

    void signals_tab() {
        auto& game = s_.game();
        std::string error;
        ImGui::TextWrapped("%s", tr("A signal's own actions: right-click it on the map. Here: every signal of a type, and the defaults."));
        const char* type = type_ >= 0 && type_ < static_cast<int>(types_.size()) ? types_[static_cast<std::size_t>(type_)].c_str() : tr("a type...");
        if (ImGui::BeginCombo(tr("Signal type"), type)) {
            for (std::size_t i = 0; i < types_.size(); ++i) {
                if (ImGui::Selectable(types_[i].c_str(), type_ == static_cast<int>(i))) type_ = static_cast<int>(i);
            }
            ImGui::EndCombo();
        }
        ImGui::BeginDisabled(type_ < 0);
        std::size_t count = 0;
        const auto by_type = [&](const char* label, const simulation::UnitMode mode) {
            if (!ImGui::Button(label)) return;
            const bool ok = game.set_signal_type_mode(types_[static_cast<std::size_t>(type_)], mode, count, error);
            report(ok, trf("%zu signals of type %s: %s", count, types_[static_cast<std::size_t>(type_)].c_str(), label), error);
        };
        by_type(tr("Manual"), simulation::UnitMode::manual);
        ImGui::SameLine();
        by_type(tr("Open"), simulation::UnitMode::open);
        ImGui::SameLine();
        by_type(tr("Automatic block"), simulation::UnitMode::automatic);
        if (type_ >= 0) {
            const auto* signals = s_.route().signals();
            const formats::SignalType* found = nullptr;
            if (signals) {
                for (const auto& head : signals->heads()) {
                    if (head.type && head.type->name == types_[static_cast<std::size_t>(type_)]) found = head.type;
                }
            }
            bool shown = found && signals->shown_as_normal(*found);
            if (ImGui::Checkbox(tr("Shown as a train signal"), &shown)) {
                const bool ok = game.set_signal_type_shown(types_[static_cast<std::size_t>(type_)], shown, count, error);
                report(ok, trf(shown ? "type %s is shown as a train signal" : "type %s is not shown as a train signal", types_[static_cast<std::size_t>(type_)].c_str()), error);
            }
        }
        ImGui::EndDisabled();
        ImGui::SeparatorText(tr("Defaults"));
        if (ImGui::Button(tr("Restore the defaults"))) report(game.restore_signal_defaults(error), tr("every signal back to its defaults"), error);
        if (ImGui::Button(tr("Set as the defaults"))) report(game.set_signal_defaults(error), tr("every signal's defaults are its mode and aspect now"), error);
        if (ImGui::Button(tr("Save the route database"))) {
            std::string result;
            const bool ok = s_.route().save_signal_defaults(result);
            report(ok, result, result);
        }
        ImGui::TextWrapped("%s", trf("Saved into %s (the installation is not touched).", utf8_path(s_.route().saved_database_path()).c_str()).c_str());
    }

    // The works (docs/cargo.md, "Works"): what each makes of what, what it
    // has (typed anew: so much from now on), and the host's own: added,
    // changed, removed.
    void works_part(const ImGuiTableFlags flags) {
        auto& game = s_.game();
        if (!game.has_industries()) return;
        ImGui::SeparatorText(tr("Works"));
        const auto& all = game.works().works();
        const auto& plan = s_.route().works_plan().works;
        // OPENRTS_SERVER_WORKS=<n> (automated captures): the n-th's form open, 0 a new one's.
        static bool first = true;
        if (const char* form = std::getenv("OPENRTS_SERVER_WORKS"); form && std::exchange(first, false)) {
            const auto n = static_cast<std::size_t>(std::strtoul(form, nullptr, 10));
            if (n >= 1 && n <= plan.size()) works_form_ = WorksForm{.place = n - 1, .works = plan[n - 1]};
            else works_form_ = WorksForm{.works = {.recipes = {{}}}};
        }
        if (works_told_ != &s_.route()) {
            works_told_ = &s_.route();
            works_left_out_.clear();
            (void)s_.route().works(&works_left_out_);
        }
        for (std::size_t n = 0; n < plan.size(); ++n) {
            if (works_form_ && works_form_->place == n) {
                works_form();
                continue;
            }
            const auto found = std::find_if(all.begin(), all.end(), [&](const auto& one) { return one.name == plan[n].name; });
            const bool stands = found != all.end();
            const industry::Works none{.name = plan[n].name};
            const auto& works = stands ? *found : none;
            const auto w = static_cast<std::size_t>(found - all.begin());
            ImGui::PushID(static_cast<int>(n));
            ImGui::TextUnformatted(works.name.c_str());
            for (const auto& why : works_left_out_)
                if (!stands && why.starts_with(works.name + ": ")) ImGui::TextWrapped("%s", trf("left out: %s", why.substr(works.name.size() + 2).c_str()).c_str());
            for (const auto& recipe : works.recipes) {
                std::string missing;
                for (const auto& part : recipe.takes)
                    if (works.cargoes[part.cargo].mass <= 0.0) missing += (missing.empty() ? "" : ", ") + works_cargo_text(game, works.cargoes[part.cargo]);
                ImGui::TextWrapped("%s \xE2\x80\x94 %s", recipe_text(game, works, recipe).c_str(),
                                  missing.empty() ? tr("working") : trf("waits for %s", missing.c_str()).c_str());
            }
            if (stands && ImGui::BeginTable("stock", 2, (flags & ~ImGuiTableFlags_ScrollX) | ImGuiTableFlags_NoHostExtendX)) {
                ImGui::TableSetupColumn(tr("cargo"));
                ImGui::TableSetupColumn(tr("in stock, t"));
                ImGui::TableHeadersRow();
                for (std::size_t c = 0; c < works.cargoes.size(); ++c) {
                    ImGui::PushID(static_cast<int>(c));
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted(works_cargo_text(game, works.cargoes[c]).c_str());
                    ImGui::TableNextColumn();
                    double tonnes = works.cargoes[c].mass / 1000.0;
                    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 9.0f);
                    if (ImGui::InputDouble("##t", &tonnes, 0.0, 0.0, "%.1f", ImGuiInputTextFlags_EnterReturnsTrue)) game.set_works_stock(w, c, tonnes * 1000.0);
                    ImGui::PopID();
                }
                ImGui::EndTable();
            }
            if (ImGui::Button(tr("Change it"))) works_form_ = WorksForm{.place = n, .works = plan[n]};
            ui::same_line_for(tr("Remove"));
            const bool remove = ImGui::Button(tr("Remove"));
            ImGui::PopID();
            if (remove) {
                auto rest = plan;
                rest.erase(rest.begin() + static_cast<std::ptrdiff_t>(n));
                works_form_.reset();
                change_works(std::move(rest));
                return; // the works are others now
            }
            ImGui::Spacing();
        }
        if (works_form_) {
            if (!works_form_->place) works_form();
            return;
        }
        if (ImGui::Button(tr("Add a works"))) works_form_ = WorksForm{.works = {.recipes = {{}}}};
        if (s_.route().works_by_host()) {
            ui::same_line_for(tr("As the route has them"));
            if (ImGui::Button(tr("As the route has them"))) change_works(std::nullopt);
        }
    }

    // The works set anew: written, set up, told to the players.
    void change_works(std::optional<std::vector<industry::WorksPlan::Works>> works) {
        auto problem = s_.route().set_works(std::move(works));
        works_left_out_.clear();
        s_.game().set_works(s_.route().works(&works_left_out_));
        for (const auto& one : works_left_out_) problem += (problem.empty() ? "" : "; ") + trf("works: left out: %s", one.c_str());
        report(problem.empty(), tr("the works are changed"), problem);
    }

    // A cargo to choose: the groups, the poured kinds, RTSObjects.dat's.
    [[nodiscard]] std::string works_cargo_name(const std::string& id) const {
        const auto same = [&](const auto& one) { return core::fold_case(one.id) == core::fold_case(id); };
        const auto& groups = s_.route().works_plan().groups;
        if (const auto g = std::find_if(groups.begin(), groups.end(), same); g != groups.end()) return g->name.empty() ? g->id : g->name;
        const auto& objects = s_.route().industries()->objects;
        if (s_.route().industries()->kinds.find(std::string_view(id))) return s_.game().cargo_name(id);
        if (const auto o = std::find_if(objects.begin(), objects.end(), same); o != objects.end()) return o->name;
        return id;
    }
    void works_cargo_combo(std::string& id) {
        ImGui::SetNextItemWidth((std::min)(ImGui::GetFontSize() * 18.0f, ImGui::GetContentRegionAvail().x * 0.5f));
        if (!ImGui::BeginCombo("##cargo", id.empty() ? tr("cargo") : works_cargo_name(id).c_str())) return;
        if (ImGui::IsWindowAppearing()) {
            works_filter_[0] = 0;
            ImGui::SetKeyboardFocusHere();
        }
        ImGui::SetNextItemWidth(-FLT_MIN);
        ImGui::InputTextWithHint("##filter", tr("search"), works_filter_, sizeof works_filter_);
        const auto wanted = core::fold_case(works_filter_);
        const auto offer = [&](const std::string& one) {
            const auto name = works_cargo_name(one);
            if (!wanted.empty() && core::fold_case(name).find(wanted) == std::string::npos && core::fold_case(one).find(wanted) == std::string::npos) return;
            if (ImGui::Selectable((name + "##" + one).c_str(), core::fold_case(one) == core::fold_case(id))) id = one;
        };
        for (const auto& group : s_.route().works_plan().groups) offer(group.id);
        for (const auto& kind : s_.route().industries()->kinds.all()) offer(kind.id);
        for (const auto& object : s_.route().industries()->objects) offer(object.id);
        ImGui::EndCombo();
    }

    void works_form() {
        auto& form = *works_form_;
        auto& works = form.works;
        ImGui::PushID("works_form");
        ImGui::SeparatorText(form.place ? tr("Change the works") : tr("A new works"));
        if (!form.typed) {
            std::snprintf(form.name, sizeof form.name, "%s", works.name.c_str());
            form.typed = true;
        }
        ImGui::SetNextItemWidth((std::min)(ImGui::GetFontSize() * 22.0f, ImGui::GetContentRegionAvail().x * 0.7f));
        ImGui::InputText(tr("name"), form.name, sizeof form.name);
        const auto place_name = [](const RoutePlace& p) { return ui::work_place_text(p.name, p.tracks) + (p.purpose.empty() ? "" : " (" + p.purpose + ")"); };
        const auto places = s_.game().work_places();
        ImGui::TextUnformatted(tr("Its places:"));
        for (std::size_t i = 0; i < works.places.size(); ++i) {
            ImGui::PushID(static_cast<int>(i));
            const auto known = std::find_if(places.begin(), places.end(), [&](const auto& p) {
                return core::fold_case(p.key) == core::fold_case(works.places[i]) || core::fold_case(place_name(p)) == core::fold_case(works.places[i]);
            });
            if (ImGui::SmallButton("X")) {
                works.places.erase(works.places.begin() + static_cast<std::ptrdiff_t>(i));
                ImGui::PopID();
                break;
            }
            ImGui::SameLine();
            ImGui::TextUnformatted(known == places.end() ? works.places[i].c_str() : place_name(*known).c_str());
            ImGui::PopID();
        }
        ImGui::SetNextItemWidth((std::min)(ImGui::GetFontSize() * 22.0f, ImGui::GetContentRegionAvail().x * 0.7f));
        if (ImGui::BeginCombo("##place", tr("add a place"))) {
            for (const auto& p : places) {
                if (std::find(works.places.begin(), works.places.end(), p.key) != works.places.end()) continue;
                ImGui::PushID(static_cast<int>(p.number));
                if (ImGui::Selectable(place_name(p).c_str())) works.places.push_back(p.key);
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
        const auto parts = [&](std::vector<industry::WorksPlan::Part>& list, const char* title, const char* add) {
            ImGui::PushID(title);
            ImGui::TextUnformatted(title);
            for (std::size_t i = 0; i < list.size(); ++i) {
                ImGui::PushID(static_cast<int>(i));
                if (ImGui::SmallButton("X")) {
                    list.erase(list.begin() + static_cast<std::ptrdiff_t>(i));
                    ImGui::PopID();
                    break;
                }
                ImGui::SameLine();
                works_cargo_combo(list[i].cargo);
                ImGui::SameLine();
                double tonnes = list[i].mass / 1000.0;
                ImGui::SetNextItemWidth(ImGui::GetFontSize() * 5.0f);
                if (ImGui::InputDouble(tr("t"), &tonnes, 0.0, 0.0, "%.1f")) list[i].mass = std::clamp(tonnes, 0.0, 1.0e6) * 1000.0;
                ImGui::PopID();
            }
            if (ImGui::SmallButton(add)) list.push_back({.mass = 60000.0});
            ImGui::PopID();
        };
        for (std::size_t r = 0; r < works.recipes.size(); ++r) {
            auto& recipe = works.recipes[r];
            ImGui::PushID(static_cast<int>(r));
            ImGui::Separator();
            parts(recipe.takes, tr("Raw material:"), tr("Add what it takes"));
            parts(recipe.gives, tr("Products:"), tr("Add what it makes"));
            // Not typed: a car of 60 t in a quarter of an hour.
            double minutes = (recipe.seconds > 0.0 ? recipe.seconds : industry::usual_seconds(recipe)) / 60.0;
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 5.0f);
            if (ImGui::InputDouble(tr("minutes for all of it"), &minutes, 0.0, 0.0, "%.1f")) recipe.seconds = std::clamp(minutes, 0.1, 1.0e5) * 60.0;
            if (works.recipes.size() > 1 && ImGui::SmallButton(tr("Remove the recipe"))) {
                works.recipes.erase(works.recipes.begin() + static_cast<std::ptrdiff_t>(r));
                ImGui::PopID();
                break;
            }
            ImGui::PopID();
        }
        ImGui::Separator();
        if (ImGui::SmallButton(tr("One more recipe"))) works.recipes.push_back({});
        ImGui::Separator();
        parts(works.stock, tr("In stock at first:"), tr("Add to the stock"));
        works.name = form.name;
        if (ImGui::Button(tr("Save"))) save_works_form();
        ui::same_line_for(tr("Cancel"));
        if (ImGui::Button(tr("Cancel"))) works_form_.reset();
        ImGui::PopID();
    }

    void save_works_form() {
        auto works = works_form_->works;
        for (auto& recipe : works.recipes) {
            for (auto* list : {&recipe.takes, &recipe.gives}) std::erase_if(*list, [](const auto& p) { return p.cargo.empty() || p.mass < 1.0; });
            if (!(recipe.seconds > 0.0)) recipe.seconds = industry::usual_seconds(recipe);
        }
        std::erase_if(works.recipes, [](const auto& r) { return r.takes.empty() && r.gives.empty(); });
        std::erase_if(works.stock, [](const auto& p) { return p.cargo.empty() || p.mass < 1.0; });
        auto all = s_.route().works_plan().works;
        const auto same = std::find_if(all.begin(), all.end(), [&](const auto& w) { return core::fold_case(w.name) == core::fold_case(works.name); });
        const bool taken = same != all.end() && (!works_form_->place || static_cast<std::size_t>(same - all.begin()) != *works_form_->place);
        const char* wrong = works.name.empty()      ? tr("the works needs a name")
                            : taken                 ? tr("there is another works of that name")
                            : works.places.empty()  ? tr("the works needs a place")
                            : works.recipes.empty() ? tr("the works needs a cargo with its tonnes")
                                                    : nullptr;
        if (wrong) {
            report(false, wrong, wrong);
            return;
        }
        if (works_form_->place && *works_form_->place < all.size()) all[*works_form_->place] = std::move(works);
        else all.push_back(std::move(works));
        works_form_.reset();
        change_works(std::move(all));
    }

    // The open stores (docs/cargo.md): how full each is, set by the slider;
    // a works' own is as full as that has in stock.
    void stores_table(const ImGuiTableFlags flags) {
        auto& game = s_.game();
        const auto& stocks = game.stores();
        if (stocks.empty()) return;
        ImGui::SeparatorText(tr("Open stores"));
        const auto rows = (std::min)(stocks.stores().size(), std::size_t{8}) + 1;
        if (ImGui::BeginTable("open_stores", 3, flags | ImGuiTableFlags_ScrollY,
                              ImVec2(0.0f, static_cast<float>(rows + 1) * ImGui::GetFrameHeightWithSpacing()))) {
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableSetupColumn(tr("cargo"));
            ImGui::TableSetupColumn(tr("filled"));
            ImGui::TableSetupColumn(tr("there, t"));
            ImGui::TableHeadersRow();
            for (std::size_t i = 0; i < stocks.stores().size(); ++i) {
                ImGui::PushID(static_cast<int>(i));
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(store_text(game, s_.route(), i).c_str());
                ImGui::TableNextColumn();
                float percent = static_cast<float>(stocks.share(i) * 100.0);
                ImGui::SetNextItemWidth(ImGui::GetFontSize() * 10.0f);
                if (game.store_of_works(i)) ImGui::Text("%.0f %%", percent);
                else if (ImGui::SliderFloat("##share", &percent, 0.0f, 100.0f, "%.0f %%", ImGuiSliderFlags_AlwaysClamp)) game.set_store(i, percent / 100.0);
                ImGui::TableNextColumn();
                if (const double capacity = stocks.stores()[i].capacity; capacity > 0.0) ImGui::Text("%.0f", stocks.share(i) * capacity / 1000.0);
                ImGui::PopID();
            }
            ImGui::EndTable();
        }
    }

    // The industry's statistics (docs/server.md, "Industry statistics"):
    // each player's work at the pickups and the loaded cars his trains ran,
    // the total by cargo, where the files are, counting anew.
    void industry_tab() {
        auto& game = s_.game();
        const auto& stats = game.industry();
        ImGui::TextWrapped(tr("Counted since %s. Loaded and unloaded: by the player who worked the pickup. Moved: the loaded cars a player's "
                              "train ran 200 m or more (each loading once). Tonne-km: the loads' tonnes times the kilometres his trains ran them."),
                           stats.since().c_str());
        const auto folder = std::filesystem::path(s_.route().industry_folder()).make_preferred().u8string();
        ImGui::TextWrapped(tr("Written every 30 s while it changes, as statistics.json and statistics.csv (for a spreadsheet) in %s"),
                           std::string(folder.begin(), folder.end()).c_str());
        if (ImGui::Button(tr("Count anew (the old ones kept in a file)"))) {
            const auto answer = reset_industry(game, s_.route());
            report(!is_error_answer(answer), answer, answer);
        }
        const auto tonnes = [](const double kg, const std::uint32_t cars) {
            char text[64];
            std::snprintf(text, sizeof text, "%.1f (%u)", kg / 1000.0, cars);
            return std::string(text);
        };
        const auto row = [&](const std::string& who, const IndustryRecord& r) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(who.c_str());
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(tonnes(r.loaded_kg, r.cars_loaded).c_str());
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(tonnes(r.unloaded_kg, r.cars_unloaded).c_str());
            ImGui::TableNextColumn();
            ImGui::Text("%u", r.cars_moved);
            ImGui::TableNextColumn();
            ImGui::Text("%.1f", r.tonne_km);
        };
        const auto flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders | ImGuiTableFlags_ScrollX | ImGuiTableFlags_SizingFixedFit;
        works_part(flags);
        stores_table(flags);
        if (stats.players().empty()) {
            ImGui::TextWrapped("%s", tr("Nothing loaded, unloaded or run yet."));
        } else if (ImGui::BeginTable("industry", 5, flags | ImGuiTableFlags_ScrollY, ImVec2(0.0f, 300.0f))) {
            ImGui::TableSetupScrollFreeze(1, 1);
            ImGui::TableSetupColumn(tr("player"));
            ImGui::TableSetupColumn(tr("loaded, t (cars)"));
            ImGui::TableSetupColumn(tr("unloaded, t (cars)"));
            ImGui::TableSetupColumn(tr("loaded cars moved"));
            ImGui::TableSetupColumn(tr("tonne-km"));
            ImGui::TableHeadersRow();
            for (const auto& [nick, r] : stats.players()) row(nick, r);
            row(tr("Total"), stats.total());
            ImGui::EndTable();
        }
        const auto sum = stats.total();
        if (sum.cargo.empty()) return;
        ImGui::SeparatorText(tr("By cargo"));
        if (ImGui::BeginTable("industry_cargo", 3, flags)) {
            ImGui::TableSetupColumn(tr("cargo"));
            ImGui::TableSetupColumn(tr("loaded, t"));
            ImGui::TableSetupColumn(tr("unloaded, t"));
            ImGui::TableHeadersRow();
            for (const auto& [cargo, mass] : sum.cargo) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(game.cargo_name(cargo).c_str());
                ImGui::TableNextColumn();
                ImGui::Text("%.1f", mass.loaded_kg / 1000.0);
                ImGui::TableNextColumn();
                ImGui::Text("%.1f", mass.unloaded_kg / 1000.0);
            }
            ImGui::EndTable();
        }
    }

    // Each connection's traffic sampled once a second (the user,
    // 2026-12-21: the server did not show traffic per player): the counts
    // then and a second before, for the rates.
    void sample_traffic() {
        const double now = ImGui::GetTime();
        if (now - traffic_at_ < 1.0) return;
        traffic_span_ = traffic_at_ > 0.0 ? now - traffic_at_ : 0.0;
        traffic_at_ = now;
        traffic_before_ = std::move(traffic_now_);
        traffic_now_.clear();
        for (const auto& t : s_.traffic()) traffic_now_[t.connection] = t;
    }

    void players_tab() {
        auto& game = s_.game();
        std::string error;
        sample_traffic();
        // The traffic's columns make the table wider than the window: it
        // scrolls sideways (no text past the window's edge).
        if (ImGui::BeginTable("users", 9, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_ScrollX | ImGuiTableFlags_SizingFixedFit,
                              ImVec2(0.0f, 240.0f))) {
            ImGui::TableSetupScrollFreeze(1, 1);
            ImGui::TableSetupColumn(tr("nick"));
            ImGui::TableSetupColumn(tr("state"));
            ImGui::TableSetupColumn(tr("trains"));
            ImGui::TableSetupColumn(tr("in, KB/s"));
            ImGui::TableSetupColumn(tr("out, KB/s"));
            ImGui::TableSetupColumn(tr("packets/s in / out"));
            ImGui::TableSetupColumn(tr("in, MB in all"));
            ImGui::TableSetupColumn(tr("out, MB in all"));
            ImGui::TableSetupColumn(tr("address"));
            ImGui::TableHeadersRow();
            for (const auto& user : game.users()) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                if (ImGui::Selectable((user.nick + "##user").c_str(), player_ == user.nick, ImGuiSelectableFlags_SpanAllColumns)) player_ = user.nick;
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(user.console ? tr("dispatcher") : !user.connected ? tr("away") : user.playing ? tr("playing") : tr("in the menu"));
                ImGui::TableNextColumn();
                std::string trains;
                for (const auto t : user.trains) trains += (trains.empty() ? "" : ", ") + std::to_string(t);
                ImGui::TextUnformatted(trains.c_str());
                // His connection's traffic: the rates over the last second, the totals since it opened.
                const auto now = user.connection != 0 ? traffic_now_.find(user.connection) : traffic_now_.end();
                const auto before = user.connection != 0 ? traffic_before_.find(user.connection) : traffic_before_.end();
                const bool rates = now != traffic_now_.end() && before != traffic_before_.end() && traffic_span_ > 0.0;
                const auto rate = [&](const std::uint64_t a, const std::uint64_t b) { return b >= a ? static_cast<double>(b - a) / traffic_span_ : 0.0; };
                ImGui::TableNextColumn();
                if (rates) ImGui::Text("%.1f", rate(before->second.bytes_in, now->second.bytes_in) / 1024.0);
                ImGui::TableNextColumn();
                if (rates) ImGui::Text("%.1f", rate(before->second.bytes_out, now->second.bytes_out) / 1024.0);
                ImGui::TableNextColumn();
                if (rates)
                    ImGui::Text("%.0f / %.0f", rate(before->second.packets_in, now->second.packets_in), rate(before->second.packets_out, now->second.packets_out));
                ImGui::TableNextColumn();
                if (now != traffic_now_.end()) ImGui::Text("%.2f", now->second.bytes_in / (1024.0 * 1024.0));
                ImGui::TableNextColumn();
                if (now != traffic_now_.end()) ImGui::Text("%.2f", now->second.bytes_out / (1024.0 * 1024.0));
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(user.address.c_str());
            }
            ImGui::EndTable();
        }
        ImGui::InputTextWithHint("##message", tr("a message"), message_, sizeof message_);
        const auto send = [&](const std::string& to) {
            const std::string text(message_);
            if (text.empty()) return;
            const bool ok = game.message(to, net::from_utf8(text), error);
            report(ok, trf("message to %s: %s", to == "*" ? tr("everyone") : to.c_str(), text.c_str()), error);
            if (ok) message_[0] = 0;
        };
        ImGui::BeginDisabled(player_.empty());
        if (ImGui::Button(tr("To the player"))) send(player_);
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button(tr("To everyone"))) send("*");
        ImGui::BeginDisabled(player_.empty());
        if (ImGui::Button(tr("Drop the player"))) report(game.kick(player_, error), trf("%s dropped", player_.c_str()), error);
        ImGui::EndDisabled();
    }

    // The game's clock and weather for everyone (openRTS's players and
    // consoles at once; RTS's: the time, the weather of their login).
    // The line, as RTS's console "Электроснабжение": the substations (on or
    // off, voltage, what the trains draw by phase) and the electrosections
    // (their supply type now; a section with several sources fed from one
    // of them, which at a station of two kinds of current is its kind; any
    // one as the route has it or off). Every change goes to the players.
    // A track retarder's point set for everyone: every 0.1 s of a drag and
    // as it ends (the server sends each to the players and consoles).
    void set_retarder(const std::uint32_t retarder, const std::uint32_t point, const float setting, const bool done) {
        const double now = ImGui::GetTime();
        if (!done && retarder_sent_at_ >= 0.0 && now - retarder_sent_at_ < 0.1) {
            // Shown at once, sent with the next.
            if (auto* retarders = s_.route().network().retarders()) retarders->set(retarder, point, setting);
            return;
        }
        retarder_sent_at_ = done ? -1.0 : now;
        std::string error;
        if (!s_.game().set_retarder(retarder, static_cast<int>(point), setting, error)) report(false, {}, error);
    }

    // The hump's track retarders: what the map shows, how they are set, and
    // each one's points with a slider.
    // ---- the points where trains appear (spawn_points.hpp) ----
    [[nodiscard]] std::optional<SpawnPoints::Row> spawn_row(const std::uint32_t id) const {
        for (auto& row : s_.spawn_points().rows())
            if (row.point.id == id) return std::move(row);
        return std::nullopt;
    }
    void change_spawn_point(const SpawnPoint& point) {
        std::string error;
        if (!s_.spawn_points().change(point, error)) report(false, {}, error);
    }
    void add_spawn_point(const simulation::TrackLocation& at) {
        std::string error;
        const auto id = s_.spawn_points().add({.node = at.node, .offset = at.offset, .forward = at.forward}, error);
        report(id.has_value(), id ? trf("point %u is put", static_cast<unsigned>(*id)) : std::string(), error);
        if (!id) return;
        selected_point_ = *id;
        show_tab("spawn");
    }
    void remove_spawn_point(const std::uint32_t id) {
        report(s_.spawn_points().remove(id), trf("point %u is removed, its trains stay", static_cast<unsigned>(id)), {});
        if (selected_point_ == id) selected_point_ = 0;
    }
    void spawn_now(const std::uint32_t id) {
        const auto answer = s_.spawn_points().place_now(id);
        if (is_error_answer(answer)) {
            set_status(answer, true);
            log(status_);
        } else {
            report(true, answer, {});
        }
    }
    [[nodiscard]] std::uint32_t spawn_point_at(const ImVec2 mouse) const {
        std::uint32_t found = 0;
        float nearest = 14.0f;
        for (const auto& row : s_.spawn_points().rows()) {
            const auto at = s_.route().network().point(row.point.node, row.point.offset);
            if (!at) continue;
            const auto p = map_.screen(*at);
            const float d = std::hypot(p.x - mouse.x, p.y - mouse.y);
            if (d > nearest) continue;
            nearest = d;
            found = row.point.id;
        }
        return found;
    }
    // Each point: where its trains' front stands and the way they face, its
    // name, how many of its trains there are.
    void draw_spawn_points(ImDrawList* draw) const {
        for (const auto& row : s_.spawn_points().rows()) {
            const auto pose = s_.route().network().point(row.point.node, row.point.offset);
            if (!pose) continue;
            const auto p = map_.screen(*pose);
            const float heading = pose->heading + (row.point.forward ? 0.0f : 3.14159265f);
            const ImVec2 along(std::sin(heading), -std::cos(heading));
            const ImU32 colour = row.trouble ? IM_COL32(210, 60, 40, 255) : row.point.on ? IM_COL32(0, 140, 130, 255) : IM_COL32(120, 120, 120, 255);
            const ImU32 rim = row.point.id == selected_point_ ? IM_COL32(255, 200, 0, 255) : IM_COL32(255, 255, 255, 255);
            draw->AddCircleFilled(p, 8.0f, colour);
            draw->AddCircle(p, 8.0f, rim, 0, 2.5f);
            trackmap::draw_direction_arrow(draw, ImVec2(p.x + along.x * 9.0f, p.y + along.y * 9.0f), p, colour, rim, 18.0f);
            const auto text = row.title + (row.point.on ? " " + std::to_string(row.there) + "/" + std::to_string(row.point.keep) : std::string());
            const auto size = ImGui::CalcTextSize(text.c_str());
            const ImVec2 at(p.x - 18.0f - size.x, p.y - size.y * 0.5f); // on the left: its train's own name is on the right
            draw->AddRectFilled(ImVec2(at.x - 4.0f, at.y - 2.0f), ImVec2(at.x + size.x + 4.0f, at.y + size.y + 2.0f), IM_COL32(255, 255, 255, 215), 3.0f);
            draw->AddText(at, colour, text.c_str());
        }
    }
    void spawn_point_menu() {
        const auto row = spawn_row(menu_point_);
        if (!row) {
            ImGui::TextDisabled("%s", tr("nothing here"));
            return;
        }
        ImGui::TextDisabled("%s", row->title.c_str());
        ImGui::TextDisabled("%s", row->state.c_str());
        if (ImGui::MenuItem(tr("Put a train now"))) spawn_now(row->point.id);
        auto point = row->point;
        if (ImGui::MenuItem(tr("Trains come by themselves"), nullptr, point.on)) {
            point.on = !point.on;
            change_spawn_point(point);
        }
        if (ImGui::MenuItem(tr("Turn round"))) {
            point.forward = !point.forward;
            change_spawn_point(point);
        }
        if (ImGui::MenuItem(tr("Settings"))) {
            selected_point_ = point.id;
            show_tab("spawn");
        }
        if (ImGui::MenuItem(tr("Remove the point"))) remove_spawn_point(point.id);
    }
    // ---- the points where they leave the map (exit_points.hpp) ----
    [[nodiscard]] std::optional<ExitPoints::Row> exit_row(const std::uint32_t id) const {
        for (auto& row : s_.exit_points().rows())
            if (row.point.id == id) return std::move(row);
        return std::nullopt;
    }
    void change_exit(const ExitPoint& point) {
        std::string error;
        if (!s_.exit_points().change(point, error)) report(false, {}, error);
    }
    void add_exit(const simulation::TrackLocation& at) {
        std::string error;
        const bool forward = way_out(s_.route().network(), at.node, at.offset).value_or(at.forward);
        const auto id = s_.exit_points().add({.node = at.node, .offset = at.offset, .forward = forward}, error);
        report(id.has_value(), id ? trf("exit %u is put", static_cast<unsigned>(*id)) : std::string(), error);
        if (!id) return;
        selected_exit_ = *id;
        show_tab("spawn");
    }
    void remove_exit(const std::uint32_t id) {
        std::string error;
        const bool done = s_.exit_points().remove(id, error);
        report(done, trf("exit %u is removed", static_cast<unsigned>(id)), error);
        if (done && selected_exit_ == id) selected_exit_ = 0;
    }
    [[nodiscard]] std::uint32_t exit_at(const ImVec2 mouse) const {
        std::uint32_t found = 0;
        float nearest = 14.0f;
        for (const auto& row : s_.exit_points().rows()) {
            const auto at = s_.route().network().point(row.point.node, row.point.offset);
            if (!at) continue;
            const auto p = map_.screen(*at);
            const float d = std::hypot(p.x - mouse.x, p.y - mouse.y);
            if (d > nearest) continue;
            nearest = d;
            found = row.point.id;
        }
        return found;
    }
    // Each: a square with an arrow the way out, its name.
    void draw_exits(ImDrawList* draw) const {
        for (const auto& row : s_.exit_points().rows()) {
            const auto pose = s_.route().network().point(row.point.node, row.point.offset);
            if (!pose) continue;
            const auto p = map_.screen(*pose);
            const float heading = pose->heading + (row.point.forward ? 0.0f : 3.14159265f);
            const ImVec2 along(std::sin(heading), -std::cos(heading));
            const ImU32 colour = row.point.on ? IM_COL32(150, 60, 170, 255) : IM_COL32(120, 120, 120, 255);
            const ImU32 rim = row.point.id == selected_exit_ ? IM_COL32(255, 200, 0, 255) : IM_COL32(255, 255, 255, 255);
            draw->AddRectFilled(ImVec2(p.x - 7.0f, p.y - 7.0f), ImVec2(p.x + 7.0f, p.y + 7.0f), colour, 2.0f);
            draw->AddRect(ImVec2(p.x - 7.0f, p.y - 7.0f), ImVec2(p.x + 7.0f, p.y + 7.0f), rim, 2.0f, 0, 2.5f);
            trackmap::draw_direction_arrow(draw, ImVec2(p.x + along.x * 9.0f, p.y + along.y * 9.0f), p, colour, rim, 18.0f);
            const auto size = ImGui::CalcTextSize(row.title.c_str());
            const ImVec2 at(p.x - 18.0f - size.x, p.y - size.y * 0.5f);
            draw->AddRectFilled(ImVec2(at.x - 4.0f, at.y - 2.0f), ImVec2(at.x + size.x + 4.0f, at.y + size.y + 2.0f), IM_COL32(255, 255, 255, 215), 3.0f);
            draw->AddText(at, colour, row.title.c_str());
        }
    }
    [[nodiscard]] static std::string exit_state(const ExitPoints::Row& row) {
        return trf("gone: trains %u, cars %u; cars going: %u", static_cast<unsigned>(row.trains), static_cast<unsigned>(row.cars), static_cast<unsigned>(row.going));
    }
    void exit_menu() {
        const auto row = exit_row(menu_exit_);
        if (!row) {
            ImGui::TextDisabled("%s", tr("nothing here"));
            return;
        }
        ImGui::TextDisabled("%s", row->title.c_str());
        ImGui::TextDisabled("%s", exit_state(*row).c_str());
        auto point = row->point;
        if (ImGui::MenuItem(tr("Trains leave here"), nullptr, point.on)) {
            point.on = !point.on;
            change_exit(point);
        }
        if (ImGui::MenuItem(tr("Turn round"))) {
            point.forward = !point.forward;
            change_exit(point);
        }
        if (ImGui::MenuItem(tr("Settings"))) {
            selected_exit_ = point.id;
            show_tab("spawn");
        }
        if (point.label.empty() && ImGui::MenuItem(tr("Remove the point"))) remove_exit(point.id);
    }
    void exits_part() {
        auto& exits = s_.exit_points();
        ImGui::SeparatorText(tr("Where trains leave the map"));
        // OPENRTS_SERVER_TAB=exits (automated captures): scrolled to, the first one picked and shown on the map.
        static bool first = [] {
            const char* tab = std::getenv("OPENRTS_SERVER_TAB");
            return tab && std::string(tab) == "exits";
        }();
        if (first) {
            ImGui::SetScrollHereY(0.0f);
            if (const auto all = exits.rows(); frames_ > 3 && !all.empty()) {
                first = false;
                selected_exit_ = all.front().point.id;
                if (const auto at = s_.route().network().point(all.front().point.node, all.front().point.offset)) map_.centre_on(*at, 1.0);
                seen_train_ = true;
            }
        }
        bool random = exits.random();
        if (ImGui::Checkbox(tr("Cars' destinations at random"), &random)) exits.set_random(random);
        const auto rows = exits.rows();
        if (rows.empty()) ImGui::TextWrapped("%s", tr("No points. Right-click a track on the map: \"Point where trains leave\"."));
        for (const auto& row : rows) {
            ImGui::PushID(static_cast<int>(row.point.id));
            if (ImGui::Selectable(row.title.c_str(), row.point.id == selected_exit_)) selected_exit_ = row.point.id;
            ImGui::TextWrapped("%s", (row.point.on ? exit_state(row) : std::string(tr("off (an exit)")) + "; " + exit_state(row)).c_str());
            if (row.point.id == selected_exit_) {
                ImGui::Indent();
                exit_settings(row);
                ImGui::Unindent();
            }
            ImGui::PopID();
        }
    }
    void exit_settings(const ExitPoints::Row& row) {
        auto point = row.point;
        if (ImGui::Checkbox(tr("Trains leave here"), &point.on)) change_exit(point);
        if (point.label.empty()) {
            if (exit_named_ != point.id || !exit_typing_) {
                exit_named_ = point.id;
                std::snprintf(exit_name_, sizeof exit_name_, "%s", point.name.c_str());
            }
            ImGui::SetNextItemWidth((std::min)(260.0f, ImGui::GetContentRegionAvail().x * 0.5f));
            ImGui::InputTextWithHint(tr("name"), row.title.c_str(), exit_name_, sizeof exit_name_);
            exit_typing_ = ImGui::IsItemActive();
            if (ImGui::IsItemDeactivatedAfterEdit()) {
                point.name = exit_name_;
                change_exit(point);
            }
        } else {
            ImGui::TextWrapped("%s", trf("the route's own: %s", point.label.c_str()).c_str());
        }
        if (ImGui::Button(tr("Show on the map"))) {
            if (const auto at = s_.route().network().point(point.node, point.offset)) map_.centre_on(*at, 1.0);
            seen_train_ = true; // the map stays there
        }
        ui::same_line_for(tr("Turn round"));
        if (ImGui::Button(tr("Turn round"))) {
            point.forward = !point.forward;
            change_exit(point);
        }
        if (!point.label.empty()) return;
        ui::same_line_for(tr("Remove the point"));
        if (ImGui::Button(tr("Remove the point"))) remove_exit(point.id);
    }
    void spawn_tab() {
        spawn_part();
        exits_part();
    }
    void spawn_part() {
        auto& points = s_.spawn_points();
        const auto rows = points.rows();
        if (rows.empty()) {
            ImGui::TextWrapped("%s", tr("No points. Right-click a track on the map: \"Point where trains appear\"."));
            return;
        }
        if (std::none_of(rows.begin(), rows.end(), [&](const auto& r) { return r.point.id == selected_point_; })) selected_point_ = rows.front().point.id;
        // The list and the chosen one's settings side by side where they fit.
        const bool wide = ImGui::GetContentRegionAvail().x > 760.0f;
        if (!ImGui::BeginTable("spawn", wide ? 2 : 1, ImGuiTableFlags_SizingStretchSame | (wide ? ImGuiTableFlags_BordersInnerV : 0))) return;
        ImGui::TableNextColumn();
        ImGui::PushTextWrapPos(0.0f);
        ImGui::Text("%s", trf("Trains from the points: %u", static_cast<unsigned>(points.trains())).c_str());
        ImGui::SetNextItemWidth(110.0f);
        int limit = static_cast<int>(points.limit());
        if (ImGui::InputInt(tr("at most, all the points together"), &limit)) points.set_limit(static_cast<std::uint32_t>((std::max)(1, limit)));
        for (const auto& row : rows) {
            ImGui::PushID(static_cast<int>(row.point.id));
            ImGui::Separator();
            if (ImGui::Selectable(row.title.c_str(), row.point.id == selected_point_)) selected_point_ = row.point.id;
            if (row.trouble) ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.55f, 0.4f, 1.0f));
            ImGui::TextWrapped("%s", row.state.c_str());
            if (row.trouble) ImGui::PopStyleColor();
            ImGui::PopID();
        }
        ImGui::PopTextWrapPos();
        ImGui::TableNextColumn();
        const auto chosen = std::find_if(rows.begin(), rows.end(), [&](const auto& r) { return r.point.id == selected_point_; });
        if (chosen != rows.end()) spawn_settings(*chosen);
        ImGui::EndTable();
    }
    void spawn_settings(const SpawnPoints::Row& row) {
        ImGui::PushID(static_cast<int>(row.point.id));
        // As it is now, but for what is being typed.
        if (spawn_form_.id != row.point.id || !spawn_typing_) {
            spawn_form_ = row.point;
            std::snprintf(spawn_name_, sizeof spawn_name_, "%s", row.point.name.c_str());
            std::snprintf(spawn_consists_, sizeof spawn_consists_, "%s", row.point.consists.c_str());
        }
        spawn_typing_ = false;
        bool done = false;
        const auto typed = [&] {
            spawn_typing_ = spawn_typing_ || ImGui::IsItemActive();
            done = done || ImGui::IsItemDeactivatedAfterEdit();
        };
        done = ImGui::Checkbox(tr("Trains come by themselves"), &spawn_form_.on) || done;
        const float width = (std::min)(260.0f, ImGui::GetContentRegionAvail().x * 0.5f);
        ImGui::SetNextItemWidth(width);
        ImGui::InputTextWithHint(tr("name"), row.title.c_str(), spawn_name_, sizeof spawn_name_);
        typed();
        int keep = static_cast<int>(spawn_form_.keep), every = static_cast<int>(spawn_form_.every);
        ImGui::SetNextItemWidth(width);
        if (ImGui::InputInt(tr("trains kept on the track"), &keep)) spawn_form_.keep = static_cast<std::uint32_t>(std::clamp(keep, 1, static_cast<int>(SpawnPoints::most_kept)));
        typed();
        ImGui::SetNextItemWidth(width);
        if (ImGui::InputInt(tr("looks every, s"), &every, 10, 60)) spawn_form_.every = (std::max)(1, every);
        typed();
        ImGui::SetNextItemWidth(width);
        ImGui::InputTextWithHint(tr("word of the consist's name"), tr("any"), spawn_consists_, sizeof spawn_consists_);
        typed();
        const auto place_name = [](const RoutePlace& p) { return ui::work_place_text(p.name, p.tracks) + (p.purpose.empty() ? "" : " (" + p.purpose + ")"); };
        const auto places = s_.game().work_places();
        std::string shown = spawn_form_.industry.empty() ? std::string(tr("any place")) : spawn_form_.industry;
        for (const auto& p : places)
            if (p.key == spawn_form_.industry) shown = place_name(p);
        ImGui::SetNextItemWidth(width);
        if (ImGui::BeginCombo(tr("cars for the place"), shown.c_str())) {
            if (ImGui::Selectable(tr("any place"), spawn_form_.industry.empty())) {
                spawn_form_.industry.clear();
                done = true;
            }
            for (const auto& p : places) {
                if (!p.loads) continue; // the cars come empty
                ImGui::PushID(static_cast<int>(p.number));
                if (ImGui::Selectable(place_name(p).c_str(), p.key == spawn_form_.industry)) {
                    spawn_form_.industry = p.key;
                    done = true;
                }
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
        if (done) {
            spawn_form_.name = spawn_name_;
            spawn_form_.consists = spawn_consists_;
            change_spawn_point(spawn_form_);
        }
        if (ImGui::Button(tr("Put a train now"))) spawn_now(row.point.id);
        ui::same_line_for(tr("Show on the map"));
        if (ImGui::Button(tr("Show on the map"))) {
            if (const auto at = s_.route().network().point(row.point.node, row.point.offset)) map_.centre_on(*at, 1.0);
            seen_train_ = true; // the map stays there
        }
        ui::same_line_for(tr("Turn round"));
        if (ImGui::Button(tr("Turn round"))) {
            auto turned = row.point;
            turned.forward = !turned.forward;
            change_spawn_point(turned);
        }
        ui::same_line_for(tr("Remove the point"));
        if (ImGui::Button(tr("Remove the point"))) remove_spawn_point(row.point.id);
        ImGui::PopID();
    }

    void retarders_tab() {
        auto* retarders = s_.route().network().retarders();
        if (!retarders) return;
        ImGui::TextWrapped("%s", tr("The violet bars across the track on the map: the deeper, the harder they brake. Drag one up or down "
                                    "to set it (up: harder); the players' trains and the consoles get it."));
        if (retarders->unplaced() > 0) ImGui::TextWrapped(tr("%zu points found no track: they brake nothing."), retarders->unplaced());
        ImGui::Checkbox(tr("Track retarders on the map"), &map_.layers.retarders);
        for (const auto& r : retarders->retarders()) {
            ImGui::PushID(static_cast<int>(r.id));
            ImGui::TextWrapped(tr("%u \"%s\": %.0f..%.0f kN"), r.id, r.name.c_str(), r.min_force / 1000.0f, r.max_force / 1000.0f);
            ImGui::SameLine();
            if (ImGui::SmallButton(tr("Show it"))) {
                const auto& first = retarders->points()[r.first];
                const auto track = first.placed ? s_.route().network().point(first.node, first.offset) : std::nullopt;
                map_.centre_on(track ? *track : first.at, 1.0);
            }
            for (std::uint32_t k = 0; k < r.count; ++k) {
                const auto& p = retarders->points()[r.first + k];
                float value = p.setting;
                char label[64];
                std::snprintf(label, sizeof label, tr("point %u: %%.0f %%%% (%.1f kN)"), k, p.force / 1000.0f);
                ImGui::PushID(static_cast<int>(k));
                ImGui::SetNextItemWidth(-FLT_MIN);
                if (ImGui::SliderFloat("##setting", &value, 0.0f, 100.0f, label)) set_retarder(r.id, k, std::round(value), false);
                if (ImGui::IsItemDeactivatedAfterEdit()) set_retarder(r.id, k, std::round(value), true);
                ImGui::PopID();
            }
            ImGui::PopID();
        }
    }

    // The speed recorder tapes the drivers handed in (tape_desk.hpp).
    // openrts-tape.exe: beside the server (a release) or in the build's tools; empty: neither.
    static const std::filesystem::path& tape_program() {
        static const std::filesystem::path program = [] {
            std::filesystem::path found;
#ifdef _WIN32
            const auto here = core::program_directory();
            for (const auto& candidate : {here / "tools" / "openrts-tape.exe",
                                          here.parent_path().parent_path() / "tools" / "tape-view" / here.filename() / "openrts-tape.exe"}) {
                std::error_code error;
                if (found.empty() && std::filesystem::is_regular_file(candidate, error)) found = candidate;
            }
#endif
            return found;
        }();
        return program;
    }

    // One handed in on its paper, by the rules it was decoded by here.
    static void show_tape(const TapeDesk& desk, const TapeDesk::Entry& tape) {
#ifdef _WIN32
        std::error_code error;
        const auto file = std::filesystem::absolute(desk.folder() / tape::from_utf8(tape.file), error);
        const auto rules = std::filesystem::absolute(desk.rules_file(), error);
        const auto arguments = L"\"" + file.wstring() + L"\" --rules \"" + rules.wstring() + L"\"";
        ShellExecuteW(nullptr, L"open", tape_program().c_str(), arguments.c_str(), nullptr, SW_SHOWNORMAL);
#else
        (void)desk, (void)tape;
#endif
    }

    void tapes_tab() {
        auto& desk = s_.tapes();
        bool taking = desk.taking();
        if (ui::wrapped_checkbox(tr("Take the drivers' tapes for decoding"), &taking)) desk.take(taking);
        if (!desk.entries().empty()) {
            ImGui::SameLine();
            if (ImGui::SmallButton(tr("Open the folder"))) {
#ifdef _WIN32
                ShellExecuteW(nullptr, L"open", desk.folder().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
#endif
            }
        }
        const auto chosen = std::find_if(desk.entries().begin(), desk.entries().end(), [&](const TapeDesk::Entry& e) { return e.id == tape_; });
        if (chosen != desk.entries().end() && !tape_program().empty()) {
            ImGui::SameLine();
            if (ImGui::SmallButton(tr("Show the tape"))) show_tape(desk, *chosen);
        }
        if (const auto waiting = desk.waiting(); waiting > 0) ImGui::TextUnformatted(trf("being decoded: %zu", waiting).c_str());
        if (desk.entries().empty()) {
            ImGui::TextUnformatted(tr("No tapes yet."));
            return;
        }
        std::vector<tape::HandedTape> rows;
        for (auto e = desk.entries().rbegin(); e != desk.entries().rend(); ++e)
            rows.push_back({.id = e->id, .driver = e->driver, .when = tape::received_text(e->received), .train_number = e->train_number, .report = &e->report});
        if (tape_ == 0 && std::getenv("OPENRTS_SERVER_TAB")) tape_ = rows.front().id;
        tape::draw_handed_tapes(rows, tape_, tape_facts_);
    }

    void power_tab() {
        auto& game = s_.game();
        const auto* electro = game.electrification();
        if (!electro) {
            ImGui::TextWrapped("%s", tr("The route has no electrosections (.electrotype and .electrodb): the players' engines take the line as their route gives it."));
            return;
        }
        std::string error;
        ImGui::Checkbox(tr("The line on the map (in its supply types' colours; grey: no voltage)"), &show_power_);
        for (const auto& t : electro->data().types.supply_types) {
            const auto c = t.colour;
            ImGui::ColorButton(("##power_type" + std::to_string(t.id)).c_str(),
                               ImVec4(((c >> 16) & 0xff) / 255.0f, ((c >> 8) & 0xff) / 255.0f, (c & 0xff) / 255.0f, 1.0f), ImGuiColorEditFlags_NoTooltip,
                               ImVec2(14, 14));
            ImGui::SameLine();
            if (t.frequency > 0.0f) {
                ImGui::Text(tr("%s: %.1f kV AC %.0f Hz"), t.name.c_str(), t.voltage / 1000.0f, t.frequency);
            } else {
                ImGui::Text(tr("%s: %.2f kV DC"), t.name.c_str(), t.voltage / 1000.0f);
            }
        }
        ImGui::SeparatorText(tr("Substations"));
        for (const auto& s : game.power_substations()) {
            ImGui::PushID(static_cast<int>(s.id));
            bool on = !s.off;
            if (ImGui::Checkbox("##on", &on)) {
                report(game.set_substation(s.id, !on, s.voltage == s.file_voltage ? 0.0f : s.voltage, error),
                       trf(on ? "substation %s on" : "substation %s off", s.name.c_str()), error);
            }
            ImGui::SameLine();
            ImGui::Text("%s (%s): %s", s.name.c_str(), s.type.c_str(), s.off ? tr("switched off") : tr("switched on"));
            ImGui::Indent();
            auto& edit = voltage_edit_.try_emplace(s.id, s.voltage).first->second;
            ImGui::SetNextItemWidth(110.0f);
            ImGui::InputFloat(tr("V##voltage"), &edit, 0.0f, 0.0f, "%.0f");
            if (ImGui::IsItemDeactivatedAfterEdit() && edit > 0.0f && edit <= 50000.0f && edit != s.voltage) {
                report(game.set_substation(s.id, s.off, edit, error), trf("substation %s: %.0f V", s.name.c_str(), edit), error);
            } else if (!ImGui::IsItemActive()) {
                edit = s.voltage;
            }
            if (s.voltage != s.file_voltage) {
                ImGui::SameLine();
                if (ImGui::SmallButton(trf("as the route (%.0f V)", s.file_voltage).c_str()))
                    report(game.set_substation(s.id, s.off, 0.0f, error), trf("substation %s: %.0f V", s.name.c_str(), s.file_voltage), error);
            }
            // What the trains draw (0x4649 from the players, the last 5 s).
            if (s.load.empty()) {
                ImGui::TextDisabled("%s", tr("no train draws from it"));
            }
            for (const auto& [phase, w] : s.load) {
                const float amps = s.voltage > 0.0f ? w / s.voltage : 0.0f;
                if (s.rating > 0.0f) {
                    ImGui::Text(tr("phase %u: %.2f MW, %.0f A (of %.0f MW)"), phase, w / 1e6f, amps, s.rating);
                    ImGui::ProgressBar(std::clamp(w / (s.rating * 1e6f), 0.0f, 1.0f), ImVec2(-1.0f, 0.0f));
                } else {
                    ImGui::Text(tr("phase %u: %.2f MW, %.0f A"), phase, w / 1e6f, amps);
                }
            }
            ImGui::Unindent();
            ImGui::PopID();
        }
        ImGui::SeparatorText(tr("Electrosections"));
        ImGui::TextWrapped("%s", tr("A section with several sources is fed from the one chosen (at a station of two kinds of current: its kind); any section may be switched off."));
        for (const auto& s : game.power_sections()) {
            ImGui::PushID(static_cast<int>(s.id));
            const auto source_text = [&](const int k) -> std::string {
                if (k == -1) return tr("as the route has it");
                if (k == -2) return tr("off (no voltage)");
                const auto& src = s.sources[static_cast<std::size_t>(k)];
                return trf("%d: %s (%s, phase %u)", k, src.name.c_str(), src.type.c_str(), src.phase);
            };
            ImGui::Text("%u %s: %s", s.id, s.name.c_str(), s.told == -2 ? tr("switched off") : s.type.empty() ? tr("no voltage") : s.type.c_str());
            ImGui::SetNextItemWidth(-1.0f);
            if (ImGui::BeginCombo("##source", source_text(s.told).c_str())) {
                for (int k = -1; k < static_cast<int>(s.sources.size()); ++k) {
                    if (k >= 0 && s.sources.size() < 2) continue; // one source: as the route, or off
                    if (ImGui::Selectable(source_text(k).c_str(), k == s.told))
                        report(game.set_section_source(s.id, k, error), trf("electrosection %s: %s", s.name.c_str(), source_text(k).c_str()), error);
                }
                if (ImGui::Selectable(source_text(-2).c_str(), s.told == -2))
                    report(game.set_section_source(s.id, -2, error), trf("electrosection %s: %s", s.name.c_str(), source_text(-2).c_str()), error);
                ImGui::EndCombo();
            }
            ImGui::PopID();
        }
    }

    void clock_tab() {
        auto& game = s_.game();
        const int seconds = static_cast<int>(game.time_of_day());
        ImGui::Text(tr("Time %02d:%02d:%02d"), seconds / 3600, seconds / 60 % 60, seconds % 60);
        // The slider while dragged shows where it goes; let go, the time is set.
        if (!time_dragged_) time_hours_ = static_cast<float>(game.time_of_day() / 3600.0);
        ImGui::SetNextItemWidth(-1.0f);
        ImGui::SliderFloat("##clock_time", &time_hours_, 0.0f, 24.0f, "%.2f h");
        time_dragged_ = ImGui::IsItemActive();
        if (ImGui::IsItemDeactivatedAfterEdit()) {
            game.set_time(static_cast<double>(time_hours_) * 3600.0);
            report(true, trf("time set to %s", clock_text(game.time_of_day()).c_str()), {});
        }
        ImGui::TextUnformatted(tr("Speed:"));
        for (const float speed : {0.0f, 1.0f, 60.0f, 600.0f, 3600.0f}) {
            ImGui::SameLine();
            const auto label = speed == 0.0f ? std::string(tr("pause")) : "x" + std::to_string(static_cast<int>(speed));
            const bool on = speed == 0.0f ? game.paused() : !game.paused() && game.clock_speed() == speed;
            if (ImGui::RadioButton((label + "##clock_speed").c_str(), on)) {
                if (speed == 0.0f) {
                    game.set_paused(true);
                } else {
                    game.set_paused(false);
                    game.set_clock(speed, game.season());
                }
            }
        }
        const char* seasons[] = {tr("Spring"), tr("Summer"), tr("Autumn"), tr("Winter")};
        int season = game.season();
        ImGui::SetNextItemWidth(160.0f);
        if (ImGui::Combo(tr("Season"), &season, seasons, 4)) game.set_clock(game.clock_speed(), static_cast<std::uint8_t>(season));
        ImGui::TextWrapped("%s", tr("RTS players see the time jump at each sync when the clock runs faster, and take a new season when they log in again."));

        ImGui::SeparatorText(tr("Weather"));
        auto weather = game.weather();
        bool changed = false;
        const char* weathers[] = {tr("Clear"), tr("Snow"), tr("Rain"), tr("Thunderstorm")};
        int kind = weather.weather < 4 ? weather.weather : 0;
        ImGui::BeginDisabled(weather.dynamic != 0);
        ImGui::SetNextItemWidth(160.0f);
        if (ImGui::Combo("##clock_weather", &kind, weathers, 4)) {
            weather.weather = static_cast<std::uint8_t>(kind);
            changed = true;
        }
        ImGui::EndDisabled();
        bool dynamic = weather.dynamic != 0;
        if (ImGui::Checkbox(tr("Dynamic weather (openRTS)"), &dynamic)) {
            weather.dynamic = dynamic ? 1 : 0;
            changed = true;
        }
        ImGui::TextDisabled("%s", tr(dynamic ? "(clouds, rain or snow and thunderstorms change by themselves, alike for every openRTS player)"
                                             : "(off: the weather chosen stays, as in RTS)"));
        if (dynamic) {
            if (ImGui::Button(tr("Another weather"))) {
                weather.seed = weather.seed * 6364136223846793005ull + 1442695040888963407ull;
                weather.clock = 0.0;
                changed = true;
            }
            bool by_season = weather.by_season != 0;
            if (ImGui::Checkbox(tr("By the season##weather"), &by_season)) {
                weather.by_season = by_season ? 1 : 0;
                changed = true;
            }
            ImGui::SameLine();
            ImGui::TextDisabled("%s", tr(by_season ? "(winter overcast with snow; spring and autumn rainy; summer clearer, with thunderstorms)"
                                                   : "(the climate below)"));
            const auto slider = [&](const char* label, float& value, const float scale, const float least, const float most, const char* format) {
                float shown = value * scale;
                ImGui::SetNextItemWidth(220.0f);
                if (ImGui::SliderFloat(label, &shown, least, most, format)) {
                    value = shown / scale;
                    changed = true;
                }
            };
            ImGui::BeginDisabled(by_season);
            slider(tr("Usual cloud cover"), weather.cloudiness, 100.0f, 0.0f, 100.0f, "%.0f %%");
            slider(tr("Spells with rain or snow"), weather.wet, 100.0f, 0.0f, 100.0f, "%.0f %%");
            slider(tr("Thunderstorms among the rains"), weather.storms, 100.0f, 0.0f, 100.0f, "%.0f %%");
            ImGui::EndDisabled();
            slider(tr("A weather lasts, game minutes"), weather.spell_minutes, 1.0f, 10.0f, 240.0f, "%.0f");
            slider(tr("Turns into the next over, game minutes"), weather.change_minutes, 1.0f, 1.0f, 60.0f, "%.0f");
        }
        if (changed) game.set_weather(weather);
        // How hard the rain and snow fall and the wind, as the players' World
        // tab has them (2026-12-20, the user): over theirs while they play
        // here. Set when a pick is made or a slider let go.
        {
            const auto& e = game.weather_effects();
            if (!effects_held_)
                effects_edit_ = {.strength = e.strength, .amount = e.amount, .wind_by_hand = e.wind != 0, .wind_speed = e.wind_speed, .wind_from = e.wind_from};
            const auto edit = ui::weather_effects_controls(effects_edit_);
            effects_held_ = edit.active;
            if (edit.done) {
                game.set_weather_effects({.strength = static_cast<std::uint8_t>(effects_edit_.strength),
                                          .amount = effects_edit_.amount,
                                          .wind = static_cast<std::uint8_t>(effects_edit_.wind_by_hand ? 1 : 0),
                                          .wind_speed = effects_edit_.wind_speed,
                                          .wind_from = effects_edit_.wind_from});
            }
        }
        ImGui::TextWrapped("%s", tr("The weather reaches openRTS players at once; RTS players keep the weather of their login."));
    }

    // The script mods (docs/mods-api.md): each one's state, time, memory and
    // errors; paused, resumed, reloaded; its settings set by the admin.
    void mods_tab() {
        auto* host = s_.mods();
        if (!host) {
            ui::wrapped_hint(tr("No script mods run on this server: their ids go in the start form's \"Script mods\" or after --mod (docs/mods-api.md)."));
            return;
        }
        bool watch = s_.watching_mods();
        if (ui::wrapped_checkbox(tr("Reload a mod when its files change (looked at once a second)"), &watch)) s_.watch_mods(watch);
        mods::PanelActions actions;
        actions.pause = [host](const std::string& id) { (void)host->pause(id); };
        actions.resume = [host](const std::string& id) { (void)host->resume(id); };
        actions.reload = [this](const std::string& id) { (void)s_.reload_mod(id); };
        actions.set_breakpoint = [host](const std::string& id, const std::string& file, const int line) {
            std::string error;
            return host->set_breakpoint(id, file, line, error) ? std::string() : error;
        };
        actions.clear_breakpoint = [host](const std::string& id, const std::string& file, const int line) { (void)host->clear_breakpoint(id, file, line); };
        actions.set_setting = [this](const std::string& id, const std::string& name, const core::json5::Value& value) {
            std::string error;
            return s_.set_mod_setting(id, name, value, error, tr("the server window"));
        };
        mods::draw_mods_panel(host->status(), {.frames = false, .settings_by = tr("Its settings, the admin's (kept in the server's folder; the rest are mod.json5's):")},
                              actions, mods_panel_);
        // Their native modules: the switch, each file with its hash, its confirmation.
        if (const auto native = host->native_modules(); !native.empty() || s_.native_modules()) {
            mods::NativePanelActions native_actions;
            native_actions.enable = [this](const bool on) { s_.set_native_modules(on); };
            native_actions.confirm = [this](const mods::ModHost::NativeModule& m) { (void)s_.confirm_native_module(m.hash); };
            mods::draw_native_panel(native, s_.native_modules(), native_actions, mods_panel_);
        }
    }

    void log_tab() {
        ImGui::BeginChild("log", ImVec2(0.0f, -ImGui::GetFrameHeightWithSpacing() * 2.3f), ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar);
        for (const auto& line : log_) ImGui::TextUnformatted(line.c_str());
        if (log_scroll_) {
            ImGui::SetScrollHereY(1.0f);
            log_scroll_ = false;
        }
        ImGui::EndChild();
        // The journal to the clipboard, and where its file is.
        if (ImGui::SmallButton(tr("Copy the journal"))) {
            std::string all;
            for (const auto& line : log_) all += line + "\n";
            ImGui::SetClipboardText(all.c_str());
        }
        if (const auto journal = server_log_path(); !journal.empty()) {
            ImGui::SameLine();
            const auto shown = journal.u8string();
            ImGui::TextDisabled("%s %s", tr("kept in"), reinterpret_cast<const char*>(shown.c_str()));
        }
        ImGui::SetNextItemWidth(-1.0f);
        if (ImGui::InputTextWithHint("##command", tr("a console command (help)"), command_, sizeof command_, ImGuiInputTextFlags_EnterReturnsTrue)) {
            const std::string line(command_);
            command_[0] = 0;
            if (!line.empty()) run(line);
            ImGui::SetKeyboardFocusHere(-1);
        }
    }

    ServerSession& s_;
    trackmap::TrackMap map_;
    double retarder_sent_at_ = -1.0;
    std::map<std::uint32_t, std::string> names_; // signal object -> its name
    std::deque<std::string> log_;
    bool log_scroll_ = false;
    char command_[512]{};
    char time_[16] = "12:00";
    float time_hours_ = 12.0f; // the Time and weather tab's slider
    // Its rain's and snow's strength and wind as being set (a slider held).
    ui::WeatherEffectsChoice effects_edit_;
    bool effects_held_ = false;
    bool time_dragged_ = false;
    // The Power supply tab: the line on the map, its stretches (read again
    // every second), the voltages being typed by substation.
    bool show_power_ = false;
    bool show_routes_ = true; // the map's routes (laid, waiting, being given up, the trains')
    bool relayout_ = false;      // "Default layout" pressed: the panels put back next frame
    std::uint64_t frames_ = 0;  // frames drawn (the automated captures' first panel)
    int tabs_pending_ = 0;      // frames till the default layout's first tabs are chosen
    std::vector<std::vector<simulation::Electrification::Stretch>> power_stretches_;
    double power_built_at_ = -10.0;
    std::map<std::uint32_t, float> voltage_edit_;
    std::string status_;
    bool status_error_ = false;
    double status_until_ = 0.0; // ImGui time it is shown until
    std::uint32_t selected_train_ = 0;
    // The points where trains appear: the one chosen, the map menu's, the
    // settings as they are typed.
    std::uint32_t selected_point_ = 0, menu_point_ = 0;
    std::uint32_t selected_exit_ = 0, menu_exit_ = 0, exit_named_ = 0;
    bool exit_typing_ = false;
    char exit_name_[128]{};
    SpawnPoint spawn_form_;
    // A works being made or changed (works_form).
    struct WorksForm {
        std::optional<std::size_t> place; // in the plan; none: a new one
        industry::WorksPlan::Works works;
        bool typed = false; // `name` is filled
        char name[96]{};
    };
    std::optional<WorksForm> works_form_;
    std::vector<std::string> works_left_out_; // "<name>: <why>"
    const void* works_told_ = nullptr;        // the route they are of
    char works_filter_[64]{};
    bool spawn_typing_ = false;
    char spawn_name_[96]{};
    char spawn_consists_[128]{};
    trackmap::Pick menu_;
    bool why_shown_ = false; // shown_signal
    // The map's "Задать маршрут" mode: the train, what is asked so far, the
    // way it would take (renewed when asked or every second).
    struct RouteEdit {
        bool active = false;
        std::uint32_t train{}; // 0: a route without a train, from request.from
        std::string from_name; // its start signal's name
        GameServer::RouteRequest request;
        GameServer::RoutePreview preview;
        bool dirty = true;
        double at = -10.0;
    };
    RouteEdit routing_;
    std::vector<std::string> consists_;
    char consist_filter_[64]{};
    int consist_ = -1;
    int path_ = -1;
    // A new train's number (empty: the lowest free), name, kind (STATIC,
    // PLAYER, LOOSE, TRAFFIC) and state (cold, on, running): STATIC and cold
    // by default (the organiser, 2026-11-21).
    char new_number_[16]{};
    char new_name_[128]{};
    int new_kind_ = 0;
    int new_state_ = 0;
    int new_chocks_ = 0; // 0 none, 1 head, 2 tail, 3 both
    // Placements (placements_ui); the one opened: its includes and trains
    // (with the included ones'), the picked put or saved as another.
    char placement_name_[80]{};
    server::GenerateRules generate_rules_; // the placement generator's rules
    char generate_at_[96]{};
    std::string generate_report_;
    std::vector<std::string> placements_;
    bool placements_listed_ = false;
    std::vector<net::PlacementTrain> lifted_;
    double lifted_read_at_ = -10.0;
    std::string opened_;
    net::Placement opened_placement_;
    std::vector<net::PlacementTrain> opened_trains_;
    std::vector<std::string> opened_problems_;
    std::vector<char> opened_picked_;
    char subset_name_[80]{};
    // The train menu's number and name, for that train.
    std::uint32_t form_train_ = 0;
    char form_number_[16]{};
    char form_name_[128]{};
    // A TRAFFIC train's speed form (km/h, m/s2), for that train.
    std::uint32_t traffic_form_ = 0;
    // The players' traffic (sample_traffic): by connection, now and a second before.
    std::map<ConnectionId, ConnectionTraffic> traffic_now_, traffic_before_;
    double traffic_at_ = 0.0, traffic_span_ = 0.0;
    float traffic_kmh_ = 0.0f, traffic_up_ = 0.0f, traffic_down_ = 0.0f;
    // The panel's uncoupling: the train and the coupling picked (after car cut_at_, from 1).
    std::uint32_t cut_train_ = 0;
    std::size_t cut_at_ = 1;
    std::vector<std::string> stations_;
    int station_ = -1;
    char route_filter_[64]{};
    bool back_ = false, hold_ = false;
    // "Собрать маршрут": the route picked, the one under the mouse, the
    // point the routes are looked for from and what is found there.
    std::optional<RouteChoice> picked_, hovered_;
    bool routes_tab_open_ = false;
    bool flip_ = false;
    bool flip_by_hand_ = false;
    std::string flip_key_, avail_key_, ways_key_;
    std::map<std::pair<std::size_t, bool>, std::optional<simulation::RouteLeg>> ways_;
    std::vector<StationRoutes::Choice> avail_;
    std::vector<GameServer::StandsBy> avail_standing_; // by avail_: whose route it stands set by already
    // The routes standing set already ahead of the train, one after another; the list from their end.
    GameServer::StandingChain standing_;
    std::string standing_key_;
    double standing_at_ = -10.0, queued_at_ = -10.0; // ImGui time
    bool from_standing_ = true;
    std::optional<simulation::TrackLocation> current_at_;
    bool current_rear_first_ = false;
    double behind_ = 0.0;
    std::string current_text_;
    int priority_ = 0;
    std::vector<std::string> types_;
    int type_ = -1;
    char message_[256]{};
    std::string player_;
    std::uint32_t tape_ = 0;   // the tape chosen in the tapes' panel
    bool tape_facts_ = false; // its facts shown too
    bool quit_ = false;
    bool seen_train_ = false;
    // The consist being placed (seen on the map, put when confirmed).
    struct Placement {
        bool active = false;
        std::string consist;
        std::vector<double> lengths, fronts; // each car's length and how far its front is behind the train's
        std::vector<bool> engines;
        double length{};
        simulation::TrackLocation head; // the front of car 0, facing the train's way
        std::vector<std::pair<simulation::TrackPoint, simulation::TrackPoint>> cars;
        bool fits = true;
        std::string overlaps; // the train it runs into, empty none
        int grabbed = -1;
        std::uint32_t moving = 0; // a standing train put again (replace_train), 0: a consist
        // What its loaded cars' cargo may be, and which it is said to be.
        std::vector<const formats::CargoKind*> own_kinds;
        simulation::OwnCargoChoice own_cargo;
    } placing_;
    char menu_filter_[64]{};
    mods::PanelState mods_panel_; // the «Моды» tab's fields being typed
};

// The start form; true when "Start" has been pressed and the load may run.
bool draw_form(StartForm& form) {
    const auto& io = ImGui::GetIO();
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    // Wide enough for its labels, the notes wrapped (testers 2026-12-01:
    // at 560 px half the labels were cut off on the right).
    ImGui::SetNextWindowSize(ImVec2((std::min)(900.0f, (std::max)(560.0f, io.DisplaySize.x - 40.0f)), 0.0f));
    ImGui::Begin(tr("openRTS server###start"), nullptr, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoDocking);
    if (form.loading > 0) {
        ImGui::TextUnformatted(tr("Loading the route..."));
        ImGui::End();
        return ++form.loading > 2;
    }
    ImGui::PushTextWrapPos(0.0f);
    ImGui::PushItemWidth(ImGui::GetContentRegionAvail().x * 0.45f);
    ImGui::TextUnformatted(tr("The RTS installation"));
    ImGui::SetNextItemWidth(-90.0f);
    ImGui::InputText("##root", form.root, sizeof form.root);
    ImGui::SameLine();
    if (ImGui::Button(tr("Look"))) form.list_routes();
    const char* route = form.route >= 0 && form.route < static_cast<int>(form.routes.size()) ? form.routes[static_cast<std::size_t>(form.route)].c_str()
                                                                                          : tr("a route...");
    if (ImGui::BeginCombo(tr("Route"), route)) {
        for (std::size_t i = 0; i < form.routes.size(); ++i) {
            if (ImGui::Selectable(form.routes[i].c_str(), form.route == static_cast<int>(i))) form.route = static_cast<int>(i);
        }
        ImGui::EndCombo();
    }
    const char* seasons[] = {tr("spring"), tr("summer"), tr("autumn"), tr("winter")};
    ImGui::Combo(tr("Season"), &form.season, seasons, 4);
    const char* weathers[] = {tr("clear"), tr("snow"), tr("rain"), tr("thunderstorm")};
    ImGui::Combo(tr("Weather"), &form.weather, weathers, 4);
    ImGui::SameLine();
    ImGui::Checkbox(tr("Dynamic (openRTS)"), &form.weather_dynamic);
    ImGui::InputText(tr("Time (HH:MM)"), form.time, sizeof form.time);
    ImGui::InputInt(tr("Port"), &form.port);
    form.port = std::clamp(form.port, 0, 65535); // 0: any free port
    ImGui::Checkbox(tr("Take new players"), &form.admit);
    ImGui::InputInt(tr("Places (0: no limit)"), &form.places);
    form.places = std::clamp(form.places, 0, 999);
    ImGui::InputText(tr("Dispatcher password"), form.password, sizeof form.password);
    ImGui::TextDisabled("%s", form.password[0] ? tr("The dispatcher's console from another computer logs in with this password.")
                                               : tr("No password: the dispatcher's console only from this computer."));
    ImGui::Checkbox(tr("Join from Discord"), &form.discord);
    ImGui::BeginDisabled(!form.discord);
    ImGui::InputTextWithHint(tr("Address for the players"), tr("as the players connect, e.g. 26.1.2.3:800"), form.address, sizeof form.address);
    ImGui::EndDisabled();
    ImGui::TextDisabled("%s", form.discord ? tr("openRTS players' Discord profiles get \"Join\": it hands over this address (empty: the one each player connected to).")
                                           : tr("Without it the players' Discord profiles show no \"Join\"."));
    ImGui::Checkbox(tr("openRTS's protocol 2"), &form.protocol2);
    ImGui::TextWrapped("%s", form.protocol2
                                 ? tr("Players need openRTS 0.72.0 or newer: pings, train structures checked, one driver's packages per train. Older openRTS cannot connect.")
                                 : tr("RTS's protocol: older openRTS connects too; protocol 2's pings and checks are off."));
    // As --old-versions; by RTS's protocol nobody's version is known.
    ImGui::BeginDisabled(!form.protocol2);
    ui::wrapped_checkbox(tr("Let in older versions"), &form.old_versions);
    ImGui::EndDisabled();
    if (form.protocol2) {
        ImGui::TextWrapped("%s", form.old_versions ? tr("The game and the АРМ of any version that can connect.")
                                                   : trf("The game and the АРМ from %s on; an older one is asked to update.", std::string(core::version()).c_str()).c_str());
    }
    ImGui::Checkbox(tr("Fast train positions (10 times a second)"), &form.fast_positions);
    ImGui::TextDisabled("%s", form.fast_positions ? tr("The others' trains are seen 0.2 s behind (off: 1.75 s).")
                                                  : tr("As in RTS: the others' trains are seen 1.75 s behind."));
    ImGui::BeginDisabled(!form.fast_positions);
    ImGui::Checkbox(tr("Positions by UDP (experimental)"), &form.udp_positions);
    ImGui::EndDisabled();
    ImGui::TextDisabled("%s", tr("The fast positions by UDP on the same port number where it gets through (open the UDP port too), else by TCP."));
    ImGui::Checkbox(tr("Voice between players and dispatchers"), &form.voice);
    ImGui::TextDisabled("%s", form.voice ? tr("Players hear each other within 10 km (on the station channel, 4 km), quieter farther off; the dispatcher everywhere.")
                                         : tr("No voice: the text chat alone."));
    ImGui::BeginDisabled(!form.voice);
    ImGui::Checkbox(tr("Record the voice"), &form.record_voice);
    ImGui::EndDisabled();
    ImGui::TextWrapped("%s", form.voice && form.record_voice
                                 ? tr("Each talk an .opus file in voice_records in the server's folder, with a table of the talks' times (talks.csv); the players are told it is recorded.")
                                 : tr("The talks are not kept."));
    ui::wrapped_checkbox(tr("Take the drivers' tapes for decoding"), &form.tapes);
    ImGui::Checkbox(tr("Packet dump from the start"), &form.packet_dump);
    ImGui::TextWrapped("%s", form.packet_dump
                                 ? tr("Every package in and out into packet_dumps in the server's folder, for taking a game apart (tools/mp-capture/mp_dump.py reads it); no passwords, voice or chat text.")
                                 : tr("No packet dump at the start (the top bar's \"Packet dump\" turns it on at any time)."));
    ImGui::Checkbox(tr("The server runs the players' trains"), &form.server_runs_trains);
    ImGui::TextDisabled("%s", form.server_runs_trains ? tr("A train given to an openRTS player runs here (its physics and DLLs); the player is its engineer. \"Runs it: its player's openRTS\" in the train's menu gives it to his openRTS.")
                                                    : tr("Each player's openRTS runs his own train (as always)."));
    ImGui::BeginDisabled(!form.server_runs_trains);
    ImGui::Checkbox(tr("Its trains' pneumatics of parts (not ready)"), &form.physical_air);
    ImGui::EndDisabled();
    ImGui::TextDisabled("%s", tr("Not ready: its numbers are not calibrated yet; for checks, not for driving."));
    ImGui::TextDisabled("%s", form.physical_air ? tr("The trains the server runs: the pipe, the 395 and the cars' ВР 483, 292 and ЭВР 305 of parts (docs/pneumatics.md).")
                                                : tr("The trains the server runs: the realistic air as in openRTS."));
    // Derailment in the trains the server steps (ServerOptions::derailment,
    // as --no-derail; 2026-12-20): the players' own setting is single
    // player's only.
    ui::wrapped_checkbox(tr("Derailment"), &form.derailment);
    ImGui::TextWrapped("%s", form.derailment ? tr("A car of the trains the server runs comes off the rails on a curve taken too fast and at a hard hit.")
                             : form.server_runs_trains
                                 ? tr("No train the server runs ever comes off the rails; handy on routes whose speed limits do not match their curves.")
                                 : tr("No train the server runs ever comes off the rails (its TRAFFIC, nobody's cars); a train a player's openRTS runs derails as before."));
    // As --no-release-delay (ServerOptions::release_delay).
    ui::wrapped_checkbox(tr("A route given up before a train keeps its time delay"), &form.release_delay);
    ImGui::TextWrapped("%s", form.release_delay ? tr("It is let go in 3 min (a shunting one in 1 min), as on the railway.") : tr("It is let go in a few seconds."));
    // The interlocking on the route for the dispatchers' АРМ, as
    // --signalling-route (the user 2026-12-19: the server started from its
    // window had no way to it).
    ui::wrapped_checkbox(tr("The interlocking on the route, for the dispatchers' АРМ (experimental)"), &form.signalling_route);
    ImGui::TextWrapped("%s", form.signalling_route
                                 ? tr("The server itself keeps the stations' routes, switches and signals under the players' trains. Needed for the dispatchers' console (АРМ) to show the stations.")
                                 : tr("Off: signals and routes work as in RTS; the dispatchers' console (АРМ) shows no stations."));
    // As --signalling-compare: it only looks at both, whichever runs the signals.
    ImGui::BeginDisabled(!form.signalling_route);
    ui::wrapped_checkbox(tr("Compare the route's signals with openRTS's and keep a journal (for testers)"), &form.signalling_compare);
    // As --signalling-lights: who lights the signals of the zones the map's signalling.json5 names.
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(tr("The lights in the map's zones"));
    ImGui::SameLine();
    int lights = form.signalling_lights ? 1 : 0;
    const char* const who[] = {tr("the map's signalling"), "openRTS"};
    ImGui::SetNextItemWidth(std::min(ImGui::GetContentRegionAvail().x, ImGui::GetFontSize() * 14.0f));
    if (ImGui::Combo("##signalling_lights", &lights, who, 2)) form.signalling_lights = lights == 1;
    ImGui::TextWrapped("%s", tr("The zones are in the map's signalling.json5; without it the map lights every signal."));
    ImGui::EndDisabled();
    ImGui::TextUnformatted(tr("Script mods (their ids, by spaces)"));
    ImGui::SetNextItemWidth(-1.0f);
    ImGui::InputTextWithHint("##mods", tr("e.g. station_stats day_clock"), form.mods, sizeof form.mods);
    ImGui::TextWrapped("%s", form.mods[0] ? tr("Each from MODS_OPENRTS/<id> (a folder or <id>.zip) or a pack with that id; their server side runs on the server (docs/mods-api.md).")
                                          : tr("No script mods: the server runs without them."));
    ui::wrapped_checkbox(tr("Reload a script mod when its files change"), &form.mods_watch);
    ui::wrapped_checkbox(tr("Mods' native modules: let the mods installed here load their own programs (DLL)"), &form.native_modules);
    if (form.native_modules)
        ui::wrapped_hint(tr("A native module has full access to this computer. Each file is confirmed by its SHA-256 on the \"Mods\" tab before it loads."));
    ImGui::TextUnformatted(tr("The server's folder (the route database it saves)"));
    ImGui::SetNextItemWidth(-1.0f);
    ImGui::InputText("##data", form.data, sizeof form.data);
    if (!form.error.empty()) ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.4f, 1.0f), "%s", form.error.c_str());
    bool start = false;
    ImGui::BeginDisabled(form.route < 0);
    if (ImGui::Button(tr("Start"), ImVec2(120.0f, 0.0f))) start = true;
    ImGui::EndDisabled();
    ImGui::PopItemWidth();
    ImGui::PopTextWrapPos();
    ImGui::End();
    if (start) {
        if (!parse_time_of_day(form.time)) {
            form.error = tr("the time is HH:MM or HH:MM:SS");
        } else {
            form.error.clear();
            form.loading = 1;
        }
    }
    return false;
}

} // namespace

int run_server_window(SessionSettings settings, const std::vector<std::string>& commands, const fs::path& capture, const double capture_at,
                      const WindowGiven given) {
#ifndef _WIN32
    (void)settings;
    (void)commands;
    (void)capture;
    (void)capture_at;
    std::cerr << "the server's window is Windows-only for now: --no-window --route <folder>" << std::endl;
    return 2;
#else
    if (!glfwInit()) {
        std::cerr << "error: no window system (glfwInit); run with --no-window" << std::endl;
        return 1;
    }
    auto device = renderer::create_wgpu_device(renderer::GraphicsBackend::automatic);
    if (!device.ok()) {
        std::cerr << "error: no GPU device: " << device.error << "; run with --no-window" << std::endl;
        server_log(trf("the window has no video device: %s", device.error.c_str()));
        glfwTerminate();
        return 1;
    }
    {
        // A server on a computer without a video card draws in software:
        // the journal says with what.
        const auto capabilities = renderer::renderer_capabilities();
        server_log(trf("the window draws with %s on %s (%s)", capabilities.backend.c_str(), capabilities.adapter.c_str(),
                       capabilities.driver.c_str()));
    }
    glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
    // A capture is drawn into its file alone: no window comes up over what is on the screen.
    if (!capture.empty()) glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    GLFWwindow* window = glfwCreateWindow(1500, 900, "openRTS server", nullptr, nullptr);
    if (!window) {
        std::cerr << "error: the window could not be made; run with --no-window" << std::endl;
        glfwTerminate();
        return 1;
    }
    int exit_code = 0;
    {
        auto surface = std::make_unique<Surface>(device.context, window);
        if (!surface->ok()) {
            std::cerr << "error: the window's surface could not be made; run with --no-window" << std::endl;
            glfwDestroyWindow(window);
            glfwTerminate();
            return 1;
        }
        if (settings.data.empty()) settings.data = core::find_user_data_directory();
        IMGUI_CHECKVERSION();
        ImGui::CreateContext();
        const auto layout = utf8_path(settings.data / "server_imgui.ini");
        ImGui::GetIO().IniFilename = layout.c_str();
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_DockingEnable;
        ImGui::StyleColorsDark();
        ui::load_fonts();
        ImGui_ImplGlfw_InitForOther(window, true);
        ImGui_ImplWGPU_InitInfo info{};
        info.Device = device.context.device();
        info.NumFramesInFlight = 3;
        info.RenderTargetFormat = surface->format();
        info.DepthStencilFormat = WGPUTextureFormat_Undefined;
        ImGui_ImplWGPU_Init(&info);

        StartForm form;
        std::snprintf(form.root, sizeof form.root, "%s", utf8_path(settings.root).c_str());
        std::snprintf(form.data, sizeof form.data, "%s", utf8_path(settings.data).c_str());
        form.season = settings.season;
        form.weather = settings.weather;
        std::snprintf(form.time, sizeof form.time, "%s", clock_text(settings.time_of_day).substr(0, 5).c_str());
        form.port = settings.port;
        form.admit = settings.admit;
        form.old_versions = settings.old_versions;
        std::snprintf(form.password, sizeof form.password, "%s", settings.dispatcher_password.c_str());
        form.discord = settings.discord_join;
        form.fast_positions = settings.fast_positions;
        form.server_runs_trains = settings.server_runs_trains;
        form.physical_air = settings.physical_air;
        form.derailment = settings.derailment;
        form.release_delay = settings.release_delay;
        form.signalling_route = form.signalling_route || settings.signalling_route;
        form.signalling_compare = form.signalling_compare || settings.signalling_compare;
        form.signalling_lights = form.signalling_lights && settings.signalling_lights;
        form.udp_positions = settings.udp_positions;
        form.voice = settings.voice;
        form.record_voice = settings.record_voice;
        form.packet_dump = settings.packet_dump;
        form.protocol2 = settings.protocol != 1;
        if (settings.max_players > 0) form.places = static_cast<int>(settings.max_players);
        std::snprintf(form.address, sizeof form.address, "%s", settings.public_address.c_str());
        form.list_routes();
        form.pick_route(settings.route);
        // Started without a route: the form as it was last started, but for
        // what the command line gave (the start menu: the folder, the port).
        const auto remembered = settings.data / "server_window.ini";
        if (settings.route.empty()) {
            form.load(remembered);
            if (given.root) {
                std::snprintf(form.root, sizeof form.root, "%s", utf8_path(settings.root).c_str());
                const auto kept = form.route >= 0 ? form.routes[static_cast<std::size_t>(form.route)] : std::string();
                form.list_routes();
                form.route = -1;
                form.pick_route(kept);
            }
            if (given.port) form.port = settings.port;
            if (given.password) std::snprintf(form.password, sizeof form.password, "%s", settings.dispatcher_password.c_str());
        }
        // The script mods of --mod over those remembered; --no-mod-watch too.
        if (!settings.mods_watch) form.mods_watch = false;
        if (!settings.derailment) form.derailment = false; // --no-derail
        if (!settings.release_delay) form.release_delay = false; // --no-release-delay
        if (settings.old_versions) form.old_versions = true;     // --old-versions
        if (settings.native_modules) form.native_modules = true;
        if (!settings.mods.empty()) {
            std::string ids;
            for (const auto& id : settings.mods) ids += (ids.empty() ? "" : " ") + id;
            std::snprintf(form.mods, sizeof form.mods, "%s", ids.c_str());
        }
        // A check (--capture) starts the route given at once.
        if (!capture.empty() && form.route >= 0) form.loading = 1;

        std::unique_ptr<ServerSession> session;
        std::unique_ptr<Console> console;
        const auto opened = std::chrono::steady_clock::now();
        std::optional<std::chrono::steady_clock::time_point> started;
        WGPUQueue queue = wgpuDeviceGetQueue(device.context.device());
        std::string title = "openRTS server";
        // The window's picture failed (a frame the video card refused, or its
        // device lost): the server goes on, nothing of that device is drawn
        // with again; a new device, surface and drawing after a pause
        // (testers 2026-12-22: the server closed twice in an evening, its
        // window's frame refused by a 2 GB card the game on the same computer
        // had filled; wgpu-native panicked and ended the whole program —
        // openRTS's tells it by the frame's status since).
        bool picture_failed = false;
        auto picture_retry = std::chrono::steady_clock::now();
        const auto picture_lost = [&](const std::string& what) {
            picture_failed = true;
            picture_retry = std::chrono::steady_clock::now() + std::chrono::seconds(5);
            server_log(trf("the window's picture failed (%s): the server goes on; the window gets a new video device in 5 s", what.c_str()));
            glfwSetWindowTitle(window, (title + tr(" (the window is not drawn: the video card)")).c_str());
            // Let go; the device itself kept as it is (nothing more asked
            // of a broken one).
            ImGui_ImplWGPU_Shutdown();
            if (surface) surface->let_go();
            surface.reset();
            if (queue) wgpuQueueRelease(queue);
            queue = nullptr;
            (void)new renderer::WgpuDeviceContextResult(std::move(device));
            renderer::forget_device_lost();
        };
        const auto remake_picture = [&] {
            picture_retry = std::chrono::steady_clock::now() + std::chrono::seconds(10);
            {
                auto fresh = renderer::create_wgpu_device(renderer::GraphicsBackend::automatic);
                if (!fresh.ok()) {
                    server_log(trf("the window's new video device: %s; tried again in 10 s", fresh.error.c_str()));
                    return;
                }
                auto fresh_surface = std::make_unique<Surface>(fresh.context, window);
                if (!fresh_surface->ok()) {
                    server_log(tr("the window's new surface could not be made: tried again in 10 s"));
                    return;
                }
                device = std::move(fresh);
                surface = std::move(fresh_surface);
                queue = wgpuDeviceGetQueue(device.context.device());
                ImGui_ImplWGPU_InitInfo again{};
                again.Device = device.context.device();
                again.NumFramesInFlight = 3;
                again.RenderTargetFormat = surface->format();
                again.DepthStencilFormat = WGPUTextureFormat_Undefined;
                ImGui_ImplWGPU_Init(&again);
                picture_failed = false;
                glfwSetWindowTitle(window, title.c_str());
                server_log(tr("the window is drawn again with a new video device"));
            }
        };
        bool picture_broken = false; // the check's failure, done once
        // The game steps on a thread of its own, every 20 ms as without the
        // window: a slow window (a computer without a video card draws it
        // in software) no longer slows the game (2026-11-21: on such a
        // server the players' world came in seconds apart). The console
        // reads and changes the game under the same lock; the drawing and
        // the present are outside it.
        std::mutex game_lock;
        std::atomic<bool> stepping = false;
        // The game's step first (2026-11-30: the window took the lock back
        // at once, frame after frame, drawing Kuban's map; a train the
        // server runs was stepped seldom: its speed jumped, its sound broke,
        // its КЛУБ lagged behind): the window waits while the step does.
        std::atomic<bool> step_waiting = false;
        std::thread stepper;
        const auto stop_stepping = [&] {
            stepping = false;
            if (stepper.joinable()) stepper.join();
        };
        bool running = true;
        while (running && !glfwWindowShouldClose(window)) {
            glfwPollEvents();
            int width = 0, height = 0;
            glfwGetFramebufferSize(window, &width, &height);
            if (!picture_failed) surface->resize(width, height);
            // Minimised: no frame is asked of the surface (asked at no size
            // it goes out of date), the console runs on a few times a second.
            const bool hidden = width <= 0 || height <= 0 || glfwGetWindowAttrib(window, GLFW_ICONIFIED) == GLFW_TRUE;
            const auto now = std::chrono::steady_clock::now();

            if (!picture_failed) ImGui_ImplWGPU_NewFrame();
            ImGui_ImplGlfw_NewFrame();
            ui::narrow_collapsed_windows();
            ImGui::NewFrame();
            if (console) {
                while (step_waiting.load()) std::this_thread::yield();
                const std::lock_guard lock(game_lock);
                running = console->draw();
                // The rain's and snow's strength and the wind as last set (here,
                // by a dispatcher or a command): kept for the next start.
                if (const auto& effects = session->game().weather_effects(); !(effects == form.weather_effects)) {
                    form.weather_effects = effects;
                    form.save(remembered);
                }
            } else if (draw_form(form)) {
                SessionSettings chosen = settings;
                chosen.root = path_of(form.root);
                chosen.data = path_of(form.data);
                chosen.route = form.routes[static_cast<std::size_t>(form.route)];
                chosen.season = static_cast<std::uint8_t>(form.season);
                chosen.weather = static_cast<std::uint8_t>(form.weather);
                chosen.weather_dynamic = form.weather_dynamic;
                chosen.weather_effects = form.weather_effects;
                chosen.time_of_day = parse_time_of_day(form.time).value_or(12.0 * 3600.0);
                chosen.port = static_cast<std::uint16_t>(form.port);
                chosen.admit = form.admit;
                chosen.old_versions = form.old_versions;
                chosen.dispatcher_password = form.password;
                chosen.discord_join = form.discord;
                chosen.fast_positions = form.fast_positions;
                chosen.server_runs_trains = form.server_runs_trains;
                chosen.physical_air = form.physical_air;
                chosen.derailment = form.derailment;
                chosen.release_delay = form.release_delay;
                chosen.signalling_route = form.signalling_route;
                chosen.signalling_compare = form.signalling_route && form.signalling_compare;
                chosen.signalling_lights = form.signalling_lights;
                chosen.udp_positions = form.udp_positions;
                chosen.voice = form.voice;
                chosen.record_voice = form.voice && form.record_voice;
                chosen.tapes = form.tapes;
                chosen.packet_dump = form.packet_dump;
                chosen.protocol = form.protocol2 ? 2 : 1;
                chosen.max_players = static_cast<std::uint32_t>(form.places);
                chosen.public_address = form.address;
                // The mods' ids typed; those of --mod when none.
                if (const auto typed = command_words(form.mods); !typed.empty()) chosen.mods = typed;
                chosen.mods_watch = form.mods_watch;
                chosen.native_modules = form.native_modules;
                std::string error;
                std::vector<std::string> lines;
                std::error_code made;
                fs::create_directories(remembered.parent_path(), made);
                form.save(remembered);
                session = ServerSession::start(chosen, error, lines);
                form.loading = 0;
                if (!session) {
                    form.error = error;
                    for (const auto& line : lines) server_log(line);
                    server_log(tr("error: ") + error);
                } else {
                    started = std::chrono::steady_clock::now();
                    console = std::make_unique<Console>(*session);
                    for (const auto& line : lines) console->log(line);
                    for (const auto& line : commands) console->run(line);
                    title = "openRTS server: " + chosen.route;
                    glfwSetWindowTitle(window, title.c_str());
                    stepping = true;
                    stepper = std::thread([&session, &game_lock, &stepping, &step_waiting, start = *started] {
                        while (stepping) {
                            {
                                step_waiting = true;
                                const std::lock_guard lock(game_lock);
                                step_waiting = false;
                                session->step(std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count());
                            }
                            std::this_thread::sleep_for(std::chrono::milliseconds(10));
                        }
                    });
                }
            }
            ImGui::Render();
            // A check: the window's picture after `capture_at` s, then it closes.
            const auto since = std::chrono::duration<double>(now - (started ? *started : opened)).count();
            if (!capture.empty() && (started || form.loading == 0) && since >= capture_at && !picture_failed) {
                exit_code = capture_frame(device.context, surface->format(), surface->width(), surface->height(), capture) ? 0 : 1;
                std::cout << (exit_code == 0 ? "window captured to " : "the capture failed: ") << utf8_path(capture) << std::endl;
                break;
            }
            if (picture_failed) {
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
                if (!hidden && std::chrono::steady_clock::now() >= picture_retry) remake_picture();
            } else if (hidden) {
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
            } else {
                // The check: once the server has run 3 s.
                if (given.break_picture && !picture_broken && started && since >= 3.0) {
                    picture_broken = true;
                    server_log(tr("crash test: the window's picture fails now"));
                    surface->unconfigure();
                }
                // The device lost (its lost callback): no frame asked of it,
                // wgpu-native ends the program on that.
                const char* refused = nullptr;
                if (renderer::device_lost()) {
                    picture_lost(trf("the device was lost: %s", renderer::device_lost_reason().c_str()));
                } else if (const auto frame = surface->acquire(refused)) {
                    const auto encoder = wgpuDeviceCreateCommandEncoder(device.context.device(), nullptr);
                    render_frame(device.context.device(), frame, encoder);
                    const auto commands_buffer = wgpuCommandEncoderFinish(encoder, nullptr);
                    wgpuQueueSubmit(queue, 1, &commands_buffer);
                    wgpuCommandBufferRelease(commands_buffer);
                    wgpuCommandEncoderRelease(encoder);
                    surface->present();
                    wgpuTextureRelease(frame);
                } else if (refused) {
                    picture_lost(trf("the video card refused a frame: %s", tr(refused)));
                }
            }
        }
        stop_stepping();
        if (queue) wgpuQueueRelease(queue);
        console.reset();
        session.reset();
        if (!picture_failed) ImGui_ImplWGPU_Shutdown();
        ImGui_ImplGlfw_Shutdown();
        ImGui::DestroyContext();
    }
    glfwDestroyWindow(window);
    glfwTerminate();
    return exit_code;
#endif
}

} // namespace openrts::server
