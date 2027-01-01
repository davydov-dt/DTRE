// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/assets/model_loader.hpp>
#include <openrts/assets/model_import.hpp>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <mutex>
#include <sstream>
#include <thread>

#include <openrts/assets/container.hpp>
#include <openrts/assets/msts_shape_import.hpp>
#include <openrts/assets/texture.hpp>
#include <openrts/formats/shape_file.hpp>

#include "carried_images.hpp"

namespace openrts::assets {

namespace {

std::mutex cache_mutex;
std::filesystem::path cache_directory;

std::string hex(const core::Hash128& h) {
    char text[33];
    std::snprintf(text, sizeof(text), "%016llx%016llx", static_cast<unsigned long long>(h[1]), static_cast<unsigned long long>(h[0]));
    return text;
}

std::optional<std::string> read_file(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return std::nullopt;
    std::ostringstream text;
    text << in.rdbuf();
    return std::move(text).str();
}

// A temporary file, then a rename: a reader never sees half a file, and a
// killed process leaves no broken one.
void write_atomically(const std::filesystem::path& file, const std::string& bytes) {
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    static std::atomic<unsigned> counter{0};
    // The name grown as a path: a narrow name goes by the system's code page.
    std::ostringstream suffix;
    suffix << ".tmp-" << std::hash<std::thread::id>{}(std::this_thread::get_id()) << "-" << counter++;
    auto temporary = file;
    temporary += suffix.str();
    {
        std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
        if (!out) return;
        out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        if (!out) {
            out.close();
            std::filesystem::remove(temporary, ec);
            return;
        }
    }
    std::filesystem::rename(temporary, file, ec);
    if (ec) std::filesystem::remove(temporary, ec);
}

// As a file or built (`<path>.orc`).
bool there(const core::Vfs& vfs, const core::VirtualPath& path) {
    if (vfs.exists(path)) return true;
    const auto built = core::VirtualPath::parse(path.key() + ".orc");
    return built && vfs.exists(*built);
}

} // namespace

core::VirtualPath locate(const core::Vfs& vfs, const core::VirtualPath& path) {
    if (auto built = core::VirtualPath::parse(path.key() + ".orc"); built && vfs.exists(*built)) return *built;
    return path;
}

bool exists(const core::Vfs& vfs, const core::VirtualPath& path) {
    if (there(vfs, path) || detail::carries(vfs, path)) return true;
    if (model_replacement(vfs, path)) return true;
    return texture_source(path.extension()) && resolve_texture_path(vfs, path).has_value();
}

std::optional<core::VirtualPath> model_replacement(const core::Vfs& vfs, const core::VirtualPath& shape) {
    if (model_file(shape.filename()) != ModelFile::msts) return std::nullopt;
    for (const char* extension : {".gltf", ".glb"}) {
        const auto candidate = shape.with_extension(extension);
        if (there(vfs, candidate)) return candidate;
    }
    return std::nullopt;
}

ModelImport detail::import_unbuilt(const core::Vfs& vfs, const core::VirtualPath& model) {
    ModelImport out;
    const auto bytes = vfs.read(model);
    if (!bytes) {
        out.model.error = "cannot read " + model.str();
        return out;
    }
    const auto folder = model.parent();
    ModelImportOptions options;
    options.exists = [&](const std::string_view file) {
        const auto path = folder.resolve(file);
        return path && there(vfs, *path);
    };
    return import_model(model_file(model.filename()), *bytes, model.filename(), [&](const std::string_view file) -> std::optional<std::string> {
        const auto path = folder.resolve(file);
        if (!path) return std::nullopt;
        return vfs.read(*path);
    }, options);
}

void set_model_cache_directory(std::filesystem::path directory) {
    std::lock_guard lock(cache_mutex);
    cache_directory = std::move(directory);
}

std::filesystem::path model_cache_directory() {
    std::lock_guard lock(cache_mutex);
    return cache_directory;
}

std::optional<core::Hash128> msts_shape_key(const core::Vfs& vfs, const core::VirtualPath& shape) {
    const auto origin = vfs.origin(shape);
    if (!origin) return std::nullopt;
    const auto u8 = origin->location.generic_u8string();
    const std::string location(u8.begin(), u8.end());
    core::HashBuilder key;
    key.add(std::string_view("msts_shape"))
        .add(std::uint64_t{msts_shape_importer_version})
        .add(std::uint64_t{model_container_version})
        .add(std::uint64_t{container_version})
        .add(shape.key())
        .add(location)
        .add(origin->member)
        .add(origin->size);
    std::error_code ec;
    const auto time = std::filesystem::last_write_time(origin->location, ec);
    key.add(ec ? std::uint64_t{0} : static_cast<std::uint64_t>(time.time_since_epoch().count()));
    return key.digest();
}

LoadedModel load_msts_shape(const core::Vfs& vfs, const core::VirtualPath& shape) {
    LoadedModel result;
    // Hybrid: a glTF (or GLB) of the same name beside an MSTS shape replaces
    // it; the legacy `.s` is still read when there is none.
    const auto source = model_replacement(vfs, shape).value_or(shape);
    const auto kind = model_file(source.filename());
    const bool imported_model = kind != ModelFile::none && kind != ModelFile::msts;
    // 1. Built beside it.
    if (const auto built = locate(vfs, source); built != source) {
        std::string error;
        if (const auto bytes = vfs.read(built)) {
            // A built route keeps no sources: a model of an older importer
            // is taken as it is when there is nothing to import again.
            if (const auto c = read_container(*bytes, error); c && (current_importer(c->importer, c->importer_version) || !vfs.exists(source))) {
                if (auto model = model_from_container(*c, error); model && model->ok()) {
                    result.model = std::move(*model);
                    result.from = LoadedModel::From::built;
                    return result;
                }
            }
        }
    }
    // A glTF, an OBJ or an FBX not built: imported as it is, with its files
    // and images beside it; those it carries kept for assets::load_texture.
    if (imported_model) {
        auto imported = detail::import_unbuilt(vfs, source);
        detail::keep_carried(vfs, source, std::move(imported.embedded));
        result.model = std::move(imported.model);
        result.model.origin.source = shape.key();
        return result;
    }
    // The legacy shape read below is the one `shape` names (no replacement).
    if (source != shape) {
        result.model.error = "unresolved model replacement";
        return result;
    }
    // 2. The cache.
    const auto directory = model_cache_directory();
    std::optional<core::Hash128> key;
    std::filesystem::path cached;
    if (!directory.empty()) {
        key = msts_shape_key(vfs, shape);
        if (key) {
            const auto name = hex(*key);
            cached = directory / name.substr(0, 2) / (name + ".orc");
            if (const auto bytes = read_file(cached)) {
                std::string error;
                if (const auto c = read_container(*bytes, error); c && c->key == *key) {
                    if (auto model = model_from_container(*c, error); model && model->ok()) {
                        result.model = std::move(*model);
                        result.from = LoadedModel::From::cache;
                        return result;
                    }
                }
            }
        }
    }
    // 3. The importer.
    const auto body = formats::load_binary_shape_body(vfs, shape);
    if (!body.ok()) {
        result.model.error = body.error;
        return result;
    }
    result.model = import_msts_shape(formats::parse_binary_shape_model(*body.body));
    result.model.origin.source = shape.key();
    if (key) result.model.origin.key = *key;
    if (key && result.model.ok()) write_atomically(cached, write_container(model_container(result.model)));
    return result;
}

} // namespace openrts::assets
