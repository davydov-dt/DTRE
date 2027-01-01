// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "material_library.hpp"

#include <openrts/assets/texture.hpp>
#include <openrts/core/hash.hpp>
#include <openrts/core/json5.hpp>
#include <openrts/core/json5_edit.hpp>
#include <openrts/core/virtual_path.hpp>
#include <openrts/formats/block_compression.hpp>
#include <openrts/project/build.hpp>
#include <openrts/project/materials.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <exception>
#include <fstream>
#include <iterator>
#include <set>
#include <sstream>
#include <tuple>

namespace openrts::editor {

namespace fs = std::filesystem;
namespace json5 = core::json5;
using ui::tr;
using ui::trf;

namespace {

std::string utf8(const fs::path& path) {
    const auto text = path.generic_u8string();
    return {text.begin(), text.end()};
}
fs::path from_utf8(const std::string_view text) { return fs::path(std::u8string(text.begin(), text.end())); }

constexpr const char* image_kinds[] = {".ace", ".png", ".jpg", ".jpeg", ".tga", ".bmp"};
bool image_file(const std::string& name) {
    const auto low = core::fold_case(name);
    return std::any_of(std::begin(image_kinds), std::end(image_kinds), [&](const char* kind) { return low.ends_with(kind); });
}

std::uint64_t time_of(const fs::file_time_type time) { return static_cast<std::uint64_t>(time.time_since_epoch().count()); }

// The maps a material names, as it names them.
std::vector<std::string> maps_of(const formats::MaterialPatch& patch) {
    std::vector<std::string> out;
    for (const auto* map : {&patch.base_color, &patch.orm, &patch.ao_map, &patch.roughness_map, &patch.metallic_map, &patch.normal, &patch.emissive, &patch.height})
        if (*map && !(*map)->path.empty()) out.push_back((*map)->path);
    return out;
}

bool same_material(const formats::ShapeMaterialEntry& entry, const std::string& folder, const std::string_view source) {
    return entry.material && core::fold_case(project::rebased_path(entry.material->path, folder, {})) == core::fold_case(source);
}

} // namespace

std::string source_folder(const std::string_view source) {
    const auto slash = source.rfind('/');
    return slash == std::string_view::npos ? std::string() : std::string(source.substr(0, slash + 1));
}
std::string source_file(const std::string_view source) { return std::string(source.substr(source.rfind('/') + 1)); }
fs::path content_path(const fs::path& content, const std::string_view source) {
    try {
        return (content / from_utf8(source)).lexically_normal();
    } catch (const std::exception&) {
        return {}; // not UTF-8: a path written in a file may be anything
    }
}

std::optional<std::string> read_text(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return std::nullopt;
    std::ostringstream text;
    text << in.rdbuf();
    return std::move(text).str();
}

MaterialListing read_materials(const fs::path& content, const std::atomic<bool>* cancel) {
    MaterialListing out;
    const auto stopped = [&] { return cancel && cancel->load(); };
    std::error_code ec;
    std::vector<std::string> models;                  // the models' own files
    std::map<std::string, const ImageItem*> pictures; // Content/'s images by their names in lower case
    for (auto it = fs::recursive_directory_iterator(content, fs::directory_options::skip_permission_denied, ec);
         !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        if (stopped()) return out;
        std::error_code unread;
        if (!it->is_regular_file(unread)) continue;
        std::string source;
        try {
            source = utf8(it->path().lexically_relative(content));
        } catch (const std::exception&) {
            continue; // a name that is no text: nothing can name it either
        }
        if (source.find(".tmp-") != std::string::npos) continue;
        if (project::material_file(source)) {
            if (!project::material_model(source).empty()) {
                models.push_back(std::move(source));
                continue;
            }
            MaterialItem item{.source = std::move(source)};
            item.name = source_file(item.source);
            item.name.resize(item.name.size() - project::material_file_suffix.size());
            out.items.push_back(std::move(item));
        } else if (image_file(source)) {
            const auto time = it->last_write_time(unread);
            out.images.push_back({std::move(source), unread ? 0 : time_of(time)});
        }
    }
    const auto place = [](const std::string& source) {
        const auto low = core::fold_case(source);
        return low.starts_with("materials/") ? 0 : low.starts_with("textures/") ? 1 : 2;
    };
    std::sort(out.images.begin(), out.images.end(),
              [&](const ImageItem& a, const ImageItem& b) { return std::tuple(place(a.source), a.source) < std::tuple(place(b.source), b.source); });
    for (const auto& image : out.images) pictures.emplace(core::fold_case(image.source), &image);
    for (auto& item : out.items) {
        if (stopped()) return out;
        const auto text = read_text(content_path(content, item.source));
        if (!text) {
            item.error = tr("the file cannot be read");
            continue;
        }
        item.text = *text;
        auto parsed = formats::parse_material(item.text, item.source, true);
        item.error = parsed.error;
        item.patch = std::move(parsed.patch);
        const auto folder = source_folder(item.source);
        // The texture whose own it is.
        if (!item.patch.base_color)
            for (const char* kind : image_kinds)
                if (const auto at = pictures.find(core::fold_case(folder + item.name + kind)); at != pictures.end()) {
                    item.picture = at->second->source;
                    break;
                }
        core::HashBuilder key;
        key.add(std::string_view(item.text));
        auto maps = maps_of(item.patch);
        if (!item.picture.empty()) maps.push_back(source_file(item.picture));
        for (const auto& map : maps) {
            const auto at = pictures.find(core::fold_case(project::rebased_path(map, folder, {})));
            key.add(std::string_view(map)).add(at == pictures.end() ? std::uint64_t{0} : at->second->time);
        }
        item.key = key.digest()[0];
    }
    // On which parts they lie.
    std::map<std::string, MaterialItem*> by_name;
    for (auto& item : out.items) by_name[core::fold_case(item.source)] = &item;
    for (const auto& file : models) {
        if (stopped()) return out;
        const auto text = read_text(content_path(content, file));
        if (!text) continue;
        const auto model = project::material_model(file);
        for (const auto& entry : formats::parse_shape_material(*text, file, true).primitives) {
            if (!entry.material) continue;
            const auto at = by_name.find(core::fold_case(project::rebased_path(entry.material->path, source_folder(file), {})));
            if (at != by_name.end()) at->second->uses.push_back({model, entry.match});
        }
    }
    std::sort(out.items.begin(), out.items.end(), [&](const MaterialItem& a, const MaterialItem& b) {
        const auto name_a = core::fold_case(a.name), name_b = core::fold_case(b.name);
        return std::tuple(place(a.source) != 0, name_a, a.source) < std::tuple(place(b.source) != 0, name_b, b.source);
    });
    return out;
}

assets::PreviewMap read_map(const fs::path& file) {
    const auto bytes = read_text(file);
    return bytes ? read_map(*bytes, utf8(file.extension())) : assets::PreviewMap{};
}

assets::PreviewMap read_map(const std::string_view bytes, const std::string_view extension) {
    const auto kind = core::fold_case(extension);
    const auto texture = kind == ".ace" ? assets::import_ace(bytes) : assets::import_image(bytes, kind);
    return texture.ok() ? preview_of(texture.image) : assets::PreviewMap{};
}

assets::PreviewMap preview_of(const formats::AceRgbaImage& image) {
    if (!image.pixels.empty()) return assets::preview_map(image.width, image.height, image.pixels);
    if (!image.blocks.empty())
        return assets::preview_map(image.width, image.height,
                                   formats::decode_blocks(image.block_format, image.width, image.height, image.blocks[0].data(), image.blocks[0].size()));
    if (!image.bc1.empty())
        return assets::preview_map(image.width, image.height,
                                   formats::decode_blocks(formats::BlockFormat::bc1, image.width, image.height, image.bc1[0].data(), image.bc1[0].size()));
    return {};
}

assets::PreviewMap MapCache::get(const fs::path& file) {
    std::error_code ec;
    const auto time = fs::last_write_time(file, ec);
    if (ec) return {};
    {
        const std::lock_guard lock(mutex_);
        if (const auto it = maps_.find(file); it != maps_.end() && it->second.time == time) {
            it->second.used = ++clock_;
            return it->second.map;
        }
    }
    auto map = read_map(file);
    const std::lock_guard lock(mutex_);
    maps_[file] = {.time = time, .map = map, .used = ++clock_};
    while (maps_.size() > kept)
        maps_.erase(std::min_element(maps_.begin(), maps_.end(), [](const auto& a, const auto& b) { return a.second.used < b.second.used; }));
    return map;
}

assets::PreviewMaterial read_preview(const fs::path& content, const std::string_view source, const formats::MaterialPatch& patch, MapCache& maps) {
    const auto folder = source_folder(source);
    return assets::preview_material(patch, [&](const formats::MaterialMap& map) { return maps.get(content_path(content, project::rebased_path(map.path, folder, {}))); });
}

// ---- A set of maps by its names ---------------------------------------------

namespace {

enum class Role : std::uint8_t { base_color, orm, ao, roughness, metallic, normal, normal_down, height, emissive };

// The words a map's name says its role with, the longest first (a pair of
// words: "nor gl", "ambient occlusion").
std::optional<Role> role_of(const std::string_view words) {
    struct Word {
        const char* words;
        Role role;
    };
    static constexpr Word names[] = {
        {"basecolor", Role::base_color}, {"base color", Role::base_color}, {"basecolour", Role::base_color}, {"base colour", Role::base_color},
        {"albedo", Role::base_color}, {"diffuse", Role::base_color}, {"diff", Role::base_color}, {"color", Role::base_color},
        {"colour", Role::base_color}, {"col", Role::base_color},
        {"orm", Role::orm}, {"arm", Role::orm}, {"occlusionroughnessmetallic", Role::orm},
        {"ambientocclusion", Role::ao}, {"ambient occlusion", Role::ao}, {"occlusion", Role::ao}, {"ao", Role::ao}, {"occ", Role::ao},
        {"roughness", Role::roughness}, {"rough", Role::roughness}, {"rgh", Role::roughness},
        {"metalness", Role::metallic}, {"metallic", Role::metallic}, {"metal", Role::metallic}, {"met", Role::metallic},
        {"normaldx", Role::normal_down}, {"normal dx", Role::normal_down}, {"nor dx", Role::normal_down},
        {"normalgl", Role::normal}, {"normal gl", Role::normal}, {"nor gl", Role::normal}, {"normal", Role::normal}, {"normals", Role::normal},
        {"nor", Role::normal}, {"nrm", Role::normal}, {"norm", Role::normal},
        {"height", Role::height}, {"displacement", Role::height}, {"disp", Role::height},
        {"emissive", Role::emissive}, {"emission", Role::emissive}, {"emit", Role::emissive}, {"glow", Role::emissive},
    };
    for (const auto& name : names)
        if (words == name.words) return name.role;
    return std::nullopt;
}

struct Named {
    std::string set; // the name without the role's words
    std::optional<Role> role;
};
Named named(const std::string_view source) {
    auto low = core::fold_case(source_file(source));
    if (const auto dot = low.rfind('.'); dot != std::string::npos) low.resize(dot);
    std::vector<std::string> words(1);
    for (const char c : low) {
        if (c == '_' || c == '-' || c == ' ' || c == '.') words.emplace_back();
        else words.back() += c;
    }
    Named out;
    // The last words that say one, never the first: "metal_plate_diff_2k" is
    // a colour, "metal" only a name.
    std::size_t at = words.size(), count = 0;
    for (std::size_t i = words.size(); i-- > 1 && !out.role;) {
        if (i > 1)
            if (const auto role = role_of(words[i - 1] + " " + words[i])) out.role = role, at = i - 1, count = 2;
        if (!out.role)
            if (const auto role = role_of(words[i])) out.role = role, at = i, count = 1;
    }
    for (std::size_t i = 0; i < words.size(); ++i)
        if (i < at || i >= at + count) out.set += words[i] + "_";
    return out;
}

} // namespace

std::size_t MapSet::size() const noexcept {
    std::size_t n = 0;
    for (const auto* map : {&base_color, &orm, &ao, &roughness, &metallic, &normal, &height, &emissive}) n += map->empty() ? 0 : 1;
    return n;
}

MapSet map_set(const std::string_view picture, const std::vector<ImageItem>& images) {
    MapSet out;
    const auto wanted = named(picture);
    const auto folder = core::fold_case(source_folder(picture));
    if (wanted.role.value_or(Role::base_color) == Role::base_color) out.base_color = picture;
    bool down = false;
    for (const auto& image : images) {
        if (core::fold_case(source_folder(image.source)) != folder) continue;
        const auto its = named(image.source);
        if (its.set != wanted.set) continue;
        const auto take = [&](std::string& place) {
            if (place.empty()) place = image.source;
        };
        switch (its.role.value_or(Role::base_color)) {
        case Role::base_color: take(out.base_color); break;
        case Role::orm: take(out.orm); break;
        case Role::ao: take(out.ao); break;
        case Role::roughness: take(out.roughness); break;
        case Role::metallic: take(out.metallic); break;
        case Role::normal:
            // The one with green up before the other, whichever comes first.
            if (down) out.normal.clear(), down = false;
            take(out.normal);
            break;
        case Role::normal_down:
            if (out.normal.empty()) out.normal = image.source, down = true;
            break;
        case Role::height: take(out.height); break;
        case Role::emissive: take(out.emissive); break;
        }
    }
    if (down) out.normal_y = formats::NormalY::down;
    if (out.size() < 2) return {};
    return out;
}

std::size_t take_map_set(formats::MaterialPatch& patch, const MapSet& set, const std::string_view material) {
    std::size_t taken = 0;
    const auto folder = source_folder(material);
    const auto take = [&](std::optional<formats::MaterialMap>& place, const std::string& map) {
        if (map.empty() || (place && !place->path.empty())) return false;
        place = formats::MaterialMap{.path = project::rebased_path(map, {}, folder), .from = std::string(material)};
        ++taken;
        return true;
    };
    take(patch.base_color, set.base_color);
    if (set.orm.empty()) {
        // A number with its map is a factor on it: the map as it is.
        if (take(patch.roughness_map, set.roughness)) patch.roughness = 1.0f;
        if (take(patch.metallic_map, set.metallic)) patch.metallic = 1.0f;
        take(patch.ao_map, set.ao);
    } else if (!patch.roughness_map && !patch.metallic_map && !patch.ao_map && take(patch.orm, set.orm)) {
        patch.layout = formats::OrmLayout::orm;
        patch.roughness = 1.0f;
        patch.metallic = 1.0f;
    }
    if (take(patch.normal, set.normal)) patch.normal_y = set.normal_y;
    if (take(patch.emissive, set.emissive) && !patch.emissive_factor) patch.emissive_factor = std::array<float, 3>{1.0f, 1.0f, 1.0f};
    // The height map is not taken by itself: the relief it cuts is costly and
    // seldom meant on a model.
    return taken;
}

// ---- The changes ------------------------------------------------------------

bool apply_changes(const std::vector<FileChange>& changes, const bool back, std::string& error) {
    for (const auto& change : changes) {
        const auto& expected = back ? change.after : change.before;
        if (read_text(change.file) != expected) {
            error = trf("%s was changed elsewhere meanwhile", utf8(change.file.filename()).c_str());
            return false;
        }
    }
    const auto write = [](const FileChange& change, const bool to_before) {
        const auto& wanted = to_before ? change.before : change.after;
        std::error_code ec;
        if (wanted) {
            fs::create_directories(change.file.parent_path(), ec);
            return project::write_file_atomically(change.file, *wanted);
        }
        fs::remove(change.file, ec);
        return !ec;
    };
    for (std::size_t i = 0; i < changes.size(); ++i) {
        if (write(changes[i], back)) continue;
        // Those written before it back again.
        for (std::size_t j = i; j-- > 0;) (void)write(changes[j], !back);
        error = trf("%s cannot be written", utf8(changes[i].file.filename()).c_str());
        return false;
    }
    return true;
}

UndoStack::Step change_step(std::string name, std::vector<FileChange> changes, std::function<void(const std::string& error)> done) {
    std::size_t bytes = 0;
    for (const auto& change : changes) bytes += change.before.value_or("").size() + change.after.value_or("").size();
    const auto step = [changes = std::move(changes), done = std::move(done)](const bool back) {
        std::string error;
        (void)apply_changes(changes, back, error);
        if (done) done(error);
    };
    return {.name = std::move(name), .undo = [step] { step(true); }, .redo = [step] { step(false); }, .bytes = bytes};
}

std::optional<FileChange> new_material(const fs::path& content, const std::string_view name, const formats::MaterialPatch& patch, std::string& source) {
    std::error_code ec;
    for (int number = 1; number < 10000; ++number) {
        source = "Materials/" + std::string(name) + (number > 1 ? " " + std::to_string(number) : std::string()) + std::string(project::material_file_suffix);
        auto file = content_path(content, source);
        if (fs::exists(file, ec)) continue;
        return FileChange{.file = std::move(file), .before = std::nullopt, .after = formats::write_material(patch, "openRTS material (docs/pbr-materials.md).")};
    }
    return std::nullopt;
}

std::optional<FileChange> edit_change(const fs::path& content, const MaterialItem& item, const formats::MaterialPatch& patch, std::string& error) {
    auto text = formats::edit_material(item.text, patch, error);
    if (!text || *text == item.text) return std::nullopt;
    return FileChange{.file = content_path(content, item.source), .before = item.text, .after = std::move(*text)};
}

namespace {

// Each model's file naming the material changed by `edit` (its text, and the
// numbers of the entries naming it, the last first; nullopt: left alone).
void change_users(const fs::path& content, const MaterialItem& item, std::vector<FileChange>& out,
                  const std::function<std::optional<std::string>(const std::string& text, const std::string& folder, const std::vector<std::size_t>& entries)>& edit) {
    std::set<std::string> done;
    for (const auto& use : item.uses) {
        if (!done.insert(use.model).second) continue;
        const auto model_file = use.model + std::string(project::material_file_suffix);
        const auto text = read_text(content_path(content, model_file));
        if (!text) continue;
        const auto folder = source_folder(model_file);
        const auto file = formats::parse_shape_material(*text, model_file, true);
        std::vector<std::size_t> entries;
        for (std::size_t i = file.primitives.size(); i-- > 0;)
            if (same_material(file.primitives[i], folder, item.source)) entries.push_back(i);
        if (entries.empty()) continue;
        if (auto now = edit(*text, folder, entries); now && *now != *text)
            out.push_back({.file = content_path(content, model_file), .before = *text, .after = std::move(*now)});
    }
}

} // namespace

std::vector<FileChange> rename_change(const fs::path& content, const MaterialItem& item, const std::string_view name, std::string& source, std::string& error) {
    std::string clean(name);
    while (!clean.empty() && (clean.back() == ' ' || clean.back() == '.')) clean.pop_back();
    while (!clean.empty() && clean.front() == ' ') clean.erase(clean.begin());
    if (clean.empty() || clean.find_first_of("/\\:*?\"<>|") != std::string::npos
        || std::any_of(clean.begin(), clean.end(), [](const char c) { return static_cast<unsigned char>(c) < 0x20; })) {
        error = tr("A name cannot have / \\ : * ? \" < > |");
        return {};
    }
    if (clean == item.name) return {};
    source = source_folder(item.source) + clean + std::string(project::material_file_suffix);
    std::error_code ec;
    // (Its letters' case alone changed is the same file for Windows.)
    if (core::fold_case(source) == core::fold_case(item.source) || fs::exists(content_path(content, source), ec)) {
        error = trf("There is a material %s already", clean.c_str());
        return {};
    }
    std::vector<FileChange> out{{.file = content_path(content, source), .before = std::nullopt, .after = item.text},
                                {.file = content_path(content, item.source), .before = item.text, .after = std::nullopt}};
    change_users(content, item, out, [&](const std::string& text, const std::string& folder, const std::vector<std::size_t>& entries) {
        std::optional<std::string> now = text;
        for (const auto i : entries)
            if (now) now = json5::set_member(*now, {std::string("primitives"), i}, "material", json5::quote(project::rebased_path(source, {}, folder)));
        return now;
    });
    return out;
}

std::vector<FileChange> delete_change(const fs::path& content, const MaterialItem& item, std::string& error) {
    std::vector<FileChange> out{{.file = content_path(content, item.source), .before = item.text, .after = std::nullopt}};
    if (read_text(out[0].file) != out[0].before) {
        error = trf("%s was changed elsewhere meanwhile", source_file(item.source).c_str());
        return {};
    }
    change_users(content, item, out, [&](const std::string& text, const std::string&, const std::vector<std::size_t>& entries) {
        std::optional<std::string> now = text;
        for (const auto i : entries)
            if (now) now = json5::remove_item(*now, {std::string("primitives")}, i);
        return now;
    });
    return out;
}

std::optional<FileChange> assign_change(const fs::path& content, const std::string_view model, const formats::PrimitiveSelector& part,
                                        const std::string_view material, std::string& error) {
    const auto source = std::string(model) + std::string(project::material_file_suffix);
    FileChange out{.file = content_path(content, source)};
    out.before = read_text(out.file);
    if (!out.before && material.empty()) return std::nullopt;
    const auto path = material.empty() ? std::string() : project::rebased_path(material, {}, source_folder(source));
    out.after = formats::assign_material(out.before.value_or(""), part, path, error);
    if (!out.after) {
        error = source_file(source) + ": " + error;
        return std::nullopt;
    }
    if (out.after == out.before) return std::nullopt;
    return out;
}

const std::vector<MaterialPreset>& material_presets() {
    static const auto presets = [] {
        const auto made = [](const std::array<float, 4>& colour, const float roughness, const float metallic) {
            formats::MaterialPatch p;
            p.base_color = formats::MaterialMap{}; // the colour alone
            p.base_color_factor = colour;
            p.roughness = roughness;
            p.metallic = metallic;
            return p;
        };
        auto glass = made({0.55f, 0.68f, 0.72f, 0.28f}, 0.05f, 0.0f);
        glass.alpha_mode = formats::AlphaMode::blend;
        auto lamp = made({0.9f, 0.9f, 0.9f, 1.0f}, 0.5f, 0.0f);
        lamp.emissive_factor = std::array<float, 3>{1.0f, 0.86f, 0.66f};
        lamp.emissive_strength = 4.0f;
        return std::vector<MaterialPreset>{
            {"Paint", made({0.42f, 0.035f, 0.03f, 1.0f}, 0.32f, 0.0f)},
            {"Matt paint", made({0.05f, 0.14f, 0.24f, 1.0f}, 0.75f, 0.0f)},
            {"Plastic", made({0.62f, 0.60f, 0.55f, 1.0f}, 0.45f, 0.0f)},
            {"Rubber", made({0.018f, 0.018f, 0.019f, 1.0f}, 0.82f, 0.0f)},
            {"Concrete", made({0.36f, 0.35f, 0.33f, 1.0f}, 0.95f, 0.0f)},
            {"Wood", made({0.26f, 0.13f, 0.055f, 1.0f}, 0.62f, 0.0f)},
            {"Steel", made({0.53f, 0.54f, 0.55f, 1.0f}, 0.34f, 1.0f)},
            {"Chrome", made({0.74f, 0.76f, 0.78f, 1.0f}, 0.06f, 1.0f)},
            {"Aluminium", made({0.86f, 0.87f, 0.88f, 1.0f}, 0.42f, 1.0f)},
            {"Brass", made({0.80f, 0.60f, 0.24f, 1.0f}, 0.26f, 1.0f)},
            {"Copper", made({0.88f, 0.48f, 0.32f, 1.0f}, 0.30f, 1.0f)},
            {"Rust", made({0.23f, 0.075f, 0.025f, 1.0f}, 0.92f, 0.0f)},
            {"Glass", glass},
            {"Lit lamp", lamp},
        };
    }();
    return presets;
}

std::string part_label(const formats::PrimitiveSelector& part) {
    if (part.all) return tr("the whole model");
    if (part.name && !part.name->empty()) return *part.name;
    std::string out;
    if (part.matrix) out = *part.matrix;
    if (part.image) out += (out.empty() ? "" : ", ") + *part.image;
    if (part.index) out += (out.empty() ? "" : ", ") + trf("part %u", *part.index);
    return out.empty() ? std::string("-") : out;
}

} // namespace openrts::editor
