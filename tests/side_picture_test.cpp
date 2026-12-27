// A picture of models from their side (assets/side_picture.hpp; the consist
// editor's cards of cars, docs/consist-editor.md "The catalogue"), made
// with no card: a car's body fitted to the picture, its front on the left,
// the background clear, the shadow under it, a hidden node's parts left out, a
// posed one where its pose puts it, a cut-out cut, glass let through.

#include <openrts/assets/model.hpp>
#include <openrts/assets/side_picture.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

namespace {

namespace assets = openrts::assets;

int failures = 0;

void check(const bool ok, const std::string& what) {
    if (!ok) {
        std::cerr << "FAIL: " << what << '\n';
        ++failures;
    }
}

// A box of `model`'s node: twelve triangles, its faces' normals outward.
void add_box(assets::Model& model, const std::int32_t node, const std::uint32_t material, const std::array<float, 3> low, const std::array<float, 3> high) {
    const auto first = static_cast<std::uint32_t>(model.indices.size());
    const auto face = [&](const std::array<std::array<float, 3>, 4>& corners, const std::array<float, 3> normal) {
        const auto base = static_cast<std::uint32_t>(model.vertices.size());
        const float uv[4][2] = {{0.0f, 0.0f}, {1.0f, 0.0f}, {1.0f, 1.0f}, {0.0f, 1.0f}};
        for (std::size_t i = 0; i < 4; ++i) {
            assets::Vertex vertex;
            for (std::size_t k = 0; k < 3; ++k) vertex.position[k] = corners[i][k], vertex.normal[k] = normal[k];
            vertex.uv[0] = uv[i][0], vertex.uv[1] = uv[i][1];
            model.vertices.push_back(vertex);
        }
        for (const std::uint32_t i : {0u, 1u, 2u, 0u, 2u, 3u}) model.indices.push_back(base + i);
    };
    const auto& a = low;
    const auto& b = high;
    face({{{a[0], a[1], a[2]}, {a[0], a[1], b[2]}, {a[0], b[1], b[2]}, {a[0], b[1], a[2]}}}, {-1.0f, 0.0f, 0.0f});
    face({{{b[0], a[1], a[2]}, {b[0], a[1], b[2]}, {b[0], b[1], b[2]}, {b[0], b[1], a[2]}}}, {1.0f, 0.0f, 0.0f});
    face({{{a[0], a[1], a[2]}, {b[0], a[1], a[2]}, {b[0], a[1], b[2]}, {a[0], a[1], b[2]}}}, {0.0f, -1.0f, 0.0f});
    face({{{a[0], b[1], a[2]}, {b[0], b[1], a[2]}, {b[0], b[1], b[2]}, {a[0], b[1], b[2]}}}, {0.0f, 1.0f, 0.0f});
    face({{{a[0], a[1], a[2]}, {b[0], a[1], a[2]}, {b[0], b[1], a[2]}, {a[0], b[1], a[2]}}}, {0.0f, 0.0f, -1.0f});
    face({{{a[0], a[1], b[2]}, {b[0], a[1], b[2]}, {b[0], b[1], b[2]}, {a[0], b[1], b[2]}}}, {0.0f, 0.0f, 1.0f});
    model.draws.push_back({.first_index = first, .index_count = static_cast<std::uint32_t>(model.indices.size()) - first, .material = material, .node = node, .level = 0});
}

std::int32_t add_node(assets::Model& model, const std::string& name, const std::int32_t parent, const std::array<float, 3> at = {}) {
    assets::NodeMatrix node;
    node.values[0] = node.values[4] = node.values[8] = 1.0f;
    node.values[9] = at[0], node.values[10] = at[1], node.values[11] = at[2];
    node.name = name;
    model.nodes.push_back(node);
    model.parents.push_back(parent);
    return static_cast<std::int32_t>(model.nodes.size()) - 1;
}

std::uint32_t add_material(assets::Model& model, const std::string& shader, const std::uint32_t image, const std::uint32_t alpha_test = 0) {
    assets::Material material;
    material.shader = shader;
    material.alpha_test = alpha_test;
    material.textures.push_back({.image = image});
    material.texture_count = 1;
    model.materials.push_back(material);
    return static_cast<std::uint32_t>(model.materials.size()) - 1;
}

struct Pixel {
    int r, g, b, a;
};
Pixel at(const assets::SidePicture& picture, const float x, const float y) {
    const auto px = static_cast<std::size_t>(std::clamp(x, 0.0f, static_cast<float>(picture.width - 1)));
    const auto py = static_cast<std::size_t>(std::clamp(y, 0.0f, static_cast<float>(picture.height - 1)));
    const auto* p = picture.pixels.data() + (py * picture.width + px) * 4;
    return {p[0], p[1], p[2], p[3]};
}

} // namespace

int main() {
    // Images: red, blue, a cut-out (its left half clear), glass (half through).
    const std::vector<std::uint8_t> red{200, 30, 40, 255, 200, 30, 40, 255, 200, 30, 40, 255, 200, 30, 40, 255};
    const std::vector<std::uint8_t> blue{30, 40, 210, 255, 30, 40, 210, 255, 30, 40, 210, 255, 30, 40, 210, 255};
    const std::vector<std::uint8_t> green{30, 200, 40, 255, 30, 200, 40, 255, 30, 200, 40, 255, 30, 200, 40, 255};
    const std::vector<std::uint8_t> glass{255, 255, 255, 128, 255, 255, 255, 128, 255, 255, 255, 128, 255, 255, 255, 128};
    const std::vector<assets::ThumbnailTexture> images{{.width = 2, .height = 2, .pixels = red.data()},
                                                       {.width = 2, .height = 2, .pixels = blue.data()},
                                                       {.width = 2, .height = 2, .pixels = green.data()},
                                                       {.width = 2, .height = 2, .pixels = glass.data()}};

    // A car: its red body 20 m long, 3 m wide, from 1 m to 4 m above the
    // rails; a blue cab at its front (+Z); a green part on a node of its own
    // above the roof at the rear.
    assets::Model car;
    car.images = {"red.ace", "blue.ace", "green.ace", "glass.ace"};
    const auto body = add_node(car, "MAIN", -1);
    const auto part = add_node(car, "PART", body, {0.0f, 0.0f, 0.0f});
    const auto red_material = add_material(car, "TexDiff", 0);
    const auto blue_material = add_material(car, "TexDiff", 1);
    const auto green_material = add_material(car, "TexDiff", 2);
    add_box(car, body, red_material, {-1.5f, 1.0f, -10.0f}, {1.5f, 4.0f, 6.0f});
    add_box(car, body, blue_material, {-1.5f, 1.0f, 6.0f}, {1.5f, 4.0f, 10.0f});
    add_box(car, part, green_material, {-0.5f, 4.0f, -9.0f}, {0.5f, 5.0f, -7.0f});

    const assets::SidePictureView view{.width = 300, .height = 100};
    const assets::SidePictureModel whole{.model = &car, .images = images};
    const auto picture = assets::side_picture({&whole, 1}, view);
    check(picture.drawn() && picture.width == 300 && picture.height == 100 && picture.pixels.size() == 300u * 100u * 4u, "a 300 x 100 picture");
    check(std::fabs(picture.length - 20.0f) < 0.01f && std::fabs(picture.tall - 4.0f) < 0.01f, "the car's extent: 20 m long, 4 m tall");
    // Fitted to the width: 20 m over the picture less its sides' room.
    const float scale = 300.0f * (1.0f - 2.0f * view.side) / 20.0f;
    check(std::fabs(picture.scale - scale) < 0.01f, "fitted to the width: " + std::to_string(picture.scale) + " px a metre");
    check(at(picture, 0, 0).a == 0 && at(picture, 299, 0).a == 0 && at(picture, 0, 99).a == 0, "the corners clear");
    // The rows: the ground under the car's middle line stands on the room
    // left at the bottom (the car's own lowest point is above it).
    const float cosine = std::cos(view.pitch), sine = std::sin(view.pitch);
    const auto row = [&](const float x, const float up) { return 100.0f * (1.0f - view.bottom) - (x * sine + up * cosine) * picture.scale; };
    const auto column = [&](const float z) { return 150.0f - z * picture.scale; };
    {
        const auto middle = at(picture, column(-2.0f), row(-1.5f, 2.5f));
        check(middle.a == 255 && middle.r > 120 && middle.r > middle.g * 3 && middle.r > middle.b * 3, "the body's side red, lit");
        const auto cab = at(picture, column(8.0f), row(-1.5f, 2.5f));
        check(cab.a == 255 && cab.b > 120 && cab.b > cab.r * 3, "the front on the left: the cab's blue there");
        check(column(8.0f) < 150.0f, "the front's column left of the middle");
        const auto roof_part = at(picture, column(-8.0f), row(-0.5f, 4.5f));
        check(roof_part.a == 255 && roof_part.g > 120 && roof_part.g > roof_part.r * 3, "the part above the roof at the rear, green");
        const auto above = at(picture, column(0.0f), row(-1.5f, 4.8f));
        check(above.a == 0, "clear above the roof's middle");
        // The side lit by the key is brighter than the shaded end would be:
        // its red near the texture's own.
        check(middle.r >= 170, "the lit side near the texture's colour: " + std::to_string(middle.r));
    }
    {
        // The shadow: under the body on the ground's row, black, part through.
        const auto shadow = at(picture, column(0.0f), row(0.0f, 0.0f));
        check(shadow.a > 40 && shadow.a < 200 && shadow.r == 0 && shadow.g == 0 && shadow.b == 0, "a soft black shadow on the ground: alpha " + std::to_string(shadow.a));
        const auto beside = at(picture, column(14.0f), row(0.0f, 0.0f));
        check(beside.a == 0, "no shadow past the car's end");
    }

    // The part's node hidden: nothing above the roof, the car 3 m tall.
    {
        const std::vector<std::int32_t> hidden{part};
        const assets::SidePictureModel without{.model = &car, .images = images, .hidden = hidden};
        const auto less = assets::side_picture({&without, 1}, view);
        check(std::fabs(less.tall - 3.0f) < 0.01f, "a hidden node is not drawn");
        // Its parent hidden: the part on it is still drawn; both hidden: nothing is.
        const std::vector<std::int32_t> parent{body};
        const assets::SidePictureModel only_part{.model = &car, .images = images, .hidden = parent};
        check(std::fabs(assets::side_picture({&only_part, 1}, view).tall - 1.0f) < 0.01f, "what hangs on a hidden node is still drawn");
        const std::vector<std::int32_t> all{body, part};
        const assets::SidePictureModel none{.model = &car, .images = images, .hidden = all};
        check(!assets::side_picture({&none, 1}, view).drawn(), "every node hidden: nothing drawn");
    }
    // The part's node posed 2 m higher.
    {
        auto pose = car.nodes;
        pose[static_cast<std::size_t>(part)].values[10] = 2.0f;
        const assets::SidePictureModel posed{.model = &car, .images = images, .pose = pose};
        const auto raised = assets::side_picture({&posed, 1}, view);
        check(std::fabs(raised.tall - 6.0f) < 0.01f, "a posed node stands where its pose puts it");
    }
    // A second model (a load) at its own place; the car lifted.
    {
        assets::Model load;
        load.images = {"green.ace"};
        const auto node = add_node(load, "MAIN", -1);
        add_box(load, node, add_material(load, "TexDiff", 0), {-1.0f, 0.0f, -2.0f}, {1.0f, 1.0f, 2.0f});
        const std::vector<assets::ThumbnailTexture> load_images{images[2]};
        const std::array<assets::SidePictureModel, 2> both{assets::SidePictureModel{.model = &car, .images = images, .offset = {0.0f, 0.3f, 0.0f}},
                                                           assets::SidePictureModel{.model = &load, .images = load_images, .offset = {0.0f, 5.3f, 0.0f}}};
        const auto loaded = assets::side_picture(both, view);
        check(std::fabs(loaded.tall - 5.0f) < 0.01f, "the load stands on the lifted car: " + std::to_string(loaded.tall));
        // Moved by its place in the car and turned across it (its x to the
        // rear, its z to the right), past the car's end.
        const std::array<assets::SidePictureModel, 2> moved{whole, assets::SidePictureModel{.model = &load, .images = load_images, .stands = assets::NodeMatrix{.values = {0, 0, -1, 0, 1, 0, 1, 0, 0, 0, 5, -14}}}};
        const auto across = assets::side_picture(moved, view);
        check(std::fabs(across.length - 25.0f) < 0.01f && std::fabs(across.tall - 5.0f) < 0.01f, "a load moved and turned in its car: " + std::to_string(across.length) + " m by " + std::to_string(across.tall));
    }
    // What hangs on no node is moved with its model too.
    {
        assets::Model loose;
        loose.images = {"green.ace"};
        add_box(loose, -1, add_material(loose, "TexDiff", 0), {-1.0f, 0.0f, -2.0f}, {1.0f, 1.0f, 2.0f});
        const std::vector<assets::ThumbnailTexture> loose_images{images[2]};
        const std::array<assets::SidePictureModel, 2> moved{whole, assets::SidePictureModel{.model = &loose, .images = loose_images, .stands = assets::NodeMatrix{.values = {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 12}}}};
        check(std::fabs(assets::side_picture(moved, view).length - 24.0f) < 0.01f, "a model with no nodes moved");
    }
    // A cut-out: where its texture is clear nothing is drawn; glass lets
    // what is behind it through.
    {
        assets::Model sheet;
        sheet.images = {"cut.ace", "red.ace", "glass.ace"};
        const auto node = add_node(sheet, "MAIN", -1);
        add_box(sheet, node, add_material(sheet, "TexDiff", 0, 1), {-1.0f, 0.0f, -4.0f}, {1.0f, 2.0f, 0.0f});
        add_box(sheet, node, add_material(sheet, "TexDiff", 1), {0.5f, 0.0f, 0.5f}, {1.0f, 2.0f, 4.0f});
        add_box(sheet, node, add_material(sheet, "BlendATexDiff", 2), {-1.0f, 0.0f, 0.5f}, {-0.9f, 2.0f, 4.0f});
        const std::vector<std::uint8_t> clear(16, 0);
        const std::vector<assets::ThumbnailTexture> sheet_images{{.width = 2, .height = 2, .pixels = clear.data()}, images[0], images[3]};
        const assets::SidePictureModel cut{.model = &sheet, .images = sheet_images};
        const assets::SidePictureView square{.width = 200, .height = 100};
        const auto drawn = assets::side_picture({&cut, 1}, square);
        check(drawn.drawn(), "the sheet drawn");
        const float s = drawn.scale;
        const float base = 100.0f * (1.0f - square.bottom);
        const float low = -1.0f * std::sin(square.pitch);
        const auto y_of = [&](const float x, const float up) { return base - ((x * std::sin(square.pitch) + up * std::cos(square.pitch)) - low) * s; };
        const auto x_of = [&](const float z) { return 100.0f - z * s; };
        check(at(drawn, x_of(-2.0f), y_of(-1.0f, 1.2f)).a == 0, "a cut-out's clear texels are not drawn");
        const auto through = at(drawn, x_of(2.0f), y_of(-1.0f, 1.0f));
        check(through.a == 255 && through.r > through.b && through.g > 60 && through.r > 150, "glass over the red behind it: lighter, still red");
    }
    // Nothing to draw.
    {
        const assets::Model empty;
        const assets::SidePictureModel none{.model = &empty};
        const auto blank = assets::side_picture({&none, 1}, view);
        check(!blank.drawn() && blank.pixels.size() == 300u * 100u * 4u && at(blank, 150, 50).a == 0, "an empty model: a clear picture");
        check(assets::side_picture({}, {}).pixels.empty(), "no size: no pixels");
    }

    if (failures == 0) std::cout << "side_picture_test: ok\n";
    return failures == 0 ? 0 : 1;
}
