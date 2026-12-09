// The wind's eddies for the snow (renderer::eddy_noise): the air neither
// gathers nor thins (no divergence, so the flakes do not clump), its mean
// square 1, smooth from texel to texel, fitting the 8 bits it is kept in,
// the gusts' noise within -1..1.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

#include <glm/geometric.hpp>

#include <openrts/renderer/weather_particles.hpp>

namespace {

int failures = 0;

void check(const bool condition, const std::string& what) {
    if (!condition) {
        std::printf("FAILED: %s\n", what.c_str());
        ++failures;
    }
}

} // namespace

int main() {
    using namespace openrts::renderer;
    constexpr std::uint32_t size = 32;
    const auto field = eddy_noise(size);
    check(field.size() == static_cast<std::size_t>(size) * size * size, "a texel for each of 32^3");
    check(eddy_noise(2).empty(), "too small a field: none");
    if (field.size() != static_cast<std::size_t>(size) * size * size) {
        std::printf("%d failures\n", failures);
        return 1;
    }
    const auto at = [&](const std::uint32_t x, const std::uint32_t y, const std::uint32_t z) {
        return field[(static_cast<std::size_t>(z % size) * size + y % size) * size + x % size];
    };

    double square = 0.0, divergence_most = 0.0, step = 0.0, gradient = 0.0;
    float gust_least = 1.0f, gust_most = -1.0f;
    std::size_t beyond = 0;
    for (std::uint32_t z = 0; z < size; ++z)
        for (std::uint32_t y = 0; y < size; ++y)
            for (std::uint32_t x = 0; x < size; ++x) {
                const glm::vec3 v{at(x, y, z)};
                square += glm::dot(v, v);
                // Its divergence by the same central differences it was made with.
                const double div = (at(x + 1, y, z).x - at(x + size - 1, y, z).x) * 0.5
                    + (at(x, y + 1, z).y - at(x, y + size - 1, z).y) * 0.5
                    + (at(x, y, z + 1).z - at(x, y, z + size - 1).z) * 0.5;
                divergence_most = std::max(divergence_most, std::abs(div));
                gradient += std::abs((at(x + 1, y, z).x - at(x + size - 1, y, z).x) * 0.5);
                step += glm::length(glm::vec3{at(x + 1, y, z)} - v);
                for (int k = 0; k < 3; ++k)
                    if (std::abs(v[k]) > 2.5f) ++beyond;
                gust_least = std::min(gust_least, at(x, y, z).w);
                gust_most = std::max(gust_most, at(x, y, z).w);
            }
    const double n = static_cast<double>(field.size());
    const double rms = std::sqrt(square / n);
    std::printf("eddies: rms %.4f, divergence at most %.2e (a gradient %.3f on average), a texel's step %.3f, beyond 8 bits %zu, gusts %.3f..%.3f\n",
                rms, divergence_most, gradient / n, step / n, beyond, gust_least, gust_most);
    check(std::abs(rms - 1.0) < 1e-3, "the eddies' mean square 1");
    check(divergence_most < 1e-5, "no divergence: the air neither gathers nor thins");
    check(gradient / n > 0.05, "the field is not flat");
    check(step / n < 0.6, "smooth from texel to texel (eddies some 8 across)");
    check(static_cast<double>(beyond) < n * 3.0 * 0.002, "nearly all within the 8 bits' 2.5");
    check(gust_least >= -1.0f && gust_most <= 1.0f && std::max(-gust_least, gust_most) > 0.999f, "the gusts' noise within -1..1, reaching one end");

    // The same field each time (every machine alike).
    const auto again = eddy_noise(size);
    check(again == field, "the same field twice");

    if (failures == 0) std::printf("snow eddies: all checks passed\n");
    return failures == 0 ? 0 : 1;
}
