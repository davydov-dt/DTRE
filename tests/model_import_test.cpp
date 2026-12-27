// The OBJ and FBX importers (docs/editor.md 3.1, assets/model_import.hpp) on
// small models made here, no outside files: an OBJ with its MTL, the same FBX
// written as binary and as text; their axes and units, normals, materials,
// images by name and carried, distance levels, animation; what is wrong with
// a file said, not an empty model; the files each looked for, and the ones
// it names. Then each format, OBJ, MTL, FBX of both kinds, GLB, glTF and
// its .bin, with bytes spoilt and cut at many places: an error or a sound
// model, never a fall (the images' own: tests/bmp_tga_test.cpp).

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <functional>
#include <iostream>
#include <map>
#include <random>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include <openrts/assets/container.hpp>
#include <openrts/assets/gltf_import.hpp>
#include <openrts/assets/model_import.hpp>
#include <openrts/assets/texture.hpp>
#include <openrts/formats/ace_writer.hpp>
#include <openrts/formats/png_file.hpp>
#include <openrts/formats/shape_animation.hpp>

#include "model_files.hpp"

using namespace openrts;
using namespace model_files;
using assets::ImportText;
using assets::ModelFile;

namespace {

int failures = 0;

void check(const bool condition, const std::string& message) {
    if (condition) return;
    ++failures;
    std::cerr << "FAIL: " << message << "\n";
}

bool near(const double a, const double b, const double within = 1e-3) { return std::abs(a - b) <= within; }

bool at(const float (&v)[3], const double x, const double y, const double z) { return near(v[0], x) && near(v[1], y) && near(v[2], z); }

std::string shown(const float (&v)[3]) {
    std::ostringstream out;
    out << "(" << v[0] << ", " << v[1] << ", " << v[2] << ")";
    return out.str();
}

bool says(const assets::ModelImport& import, const ImportText text) {
    return std::any_of(import.warnings.begin(), import.warnings.end(), [&](const auto& m) { return m.text == text; });
}

std::string everything(const assets::ModelImport& import) {
    std::string out = import.model.error;
    for (const auto& w : import.warnings) out += "; " + w.english();
    return out;
}

// What it looked for beside it: "name+" found, "name-" not, "r": read.
std::string looked_for(const assets::ModelImport& import) {
    std::string out;
    for (const auto& f : import.files) out += (out.empty() ? "" : ", ") + f.name + (f.found ? "+" : "-") + (f.read ? "r" : "");
    return out;
}

// The files beside a model, by name (as written).
using Files = std::map<std::string, std::string>;

assets::ModelImport load(const ModelFile kind, const std::string& bytes, const std::string& name, const Files& files = {}, assets::ModelImportOptions options = {}) {
    const auto lower = [](std::string_view text) {
        std::string out(text);
        for (auto& c : out)
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        return out;
    };
    const auto find = [files, lower](const std::string_view file) -> const std::string* {
        for (const auto& [n, contents] : files)
            if (lower(n) == lower(file)) return &contents;
        return nullptr;
    };
    options.exists = [find](const std::string_view file) { return find(file) != nullptr; };
    return assets::import_model(kind, bytes, name, [find](const std::string_view file) -> std::optional<std::string> {
        const auto* contents = find(file);
        return contents ? std::optional(*contents) : std::nullopt;
    }, options);
}

// A model whose every number names something that is there.
std::string unsound(const assets::Model& m) {
    if (m.parents.size() != m.nodes.size()) return "parents and nodes";
    for (std::size_t i = 0; i < m.nodes.size(); ++i) {
        if (m.parents[i] >= static_cast<std::int32_t>(i) || m.parents[i] < -1) return "a node before its parent";
        for (const float v : m.nodes[i].values)
            if (!std::isfinite(v)) return "a node's matrix";
    }
    if (m.material_patches.size() != m.materials.size()) return "materials' layers";
    for (const auto& p : m.material_patches) {
        for (const auto* one : {&p.roughness, &p.metallic, &p.ao_strength, &p.normal_strength, &p.emissive_strength, &p.alpha_cutoff})
            if (*one && !std::isfinite(**one)) return "a material's number";
        for (std::size_t c = 0; c < 4; ++c)
            if ((p.base_color_factor && !std::isfinite((*p.base_color_factor)[c])) || (c < 3 && p.emissive_factor && !std::isfinite((*p.emissive_factor)[c]))) return "a material's colour";
    }
    int top = 0;
    std::array<bool, 256> drawn{};
    for (const auto& d : m.draws) {
        drawn[d.level] = true;
        if (d.material >= m.materials.size() || d.node < 0 || static_cast<std::size_t>(d.node) >= m.nodes.size()) return "a draw's material or node";
        if (d.index_count == 0 || d.index_count % 3 != 0 || std::size_t{d.first_index} + d.index_count > m.indices.size()) return "a draw's indices";
        top = (std::max)(top, static_cast<int>(d.level));
    }
    if (m.draws.empty()) return "nothing drawn";
    if (m.level_distances.size() != (top > 0 ? static_cast<std::size_t>(top) + 1 : 0)) return "the levels' distances";
    for (int l = 0; l <= top; ++l) {
        const auto level = static_cast<std::size_t>(l);
        if (!drawn[level]) return "a level with nothing drawn";
        if (top > 0 && !(m.level_distances[level] > (l ? m.level_distances[level - 1] : 0.0f))) return "the levels' distances' order";
    }
    for (const auto i : m.indices)
        if (i >= m.vertices.size()) return "an index";
    for (const auto& v : m.vertices) {
        for (const float x : v.position)
            if (!std::isfinite(x)) return "a position";
        for (const float x : v.normal)
            if (!std::isfinite(x)) return "a normal";
        for (const float x : v.uv)
            if (!std::isfinite(x)) return "a uv";
    }
    for (const auto& material : m.materials) {
        if (material.node < 0 || static_cast<std::size_t>(material.node) >= m.nodes.size()) return "a material's node";
        for (const auto& t : material.textures)
            if (t.image >= m.images.size()) return "a material's image";
    }
    for (const auto& a : m.animations)
        for (const auto& n : a.nodes) {
            if (n.matrix_index < 0 || static_cast<std::size_t>(n.matrix_index) >= m.nodes.size()) return "an animation's node";
            for (const auto& k : n.positions)
                if (k.frame >= a.frame_count || !std::isfinite(k.value[0]) || !std::isfinite(k.value[1]) || !std::isfinite(k.value[2])) return "a position key";
            for (const auto& k : n.rotations)
                if (k.frame >= a.frame_count || !std::isfinite(k.value[0]) || !std::isfinite(k.value[3])) return "a rotation key";
        }
    for (std::size_t c = 0; c < 3; ++c)
        if (!(m.bounds_low[c] <= m.bounds_high[c]) || !std::isfinite(m.bounds_low[c]) || !std::isfinite(m.bounds_high[c])) return "the bounds";
    return {};
}

// A vertex's place in the model with the nodes' matrices (row vectors).
std::array<double, 3> placed(const assets::Model& m, const std::vector<assets::NodeMatrix>& nodes, const std::int32_t node, const float (&p)[3]) {
    std::array<double, 3> v{p[0], p[1], p[2]};
    for (auto n = node; n >= 0; n = m.parents[static_cast<std::size_t>(n)]) {
        const auto& x = nodes[static_cast<std::size_t>(n)].values;
        v = {v[0] * x[0] + v[1] * x[3] + v[2] * x[6] + x[9], v[0] * x[1] + v[1] * x[4] + v[2] * x[7] + x[10], v[0] * x[2] + v[1] * x[5] + v[2] * x[8] + x[11]};
    }
    return v;
}

// The drawn triangles' area, and whether each lies as its corners' normals
// say (a front seen from its front: in MSTS's left-handed axes the corners
// go clockwise seen from there).
double area(const assets::Model& m, bool* facing = nullptr) {
    double sum = 0.0;
    for (std::size_t i = 0; i + 2 < m.indices.size(); i += 3) {
        const auto &a = m.vertices[m.indices[i]], &b = m.vertices[m.indices[i + 1]], &c = m.vertices[m.indices[i + 2]];
        double u[3], w[3];
        for (int k = 0; k < 3; ++k) {
            u[k] = double{b.position[k]} - a.position[k];
            w[k] = double{c.position[k]} - a.position[k];
        }
        const double n[3]{u[1] * w[2] - u[2] * w[1], u[2] * w[0] - u[0] * w[2], u[0] * w[1] - u[1] * w[0]};
        sum += 0.5 * std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
        if (facing && !(n[0] * a.normal[0] + n[1] * a.normal[1] + n[2] * a.normal[2] > 0.0)) *facing = false;
    }
    return sum;
}

// Round studs as a normal map; `down`: its green the other way (DirectX).
std::string normal_png(const bool down) {
    return png(64, 64, [&](const std::uint32_t x, const std::uint32_t y) {
        const double u = (x % 32) / 16.0 - 1.0 + 1.0 / 32.0, v = (y % 32) / 16.0 - 1.0 + 1.0 / 32.0;
        const double r = std::sqrt(u * u + v * v);
        // A dome: the normal leans out from its middle; v goes down the image.
        double nx = 0.0, ny = 0.0;
        if (r < 0.9 && r > 0.0) {
            nx = u * 0.6;
            ny = -v * 0.6;
        }
        if (down) ny = -ny;
        const double nz = std::sqrt(1.0 - nx * nx - ny * ny);
        const auto byte = [](const double n) { return static_cast<std::uint8_t>(std::lround((n * 0.5 + 0.5) * 255.0)); };
        return std::array<std::uint8_t, 4>{byte(nx), byte(ny), byte(nz), 255};
    });
}

// --- OBJ -----------------------------------------------------------------------

// A wall 2 m wide and 1 m high facing the program's front (+z), and a roof
// over it, in metres, y up.
const std::string wall_obj = R"(# made by the test
# File units = meters
mtllib wall set.mtl
o Wall
v 0 0 0
v 2 0 0
v 2 1 0
v 0 1 0
vt 0 0
vt 1 0
vt 1 1
vt 0 1
vn 0 0 1
usemtl Paint
f 1/1/1 2/2/1 3/3/1 4/4/1
o Wall_LOD1
usemtl Glass
f -4//-1 -3//-1 -2//-1
)";
const std::string wall_mtl = R"(newmtl Paint
Kd 0.5 0.25 1
Ns 250
map_Kd -s 2 2 1 -o 0.5 0 C:\work\Textures\Paint.TGA
map_Bump -s 2 2 1 -o 0.5 0 0 -bm 0.5 paint_n.png
newmtl Glass
Kd 0.1 0.2 0.3
d 0.4
Pr 0.05
Ke 2 1 0
)";

void test_obj() {
    const Files files{{"wall set.mtl", wall_mtl}, {"textures/paint.png", plain_png()}, {"paint_n.png", normal_png(false)}};
    const auto import = load(ModelFile::obj, wall_obj, "wall.obj", files);
    const auto& m = import.model;
    check(import.ok() && unsound(m).empty(), "the OBJ is read: " + everything(import) + " " + unsound(m));
    check(m.origin.importer == "obj" && m.origin.importer_version == assets::obj_importer_version, "its importer");
    check(import.warnings.empty(), "nothing to say of it: " + everything(import));
    check(import.unit == 1.0f && !import.unit_guessed && import.up == assets::UpAxis::y, "its unit from its comment, y up");
    check(m.nodes.size() == 1 && m.nodes[0].name == "MAIN" && m.materials.size() == 2 && m.draws.size() == 2, "a node, two materials, two draws");
    if (m.draws.size() != 2 || m.vertices.size() < 7) return;
    // The program's front is MSTS's back.
    bool facing = true;
    check(near(area(m, &facing), 2.0 + 1.0) && facing, "its triangles' area, each seen from its front");
    check(at(m.vertices[0].normal, 0, 0, -1), "the normal turned: " + shown(m.vertices[0].normal));
    check(near(m.bounds_high[0], 2) && near(m.bounds_high[1], 1) && near(m.bounds_high[2], 0), "its bounds");
    // uv: tiled and moved as the MTL says, the image's top at 0.
    for (const auto& v : m.vertices)
        if (at(v.position, 2, 1, 0) && v.uv[0] > 1.0f) check(near(v.uv[0], 2.5) && near(v.uv[1], -1.0), "the uv by the map's -s and -o");
    check(m.draws[0].level == 0 && m.draws[1].level == 1 && m.level_distances.size() == 2 && near(m.level_distances[0], 100), "a level by its object's name");
    const auto& paint = m.materials[m.draws[0].material];
    check(paint.name == "Paint" && m.images[paint.textures[0].image] == "Textures/Paint.png",
          "the image looked for by its name in the folders about: " + m.images[paint.textures[0].image]);
    const auto& patch = m.material_patches[m.draws[0].material];
    check(patch.roughness && near(*patch.roughness, 0.5), "the shine made roughness");
    check(patch.normal && patch.normal->path == "paint_n.png" && patch.normal_y == formats::NormalY::up && near(*patch.normal_strength, 0.5),
          "a normal map written as the relief, by its look");
    const auto& glass = m.materials[m.draws[1].material];
    const auto& clear = m.material_patches[m.draws[1].material];
    check(glass.shader == "BlendATexDiff" && clear.alpha_mode == formats::AlphaMode::blend && near(*clear.roughness, 0.05), "the glass blends");
    check(clear.emissive_factor && near((*clear.emissive_factor)[0], 1.0) && near((*clear.emissive_factor)[1], 0.5) && near(*clear.emissive_strength, 2.0),
          "a light past 1 as the strength");
    check(import.embedded.size() == 1 && m.images[glass.textures[0].image] == "wall.obj.colour0.png", "its colour in a small image");
    check(looked_for(import) == "wall set.mtl+r, Textures/Paint.png+r, paint_n.png+r", "the files it looked at: " + looked_for(import));
    check(import.files.size() == 3 && import.files[0].written.empty() && import.files[1].written == "C:\\work\\Textures\\Paint.TGA", "an image as the model has it");

    // DirectX's normal map: by its look too.
    auto other = files;
    other["paint_n.png"] = normal_png(true);
    const auto directx = load(ModelFile::obj, wall_obj, "wall.obj", other);
    check(directx.model.material_patches[directx.model.draws[0].material].normal_y == formats::NormalY::down, "a normal map with its green down");
    // A grey relief is no normal map.
    other["paint_n.png"] = png(32, 32, [](const auto x, const auto y) {
        const auto g = static_cast<std::uint8_t>((x * 7 + y * 13) % 256);
        return std::array<std::uint8_t, 4>{g, g, g, 255};
    });
    const auto relief = load(ModelFile::obj, wall_obj, "wall.obj", other);
    check(says(relief, ImportText::bump_left_out) && !relief.model.material_patches[relief.model.draws[0].material].normal, "a grey relief is said, not drawn");

    // Maps that lie differently: said.
    other = files;
    other["wall set.mtl"].replace(wall_mtl.find("map_Bump -s 2 2 1 -o 0.5 0 0"), 28, "map_Bump");
    check(says(load(ModelFile::obj, wall_obj, "wall.obj", other), ImportText::texture_uv_transform), "maps that lie differently are said");

    // Nothing beside it.
    const auto alone = load(ModelFile::obj, wall_obj, "wall.obj");
    check(alone.ok() && says(alone, ImportText::file_missing), "no MTL: said, drawn grey: " + everything(alone));
    check(looked_for(alone) == "wall set.mtl-r, wall-r, set.mtl-r, wall.mtl-r", "each name it may be kept to be looked for: " + looked_for(alone));
    const auto bare = load(ModelFile::obj, wall_obj, "wall.obj", {{"wall set.mtl", wall_mtl}});
    check(bare.ok() && says(bare, ImportText::texture_missing), "no texture: said: " + everything(bare));
}

// A material's file and its images wherever they are; each looked for is
// kept, there or not.
void test_obj_files() {
    const auto wall = [](const std::string& libraries) {
        return "# units: m\n" + libraries + "v 0 0 0\nv 2 0 0\nv 2 1 0\nvt 0 0\nvt 1 0\nvt 1 1\nusemtl a\nf 1/1 2/2 3/3\n";
    };
    const std::string painted = "newmtl a\nKd 0 1 0\nmap_Kd pics/paint.png\n";
    const auto image = [](const assets::ModelImport& import) { return import.model.images.empty() ? std::string() : import.model.images[0]; };
    // In a folder: its images from there, else from the model's.
    const auto inner = load(ModelFile::obj, wall("mtllib materials\\wall.mtl\n"), "wall.obj", {{"materials/wall.mtl", painted}, {"materials/pics/paint.png", plain_png()}});
    check(inner.ok() && inner.warnings.empty() && image(inner) == "materials/pics/paint.png", "an image from its .mtl's folder: " + image(inner) + " " + everything(inner));
    const auto outer = load(ModelFile::obj, wall("mtllib materials/wall.mtl\n"), "wall.obj", {{"materials/wall.mtl", painted}, {"pics/paint.png", plain_png()}});
    check(outer.ok() && outer.warnings.empty() && image(outer) == "pics/paint.png", "or from the model's: " + image(outer) + " " + everything(outer));
    // Not there: kept as it is written.
    const auto unpainted = load(ModelFile::obj, wall("mtllib wall.mtl\n"), "wall.obj", {{"wall.mtl", painted}});
    check(says(unpainted, ImportText::texture_missing) && looked_for(unpainted) == "wall.mtl+r, pics/paint.png-" && unpainted.files[1].written == "pics/paint.png",
          "an image that is not there: " + looked_for(unpainted));
    const auto away = load(ModelFile::obj, wall("mtllib materials/wall.mtl\n"), "house.obj");
    check(says(away, ImportText::file_missing) && looked_for(away) == "materials/wall.mtl-r, wall.mtl-r, house.mtl-r", "an .mtl that is not there: " + looked_for(away));
    const auto unnamed = load(ModelFile::obj, wall(""), "house.obj");
    check(says(unnamed, ImportText::file_missing) && looked_for(unnamed) == "house.mtl-r", "one nobody named: " + looked_for(unnamed) + " " + everything(unnamed));
    const auto second = load(ModelFile::obj, wall("mtllib one.mtl two.mtl\n"), "wall.obj", {{"one.mtl", "newmtl b\nKd 1 0 0\n"}});
    check(says(second, ImportText::file_missing) && looked_for(second) == "one.mtl+r, two.mtl-r", "the second of two: " + looked_for(second) + " " + everything(second));
    const auto grey = load(ModelFile::obj, "# units: m\nv 0 0 0\nv 2 0 0\nv 2 1 0\nf 1 2 3\n", "grey.obj");
    check(grey.ok() && grey.warnings.empty() && grey.files.empty(), "no material, nothing to look for: " + everything(grey));
    // Nothing in it, and Windows's own 16-bit letters.
    const auto empty = load(ModelFile::obj, wall("mtllib wall.mtl\n"), "wall.obj", {{"wall.mtl", "# nothing\n"}});
    check(empty.ok() && says(empty, ImportText::no_materials), "an .mtl with nothing in it: " + everything(empty));
    const auto wide = [](const std::string& text) {
        std::string out = "\xFF\xFE";
        for (const char c : text) out += {c, '\0'};
        return out;
    };
    const auto wide_both = load(ModelFile::obj, wide(wall("mtllib wall.mtl\n")), "wall.obj", {{"wall.mtl", wide(painted)}, {"pics/paint.png", plain_png()}});
    check(wide_both.ok() && wide_both.warnings.empty() && image(wide_both) == "pics/paint.png", "both in UTF-16: " + everything(wide_both));

    // The unit in a comment, whatever its name.
    for (const auto& [word, metres] : {std::pair{"Meters", 1.0}, std::pair{"centimetres", 0.01}, std::pair{"millimeters", 0.001}, std::pair{"decimeters", 0.1}, std::pair{"kilometers", 1000.0},
                                       std::pair{"micrometers", 1e-6}, std::pair{"yards", 0.9144}, std::pair{"feet", 0.3048}, std::pair{"dm", 0.1}}) {
        const auto one = load(ModelFile::obj, std::string("# File units = ") + word + "\nv 0 0 0\nv 2 0 0\nv 2 1 0\nf 1 2 3\n", "wall.obj");
        check(one.ok() && near(one.unit / metres, 1.0) && !one.unit_guessed, std::string("units: ") + word + ": " + std::to_string(one.unit));
    }

    // Numbers no float holds.
    const auto huge = load(ModelFile::obj, wall("mtllib wall.mtl\n"), "wall.obj",
                           {{"wall.mtl", "newmtl a\nKd 1e39 1e300 -1e39\nKe 1e39 0 1e308\nd 1e200\nPr 1e99\nPm -1e99\nmap_Kd -s 1e308 1e308 1 -o 1e308 1e308 0 paint.png\n"},
                            {"paint.png", plain_png()}});
    check(huge.ok() && unsound(huge.model).empty(), "huge numbers in an .mtl: " + unsound(huge.model) + " " + everything(huge));
    const auto far_off = load(ModelFile::obj, "# units: m\nv 0 0 0\nv 1e200 0 0\nv 1 1 0\nf 1 2 3\n", "far.obj");
    check(!far_off.ok() && far_off.failure && far_off.failure->text == ImportText::damaged, "a point beyond all: " + everything(far_off));
}

// Distance levels: something is drawn from the nearest on, the distances grow.
void test_levels() {
    const auto wall = [](const std::string& object, const double x) {
        const auto at = std::to_string(x);
        return "o " + object + "\nv " + at + " 0 0\nv " + std::to_string(x + 1) + " 0 0\nv " + at + " 1 0\nf -3 -2 -1\n";
    };
    const auto levels = [](const assets::ModelImport& import) {
        std::string out;
        for (const auto& d : import.model.draws) out += std::to_string(d.level);
        out += ":";
        for (const float d : import.model.level_distances) out += " " + std::to_string(static_cast<long>(d));
        return out + (import.ok() ? unsound(import.model) : import.model.error);
    };
    const std::string metres = "# units: m\n";
    const auto far_two = load(ModelFile::obj, metres + wall("house_LOD1", 0) + wall("house_LOD2", 4), "house.obj");
    check(levels(far_two) == "01: 100 100000", "no nearest level: the next one is it: " + levels(far_two));
    const auto far_one = load(ModelFile::obj, metres + wall("house_LOD3", 0), "house.obj");
    check(levels(far_one) == "0:", "a far level alone: " + levels(far_one));
    const auto gap = load(ModelFile::obj, metres + wall("house", 0) + wall("house_LOD3", 4), "house.obj", {}, {.lod_distances = {30.0f, 200.0f}});
    check(levels(gap) == "01: 30 200", "its settings by the levels it has: " + levels(gap));
    const auto near_told = load(ModelFile::obj, metres + wall("a", 0) + wall("a_LOD1", 4) + wall("a_LOD2", 8), "a.obj", {}, {.lod_distances = {5000.0f}});
    check(levels(near_told) == "012: 5000 20000 100000", "the others grow from the one told: " + levels(near_told));

    // glTF.
    const auto parts = gltf_parts();
    const auto alone = load(ModelFile::gltf, make_glb(replaced(parts.json, R"("name":"Part")", R"("name":"Part_LOD2")"), parts.bin), "part.glb");
    check(levels(alone) == "0:", "a glTF's far level alone: " + levels(alone));
    const auto two = load(ModelFile::gltf,
                          make_glb(replaced(replaced(parts.json, R"("name":"Part")", R"("name":"Part_LOD2")"), R"("name":"Root",)", R"("name":"Root_LOD1","mesh":0,)"), parts.bin), "part.glb");
    check(levels(two) == "01: 100 100000", "a glTF's without the nearest: " + levels(two));

    // An FBX's group of distances: its children in order, beside a part of
    // the nearest level and one named the next.
    const std::vector<FbxPart> children{{.name = "Near", .at = {10, 0, 0}, .in_group = true}, {.name = "Middle", .at = {20, 0, 0}, .in_group = true}, {.name = "Far", .at = {30, 0, 0}, .in_group = true}};
    const auto grouped = [&](std::vector<double> distances) { return levels(load(ModelFile::fbx, binary_fbx(make_fbx({.more = children, .group = std::move(distances)})), "wall.fbx")); };
    check(grouped({5000, 20000}).ends_with(": 50 200 100000"), "a group's distances: " + grouped({5000, 20000}));
    check(grouped({0, 0}).ends_with(": 100 400 100000"), "a group without them: " + grouped({0, 0}));
    check(grouped({}).ends_with(": 100 400 100000"), "a group with none written: " + grouped({}));
    check(grouped({5000, 1000}).ends_with(": 50 400 100000"), "one that comes nearer: " + grouped({5000, 1000}));
}

void test_obj_shapes() {
    // Millimetres by its size, z up by its standing, a face of six corners
    // that is not convex, a decimal comma, a line gone on, colours, no
    // normals.
    const std::string frame = "v -1500 0 0 1 0 0\nv 1500 0 0 1 0 0\nv 1500 0 4200 1 0 0\nv 500 0 4200 1 0 0\nv 500 0 \\\n1000 1 0 0\nv -1500,0 0 1000 1 0 0\n"
                              "v -1500 -2000 0\nv 1500 2000 0\nv 0 2000 100\nf 1 2 3 4 5 6\nf 7 8 9\n";
    const auto import = load(ModelFile::obj, frame, "frame.obj");
    const auto& m = import.model;
    check(import.ok() && unsound(m).empty(), "the frame is read: " + everything(import));
    check(import.unit_guessed && near(import.unit, 0.001) && says(import, ImportText::unit_millimetres), "millimetres by its size");
    check(import.up_guessed && import.up == assets::UpAxis::z && says(import, ImportText::up_is_z), "z up by its standing on it");
    check(near(assets::model_size(m)[1], 4.2) && near(assets::model_size(m)[0], 3.0), "4.2 m high");
    const double wanted = 3.0 * 1.0 + 1.0 * 3.2;
    double got = 0.0;
    for (std::size_t i = 0; i + 2 < m.indices.size(); i += 3) {
        bool flat = true;
        for (std::size_t k = 0; k < 3; ++k) flat = flat && near(m.vertices[m.indices[i + k]].position[2], 0.0);
        if (!flat) continue;
        const auto &a = m.vertices[m.indices[i]], &b = m.vertices[m.indices[i + 1]], &c = m.vertices[m.indices[i + 2]];
        got += 0.5 * std::abs((double{b.position[0]} - a.position[0]) * (double{c.position[1]} - a.position[1]) - (double{b.position[1]} - a.position[1]) * (double{c.position[0]} - a.position[0]));
    }
    check(near(got, wanted), "a face that is not convex cut along itself: " + std::to_string(got));
    bool facing = true;
    static_cast<void>(area(m, &facing));
    check(facing, "the normals it did not have look out");
    check(std::any_of(m.vertices.begin(), m.vertices.end(), [](const auto& v) { return v.colour1 == 0xFFFF0000u; }), "its vertices' colour");
    // The settings say otherwise.
    const auto told = load(ModelFile::obj, frame, "frame.obj", {}, {.scale = 2.0f, .unit = 0.01f, .up = assets::UpAxis::y, .two_sided = true, .on_ground = true});
    check(told.ok() && !told.unit_guessed && !told.up_guessed && near(assets::model_size(told.model)[2], 84.0), "the unit, the axis and the scale of its settings");
    check(near(told.model.bounds_low[1], 0.0) && near(told.model.bounds_low[0], -told.model.bounds_high[0]), "stood on the ground");
    check(told.model.indices.size() == m.indices.size() * 2, "both its sides");
    // A smooth edge under 40 degrees, a sharp one over it; smoothing groups.
    const std::string bent = "# units: m\nv 0 0 0\nv 1 0 0\nv 1 0 -1\nv 0 0 -1\nv 1 1 -1\nv 0 1 -1\n";
    const auto sharp = load(ModelFile::obj, bent + "f 1 2 3 4\nf 4 3 5 6\n", "bent.obj", {}, {.up = assets::UpAxis::y});
    check(sharp.ok() && sharp.model.vertices.size() == 8, "a square corner stays sharp: " + std::to_string(sharp.model.vertices.size()));
    const auto smooth = load(ModelFile::obj, bent + "s 1\nf 1 2 3 4\nf 4 3 5 6\n", "bent.obj", {}, {.up = assets::UpAxis::y});
    check(smooth.ok() && smooth.model.vertices.size() == 6, "one smoothing group rounds it: " + std::to_string(smooth.model.vertices.size()));

    // Cut-out leaves: the image's own alpha; a mask of its own.
    const auto leaf = png(16, 16, [](const auto x, const auto) { return std::array<std::uint8_t, 4>{30, 200, 40, static_cast<std::uint8_t>(x < 8 ? 0 : 255)}; });
    const auto mask = png(32, 32, [](const auto x, const auto) {
        const auto g = static_cast<std::uint8_t>(x < 16 ? 0 : 255);
        return std::array<std::uint8_t, 4>{g, g, g, 255};
    });
    const std::string card = "mtllib card.mtl\nv 0 0 0\nv 1 0 0\nv 1 1 0\nvt 0 0\nvt 1 0\nvt 1 1\nusemtl Leaf\nf 1/1 2/2 3/3\n";
    const auto own = load(ModelFile::obj, card, "card.obj", {{"card.mtl", "newmtl Leaf\nmap_Kd leaf.png\nmap_d leaf.png\n"}, {"leaf.png", leaf}});
    check(own.ok() && own.model.materials[0].alpha_test == 1 && own.model.material_patches[0].alpha_mode == formats::AlphaMode::mask, "leaves cut out by their own alpha");
    const auto merged = load(ModelFile::obj, card, "card.obj", {{"card.mtl", "newmtl Leaf\nmap_Kd plain.png\nmap_d mask.png\n"}, {"plain.png", plain_png()}, {"mask.png", mask}});
    check(merged.ok() && merged.embedded.size() == 1 && merged.model.images[0] == merged.embedded[0].name && merged.model.materials[0].alpha_test == 1,
          "a mask of its own made one with the image");
    if (merged.embedded.size() == 1) {
        const auto image = assets::import_image(merged.embedded[0].bytes, ".png");
        check(image.ok() && image.image.width == 32 && image.image.pixels[3] == 0 && image.image.pixels[31 * 4 + 3] == 255 && image.image.pixels[31 * 4] == 200, "its texels");
    }

    // What is wrong with a file, said.
    const auto fails = [&](const std::string& text, const ImportText reason, const std::string& what) {
        const auto bad = load(ModelFile::obj, text, "bad.obj");
        check(!bad.ok() && bad.failure && bad.failure->text == reason, what + ": " + everything(bad));
    };
    fails("", ImportText::not_obj, "an empty file");
    fails("just some words\nand more\n", ImportText::not_obj, "a text that is no OBJ");
    fails(std::string("L\x01\x04\0\0\0 machine code", 20), ImportText::not_obj, "a compiler's .obj");
    fails("v 0 0 0\nv 1 0 0\nv 1 1 0\n", ImportText::no_faces, "points alone");
    fails("v 0 0 0\nv 1 0 0\nv 1 1 0\nf 1 2 9\n", ImportText::damaged, "a face to nowhere");
    const auto partly = load(ModelFile::obj, "v 0 0 0\nv 1 0 0\nv 1 1 0\nv nan 1 0\nf 1 2 3\nf 1 2 4\nf 1 2 77\nl 1 2\ncurv 0 1\n", "partly.obj");
    check(partly.ok() && partly.model.indices.size() == 3 && says(partly, ImportText::broken_vertices) && says(partly, ImportText::broken_faces)
              && says(partly, ImportText::lines_left_out) && says(partly, ImportText::curves_left_out),
          "the good of a spoilt file is drawn: " + everything(partly));
}

// --- FBX -----------------------------------------------------------------------

void check_wall(const assets::ModelImport& import, const std::string& what, const bool carried = true) {
    const auto& m = import.model;
    check(import.ok() && unsound(m).empty(), what + ": read: " + everything(import) + " " + unsound(m));
    if (!import.ok() || m.draws.size() != 2) {
        check(m.draws.size() == 2, what + ": two draws, not " + std::to_string(m.draws.size()));
        return;
    }
    const auto wheel = std::find_if(m.nodes.begin(), m.nodes.end(), [](const auto& n) { return n.name == "WHEELS11"; });
    check(wheel != m.nodes.end(), what + ": its node");
    if (wheel == m.nodes.end()) return;
    const auto node = static_cast<std::int32_t>(wheel - m.nodes.begin());
    // The node along the model's axes at its place, the wall in it.
    check(near(wheel->values[0], 1) && near(wheel->values[4], 1) && near(wheel->values[8], 1) && near(wheel->values[1], 0), what + ": the node straight");
    check(near(wheel->values[9], 0) && near(wheel->values[10], 0.5) && near(wheel->values[11], 3), what + ": the node's place");
    const auto draw = std::find_if(m.draws.begin(), m.draws.end(), [&](const auto& d) { return d.node == node; });
    check(draw != m.draws.end() && draw->index_count == 6, what + ": its triangles");
    if (draw == m.draws.end()) return;
    bool corner = false, facing = true;
    for (std::uint32_t i = draw->first_index; i < draw->first_index + draw->index_count; ++i) {
        const auto& v = m.vertices[m.indices[i]];
        check(at(v.normal, 0, 0, -1), what + ": facing the back: " + shown(v.normal));
        if (at(v.position, 2, 1, 0)) {
            corner = true;
            check(near(v.uv[0], 1) && near(v.uv[1], 0), what + ": its uv");
        }
    }
    check(corner, what + ": its corner, metres");
    static_cast<void>(area(m, &facing));
    check(facing && near(area(m), 4.0), what + ": the triangles seen from their front");
    check(near(m.bounds_high[0], 2) && near(m.bounds_high[1], 1.5) && near(m.bounds_high[2], 3), what + ": its bounds");
    const auto& material = m.materials[draw->material];
    check(material.name == "Paint" && !material.textures.empty(), what + ": its material");
    const auto& image = m.images[material.textures[0].image];
    if (carried) check(image == "wall.fbx.image0.png", what + ": the image it carries: " + image);
    else check(image == "maps/paint.png", what + ": the image beside it: " + image);
    // The turn: at a second the corner is where a quarter about x puts it.
    check(m.animations.size() == 1, what + ": an animation");
    if (m.animations.size() != 1) return;
    check(m.animations[0].frame_count == 31 && m.animations[0].frame_rate == 30, what + ": a second long");
    const float corner_at[3]{2, 1, 0};
    for (const auto& [frame, y, z] : {std::array{0.0, 1.5, 3.0}, std::array{30.0, 0.5, 4.0}, std::array{15.0, 0.5 + std::sqrt(0.5), 3.0 + std::sqrt(0.5)}}) {
        const auto nodes = formats::animate_matrices(m.nodes, m.animations, 0, static_cast<float>(frame));
        const auto p = placed(m, nodes, node, corner_at);
        check(near(p[0], 2) && near(p[1], y) && near(p[2], z),
              what + ": the corner at frame " + std::to_string(frame) + ": " + std::to_string(p[0]) + " " + std::to_string(p[1]) + " " + std::to_string(p[2]));
    }
}

void test_fbx() {
    const auto made = make_fbx();
    check_wall(load(ModelFile::fbx, binary_fbx(made), "wall.fbx"), "a binary FBX");
    const auto text = load(ModelFile::fbx, text_fbx(made), "wall.fbx");
    check_wall(text, "a text FBX");
    check(text.model.origin.importer == "fbx" && text.model.origin.importer_version == assets::fbx_importer_version, "its importer");
    check(near(text.unit, 0.01) && !text.unit_guessed && text.up == assets::UpAxis::y, "centimetres, y up");
    // The far level by its name, with its colour.
    const auto far_draw = std::find_if(text.model.draws.begin(), text.model.draws.end(), [](const auto& d) { return d.level == 1; });
    check(far_draw != text.model.draws.end() && text.model.level_distances.size() == 2, "a level by its node's name");
    check(text.embedded.size() == 2 && text.embedded[1].name == "wall.fbx.colour0.png", "a colour for the material without an image");

    // Z up, metres, the image beside the file, the turning node a root.
    check_wall(load(ModelFile::fbx, binary_fbx(make_fbx({.unit = 100.0, .z_up = true})), "wall.fbx"), "z up, in metres");
    const auto beside = load(ModelFile::fbx, binary_fbx(make_fbx({.root_wheel = true, .carried = false})), "wall.fbx", {{"maps/paint.png", plain_png()}});
    check_wall(beside, "a root that turns", false);
    check(beside.model.nodes[0].name == "MAIN" && beside.files.size() == 1 && beside.files[0].found, "over it a still node; the image it looked for");
    const auto without = load(ModelFile::fbx, binary_fbx(make_fbx({.carried = false})), "wall.fbx");
    check(without.ok() && says(without, ImportText::texture_missing), "no image: said: " + everything(without));
    const auto glass = load(ModelFile::fbx, binary_fbx(make_fbx({.opacity = 0.4})), "wall.fbx");
    check(glass.ok() && std::any_of(glass.model.material_patches.begin(), glass.model.material_patches.end(), [](const auto& p) {
              return p.alpha_mode == formats::AlphaMode::blend && p.base_color_factor && near((*p.base_color_factor)[3], 0.4);
          }), "the glass blends");

    // Every action on every object: each its own, both in the one animation
    // openRTS plays.
    const auto both = load(ModelFile::fbx, binary_fbx(make_fbx({.every_action = true})), "wall.fbx");
    check_wall(both, "an action for each part");
    if (both.model.animations.size() == 1) {
        const auto& moved = both.model.animations[0].nodes;
        const auto body = std::find_if(moved.begin(), moved.end(), [](const auto& n) { return n.name == "Body_LOD1"; });
        check(moved.size() == 2 && body != moved.end(), "both parts move in it");
        if (body != moved.end()) {
            const auto end = formats::animate_matrix(both.model.nodes, both.model.animations, 0, static_cast<std::size_t>(body->matrix_index), 30.0f);
            check(near(end.values[0], 0.5) && near(end.values[10], 0.0), "the body by its own action: " + std::to_string(end.values[0]));
        }
    }

    // A mirrored part seen from its front; what is not to be seen is not
    // there: a hidden part, the shape a game collides with; names in the
    // letters of an older Windows; a place no float holds.
    for (const bool binary : {true, false}) {
        const auto nodes = make_fbx({.more = {{.name = "Mirrored", .at = {10, 0, 0}, .size = {-1, 1, 1}},
                                              {.name = "Unseen", .at = {100, 0, 0}, .seen = false},
                                              {.name = "UCX_Wall", .at = {-100, 0, 0}},
                                              {.name = "\xCA\xF3\xE7\xEE\xE2", .at = {4, 0, 0}},
                                              {.name = "Крыша", .at = {4, 5, 0}},
                                              {.name = "Nowhere", .at = {1e290, 0, 0}}}});
        const auto parts = load(ModelFile::fbx, binary ? binary_fbx(nodes) : text_fbx(nodes), "wall.fbx");
        const std::string kind = binary ? "a binary FBX: " : "a text FBX: ";
        check(parts.ok() && unsound(parts.model).empty(), kind + "its parts: " + everything(parts) + " " + unsound(parts.model));
        bool facing = true;
        const double drawn = area(parts.model, &facing);
        check(facing && near(drawn, 2.0 * 5), kind + "each seen from its front: " + std::to_string(drawn));
        check(near(parts.model.bounds_low[0], 0) && near(parts.model.bounds_high[0], 10) && near(parts.model.bounds_high[1], 6), kind + "nothing hidden in its bounds: " + std::to_string(parts.model.bounds_high[0]));
        const auto named = [&](const std::string& name) { return std::any_of(parts.model.nodes.begin(), parts.model.nodes.end(), [&](const auto& n) { return n.name == name; }); };
        check(named("Кузов") && named("Крыша"), kind + "names in Cyrillic, either way");
    }
    // An .ace it carries.
    const auto ace = formats::encode_ace(4, 4, std::vector<std::uint8_t>(4 * 4 * 4, 255), {});
    const auto with_ace = load(ModelFile::fbx, binary_fbx(make_fbx({.image = "paint.ace", .image_bytes = ace.bytes})), "wall.fbx");
    check(with_ace.ok() && with_ace.warnings.empty() && !with_ace.embedded.empty() && with_ace.embedded[0].name == "wall.fbx.image0.ace", "an .ace in it: " + everything(with_ace));

    // Told otherwise by the settings.
    const auto told = load(ModelFile::fbx, binary_fbx(made), "wall.fbx", {}, {.unit = 1.0f, .up = assets::UpAxis::z});
    check(told.ok() && near(told.model.bounds_high[0], 200.0) && told.up == assets::UpAxis::z, "its settings over the file's unit and axes");
    // A speck by its unit: the size says better.
    const auto speck = load(ModelFile::fbx, binary_fbx(make_fbx({.unit = 1e-5})), "wall.fbx", {}, {});
    check(speck.ok(), "an odd unit: " + everything(speck));

    // Through the built container and back.
    std::string error;
    const auto stored = assets::read_container(assets::write_container(assets::model_container(text.model)), error);
    const auto back = stored ? assets::model_from_container(*stored, error) : std::nullopt;
    check(back && back->vertices.size() == text.model.vertices.size() && back->animations.size() == 1 && back->images == text.model.images, "built and read back: " + error);

    const auto fails = [&](const std::string& bytes, const ImportText reason, const std::string& what) {
        const auto bad = load(ModelFile::fbx, bytes, "bad.fbx");
        check(!bad.ok() && bad.failure && bad.failure->text == reason, what + ": " + everything(bad));
    };
    fails("", ImportText::cut_short, "an empty file");
    fails("just some words", ImportText::not_fbx, "a text that is no FBX");
    fails(wall_obj, ImportText::not_fbx, "an OBJ named .fbx");
    fails(binary_fbx({made[0], made[1]}), ImportText::no_faces, "an FBX with nothing in it");
    const auto whole = binary_fbx(made);
    fails(whole.substr(0, whole.size() / 2), ImportText::cut_short, "half a file");
}

// --- the names -------------------------------------------------------------------

void test_names() {
    check(assets::model_file("a/b.OBJ") == ModelFile::obj && assets::model_file("x.fbx") == ModelFile::fbx && assets::model_file("x.S") == ModelFile::msts
              && assets::model_file("x.glb") == ModelFile::gltf && assets::model_file("x.mtl") == ModelFile::none && assets::model_file("obj") == ModelFile::none,
          "the kinds by their names");
    check(assets::current_importer("fbx", assets::fbx_importer_version) && !assets::current_importer("fbx", assets::fbx_importer_version + 1) && !assets::current_importer("dyntrack", 1),
          "a built model of this version");
    check(assets::model_file_name("a\\b/../c.png") == "a/c.png" && !assets::model_file_name("C:\\a.png") && !assets::model_file_name("//server/a.png")
              && !assets::model_file_name("a/con.png") && !assets::model_file_name("a/b?.png") && !assets::model_file_name("..") && assets::model_file_name("../a.png") == "../a.png",
          "a path as a file about the model");
    const std::vector<std::string> there{"Textures/Body.jpg", "wagon.fbm/side.png", "roof.tga", "../textures/shared.png", "old/roof.tga"};
    std::vector<std::string> asked;
    const auto find = [&](const std::string& written) {
        return assets::find_model_image("Models/wagon.fbx", written, [&](const std::string_view name) {
            asked.emplace_back(name);
            return std::find(there.begin(), there.end(), name) != there.end();
        });
    };
    check(find("D:\\art\\wagon\\Body.jpg") == "Textures/Body.jpg", "by its name in the textures' folder");
    check(find("Body.psd") == "Textures/Body.jpg", "of another kind that openRTS reads");
    check(find("side.png") == "wagon.fbm/side.png" && find("shared.png") == "../textures/shared.png", "the folders programs make");
    check(find("old\\roof.tga") == "old/roof.tga" && find("else/roof.tga") == "roof.tga", "where it is written first");
    check(!find("nothing.png") && !find("con.png") && !find("") && !find("D:/") && !find("\\\\server\\share\\"), "what is not there");
    for (const auto& name : asked)
        check(name.find(':') == std::string::npos && name.find('\\') == std::string::npos && !name.starts_with("/") && !name.starts_with("../.."), "no other disk asked for: " + name);
}

// --- the files they name -----------------------------------------------------------

// The files an OBJ, an MTL or an FBX names, with where they stand in it.
std::vector<assets::NamedFile> named_in(const std::string& name, const std::string& bytes) {
    if (name.ends_with(".mtl")) return assets::files_named_in_mtl(bytes);
    if (name.ends_with(".obj")) return assets::files_named_in_obj(bytes);
    assets::ImportMessage why;
    auto files = assets::files_named_in_fbx(bytes, why);
    if (!files) check(!why.english().empty(), "names of an FBX that does not read: no reason");
    return files.value_or(std::vector<assets::NamedFile>{});
}

void test_files_named() {
    const auto shown_names = [](const std::vector<assets::NamedFile>& files, const std::string& text) {
        std::string out;
        for (const auto& f : files) {
            out += f.what + ":" + std::to_string(f.line) + "=" + f.name;
            if (f.end > f.begin && text.substr(f.begin, f.end - f.begin) != f.name) out += "[" + text.substr(f.begin, f.end - f.begin) + "]";
            else if (f.end == f.begin) out += "[?]";
            out += "; ";
        }
        return out;
    };
    const auto expect = [&](const std::string& name, const std::string& text, const std::string& wanted) {
        const auto got = shown_names(named_in(name, text), text);
        check(got == wanted, "the files " + name + " names: " + got + "\n  not " + wanted);
    };
    expect("a.obj", "# mtllib no.mtl\r\nmtllib my wagon.mtl\r\nv 0 0 0\r\n  mtllib one.mtl two.mtl \r\nusemtl mtllib\r\nmtllibrary x.mtl\r\nmtllib a\\b.mtl",
           "mtllib:2=my wagon.mtl; mtllib:4=one.mtl; mtllib:4=two.mtl; mtllib:7=a\\b.mtl; ");
    expect("a.mtl", "newmtl a.png\nKd 1 1 1\nmap_Kd -s 2 2 1 -o 0.5 0 my paint.png\nbump -bm 0.3 n.png\nmap_aat on\n# map_Ks no.png\nmap_d \"q q.png\"\nmap_Ke \\\n e.png\nnorm C:\\t\\n.png\nmap_Ka\n",
           "map_Kd:3=my paint.png; bump:4=n.png; map_d:7=q q.png[\"q q.png\"]; map_Ke:8=e.png[?]; norm:10=C:\\t\\n.png; ");
    expect("a.mtl", "map_Kd \xCA\xF3\xE7\xEE\xE2.png", "map_Kd:1=Кузов.png[\xCA\xF3\xE7\xEE\xE2.png]; ");
    expect("a.mtl", "", "");
    for (const bool binary : {true, false}) {
        const auto written = [&](const FbxOptions& options) { return binary ? binary_fbx(make_fbx(options)) : text_fbx(make_fbx(options)); };
        const auto away = named_in("a.fbx", written({.carried = false, .image = "oak.png"}));
        check(away.size() == 1 && away[0].what == "images[0]" && away[0].name.ends_with("oak.png") && away[0].begin == away[0].end, "an image an FBX names: " + shown_names(away, {}));
        check(named_in("a.fbx", written({})).empty(), "one it carries is no other file");
    }
    assets::ImportMessage why;
    check(!assets::files_named_in_fbx("not one", why) && !why.english().empty(), "no FBX: " + why.english());
}

// --- spoilt files ----------------------------------------------------------------

struct Counted {
    std::size_t taken = 0, refused = 0;
};

// One spoilt file: refused with a reason, or a sound model.
void attempt(const assets::ModelImport& import, const std::string& what, Counted& counted) {
    if (import.ok()) {
        ++counted.taken;
        const auto wrong = unsound(import.model);
        check(wrong.empty(), what + ": a spoilt file taken with " + wrong);
    } else {
        ++counted.refused;
        check(import.failure && !import.failure->english().empty(), what + ": refused with no reason");
    }
}

void spoil(const ModelFile kind, const std::string& good, const std::string& name, const Files& files, const std::string& what, const int times,
           const std::string& spoilt_file = {}) {
    std::mt19937 random(20261225u);
    Counted counted;
    const auto with = [&](const std::string& bytes) {
        // Its names alone: each in its place in the text, or in none.
        if (const auto& spoilt = spoilt_file.empty() ? name : spoilt_file; kind == ModelFile::obj || kind == ModelFile::fbx)
            for (const auto& f : named_in(spoilt, bytes))
                check(!f.name.empty() && f.begin <= f.end && f.end <= bytes.size(), what + ": a name out of a spoilt file's text");
        if (spoilt_file.empty()) return attempt(load(kind, bytes, name, files), what, counted);
        Files beside = files;
        beside[spoilt_file] = bytes;
        attempt(load(kind, good, name, beside), what, counted);
    };
    const auto& source = spoilt_file.empty() ? good : files.at(spoilt_file);
    // Cut at every length of a small file, at a few hundred of a large one.
    const auto step = (std::max)(std::size_t{1}, source.size() / 400);
    for (std::size_t length = 0; length < source.size(); length += step) with(source.substr(0, length));
    for (int i = 0; i < times; ++i) {
        auto bytes = source;
        const int count = 1 + static_cast<int>(random() % 6);
        for (int k = 0; k < count; ++k) {
            const auto place = random() % bytes.size();
            switch (random() % 5) {
            case 0: bytes[place] = static_cast<char>(random()); break;
            case 1: bytes[place] = static_cast<char>(bytes[place] ^ (1 << (random() % 8))); break;
            case 2: bytes[place] = static_cast<char>("0-9.e/ \n\xff\x7f"[random() % 11]); break;
            case 3: bytes.erase(place, 1 + random() % 8); break;
            default: bytes.insert(place, bytes.substr(random() % bytes.size(), 1 + random() % 16)); break;
            }
            if (bytes.empty()) bytes = "x";
        }
        with(bytes);
    }
    std::cout << what << ": " << counted.taken << " taken, " << counted.refused << " refused\n";
}

// A glTF whose numbers are wrong ones, its JSON still whole: counts, places
// in its buffer, the numbers of its parts.
void spoil_numbers(const GltfParts& good, const int times) {
    std::vector<std::pair<std::size_t, std::size_t>> numbers; // where each begins, how long it is
    for (std::size_t i = 0; i < good.json.size(); ++i) {
        const auto digit = [&](const std::size_t at) { return at < good.json.size() && good.json[at] >= '0' && good.json[at] <= '9'; };
        if (!digit(i) || (good.json[i - 1] != ':' && good.json[i - 1] != ',' && good.json[i - 1] != '[')) continue;
        std::size_t end = i;
        while (digit(end)) ++end;
        numbers.emplace_back(i, end - i);
        i = end;
    }
    std::mt19937 random(20261226u);
    Counted counted;
    for (int i = 0; i < times; ++i) {
        static constexpr const char* wrong[]{"0", "1", "2", "3", "5", "7", "35", "37", "100", "255", "5121", "5123", "5125", "5126", "65536", "3000000", "4294967295", "1000000000000000", "-1", "1e30", "0.5"};
        auto json = good.json;
        std::array<std::size_t, 2> which{random() % numbers.size(), random() % numbers.size()};
        if (which[0] < which[1]) std::swap(which[0], which[1]); // the later first: the other's place stays
        for (std::size_t k = 0; k < (which[0] == which[1] ? 1u : 2u); ++k) json.replace(numbers[which[k]].first, numbers[which[k]].second, wrong[random() % std::size(wrong)]);
        attempt(load(ModelFile::gltf, make_glb(json, good.bin), "part.glb"), "a glTF's numbers", counted);
    }
    std::cout << "a glTF's numbers: " << counted.taken << " taken, " << counted.refused << " refused\n";
}

} // namespace

int main(const int argc, char** argv) {
    const int times = argc > 1 ? std::atoi(argv[1]) : 1500;
    test_names();
    test_obj();
    test_obj_files();
    test_obj_shapes();
    test_levels();
    test_fbx();
    test_files_named();

    const Files files{{"wall set.mtl", wall_mtl}, {"textures/paint.png", plain_png()}, {"paint_n.png", normal_png(false)}};
    spoil(ModelFile::obj, wall_obj, "wall.obj", files, "OBJ", times);
    spoil(ModelFile::obj, wall_obj, "wall.obj", files, "MTL", times, "wall set.mtl");
    spoil(ModelFile::fbx, binary_fbx(make_fbx()), "wall.fbx", {}, "binary FBX", times);
    spoil(ModelFile::fbx, text_fbx(make_fbx()), "wall.fbx", {}, "text FBX", times);
    const auto glb = make_glb();
    const auto carried = load(ModelFile::gltf, glb, "part.glb");
    check(carried.ok() && unsound(carried.model).empty(), "the GLB is read: " + everything(carried));
    spoil(ModelFile::gltf, glb, "part.glb", {}, "GLB", times);
    const auto parts = gltf_parts();
    const Files bin{{"part.bin", parts.bin}};
    const auto apart = load(ModelFile::gltf, make_gltf(), "part.gltf", bin);
    check(apart.ok() && unsound(apart.model).empty() && looked_for(apart) == "part.bin+r", "the .gltf is read: " + everything(apart));
    spoil(ModelFile::gltf, make_gltf(), "part.gltf", bin, "glTF", times);
    spoil(ModelFile::gltf, make_gltf(), "part.gltf", bin, "a glTF's .bin", times, "part.bin");
    spoil_numbers(parts, times);

    if (failures) {
        std::cerr << failures << " failures\n";
        return 1;
    }
    std::cout << "the models' import: ok\n";
    return 0;
}
