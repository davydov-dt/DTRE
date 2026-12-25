// Thin wires found when a model is made (renderer/thin_wires.hpp): a long
// thin prism and a flat strip are wires, each vertex keeping its way out from
// the axis and the ring's radius; a pole's narrow bevel beside its broad
// faces is not; a draw whose light material reads the vertices' colours (or
// shares its vertices with one) keeps its colours.
#include <cmath>
#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

#include <openrts/renderer/thin_wires.hpp>

namespace {

using namespace openrts;

int failures = 0;

void check(const bool condition, const std::string& what) {
    if (!condition) {
        std::cerr << "FAIL: " << what << '\n';
        ++failures;
    }
}

std::uint32_t add_vertex(assets::Model& model, const float x, const float y, const float z) {
    assets::Vertex v{};
    v.position[0] = x;
    v.position[1] = y;
    v.position[2] = z;
    v.colour1 = 0xFF808080u;
    v.colour2 = 0xFF000000u;
    model.vertices.push_back(v);
    return static_cast<std::uint32_t>(model.vertices.size() - 1);
}

void add_quad(assets::Model& model, const std::uint32_t a, const std::uint32_t b, const std::uint32_t c, const std::uint32_t d) {
    model.indices.insert(model.indices.end(), {a, b, c, a, c, d});
}

std::uint32_t add_material(assets::Model& model, const std::int32_t light_material) {
    assets::Material m;
    m.vertex_state = true;
    m.light_material = light_material;
    model.materials.push_back(m);
    return static_cast<std::uint32_t>(model.materials.size() - 1);
}

void add_draw(assets::Model& model, const std::uint32_t first, const std::uint32_t material) {
    model.draws.push_back({.first_index = first,
                           .index_count = static_cast<std::uint32_t>(model.indices.size()) - first,
                           .material = material,
                           .node = 0,
                           .level = 0});
}

// A triangular prism along z, radius r about (x, y), `segments` pieces of
// `length` m, its own vertices per side (flat shaded, as shapes have them).
void add_prism(assets::Model& model, const float x, const float y, const float r, const int segments, const float length) {
    const float pi = 3.14159265f;
    for (int s = 0; s < segments; ++s) {
        const float z0 = static_cast<float>(s) * length, z1 = z0 + length;
        for (int side = 0; side < 3; ++side) {
            const float a0 = 2.0f * pi * static_cast<float>(side) / 3.0f, a1 = 2.0f * pi * static_cast<float>(side + 1) / 3.0f;
            const auto p0 = add_vertex(model, x + r * std::cos(a0), y + r * std::sin(a0), z0);
            const auto p1 = add_vertex(model, x + r * std::cos(a1), y + r * std::sin(a1), z0);
            const auto p2 = add_vertex(model, x + r * std::cos(a1), y + r * std::sin(a1), z1);
            const auto p3 = add_vertex(model, x + r * std::cos(a0), y + r * std::sin(a0), z1);
            add_quad(model, p0, p1, p2, p3);
        }
    }
}

} // namespace

int main() {
    // The colours' packing and the least half width.
    {
        const auto packed = renderer::pack_thin_wire({0.006f, -0.003f, 0.0005f}, 0.0067f);
        const auto back = renderer::unpack_thin_wire(packed);
        check(std::abs(back[0] - 0.006f) < 1e-5f && std::abs(back[1] + 0.003f) < 1e-5f && std::abs(back[2] - 0.0005f) < 1e-6f
                  && std::abs(back[3] - 0.0067f) < 1e-5f,
              "a wire's way out and radius back from the half floats");
        // A 60 degree view (projection [1][1] = 1 / tan 30), 1080 lines: a
        // pixel is 1.07 mm a metre, half of it 0.53 mm.
        const float half = renderer::thin_wire_half_width(1.0f / std::tan(0.5236f), 1080.0f);
        check(std::abs(half - 0.000535f) < 0.00001f, "half a pixel a metre at 1080 lines (" + std::to_string(half) + ")");
        check(renderer::thin_wire_half_width(1.7f, 0.0f) == 0.0f, "no frame: off");
    }

    // A wire (a prism of 6 mm radius, 4 x 5 m), a strip (20 mm wide, 2 m
    // long), and a pole: a 0.2 m box whose edges are bevelled 7 mm wide.
    {
        assets::Model model;
        const auto plain = add_material(model, -5);
        add_prism(model, 0.0f, 6.0f, 0.006f, 4, 5.0f);
        add_draw(model, 0, plain);
        const auto wire_vertices = static_cast<std::uint32_t>(model.vertices.size());

        const auto strip_first = static_cast<std::uint32_t>(model.indices.size());
        {
            const auto a = add_vertex(model, 1.0f, 5.0f, 0.0f);
            const auto b = add_vertex(model, 1.02f, 5.0f, 0.0f);
            const auto c = add_vertex(model, 1.02f, 7.0f, 0.0f);
            const auto d = add_vertex(model, 1.0f, 7.0f, 0.0f);
            add_quad(model, a, b, c, d);
        }
        add_draw(model, strip_first, plain);
        const auto strip_end = static_cast<std::uint32_t>(model.vertices.size());

        const auto pole_first = static_cast<std::uint32_t>(model.indices.size());
        {
            // A broad face (0.2 m) and the bevel (7 mm) beside it, sharing an edge.
            const auto a = add_vertex(model, 5.0f, 0.0f, 0.0f);
            const auto b = add_vertex(model, 5.2f, 0.0f, 0.0f);
            const auto c = add_vertex(model, 5.2f, 9.0f, 0.0f);
            const auto d = add_vertex(model, 5.0f, 9.0f, 0.0f);
            add_quad(model, a, b, c, d);
            const auto e = add_vertex(model, 5.205f, 0.0f, 0.005f);
            const auto f = add_vertex(model, 5.205f, 9.0f, 0.005f);
            add_quad(model, b, e, f, c);
        }
        add_draw(model, pole_first, plain);

        const auto wires = renderer::find_thin_wires(model);
        check(wires.any(), "wires found");
        check(wires.draws.size() == 3 && wires.draws[0] == 1 && wires.draws[1] == 1, "the prism's and the strip's draws carry them");
        check(wires.draws.size() == 3 && wires.draws[2] == 0, "the pole's draw does not");
        check(wires.rings == 5 + 2, "five rings along the prism, two across the strip (" + std::to_string(wires.rings) + ")");
        bool all = true, radii = true;
        for (std::uint32_t v = 0; v < wire_vertices; ++v) {
            if (!wires.replaced[v]) {
                all = false;
                continue;
            }
            const auto w = renderer::unpack_thin_wire(wires.colours[v]);
            const float out = std::sqrt(w[0] * w[0] + w[1] * w[1] + w[2] * w[2]);
            if (std::abs(w[3] - 0.006f) > 1e-4f || std::abs(out - 0.006f) > 1e-4f || std::abs(w[2]) > 1e-4f) radii = false;
        }
        check(all, "every prism vertex replaced");
        check(radii, "each prism vertex 6 mm out from the axis, across it");
        {
            const auto w = renderer::unpack_thin_wire(wires.colours[wire_vertices]);
            check(std::abs(w[3] - 0.01f) < 1e-4f && std::abs(w[0] + 0.01f) < 1e-4f && std::abs(w[1]) < 1e-5f,
                  "the strip's first vertex 10 mm out across it");
        }
        bool pole_kept = true;
        for (auto v = strip_end; v < model.vertices.size(); ++v)
            if (v < wires.replaced.size() && wires.replaced[v]) pole_kept = false;
        check(pole_kept, "the pole's vertices keep their colours");
    }

    // A wire drawn HalfBright (its colours its light) keeps them; so does one
    // sharing its vertices with such a draw.
    {
        assets::Model model;
        const auto half_bright = add_material(model, -11);
        const auto plain = add_material(model, -5);
        add_prism(model, 0.0f, 6.0f, 0.006f, 2, 5.0f);
        add_draw(model, 0, half_bright);
        const auto shared_first = static_cast<std::uint32_t>(model.indices.size());
        model.indices.insert(model.indices.end(), model.indices.begin(), model.indices.begin() + shared_first);
        add_draw(model, shared_first, plain);
        const auto wires = renderer::find_thin_wires(model);
        check(!wires.any() && wires.draws[0] == 0 && wires.draws[1] == 0, "colours that are light stay");
    }

    // A thick bar (0.2 m) is no wire.
    {
        assets::Model model;
        const auto plain = add_material(model, -5);
        add_prism(model, 0.0f, 0.0f, 0.1f, 3, 5.0f);
        add_draw(model, 0, plain);
        check(!renderer::find_thin_wires(model).any(), "a 0.2 m bar is no wire");
    }

    if (failures == 0) std::cout << "thin wires: ok\n";
    return failures == 0 ? 0 : 1;
}
