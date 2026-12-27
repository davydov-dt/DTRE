// The map editor's pictures of a material (assets/material_preview.hpp,
// docs/editor.md 3.1, "Materials of their own"), made on the processor: the
// ball in its studio, the part of a model a ray meets first, that part with
// the material on it over the game's picture.

#include <openrts/assets/material_preview.hpp>
#include <openrts/assets/model_import.hpp>
#include <openrts/formats/material.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

using namespace openrts;

namespace {

int failures = 0;

void check(const bool condition, const std::string& message) {
    if (condition) return;
    ++failures;
    std::cerr << "FAIL: " << message << "\n";
}

using Pixels = std::vector<std::uint8_t>;
using Colour = std::array<int, 4>;

Colour at(const Pixels& pixels, const std::uint32_t width, const std::uint32_t x, const std::uint32_t y) {
    const auto* p = pixels.data() + (std::size_t{y} * width + x) * 4;
    return {p[0], p[1], p[2], p[3]};
}

// The mean colour of what is covered, and its brightest pixel.
struct Look {
    std::array<double, 3> mean{};
    int brightest = 0;
    std::size_t covered = 0;
};
Look look_of(const Pixels& pixels) {
    Look out;
    for (std::size_t i = 0; i + 3 < pixels.size(); i += 4) {
        if (pixels[i + 3] == 0) continue;
        ++out.covered;
        for (std::size_t k = 0; k < 3; ++k) out.mean[k] += pixels[i + k];
        out.brightest = (std::max)(out.brightest, (std::min)({int{pixels[i]}, int{pixels[i + 1]}, int{pixels[i + 2]}}));
    }
    for (auto& m : out.mean) m /= static_cast<double>((std::max)(out.covered, std::size_t{1}));
    return out;
}

double difference(const Pixels& a, const Pixels& b) {
    if (a.size() != b.size() || a.empty()) return 1e9;
    double sum = 0.0;
    for (std::size_t i = 0; i < a.size(); ++i) sum += std::abs(int{a[i]} - int{b[i]});
    return sum / static_cast<double>(a.size());
}

// A map of one colour, its left half another.
assets::PreviewMap halves(const std::array<std::uint8_t, 4>& left, const std::array<std::uint8_t, 4>& right) {
    Pixels pixels;
    for (int y = 0; y < 8; ++y)
        for (int x = 0; x < 8; ++x)
            for (const auto c : x < 4 ? left : right) pixels.push_back(c);
    return assets::preview_map(8, 8, pixels);
}

formats::MaterialPatch plain(const std::array<float, 4>& colour, const float roughness, const float metallic) {
    formats::MaterialPatch patch;
    patch.base_color = formats::MaterialMap{}; // the colour alone
    patch.base_color_factor = colour;
    patch.roughness = roughness;
    patch.metallic = metallic;
    return patch;
}

Pixels ball(const formats::MaterialPatch& patch, const assets::PreviewMap& map = {}, const std::uint32_t size = 64) {
    return assets::material_ball(assets::preview_material(patch, [&](const formats::MaterialMap&) { return map; }), size);
}

void map_checks() {
    check(!assets::preview_map(4, 4, Pixels(63)), "a map with too few pixels is none");
    check(!assets::preview_map(0, 4, {}), "a map of no width is none");
    Pixels big(std::size_t{1000} * 30 * 4, 200);
    const auto small = assets::preview_map(1000, 30, big, 256);
    check(small && small.width == 250 && small.height == 7, "a big map made smaller by halves: " + std::to_string(small.width) + " x " + std::to_string(small.height));
    check(small && std::all_of(small.pixels->begin(), small.pixels->end(), [](const auto c) { return c == 200; }), "of the same colour");
}

void ball_checks() {
    const auto red = ball(plain({0.42f, 0.035f, 0.03f, 1.0f}, 0.32f, 0.0f));
    check(red.size() == std::size_t{64} * 64 * 4, "the ball's size");
    check(at(red, 64, 0, 0)[3] == 0 && at(red, 64, 63, 63)[3] == 0, "nothing in the corners");
    const auto middle = at(red, 64, 32, 32);
    check(middle[3] == 255 && middle[0] > 2 * middle[1], "red paint is red: " + std::to_string(middle[0]) + ", " + std::to_string(middle[1]));
    const auto covered = static_cast<double>(look_of(red).covered);
    check(covered > 64.0 * 64.0 * 0.62 && covered < 64.0 * 64.0 * 0.78, "a disc: " + std::to_string(covered));
    check(assets::material_ball({}, 0).empty(), "a ball of no size");

    const auto chrome = look_of(ball(plain({0.74f, 0.76f, 0.78f, 1.0f}, 0.06f, 1.0f)));
    const auto rubber = look_of(ball(plain({0.018f, 0.018f, 0.019f, 1.0f}, 0.82f, 0.0f)));
    check(chrome.brightest > 235, "chrome shines: " + std::to_string(chrome.brightest));
    check(rubber.brightest + 60 < chrome.brightest && rubber.mean[1] + 40.0 < chrome.mean[1], "rubber does not: " + std::to_string(rubber.brightest));
    // Lit from the left and above, dark below.
    const auto white = ball(plain({0.8f, 0.8f, 0.8f, 1.0f}, 1.0f, 0.0f));
    check(at(white, 64, 32, 10)[1] > at(white, 64, 32, 54)[1] + 30, "bright above, dark below");
    check(at(white, 64, 14, 26)[1] > at(white, 64, 50, 40)[1], "brighter on the light's side");

    // Without a picture of its own it is drawn as the part's: grey here.
    formats::MaterialPatch bare;
    bare.roughness = 0.5f;
    const auto grey = at(ball(bare), 64, 32, 32);
    check(std::abs(grey[0] - grey[1]) < 12 && std::abs(grey[1] - grey[2]) < 16, "no picture: grey");

    // A picture round it: its left half red, its right half blue.
    auto pictured = plain({1.0f, 1.0f, 1.0f, 1.0f}, 0.9f, 0.0f);
    pictured.base_color = formats::MaterialMap{.path = "halves.png"};
    const auto two = ball(pictured, halves({220, 20, 20, 255}, {20, 20, 220, 255}));
    const auto left = at(two, 64, 16, 32), right = at(two, 64, 48, 32);
    check(left[0] > left[2] + 60 && right[2] > right[0] + 60, "a picture lies round the ball, its left on the left");
    // Cut out by its alpha.
    pictured.alpha_mode = formats::AlphaMode::mask;
    const auto cut = ball(pictured, halves({220, 20, 20, 0}, {20, 20, 220, 255}));
    check(at(cut, 64, 16, 32)[3] == 0 && at(cut, 64, 48, 32)[3] == 255, "cut out where its picture is clear");
    // Glass: seen through, its light still there.
    auto glass = plain({0.55f, 0.68f, 0.72f, 0.28f}, 0.05f, 0.0f);
    glass.alpha_mode = formats::AlphaMode::blend;
    const auto clear = ball(glass);
    const auto through = at(clear, 64, 36, 40);
    int most = 0;
    for (std::size_t i = 3; i < clear.size(); i += 4) most = (std::max)(most, int{clear[i]});
    check(through[3] > 40 && through[3] < 130 && most > through[3] + 60, "glass is seen through, its highlight far less: " + std::to_string(through[3]) + ", " + std::to_string(most));

    // The relief: a flat map changes nothing, a tilted one turns the light;
    // its green the other way for DirectX.
    auto relief = plain({0.5f, 0.5f, 0.5f, 1.0f}, 0.4f, 0.0f);
    const auto smooth = ball(relief);
    relief.normal = formats::MaterialMap{.path = "normal.png"};
    check(difference(smooth, ball(relief, halves({128, 128, 255, 255}, {128, 128, 255, 255}))) < 1.0, "a flat relief: as without it");
    const auto tilted = halves({128, 210, 210, 255}, {128, 210, 210, 255});
    const auto up = ball(relief, tilted);
    relief.normal_y = formats::NormalY::down;
    const auto down = ball(relief, tilted);
    check(difference(smooth, up) > 2.0 && difference(up, down) > 4.0, "a tilted one: another light, and another with its green down");

    // A map that does not read: as without it.
    auto lost = plain({0.42f, 0.035f, 0.03f, 1.0f}, 0.32f, 0.0f);
    lost.normal = formats::MaterialMap{.path = "nowhere.png"};
    check(difference(red, ball(lost)) == 0.0, "a map that is not there: as without it");

    // Lit from inside.
    auto lamp = plain({0.0f, 0.0f, 0.0f, 1.0f}, 1.0f, 0.0f);
    const auto dark = at(ball(lamp), 64, 32, 50);
    lamp.emissive_factor = std::array<float, 3>{1.0f, 0.86f, 0.66f};
    lamp.emissive_strength = 4.0f;
    const auto lit = at(ball(lamp), 64, 32, 50);
    check(lit[0] > dark[0] + 120 && lit[0] >= lit[2], "a lamp glows with its own colour");
}

// Two walls, one behind the other: a small one at the origin's plane and a
// wide one three metres behind it (north).
assets::Model walls() {
    const std::string mtl = "newmtl near\nKd 0.8 0.1 0.1\nnewmtl far\nKd 0.1 0.8 0.1\n";
    const std::string obj = "mtllib walls.mtl\n"
                            "v -1 0 0\nv 1 0 0\nv 1 2 0\nv -1 2 0\n"
                            "v -3 0 -3\nv 3 0 -3\nv 3 2 -3\nv -3 2 -3\n"
                            "vt 0 0\nvt 1 0\nvt 1 1\nvt 0 1\n"
                            "usemtl near\nf 1/1 2/2 3/3 4/4\nusemtl far\nf 5/1 6/2 7/3 8/4\n";
    auto made = assets::import_obj(obj, "walls.obj", [&](const std::string_view name) { return name == "walls.mtl" ? std::optional(mtl) : std::nullopt; },
                                   {.unit = 1.0f, .up = assets::UpAxis::y});
    check(made.ok(), "the walls: " + made.model.error);
    return std::move(made.model);
}

void part_checks() {
    const auto model = walls();
    // The eye five metres in front (south), looking north.
    const auto near_part = assets::part_under(model, {0.0f, 1.0f, -5.0f}, {0.0f, 0.0f, 1.0f});
    const auto far_part = assets::part_under(model, {0.0f, 1.0f, -5.0f}, {2.5f, 0.0f, 8.0f});
    check(near_part && far_part && near_part != far_part, "the near wall, and the far one beside it");
    check(assets::part_under(model, {0.0f, 1.0f, 5.0f}, {0.0f, 0.0f, -1.0f}) == far_part, "from behind: the far one");
    check(!assets::part_under(model, {0.0f, 1.0f, -5.0f}, {0.0f, 1.0f, 0.0f}), "past them: none");
    check(!assets::part_under(model, {0.0f, 1.0f, -5.0f}, {0.0f, 0.0f, 0.0f}), "no direction: none");
    check(!assets::part_under({}, {}, {0.0f, 0.0f, 1.0f}), "an empty model: none");
    if (!near_part || !far_part) return;

    // The picture of that eye: 200 x 100, a point w = z + 5 away.
    assets::PartView view{.eye = {0.0f, 1.0f, -5.0f}, .width = 200, .height = 100};
    view.clip = {1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, -1.0f, 0.0f, 5.0f};
    view.studio = {1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, -1.0f};
    const auto red = assets::preview_material(plain({0.6f, 0.02f, 0.02f, 1.0f}, 0.6f, 0.0f), {});
    const std::array<std::uint8_t, 3> yellow{250, 200, 10};
    const auto seen = assets::part_picture(model, std::array{*near_part}, red, {}, view, yellow);
    // Its 40 x 20 pixels and two round them (one more where a corner is a hair past a pixel's side).
    const auto about = [](const std::uint32_t got, const std::uint32_t meant) { return got == meant || got == meant + 1; };
    check(seen.x == 78 && seen.y == 38 && about(seen.width, 44) && about(seen.height, 24),
          "the near wall's place with its outline: " + std::to_string(seen.x) + ", " + std::to_string(seen.y) + ", " + std::to_string(seen.width) + " x "
              + std::to_string(seen.height));
    if (seen.width >= 44 && seen.height >= 24) {
        const auto inside = at(seen.pixels, seen.width, 22, 12);
        check(inside[3] == 255 && inside[0] > 2 * inside[1], "it is red");
        const auto edge = at(seen.pixels, seen.width, 1, 12);
        check(edge[0] == 250 && edge[1] == 200 && edge[2] == 10 && edge[3] > 200, "the outline round it");
        check(at(seen.pixels, seen.width, 0, 0)[3] < 30, "clear farther off");
    }
    // The far one: where the near one stands before it, nothing.
    const auto behind = assets::part_picture(model, std::array{*far_part}, red, {}, view, yellow);
    check(behind.width > seen.width && behind.x < seen.x, "the far wall is wider");
    if (behind.width > 60) {
        const auto cx = 100 - behind.x, cy = 50 - behind.y;
        check(at(behind.pixels, behind.width, cx, cy)[3] == 0, "hidden where the near one is before it");
        check(at(behind.pixels, behind.width, 130 - behind.x, cy)[3] == 255, "seen beside it");
    }
    // Both; a material without a picture shows each part's own.
    const auto keeps = assets::preview_material([] {
        formats::MaterialPatch patch;
        patch.roughness = 0.9f;
        return patch;
    }(), {});
    std::vector<assets::PreviewMap> own(model.materials.size());
    own[*near_part] = halves({20, 200, 20, 255}, {20, 200, 20, 255});
    own[*far_part] = halves({20, 20, 220, 255}, {20, 20, 220, 255});
    const auto both = assets::part_picture(model, std::array{*near_part, *far_part}, keeps, own, view, yellow);
    if (both.width > 60) {
        const auto near_pixel = at(both.pixels, both.width, 100 - both.x, 50 - both.y), far_pixel = at(both.pixels, both.width, 130 - both.x, 50 - both.y);
        check(near_pixel[1] > near_pixel[2] + 40 && far_pixel[2] > far_pixel[1] + 40, "each with its own picture");
    } else {
        check(false, "both walls' picture");
    }
    // Behind the eye, no parts, a picture of no size.
    auto turned = view;
    turned.clip[11] = -1.0f;
    turned.clip[15] = -5.0f;
    check(assets::part_picture(model, std::array{*near_part}, red, {}, turned, yellow).pixels.empty(), "behind the eye: nothing");
    check(assets::part_picture(model, {}, red, {}, view, yellow).pixels.empty(), "no parts: nothing");
    check(assets::part_picture(model, std::array{*near_part}, red, {}, assets::PartView{}, yellow).pixels.empty(), "no picture: nothing");
}

} // namespace

int main() {
    map_checks();
    ball_checks();
    part_checks();
    if (failures) {
        std::cerr << failures << " failure(s)\n";
        return 1;
    }
    std::cout << "the materials' pictures: ok\n";
    return 0;
}
