// The surface a ray meets (effects/ray_hit, 2026-12-08; docs/ray-tracing.md
// "The surface a ray meets"), on the GPU: a scene of known surfaces, rays
// traced at them by a compute shader with the renderer's own pieces
// (effects/ray_common, effects/ray_hit), what they met read back:
// - a red wall ahead (moved only): its normal turned towards the ray;
// - a white floor below (turned, scaled): its normal up;
// - a glowing card turned 45 degrees and stretched across (its normal by
//   the inverse transpose, not the transform: a plain one is off by 53
//   degrees here);
// - a mirrored card, a material a triangle (as a terrain patch's: the
//   triangles a material has): each triangle's own;
// - a ray into the empty sky: nothing.
// And where a shadow's ray starts (shadow_start, 2026-12-25): a knob's top
// 12 mm over its panel shades the panel from near, the panel never itself,
// nor from afar a surface drawn 3 cm behind the rays' (another distance
// level's).
// Run once a graphics API (the ray scene is one a program): `vulkan` or
// `dx12`. Without ray queries (CI, an older GPU) it is skipped.

#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>

#include <glm/ext/matrix_transform.hpp>
#include <glm/geometric.hpp>
#include <glm/mat4x4.hpp>

#include <openrts/renderer/ray_scene.hpp>
#include <openrts/renderer/webgpu_context.hpp>

#include "../renderer/src/shader_code.hpp"

#include <webgpu/webgpu.h>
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

[[nodiscard]] WGPUStringView text(const char* value) {
    return {.data = value, .length = WGPU_STRLEN};
}

constexpr const char* probe_code = R"(
struct Probe {
    origin: vec4<f32>,
    towards: vec4<f32>,
};
@group(0) @binding(19) var<storage, read> probes: array<Probe>;
@group(0) @binding(20) var<storage, read_write> results: array<vec4<f32>>;

@compute @workgroup_size(1)
fn probe(@builtin(global_invocation_id) id: vec3<u32>) {
    let p = probes[id.x];
    let towards = normalize(p.towards.xyz);
    if (p.origin.w > 0.0) {
        // A shadow's ray from a panel facing +z, the eye origin.w off it.
        let up = vec3<f32>(0.0, 0.0, 1.0);
        let start = shadow_start(p.origin.xyz, up, up, towards, p.origin.w, p.origin.w * 0.001, 0.0);
        results[id.x * 4u] = vec4<f32>(light_through(start.xyz, towards, 100.0, true, 0u), start.w);
        return;
    }
    let meets = ray_meets(p.origin.xyz, towards, 100.0, true, 0u, true);
    let s = ray_surface(meets, towards);
    results[id.x * 4u] = vec4<f32>(meets.at, f32(s.known.x), f32(s.known.y), 0.0);
    results[id.x * 4u + 1u] = vec4<f32>(s.normal, 0.0);
    results[id.x * 4u + 2u] = vec4<f32>(s.albedo, 0.0);
    results[id.x * 4u + 3u] = vec4<f32>(s.emission, 0.0);
}
)";

struct Expect {
    const char* what;
    glm::vec3 origin, towards;
    float at; // < 0: nothing met
    glm::vec3 normal, albedo, emission;
};

struct Shadow {
    const char* what;
    glm::vec3 point;
    float eye; // m from it
    bool lit;
};

WGPUBuffer buffer_with(const WGPUDevice device, const WGPUQueue queue, const WGPUBufferUsage usage, const void* data, const std::size_t size) {
    const WGPUBufferDescriptor descriptor{.usage = usage | WGPUBufferUsage_CopyDst, .size = (size + 3) & ~std::size_t{3}};
    const auto buffer = wgpuDeviceCreateBuffer(device, &descriptor);
    if (data) wgpuQueueWriteBuffer(queue, buffer, 0, data, size);
    return buffer;
}

} // namespace

int main(int argc, char** argv) {
    const std::string api = argc > 1 ? argv[1] : "vulkan";
    const auto backend = renderer::parse_graphics_backend(api);
    renderer::software_ray_queries() = true; // the build server has no other
    auto created = renderer::create_wgpu_device(backend ? *backend : renderer::GraphicsBackend::automatic);
    if (!created.ok()) {
        std::cout << "ray hit (" << api << "): no GPU here (" << created.error << "), skipped\n";
        return 0;
    }
    const auto device = created.context.device();
    const auto instance = created.context.instance();
    if (!renderer::ray_queries()) {
        std::cout << "ray hit (" << api << "): no ray queries here, skipped\n";
        return 0;
    }
    std::cout << "ray hit: on " << renderer::adapter_backend_name(created.context.adapter()) << '\n';
    const auto queue = wgpuDeviceGetQueue(device);
    auto& scene = renderer::detail::RayScene::get();
    if (!scene.tlas(device)) {
        check(false, "the TLAS made");
        return 1;
    }

    // A quad of side 2 at z = 0 facing +z: two triangles.
    const std::array<float, 12> corners = {-1, -1, 0, 1, -1, 0, 1, 1, 0, -1, 1, 0};
    const std::array<std::uint32_t, 6> indices = {0, 1, 2, 0, 2, 3};
    const auto vertices = buffer_with(device, queue, WGPUBufferUsage_BlasInput, corners.data(), sizeof(corners));
    const auto index_buffer = buffer_with(device, queue, WGPUBufferUsage_BlasInput, indices.data(), sizeof(indices));
    const WGPUBlasTriangleGeometrySize size{
        .vertexFormat = WGPUVertexFormat_Float32x3,
        .vertexCount = 4,
        .indexFormat = WGPUIndexFormat_Uint32,
        .indexCount = 6,
        .flags = WGPUAccelerationStructureGeometryFlag_Opaque,
    };
    const WGPUBlasDescriptor blas_descriptor{
        .flags = WGPUAccelerationStructureFlag_PreferFastTrace,
        .updateMode = WGPUAccelerationStructureUpdateMode_Build,
        .geometryCount = 1,
        .geometries = &size,
    };
    const auto blas = wgpuDeviceCreateBlas(device, &blas_descriptor);
    const WGPUBlasTriangleGeometry geometry{
        .size = size, .vertexBuffer = vertices, .firstVertex = 0, .vertexStride = 12, .indexBuffer = index_buffer, .firstIndex = 0};

    // Its triangles' normals (both +z) and the materials.
    const std::array<std::uint32_t, 2> normals = {renderer::detail::pack_hit_normal({0, 0, 1}), renderer::detail::pack_hit_normal({0, 0, 1})};
    const auto normal_first = scene.add_normals(device, normals.data(), normals.size());
    const glm::vec3 red{0.8f, 0.1f, 0.1f}, white{0.9f, 0.9f, 0.9f}, green{0.1f, 0.8f, 0.1f}, blue{0.1f, 0.1f, 0.8f};
    const glm::vec3 glow{5.0f, 2.0f, 0.0f};
    std::vector<std::uint32_t> words;
    const auto material = [&](const glm::vec3& albedo, const glm::vec3& emission) {
        auto packed = renderer::detail::pack_hit_material(albedo, emission);
        packed[3] = 1u;
        words.insert(words.end(), packed.begin(), packed.end());
    };
    material(red, {});
    material(white, {});
    material({}, glow);
    material(green, {});
    material(blue, {});
    const auto material_first = scene.add_materials(device, words.data(), words.size() / 4);
    check(normal_first.has_value() && material_first.has_value(), "the tables took the normals and materials");
    if (!normal_first || !material_first) return 1;
    const auto entry = [&](const std::uint32_t material_index, const std::uint32_t triangles_a_material) {
        const std::uint32_t words8[8] = {0u, renderer::detail::RayScene::opaque_layer, 0u, 0u, *normal_first,
                                         *material_first + material_index, triangles_a_material, 0u};
        return scene.add_entries(device, words8, 1).value_or(0u);
    };
    const auto wall_entry = entry(0, 0), floor_entry = entry(1, 0), card_entry = entry(2, 0), mirrored_entry = entry(3, 1);
    check(wall_entry && floor_entry && card_entry && mirrored_entry, "the table took the entries");

    const glm::mat4 one{1.0f};
    const glm::mat4 wall = glm::translate(one, {0, 0, 5});
    const glm::mat4 floor = glm::translate(one, {0, -2, 0}) * glm::rotate(one, glm::radians(-90.0f), {1, 0, 0}) * glm::scale(one, {3, 3, 3});
    const glm::mat4 card = glm::translate(one, {10, 0, 0}) * glm::scale(one, {3, 1, 1}) * glm::rotate(one, glm::radians(45.0f), {0, 1, 0});
    const glm::mat4 mirrored = glm::translate(one, {-10, 0, 0}) * glm::scale(one, {-1, 1, 1});
    scene.add(blas, wall, wall_entry);
    scene.add(blas, floor, floor_entry);
    scene.add(blas, card, card_entry);
    scene.add(blas, mirrored, mirrored_entry);
    // A panel and the top of a knob on it, 2 cm across.
    const glm::mat4 panel = glm::translate(one, {20, 0, 0});
    const glm::mat4 knob = glm::translate(one, {20, 0, 0.012f}) * glm::scale(one, {0.01f, 0.01f, 1});
    scene.add(blas, panel, wall_entry);
    scene.add(blas, knob, wall_entry);
    const WGPUBlasBuildEntry build{.blas = blas, .geometryCount = 1, .geometries = &geometry};
    scene.build(device, &build, 1);

    // The card's normal: the rotated +z, then by the scale's inverse.
    const glm::vec3 turned{std::sin(glm::radians(45.0f)), 0.0f, std::cos(glm::radians(45.0f))};
    const glm::vec3 card_normal = glm::normalize(turned / glm::vec3{3, 1, 1});
    const std::vector<Expect> expected = {
        {"the red wall ahead", {0, 0, 0}, {0, 0, 1}, 5.0f, {0, 0, -1}, red, {}},
        {"the white floor below", {0, 0, 0}, {0, -1, 0}, 2.0f, {0, 1, 0}, white, {}},
        {"the glowing card (inverse transpose)", {10, 0, 5}, {0, 0, -1}, 5.0f, card_normal, {}, glow},
        {"the mirrored card's first triangle", {-10.5f, -0.5f, 5}, {0, 0, -1}, 5.0f, {0, 0, 1}, green, {}},
        {"the mirrored card's second triangle", {-9.5f, 0.5f, 5}, {0, 0, -1}, 5.0f, {0, 0, 1}, blue, {}},
        {"the sky", {0, 0, 0}, {0, 1, 0}, -1.0f, {}, {}, {}},
    };
    // The sun over the panel, 6 mm across at the knob's height.
    const glm::vec3 sun{0, 0.5f, 1};
    const std::vector<Shadow> shadows = {
        {"the panel under a low knob, from near", {20, -0.006f, 0}, 1.0f, false},
        {"the bare panel, from near", {20, 0.5f, 0}, 1.0f, true},
        {"the bare panel, 9 m off", {20, 0.5f, 0}, 9.0f, true},
        {"the panel drawn 3 cm behind the rays' one, from afar", {20, 0.5f, -0.03f}, 30.0f, true},
    };
    std::vector<float> probes;
    for (const auto& e : expected) probes.insert(probes.end(), {e.origin.x, e.origin.y, e.origin.z, 0, e.towards.x, e.towards.y, e.towards.z, 0});
    for (const auto& e : shadows) probes.insert(probes.end(), {e.point.x, e.point.y, e.point.z, e.eye, sun.x, sun.y, sun.z, 0});
    const std::size_t probe_count = expected.size() + shadows.size();
    const auto probe_buffer = buffer_with(device, queue, WGPUBufferUsage_Storage, probes.data(), probes.size() * 4);
    const std::size_t result_bytes = probe_count * 4 * 16;
    const auto results = buffer_with(device, queue, WGPUBufferUsage_Storage | WGPUBufferUsage_CopySrc, nullptr, result_bytes);
    const WGPUBufferDescriptor read_descriptor{.usage = WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst, .size = result_bytes};
    const auto read = wgpuDeviceCreateBuffer(device, &read_descriptor);
    // The effects' uniform all zero (its check bits off: the surfaces read).
    const std::vector<std::uint8_t> zeros(4096, 0);
    const auto uniform = buffer_with(device, queue, WGPUBufferUsage_Uniform, zeros.data(), zeros.size());
    const WGPUTextureDescriptor depth_descriptor{
        .usage = WGPUTextureUsage_TextureBinding, .dimension = WGPUTextureDimension_2D, .size = {1, 1, 1},
        .format = WGPUTextureFormat_Depth32Float, .mipLevelCount = 1, .sampleCount = 1};
    const auto depth = wgpuDeviceCreateTexture(device, &depth_descriptor);
    const auto depth_view = wgpuTextureCreateView(depth, nullptr);

    // The bindings as the renderer's passes have them (scene_effects.cpp).
    WGPUBindGroupLayoutEntryAccelerationStructure rays{
        .chain = {.sType = static_cast<WGPUSType>(WGPUSType_BindGroupLayoutEntryAccelerationStructure)}};
    std::array<WGPUBindGroupLayoutEntry, 11> entries{};
    for (auto& e : entries) e.visibility = WGPUShaderStage_Compute;
    entries[0].binding = 0;
    entries[0].buffer.type = WGPUBufferBindingType_Uniform;
    entries[1].binding = 1;
    entries[1].texture.sampleType = WGPUTextureSampleType_Depth;
    entries[1].texture.viewDimension = WGPUTextureViewDimension_2D;
    entries[2].nextInChain = &rays.chain;
    entries[2].binding = 2;
    entries[3].binding = 7;
    entries[3].texture.sampleType = WGPUTextureSampleType_Float;
    entries[3].texture.viewDimension = WGPUTextureViewDimension_2DArray;
    const std::uint32_t storage[] = {8, 9, 10, 17, 18, 19, 20};
    for (std::size_t k = 0; k < 7; ++k) {
        entries[4 + k].binding = storage[k];
        entries[4 + k].buffer.type = storage[k] == 20 ? WGPUBufferBindingType_Storage : WGPUBufferBindingType_ReadOnlyStorage;
    }
    const WGPUBindGroupLayoutDescriptor layout_descriptor{.entryCount = entries.size(), .entries = entries.data()};
    const auto layout = wgpuDeviceCreateBindGroupLayout(device, &layout_descriptor);
    const std::string code = std::string(renderer::detail::shader_code("common/effects_struct")) + renderer::detail::shader_code("effects/ray_common") +
                             renderer::detail::shader_code("effects/ray_hit") + probe_code;
    const WGPUShaderSourceWGSL source{.chain = {.sType = WGPUSType_ShaderSourceWGSL}, .code = {.data = code.data(), .length = code.size()}};
    const WGPUShaderModuleDescriptor shader_descriptor{.nextInChain = &source.chain};
    const auto shader = wgpuDeviceCreateShaderModule(device, &shader_descriptor);
    const WGPUPipelineLayoutDescriptor pipeline_layout_descriptor{.bindGroupLayoutCount = 1, .bindGroupLayouts = &layout};
    const auto pipeline_layout = wgpuDeviceCreatePipelineLayout(device, &pipeline_layout_descriptor);
    const WGPUComputePipelineDescriptor pipeline_descriptor{.layout = pipeline_layout, .compute = {.module = shader, .entryPoint = text("probe")}};
    const renderer::GpuErrorCheck pipeline_check;
    const auto pipeline = wgpuDeviceCreateComputePipeline(device, &pipeline_descriptor);
    check(pipeline && !pipeline_check.failed(), "the probe's pipeline made");

    WGPUBindGroupEntryAccelerationStructure scene_entry{
        .chain = {.sType = static_cast<WGPUSType>(WGPUSType_BindGroupEntryAccelerationStructure)}, .tlas = scene.tlas(device)};
    std::array<WGPUBindGroupEntry, 11> group_entries{};
    group_entries[0] = {.binding = 0, .buffer = uniform, .size = WGPU_WHOLE_SIZE};
    group_entries[1] = {.binding = 1, .textureView = depth_view};
    group_entries[2] = {.nextInChain = &scene_entry.chain, .binding = 2};
    group_entries[3] = {.binding = 7, .textureView = scene.masks()};
    const WGPUBuffer buffers[] = {scene.uvs(), scene.table(), scene.owners(), scene.normals(), scene.materials(), probe_buffer, results};
    for (std::size_t k = 0; k < 7; ++k) group_entries[4 + k] = {.binding = storage[k], .buffer = buffers[k], .size = WGPU_WHOLE_SIZE};
    const WGPUBindGroupDescriptor group_descriptor{.layout = layout, .entryCount = group_entries.size(), .entries = group_entries.data()};
    const renderer::GpuErrorCheck group_check;
    const auto group = wgpuDeviceCreateBindGroup(device, &group_descriptor);
    check(group && !group_check.failed(), "the probe's bindings made");
    if (failures) return 1;

    const auto encoder = wgpuDeviceCreateCommandEncoder(device, nullptr);
    const auto pass = wgpuCommandEncoderBeginComputePass(encoder, nullptr);
    wgpuComputePassEncoderSetPipeline(pass, pipeline);
    wgpuComputePassEncoderSetBindGroup(pass, 0, group, 0, nullptr);
    wgpuComputePassEncoderDispatchWorkgroups(pass, static_cast<std::uint32_t>(probe_count), 1, 1);
    wgpuComputePassEncoderEnd(pass);
    wgpuComputePassEncoderRelease(pass);
    wgpuCommandEncoderCopyBufferToBuffer(encoder, results, 0, read, 0, result_bytes);
    const auto commands = renderer::finish_commands(encoder);
    check(commands != nullptr, "the probe's commands");
    if (!commands) return 1;
    wgpuQueueSubmit(queue, 1, &commands);
    bool done = false, mapped = false;
    struct State {
        bool* done;
        bool* mapped;
    } state{&done, &mapped};
    const WGPUBufferMapCallbackInfo callback{
        .mode = WGPUCallbackMode_AllowProcessEvents,
        .callback = [](const WGPUMapAsyncStatus status, WGPUStringView, void* data, void*) {
            auto* s = static_cast<State*>(data);
            *s->mapped = status == WGPUMapAsyncStatus_Success;
            *s->done = true;
        },
        .userdata1 = &state,
    };
    wgpuBufferMapAsync(read, WGPUMapMode_Read, 0, result_bytes, callback);
    for (int i = 0; i < 10000 && !done; ++i) {
        wgpuDevicePoll(device, true, nullptr);
        wgpuInstanceProcessEvents(instance);
    }
    check(mapped, "the results read back");
    if (!mapped) return 1;
    std::vector<float> got(result_bytes / 4);
    std::memcpy(got.data(), wgpuBufferGetConstMappedRange(read, 0, result_bytes), result_bytes);
    wgpuBufferUnmap(read);

    const auto near = [](const glm::vec3& a, const glm::vec3& b, const float within) { return glm::length(a - b) <= within; };
    const auto show = [](const glm::vec3& v) {
        return "(" + std::to_string(v.x) + ", " + std::to_string(v.y) + ", " + std::to_string(v.z) + ")";
    };
    for (std::size_t i = 0; i < expected.size(); ++i) {
        const auto& e = expected[i];
        const float* r = &got[i * 16];
        const float at = r[0];
        const glm::vec3 normal{r[4], r[5], r[6]}, albedo{r[8], r[9], r[10]}, emission{r[12], r[13], r[14]};
        const std::string name = std::string(e.what) + " (" + api + ")";
        if (e.at < 0.0f) {
            check(at < 0.0f, name + ": nothing met, got " + std::to_string(at));
            continue;
        }
        check(std::abs(at - e.at) < 1e-3f, name + ": met at " + std::to_string(at));
        check(r[1] > 0.5f && r[2] > 0.5f, name + ": its normal and material known");
        check(near(normal, e.normal, 3e-3f), name + ": normal " + show(normal) + ", wanted " + show(e.normal));
        check(near(albedo, e.albedo, 2e-3f), name + ": albedo " + show(albedo) + ", wanted " + show(e.albedo));
        check(near(emission, e.emission, 5e-3f), name + ": emission " + show(emission) + ", wanted " + show(e.emission));
    }
    for (std::size_t i = 0; i < shadows.size(); ++i) {
        const float light = got[(expected.size() + i) * 16];
        check(shadows[i].lit ? light > 0.99f : light < 0.01f,
              std::string(shadows[i].what) + " (" + api + "): the light " + std::to_string(light) + (shadows[i].lit ? ", wanted lit" : ", wanted in shadow"));
    }
    std::cout << (failures ? "FAILED" : "ray hit: all passed") << " (" << api << ")\n";
    return failures ? 1 : 0;
}
