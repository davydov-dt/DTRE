// The rays' tables and cut-out masks (RayScene) filled by the loading
// threads while the first traced frame is sent: all of it is there
// afterwards. What was never written of a buffer or a layer is cleared by
// wgpu at its first use, over what the threads wrote meanwhile
// (docs/experimental-effects.md, "Models lost from a new page"): a fence's
// shadow or a reflection stayed wrong. Without ray queries it is skipped.
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

#include <openrts/renderer/ray_scene.hpp>
#include <openrts/renderer/webgpu_context.hpp>
#include <webgpu/wgpu.h>

using namespace openrts;

#ifdef OPENRTS_HAS_RAY_QUERY
namespace {

using renderer::detail::RayScene;

int failures = 0;

void check(const bool condition, const std::string& what) {
    if (!condition) {
        std::cerr << "FAIL: " << what << '\n';
        ++failures;
    }
}

constexpr std::uint32_t chunk = 256;                // normals put at a time
constexpr std::uint32_t most_normals = 1024 * 1024; // read back
constexpr std::uint32_t most_layers = 200;
constexpr std::uint32_t result_words = most_normals + RayScene::max_masks;

constexpr const char* code = R"(
@group(0) @binding(0) var<storage, read> normals: array<u32>;
@group(0) @binding(1) var masks: texture_2d_array<f32>;
@group(0) @binding(2) var<storage, read_write> results: array<u32>;
@compute @workgroup_size(256)
fn main(@builtin(global_invocation_id) id: vec3u) {
    let i = id.y * 65536u + id.x;
    if (i < 1048576u) { results[i] = normals[i]; }
    if (i < 256u) { results[1048576u + i] = u32(round(textureLoad(masks, vec2u(300u, 200u), i, 0).r * 255.0)); }
}
)";

struct Lost {
    std::size_t normals = 0, layers = 0, normals_put = 0, layers_put = 0;
};

Lost round_of(const WGPUDevice device, const WGPUQueue queue, const WGPUBindGroupLayout layout, const WGPUComputePipeline pipeline, const WGPUBuffer results,
              const WGPUBuffer read, const WGPUBuffer spare) {
    // (A scene of its own, new; its few objects are left to the program's end.)
    auto& scene = *new RayScene;
    const std::uint32_t first = 1;
    check(scene.add_normals(device, &first, 1) == 0u, "the first normal's place");
    const std::array<WGPUBindGroupEntry, 3> entries{{{.binding = 0, .buffer = scene.normals(), .size = WGPU_WHOLE_SIZE},
                                                     {.binding = 1, .textureView = scene.masks()},
                                                     {.binding = 2, .buffer = results, .size = WGPU_WHOLE_SIZE}}};
    const WGPUBindGroupDescriptor group_descriptor{.layout = layout, .entryCount = entries.size(), .entries = entries.data()};
    const auto group = wgpuDeviceCreateBindGroup(device, &group_descriptor);
    // The tables read from; `more`: small command buffers behind, so the
    // queue looks through them for longer (as at a game's frame).
    std::atomic<bool> go{false}, sent{false};
    std::atomic<std::uint32_t> chunks{0}, layers{0};
    const auto send = [&](const std::size_t more, const bool copy) {
        const auto encoder = wgpuDeviceCreateCommandEncoder(device, nullptr);
        const auto pass = wgpuCommandEncoderBeginComputePass(encoder, nullptr);
        wgpuComputePassEncoderSetPipeline(pass, pipeline);
        wgpuComputePassEncoderSetBindGroup(pass, 0, group, 0, nullptr);
        wgpuComputePassEncoderDispatchWorkgroups(pass, 256, most_normals / 65536, 1);
        wgpuComputePassEncoderEnd(pass);
        wgpuComputePassEncoderRelease(pass);
        if (copy) wgpuCommandEncoderCopyBufferToBuffer(encoder, results, 0, read, 0, result_words * 4ull);
        std::vector<WGPUCommandBuffer> commands{wgpuCommandEncoderFinish(encoder, nullptr)};
        wgpuCommandEncoderRelease(encoder);
        for (std::size_t i = 0; i < more; ++i) {
            const auto small = wgpuDeviceCreateCommandEncoder(device, nullptr);
            wgpuCommandEncoderClearBuffer(small, spare, 0, 256);
            commands.push_back(wgpuCommandEncoderFinish(small, nullptr));
            wgpuCommandEncoderRelease(small);
        }
        // The normals are put from just before it is sent (they take little time).
        go = true;
        while (chunks.load() < 8) std::this_thread::yield();
        wgpuQueueSubmit(queue, commands.size(), commands.data());
        for (const auto one : commands) wgpuCommandBufferRelease(one);
    };
    std::vector<std::thread> threads;
    for (int t = 0; t < 2; ++t)
        threads.emplace_back([&] {
            const std::vector<std::uint32_t> words(chunk, 0xA5A5A5A5u);
            while (!go.load()) std::this_thread::yield();
            while (!sent.load() && chunks.load() < most_normals / chunk - 4) {
                if (scene.add_normals(device, words.data(), words.size())) ++chunks;
            }
        });
    for (int t = 0; t < 2; ++t)
        threads.emplace_back([&, t] {
            const std::vector<std::uint8_t> solid(4 * 4 * 4, 255);
            for (std::uint32_t i = 0; !sent.load() && layers.load() < most_layers; ++i)
                if (scene.mask_layer(device, std::to_string(t) + "/" + std::to_string(i), 128, 4, 4, solid.data())) ++layers;
        });
    while (layers.load() < 2) std::this_thread::yield();
    send(256, false);
    sent = true;
    for (auto& thread : threads) thread.join();
    send(0, true);
    bool mapped = false;
    const WGPUBufferMapCallbackInfo callback{
        .mode = WGPUCallbackMode_AllowProcessEvents,
        .callback = [](const WGPUMapAsyncStatus status, WGPUStringView, void* data, void*) { *static_cast<bool*>(data) = status == WGPUMapAsyncStatus_Success; },
        .userdata1 = &mapped,
    };
    wgpuBufferMapAsync(read, WGPUMapMode_Read, 0, result_words * 4ull, callback);
    for (int i = 0; i < 100 && !mapped; ++i) wgpuDevicePoll(device, true, nullptr);
    Lost lost{.normals_put = static_cast<std::size_t>(chunks.load()) * chunk, .layers_put = layers.load()};
    check(mapped, "the tables read back");
    if (mapped) {
        const auto* words = static_cast<const std::uint32_t*>(wgpuBufferGetConstMappedRange(read, 0, result_words * 4ull));
        check(words[0] == 1u, "the first normal");
        for (std::size_t i = 1; i <= lost.normals_put; ++i) lost.normals += words[i] == 0xA5A5A5A5u ? 0 : 1;
        for (std::size_t i = 0; i < lost.layers_put; ++i) lost.layers += words[most_normals + i] == 255u ? 0 : 1;
        check(words[lost.normals_put + 1] == 0u && words[most_normals + lost.layers_put] == 0u, "nothing where nothing was put");
        wgpuBufferUnmap(read);
    }
    wgpuBindGroupRelease(group);
    return lost;
}

} // namespace

int main() {
    renderer::software_ray_queries() = true; // the build server has no other
    auto created = renderer::create_wgpu_device(renderer::GraphicsBackend::automatic);
    if (!created.ok() || !renderer::ray_queries()) {
        std::cout << "ray tables: no ray queries here, skipped\n";
        return 0;
    }
    const auto device = created.context.device();
    const auto queue = wgpuDeviceGetQueue(device);
    const auto buffer = [&](const WGPUBufferUsage usage, const std::uint64_t size) {
        const WGPUBufferDescriptor descriptor{.usage = usage, .size = size};
        return wgpuDeviceCreateBuffer(device, &descriptor);
    };
    const auto results = buffer(WGPUBufferUsage_Storage | WGPUBufferUsage_CopySrc, result_words * 4ull);
    const auto read = buffer(WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst, result_words * 4ull);
    const auto spare = buffer(WGPUBufferUsage_CopyDst, 256);
    std::array<WGPUBindGroupLayoutEntry, 3> entries{};
    for (std::uint32_t k = 0; k < 3; ++k) entries[k].binding = k, entries[k].visibility = WGPUShaderStage_Compute;
    entries[0].buffer.type = WGPUBufferBindingType_ReadOnlyStorage;
    entries[1].texture.sampleType = WGPUTextureSampleType_Float;
    entries[1].texture.viewDimension = WGPUTextureViewDimension_2DArray;
    entries[2].buffer.type = WGPUBufferBindingType_Storage;
    const WGPUBindGroupLayoutDescriptor layout_descriptor{.entryCount = entries.size(), .entries = entries.data()};
    const auto layout = wgpuDeviceCreateBindGroupLayout(device, &layout_descriptor);
    const WGPUPipelineLayoutDescriptor pipeline_layout_descriptor{.bindGroupLayoutCount = 1, .bindGroupLayouts = &layout};
    const auto pipeline_layout = wgpuDeviceCreatePipelineLayout(device, &pipeline_layout_descriptor);
    const WGPUShaderSourceWGSL source{.chain = {.sType = WGPUSType_ShaderSourceWGSL}, .code = {.data = code, .length = std::strlen(code)}};
    const WGPUShaderModuleDescriptor shader_descriptor{.nextInChain = &source.chain};
    const auto shader = wgpuDeviceCreateShaderModule(device, &shader_descriptor);
    const WGPUComputePipelineDescriptor pipeline_descriptor{.layout = pipeline_layout, .compute = {.module = shader, .entryPoint = {.data = "main", .length = 4}}};
    const auto pipeline = wgpuDeviceCreateComputePipeline(device, &pipeline_descriptor);
    check(results && read && spare && pipeline, "the check's own buffers and pipeline");
    Lost all;
    for (int round = 0; round < 5 && !failures; ++round) {
        const auto lost = round_of(device, queue, layout, pipeline, results, read, spare);
        all.normals += lost.normals;
        all.layers += lost.layers;
        all.normals_put += lost.normals_put;
        all.layers_put += lost.layers_put;
    }
    std::cout << all.normals << " of " << all.normals_put << " normals and " << all.layers << " of " << all.layers_put << " masks lost\n";
    check(all.normals_put > 0 && all.layers_put > 0, "something was put");
    check(all.normals == 0, "every normal put while the table was first read is there");
    check(all.layers == 0, "every mask put while the array was first read is there");
    std::cout << (failures ? "FAILED" : "passed") << '\n';
    return failures ? 1 : 0;
}
#else
int main() {
    std::cout << "ray tables: built without ray queries, skipped\n";
    return 0;
}
#endif
