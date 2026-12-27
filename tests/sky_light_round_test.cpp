// The sky's light over its round (SkyLight::update): after a change of the
// sky's probe alone (its clouds) six calls make what one whole call makes
// from it, to the bit; a change of the sun, or a lightning's flash, is
// followed at once. Drawn on the video card, read back by a compute shader.
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

#include <glm/geometric.hpp>
#include <glm/gtc/packing.hpp>
#include <glm/vec3.hpp>

#include <openrts/renderer/depth.hpp>
#include <openrts/renderer/sky_light.hpp>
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

constexpr std::uint32_t face = renderer::sky_light_face;
constexpr std::uint32_t ways = 9 * 9 * 6; // read of each mip
constexpr std::uint64_t read_size = (std::uint64_t{ways} * renderer::sky_light_mips + 12) * 16;

const char* const read_code = R"(
@group(0) @binding(0) var cube: texture_cube<f32>;
@group(0) @binding(1) var nearest: sampler;
@group(0) @binding(2) var<storage, read> light: array<vec4<f32>, 12>;
@group(0) @binding(3) var<storage, read_write> out: array<vec4<f32>>;
@compute @workgroup_size(1)
fn read() {
    var at = 0u;
    for (var mip = 0u; mip < 5u; mip = mip + 1u) {
        for (var side = 0u; side < 6u; side = side + 1u) {
            for (var i = 0u; i < 81u; i = i + 1u) {
                let u = (f32(i % 9u) - 4.0) * 0.22;
                let v = (f32(i / 9u) - 4.0) * 0.22;
                var way = vec3<f32>(1.0, u, v);
                if (side == 1u) { way = vec3<f32>(-1.0, u, v); }
                if (side == 2u) { way = vec3<f32>(u, 1.0, v); }
                if (side == 3u) { way = vec3<f32>(u, -1.0, v); }
                if (side == 4u) { way = vec3<f32>(u, v, 1.0); }
                if (side == 5u) { way = vec3<f32>(u, v, -1.0); }
                out[at] = textureSampleLevel(cube, nearest, way, f32(mip));
                at = at + 1u;
            }
        }
    }
    for (var k = 0u; k < 12u; k = k + 1u) { out[at + k] = light[k]; }
}
)";

[[nodiscard]] WGPUStringView text(const char* s) { return {.data = s, .length = std::strlen(s)}; }

// A sky's probe: a cube of the HDR frame's kind, two of them different.
class Probe {
public:
    explicit Probe(const WGPUDevice device) : device_(device) {
        const WGPUTextureDescriptor descriptor{.usage = WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst,
                                               .dimension = WGPUTextureDimension_2D,
                                               .size = {.width = face, .height = face, .depthOrArrayLayers = 6},
                                               .format = WGPUTextureFormat_RGBA16Float,
                                               .mipLevelCount = 1,
                                               .sampleCount = 1};
        texture_ = wgpuDeviceCreateTexture(device, &descriptor);
        const WGPUTextureViewDescriptor view{.format = WGPUTextureFormat_RGBA16Float,
                                             .dimension = WGPUTextureViewDimension_Cube,
                                             .mipLevelCount = 1,
                                             .arrayLayerCount = 6,
                                             .aspect = WGPUTextureAspect_All};
        view_ = wgpuTextureCreateView(texture_, &view);
    }
    ~Probe() {
        wgpuTextureViewRelease(view_);
        wgpuTextureRelease(texture_);
    }
    Probe(const Probe&) = delete;
    Probe& operator=(const Probe&) = delete;

    void paint(const float clouds) {
        std::vector<std::uint16_t> texels;
        texels.reserve(std::size_t{face} * face * 6 * 4);
        for (std::uint32_t side = 0; side < 6; ++side)
            for (std::uint32_t y = 0; y < face; ++y)
                for (std::uint32_t x = 0; x < face; ++x) {
                    const float wave = std::sin(static_cast<float>(x) * 0.13f + static_cast<float>(side)) * std::cos(static_cast<float>(y) * 0.09f);
                    const float bright = 0.4f + 0.3f * wave + clouds * (((x / 16 + y / 16 + side) % 2) != 0 ? 0.6f : 0.0f);
                    for (const float c : {bright * 0.8f, bright * 0.9f, bright, 1.0f}) texels.push_back(glm::packHalf1x16(c));
                }
        const auto queue = wgpuDeviceGetQueue(device_);
        const WGPUTexelCopyTextureInfo target{.texture = texture_};
        const WGPUTexelCopyBufferLayout layout{.bytesPerRow = face * 8, .rowsPerImage = face};
        const WGPUExtent3D size{face, face, 6};
        wgpuQueueWriteTexture(queue, &target, texels.data(), texels.size() * sizeof(std::uint16_t), &layout, &size);
        wgpuQueueRelease(queue);
    }
    [[nodiscard]] WGPUTextureView view() const { return view_; }

private:
    WGPUDevice device_;
    WGPUTexture texture_ = nullptr;
    WGPUTextureView view_ = nullptr;
};

// Reads a light back: the prefiltered cube all round at each mip, the SH9.
class Reader {
public:
    explicit Reader(const WGPUDevice device) : device_(device) {
        const WGPUShaderSourceWGSL source{.chain = {.sType = WGPUSType_ShaderSourceWGSL}, .code = text(read_code)};
        const WGPUShaderModuleDescriptor module{.nextInChain = &source.chain};
        const auto shader = wgpuDeviceCreateShaderModule(device, &module);
        const WGPUComputePipelineDescriptor pipeline{.compute = {.module = shader, .entryPoint = text("read")}};
        pipeline_ = wgpuDeviceCreateComputePipeline(device, &pipeline);
        wgpuShaderModuleRelease(shader);
        const WGPUSamplerDescriptor sampler{.lodMaxClamp = 32.0f, .maxAnisotropy = 1};
        sampler_ = wgpuDeviceCreateSampler(device, &sampler);
        const WGPUBufferDescriptor out{.usage = WGPUBufferUsage_Storage | WGPUBufferUsage_CopySrc, .size = read_size};
        const WGPUBufferDescriptor back{.usage = WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst, .size = read_size};
        out_ = wgpuDeviceCreateBuffer(device, &out);
        back_ = wgpuDeviceCreateBuffer(device, &back);
    }
    ~Reader() {
        wgpuBufferRelease(out_);
        wgpuBufferRelease(back_);
        wgpuSamplerRelease(sampler_);
        wgpuComputePipelineRelease(pipeline_);
    }
    Reader(const Reader&) = delete;
    Reader& operator=(const Reader&) = delete;

    [[nodiscard]] std::vector<float> read(const renderer::SkyLight& light) {
        const auto view = light.view();
        const std::array<WGPUBindGroupEntry, 4> entries{{{.binding = 0, .textureView = view.prefiltered},
                                                         {.binding = 1, .sampler = sampler_},
                                                         {.binding = 2, .buffer = view.irradiance, .size = renderer::sky_light_buffer_size},
                                                         {.binding = 3, .buffer = out_, .size = read_size}}};
        const auto layout = wgpuComputePipelineGetBindGroupLayout(pipeline_, 0);
        const WGPUBindGroupDescriptor descriptor{.layout = layout, .entryCount = entries.size(), .entries = entries.data()};
        const auto group = wgpuDeviceCreateBindGroup(device_, &descriptor);
        const auto encoder = wgpuDeviceCreateCommandEncoder(device_, nullptr);
        const auto pass = wgpuCommandEncoderBeginComputePass(encoder, nullptr);
        wgpuComputePassEncoderSetPipeline(pass, pipeline_);
        wgpuComputePassEncoderSetBindGroup(pass, 0, group, 0, nullptr);
        wgpuComputePassEncoderDispatchWorkgroups(pass, 1, 1, 1);
        wgpuComputePassEncoderEnd(pass);
        wgpuComputePassEncoderRelease(pass);
        wgpuCommandEncoderCopyBufferToBuffer(encoder, out_, 0, back_, 0, read_size);
        submit(encoder);
        wgpuBindGroupRelease(group);
        wgpuBindGroupLayoutRelease(layout);
        bool mapped = false;
        const WGPUBufferMapCallbackInfo callback{
            .mode = WGPUCallbackMode_AllowProcessEvents,
            .callback = [](const WGPUMapAsyncStatus status, WGPUStringView, void* data, void*) { *static_cast<bool*>(data) = status == WGPUMapAsyncStatus_Success; },
            .userdata1 = &mapped,
        };
        wgpuBufferMapAsync(back_, WGPUMapMode_Read, 0, read_size, callback);
        for (int i = 0; i < 100 && !mapped; ++i) wgpuDevicePoll(device_, true, nullptr);
        std::vector<float> result;
        if (mapped) {
            const auto* from = static_cast<const float*>(wgpuBufferGetConstMappedRange(back_, 0, read_size));
            result.assign(from, from + read_size / sizeof(float));
            wgpuBufferUnmap(back_);
        }
        return result;
    }

    // One frame's update, submitted.
    void update(renderer::SkyLight& light, const Probe& probe, const renderer::SkyLightInput& input) {
        const auto encoder = wgpuDeviceCreateCommandEncoder(device_, nullptr);
        light.update(encoder, probe.view(), input);
        submit(encoder);
    }

private:
    void submit(const WGPUCommandEncoder encoder) {
        const auto commands = wgpuCommandEncoderFinish(encoder, nullptr);
        const auto queue = wgpuDeviceGetQueue(device_);
        wgpuQueueSubmit(queue, 1, &commands);
        wgpuQueueRelease(queue);
        wgpuCommandBufferRelease(commands);
        wgpuCommandEncoderRelease(encoder);
    }

    WGPUDevice device_;
    WGPUComputePipeline pipeline_ = nullptr;
    WGPUSampler sampler_ = nullptr;
    WGPUBuffer out_ = nullptr, back_ = nullptr;
};

// How many of the numbers differ at all.
[[nodiscard]] std::size_t differ(const std::vector<float>& a, const std::vector<float>& b) {
    if (a.empty() || a.size() != b.size()) return a.size() + b.size() + 1;
    std::size_t count = 0;
    for (std::size_t i = 0; i < a.size(); ++i)
        if (a[i] != b[i]) ++count;
    return count;
}

} // namespace

int main() {
    auto context = renderer::create_headless_wgpu_device();
    if (!context.ok()) {
        std::cout << "no WebGPU device (" << context.error << "): skipped\n";
        return 0;
    }
    if (!renderer::experimental_path_possible()) {
        std::cout << "no experimental path on this device: skipped\n";
        return 0;
    }
    const auto device = context.context.device();
    wgpuDevicePushErrorScope(device, WGPUErrorFilter_Validation);
    {
        Reader reader(device);
        Probe probe(device);
        const renderer::SkyLightInput noon{.to_sun = glm::normalize(glm::vec3{0.3f, 0.8f, 0.2f}), .sun = {0.9f, 0.85f, 0.8f}};
        // What a whole light is of each sky and sun, by a SkyLight's first call.
        const auto whole = [&](const float clouds, const renderer::SkyLightInput& input) {
            probe.paint(clouds);
            renderer::SkyLight fresh(device);
            reader.update(fresh, probe, input);
            return reader.read(fresh);
        };
        auto evening = noon;
        evening.to_sun = glm::normalize(glm::vec3{0.9f, 0.1f, 0.2f});
        evening.sun = {0.9f, 0.5f, 0.2f};
        const auto clear = whole(0.0f, noon);
        const auto cloudy = whole(1.0f, noon);
        const auto cloudy_evening = whole(1.0f, evening);
        check(differ(clear, cloudy) > clear.size() / 4 && differ(cloudy, cloudy_evening) > 100, "the skies tried give different lights");

        renderer::SkyLight light(device);
        check(light.ready(), "the sky's light is made");
        probe.paint(0.0f);
        reader.update(light, probe, noon);
        check(differ(reader.read(light), clear) == 0, "the first call makes the light whole");
        // Whole for the six frames the probe takes to show a change (the sun's
        // first).
        for (int call = 1; call <= 5; ++call) reader.update(light, probe, noon);
        // The clouds change: a round of six calls.
        probe.paint(1.0f);
        for (int call = 1; call <= 5; ++call) reader.update(light, probe, noon);
        check(differ(reader.read(light), cloudy) > 0, "five calls do not make it all");
        reader.update(light, probe, noon);
        const auto after = differ(reader.read(light), cloudy);
        check(after == 0, "six calls make what a whole one makes (" + std::to_string(after) + " numbers differ)");
        // The next rounds keep it.
        for (int call = 0; call < 9; ++call) {
            reader.update(light, probe, noon);
            check(differ(reader.read(light), cloudy) == 0, "the same sky's light stays, call " + std::to_string(call));
        }
        // The sun changes within a round: whole at once.
        reader.update(light, probe, evening);
        check(differ(reader.read(light), cloudy_evening) == 0, "a change of the sun is followed at once");
        for (int call = 0; call < 8; ++call) reader.update(light, probe, evening);
        // A flash on the clouds: each call whole.
        auto flash = evening;
        flash.flashing = true;
        probe.paint(0.0f);
        reader.update(light, probe, flash);
        check(differ(reader.read(light), whole(0.0f, evening)) == 0, "a lightning's flash is followed at once");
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
    std::cout << (failures ? "FAILED" : "the sky's light over its round: ok") << '\n';
    return failures ? 1 : 0;
}
