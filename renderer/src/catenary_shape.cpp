// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "catenary_shape.hpp"

#include <openrts/assets/route_content.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <numbers>
#include <vector>

#include <glm/geometric.hpp>
#include <glm/vec3.hpp>

namespace openrts::renderer {

std::optional<core::VirtualPath> catenary_shape_path(const core::VirtualPath& world_file, const std::uint32_t uid) {
    const auto stem = world_file.with_extension("");
    return world_file.parent().resolve(std::string(stem.filename()) + "." + std::to_string(uid) + ".catenary");
}

CatenaryObject find_catenary(const core::Vfs& vfs, const core::VirtualPath& path) {
    CatenaryObject result;
    const auto name = std::string(path.with_extension("").filename());
    const auto dot = name.rfind('.');
    if (dot == std::string::npos) {
        result.error = "not a contact line's path";
        return result;
    }
    const auto uid = static_cast<std::uint32_t>(std::strtoul(name.c_str() + dot + 1, nullptr, 10));
    const auto world_file = path.parent().resolve(name.substr(0, dot) + ".w");
    if (!world_file) {
        result.error = "bad world file";
        return result;
    }
    result.world_file = *world_file;
    const auto tile = assets::RouteContent::for_world_file(vfs, *world_file)->world_tile(*world_file);
    if (!tile->ok()) {
        result.error = tile->error;
        return result;
    }
    for (const auto& object : tile->objects) {
        if (object.uid != uid || !object.catenary) continue;
        result.shape = object.catenary;
        return result;
    }
    result.error = "contact line " + std::to_string(uid) + " not in " + world_file->str();
    return result;
}

namespace {

using Stuff = formats::CatenaryStuff;

// Up to these distances from the model's middle its levels are drawn (the
// last one beyond too). A dropper is a fortieth of a pixel at the first,
// a contact wire a seventieth at the second.
constexpr float near_level = 350.0f, middle_level = 1000.0f, far_level = 4000.0f;

// The strips of the metal texture, by the bars' stuff: a colour each.
constexpr std::uint32_t strip = 16, strips = 4;
constexpr std::array<std::array<std::uint8_t, 3>, strips> strip_colours{{
    {98, 80, 66},    // a worn contact wire
    {74, 78, 70},    // a messenger wire and the droppers, weathered
    {132, 136, 139}, // galvanised steel
    {88, 52, 42},    // glazed porcelain
}};
std::uint32_t strip_of(const Stuff stuff) {
    switch (stuff) {
    case Stuff::contact: return 0;
    case Stuff::messenger:
    case Stuff::dropper: return 1;
    case Stuff::insulator: return 3;
    default: return 2;
    }
}

class TubeBuilder {
public:
    explicit TubeBuilder(formats::ShapeModel& model) : model_(model) {}

    void tube(const std::vector<glm::vec3>& points, const std::vector<float>& radii, const std::uint32_t sides, const Stuff stuff, const bool caps) {
        if (points.size() < 2) return;
        const bool concrete = stuff == Stuff::concrete;
        const float u_strip = (static_cast<float>(strip_of(stuff)) + 0.5f) / static_cast<float>(strips);
        const auto whole = points.back() - points.front();
        // One reference all along, so no ring is turned from the last.
        const auto length = glm::length(whole);
        if (!(length > 1e-6f)) return;
        const glm::vec3 reference = std::abs(whole.y) > 0.9f * length ? glm::vec3{1.0f, 0.0f, 0.0f} : glm::vec3{0.0f, 1.0f, 0.0f};
        const auto first = static_cast<std::uint32_t>(model_.vertices.size());
        float along = 0.0f;
        glm::vec3 way{0.0f};
        // A tube round enough shows no seam in its texture: a ring's first
        // point twice.
        const std::uint32_t row = concrete ? sides + 1 : sides;
        for (std::size_t i = 0; i < points.size(); ++i) {
            const auto before = points[i == 0 ? 0 : i - 1], after = points[(std::min)(i + 1, points.size() - 1)];
            if (const auto d = after - before; glm::length(d) > 1e-6f) way = glm::normalize(d);
            if (i > 0) along += glm::length(points[i] - points[i - 1]);
            const auto a = glm::normalize(glm::cross(reference, way)), b = glm::cross(way, a);
            for (std::uint32_t k = 0; k < row; ++k) {
                const float turn = 2.0f * std::numbers::pi_v<float> * static_cast<float>(k % sides) / static_cast<float>(sides);
                const auto out = a * std::cos(turn) + b * std::sin(turn);
                add(points[i] + out * radii[i], out, concrete ? static_cast<float>(k) / static_cast<float>(sides) * 2.0f : u_strip,
                    concrete ? along * 0.5f : 0.5f);
            }
        }
        for (std::uint32_t i = 0; i + 1 < points.size(); ++i) {
            for (std::uint32_t k = 0; k < sides; ++k) {
                const auto next = concrete ? k + 1 : (k + 1) % sides;
                const auto p0 = first + i * row + k, p1 = first + i * row + next;
                quad(p0, p1, p1 + row, p0 + row);
            }
        }
        if (!caps) return;
        for (const bool end : {false, true}) {
            const auto n = glm::normalize(end ? points.back() - points[points.size() - 2] : points.front() - points[1]);
            const auto ring = first + (end ? static_cast<std::uint32_t>(points.size() - 1) * row : 0u);
            const auto from = static_cast<std::uint32_t>(model_.vertices.size());
            const auto uv = std::array{model_.vertices[ring].uv[0], model_.vertices[ring].uv[1]};
            for (std::uint32_t k = 0; k < sides; ++k) {
                const auto& p = model_.vertices[ring + k].position;
                add({p[0], p[1], p[2]}, n, uv[0], uv[1]);
            }
            for (std::uint32_t k = 1; k + 1 < sides; ++k) triangle(from, from + k, from + k + 1, n);
        }
    }

private:
    void add(const glm::vec3& position, const glm::vec3& normal, const float u, const float v) {
        formats::ShapeMeshVertex vertex;
        for (int c = 0; c < 3; ++c) {
            vertex.position[c] = position[c];
            vertex.normal[c] = normal[c];
        }
        vertex.uv[0] = u;
        vertex.uv[1] = v;
        vertex.colour1 = 0xFFFFFFFFu;
        vertex.colour2 = 0xFF000000u;
        model_.vertices.push_back(vertex);
    }
    [[nodiscard]] glm::vec3 at(const std::uint32_t vertex) const {
        const auto& p = model_.vertices[vertex].position;
        return {p[0], p[1], p[2]};
    }
    // Clockwise seen from outside, as MSTS stores them.
    void triangle(const std::uint32_t a, const std::uint32_t b, const std::uint32_t c, const glm::vec3& out) {
        if (glm::dot(glm::cross(at(b) - at(a), at(c) - at(a)), out) < 0.0f) model_.indices.insert(model_.indices.end(), {a, c, b});
        else model_.indices.insert(model_.indices.end(), {a, b, c});
    }
    void quad(const std::uint32_t a, const std::uint32_t b, const std::uint32_t c, const std::uint32_t d) {
        const auto normal = [&](const std::uint32_t vertex) {
            const auto& n = model_.vertices[vertex].normal;
            return glm::vec3{n[0], n[1], n[2]};
        };
        const auto out = normal(a) + normal(b);
        triangle(a, b, c, out);
        triangle(a, c, d, out);
    }
    formats::ShapeModel& model_;
};

// An insulator's rod with its sheds: rings in and out, some 5 cm apart.
void add_sheds(TubeBuilder& out, const std::vector<glm::vec3>& points, const float radius) {
    const auto whole = points.back() - points.front();
    const auto count = std::clamp(static_cast<int>(std::lround(glm::length(whole) / 0.05f)), 2, 24);
    std::vector<glm::vec3> at;
    std::vector<float> radii;
    for (int i = 0; i <= count * 2; ++i) {
        at.push_back(points.front() + whole * (static_cast<float>(i) / static_cast<float>(count * 2)));
        radii.push_back(i % 2 == 0 ? radius * 0.55f : radius);
    }
    out.tube(at, radii, 6, Stuff::insulator, false);
}

formats::AceRgbaImage strips_image() {
    formats::AceRgbaImage image;
    image.width = strip * strips;
    image.height = strip;
    image.pixels.resize(static_cast<std::size_t>(image.width) * image.height * 4);
    for (std::uint32_t y = 0; y < image.height; ++y)
        for (std::uint32_t x = 0; x < image.width; ++x) {
            const auto at = (static_cast<std::size_t>(y) * image.width + x) * 4;
            for (std::size_t c = 0; c < 3; ++c) image.pixels[at + c] = strip_colours[x / strip][c];
            image.pixels[at + 3] = 255;
        }
    return image;
}

// Spun concrete: grey, a fine grain, faint streaks down its length. It
// repeats without a seam.
formats::AceRgbaImage concrete_image() {
    constexpr std::uint32_t size = 128;
    formats::AceRgbaImage image;
    image.width = image.height = size;
    image.pixels.resize(static_cast<std::size_t>(size) * size * 4);
    std::uint32_t seed = 0x2545F491u;
    const auto random = [&seed] {
        seed ^= seed << 13;
        seed ^= seed >> 17;
        seed ^= seed << 5;
        return static_cast<float>(seed & 0xFFFFu) / 65535.0f - 0.5f;
    };
    std::array<float, size> streak{};
    for (auto& s : streak) s = random();
    std::array<float, size> smooth{};
    for (std::uint32_t x = 0; x < size; ++x)
        for (std::uint32_t k = 0; k < 9; ++k) smooth[x] += streak[(x + size + k - 4) % size] / 9.0f;
    for (std::uint32_t y = 0; y < size; ++y)
        for (std::uint32_t x = 0; x < size; ++x) {
            const float shade = 1.0f + 0.35f * smooth[x] + 0.10f * random();
            const auto at = (static_cast<std::size_t>(y) * size + x) * 4;
            const std::array base{166.0f, 163.0f, 155.0f};
            for (std::size_t c = 0; c < 3; ++c) image.pixels[at + c] = static_cast<std::uint8_t>(std::clamp(base[c] * shade, 0.0f, 255.0f));
            image.pixels[at + 3] = 255;
        }
    return image;
}

} // namespace

CatenaryModel build_catenary_model(const formats::CatenaryShape& shape) {
    CatenaryModel result;
    auto& model = result.model;
    formats::ShapeMatrix identity;
    identity.values[0] = identity.values[4] = identity.values[8] = 1.0f;
    identity.name = "CATENARY";
    model.matrices.push_back(identity);
    model.hierarchy.push_back(-1);
    model.images = {"openrts-catenary-metal", "openrts-catenary-concrete"};
    model.filter_names.emplace_back("MipLinear");
    model.textures.push_back({.image_index = 0, .filter_mode_index = 0, .mipmap_lod_bias = 0.0f});
    model.textures.push_back({.image_index = 1, .filter_mode_index = 0, .mipmap_lod_bias = 0.0f});
    model.shader_names.emplace_back("TexDiff");
    model.vertex_states.push_back({.flags = 0, .matrix_index = 0, .light_material_index = -5}); // plain
    model.vertex_states.push_back({.flags = 0, .matrix_index = 0, .light_material_index = -7}); // glossy: the porcelain
    // CatenaryMaterial's order.
    for (const auto& [texture, state] : {std::pair{0u, 0}, std::pair{0u, 1}, std::pair{1u, 0}})
        model.primitive_states.push_back({.flags = 0,
                                          .texture_index = texture,
                                          .texture_count = 1,
                                          .shader_index = 0,
                                          .vertex_state_index = state,
                                          .alpha_test_mode = 0,
                                          .z_buffer_mode = 1});

    TubeBuilder out(model);
    const auto points_of = [&](const formats::CatenaryBar& bar) {
        std::vector<glm::vec3> points;
        for (std::uint32_t i = bar.first; i < bar.first + bar.count && i < shape.points.size(); ++i)
            points.push_back({shape.points[i][0], shape.points[i][1], shape.points[i][2]});
        return points;
    };
    const auto draw = [&](const int level, const CatenaryMaterial material, const auto& add) {
        const auto first = static_cast<std::uint32_t>(model.indices.size());
        for (const auto& bar : shape.bars) {
            const auto points = points_of(bar);
            if (points.size() >= 2) add(bar, points);
        }
        const auto count = static_cast<std::uint32_t>(model.indices.size()) - first;
        if (count == 0) return;
        model.draws.push_back({.first_index = first,
                               .index_count = count,
                               .primitive_state_index = static_cast<std::uint32_t>(material),
                               .matrix_index = 0,
                               .level = static_cast<std::uint8_t>(level)});
    };
    const auto radii = [](const formats::CatenaryBar& bar, const std::size_t count) {
        std::vector<float> all(count);
        for (std::size_t i = 0; i < count; ++i) all[i] = bar.radius_from + (bar.radius_to - bar.radius_from) * static_cast<float>(i) / static_cast<float>(count - 1);
        return all;
    };
    const auto wire = [](const Stuff s) { return s == Stuff::contact || s == Stuff::messenger || s == Stuff::dropper; };
    for (const int level : {0, 1}) {
        draw(level, CatenaryMaterial::metal, [&](const auto& bar, const auto& points) {
            if (bar.stuff == Stuff::steel) out.tube(points, radii(bar, points.size()), level == 0 ? 6 : 3, bar.stuff, level == 0);
            else if (wire(bar.stuff) && (level == 0 || bar.stuff != Stuff::dropper)) out.tube(points, radii(bar, points.size()), 3, bar.stuff, false);
            // Far off the sheds are not seen: a rod with the tubes.
            else if (bar.stuff == Stuff::insulator && level == 1) out.tube(points, std::vector<float>(points.size(), 0.045f), 3, bar.stuff, false);
        });
        if (level == 0)
            draw(level, CatenaryMaterial::insulator, [&](const auto& bar, const auto& points) {
                if (bar.stuff == Stuff::insulator) add_sheds(out, points, bar.radius_from);
            });
        draw(level, CatenaryMaterial::concrete, [&](const auto& bar, const auto& points) {
            if (bar.stuff == Stuff::concrete) out.tube(points, radii(bar, points.size()), level == 0 ? 12 : 6, bar.stuff, level == 0);
        });
    }
    draw(2, CatenaryMaterial::concrete, [&](const auto& bar, const auto& points) {
        if (bar.stuff == Stuff::concrete) out.tube(points, radii(bar, points.size()), 4, bar.stuff, false);
    });
    if (model.draws.empty()) {
        result.error = "a contact line with nothing in it";
        return result;
    }
    model.level_distances = {near_level, middle_level, far_level};
    result.images = {strips_image(), concrete_image()};
    return result;
}

} // namespace openrts::renderer
