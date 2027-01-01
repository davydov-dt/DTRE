// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/project/build.hpp>
#include <openrts/project/files.hpp>
#include <openrts/project/references.hpp>
#include <openrts/project/catenary_power.hpp>
#include <openrts/project/signal_units.hpp>
#include <openrts/project/train_paths.hpp>
#include <openrts/project/walk.hpp>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <map>
#include <mutex>
#include <new>
#include <set>
#include <sstream>
#include <stdexcept>
#include <thread>

#include <openrts/assets/block_model.hpp>
#include <openrts/assets/world_scene.hpp>
#include <openrts/scene/components.hpp>
#include <openrts/scene/prefab.hpp>
#include <openrts/scene/scene_file.hpp>
#include <openrts/assets/container.hpp>
#include <openrts/assets/msts_shape_import.hpp>
#include <openrts/assets/scatter.hpp>
#include <openrts/assets/terrain_tile.hpp>
#include <openrts/assets/texture.hpp>
#include <openrts/core/core.hpp>
#include <openrts/core/installation.hpp>
#include <openrts/core/json5.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/core/virtual_path.hpp>
#include <openrts/core/zip_archive.hpp>
#include <openrts/formats/electrification.hpp>
#include <openrts/formats/material.hpp>
#include <openrts/formats/rolling_stock.hpp>
#include <openrts/formats/route_world.hpp>
#include <openrts/formats/shape_description.hpp>
#include <openrts/formats/shape_file.hpp>
#include <openrts/formats/png_file.hpp>
#include <openrts/project/block_models.hpp>
#include <openrts/project/materials.hpp>
#include <openrts/track/components.hpp>
#include <openrts/ui/text.hpp>

namespace openrts::project {

namespace fs = std::filesystem;
namespace json5 = core::json5;
using ui::trf;

namespace {

std::string utf8(const fs::path& path) {
    const auto text = path.generic_u8string();
    return std::string(text.begin(), text.end());
}

fs::path from_utf8(const std::string& text) { return fs::path(std::u8string(text.begin(), text.end())); }

// As the game compares names (core/virtual_path.hpp): Cyrillic too.
std::string lower(const std::string_view s) { return core::fold_case(s); }

bool ends_with(const std::string& s, const std::string& tail) { return s.size() >= tail.size() && s.compare(s.size() - tail.size(), tail.size(), tail) == 0; }

std::optional<std::string> read_file(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return std::nullopt;
    std::ostringstream text;
    text << in.rdbuf();
    return std::move(text).str();
}

std::string hex(const core::Hash128& h) {
    char text[33];
    std::snprintf(text, sizeof(text), "%016llx%016llx", static_cast<unsigned long long>(h[1]), static_cast<unsigned long long>(h[0]));
    return text;
}

std::optional<core::Hash128> parse_hex(const std::string& text) {
    if (text.size() != 32) return std::nullopt;
    core::Hash128 h{};
    try {
        h[1] = std::stoull(text.substr(0, 16), nullptr, 16);
        h[0] = std::stoull(text.substr(16), nullptr, 16);
    } catch (...) {
        return std::nullopt;
    }
    return h;
}

constexpr const char* settings_suffix = ".import.json5";

// The built route's .rtsdb as the last build wrote it (its bytes' hash, in Library).
constexpr const char* signal_database_hash_file = "rtsdb.hash";

// One that another program changed since (rts_server's console saves its
// station routes there), before `bytes` go over it: a copy of it in
// Library, its name; "" nothing to keep.
std::string keep_changed_signal_database(const Project& project, const fs::path& output, const SignalDatabaseFile& file, const std::string& bytes) {
    const auto there = read_file(output / from_utf8(file.name));
    if (!there || *there == bytes || *there == file.bytes) return {};
    if (const auto known = read_file(project.library() / signal_database_hash_file); known && *known == hex(core::hash128(*there))) return {};
    const auto stem = file.name.substr(0, file.name.rfind('.'));
    for (unsigned n = 1; n < 1000; ++n) {
        const auto name = stem + (n == 1 ? std::string(".built") : ".built" + std::to_string(n)) + ".rtsdb";
        const auto kept = read_file(project.library() / from_utf8(name));
        if (kept && *kept != *there) continue;
        return kept || write_file_atomically(project.library() / from_utf8(name), *there) ? name : std::string();
    }
    return {};
}

constexpr std::string_view consists_folder = "CONSISTS/", first_consists_folder = "CONSISTS_RTS/";

// A file of Trains/ (from it) that is in its CONSISTS.
bool in_consists(const std::string_view path) { return path.size() > consists_folder.size() && lower(path.substr(0, consists_folder.size())) == lower(consists_folder); }

// A source's place in the built route: Content is the route's folder, the
// project's scenes, ground, planting and trains go beside what is in it. The
// project's consists where the game looks first, so that one called as the
// game's own is the project's.
std::string route_name(const Source& source) {
    if (source.root == Root::trains)
        return "Trains/" + (in_consists(source.path) ? std::string(first_consists_folder) + source.path.substr(consists_folder.size()) : source.path);
    return (source.root == Root::scenes ? "Scenes/" : source.root == Root::terrain ? "Terrain/" : source.root == Root::scatter ? "Scatter/" : "") + source.path;
}

// A file a model's importer looked for (assets::ImportedFile), from the
// model's folder.
struct Beside {
    std::string file;    // where it was, or as the model names it
    std::string written; // an image: its path as the model has it; "" one asked for by `file` alone
    bool read = false;   // its bytes count, not only where it is
    bool found = false;
};

// What the last build left: per source (shown_name), its key and outputs
// (relative to the output folder).
struct Entry {
    core::Hash128 key{};
    std::vector<std::string> outputs;
    std::vector<Beside> beside;
    std::string error;
    core::Hash128 content{};  // of the file's bytes; zero: not known (or it is empty)
    std::uint32_t since = 0;  // the build that saw it first; 0: before that was kept
};
// A source that is no longer there, to know its file again under another
// name (moved_outside).
struct Gone {
    core::Hash128 content{};
    std::uint32_t since = 0, until = 0; // the builds it was there
};
constexpr std::size_t most_gone = 5000; // the latest kept
struct Database {
    std::string output;
    std::uint32_t build = 0;
    std::map<std::string, Entry> entries;
    std::map<std::string, Gone> gone;
};

Database load_database(const fs::path& file) {
    Database db;
    const auto text = read_file(file);
    if (!text) return db;
    const auto parsed = json5::parse(*text);
    if (!parsed.ok() || !parsed.value->is_object()) return db;
    const auto& v = *parsed.value;
    if (const auto* f = v.find("format"); !f || f->string != "openrts-build-db/1") return db;
    if (const auto* o = v.find("output")) db.output = o->string;
    if (const auto* b = v.find("build")) db.build = static_cast<std::uint32_t>(b->number);
    if (const auto* files = v.find("files"); files && files->is_array()) {
        for (const auto& item : files->items) {
            const auto* source = item.find("source");
            const auto* key = item.find("key");
            if (!source || !key) continue;
            const auto parsed_key = parse_hex(key->string);
            if (!parsed_key) continue;
            Entry e;
            e.key = *parsed_key;
            if (const auto* outputs = item.find("outputs"))
                for (const auto& o : outputs->items) e.outputs.push_back(o.string);
            if (const auto* beside = item.find("beside"))
                for (const auto& b : beside->items) {
                    const auto* name = b.find("file");
                    const auto* written = b.find("written");
                    const auto* read = b.find("read");
                    const auto* found = b.find("found");
                    if (name && name->is_string())
                        e.beside.push_back({name->string, written ? written->string : std::string(), read && read->boolean, found && found->boolean});
                }
            if (const auto* error = item.find("error")) e.error = error->string;
            if (const auto* content = item.find("content")) e.content = parse_hex(content->string).value_or(core::Hash128{});
            if (const auto* since = item.find("since")) e.since = static_cast<std::uint32_t>(since->number);
            db.entries[source->string] = std::move(e);
        }
    }
    if (const auto* files = v.find("gone"); files && files->is_array())
        for (const auto& item : files->items) {
            const auto* source = item.find("source");
            const auto* content = item.find("content");
            const auto bytes = content ? parse_hex(content->string) : std::nullopt;
            if (!source || !bytes) continue;
            Gone g{.content = *bytes};
            if (const auto* since = item.find("since")) g.since = static_cast<std::uint32_t>(since->number);
            if (const auto* until = item.find("until")) g.until = static_cast<std::uint32_t>(until->number);
            db.gone[source->string] = g;
        }
    return db;
}

std::string database_text(const Database& db) {
    std::ostringstream out;
    out << "// openRTS's build database (docs/editor.md, 2.3): may be deleted.\n{\n  format: \"openrts-build-db/1\",\n";
    out << "  output: " << json5::quote(db.output) << ",\n  build: " << db.build << ",\n  files: [\n";
    for (const auto& [source, e] : db.entries) {
        out << "    { source: " << json5::quote(source) << ", key: \"" << hex(e.key) << "\", outputs: [";
        for (std::size_t i = 0; i < e.outputs.size(); ++i) out << (i ? ", " : "") << json5::quote(e.outputs[i]);
        out << "]";
        if (!e.beside.empty()) {
            out << ", beside: [";
            for (std::size_t i = 0; i < e.beside.size(); ++i) {
                const auto& b = e.beside[i];
                out << (i ? ", " : "") << "{ file: " << json5::quote(b.file);
                if (!b.written.empty()) out << ", written: " << json5::quote(b.written);
                out << (b.read ? ", read: true" : "") << (b.found ? ", found: true" : "") << " }";
            }
            out << "]";
        }
        if (!e.error.empty()) out << ", error: " << json5::quote(e.error);
        if (e.content != core::Hash128{}) out << ", content: \"" << hex(e.content) << "\"";
        if (e.since != 0) out << ", since: " << e.since;
        out << " },\n";
    }
    out << "  ],\n";
    if (!db.gone.empty()) {
        out << "  // Sources no longer there: known again under another name.\n  gone: [\n";
        for (const auto& [source, g] : db.gone)
            out << "    { source: " << json5::quote(source) << ", content: \"" << hex(g.content) << "\", since: " << g.since << ", until: " << g.until << " },\n";
        out << "  ],\n";
    }
    out << "}\n";
    return out.str();
}

// The sources that went and are there again under another name, seen since
// (their bytes the same). A file that was there all along is not one.
std::vector<MovedOutside> moved_outside(const Database& db) {
    std::map<core::Hash128, std::vector<const std::pair<const std::string, Entry>*>> there;
    if (db.gone.empty()) return {};
    for (const auto& entry : db.entries)
        if (entry.second.content != core::Hash128{} && source_named(entry.first).root == Root::content) there[entry.second.content].push_back(&entry);
    std::vector<MovedOutside> out;
    for (const auto& [source, g] : db.gone) {
        const auto same = there.find(g.content);
        if (same == there.end()) continue;
        MovedOutside moved{.from = source_named(source).path};
        for (const auto* entry : same->second)
            if (entry->second.since >= g.until && lower(utf8(from_utf8(entry->first).extension())) == lower(utf8(from_utf8(source).extension())))
                moved.to.push_back(source_named(entry->first).path);
        if (!moved.to.empty()) out.push_back(std::move(moved));
    }
    return out;
}

} // namespace

bool forget_gone(const Project& project, const std::vector<std::string>& sources) {
    const auto file = project.library() / "build.db";
    auto db = load_database(file);
    std::size_t n = 0;
    for (const auto& s : sources) n += db.gone.erase(shown_name({Root::content, s}));
    return n == 0 || write_file_atomically(file, database_text(db));
}

namespace {

// A world tile's place from its file name, w-012345+014567.w (x then z).
std::optional<std::pair<std::int32_t, std::int32_t>> world_tile(const std::string& name) {
    const auto lowered = lower(name);
    if (lowered.size() != 17 || lowered[0] != 'w' || !ends_with(lowered, ".w")) return std::nullopt;
    const auto number = [&](std::size_t at) -> std::optional<std::int32_t> {
        const char sign = lowered[at];
        if (sign != '-' && sign != '+') return std::nullopt;
        std::int32_t value = 0;
        for (std::size_t k = at + 1; k < at + 7; ++k) {
            if (lowered[k] < '0' || lowered[k] > '9') return std::nullopt;
            value = value * 10 + (lowered[k] - '0');
        }
        return sign == '-' ? -value : value;
    };
    const auto x = number(1), z = number(8);
    if (!x || !z) return std::nullopt;
    return std::pair{*x, *z};
}

// A texture made smaller (import setting max_size): its own lower levels
// when it has them, else a 2x2 box.
void limit_texture(formats::AceRgbaImage& image, const std::uint32_t max_size) {
    if (max_size == 0) return;
    while ((std::max)(image.width, image.height) > max_size && (image.width > 1 || image.height > 1)) {
        const auto w = (std::max)(1u, image.width / 2), h = (std::max)(1u, image.height / 2);
        if (!image.mips.empty() && image.mips.front().size() == std::size_t{w} * h * 4) {
            image.pixels = std::move(image.mips.front());
            image.mips.erase(image.mips.begin());
        } else {
            std::vector<std::uint8_t> out(std::size_t{w} * h * 4);
            for (std::uint32_t y = 0; y < h; ++y)
                for (std::uint32_t x = 0; x < w; ++x)
                    for (int c = 0; c < 4; ++c) {
                        unsigned sum = 0, n = 0;
                        for (std::uint32_t dy = 0; dy < 2; ++dy)
                            for (std::uint32_t dx = 0; dx < 2; ++dx) {
                                const auto sx = (std::min)(image.width - 1, x * 2 + dx), sy = (std::min)(image.height - 1, y * 2 + dy);
                                sum += image.pixels[(std::size_t{sy} * image.width + sx) * 4 + c];
                                ++n;
                            }
                        out[(std::size_t{y} * w + x) * 4 + c] = static_cast<std::uint8_t>((sum + n / 2) / n);
                    }
            image.pixels = std::move(out);
            image.mips.clear();
        }
        image.width = w;
        image.height = h;
        // The file's blocks are of the old size.
        image.bc1.clear();
        image.blocks.clear();
    }
}

struct Job {
    Source source;
    fs::path file;
    Rule rule = Rule::copy;
};

// The project's prefabs as its scenes are built with them: each file read
// once, whichever thread is the first to need it.
// Whether a scene's file may have a block (a word most have nowhere).
bool names_a_block(const std::string_view text) { return text.find("\"Block\"") != std::string_view::npos; }

class Prefabs {
public:
    explicit Prefabs(fs::path content)
        : content_(std::move(content)), library_(assets::world_registry(), [this](const std::string& path) { return read(path); }) {}

    [[nodiscard]] std::shared_ptr<const scene::PrefabObjects> get(const std::string& path) {
        const std::lock_guard lock(mutex_);
        return library_.get(path);
    }
    // What the prefabs a file names add to its key: every one's bytes, those
    // inside them too.
    void add_to(core::HashBuilder& key, const std::set<std::string>& named) {
        key.add(std::uint64_t{prefab_rule_version});
        std::map<std::string, std::string> used; // by key: the path
        for (const auto& path : named)
            for (const auto& one : get(path)->uses) used.emplace(scene::prefab_key(one), one);
        const std::lock_guard lock(mutex_);
        for (const auto& [name, path] : used) key.add(std::string_view(name)).add(file(path).hash);
    }
    // Whether one of them, or one inside it, has a block.
    [[nodiscard]] bool with_blocks(const std::set<std::string>& named) {
        std::set<std::string> used;
        for (const auto& path : named)
            for (const auto& one : get(path)->uses) used.insert(one);
        const std::lock_guard lock(mutex_);
        return std::any_of(used.begin(), used.end(), [&](const std::string& path) { return file(path).blocks; });
    }

private:
    struct File {
        std::unique_ptr<scene::Scene> scene;
        bool missing = false;
        std::string error;
        core::Hash128 hash{};
        bool blocks = false;
    };

    const File& file(const std::string& path) {
        const auto name = scene::prefab_key(path);
        if (const auto it = files_.find(name); it != files_.end()) return it->second;
        File out;
        auto relative = path;
        std::replace(relative.begin(), relative.end(), '\\', '/');
        const auto read = scene::prefab_file(relative) ? read_file_text(content_ / from_utf8(relative)) : FileText{};
        if (read.text) {
            out.hash = core::hash128(*read.text);
            out.blocks = names_a_block(*read.text);
            auto loaded = scene::load_scene(*read.text, assets::world_registry());
            if (loaded.ok()) out.scene = std::move(loaded.scene);
            else out.error = loaded.error;
        } else if (read.unreadable()) {
            out.error = "cannot be read";
        } else {
            out.missing = true;
        }
        return files_.emplace(name, std::move(out)).first->second;
    }
    scene::PrefabLibrary::Source read(const std::string& path) {
        const auto& f = file(path);
        return {.scene = f.scene.get(), .missing = f.missing, .error = f.error};
    }

    fs::path content_;
    std::mutex mutex_;
    std::map<std::string, File> files_;
    scene::PrefabLibrary library_;
};

// The prefabs a scene names (its copies'): none in most, and those not read
// as JSON5 for it.
std::set<std::string> prefabs_named(const json5::Value& scene) {
    std::set<std::string> out;
    const auto* objects = scene.is_object() ? scene.find("objects") : nullptr;
    if (!objects || !objects->is_array()) return out;
    for (const auto& object : objects->items) {
        const auto* components = object.is_object() ? object.find("components") : nullptr;
        if (!components || !components->is_array()) continue;
        for (const auto& component : components->items) {
            const auto* type = component.is_object() ? component.find("type") : nullptr;
            const auto* path = type && type->is_string() && type->string == "Prefab" ? component.find("prefab") : nullptr;
            if (path && path->is_string()) out.insert(path->string);
        }
    }
    return out;
}

struct Result {
    SourceState state;
    core::Hash128 key{};
    std::vector<Beside> beside;
    core::Hash128 content{}; // of the file's bytes
};

// `file` from the folder `folder` ("" or "a/b/"), its slashes either way, as
// a name under Content/; nullopt when it leaves it.
std::optional<std::string> under_content(const std::string& folder, const std::string_view file) {
    std::vector<std::string> parts;
    auto whole = folder + std::string(file);
    std::replace(whole.begin(), whole.end(), '\\', '/');
    for (std::size_t at = 0; at <= whole.size();) {
        const auto slash = (std::min)(whole.find('/', at), whole.size());
        auto part = whole.substr(at, slash - at);
        at = slash + 1;
        if (part.empty() || part == ".") continue;
        if (part == "..") {
            if (parts.empty()) return std::nullopt;
            parts.pop_back();
        } else {
            parts.push_back(std::move(part));
        }
    }
    std::string out;
    for (const auto& part : parts) out += (out.empty() ? "" : "/") + part;
    return out;
}

std::string folder_of(const std::string& source) {
    const auto slash = source.rfind('/');
    return slash == std::string::npos ? std::string() : source.substr(0, slash + 1);
}

// The units an import setting names.
constexpr std::pair<const char*, float> unit_names[]{{"m", 1.0f}, {"cm", 0.01f}, {"mm", 0.001f}, {"in", 0.0254f}, {"ft", 0.3048f}};

} // namespace

Rule rule_for(const fs::path& file) {
    const auto name = lower(utf8(file.filename()));
    if (ends_with(name, settings_suffix)) return Rule::settings;
    if (ends_with(name, ".scene.json5")) return Rule::scene;
    if (scene::prefab_file(name)) return Rule::prefab;
    if (ends_with(name, ".terrain.json5")) return Rule::terrain;
    if (ends_with(name, ".scatter.json5")) return Rule::scatter;
    if (material_file(name)) return Rule::material;
    const auto extension = lower(utf8(file.extension()));
    if (assets::model_file(name) != assets::ModelFile::none) return Rule::model;
    if (extension == ".ace" || extension == ".png" || extension == ".bmp" || extension == ".tga" || extension == ".jpg" || extension == ".jpeg"
        || extension == ".ktx2")
        return Rule::texture;
    return Rule::copy;
}

std::optional<ImportSettings> parse_import_settings(const std::string_view text, std::string& error) {
    const auto parsed = json5::parse(text);
    if (!parsed.ok()) {
        error = parsed.error;
        return std::nullopt;
    }
    if (!parsed.value->is_object()) {
        error = "an object expected";
        return std::nullopt;
    }
    ImportSettings s;
    s.text = std::string(text);
    const auto bad = [&](const json5::Value& at, const std::string& what) {
        error = at.where() + ": " + what;
        return std::nullopt;
    };
    for (const auto& [key, value] : parsed.value->members) {
        if (key == "scale") {
            if (!value.is_number() || !(value.number > 0.0)) return bad(value, "scale: a positive number expected");
            s.scale = static_cast<float>(value.number);
        } else if (key == "lod_distances") {
            if (!value.is_array()) return bad(value, "lod_distances: a list of metres expected");
            for (const auto& d : value.items) {
                if (!d.is_number()) return bad(d, "lod_distances: a number expected");
                s.lod_distances.push_back(static_cast<float>(d.number));
            }
        } else if (key == "mirror_z") {
            if (!value.is_boolean()) return bad(value, "mirror_z: true or false expected");
            s.mirror_z = value.boolean;
        } else if (key == "unit") {
            for (const auto& [name, metres] : unit_names)
                if (value.is_string() && value.string == name) s.unit = metres;
            if (value.is_number() && value.number > 0.0 && value.number <= 1e6) s.unit = static_cast<float>(value.number);
            if (!(s.unit > 0.0f)) return bad(value, "unit: \"m\", \"cm\", \"mm\", \"in\", \"ft\" or metres expected");
        } else if (key == "up") {
            if (!value.is_string() || (value.string != "y" && value.string != "z")) return bad(value, "up: \"y\" or \"z\" expected");
            s.up = value.string == "y" ? assets::UpAxis::y : assets::UpAxis::z;
        } else if (key == "two_sided") {
            if (!value.is_boolean()) return bad(value, "two_sided: true or false expected");
            s.two_sided = value.boolean;
        } else if (key == "on_ground") {
            if (!value.is_boolean()) return bad(value, "on_ground: true or false expected");
            s.on_ground = value.boolean;
        } else if (key == "mast") {
            const auto point = [&](const char* name) -> std::optional<std::array<double, 2>> {
                const auto* at = value.is_object() ? value.find(name) : nullptr;
                if (!at || !at->is_array() || at->items.size() != 2 || !at->items[0].is_number() || !at->items[1].is_number() || !(at->items[1].number > 0.0)) return std::nullopt;
                return std::array{at->items[0].number, at->items[1].number};
            };
            const auto messenger = point("messenger"), contact = point("contact");
            if (!messenger || !contact) return bad(value, "mast: { messenger: [m, m], contact: [m, m] } expected, the heights over 0");
            s.mast_messenger = *messenger;
            s.mast_contact = *contact;
        } else if (key == "max_size") {
            if (!value.is_number() || value.number < 0) return bad(value, "max_size: a size in texels expected");
            s.max_size = static_cast<std::uint32_t>(value.number);
        } else if (key == "mipmaps") {
            if (!value.is_boolean()) return bad(value, "mipmaps: true or false expected");
            s.mipmaps = value.boolean;
        } else if (key == "kind") {
            if (!value.is_string() || (value.string != "colour" && value.string != "data")) return bad(value, "kind: \"colour\" or \"data\" expected");
            s.kind = value.string;
        } else if (key == "compression") {
            if (!value.is_string() || (value.string != "auto" && value.string != "bc7" && value.string != "none"))
                return bad(value, "compression: \"auto\", \"bc7\" or \"none\" expected");
            s.compression = value.string;
        } else {
            return bad(value, "unknown setting \"" + key + "\"");
        }
    }
    return s;
}

std::string import_mast_text(const std::array<double, 2>& messenger, const std::array<double, 2>& contact) {
    std::ostringstream out;
    out << "{ messenger: [" << messenger[0] << ", " << messenger[1] << "], contact: [" << contact[0] << ", " << contact[1] << "] }";
    return out.str();
}

std::string import_settings_text(const ImportSettings& s) {
    std::ostringstream out;
    const auto say = [&](const char* key, const auto& value) { out << "  " << key << ": " << value << ",\n"; };
    if (s.unit > 0.0f) {
        const auto named = std::find_if(std::begin(unit_names), std::end(unit_names), [&](const auto& unit) { return unit.second == s.unit; });
        if (named != std::end(unit_names)) say("unit", json5::quote(named->first));
        else say("unit", s.unit);
    }
    if (s.up != assets::UpAxis::automatic) say("up", s.up == assets::UpAxis::z ? "\"z\"" : "\"y\"");
    if (s.scale != 1.0f) say("scale", s.scale);
    if (s.on_ground) say("on_ground", "true");
    if (s.two_sided) say("two_sided", "true");
    if (s.mast_contact[1] > 0.0 && s.mast_messenger[1] > 0.0) say("mast", import_mast_text(s.mast_messenger, s.mast_contact));
    if (!s.mirror_z) say("mirror_z", "false");
    if (!s.lod_distances.empty()) {
        out << "  lod_distances: [";
        for (std::size_t i = 0; i < s.lod_distances.size(); ++i) out << (i ? ", " : "") << s.lod_distances[i];
        out << "],\n";
    }
    if (s.max_size) say("max_size", s.max_size);
    if (!s.mipmaps) say("mipmaps", "false");
    if (!s.kind.empty()) say("kind", json5::quote(s.kind));
    if (!s.compression.empty()) say("compression", json5::quote(s.compression));
    const auto body = out.str();
    return body.empty() ? std::string() : "// openRTS's import settings (docs/editor.md 3.2).\n{\n" + body + "}\n";
}

assets::ModelImportOptions model_import_options(const ImportSettings& s) {
    assets::ModelImportOptions out;
    out.scale = s.scale;
    out.mirror_z = s.mirror_z;
    out.lod_distances = s.lod_distances;
    out.unit = s.unit;
    out.up = s.up;
    out.two_sided = s.two_sided;
    out.on_ground = s.on_ground;
    return out;
}

bool write_file_atomically(const fs::path& file, const std::string_view bytes, const std::function<bool()>& still) {
    std::error_code ec;
    if (file.has_parent_path()) fs::create_directories(file.parent_path(), ec);
    static std::atomic<unsigned> counter{0};
    std::ostringstream name;
    name << utf8(file.filename()) << ".tmp-" << std::hash<std::thread::id>{}(std::this_thread::get_id()) << "-" << counter++;
    const auto temporary = file.parent_path() / from_utf8(name.str());
    {
        std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        out.close();
        if (!out) {
            fs::remove(temporary, ec);
            return false;
        }
    }
    if (still && !still()) {
        fs::remove(temporary, ec);
        return false;
    }
    fs::rename(temporary, file, ec);
    // The game reads the old one this moment (a tile streamed in while the
    // route is built): Windows gives its place when it is closed.
    std::error_code there;
    for (int tries = 0; ec && tries < 10 && fs::is_regular_file(file, there); ++tries) {
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        fs::rename(temporary, file, ec);
    }
    if (ec) {
        fs::remove(temporary, ec);
        return false;
    }
    return true;
}

// The project's consists and cars as the built route has them (`present`,
// every source there is) and what is wrong with them. A consist whose car is
// nowhere is no failure: the rest of the route is built, and the car may
// be on another computer.
BuiltTrains look_at_trains(const Project& project, const std::set<Source>& present, const BuildOptions& options, const fs::path& output) {
    BuiltTrains trains;
    constexpr std::string_view stock = "trainset/";
    std::set<std::string> files; // of Trains/, folded
    for (const auto& source : present)
        if (source.root == Root::trains) files.insert(lower(source.path));
    trains.files = files.size();
    // The game's files: given, else the installation's, mounted when first asked for.
    auto game = options.game;
    const auto there = [&](const std::string& car) { // "<folder>/<car>.wag"
        if (files.contains(std::string(stock) + lower(car))) return true;
        if (!game && trains.cars_known) {
            std::error_code ec;
            fs::path root;
            for (const auto& folder : {options.installation, output.parent_path().parent_path()})
                if (root.empty() && !folder.empty() && fs::is_directory(folder / "TRAINS", ec)) root = folder;
            if (root.empty()) {
                trains.cars_known = false;
            } else {
                auto vfs = std::make_shared<core::Vfs>();
                core::mount_installation(*vfs, root, core::load_installation_config(root));
                game = std::move(vfs);
            }
        }
        const auto path = core::VirtualPath::parse("TRAINS/TRAINSET/" + car);
        return !game || (path && game->exists(*path));
    };
    for (const auto& source : present) {
        if (source.root != Root::trains) continue;
        const auto name = lower(source.path);
        if ((name.starts_with("consists/") || name.starts_with("consists_rts/")) && ends_with(name, ".con")) {
            const auto from = source.path.rfind('/') + 1;
            TrainProblem problem{.source = source, .name = source.path.substr(from, source.path.size() - from - 4)};
            trains.consists.push_back(problem.name);
            const auto bytes = read_file(source_file(project, source));
            const auto consist = bytes ? formats::parse_consist(*bytes) : formats::ConsistDefinition{.error = "cannot be read"};
            if (!consist.ok()) {
                problem.kind = TrainProblem::Kind::unreadable;
                problem.detail = consist.error;
                trains.problems.push_back(std::move(problem));
                continue;
            }
            std::set<std::string> looked;
            for (const auto& entry : consist.entries) {
                auto car = entry.folder + "/" + entry.name + (entry.engine ? ".eng" : ".wag");
                if (looked.insert(lower(car)).second && !there(car)) problem.cars.push_back(std::move(car));
            }
            if (!problem.cars.empty()) trains.problems.push_back(std::move(problem));
        } else if (name.starts_with(stock) && (ends_with(name, ".wag.openrts") || ends_with(name, ".eng.openrts"))) {
            auto car = source.path.substr(stock.size(), source.path.size() - stock.size() - std::string_view(".openrts").size());
            if (!there(car)) trains.problems.push_back({.kind = TrainProblem::Kind::no_car, .source = source, .name = car});
            trains.cars.push_back(std::move(car));
        }
    }
    return trains;
}

std::string train_problem_text(const TrainProblem& p) {
    switch (p.kind) {
    case TrainProblem::Kind::no_cars: {
        constexpr std::size_t named = 4;
        std::string cars;
        for (std::size_t i = 0; i < p.cars.size() && i < named; ++i) cars += (i ? ", " : "") + p.cars[i];
        if (p.cars.size() > named) cars += trf(" and %zu more", p.cars.size() - named);
        return trf("the consist \"%s\": cars that are neither in the game nor in the project: %s", p.name.c_str(), cars.c_str());
    }
    case TrainProblem::Kind::unreadable: return trf("the consist \"%s\" does not read: %s", p.name.c_str(), p.detail.c_str());
    case TrainProblem::Kind::no_car: return trf("the data of the car %s: the car itself is not in the game", p.name.c_str());
    }
    return {};
}

std::string manifest_bytes(const RouteManifest& m) {
    std::ostringstream out;
    out << "{ format: \"openrts-route/1\", id: " << json5::quote(m.id) << ", name: " << json5::quote(m.name)
        << ", version: " << json5::quote(m.version) << ", build: " << m.build << ", hash: \"" << hex(m.hash) << "\", start_tile: ["
        << m.start_tile_x << ", " << m.start_tile_z << "], tiles: [";
    for (std::size_t i = 0; i < m.tiles.size(); ++i) out << (i ? ", " : "") << "[" << m.tiles[i].first << ", " << m.tiles[i].second << "]";
    out << "], mounts: [";
    for (std::size_t i = 0; i < m.mounts.size(); ++i) out << (i ? ", " : "") << json5::quote(m.mounts[i]);
    out << "]";
    if (m.trains) out << ", trains: true";
    out << ", converted_from: " << json5::quote(m.converted_from) << ", description: " << json5::quote(m.description) << " }\n";
    assets::Container c;
    c.type = assets::AssetType::route_manifest;
    c.type_version = manifest_version;
    c.importer = "project";
    c.importer_version = manifest_version;
    c.key = m.hash;
    c.sections.push_back({assets::fourcc("MANF"), out.str()});
    return assets::write_container(c);
}

std::optional<RouteManifest> read_manifest(const std::string_view bytes, std::string& error) {
    const auto c = assets::read_container(bytes, error);
    if (!c) return std::nullopt;
    if (c->type != assets::AssetType::route_manifest || c->type_version != manifest_version) {
        error = "not a route manifest of this version";
        return std::nullopt;
    }
    const auto* section = c->find(assets::fourcc("MANF"));
    if (!section) {
        error = "the manifest has no MANF section";
        return std::nullopt;
    }
    const auto parsed = json5::parse(section->bytes);
    if (!parsed.ok() || !parsed.value->is_object()) {
        error = "the manifest's text: " + parsed.error;
        return std::nullopt;
    }
    const auto& v = *parsed.value;
    RouteManifest m;
    const auto text = [&](const char* key) {
        const auto* x = v.find(key);
        return x && x->is_string() ? x->string : std::string{};
    };
    m.id = text("id");
    m.name = text("name");
    m.version = text("version");
    m.converted_from = text("converted_from");
    m.description = text("description");
    if (const auto* b = v.find("build")) m.build = static_cast<std::uint32_t>(b->number);
    if (const auto h = parse_hex(text("hash"))) m.hash = *h;
    if (const auto* t = v.find("start_tile"); t && t->items.size() == 2) {
        m.start_tile_x = static_cast<std::int32_t>(t->items[0].number);
        m.start_tile_z = static_cast<std::int32_t>(t->items[1].number);
    }
    if (const auto* tiles = v.find("tiles"))
        for (const auto& t : tiles->items)
            if (t.items.size() == 2) m.tiles.emplace_back(static_cast<std::int32_t>(t.items[0].number), static_cast<std::int32_t>(t.items[1].number));
    if (const auto* mounts = v.find("mounts"))
        for (const auto& x : mounts->items) m.mounts.push_back(x.string);
    if (const auto* t = v.find("trains")) m.trains = t->is_boolean() && t->boolean;
    return m;
}

TrackInputs read_track_inputs(const Project& project, const fs::path& installation, const fs::path& output) {
    TrackInputs in;
    std::error_code ec;
    core::HashBuilder key;
    key.add(std::uint64_t{track_rule_version});
    // Content's .tdb (the route's own name first), and its .rtsdb.
    const auto content = project.content();
    fs::path tdb;
    for (const auto& entry : fs::directory_iterator(content, ec))
        if (entry.is_regular_file(ec) && lower(utf8(entry.path().extension())) == ".tdb")
            if (tdb.empty() || lower(utf8(entry.path().stem())) == lower(utf8(fs::path(project.converted_from).filename()))) tdb = entry.path();
    in.database_name = tdb.empty() ? project.id + ".tdb" : utf8(tdb.filename());
    in.signal_database = project_signal_database(project, in.database_name);
    // GLOBAL's tsection.dat.
    fs::path global;
    for (const auto& root : {installation, output.empty() ? fs::path() : output.parent_path().parent_path()})
        if (!root.empty() && fs::exists(root / "GLOBAL" / "tsection.dat", ec)) {
            global = root / "GLOBAL" / "tsection.dat";
            break;
        }
    const auto global_bytes = global.empty() ? std::nullopt : read_file(global);
    if (!global_bytes) {
        in.error = "GLOBAL/tsection.dat not found: the track is built over it";
        return in;
    }
    key.add(core::hash128(*global_bytes));
    auto library = formats::parse_track_sections(*global_bytes);
    if (!library.ok()) {
        in.error = utf8(global) + ": " + library.error;
        return in;
    }
    // Content's tsection.dat.
    if (const auto bytes = fs::exists(content / "tsection.dat", ec) ? read_file(content / "tsection.dat") : std::nullopt) {
        in.route_sections = *bytes;
        auto own = formats::parse_track_sections(*bytes);
        if (!own.ok()) {
            in.error = "tsection.dat: " + own.error;
            return in;
        }
        library.merge(std::move(own));
    }
    key.add(core::hash128(in.route_sections));
    in.sections = std::make_shared<const formats::TrackSectionLibrary>(std::move(library));
    if (!tdb.empty()) {
        const auto bytes = read_file(tdb);
        auto parsed = bytes ? formats::parse_track_database(*bytes) : formats::TrackDatabase{.error = "cannot be read"};
        if (!parsed.ok()) {
            in.error = in.database_name + ": " + parsed.error;
            return in;
        }
        key.add(core::hash128(*bytes));
        in.stood_for = track::track_database_objects(parsed);
        in.original = std::make_shared<const formats::TrackDatabase>(std::move(parsed));
    }
    // The own pieces (a file that does not read is a piece not known: the
    // build tells where it is laid).
    {
        const auto files = track::read_piece_files(content);
        for (const auto& f : files) {
            key.add(f.path);
            key.add(core::hash128(f.bytes));
        }
        in.pieces = std::make_shared<const track::OwnPieces>(track::own_pieces(files));
    }
    // The numbers of the last build.
    const auto numbers = read_file_text(project.scenes() / track::track_ids_file_name);
    if (numbers.unreadable()) {
        // Numbers given anew would be saved over them.
        in.error = std::string("Scenes/") + track::track_ids_file_name + " cannot be read: does another program hold it?";
        return in;
    }
    if (numbers.text) {
        std::string error;
        auto ids = track::load_track_ids(*numbers.text, error);
        if (!ids) {
            in.error = std::string("Scenes/") + track::track_ids_file_name + ": " + error;
            return in;
        }
        in.ids = std::move(*ids);
    }
    in.key = key.digest();
    return in;
}

track::BuiltTrack build_project_track(const scene::Scene& track_scene, const TrackInputs& inputs) {
    if (!inputs.ok()) return {.error = inputs.error};
    return track::build_track({.scene = &track_scene,
                               .pieces = track::library_piece_source(inputs.sections, inputs.pieces),
                               .sections = inputs.sections.get(),
                               .original = inputs.original.get(),
                               .ids = inputs.ids});
}

BuildReport build_project(const Project& project, const BuildOptions& options) {
    BuildReport report;
    const auto content = project.content();
    std::error_code ec;
    if (!fs::is_directory(content, ec)) {
        report.error = utf8(content) + ": the project has no Content folder";
        return report;
    }
    report.output = !options.output.empty() ? options.output : project.output_for(options.installation);
    if (report.output.empty() || (options.output.empty() && project.output.empty() && options.installation.empty())) {
        report.error = "no installation given to build into";
        return report;
    }
    if (options.output.empty() && project.output.empty()) {
        // ROUTES_OPENRTS/<id> shows as ROUTES/<id>: not over an RTS route.
        if (fs::exists(options.installation / "ROUTES" / from_utf8(project.id), ec)) {
            report.error = "ROUTES/" + project.id + " is an installed route: give the project another id";
            return report;
        }
    }
    fs::create_directories(report.output, ec);
    if (ec) {
        report.error = utf8(report.output) + ": " + ec.message();
        return report;
    }

    const auto db_file = project.library() / "build.db";
    auto db = load_database(db_file);
    // Another output folder: nothing of the last build is there (the
    // sources are known as before).
    if (db.output != utf8(report.output))
        for (auto& [_, entry] : db.entries) entry.key = {}, entry.outputs.clear(), entry.error.clear();
    db.output = utf8(report.output);

    // The track built of the track scene: Content's .tdb, tsection.dat and
    // .rtsdb are what it is built with, not carried over.
    const bool builds_track = fs::exists(project.scenes() / "track.scene.json5", ec);
    std::optional<TrackInputs> track_inputs;
    if (builds_track) track_inputs = read_track_inputs(project, options.installation, report.output);
    const auto track_source = [&](const std::string& relative) {
        const auto name = lower(relative);
        return builds_track && name.find('/') == std::string::npos
               && (name == "tsection.dat" || ends_with(name, ".tdb") || (track_inputs->signal_database.there && name == lower(track_inputs->signal_database.name)));
    };
    // A build before 2026-12-28 carried the .rtsdb: its output is the track
    // scene's now, which writes it anew.
    if (const auto carried = builds_track ? db.entries.find(track_inputs->signal_database.name) : db.entries.end(); carried != db.entries.end()) {
        if (const auto track = db.entries.find("Scenes/track.scene.json5"); track != db.entries.end()) {
            track->second.key = {};
            track->second.outputs.insert(track->second.outputs.end(), carried->second.outputs.begin(), carried->second.outputs.end());
        }
        db.entries.erase(carried);
    }

    // The sources, and the import settings beside them.
    std::vector<Job> jobs;
    std::map<std::string, std::string> settings_text; // by the source of Content they belong to (lower case)
    std::set<Source> present;
    std::map<std::string, fs::path> content_files; // Content's, by their names in lower case
    std::vector<SourceState> unread; // the folders whose files are not all known, the files whose names do not read
    std::string track_unread;        // the first folder of Content of them
    // Content/ as the route's folder; Scenes/ under Scenes/ (scenes only),
    // Terrain/ under Terrain/ (its tiles' descriptions: their images are
    // read with them), Scatter/ under Scatter/ (its tiles' instances),
    // Trains/ under Trains/, every file of it as it is.
    for (const auto root : {Root::content, Root::scenes, Root::terrain, Root::scatter, Root::trains}) {
        auto walk = walk_files(source_file(project, {root, {}}), options.cancel);
        for (auto& u : walk.unread) {
            if (root == Root::content && u.folder && track_unread.empty()) track_unread = shown_name({root, u.path}) + ": " + u.why;
            unread.push_back({.source = {root, std::move(u.path)}, .state = SourceState::State::failed, .message = std::move(u.why)});
        }
        for (auto& found : walk.files) {
            const auto& file = found.entry.path();
            auto rule = root == Root::trains ? Rule::copy : rule_for(file);
            if (root == Root::scenes && rule != Rule::scene) continue;
            if (root == Root::terrain && rule != Rule::terrain) continue;
            if (root == Root::scatter && rule != Rule::scatter) continue;
            // A ".terrain.json5" or ".scatter.json5" elsewhere is a file like any other.
            if (root != Root::terrain && rule == Rule::terrain) rule = Rule::copy;
            if (root != Root::scatter && rule == Rule::scatter) rule = Rule::copy;
            if (rule == Rule::settings) {
                if (auto text = read_file(file)) {
                    const auto target = lower(found.path.substr(0, found.path.size() - std::string(settings_suffix).size()));
                    settings_text[target] = std::move(*text);
                }
                continue;
            }
            if (root == Root::content) content_files.emplace(lower(found.path), file);
            if (root == Root::content && track_source(found.path)) continue;
            const Source source{root, std::move(found.path)};
            present.insert(source);
            jobs.push_back({source, file, rule});
        }
    }
    std::sort(jobs.begin(), jobs.end(), [](const Job& a, const Job& b) { return a.source < b.source; });
    const auto in_unread = [&](const Source& source) {
        return std::any_of(unread.begin(), unread.end(), [&](const SourceState& u) {
            return u.source.root == source.root && (u.source.path.empty() || core::fold_case(source.path).starts_with(core::fold_case(u.source.path) + "/"));
        });
    };
    // Its own pieces may be in one: the track stays as it was built.
    if (!track_unread.empty() && track_inputs && track_inputs->ok()) track_inputs->error = track_unread;
    // A file of Content where the project's own scene, ground or planting is built:
    // the project's is.
    const auto output_name_of = [](const Job& job) { return job.rule == Rule::copy || job.rule == Rule::material ? route_name(job.source) : route_name(job.source) + ".orc"; };
    std::map<std::string, const Source*> own_outputs;
    for (const auto& job : jobs)
        if (job.source.root != Root::content) own_outputs.emplace(core::fold_case(output_name_of(job)), &job.source);
    // The project's own .pat files: their names stay theirs, the track
    // scene's paths are written beside them.
    std::set<std::string> own_paths;
    std::string paths_folder = "PATHS";
    for (const auto& job : jobs)
        if (const auto name = core::fold_case(job.source.path); job.source.root == Root::content && name.starts_with("paths/") && ends_with(name, ".pat")) {
            own_paths.insert(name.substr(6, name.size() - 10));
            paths_folder = job.source.path.substr(0, 5);
        }
    // What a model's importer looks for: any file of Content, whatever the
    // case of its name; nothing outside it.
    const auto beside_file = [&](const std::string& folder, const std::string_view file) -> const fs::path* {
        const auto name = under_content(folder, file);
        const auto it = name ? content_files.find(lower(*name)) : content_files.end();
        return it == content_files.end() ? nullptr : &it->second;
    };
    // Where one it looked for is now, from the model's folder; "" nowhere.
    const auto place_now = [&](const std::string& model, const Beside& b) {
        const auto folder = folder_of(model);
        const auto there = [&](const std::string_view file) { return beside_file(folder, file) != nullptr; };
        if (b.written.empty()) return there(b.file) ? b.file : std::string();
        return assets::find_model_image(model, b.written, there).value_or(std::string());
    };
    // What keeps the contact lines' current out of the route (part of the track scene's key).
    const auto no_power = builds_track ? catenary_power_barred(project) : std::string();
    // A partial build: these sources only (the others keep their entries).
    const std::set<Source> only(options.only.begin(), options.only.end());
    const bool power_changed =
        std::any_of(only.begin(), only.end(), [](const Source& s) { return catenary_power_source(route_name(s)) || signal_database_source(route_name(s)); });
    // A prefab changed, or gone (a folder of them): the scenes and prefabs
    // that may be made of it, which their keys tell.
    const auto prefab_of = [](const Source& source) { return source.root == Root::content && scene::prefab_file(source.path); };
    const bool prefab_changed = std::any_of(only.begin(), only.end(), [&](const Source& name) {
        const auto in_it = [&](const Source& source) { return prefab_of(source) && name.root == Root::content && (name.path.empty() || source.path.starts_with(name.path + "/")); };
        return prefab_of(name) || std::any_of(jobs.begin(), jobs.end(), [&](const Job& job) { return in_it(job.source); })
               || std::any_of(db.entries.begin(), db.entries.end(), [&](const auto& entry) { return in_it(source_named(entry.first)); });
    });
    // Named itself, or a folder it is in (the watcher tells a folder whose
    // files changed).
    std::set<Source> named_only;
    for (const auto& changed : options.only) named_only.insert({changed.root, lower(changed.path)});
    const auto touched = [&](const Source& source) {
        for (Source name{source.root, lower(source.path)};;) {
            if (named_only.contains(name)) return true;
            if (name.path.empty()) return false;
            const auto slash = name.path.rfind('/');
            name.path.resize(slash == std::string::npos ? 0 : slash);
        }
    };
    const auto asked = [&](const Job& job) {
        if (touched(job.source)) return true;
        if (prefab_changed && (job.rule == Rule::scene || job.rule == Rule::prefab)) return true;
        if (power_changed && job.source == Source{Root::scenes, "track.scene.json5"}) return true;
        // A terrain tile's image changed: its tile.
        if (job.rule == Rule::terrain) {
            const auto stem = job.source.path.substr(0, job.source.path.size() - std::string(".terrain.json5").size());
            for (const char* suffix : terrain_image_suffixes)
                if (touched({job.source.root, stem + suffix})) return true;
        }
        // A file a model's importer looked for, or a place where it would
        // find an image before the one it has; a shared material a model's
        // material file, or a scene's block, names.
        const auto old = job.rule == Rule::model || job.rule == Rule::material || job.rule == Rule::scene ? db.entries.find(shown_name(job.source)) : db.entries.end();
        if (old == db.entries.end()) return false;
        const auto folder = job.rule == Rule::scene ? std::string() : folder_of(job.source.path);
        bool hit = false;
        const auto look = [&](const std::string_view file) {
            const auto name = under_content(folder, file);
            hit = hit || (name && touched({Root::content, *name}));
            return hit || beside_file(folder, file) != nullptr;
        };
        for (const auto& b : old->second.beside) {
            if (b.written.empty()) static_cast<void>(look(b.file));
            else static_cast<void>(assets::find_model_image(job.source.path, b.written, look));
            if (hit) return true;
        }
        return false;
    };
    std::vector<Job> wanted;
    for (const auto& job : jobs)
        if (only.empty() || asked(job)) wanted.push_back(job);

    Prefabs prefabs(content);
    std::vector<Result> results(wanted.size());
    std::atomic<std::size_t> next{0}, done{0};
    std::mutex progress_mutex, plain_picture_mutex;
    bool plain_picture_written = false;
    const auto run = [&](const Job& job) -> Result {
        Result r;
        r.state.source = job.source;
        const auto in_route = lower(route_name(job.source));
        const auto output_name = output_name_of(job);
        // Another's name: a file of Content called as the project's own; a
        // consist in both CONSISTS and CONSISTS_RTS of Trains.
        if (const auto own = own_outputs.find(core::fold_case(output_name)); own != own_outputs.end() && *own->second != job.source) {
            r.state.state = SourceState::State::failed;
            r.state.message = trf("%s of the project is built into the same file", shown_name(*own->second).c_str());
            return r;
        }
        const auto bytes = read_file(job.file);
        if (!bytes) {
            r.state.state = SourceState::State::failed;
            r.state.message = "cannot be read";
            return r;
        }
        core::HashBuilder key;
        key.add(std::uint64_t{static_cast<std::uint64_t>(job.rule)}).add(std::uint64_t{options.salt});
        const auto content_hash = core::hash128(*bytes);
        if (!bytes->empty()) r.content = content_hash;
        key.add(content_hash);
        ImportSettings settings;
        if (const auto s = job.source.root == Root::content ? settings_text.find(lower(job.source.path)) : settings_text.end(); s != settings_text.end()) {
            std::string error;
            const auto parsed = parse_import_settings(s->second, error);
            if (!parsed) {
                r.state.state = SourceState::State::failed;
                r.state.message = shown_name(job.source) + settings_suffix + ": " + error;
                return r;
            }
            settings = *parsed;
            key.add(std::string_view(settings.text));
        }
        // What it depends on: a shape's .sd; what the last import of another
        // model looked at (below).
        fs::path description;
        const auto model_kind = job.rule == Rule::model ? assets::model_file(utf8(job.file.filename())) : assets::ModelFile::none;
        const bool imported_model = job.rule == Rule::model && model_kind != assets::ModelFile::msts;
        // (A scene names its blocks' materials from Content/.)
        const auto source_folder = job.rule == Rule::scene ? std::string() : folder_of(job.source.path);
        // A scene's (a prefab's) prefabs, its text read for them already.
        std::set<std::string> named;
        json5::ParseResult tree;
        bool with_blocks = false;
        if (imported_model) {
            key.add(std::uint64_t{model_rule_version})
                .add(std::string_view(assets::importer_name(model_kind)))
                .add(std::uint64_t{assets::importer_version(model_kind)})
                .add(std::uint64_t{assets::model_container_version});
        } else if (job.rule == Rule::model) {
            key.add(std::uint64_t{model_rule_version})
                .add(std::uint64_t{assets::msts_shape_importer_version})
                .add(std::uint64_t{assets::model_container_version});
            description = fs::path(job.file).replace_extension(".sd");
            if (!fs::exists(description, ec)) description = fs::path(job.file).replace_extension(".SD");
            if (const auto sd = fs::exists(description, ec) ? read_file(description) : std::nullopt) key.add(core::hash128(*sd));
            else description.clear();
        } else if (job.rule == Rule::material) {
            key.add(std::uint64_t{material_rule_version});
        } else if (job.rule == Rule::texture) {
            key.add(std::uint64_t{texture_rule_version})
                .add(std::uint64_t{assets::ace_importer_version})
                .add(std::uint64_t{assets::image_importer_version})
                .add(std::uint64_t{assets::texture_container_version});
        } else if (job.rule == Rule::scene) {
            key.add(std::uint64_t{scene_rule_version});
            // The track scene: what the track is built with. A tile's: the
            // world objects the track scene stands for.
            if (track_inputs && in_route == "scenes/track.scene.json5") {
                key.add(track_inputs->key);
                if (bytes->find("TrackTrainPath") != std::string::npos) {
                    key.add(std::uint64_t{train_path_rule_version});
                    for (const auto& name : own_paths) key.add(std::string_view(name));
                }
                if (bytes->find("TrackCatenary") != std::string::npos) key.add(std::uint64_t{catenary_power_rule_version}).add(std::string_view(no_power));
                const auto& units = track_inputs->signal_database;
                key.add(std::uint64_t{signal_units_rule_version}).add(std::string_view(units.name)).add(core::hash128(units.bytes));
            } else if (track_inputs && in_route.starts_with("scenes/tiles/") && !track_inputs->stood_for.empty()) {
                key.add(track_inputs->key);
            }
            // What it has of prefabs (a word most scenes have nowhere).
            if (bytes->find("Prefab") != std::string::npos) {
                tree = json5::parse(*bytes);
                if (tree.ok()) named = prefabs_named(*tree.value);
                if (!named.empty()) prefabs.add_to(key, named);
            }
            // Its blocks, a tile's: made into models.
            if (in_route.starts_with("scenes/tiles/") && (names_a_block(*bytes) || (!named.empty() && prefabs.with_blocks(named)))) {
                with_blocks = true;
                key.add(std::uint64_t{block_rule_version}).add(std::uint64_t{assets::block_model_version}).add(std::uint64_t{assets::model_container_version});
            }
        } else if (job.rule == Rule::prefab) {
            prefabs.add_to(key, {job.source.path});
        } else if (job.rule == Rule::terrain) {
            key.add(std::uint64_t{terrain_rule_version})
                .add(std::uint64_t{assets::terrain_importer_version})
                .add(std::uint64_t{assets::terrain_tile_container_version});
            // Its images, there or not.
            const auto name = utf8(job.file.filename());
            const auto stem = name.substr(0, name.size() - std::string(".terrain.json5").size());
            for (const char* suffix : terrain_image_suffixes) {
                const auto image = job.file.parent_path() / from_utf8(stem + suffix);
                if (const auto image_bytes = fs::exists(image, ec) ? read_file(image) : std::nullopt) key.add(core::hash128(*image_bytes));
                else key.add(std::uint64_t{0});
            }
        } else if (job.rule == Rule::scatter) {
            key.add(std::uint64_t{scatter_rule_version})
                .add(std::uint64_t{assets::scatter_version})
                .add(std::uint64_t{assets::scatter_container_version});
        } else {
            key.add(std::uint64_t{copy_rule_version});
        }
        key.add(std::uint64_t{assets::container_version});
        const auto own_key = key.digest();
        // With what its importer looked for: where each is (`place_of`) and
        // the bytes of those it read (`contents_of`, by the place).
        const auto key_with = [&](const std::vector<Beside>& beside, const auto& place_of, const auto& contents_of) {
            core::HashBuilder whole;
            whole.add(own_key);
            for (const auto& b : beside) {
                const std::string place = place_of(b);
                whole.add(std::string_view(b.written)).add(std::string_view(b.written.empty() ? b.file : place)).add(std::uint64_t{!place.empty()});
                if (!b.read || place.empty()) continue;
                const std::optional<core::Hash128> contents = contents_of(place);
                if (contents) whole.add(*contents);
            }
            return whole.digest();
        };
        // The bytes of a file beside it that count: of the model's own material
        // file only where shared materials lie.
        const auto materials_name = imported_model ? formats::shape_material_name(utf8(job.file.filename())) : std::string();
        const auto counted = [&](const std::string_view file, const std::string& contents) {
            return imported_model && file == materials_name ? core::hash128(shared_parts(contents)) : core::hash128(contents);
        };
        const auto known = db.entries.find(shown_name(job.source));
        r.key = own_key;
        if (imported_model || job.rule == Rule::material || with_blocks)
            r.key = key_with(known != db.entries.end() ? known->second.beside : std::vector<Beside>{},
                             [&](const Beside& b) { return place_now(with_blocks ? std::string() : job.source.path, b); },
                             [&](const std::string& place) -> std::optional<core::Hash128> {
                                 const auto* file = beside_file(source_folder, place);
                                 const auto contents = file ? read_file(*file) : std::nullopt;
                                 return contents ? std::optional(counted(place, *contents)) : std::nullopt;
                             });
        const auto output = report.output / from_utf8(output_name);
        if (!options.rebuild && known != db.entries.end() && known->second.key == r.key && known->second.error.empty()
            && (job.rule == Rule::prefab || fs::exists(output, ec))) {
            r.state.state = SourceState::State::skipped;
            r.state.outputs = known->second.outputs;
            r.beside = known->second.beside;
            return r;
        }
        // A prefab: whole, with those inside it; the scenes have it.
        if (job.rule == Rule::prefab) {
            if (const auto objects = prefabs.get(job.source.path); !objects->problems.empty()) {
                r.state.state = SourceState::State::failed;
                r.state.prefab = objects->problems.front();
                r.state.message = scene::prefab_problem_text(*r.state.prefab);
            }
            return r;
        }
        std::string written;
        std::string extra_output; // a route scene's .trk, at the route's root
        std::vector<std::string> more_outputs; // the images a model carries, a material's colour
        bool made = false;                     // a material file: not carried as it is
        // A file beside it as it is read, and the key made of the bytes given,
        // not of those there when all of it has been read: a file saved
        // meanwhile is the next build's.
        std::map<std::string, core::Hash128, std::less<>> given;
        const auto read_beside = [&](const std::string_view file) -> std::optional<std::string> {
            const auto* there = beside_file(source_folder, file);
            auto contents = there ? read_file(*there) : std::nullopt;
            if (contents) given.try_emplace(std::string(file), counted(file, *contents));
            if (there && options.model_read) options.model_read(*there);
            return contents;
        };
        const auto key_of_given = [&] {
            return key_with(r.beside, [](const Beside& b) { return b.found ? b.file : std::string(); },
                            [&](const std::string& place) -> std::optional<core::Hash128> {
                                const auto it = given.find(place);
                                return it != given.end() ? std::optional(it->second) : std::nullopt;
                            });
        };
        if (imported_model) {
            auto import_options = model_import_options(settings);
            import_options.exists = [&](const std::string_view file) { return beside_file(source_folder, file) != nullptr; };
            auto imported = assets::import_model(model_kind, *bytes, utf8(job.file.filename()), read_beside, import_options);
            for (const auto& file : imported.files) r.beside.push_back({.file = file.name, .written = file.written, .read = file.read, .found = file.found});
            // Its material file, and the shared materials that lie on its
            // parts (only whether they are there: their numbers are not in
            // the model).
            const auto materials_text = read_beside(materials_name);
            r.beside.push_back({.file = materials_name, .written = {}, .read = true, .found = materials_text.has_value()});
            auto shared = formats::parse_shape_material(materials_text.value_or(std::string()), materials_name, true);
            std::erase_if(shared.primitives, [&](const formats::ShapeMaterialEntry& entry) {
                if (!entry.material) return true;
                auto file = entry.material->path;
                std::replace(file.begin(), file.end(), '\\', '/');
                const bool there = beside_file(source_folder, file) != nullptr;
                if (std::none_of(r.beside.begin(), r.beside.end(), [&](const Beside& b) { return b.file == file; }))
                    r.beside.push_back({.file = file, .written = {}, .read = false, .found = there});
                return !there;
            });
            r.key = key_of_given();
            if (!imported.ok()) {
                r.state.state = SourceState::State::failed;
                r.state.message = imported.model.error;
                if (imported.failure) r.state.notes = {*imported.failure};
                return r;
            }
            // The images it carries, beside it as built textures.
            for (const auto& image : imported.embedded) {
                auto texture = image.extension == ".ace"     ? assets::import_ace(image.bytes)
                               : image.extension == ".ktx2" ? assets::import_ktx2(image.bytes)
                                                           : assets::import_image(image.bytes, image.extension);
                if (!texture.ok()) {
                    say(imported.warnings, assets::ImportText::texture_unread, {image.name});
                    continue;
                }
                limit_texture(texture.image, settings.max_size);
                texture.origin.source = lower(source_folder + image.name);
                texture.origin.key = r.key;
                const auto image_output = source_folder + image.name + ".orc";
                if (!write_file_atomically(report.output / from_utf8(image_output), assets::write_container(assets::texture_container(texture)))) {
                    r.state.state = SourceState::State::failed;
                    r.state.message = image_output + ": cannot be written";
                    return r;
                }
                more_outputs.push_back(image_output);
            }
            auto& model = imported.model;
            // A shared material stands for the part's own, whole.
            if (!shared.empty() && !model.material_patches.empty()) {
                std::vector<std::string> unused;
                for (const auto& chosen : formats::select_primitives(assets::material_signatures(model), shared, unused))
                    for (const auto part : chosen)
                        if (part < model.material_patches.size()) model.material_patches[part] = {};
            }
            model.origin.source = in_route;
            model.origin.key = r.key;
            std::set<std::string> dependencies;
            for (const auto& b : r.beside)
                if (const auto file = under_content(source_folder, b.file); file && b.found && b.read) dependencies.insert(lower(*file));
            model.origin.dependencies.assign(dependencies.begin(), dependencies.end());
            written = assets::write_container(assets::model_container(model));
            for (const auto& note : imported.warnings) r.state.message += (r.state.message.empty() ? "" : "; ") + note.english();
            r.state.notes = std::move(imported.warnings);
        } else if (job.rule == Rule::model) {
            const auto body = formats::load_binary_shape_body(std::string_view(*bytes));
            if (!body.ok()) {
                r.state.state = SourceState::State::failed;
                r.state.message = body.error;
                return r;
            }
            auto shape = formats::parse_binary_shape_model(*body.body);
            if (!shape.ok()) {
                r.state.state = SourceState::State::failed;
                r.state.message = shape.error;
                return r;
            }
            if (settings.scale != 1.0f) {
                for (auto& v : shape.vertices)
                    for (auto& p : v.position) p *= settings.scale;
                for (auto& m : shape.matrices)
                    for (int k = 9; k < 12; ++k) m.values[k] *= settings.scale;
            }
            auto model = assets::import_msts_shape(shape);
            if (!settings.lod_distances.empty()) model.level_distances = settings.lod_distances;
            if (!description.empty()) {
                if (const auto sd = formats::load_shape_description(description); sd.ok()) {
                    model.description.alternative_texture = sd.value->alternative_texture;
                    model.description.lights = sd.value->lights;
                    model.description.pickup = sd.value->pickup;
                    model.description.dyntrack_length = sd.value->dyntrack_length;
                    model.description.dyntrack_subdivision = sd.value->dyntrack_subdivision;
                }
                model.origin.dependencies.push_back(lower(utf8(fs::relative(description, content, ec))));
            }
            model.origin.source = in_route;
            model.origin.key = r.key;
            written = assets::write_container(assets::model_container(model));
        } else if (job.rule == Rule::texture) {
            const auto extension = lower(utf8(job.file.extension()));
            auto texture = extension == ".ace"     ? assets::import_ace(*bytes)
                           : extension == ".ktx2" ? assets::import_ktx2(*bytes)
                                                 : assets::import_image(*bytes, extension);
            if (!texture.ok()) {
                r.state.state = SourceState::State::failed;
                r.state.message = texture.error;
                return r;
            }
            limit_texture(texture.image, settings.max_size);
            if (!settings.mipmaps) {
                texture.image.mips.clear();
                texture.image.mips_from_file = false;
                texture.image.bc1.clear();
                texture.image.blocks.clear();
            }
            texture.origin.source = in_route;
            texture.origin.key = r.key;
            written = assets::write_container(assets::texture_container(texture));
        } else if (job.rule == Rule::scene) {
            const auto loaded = tree.ok() ? scene::scene_from_json5(*tree.value, assets::world_registry())
                                          : scene::load_scene(*bytes, assets::world_registry());
            if (!loaded.ok()) {
                r.state.state = SourceState::State::failed;
                r.state.message = loaded.error;
                return r;
            }
            // The prefabs' copies: their parts plain objects, as if placed
            // one by one.
            if (!named.empty()) {
                const auto expanded = scene::expand_prefabs(*loaded.scene, [&](const std::string& path) { return prefabs.get(path); }, assets::world_registry());
                if (!expanded.problems.empty()) {
                    r.state.state = SourceState::State::failed;
                    r.state.prefab = expanded.problems.front();
                    r.state.message = scene::prefab_problem_text(*r.state.prefab);
                    return r;
                }
                if (const auto tile = assets::parse_tile_scene_name(utf8(job.file.filename()))) assets::link_prefab_parts(*loaded.scene, tile->first, tile->second);
                scene::bake_prefabs(*loaded.scene);
            }
            // What only the editor reads stays in the project.
            scene::strip_editor_only(*loaded.scene);
            const bool track_scene = track_inputs && in_route == "scenes/track.scene.json5";
            // A tile's TrackObj and Dyntrack the track scene stands for: left out.
            if (track_inputs && !track_inputs->stood_for.empty() && in_route.starts_with("scenes/tiles/")) {
                std::vector<scene::Object*> gone;
                for (auto* object : loaded.scene->ordered()) {
                    const auto* msts = object->get<assets::MstsObject>();
                    const auto* link = object->get<scene::MstsLink>();
                    if (msts && link && !object->parent()
                        && (msts->kind == formats::WorldObjectKind::track || msts->kind == formats::WorldObjectKind::dynamic_track)
                        && track_inputs->stood_for.contains({link->tile_x, link->tile_z, link->uid}))
                        gone.push_back(object);
                }
                for (auto* object : gone) loaded.scene->destroy(*object);
            }
            // The track: the route's .tdb and tsection.dat.
            if (track_scene) {
                if (!track_inputs->ok()) {
                    r.state.state = SourceState::State::failed;
                    r.state.message = "the track: " + track_inputs->error;
                    return r;
                }
                const auto track = build_project_track(*loaded.scene, *track_inputs);
                if (!track.ok()) {
                    r.state.state = SourceState::State::failed;
                    r.state.message = "the track: " + track.error;
                    return r;
                }
                // The items' numbers the build gave: in the built scene, so
                // the signals' placements name them.
                track::number_track_items(*loaded.scene, track);
                const auto files = track::route_track_files(track, track_inputs->route_sections);
                for (const auto& [name, text] : {std::pair{track_inputs->database_name, &files.database}, std::pair{std::string("tsection.dat"), &files.sections}}) {
                    if (!write_file_atomically(report.output / from_utf8(name), *text)) {
                        r.state.state = SourceState::State::failed;
                        r.state.message = name + ": cannot be written";
                        return r;
                    }
                    more_outputs.push_back(name);
                }
                // The numbers, for the next build (the project's: kept with
                // it; not part of the key, they follow from the scene).
                if (track.ids != track_inputs->ids) {
                    const auto ids_file = project.scenes() / track::track_ids_file_name;
                    if (!write_file_atomically(ids_file, track::save_track_ids(track.ids))) {
                        r.state.state = SourceState::State::failed;
                        r.state.message = utf8(ids_file) + ": cannot be written";
                        return r;
                    }
                }
                if (!track.issues.empty())
                    r.state.message = std::to_string(track.issues.size()) + " track issues, the first: " + track::track_build_issue_message(track.issues.front());
                const auto note = [&](const std::string& text) { r.state.message += (r.state.message.empty() ? "" : "; ") + text; };
                // Its contact lines' current: the route's electrification.
                if (has_catenary_power(*loaded.scene)) {
                    const auto power = no_power.empty() ? catenary_power(*loaded.scene, *track_inputs, track) : CatenaryPower{.notes = {no_power}};
                    if (power.any()) {
                        const auto stem = track_inputs->database_name.substr(0, track_inputs->database_name.rfind('.'));
                        for (const auto& [name, text] : {std::pair{stem + ".electrotype", formats::write_electric_types(power.types)},
                                                         std::pair{stem + ".electrodb", formats::write_electro_database(power.database)}}) {
                            if (!write_file_atomically(report.output / from_utf8(name), text)) {
                                r.state.state = SourceState::State::failed;
                                r.state.message = name + ": cannot be written";
                                return r;
                            }
                            more_outputs.push_back(name);
                        }
                    }
                    if (!power.notes.empty()) note(std::to_string(power.notes.size()) + " contact line notes, the first: " + power.notes.front());
                }
                // Its train paths.
                if (has_train_paths(*loaded.scene)) {
                    const auto paths = train_path_files(*loaded.scene, *track_inputs, track, own_paths);
                    if (!paths.files.empty()) fs::create_directories(report.output / from_utf8(paths_folder), ec);
                    for (const auto& path : paths.files) {
                        const auto name = paths_folder + "/" + path.name;
                        if (!write_file_atomically(report.output / from_utf8(name), path.bytes)) {
                            r.state.state = SourceState::State::failed;
                            r.state.message = name + ": cannot be written";
                            return r;
                        }
                        more_outputs.push_back(name);
                    }
                    if (!paths.notes.empty()) note(std::to_string(paths.notes.size()) + " train path notes, the first: " + paths.notes.front());
                }
                // Its signals' names: the .rtsdb.
                const auto& units = track_inputs->signal_database;
                if (const auto network = units.there || tells_signal_units(*loaded.scene) ? built_track_network(*track_inputs, track) : nullptr) {
                    const auto file = build_signal_units(scene_signal_units(*loaded.scene, track), *track_inputs, *network, original_signal_units(*track_inputs).get());
                    if (!file.bytes.empty()) {
                        if (const auto kept = keep_changed_signal_database(project, report.output, units, file.bytes); !kept.empty())
                            note(units.name + " was changed in the built route: kept as Library/" + kept + ", put it into Content to build with it");
                        if (!write_file_atomically(report.output / from_utf8(units.name), file.bytes)
                            || !write_file_atomically(project.library() / signal_database_hash_file, hex(core::hash128(file.bytes)))) {
                            r.state.state = SourceState::State::failed;
                            r.state.message = units.name + ": cannot be written";
                            return r;
                        }
                        more_outputs.push_back(units.name);
                    }
                    if (!file.issues.empty())
                        note(std::to_string(file.issues.size()) + " notes on the signals' names, the first: " + track::track_build_issue_message(file.issues.front()));
                }
            }
            // A tile's blocks: the models of them, in the scene as objects.
            if (const auto tile = with_blocks ? assets::parse_tile_scene_name(utf8(job.file.filename())) : std::nullopt) {
                auto merged = merge_blocks(*loaded.scene, tile->first, tile->second, read_beside);
                for (const auto& look : merged.materials) r.beside.push_back({.file = look.name, .written = {}, .read = true, .found = look.found});
                r.key = key_of_given();
                const auto write_beside = [&](const std::string& name, const std::string& contents) {
                    const auto file = report.output / from_utf8(name);
                    fs::create_directories(file.parent_path(), ec);
                    if (write_file_atomically(file, contents)) {
                        more_outputs.push_back(name);
                        return true;
                    }
                    r.state.state = SourceState::State::failed;
                    r.state.message = name + ": cannot be written";
                    return false;
                };
                for (auto& file : merged.files) {
                    file.model.origin.source = lower(file.name);
                    file.model.origin.key = r.key;
                    if (!write_beside(file.name + ".orc", assets::write_container(assets::model_container(file.model)))) return r;
                }
                if (!merged.files.empty()) {
                    // The plain faces' picture, one for the route.
                    const std::lock_guard lock(plain_picture_mutex);
                    const auto name = std::string(block_models_folder) + std::string(plain_block_image) + ".orc";
                    if (plain_picture_written && fs::exists(report.output / from_utf8(name), ec)) {
                        more_outputs.push_back(name);
                    } else {
                        const auto& plain = *assets::plain_block_picture();
                        auto texture = assets::import_image(formats::encode_png(plain.width, plain.height, plain.pixels), ".png");
                        texture.origin.source = lower(name.substr(0, name.size() - 4));
                        if (!write_beside(name, assets::write_container(assets::texture_container(texture)))) return r;
                        plain_picture_written = true;
                    }
                }
                const auto note = [&](const std::string& text) { r.state.message += (r.state.message.empty() ? "" : "; ") + text; };
                for (const auto& look : merged.materials) {
                    if (!look.found) note("the material " + look.name + " of a figure is not there: its faces are plain");
                    else if (!look.error.empty()) note(look.error);
                }
                if (!merged.empty.empty()) note(std::to_string(merged.empty.size()) + " figures with nothing in them, the first: " + merged.empty.front());
            }
            const auto built = scene::build_scene(*loaded.scene);
            assets::Container c;
            c.type = assets::AssetType::scene;
            c.type_version = scene::scene_format_version;
            c.importer = "scene";
            c.importer_version = scene_rule_version;
            c.key = r.key;
            c.sections.push_back({assets::fourcc("SCEN"), std::string(built.begin(), built.end())});
            written = assets::write_container(c);
            // The route's own values: the .trk the game reads.
            if (const auto trk = assets::scene_route_file(*loaded.scene)) {
                if (!write_file_atomically(report.output / from_utf8(trk->file), trk->bytes)) {
                    r.state.state = SourceState::State::failed;
                    r.state.message = trk->file + ": cannot be written";
                    return r;
                }
                extra_output = trk->file;
            }
        } else if (job.rule == Rule::terrain) {
            const auto folder = job.file.parent_path();
            auto imported = assets::import_terrain_tile(*bytes, utf8(job.file.filename()), [&](const std::string_view file) {
                return read_file(folder / from_utf8(std::string(file)));
            });
            if (!imported.ok()) {
                r.state.state = SourceState::State::failed;
                r.state.message = imported.error;
                return r;
            }
            auto container = assets::terrain_tile_container(imported.tile);
            container.key = r.key;
            written = assets::write_container(container);
            if (!imported.warnings.empty()) r.state.message = imported.warnings.front();
        } else if (job.rule == Rule::scatter) {
            const auto name = utf8(job.file.filename());
            if (!assets::parse_scatter_tile_name(name)) {
                r.state.state = SourceState::State::failed;
                r.state.message = name + ": its name is not <x>_<z>.scatter.json5";
                return r;
            }
            const auto tile = assets::parse_scatter_tile(*bytes, name);
            if (!tile.ok()) {
                r.state.state = SourceState::State::failed;
                r.state.message = tile.error;
                return r;
            }
            auto container = assets::scatter_tile_container(tile);
            container.key = r.key;
            written = assets::write_container(container);
        } else if (job.rule == Rule::material) {
            if (!material_model(job.source.path).empty()) {
                auto out = write_out_materials(*bytes, job.source.path, read_beside);
                for (const auto& file : out.files) r.beside.push_back({.file = file.name, .written = {}, .read = true, .found = file.found});
                r.key = key_of_given();
                made = out.shared;
                written = std::move(out.text);
                r.state.message = out.error;
                for (const auto& note : out.notes) r.state.message += (r.state.message.empty() ? "" : "; ") + note.english();
                r.state.notes = std::move(out.notes);
            } else {
                // A shared one with no picture of its own: its colour's.
                const auto own = formats::parse_material(*bytes, job.source.path, true);
                r.key = key_of_given();
                if (own.ok() && own.patch.base_color && own.patch.base_color->path.empty()) {
                    auto texture = assets::import_image(colour_picture(own.patch), ".png");
                    const auto picture = colour_picture_name(job.source.path);
                    texture.origin.source = lower(picture);
                    texture.origin.key = r.key;
                    if (!write_file_atomically(report.output / from_utf8(picture + ".orc"), assets::write_container(assets::texture_container(texture)))) {
                        r.state.state = SourceState::State::failed;
                        r.state.message = picture + ".orc: cannot be written";
                        return r;
                    }
                    more_outputs.push_back(picture + ".orc");
                    made = true;
                }
                r.state.message = own.error;
                written = *bytes;
            }
        } else {
            written = *bytes;
        }
        if (!write_file_atomically(output, written)) {
            r.state.state = SourceState::State::failed;
            r.state.message = utf8(output) + ": cannot be written";
            return r;
        }
        r.state.state = job.rule == Rule::copy || (job.rule == Rule::material && !made) ? SourceState::State::carried : SourceState::State::built;
        r.state.outputs = {output_name};
        if (!extra_output.empty()) r.state.outputs.push_back(extra_output);
        r.state.outputs.insert(r.state.outputs.end(), more_outputs.begin(), more_outputs.end());
        return r;
    };
    // A file there is no memory for, or that breaks in its importer's hands,
    // fails alone, not the build with the program.
    const auto run_alone = [&](const Job& job) {
        Result r;
        r.state.source = job.source;
        r.state.state = SourceState::State::failed;
        const auto no_memory = [&] {
            r.state.message = assets::import_text(assets::ImportText::too_big);
            r.state.notes.push_back({assets::ImportText::too_big, {}});
        };
        try {
            return run(job);
        } catch (const std::bad_alloc&) {
            no_memory();
        } catch (const std::length_error&) {
            no_memory();
        } catch (const std::exception& e) {
            r.state.message = e.what();
        }
        return r;
    };
    const auto worker = [&] {
        for (;;) {
            if (options.cancel && options.cancel->load()) return;
            const auto i = next.fetch_add(1);
            if (i >= wanted.size()) return;
            results[i] = run_alone(wanted[i]);
            const auto count = done.fetch_add(1) + 1;
            if (options.progress) {
                const std::lock_guard lock(progress_mutex);
                options.progress(count, wanted.size());
            }
        }
    };
    const unsigned threads = (std::max)(1u, (std::min)(options.jobs ? options.jobs : std::thread::hardware_concurrency(),
                                                       static_cast<unsigned>((std::max)(std::size_t{1}, wanted.size()))));
    {
        std::vector<std::jthread> pool;
        for (unsigned t = 1; t < threads; ++t) pool.emplace_back(worker);
        worker();
    }
    if (options.cancel && options.cancel->load()) {
        report.error = "the build was stopped";
        return report;
    }

    // The database, and what is no longer made.
    std::set<std::string> kept_outputs;
    std::set<std::string> old_outputs;
    for (const auto& [source, entry] : db.entries)
        for (const auto& o : entry.outputs) old_outputs.insert(o);
    for (const auto& r : results) {
        const auto source = shown_name(r.state.source);
        Entry e;
        e.key = r.key;
        e.outputs = r.state.outputs;
        e.beside = r.beside;
        if (r.state.state == SourceState::State::failed) {
            e.error = r.state.message.empty() ? "failed" : r.state.message;
            ++report.failed;
            // Its old output stays until it builds again.
            if (const auto old = db.entries.find(source); old != db.entries.end()) e.outputs = old->second.outputs;
        } else if (r.state.state == SourceState::State::skipped) {
            ++report.skipped;
        } else {
            ++report.built;
        }
        e.content = r.content;
        e.since = db.build + 1;
        if (const auto old = db.entries.find(source); old != db.entries.end()) e.since = old->second.since;
        db.entries[source] = std::move(e);
        report.sources.push_back(r.state);
    }
    std::set<std::string> names_now; // Content's, folded
    for (const auto& source : present)
        if (source.root == Root::content) names_now.insert(core::fold_case(source.path));
    for (auto it = db.entries.begin(); it != db.entries.end();) {
        const auto source = source_named(it->first);
        // Not seen, and nobody knows whether it is gone: there as before.
        if (!present.contains(source) && in_unread(source)) present.insert(source);
        if (present.contains(source)) {
            ++it;
            continue;
        }
        // Content's alone: a scene or a terrain tile is found by its name.
        // One called the same in another case is found as before.
        if (it->second.content != core::Hash128{} && source.root == Root::content && !names_now.contains(core::fold_case(source.path)))
            db.gone[it->first] = {.content = it->second.content, .since = it->second.since, .until = db.build + 1};
        it = db.entries.erase(it);
    }
    report.failed += unread.size();
    for (auto& u : unread) report.sources.push_back(std::move(u));
    for (const auto& source : present) db.gone.erase(shown_name(source));
    while (db.gone.size() > most_gone)
        db.gone.erase(std::min_element(db.gone.begin(), db.gone.end(), [](const auto& a, const auto& b) { return a.second.until < b.second.until; }));
    report.moved = moved_outside(db);
    for (const auto& [source, entry] : db.entries)
        for (const auto& o : entry.outputs) kept_outputs.insert(o);
    std::map<std::string, std::string> kept_folded;
    for (const auto& o : kept_outputs) kept_folded.emplace(core::fold_case(o), o);
    for (const auto& o : old_outputs) {
        if (kept_outputs.contains(o)) continue;
        const auto file = report.output / from_utf8(o);
        // The same file under a name of another case, built just now.
        if (const auto same = kept_folded.find(core::fold_case(o)); same != kept_folded.end() && fs::equivalent(file, report.output / from_utf8(same->second), ec)) continue;
        if (fs::remove(file, ec)) report.deleted.push_back(o);
        // Folders left empty go too.
        for (auto folder = file.parent_path(); folder != report.output && fs::is_directory(folder, ec) && fs::is_empty(folder, ec);
             folder = folder.parent_path())
            fs::remove(folder, ec);
    }

    // The project's trains, as they are now.
    report.trains = look_at_trains(project, present, options, report.output);
    for (auto& state : report.sources)
        for (const auto& problem : report.trains.problems)
            if (state.source == problem.source && state.state != SourceState::State::failed) state.message = train_problem_text(problem);

    // The build's hash: every source's key, in order.
    core::HashBuilder all;
    for (const auto& [source, entry] : db.entries) all.add(std::string_view(source)).add(entry.key);
    report.hash = all.digest();
    ++db.build;
    write_file_atomically(db_file, database_text(db));

    // The manifest, last.
    RouteManifest m;
    m.id = project.id;
    m.name = project.name;
    m.version = options.version;
    m.build = db.build;
    m.hash = report.hash;
    m.start_tile_x = project.start_tile_x;
    m.start_tile_z = project.start_tile_z;
    m.mounts = project.mounts;
    m.converted_from = project.converted_from;
    m.trains = report.trains.files > 0;
    for (const auto& there : present) {
        if (there.root == Root::trains) continue;
        const auto source = route_name(there);
        const auto slash = source.find('/');
        const auto folder = lower(source.substr(0, slash == std::string::npos ? 0 : slash));
        const auto name = source.substr(source.rfind('/') + 1);
        if (folder == "world")
            if (const auto tile = world_tile(name)) m.tiles.push_back(*tile);
        if (lower(source).starts_with("scenes/tiles/"))
            if (const auto tile = assets::parse_tile_scene_name(name)) m.tiles.push_back(*tile);
        if (slash == std::string::npos && m.description.empty() && ends_with(lower(source), ".trk"))
            if (const auto text = read_file(source_file(project, there))) m.description = *text;
    }
    // The .trk of the project's own (below) from a build before, no
    // source's output now: gone (made again below if still wanted), so it
    // never stands in for one a source gives.
    const std::string own_trk = lower(project.id + ".trk");
    if (std::none_of(kept_outputs.begin(), kept_outputs.end(), [&](const std::string& o) { return lower(o) == own_trk; }))
        fs::remove(report.output / from_utf8(project.id + ".trk"), ec);
    // A converted route's .trk is made of its route scene.
    if (m.description.empty())
        for (const auto& entry : fs::directory_iterator(report.output, ec))
            if (entry.is_regular_file(ec) && ends_with(lower(utf8(entry.path().filename())), ".trk"))
                if (const auto text = read_file(entry.path())) {
                    m.description = *text;
                    break;
                }
    // None at all (a project made new before 2026-12-09, or its route
    // scene deleted): the project's own, so that the route opens. Before
    // (testers 2026-12-09, v0.66.0) the editor started on such a route
    // closed at once: "No .trk file".
    if (m.description.empty()) {
        const auto bytes = formats::utf16_file_bytes(formats::route_file_text(project_route_definition(project), {}));
        if (write_file_atomically(report.output / from_utf8(project.id + ".trk"), bytes))
            m.description = bytes;
        else
            report.error = project.id + ".trk: cannot be written";
    }
    std::sort(m.tiles.begin(), m.tiles.end());
    m.tiles.erase(std::unique(m.tiles.begin(), m.tiles.end()), m.tiles.end());
    // Nothing in it changed but the build's number: the file stays.
    const auto manifest_file = report.output / "route.orc";
    const auto manifest_there = read_file(manifest_file);
    std::string old_error;
    if (const auto old = manifest_there ? read_manifest(*manifest_there, old_error) : std::nullopt) {
        auto same = m;
        same.build = old->build;
        if (manifest_bytes(same) == *manifest_there) return report;
    }
    if (!write_file_atomically(manifest_file, manifest_bytes(m))) report.error = utf8(manifest_file) + ": cannot be written";
    return report;
}

bool pack_built_route(const fs::path& built, std::string& error) {
    std::error_code ec;
    if (!fs::is_directory(built, ec)) {
        error = utf8(built) + ": not built";
        return false;
    }
    auto archive = built;
    archive += ".zip";
    core::ZipWriter zip(archive);
    auto walk = walk_files(built);
    if (!walk.unread.empty()) {
        error = utf8(built / from_utf8(walk.unread.front().path)) + ": " + walk.unread.front().why;
        return false;
    }
    std::sort(walk.files.begin(), walk.files.end(), [](const WalkedFile& a, const WalkedFile& b) { return a.path < b.path; });
    for (const auto& [name, entry] : walk.files) {
        const auto bytes = read_file(entry.path());
        if (!bytes) {
            error = utf8(entry.path()) + ": cannot be read";
            return false;
        }
        // Built containers are compressed already.
        const auto method = ends_with(lower(name), ".orc") ? core::ZipMethod::stored : core::ZipMethod::zstd;
        if (!zip.add(name, *bytes, {.method = method})) {
            error = zip.error();
            return false;
        }
    }
    if (!zip.finish()) {
        error = zip.error();
        return false;
    }
    return true;
}

} // namespace openrts::project
