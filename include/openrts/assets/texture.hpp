// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// openRTS's own texture (docs/editor.md, 2.2): an image as the renderer
// takes it, whatever file it came from. ACE as it is (its RGBA8, its own mip
// levels, a DXT1's blocks, openRTS's block-compressed levels), PNG, BMP and
// TGA as RGBA8; a built one from `<file>.orc` (assets::locate). The renderer
// compresses it further as its settings say (renderer/bc7.hpp).

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include <openrts/core/hash.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/formats/ace_file.hpp>

namespace openrts::assets {

struct Container;

inline constexpr std::uint32_t ace_importer_version = 1;
inline constexpr std::uint32_t image_importer_version = 1;
inline constexpr std::uint32_t ktx2_importer_version = 1;
inline constexpr std::uint32_t texture_container_version = 1;

struct TextureOrigin {
    std::string importer; // "ace", "image"
    std::uint32_t importer_version{};
    core::Hash128 key{};
    std::string source;
};

struct Texture {
    formats::AceRgbaImage image;
    TextureOrigin origin;
    std::string error;

    [[nodiscard]] bool ok() const noexcept { return error.empty() && image.width > 0 && image.height > 0; }
};

// The importers, from a file's bytes.
[[nodiscard]] Texture import_ace(std::string_view bytes);
// PNG, BMP or TGA by `extension` (".png", any case): RGBA8, no mip levels
// (the renderer makes them).
[[nodiscard]] Texture import_image(std::string_view bytes, std::string_view extension);
// A KTX 2.0 texture: GPU blocks (BC1..BC7) or RGBA8, its levels.
[[nodiscard]] Texture import_ktx2(std::string_view bytes);
// Whether `extension` is a texture file an importer reads.
[[nodiscard]] bool texture_source(std::string_view extension);

// Where a texture named `path` is found while both formats live together:
// a `.ktx2` of the same name beside the file wins over `.ace` (and over the
// other image files a legacy `.ace` name may have been converted to); the
// original path is the fallback. Likewise a built `<file>.orc` counts.
// nullopt when none of them is there (nor carried by an unbuilt model).
[[nodiscard]] std::optional<core::VirtualPath> resolve_texture_path(const core::Vfs& vfs, const core::VirtualPath& path);

// The texture `path`: built beside it (`<path>.orc`), else imported by its
// extension; a `.ktx2` beside an `.ace` of the same name is taken first
// (resolve_texture_path). `error` says what went wrong.
[[nodiscard]] Texture load_texture(const core::Vfs& vfs, const core::VirtualPath& path);

// load_texture as the decoders give it (formats::decode_ace_rgba's form):
// for the code that takes an ACE's image.
[[nodiscard]] formats::AceDecodeResult load_texture_image(const core::Vfs& vfs, const core::VirtualPath& path);

// A texture in a container (type texture, version texture_container_version).
[[nodiscard]] Container texture_container(const Texture& texture);
[[nodiscard]] std::optional<Texture> texture_from_container(const Container& container, std::string& error);

} // namespace openrts::assets
