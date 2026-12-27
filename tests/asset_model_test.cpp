// openRTS's own model (docs/editor.md, 2.2): the .orc container, the MSTS
// shape importer against the shape's own fields, a model through the
// container and back, the import cache. With an RTS root: every .s of
// Kuban_RTS and GLOBAL.

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <string>

#include <openrts/assets/container.hpp>
#include <openrts/assets/model_loader.hpp>
#include <openrts/assets/msts_shape_import.hpp>
#include <openrts/assets/texture.hpp>
#include <openrts/formats/png_file.hpp>
#include <openrts/core/hash.hpp>
#include <openrts/core/installation.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/formats/shape_animation.hpp>
#include <openrts/formats/shape_file.hpp>
#include "test_temp.hpp"

using namespace openrts;

namespace {

int failures = 0;

void check(const bool condition, const std::string& message) {
    if (condition) return;
    ++failures;
    std::cerr << "FAIL: " << message << "\n";
}

template <class T> bool same_bytes(const std::vector<T>& a, const std::vector<T>& b) {
    return a.size() == b.size() && (a.empty() || std::memcmp(a.data(), b.data(), a.size() * sizeof(T)) == 0);
}

// The model's bytes as the container writes them: equal bytes, equal models.
std::string bytes_of(const assets::Model& model) {
    return assets::write_container(assets::model_container(model), 0);
}

void container_checks() {
    assets::Container c;
    c.type = assets::AssetType::blob;
    c.type_version = 7;
    c.importer = "test";
    c.importer_version = 3;
    c.key = core::hash128("key");
    c.sections.push_back({.fourcc = assets::fourcc("AAAA"), .bytes = std::string(1000, 'x')});
    c.sections.push_back({.fourcc = assets::fourcc("BBBB"), .bytes = "short", .compress = false});
    c.sections.push_back({.fourcc = assets::fourcc("CCCC"), .bytes = {}});
    const auto bytes = assets::write_container(c);
    std::string error;
    const auto back = assets::read_container(bytes, error);
    check(back.has_value(), "the container reads back: " + error);
    if (back) {
        check(back->type == c.type && back->type_version == 7 && back->importer == "test" && back->importer_version == 3 && back->key == c.key,
              "the header round trip");
        check(back->sections.size() == 3, "three sections");
        const auto* a = back->find(assets::fourcc("AAAA"));
        const auto* b = back->find(assets::fourcc("BBBB"));
        const auto* e = back->find(assets::fourcc("CCCC"));
        check(a && a->bytes == std::string(1000, 'x'), "a compressed section");
        check(b && b->bytes == "short", "a stored section");
        check(e && e->bytes.empty(), "an empty section");
    }
    check(bytes.size() < 1000, "the long section compressed");
    // A changed byte in a section is caught by its checksum.
    auto broken = bytes;
    broken[64 + 3 * 48 + 2] ^= 0x55; // in the first section's data
    check(!assets::read_container(broken, error).has_value(), "a damaged section is refused");
    check(!assets::read_container(bytes.substr(0, 40), error).has_value(), "a cut header is refused");
    check(!assets::read_container("not a container at all, but long enough to have a header of 64 bytes.........", error).has_value(),
          "another file is refused");

    // Hashing: stable, and the builder's parts are not just concatenated.
    check(core::hash128("abc") == core::hash128("abc") && core::hash128("abc") != core::hash128("abd"), "hash128");
    core::HashBuilder one, two;
    one.add(std::string_view("ab")).add(std::string_view("c"));
    two.add(std::string_view("a")).add(std::string_view("bc"));
    check(one.digest() != two.digest(), "the key's parts are kept apart");
}

// A small shape: two nodes, two primitive states (one without a texture),
// two levels, an animation.
formats::ShapeModel small_shape() {
    formats::ShapeModel s;
    for (int i = 0; i < 4; ++i) {
        formats::ShapeMeshVertex v;
        v.position[0] = static_cast<float>(i);
        v.position[2] = static_cast<float>(i * 2);
        v.uv[0] = 0.25f * static_cast<float>(i);
        v.normal[1] = 1.0f;
        v.colour1 = 0xFF000000u + static_cast<std::uint32_t>(i);
        s.vertices.push_back(v);
    }
    s.indices = {0, 1, 2, 0, 2, 3};
    formats::ShapeMatrix root, child;
    root.name = "MAIN";
    child.name = "WHEELS11";
    const float identity[12] = {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0.5f, 0};
    std::copy(std::begin(identity), std::end(identity), root.values);
    std::copy(std::begin(identity), std::end(identity), child.values);
    s.matrices = {root, child};
    s.hierarchy = {-1, 0};
    s.shader_names = {"TexDiff", "BlendATexDiff"};
    s.filter_names = {"MipLinear"};
    s.images = {"body.ace", "glass.ace"};
    formats::ShapeTextureState texture;
    texture.image_index = 1;
    texture.filter_mode_index = 0;
    texture.mipmap_lod_bias = -3.0f;
    s.textures = {texture};
    formats::ShapeVertexState vertex_state;
    vertex_state.matrix_index = 1;
    vertex_state.light_material_index = -9;
    vertex_state.light_config_index = 2;
    s.vertex_states = {vertex_state};
    formats::ShapePrimitiveState glass{.flags = 0x100, .texture_index = 0, .texture_count = 1, .shader_index = 1, .vertex_state_index = 0,
                                       .z_bias = 0.5f, .alpha_test_mode = 1, .z_buffer_mode = 3};
    glass.name = "Glass";
    formats::ShapePrimitiveState bare{.texture_index = 0, .texture_count = 0, .shader_index = 0, .vertex_state_index = 0};
    bare.name = "Bare";
    s.primitive_states = {glass, bare};
    s.draws = {{.first_index = 0, .index_count = 3, .primitive_state_index = 0, .matrix_index = 1, .level = 0},
               {.first_index = 3, .index_count = 3, .primitive_state_index = 1, .matrix_index = 0, .level = 1}};
    s.level_distances = {100.0f, 2000.0f};
    formats::ShapeAnimation animation;
    animation.frame_count = 2;
    animation.frame_rate = 30;
    s.animations.push_back(animation);
    return s;
}

// The importer's model says what the shape says, field by field.
void compare(const formats::ShapeModel& s, const assets::Model& m, const std::string& name) {
    const auto fail = [&](const std::string& what) { check(false, name + ": " + what); };
    if (!same_bytes(s.vertices, m.vertices)) return fail("vertices");
    if (s.indices != m.indices) return fail("indices");
    if (s.matrices.size() != m.nodes.size()) return fail("nodes");
    for (std::size_t i = 0; i < s.matrices.size(); ++i) {
        if (s.matrices[i].name != m.nodes[i].name || std::memcmp(s.matrices[i].values, m.nodes[i].values, sizeof(float) * 12) != 0)
            return fail("node " + std::to_string(i));
        const auto parent = i < s.hierarchy.size() ? s.hierarchy[i] : -1;
        if (parent != m.parents[i]) return fail("parent of node " + std::to_string(i));
    }
    if (s.draws.size() != m.draws.size()) return fail("draws");
    for (std::size_t i = 0; i < s.draws.size(); ++i) {
        const auto& a = s.draws[i];
        const auto& b = m.draws[i];
        if (a.first_index != b.first_index || a.index_count != b.index_count || a.primitive_state_index != b.material || a.matrix_index != b.node
            || a.level != b.level)
            return fail("draw " + std::to_string(i));
    }
    if (s.level_distances != m.level_distances) return fail("level distances");
    if (s.images.size() != m.images.size()) return fail("images");
    for (std::size_t i = 0; i < s.images.size(); ++i) {
        auto image = s.images[i].string();
        std::replace(image.begin(), image.end(), '\\', '/');
        if (image != m.images[i]) return fail("image " + std::to_string(i));
    }
    if (s.primitive_states.size() != m.materials.size()) return fail("materials");
    const auto signatures = formats::primitive_signatures(s);
    const auto own = assets::material_signatures(m);
    for (std::size_t i = 0; i < s.primitive_states.size(); ++i) {
        const auto& p = s.primitive_states[i];
        const auto& x = m.materials[i];
        const auto at = std::to_string(i);
        if (p.name != x.name || p.flags != x.flags || p.z_bias != x.z_bias || p.alpha_test_mode != x.alpha_test || p.z_buffer_mode != x.z_buffer)
            return fail("material " + at);
        const auto shader = p.shader_index < s.shader_names.size() ? s.shader_names[p.shader_index] : std::string{};
        if (shader != x.shader) return fail("material " + at + "'s shader");
        if (p.texture_count != x.texture_count) return fail("material " + at + "'s texture count");
        const bool drawn = p.texture_count > 0 && p.texture_index < s.textures.size();
        if (drawn != (x.drawn_texture() != nullptr)) return fail("material " + at + "'s drawn texture");
        if (p.texture_index < s.textures.size()) {
            const auto& t = s.textures[p.texture_index];
            if (x.textures.empty() || x.textures[0].image != t.image_index || x.textures[0].mip_bias != t.mipmap_lod_bias)
                return fail("material " + at + "'s first texture");
            const auto filter = t.filter_mode_index < s.filter_names.size() ? s.filter_names[t.filter_mode_index] : std::string{};
            if (x.textures[0].filter != filter) return fail("material " + at + "'s filter");
        }
        const bool vertex_state = p.vertex_state_index >= 0 && static_cast<std::size_t>(p.vertex_state_index) < s.vertex_states.size();
        if (vertex_state != x.vertex_state) return fail("material " + at + "'s vertex state");
        if (vertex_state) {
            const auto& v = s.vertex_states[static_cast<std::size_t>(p.vertex_state_index)];
            if (v.matrix_index != x.node || v.light_material_index != x.light_material || v.light_config_index != x.light_config
                || v.flags != x.vertex_flags)
                return fail("material " + at + "'s vertex state fields");
        }
        const auto& a = signatures[i];
        const auto& b = own[i];
        if (a.name != b.name || a.image != b.image || a.shader != b.shader || a.light_material != b.light_material || a.matrix != b.matrix)
            return fail("material " + at + "'s signature");
    }
    if (s.animations.size() != m.animations.size()) return fail("animations");
    // Posed the same at a few frames.
    for (std::size_t a = 0; a < s.animations.size(); ++a)
        for (const float frame : {0.0f, 0.5f, 1.7f}) {
            const auto x = formats::animate_matrices(s, a, frame);
            const auto y = assets::animate_nodes(m, a, frame);
            if (x.size() != y.size()) return fail("posed nodes");
            for (std::size_t i = 0; i < x.size(); ++i)
                if (std::memcmp(x[i].values, y[i].values, sizeof(float) * 12) != 0) return fail("posed node " + std::to_string(i));
        }
    const auto wheels = formats::shape_wheels(s);
    if (wheels.size() != m.wheels.size()) return fail("wheels");
    for (std::size_t i = 0; i < wheels.size(); ++i)
        if (std::memcmp(&wheels[i], &m.wheels[i], sizeof(wheels[i])) != 0) return fail("wheel " + std::to_string(i));
}

// Through the container and back: the same model, byte for byte.
void round_trip(const assets::Model& m, const std::string& name) {
    const auto written = assets::write_container(assets::model_container(m));
    std::string error;
    const auto read = assets::read_container(written, error);
    if (!read) return check(false, name + ": the container does not read back: " + error);
    const auto back = assets::model_from_container(*read, error);
    if (!back) return check(false, name + ": the model does not read back: " + error);
    check(bytes_of(*back) == bytes_of(m), name + ": the model round trip");
    check(back->origin.importer == m.origin.importer && back->origin.importer_version == m.origin.importer_version,
          name + ": its origin");
}

void small_checks() {
    const auto s = small_shape();
    auto m = assets::import_msts_shape(s);
    check(m.ok(), "the small shape imports");
    compare(s, m, "small shape");
    check(m.materials.size() == 2 && m.materials[1].texture_count == 0 && m.materials[1].drawn_texture() == nullptr
              && m.materials[1].textures.size() == 1,
          "a state without textures keeps its first slot (filter, mip bias) but draws none");
    check(m.bounds_low[0] == 0.0f && m.bounds_high[0] == 3.0f && m.bounds_high[2] == 6.0f, "bounds");
    m.description.alternative_texture = 257;
    m.description.lights.resize(1);
    m.description.lights[0].colour = 0xFFFFAE29u;
    m.description.lights[0].flags = "night_auto";
    formats::PickupDescription pickup;
    pickup.type = 14;
    pickup.capacity = 120.0f;
    pickup.cargo = "coal";
    pickup.points = {{1, 2, 3}, {4, 5, 6}};
    pickup.area = formats::CargoBox{{-1, 0, -2}, {1, 3, 2}};
    pickup.table.push_back({.loading = 4, .cargo = "coal", .object = "", .count = 3, .mass = 5000.0f});
    pickup.crane_type = 2;
    pickup.crane_nodes = formats::PickupDescription::CraneNodes{"BRIDGE", "CABIN", "WINCH", "HOOK", 7.5f};
    m.description.pickup = pickup;
    m.description.dyntrack_length = 20.0f;
    m.description.dyntrack_subdivision = 5.0f;
    m.tangents = {{1, 0, 0, 1}, {1, 0, 0, 1}, {0, 1, 0, -1}, {0, 0, 1, 1}};
    m.origin.source = "shapes/small.s";
    m.origin.key = core::hash128("small");
    round_trip(m, "small shape");
    std::string error;
    const auto back = assets::model_from_container(*assets::read_container(assets::write_container(assets::model_container(m)), error), error);
    check(back && back->description.alternative_texture == 257 && back->description.lights.size() == 1
              && back->description.lights[0].colour == 0xFFFFAE29u && back->description.lights[0].flags == "night_auto",
          "the description's alternative textures and lights kept");
    check(back && back->tangents == m.tangents, "the tangents kept");
    const auto& kept = back ? back->description.pickup : std::optional<formats::PickupDescription>{};
    check(kept && kept->type == 14 && kept->capacity == 120.0f && kept->cargo == "coal" && kept->points.size() == 2 && kept->points[1][2] == 6.0f
              && kept->area && kept->area->high[1] == 3.0f && kept->table.size() == 1 && kept->table[0].count == 3
              && kept->table[0].mass == 5000.0f && kept->crane_type == 2 && kept->crane_nodes && kept->crane_nodes->hook == "HOOK"
              && kept->crane_nodes->hook_height == 7.5f,
          "the pickup kept");
    check(back && back->description.dyntrack_length == 20.0f && back->description.dyntrack_subdivision == 5.0f, "ESD_Dyntrack kept");
    check(back && back->origin.key == m.origin.key && back->origin.source == m.origin.source, "the key and source kept");
}

// The cache: imported once, then read from it; a changed file imported anew.
void cache_checks() {
    namespace fs = std::filesystem;
    const auto work = openrts::tests::test_temp_folder("openrts-asset-model-test");
    fs::remove_all(work);
    fs::create_directories(work / "content" / "SHAPES");
    const auto shape_file = work / "content" / "SHAPES" / "small.s";
    const auto path = *core::VirtualPath::parse("SHAPES/small.s");
    const auto mounted = [&] {
        auto vfs = std::make_unique<core::Vfs>();
        vfs->mount_directory(work / "content", {});
        vfs->build_index();
        return vfs;
    };
    check(!assets::msts_shape_key(*mounted(), path).has_value(), "no key for a missing file");
    {
        std::ofstream(shape_file, std::ios::binary) << "not a shape";
    }
    auto held = mounted();
    const auto key = assets::msts_shape_key(*held, path);
    check(key.has_value(), "a key for a file");
    assets::set_model_cache_directory(work / "cache");
    const auto bad = assets::load_msts_shape(*held, path);
    check(!bad.model.ok() && bad.from == assets::LoadedModel::From::import, "a broken shape fails, not cached");
    check(!fs::exists(work / "cache") || fs::is_empty(work / "cache"), "nothing cached for it");
    // A built model beside it wins.
    auto built = assets::import_msts_shape(small_shape());
    built.origin.source = path.key();
    {
        std::ofstream(work / "content" / "SHAPES" / "small.s.orc", std::ios::binary) << assets::write_container(assets::model_container(built));
    }
    held = mounted();
    check(assets::locate(*held, path).key() == path.key() + ".orc", "locate finds the built file");
    const auto from_built = assets::load_msts_shape(*held, path);
    check(from_built.from == assets::LoadedModel::From::built && bytes_of(from_built.model) == bytes_of(built), "the built model is loaded");
    assets::set_model_cache_directory({});
    fs::remove_all(work);
}

// Every shape of an installation: the importer against the shape, the
// round trip, and the cache gives back what was imported.
// `part` of `parts`: every parts-th file from the part-th (ctest runs the
// parts side by side: a new file's first reading waits for the antivirus).
void content_checks(const std::filesystem::path& root, const std::size_t part, const std::size_t parts) {
    namespace fs = std::filesystem;
    core::Vfs vfs;
    core::mount_installation(vfs, root, core::load_installation_config(root));
    const auto cache = openrts::tests::test_temp_folder("openrts-asset-model-cache");
    fs::remove_all(cache);
    assets::set_model_cache_directory(cache);
    std::size_t shapes = 0, failed = 0, cached = 0, file = 0;
    for (const char* folder : {"ROUTES/Kuban_RTS/SHAPES", "GLOBAL/SHAPES"}) {
        const auto directory = core::VirtualPath::parse(folder);
        if (!directory || !vfs.is_directory(*directory)) {
            std::cout << folder << ": not installed, skipped\n";
            continue;
        }
        for (const auto& entry : vfs.list(*directory)) {
            if (entry.directory) continue;
            std::string extension(entry.path.extension());
            std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (extension != ".s" || file++ % parts != part) continue;
            const auto body = formats::load_binary_shape_body(vfs, entry.path);
            if (!body.ok()) continue;
            const auto shape = formats::parse_binary_shape_model(*body.body);
            if (!shape.ok()) continue;
            ++shapes;
            const auto before = failures;
            const auto model = assets::import_msts_shape(shape);
            compare(shape, model, entry.path.str());
            round_trip(model, entry.path.str());
            // Imported (and cached), then from the cache: the same model.
            const auto first = assets::load_msts_shape(vfs, entry.path);
            const auto second = assets::load_msts_shape(vfs, entry.path);
            if (second.from == assets::LoadedModel::From::cache) ++cached;
            check(bytes_of(first.model) == bytes_of(second.model), entry.path.str() + ": the cached model");
            if (failures != before) ++failed;
            if (failures > 40) break;
        }
    }
    std::cout << shapes << " shapes compared, " << failed << " different, " << cached << " read from the cache\n";
    check(shapes == 0 || cached == shapes, "every shape read back from the cache");
    assets::set_model_cache_directory({});
    fs::remove_all(cache);
}

// Two images equal in every field the renderer reads.
bool same_image(const formats::AceRgbaImage& a, const formats::AceRgbaImage& b) {
    return a.width == b.width && a.height == b.height && a.pixels == b.pixels && a.mips == b.mips && a.mips_from_file == b.mips_from_file
        && a.bc1 == b.bc1 && a.blocks == b.blocks && a.block_format == b.block_format;
}

bool texture_round_trip(const assets::Texture& t) {
    std::string error;
    const auto c = assets::read_container(assets::write_container(assets::texture_container(t)), error);
    if (!c) return false;
    const auto back = assets::texture_from_container(*c, error);
    return back && same_image(back->image, t.image) && back->origin.importer == t.origin.importer && back->origin.source == t.origin.source;
}

void texture_checks() {
    const auto png = formats::encode_png(2, 1, {1, 2, 3, 255, 4, 5, 6, 128});
    auto t = assets::import_image(png, ".PNG");
    check(t.ok() && t.image.width == 2 && t.image.pixels.size() == 8 && t.image.pixels[7] == 128, "a PNG imports: " + t.error);
    check(t.origin.importer == "image", "by the image importer");
    t.origin.source = "textures/a.png";
    check(texture_round_trip(t), "a texture through the container");
    check(!assets::import_image("nope", ".png").ok(), "a broken PNG fails");
    check(!assets::import_ace("nope").ok(), "a broken ACE fails");
    check(assets::texture_source(".ACE") && assets::texture_source(".tga") && !assets::texture_source(".s"), "texture sources");
    // A built texture beside an ACE wins over it.
    namespace fs = std::filesystem;
    const auto work = openrts::tests::test_temp_folder("openrts-asset-texture-test");
    fs::remove_all(work);
    fs::create_directories(work / "TEXTURES");
    std::ofstream(work / "TEXTURES" / "a.ace", std::ios::binary) << "not an ace";
    std::ofstream(work / "TEXTURES" / "a.ace.orc", std::ios::binary) << assets::write_container(assets::texture_container(t));
    {
        core::Vfs vfs;
        vfs.mount_directory(work, {});
        vfs.build_index();
        const auto loaded = assets::load_texture(vfs, *core::VirtualPath::parse("TEXTURES/a.ace"));
        check(loaded.ok() && same_image(loaded.image, t.image), "the built texture is loaded: " + loaded.error);
    }
    fs::remove_all(work);
}

// Every ACE of Kuban_RTS's and GLOBAL's TEXTURES: the importer gives what
// the decoder gave, and it survives the container.
void texture_content_checks(const core::Vfs& vfs, const std::size_t part, const std::size_t parts) {
    std::size_t count = 0, bad = 0, file = 0;
    for (const char* folder : {"ROUTES/Kuban_RTS/TEXTURES", "GLOBAL/TEXTURES"}) {
        const auto directory = core::VirtualPath::parse(folder);
        if (!directory || !vfs.is_directory(*directory)) continue;
        for (const auto& entry : vfs.list(*directory)) {
            if (entry.directory) continue;
            std::string extension(entry.path.extension());
            for (auto& c : extension) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            if (extension != ".ace" || file++ % parts != part) continue;
            const auto before = formats::decode_ace_rgba(vfs, entry.path);
            if (!before.ok()) continue;
            ++count;
            const auto t = assets::load_texture(vfs, entry.path);
            if (!t.ok() || !same_image(t.image, *before.image) || !texture_round_trip(t)) {
                ++bad;
                if (bad < 10) check(false, entry.path.str() + ": the texture differs");
            }
        }
    }
    std::cout << count << " textures compared, " << bad << " different\n";
    check(bad == 0, "every texture as before");
}

} // namespace

// openrts_asset_model_test [<installation> [<part, from 0> <parts>]]
int main(const int argc, char* argv[]) {
    container_checks();
    small_checks();
    cache_checks();
    texture_checks();
    if (argc > 1) {
        const std::size_t parts = argc > 3 ? std::stoul(argv[3]) : 1, part = argc > 3 ? std::stoul(argv[2]) : 0;
        check(part < parts, "a part from 0 to the parts less one");
        if (part >= parts) return 1;
        content_checks(argv[1], part, parts);
        core::Vfs vfs;
        core::mount_installation(vfs, argv[1], core::load_installation_config(argv[1]));
        texture_content_checks(vfs, part, parts);
    }
    if (failures) {
        std::cerr << failures << " check(s) failed\n";
        return 1;
    }
    std::cout << "asset model checks passed\n";
    return 0;
}
