// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "editor_pick.hpp"

#include <openrts/renderer/depth.hpp>

#include <openrts/renderer/webgpu_context.hpp>
#include <webgpu/wgpu.h> // wgpuDevicePoll

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <set>

namespace openrts::viewer {

struct EditorPick::Job {
    float x0{}, y0{}, x1{}, y1{};
    Reply reply;
    // Drawn: its target and the copy.
    WGPUTexture ids = nullptr;
    WGPUTexture depth = nullptr;
    WGPUBuffer readback = nullptr;
    std::uint32_t width = 0, height = 0, row = 0;
    std::vector<std::uint32_t> owners; // the frame's instances' owners
    std::vector<EditorObjectId> objects; // the scene's objects by owner - 1
    enum class State : std::uint8_t { waiting, drawn, mapping, mapped, failed } state = State::waiting;

    ~Job() {
        if (ids) wgpuTextureRelease(ids);
        if (depth) wgpuTextureRelease(depth);
        if (readback) {
            if (state == State::mapped) wgpuBufferUnmap(readback);
            wgpuBufferRelease(readback);
        }
    }
};

EditorPick::EditorPick(const WGPUDevice device) : device_(device) {}

EditorPick::~EditorPick() {
    fail_waiting();
    // Those in flight: waited for, their buffers let go.
    for (int i = 0; i < 100 && std::any_of(flying_.begin(), flying_.end(), [](const auto& j) { return j->state == Job::State::mapping; }); ++i)
        renderer::finish_reads(device_);
    flying_.clear();
}

void EditorPick::ask(const float x0, const float y0, const float x1, const float y1, Reply reply) {
    auto job = std::make_unique<Job>();
    job->x0 = std::clamp((std::min)(x0, x1), 0.0f, 1.0f);
    job->x1 = std::clamp((std::max)(x0, x1), 0.0f, 1.0f);
    job->y0 = std::clamp((std::min)(y0, y1), 0.0f, 1.0f);
    job->y1 = std::clamp((std::max)(y0, y1), 0.0f, 1.0f);
    job->reply = std::move(reply);
    waiting_.push_back(std::move(job));
}

bool EditorPick::wanted() const noexcept {
    return !waiting_.empty();
}

void EditorPick::fail_waiting() {
    for (auto& job : waiting_)
        if (job->reply) job->reply({});
    waiting_.clear();
}

void EditorPick::draw(const WGPUCommandEncoder encoder, renderer::ModelRenderer& renderer, ViewerScene& scene, const glm::mat4& view_projection,
                      const std::uint32_t width, const std::uint32_t height) {
    if (waiting_.empty() || width == 0 || height == 0) return;
    // One a frame: the pass's view-projection is the pick slot's one uniform.
    auto job = std::move(waiting_.front());
    waiting_.pop_front();
    // The rectangle in pixels, the target at most 1024 a side.
    const float pw = (std::max)((job->x1 - job->x0) * static_cast<float>(width), 1.0f);
    const float ph = (std::max)((job->y1 - job->y0) * static_cast<float>(height), 1.0f);
    job->width = static_cast<std::uint32_t>(std::clamp(std::ceil(pw), 1.0f, 1024.0f));
    job->height = static_cast<std::uint32_t>(std::clamp(std::ceil(ph), 1.0f, 1024.0f));
    // The view-projection narrowed to the rectangle (NDC, y up).
    const float nx0 = job->x0 * 2.0f - 1.0f, nx1 = (std::max)(job->x1 * 2.0f - 1.0f, nx0 + 1e-5f);
    const float ny0 = 1.0f - job->y1 * 2.0f, ny1 = (std::max)(1.0f - job->y0 * 2.0f, ny0 + 1e-5f);
    glm::mat4 narrow{1.0f};
    narrow[0][0] = 2.0f / (nx1 - nx0);
    narrow[1][1] = 2.0f / (ny1 - ny0);
    narrow[3][0] = -(nx1 + nx0) / (nx1 - nx0);
    narrow[3][1] = -(ny1 + ny0) / (ny1 - ny0);
    const glm::mat4 picked = narrow * view_projection;

    const WGPUTextureDescriptor id_descriptor{
        .usage = WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_CopySrc,
        .dimension = WGPUTextureDimension_2D,
        .size = {job->width, job->height, 1},
        .format = renderer::pick_format,
        .mipLevelCount = 1,
        .sampleCount = 1,
    };
    job->ids = wgpuDeviceCreateTexture(device_, &id_descriptor);
    const WGPUTextureDescriptor depth_descriptor{
        .usage = WGPUTextureUsage_RenderAttachment,
        .dimension = WGPUTextureDimension_2D,
        .size = {job->width, job->height, 1},
        .format = renderer::depth_format,
        .mipLevelCount = 1,
        .sampleCount = 1,
    };
    job->depth = wgpuDeviceCreateTexture(device_, &depth_descriptor);
    job->row = (job->width * 4u + 255u) / 256u * 256u;
    const WGPUBufferDescriptor buffer_descriptor{.usage = WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst,
                                                 .size = static_cast<std::uint64_t>(job->row) * job->height};
    job->readback = wgpuDeviceCreateBuffer(device_, &buffer_descriptor);
    if (!job->ids || !job->depth || !job->readback) {
        if (job->reply) job->reply({});
        return;
    }
    const auto id_view = wgpuTextureCreateView(job->ids, nullptr);
    const auto depth_view = wgpuTextureCreateView(job->depth, nullptr);
    const WGPURenderPassColorAttachment colour{.view = id_view,
                                               .depthSlice = WGPU_DEPTH_SLICE_UNDEFINED,
                                               .loadOp = WGPULoadOp_Clear,
                                               .storeOp = WGPUStoreOp_Store,
                                               .clearValue = {0.0, 0.0, 0.0, 0.0}};
    const WGPURenderPassDepthStencilAttachment depth{.view = depth_view,
                                                     .depthLoadOp = WGPULoadOp_Clear,
                                                     .depthStoreOp = WGPUStoreOp_Discard,
                                                     .depthClearValue = renderer::depth_clear_value};
    const WGPURenderPassDescriptor descriptor{.colorAttachmentCount = 1, .colorAttachments = &colour, .depthStencilAttachment = &depth};
    const auto pass = wgpuCommandEncoderBeginRenderPass(encoder, &descriptor);
    scene.draw_depth(pass, renderer::ModelRenderer::pick_slot, picked, renderer::DepthPassKind::pick);
    renderer.render_depth(pass, renderer::ModelRenderer::pick_slot, picked, renderer::DepthPassKind::pick);
    wgpuRenderPassEncoderEnd(pass);
    wgpuRenderPassEncoderRelease(pass);
    wgpuTextureViewRelease(id_view);
    wgpuTextureViewRelease(depth_view);
    const WGPUTexelCopyTextureInfo source{.texture = job->ids};
    const WGPUTexelCopyBufferInfo target{.layout = {.bytesPerRow = job->row, .rowsPerImage = job->height}, .buffer = job->readback};
    const WGPUExtent3D size{job->width, job->height, 1};
    wgpuCommandEncoderCopyTextureToBuffer(encoder, &source, &target, &size);
    job->owners = renderer.instance_owners();
    job->objects = scene.editor_object_ids();
    job->state = Job::State::drawn;
    flying_.push_back(std::move(job));
}

void EditorPick::submitted() {
    for (auto& job : flying_) {
        if (job->state != Job::State::drawn) continue;
        job->state = Job::State::mapping;
        const WGPUBufferMapCallbackInfo callback{
            .mode = WGPUCallbackMode_AllowProcessEvents,
            .callback = [](const WGPUMapAsyncStatus status, WGPUStringView, void* data, void*) {
                auto* j = static_cast<Job*>(data);
                j->state = status == WGPUMapAsyncStatus_Success ? Job::State::mapped : Job::State::failed;
            },
            .userdata1 = job.get(),
        };
        wgpuBufferMapAsync(job->readback, WGPUMapMode_Read, 0, static_cast<std::uint64_t>(job->row) * job->height, callback);
    }
}

void EditorPick::poll() {
    if (flying_.empty() || renderer::device_lost()) return;
    wgpuDevicePoll(device_, false, nullptr);
    for (auto it = flying_.begin(); it != flying_.end();) {
        auto& job = **it;
        if (job.state != Job::State::mapped && job.state != Job::State::failed) {
            ++it;
            continue;
        }
        PickAnswer answer;
        if (job.state == Job::State::mapped) {
            answer.done = true;
            const auto* bytes = static_cast<const std::uint8_t*>(renderer::mapped_bytes(job.readback, 0, static_cast<std::size_t>(job.row) * job.height));
            if (bytes) {
                // Each object at its nearest pixel to the centre.
                const float cx = (static_cast<float>(job.width) - 1.0f) * 0.5f, cy = (static_cast<float>(job.height) - 1.0f) * 0.5f;
                std::map<std::uint32_t, float> nearest; // visible index → distance²
                for (std::uint32_t y = 0; y < job.height; ++y) {
                    const auto* line = reinterpret_cast<const std::uint32_t*>(bytes + static_cast<std::size_t>(y) * job.row);
                    for (std::uint32_t x = 0; x < job.width; ++x) {
                        const auto id = line[x];
                        if (id == 0) continue;
                        if (id == renderer::pick_terrain) {
                            answer.ground = true;
                            continue;
                        }
                        const auto instance = id - 1;
                        if (instance >= job.owners.size()) continue;
                        const auto owner = job.owners[instance];
                        if (owner == 0 || owner > job.objects.size()) continue; // a train, a cab: not the world's
                        const float dx = static_cast<float>(x) - cx, dy = static_cast<float>(y) - cy;
                        const float d = dx * dx + dy * dy;
                        auto [at, fresh] = nearest.emplace(owner - 1, d);
                        if (!fresh) at->second = (std::min)(at->second, d);
                    }
                }
                std::vector<std::pair<float, std::uint32_t>> order;
                for (const auto& [index, d] : nearest) order.emplace_back(d, index);
                std::sort(order.begin(), order.end());
                std::set<std::tuple<std::int32_t, std::int32_t, std::uint32_t>> seen;
                for (const auto& [d, index] : order) {
                    const auto& o = job.objects[index];
                    if (seen.insert({o.tile_x, o.tile_z, o.uid}).second) answer.objects.push_back(o);
                }
            }
        }
        auto reply = std::move(job.reply);
        it = flying_.erase(it);
        if (reply) reply(answer);
    }
}

} // namespace openrts::viewer
