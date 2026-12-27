// Lights drawn with a texture that gives no light (paint_texture,
// glow_sprites.hpp): black letters among the lights added stay black letters
// on what is lit behind them, near and far, over a lit strip whichever
// texture came first, and out of the bloom; a lamp is drawn as ever.
#include <algorithm>
#include <array>
#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/packing.hpp>
#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>

#include <openrts/renderer/depth.hpp>
#include <openrts/renderer/glow_sprites.hpp>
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

constexpr std::uint32_t texture_size = 64, width = 256, height = 128;
constexpr float background = 0.25f;

using Pixels = std::vector<std::uint8_t>;

template <typename Texel>
[[nodiscard]] Pixels picture(const Texel& texel) {
    Pixels pixels;
    for (std::uint32_t y = 0; y < texture_size; ++y)
        for (std::uint32_t x = 0; x < texture_size; ++x)
            for (const std::uint8_t channel : texel(x, y)) pixels.push_back(channel);
    return pixels;
}
using Rgba = std::array<std::uint8_t, 4>;

// A letter as content paints it: black strokes, clear white round them.
[[nodiscard]] Pixels letter() {
    return picture([](const std::uint32_t x, const std::uint32_t y) {
        const bool stroke = y > 7 && y < 56 && (x / 8) % 2 == 1;
        return stroke ? Rgba{0, 0, 0, 255} : Rgba{255, 255, 255, 0};
    });
}
// The darkest lamps of the content: a faint grey light, 0.2 of full brightness.
[[nodiscard]] Pixels dim_lamp() {
    return picture([](std::uint32_t, std::uint32_t) { return Rgba{52, 48, 40, 90}; });
}
// A lens: a bright core in a dark opaque housing.
[[nodiscard]] Pixels lens() {
    return picture([](const std::uint32_t x, const std::uint32_t y) {
        const float dx = static_cast<float>(x) - 31.5f, dy = static_cast<float>(y) - 31.5f;
        return dx * dx + dy * dy < 400.0f ? Rgba{255, 90, 40, 255} : Rgba{20, 6, 6, 255};
    });
}

[[nodiscard]] renderer::Rgba8ImageView view_of(const Pixels& pixels) {
    return {.width = texture_size, .height = texture_size, .pixels = &pixels};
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
            return wgpuDeviceCreateTexture(device_, &descriptor);
        };
        frame_ = texture(renderer::hdr_format, WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_CopySrc);
        depth_ = texture(renderer::depth_format, WGPUTextureUsage_RenderAttachment);
        frame_view_ = wgpuTextureCreateView(frame_, nullptr);
        depth_view_ = wgpuTextureCreateView(depth_, nullptr);
        const WGPUBufferDescriptor buffer{.usage = WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst, .size = row * height};
        readback_ = wgpuDeviceCreateBuffer(device_, &buffer);
    }
    ~Stage() {
        wgpuTextureViewRelease(frame_view_);
        wgpuTextureViewRelease(depth_view_);
        wgpuTextureRelease(frame_);
        wgpuTextureRelease(depth_);
        wgpuBufferRelease(readback_);
    }
    Stage(const Stage&) = delete;
    Stage& operator=(const Stage&) = delete;

    // The frame's green, the sprites over an even background (the bloom's
    // source over black).
    [[nodiscard]] std::vector<float> draw(renderer::GlowSpriteRenderer& glows, std::vector<renderer::GlowSprite> sprites,
                                          const renderer::GlowBlend blend, const bool bloom = false) {
        const auto view = glm::lookAtRH(glm::vec3{0.0f, 0.0f, 5.0f}, glm::vec3{0.0f}, glm::vec3{0.0f, 1.0f, 0.0f});
        const auto projection = renderer::reversed_z_perspective(0.6f, static_cast<float>(width) / static_cast<float>(height), 0.1f, 1000.0f);
        glows.set_sprites(std::move(sprites));
        const double base = bloom ? 0.0 : background;
        const auto encoder = wgpuDeviceCreateCommandEncoder(device_, nullptr);
        const WGPURenderPassColorAttachment colour{.view = frame_view_,
                                                   .depthSlice = WGPU_DEPTH_SLICE_UNDEFINED,
                                                   .loadOp = WGPULoadOp_Clear,
                                                   .storeOp = WGPUStoreOp_Store,
                                                   .clearValue = {base, base, base, 1.0}};
        const WGPURenderPassDepthStencilAttachment depth{.view = depth_view_,
                                                         .depthLoadOp = WGPULoadOp_Clear,
                                                         .depthStoreOp = WGPUStoreOp_Discard,
                                                         .depthClearValue = renderer::depth_clear_value};
        const WGPURenderPassDescriptor descriptor{.colorAttachmentCount = 1, .colorAttachments = &colour, .depthStencilAttachment = &depth};
        const auto pass = wgpuCommandEncoderBeginRenderPass(encoder, &descriptor);
        if (bloom)
            glows.render_bloom(pass, projection, view, static_cast<float>(height));
        else
            glows.render(pass, projection, view, static_cast<float>(height), blend);
        wgpuRenderPassEncoderEnd(pass);
        wgpuRenderPassEncoderRelease(pass);
        const WGPUTexelCopyTextureInfo source{.texture = frame_};
        const WGPUTexelCopyBufferInfo target{.layout = {.bytesPerRow = row, .rowsPerImage = height}, .buffer = readback_};
        const WGPUExtent3D size{width, height, 1};
        wgpuCommandEncoderCopyTextureToBuffer(encoder, &source, &target, &size);
        const auto commands = wgpuCommandEncoderFinish(encoder, nullptr);
        const auto queue = wgpuDeviceGetQueue(device_);
        wgpuQueueSubmit(queue, 1, &commands);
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
        std::vector<float> green;
        if (mapped) {
            const auto* bytes = static_cast<const std::uint8_t*>(wgpuBufferGetConstMappedRange(readback_, 0, row * height));
            for (std::uint32_t y = 0; y < height; ++y) {
                const auto* line = reinterpret_cast<const std::uint16_t*>(bytes + static_cast<std::size_t>(y) * row);
                for (std::uint32_t x = 0; x < width; ++x) green.push_back(glm::unpackHalf1x16(line[x * 4 + 1]));
            }
            wgpuBufferUnmap(readback_);
        }
        check(green.size() == static_cast<std::size_t>(width) * height, "the frame read back");
        green.resize(static_cast<std::size_t>(width) * height, -1.0f);
        return green;
    }

private:
    static constexpr std::uint32_t row = width * 8;
    static_assert(row % 256 == 0);
    WGPUDevice device_ = nullptr;
    WGPUTexture frame_ = nullptr, depth_ = nullptr;
    WGPUTextureView frame_view_ = nullptr, depth_view_ = nullptr;
    WGPUBuffer readback_ = nullptr;
};

[[nodiscard]] renderer::GlowSprite sprite(const std::uint32_t texture, const float x, const float radius) {
    renderer::GlowSprite s;
    s.position = {x, 0.0f, 0.0f};
    s.radius = radius;
    s.colour = 0xFF00FF2Bu; // the board's own light colour, a green
    s.texture = texture;
    return s;
}

} // namespace

int main() {
    const auto letter_pixels = letter(), dim_pixels = dim_lamp(), lens_pixels = lens();
    const Pixels clear(static_cast<std::size_t>(texture_size) * texture_size * 4, 0);
    check(renderer::paint_texture(view_of(letter_pixels)), "black letters are paint");
    check(!renderer::paint_texture(view_of(dim_pixels)), "the content's dimmest lamp is a lamp");
    check(!renderer::paint_texture(view_of(lens_pixels)), "a lens in a dark housing is a lamp");
    check(!renderer::paint_texture(view_of(clear)), "a wholly clear texture is not paint");
    check(!renderer::paint_texture({}), "no pixels: not paint");

    auto context = renderer::create_headless_wgpu_device();
    if (!context.ok()) {
        std::cout << "no WebGPU device (" << context.error << "): the drawing skipped\n";
        return failures == 0 ? 0 : 1;
    }
    const auto device = context.context.device();
    renderer::render_sample_count() = 1;
    renderer::scene_hdr() = true;
    Stage stage(device);
    wgpuDevicePushErrorScope(device, WGPUErrorFilter_Validation);
    for (const auto encoding : {renderer::FrameEncoding::linear, renderer::FrameEncoding::gamma}) {
        renderer::frame_encoding() = encoding;
        const std::string what = encoding == renderer::FrameEncoding::linear ? " (linear frame)" : " (gamma frame)";
        renderer::GlowSpriteRenderer glows(device, renderer::hdr_format);
        check(glows.ready(), "the sprites' renderer" + what);
        glows.set_size_factor(1.0f);
        // The letter's texture first, the strip behind it second, as a train
        // that lights the board's letters before its lamp asks for them.
        const auto letter_id = glows.add_texture(view_of(letter_pixels), true);
        const Pixels white(static_cast<std::size_t>(texture_size) * texture_size * 4, 128);
        const auto strip_id = glows.add_texture(view_of(white), true);
        const auto lens_id = glows.add_texture(view_of(lens_pixels), true);
        const auto lens_plain = glows.add_texture(view_of(lens_pixels));
        const auto dim_id = glows.add_texture(view_of(dim_pixels), true);
        const auto dim_plain = glows.add_texture(view_of(dim_pixels));
        const auto added = renderer::GlowBlend::added;
        const auto darkest = [](const std::vector<float>& frame) { return *std::min_element(frame.begin(), frame.end()); };
        const auto brightest = [](const std::vector<float>& frame) { return *std::max_element(frame.begin(), frame.end()); };

        const auto close = stage.draw(glows, {sprite(letter_id, 0.0f, 0.8f)}, added);
        check(darkest(close) < 0.02f, "a letter near is black" + what + ": " + std::to_string(darkest(close)));
        check(brightest(close) < background + 0.005f, "no light rim round it" + what + ": " + std::to_string(brightest(close)));
        // Far, a few pixels wide: its strokes (half its area) average with
        // the background, none of the clear white comes through.
        const auto distant = stage.draw(glows, {sprite(letter_id, 0.0f, 0.08f)}, added);
        check(darkest(distant) < background * 0.75f, "a letter far off darkens" + what + ": " + std::to_string(darkest(distant)));
        check(brightest(distant) < background + 0.005f, "no light rim far off" + what + ": " + std::to_string(brightest(distant)));

        const auto strip = stage.draw(glows, {sprite(strip_id, 0.0f, 1.0f)}, added);
        check(brightest(strip) > background + 0.02f, "the strip gives light" + what);
        for (const bool letter_first : {true, false}) {
            std::vector<renderer::GlowSprite> board{sprite(letter_id, 0.0f, 0.8f), sprite(strip_id, 0.0f, 1.0f)};
            if (!letter_first) std::swap(board[0], board[1]);
            const auto lit = stage.draw(glows, board, added);
            check(darkest(lit) < 0.02f, "the letter over its lit strip, " + std::string(letter_first ? "letter" : "strip") + " first" + what);
        }

        // Lamps: as they were drawn before paint was told apart.
        const auto marked = stage.draw(glows, {sprite(lens_id, -0.8f, 0.5f), sprite(dim_id, 0.8f, 0.5f)}, added);
        const auto plain = stage.draw(glows, {sprite(lens_plain, -0.8f, 0.5f), sprite(dim_plain, 0.8f, 0.5f)}, added);
        check(marked == plain, "lamps are added as ever" + what);
        check(darkest(marked) >= background - 0.001f && brightest(marked) > background + 0.05f, "a lamp only adds light" + what);

        const auto bloom_letter = stage.draw(glows, {sprite(letter_id, 0.0f, 0.8f)}, added, true);
        check(brightest(bloom_letter) == 0.0f, "a letter does not bloom" + what);
        const auto bloom_board = stage.draw(glows, {sprite(letter_id, -0.8f, 0.5f), sprite(lens_id, 0.8f, 0.5f)}, added, true);
        check(brightest(bloom_board) > 0.05f, "the lamp beside it does" + what);

        // RTS's way: every light laid over by its alpha, the letter black too.
        const auto over = stage.draw(glows, {sprite(letter_id, 0.0f, 0.8f), sprite(strip_id, 0.0f, 1.0f)}, renderer::GlowBlend::over);
        check(darkest(over) < 0.02f, "RTS's way: the letter over its strip" + what);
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
    if (failures == 0) std::cout << "glow paint: ok\n";
    return failures == 0 ? 0 : 1;
}
