#include <openrts/renderer/frame_generator.hpp>

#ifdef OPENRTS_HAS_WGPU
#include <array>

#include "shader_code.hpp"

namespace openrts::renderer {
namespace {

[[nodiscard]] WGPUStringView wgsl_name(const char* name) {
    return {.data = name, .length = WGPU_STRLEN};
}

struct Params {
    float size[4]; // width, height, 1 / width, 1 / height
};

constexpr WGPUTextureUsage texture_usage =
    WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_TextureBinding;

} // namespace

struct FrameGenerator::Impl {
    WGPUDevice device = nullptr;
    WGPUTextureFormat format = WGPUTextureFormat_Undefined;
    WGPUTexture textures[2] = {nullptr, nullptr};
    WGPUTextureView views[2] = {nullptr, nullptr};
    std::uint32_t width = 0, height = 0;
    int front = 0;
    bool has_previous = false;

    WGPUBindGroupLayout layout = nullptr;
    WGPURenderPipeline generate_pipeline = nullptr;
    WGPURenderPipeline copy_pipeline = nullptr;
    WGPUBuffer params = nullptr;
    WGPUSampler sampler = nullptr;

    ~Impl() {
        release_textures();
        if (sampler) wgpuSamplerRelease(sampler);
        if (params) wgpuBufferRelease(params);
        if (copy_pipeline) wgpuRenderPipelineRelease(copy_pipeline);
        if (generate_pipeline) wgpuRenderPipelineRelease(generate_pipeline);
        if (layout) wgpuBindGroupLayoutRelease(layout);
    }

    void release_textures() {
        for (auto& view : views) {
            if (view) wgpuTextureViewRelease(view);
            view = nullptr;
        }
        for (auto& texture : textures) {
            if (texture) wgpuTextureRelease(texture);
            texture = nullptr;
        }
        width = 0;
        height = 0;
        has_previous = false;
    }

    [[nodiscard]] bool make_textures(const std::uint32_t w, const std::uint32_t h) {
        release_textures();
        const WGPUTextureDescriptor descriptor{
            .usage = texture_usage,
            .dimension = WGPUTextureDimension_2D,
            .size = {w, h, 1},
            .format = format,
            .mipLevelCount = 1,
            .sampleCount = 1,
        };
        for (int i = 0; i < 2; ++i) {
            textures[i] = wgpuDeviceCreateTexture(device, &descriptor);
            if (!textures[i]) return false;
            views[i] = wgpuTextureCreateView(textures[i], nullptr);
            if (!views[i]) return false;
        }
        width = w;
        height = h;
        front = 0;
        return true;
    }

    void draw(WGPUCommandEncoder encoder, WGPURenderPipeline pipeline, WGPUTextureView target) {
        Params values{};
        values.size[0] = static_cast<float>(width);
        values.size[1] = static_cast<float>(height);
        values.size[2] = 1.0f / static_cast<float>(width);
        values.size[3] = 1.0f / static_cast<float>(height);
        const auto queue = wgpuDeviceGetQueue(device);
        wgpuQueueWriteBuffer(queue, params, 0, &values, sizeof values);
        wgpuQueueRelease(queue);

        const std::array<WGPUBindGroupEntry, 5> entries{
            WGPUBindGroupEntry{.binding = 0, .textureView = views[1 - front]},
            WGPUBindGroupEntry{.binding = 1, .textureView = views[front]},
            WGPUBindGroupEntry{.binding = 2, .textureView = motion_view},
            WGPUBindGroupEntry{.binding = 3, .sampler = sampler},
            WGPUBindGroupEntry{.binding = 4, .buffer = params, .size = sizeof(Params)},
        };
        const WGPUBindGroupDescriptor group_descriptor{.layout = layout, .entryCount = entries.size(),
                                                       .entries = entries.data()};
        const auto group = wgpuDeviceCreateBindGroup(device, &group_descriptor);
        const WGPURenderPassColorAttachment colour{.view = target,
                                                   .depthSlice = WGPU_DEPTH_SLICE_UNDEFINED,
                                                   .loadOp = WGPULoadOp_Clear,
                                                   .storeOp = WGPUStoreOp_Store,
                                                   .clearValue = {.r = 0.0, .g = 0.0, .b = 0.0, .a = 1.0}};
        const WGPURenderPassDescriptor descriptor{.colorAttachmentCount = 1, .colorAttachments = &colour};
        const auto pass = wgpuCommandEncoderBeginRenderPass(encoder, &descriptor);
        wgpuRenderPassEncoderSetPipeline(pass, pipeline);
        wgpuRenderPassEncoderSetBindGroup(pass, 0, group, 0, nullptr);
        wgpuRenderPassEncoderDraw(pass, 3, 1, 0, 0);
        wgpuRenderPassEncoderEnd(pass);
        wgpuRenderPassEncoderRelease(pass);
        wgpuBindGroupRelease(group);
    }

    // generate() binds the frame's motion here; copy() leaves it unused.
    WGPUTextureView motion_view = nullptr;
};

FrameGenerator::FrameGenerator(const WGPUDevice device, const WGPUTextureFormat format)
    : impl_(std::make_unique<Impl>()) {
    auto& impl = *impl_;
    impl.device = device;
    impl.format = format;

    std::array<WGPUBindGroupLayoutEntry, 5> entries{};
    entries[0] = {.binding = 0, .visibility = WGPUShaderStage_Fragment};
    entries[0].texture.sampleType = WGPUTextureSampleType_Float;
    entries[0].texture.viewDimension = WGPUTextureViewDimension_2D;
    entries[1] = {.binding = 1, .visibility = WGPUShaderStage_Fragment};
    entries[1].texture.sampleType = WGPUTextureSampleType_Float;
    entries[1].texture.viewDimension = WGPUTextureViewDimension_2D;
    entries[2] = {.binding = 2, .visibility = WGPUShaderStage_Fragment};
    entries[2].texture.sampleType = WGPUTextureSampleType_Float;
    entries[2].texture.viewDimension = WGPUTextureViewDimension_2D;
    entries[3] = {.binding = 3, .visibility = WGPUShaderStage_Fragment};
    entries[3].sampler.type = WGPUSamplerBindingType_Filtering;
    entries[4] = {.binding = 4, .visibility = WGPUShaderStage_Fragment};
    entries[4].buffer.type = WGPUBufferBindingType_Uniform;
    entries[4].buffer.minBindingSize = sizeof(Params);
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

    const WGPUBufferDescriptor buffer{.usage = WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst,
                                      .size = sizeof(Params)};
    impl.params = wgpuDeviceCreateBuffer(device, &buffer);

    const WGPUShaderSourceWGSL source{.chain = {.sType = WGPUSType_ShaderSourceWGSL},
                                      .code = wgsl_name(detail::shader_code("post/frame_generation"))};
    const WGPUShaderModuleDescriptor shader_descriptor{.nextInChain = &source.chain};
    const auto shader = wgpuDeviceCreateShaderModule(device, &shader_descriptor);
    const WGPUPipelineLayoutDescriptor pipeline_layout_descriptor{.bindGroupLayoutCount = 1,
                                                                  .bindGroupLayouts = &impl.layout};
    const auto pipeline_layout = wgpuDeviceCreatePipelineLayout(device, &pipeline_layout_descriptor);
    const WGPUColorTargetState target{.format = format, .writeMask = WGPUColorWriteMask_All};
    const WGPUFragmentState generate_fragment{
        .module = shader, .entryPoint = wgsl_name("fs_main"), .targetCount = 1, .targets = &target};
    const WGPUFragmentState copy_fragment{
        .module = shader, .entryPoint = wgsl_name("fs_copy"), .targetCount = 1, .targets = &target};
    const WGPURenderPipelineDescriptor generate_descriptor{
        .layout = pipeline_layout,
        .vertex = {.module = shader, .entryPoint = wgsl_name("vs_main")},
        .primitive = {.topology = WGPUPrimitiveTopology_TriangleList},
        .multisample = {.count = 1, .mask = ~0u},
        .fragment = &generate_fragment,
    };
    impl.generate_pipeline = wgpuDeviceCreateRenderPipeline(device, &generate_descriptor);
    WGPURenderPipelineDescriptor copy_descriptor = generate_descriptor;
    copy_descriptor.fragment = &copy_fragment;
    impl.copy_pipeline = wgpuDeviceCreateRenderPipeline(device, &copy_descriptor);
    wgpuPipelineLayoutRelease(pipeline_layout);
    wgpuShaderModuleRelease(shader);
}

FrameGenerator::~FrameGenerator() = default;

bool FrameGenerator::ready() const noexcept {
    return impl_->layout && impl_->generate_pipeline && impl_->copy_pipeline && impl_->params && impl_->sampler;
}

bool FrameGenerator::ensure(const std::uint32_t width, const std::uint32_t height) {
    if (!ready() || width == 0 || height == 0) return false;
    if (impl_->textures[0] && impl_->width == width && impl_->height == height) return true;
    impl_->has_previous = false;
    return impl_->make_textures(width, height);
}

WGPUTextureView FrameGenerator::display_view() const noexcept {
    return impl_->views[impl_->front];
}

WGPUTexture FrameGenerator::display_texture() const noexcept {
    return impl_->textures[impl_->front];
}

bool FrameGenerator::has_previous() const noexcept {
    return impl_->has_previous && impl_->views[1 - impl_->front];
}

void FrameGenerator::generate(const WGPUCommandEncoder encoder, const WGPUTextureView motion,
                              const WGPUTextureView target) {
    if (!has_previous() || !encoder || !motion || !target) return;
    impl_->motion_view = motion;
    impl_->draw(encoder, impl_->generate_pipeline, target);
}

void FrameGenerator::copy(const WGPUCommandEncoder encoder, const WGPUTextureView target) {
    if (!ready() || !impl_->views[impl_->front] || !encoder || !target) return;
    impl_->motion_view = impl_->views[impl_->front];
    impl_->draw(encoder, impl_->copy_pipeline, target);
}

void FrameGenerator::finish_frame() {
    if (!impl_->views[impl_->front] || !impl_->views[1 - impl_->front]) return;
    impl_->front = 1 - impl_->front;
    impl_->has_previous = true;
}

void FrameGenerator::reset() {
    impl_->has_previous = false;
}

} // namespace openrts::renderer
#endif
