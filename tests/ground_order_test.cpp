// The ground drawn after the solid models and the cut-outs' depth
// (ModelRenderer::render, `after_solids`; renderer::ground_after_models)
// leaves the picture it leaves drawn before them: solid models before,
// behind and in the ground's own plane, roads that write no depth
// (z_buf_mode 3) on it, cut-outs over and under the roads, glass.
#include "crash_stack.hpp"
#include "graphics_device.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <functional>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

#include <glm/geometric.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/packing.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <glm/mat4x4.hpp>
#include <glm/vec4.hpp>

#include <openrts/renderer/benchmark_overrides.hpp>
#include <openrts/renderer/depth.hpp>
#include <openrts/renderer/model_renderer.hpp>
#include <openrts/renderer/scene_effects.hpp>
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

constexpr std::uint32_t width = 320, height = 192, samples = 4;
constexpr std::uint32_t row = width * 8;
static_assert(row % 256 == 0);
const glm::vec3 eye{0.0f, 0.0f, 9.0f};

// The ground: the plane z = 0 left of x = 1.5, striped.
constexpr const char* ground_code = R"(
@group(0) @binding(0) var<uniform> view_projection: mat4x4<f32>;
struct Out { @builtin(position) clip: vec4<f32>, @location(0) at: vec2<f32> };
@vertex fn vs(@builtin(vertex_index) index: u32) -> Out {
    let corner = vec2<f32>(select(-12.0, 1.5, (index & 1u) != 0u), select(-8.0, 8.0, (index & 2u) != 0u));
    var out: Out;
    out.clip = view_projection * vec4<f32>(corner, 0.0, 1.0);
    out.at = corner;
    return out;
}
@fragment fn fs(in: Out) -> @location(0) vec4<f32> {
    return vec4<f32>(0.1, 0.4 + 0.2 * fract(in.at.x * 3.0), 0.1 + 0.2 * fract(in.at.y * 2.0), 1.0);
}
)";

struct Piece {
    const char* shader;
    std::uint32_t alpha_test, z_buffer;
    glm::vec2 low, high;
    float z;
};
constexpr std::array<Piece, 10> pieces{{
    {"TexDiff", 0, 1, {-4.0f, -1.0f}, {-3.0f, 1.0f}, 1.0f},      // before the ground
    {"TexDiff", 0, 1, {-2.8f, -1.0f}, {-1.8f, 1.0f}, 0.0f},      // in its plane: over it
    {"TexDiff", 0, 1, {0.6f, -1.0f}, {3.0f, 1.0f}, -1.0f},       // behind: seen past its edge
    {"TexDiff", 0, 3, {-4.2f, -0.4f}, {2.4f, 0.4f}, 0.02f},      // a road on it
    {"TexDiff", 0, 3, {-1.6f, -1.6f}, {-0.8f, 1.6f}, 0.0f},      // a road in its plane
    {"BlendATexDiff", 1, 1, {-1.4f, -0.8f}, {-0.2f, 0.9f}, 0.5f},  // a cut-out before the road
    {"BlendATexDiff", 1, 1, {-0.1f, -0.8f}, {0.9f, 0.9f}, 0.01f},  // one between the ground and the road
    {"BlendATexDiff", 1, 3, {-3.6f, -1.6f}, {-2.2f, -0.2f}, 0.3f}, // one that writes no depth
    {"BlendATexDiff", 0, 1, {-3.4f, 0.0f}, {0.4f, 1.8f}, 1.5f},    // glass
    {"BlendATexDiff", 0, 3, {-0.6f, -1.9f}, {2.6f, -0.6f}, 0.2f},  // a stain
}};

renderer::StreamedModelAsset scene() {
    renderer::StreamedModelAsset asset;
    asset.source_path = *core::VirtualPath::parse("TEST/ground.s");
    auto& m = asset.model;
    m.nodes.push_back({.values = {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0}, .name = "MAIN"});
    m.parents.push_back(-1);
    m.images.push_back("test.ace");
    for (std::size_t i = 0; i < pieces.size(); ++i) {
        const auto& piece = pieces[i];
        m.materials.push_back({.name = "m" + std::to_string(i),
                               .shader = piece.shader,
                               .alpha_test = piece.alpha_test,
                               .z_buffer = piece.z_buffer,
                               .textures = {{.image = 0}},
                               .texture_count = 1,
                               .vertex_state = true,
                               .node = 0,
                               .light_material = -5 - static_cast<std::int32_t>(i % 3)});
        const auto first = static_cast<std::uint32_t>(m.vertices.size());
        const auto index = static_cast<std::uint32_t>(m.indices.size());
        for (const auto corner : {glm::vec2{0.0f, 0.0f}, glm::vec2{1.0f, 0.0f}, glm::vec2{1.0f, 1.0f}, glm::vec2{0.0f, 1.0f}}) {
            const auto at = piece.low + (piece.high - piece.low) * corner;
            m.vertices.push_back({.position = {at.x, at.y, piece.z},
                                  .uv = {corner.x, 1.0f - corner.y},
                                  .normal = {0.0f, 0.0f, 1.0f},
                                  .colour1 = 0xFF8090A0u,
                                  .colour2 = 0xFF305020u,
                                  .uv2 = {corner.y, corner.x}});
        }
        for (const auto k : {0u, 1u, 2u, 0u, 2u, 3u, 2u, 1u, 0u, 3u, 2u, 0u}) m.indices.push_back(first + k);
        m.draws.push_back({.first_index = index, .index_count = 12, .material = static_cast<std::uint32_t>(i), .node = 0, .level = 0});
    }
    m.bounds_low = {-4.5f, -2.0f, -1.0f};
    m.bounds_high = {3.0f, 2.0f, 1.5f};
    formats::AceRgbaImage image{.width = 16, .height = 16};
    for (std::uint32_t y = 0; y < 16; ++y)
        for (std::uint32_t x = 0; x < 16; ++x)
            image.pixels.insert(image.pixels.end(), {static_cast<std::uint8_t>(90 + x * 8), static_cast<std::uint8_t>(200 - y * 6),
                                                     static_cast<std::uint8_t>((x ^ y) * 12 + 40), static_cast<std::uint8_t>((x * 17 + y * 5) % 256)});
    asset.textures.push_back({.image_name = "test.ace", .source_path = core::VirtualPath::parse("TEST/TEST.ACE"), .image = std::make_shared<const formats::AceRgbaImage>(std::move(image))});
    return asset;
}

class Stage {
public:
    explicit Stage(const WGPUDevice device) : device_(device), effects_(device), models_(device, renderer::hdr_format) {
        models_.set_shading_path(renderer::ShadingPath::experimental);
        model_ = models_.create_model(scene());
        const auto texture = [&](const WGPUTextureFormat format, const std::uint32_t count, const WGPUTextureUsage usage) {
            const WGPUTextureDescriptor descriptor{.usage = usage,
                                                   .dimension = WGPUTextureDimension_2D,
                                                   .size = {.width = width, .height = height, .depthOrArrayLayers = 1},
                                                   .format = format,
                                                   .mipLevelCount = 1,
                                                   .sampleCount = count};
            return wgpuDeviceCreateTexture(device, &descriptor);
        };
        colour_ = texture(renderer::hdr_format, samples, WGPUTextureUsage_RenderAttachment);
        depth_ = texture(renderer::depth_format, samples, WGPUTextureUsage_RenderAttachment);
        frame_ = texture(renderer::hdr_format, 1, WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_CopySrc);
        colour_view_ = wgpuTextureCreateView(colour_, nullptr);
        depth_view_ = wgpuTextureCreateView(depth_, nullptr);
        frame_view_ = wgpuTextureCreateView(frame_, nullptr);
        const WGPUBufferDescriptor readback{.usage = WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst, .size = row * height};
        readback_ = wgpuDeviceCreateBuffer(device, &readback);
        const WGPUBufferDescriptor uniform{.usage = WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst, .size = sizeof(glm::mat4)};
        uniform_ = wgpuDeviceCreateBuffer(device, &uniform);
        const WGPUShaderSourceWGSL source{.chain = {.sType = WGPUSType_ShaderSourceWGSL}, .code = {ground_code, WGPU_STRLEN}};
        const WGPUShaderModuleDescriptor module_descriptor{.nextInChain = &source.chain};
        const auto module = wgpuDeviceCreateShaderModule(device, &module_descriptor);
        const WGPUColorTargetState target{.format = renderer::hdr_format, .writeMask = WGPUColorWriteMask_All};
        const WGPUFragmentState fragment{.module = module, .entryPoint = {"fs", WGPU_STRLEN}, .targetCount = 1, .targets = &target};
        for (const bool after : {false, true}) {
            const WGPUDepthStencilState depth{.format = renderer::depth_format,
                                              .depthWriteEnabled = WGPUOptionalBool_True,
                                              .depthCompare = after ? renderer::depth_nearer : renderer::depth_nearer_or_equal,
                                              .stencilFront = {.compare = WGPUCompareFunction_Always},
                                              .stencilBack = {.compare = WGPUCompareFunction_Always}};
            const WGPURenderPipelineDescriptor descriptor{.vertex = {.module = module, .entryPoint = {"vs", WGPU_STRLEN}},
                                                          .primitive = {.topology = WGPUPrimitiveTopology_TriangleStrip},
                                                          .depthStencil = &depth,
                                                          .multisample = renderer::scene_multisample(),
                                                          .fragment = &fragment};
            ground_[after ? 1 : 0] = wgpuDeviceCreateRenderPipeline(device, &descriptor);
            const auto layout = wgpuRenderPipelineGetBindGroupLayout(ground_[after ? 1 : 0], 0);
            const WGPUBindGroupEntry entry{.binding = 0, .buffer = uniform_, .size = sizeof(glm::mat4)};
            const WGPUBindGroupDescriptor group{.layout = layout, .entryCount = 1, .entries = &entry};
            ground_group_[after ? 1 : 0] = wgpuDeviceCreateBindGroup(device, &group);
            wgpuBindGroupLayoutRelease(layout);
        }
        wgpuShaderModuleRelease(module);
    }
    ~Stage() {
        for (const auto group : ground_group_) wgpuBindGroupRelease(group);
        for (const auto pipeline : ground_) wgpuRenderPipelineRelease(pipeline);
        for (const auto view : {colour_view_, depth_view_, frame_view_}) wgpuTextureViewRelease(view);
        for (const auto texture : {colour_, depth_, frame_}) wgpuTextureRelease(texture);
        wgpuBufferRelease(readback_);
        wgpuBufferRelease(uniform_);
    }
    Stage(const Stage&) = delete;
    Stage& operator=(const Stage&) = delete;

    [[nodiscard]] bool ready() const { return effects_.ready() && models_.ready() && model_ && ground_[0] && ground_[1]; }

    // The frame, its ground after the solid models or before everything;
    // `calls`: the helpers' in their order (g ground, t before the
    // translucent ones, l before the last ones).
    [[nodiscard]] std::vector<glm::vec4> draw(const bool after, const bool models, std::string& calls) {
        renderer::frame_encoding() = renderer::FrameEncoding::linear;
        renderer::ModelLighting lighting;
        lighting.sun_diffuse = {0.5f, 0.45f, 0.4f, 1.0f};
        lighting.sun_ambient = {0.3f, 0.35f, 0.45f, 1.0f};
        lighting.sun_direction = glm::normalize(glm::vec3{0.4f, -0.5f, -0.75f});
        lighting.fog_colour = {0.6f, 0.7f, 0.8f, 1.0f};
        lighting.fog_start = 5.0f;
        lighting.fog_end = 60.0f;
        lighting.light_rings.reset(eye, 100.0f, 1000.0f);
        const auto view = glm::lookAtRH(eye, glm::vec3{0.0f}, glm::vec3{0.0f, 1.0f, 0.0f});
        const float aspect = static_cast<float>(width) / static_cast<float>(height);
        const auto projection = renderer::reversed_z_perspective(0.6f, aspect, 0.1f, 1000.0f);
        const auto view_projection = projection * view;
        effects_.set_settings({.shadows = false, .ambient_occlusion = false, .cab_shadows = false, .lamp_shadows = 0, .bloom = false});
        effects_.begin_frame({.view = view, .projection = projection, .eye = eye, .vertical_fov = 0.6f, .aspect = aspect,
                              .near_plane = 0.1f, .far_plane = 1000.0f, .width = width, .height = height},
                             lighting, true);
        models_.set_effects(effects_.bind_group(), effects_.ordinary());
        models_.set_depth_passes(effects_.wants_depth());
        models_.begin_frame({.view_projection = view_projection, .camera_position = eye, .lighting = lighting});
        if (models) models_.submit(model_, glm::mat4{1.0f});
        models_.prepare();
        const auto queue = wgpuDeviceGetQueue(device_);
        wgpuQueueWriteBuffer(queue, uniform_, 0, glm::value_ptr(view_projection), sizeof(glm::mat4));

        const auto encoder = wgpuDeviceCreateCommandEncoder(device_, nullptr);
        effects_.record(encoder, [&](const WGPURenderPassEncoder pass, const std::uint32_t slot, const glm::mat4& from,
                                     const renderer::DepthPassKind kind, const renderer::DepthCasters casters) {
            models_.render_depth(pass, slot, from, kind, 0, casters);
        });
        const WGPURenderPassColorAttachment colour{.view = colour_view_,
                                                   .depthSlice = WGPU_DEPTH_SLICE_UNDEFINED,
                                                   .resolveTarget = frame_view_,
                                                   .loadOp = WGPULoadOp_Clear,
                                                   .storeOp = WGPUStoreOp_Discard,
                                                   .clearValue = {0.02, 0.03, 0.05, 1.0}};
        const WGPURenderPassDepthStencilAttachment depth{.view = depth_view_,
                                                         .depthLoadOp = WGPULoadOp_Clear,
                                                         .depthStoreOp = WGPUStoreOp_Discard,
                                                         .depthClearValue = renderer::depth_clear_value};
        const WGPURenderPassDescriptor descriptor{.colorAttachmentCount = 1, .colorAttachments = &colour, .depthStencilAttachment = &depth};
        const auto pass = wgpuCommandEncoderBeginRenderPass(encoder, &descriptor);
        const auto ground = [&] {
            calls += 'g';
            wgpuRenderPassEncoderSetPipeline(pass, ground_[after ? 1 : 0]);
            wgpuRenderPassEncoderSetBindGroup(pass, 0, ground_group_[after ? 1 : 0], 0, nullptr);
            wgpuRenderPassEncoderDraw(pass, 4, 1, 0, 0);
        };
        if (!after) ground();
        models_.render(pass, [&] { calls += 't'; }, [&] { calls += 'l'; }, after ? std::function<void()>(ground) : std::function<void()>());
        wgpuRenderPassEncoderEnd(pass);
        wgpuRenderPassEncoderRelease(pass);
        const WGPUTexelCopyTextureInfo source{.texture = frame_};
        const WGPUTexelCopyBufferInfo target{.layout = {.bytesPerRow = row, .rowsPerImage = height}, .buffer = readback_};
        const WGPUExtent3D size{width, height, 1};
        wgpuCommandEncoderCopyTextureToBuffer(encoder, &source, &target, &size);
        const auto commands = wgpuCommandEncoderFinish(encoder, nullptr);
        wgpuQueueSubmit(queue, 1, &commands);
        models_.frame_submitted(queue);
        wgpuQueueRelease(queue);
        wgpuCommandBufferRelease(commands);
        wgpuCommandEncoderRelease(encoder);

        bool mapped = false;
        const WGPUBufferMapCallbackInfo callback{
            .mode = WGPUCallbackMode_AllowProcessEvents,
            .callback = [](const WGPUMapAsyncStatus status, WGPUStringView, void* data, void*) { *static_cast<bool*>(data) = status == WGPUMapAsyncStatus_Success; },
            .userdata1 = &mapped,
        };
        wgpuBufferMapAsync(readback_, WGPUMapMode_Read, 0, row * height, callback);
        for (int i = 0; i < 100 && !mapped; ++i) wgpuDevicePoll(device_, true, nullptr);
        std::vector<glm::vec4> pixels;
        if (mapped) {
            const auto* bytes = static_cast<const std::uint8_t*>(wgpuBufferGetConstMappedRange(readback_, 0, row * height));
            for (std::uint32_t y = 0; y < height; ++y) {
                const auto* line = reinterpret_cast<const std::uint16_t*>(bytes + static_cast<std::size_t>(y) * row);
                for (std::uint32_t x = 0; x < width; ++x, line += 4)
                    pixels.emplace_back(glm::unpackHalf1x16(line[0]), glm::unpackHalf1x16(line[1]), glm::unpackHalf1x16(line[2]), glm::unpackHalf1x16(line[3]));
            }
            wgpuBufferUnmap(readback_);
        }
        models_.collect_retired();
        return pixels;
    }

private:
    WGPUDevice device_;
    renderer::SceneEffects effects_;
    renderer::ModelRenderer models_;
    renderer::RenderModel model_;
    std::array<WGPURenderPipeline, 2> ground_{};
    std::array<WGPUBindGroup, 2> ground_group_{};
    WGPUTexture colour_ = nullptr, depth_ = nullptr, frame_ = nullptr;
    WGPUTextureView colour_view_ = nullptr, depth_view_ = nullptr, frame_view_ = nullptr;
    WGPUBuffer readback_ = nullptr, uniform_ = nullptr;
};

// The pixels that differ by more than two parts in a thousand.
std::size_t different(const std::vector<glm::vec4>& a, const std::vector<glm::vec4>& b) {
    std::size_t count = a.size() == b.size() ? 0 : a.size() + b.size();
    for (std::size_t i = 0; i < a.size() && i < b.size(); ++i) {
        bool differs = false;
        for (int c = 0; c < 3; ++c) differs = differs || !(std::abs(a[i][c] - b[i][c]) <= 0.002f * (std::max)(std::abs(a[i][c]), std::abs(b[i][c])) + 0.0005f);
        count += differs ? 1 : 0;
    }
    return count;
}

} // namespace

int main(int argc, char** argv) {
    tests::say_where_it_falls();
    auto context = tests::graphics_device(argc, argv);
    if (!context.ok()) {
        std::cout << "no WebGPU device (" << context.error << "): skipped\n";
        return 0;
    }
    if (!renderer::experimental_path_possible()) {
        std::cout << "no experimental path on this device: skipped\n";
        return 0;
    }
    const auto device = context.context.device();
    renderer::render_sample_count() = samples;
    renderer::scene_hdr() = true;
    wgpuDevicePushErrorScope(device, WGPUErrorFilter_Validation);
    {
        Stage stage(device);
        check(stage.ready(), "the renderer, its model and the ground");
        for (const bool depth_first : {true, false}) {
            renderer::cutout_depth_first() = depth_first;
            const std::string how = depth_first ? "the cut-outs' depth first" : "the cut-outs at once";
            std::string calls;
            for (int i = 0; i < 4; ++i) (void)stage.draw(false, true, calls); // what is kept between frames made
            calls.clear();
            const auto before = stage.draw(false, true, calls);
            check(calls == "gtl", how + ", the ground first: the calls " + calls);
            calls.clear();
            const auto after = stage.draw(true, true, calls);
            check(calls == "gtl", how + ", the ground after the solid models: the calls " + calls);
            check(before.size() == std::size_t{width} * height, how + ": the frames read back");
            const auto off = different(before, after);
            std::cout << how << ": " << off << " pixels differ\n";
            check(off == 0, how + ": the same picture (" + std::to_string(off) + " pixels differ)");
            calls.clear();
            const auto bare = stage.draw(true, false, calls);
            check(calls == "gtl", how + ", no models: the calls " + calls);
            // The models are in the picture, and so is the ground.
            check(different(before, bare) > before.size() / 5, how + ": the models seen");
            check(!bare.empty() && different(bare, std::vector<glm::vec4>(bare.size(), bare.back())) > bare.size() / 5, how + ": the ground seen");
        }
        renderer::cutout_depth_first() = true;
    }
    const WGPUPopErrorScopeCallbackInfo pop{
        .mode = WGPUCallbackMode_AllowProcessEvents,
        .callback = [](const WGPUPopErrorScopeStatus, const WGPUErrorType type, const WGPUStringView message, void*, void*) {
            if (type == WGPUErrorType_NoError) return;
            std::cerr << "WebGPU validation: " << std::string(message.data ? message.data : "", message.data ? message.length : 0) << '\n';
            ++failures;
        },
    };
    wgpuDevicePopErrorScope(device, pop);
    wgpuDevicePoll(device, true, nullptr);
    wgpuInstanceProcessEvents(context.context.instance());
    renderer::render_sample_count() = 1;
    renderer::scene_hdr() = false;
    std::cout << (failures ? "FAILED" : "passed") << '\n';
    return failures ? 1 : 0;
}
