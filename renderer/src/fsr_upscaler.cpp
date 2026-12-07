#include <openrts/renderer/fsr_upscaler.hpp>

#ifdef OPENRTS_HAS_WGPU
#include <algorithm>
#include <array>
#include <cmath>

#include "shader_code.hpp"

namespace openrts::renderer {
namespace {

[[nodiscard]] WGPUStringView wgsl_name(const char* name) {
    return {.data = name, .length = WGPU_STRLEN};
}

struct Params {
    float input[4];   // width, height, 1 / width, 1 / height
    float output[4];  // width, height, 1 / width, 1 / height
    float tuning[4];  // x: sharpening, yzw spare
};

} // namespace

struct FsrUpscaler::Impl {
    WGPUDevice device = nullptr;
    WGPUTextureFormat format = WGPUTextureFormat_Undefined;
    WGPUBindGroupLayout layout = nullptr;
    WGPURenderPipeline pipeline = nullptr;
    WGPUBuffer params = nullptr;
    WGPUSampler sampler = nullptr;

    ~Impl() {
        if (sampler) wgpuSamplerRelease(sampler);
        if (params) wgpuBufferRelease(params);
        if (pipeline) wgpuRenderPipelineRelease(pipeline);
        if (layout) wgpuBindGroupLayoutRelease(layout);
    }
};

FsrUpscaler::FsrUpscaler(const WGPUDevice device, const WGPUTextureFormat output_format)
    : impl_(std::make_unique<Impl>()) {
    auto& impl = *impl_;
    impl.device = device;
    impl.format = output_format;

    std::array<WGPUBindGroupLayoutEntry, 3> entries{};
    entries[0] = {.binding = 0, .visibility = WGPUShaderStage_Fragment};
    entries[0].texture.sampleType = WGPUTextureSampleType_Float;
    entries[0].texture.viewDimension = WGPUTextureViewDimension_2D;
    entries[1] = {.binding = 1, .visibility = WGPUShaderStage_Fragment};
    entries[1].sampler.type = WGPUSamplerBindingType_Filtering;
    entries[2] = {.binding = 2, .visibility = WGPUShaderStage_Fragment};
    entries[2].buffer.type = WGPUBufferBindingType_Uniform;
    entries[2].buffer.minBindingSize = sizeof(Params);
    const WGPUBindGroupLayoutDescriptor layout_descriptor{.entryCount = entries.size(), .entries = entries.data()};
    impl.layout = wgpuDeviceCreateBindGroupLayout(device, &layout_descriptor);

    WGPUSamplerDescriptor sampler{};
    sampler.addressModeU = WGPUAddressMode_ClampToEdge;
    sampler.addressModeV = WGPUAddressMode_ClampToEdge;
    sampler.addressModeW = WGPUAddressMode_ClampToEdge;
    sampler.magFilter = WGPUFilterMode_Linear;
    sampler.minFilter = WGPUFilterMode_Linear;
    sampler.mipmapFilter = WGPUMipmapFilterMode_Nearest;
    sampler.lodMaxClamp = 1.0f;
    sampler.maxAnisotropy = 1;
    impl.sampler = wgpuDeviceCreateSampler(device, &sampler);

    const WGPUBufferDescriptor buffer{.usage = WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst, .size = sizeof(Params)};
    impl.params = wgpuDeviceCreateBuffer(device, &buffer);

    const WGPUShaderSourceWGSL source{.chain = {.sType = WGPUSType_ShaderSourceWGSL},
                                      .code = wgsl_name(detail::shader_code("post/fsr"))};
    const WGPUShaderModuleDescriptor shader_descriptor{.nextInChain = &source.chain};
    const auto shader = wgpuDeviceCreateShaderModule(device, &shader_descriptor);
    const WGPUPipelineLayoutDescriptor pipeline_layout_descriptor{.bindGroupLayoutCount = 1,
                                                                  .bindGroupLayouts = &impl.layout};
    const auto pipeline_layout = wgpuDeviceCreatePipelineLayout(device, &pipeline_layout_descriptor);
    const WGPUColorTargetState target{.format = output_format, .writeMask = WGPUColorWriteMask_All};
    const WGPUFragmentState fragment{
        .module = shader, .entryPoint = wgsl_name("fs_main"), .targetCount = 1, .targets = &target};
    const WGPURenderPipelineDescriptor descriptor{
        .layout = pipeline_layout,
        .vertex = {.module = shader, .entryPoint = wgsl_name("vs_main")},
        .primitive = {.topology = WGPUPrimitiveTopology_TriangleList},
        .multisample = {.count = 1, .mask = ~0u},
        .fragment = &fragment,
    };
    impl.pipeline = wgpuDeviceCreateRenderPipeline(device, &descriptor);
    wgpuPipelineLayoutRelease(pipeline_layout);
    wgpuShaderModuleRelease(shader);
}

FsrUpscaler::~FsrUpscaler() = default;

bool FsrUpscaler::ready() const noexcept {
    return impl_->pipeline && impl_->layout && impl_->params && impl_->sampler;
}

void FsrUpscaler::upscale(const WGPUCommandEncoder encoder, const WGPUTextureView input,
                          const std::uint32_t input_width, const std::uint32_t input_height,
                          const WGPUTextureView output, const std::uint32_t output_width,
                          const std::uint32_t output_height, const float sharpness) {
    if (!ready() || !encoder || !input || !output || input_width == 0 || input_height == 0 || output_width == 0 ||
        output_height == 0)
        return;

    Params params{};
    params.input[0] = static_cast<float>(input_width);
    params.input[1] = static_cast<float>(input_height);
    params.input[2] = 1.0f / static_cast<float>(input_width);
    params.input[3] = 1.0f / static_cast<float>(input_height);
    params.output[0] = static_cast<float>(output_width);
    params.output[1] = static_cast<float>(output_height);
    params.output[2] = 1.0f / static_cast<float>(output_width);
    params.output[3] = 1.0f / static_cast<float>(output_height);
    params.tuning[0] = std::clamp(sharpness, 0.0f, 1.0f);
    const auto queue = wgpuDeviceGetQueue(impl_->device);
    wgpuQueueWriteBuffer(queue, impl_->params, 0, &params, sizeof params);
    wgpuQueueRelease(queue);

    const std::array<WGPUBindGroupEntry, 3> entries{
        WGPUBindGroupEntry{.binding = 0, .textureView = input},
        WGPUBindGroupEntry{.binding = 1, .sampler = impl_->sampler},
        WGPUBindGroupEntry{.binding = 2, .buffer = impl_->params, .size = sizeof(Params)},
    };
    const WGPUBindGroupDescriptor group_descriptor{.layout = impl_->layout, .entryCount = entries.size(),
                                                   .entries = entries.data()};
    const auto group = wgpuDeviceCreateBindGroup(impl_->device, &group_descriptor);
    const WGPURenderPassColorAttachment colour{.view = output,
                                               .depthSlice = WGPU_DEPTH_SLICE_UNDEFINED,
                                               .loadOp = WGPULoadOp_Clear,
                                               .storeOp = WGPUStoreOp_Store,
                                               .clearValue = {.r = 0.0, .g = 0.0, .b = 0.0, .a = 1.0}};
    const WGPURenderPassDescriptor descriptor{.colorAttachmentCount = 1, .colorAttachments = &colour};
    const auto pass = wgpuCommandEncoderBeginRenderPass(encoder, &descriptor);
    wgpuRenderPassEncoderSetPipeline(pass, impl_->pipeline);
    wgpuRenderPassEncoderSetBindGroup(pass, 0, group, 0, nullptr);
    wgpuRenderPassEncoderDraw(pass, 3, 1, 0, 0);
    wgpuRenderPassEncoderEnd(pass);
    wgpuRenderPassEncoderRelease(pass);
    wgpuBindGroupRelease(group);
}

} // namespace openrts::renderer
#endif
