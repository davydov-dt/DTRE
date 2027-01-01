// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#ifdef OPENRTS_HAS_WGPU
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <openrts/core/vfs.hpp>
#include <openrts/renderer/model_assets.hpp>
#include <openrts/renderer/model_renderer.hpp>

namespace openrts::renderer {

struct ModelLibraryStats {
    std::size_t models{};
    std::size_t queued_uploads{};
    // Of those, the ones needed to drive (load_rank below first_scenery_rank).
    std::size_t needed_uploads{};
    // The decoded images the queued models carry till they are made (each
    // model its own copy of a texture it shares with others), bytes.
    std::uint64_t waiting_image_bytes{};
    bool reloading = false;
    // Models still to reload (a batch being loaded counts as its models):
    // a night, a season or the textures' size changed.
    std::size_t reloads_left{};
    std::size_t reload_batches{};
    std::size_t reloaded_models{};
    std::size_t reloaded_textures{};
    std::vector<std::string> errors; // of the last reload batch
};

// The models made since the last take (perf models:, docs/profiling.md):
// how many, the time their making took (create_model: buffers, textures,
// the draws' data; on the making threads or the main one), the longest.
struct ModelMakingTimes {
    std::uint64_t made{};
    double ms{};
    double longest_ms{};
    // Of ms (ModelRenderer::MakingSplit).
    double geometry_ms{};
    double textures_ms{};
    double draws_ms{};
    double maps_ms{};
    double labels_ms{};
    double bindings_ms{};
    double texels_ms{};
    double mip_cut_ms{};
};
[[nodiscard]] ModelMakingTimes take_model_making_times() noexcept;

// GPU models by shape path, with hot reload (docs/vfs.md):
//  - notify_changes() takes the VFS change list; every model whose shape,
//    .sd or any texture candidate changed is reloaded on a worker thread;
//  - when the whole batch is ready, changed textures are uploaded once and all
//    affected models are swapped to their new generation in the same frame;
//  - a file that fails to load keeps the previous generation and is reported;
//  - replaced generations go to the renderer's retire queue.
// Models every library still has to reload because the textures' size
// changed (reload_textures), 0: none; the window waits for 0 before it
// makes them smaller again.
[[nodiscard]] std::size_t texture_size_reloads_left() noexcept;

class ModelLibrary {
public:
    ModelLibrary(ModelRenderer& renderer,
                 std::shared_ptr<const core::Vfs> vfs,
                 std::vector<core::VirtualPath> texture_directories = {});
    ~ModelLibrary();
    ModelLibrary(const ModelLibrary&) = delete;
    ModelLibrary& operator=(const ModelLibrary&) = delete;

    // Queues a streamed model for upload.
    void add(StreamedModelAsset&& asset);
    // Lets a model go: retired (its buffers and, once no other model holds
    // them, its textures freed after the frames in flight); one still queued
    // or being made is dropped, a reload batch does not bring it back. An
    // add() of it later loads it again.
    void remove(const core::VirtualPath& shape);
    [[nodiscard]] RenderModel* find(const core::VirtualPath& shape);
    // Added and not in yet: queued, or its model being made (find() is null
    // till then; a model that could not be made is neither).
    [[nodiscard]] bool pending(const core::VirtualPath& shape) const;
    void notify_changes(const std::vector<core::VirtualPath>& changed);
    // Night, season and weather for ESD_Alternative_Texture: every model whose
    // images then come from other subfolders is reloaded on a worker thread
    // (RTS reloads the route's textures when night falls); models loaded
    // under another variant are reloaded when they arrive.
    void set_texture_variant(const TextureVariant& variant);
    // Reloads every model whose path has this extension (".forest" when the
    // forests' clearance changes), on the worker thread.
    void reload_extension(std::string_view extension);
    // Every model reloaded with textures of its own, on the worker thread
    // (texture_size_limit() changed).
    void reload_textures();
    // Reloads of many models (a night, a season, the textures' size) go in
    // batches of at most this many: each batch is read, made and swapped in,
    // its old models let go, before the next is read. All at once, a scene's
    // every texture was in memory twice on the card (the old models kept
    // till the new were made) and once more decoded in the system's memory:
    // a 4 GB card short of memory crashed when its textures were made
    // smaller (testers 2026-12-15).
    static constexpr std::size_t reload_batch_models = 32;
    // Publishes a finished reload batch, starts the next one and takes the
    // streamed models in. With models_made_off_thread() (depth.hpp) a model
    // is made (buffers, textures, bindings) on a task of its own, up to
    // set_making_limit() at once, and taken in when made, however many a
    // frame; else up to `uploads` are made here. Call once per frame on the
    // render thread.
    void update(std::size_t uploads = 1);
    // Models made at once on loading threads (2 by default; more behind the
    // loading screen and in the background).
    void set_making_limit(std::size_t limit) noexcept;
    // Retires every model (scene teardown).
    void clear();
    [[nodiscard]] ModelLibraryStats stats() const;
    // Grow as models come in or are made again (`made`: a RenderModel* found
    // before stays good) and as they leave (`let_go`: one found before may
    // be gone): lists holding the models' pointers know when to look again.
    struct Changes {
        std::uint64_t made{};
        std::uint64_t let_go{};
    };
    [[nodiscard]] Changes changes() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace openrts::renderer
#endif
