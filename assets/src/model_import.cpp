// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/assets/model_import.hpp>

#include <algorithm>
#include <exception>
#include <new>
#include <stdexcept>

#include <openrts/assets/gltf_import.hpp>
#include <openrts/assets/msts_shape_import.hpp>
#include <openrts/assets/texture.hpp>

#include "model_builder.hpp"

namespace openrts::assets {

namespace {

// A path a model's file has, in parts: "." and "a/.." taken out, ".." only
// in front. `disk`: it starts at a disk's or a network's root.
struct WrittenPath {
    std::vector<std::string> parts;
    bool disk = false;
};

WrittenPath split_path(const std::string_view written) {
    std::string text = detail::as_utf8(written);
    std::replace(text.begin(), text.end(), '\\', '/');
    const auto blank = [](const char c) { return c == ' ' || c == '\t' || c == '"' || c == '\r' || c == '\n' || c == '\0'; };
    while (!text.empty() && blank(text.back())) text.pop_back();
    std::size_t start = 0;
    while (start < text.size() && blank(text[start])) ++start;
    text.erase(0, start);
    WrittenPath out;
    out.disk = !text.empty() && (text[0] == '/' || (text.size() > 1 && text[1] == ':') || text.find("://") != std::string::npos);
    for (std::size_t at = 0; at <= text.size();) {
        const auto slash = (std::min)(text.find('/', at), text.size());
        auto part = text.substr(at, slash - at);
        at = slash + 1;
        if (part.empty() || part == ".") continue;
        if (part == ".." && !out.parts.empty() && out.parts.back() != "..") out.parts.pop_back();
        else out.parts.push_back(std::move(part));
    }
    return out;
}

// A name a file can have: none of the characters Windows refuses, not one of
// its devices ("con", "nul.png": opening one waits for the console).
bool usable(const std::string_view part) {
    if (part.empty() || part.size() > 240) return false;
    for (const char c : part)
        if (static_cast<unsigned char>(c) < 0x20 || std::string_view("<>:\"|?*").find(c) != std::string_view::npos) return false;
    auto stem = detail::lower_ascii(part.substr(0, part.find('.')));
    while (!stem.empty() && stem.back() == ' ') stem.pop_back();
    if (stem == "con" || stem == "prn" || stem == "aux" || stem == "nul") return false;
    return !(stem.size() == 4 && (stem.starts_with("com") || stem.starts_with("lpt")) && stem[3] >= '0' && stem[3] <= '9');
}

bool usable_folder(const std::string_view part) { return part == ".." || usable(part); }

} // namespace

ModelFile model_file(const std::string_view name) noexcept {
    const auto dot = name.rfind('.');
    if (dot == std::string_view::npos) return ModelFile::none;
    const auto is = [&](const std::string_view extension) {
        const auto given = name.substr(dot + 1);
        return given.size() == extension.size()
            && std::equal(given.begin(), given.end(), extension.begin(), [](const char a, const char b) { return (a >= 'A' && a <= 'Z' ? a - 'A' + 'a' : a) == b; });
    };
    if (is("s")) return ModelFile::msts;
    if (is("gltf") || is("glb")) return ModelFile::gltf;
    if (is("obj")) return ModelFile::obj;
    if (is("fbx")) return ModelFile::fbx;
    return ModelFile::none;
}

const char* importer_name(const ModelFile kind) noexcept {
    switch (kind) {
    case ModelFile::msts: return "msts_shape";
    case ModelFile::gltf: return "gltf";
    case ModelFile::obj: return "obj";
    case ModelFile::fbx: return "fbx";
    case ModelFile::none: break;
    }
    return "";
}

std::uint32_t importer_version(const ModelFile kind) noexcept {
    switch (kind) {
    case ModelFile::msts: return msts_shape_importer_version;
    case ModelFile::gltf: return gltf_importer_version;
    case ModelFile::obj: return obj_importer_version;
    case ModelFile::fbx: return fbx_importer_version;
    case ModelFile::none: break;
    }
    return 0;
}

bool current_importer(const std::string_view importer, const std::uint32_t version) noexcept {
    for (const auto kind : {ModelFile::msts, ModelFile::gltf, ModelFile::obj, ModelFile::fbx})
        if (importer == importer_name(kind)) return version == importer_version(kind);
    return false;
}

std::optional<std::string> model_file_name(const std::string_view written) {
    const auto path = split_path(written);
    if (path.disk || path.parts.empty() || path.parts.back() == "..") return std::nullopt;
    std::string out;
    for (const auto& part : path.parts) {
        if (!usable_folder(part)) return std::nullopt;
        if (!out.empty()) out += '/';
        out += part;
    }
    return out;
}

std::optional<std::string> find_model_image(const std::string_view model_name, const std::string_view written,
                                            const std::function<bool(std::string_view)>& exists) {
    if (!exists) return std::nullopt;
    const auto path = split_path(written);
    if (path.parts.empty() || !usable(path.parts.back())) return std::nullopt;
    const auto& file = path.parts.back();
    // The folders it may be in.
    std::vector<std::string> folders;
    const auto add = [&](std::string folder) {
        if (std::find(folders.begin(), folders.end(), folder) == folders.end()) folders.push_back(std::move(folder));
    };
    if (!path.disk) {
        std::string folder;
        bool good = true;
        for (std::size_t i = 0; i + 1 < path.parts.size(); ++i) {
            good = good && usable_folder(path.parts[i]);
            folder += path.parts[i] + "/";
        }
        if (good) add(std::move(folder));
    }
    if (path.parts.size() >= 2 && usable(path.parts[path.parts.size() - 2])) add(path.parts[path.parts.size() - 2] + "/");
    add("");
    const auto model = detail::file_part(model_name);
    const std::string stem(model.substr(0, model.rfind('.')));
    for (const char* folder : {"textures/", "Textures/", "texture/", "tex/", "maps/", "images/"}) add(folder);
    add(stem + ".fbm/");
    add(stem + "/");
    for (const char* folder : {"../textures/", "../Textures/"}) add(folder);
    // Its own kind first, then the others openRTS reads.
    const auto dot = file.rfind('.');
    const auto name = file.substr(0, dot);
    std::vector<std::string> files;
    if (dot != std::string::npos && texture_source(file.substr(dot))) files.push_back(file);
    for (const char* extension : {".ktx2", ".png", ".jpg", ".jpeg", ".tga", ".bmp", ".ace"})
        if (files.empty() || files.front() != name + extension) files.push_back(name + extension);
    for (const auto& candidate : files)
        for (const auto& folder : folders)
            if (exists(folder + candidate)) return folder + candidate;
    return std::nullopt;
}

ModelImport import_model(const ModelFile kind, const std::string_view bytes, const std::string_view name, const ModelFileReader& read,
                         const ModelImportOptions& options) {
    ModelImport out;
    try {
        switch (kind) {
        case ModelFile::gltf: return import_gltf(bytes, name, read, options);
        case ModelFile::obj: return import_obj(bytes, name, read, options);
        case ModelFile::fbx: return import_fbx(bytes, name, read, options);
        case ModelFile::msts:
        case ModelFile::none: break;
        }
        detail::fail(out, ImportText::damaged);
    } catch (const std::bad_alloc&) {
        detail::fail(out, ImportText::too_big);
    } catch (const std::length_error&) {
        detail::fail(out, ImportText::too_big);
    } catch (const std::exception&) {
        detail::fail(out, ImportText::damaged);
    }
    out.model.origin.importer = importer_name(kind);
    out.model.origin.importer_version = importer_version(kind);
    return out;
}

std::array<float, 3> model_size(const Model& model) noexcept {
    std::array<float, 3> size{};
    for (std::size_t c = 0; c < 3; ++c) size[c] = (std::max)(0.0f, model.bounds_high[c] - model.bounds_low[c]);
    return size;
}

std::size_t triangle_count(const Model& model) noexcept {
    std::uint8_t nearest = 255;
    for (const auto& draw : model.draws) nearest = (std::min)(nearest, draw.level);
    std::size_t count = 0;
    for (const auto& draw : model.draws)
        if (draw.level == nearest) count += draw.index_count / 3;
    return count;
}

} // namespace openrts::assets
