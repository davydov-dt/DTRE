// The lamps of a cluster (effects/light_clusters.wgsl, run on the video
// card): a point a lamp's cone reaches has that lamp on its cluster's list
// while the list has room; with less room the lamps it keeps still reach
// their cluster. A station's floodlights on both sides of the tracks, seen
// along them, a headlight and lamps without a cone.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <random>
#include <string>
#include <vector>

#include <glm/geometric.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <openrts/renderer/webgpu_context.hpp>
#include <webgpu/wgpu.h>

#include "../renderer/src/shader_code.hpp"

namespace {

using namespace openrts;

int failures = 0;

void check(const bool condition, const std::string& what) {
    if (!condition) {
        std::cerr << "FAIL: " << what << '\n';
        ++failures;
    }
}

// What the shader reads of common/effects_struct.wgsl.
const char* const header = R"(
struct Effects {
    clusters: vec4<u32>,
    flags: vec4<u32>,
    cluster_params: vec4<f32>,
    screen: vec4<f32>,
    ao: vec4<f32>,
};
)";
struct Settings {
    std::array<std::uint32_t, 4> clusters{16, 9, 24, 64};
    std::array<std::uint32_t, 4> flags{};
    glm::vec4 cluster_params{0.0f};
    glm::vec4 screen{0.0f};
    glm::vec4 ao{0.0f};
};

// As SceneEffects writes them (four vec4 a light, view space).
struct Lamp {
    glm::vec4 sphere;
    glm::vec4 apex{0.0f, 0.0f, 0.0f, -1.0f};
    glm::vec4 axis{0.0f};
    glm::vec4 weight;
};

constexpr float width = 2560.0f, height = 1440.0f, near_plane = 0.1f, far_plane = 12000.0f;

[[nodiscard]] Lamp cone(const glm::vec3& at, const glm::vec3& way, const float reach, const float tangent) {
    const auto axis = glm::normalize(way);
    return {.sphere = glm::vec4{at, reach * std::sqrt(1.0f + tangent * tangent)},
            .apex = glm::vec4{at, reach},
            .axis = glm::vec4{axis, tangent},
            .weight = {0.3f * reach, reach, 1.0f, 0.0f}};
}

[[nodiscard]] bool reaches(const Lamp& lamp, const glm::vec3& point) {
    const glm::vec3 away = point - glm::vec3{lamp.sphere};
    if (lamp.apex.w < 0.0f) return glm::length(away) < lamp.sphere.w;
    const float along = glm::dot(away, glm::vec3{lamp.axis});
    return along > 0.0f && along < lamp.apex.w && glm::dot(away, away) < along * along * (1.0f + lamp.axis.w * lamp.axis.w);
}

[[nodiscard]] WGPUStringView text(const std::string& s) { return {.data = s.data(), .length = s.size()}; }

class Clusters {
public:
    explicit Clusters(const WGPUDevice device) : device_(device) {
        const std::string code = header + std::string(renderer::detail::shader_code("effects/light_clusters"));
        const WGPUShaderSourceWGSL source{.chain = {.sType = WGPUSType_ShaderSourceWGSL}, .code = text(code)};
        const WGPUShaderModuleDescriptor module{.nextInChain = &source.chain};
        const auto shader = wgpuDeviceCreateShaderModule(device, &module);
        const std::string entry = "assign";
        const WGPUComputePipelineDescriptor pipeline{.compute = {.module = shader, .entryPoint = text(entry)}};
        pipeline_ = wgpuDeviceCreateComputePipeline(device, &pipeline);
        wgpuShaderModuleRelease(shader);
    }
    ~Clusters() { wgpuComputePipelineRelease(pipeline_); }
    Clusters(const Clusters&) = delete;
    Clusters& operator=(const Clusters&) = delete;

    // The lamps of each cluster.
    [[nodiscard]] std::vector<std::vector<std::uint32_t>> assign(const Settings& settings, const std::vector<Lamp>& lamps) const {
        const std::uint32_t total = settings.clusters[0] * settings.clusters[1] * settings.clusters[2];
        const std::uint64_t counts_size = std::uint64_t{total} * 4, lists_size = counts_size * settings.clusters[3];
        const auto uniform = buffer(sizeof(Settings), WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst);
        const auto spheres = buffer(lamps.size() * sizeof(Lamp), WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst);
        const auto counts = buffer(counts_size, WGPUBufferUsage_Storage | WGPUBufferUsage_CopySrc);
        const auto lists = buffer(lists_size, WGPUBufferUsage_Storage | WGPUBufferUsage_CopySrc);
        const auto back = buffer(counts_size + lists_size, WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst);
        const auto queue = wgpuDeviceGetQueue(device_);
        wgpuQueueWriteBuffer(queue, uniform, 0, &settings, sizeof(Settings));
        wgpuQueueWriteBuffer(queue, spheres, 0, lamps.data(), lamps.size() * sizeof(Lamp));
        const std::array<WGPUBindGroupEntry, 4> entries{{{.binding = 0, .buffer = uniform, .size = sizeof(Settings)},
                                                         {.binding = 1, .buffer = spheres, .size = lamps.size() * sizeof(Lamp)},
                                                         {.binding = 2, .buffer = counts, .size = counts_size},
                                                         {.binding = 3, .buffer = lists, .size = lists_size}}};
        const auto layout = wgpuComputePipelineGetBindGroupLayout(pipeline_, 0);
        const WGPUBindGroupDescriptor descriptor{.layout = layout, .entryCount = entries.size(), .entries = entries.data()};
        const auto group = wgpuDeviceCreateBindGroup(device_, &descriptor);
        const auto encoder = wgpuDeviceCreateCommandEncoder(device_, nullptr);
        const auto pass = wgpuCommandEncoderBeginComputePass(encoder, nullptr);
        wgpuComputePassEncoderSetPipeline(pass, pipeline_);
        wgpuComputePassEncoderSetBindGroup(pass, 0, group, 0, nullptr);
        wgpuComputePassEncoderDispatchWorkgroups(pass, (total + 63) / 64, 1, 1);
        wgpuComputePassEncoderEnd(pass);
        wgpuComputePassEncoderRelease(pass);
        wgpuCommandEncoderCopyBufferToBuffer(encoder, counts, 0, back, 0, counts_size);
        wgpuCommandEncoderCopyBufferToBuffer(encoder, lists, 0, back, counts_size, lists_size);
        const auto commands = wgpuCommandEncoderFinish(encoder, nullptr);
        wgpuQueueSubmit(queue, 1, &commands);
        wgpuCommandBufferRelease(commands);
        wgpuCommandEncoderRelease(encoder);
        wgpuQueueRelease(queue);
        wgpuBindGroupRelease(group);
        wgpuBindGroupLayoutRelease(layout);
        bool mapped = false;
        const WGPUBufferMapCallbackInfo callback{
            .mode = WGPUCallbackMode_AllowProcessEvents,
            .callback = [](const WGPUMapAsyncStatus status, WGPUStringView, void* data, void*) { *static_cast<bool*>(data) = status == WGPUMapAsyncStatus_Success; },
            .userdata1 = &mapped,
        };
        wgpuBufferMapAsync(back, WGPUMapMode_Read, 0, counts_size + lists_size, callback);
        for (int i = 0; i < 100 && !mapped; ++i) wgpuDevicePoll(device_, true, nullptr);
        std::vector<std::vector<std::uint32_t>> result;
        if (mapped) {
            const auto* from = static_cast<const std::uint32_t*>(wgpuBufferGetConstMappedRange(back, 0, counts_size + lists_size));
            result.resize(total);
            for (std::uint32_t c = 0; c < total; ++c) {
                const auto* list = from + total + std::size_t{c} * settings.clusters[3];
                result[c].assign(list, list + (std::min)(from[c], settings.clusters[3]));
            }
            wgpuBufferUnmap(back);
        }
        for (const auto b : {uniform, spheres, counts, lists, back}) wgpuBufferRelease(b);
        return result;
    }

private:
    [[nodiscard]] WGPUBuffer buffer(const std::uint64_t size, const WGPUBufferUsage usage) const {
        const WGPUBufferDescriptor descriptor{.usage = usage, .size = size};
        return wgpuDeviceCreateBuffer(device_, &descriptor);
    }

    WGPUDevice device_;
    WGPUComputePipeline pipeline_ = nullptr;
};

} // namespace

int main() {
    auto context = renderer::create_headless_wgpu_device();
    if (!context.ok()) {
        std::cout << "no WebGPU device (" << context.error << "): skipped\n";
        return 0;
    }
    const auto device = context.context.device();
    wgpuDevicePushErrorScope(device, WGPUErrorFilter_Validation);
    {
        Settings settings;
        const float scale = 24.0f / std::log(far_plane / near_plane);
        settings.cluster_params = {std::ceil(width / 16.0f), std::ceil(height / 9.0f), scale, -scale * std::log(near_plane)};
        settings.screen = {width, height, 1.0f / width, 1.0f / height};
        const float tangent = std::tan(0.5f * 1.05f);
        settings.ao = {0.0f, 0.0f, tangent, width / height};

        // View space: x right, y up, the eye looks along -z, 4 m over the ground.
        std::vector<Lamp> lamps;
        for (int i = 0; i < 26; ++i) {
            const float z = -15.0f - 22.0f * static_cast<float>(i);
            lamps.push_back(cone({-14.0f, 8.0f, z}, {0.35f, -1.0f, 0.1f}, 24.0f, 1.1f));
            lamps.push_back(cone({17.0f, 21.0f, z - 9.0f}, {-0.6f, -1.0f, -0.2f}, 60.0f, 0.5f));
        }
        lamps.push_back(cone({1.0f, -1.0f, -40.0f}, {0.0f, -0.03f, 1.0f}, 300.0f, 0.12f)); // a headlight coming
        lamps.push_back(cone({0.0f, 1.0f, 2.0f}, {0.05f, -0.05f, -1.0f}, 250.0f, 0.25f)); // one's own
        for (int i = 0; i < 6; ++i)
            lamps.push_back({.sphere = {-4.0f + 3.0f * static_cast<float>(i), 1.0f, -8.0f - 30.0f * static_cast<float>(i), 9.0f}, .weight = {3.0f, 9.0f, 1.0f, 0.0f}});
        settings.flags[3] = static_cast<std::uint32_t>(lamps.size());
        check(lamps.size() <= 64, "the lamps tried fit one list");

        const Clusters clusters(device);
        const auto lists = clusters.assign(settings, lamps);
        check(!lists.empty(), "the lists read back");
        const auto cluster_of = [&](const glm::vec3& p, const float px, const float py) {
            const float depth = (std::max)(-p.z, near_plane);
            const auto slice = static_cast<std::uint32_t>(std::clamp(std::log(depth) * settings.cluster_params.z + settings.cluster_params.w, 0.0f, 23.0f));
            const auto x = (std::min)(static_cast<std::uint32_t>(px / settings.cluster_params.x), 15u);
            const auto y = (std::min)(static_cast<std::uint32_t>(py / settings.cluster_params.y), 8u);
            return (slice * 9u + y) * 16u + x;
        };
        // Points all over the view, as deep as the lamps go.
        std::mt19937 random{20261225u};
        std::uniform_real_distribution<float> unit{0.0f, 1.0f};
        std::uint64_t of_use = 0, lost = 0, listed = 0, points = 0;
        const auto point_at = [&](float& px, float& py) {
            px = unit(random) * width;
            py = unit(random) * height;
            const float depth = 1.0f * std::pow(620.0f, unit(random));
            return glm::vec3{(2.0f * px / width - 1.0f) * tangent * (width / height) * depth, (1.0f - 2.0f * py / height) * tangent * depth, -depth};
        };
        for (int i = 0; !lists.empty() && i < 400000; ++i) {
            float px = 0.0f, py = 0.0f;
            const auto p = point_at(px, py);
            const auto& list = lists[cluster_of(p, px, py)];
            ++points;
            listed += list.size();
            for (std::uint32_t l = 0; l < lamps.size(); ++l) {
                if (!reaches(lamps[l], p)) continue;
                ++of_use;
                if (std::find(list.begin(), list.end(), l) == list.end()) ++lost;
            }
        }
        check(of_use > 100000, "lit points tried: " + std::to_string(of_use));
        check(lost == 0, std::to_string(lost) + " of " + std::to_string(of_use) + " times a lamp reaching a point is not on its list");
        const double mean = points ? static_cast<double>(listed) / static_cast<double>(points) : 0.0;
        std::cout << "a point's list: " << mean << " lamps, " << static_cast<double>(of_use) / static_cast<double>((std::max)(points, std::uint64_t{1})) << " of them reach it\n";

        // Room for 8 (the low preset): as many as fit, no lamp twice, each one
        // of the whole list's.
        settings.clusters[3] = 8;
        const auto few = clusters.assign(settings, lamps);
        check(few.size() == lists.size(), "the short lists read back");
        std::size_t wrong = 0;
        for (std::size_t c = 0; c < few.size() && c < lists.size(); ++c) {
            bool right = few[c].size() == (std::min)(lists[c].size(), std::size_t{8});
            for (std::size_t k = 0; k < few[c].size(); ++k) right = right && k < lists[c].size() && few[c][k] == lists[c][k];
            if (!right) ++wrong;
        }
        check(wrong == 0, std::to_string(wrong) + " short lists are not the brightest of the whole ones");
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
    std::cout << (failures ? "FAILED" : "the lamps of a cluster: ok") << '\n';
    return failures ? 1 : 0;
}
