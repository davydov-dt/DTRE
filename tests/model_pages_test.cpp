// Models made on the loading threads while a picture is drawn from the
// shared pages of vertices, indices and materials (ModelPools): every one of
// them is there afterwards. A page not written whole is cleared by wgpu at its
// first draw, over what the threads wrote meanwhile (docs/experimental-effects.md,
// "Models lost from a new page"): the model stayed unseen, with no shadow, till it was
// loaded again (the consist editor's side picture without its tank cars,
// 2026-12-26). Without a video card it is skipped.
#include "crash_stack.hpp"
#include "graphics_device.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/packing.hpp>

#include <openrts/renderer/depth.hpp>
#include <openrts/renderer/model_renderer.hpp>
#include <openrts/renderer/webgpu_context.hpp>
#include <webgpu/wgpu.h>

namespace {

using namespace openrts;

int failures = 0;

void check(const bool condition, const std::string& what) {
    if (!condition) {
        std::cerr << "FAIL: " << what << '\n';
        ++failures;
    }
}

// The picture: 32 x 32 cells of 4 pixels, a model in each.
constexpr std::uint32_t across = 32, down = 32, cell = 4;
constexpr std::uint32_t width = across * cell, height = down * cell;
constexpr std::uint32_t row = width * 8;
static_assert(row % 256 == 0);
constexpr std::size_t most_models = across * down;
constexpr std::size_t threads_count = 4;
constexpr int rounds = 16;

// A square of its cell, facing +z, of many triangles (as a car's: its
// writes take some time).
renderer::StreamedModelAsset square(const std::size_t place, const std::shared_ptr<const formats::AceRgbaImage>& image) {
    renderer::StreamedModelAsset asset;
    asset.source_path = *core::VirtualPath::parse("TEST/square" + std::to_string(place) + ".s");
    auto& m = asset.model;
    m.nodes.push_back({.values = {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0}, .name = "MAIN"});
    m.parents.push_back(-1);
    m.images.push_back("test.ace");
    m.materials.push_back({.name = "m", .shader = "TexDiff", .alpha_test = 0, .z_buffer = 1, .textures = {{.image = 0}}, .texture_count = 1,
                           .vertex_state = true, .node = 0, .light_material = -5});
    constexpr std::uint32_t steps = 24;
    const float x = static_cast<float>(place % across), y = static_cast<float>(place / across);
    for (std::uint32_t j = 0; j <= steps; ++j)
        for (std::uint32_t i = 0; i <= steps; ++i) {
            const float u = static_cast<float>(i) / steps, v = static_cast<float>(j) / steps;
            m.vertices.push_back({.position = {x + u, y + v, 0.0f}, .uv = {u, 1.0f - v}, .normal = {0.0f, 0.0f, 1.0f}, .colour1 = 0xFFFFFFFFu, .colour2 = 0xFF000000u});
        }
    for (std::uint32_t j = 0; j < steps; ++j)
        for (std::uint32_t i = 0; i < steps; ++i) {
            const std::uint32_t a = j * (steps + 1) + i, b = a + 1, c = a + steps + 2, d = a + steps + 1;
            for (const auto k : {a, b, c, a, c, d, c, b, a, d, c, a}) m.indices.push_back(k);
        }
    m.draws.push_back({.first_index = 0, .index_count = static_cast<std::uint32_t>(m.indices.size()), .material = 0, .node = 0, .level = 0});
    m.bounds_low = {x, y, 0.0f};
    m.bounds_high = {x + 1.0f, y + 1.0f, 0.1f};
    asset.textures.push_back({.image_name = "test.ace", .source_path = core::VirtualPath::parse("TEST/TEST.ACE"), .image = image});
    return asset;
}

class Stage {
public:
    explicit Stage(const WGPUDevice device) : device_(device) {
        const auto texture = [&](const WGPUTextureFormat format, const WGPUTextureUsage usage) {
            const WGPUTextureDescriptor descriptor{.usage = usage,
                                                   .dimension = WGPUTextureDimension_2D,
                                                   .size = {.width = width, .height = height, .depthOrArrayLayers = 1},
                                                   .format = format,
                                                   .mipLevelCount = 1,
                                                   .sampleCount = 1};
            return wgpuDeviceCreateTexture(device, &descriptor);
        };
        depth_ = texture(renderer::depth_format, WGPUTextureUsage_RenderAttachment);
        frame_ = texture(renderer::hdr_format, WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_CopySrc);
        depth_view_ = wgpuTextureCreateView(depth_, nullptr);
        frame_view_ = wgpuTextureCreateView(frame_, nullptr);
        const WGPUBufferDescriptor readback{.usage = WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst, .size = row * height};
        readback_ = wgpuDeviceCreateBuffer(device, &readback);
        const WGPUBufferDescriptor spare{.usage = WGPUBufferUsage_CopyDst, .size = 256};
        spare_ = wgpuDeviceCreateBuffer(device, &spare);
    }
    ~Stage() {
        for (const auto view : {depth_view_, frame_view_}) wgpuTextureViewRelease(view);
        for (const auto texture : {depth_, frame_}) wgpuTextureRelease(texture);
        wgpuBufferRelease(readback_);
        wgpuBufferRelease(spare_);
    }
    Stage(const Stage&) = delete;
    Stage& operator=(const Stage&) = delete;

    // `more`: that many small command buffers sent behind the picture's own,
    // as the game's frame is sent: the longer the queue looks through them, the
    // more is written meanwhile.
    void draw(renderer::ModelRenderer& models, const std::vector<renderer::RenderModel*>& shown, const std::size_t more = 0) {
        renderer::frame_encoding() = renderer::FrameEncoding::gamma;
        renderer::ModelLighting lighting;
        lighting.sun_diffuse = {0.8f, 0.8f, 0.8f, 1.0f};
        lighting.sun_ambient = {0.5f, 0.5f, 0.5f, 1.0f};
        lighting.sun_direction = {0.0f, 0.0f, -1.0f};
        const glm::vec3 eye{0.0f, 0.0f, 10.0f};
        const auto view = glm::lookAtRH(eye, glm::vec3{0.0f}, glm::vec3{0.0f, 1.0f, 0.0f});
        // The cells from the picture's lower left; near and far swapped (the reversed depth).
        const auto projection = glm::orthoRH_ZO(0.0f, static_cast<float>(width) / cell, 0.0f, static_cast<float>(height) / cell, 20.0f, 1.0f);
        models.begin_frame({.view_projection = projection * view, .camera_position = eye, .lighting = lighting});
        models.set_effects(nullptr);
        for (auto* model : shown) models.submit(*model, glm::mat4{1.0f});
        models.prepare();
        const auto encoder = wgpuDeviceCreateCommandEncoder(device_, nullptr);
        const WGPURenderPassColorAttachment colour{.view = frame_view_, .depthSlice = WGPU_DEPTH_SLICE_UNDEFINED, .loadOp = WGPULoadOp_Clear, .storeOp = WGPUStoreOp_Store};
        const WGPURenderPassDepthStencilAttachment depth{.view = depth_view_,
                                                         .depthLoadOp = WGPULoadOp_Clear,
                                                         .depthStoreOp = WGPUStoreOp_Discard,
                                                         .depthClearValue = renderer::depth_clear_value,
                                                         .stencilReadOnly = true};
        const WGPURenderPassDescriptor descriptor{.colorAttachmentCount = 1, .colorAttachments = &colour, .depthStencilAttachment = &depth};
        const auto pass = wgpuCommandEncoderBeginRenderPass(encoder, &descriptor);
        models.render(pass);
        wgpuRenderPassEncoderEnd(pass);
        wgpuRenderPassEncoderRelease(pass);
        const WGPUTexelCopyTextureInfo source{.texture = frame_};
        const WGPUTexelCopyBufferInfo target{.layout = {.bytesPerRow = row, .rowsPerImage = height}, .buffer = readback_};
        const WGPUExtent3D size{width, height, 1};
        wgpuCommandEncoderCopyTextureToBuffer(encoder, &source, &target, &size);
        std::vector<WGPUCommandBuffer> commands{wgpuCommandEncoderFinish(encoder, nullptr)};
        wgpuCommandEncoderRelease(encoder);
        for (std::size_t i = 0; i < more; ++i) {
            const auto small = wgpuDeviceCreateCommandEncoder(device_, nullptr);
            wgpuCommandEncoderClearBuffer(small, spare_, 0, 256);
            commands.push_back(wgpuCommandEncoderFinish(small, nullptr));
            wgpuCommandEncoderRelease(small);
        }
        const auto queue = wgpuDeviceGetQueue(device_);
        wgpuQueueSubmit(queue, commands.size(), commands.data());
        models.frame_submitted(queue);
        wgpuQueueRelease(queue);
        for (const auto buffer : commands) wgpuCommandBufferRelease(buffer);
    }

    // The cells of the last picture with a model in them; none read: empty.
    [[nodiscard]] std::vector<bool> seen() {
        bool mapped = false;
        const WGPUBufferMapCallbackInfo callback{
            .mode = WGPUCallbackMode_AllowProcessEvents,
            .callback = [](const WGPUMapAsyncStatus status, WGPUStringView, void* data, void*) { *static_cast<bool*>(data) = status == WGPUMapAsyncStatus_Success; },
            .userdata1 = &mapped,
        };
        wgpuBufferMapAsync(readback_, WGPUMapMode_Read, 0, row * height, callback);
        for (int i = 0; i < 100 && !mapped; ++i) wgpuDevicePoll(device_, true, nullptr);
        std::vector<bool> cells;
        if (!mapped) return cells;
        const auto* bytes = static_cast<const std::uint8_t*>(wgpuBufferGetConstMappedRange(readback_, 0, row * height));
        for (std::size_t place = 0; place < most_models; ++place) {
            const auto x = static_cast<std::uint32_t>(place % across) * cell + cell / 2;
            const auto y = height - 1 - (static_cast<std::uint32_t>(place / across) * cell + cell / 2);
            const auto* texel = reinterpret_cast<const std::uint16_t*>(bytes + static_cast<std::size_t>(y) * row) + 4 * x;
            cells.push_back(glm::unpackHalf1x16(texel[0]) + glm::unpackHalf1x16(texel[1]) + glm::unpackHalf1x16(texel[2]) > 0.1f);
        }
        wgpuBufferUnmap(readback_);
        return cells;
    }

private:
    WGPUDevice device_;
    WGPUTexture depth_ = nullptr, frame_ = nullptr;
    WGPUTextureView depth_view_ = nullptr, frame_view_ = nullptr;
    WGPUBuffer readback_ = nullptr, spare_ = nullptr;
};

} // namespace

int main(int argc, char** argv) {
    tests::say_where_it_falls();
    auto context = tests::graphics_device(argc, argv);
    if (!context.ok()) {
        std::cout << "no WebGPU device (" << context.error << "): skipped\n";
        return 0;
    }
    const auto device = context.context.device();
    formats::AceRgbaImage grey{.width = 4, .height = 4};
    grey.pixels.assign(64, 200);
    const auto image = std::make_shared<const formats::AceRgbaImage>(std::move(grey));
    std::size_t lost = 0, all_made = 0, rounds_with_loss = 0;
    double first_ms = 0.0; // the models new pages were made for
    {
        Stage stage(device);
        for (int round = 0; round < rounds; ++round) {
            // Pages of its own, new: the first picture is the first draw from them.
            renderer::ModelRenderer models(device, renderer::hdr_format);
            check(models.ready(), "the renderer");
            if (failures) break;
            std::vector<renderer::RenderModel> made(most_models);
            const auto began = std::chrono::steady_clock::now();
            made[0] = models.create_model(square(0, image));
            first_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count();
            std::vector<renderer::StreamedModelAsset> assets;
            for (std::size_t place = 0; place < most_models; ++place) assets.push_back(square(place, image));
            // The threads make models from before the frame till it is sent.
            std::atomic<std::size_t> next{1};
            std::atomic<bool> sent{false};
            std::vector<std::thread> threads;
            for (std::size_t t = 0; t < threads_count; ++t)
                threads.emplace_back([&] {
                    while (!sent.load()) {
                        const auto place = next.fetch_add(1);
                        if (place >= most_models) break;
                        made[place] = models.create_model(std::move(assets[place]));
                    }
                });
            while (next.load() < threads_count * 2) std::this_thread::yield();
            stage.draw(models, {&made[0]}, 256);
            sent = true;
            for (auto& thread : threads) thread.join();
            const auto count = (std::min)(next.load(), most_models);
            std::vector<renderer::RenderModel*> all;
            for (std::size_t place = 0; place < count; ++place) {
                check(static_cast<bool>(made[place]), "a model made");
                all.push_back(&made[place]);
            }
            stage.draw(models, all);
            const auto cells = stage.seen();
            check(cells.size() == most_models, "the picture read back");
            if (cells.size() != most_models) break;
            const auto gone = static_cast<std::size_t>(std::count(cells.begin(), cells.begin() + static_cast<std::ptrdiff_t>(count), false));
            check(count == most_models || !cells[count], "nothing where no model is");
            lost += gone;
            all_made += count;
            rounds_with_loss += gone > 0 ? 1 : 0;
            made.clear();
            models.collect_retired();
        }
    }
    std::cout << rounds << " rounds, " << all_made << " models: " << lost << " not seen, in " << rounds_with_loss << " rounds; new pages with a model in "
              << first_ms / rounds << " ms\n";
    check(lost == 0, "every model made while the page was first drawn from is seen (" + std::to_string(lost) + " are not)");
    std::cout << (failures ? "FAILED" : "passed") << '\n';
    return failures ? 1 : 0;
}
