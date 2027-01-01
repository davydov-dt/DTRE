// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "carried_images.hpp"

#include <chrono>
#include <list>
#include <mutex>
#include <string>
#include <utility>

namespace openrts::assets::detail {

namespace {

// The most bytes of images kept; the model asked last stays whatever its size.
constexpr std::size_t most_kept = std::size_t{256} << 20;

struct Kept {
    std::string key;
    std::vector<ImportedImage> images;
    std::size_t bytes = 0;
};
struct Store {
    std::mutex mutex;
    std::list<Kept> models; // the last asked first
    std::size_t bytes = 0;
};
Store& store() {
    static Store kept;
    return kept;
}

// The model `path` is named after: `<model file>.image<n>.<kind>`,
// `<model file>.colour<n>.png`. No file is looked at for any other name.
std::optional<core::VirtualPath> model_of(const core::VirtualPath& path) {
    const std::string name(path.filename());
    const auto kind = name.rfind('.');
    if (kind == std::string::npos || kind == 0) return std::nullopt;
    const auto number = name.rfind('.', kind - 1);
    if (number == std::string::npos) return std::nullopt;
    const auto what = core::fold_case(std::string_view(name).substr(number + 1, kind - number - 1));
    const std::size_t word = what.starts_with("image") ? 5 : what.starts_with("colour") ? 6 : 0;
    if (word == 0 || word == what.size() || what.find_first_not_of("0123456789", word) != std::string::npos) return std::nullopt;
    const auto model = std::string_view(name).substr(0, number);
    if (const auto file = model_file(model); file == ModelFile::none || file == ModelFile::msts) return std::nullopt;
    return path.parent().resolve(model);
}

// The model's file as the VFS has it now: another version is another model.
std::optional<std::string> key_of(const core::Vfs& vfs, const core::VirtualPath& model) {
    const auto origin = vfs.origin(model);
    if (!origin) return std::nullopt;
    std::error_code ec;
    const auto time = std::filesystem::last_write_time(origin->location, ec);
    const auto location = origin->location.generic_u8string();
    return std::string(location.begin(), location.end()) + "|" + origin->member + "|" + std::to_string(origin->size) + "|"
        + std::to_string(ec ? 0 : time.time_since_epoch().count()) + "|" + std::string(model.key());
}

// `use` on the model's images, imported again when they are not kept.
template <class Use> auto with_images(const core::Vfs& vfs, const core::VirtualPath& model, Use&& use) -> decltype(use(std::declval<const std::vector<ImportedImage>&>())) {
    const auto key = key_of(vfs, model);
    if (!key) return {};
    auto& kept = store();
    {
        const std::lock_guard lock(kept.mutex);
        for (auto it = kept.models.begin(); it != kept.models.end(); ++it) {
            if (it->key != *key) continue;
            kept.models.splice(kept.models.begin(), kept.models, it);
            return use(kept.models.front().images);
        }
    }
    auto imported = import_unbuilt(vfs, model);
    auto result = use(imported.embedded);
    keep_carried(vfs, model, std::move(imported.embedded));
    return result;
}

const ImportedImage* find(const std::vector<ImportedImage>& images, const std::string_view name) {
    const auto wanted = core::fold_case(name);
    for (const auto& image : images)
        if (core::fold_case(image.name) == wanted) return &image;
    return nullptr;
}

} // namespace

bool carries(const core::Vfs& vfs, const core::VirtualPath& path) {
    const auto model = model_of(path);
    if (!model || !vfs.exists(*model)) return false;
    return with_images(vfs, *model, [&](const std::vector<ImportedImage>& images) { return find(images, path.filename()) != nullptr; });
}

std::optional<ImportedImage> carried_image(const core::Vfs& vfs, const core::VirtualPath& path) {
    const auto model = model_of(path);
    if (!model || !vfs.exists(*model)) return std::nullopt;
    return with_images(vfs, *model, [&](const std::vector<ImportedImage>& images) -> std::optional<ImportedImage> {
        if (const auto* image = find(images, path.filename())) return *image;
        return std::nullopt;
    });
}

void keep_carried(const core::Vfs& vfs, const core::VirtualPath& model, std::vector<ImportedImage> images) {
    auto key = key_of(vfs, model);
    if (!key) return;
    Kept made{.key = std::move(*key), .images = std::move(images)};
    for (const auto& image : made.images) made.bytes += image.bytes.size();
    auto& kept = store();
    const std::lock_guard lock(kept.mutex);
    for (auto it = kept.models.begin(); it != kept.models.end(); ++it) {
        if (it->key != made.key) continue;
        kept.bytes -= it->bytes;
        kept.models.erase(it);
        break;
    }
    kept.bytes += made.bytes;
    kept.models.push_front(std::move(made));
    while (kept.models.size() > 1 && (kept.bytes > most_kept || kept.models.size() > 512)) {
        kept.bytes -= kept.models.back().bytes;
        kept.models.pop_back();
    }
}

} // namespace openrts::assets::detail
