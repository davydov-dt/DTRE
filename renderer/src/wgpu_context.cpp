// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/renderer/webgpu_context.hpp>

#include <webgpu/wgpu.h>
#include <openrts/renderer/benchmark_overrides.hpp>
#include <openrts/renderer/ray_scene.hpp>
#include <openrts/renderer/renderer_capabilities.hpp>
#include <openrts/renderer/video_memory.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <mutex>
#include <atomic>
#include <filesystem>
#include <string>
#include <thread>
#include <type_traits>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace openrts::renderer {
namespace {

struct AdapterRequest {
    WGPUAdapter adapter = nullptr;
    WGPURequestAdapterStatus status = WGPURequestAdapterStatus_Unknown;
    bool complete = false;
};

struct DeviceRequest {
    WGPUDevice device = nullptr;
    WGPURequestDeviceStatus status = WGPURequestDeviceStatus_Unknown;
    bool complete = false;
};

void on_adapter(const WGPURequestAdapterStatus status, const WGPUAdapter adapter, WGPUStringView,
                void* userdata, void*) {
    auto& request = *static_cast<AdapterRequest*>(userdata);
    request.status = status;
    request.adapter = adapter;
    request.complete = true;
}

// The errors of the calls made on this thread (GpuErrorCheck), those for
// want of video memory of them, and whether it ran out anywhere. Plain data:
// a thread_local std::string on MinGW's emulated TLS has its storage freed
// before its destructor runs at thread exit (heap corruption with threads
// loading at once).
struct ThreadErrorText {
    std::array<char, 4096> text{};
    std::size_t size = 0;
};
thread_local std::uint64_t thread_errors = 0;
thread_local std::uint64_t thread_memory_errors = 0;
thread_local ThreadErrorText thread_last_error; // its text, for GpuErrorCheck::message
std::atomic<bool> memory_ran_out{false};

// Validation and out-of-memory errors nobody caught: printed, so a broken
// pipeline or binding says what is wrong instead of failing silently; counted
// for the thread that made the call (wgpu-native calls this at once, there).
void on_uncaptured_error(WGPUDevice const*, const WGPUErrorType type, const WGPUStringView message, void*, void*) {
    ++thread_errors;
    const std::string_view text(message.data ? message.data : "",
                                message.data ? (message.length == WGPU_STRLEN ? std::strlen(message.data) : message.length) : 0);
    if (type == WGPUErrorType_OutOfMemory || text.find("Not enough memory left") != std::string_view::npos
        || text.find("OutOfMemory") != std::string_view::npos || text.find("out of memory") != std::string_view::npos) {
        ++thread_memory_errors;
        memory_ran_out = true;
        // Out of memory comes in hundreds while a place loads: the first few
        // as they are, then their count (video_memory.hpp's
        // memory_line_wanted; testers 2026-12-21: 900 of them on a 4 GB card).
        mark_video_memory_short();
        if (!memory_line_wanted(MemoryLine::gpu_error)) {
            thread_last_error.size = (std::min)(text.size(), thread_last_error.text.size());
            if (thread_last_error.size > 0) std::memcpy(thread_last_error.text.data(), text.data(), thread_last_error.size);
            return;
        }
    }
    thread_last_error.size = (std::min)(text.size(), thread_last_error.text.size());
    if (thread_last_error.size > 0) std::memcpy(thread_last_error.text.data(), text.data(), thread_last_error.size);
    // Through std::cerr: the C streams do not reach the game's log window.
    std::cerr << "WebGPU error " + std::to_string(static_cast<int>(type)) + ": " + std::string(text) + "\n" << std::flush;
    // Lost by a call that wraps it (a frame's texture, a submit): wgpu-native
    // takes it for a validation error and calls no lost callback, and the game
    // stood still on its last picture with this line every frame.
    if (text.find("device is lost") != std::string_view::npos) note_device_lost(text);
}

std::atomic<bool> lost_flag{false};
std::mutex lost_mutex;
std::string lost_reason;

// The device lost while running. wgpu-native gives the reason Destroyed for
// every loss, and calls this only from a call the lost device refused, never as
// we let the device go: Destroyed is no end of our own.
void on_device_lost(WGPUDevice const*, const WGPUDeviceLostReason reason, const WGPUStringView message, void*, void*) {
    if (reason == WGPUDeviceLostReason_InstanceDropped || reason == WGPUDeviceLostReason_FailedCreation) return;
    const std::string text(message.data ? message.data : "",
                           message.data ? (message.length == WGPU_STRLEN ? std::strlen(message.data) : message.length) : 0);
    note_device_lost(text);
}

void on_device(const WGPURequestDeviceStatus status, const WGPUDevice device, WGPUStringView,
               void* userdata, void*) {
    auto& request = *static_cast<DeviceRequest*>(userdata);
    request.status = status;
    request.device = device;
    request.complete = true;
}

template <typename Request>
[[nodiscard]] bool wait_for_request(const WGPUInstance instance, Request& request) {
    constexpr auto timeout = std::chrono::seconds(5);
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (!request.complete && std::chrono::steady_clock::now() < deadline) {
        wgpuInstanceProcessEvents(instance);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return request.complete;
}

// The DXC compiler beside the program (dxcompiler.dll), UTF-8; empty: none.
std::string dxc_beside_program() {
#ifdef _WIN32
    wchar_t buffer[MAX_PATH * 2]{};
    const DWORD length = GetModuleFileNameW(nullptr, buffer, static_cast<DWORD>(std::size(buffer)));
    if (length == 0) return {};
    const auto path = std::filesystem::path(std::wstring(buffer, length)).parent_path() / L"dxcompiler.dll";
    std::error_code error;
    if (!std::filesystem::exists(path, error) || !std::filesystem::exists(path.parent_path() / L"dxil.dll", error)) return {};
    const auto text = path.u8string();
    return std::string(text.begin(), text.end());
#else
    return {};
#endif
}

WGPUInstanceBackend instance_backends(const GraphicsBackend backend) {
    switch (backend) {
    case GraphicsBackend::vulkan: return WGPUInstanceBackend_Vulkan;
    case GraphicsBackend::d3d12: return WGPUInstanceBackend_DX12;
    case GraphicsBackend::opengl: return WGPUInstanceBackend_GL;
    case GraphicsBackend::automatic: break;
    }
    return WGPUInstanceBackend_All;
}

WGPUBackendType adapter_backend(const GraphicsBackend backend) {
    switch (backend) {
    case GraphicsBackend::vulkan: return WGPUBackendType_Vulkan;
    case GraphicsBackend::d3d12: return WGPUBackendType_D3D12;
    case GraphicsBackend::opengl: return WGPUBackendType_OpenGL;
    case GraphicsBackend::automatic: break;
    }
    return WGPUBackendType_Undefined;
}

} // namespace

GpuErrorCheck::GpuErrorCheck() noexcept : errors_(thread_errors), memory_(thread_memory_errors) {}

bool GpuErrorCheck::failed() const noexcept {
    return thread_errors != errors_;
}

bool GpuErrorCheck::out_of_memory() const noexcept {
    return thread_memory_errors != memory_;
}

std::string GpuErrorCheck::message() const {
    return failed() ? std::string(thread_last_error.text.data(), thread_last_error.size) : std::string{};
}

bool video_memory_ran_out() noexcept {
    return memory_ran_out.exchange(false);
}

void note_video_memory_short() noexcept {
    ++thread_memory_errors;
    memory_ran_out = true;
    mark_video_memory_short();
}

WGPUCommandBuffer finish_commands(const WGPUCommandEncoder encoder) {
    const GpuErrorCheck check;
    WGPUCommandBuffer commands = wgpuCommandEncoderFinish(encoder, nullptr);
    if (commands && check.failed()) {
        wgpuCommandBufferRelease(commands);
        return nullptr;
    }
    return commands;
}

void clear_new_targets(const WGPUDevice device, const std::initializer_list<WGPUTextureView> views) {
    const auto encoder = wgpuDeviceCreateCommandEncoder(device, nullptr);
    for (const auto view : views) {
        if (!view) continue;
        const WGPURenderPassColorAttachment colour{
            .view = view,
            .depthSlice = WGPU_DEPTH_SLICE_UNDEFINED,
            .loadOp = WGPULoadOp_Clear,
            .storeOp = WGPUStoreOp_Store,
            .clearValue = {0.0, 0.0, 0.0, 0.0},
        };
        const WGPURenderPassDescriptor descriptor{.colorAttachmentCount = 1, .colorAttachments = &colour};
        const auto pass = wgpuCommandEncoderBeginRenderPass(encoder, &descriptor);
        wgpuRenderPassEncoderEnd(pass);
        wgpuRenderPassEncoderRelease(pass);
    }
    const auto commands = finish_commands(encoder);
    const auto queue = wgpuDeviceGetQueue(device);
    if (commands) wgpuQueueSubmit(queue, 1, &commands);
    wgpuQueueRelease(queue);
    if (commands) wgpuCommandBufferRelease(commands);
    wgpuCommandEncoderRelease(encoder);
}

std::string_view graphics_backend_key(const GraphicsBackend backend) noexcept {
    switch (backend) {
    case GraphicsBackend::vulkan: return "vulkan";
    case GraphicsBackend::d3d12: return "dx12";
    case GraphicsBackend::opengl: return "opengl";
    case GraphicsBackend::automatic: break;
    }
    return "auto";
}

std::optional<GraphicsBackend> parse_graphics_backend(const std::string_view key) noexcept {
    if (key == "auto") return GraphicsBackend::automatic;
    if (key == "vulkan") return GraphicsBackend::vulkan;
    if (key == "dx12" || key == "d3d12") return GraphicsBackend::d3d12;
    if (key == "opengl" || key == "gl") return GraphicsBackend::opengl;
    return std::nullopt;
}

std::string_view adapter_backend_name(const WGPUAdapter adapter) {
    if (!adapter) return "-";
    WGPUAdapterInfo info{};
    wgpuAdapterGetInfo(adapter, &info);
    const auto type = info.backendType;
    wgpuAdapterInfoFreeMembers(info);
    switch (type) {
    case WGPUBackendType_Vulkan: return "Vulkan";
    case WGPUBackendType_D3D12: return "DirectX 12";
    case WGPUBackendType_D3D11: return "DirectX 11";
    case WGPUBackendType_OpenGL: return "OpenGL";
    case WGPUBackendType_OpenGLES: return "OpenGL ES";
    case WGPUBackendType_Metal: return "Metal";
    default: return "?";
    }
}

namespace {

std::string string_of(const WGPUStringView view) {
    if (!view.data) return {};
    return std::string(view.data, view.length == WGPU_STRLEN ? std::strlen(view.data) : view.length);
}

std::string lower_ascii(std::string text) {
    for (char& c : text)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return text;
}

// Drawn by the CPU, by its type, or by its name where the API does not say so:
// OpenGL over the software Direct3D 12 (Windows 11's OpenGL compatibility
// pack: "D3D12 (Microsoft Basic Render Driver)"), Mesa's llvmpipe,
// SwiftShader.
bool adapter_is_software(const WGPUAdapter adapter) {
    WGPUAdapterInfo info{};
    if (wgpuAdapterGetInfo(adapter, &info) != WGPUStatus_Success) return false;
    const std::string name = lower_ascii(string_of(info.device));
    const bool cpu = info.adapterType == WGPUAdapterType_CPU || name.find("basic render") != std::string::npos
                     || name.find("llvmpipe") != std::string::npos || name.find("swiftshader") != std::string::npos;
    wgpuAdapterInfoFreeMembers(info);
    return cpu;
}

const char* adapter_type_name(const WGPUAdapterType type) {
    switch (type) {
    case WGPUAdapterType_DiscreteGPU: return ui::tr("discrete card");
    case WGPUAdapterType_IntegratedGPU: return ui::tr("integrated card");
    case WGPUAdapterType_CPU: return ui::tr("software (CPU)");
    default: return "?";
    }
}

// Says every video card `backends` offers ("graphics: video cards") and
// returns the first whose name holds OPENRTS_GPU (any case), with its own
// reference, or null (none named or none matched: the fastest is asked for).
WGPUAdapter choose_named_adapter(const WGPUInstance instance, const WGPUInstanceBackend backends, const std::string_view api) {
    const WGPUInstanceEnumerateAdapterOptions options{.nextInChain = nullptr, .backends = backends};
    const std::size_t count = wgpuInstanceEnumerateAdapters(instance, &options, nullptr);
    std::vector<WGPUAdapter> adapters(count, nullptr);
    if (count != 0) wgpuInstanceEnumerateAdapters(instance, &options, adapters.data());
    const char* named = std::getenv("OPENRTS_GPU");
    const std::string wanted = named ? lower_ascii(named) : std::string();
    WGPUAdapter chosen = nullptr;
    std::string list;
    for (const WGPUAdapter adapter : adapters) {
        if (!adapter) continue;
        WGPUAdapterInfo info{};
        if (wgpuAdapterGetInfo(adapter, &info) == WGPUStatus_Success) {
            const std::string name = string_of(info.device);
            if (!list.empty()) list += "; ";
            list += name + " (" + adapter_type_name(info.adapterType) + ")";
            if (!chosen && !wanted.empty() && lower_ascii(name).find(wanted) != std::string::npos) {
                chosen = adapter;
                wgpuAdapterAddRef(adapter);
            }
            wgpuAdapterInfoFreeMembers(info);
        }
        wgpuAdapterRelease(adapter);
    }
    const std::string api_text(api);
    std::fprintf(stdout, "%s%c", ui::trf("graphics: video cards (%s): %s", api_text.c_str(), list.empty() ? "-" : list.c_str()).c_str(), 10);
    if (!wanted.empty() && !chosen)
        std::fprintf(stdout, "%s%c", ui::trf("graphics: no video card's name holds OPENRTS_GPU=%s; the fastest taken", wanted.c_str()).c_str(), 10);
    std::fflush(stdout);
    return chosen;
}

// Every limit unset (wgpu-native keeps its own for those), then raised to
// what openRTS wants where the adapter has as much (else the adapter's).
WGPULimits wanted_limits(const WGPUAdapter adapter) {
    WGPULimits limits{};
    std::memset(&limits, 0xFF, sizeof limits); // WGPU_LIMIT_U32_UNDEFINED / U64
    limits.nextInChain = nullptr;
    WGPULimits offered{};
    if (wgpuAdapterGetLimits(adapter, &offered) != WGPUStatus_Success) return limits;
    const auto take = [](auto& field, const auto adapter_has, const auto wanted) {
        using T = std::remove_reference_t<decltype(field)>;
        field = static_cast<T>(std::min<std::uint64_t>(adapter_has, wanted));
    };
    take(limits.maxStorageBuffersPerShaderStage, offered.maxStorageBuffersPerShaderStage, 16u);
    take(limits.maxStorageTexturesPerShaderStage, offered.maxStorageTexturesPerShaderStage, 8u);
    take(limits.maxSampledTexturesPerShaderStage, offered.maxSampledTexturesPerShaderStage, 32u);
    take(limits.maxBindGroups, offered.maxBindGroups, 8u);
    take(limits.maxTextureArrayLayers, offered.maxTextureArrayLayers, 2048u);
    take(limits.maxComputeWorkgroupStorageSize, offered.maxComputeWorkgroupStorageSize, 32768u);
    take(limits.maxComputeInvocationsPerWorkgroup, offered.maxComputeInvocationsPerWorkgroup, 1024u);
    take(limits.maxComputeWorkgroupSizeX, offered.maxComputeWorkgroupSizeX, 1024u);
    take(limits.maxComputeWorkgroupSizeY, offered.maxComputeWorkgroupSizeY, 1024u);
    // wgpu-native takes a binding's size as 32 bits: 1 GB at most.
    take(limits.maxStorageBufferBindingSize, offered.maxStorageBufferBindingSize, std::uint64_t{1} << 30);
    take(limits.maxBufferSize, offered.maxBufferSize, std::uint64_t{1} << 32);
    limits.maxStorageBufferBindingSize = std::min(limits.maxStorageBufferBindingSize, limits.maxBufferSize);
    return limits;
}

// The capabilities (renderer_capabilities.hpp) of the device just made: its
// features as the adapter offers them and the device has them, its limits.
void record_capabilities(const WGPUAdapter adapter, const WGPUDevice device) {
    RendererCapabilities capabilities;
    WGPUAdapterInfo info{};
    if (wgpuAdapterGetInfo(adapter, &info) == WGPUStatus_Success) {
        capabilities.adapter = string_of(info.device);
        if (capabilities.adapter.empty()) capabilities.adapter = string_of(info.description);
        capabilities.driver = string_of(info.description);
        capabilities.vendor_id = info.vendorID;
        capabilities.device_id = info.deviceID;
        wgpuAdapterInfoFreeMembers(info);
    }
    capabilities.backend = std::string(adapter_backend_name(adapter));
    const auto feature = [&](const Capability c, const std::uint32_t name) {
        auto& state = capabilities.states[static_cast<std::size_t>(c)];
        state.in_api = true;
        state.offered = wgpuAdapterHasFeature(adapter, static_cast<WGPUFeatureName>(name));
        state.enabled = wgpuDeviceHasFeature(device, static_cast<WGPUFeatureName>(name));
    };
    feature(Capability::timestamp_query, WGPUFeatureName_TimestampQuery);
    feature(Capability::bc_textures, WGPUFeatureName_TextureCompressionBC);
    feature(Capability::texture_binding_array, WGPUNativeFeature_TextureBindingArray);
    feature(Capability::buffer_binding_array, WGPUNativeFeature_BufferBindingArray);
    feature(Capability::storage_binding_array, WGPUNativeFeature_StorageResourceBindingArray);
    feature(Capability::non_uniform_indexing, WGPUNativeFeature_SampledTextureAndStorageBufferArrayNonUniformIndexing);
    feature(Capability::partially_bound, WGPUNativeFeature_PartiallyBoundBindingArray);
    feature(Capability::subgroups, WGPUNativeFeature_Subgroup);
    feature(Capability::shader_f16, WGPUFeatureName_ShaderF16);
    feature(Capability::shader_int64, WGPUNativeFeature_ShaderInt64);
#ifdef OPENRTS_HAS_RAY_QUERY
    feature(Capability::ray_query, WGPUNativeFeature_RayQuery);
    auto& micromaps = capabilities.states[static_cast<std::size_t>(Capability::opacity_micromaps)];
    micromaps.in_api = true;
    micromaps.offered = micromaps.enabled = wgpuDeviceSupportsOpacityMicromaps(device);
#else
    capabilities.states[static_cast<std::size_t>(Capability::ray_query)].note = "wgpu-native without openRTS's ray queries";
#endif
    // wgpu has them (SHADER_FLOAT32_ATOMIC; EXPERIMENTAL_RAY_HIT_VERTEX_RETURN,
    // Vulkan only), the C API of wgpu-native 27 not.
    capabilities.states[static_cast<std::size_t>(Capability::float32_atomics)].note = "not in wgpu-native's C API";
    capabilities.states[static_cast<std::size_t>(Capability::ray_hit_vertex_return)].note = "not in wgpu-native's C API (wgpu: Vulkan only)";

    WGPULimits adapter_limits{};
    WGPULimits device_limits{};
    const bool have_adapter = wgpuAdapterGetLimits(adapter, &adapter_limits) == WGPUStatus_Success;
    const bool have_device = wgpuDeviceGetLimits(device, &device_limits) == WGPUStatus_Success;
    const auto limit = [&](const char* name, const std::uint64_t adapter_has, const std::uint64_t device_has) {
        capabilities.limits.push_back({name, have_adapter ? adapter_has : 0, have_device ? device_has : 0});
    };
    const auto& a = adapter_limits;
    const auto& d = device_limits;
    limit("bind_groups", a.maxBindGroups, d.maxBindGroups);
    limit("bindings_per_group", a.maxBindingsPerBindGroup, d.maxBindingsPerBindGroup);
    limit("storage_buffers_per_stage", a.maxStorageBuffersPerShaderStage, d.maxStorageBuffersPerShaderStage);
    limit("storage_textures_per_stage", a.maxStorageTexturesPerShaderStage, d.maxStorageTexturesPerShaderStage);
    limit("sampled_textures_per_stage", a.maxSampledTexturesPerShaderStage, d.maxSampledTexturesPerShaderStage);
    limit("samplers_per_stage", a.maxSamplersPerShaderStage, d.maxSamplersPerShaderStage);
    limit("uniform_buffers_per_stage", a.maxUniformBuffersPerShaderStage, d.maxUniformBuffersPerShaderStage);
    limit("storage_buffer_binding_size", a.maxStorageBufferBindingSize, d.maxStorageBufferBindingSize);
    limit("buffer_size", a.maxBufferSize, d.maxBufferSize);
    limit("texture_2d_size", a.maxTextureDimension2D, d.maxTextureDimension2D);
    limit("texture_array_layers", a.maxTextureArrayLayers, d.maxTextureArrayLayers);
    limit("workgroup_storage_size", a.maxComputeWorkgroupStorageSize, d.maxComputeWorkgroupStorageSize);
    limit("workgroup_invocations", a.maxComputeInvocationsPerWorkgroup, d.maxComputeInvocationsPerWorkgroup);
    for (const auto& line : describe_capabilities(capabilities)) std::fprintf(stdout, "%s%c", line.c_str(), 10);
    std::fflush(stdout);
    set_renderer_capabilities(std::move(capabilities));
}

// wgpu-native's own log: its checks, and the drivers' shader compilers and
// linkers on OpenGL (testers 2026-12-15: a Radeon HD 7520G hung in its first
// frame, and nothing of wgpu's own was in the log). Errors and warnings by
// default (its adapters' warnings: a driver's limits it does not believe,
// as an AMD's 0 storage buffers for vertex shaders), at most 200 lines;
// OPENRTS_WGPU_LOG=error, warn, info, debug or trace that much, with no
// limit; =off nothing.
std::atomic<bool> wgpu_log_limited{true};

void on_wgpu_log(const WGPULogLevel level, const WGPUStringView message, void*) {
    static std::atomic<int> lines{0};
    if (wgpu_log_limited.load()) {
        const int n = ++lines;
        if (n > 200) {
            if (n % 1000 == 0) {
                std::fprintf(stderr, "wgpu: %d log lines so far%c", n, 10);
                std::fflush(stderr);
            }
            return;
        }
    }
    const char* name = level == WGPULogLevel_Error ? "error"
        : level == WGPULogLevel_Warn               ? "warning"
        : level == WGPULogLevel_Info               ? "info"
        : level == WGPULogLevel_Debug              ? "debug"
                                                   : "trace";
    const std::size_t length = message.data ? (message.length == WGPU_STRLEN ? std::strlen(message.data) : message.length) : 0;
    std::fprintf(stderr, "wgpu %s: %.*s%c", name, static_cast<int>(length), message.data ? message.data : "", 10);
    std::fflush(stderr);
}

void start_wgpu_log() {
    static std::once_flag once;
    std::call_once(once, [] {
        WGPULogLevel level = WGPULogLevel_Warn;
        if (const char* value = std::getenv("OPENRTS_WGPU_LOG")) {
            const std::string setting = lower_ascii(value);
            if (setting == "off") return;
            if (setting == "error") level = WGPULogLevel_Error;
            if (setting == "info") level = WGPULogLevel_Info;
            if (setting == "debug") level = WGPULogLevel_Debug;
            if (setting == "trace") level = WGPULogLevel_Trace;
            wgpu_log_limited = false;
        }
        wgpuSetLogCallback(on_wgpu_log, nullptr);
        wgpuSetLogLevel(level);
    });
}

// The GPU's timestamps (the passes' timer, the overlay's GPU times) on this
// API: not on OpenGL unless OPENRTS_GPU_TIMERS=on, where wgpu reads each
// result back waiting for the video card (glGetQueryObject), and an old
// driver hung in the first frames (testers 2026-12-15, under suspicion, not
// proven); OPENRTS_GPU_TIMERS=off: on no API.
bool gpu_timers_wanted(const GraphicsBackend single) {
    const char* value = std::getenv("OPENRTS_GPU_TIMERS");
    const std::string setting = value ? lower_ascii(value) : std::string{};
    if (setting == "off") return false;
    if (setting == "on") return true;
    return single != GraphicsBackend::opengl;
}

} // namespace

WgpuDeviceContext::~WgpuDeviceContext() {
    if (device_) wgpuDeviceRelease(device_);
    if (adapter_) wgpuAdapterRelease(adapter_);
    if (instance_) wgpuInstanceRelease(instance_);
}

WgpuDeviceContext::WgpuDeviceContext(WgpuDeviceContext&& other) noexcept
    : instance_(other.instance_), adapter_(other.adapter_), device_(other.device_) {
    other.instance_ = nullptr;
    other.adapter_ = nullptr;
    other.device_ = nullptr;
}

WgpuDeviceContext& WgpuDeviceContext::operator=(WgpuDeviceContext&& other) noexcept {
    if (this == &other) return *this;
    if (device_) wgpuDeviceRelease(device_);
    if (adapter_) wgpuAdapterRelease(adapter_);
    if (instance_) wgpuInstanceRelease(instance_);
    instance_ = other.instance_;
    adapter_ = other.adapter_;
    device_ = other.device_;
    other.instance_ = nullptr;
    other.adapter_ = nullptr;
    other.device_ = nullptr;
    return *this;
}

WgpuDeviceContextResult create_headless_wgpu_device() { return create_wgpu_device(GraphicsBackend::automatic); }

WgpuDeviceContextResult create_wgpu_device(const GraphicsBackend backend) {
    // One API at a time, never an instance of every backend: such an
    // instance makes wgpu open DXGI, Direct3D 12 and OpenGL even when it ends
    // on Vulkan, and a hook on all of them (ReShade installed for the game)
    // crashed in dxgi.dll there.
    start_wgpu_log();
    // `intel_integrated` (the automatic choice's Vulkan): set, and no device
    // made, when the adapter is Intel's integrated graphics
    // (automatic_prefers_d3d12): Direct3D 12 is tried first then.
    const auto try_backend = [](const GraphicsBackend single, bool* intel_integrated = nullptr) -> WgpuDeviceContextResult {
        WgpuDeviceContext context;
        WGPUInstanceExtras extras{};
        extras.chain.sType = static_cast<WGPUSType>(WGPUSType_InstanceExtras);
        extras.backends = instance_backends(single);
        // By default wgpu has the video card check the numbers of every
        // indirect draw first: an entry for each of a frame's thousands, a
        // staging buffer and a compute pass before each render pass. They
        // are this program's own, made of the models' ranges
        // (ModelRenderer::prepare). Any flag named takes the check off; this
        // one leaves out the driver's labels, which it gets only with the
        // debug flag. On Vulkan alone: under Direct3D 12 such a draw has its
        // first instance from that check (wgpu-types, InstanceFlags).
        if (single == GraphicsBackend::vulkan) extras.flags = WGPUInstanceFlag_DiscardHalLabels;
        // Direct3D 12's shaders through DXC when its dxcompiler.dll (with
        // dxil.dll) lies beside the program: FXC, the default, took some 20 s
        // for the models' shaders on a fast CPU and minutes on slower ones
        // (the window "not responding" at "starting the graphics"); DXC a
        // fraction of it.
        const std::string dxc = dxc_beside_program();
        if (single == GraphicsBackend::d3d12 && !dxc.empty()) {
            extras.dx12ShaderCompiler = WGPUDx12Compiler_Dxc;
            extras.dxcPath = {.data = dxc.c_str(), .length = dxc.size()};
            extras.dxcMaxShaderModel = WGPUDxcMaxShaderModel_V6_5;
        }
        if (single == GraphicsBackend::d3d12) {
            std::fprintf(stdout, "graphics: Direct3D 12's shaders by %s%c", dxc.empty() ? "FXC (no dxcompiler.dll beside the program: slow)" : "DXC", 10);
            std::fflush(stdout);
        }
        const WGPUInstanceDescriptor instance_descriptor{.nextInChain = &extras.chain};
        context.instance_ = wgpuCreateInstance(&instance_descriptor);
        if (!context.instance_) return {.error = "wgpuCreateInstance returned null."};

        // The video card OPENRTS_GPU names (a part of its name, any case)
        // in place of the fastest one, and every card this API offers said
        // in the log: a laptop's discrete card unused shows there (testers
        // 2026-12-13: an Intel HD 630 at 5-10 fps, whether the PC has
        // another card unknown).
        WGPUAdapter named = choose_named_adapter(context.instance_, extras.backends, graphics_backend_key(single));
        if (named) {
            context.adapter_ = named;
        }

        AdapterRequest adapter_request;
        const WGPURequestAdapterOptions adapter_options{
            .nextInChain = nullptr,
            .featureLevel = WGPUFeatureLevel_Core,
            .powerPreference = WGPUPowerPreference_HighPerformance,
            .forceFallbackAdapter = false,
            .backendType = adapter_backend(single),
            .compatibleSurface = nullptr,
        };
        const WGPURequestAdapterCallbackInfo adapter_callback{
            .nextInChain = nullptr,
            .mode = WGPUCallbackMode_AllowProcessEvents,
            .callback = on_adapter,
            .userdata1 = &adapter_request,
            .userdata2 = nullptr,
        };
        if (!named) {
            wgpuInstanceRequestAdapter(context.instance_, &adapter_options, adapter_callback);
            if (!wait_for_request(context.instance_, adapter_request)
                || adapter_request.status != WGPURequestAdapterStatus_Success || !adapter_request.adapter)
                return {.error = "WebGPU adapter request failed or timed out."};
            context.adapter_ = adapter_request.adapter;
        }
        if (intel_integrated) {
            WGPUAdapterInfo info{};
            if (wgpuAdapterGetInfo(context.adapter_, &info) == WGPUStatus_Success) {
                *intel_integrated = automatic_prefers_d3d12(info.vendorID, info.adapterType == WGPUAdapterType_IntegratedGPU);
                wgpuAdapterInfoFreeMembers(info);
            }
            if (*intel_integrated) return {.error = "Intel's integrated graphics: Direct3D 12 first."};
        }

        DeviceRequest device_request;
        const WGPURequestDeviceCallbackInfo device_callback{
            .nextInChain = nullptr,
            .mode = WGPUCallbackMode_AllowProcessEvents,
            .callback = on_device,
            .userdata1 = &device_request,
            .userdata2 = nullptr,
        };
        // Optional features: timestamp queries (GPU frame time in the
        // viewer), a first instance in indirect draws (the model renderer's
        // multi-draw calls), BC compressed textures (DXT1 ACE as they are),
        // the adapter's own format features (MSAA 2x and 8x).
        std::vector<WGPUFeatureName> features;
        for (const auto feature : {WGPUFeatureName_TimestampQuery, WGPUFeatureName_IndirectFirstInstance,
                                   WGPUFeatureName_TextureCompressionBC,
                                   static_cast<WGPUFeatureName>(WGPUNativeFeature_TextureAdapterSpecificFormatFeatures)}) {
            if (feature == WGPUFeatureName_TimestampQuery && !gpu_timers_wanted(single)) {
                if (wgpuAdapterHasFeature(context.adapter_, feature)) {
                    std::fprintf(stdout, "%s%c", ui::tr("graphics: the GPU's timers off (OPENRTS_GPU_TIMERS=on turns them on)"), 10);
                    std::fflush(stdout);
                }
                continue;
            }
            if (wgpuAdapterHasFeature(context.adapter_, feature)) features.push_back(feature);
        }
        // Timestamps inside the passes too (the benchmark's split of the main
        // pass, GpuPassTimer's groups) where the timers are on and the
        // adapter writes them there (Vulkan, Direct3D 12).
        if (const auto inside = static_cast<WGPUFeatureName>(WGPUNativeFeature_TimestampQueryInsidePasses);
            std::find(features.begin(), features.end(), WGPUFeatureName_TimestampQuery) != features.end()
            && wgpuAdapterHasFeature(context.adapter_, inside))
            features.push_back(inside);
        // Pipeline statistics for the benchmark's study of the cut-outs (the
        // fragments shaded by the main pass's groups), asked for then alone.
        if (const auto statistics = static_cast<WGPUFeatureName>(WGPUNativeFeature_PipelineStatisticsQuery);
            benchmark_count_fragments() && wgpuAdapterHasFeature(context.adapter_, statistics))
            features.push_back(statistics);
#ifdef OPENRTS_HAS_XR
        // openRTS's wgpu-native: D3D11 textures shared with Vulkan (VR, docs/vr.md).
        if (const auto shared = static_cast<WGPUFeatureName>(WGPUNativeFeature_VulkanExternalMemoryWin32);
            wgpuAdapterHasFeature(context.adapter_, shared))
            features.push_back(shared);
#endif
#ifdef OPENRTS_HAS_RAY_QUERY
        // openRTS's wgpu-native: ray queries (ray-traced shadows) where the GPU
        // has them; OPENRTS_NO_RAY_QUERY=1 leaves them off (what they cost
        // measured, a driver's trouble with them ruled out). Not on a software
        // adapter (software_ray_queries).
        const char* no_rays = std::getenv("OPENRTS_NO_RAY_QUERY");
        if (const auto rays = static_cast<WGPUFeatureName>(WGPUNativeFeature_RayQuery);
            !(no_rays && *no_rays && *no_rays != '0') && wgpuAdapterHasFeature(context.adapter_, rays)
            && (software_ray_queries() || !adapter_is_software(context.adapter_)))
            features.push_back(rays);
#endif
        // The limits above WebGPU's least (8 storage buffers a stage, 4
        // storage textures, 16 textures, 128 MB a storage binding, ...):
        // what the effects and the rays' scene tables want, as far as the
        // adapter goes (a weak one keeps its own); the rest wgpu-native's
        // (the least, and the ray queries' as the adapter has them).
        const WGPULimits required = wanted_limits(context.adapter_);
        const WGPUDeviceDescriptor device_descriptor{
            .requiredFeatureCount = features.size(),
            .requiredFeatures = features.empty() ? nullptr : features.data(),
            .requiredLimits = &required,
            .deviceLostCallbackInfo = {.mode = WGPUCallbackMode_AllowProcessEvents, .callback = on_device_lost},
            .uncapturedErrorCallbackInfo = {.callback = on_uncaptured_error},
        };
        wgpuAdapterRequestDevice(context.adapter_, &device_descriptor, device_callback);
        if (!wait_for_request(context.instance_, device_request)
            || device_request.status != WGPURequestDeviceStatus_Success || !device_request.device)
            return {.error = "WebGPU device request failed or timed out."};
        context.device_ = device_request.device;
#ifdef OPENRTS_HAS_RAY_QUERY
        ray_queries() = wgpuDeviceHasFeature(context.device_, static_cast<WGPUFeatureName>(WGPUNativeFeature_RayQuery));
#endif
        record_capabilities(context.adapter_, context.device_);
        return {.context = std::move(context)};
    };

    if (backend != GraphicsBackend::automatic) {
        auto result = try_backend(backend);
        if (result.ok()) return result;
        const auto key = graphics_backend_key(backend);
        std::fprintf(stderr, "No %.*s device (%s); falling back to the automatic choice.%c", static_cast<int>(key.size()), key.data(),
                     result.error.c_str(), 10);
        std::fflush(stderr);
    }
    // Automatic: DirectX 12 on Windows 10/11, else Vulkan, else OpenGL. A
    // software adapter (Windows' Microsoft Basic Render Driver: Direct3D 12
    // drawn by the CPU, about a frame a second) only when no API has the
    // video card: a card without Vulkan and Direct3D 12 drivers may have
    // OpenGL's (testers 2026-12-13: a Radeon HD 7520G, an APU of 2012, ended
    // on the software Direct3D 12 and OpenGL was never tried).
    // The win81 program (Windows 7/8/8.1) has no Direct3D 12 at all.
    std::string error = "No WebGPU adapter.";
    WgpuDeviceContextResult software;
    // Intel's integrated graphics (UHD, Iris Xe): Direct3D 12 before Vulkan,
    // Vulkan after it should it fail (automatic_prefers_d3d12; testers
    // 2026-12-21: an Intel UHD laptop drew 6.2 FPS on Vulkan, 46.2 on
    // Direct3D 12). A choice of the API in the settings is left as it is.
#if defined(OPENRTS_WIN81)
    std::vector<GraphicsBackend> order{GraphicsBackend::vulkan, GraphicsBackend::opengl};
#elif defined(_WIN32)
    std::vector<GraphicsBackend> order{GraphicsBackend::d3d12, GraphicsBackend::vulkan, GraphicsBackend::opengl};
#else
    std::vector<GraphicsBackend> order{GraphicsBackend::vulkan, GraphicsBackend::d3d12, GraphicsBackend::opengl};
#endif
    bool vulkan_put_off = false;
    for (std::size_t i = 0; i < order.size(); ++i) {
        const auto single = order[i];
        if (single == backend) continue;
        bool intel_integrated = false;
        auto result = try_backend(single, single == GraphicsBackend::vulkan && !vulkan_put_off ? &intel_integrated : nullptr);
        if (intel_integrated) {
            vulkan_put_off = true;
            order.insert(order.begin() + static_cast<std::ptrdiff_t>(i) + 2, GraphicsBackend::vulkan);
            std::fprintf(stdout, "%s%c", ui::tr("graphics: Intel's integrated graphics: DirectX 12 tried before Vulkan (several times faster on them)"), 10);
            std::fflush(stdout);
            continue;
        }
        if (result.ok() && !adapter_is_software(result.context.adapter())) return result;
        if (result.ok()) {
            const std::string key(graphics_backend_key(single));
            std::fprintf(stdout, "%s%c", ui::trf("graphics: %s has only a software adapter (no video card's driver for it); the next API tried", key.c_str()).c_str(), 10);
            std::fflush(stdout);
            if (!software.ok()) software = std::move(result);
            continue;
        }
        error = result.error;
        // Said, so a log shows why an older video card ended on OpenGL
        // (2026-12-06: a Radeon R7 APU's OpenGL driver crashed, and the log
        // said nothing of its Vulkan and Direct3D 12).
        const auto key = graphics_backend_key(single);
        std::fprintf(stderr, "No %.*s device (%s).%c", static_cast<int>(key.size()), key.data(), result.error.c_str(), 10);
        std::fflush(stderr);
    }
    if (software.ok()) {
        std::fprintf(stdout, "%s%c", ui::tr("graphics: drawn in software, by the CPU: no API has this video card (its Vulkan, Direct3D 12 and OpenGL drivers missing or too old); expect about a frame a second"), 10);
        std::fflush(stdout);
        record_capabilities(software.context.adapter(), software.context.device());
        return software;
    }
    return {.error = error};
}

std::uint32_t supported_sample_count(const WgpuDeviceContext& context, const std::uint32_t wanted) {
    if (wanted <= 1) return 1;
    if (wanted != 2 && wanted != 8) return 4;
    const auto device = context.device();
    if (!device || !wgpuDeviceHasFeature(device, static_cast<WGPUFeatureName>(WGPUNativeFeature_TextureAdapterSpecificFormatFeatures)))
        return 4;
    // Each scene target format at that count, in a validation error scope.
    wgpuDevicePushErrorScope(device, WGPUErrorFilter_Validation);
    for (const auto format : {WGPUTextureFormat_BGRA8Unorm, WGPUTextureFormat_RGBA8Unorm, WGPUTextureFormat_RGBA16Float,
                              WGPUTextureFormat_Depth32Float}) {
        const WGPUTextureDescriptor descriptor{
            .usage = WGPUTextureUsage_RenderAttachment,
            .dimension = WGPUTextureDimension_2D,
            .size = {.width = 4, .height = 4, .depthOrArrayLayers = 1},
            .format = format,
            .mipLevelCount = 1,
            .sampleCount = wanted,
        };
        if (const auto texture = wgpuDeviceCreateTexture(device, &descriptor)) wgpuTextureRelease(texture);
    }
    struct Outcome {
        bool done = false;
        bool failed = true;
    } outcome;
    const WGPUPopErrorScopeCallbackInfo pop{
        .mode = WGPUCallbackMode_AllowProcessEvents,
        .callback = [](const WGPUPopErrorScopeStatus status, const WGPUErrorType type, WGPUStringView, void* userdata, void*) {
            auto& o = *static_cast<Outcome*>(userdata);
            o.failed = status != WGPUPopErrorScopeStatus_Success || type != WGPUErrorType_NoError;
            o.done = true;
        },
        .userdata1 = &outcome,
    };
    wgpuDevicePopErrorScope(device, pop);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (!outcome.done && std::chrono::steady_clock::now() < deadline) {
        wgpuDevicePoll(device, false, nullptr);
        wgpuInstanceProcessEvents(context.instance());
        if (!outcome.done) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return outcome.done && !outcome.failed ? wanted : 4;
}

bool device_lost() noexcept { return lost_flag.load(); }

void forget_device_lost() noexcept { lost_flag = false; }

const void* mapped_bytes(const WGPUBuffer buffer, const std::size_t offset, const std::size_t size) noexcept {
    return device_lost() ? nullptr : wgpuBufferGetConstMappedRange(buffer, offset, size);
}

void finish_reads(const WGPUDevice device) noexcept {
    if (device && !device_lost()) wgpuDevicePoll(device, true, nullptr);
}

void note_device_lost(const std::string_view reason) {
    // One line: an error's has its causes under it.
    std::string line;
    for (const char c : reason) {
        if (c != '\n' && c != '\r' && c != ' ') line += c;
        else if (!line.empty() && line.back() != ' ') line += ' ';
    }
    while (!line.empty() && line.back() == ' ') line.pop_back();
    if (line.empty()) line = "unknown";
    {
        std::lock_guard lock(lost_mutex);
        if (lost_flag) return;
        lost_reason = line;
        lost_flag = true;
    }
    std::cerr << "graphics: the device was lost: " + line + "\n" << std::flush;
}

std::string device_lost_reason() {
    std::lock_guard lock(lost_mutex);
    return lost_reason;
}

} // namespace openrts::renderer
