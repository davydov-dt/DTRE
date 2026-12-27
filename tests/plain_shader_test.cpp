// The models' short shader (PipelineKey::plain in model_renderer.cpp;
// docs/shaders.md, "What a pixel pays for") draws what the whole one draws:
// scenery, a cab, glass, a cut-out and a thin wire of every light material
// among lamps, by both, pixel by pixel. And who takes it: not a primitive
// with a map of openRTS's, a script mod's colour or a portal, not the glass
// in the rain, none under a debug view.
#include "crash_stack.hpp"
#include "graphics_device.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <glm/geometric.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/packing.hpp>
#include <glm/mat4x4.hpp>
#include <glm/matrix.hpp>
#include <glm/vec4.hpp>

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
constexpr float vertical_fov = 0.9f;
const glm::vec3 eye{0.0f, 0.0f, 9.0f};

struct Surface {
    const char* shader;
    std::int32_t light_material;
    std::uint32_t alpha_test;
};
// Every light material, unlit, a cut-out, glass lit and unlit.
constexpr std::array<Surface, 12> surfaces{{
    {"TexDiff", -5, 0},
    {"TexDiff", -6, 0},
    {"TexDiff", -7, 0},
    {"TexDiff", -8, 0},
    {"TexDiff", -9, 0},
    {"TexDiff", -11, 0},
    {"TexDiff", -12, 0},
    {"TexDiff", -1, 0},
    {"Tex", -5, 0},
    {"BlendATexDiff", -5, 1},
    {"BlendATexDiff", -6, 0},
    {"BlendATex", -5, 0},
}};
constexpr std::size_t glasses = 2; // the blended ones
constexpr std::size_t of_model = surfaces.size() + 1; // and the wire

std::shared_ptr<const formats::AceDecodeResult> map(const std::uint8_t r, const std::uint8_t g, const std::uint8_t b) {
    formats::AceRgbaImage image{.width = 4, .height = 4};
    for (int i = 0; i < 16; ++i) image.pixels.insert(image.pixels.end(), {static_cast<std::uint8_t>(i % 3 == 0 ? r / 2 : r), g, b, 255});
    auto result = std::make_shared<formats::AceDecodeResult>();
    result->image = std::move(image);
    return result;
}

// The surfaces as squares of a metre, four in a row, and a wire over them;
// `maps`: the first ones with a material of openRTS's (`mapped` of them with
// maps, one of numbers alone).
constexpr std::size_t mapped = 5;
renderer::StreamedModelAsset model(const char* name, const bool maps) {
    renderer::StreamedModelAsset asset;
    asset.source_path = *core::VirtualPath::parse(std::string("TEST/") + name + ".s");
    auto& m = asset.model;
    m.nodes.push_back({.values = {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0}, .name = "MAIN"});
    m.parents.push_back(-1);
    m.images.push_back("test.ace");
    const auto quad = [&](const glm::vec2 low, const glm::vec2 high, const std::uint32_t material) {
        const auto first = static_cast<std::uint32_t>(m.vertices.size());
        const auto index = static_cast<std::uint32_t>(m.indices.size());
        for (const auto corner : {glm::vec2{0.0f, 0.0f}, glm::vec2{1.0f, 0.0f}, glm::vec2{1.0f, 1.0f}, glm::vec2{0.0f, 1.0f}}) {
            const float u = corner.x, v = corner.y;
            const auto n = glm::normalize(glm::vec3{u - 0.5f, v - 0.4f, 1.2f});
            m.vertices.push_back({.position = {low.x + (high.x - low.x) * u, low.y + (high.y - low.y) * v, 0.0f},
                                  .uv = {u, 1.0f - v},
                                  .normal = {n.x, n.y, n.z},
                                  .colour1 = 0xFF8090A0u,
                                  .colour2 = 0xFF305020u,
                                  .uv2 = {v, u}});
        }
        // Both faces: whichever way the picture has them.
        for (const auto k : {0u, 1u, 2u, 0u, 2u, 3u, 2u, 1u, 0u, 3u, 2u, 0u}) m.indices.push_back(first + k);
        m.draws.push_back({.first_index = index, .index_count = 12, .material = material, .node = 0, .level = 0});
    };
    for (std::size_t i = 0; i < of_model; ++i) {
        const auto surface = i < surfaces.size() ? surfaces[i] : surfaces[0];
        m.materials.push_back({.name = "m" + std::to_string(i),
                               .shader = surface.shader,
                               .alpha_test = surface.alpha_test,
                               .textures = {{.image = 0}},
                               .texture_count = 1,
                               .vertex_state = true,
                               .node = 0,
                               .light_material = surface.light_material});
        const glm::vec2 at{static_cast<float>(i % 4) * 1.2f - 2.3f, static_cast<float>(i / 4) * 1.2f - 1.7f};
        if (i < surfaces.size()) quad(at, at + glm::vec2{1.0f}, static_cast<std::uint32_t>(i));
        else quad({-2.4f, 1.95f}, {2.4f, 1.96f}, static_cast<std::uint32_t>(i)); // the wire
    }
    m.bounds_low = {-2.5f, -2.0f, 0.0f};
    m.bounds_high = {2.5f, 2.0f, 0.0f};
    // Colours and an alpha from clear to opaque.
    formats::AceRgbaImage image{.width = 16, .height = 16};
    for (std::uint32_t y = 0; y < 16; ++y)
        for (std::uint32_t x = 0; x < 16; ++x)
            image.pixels.insert(image.pixels.end(), {static_cast<std::uint8_t>(90 + x * 8), static_cast<std::uint8_t>(200 - y * 6),
                                                     static_cast<std::uint8_t>((x ^ y) * 12 + 40), static_cast<std::uint8_t>((x * 17 + y * 5) % 256)});
    asset.textures.push_back({.image_name = "test.ace", .source_path = core::VirtualPath::parse("TEST/TEST.ACE"), .image = std::make_shared<const formats::AceRgbaImage>(std::move(image))});
    if (maps) {
        m.second_uv = true;
        using Kind = renderer::MaterialMapKind;
        asset.material_maps = {{Kind::orm, "test-orm", map(220, 90, 200)},
                               {Kind::emissive, "test-emissive", map(200, 120, 40)},
                               {Kind::height, "test-height", map(120, 120, 120)},
                               {Kind::snow, "test-snow", map(240, 240, 250)},
                               {Kind::mask, "test-mask", map(180, 60, 30)}};
        for (std::size_t i = 0; i < of_model; ++i) {
            renderer::PrimitiveMaterialAsset own{.material = renderer::rts_material(m.materials[i].light_material)};
            if (i <= mapped) own.layers.push_back({formats::MaterialLayer::shape, {}});
            if (i == 0) own.orm = 0;
            if (i == 1) {
                own.emissive = 1;
                own.material.emissive_factor = {0.5f, 0.4f, 0.3f};
            }
            if (i == 2) own.height = 2;
            if (i == 3) own.snow = 3;
            if (i == 4) {
                own.mask = 4;
                own.material.layers = {{.name = "paint", .colour = std::array{0.6f, 0.1f, 0.1f}, .roughness = 0.4f}};
            }
            if (i == mapped) { // numbers alone: no map to read
                own.material.base_color_factor = {0.5f, 0.7f, 0.9f, 1.0f};
                own.material.roughness = 0.35f;
                own.material.metallic = 0.6f;
                own.material.emissive_factor = {0.02f, 0.05f, 0.1f};
            }
            asset.materials.push_back(std::move(own));
        }
    }
    return asset;
}

renderer::ModelExtraLight lamp(const float kind, const glm::vec3& at, const glm::vec3& way, const glm::vec4& size, const glm::vec4& colour) {
    const auto z = glm::normalize(way);
    const auto x = glm::normalize(glm::cross(glm::vec3{0.1f, 1.0f, 0.2f}, z));
    renderer::ModelExtraLight light;
    light.diffuse = colour;
    light.to_light = glm::inverse(glm::mat4{glm::vec4{x, 0.0f}, glm::vec4{glm::cross(z, x), 0.0f}, glm::vec4{z, 0.0f}, glm::vec4{at, 1.0f}});
    light.direction = z;
    light.size = size;
    light.kind = kind;
    return light;
}

struct Setup {
    std::string name;
    renderer::SceneEffectSettings settings;
    bool physical = true; // the physically based light in a linear frame
    bool rain = false;
    bool lamps = true;
};

class Stage {
public:
    explicit Stage(const WGPUDevice device)
        : device_(device), effects_(device), models_(device, renderer::hdr_format) {
        models_.set_shading_path(renderer::ShadingPath::experimental);
        models_.set_thin_wires(0.004f);
        ordinary_ = models_.create_model(model("ordinary", false));
        with_maps_ = models_.create_model(model("maps", true));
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
        const WGPUBufferDescriptor buffer{.usage = WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst, .size = row * height};
        readback_ = wgpuDeviceCreateBuffer(device, &buffer);
        colour_view_ = wgpuTextureCreateView(colour_, nullptr);
        depth_view_ = wgpuTextureCreateView(depth_, nullptr);
        frame_view_ = wgpuTextureCreateView(frame_, nullptr);
    }
    ~Stage() {
        for (const auto view : {colour_view_, depth_view_, frame_view_}) wgpuTextureViewRelease(view);
        for (const auto texture : {colour_, depth_, frame_}) wgpuTextureRelease(texture);
        wgpuBufferRelease(readback_);
    }
    Stage(const Stage&) = delete;
    Stage& operator=(const Stage&) = delete;

    [[nodiscard]] bool ready() const { return effects_.ready() && models_.ready() && ordinary_ && with_maps_; }

    // The frame, by the short shader where it may be or by the whole one
    // everywhere; `plain`: the primitives the short one drew.
    [[nodiscard]] std::vector<glm::vec4> draw(const Setup& setup, const bool allowed, std::size_t& plain) {
        renderer::frame_encoding() = setup.physical ? renderer::FrameEncoding::linear : renderer::FrameEncoding::gamma;
        const auto lighting = lighting_of(setup);
        const auto view = glm::lookAtRH(eye, glm::vec3{0.0f, 0.0f, 0.0f}, glm::vec3{0.0f, 1.0f, 0.0f});
        const float aspect = static_cast<float>(width) / static_cast<float>(height);
        const auto projection = renderer::reversed_z_perspective(vertical_fov, aspect, 0.1f, 1000.0f);
        effects_.set_settings(setup.settings);
        effects_.begin_frame({.view = view,
                              .projection = projection,
                              .eye = eye,
                              .vertical_fov = vertical_fov,
                              .aspect = aspect,
                              .near_plane = 0.1f,
                              .far_plane = 1000.0f,
                              .width = width,
                              .height = height},
                             lighting, true);
        models_.set_effects(effects_.bind_group(), allowed && effects_.ordinary());
        models_.set_depth_passes(effects_.wants_depth());
        models_.begin_frame({.view_projection = projection * view, .camera_position = eye, .lighting = lighting});
        const auto place = [](const glm::vec3& at, const float scale) { return glm::scale(glm::translate(glm::mat4{1.0f}, at), glm::vec3{scale}); };
        models_.submit(ordinary_, place({-3.2f, 0.4f, 0.0f}, 1.0f));
        models_.submit(with_maps_, place({3.2f, 0.4f, 0.0f}, 1.0f));
        models_.submit(ordinary_, place({-2.0f, 1.5f, -4.0f}, 1.2f));
        models_.set_material({0.5f, 1.0f, 0.6f}, {0.05f, 0.0f, 0.1f});
        models_.submit(ordinary_, place({3.0f, -1.5f, -5.0f}, 1.2f));
        models_.set_portal(-1);
        models_.submit(ordinary_, place({0.0f, -1.1f, 4.0f}, 0.5f), {}, {}, renderer::ObjectPass::last);
        effects_.set_focus(std::nullopt);
        models_.prepare();

        const auto encoder = wgpuDeviceCreateCommandEncoder(device_, nullptr);
        effects_.record(encoder, [&](const WGPURenderPassEncoder pass, const std::uint32_t slot, const glm::mat4& view_projection,
                                     const renderer::DepthPassKind kind, const renderer::DepthCasters casters) {
            models_.render_depth(pass, slot, view_projection, kind, 0, casters);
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
        models_.render_cab_depth(pass);
        models_.render(pass);
        wgpuRenderPassEncoderEnd(pass);
        wgpuRenderPassEncoderRelease(pass);
        const WGPUTexelCopyTextureInfo source{.texture = frame_};
        const WGPUTexelCopyBufferInfo target{.layout = {.bytesPerRow = row, .rowsPerImage = height}, .buffer = readback_};
        const WGPUExtent3D size{width, height, 1};
        wgpuCommandEncoderCopyTextureToBuffer(encoder, &source, &target, &size);
        const auto commands = wgpuCommandEncoderFinish(encoder, nullptr);
        const auto queue = wgpuDeviceGetQueue(device_);
        wgpuQueueSubmit(queue, 1, &commands);
        models_.frame_submitted(queue);
        wgpuQueueRelease(queue);
        wgpuCommandBufferRelease(commands);
        wgpuCommandEncoderRelease(encoder);
        plain = models_.stats().plain_primitives;

        bool mapped_now = false;
        const WGPUBufferMapCallbackInfo callback{
            .mode = WGPUCallbackMode_AllowProcessEvents,
            .callback = [](const WGPUMapAsyncStatus status, WGPUStringView, void* data, void*) { *static_cast<bool*>(data) = status == WGPUMapAsyncStatus_Success; },
            .userdata1 = &mapped_now,
        };
        wgpuBufferMapAsync(readback_, WGPUMapMode_Read, 0, row * height, callback);
        for (int i = 0; i < 100 && !mapped_now; ++i) wgpuDevicePoll(device_, true, nullptr);
        std::vector<glm::vec4> pixels;
        if (mapped_now) {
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
    static constexpr std::uint32_t row = width * 8;
    static_assert(row % 256 == 0);

    [[nodiscard]] static renderer::ModelLighting lighting_of(const Setup& setup) {
        renderer::ModelLighting lighting;
        lighting.sun_diffuse = {0.5f, 0.45f, 0.4f, 1.0f};
        lighting.sun_ambient = {0.3f, 0.35f, 0.45f, 1.0f};
        lighting.sun_direction = glm::normalize(glm::vec3{0.4f, -0.5f, -0.75f});
        lighting.fog_colour = {0.6f, 0.7f, 0.8f, 1.0f};
        lighting.fog_start = 5.0f;
        lighting.fog_end = 60.0f;
        lighting.snow_cover = 0.6f;
        lighting.light_rings.reset(eye, 100.0f, 1000.0f);
        if (setup.lamps) {
            const auto cone = lamp(4.0f, {-6.0f, 3.0f, 5.0f}, {0.5f, -0.4f, -0.8f}, {0.6f, 0.6f, 20.0f, 0.1f}, {1.0f, 0.8f, 0.5f, 1.0f});
            const auto sphere = lamp(2.0f + 32.0f, {3.0f, 1.0f, 1.5f}, {0.0f, -1.0f, 0.1f}, {5.0f, 5.0f, 5.0f, 0.1f}, {0.4f, 0.7f, 1.0f, 1.0f});
            lighting.light_rings.add(cone, {-6.0f, 3.0f, 5.0f}, 20.0f);
            lighting.light_rings.add(sphere, {3.0f, 1.0f, 1.5f}, 5.0f);
            lighting.interior_lights.push_back(lamp(2.0f, {0.0f, 0.5f, 5.0f}, {0.0f, -1.0f, -0.2f}, {3.0f, 3.0f, 3.0f, 0.1f}, {0.9f, 0.9f, 0.7f, 1.0f}));
        }
        lighting.portals.push_back({.centre = {2.5f, -1.0f, 1.0f},
                                    .across = {1.0f, 0.0f, 0.0f},
                                    .up = {0.0f, 1.0f, 0.0f},
                                    .half_across = 0.5f,
                                    .half_up = 0.6f,
                                    .near_cut = 0.2f,
                                    .far_cut = 1.0f,
                                    .near_door = 0.1f,
                                    .far_door = 1.2f,
                                    .door_half_across = 0.4f,
                                    .door_half_up = 0.5f});
        // The room: the cab's place, its glass at the walls.
        lighting.room = renderer::ModelRoom{.lower = {-1.4f, -2.2f, 3.9f}, .upper = {1.4f, 0.0f, 10.0f}};
        if (setup.rain) {
            renderer::ModelRainGlass rain;
            rain.amount = 0.8f;
            rain.time = 40.0f;
            lighting.rain = rain;
        }
        return lighting;
    }

    WGPUDevice device_;
    renderer::SceneEffects effects_;
    renderer::ModelRenderer models_;
    renderer::RenderModel ordinary_, with_maps_;
    WGPUTexture colour_ = nullptr, depth_ = nullptr, frame_ = nullptr;
    WGPUTextureView colour_view_ = nullptr, depth_view_ = nullptr, frame_view_ = nullptr;
    WGPUBuffer readback_ = nullptr;
};

// The pixels that differ by more than a rounding (two parts in a thousand:
// half floats keep one), the greatest difference and its pixel.
struct Difference {
    std::size_t pixels = 0;
    float most = 0.0f;
    std::size_t at = 0;
    [[nodiscard]] std::string text() const {
        return std::to_string(pixels) + " pixels, by " + std::to_string(most) + " at most (at " + std::to_string(at % width) + ", "
               + std::to_string(at / width) + ")";
    }
};
Difference compare(const std::vector<glm::vec4>& a, const std::vector<glm::vec4>& b) {
    Difference d;
    for (std::size_t i = 0; i < a.size() && i < b.size(); ++i) {
        bool differs = false;
        for (int c = 0; c < 4; ++c) {
            const float off = std::abs(a[i][c] - b[i][c]);
            if (off > d.most) {
                d.most = off;
                d.at = i;
            }
            if (!(off <= 0.002f * (std::max)(std::abs(a[i][c]), std::abs(b[i][c])) + 0.0005f)) differs = true;
        }
        if (differs) ++d.pixels;
    }
    return d;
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
        check(stage.ready(), "the renderer and its models");
        // Of the frame's five: one by the script mod's colour, one behind the
        // portal; the maps' with `mapped` primitives of their own.
        constexpr std::size_t plain_ones = of_model + (of_model - mapped) + of_model;
        renderer::SceneEffectSettings low{.shadows = false, .ambient_occlusion = false, .cab_shadows = false, .lamp_shadows = 0, .bloom = false};
        auto rings = renderer::SceneEffectSettings{};
        rings.clustered_lights = false;
        const std::vector<Setup> setups{{.name = "everything on"},
                                        {.name = "low settings", .settings = low},
                                        {.name = "the lamps in RTS's rings", .settings = rings},
                                        {.name = "RTS's light", .settings = low, .physical = false},
                                        {.name = "rain on the glass", .settings = low, .rain = true}};
        for (const auto& setup : setups) {
            std::size_t plain = 0, none = 0;
            // The maps kept between frames made first, the lamps' shadows
            // faded in: by the clock, 0.3 s, at most 0.1 s a frame however
            // long it took.
            float faded = 0.0f;
            for (int i = 0; i < 8 || faded < 0.5f; ++i) {
                const auto began = std::chrono::steady_clock::now();
                (void)stage.draw(setup, false, none);
                faded += (std::min)(std::chrono::duration<float>(std::chrono::steady_clock::now() - began).count(), 0.1f);
            }
            const auto whole = stage.draw(setup, false, none);
            const auto by_short = stage.draw(setup, true, plain);
            const auto again = stage.draw(setup, false, none);
            check(whole.size() == std::size_t{width} * height && by_short.size() == whole.size(), setup.name + ": the frames read back");
            const auto expected = setup.rain ? plain_ones - 3 * glasses : plain_ones;
            check(none == 0, setup.name + ": the whole shader for all when asked (" + std::to_string(none) + ")");
            check(plain == expected, setup.name + ": the short shader for " + std::to_string(expected) + " primitives (" + std::to_string(plain) + ")");
            const auto d = compare(whole, by_short);
            const auto frames = compare(whole, again);
            std::cout << setup.name << ": " << plain << " primitives by the short shader; it differs in " << d.text()
                      << ", the whole one from frame to frame in " << frames.text() << '\n';
            // Alpha to coverage may turn a sample on a rounding.
            check(d.pixels <= frames.pixels + whole.size() / 2000, setup.name + ": the same picture (it differs in " + d.text() + ")");
        }
        // The picture has the lamps in it, and a debug view takes the whole
        // shader.
        std::size_t plain = 0;
        const auto lit = stage.draw(setups[1], true, plain);
        auto dark = setups[1];
        dark.lamps = false;
        check(compare(lit, stage.draw(dark, true, plain)).pixels > lit.size() / 20, "the lamps light the scene");
        auto view = setups[1];
        view.settings.material_view = 4;
        const auto normals = stage.draw(view, true, plain);
        check(plain == 0, "a debug view by the whole shader (" + std::to_string(plain) + ")");
        check(compare(lit, normals).pixels > lit.size() / 20, "the debug view shows");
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
