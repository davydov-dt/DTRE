// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The consist editor's cards of cars (docs/consist-editor.md, "The
// catalogue"): a car's picture from its side, standing as the train's
// picture stands it (consist_look.hpp), made on the processor
// (assets::side_picture) on a loading thread, a few at a time, only for
// the cards asked for lately. A picture made once is kept as a PNG in the
// user's data folder (its name the hash of the car's files as they were,
// those of its folder with them: its textures, its model's .sd; a changed
// file's picture is made again), the folder held under a size: the
// pictures longest unused go first. On the card: those shown lately, at
// most `kept`.

#include <cstdint>
#include <filesystem>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include <webgpu/webgpu.h>

#include <openrts/core/vfs.hpp>
#include <openrts/editor/host.hpp>
#include <openrts/renderer/webgpu_texture.hpp>

namespace openrts::viewer {

class ConsistPictures {
public:
    static constexpr std::uint32_t width = 320, height = 108;
    static constexpr std::size_t kept = 220;                       // 30 MB of the card at most
    static constexpr std::size_t at_once = 2;                      // made at a time
    static constexpr std::uint64_t folder_most = 192ull << 20;     // the folder's size, bytes
    static constexpr std::uint64_t folder_after = 144ull << 20;    // cleaned down to this

    explicit ConsistPictures(WGPUDevice device);
    ~ConsistPictures();
    ConsistPictures(const ConsistPictures&) = delete;
    ConsistPictures& operator=(const ConsistPictures&) = delete;

    // A car's picture, asked for again each frame its card is shown.
    [[nodiscard]] editor::CarPicture get(const std::string& folder, const std::string& name, bool engine);
    // Once a frame, with the scene's files and the folder the pictures are
    // kept in: a finished picture onto the card, the next ones started.
    // Another VFS: all asked for again. The same files published anew (a
    // hot reload, the watcher's look round every few minutes): a picture
    // asked for is looked at again and made anew only when its files changed.
    void poll(std::shared_ptr<const core::Vfs> vfs, const std::filesystem::path& folder);
    // The card's copies let go (the window closed); the files stay.
    void close();
    // The card's memory held, bytes.
    [[nodiscard]] std::uint64_t memory() const noexcept;

    struct Stats {
        std::size_t shown = 0;      // on the card
        std::size_t made = 0;       // drawn anew since the start
        std::size_t from_files = 0; // read from the folder
        std::size_t failed = 0;
        double make_ms = 0.0;       // the drawn ones' time, summed
    };
    [[nodiscard]] Stats stats() const noexcept { return stats_; }

    // A car's picture made now, on this thread (the worker's work; tests).
    struct Made {
        std::vector<std::uint8_t> pixels; // width x height RGBA8; empty: none
        std::string error;
        std::string identity; // what it is drawn from, as those files are now (a hash)
        bool same = false;    // the files are as `held` says: nothing made
        bool from_file = false;
        double ms = 0.0;
    };
    // The folders' stamps (consist_folder_stamp) while the files stand as
    // they were published: the cars of a folder share its stamp.
    struct Folders {
        std::mutex guard;
        std::map<std::string, std::string> stamps; // by the folder's key
    };
    // `held`: the identity of the picture there is already ("" none);
    // `folders`: where the folders' stamps are kept (null: looked at anew).
    [[nodiscard]] static Made make(const core::Vfs& vfs, const std::filesystem::path& folder, const std::string& car_folder, const std::string& name, bool engine,
                                   const std::string& held = {}, Folders* folders = nullptr);
    // The folder cleaned down to folder_after when it is over folder_most:
    // the files longest unused first. The bytes left.
    static std::uint64_t clean(const std::filesystem::path& folder, std::uint64_t most = folder_most, std::uint64_t after = folder_after);

private:
    struct Entry {
        std::string folder, name;
        bool engine = false;
        editor::CarPicture shown;
        renderer::WgpuTexture texture;
        WGPUTextureView view = nullptr;
        std::uint64_t asked = 0; // the frame it was last asked for
        bool queued = false;
        std::string identity;         // Made::identity of what is shown
        std::uint64_t generation = 0; // the files' generation it was made or looked at with
    };
    struct Job {
        std::string key;
        std::uint64_t epoch = 0;
        std::uint64_t generation = 0;
        std::future<Made> made;
    };
    void drop(Entry& entry);
    void drop_retired(bool all);

    WGPUDevice device_;
    std::shared_ptr<const core::Vfs> vfs_;
    std::uint64_t generation_ = 0;
    std::uint64_t epoch_ = 0; // grows when what is being made no longer counts
    std::map<std::string, Entry> entries_;
    std::vector<Job> jobs_;
    std::shared_ptr<Folders> folders_; // of generation_; what is being made holds its own
    // Pictures ImGui was given, dropped since: released two frames on (a
    // frame's windows are drawn after they were built).
    struct Retired {
        renderer::WgpuTexture texture;
        WGPUTextureView view = nullptr;
        std::uint64_t frame = 0;
    };
    std::vector<Retired> retired_;
    std::future<std::uint64_t> cleaning_;
    std::size_t written_ = 0; // files written since the folder was cleaned
    bool cleaned_ = false;
    std::uint64_t frame_ = 0;
    Stats stats_;
};

} // namespace openrts::viewer
