// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The .orc container (docs/editor.md, 2.2): one file format for every asset
// openRTS builds or caches. A 64-byte header (magic "ORC1", the container's
// version, the asset type and its version, the importer and its version,
// the source key, the section table's size and place), then the section
// table (48 bytes a section: fourcc, compression, offset, stored and real
// size, xxh64 of the real bytes), then the sections, each at a 16-byte
// boundary so vertices, indices and texels load as they lie. A section is
// stored as it is or zstd-compressed. Little-endian throughout.

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <openrts/assets/model.hpp>
#include <openrts/core/hash.hpp>

namespace openrts::assets {

inline constexpr std::uint32_t container_magic = 0x3143524Fu; // "ORC1"
inline constexpr std::uint16_t container_version = 1;

enum class AssetType : std::uint16_t {
    model = 1,
    texture = 2,
    material = 3,
    sound = 4,
    scene = 5,
    terrain_tile = 6,
    track = 7,
    route_manifest = 8,
    blob = 9,
};

[[nodiscard]] constexpr std::uint32_t fourcc(const char (&s)[5]) {
    return static_cast<std::uint32_t>(static_cast<unsigned char>(s[0])) | static_cast<std::uint32_t>(static_cast<unsigned char>(s[1])) << 8 |
           static_cast<std::uint32_t>(static_cast<unsigned char>(s[2])) << 16 | static_cast<std::uint32_t>(static_cast<unsigned char>(s[3])) << 24;
}

struct ContainerSection {
    std::uint32_t fourcc{};
    std::string bytes;
    bool compress = true; // zstd when it makes the section smaller
};

struct Container {
    AssetType type = AssetType::blob;
    std::uint32_t type_version{};
    std::string importer; // up to 15 bytes
    std::uint32_t importer_version{};
    core::Hash128 key{};
    std::vector<ContainerSection> sections;

    [[nodiscard]] const ContainerSection* find(std::uint32_t code) const noexcept;
};

[[nodiscard]] std::string write_container(const Container& container, int zstd_level = 3);
// Nullopt with `error` on a bad magic or version, a section out of the file
// or one whose checksum does not match.
[[nodiscard]] std::optional<Container> read_container(std::string_view bytes, std::string& error);
// The header alone (no sections): to tell whether a file is still current.
[[nodiscard]] std::optional<Container> read_container_header(std::string_view bytes, std::string& error);

// A model in a container (type model, version model_container_version).
// With the .sd's data: alternative textures, lights and the pickup.
// 2: the .sd's pickup kept (PICK); 3: its ESD_Dyntrack (in DESC).
inline constexpr std::uint32_t model_container_version = 4; // 4: the vertex's second UV set, Model::second_uv
[[nodiscard]] Container model_container(const Model& model);
[[nodiscard]] std::optional<Model> model_from_container(const Container& container, std::string& error);

} // namespace openrts::assets
