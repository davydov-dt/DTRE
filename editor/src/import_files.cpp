// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "import_files.hpp"

#include <openrts/assets/thumbnail.hpp>
#include <openrts/core/core.hpp>
#include <openrts/core/virtual_path.hpp>
#include <openrts/ui/text.hpp>

#include "material_library.hpp"
#include "project_work.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <exception>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <new>
#include <numbers>
#include <set>
#include <string_view>
#include <thread>
#include <utility>

namespace openrts::editor {

namespace fs = std::filesystem;
using assets::ImportMessage;
using assets::ImportText;
using ui::tr;
using ui::trf;

namespace {

constexpr const char* settings_suffix = ".import.json5";
constexpr const char* material_suffix = ".material.json5";
constexpr std::size_t most_files = 20000;

std::string utf8(const fs::path& path) {
    const auto text = path.generic_u8string();
    return {text.begin(), text.end()};
}
// "": no path (not UTF-8: a name written in a file may be anything).
fs::path from_utf8(const std::string_view text) {
    try {
        return fs::path(std::u8string(text.begin(), text.end()));
    } catch (const std::exception&) {
        return {};
    }
}
fs::path beside(const fs::path& file, const std::string_view suffix) {
    auto out = file;
    out += from_utf8(suffix);
    return out;
}
std::string extension_of(const fs::path& file) { return core::fold_case(utf8(file.extension())); }
// Of the files a model is made of: a picture, not its materials or its bytes.
bool image_file(const fs::path& file) {
    const auto extension = extension_of(file);
    return extension != ".mtl" && extension != ".bin";
}

bool there(const fs::path& file) {
    std::error_code ec;
    return !file.empty() && fs::is_regular_file(file, ec);
}
bool stopped(const ImportProgress* progress) { return progress && progress->cancel.load(); }

bool same_bytes(const fs::path& a, const fs::path& b) {
    std::error_code ec;
    if (fs::equivalent(a, b, ec)) return true;
    const auto size = fs::file_size(a, ec);
    if (ec || size != fs::file_size(b, ec) || ec) return false;
    std::ifstream first(a, std::ios::binary), second(b, std::ios::binary);
    std::vector<char> one(std::size_t{1} << 18), two(one.size());
    while (first && second) {
        first.read(one.data(), static_cast<std::streamsize>(one.size()));
        second.read(two.data(), static_cast<std::streamsize>(two.size()));
        if (first.gcount() != second.gcount() || !std::equal(one.begin(), one.begin() + first.gcount(), two.begin())) return false;
    }
    return first.eof() && second.eof();
}

// ---- The picture ------------------------------------------------------------

// A person 1.75 m tall at `feet`, for the model's size: a few rounded parts.
void add_person(assets::Model& model, const std::array<float, 3>& feet, const std::uint32_t image) {
    std::uint8_t level = 255;
    for (const auto& draw : model.draws) level = (std::min)(level, draw.level);
    const auto node = static_cast<std::int32_t>(model.nodes.size());
    model.nodes.push_back({.values = {1, 0, 0, 0, 1, 0, 0, 0, 1, feet[0], feet[1], feet[2]}, .name = "person"});
    model.parents.resize(model.nodes.size(), -1);
    assets::Material material{.name = "person", .shader = "TexDiff", .textures = {{.image = image}}, .texture_count = 1, .vertex_state = true, .node = node};
    model.materials.push_back(std::move(material));
    const auto first = static_cast<std::uint32_t>(model.indices.size());
    struct Part {
        float x, y, z, wide, high, deep; // its middle and its half sizes
    };
    constexpr Part parts[] = {
        {0.0f, 1.635f, 0.0f, 0.085f, 0.115f, 0.10f}, // the head
        {0.0f, 1.49f, 0.0f, 0.055f, 0.08f, 0.055f},  // the neck
        {0.0f, 1.21f, 0.0f, 0.205f, 0.285f, 0.12f},  // the chest
        {0.0f, 0.93f, 0.0f, 0.165f, 0.16f, 0.12f},   // the hips
        {-0.095f, 0.46f, 0.0f, 0.085f, 0.48f, 0.095f},   {0.095f, 0.46f, 0.0f, 0.085f, 0.48f, 0.095f},
        {-0.255f, 1.10f, 0.0f, 0.052f, 0.34f, 0.06f},    {0.255f, 1.10f, 0.0f, 0.052f, 0.34f, 0.06f},
        {-0.095f, 0.045f, 0.06f, 0.055f, 0.045f, 0.13f}, {0.095f, 0.045f, 0.06f, 0.055f, 0.045f, 0.13f},
    };
    constexpr std::uint32_t round = 14, high = 9;
    constexpr float pi = std::numbers::pi_v<float>;
    for (const auto& part : parts) {
        const auto base = static_cast<std::uint32_t>(model.vertices.size());
        for (std::uint32_t i = 0; i <= high; ++i)
            for (std::uint32_t j = 0; j <= round; ++j) {
                const float up = pi * static_cast<float>(i) / high, turn = 2.0f * pi * static_cast<float>(j) / round;
                const std::array<float, 3> ball{std::sin(up) * std::cos(turn), std::cos(up), std::sin(up) * std::sin(turn)};
                assets::Vertex vertex{};
                vertex.position[0] = part.x + ball[0] * part.wide;
                vertex.position[1] = part.y + ball[1] * part.high;
                vertex.position[2] = part.z + ball[2] * part.deep;
                const std::array<float, 3> n{ball[0] / part.wide, ball[1] / part.high, ball[2] / part.deep};
                const float length = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
                for (std::size_t k = 0; k < 3; ++k) vertex.normal[k] = n[k] / length;
                model.vertices.push_back(vertex);
            }
        for (std::uint32_t i = 0; i < high; ++i)
            for (std::uint32_t j = 0; j < round; ++j) {
                const auto a = base + i * (round + 1) + j, b = a + round + 1;
                for (const auto index : {a, a + 1, b, a + 1, b + 1, b}) model.indices.push_back(index);
            }
    }
    model.draws.push_back({.first_index = first, .index_count = static_cast<std::uint32_t>(model.indices.size()) - first,
                           .material = static_cast<std::uint32_t>(model.materials.size() - 1), .node = node, .level = level});
}

std::vector<std::uint8_t> picture_of(assets::ModelImport&& made, const fs::path& folder) {
    auto model = std::move(made.model);
    if (model.draws.empty()) return {};
    std::vector<assets::PreviewMap> maps(model.images.size());
    for (const auto& material : model.materials) {
        const auto* slot = material.drawn_texture();
        if (!slot || slot->image >= maps.size() || maps[slot->image]) continue;
        const auto& name = model.images[slot->image];
        const auto carried = std::find_if(made.embedded.begin(), made.embedded.end(), [&](const assets::ImportedImage& each) { return each.name == name; });
        maps[slot->image] = carried != made.embedded.end() ? read_map(carried->bytes, carried->extension) : read_map(folder / from_utf8(name));
    }
    std::vector<assets::ThumbnailTexture> textures;
    for (const auto& map : maps) textures.push_back(map ? assets::ThumbnailTexture{map.width, map.height, map.pixels->data()} : assets::ThumbnailTexture{});
    // In front of it at the picture's right; beside a cup or a mountain it
    // says nothing.
    static constexpr std::uint8_t blue[] = {104, 158, 224, 255};
    const auto& low = model.bounds_low;
    const auto& high = model.bounds_high;
    const float largest = (std::max)({high[0] - low[0], high[1] - low[1], high[2] - low[2]});
    if (largest >= 0.4f && largest <= 150.0f) {
        textures.push_back({1, 1, blue});
        const float aside = (std::min)(0.45f, (high[0] - low[0]) * 0.5f);
        add_person(model, {low[0] + aside, low[1], high[2] + 0.55f}, static_cast<std::uint32_t>(textures.size() - 1));
    }
    return assets::model_thumbnail(model, textures, model_picture_size);
}

// Its origin aside from it, or in its very middle (as a program makes a new
// box): put down at a place it would stand beside it or half in the ground.
// A foundation under the ground, a wagon on its rails are as they should be.
bool off_ground(const assets::Model& model) {
    if (!model.wheels.empty()) return false;
    const auto& low = model.bounds_low;
    const auto& high = model.bounds_high;
    for (const std::size_t c : {std::size_t{0}, std::size_t{2}}) {
        const float reach = (high[c] - low[c]) * 0.05f + 0.05f;
        if (low[c] > reach || high[c] < -reach) return true;
    }
    const float tall = high[1] - low[1];
    return tall > 0.0f && std::abs(low[1] + high[1]) < 0.005f * tall;
}

void read_into(ModelOnDisk& out, const bool picture, const std::optional<project::ImportSettings>& given) {
    const auto name = utf8(out.file.filename());
    if (given) {
        out.settings = *given;
        out.own_settings = true;
    } else if (const auto text = read_text(beside(out.file, settings_suffix))) {
        std::string error;
        if (auto parsed = project::parse_import_settings(*text, error)) {
            out.settings = std::move(*parsed);
            out.own_settings = true;
        }
    }
    const auto bytes = read_text(out.file);
    if (!bytes) {
        out.failure = ImportMessage{ImportText::unreadable, {}};
        return;
    }
    const auto folder = out.file.parent_path();
    const auto place = [&](const std::string_view each) {
        const auto relative = from_utf8(each);
        return relative.empty() ? fs::path() : folder / relative;
    };
    auto options = project::model_import_options(out.settings);
    options.exists = [&](const std::string_view each) { return there(place(each)); };
    auto made = assets::import_model(assets::model_file(name), *bytes, name, [&](const std::string_view each) { return read_text(place(each)); }, options);
    if (!made.ok()) {
        out.failure = made.failure ? *made.failure : ImportMessage{ImportText::damaged, {}};
        return;
    }
    for (auto& each : made.warnings) {
        // The card itself shows the unit and which way is up.
        if (each.text == ImportText::unit_metres || each.text == ImportText::unit_centimetres || each.text == ImportText::unit_millimetres || each.text == ImportText::up_is_z)
            continue;
        out.notes.push_back(std::move(each));
    }
    for (const auto& each : made.files)
        if (each.found) out.files.push_back(each.name);
    out.unit = made.unit;
    out.unit_guessed = made.unit_guessed;
    out.up = made.up;
    out.size = assets::model_size(made.model);
    out.triangles = assets::triangle_count(made.model);
    // Its pictures, beside it and in it, but not those made for a plain colour.
    out.images = static_cast<std::size_t>(std::count_if(made.files.begin(), made.files.end(), [](const auto& each) { return each.found && image_file(from_utf8(each.name)); })
                                          + std::count_if(made.embedded.begin(), made.embedded.end(), [&](const auto& each) { return !each.name.starts_with(name + ".colour"); }));
    if (!out.own_settings) {
        // What was guessed stays so when the model is exported again.
        if (made.unit_guessed) out.settings.unit = made.unit;
        if (made.up_guessed) out.settings.up = made.up;
        out.settings.on_ground = off_ground(made.model);
    }
    if (!picture) return;
    try {
        out.picture = picture_of(std::move(made), folder);
    } catch (const std::exception&) {
        out.picture.clear(); // no memory for its textures: no picture
    }
}

} // namespace

// ---- Reading ----------------------------------------------------------------

ModelOnDisk read_model(const fs::path& file, const bool picture, const std::optional<project::ImportSettings>& settings) {
    ModelOnDisk out{.file = file};
    try {
        read_into(out, picture, settings);
    } catch (const std::bad_alloc&) {
        out.failure = ImportMessage{ImportText::too_big, {}};
    } catch (const std::exception&) {
        out.failure = ImportMessage{ImportText::damaged, {}};
    }
    return out;
}

bool foreign_model(const fs::path& file) {
    const auto kind = assets::model_file(extension_of(file));
    return kind == assets::ModelFile::gltf || kind == assets::ModelFile::obj || kind == assets::ModelFile::fbx;
}

std::string import_words(const ImportMessage& message) { return assets::fill_import_text(tr(assets::import_text(message.text)), message.values); }

std::string import_sentence(const ImportMessage& message) {
    auto out = import_words(message);
    const std::string_view words = tr(assets::import_text(message.text));
    if (out.empty() || words.starts_with('%')) return out; // a file's name stays as it is
    const auto byte = [&](const std::size_t i) { return i < out.size() ? static_cast<unsigned char>(out[i]) : 0u; };
    if (byte(0) >= 'a' && byte(0) <= 'z') {
        out[0] = static_cast<char>(byte(0) - 'a' + 'A');
    } else if (byte(0) == 0xD0 && byte(1) >= 0xB0 && byte(1) <= 0xBF) { // а..п
        out[1] = static_cast<char>(byte(1) - 0x20);
    } else if (byte(0) == 0xD1 && byte(1) >= 0x80 && byte(1) <= 0x8F) { // р..я
        out[0] = static_cast<char>(0xD0);
        out[1] = static_cast<char>(byte(1) + 0x20);
    }
    return out;
}

namespace {

// Why a file is not taken by its name alone: another program's own scene, an
// archive.
std::optional<ImportMessage> not_ours(const fs::path& file) {
    static constexpr const char* scenes[] = {".blend", ".max", ".3ds", ".ma", ".mb", ".c4d", ".skp", ".dae", ".stl", ".ply", ".usd", ".usda", ".usdc", ".usdz",
                                             ".lwo", ".x3d", ".wrl", ".dxf", ".dwg", ".step", ".stp", ".iges", ".igs", ".3dm", ".abc", ".ztl", ".gmax", ".b3d"};
    static constexpr const char* archives[] = {".zip", ".rar", ".7z", ".gz", ".tar", ".xz"};
    const auto extension = extension_of(file);
    const auto is = [&](const char* each) { return extension == each; };
    if (std::any_of(std::begin(scenes), std::end(scenes), is)) return ImportMessage{ImportText::other_program, {extension}};
    if (std::any_of(std::begin(archives), std::end(archives), is)) return ImportMessage{ImportText::archive, {}};
    return std::nullopt;
}

ImportGroup refused(const fs::path& path, ImportMessage why) {
    ImportGroup out{.source = path};
    ModelOnDisk model{.file = path, .failure = std::move(why)};
    out.models.push_back({.to = utf8(path.filename()), .model = std::move(model)});
    return out;
}

// Of a file outside the model's folder: an image, a .mtl or a .bin, not far
// off (a downloaded file may name any of the disk's).
bool may_come(const fs::path& relative) {
    const auto up = std::count(relative.begin(), relative.end(), fs::path(".."));
    if (up == 0) return true;
    static constexpr const char* kinds[] = {".png", ".jpg", ".jpeg", ".tga", ".bmp", ".ace", ".mtl", ".bin"};
    const auto extension = extension_of(relative);
    return up <= 3 && std::any_of(std::begin(kinds), std::end(kinds), [&](const char* each) { return extension == each; });
}

// The model's files where they go: as they lie round it.
std::vector<FileToCopy> files_round(ModelOnDisk& model, std::vector<ImportMessage>& left) {
    const auto folder = model.file.parent_path();
    const auto name = utf8(model.file.filename());
    std::vector<fs::path> inside, outside; // relative to its folder
    for (const auto& each : model.files) {
        const auto relative = from_utf8(each).lexically_normal();
        if (relative.empty() || relative.is_absolute() || relative.has_root_name() || !may_come(relative)) {
            left.push_back({ImportText::left_behind, {each}});
            continue;
        }
        auto& list = *relative.begin() == ".." ? outside : inside;
        if (std::find(list.begin(), list.end(), relative) == list.end()) list.push_back(relative);
    }
    std::vector<FileToCopy> out{{.from = model.file, .to = name}};
    const auto add = [&](const fs::path& relative, const std::string& to) {
        out.push_back({.from = (folder / relative).lexically_normal(), .to = to});
        // An image's own material comes with it.
        if (!image_file(relative)) return;
        const auto from = out.back().from;
        const auto its = beside(from.parent_path() / from.stem(), material_suffix);
        if (there(its)) out.push_back({.from = its, .to = to.empty() ? to : utf8(beside(from_utf8(to).parent_path() / relative.stem(), material_suffix))});
    };
    for (const auto& relative : inside) add(relative, utf8(relative));
    for (const char* suffix : {settings_suffix, material_suffix})
        if (const auto own = beside(model.file, suffix); there(own)) out.push_back({.from = own, .to = name + suffix});
    if (outside.empty()) return out;
    // Images from outside: into textures/ beside it, if it finds them there.
    std::set<std::string> names;
    bool images = true;
    for (const auto& relative : inside) names.insert(core::fold_case(utf8(relative.filename())));
    for (const auto& relative : outside) images = images && image_file(relative) && names.insert(core::fold_case(utf8(relative.filename()))).second;
    if (images) {
        const auto kept = out.size();
        for (const auto& relative : outside) add(relative, "textures/" + utf8(relative.filename()));
        std::map<std::string, const FileToCopy*> by_name;
        for (const auto& each : out) by_name.emplace(core::fold_case(each.to), &each);
        const auto from = [&](const std::string_view each) -> const FileToCopy* {
            const auto at = by_name.find(core::fold_case(utf8(from_utf8(each).lexically_normal())));
            return at == by_name.end() ? nullptr : at->second;
        };
        auto options = project::model_import_options(model.settings);
        options.exists = [&](const std::string_view each) { return from(each) != nullptr; };
        const auto bytes = read_text(model.file);
        const auto again = assets::import_model(assets::model_file(name), bytes.value_or(std::string{}), name, [&](const std::string_view each) {
            const auto* file = from(each);
            return file ? read_text(file->from) : std::nullopt;
        }, options);
        const auto found = std::count_if(again.files.begin(), again.files.end(), [](const auto& each) { return each.found; });
        if (again.ok() && static_cast<std::size_t>(found) >= inside.size() + outside.size()) return out;
        out.resize(kept);
    }
    // Else as they lie: the folder they all are in, the model below it.
    std::ptrdiff_t up = 0;
    for (const auto& relative : outside) up = (std::max)(up, std::count(relative.begin(), relative.end(), fs::path("..")));
    auto top = folder;
    for (std::ptrdiff_t i = 0; i < up && top.has_parent_path(); ++i) top = top.parent_path();
    for (const auto& relative : outside) add(relative, {});
    for (auto& each : out) each.to = utf8(each.from.lexically_relative(top));
    return out;
}

std::string free_name(const std::string& wanted, const std::function<bool(const std::string&)>& taken) {
    if (!taken(wanted)) return wanted;
    for (int n = 2; n < 10000; ++n)
        if (auto name = wanted + " (" + std::to_string(n) + ")"; !taken(name)) return name;
    return wanted;
}

// The guessed settings as the file beside the model.
void write_settings(ImportGroup& group, const std::string& to, const ModelOnDisk& model) {
    if (model.own_settings) return;
    auto text = project::import_settings_text(model.settings);
    if (!text.empty()) group.files.push_back({.from = {}, .to = to + settings_suffix, .text = std::move(text)});
}

struct Folder {
    std::vector<fs::path> files, models, scenes; // scenes: other programs' and archives
    std::map<std::string, std::size_t> kinds;    // of the files, by drop_kind
    bool too_many = false;
};
Folder look_into(const fs::path& path, const ImportProgress* progress) {
    Folder out;
    std::error_code ec;
    for (auto it = fs::recursive_directory_iterator(path, fs::directory_options::skip_permission_denied, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        if (stopped(progress)) return out;
        std::error_code unread;
        std::string name;
        try {
            name = core::fold_case(utf8(it->path().filename()));
        } catch (const std::exception&) {
            continue; // a name that is no text
        }
        // The systems' own: .git, .DS_Store, __MACOSX (with "._wagon.fbx").
        if (name.starts_with(".") || name == "__macosx") {
            if (it->is_directory(unread)) it.disable_recursion_pending();
            continue;
        }
        if (!it->is_regular_file(unread) || name == "thumbs.db" || name == "desktop.ini") continue;
        if (not_ours(it->path())) {
            out.scenes.push_back(it->path());
            continue;
        }
        if (out.files.size() >= most_files) {
            out.too_many = true;
            return out;
        }
        out.files.push_back(it->path());
        if (foreign_model(it->path())) out.models.push_back(it->path());
        ++out.kinds[drop_kind(it->path())];
    }
    std::sort(out.models.begin(), out.models.end());
    return out;
}

} // namespace

ImportPlan plan_import(const std::vector<fs::path>& dropped, ImportProgress* progress) {
    ImportPlan out;
    std::vector<fs::path> others;
    std::map<std::string, fs::path> names; // of the groups' folders (and the lone files), where each is from
    std::error_code ec;
    const auto count = [&](const std::size_t models) {
        if (progress) progress->total += models;
    };
    const auto next = [&] {
        if (progress) ++progress->done;
    };
    // What there is first, so that the count is known.
    std::map<fs::path, Folder> folders;
    for (const auto& path : dropped) {
        if (stopped(progress)) return out;
        if (fs::is_directory(path, ec)) count(folders.emplace(path, look_into(path, progress)).first->second.models.size());
        else if (foreign_model(path)) count(1);
    }
    for (const auto& path : dropped) {
        if (stopped(progress)) return out;
        if (const auto at = folders.find(path); at != folders.end()) {
            auto& folder = at->second;
            if (folder.too_many) {
                out.groups.push_back(refused(path, {ImportText::too_many_files, {std::to_string(most_files)}}));
                continue;
            }
            if (folder.models.empty()) {
                if (folder.files.empty() && folder.scenes.empty()) continue; // empty
                if (!folder.scenes.empty() && !folder.kinds.contains("models")) {
                    out.groups.push_back(refused(path, *not_ours(folder.scenes.front())));
                    continue;
                }
                // Images, sounds, MSTS's shapes: where most of them go.
                const auto most = std::max_element(folder.kinds.begin(), folder.kinds.end(), [](const auto& a, const auto& b) { return a.second < b.second; });
                out.rest[folder.kinds.contains("models") ? "models" : most->first].push_back(path);
                continue;
            }
            ImportGroup group{.source = path};
            const auto wanted = utf8(path.filename().empty() ? path.parent_path().filename() : path.filename());
            group.folder = free_name(wanted.empty() ? std::string("models") : wanted, [&](const std::string& name) { return names.contains(core::fold_case(name)); });
            names.emplace(core::fold_case(group.folder), path);
            // A model that does not read is not copied, nor its settings.
            std::set<std::string> left;
            for (const auto& model : folder.models) {
                if (stopped(progress)) return out;
                auto read = read_model(model, false);
                next();
                const auto to = utf8(model.lexically_relative(path));
                if (read.failure) {
                    for (const char* suffix : {"", settings_suffix, material_suffix}) left.insert(core::fold_case(to + suffix));
                } else {
                    write_settings(group, to, read);
                }
                group.models.push_back({.to = to, .model = std::move(read)});
            }
            for (const auto& file : folder.files)
                if (auto to = utf8(file.lexically_relative(path)); !left.contains(core::fold_case(to))) group.files.push_back({.from = file, .to = std::move(to)});
            if (!folder.scenes.empty()) {
                std::string said;
                for (std::size_t i = 0; i < folder.scenes.size() && i < 3; ++i) said += (i > 0 ? ", " : "") + utf8(folder.scenes[i].filename());
                if (folder.scenes.size() > 3) said += ", ...";
                group.models.front().left.push_back({ImportText::files_left, {said}});
            }
            out.groups.push_back(std::move(group));
        } else if (foreign_model(path)) {
            auto model = read_model(path, false);
            next();
            if (model.failure) {
                auto why = std::move(*model.failure);
                out.groups.push_back(refused(path, std::move(why)));
                continue;
            }
            ImportGroup group{.source = path};
            std::vector<ImportMessage> left;
            group.files = files_round(model, left);
            const auto file = utf8(path.filename());
            const auto from = path.parent_path();
            const auto taken = [&](const std::string& name) {
                const auto its = names.find(core::fold_case(name));
                return its != names.end() && its->second != from;
            };
            // Files of its own: a folder of its own. Two models of one folder
            // with one name (wagon.obj, wagon.fbx) share it.
            const bool alone = std::all_of(group.files.begin(), group.files.end(), [&](const FileToCopy& each) { return each.to.starts_with(file); });
            const bool by_itself = alone && !taken(file); // (two alone of one name: the second in a folder)
            const auto name = by_itself ? file : free_name(utf8(path.stem()), taken);
            names.emplace(core::fold_case(name), from);
            const auto to = group.files.front().to;
            write_settings(group, to, model);
            if (!by_itself) group.folder = name;
            group.models.push_back({.to = to, .model = std::move(model), .left = std::move(left)});
            out.groups.push_back(std::move(group));
        } else if (auto why = not_ours(path)) {
            out.groups.push_back(refused(path, std::move(*why)));
        } else {
            others.push_back(path);
        }
    }
    // What a model has taken along is not copied again by itself.
    std::set<std::string> along;
    const auto key = [](const fs::path& path) { return core::fold_case(utf8(path.lexically_normal())); };
    for (const auto& group : out.groups)
        for (const auto& file : group.files)
            if (!file.from.empty()) along.insert(key(file.from));
    for (auto& path : others)
        if (!along.contains(key(path))) out.rest[drop_kind(path)].push_back(std::move(path));
    return out;
}

std::vector<std::string> taken_names(const ImportGroup& group, const fs::path& folder) {
    std::vector<std::string> out;
    const auto place = folder / from_utf8(group.folder);
    for (const auto& file : group.files) {
        // (The settings beside a model there already are its own: kept.)
        if (file.text) continue;
        if (const auto to = place / from_utf8(file.to); there(to) && !same_bytes(file.from, to)) out.push_back(file.to);
    }
    return out;
}

void renumber(ImportGroup& group, const fs::path& folder) {
    std::error_code ec;
    if (!group.folder.empty()) {
        group.folder = free_name(group.folder, [&](const std::string& name) { return fs::exists(folder / from_utf8(name), ec); });
        return;
    }
    if (group.models.empty()) return;
    const auto was = group.models.front().to;
    const auto now = utf8(numbered_copy(folder / from_utf8(was)).filename());
    for (auto& file : group.files)
        if (file.to.starts_with(was)) file.to = now + file.to.substr(was.size());
    group.models.front().to = now;
}

// ---- The files put in -------------------------------------------------------

namespace {

// Moved; a file another program or the build has open for a moment is waited
// for.
bool move_file(const fs::path& from, const fs::path& to, std::string& error) {
    std::error_code ec;
    fs::create_directories(to.parent_path(), ec);
    for (int i = 0; i < 20; ++i) {
        fs::rename(from, to, ec);
        if (!ec) return true;
        if (ec == std::errc::cross_device_link) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
    }
    if (ec == std::errc::cross_device_link) {
        // Another disk (a folder linked there): copied, then deleted.
        fs::copy_file(from, to, fs::copy_options::overwrite_existing, ec);
        if (!ec) fs::remove(from, ec);
        if (!ec) return true;
    }
    error = trf("%s cannot be moved: another program has it open", utf8(from.filename()).c_str());
    return false;
}

fs::path kept(const PlacedFiles& placed, const std::size_t i, const bool old) { return placed.keep / (std::to_string(i) + (old ? ".old" : ".new")); }

// File `i` taken out (what it replaced back in its place), or put in.
bool swap_file(const PlacedFiles& placed, const std::size_t i, const bool out, std::string& error) {
    const auto& place = placed.files[i];
    const auto leaves = kept(placed, i, !out), comes = kept(placed, i, out);
    const bool had = there(place);
    if (had && !move_file(place, leaves, error)) return false;
    if (!there(comes) || move_file(comes, place, error)) return true;
    std::string again;
    if (had) (void)move_file(leaves, place, again);
    return false;
}

void remove_folders(const PlacedFiles& placed) {
    std::error_code ec;
    for (const auto& folder : placed.folders) fs::remove(folder, ec); // (one with files in it stays)
}

// A copy in pieces: stopped in the middle of a big one. Its time is now, and
// it is no read-only file when that one is.
bool copy_in_pieces(const fs::path& from, const fs::path& to, ImportProgress* progress, std::error_code& ec) {
    ec.clear();
    std::ifstream in(from, std::ios::binary);
    std::ofstream out(to, std::ios::binary | std::ios::trunc);
    if (!in || !out) {
        ec = std::make_error_code(!in ? std::errc::permission_denied : std::errc::io_error);
        return false;
    }
    std::vector<char> piece(std::size_t{1} << 20);
    while (in) {
        if (stopped(progress)) return false;
        in.read(piece.data(), static_cast<std::streamsize>(piece.size()));
        out.write(piece.data(), in.gcount());
        if (!out) break;
        if (progress) progress->done += static_cast<std::uint64_t>(in.gcount());
    }
    out.close();
    if (out && in.eof()) return true;
    ec = std::make_error_code(std::errc::io_error);
    return false;
}

} // namespace

std::optional<PlacedFiles> put_files(const std::vector<FileToCopy>& files, const fs::path& folder, const fs::path& keep, std::string& error, ImportProgress* progress) {
    PlacedFiles out{.keep = keep};
    std::error_code ec;
    if (progress) {
        std::uint64_t bytes = 0;
        for (const auto& file : files) {
            const auto size = file.text ? 0 : fs::file_size(file.from, ec);
            if (!ec) bytes += size;
        }
        progress->done = 0;
        progress->total = bytes;
    }
    fs::create_directories(keep, ec);
    // Copied aside first (a disk that is full, a file that does not read:
    // the project is as it was), then put in their places.
    const auto give_up = [&]() -> std::optional<PlacedFiles> {
        fs::remove_all(keep, ec);
        return std::nullopt;
    };
    std::set<std::string> seen;
    for (const auto& file : files) {
        if (stopped(progress)) return give_up();
        const auto place = (folder / from_utf8(file.to)).lexically_normal();
        if (!seen.insert(core::fold_case(utf8(place))).second) continue;
        if (there(place) && (file.text || same_bytes(file.from, place))) continue;
        if (fs::is_directory(place, ec)) {
            error = trf("%s cannot be written", utf8(place.filename()).c_str());
            return give_up();
        }
        const auto aside = keep / (std::to_string(out.files.size()) + ".new");
        if (file.text) {
            std::ofstream made(aside, std::ios::binary);
            made << *file.text;
            made.close();
            if (!made) {
                error = trf("%s cannot be written", utf8(place.filename()).c_str());
                return give_up();
            }
        } else if (!copy_in_pieces(file.from, aside, progress, ec)) {
            if (ec) error = trf("%s cannot be copied", utf8(file.from.filename()).c_str());
            return give_up();
        }
        out.files.push_back(place);
        for (auto its = place.parent_path(); its.has_relative_path() && !fs::exists(its, ec); its = its.parent_path())
            if (std::find(out.folders.begin(), out.folders.end(), its) == out.folders.end()) out.folders.push_back(its);
    }
    std::sort(out.folders.begin(), out.folders.end(), [](const fs::path& a, const fs::path& b) { return a.native().size() > b.native().size(); });
    if (put_back(out, error)) return out;
    // Not put in, and what it replaced back in its place; one that would not go back is not thrown away.
    bool left = false;
    for (std::size_t i = 0; i < out.files.size(); ++i) left |= there(kept(out, i, true));
    if (!left) return give_up();
    for (std::size_t i = 0; i < out.files.size(); ++i) fs::remove(kept(out, i, false), ec);
    error += ". " + trf("The former files are in %s", utf8(keep).c_str());
    return std::nullopt;
}

bool take_out(PlacedFiles& placed, std::string& error) {
    if (!placed.in) return true;
    for (std::size_t i = placed.files.size(); i-- > 0;) {
        if (swap_file(placed, i, true, error)) continue;
        std::string again;
        for (std::size_t j = i + 1; j < placed.files.size(); ++j) (void)swap_file(placed, j, false, again);
        return false;
    }
    placed.in = false;
    remove_folders(placed);
    return true;
}

bool put_back(PlacedFiles& placed, std::string& error) {
    if (placed.in) return true;
    for (std::size_t i = 0; i < placed.files.size(); ++i) {
        if (swap_file(placed, i, false, error)) continue;
        std::string again;
        for (std::size_t j = i; j-- > 0;) (void)swap_file(placed, j, true, again);
        remove_folders(placed);
        return false;
    }
    placed.in = true;
    return true;
}

// ---- Numbers to read --------------------------------------------------------

std::string length_text(const float metres) {
    const auto number = [](const float value, const int digits) {
        char text[48];
        std::snprintf(text, sizeof text, "%.*f", digits, static_cast<double>(value));
        std::string out = text;
        if (ui::ui_language() == ui::UiLanguage::russian) std::replace(out.begin(), out.end(), '.', ',');
        return out;
    };
    if (!(metres >= 0.0f) || !std::isfinite(metres)) return "-";
    if (metres >= 1e6f) return trf("%s km", count_text(static_cast<std::size_t>((std::min)(metres * 1e-3f, 1e15f))).c_str());
    if (metres >= 999.5f) return trf("%s m", count_text(static_cast<std::size_t>(std::lround(metres))).c_str());
    if (metres >= 99.5f) return trf("%s m", number(metres, 0).c_str());
    if (metres >= 0.995f) return trf("%s m", number(metres, 1).c_str());
    if (metres >= 0.0095f) return trf("%s cm", number(metres * 100.0f, 0).c_str());
    return trf("%s mm", number(metres * 1000.0f, metres >= 0.00095f || metres == 0.0f ? 0 : 2).c_str());
}

std::string count_text(const std::size_t count) {
    auto out = std::to_string(count);
    const char* between = ui::ui_language() == ui::UiLanguage::russian ? " " : ",";
    for (std::size_t at = out.size(); at > 3; at -= 3) out.insert(at - 3, between);
    return out;
}

} // namespace openrts::editor
