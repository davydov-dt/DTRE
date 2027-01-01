// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#ifndef OPENRTS_HAS_WGPU
#error "webgpu_context.hpp requires OPENRTS_ENABLE_WGPU and an installed wgpu-native SDK."
#endif

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>

#include <webgpu/webgpu.h>

namespace openrts::renderer {

struct WgpuDeviceContextResult;

// The graphics API wgpu draws through. automatic: wgpu's own choice (on
// Windows DirectX 12, else Vulkan).
enum class GraphicsBackend { automatic, vulkan, d3d12, opengl };

// The WebGPU errors of the calls made on this thread since it was made
// (wgpu-native reports a failed call's error at once, on the calling thread,
// and still hands back a handle: an invalid one). `failed`: one came;
// `out_of_memory`: one for want of video memory (wgpu-native gives that as a
// validation error, "Not enough memory left").
class GpuErrorCheck {
public:
    GpuErrorCheck() noexcept;
    [[nodiscard]] bool failed() const noexcept;
    [[nodiscard]] bool out_of_memory() const noexcept;
    // The last error's text on this thread since made (empty: none).
    [[nodiscard]] std::string message() const;

private:
    std::uint64_t errors_ = 0;
    std::uint64_t memory_ = 0;
};
// The video memory ran out somewhere (any thread) since the last call;
// clears it. For the viewer to take its textures down a size.
[[nodiscard]] bool video_memory_ran_out() noexcept;
// A creation on this thread refused for want of video memory that
// wgpu-native did not report as such (the textures' test hook).
void note_video_memory_short() noexcept;
// The encoder's commands, or null when they are invalid (an error finishing
// them: a resource in them that could not be made). wgpu-native aborts the
// program on an invalid submit, so null is not submitted.
[[nodiscard]] WGPUCommandBuffer finish_commands(WGPUCommandEncoder encoder);
// Clears colour targets just made whose first use is a resolve (the frame an
// MSAA pass ends in). Direct3D 12 wants a target that lies in a heap, as
// wgpu's do, cleared, discarded or copied into before anything else: a
// resolve over all of it does not count, and what an old Radeon keeps beside
// the pixels stays what the memory held (testers 2026-12-26, an RX 580:
// bright dots all over the frame, or a black one; clean on Vulkan). Null
// views are passed over.
void clear_new_targets(WGPUDevice device, std::initializer_list<WGPUTextureView> views);

// "auto", "vulkan", "dx12", "opengl" (as on the command line and in viewer_state.ini).
[[nodiscard]] std::string_view graphics_backend_key(GraphicsBackend backend) noexcept;
[[nodiscard]] std::optional<GraphicsBackend> parse_graphics_backend(std::string_view key) noexcept;
// The API a device runs on, for the interface: "Vulkan", "DirectX 12", "OpenGL", ...
[[nodiscard]] std::string_view adapter_backend_name(WGPUAdapter adapter);

class WgpuDeviceContext {
public:
    WgpuDeviceContext() = default;
    ~WgpuDeviceContext();

    WgpuDeviceContext(const WgpuDeviceContext&) = delete;
    WgpuDeviceContext& operator=(const WgpuDeviceContext&) = delete;
    WgpuDeviceContext(WgpuDeviceContext&& other) noexcept;
    WgpuDeviceContext& operator=(WgpuDeviceContext&& other) noexcept;

    [[nodiscard]] WGPUDevice device() const noexcept { return device_; }
    [[nodiscard]] WGPUInstance instance() const noexcept { return instance_; }
    [[nodiscard]] WGPUAdapter adapter() const noexcept { return adapter_; }
    [[nodiscard]] explicit operator bool() const noexcept { return device_ != nullptr; }

private:
    friend WgpuDeviceContextResult create_wgpu_device(GraphicsBackend backend);
    WGPUInstance instance_ = nullptr;
    WGPUAdapter adapter_ = nullptr;
    WGPUDevice device_ = nullptr;
};

struct WgpuDeviceContextResult {
    WgpuDeviceContext context;
    std::string error;

    [[nodiscard]] bool ok() const noexcept { return static_cast<bool>(context); }
};

// The device was lost (the driver reset it: a TDR, a full screen switch on
// some drivers): set by its lost callback, with why. Nothing is drawn after
// it (the surface's calls would abort in wgpu-native); the viewer ends.
[[nodiscard]] bool device_lost() noexcept;
[[nodiscard]] std::string device_lost_reason();
// Told by who saw it another way: a surface's frame refused with the status
// DeviceLost. The first reason stays.
void note_device_lost(std::string_view reason);
// A mapped buffer's bytes, for its callback. Null once the device was lost:
// wgpu-native ends the program on asking.
[[nodiscard]] const void* mapped_bytes(WGPUBuffer buffer, std::size_t offset, std::size_t size) noexcept;
// Waits for the device's reads under way, before what their callbacks write to
// is let go. Not for a lost device's: waiting ends the program too, and as
// nobody polls it again their callbacks are not called any more.
void finish_reads(WGPUDevice device) noexcept;
// Forgotten once its device is let go and a new one made (the server's
// window draws on after its device was lost).
void forget_device_lost() noexcept;

// Requests an adapter of that API and a device, without a surface (a windowed
// viewer creates its surface on this instance). A chosen API that has no
// adapter here falls back to the automatic choice, with a line on stderr.
[[nodiscard]] WgpuDeviceContextResult create_wgpu_device(GraphicsBackend backend);
// The automatic choice (tests, tools, captures).
[[nodiscard]] WgpuDeviceContextResult create_headless_wgpu_device();

// The multisample count the scene can be drawn with on this device:
// `wanted` (1, 2, 4 or 8) when every scene target format takes it (the
// screen's BGRA8 / RGBA8, the HDR frame's RGBA16Float, the Depth32Float
// depth), else 4. WebGPU guarantees 1 and 4; 2 and 8 are the adapter's own
// (the device asks for its format features where offered), tried here.
[[nodiscard]] std::uint32_t supported_sample_count(const WgpuDeviceContext& context, std::uint32_t wanted);

} // namespace openrts::renderer
