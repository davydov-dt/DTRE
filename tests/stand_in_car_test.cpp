// A car whose files are not here (a network game's train): its stand-in
// definition (formats::stand_in_wagon) and its dark box (renderer
// car_box_shape), loaded as the train view loads a car's shape.

#include <cmath>
#include <iostream>
#include <string>

#include <glm/geometric.hpp>
#include <glm/vec3.hpp>

#include <openrts/core/vfs.hpp>
#include <openrts/formats/rolling_stock.hpp>
#include <openrts/renderer/car_box_shape.hpp>
#include <openrts/renderer/model_assets.hpp>

namespace {

int failures = 0;

void check(const bool condition, const std::string& what) {
    if (!condition) {
        ++failures;
        std::cerr << "FAILED: " << what << "\n";
    }
}

bool near(const double a, const double b, const double tolerance = 1e-3) { return std::abs(a - b) <= tolerance; }

} // namespace

int main() {
    using namespace openrts;

    const auto car = formats::stand_in_wagon(3.19f, 5.25f, 16.2f, 92000.0f);
    check(car.ok(), "the stand-in reads: " + car.error);
    check(car.kind == formats::WagonKind::freight, "a freight car");
    check(near(car.width, 3.19) && near(car.height, 5.25) && near(car.length, 16.2), "its size as given");
    check(near(car.mass, 92000.0, 1.0), "its mass as given: " + std::to_string(car.mass));
    check(!car.engine, "no engine");
    const auto unknown = formats::stand_in_wagon(0.0f, 0.0f, 0.0f, 0.0f);
    check(unknown.ok() && unknown.length > 1.0f && unknown.mass > 0.0f, "nothing given: a common freight car's size and mass");

    core::Vfs vfs; // nothing mounted: the box is made, not read
    const auto path = core::VirtualPath::parse(renderer::car_box_path(car.width, car.height, car.length));
    check(path.has_value(), "its path parses");
    if (path) {
        const auto asset = renderer::load_model_asset(vfs, *path, {}, nullptr, {});
        check(asset.ok(), "the box loads: " + asset.error);
        const auto& model = asset.model;
        check(model.vertices.size() == 24 && model.indices.size() == 36, "six sides of two triangles");
        check(asset.textures.size() == 1 && asset.textures[0].image && asset.textures[0].source_path, "its texture made with it");
        if (asset.textures.size() == 1 && asset.textures[0].image) {
            const auto& pixels = asset.textures[0].image->pixels;
            check(pixels.size() == 64 && pixels[0] == 0 && pixels[3] > 64 && pixels[3] < 224, "black, half see-through");
        }
        // Every triangle faces out (clockwise seen from outside: its cross
        // product along the way out, as the cargo pile's).
        const glm::vec3 centre{0.0f, (0.35f + car.height) * 0.5f, 0.0f};
        bool outward = true;
        float far_x = 0.0f, far_z = 0.0f, top = 0.0f;
        for (std::size_t t = 0; t + 2 < model.indices.size(); t += 3) {
            glm::vec3 p[3];
            for (int k = 0; k < 3; ++k) {
                const auto& v = model.vertices[model.indices[t + static_cast<std::size_t>(k)]];
                p[k] = {v.position[0], v.position[1], v.position[2]};
                far_x = (std::max)(far_x, std::abs(p[k].x));
                far_z = (std::max)(far_z, std::abs(p[k].z));
                top = (std::max)(top, p[k].y);
            }
            const auto middle = (p[0] + p[1] + p[2]) / 3.0f;
            if (glm::dot(glm::cross(p[1] - p[0], p[2] - p[0]), middle - centre) <= 0.0f) outward = false;
        }
        check(outward, "every triangle faces out");
        check(near(far_x, car.width * 0.5, 1e-4) && near(top, car.height, 1e-4), "as wide and high as the car");
        check(far_z < car.length * 0.5f && far_z > car.length * 0.5f - 0.5f, "a little shorter than the car: a gap between boxes");
    }
    const auto bad = core::VirtualPath::parse("TRAINS/TRAINSET/openrts-car-box@x.carbox");
    check(bad && !renderer::load_model_asset(vfs, *bad, {}, nullptr, {}).ok(), "a path without sizes is refused");

    if (failures == 0) std::cout << "stand-in car: ok\n";
    return failures == 0 ? 0 : 1;
}
