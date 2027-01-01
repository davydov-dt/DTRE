// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "consist_pictures.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <deque>
#include <fstream>
#include <optional>
#include <system_error>
#include <utility>

#include <openrts/assets/side_picture.hpp>
#include <openrts/core/hash.hpp>
#include <openrts/core/load_budget.hpp>
#include <openrts/core/virtual_path.hpp>
#include <openrts/editor/consist_catalog.hpp>
#include <openrts/formats/ace_file.hpp>
#include <openrts/formats/block_compression.hpp>
#include <openrts/formats/png_file.hpp>
#include <openrts/formats/rolling_stock.hpp>
#include <openrts/renderer/model_assets.hpp>

#include "car_attach.hpp"
#include "consist_look.hpp"

namespace openrts::viewer {

namespace {

// Changed when the pictures are drawn another way: the old files are not taken.
constexpr const char* drawn_as = "openrts car picture 1";

std::string key_of(const std::string& folder, const std::string& name, const bool engine) {
    return (engine ? "e/" : "w/") + core::fold_case(folder + "/" + name);
}

// An image's level 0 as RGBA8 (decoded from its blocks when it kept none).
const std::vector<std::uint8_t>* level0(const formats::AceRgbaImage& image, std::vector<std::uint8_t>& decoded) {
    if (!image.pixels.empty()) return &image.pixels;
    if (!image.blocks.empty())
        decoded = formats::decode_blocks(image.block_format, image.width, image.height, image.blocks[0].data(), image.blocks[0].size());
    else if (!image.bc1.empty())
        decoded = formats::decode_blocks(formats::BlockFormat::bc1, image.width, image.height, image.bc1[0].data(), image.bc1[0].size());
    return decoded.empty() ? nullptr : &decoded;
}

// A loaded model's images for the picture.
struct Images {
    std::vector<std::vector<std::uint8_t>> decoded;
    std::vector<assets::ThumbnailTexture> views;

    explicit Images(const renderer::StreamedModelAsset& asset) : decoded(asset.model.images.size()), views(asset.model.images.size()) {
        for (std::size_t i = 0; i < views.size() && i < asset.textures.size(); ++i) {
            const auto& texture = asset.textures[i];
            if (!texture.image) continue;
            if (const auto* pixels = level0(*texture.image, decoded[i])) views[i] = {.width = texture.image->width, .height = texture.image->height, .pixels = pixels->data()};
        }
    }
};

// A place in the car as a node's matrix: the axes' rows, then where it is.
assets::NodeMatrix node_matrix(const glm::mat4& m) {
    assets::NodeMatrix out;
    std::size_t at = 0;
    for (int row = 0; row < 4; ++row)
        for (int k = 0; k < 3; ++k) out.values[at++] = m[row][k];
    return out;
}

// The next smaller level of a picture: each pixel four of the last, their
// colours weighed by how solid they are.
std::vector<std::uint8_t> halved(const std::vector<std::uint8_t>& pixels, const std::uint32_t w, const std::uint32_t h) {
    const std::uint32_t half_w = (std::max)(1u, w / 2), half_h = (std::max)(1u, h / 2);
    std::vector<std::uint8_t> out(std::size_t{half_w} * half_h * 4);
    for (std::uint32_t y = 0; y < half_h; ++y)
        for (std::uint32_t x = 0; x < half_w; ++x) {
            std::uint32_t sum[3]{}, alpha = 0;
            for (std::uint32_t dy = 0; dy < 2; ++dy)
                for (std::uint32_t dx = 0; dx < 2; ++dx) {
                    const auto* p = pixels.data() + (std::size_t{(std::min)(h - 1, y * 2 + dy)} * w + (std::min)(w - 1, x * 2 + dx)) * 4;
                    for (int k = 0; k < 3; ++k) sum[k] += std::uint32_t{p[k]} * p[3];
                    alpha += p[3];
                }
            auto* q = out.data() + (std::size_t{y} * half_w + x) * 4;
            for (int k = 0; k < 3; ++k) q[k] = static_cast<std::uint8_t>(alpha ? sum[k] / alpha : 0);
            q[3] = static_cast<std::uint8_t>(alpha / 4);
        }
    return out;
}

// A folder's stamp: from those kept, else looked at now and kept.
std::string folder_stamp(const core::Vfs& vfs, const core::VirtualPath& folder, ConsistPictures::Folders* kept) {
    if (!kept) return consist_folder_stamp(vfs, folder);
    {
        const std::lock_guard lock(kept->guard);
        if (const auto it = kept->stamps.find(folder.key()); it != kept->stamps.end()) return it->second;
    }
    auto stamp = consist_folder_stamp(vfs, folder);
    const std::lock_guard lock(kept->guard);
    return kept->stamps.emplace(folder.key(), std::move(stamp)).first->second;
}

} // namespace

ConsistPictures::ConsistPictures(const WGPUDevice device) : device_(device) {}

ConsistPictures::~ConsistPictures() {
    for (auto& job : jobs_)
        if (job.made.valid()) job.made.wait();
    if (cleaning_.valid()) cleaning_.wait();
    for (auto& [_, entry] : entries_) drop(entry);
    drop_retired(true);
}

void ConsistPictures::drop(Entry& entry) {
    if (entry.view) retired_.push_back({std::move(entry.texture), entry.view, frame_});
    entry.view = nullptr;
    entry.texture = {};
    entry.shown = {};
}

void ConsistPictures::drop_retired(const bool all) {
    if (retired_.empty()) return;
    std::vector<Retired> still;
    for (auto& old : retired_) {
        if (!all && old.frame + 2 > frame_) still.push_back(std::move(old));
        else if (old.view) wgpuTextureViewRelease(old.view); // its texture goes with `old`
    }
    retired_ = std::move(still);
}

ConsistPictures::Made ConsistPictures::make(const core::Vfs& vfs, const std::filesystem::path& folder, const std::string& car_folder, const std::string& name,
                                            const bool engine, const std::string& held, Folders* folders) {
    const auto begun = std::chrono::steady_clock::now();
    Made made;
    auto look = consist_read_look(vfs, car_folder, name, engine);
    if (!look.read) {
        made.error = "the car's file is not read";
        return made;
    }
    if (look.shape.empty()) {
        made.error = "the car has no model";
        return made;
    }
    // What it is drawn from, as those files are now: the picture's file is
    // named by it. The car's own file, its model and its load's; and every
    // file of the folders its model's textures are looked for in (beside
    // it, their TEXTURES; renderer::shape_texture_candidates): the textures
    // and what lies beside the model (its .sd, openRTS's own files).
    {
        std::string identity = std::string(drawn_as) + " " + std::to_string(width) + "x" + std::to_string(height);
        for (const auto& path : {formats::wagon_path(car_folder, name, engine), look.shape, look.own_freight}) identity += "|" + consist_file_stamp(vfs, path);
        for (const auto& path : look.attached) identity += "|" + consist_file_stamp(vfs, path);
        const auto beside = look.shape.parent();
        identity += "|" + folder_stamp(vfs, beside, folders);
        for (const auto& textures : {beside.resolve(std::string_view("TEXTURES")), beside.parent().resolve(std::string_view("TEXTURES"))})
            if (textures) identity += "|" + folder_stamp(vfs, *textures, folders);
        char text[24];
        std::snprintf(text, sizeof text, "%016llx", static_cast<unsigned long long>(core::hash64(identity)));
        made.identity = text;
    }
    if (!held.empty() && held == made.identity) {
        made.same = true;
        return made;
    }
    std::filesystem::path file;
    if (!folder.empty()) {
        file = folder / (made.identity + ".png");
        std::error_code error;
        if (std::filesystem::exists(file, error)) {
            if (auto decoded = formats::decode_png_path(file); decoded.ok() && decoded.image->width == width && decoded.image->height == height &&
                                                               decoded.image->pixels.size() == std::size_t{width} * height * 4) {
                made.pixels = std::move(decoded.image->pixels);
                made.from_file = true;
                // Used: a day or more since it was last marked so, marked again
                // (the folder's cleaning takes the longest unused first).
                const auto now = std::filesystem::file_time_type::clock::now();
                if (const auto written = std::filesystem::last_write_time(file, error); !error && now - written > std::chrono::hours(24))
                    std::filesystem::last_write_time(file, now, error);
                return made;
            }
        }
    }

    auto asset = renderer::load_model_asset(vfs, look.shape, {});
    if (!asset.ok()) {
        made.error = asset.error.empty() ? asset.model.error : asset.error;
        if (made.error.empty()) made.error = "the model is not read";
        return made;
    }
    const auto& model = asset.model;
    consist_fit_look(look, model, [&](const std::size_t node) -> std::optional<formats::ShapeWheel> {
        return node < model.wheels.size() && model.wheels[node].drawn() ? std::optional{model.wheels[node]} : std::nullopt;
    });
    // As it stands alone: both its ends free.
    auto pose = model.nodes;
    std::vector<std::int32_t> hidden;
    const auto standing = consist_adjustments(look, true, true);
    for (const auto& adjustment : standing) {
        if (adjustment.matrix < 0 || static_cast<std::size_t>(adjustment.matrix) >= pose.size()) continue;
        if (adjustment.hidden) hidden.push_back(adjustment.matrix);
        else if (adjustment.frame >= 0.0f) pose[static_cast<std::size_t>(adjustment.matrix)] = assets::animate_node(model, 0, static_cast<std::size_t>(adjustment.matrix), adjustment.frame);
    }
    const Images images(asset);
    std::vector<assets::SidePictureModel> parts;
    parts.push_back({.model = &model, .images = images.views, .pose = pose, .hidden = hidden, .offset = {0.0f, look.lift, 0.0f}});
    // The load its own file fastens to it.
    std::optional<renderer::StreamedModelAsset> load;
    std::optional<Images> load_images;
    if (!look.own_freight.empty()) {
        load = renderer::load_model_asset(vfs, look.own_freight, {});
        if (load->ok()) {
            load_images.emplace(*load);
            parts.push_back({.model = &load->model, .images = load_images->views, .offset = {0.0f, look.lift, 0.0f}, .stands = node_matrix(editor::car_place_matrix(look.definition.freight_place))});
        }
    }
    // The models on its points seen from outside.
    std::deque<renderer::StreamedModelAsset> points;
    std::deque<Images> points_images;
    for (std::size_t i = 0; i < look.attached.size(); ++i) {
        const auto& point = look.definition.attached[i];
        if (look.attached[i].empty() || point.shown == formats::CarAttach::Shown::inside) continue;
        auto& one = points.emplace_back(renderer::load_model_asset(vfs, look.attached[i], {}));
        if (!one.ok()) continue;
        const auto stands = attach_place(point.place, &model, attach_node(model, point.node), standing);
        parts.push_back({.model = &one.model, .images = points_images.emplace_back(one).views, .offset = {0.0f, look.lift, 0.0f}, .stands = node_matrix(stands)});
    }
    auto picture = assets::side_picture(parts, {.width = width, .height = height, .ground = consist_rail_top});
    if (!picture.drawn()) {
        made.error = "the model draws nothing";
        return made;
    }
    made.pixels = std::move(picture.pixels);
    made.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begun).count();
    if (!file.empty()) (void)editor::write_whole_file(file, formats::encode_png(width, height, made.pixels));
    return made;
}

std::uint64_t ConsistPictures::clean(const std::filesystem::path& folder, const std::uint64_t most, const std::uint64_t after) {
    struct File {
        std::filesystem::file_time_type used;
        std::uint64_t size = 0;
        std::filesystem::path path;
    };
    std::vector<File> files;
    std::uint64_t total = 0;
    std::error_code error;
    for (std::filesystem::directory_iterator it(folder, error), end; !error && it != end; it.increment(error)) {
        std::error_code problem;
        if (!it->is_regular_file(problem) || problem) continue;
        const auto extension = it->path().extension();
        // A half-written file left by a start that was cut short goes too.
        const bool leftover = extension == ".new";
        if (extension != ".png" && !leftover) continue;
        const auto size = it->file_size(problem);
        if (problem) continue;
        const auto used = it->last_write_time(problem);
        if (problem) continue;
        if (leftover) {
            if (std::filesystem::file_time_type::clock::now() - used > std::chrono::hours(1)) std::filesystem::remove(it->path(), problem);
            continue;
        }
        files.push_back({used, size, it->path()});
        total += size;
    }
    if (total <= most) return total;
    std::sort(files.begin(), files.end(), [](const File& a, const File& b) { return a.used < b.used; });
    for (const auto& file : files) {
        if (total <= after) break;
        std::error_code problem;
        if (std::filesystem::remove(file.path, problem) && !problem) total -= (std::min)(total, file.size);
    }
    return total;
}

editor::CarPicture ConsistPictures::get(const std::string& folder, const std::string& name, const bool engine) {
    auto key = key_of(folder, name, engine);
    auto& entry = entries_[key];
    if (entry.name.empty()) {
        entry.folder = folder;
        entry.name = name;
        entry.engine = engine;
    }
    entry.asked = frame_;
    // To make; or made with files published anew since: looked at again
    // (its picture stays meanwhile).
    const bool waiting = entry.shown.state == editor::CarPicture::State::waiting;
    if ((waiting || entry.generation != generation_) && !entry.queued &&
        std::none_of(jobs_.begin(), jobs_.end(), [&](const Job& job) { return job.epoch == epoch_ && job.key == key; }))
        entry.queued = true;
    return entry.shown;
}

void ConsistPictures::poll(std::shared_ptr<const core::Vfs> vfs, const std::filesystem::path& folder) {
    ++frame_;
    drop_retired(false);
    // Other files (a route opened): what is being made is of the old ones
    // and is dropped when it ends; all asked for again.
    const auto generation = vfs ? vfs->generation() : 0;
    if (vfs != vfs_) {
        ++epoch_;
        for (auto& [_, entry] : entries_) drop(entry);
        entries_.clear();
        vfs_ = std::move(vfs);
        folders_.reset();
    }
    // The folders' stamps are those of the files as now published.
    if (generation != generation_ || !folders_) folders_ = std::make_shared<Folders>();
    generation_ = generation;
    // The finished ones onto the card.
    for (auto it = jobs_.begin(); it != jobs_.end();) {
        if (it->made.valid() && it->made.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
            ++it;
            continue;
        }
        auto made = it->made.valid() ? it->made.get() : Made{};
        const auto found = it->epoch == epoch_ ? entries_.find(it->key) : entries_.end();
        if (found != entries_.end() && made.same) {
            found->second.generation = it->generation; // its files are as they were
        } else if (found != entries_.end()) {
            auto& entry = found->second;
            entry.generation = it->generation;
            entry.identity = made.identity;
            if (made.pixels.size() == std::size_t{width} * height * 4) {
                // With its smaller levels: a card smaller than the picture shows it smooth.
                std::vector<std::vector<std::uint8_t>> levels;
                for (std::uint32_t w = width, h = height; w > 1 || h > 1; w = (std::max)(1u, w / 2), h = (std::max)(1u, h / 2))
                    levels.push_back(halved(levels.empty() ? made.pixels : levels.back(), w, h));
                auto uploaded = renderer::upload_rgba8_texture(device_, {.width = width, .height = height, .pixels = &made.pixels, .mips = &levels}, "consist-card");
                if (uploaded.ok()) {
                    drop(entry);
                    entry.texture = std::move(uploaded.texture);
                    entry.view = wgpuTextureCreateView(entry.texture.get(), nullptr);
                    entry.shown = {.state = editor::CarPicture::State::ready,
                                   .texture = static_cast<ImTextureID>(reinterpret_cast<std::uintptr_t>(entry.view)),
                                   .width = width,
                                   .height = height};
                    if (made.from_file) {
                        ++stats_.from_files;
                    } else {
                        ++stats_.made;
                        stats_.make_ms += made.ms;
                        ++written_;
                    }
                } else {
                    drop(entry);
                    entry.shown = {.state = editor::CarPicture::State::failed};
                }
            } else {
                drop(entry);
                entry.shown = {.state = editor::CarPicture::State::failed};
            }
        }
        it = jobs_.erase(it);
    }
    if (cleaning_.valid() && cleaning_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) cleaning_.get();
    if (!vfs_) return;
    // The next: those asked for most lately first; one not asked for in a
    // second is given up (asked again, queued again).
    while (jobs_.size() < at_once) {
        Entry* next = nullptr;
        const std::string* next_key = nullptr;
        for (auto& [key, entry] : entries_) {
            if (!entry.queued) continue;
            if (entry.asked + 60 < frame_) {
                entry.queued = false;
                continue;
            }
            if (!next || entry.asked > next->asked) {
                next = &entry;
                next_key = &key;
            }
        }
        if (!next) break;
        next->queued = false;
        jobs_.push_back({*next_key, epoch_, generation_,
                         std::async(std::launch::async, [files = vfs_, folder, car_folder = next->folder, name = next->name, engine = next->engine,
                                                         held = next->view ? next->identity : std::string(), folders = folders_] {
                             const core::LoadSlot load_slot; // the loading threads' budget
                             return make(*files, folder, car_folder, name, engine, held, folders.get());
                         })});
    }
    // The folder held under its size: looked at once, then after every 200 pictures written.
    if (!folder.empty() && !cleaning_.valid() && (!cleaned_ || written_ >= 200)) {
        cleaned_ = true;
        written_ = 0;
        cleaning_ = std::async(std::launch::async, [folder] { return clean(folder); });
    }
    // At most `kept` on the card: the longest not asked for go.
    if (entries_.size() > kept) {
        std::vector<std::pair<std::uint64_t, std::string>> by_age;
        for (const auto& [key, entry] : entries_)
            if (entry.asked + 2 < frame_ && std::none_of(jobs_.begin(), jobs_.end(), [&](const Job& job) { return job.key == key; })) by_age.emplace_back(entry.asked, key);
        std::sort(by_age.begin(), by_age.end());
        for (std::size_t i = 0; i < by_age.size() && entries_.size() > kept; ++i) {
            const auto it = entries_.find(by_age[i].second);
            drop(it->second);
            entries_.erase(it);
        }
    }
    stats_.shown = stats_.failed = 0;
    for (const auto& [_, entry] : entries_) {
        if (entry.view) ++stats_.shown;
        else if (entry.shown.state == editor::CarPicture::State::failed) ++stats_.failed;
    }
}

void ConsistPictures::close() {
    ++epoch_;
    for (auto& [_, entry] : entries_) drop(entry);
    entries_.clear();
    stats_.shown = 0;
}

std::uint64_t ConsistPictures::memory() const noexcept {
    // A picture and its smaller levels: a third more.
    return static_cast<std::uint64_t>(stats_.shown + retired_.size()) * width * height * 4 * 4 / 3;
}

} // namespace openrts::viewer
