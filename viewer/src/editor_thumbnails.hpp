#pragma once

// The map editor's thumbnails (docs/editor.md 3.1): the Assets window's
// pictures of models and images, made one at a time on a worker thread
// (assets::model_thumbnail, image_thumbnail) and put on the card for ImGui.
// Only those asked for lately are made; at most `kept` stay.

#include <cstdint>
#include <future>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include <webgpu/webgpu.h>

#include <openrts/core/vfs.hpp>
#include <openrts/editor/host.hpp>
#include <openrts/renderer/webgpu_texture.hpp>

namespace openrts::viewer {

class EditorThumbnails {
public:
    static constexpr std::uint32_t size = 256; // a wide Assets pane shows it sharp
    static constexpr std::size_t kept = 192;   // 48 MB of the card at most

    explicit EditorThumbnails(WGPUDevice device);
    ~EditorThumbnails();
    EditorThumbnails(const EditorThumbnails&) = delete;
    EditorThumbnails& operator=(const EditorThumbnails&) = delete;

    // The picture of a VFS file (a model: .s, .gltf, .glb; an image: .ace,
    // .png, .jpg, .tga, .bmp, .dds), asked for again each frame it is shown.
    [[nodiscard]] editor::Thumbnail get(const std::string& path);
    // Once a frame, with the scene's files: a finished picture onto the
    // card, the next one started. Another VFS (or a reload): all made again.
    void poll(std::shared_ptr<const core::Vfs> vfs);

    // Whether a file's kind has a picture.
    [[nodiscard]] static bool pictured(const std::string& path);

    // A picture the editor made (editor::Bridge::picture): `rgba` empty
    // asks for it (0: not there), with pixels it is put on the card. Those
    // not asked for in two seconds of frames go (poll()); at most `kept_pictures`.
    [[nodiscard]] ImTextureID picture(const std::string& key, std::uint32_t width, std::uint32_t height, const std::vector<std::uint8_t>& rgba);
    static constexpr std::size_t kept_pictures = 160;

private:
    struct Made {
        std::vector<std::uint8_t> pixels; // size x size RGBA8
        std::string png;                  // the same, for MCP
        std::string error;
    };
    struct Entry {
        editor::Thumbnail shown;
        renderer::WgpuTexture texture;
        WGPUTextureView view = nullptr;
        std::uint64_t asked = 0; // the frame it was last asked for
        bool queued = false;
    };
    void drop(Entry& entry);
    static Made make(const core::Vfs& vfs, const std::string& path);
    struct Picture {
        renderer::WgpuTexture texture;
        WGPUTextureView view = nullptr;
        std::uint64_t asked = 0;
    };
    std::map<std::string, Picture> pictures_;

    WGPUDevice device_;
    std::shared_ptr<const core::Vfs> vfs_;
    std::uint64_t generation_ = 0;
    std::map<std::string, Entry> entries_;
    std::future<Made> job_;
    std::string job_path_;
    std::uint64_t frame_ = 0;
};

} // namespace openrts::viewer
