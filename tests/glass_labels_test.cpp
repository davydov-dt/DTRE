// Raindrops and snow on a cab's glass, not on labels laid over its walls
// (renderer::lies_on_surface, formats::shows_through): which triangles of a
// large translucent primitive vote on whether it lies on an opaque surface.

#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

#include <glm/vec3.hpp>

#include <openrts/formats/material.hpp>
#include <openrts/renderer/model_renderer.hpp>

namespace {

using openrts::renderer::LabelTriangle;

int failures = 0;

void check(const bool condition, const std::string& what) {
    if (!condition) {
        ++failures;
        std::cout << "FAIL: " << what << '\n';
    }
}

// A rectangle from `corner` along `across` and `up`: two triangles.
void quad(std::vector<LabelTriangle>& out, const glm::vec3& corner, const glm::vec3& across, const glm::vec3& up, const bool clear) {
    out.push_back({corner, corner + across, corner + across + up, clear});
    out.push_back({corner, corner + across + up, corner + up, clear});
}

void quad(std::vector<glm::vec3>& out, const glm::vec3& corner, const glm::vec3& across, const glm::vec3& up) {
    for (const auto& p : {corner, corner + across, corner + across + up, corner, corner + across + up, corner + up}) out.push_back(p);
}

// A small box (a tag on a stand) of six upright sides, opaque in its
// texture, standing free 0.3 m off the wall: none of its sides meets it.
void box(std::vector<LabelTriangle>& out, const glm::vec3& at) {
    const glm::vec3 x{0.03f, 0.0f, 0.0f}, y{0.0f, 0.02f, 0.0f}, z{0.0f, 0.0f, 0.03f};
    quad(out, at, x, y, false);
    quad(out, at + z, x, y, false);
    quad(out, at, z, y, false);
}

} // namespace

int main() {
    using openrts::formats::cutoff_byte;
    using openrts::formats::shows_through;
    using openrts::renderer::lies_on_surface;
    using openrts::renderer::rain_glass_opaque_alpha;
    const std::uint8_t opaque = cutoff_byte(rain_glass_opaque_alpha);
    check(opaque == 229, "opaque from 230 (rain_on_glass: none over 0.9)");

    // shows_through: a 4 x 4 image, its left half clear (a label's
    // background), its right half opaque (its letters).
    {
        std::vector<std::uint8_t> rgba(4 * 4 * 4, 255);
        for (int y = 0; y < 4; ++y)
            for (int x = 0; x < 2; ++x) rgba[(y * 4 + x) * 4 + 3] = 0;
        const std::vector<float> left{0.05f, 0.05f, 0.45f, 0.05f, 0.05f, 0.95f};
        const std::vector<float> right{0.55f, 0.05f, 0.95f, 0.05f, 0.55f, 0.95f};
        const std::vector<float> both{0.05f, 0.05f, 0.95f, 0.05f, 0.05f, 0.95f};
        check(shows_through(left, 4, 4, rgba, opaque), "a label's clear background shows through");
        check(!shows_through(right, 4, 4, rgba, opaque), "its letters do not");
        check(shows_through(both, 4, 4, rgba, opaque), "a triangle over both shows through");
        // Wrapped as the sampler repeats it: the right half's u plus one.
        const std::vector<float> wrapped{1.55f, 0.05f, 1.95f, 0.05f, 1.55f, 0.95f};
        check(!shows_through(wrapped, 4, 4, rgba, opaque), "the UVs wrapped");
        // Glass: an alpha of 0.5 all over; 229 still shows through, 230 not.
        std::vector<std::uint8_t> glass(4 * 4 * 4, 128);
        check(shows_through(both, 4, 4, glass, opaque), "glass shows through");
        std::vector<std::uint8_t> nearly(4 * 4 * 4, 229);
        check(shows_through(both, 4, 4, nearly, opaque), "an alpha of 229 shows through");
        std::vector<std::uint8_t> solid(4 * 4 * 4, 230);
        check(!shows_through(both, 4, 4, solid, opaque), "an alpha of 230 is drawn opaque");
        check(shows_through(both, 0, 0, {}, opaque), "without a texture: as it may");
        check(shows_through(std::vector<float>{0.1f, 0.1f}, 4, 4, rgba, opaque), "without a triangle: as it may");
    }

    // A cab's back wall (the plane z = 0, facing +z), opaque.
    std::vector<glm::vec3> wall;
    quad(wall, {-1.0f, 0.0f, 0.0f}, {2.0f, 0.0f, 0.0f}, {0.0f, 2.0f, 0.0f});

    // The ЧМЭ3's lettering (testers 2026-12-12): a plate and two panels
    // 1 cm off the wall, clear but for their letters, and in the same
    // primitive small boxes opaque in its texture standing free. By all of
    // its triangles 6 of 18 lie on the wall: it was taken for glass and
    // gathered snow. Only the plates take part: they lie on the wall.
    {
        std::vector<LabelTriangle> lettering;
        quad(lettering, {-0.3f, 0.6f, 0.01f}, {0.5f, 0.0f, 0.0f}, {0.0f, 0.4f, 0.0f}, true);
        quad(lettering, {-0.6f, 1.6f, 0.01f}, {0.4f, 0.0f, 0.0f}, {0.0f, 0.2f, 0.0f}, true);
        quad(lettering, {0.1f, 1.6f, 0.01f}, {0.4f, 0.0f, 0.0f}, {0.0f, 0.2f, 0.0f}, true);
        box(lettering, {0.6f, 1.0f, 0.3f});
        box(lettering, {0.7f, 1.0f, 0.3f});
        check(lies_on_surface(lettering, wall), "lettering on a wall, small opaque boxes in its primitive: a label");
        // The same with the boxes' texture not known: all of them vote, as before.
        for (auto& t : lettering) t.shows_through = true;
        check(!lies_on_surface(lettering, wall), "all of them voting: the boxes' sides outvote it");
    }

    // A door's window (the ЭР2's vestibule doors): a pane in an opening of
    // the wall, nothing behind it, in one primitive with a cover opaque in
    // its texture laid over the door's panel. The cover's triangles lie on
    // the wall, the pane's do not: glass, its drops on it.
    {
        std::vector<glm::vec3> door;
        quad(door, {-1.0f, 0.0f, 0.0f}, {2.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}); // below the opening
        std::vector<LabelTriangle> pane;
        quad(pane, {-0.4f, 1.1f, 0.0f}, {0.8f, 0.0f, 0.0f}, {0.0f, 0.6f, 0.0f}, true);
        for (int k = 0; k < 4; ++k)
            quad(pane, {-1.0f + 0.5f * static_cast<float>(k), 0.1f, 0.01f}, {0.4f, 0.0f, 0.0f}, {0.0f, 0.8f, 0.0f}, false);
        check(!lies_on_surface(pane, door), "a door's pane with an opaque cover in its primitive: glass");
    }

    // A window alone: glass, nothing within 3 cm of it.
    {
        std::vector<LabelTriangle> window;
        quad(window, {-0.5f, 0.5f, 0.2f}, {1.0f, 0.0f, 0.0f}, {0.0f, 0.8f, 0.0f}, true);
        check(!lies_on_surface(window, wall), "a window 20 cm off the wall: glass");
    }

    // A desk (as the ЭП20's): its top facing up, clear in places with
    // nothing under it within 3 cm, takes no drops (rain_on_glass: a roof
    // light) and does not vote; its upright panel's labels lie on the desk's
    // front. A label.
    {
        std::vector<glm::vec3> front;
        quad(front, {-0.5f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, {0.0f, 0.4f, 0.0f});
        std::vector<LabelTriangle> desk;
        for (int k = 0; k < 4; ++k)
            quad(desk, {-0.5f + 0.25f * static_cast<float>(k), 0.5f, 0.1f}, {0.2f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.3f}, true);
        quad(desk, {-0.4f, 0.1f, 0.01f}, {0.3f, 0.0f, 0.0f}, {0.0f, 0.2f, 0.0f}, true);
        check(lies_on_surface(desk, front), "the desk's top does not vote, its panel's labels do: a label");
    }

    // Nothing to meet: no label.
    {
        std::vector<LabelTriangle> plate;
        quad(plate, {-0.3f, 0.6f, 0.01f}, {0.5f, 0.0f, 0.0f}, {0.0f, 0.4f, 0.0f}, true);
        check(!lies_on_surface(plate, {}), "no opaque triangles: not a label");
        check(!lies_on_surface({}, wall), "no triangles: not a label");
    }

    std::cout << (failures ? "FAILED" : "passed") << '\n';
    return failures ? 1 : 0;
}
