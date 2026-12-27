// cull_spheres (renderer/sphere_cull.hpp) against the plain tests it stands
// for, sphere by sphere: the draw distance over the ground, the frustum,
// the near ones out of view; random scenes, every count's remainder of four.
#include <cstdint>
#include <iostream>
#include <random>
#include <string>
#include <vector>

#include <glm/geometric.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <openrts/renderer/sphere_cull.hpp>

int main() {
    using namespace openrts::renderer;
    int failures = 0;
    std::mt19937 random(20261225);
    const auto between = [&random](const float a, const float b) { return std::uniform_real_distribution<float>(a, b)(random); };
    std::size_t in_view = 0, near_by = 0, left_out = 0;
    for (int scene = 0; scene < 400 && failures < 5; ++scene) {
        const glm::vec3 eye{between(-3000.0f, 3000.0f), between(-50.0f, 300.0f), between(-3000.0f, 3000.0f)};
        const float turn = between(0.0f, 6.28f), tilt = between(-0.6f, 0.4f);
        const glm::vec3 ahead{std::sin(turn) * std::cos(tilt), std::sin(tilt), std::cos(turn) * std::cos(tilt)};
        const auto view = glm::lookAt(eye, eye + ahead, glm::vec3{0.0f, 1.0f, 0.0f});
        const auto frustum = Frustum::from_view_projection(glm::perspective(between(0.3f, 1.4f), between(0.8f, 2.4f), 0.1f, 10000.0f) * view);
        const float draw_distance = between(200.0f, 2500.0f);
        const float near_distance = scene % 3 == 0 ? 0.0f : between(10.0f, 800.0f);
        SphereList spheres;
        spheres.resize(static_cast<std::size_t>(200 + scene % 7));
        for (std::size_t k = 0; k < spheres.size(); ++k) {
            if (k % 41 == 40) {
                spheres.set_nowhere(k);
            } else {
                spheres.set(k, eye + glm::vec3{between(-2500.0f, 2500.0f), between(-60.0f, 60.0f), between(-2500.0f, 2500.0f)}, between(0.0f, 1.0f) * between(0.0f, 300.0f));
            }
        }
        std::vector<SeenSphere> plain;
        for (std::size_t k = 0; k < spheres.size(); ++k) {
            const glm::vec3 centre{spheres.x[k], spheres.y[k], spheres.z[k]};
            const auto dx = centre.x - eye.x, dz = centre.z - eye.z;
            const auto limit = draw_distance + spheres.radius[k];
            if (dx * dx + dz * dz > limit * limit) {
                ++left_out;
                continue;
            }
            const bool seen = frustum.intersects_sphere(centre, spheres.radius[k]);
            const bool shadow = near_distance > 0.0f && glm::distance(centre, eye) - spheres.radius[k] < near_distance;
            if (!seen && !shadow) {
                ++left_out;
                continue;
            }
            ++(seen ? in_view : near_by);
            plain.push_back({static_cast<std::uint32_t>(k), seen});
        }
        std::vector<SeenSphere> fast;
        cull_spheres(spheres, frustum, eye, draw_distance, near_distance, fast);
        bool same = fast.size() == plain.size();
        for (std::size_t k = 0; same && k < fast.size(); ++k) same = fast[k].index == plain[k].index && fast[k].in_view == plain[k].in_view;
        if (!same) {
            ++failures;
            std::cout << "FAIL: scene " << scene << ": " << fast.size() << " spheres, " << plain.size() << " by the plain tests\n";
        }
    }
    if (in_view < 1000 || near_by < 1000 || left_out < 1000) {
        ++failures;
        std::cout << "FAIL: too few of a kind: " << in_view << " in view, " << near_by << " near, " << left_out << " left out\n";
    }
    if (failures == 0) std::cout << "sphere cull: ok, " << in_view << " in view, " << near_by << " near, " << left_out << " left out\n";
    return failures == 0 ? 0 : 1;
}
