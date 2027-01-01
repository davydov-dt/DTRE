// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/project/references.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <map>
#include <set>
#include <thread>
#include <tuple>

#include <openrts/assets/model_import.hpp>
#include <openrts/assets/scatter.hpp>
#include <openrts/assets/terrain_tile.hpp>
#include <openrts/formats/shape_binary.hpp>
#include <openrts/formats/shape_file.hpp>
#include <openrts/formats/terrain.hpp>
#include <openrts/project/build.hpp>
#include <openrts/reflect/reflect.hpp>
#include <openrts/scene/components.hpp>
#include <openrts/scene/prefab.hpp>
#include <openrts/scene/scene.hpp>

namespace openrts::project {

namespace fs = std::filesystem;
namespace json5 = core::json5;

namespace {

std::string utf8(const fs::path& path) {
    const auto text = path.generic_u8string();
    return std::string(text.begin(), text.end());
}

bool ends_with(const std::string_view s, const std::string_view tail) {
    return s.size() >= tail.size() && s.substr(s.size() - tail.size()) == tail;
}

std::string_view file_name(const std::string_view path) {
    const auto cut = path.find_last_of('/');
    return cut == std::string_view::npos ? path : path.substr(cut + 1);
}

std::string_view folder_of(const std::string_view path) {
    const auto cut = path.find_last_of('/');
    return cut == std::string_view::npos ? std::string_view() : path.substr(0, cut);
}

std::string_view extension_of(const std::string_view path) {
    const auto name = file_name(path);
    const auto dot = name.find_last_of('.');
    return dot == std::string_view::npos ? std::string_view() : name.substr(dot);
}

std::string joined(const std::string_view folder, const std::string_view name) {
    return folder.empty() ? std::string(name) : std::string(folder) + "/" + std::string(name);
}

// What a file is, by its folder and its name.
enum class Kind : std::uint8_t {
    none,
    scene, prefab, material, terrain, scatter, piece, project, // JSON5 of openRTS's
    gltf, glb, obj, mtl, fbx,
    shape_override, // .openrts
    car,            // .wag.openrts, .eng.openrts: the models on its points
    markup,         // .rml, .rcss
    msts_text, shape, world, terrain_tile, // MSTS's
    script, // .luau: its texts' names are listed, never changed
};

constexpr std::string_view piece_suffix = ".trackpiece.json5";
constexpr std::string_view material_suffix = ".material.json5";
constexpr std::string_view settings_suffix = ".import.json5";
constexpr std::string_view override_suffix = ".openrts";

Kind kind_of(const Source& file) {
    const auto name = core::fold_case(file.path);
    // Of its own folder each: in Content a scene, a tile or a project.json5
    // is a file like any other.
    if (file.root == Root::project) return name == "project.json5" ? Kind::project : Kind::none;
    if (file.root == Root::scenes) return ends_with(name, ".scene.json5") ? Kind::scene : Kind::none;
    if (file.root == Root::terrain) return ends_with(name, ".terrain.json5") ? Kind::terrain : Kind::none;
    if (file.root == Root::scatter) return ends_with(name, ".scatter.json5") ? Kind::scatter : Kind::none;
    if (file.root == Root::trains) return ends_with(name, ".wag.openrts") || ends_with(name, ".eng.openrts") ? Kind::car : Kind::none; // consists name nothing of Content
    if (ends_with(name, scene::prefab_suffix)) return Kind::prefab;
    if (ends_with(name, material_suffix)) return Kind::material;
    if (ends_with(name, piece_suffix)) return Kind::piece;
    const auto extension = extension_of(name);
    if (extension == ".gltf") return Kind::gltf;
    if (extension == ".glb") return Kind::glb;
    if (extension == ".obj") return Kind::obj;
    if (extension == ".mtl") return Kind::mtl;
    if (extension == ".fbx") return Kind::fbx;
    if (extension == ".openrts") return Kind::shape_override;
    if (extension == ".rml" || extension == ".rcss") return Kind::markup;
    if (extension == ".s") return Kind::shape;
    if (extension == ".w") return Kind::world;
    if (extension == ".t") return Kind::terrain_tile;
    if (extension == ".trk" || extension == ".env" || extension == ".sms" || extension == ".ws" || extension == ".dat" || extension == ".haz"
        || extension == ".sd" || extension == ".ref")
        return Kind::msts_text;
    if (extension == ".luau" || extension == ".lua") return Kind::script;
    return Kind::none;
}

bool own_kind(const Kind kind) {
    switch (kind) {
    case Kind::scene:
    case Kind::prefab:
    case Kind::material:
    case Kind::terrain:
    case Kind::scatter:
    case Kind::piece:
    case Kind::project:
    case Kind::gltf:
    case Kind::glb:
    case Kind::obj:
    case Kind::mtl:
    case Kind::shape_override:
    case Kind::car:
    case Kind::markup: return true;
    default: return false;
    }
}

bool is_image(const std::string_view folded_extension) {
    static constexpr std::array<std::string_view, 7> kinds{".ace", ".png", ".jpg", ".jpeg", ".tga", ".bmp", ".dds"};
    return std::find(kinds.begin(), kinds.end(), folded_extension) != kinds.end();
}

bool is_model(const std::string_view folded_extension) { return assets::model_file(folded_extension) != assets::ModelFile::none; }

// The seasons' and the night's folders beside an image's (the game looks for
// the image there first).
constexpr std::array<std::string_view, 9> variant_folders{"SNOW",   "NIGHT",      "SPRING",     "AUTUMN",    "WINTER",
                                                          "SPRINGSNOW", "AUTUMNSNOW", "WINTERSNOW", "SUMMER"};

// ---- Texts --------------------------------------------------------------

// A file's text as UTF-8, and whether it was UTF-16LE with its mark.
struct Text {
    std::string utf8;
    bool utf16 = false;
};

std::optional<Text> decode(const std::string_view bytes) {
    if (bytes.size() < 2 || static_cast<unsigned char>(bytes[0]) != 0xFF || static_cast<unsigned char>(bytes[1]) != 0xFE)
        return Text{.utf8 = std::string(bytes)};
    if (bytes.size() % 2 != 0) return std::nullopt;
    Text out{.utf16 = true};
    out.utf8.reserve(bytes.size() / 2);
    const auto unit = [&](const std::size_t i) {
        return static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[i]) | (static_cast<unsigned char>(bytes[i + 1]) << 8));
    };
    for (std::size_t i = 2; i < bytes.size(); i += 2) {
        auto code = unit(i);
        if (code >= 0xD800 && code <= 0xDBFF && i + 3 < bytes.size()) {
            const auto low = unit(i + 2);
            if (low >= 0xDC00 && low <= 0xDFFF) {
                code = 0x10000 + ((code - 0xD800) << 10) + (low - 0xDC00);
                i += 2;
            }
        }
        const auto put = [&](const std::uint32_t c) { out.utf8.push_back(static_cast<char>(c)); };
        if (code < 0x80) {
            put(code);
        } else if (code < 0x800) {
            put(0xC0 | (code >> 6));
            put(0x80 | (code & 0x3F));
        } else if (code < 0x10000) {
            put(0xE0 | (code >> 12));
            put(0x80 | ((code >> 6) & 0x3F));
            put(0x80 | (code & 0x3F));
        } else {
            put(0xF0 | (code >> 18));
            put(0x80 | ((code >> 12) & 0x3F));
            put(0x80 | ((code >> 6) & 0x3F));
            put(0x80 | (code & 0x3F));
        }
    }
    return out;
}

std::string encode(const std::string_view text, const bool utf16) {
    if (!utf16) return std::string(text);
    std::string out("\xFF\xFE", 2);
    out.reserve(text.size() * 2 + 2);
    const auto put = [&](const std::uint32_t unit) {
        out.push_back(static_cast<char>(unit & 0xFF));
        out.push_back(static_cast<char>((unit >> 8) & 0xFF));
    };
    for (std::size_t i = 0; i < text.size();) {
        const auto lead = static_cast<unsigned char>(text[i]);
        const std::size_t length = lead < 0x80 ? 1 : lead < 0xE0 ? 2 : lead < 0xF0 ? 3 : 4;
        std::uint32_t code = length == 1 ? lead : length == 2 ? lead & 0x1Fu : length == 3 ? lead & 0x0Fu : lead & 0x07u;
        for (std::size_t k = 1; k < length && i + k < text.size(); ++k) code = (code << 6) | (static_cast<unsigned char>(text[i + k]) & 0x3Fu);
        i += length;
        if (code >= 0x10000) {
            code -= 0x10000;
            put(0xD800 + (code >> 10));
            put(0xDC00 + (code & 0x3FF));
        } else {
            put(code);
        }
    }
    return out;
}

// A string token's end in JSON5 (past its closing quote); npos when `at` is
// no string's start.
std::size_t string_end(const std::string_view text, const std::size_t at) {
    if (at >= text.size() || (text[at] != '"' && text[at] != '\'')) return std::string_view::npos;
    const char quote = text[at];
    for (std::size_t i = at + 1; i < text.size(); ++i) {
        if (text[i] == '\\') ++i;
        else if (text[i] == quote) return i + 1;
    }
    return std::string_view::npos;
}

// The references read of a JSON5 tree know their strings' lines and columns
// (kept in line and begin): their bytes in the text, in one pass.
void locate_strings(const std::string_view text, std::vector<Reference>& references) {
    std::vector<Reference*> order;
    order.reserve(references.size());
    for (auto& r : references)
        if (r.written == Written::json5 || r.written == Written::uri) order.push_back(&r);
    std::stable_sort(order.begin(), order.end(), [](const Reference* a, const Reference* b) {
        return a->line != b->line ? a->line < b->line : a->begin < b->begin;
    });
    std::size_t at = 0;
    int line = 1;
    std::uint32_t column = 1;
    const auto step = [&] {
        const auto c = static_cast<unsigned char>(text[at++]);
        if (c == '\n') {
            ++line;
            column = 1;
        } else if ((c & 0xC0) != 0x80) {
            ++column;
        }
    };
    for (auto* r : order) {
        while (at < text.size() && (line < r->line || (line == r->line && column < r->begin))) step();
        // The column's character: past the continuation bytes of the one before.
        while (at < text.size() && (static_cast<unsigned char>(text[at]) & 0xC0) == 0x80) step();
        const auto end = string_end(text, at);
        if (end == std::string_view::npos) {
            r->written = Written::binary; // not found again: not changed
            r->begin = r->end = 0;
            continue;
        }
        r->begin = static_cast<std::uint32_t>(at);
        r->end = static_cast<std::uint32_t>(end);
    }
}

std::string percent_decoded(const std::string_view uri) {
    std::string out;
    out.reserve(uri.size());
    const auto digit = [](const char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; };
    for (std::size_t i = 0; i < uri.size(); ++i) {
        if (uri[i] == '%' && i + 2 < uri.size() && digit(uri[i + 1]) >= 0 && digit(uri[i + 2]) >= 0) {
            out.push_back(static_cast<char>(digit(uri[i + 1]) * 16 + digit(uri[i + 2])));
            i += 2;
        } else {
            out.push_back(uri[i]);
        }
    }
    return out;
}

// `raw`: letters past ASCII and spaces stay as they are (as the file has
// them already).
std::string percent_encoded(const std::string_view text, const bool raw) {
    static constexpr std::string_view kept = "-._~/!$&'()*+,;=@";
    std::string out;
    for (const char c : text) {
        const auto u = static_cast<unsigned char>(c);
        if ((u >= '0' && u <= '9') || (u >= 'A' && u <= 'Z') || (u >= 'a' && u <= 'z') || kept.find(c) != std::string_view::npos
            || (raw && (u >= 0x80 || c == ' '))) {
            out.push_back(c);
        } else {
            static constexpr char digits[] = "0123456789ABCDEF";
            out.push_back('%');
            out.push_back(digits[u >> 4]);
            out.push_back(digits[u & 15]);
        }
    }
    return out;
}

// The files led to, Content's and the game's apart.
std::string user_key(const std::string_view path, const bool game) { return (game ? "/" : "") + core::fold_case(path); }

// ---- openRTS's files -----------------------------------------------------

struct Collector {
    FileReferences& out;
    std::uint64_t object = 0;
    std::string object_name;

    Reference& add(std::string text, const LookIn look, const Written written, std::string what, const int line, const std::uint32_t begin,
                   const std::uint32_t end) {
        out.references.push_back({.text = std::move(text), .look = look, .written = written, .what = std::move(what), .object = object,
                                  .object_name = object_name, .line = line, .begin = begin, .end = end});
        return out.references.back();
    }
    // A JSON5 string; its column waits in `begin` for locate_strings.
    void string(const json5::Value* value, const LookIn look, std::string what) {
        if (!value || !value->is_string() || value->string.empty()) return;
        add(value->string, look, Written::json5, std::move(what), value->line, static_cast<std::uint32_t>(value->column), 0);
    }
};

// The words of an MSTS text that name files.
struct Word {
    std::string text;
    int line = 1;
    std::uint32_t begin = 0, end = 0;
};

template <class Take>
void each_word(const std::string_view text, const std::string_view breaks, Take&& take) {
    int line = 1;
    for (std::size_t i = 0; i < text.size();) {
        const char c = text[i];
        if (c == '\n') ++line;
        if (c == '"' || (c == '\'' && breaks.find('\'') != std::string_view::npos)) {
            const auto close = text.find(c, i + 1);
            const auto newline = text.find('\n', i + 1);
            if (close != std::string_view::npos && close < newline) {
                take(Word{std::string(text.substr(i + 1, close - i - 1)), line, static_cast<std::uint32_t>(i), static_cast<std::uint32_t>(close + 1)});
                i = close + 1;
                continue;
            }
            ++i;
            continue;
        }
        const auto breaks_here = [&](const char x) { return static_cast<unsigned char>(x) <= ' ' || x == '"' || breaks.find(x) != std::string_view::npos; };
        if (breaks_here(c)) {
            ++i;
            continue;
        }
        const auto start = i;
        while (i < text.size() && !breaks_here(text[i])) ++i;
        take(Word{std::string(text.substr(start, i - start)), line, static_cast<std::uint32_t>(start), static_cast<std::uint32_t>(i)});
    }
}

// Where the file a word of an MSTS file names is looked for: by the word's
// extension and the file it stands in. nullopt: it names no file.
std::optional<LookIn> msts_look(const std::string_view file, const std::string_view word) {
    if (word.size() < 3 || word.find_first_of("*?<>|\n") != std::string_view::npos) return std::nullopt;
    const auto extension = core::fold_case(extension_of([&] {
        const auto cut = word.find_last_of('\\');
        return cut == std::string_view::npos ? word : word.substr(cut + 1);
    }()));
    const auto in = core::fold_case(extension_of(file));
    if (extension == ".s") return LookIn::shapes;
    if (extension == ".wav" || extension == ".sms") return LookIn::sounds;
    if (extension == ".env") return LookIn::environments;
    if (extension == ".haz") return LookIn::content;
    if (extension == ".ace" || extension == ".dds") {
        if (in == ".env") return LookIn::environment_textures;
        if (in == ".trk") return LookIn::content;
        return LookIn::textures;
    }
    return std::nullopt;
}

// The scenes' fields (naming_fields, kept_blocks).
constexpr std::array naming_list{
    NamingField{"Model", "file", LookIn::shapes},
    NamingField{"Block", "faces[].material", LookIn::content},
    NamingField{"Block", "rounds[].material", LookIn::content},
    NamingField{"TrackPiece", "piece", LookIn::content},
    NamingField{"Forest", "tree_texture", LookIn::textures},
    NamingField{"MstsSpeedPost", "digit_texture", LookIn::textures},
    NamingField{"TrackSpeedPost", "digit_texture", LookIn::textures},
    NamingField{"TrackCatenary", "mast", LookIn::shapes},
    NamingField{"TrackCatenary", "supports[].mast", LookIn::shapes},
    NamingField{"TrackRoad", "material", LookIn::content},
    NamingField{"TrackPlatformBody", "material", LookIn::content},
    NamingField{"TrackFence", "material", LookIn::content},
    NamingField{"TrackPlatformBody", "things[].model", LookIn::shapes},
    NamingField{"TrackChainage", "post_model", LookIn::shapes},
    NamingField{"TrackChainage", "picket_model", LookIn::shapes},
    NamingField{"TrackChainage", "digit_texture", LookIn::textures},
    NamingField{"TrackChainage", "picket_digit_texture", LookIn::textures},
    NamingField{"Route", "environments[].file", LookIn::environments},
    NamingField{"Prefab", "prefab", LookIn::content}, // and in its overrides: each_override
};
constexpr std::array kept_list{
    KeptBlocks{"Route", "other", ".trk"},
    KeptBlocks{"MstsObject", "other", ".w"},
    KeptBlocks{"MstsWorldFile", "other", ".w"},
};

// How a field is told: by its component, by its own name too where that has
// several.
const std::string& what_of(const NamingField& field) {
    static const auto names = [] {
        std::array<std::string, naming_list.size()> out;
        for (std::size_t i = 0; i < out.size(); ++i) {
            const auto& f = naming_list[i];
            const auto of_it = std::count_if(naming_list.begin(), naming_list.end(), [&](const NamingField& o) { return o.component == f.component; });
            out[i] = of_it == 1 ? std::string(f.component) : std::string(f.component) + "." + std::string(f.field);
        }
        return out;
    }();
    return names[static_cast<std::size_t>(&field - naming_list.data())];
}

// A field's first step ("environments", in a list) and the rest ("file").
struct FieldStep {
    std::string_view name, rest;
    bool list = false;
};
FieldStep first_step(const std::string_view field) {
    const auto dot = field.find('.');
    FieldStep step{.name = field.substr(0, dot), .rest = dot == std::string_view::npos ? std::string_view() : field.substr(dot + 1)};
    step.list = ends_with(step.name, "[]");
    if (step.list) step.name.remove_suffix(2);
    return step;
}

// The field's values in a component as its file has it; `under`: under the
// value of its first step alone.
template <class Value, class Take>
void each_value(Value& in, std::string_view field, Take&& take);
template <class Value, class Take>
void each_under(Value& value, const FieldStep& step, Take&& take) {
    const auto one = [&](Value& v) {
        if (step.rest.empty()) take(v);
        else each_value(v, step.rest, take);
    };
    if (!step.list) one(value);
    else if (value.is_array())
        for (auto& item : value.items) one(item);
}
template <class Value>
Value* member_of(Value& in, const std::string_view name) {
    const auto it = std::find_if(in.members.rbegin(), in.members.rend(), [&](const auto& m) { return m.first == name; });
    return in.is_object() && it != in.members.rend() ? &it->second : nullptr;
}
template <class Value, class Take>
void each_value(Value& in, const std::string_view field, Take&& take) {
    const auto step = first_step(field);
    if (auto* value = member_of(in, step.name)) each_under(*value, step, take);
}

// What a prefab's copy has otherwise than its prefab (docs/scene.md,
// "Prefabs"): { component, field, value } each, no field: the whole
// component is the value. The names of files in it.
template <class Value, class Take>
void each_override(Value& overrides, Take&& take) {
    for (auto& item : overrides.items) {
        const auto* component = item.find("component");
        const auto* of = item.find("field");
        auto* value = member_of(item, "value");
        if (!component || !value) continue;
        for (const auto& field : naming_list) {
            if (field.component != component->string) continue;
            const auto names = [&](auto& v) {
                if (v.is_string()) take(v, field);
            };
            if (!of) each_value(*value, field.field, names);
            else if (const auto step = first_step(field.field); step.name == of->string) each_under(*value, step, names);
        }
    }
}

// The field's texts in a component in memory.
void each_text(const reflect::TypeInfo& type, const void* in, const std::string_view field, const std::function<void(std::string&)>& take) {
    const auto step = first_step(field);
    const auto* member = type.find(step.name);
    if (!member || !member->address) return;
    const auto one = [&](const reflect::ValueType& value, void* at) {
        if (!step.rest.empty()) {
            if (value.structure) each_text(*value.structure, at, step.rest, take);
        } else if (value.kind == reflect::Kind::asset) {
            take(static_cast<reflect::AssetPath*>(at)->path);
        } else if (value.kind == reflect::Kind::text) {
            take(*static_cast<std::string*>(at));
        }
    };
    void* at = member->address(in);
    if (!step.list) one(member->type, at);
    else if (member->type.element)
        for (std::size_t i = 0; i < member->type.size(at); ++i) one(*member->type.element, member->type.item(at, i));
}

// A ground tile's names in memory, in the order read_terrain gives them.
template <typename Tile, typename Visit>
void each_ground_text(Tile& tile, const Visit& visit) {
    std::map<std::string, std::uint32_t> seen; // as count_fields
    const auto one = [&](auto& text, const LookIn look, std::string what) {
        if (text.empty()) return;
        Reference r{.text = text, .look = look, .what = std::move(what)};
        r.nth = seen[r.what]++;
        visit(r, text);
    };
    for (std::size_t i = 0; i < tile.layers.size(); ++i) one(tile.layers[i].material, LookIn::content, "layers[" + std::to_string(i) + "]");
    for (std::size_t i = 0; i < tile.patch_shaders.size(); ++i)
        for (auto& texture : tile.patch_shaders[i].textures) one(texture, LookIn::terrain_textures, "patches.shaders[" + std::to_string(i) + "]");
}

// A tile's scattered models in memory, as read_scatter gives a file's: those
// in use counted apart from the others, which a file written has not got.
template <typename Tile, typename Visit>
void each_scatter_model(Tile& tile, const Visit& visit) {
    std::vector<std::uint32_t> planted(tile.models.size());
    for (const auto& instance : tile.instances)
        if (instance.model < planted.size()) ++planted[instance.model];
    std::uint32_t used = 0, unused = 0;
    for (std::size_t i = 0; i < tile.models.size(); ++i)
        visit(Reference{.text = tile.models[i], .look = LookIn::shapes, .what = std::string(planted[i] ? "models" : unused_model_name),
                        .nth = planted[i] ? used++ : unused++, .planted = planted[i]},
              tile.models[i]);
}

// Which of its object's references of a field each one is (an object's
// stand together).
void count_fields(std::vector<Reference>& references) {
    std::map<std::string, std::uint32_t> seen;
    std::uint64_t object = 0;
    for (auto& r : references) {
        if (r.object != object) seen.clear();
        object = r.object;
        r.nth = seen[r.what]++;
    }
}

void read_scene(FileReferences& out, const json5::Value& root) {
    Collector c{out};
    const auto* objects = root.find("objects");
    if (!objects || !objects->is_array()) return;
    for (const auto& object : objects->items) {
        const auto* components = object.is_object() ? object.find("components") : nullptr;
        if (!components || !components->is_array()) continue;
        const auto* id = object.find("id");
        const auto* name = object.find("name");
        c.object = id && id->is_number() ? static_cast<std::uint64_t>(id->number) : 0;
        c.object_name = name && name->is_string() ? name->string : std::string();
        for (const auto& component : components->items) {
            const auto* type = component.is_object() ? component.find("type") : nullptr;
            if (!type || !type->is_string()) continue;
            for (const auto& field : naming_list)
                if (field.component == type->string) each_value(component, field.field, [&](const json5::Value& v) { c.string(&v, field.look, what_of(field)); });
            if (const auto* overrides = type->string == "Prefab" ? component.find("overrides") : nullptr)
                each_override(*overrides, [&](const json5::Value& v, const NamingField& field) { c.string(&v, field.look, what_of(field)); });
            for (const auto& blocks : kept_list) {
                if (blocks.component != type->string) continue;
                const auto* list = component.find(blocks.field);
                if (!list || !list->is_array()) continue;
                for (const auto& item : list->items)
                    if (item.is_string())
                        each_word(item.string, "()", [&](const Word& word) {
                            if (const auto look = msts_look(blocks.as, word.text)) c.add(word.text, *look, Written::binary, std::string(kept_block_name), item.line, 0, 0);
                        });
            }
        }
    }
}

void read_material(FileReferences& out, const json5::Value& root) {
    static constexpr std::array<std::string_view, 10> maps{"base_color", "orm", "ao_map", "roughness_map", "metallic_map",
                                                           "normal", "emissive", "height", "snow", "mask"};
    Collector c{out};
    const auto patch = [&](const json5::Value& v, const std::string& before) {
        for (const auto& [key, value] : v.members) {
            // A shared material laid on this part of the model.
            if (key == "material" && !before.empty()) c.string(&value, LookIn::beside, before + key);
            if (std::find(maps.begin(), maps.end(), key) == maps.end()) continue;
            c.string(value.is_object() ? value.find("texture") : &value, LookIn::beside, before + key);
        }
    };
    patch(root, {});
    if (const auto* primitives = root.find("primitives"); primitives && primitives->is_array())
        for (std::size_t i = 0; i < primitives->items.size(); ++i) {
            const auto& item = primitives->items[i];
            if (!item.is_object()) continue;
            const auto before = "primitives[" + std::to_string(i) + "].";
            if (const auto* match = item.find("match"); match && match->is_object()) c.string(match->find("image"), LookIn::model_image, before + "match.image");
            patch(item, before);
        }
}

void read_terrain(FileReferences& out, const json5::Value& root) {
    Collector c{out};
    if (const auto* layers = root.find("layers"); layers && layers->is_array())
        for (std::size_t i = 0; i < layers->items.size(); ++i)
            if (layers->items[i].is_object()) c.string(layers->items[i].find("material"), LookIn::content, "layers[" + std::to_string(i) + "]");
    const auto* patches = root.find("patches");
    const auto* shaders = patches && patches->is_object() ? patches->find("shaders") : nullptr;
    if (!shaders || !shaders->is_array()) return;
    for (std::size_t i = 0; i < shaders->items.size(); ++i)
        if (const auto* textures = shaders->items[i].is_object() ? shaders->items[i].find("textures") : nullptr; textures && textures->is_array())
            for (const auto& t : textures->items) c.string(&t, LookIn::terrain_textures, "patches.shaders[" + std::to_string(i) + "]");
}

void read_scatter(FileReferences& out, const json5::Value& root) {
    const auto* models = root.find("models");
    if (!models || !models->is_array()) return;
    std::vector<std::uint32_t> planted(models->items.size());
    if (const auto* instances = root.find("instances"); instances && instances->is_array())
        for (const auto& row : instances->items)
            if (row.is_array() && row.items.size() > 1 && row.items[1].is_number() && row.items[1].number >= 0.0
                && row.items[1].number < static_cast<double>(planted.size()))
                ++planted[static_cast<std::size_t>(row.items[1].number)];
    Collector c{out};
    for (std::size_t i = 0; i < models->items.size(); ++i) {
        const auto before = out.references.size();
        c.string(&models->items[i], LookIn::shapes, std::string(planted[i] ? "models" : unused_model_name));
        if (out.references.size() > before) out.references.back().planted = planted[i];
    }
}

void read_gltf(FileReferences& out, const json5::Value& root) {
    Collector c{out};
    for (const char* list : {"buffers", "images"}) {
        const auto* items = root.find(list);
        if (!items || !items->is_array()) continue;
        for (std::size_t i = 0; i < items->items.size(); ++i) {
            const auto* uri = items->items[i].is_object() ? items->items[i].find("uri") : nullptr;
            if (!uri || !uri->is_string() || uri->string.empty() || uri->string.rfind("data:", 0) == 0
                || uri->string.find("://") != std::string::npos)
                continue;
            c.add(percent_decoded(uri->string), std::string_view(list) == "images" ? LookIn::imported_images : LookIn::beside, Written::uri,
                  std::string(list) + "[" + std::to_string(i) + "]", uri->line, static_cast<std::uint32_t>(uri->column), 0);
        }
    }
}

// What an .obj, an .mtl or an .fbx names, as its importer reads it.
void read_named(FileReferences& out, std::vector<assets::NamedFile> files, const LookIn look) {
    Collector c{out};
    for (auto& f : files)
        c.add(std::move(f.name), look, f.end > f.begin ? Written::line : Written::binary, std::move(f.what), f.line, static_cast<std::uint32_t>(f.begin),
              static_cast<std::uint32_t>(f.end));
}

// The JSON chunk of a .glb: its place in the bytes.
std::optional<std::pair<std::size_t, std::size_t>> glb_json(const std::string_view bytes) {
    const auto u32 = [&](const std::size_t at) {
        std::uint32_t v = 0;
        for (int i = 3; i >= 0; --i) v = (v << 8) | static_cast<unsigned char>(bytes[at + static_cast<std::size_t>(i)]);
        return v;
    };
    if (bytes.size() < 20 || bytes.substr(0, 4) != "glTF" || u32(4) != 2) return std::nullopt;
    const std::size_t length = u32(12);
    if (bytes.substr(16, 4) != "JSON" || length > bytes.size() - 20) return std::nullopt;
    return std::pair{std::size_t{20}, length};
}

// A shape's .openrts: Display ( Document ( "x.rml" ) Script ( .. ) Font ( .. ) ).
void read_override(FileReferences& out, const std::string_view text) {
    Collector c{out};
    std::string block;
    bool opened = false;
    each_word(text, {}, [&](const Word& w) {
        // Brackets stick to words: each_word splits at blanks and quotes only.
        std::size_t i = 0;
        const bool quoted = w.end - w.begin == w.text.size() + 2;
        const auto take = [&](const std::string& word, const std::uint32_t begin, const std::uint32_t end) {
            if (opened && (block == "document" || block == "script" || block == "font")) {
                c.add(word, LookIn::beside, Written::msts, block, w.line, begin, end);
                block.clear();
            } else {
                block = core::fold_case(word);
            }
            opened = false;
        };
        if (quoted) {
            take(w.text, w.begin, w.end);
            return;
        }
        while (i < w.text.size()) {
            if (w.text[i] == '(' || w.text[i] == ')') {
                opened = w.text[i] == '(';
                ++i;
                continue;
            }
            const auto start = i;
            while (i < w.text.size() && w.text[i] != '(' && w.text[i] != ')') ++i;
            take(w.text.substr(start, i - start), w.begin + static_cast<std::uint32_t>(start), w.begin + static_cast<std::uint32_t>(i));
        }
    });
}

// A car's: the models of its ORTSAttach ( "name" .. Model ( "Models/x.glb" ) ).
// Its other words are looked for beside the car, never in Content.
void read_car(FileReferences& out, const std::string_view text) {
    Collector c{out};
    std::string word;           // the last one
    int depth = 0, point = 0;   // the brackets open; the ones a point's block is in (0: not in one)
    bool opened = false, model = false;
    const auto take = [&](const std::string& now, const int line, const std::uint32_t begin, const std::uint32_t end) {
        if (model && opened) c.add(now, LookIn::shapes, Written::msts, "model", line, begin, end);
        word = core::fold_case(now);
        opened = model = false;
    };
    each_word(text, {}, [&](const Word& w) {
        if (w.end - w.begin == w.text.size() + 2) return take(w.text, w.line, w.begin, w.end); // quoted: its brackets are letters
        for (std::size_t i = 0; i < w.text.size();) {
            if (w.text[i] == '(') {
                ++depth, ++i;
                if (word == "ortsattach" && point == 0) point = depth;
                opened = true;
                model = point > 0 && word == "model";
                word.clear();
                continue;
            }
            if (w.text[i] == ')') {
                if (depth == point) point = 0;
                --depth, ++i;
                opened = model = false;
                word.clear();
                continue;
            }
            const auto start = i;
            while (i < w.text.size() && w.text[i] != '(' && w.text[i] != ')') ++i;
            take(w.text.substr(start, i - start), w.line, w.begin + static_cast<std::uint32_t>(start), w.begin + static_cast<std::uint32_t>(i));
        }
    });
}

std::string entities_read(std::string text) {
    static constexpr std::array<std::pair<std::string_view, std::string_view>, 5> entities{
        {{"&lt;", "<"}, {"&gt;", ">"}, {"&quot;", "\""}, {"&apos;", "'"}, {"&amp;", "&"}}};
    for (const auto& [name, letter] : entities)
        for (std::size_t at = 0; (at = text.find(name, at)) != std::string::npos; ++at) text.replace(at, name.size(), letter);
    return text;
}

bool named_file(const std::string_view word) {
    static constexpr std::array<std::string_view, 13> more{".rml", ".rcss", ".luau", ".ttf", ".otf", ".s", ".gltf", ".glb", ".obj", ".fbx", ".wav", ".sms", ".svg"};
    if (word.size() < 3 || word.find_first_of("*?<>|\n{}") != std::string_view::npos || word.find("://") != std::string_view::npos) return false;
    auto extension = core::fold_case(extension_of(word));
    if (const auto cut = extension.find_last_of('\\'); cut != std::string::npos) return false;
    return is_image(extension) || std::find(more.begin(), more.end(), extension) != more.end();
}

void read_words(FileReferences& out, const std::string_view text, const Written written) {
    Collector c{out};
    each_word(text, "'()=;:,{}<>[]", [&](const Word& w) {
        const auto name = written == Written::markup ? entities_read(w.text) : w.text;
        if (named_file(name)) c.add(name, LookIn::beside, written, {}, w.line, w.begin, w.end);
    });
}

} // namespace

bool holds_references(const Source& file) { return kind_of(file) != Kind::none; }
bool own_references(const Source& file) { return own_kind(kind_of(file)); }

std::optional<Source> model_of_material(const Source& material) {
    if (material.root != Root::content || !ends_with(core::fold_case(material.path), material_suffix)) return std::nullopt;
    auto model = material.path.substr(0, material.path.size() - material_suffix.size());
    if (!is_model(core::fold_case(extension_of(model)))) return std::nullopt;
    return Source{Root::content, std::move(model)};
}

std::vector<const Reference*> images_matched(const FileReferences& model, const std::string_view text) {
    const auto name = [](const std::string_view path) {
        const auto cut = path.find_last_of("/\\");
        return core::fold_case(cut == std::string_view::npos ? path : path.substr(cut + 1));
    };
    std::vector<const Reference*> out;
    for (const auto& r : model.references)
        if ((r.what == "image" || r.look == LookIn::imported_images) && name(r.text) == name(text)) out.push_back(&r);
    return out;
}

std::span<const NamingField> naming_fields() { return naming_list; }
std::span<const KeptBlocks> kept_blocks() { return kept_list; }

FileReferences scene_references(Source file, const scene::Scene& scene) {
    FileReferences out{.file = std::move(file), .own = true};
    // As its file has them, the components that name files alone.
    const auto names_files = [](const std::string_view component) {
        return std::any_of(naming_list.begin(), naming_list.end(), [&](const NamingField& f) { return f.component == component; })
            || std::any_of(kept_list.begin(), kept_list.end(), [&](const KeptBlocks& b) { return b.component == component; });
    };
    json5::Value objects{.kind = json5::Kind::array};
    for (const auto* object : scene.ordered()) {
        if (scene::derived(*object)) continue;
        json5::Value components{.kind = json5::Kind::array};
        for (const auto& component : object->components()) {
            const auto name = component->type_name();
            if (!names_files(name)) continue;
            auto value = reflect::to_json5(component->type(), component->data());
            if (name == "Prefab") value.members.insert(value.members.end(), component->unknown.begin(), component->unknown.end()); // its overrides
            value.members.emplace_back("type", json5::Value{.kind = json5::Kind::string, .string = std::string(name)});
            components.items.push_back(std::move(value));
        }
        if (components.items.empty()) continue;
        json5::Value item{.kind = json5::Kind::object};
        item.members.emplace_back("id", json5::Value{.kind = json5::Kind::number, .number = static_cast<double>(object->id())});
        item.members.emplace_back("name", json5::Value{.kind = json5::Kind::string, .string = object->name});
        item.members.emplace_back("components", std::move(components));
        objects.items.push_back(std::move(item));
    }
    json5::Value tree{.kind = json5::Kind::object};
    tree.members.emplace_back("objects", std::move(objects));
    read_scene(out, tree);
    for (auto& r : out.references) {
        r.written = Written::binary;
        r.line = 0;
        r.begin = r.end = 0;
    }
    count_fields(out.references);
    return out;
}

std::vector<std::uint64_t> rename_in_scene(scene::Scene& scene, const std::function<std::optional<std::string>(const Reference&)>& name) {
    std::vector<std::uint64_t> changed;
    for (auto* object : scene.ordered()) {
        if (scene::derived(*object)) continue; // a copy's parts: made again of its prefab
        bool any = false;
        std::map<std::string, std::uint32_t> seen; // as count_fields
        const auto ask = [&](const NamingField& field, std::string& text) {
            if (text.empty()) return;
            Reference r{.text = text, .look = field.look, .what = what_of(field), .object = object->id(), .object_name = object->name};
            r.nth = seen[r.what]++;
            if (auto now = name(r); now && *now != text) {
                text = std::move(*now);
                any = true;
            }
        };
        for (const auto& component : object->components()) {
            for (const auto& field : naming_list)
                if (field.component == component->type_name()) each_text(component->type(), component->data(), field.field, [&](std::string& text) { ask(field, text); });
            if (component->type_name() == "Prefab")
                for (auto& [member, value] : component->unknown)
                    if (member == "overrides") each_override(value, [&](json5::Value& v, const NamingField& field) { ask(field, v.string); });
        }
        if (any) changed.push_back(object->id());
    }
    return changed;
}

FileReferences ground_references(Source file, const assets::TerrainTile& tile) {
    FileReferences out{.file = std::move(file), .own = true};
    each_ground_text(tile, [&](const Reference& r, const std::string&) { out.references.push_back(r); });
    return out;
}

std::size_t rename_in_ground(assets::TerrainTile& tile, const std::function<std::optional<std::string>(const Reference&)>& name) {
    std::size_t n = 0;
    each_ground_text(tile, [&](const Reference& r, std::string& text) {
        auto now = name(r);
        if (!now || *now == text) return;
        text = std::move(*now);
        ++n;
    });
    return n;
}

FileReferences scatter_references(Source file, const assets::ScatterTile& tile) {
    FileReferences out{.file = std::move(file), .own = true};
    each_scatter_model(tile, [&](const Reference& r, const std::string&) { out.references.push_back(r); });
    return out;
}

std::size_t rename_in_scatter(assets::ScatterTile& tile, const std::function<std::optional<std::string>(const Reference&)>& name) {
    std::size_t n = 0;
    each_scatter_model(tile, [&](const Reference& r, std::string& text) {
        auto now = name(r);
        if (!now || *now == text) return;
        text = std::move(*now);
        ++n;
    });
    return n;
}

std::function<std::optional<std::string>(const Reference&)> names_by_place(const std::vector<Reference>& references,
                                                                           const std::vector<std::optional<std::string>>& texts) {
    std::map<std::tuple<std::uint64_t, std::string, std::uint32_t>, std::string> names;
    for (std::size_t i = 0; i < references.size() && i < texts.size(); ++i)
        if (texts[i]) names[{references[i].object, references[i].what, references[i].nth}] = *texts[i];
    return [names = std::move(names)](const Reference& r) -> std::optional<std::string> {
        const auto it = names.find({r.object, r.what, r.nth});
        return it == names.end() ? std::nullopt : std::optional(it->second);
    };
}

FileReferences read_references(Source file, const std::string_view bytes, const fs::path& folder) {
    const auto kind = kind_of(file);
    FileReferences out{.file = std::move(file), .own = own_kind(kind)};
    const auto json = [&](const std::string_view text, const auto& read) {
        const auto parsed = json5::parse(text);
        if (!parsed.ok()) {
            out.error = parsed.error;
            return;
        }
        if (!parsed.value->is_object()) {
            out.error = "an object expected";
            return;
        }
        read(out, *parsed.value);
        locate_strings(text, out.references);
    };
    switch (kind) {
    case Kind::none: break;
    case Kind::scene:
    case Kind::prefab: json(bytes, read_scene); break;
    case Kind::material: json(bytes, read_material); break;
    case Kind::terrain: json(bytes, read_terrain); break;
    case Kind::scatter: json(bytes, read_scatter); break;
    case Kind::piece:
        json(bytes, [](FileReferences& o, const json5::Value& root) {
            const auto* piece = root.find("piece");
            if (piece && piece->is_object()) Collector{o}.string(piece->find("model"), LookIn::shapes, "model");
        });
        break;
    case Kind::project:
        json(bytes, [](FileReferences& o, const json5::Value& root) {
            const auto* ground = root.find("new_ground");
            if (!ground || !ground->is_object()) return;
            Collector c{o};
            c.string(ground->find("material"), LookIn::content, "new_ground.material");
            c.string(ground->find("texture"), LookIn::terrain_textures, "new_ground.texture");
            c.string(ground->find("microtexture"), LookIn::terrain_textures, "new_ground.microtexture");
        });
        break;
    case Kind::gltf: json(bytes, read_gltf); break;
    case Kind::glb:
        if (const auto chunk = glb_json(bytes)) json(bytes.substr(chunk->first, chunk->second), read_gltf);
        else out.error = "not a glTF 2 binary";
        break;
    case Kind::obj:
    case Kind::mtl: {
        // Its bytes as they are (UTF-8, cp1251), an OBJ may be big; UTF-16 read.
        const auto wide = bytes.starts_with("\xFF\xFE") ? decode(bytes) : std::optional(Text{});
        if (!wide) {
            out.error = "a UTF-16 file of an odd length";
            break;
        }
        const auto text = wide->utf16 ? std::string_view(wide->utf8) : bytes;
        if (kind == Kind::obj) read_named(out, assets::files_named_in_obj(text), LookIn::imported_materials);
        else read_named(out, assets::files_named_in_mtl(text), LookIn::imported_images);
        break;
    }
    case Kind::fbx: {
        assets::ImportMessage why;
        if (auto files = assets::files_named_in_fbx(bytes, why)) read_named(out, std::move(*files), LookIn::imported_images);
        else out.error = why.english();
        break;
    }
    case Kind::shape_override:
    case Kind::car:
    case Kind::markup:
    case Kind::msts_text:
    case Kind::script: {
        const auto text = decode(bytes);
        if (!text) {
            out.error = "a UTF-16 file of an odd length";
            break;
        }
        if (kind == Kind::shape_override) {
            read_override(out, text->utf8);
        } else if (kind == Kind::car) {
            read_car(out, text->utf8);
        } else if (kind == Kind::markup) {
            read_words(out, text->utf8, Written::markup);
        } else if (kind == Kind::script) {
            read_words(out, text->utf8, Written::binary);
        } else {
            Collector c{out};
            each_word(text->utf8, "()", [&](const Word& w) {
                if (const auto look = msts_look(out.file.path, w.text)) c.add(w.text, *look, Written::binary, {}, w.line, 0, 0);
            });
            // A shape's .sd names its shape: the same name is no use of it.
            if (ends_with(core::fold_case(out.file.path), ".sd")) {
                const auto shape = file_name(out.file.path);
                const auto own = core::fold_case(shape.substr(0, shape.size() - 3)) + ".s";
                std::erase_if(out.references, [&](const Reference& r) { return core::fold_case(r.text) == own; });
            }
        }
        break;
    }
    case Kind::shape: {
        const auto body = formats::load_binary_shape_body(bytes);
        if (!body.ok()) {
            out.error = body.error;
            break;
        }
        const auto images = formats::extract_image_filenames_from_binary_shape(*body.body);
        if (!images.ok()) out.error = images.error;
        Collector c{out};
        std::set<std::string> seen;
        for (const auto& image : images.filenames) {
            const auto name = utf8(image);
            if (!name.empty() && seen.insert(core::fold_case(name)).second) c.add(name, LookIn::shape_images, Written::binary, "image", 0, 0, 0);
        }
        break;
    }
    case Kind::world: {
        const auto text = decode(bytes);
        if (!text) {
            out.error = "a UTF-16 file of an odd length";
            break;
        }
        Collector c{out};
        std::string before; // the word before the brackets: UiD
        each_word(text->utf8, "()", [&](const Word& w) {
            if (core::fold_case(before) == "uid") {
                c.object = 0;
                for (const char d : w.text)
                    if (d >= '0' && d <= '9') c.object = c.object * 10 + static_cast<std::uint64_t>(d - '0');
            }
            before = w.text;
            if (const auto look = msts_look(out.file.path, w.text)) c.add(w.text, *look, Written::binary, {}, w.line, 0, 0);
        });
        break;
    }
    case Kind::terrain_tile: {
        const auto name = file_name(out.file.path);
        const auto tile = formats::terrain_tile_of_name(name.substr(0, name.size() - 2));
        if (!tile || folder.empty()) break;
        const auto read = formats::load_terrain_tile(folder, tile->first, tile->second);
        Collector c{out};
        std::set<std::string> seen;
        for (const auto& shader : read.shaders)
            for (const auto& texture : shader.textures)
                if (!texture.empty() && seen.insert(core::fold_case(texture)).second)
                    c.add(texture, LookIn::terrain_textures, Written::binary, "shader", 0, 0, 0);
        break;
    }
    }
    count_fields(out.references);
    return out;
}

std::optional<std::string> rewrite_references(const Source& file, const std::string_view bytes,
                                              const std::vector<std::optional<std::string>>& texts, std::string& error, const FileReferences* read) {
    const auto kind = kind_of(file);
    const auto old = read ? *read : read_references(file, bytes);
    if (!own_kind(kind) || !old.error.empty()) {
        error = !old.error.empty() ? old.error : "read only";
        return std::nullopt;
    }
    if (old.references.size() != texts.size()) {
        error = "not the text it was";
        return std::nullopt;
    }
    std::string_view body = bytes;
    std::optional<std::pair<std::size_t, std::size_t>> chunk;
    std::optional<Text> decoded;
    if (kind == Kind::glb) {
        chunk = glb_json(bytes);
        body = bytes.substr(chunk->first, chunk->second);
    } else if (kind == Kind::shape_override || kind == Kind::car || kind == Kind::markup || kind == Kind::obj || kind == Kind::mtl) {
        decoded = decode(bytes);
        // Only a text that is written back the same.
        if (!decoded || encode(decoded->utf8, decoded->utf16) != bytes) {
            error = "its text cannot be written back as it is";
            return std::nullopt;
        }
        body = decoded->utf8;
    }
    // From the last to the first, so the places before stay true.
    std::vector<std::size_t> order;
    for (std::size_t i = 0; i < texts.size(); ++i)
        if (texts[i]) order.push_back(i);
    std::sort(order.begin(), order.end(), [&](const std::size_t a, const std::size_t b) { return old.references[a].begin > old.references[b].begin; });
    std::string text(body);
    for (const auto i : order) {
        const auto& r = old.references[i];
        const auto& name = *texts[i];
        if (r.written == Written::binary || r.end <= r.begin || r.end > text.size()) {
            error = r.text + ": not in the text";
            return std::nullopt;
        }
        const auto token = std::string_view(text).substr(r.begin, r.end - r.begin);
        std::string written;
        if (r.written == Written::json5 || r.written == Written::uri) {
            std::string value = name;
            if (r.written == Written::uri) {
                const bool raw = std::any_of(token.begin(), token.end(), [](const char c) { return static_cast<unsigned char>(c) >= 0x80 || c == ' '; });
                value = percent_encoded(name, raw);
            }
            written = json5::quote(value);
            if (token.front() == '\'' && value.find('\'') == std::string::npos && value.find('"') == std::string::npos) {
                written.front() = '\'';
                written.back() = '\'';
            }
        } else if (r.written == Written::line) {
            written = name;
        } else {
            std::string value = name;
            if (r.written == Written::markup)
                for (std::size_t at = 0; (at = value.find('&', at)) != std::string::npos; at += 5) value.replace(at, 1, "&amp;");
            const char quote = token.front() == '"' || token.front() == '\'' ? token.front() : '\0';
            const bool needs = value.find_first_of(" \t()'=;:,{}<>[]") != std::string::npos;
            written = quote ? quote + value + quote : needs ? '"' + value + '"' : value;
        }
        text.replace(r.begin, r.end - r.begin, written);
    }
    std::string result;
    if (chunk) {
        // The chunk is a multiple of four long, blanks at its end; the
        // file's own length follows.
        while (text.size() > chunk->second && !text.empty() && text.back() == ' ' && text.size() % 4 != 0) text.pop_back();
        while (text.size() % 4 != 0) text += ' ';
        const auto put = [](std::string& out, const std::size_t at, const std::size_t value) {
            for (std::size_t i = 0; i < 4; ++i) out[at + i] = static_cast<char>((value >> (8 * i)) & 0xFF);
        };
        result = std::string(bytes.substr(0, chunk->first)) + text + std::string(bytes.substr(chunk->first + chunk->second));
        put(result, 8, result.size());
        put(result, 12, text.size());
    } else {
        result = decoded ? encode(text, decoded->utf16) : std::move(text);
    }
    // Read again: the same references, those named changed.
    const auto now = read_references(file, result);
    bool same = now.error.empty() && now.references.size() == old.references.size();
    for (std::size_t i = 0; same && i < texts.size(); ++i) {
        const auto& r = now.references[i];
        const auto& was = old.references[i];
        same = r.text == (texts[i] ? *texts[i] : was.text) && r.what == was.what && r.object == was.object && r.look == was.look;
    }
    if (!same) {
        error = "the names cannot be written into it";
        return std::nullopt;
    }
    return result;
}

// ---- Where a name leads --------------------------------------------------

void ContentFiles::add(const std::string& path) { files_[core::fold_case(path)] = path; }
void ContentFiles::remove(const std::string& path) { files_.erase(core::fold_case(path)); }

std::optional<std::string> ContentFiles::spelled(const std::string_view path) const {
    const auto it = files_.find(core::fold_case(path));
    return it == files_.end() ? std::nullopt : std::optional(it->second);
}

std::vector<std::pair<std::string, bool>> ContentFiles::places(const Source& file, const LookIn look, const std::string_view text) const {
    std::vector<std::pair<std::string, bool>> out;
    const std::string route = "ROUTES/" + (route_.empty() ? std::string("route") : route_);
    const auto route_key = core::fold_case(route) + "/";
    // A path from the installation's root: Content's name, or the game's
    // (a route mounted has it under its own folders).
    const auto add_name = [&](const std::string_view folder, const std::string_view name, const bool from_root) {
        const auto base = core::VirtualPath::parse(from_root ? std::string(folder) : joined(route, folder));
        const auto at = base ? base->resolve(name) : std::nullopt;
        if (!at || at->empty()) return;
        if (at->key().rfind(route_key, 0) != 0) {
            out.emplace_back(at->str(), true);
            return;
        }
        const auto inside = at->str().substr(route_key.size());
        out.emplace_back(inside, false);
        for (const auto& mount : mounts_) out.emplace_back("ROUTES/" + mount + "/" + inside, true);
    };
    const auto add = [&](const std::string_view folder, const bool from_root = false) { add_name(folder, text, from_root); };
    // The folder beside a file is Content's: a scene has none there.
    const bool beside = file.root == Root::content;
    const auto folder = beside ? folder_of(file.path) : std::string_view();
    switch (look) {
    case LookIn::content: add(""); break;
    case LookIn::shapes:
        add("SHAPES");
        add("GLOBAL/SHAPES", true);
        if (text.find_first_of("/\\") != std::string_view::npos) add("");
        break;
    case LookIn::textures:
        add("TEXTURES");
        add("GLOBAL/TEXTURES", true);
        break;
    case LookIn::terrain_textures: add("TERRTEX"); break;
    case LookIn::environments: add("ENVFILES"); break;
    case LookIn::environment_textures:
        add("ENVFILES/TEXTURES");
        add("GLOBAL/TEXTURES", true);
        break;
    case LookIn::sounds:
        if (beside) add(folder);
        add("SOUND");
        add("GLOBAL/SOUND", true);
        add("SOUND", true);
        break;
    case LookIn::beside:
        if (beside) add(folder);
        break;
    case LookIn::shape_images:
        add("TEXTURES");
        add("GLOBAL/TEXTURES", true);
        if (!beside) break;
        add(folder);
        add(joined(folder, "TEXTURES"));
        add(joined(folder_of(folder), "TEXTURES"));
        break;
    case LookIn::model_image: break; // where its model says (References)
    case LookIn::imported_images: {
        if (!beside) break;
        const auto about = [&](const std::string_view from) {
            (void)assets::find_model_image(file_name(file.path), text, [&](const std::string_view name) {
                add_name(from, name, false);
                return false; // every place, in its order
            });
        };
        about(folder);
        // An .mtl in a folder of its own: its importer looks about the model.
        if (!folder.empty() && core::fold_case(extension_of(file.path)) == ".mtl" && !beside_a(folder, ".obj")) about(folder_of(folder));
        // One of a kind the importer does not read (.tif) is there all the same.
        if (const auto name = assets::model_file_name(text)) add_name(folder, *name, false);
        break;
    }
    case LookIn::imported_materials:
        if (!beside) break;
        if (const auto name = assets::model_file_name(text)) {
            add_name(folder, *name, false);
            if (const auto alone = file_name(*name); alone != *name) add_name(folder, alone, false);
        } else {
            // Another machine's path: its last name.
            const auto cut = text.find_last_of("/\\");
            if (cut != std::string_view::npos)
                if (const auto alone = assets::model_file_name(text.substr(cut + 1))) add_name(folder, *alone, false);
        }
        break;
    }
    return out;
}

bool ContentFiles::beside_a(const std::string_view folder, const std::string_view extension) const {
    const auto prefix = core::fold_case(folder) + "/";
    for (auto it = files_.lower_bound(prefix); it != files_.end() && it->first.starts_with(prefix); ++it)
        if (ends_with(it->first, extension) && it->first.find('/', prefix.size()) == std::string::npos) return true;
    return false;
}

bool ContentFiles::as_written(const Source& file, const LookIn look, const std::string_view text, const Found& found) const {
    if (!as_imported(look)) return true;
    const auto name = assets::model_file_name(text);
    const auto base = core::VirtualPath::parse(joined("x", folder_of(file.path)));
    const auto at = name && base ? base->resolve(*name) : std::nullopt;
    return at && found.where == Found::Where::content && at->key() == core::fold_case("x/" + found.path);
}

Found ContentFiles::find(const Source& file, const LookIn look, const std::string_view text) const {
    for (const auto& [path, game] : places(file, look, text)) {
        if (!game) {
            if (const auto name = spelled(path)) return {Found::Where::content, *name};
        } else if (in_game_) {
            if (const auto at = core::VirtualPath::parse(path); at && in_game_(*at)) return {Found::Where::game, path};
        }
    }
    return {Found::Where::missing, std::string(text)};
}

std::vector<std::string> ContentFiles::belongings(const std::string_view path) const {
    std::vector<std::string> out;
    const auto add = [&](const std::string& name) {
        if (auto there = spelled(name)) out.push_back(std::move(*there));
    };
    const auto extension = core::fold_case(extension_of(path));
    const std::string file(path);
    const auto stem = file.substr(0, file.size() - extension_of(path).size());
    if (is_model(extension)) {
        if (extension == ".s") add(stem + ".sd");
        if (extension == ".obj") add(stem + ".mtl");
        add(file + std::string(override_suffix));
        add(file + std::string(material_suffix));
    }
    if (is_image(extension)) {
        add(stem + std::string(material_suffix));
        for (const auto variant : variant_folders) add(joined(joined(folder_of(path), variant), file_name(path)));
    }
    add(file + std::string(settings_suffix));
    return out;
}

std::vector<std::string> ContentFiles::owners(const std::string_view path) const {
    std::vector<std::string> out;
    const auto add = [&](const std::string& name) {
        if (auto there = spelled(name); there && std::find(out.begin(), out.end(), *there) == out.end()) out.push_back(std::move(*there));
    };
    const auto key = core::fold_case(path);
    const auto without = [&](const std::string_view suffix) { return std::string(path.substr(0, path.size() - suffix.size())); };
    if (ends_with(key, settings_suffix)) add(without(settings_suffix));
    if (ends_with(key, override_suffix)) add(without(override_suffix));
    if (ends_with(key, ".sd")) add(without(".sd") + ".s");
    if (ends_with(key, ".mtl")) add(without(".mtl") + ".obj");
    if (ends_with(key, material_suffix)) {
        const auto of = without(material_suffix);
        if (is_model(core::fold_case(extension_of(of)))) add(of);
        for (const char* extension : {".ace", ".png", ".jpg", ".jpeg", ".tga", ".bmp", ".dds"}) add(of + extension);
    }
    if (is_image(extension_of(key))) {
        const auto folder = folder_of(path);
        const auto last = core::fold_case(file_name(folder));
        for (const auto variant : variant_folders)
            if (last == core::fold_case(variant)) add(joined(folder_of(folder), file_name(path)));
    }
    return out;
}

// ---- The project ---------------------------------------------------------

namespace {

// A file by its folder and its name in any case.
std::string name_key(const Source& file) { return std::to_string(static_cast<int>(file.root)) + "|" + core::fold_case(file.path); }

} // namespace

std::shared_ptr<const References> References::scan(const Project& project, const ScanOptions& options, const References* before) {
    auto result = std::make_shared<References>();
    const auto stopped = [&] { return options.cancel && options.cancel->load(); };
    result->content_ = ContentFiles(project.id, project.mounts, options.in_game);
    std::error_code ec;
    struct Wanted {
        Source source;
        fs::path file;
        std::uintmax_t size = 0;
        std::int64_t time = 0;
    };
    std::vector<Wanted> wanted;
    const auto want = [&](Source source, const fs::directory_entry& entry) {
        std::error_code e;
        const auto size = entry.file_size(e);
        const auto time = entry.last_write_time(e).time_since_epoch().count();
        wanted.push_back({std::move(source), entry.path(), size, static_cast<std::int64_t>(time)});
    };
    if (const fs::directory_entry file(project.root / project_file_name, ec); file.is_regular_file(ec)) want({Root::project, project_file_name}, file);
    for (const auto root : {Root::content, Root::scenes, Root::terrain, Root::scatter, Root::trains}) {
        auto walk = walk_files(source_file(project, {root, {}}), options.cancel);
        if (stopped()) return nullptr;
        for (auto& u : walk.unread) result->unread_.push_back({shown_name({root, std::move(u.path)}), std::move(u.why), u.folder});
        for (auto& link : walk.links) result->links_.push_back({root, std::move(link)});
        for (auto& f : walk.files) {
            if (root == Root::content) result->content_.add(f.path);
            Source source{root, std::move(f.path)};
            if (holds_references(source)) want(std::move(source), f.entry);
        }
    }
    std::sort(wanted.begin(), wanted.end(), [](const Wanted& a, const Wanted& b) { return a.source < b.source; });

    std::map<std::string, const FileReferences*> unsaved;
    for (const auto& f : options.unsaved) unsaved[name_key(f.file)] = &f;
    result->entries_.resize(wanted.size());
    std::atomic<std::size_t> next{0};
    const auto read_one = [&](const Wanted& w, Entry& entry) { // false: it is there and does not open
        bool there = false;
        const auto bytes = read_whole(w.file, &there, 1);
        FileReferences none{.file = w.source, .own = own_references(w.source), .error = "cannot be read", .closed = there};
        try {
            if (bytes) none = read_references(w.source, *bytes, w.file.parent_path());
        } catch (const std::exception& e) { // a reader's: this file's fault alone
            none.error = e.what();
        }
        if (!bytes) entry.time = -1; // read again next time
        entry.read = std::make_shared<const FileReferences>(std::move(none));
        return bytes || !there;
    };
    const auto worker = [&] {
        for (;;) {
            if (stopped()) return;
            const auto i = next.fetch_add(1);
            if (i >= wanted.size()) return;
            const auto& w = wanted[i];
            auto& entry = result->entries_[i];
            entry.size = w.size;
            entry.time = w.time;
            if (before) {
                const auto it = before->by_name_.find(name_key(w.source));
                if (it != before->by_name_.end()) {
                    const auto& old = before->entries_[it->second];
                    if (!old.unsaved && old.size == w.size && old.time == w.time && old.read->file == w.source) entry.read = old.read;
                }
            }
            if (entry.read) continue;
            read_one(w, entry);
        }
    };
    {
        const auto threads = (std::min)(static_cast<std::size_t>((std::max)(1u, options.jobs)), (std::max)(std::size_t{1}, wanted.size()));
        std::vector<std::jthread> pool;
        for (std::size_t t = 1; t < threads; ++t) pool.emplace_back(worker);
        worker();
    }
    // Held by another program for a moment: once more, all of them at once.
    std::vector<std::size_t> closed;
    for (std::size_t i = 0; i < wanted.size() && !stopped(); ++i)
        if (result->entries_[i].read->closed) closed.push_back(i);
    for (int again = 0; again < 10 && !closed.empty() && !stopped(); ++again) {
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        std::erase_if(closed, [&](const std::size_t i) {
            result->entries_[i].time = wanted[i].time;
            return read_one(wanted[i], result->entries_[i]);
        });
    }
    if (stopped()) return nullptr;
    for (auto& entry : result->entries_)
        if (const auto it = unsaved.find(name_key(entry.read->file)); it != unsaved.end()) {
            entry.read = std::make_shared<const FileReferences>(*it->second);
            entry.unsaved = true;
            unsaved.erase(it);
        }
    // Scenes made and never saved: no file yet.
    for (const auto& [name, f] : unsaved)
        result->entries_.push_back({.read = std::make_shared<const FileReferences>(*f), .unsaved = true});

    // Where each leads; the same name of the same place is looked up once.
    std::unordered_map<std::string, std::uint32_t> known;
    for (std::uint32_t e = 0; e < result->entries_.size(); ++e) result->by_name_[name_key(result->entries_[e].read->file)] = e;
    for (std::uint32_t e = 0; e < result->entries_.size(); ++e) {
        if (stopped()) return nullptr;
        auto& entry = result->entries_[e];
        const auto& read = *entry.read;
        entry.found.reserve(read.references.size());
        for (std::uint32_t r = 0; r < read.references.size(); ++r) {
            const auto& reference = read.references[r];
            const bool by_folder = reference.look == LookIn::beside || reference.look == LookIn::sounds || reference.look == LookIn::shape_images;
            const bool matched = reference.look == LookIn::model_image;
            const auto key = std::to_string(static_cast<int>(reference.look)) + "|"
                + (matched || as_imported(reference.look) ? core::fold_case(read.file.path) : by_folder ? std::to_string(static_cast<int>(read.file.root)) + core::fold_case(folder_of(read.file.path)) : std::string())
                + "|" + core::fold_case(reference.text);
            auto [it, fresh] = known.try_emplace(key, static_cast<std::uint32_t>(result->found_.size()));
            if (fresh && matched) {
                // The first of the model's images of this name that is there.
                Found found{Found::Where::missing, reference.text};
                const auto of = model_of_material(read.file);
                for (const auto* model : of ? result->image_lists(*of) : std::vector<const FileReferences*>())
                    for (const auto* image : images_matched(*model, reference.text))
                        if (found.where == Found::Where::missing) found = result->content_.find(model->file, image->look, image->text);
                result->found_.push_back(std::move(found));
            } else if (fresh) {
                result->found_.push_back(result->content_.find(read.file, reference.look, reference.text));
            }
            entry.found.push_back(it->second);
            const auto& found = result->found_[it->second];
            if (found.where == Found::Where::missing) result->missing_ += matched ? 0 : 1;
            else result->users_[user_key(found.path, found.where == Found::Where::game)].emplace_back(e, r);
        }
    }
    return result;
}

std::vector<References::Use> References::needs(const Source& file) const {
    std::vector<Use> out;
    const auto it = by_name_.find(name_key(file));
    if (it == by_name_.end()) return out;
    const auto& entry = entries_[it->second];
    out.reserve(entry.found.size());
    for (std::size_t i = 0; i < entry.found.size(); ++i) {
        const auto& r = entry.read->references[i];
        const auto& found = found_[entry.found[i]];
        if (r.look != LookIn::model_image || found.where != Found::Where::missing) out.push_back({entry.read.get(), &r, &found});
    }
    return out;
}

std::vector<References::Use> References::used_by(const std::string_view path, const bool game) const {
    std::vector<Use> out;
    const auto it = users_.find(user_key(path, game));
    if (it == users_.end()) return out;
    out.reserve(it->second.size());
    for (const auto& [e, r] : it->second) {
        const auto& entry = entries_[e];
        out.push_back({entry.read.get(), &entry.read->references[r], &found_[entry.found[r]]});
    }
    return out;
}

std::vector<Found> References::named(const std::string_view name) const {
    std::vector<Found> out;
    const auto wanted = core::fold_case(name);
    for (const auto& [key, path] : content_.all())
        if (file_name(key) == wanted) out.push_back({Found::Where::content, path});
    for (const auto& found : found_)
        if (found.where == Found::Where::game && core::fold_case(file_name(found.path)) == wanted && std::find(out.begin(), out.end(), found) == out.end())
            out.push_back(found);
    return out;
}

const FileReferences* References::file(const Source& file) const {
    const auto it = by_name_.find(name_key(file));
    return it == by_name_.end() ? nullptr : entries_[it->second].read.get();
}

std::vector<const FileReferences*> References::image_lists(const Source& model) const {
    const auto* read = file(model);
    if (!read) return {};
    std::vector<const FileReferences*> out{read};
    for (const auto& r : read->references) {
        if (r.look != LookIn::imported_materials) continue;
        const auto found = content_.find(model, r.look, r.text);
        const auto* library = found.where == Found::Where::content ? file({Root::content, found.path}) : nullptr;
        if (library && std::find(out.begin(), out.end(), library) == out.end()) out.push_back(library);
    }
    return out;
}

std::vector<const FileReferences*> References::files() const {
    std::vector<const FileReferences*> out;
    out.reserve(entries_.size());
    for (const auto& entry : entries_) out.push_back(entry.read.get());
    return out;
}

} // namespace openrts::project
