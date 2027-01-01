// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/assets/texture.hpp>
#include <openrts/core/guarded_job.hpp>

#include <openrts/assets/container.hpp>
#include <openrts/assets/model_loader.hpp>
#include <openrts/formats/bmp_tga.hpp>
#include <openrts/formats/ktx2_file.hpp>
#include <openrts/formats/png_file.hpp>

#include "carried_images.hpp"

namespace openrts::assets {

namespace {

std::string lower(std::string_view s) {
    std::string out(s);
    for (auto& c : out)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return out;
}

// A file or its built form (`<path>.orc`).
bool there(const core::Vfs& vfs, const core::VirtualPath& path) {
    if (vfs.exists(path)) return true;
    const auto built = core::VirtualPath::parse(path.key() + ".orc");
    return built && vfs.exists(*built);
}

} // namespace

Texture import_ace(const std::string_view bytes) {
    Texture texture;
    texture.origin.importer = "ace";
    texture.origin.importer_version = ace_importer_version;
    auto decoded = formats::decode_structured_ace_rgba(bytes);
    if (!decoded.ok()) {
        texture.error = decoded.error.empty() ? "the ACE cannot be decoded" : decoded.error;
        return texture;
    }
    texture.image = std::move(*decoded.image);
    return texture;
}

Texture import_image(const std::string_view bytes, const std::string_view extension) {
    Texture texture;
    texture.origin.importer = "image";
    texture.origin.importer_version = image_importer_version;
    const auto kind = lower(extension);
    formats::PngDecodeResult decoded;
    if (kind == ".png") decoded = formats::decode_png(bytes);
    else if (kind == ".bmp") decoded = formats::decode_bmp(bytes);
    else if (kind == ".tga") decoded = formats::decode_tga(bytes);
    else if (kind == ".jpg" || kind == ".jpeg") decoded = formats::decode_jpeg(bytes);
    else {
        texture.error = "not an image openRTS reads: " + std::string(extension);
        return texture;
    }
    if (!decoded.ok()) {
        texture.error = decoded.error.empty() ? "the image cannot be decoded" : decoded.error;
        return texture;
    }
    texture.image.width = decoded.image->width;
    texture.image.height = decoded.image->height;
    texture.image.pixels = std::move(decoded.image->pixels);
    return texture;
}

Texture import_ktx2(const std::string_view bytes) {
    Texture texture;
    texture.origin.importer = "ktx2";
    texture.origin.importer_version = ktx2_importer_version;
    auto decoded = formats::decode_ktx2(bytes);
    if (!decoded.ok()) {
        texture.error = decoded.error.empty() ? "the KTX2 cannot be decoded" : decoded.error;
        return texture;
    }
    texture.image = std::move(*decoded.image);
    return texture;
}

bool texture_source(const std::string_view extension) {
    const auto kind = lower(extension);
    return kind == ".ace" || kind == ".png" || kind == ".bmp" || kind == ".tga" || kind == ".jpg" || kind == ".jpeg" || kind == ".ktx2";
}

std::optional<core::VirtualPath> resolve_texture_path(const core::Vfs& vfs, const core::VirtualPath& path) {
    const auto extension = lower(path.extension());
    const bool image = extension == ".ace" || extension == ".png" || extension == ".jpg" || extension == ".jpeg" || extension == ".tga"
        || extension == ".bmp";
    if (image) {
        std::vector<std::string> extensions{".ktx2"};
        if (extension == ".ace")
            for (const char* other : {".png", ".jpg", ".jpeg", ".tga", ".bmp"}) extensions.push_back(other);
        extensions.push_back(extension);
        for (const auto& candidate_extension : extensions) {
            const auto candidate = path.with_extension(candidate_extension);
            if (there(vfs, candidate) || detail::carries(vfs, candidate)) return candidate;
        }
        return std::nullopt;
    }
    if (there(vfs, path) || detail::carries(vfs, path)) return path;
    return std::nullopt;
}

Texture load_texture(const core::Vfs& vfs, const core::VirtualPath& path) {
    const auto resolved = resolve_texture_path(vfs, path);
    const auto target = resolved ? *resolved : path;
    if (const auto built = locate(vfs, target); built != target) {
        std::string error;
        if (const auto bytes = vfs.read(built)) {
            if (const auto c = read_container(*bytes, error); c && c->type == AssetType::texture) {
                if (auto texture = texture_from_container(*c, error); texture && texture->ok()) return std::move(*texture);
            }
        }
    }
    std::string error;
    auto bytes = vfs.read(target, &error);
    auto kind = lower(target.extension());
    if (!bytes && target != path) bytes = vfs.read(path, &error);
    if (!bytes) {
        // One a model that is not built carries.
        if (auto carried = detail::carried_image(vfs, target)) {
            bytes = std::move(carried->bytes);
            kind = carried->extension;
        } else if (target != path) {
            if (auto carried = detail::carried_image(vfs, path)) {
                bytes = std::move(carried->bytes);
                kind = carried->extension;
            }
        }
    }
    if (!bytes) {
        Texture failed;
        failed.error = error.empty() ? "cannot read " + path.str() : error;
        return failed;
    }
    // PNG, BMP, TGA, JPEG, KTX2 by their names; anything else is read as ACE, as before.
    auto texture = kind == ".ktx2"       ? import_ktx2(*bytes)
                   : kind == ".png" || kind == ".bmp" || kind == ".tga" || kind == ".jpg" || kind == ".jpeg" ? import_image(*bytes, kind)
                                                                                                    : import_ace(*bytes);
    texture.origin.source = target.key();
    return texture;
}

formats::AceDecodeResult load_texture_image(const core::Vfs& vfs, const core::VirtualPath& path) {
    // Decoded on workers: a throw (no memory, a broken file) is the
    // texture's error, not the game's end (core/guarded_job.hpp).
    return core::guarded_job(
        [&] {
            auto texture = load_texture(vfs, path);
            formats::AceDecodeResult result;
            if (texture.ok()) result.image = std::move(texture.image);
            else result.error = std::move(texture.error);
            return result;
        },
        [](const std::string& what) {
            formats::AceDecodeResult failed;
            failed.error = "exception: " + what;
            return failed;
        });
}

} // namespace openrts::assets
