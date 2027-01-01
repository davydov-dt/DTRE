// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/renderer/model_library.hpp>

#include <openrts/core/load_budget.hpp>

#include <openrts/renderer/bc7.hpp>
#include <openrts/renderer/depth.hpp>
#include <openrts/renderer/video_memory.hpp>
#include <openrts/ui/text.hpp>

#ifdef OPENRTS_HAS_WGPU
#include <algorithm>
#include <atomic>
#include <chrono>
#include <deque>
#include <future>
#include <iostream>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace openrts::renderer {
namespace {

struct MakingTimes {
    std::mutex mutex;
    ModelMakingTimes times;
};
MakingTimes& making_times() {
    static MakingTimes times;
    return times;
}
// create_model timed (take_model_making_times).
RenderModel make_timed(ModelRenderer& renderer, StreamedModelAsset asset) {
    const auto start = std::chrono::steady_clock::now();
    auto model = renderer.create_model(std::move(asset));
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    auto& times = making_times();
    const std::scoped_lock lock(times.mutex);
    ++times.times.made;
    times.times.ms += ms;
    times.times.longest_ms = (std::max)(times.times.longest_ms, ms);
    const auto split = ModelRenderer::last_making_split();
    times.times.geometry_ms += split.geometry_ms;
    times.times.textures_ms += split.textures_ms;
    times.times.draws_ms += split.draws_ms;
    times.times.maps_ms += split.maps_ms;
    times.times.labels_ms += split.labels_ms;
    times.times.bindings_ms += split.bindings_ms;
    times.times.texels_ms += split.texels_ms;
    times.times.mip_cut_ms += split.mip_cut_ms;
    return model;
}

// What is wrong with a model's files; empty: nothing.
std::string fault_of(const StreamedModelAsset& asset) {
    if (asset.ok()) return {};
    return asset.error.empty() ? asset.model.error : asset.error;
}

// A model made again on the loading thread, to take the loaded one's place.
struct MadeAgain {
    core::VirtualPath source;
    std::string fault; // fault_of its asset
    RenderModel model; // none: it could not be made
};

struct ReloadBatch {
    std::vector<StreamedModelAsset> assets; // to be made by apply()
    std::vector<MadeAgain> made;
    std::unordered_set<std::string> changed_keys;
};

// texture_size_reloads_left(): the models left to reload for a size change.
std::atomic<std::size_t> size_reloads_left{0};

// The decoded images a model loaded and not yet made carries, bytes: every
// texture's RGBA8 levels and the blocks kept beside them.
std::uint64_t image_bytes(const StreamedModelAsset& asset) {
    std::uint64_t bytes = 0;
    const auto add = [&](const StreamedTextureAsset& texture) {
        if (!texture.image) return;
        const auto& image = *texture.image;
        bytes += image.pixels.size();
        for (const auto& level : image.mips) bytes += level.size();
        for (const auto& level : image.bc1) bytes += level.size();
        for (const auto& level : image.blocks) bytes += level.size();
    };
    for (const auto& texture : asset.textures) add(texture);
    for (const auto& night : asset.night) add(night.texture);
    return bytes;
}

// A streamed model being made on a loading thread (its buffers, textures
// and bindings: ModelRenderer::create_model is thread-safe).
struct Making {
    std::string key;
    core::VirtualPath source;
    std::vector<std::string> dependencies;
    bool stale = false; // a file of it changed meanwhile: dropped, reloaded
    std::uint64_t bytes = 0; // image_bytes of its asset, till made
    int rank = 0;            // its load_rank
    std::future<RenderModel> model;
};

// Without models_made_off_thread() (OpenGL): a model's textures encoded on a
// loading thread (ModelRenderer::prepare_textures), then made on the render
// thread. The encoding was the slow half there: half a second a model on an
// old processor, the frame standing still meanwhile (the FX's OpenGL run,
// 2026-12-15).
struct Preparing {
    std::string key;
    bool stale = false;
    std::uint64_t bytes = 0;
    int rank = 0; // its load_rank
    std::future<StreamedModelAsset> asset;
};
struct Prepared {
    std::uint64_t bytes = 0;
    StreamedModelAsset asset;
};

} // namespace

struct ModelLibrary::Impl {
    ModelRenderer& renderer;
    std::shared_ptr<const core::Vfs> vfs;
    std::vector<core::VirtualPath> texture_directories;
    // ModelRenderer::experimental_resources() as last seen: when it turns on,
    // the models made without the experimental path's data are made again;
    // one made without it after that (in flight then) is too.
    bool experimental_seen = false;
    // ModelRenderer::editor_resources() as last seen: the same for the
    // meshes the inspector and the editor choose by.
    bool editor_seen = false;
    ModelLibrary::Changes changes; // changes()

    std::unordered_map<std::string, RenderModel> models;                         // shape key -> model
    std::unordered_map<std::string, std::unordered_set<std::string>> dependents; // file key -> shape keys
    std::deque<StreamedModelAsset> uploads;
    std::vector<Making> making;                 // models_made_off_thread()
    std::vector<Preparing> preparing;           // without it: textures being encoded
    std::deque<Prepared> prepared;              // ... and encoded, to make on this thread
    std::uint64_t waiting_bytes = 0;            // image_bytes of uploads and making
    std::unordered_set<std::string> making_keys;
    std::unordered_set<std::string> removed; // let go (remove): not taken back in by a reload
    std::size_t making_limit = 2;
    std::vector<core::VirtualPath> pending_changes;
    TextureVariant variant;
    std::vector<core::VirtualPath> variant_reloads; // shapes whose texture folders changed
    std::unordered_set<std::string> cab_views;       // keys of the shapes added as cab_view, for their reloads
    std::size_t size_reloads = 0; // of variant_reloads and the batch, for a size change
    std::size_t batch_models = 0; // in the batch being loaded
    std::future<ReloadBatch> job;
    ModelLibraryStats statistics;

    Impl(ModelRenderer& r, std::shared_ptr<const core::Vfs> v, std::vector<core::VirtualPath> directories)
        : renderer(r), vfs(std::move(v)), texture_directories(std::move(directories)), experimental_seen(r.experimental_resources()), editor_seen(r.editor_resources()) {}

    ~Impl() {
        size_reloads_left -= std::exchange(size_reloads, std::size_t{0});
        if (job.valid()) job.wait();
        for (auto& each : making)
            if (each.model.valid()) each.model.wait();
        for (auto& each : preparing)
            if (each.asset.valid()) each.asset.wait();
    }

    void index(const RenderModel& model) {
        for (const auto& key : model.dependency_keys()) dependents[key].insert(model.source().key());
    }

    // A model made before the experimental path was chosen (made while it
    // was), taken in after: made again with its data.
    void want_experimental(const RenderModel& model) {
        if ((experimental_seen && !model.made_for_experimental()) || (editor_seen && !model.made_for_editor()))
            variant_reloads.push_back(model.source());
    }
    // The models made without data now wanted (lacking(model)), each queued
    // once however many kinds it lacks (one reload makes them all).
    template <class Lacking>
    std::size_t reload_lacking(const Lacking& lacking) {
        std::unordered_set<std::string> queued;
        for (const auto& path : variant_reloads) queued.insert(path.key());
        std::size_t count = 0;
        for (const auto& [key, model] : models) {
            if (!lacking(model) || !queued.insert(key).second) continue;
            variant_reloads.push_back(model.source());
            ++count;
        }
        return count;
    }

    void unindex(const RenderModel& model) {
        for (const auto& key : model.dependency_keys()) {
            const auto it = dependents.find(key);
            if (it == dependents.end()) continue;
            it->second.erase(model.source().key());
            if (it->second.empty()) dependents.erase(it);
        }
    }

    void start_batch() {
        std::unordered_set<std::string> changed;
        for (const auto& path : pending_changes) changed.insert(path.key());
        pending_changes.clear();

        std::vector<core::VirtualPath> affected;
        std::unordered_set<std::string> seen;
        const auto affect = [&](const core::VirtualPath& shape) {
            if (seen.insert(shape.key()).second) affected.push_back(shape);
        };
        // At most reload_batch_models of the reloads in a batch: the rest
        // wait for the next (after this one is swapped in, its old models
        // let go).
        auto rest = variant_reloads.begin();
        for (std::size_t taken = 0; rest != variant_reloads.end() && taken < reload_batch_models; ++rest) {
            if (removed.contains(rest->key()) || seen.contains(rest->key())) continue;
            affect(*rest);
            ++taken;
        }
        variant_reloads.erase(variant_reloads.begin(), rest);
        for (const auto& key : changed) {
            if (const auto it = models.find(key); it != models.end()) affect(it->second.source());
            if (const auto it = dependents.find(key); it != dependents.end()) {
                for (const auto& shape : it->second) {
                    if (const auto model = models.find(shape); model != models.end()) affect(model->second.source());
                }
            }
        }
        // Models being made were loaded before the change: dropped when made,
        // reloaded.
        for (auto& each : making) {
            const bool stale = std::any_of(each.dependencies.begin(), each.dependencies.end(), [&](const auto& k) { return changed.contains(k); });
            if (stale && !each.stale) {
                each.stale = true;
                affect(each.source);
            }
        }
        // Queued uploads were loaded before the change: reload them too.
        for (auto it = uploads.begin(); it != uploads.end();) {
            const auto keys = it->dependency_keys();
            const bool stale = std::any_of(keys.begin(), keys.end(), [&](const auto& k) { return changed.contains(k); });
            if (stale) {
                affect(it->source_path);
                waiting_bytes -= image_bytes(*it);
                it = uploads.erase(it);
            } else {
                ++it;
            }
        }
        if (affected.empty()) {
            settle_size_reloads();
            return;
        }
        batch_models = affected.size();

        statistics.reloading = true;
        // No file changed (the night's textures, the season's, another size,
        // the experimental path's data): nothing for apply() to upload first,
        // so the models are made here too. Made there, 32 in one frame, they
        // stopped the game for 0.2 s as night fell (Novokuznetsk, 2026-12-25).
        const bool make = changed.empty() && models_made_off_thread();
        job = std::async(std::launch::async, [vfs = vfs, directories = texture_directories, variant = variant, &renderer = renderer, make,
                                              cabs = make ? cab_views : std::unordered_set<std::string>{},
                                              affected = std::move(affected), changed = std::move(changed)] {
            ReloadBatch batch{.changed_keys = changed};
            TextureDecodeCache cache; // a texture shared by many models is decoded once
            if (!make) {
                const core::LoadSlot load_slot; // the loading threads' budget
                for (const auto& shape : affected) batch.assets.push_back(load_model_asset(*vfs, shape, directories, &cache, variant));
                return batch;
            }
            for (const auto& shape : affected) {
                auto asset = [&] {
                    const core::LoadSlot load_slot;
                    return load_model_asset(*vfs, shape, directories, &cache, variant);
                }();
                if (cabs.contains(asset.source_path.key())) asset.cab_view = true;
                auto& each = batch.made.emplace_back(MadeAgain{.source = asset.source_path, .fault = fault_of(asset)});
                if (!each.fault.empty()) continue;
                const core::LoadSlot load_slot{core::LoadSlot::Work::gpu};
                try {
                    each.model = make_timed(renderer, std::move(asset));
                } catch (const std::exception& e) {
                    // As a streamed one's (update()): a want of memory, the one before kept.
                    if (dynamic_cast<const std::bad_alloc*>(&e)) mark_video_memory_short();
                }
            }
            return batch;
        });
    }

    // Applies a finished batch atomically: all new textures first, then every
    // model swap, all before the next frame is recorded.
    void apply(ReloadBatch batch) {
        statistics.reloading = false;
        batch_models = 0;
        statistics.errors.clear();
        // The material maps made from changed files: uploaded again.
        renderer.forget_material_maps(batch.changed_keys);

        std::vector<std::shared_ptr<const void>> pinned; // new textures until models hold them
        std::unordered_set<std::string> uploaded;
        for (const auto& asset : batch.assets) {
            const auto upload = [&](const StreamedTextureAsset& texture) {
                if (!texture.source_path || !batch.changed_keys.contains(texture.source_path->key())) return;
                if (!uploaded.insert(texture.source_path->key()).second) return;
                if (!texture.image) {
                    statistics.errors.push_back(ui::trf("%s: %s (previous kept)", texture.source_path->str().c_str(), texture.error.c_str()));
                    return;
                }
                if (auto handle = renderer.replace_texture(*texture.source_path, *texture.image)) {
                    pinned.push_back(std::move(handle));
                    ++statistics.reloaded_textures;
                }
            };
            for (const auto& texture : asset.textures) upload(texture);
            for (const auto& night : asset.night) upload(night.texture);
        }

        std::vector<std::pair<std::string, RenderModel>> next;
        const auto take = [&](const core::VirtualPath& path, const std::string& fault, RenderModel&& model) {
            if (!fault.empty()) {
                statistics.errors.push_back(ui::trf("%s: %s (previous kept)", path.str().c_str(), fault.c_str()));
            } else if (!model) {
                statistics.errors.push_back(ui::trf("%s: GPU model creation failed (previous kept)", path.str().c_str()));
            } else {
                next.emplace_back(path.key(), std::move(model));
            }
        };
        for (auto& each : batch.made) {
            if (!removed.contains(each.source.key())) {
                take(each.source, each.fault, std::move(each.model));
            } else if (each.model) {
                renderer.retire(std::move(each.model));
            }
        }
        for (auto& asset : batch.assets) {
            const auto path = asset.source_path;
            if (removed.contains(path.key())) continue;
            if (cab_views.contains(path.key())) asset.cab_view = true;
            const auto fault = fault_of(asset);
            take(path, fault, fault.empty() ? renderer.create_model(std::move(asset)) : RenderModel{});
        }

        for (auto& [key, model] : next) {
            auto [slot, inserted] = models.try_emplace(key);
            if (!inserted) unindex(slot->second);
            renderer.replace(slot->second, std::move(model));
            index(slot->second);
            want_experimental(slot->second);
            ++statistics.reloaded_models;
            ++changes.made;
        }
        ++statistics.reload_batches;
        settle_size_reloads();
        for (const auto& error : statistics.errors)
            if (memory_line_wanted(MemoryLine::reload_kept_old)) std::cout << ui::trf("hot reload: %s", error.c_str()) << '\n';
        std::cout << ui::trf("hot reload: %zu model(s), %zu texture(s)", next.size(), pinned.size()) << std::endl;
    }

    // The size change's reloads left: at most those still waiting (none
    // once the last batch is in).
    void settle_size_reloads() {
        const auto left = std::min(size_reloads, variant_reloads.size() + batch_models);
        size_reloads_left -= size_reloads - left;
        size_reloads = left;
    }
};

ModelLibrary::ModelLibrary(ModelRenderer& renderer,
                           std::shared_ptr<const core::Vfs> vfs,
                           std::vector<core::VirtualPath> texture_directories)
    : impl_(std::make_unique<Impl>(renderer, std::move(vfs), std::move(texture_directories))) {}

ModelLibrary::~ModelLibrary() {
    clear();
}

void ModelLibrary::add(StreamedModelAsset&& asset) {
    impl_->removed.erase(asset.source_path.key());
    if (asset.cab_view) impl_->cab_views.insert(asset.source_path.key());
    else if (impl_->cab_views.contains(asset.source_path.key())) asset.cab_view = true;
    impl_->waiting_bytes += image_bytes(asset);
    // In rank order (StreamedModelAsset::load_rank), the same rank as it came.
    auto& uploads = impl_->uploads;
    const auto at = std::find_if(uploads.begin(), uploads.end(), [&](const StreamedModelAsset& each) { return each.load_rank > asset.load_rank; });
    uploads.insert(at, std::move(asset));
}

void ModelLibrary::remove(const core::VirtualPath& shape) {
    auto& impl = *impl_;
    const auto key = shape.key();
    impl.removed.insert(key);
    if (const auto it = impl.models.find(key); it != impl.models.end()) {
        impl.unindex(it->second);
        impl.renderer.retire(std::move(it->second));
        impl.models.erase(it);
        ++impl.changes.let_go;
    }
    std::erase_if(impl.uploads, [&](const StreamedModelAsset& asset) {
        if (asset.source_path.key() != key) return false;
        impl.waiting_bytes -= image_bytes(asset);
        return true;
    });
    for (auto& each : impl.making)
        if (each.key == key) each.stale = true; // retired when made
    for (auto& each : impl.preparing)
        if (each.key == key) each.stale = true; // dropped when encoded
    std::erase_if(impl.prepared, [&](const Prepared& each) {
        if (each.asset.source_path.key() != key) return false;
        impl.waiting_bytes -= each.bytes;
        impl.making_keys.erase(key);
        return true;
    });
    std::erase_if(impl.variant_reloads, [&](const core::VirtualPath& path) { return path.key() == key; });
}

RenderModel* ModelLibrary::find(const core::VirtualPath& shape) {
    const auto it = impl_->models.find(shape.key());
    return it == impl_->models.end() ? nullptr : &it->second;
}

bool ModelLibrary::pending(const core::VirtualPath& shape) const {
    const auto key = shape.key();
    if (impl_->making_keys.contains(key)) return true;
    return std::any_of(impl_->uploads.begin(), impl_->uploads.end(),
                       [&](const StreamedModelAsset& asset) { return asset.source_path.key() == key; });
}

void ModelLibrary::notify_changes(const std::vector<core::VirtualPath>& changed) {
    impl_->pending_changes.insert(impl_->pending_changes.end(), changed.begin(), changed.end());
}

void ModelLibrary::set_texture_variant(const TextureVariant& variant) {
    auto& impl = *impl_;
    if (impl.variant == variant) return;
    impl.variant = variant;
    const auto before = impl.variant_reloads.size();
    for (const auto& [_, model] : impl.models) {
        if (model.alternative_texture() == 0) continue;
        if (texture_variant_key(model.alternative_texture(), variant) != model.texture_key()) {
            impl.variant_reloads.push_back(model.source());
        }
    }
    std::cout << ui::trf("textures: %s, season %d, weather %d: %zu model(s) to reload", variant.night ? ui::tr("night") : ui::tr("day"),
                         static_cast<int>(variant.season), static_cast<int>(variant.weather), impl.variant_reloads.size() - before)
              << std::endl;
}

void ModelLibrary::reload_extension(const std::string_view extension) {
    auto& impl = *impl_;
    const auto wanted = core::fold_case(extension);
    for (const auto& [_, model] : impl.models) {
        if (core::fold_case(model.source().extension()) == wanted) impl.variant_reloads.push_back(model.source());
    }
}

std::size_t texture_size_reloads_left() noexcept {
    return size_reloads_left.load();
}

void ModelLibrary::reload_textures() {
    auto& impl = *impl_;
    impl.renderer.forget_textures();
    for (const auto& [_, model] : impl.models) impl.variant_reloads.push_back(model.source());
    const auto all = impl.variant_reloads.size() + impl.batch_models;
    size_reloads_left += all - impl.size_reloads;
    impl.size_reloads = all;
    std::cout << ui::trf("textures: largest side %u (0: as the files): %zu model(s) to reload", static_cast<unsigned>(texture_size_limit()),
                         impl.models.size())
              << std::endl;
}

void ModelLibrary::update(const std::size_t uploads) {
    auto& impl = *impl_;
    using namespace std::chrono_literals;
    let_go_recent_images();
    // The experimental path chosen for the first time (F10, the settings):
    // every model made for the RTS path alone made again, in batches, with
    // its maps and ray data.
    if (!impl.experimental_seen && impl.renderer.experimental_resources()) {
        impl.experimental_seen = true;
        const auto count = impl.reload_lacking([](const RenderModel& model) { return !model.made_for_experimental(); });
        if (count > 0) std::cout << ui::trf("the experimental path chosen: %zu model(s) to reload with its maps and ray data", count) << std::endl;
    }
    // The inspector or the editor opened for the first time: the models
    // made without the meshes they choose by made again, in batches (the
    // ones not made yet are found as they come in).
    if (!impl.editor_seen && impl.renderer.editor_resources()) {
        impl.editor_seen = true;
        const auto count = impl.reload_lacking([](const RenderModel& model) { return !model.made_for_editor(); });
        if (count > 0) std::cout << ui::trf("the inspector or the editor opened: %zu model(s) to reload with the meshes to choose by", count) << std::endl;
    }
    if (impl.job.valid() && impl.job.wait_for(0ms) == std::future_status::ready) impl.apply(impl.job.get());
    if (!impl.job.valid() && (!impl.pending_changes.empty() || !impl.variant_reloads.empty())) impl.start_batch();

    if (models_made_off_thread()) {
        // The made ones in (a stale one retired), then the next ones started.
        for (auto it = impl.making.begin(); it != impl.making.end();) {
            if (it->model.wait_for(0ms) != std::future_status::ready) {
                ++it;
                continue;
            }
            auto model = it->model.get();
            impl.making_keys.erase(it->key);
            if (model && !it->stale && !impl.models.contains(it->key)) {
                impl.index(model);
                impl.want_experimental(model);
                impl.models.emplace(it->key, std::move(model));
                ++impl.changes.made;
            } else if (model) {
                impl.renderer.retire(std::move(model));
            } else if (!it->stale && memory_line_wanted(MemoryLine::model_not_made)) {
                // Once the video memory ran short, the first few and a count
                // (video_memory.hpp; testers 2026-12-21: 157 of these on a 4 GB card).
                std::cout << ui::trf("model '%s': not made (no geometry, or the video memory is full)", it->source.str().c_str()) << std::endl;
            }
            impl.waiting_bytes -= it->bytes;
            it = impl.making.erase(it);
        }
        while (impl.making.size() < impl.making_limit && !impl.uploads.empty()) {
            auto asset = std::move(impl.uploads.front());
            impl.uploads.pop_front();
            const auto bytes = image_bytes(asset);
            auto key = asset.source_path.key();
            if (impl.models.contains(key) || impl.making_keys.contains(key)) {
                impl.waiting_bytes -= bytes;
                continue;
            }
            // Loaded under another night / season: shown now, reloaded for this one.
            if (asset.model.description.alternative_texture != 0
                && texture_variant_key(asset.model.description.alternative_texture, impl.variant) != asset.texture_key) {
                impl.variant_reloads.push_back(asset.source_path);
            }
            Making each{.key = key, .source = asset.source_path, .dependencies = asset.dependency_keys(), .bytes = bytes, .rank = asset.load_rank};
            // A throw is the model not made (its future's get() would
            // rethrow it on the main thread).
            each.model = std::async(std::launch::async, [&renderer = impl.renderer, asset = std::move(asset)]() mutable {
                const core::LoadSlot load_slot{core::LoadSlot::Work::gpu}; // the loading threads' budget
                const auto source = asset.source_path;
                try {
                    return make_timed(renderer, std::move(asset));
                } catch (const std::exception& e) {
                    // "bad allocation" by the hundred on a 4 GB card short of
                    // video memory (testers 2026-12-21): a want of memory too.
                    if (dynamic_cast<const std::bad_alloc*>(&e)) mark_video_memory_short();
                    if (memory_line_wanted(MemoryLine::model_not_made))
                        std::cout << ui::trf("model '%s': not made: %s", source.str().c_str(), e.what()) << std::endl;
                    return decltype(renderer.create_model(std::move(asset))){};
                }
            });
            impl.making_keys.insert(std::move(key));
            impl.making.push_back(std::move(each));
        }
        return;
    }
    // The encoded ones queued; the next ones' textures encoded meanwhile.
    for (auto it = impl.preparing.begin(); it != impl.preparing.end();) {
        if (it->asset.wait_for(0ms) != std::future_status::ready) {
            ++it;
            continue;
        }
        auto asset = it->asset.get();
        if (it->stale) {
            impl.making_keys.erase(it->key);
            impl.waiting_bytes -= it->bytes;
        } else {
            impl.prepared.push_back({.bytes = it->bytes, .asset = std::move(asset)});
        }
        it = impl.preparing.erase(it);
    }
    while (impl.preparing.size() < impl.making_limit && !impl.uploads.empty()) {
        auto asset = std::move(impl.uploads.front());
        impl.uploads.pop_front();
        const auto bytes = image_bytes(asset);
        auto key = asset.source_path.key();
        if (impl.models.contains(key) || impl.making_keys.contains(key)) {
            impl.waiting_bytes -= bytes;
            continue;
        }
        impl.making_keys.insert(key);
        impl.preparing.push_back({.key = std::move(key), .bytes = bytes, .rank = asset.load_rank,
                                  .asset = std::async(std::launch::async, [&renderer = impl.renderer, asset = std::move(asset)]() mutable {
                                      const core::LoadSlot load_slot{core::LoadSlot::Work::cpu}; // the loading threads' budget
                                      try {
                                          renderer.prepare_textures(asset);
                                      } catch (const std::exception& e) {
                                          // Made with its textures as they are.
                                          std::cout << ui::trf("model '%s': textures not encoded ahead: %s",
                                                               asset.source_path.str().c_str(), e.what())
                                                    << std::endl;
                                      }
                                      return std::move(asset);
                                  })});
    }
    for (std::size_t i = 0; i < uploads && !impl.prepared.empty(); ++i) {
        auto asset = std::move(impl.prepared.front().asset);
        impl.waiting_bytes -= impl.prepared.front().bytes;
        impl.prepared.pop_front();
        const auto key = asset.source_path.key();
        impl.making_keys.erase(key);
        if (impl.models.contains(key)) continue;
        // Loaded under another night / season: shown now, reloaded for this one.
        if (asset.model.description.alternative_texture != 0
            && texture_variant_key(asset.model.description.alternative_texture, impl.variant) != asset.texture_key) {
            impl.variant_reloads.push_back(asset.source_path);
        }
        const auto source = asset.source_path;
        if (auto model = make_timed(impl.renderer, std::move(asset))) {
            impl.index(model);
            impl.want_experimental(model);
            impl.models.emplace(key, std::move(model));
            ++impl.changes.made;
        } else if (memory_line_wanted(MemoryLine::model_not_made)) {
            std::cout << ui::trf("model '%s': not made (no geometry, or the video memory is full)", source.str().c_str()) << std::endl;
        }
    }
}

ModelLibrary::Changes ModelLibrary::changes() const noexcept {
    return impl_->changes;
}

ModelMakingTimes take_model_making_times() noexcept {
    auto& times = making_times();
    const std::scoped_lock lock(times.mutex);
    return std::exchange(times.times, ModelMakingTimes{});
}

void ModelLibrary::set_making_limit(const std::size_t limit) noexcept {
    impl_->making_limit = (std::max)(limit, std::size_t{1});
}

void ModelLibrary::clear() {
    if (impl_->job.valid()) impl_->job.wait();
    for (auto& each : impl_->making) {
        if (!each.model.valid()) continue;
        if (auto model = each.model.get()) impl_->renderer.retire(std::move(model));
    }
    impl_->making.clear();
    for (auto& each : impl_->preparing)
        if (each.asset.valid()) each.asset.wait();
    impl_->preparing.clear();
    impl_->prepared.clear();
    impl_->making_keys.clear();
    for (auto& [_, model] : impl_->models) impl_->renderer.retire(std::move(model));
    impl_->models.clear();
    ++impl_->changes.let_go;
    impl_->dependents.clear();
    impl_->uploads.clear();
    impl_->waiting_bytes = 0;
}

ModelLibraryStats ModelLibrary::stats() const {
    auto result = impl_->statistics;
    result.models = impl_->models.size();
    result.reloads_left = impl_->variant_reloads.size() + impl_->batch_models;
    result.queued_uploads = impl_->uploads.size() + impl_->making.size() + impl_->preparing.size() + impl_->prepared.size();
    result.waiting_image_bytes = impl_->waiting_bytes;
    const auto needed = [](const int rank) { return rank < first_scenery_rank ? std::size_t{1} : std::size_t{0}; };
    for (const auto& each : impl_->uploads) result.needed_uploads += needed(each.load_rank);
    for (const auto& each : impl_->making) result.needed_uploads += needed(each.rank);
    for (const auto& each : impl_->preparing) result.needed_uploads += needed(each.rank);
    for (const auto& each : impl_->prepared) result.needed_uploads += needed(each.asset.load_rank);
    return result;
}

} // namespace openrts::renderer
#endif
