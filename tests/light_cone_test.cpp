// A lamp's cone test (renderer/src/rts_light_shapes.hpp, light_cone_test):
// the shaders leave a clustered lamp out of a point its cone misses before
// reading the rest of it (light_shapes.wgsl, light_misses), so no point the
// light shapes light (light_factor, physical_light) may be left out. The
// shapes here are those shaders' again, without their Lambert (it only takes
// light away); points all round each lamp and thick at its cone's sides and
// end are tried.
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <random>
#include <string>
#include <vector>

#include <glm/gtc/matrix_transform.hpp>

#include "../renderer/src/rts_light_shapes.hpp"

namespace {

using openrts::renderer::ModelExtraLight;
using openrts::renderer::detail::light_cone_test;

int failures = 0;

void check(const bool condition, const std::string& what) {
    if (!condition) {
        ++failures;
        std::cout << "FAIL: " << what << '\n';
    }
}

// light_factor's spot exponent on the shape's d.
float soft_edge(float d, const float exponent) {
    const float spot = exponent / 128.0f;
    if (spot < 1.0f) {
        if (spot != 0.0f) {
            d = d < 1.0f - spot ? 0.0f : (d - 1.0f + spot) / std::abs(spot);
        } else if (d < 1.0f) {
            d = 0.0f;
        }
    }
    return d;
}

// light_factor: above 0 where RTS's shape lights a point.
float rts_shape(const ModelExtraLight& light, const glm::vec3& world) {
    glm::vec4 position = light.to_light * glm::vec4{world, 1.0f};
    const int kind = static_cast<int>(light.kind) & 31;
    if (light.array_count >= 2) {
        const int count = static_cast<int>(light.array_count);
        const glm::vec4 projection = position * light.array_step;
        const float along = (projection.x + projection.y + projection.z) / light.array_step.w;
        int closest = static_cast<int>(std::nearbyint(along));
        if (closest <= -2 || closest > count) return -1.0f;
        closest = std::clamp(closest, 0, count - 1);
        position -= glm::vec4{glm::vec3{light.array_step}, 0.0f} * static_cast<float>(closest);
    }
    const float reach = light.size[2] * (light.attenuation[1] + light.attenuation[2]);
    float d = 0.0f;
    if (kind == 0) {
        return -1.0f;
    } else if (kind == 1) {
        if (!(position.z > 0.0f && position.z <= reach)) return -1.0f;
        d = (std::sqrt(position.x * position.x + position.y * position.y) - light.size[3]) / (position.z * light.size[1]);
    } else if (kind == 4) {
        if (!(position.z > 0.0f && position.z <= reach)) return -1.0f;
        const float x = position.x / light.size[0];
        const float y = position.y / light.size[1];
        d = std::sqrt(x * x + y * y) / position.z;
    } else if (kind == 2) {
        if (std::abs(position.z) > reach) return -1.0f;
        const float x = position.x * light.size[2] / light.size[0];
        const float y = position.y * light.size[2] / light.size[1];
        d = std::sqrt(x * x + y * y + position.z * position.z) / light.size[2];
    } else if (kind == 3) {
        if (!(position.z > 0.0f && position.z <= reach)) return -1.0f;
        d = (std::max)(std::abs(position.x) / light.size[0], std::abs(position.y) / light.size[1]);
    }
    d = soft_edge(d, light.spot_exponent);
    if (d > 1.0f) return -1.0f;
    float factor = std::clamp(1.0f - d, 0.0f, 1.0f);
    const int attenuation = static_cast<int>(light.attenuation[0]);
    if (position.z > light.size[2] * light.attenuation[1]) {
        const float depth = position.z / light.size[2] - light.attenuation[1];
        if (attenuation == 2) {
            factor *= 1.0f - depth / light.attenuation[2];
        } else if (attenuation == 1) {
            factor *= 1.0f - depth * depth / (light.attenuation[2] * light.attenuation[2]);
        }
    }
    return factor;
}

// physical_light: above 0 where the physical falloff lights a point.
float physical_shape(const ModelExtraLight& light, const glm::vec3& world) {
    const glm::vec4 p = light.to_light * glm::vec4{world, 1.0f};
    const int kind = static_cast<int>(light.kind) & 31;
    const float reach = light.size[2] * (light.attenuation[1] + light.attenuation[2]);
    const float distance = glm::length(glm::vec3{p});
    if (reach <= 0.0f || distance >= reach || distance <= 0.0f) return 0.0f;
    float d = 0.0f;
    if (kind == 1) {
        if (p.z <= 0.0f) return 0.0f;
        d = (std::max)(std::sqrt(p.x * p.x + p.y * p.y) - light.size[3], 0.0f) / (p.z * light.size[1]);
    } else if (kind == 4) {
        if (p.z <= 0.0f) return 0.0f;
        const float x = p.x / light.size[0];
        const float y = p.y / light.size[1];
        const float source = light.size[3] / (std::max)(0.5f * (light.size[0] + light.size[1]), 1e-3f);
        d = (std::max)(std::sqrt(x * x + y * y) - source, 0.0f) / p.z;
    } else if (kind == 2) {
        const float x = p.x * light.size[2] / light.size[0];
        const float y = p.y * light.size[2] / light.size[1];
        d = std::sqrt(x * x + y * y + p.z * p.z) / light.size[2];
    } else if (kind == 3) {
        if (p.z <= 0.0f) return 0.0f;
        d = (std::max)(std::abs(p.x) / light.size[0], std::abs(p.y) / light.size[1]);
    } else {
        return 0.0f;
    }
    const float inner = std::clamp(1.0f - std::clamp(light.spot_exponent / 128.0f, 0.0f, 1.0f), 0.0f, 0.9f);
    const float t = std::clamp((d - inner) / (1.0f - inner), 0.0f, 1.0f);
    const float edge = 1.0f - t * t * (3.0f - 2.0f * t);
    if (edge <= 0.0f) return 0.0f;
    const float window = std::clamp(1.0f - std::pow(distance / reach, 4.0f), 0.0f, 1.0f);
    return edge * window * window;
}

struct Case {
    std::string name;
    ModelExtraLight light;
};

// The lamp at `at`, turned, the light's space `scale` times the world's.
glm::mat4 placed(const glm::vec3& at, const float turn, const float tilt, const float scale = 1.0f) {
    glm::mat4 to_world = glm::translate(glm::mat4{1.0f}, at);
    to_world = glm::rotate(to_world, turn, glm::vec3{0.0f, 1.0f, 0.0f});
    to_world = glm::rotate(to_world, tilt, glm::vec3{1.0f, 0.0f, 0.0f});
    to_world = glm::scale(to_world, glm::vec3{1.0f / scale});
    return glm::inverse(to_world);
}

// A lamp as the content gives it: its direction the light's axis in the world.
ModelExtraLight lamp(const float kind, const glm::vec4& size, const float exponent, const glm::vec4& attenuation, const glm::mat4& to_light) {
    ModelExtraLight light;
    light.kind = kind;
    light.size = size;
    light.spot_exponent = exponent;
    light.attenuation = attenuation;
    light.to_light = to_light;
    light.direction = glm::normalize(glm::mat3{glm::inverse(to_light)} * glm::vec3{0.0f, 0.0f, 1.0f});
    return light;
}

// light_misses, from the numbers of the packed record.
bool misses(const openrts::renderer::detail::GpuLight& light, const glm::vec3& world) {
    const glm::vec3 away = world - glm::vec3{light.position[0], light.position[1], light.position[2]};
    const float along = glm::dot(away, glm::vec3{light.direction[0], light.direction[1], light.direction[2]});
    return light.opening >= 0.0f && (along <= -0.01f || along > light.ahead || glm::dot(away, away) > along * along * light.opening + 0.001f);
}

} // namespace

int main() {
    const glm::mat4 here = placed({120.0f, 8.0f, -340.0f}, 0.7f, -1.2f);
    std::vector<Case> cases{
        {"a headlight's spotlight", lamp(1.0f, {0.0f, 0.35f, 300.0f, 0.15f}, 64.0f, {2.0f, 0.6f, 0.4f, 0.0f}, here)},
        {"a spotlight, a hard edge", lamp(1.0f, {0.0f, 1.2f, 40.0f, 0.5f}, 0.0f, {1.0f, 0.3f, 0.7f, 0.0f}, here)},
        {"a spotlight, exponent 128", lamp(1.0f, {0.0f, 0.8f, 25.0f, 0.0f}, 128.0f, {0.0f, 1.0f, 0.0f, 0.0f}, here)},
        {"a spotlight, an exponent below 0", lamp(1.0f, {0.0f, 0.5f, 30.0f, 0.2f}, -64.0f, {2.0f, 0.6f, 0.4f, 0.0f}, here)},
        {"a spotlight, a wide source", lamp(1.0f, {0.0f, 0.1f, 12.0f, 6.0f}, 64.0f, {2.0f, 0.6f, 0.4f, 0.0f}, here)},
        {"a lamp's cone", lamp(4.0f, {1.5f, 0.9f, 22.0f, 0.0f}, 96.0f, {2.0f, 0.5f, 0.5f, 0.0f}, here)},
        {"a narrow cone", lamp(4.0f, {0.2f, 0.3f, 150.0f, 0.0f}, 64.0f, {2.0f, 0.5f, 0.5f, 0.0f}, here)},
        {"a cone, a source radius", lamp(4.0f, {0.6f, 0.6f, 60.0f, 0.4f}, 32.0f, {1.0f, 0.2f, 0.8f, 0.0f}, here)},
        {"a cone, a large source radius", lamp(4.0f, {0.3f, 0.5f, 10.0f, 3.0f}, 32.0f, {1.0f, 0.2f, 0.8f, 0.0f}, here)},
        {"a cone, an exponent below 0", lamp(4.0f, {0.7f, 1.1f, 18.0f, 0.0f}, -32.0f, {2.0f, 0.6f, 0.4f, 0.0f}, here)},
        {"a cone, a spread below 0", lamp(4.0f, {-0.7f, 1.1f, 18.0f, 0.0f}, 64.0f, {2.0f, 0.6f, 0.4f, 0.0f}, here)},
        {"a sphere", lamp(2.0f, {6.0f, 6.0f, 6.0f, 0.0f}, 64.0f, {2.0f, 0.6f, 0.4f, 0.0f}, here)},
        {"a flat sphere, its reach short", lamp(2.0f, {3.0f, 3.0f, 10.0f, 0.0f}, 64.0f, {2.0f, 0.2f, 0.2f, 0.0f}, here)},
        {"a deep sphere, cut at its reach", lamp(2.0f, {9.0f, 7.0f, 10.0f, 0.0f}, 64.0f, {2.0f, 0.3f, 0.3f, 0.0f}, here)},
        {"a wide sphere", lamp(2.0f, {20.0f, 4.0f, 5.0f, 0.0f}, 100.0f, {1.0f, 0.5f, 0.5f, 0.0f}, here)},
        {"a sphere, an exponent below 0", lamp(2.0f, {5.0f, 7.0f, 6.0f, 0.0f}, -100.0f, {2.0f, 0.6f, 0.4f, 0.0f}, here)},
        {"a box", lamp(3.0f, {4.0f, 2.5f, 30.0f, 0.0f}, 64.0f, {2.0f, 0.6f, 0.4f, 0.0f}, here)},
        {"a box, an exponent below 0", lamp(3.0f, {4.0f, 2.5f, 12.0f, 0.0f}, -128.0f, {1.0f, 0.6f, 0.4f, 0.0f}, here)},
        {"a spotlight in a scaled space", lamp(1.0f, {0.0f, 0.4f, 50.0f, 0.1f}, 64.0f, {2.0f, 0.6f, 0.4f, 0.0f}, placed({-30.0f, 2.0f, 15.0f}, 2.1f, 0.4f, 0.25f))},
        {"a cone in a stretched space", lamp(4.0f, {1.0f, 1.0f, 20.0f, 0.0f}, 64.0f, {2.0f, 0.6f, 0.4f, 0.0f}, placed({5.0f, 1.0f, 5.0f}, 0.3f, -0.9f, 3.0f))},
        {"a lamp far from the origin", lamp(4.0f, {1.2f, 1.2f, 25.0f, 0.0f}, 64.0f, {2.0f, 0.6f, 0.4f, 0.0f}, placed({-61000.0f, 240.0f, 47000.0f}, 1.3f, -1.5f))},
        {"a lamp 3 km from the origin", lamp(4.0f, {2.2f, 2.2f, 9.0f, 0.0f}, 90.0f, {2.0f, 1.0f, 3.4f, 0.0f}, placed({-2900.0f, 240.0f, 3100.0f}, 1.3f, -1.5f))},
        {"no light (kind 0)", lamp(0.0f, {1.0f, 1.0f, 20.0f, 0.0f}, 64.0f, {2.0f, 0.6f, 0.4f, 0.0f}, here)},
        {"a light's flags over its kind", lamp(4.0f + 32.0f + 128.0f, {0.8f, 0.8f, 15.0f, 0.0f}, 64.0f, {2.0f, 0.6f, 0.4f, 0.0f}, here)},
    };
    {
        // A light array: seven lamps 2.5 m apart along the light's x.
        auto row = lamp(4.0f, {1.2f, 1.2f, 9.0f, 0.0f}, 64.0f, {2.0f, 0.6f, 0.4f, 0.0f}, here);
        row.array_count = 7;
        row.array_step = glm::vec4{2.5f, 0.0f, 0.0f, 6.25f};
        cases.push_back({"a light array", row});
        auto skew = lamp(2.0f, {3.0f, 3.0f, 3.0f, 0.0f}, 64.0f, {2.0f, 0.6f, 0.4f, 0.0f}, here);
        skew.array_count = 4;
        skew.array_step = glm::vec4{1.0f, 2.0f, -3.0f, 14.0f};
        cases.push_back({"a light array askew", skew});
        // A direction that is not the light's axis, not of length 1, or none:
        // the sphere still holds the light.
        auto aside = lamp(4.0f, {0.4f, 0.4f, 80.0f, 0.0f}, 64.0f, {2.0f, 0.6f, 0.4f, 0.0f}, here);
        aside.direction = glm::normalize(aside.direction + glm::vec3{0.4f, -0.2f, 0.3f}) * 2.5f;
        cases.push_back({"a cone, its direction aside and long", aside});
        auto none = lamp(1.0f, {0.0f, 0.3f, 60.0f, 0.1f}, 64.0f, {2.0f, 0.6f, 0.4f, 0.0f}, here);
        none.direction = glm::vec3{0.0f};
        cases.push_back({"a spotlight with no direction", none});
        auto back = lamp(4.0f, {0.5f, 0.5f, 40.0f, 0.0f}, 64.0f, {2.0f, 0.6f, 0.4f, 0.0f}, here);
        back.direction = -back.direction;
        cases.push_back({"a cone, its direction turned back", back});
    }

    std::mt19937 random{20261225u};
    std::uint32_t with_test = 0;
    for (const auto& c : cases) {
        openrts::renderer::detail::GpuLight packed{};
        openrts::renderer::detail::pack_light(packed, c.light);
        const glm::mat4 to_world = glm::inverse(c.light.to_light);
        const glm::vec3 lamp_at{to_world[3]};
        const float reach = (std::max)(c.light.size.z * (c.light.attenuation.y + c.light.attenuation.z), 0.0f);
        const float spread = (std::max)({std::abs(c.light.size.x), std::abs(c.light.size.y), 0.05f});
        const float room = 1.5f * reach * (1.0f + spread) + 1.0f;
        std::uniform_real_distribution<float> unit{-1.0f, 1.0f};
        std::uint32_t lit = 0, left_out = 0, dark = 0, dark_out = 0;
        for (int i = 0; i < 600000; ++i) {
            glm::vec3 world = lamp_at + room * glm::vec3{unit(random), unit(random), unit(random)};
            if (i % 8 == 7) {
                // Next to the lamp, where a float's step tells most.
                const float z = 0.5f * std::abs(unit(random));
                const float turn = 3.14159265f * unit(random);
                const float out = z * (1.0f + 0.01f * unit(random));
                world = glm::vec3{to_world * glm::vec4{std::cos(turn) * out * c.light.size.x, std::sin(turn) * out * c.light.size.y, z, 1.0f}};
            } else if (i % 3 != 0) {
                // In the lamp's own space: thick at the cone's sides, its end
                // and its apex.
                const float z = i % 3 == 1 ? reach * (0.5f + 0.52f * unit(random)) : reach * (1.0f + 0.01f * unit(random));
                const float turn = 3.14159265f * unit(random);
                const float out = i % 3 == 1 ? z * (1.0f + 0.01f * unit(random)) : z * std::abs(unit(random)) * 1.05f;
                world = glm::vec3{to_world * glm::vec4{std::cos(turn) * out * c.light.size.x, std::sin(turn) * out * c.light.size.y, z, 1.0f}};
            }
            const bool out = misses(packed, world);
            if (rts_shape(c.light, world) > 0.0f || physical_shape(c.light, world) > 0.0f) {
                ++lit;
                if (out) ++left_out;
            } else {
                ++dark;
                if (out) ++dark_out;
            }
        }
        check(left_out == 0, c.name + ": " + std::to_string(left_out) + " of " + std::to_string(lit) + " lit points left out");
        if (packed.opening >= 0.0f) {
            ++with_test;
            check(lit > 1000, c.name + ": lit points tried");
            check(dark_out > dark / 2, c.name + ": of " + std::to_string(dark) + " dark points only " + std::to_string(dark_out) + " left out");
        }
    }
    check(with_test >= 5, "the test told of " + std::to_string(with_test) + " lamps");

    // Where place and way alone do not tell: no test (below 0).
    {
        const auto no_test = [](const ModelExtraLight& light, const std::string& what) {
            check(light_cone_test(light, glm::inverse(light.to_light)).x < 0.0f, what + ": no test");
        };
        const auto cone = lamp(4.0f, {1.5f, 0.9f, 22.0f, 0.0f}, 96.0f, {2.0f, 0.5f, 0.5f, 0.0f}, here);
        check(light_cone_test(cone, glm::inverse(cone.to_light)).x > 1.0f, "a lamp's cone: a test");
        auto other = cone;
        other.size.w = 0.3f;
        no_test(other, "a cone starting as a disc");
        other = cone;
        other.spot_exponent = -8.0f;
        no_test(other, "an edge past the cone");
        other = cone;
        other.array_count = 3;
        no_test(other, "a row of lamps");
        other = cone;
        other.direction = glm::normalize(cone.direction + glm::vec3{0.01f, 0.0f, 0.0f});
        no_test(other, "a direction that is not the axis");
        other = cone;
        other.direction = 1.01f * cone.direction;
        no_test(other, "a direction not of length 1");
        no_test(lamp(4.0f, {1.2f, 1.2f, 25.0f, 0.0f}, 64.0f, {2.0f, 0.6f, 0.4f, 0.0f}, placed({-61000.0f, 240.0f, 47000.0f}, 1.3f, -1.5f)), "a lamp far from the origin");
        no_test(lamp(2.0f, {6.0f, 6.0f, 6.0f, 0.0f}, 64.0f, {2.0f, 0.6f, 0.4f, 0.0f}, here), "a sphere");
        no_test(lamp(3.0f, {4.0f, 2.5f, 30.0f, 0.0f}, 64.0f, {2.0f, 0.6f, 0.4f, 0.0f}, here), "a box");
        no_test(lamp(4.0f, {1.0f, 1.0f, 20.0f, 0.0f}, 64.0f, {2.0f, 0.6f, 0.4f, 0.0f}, placed({5.0f, 1.0f, 5.0f}, 0.3f, -0.9f, 3.0f)), "a stretched space");
        auto broken = cone;
        broken.to_light = glm::mat4{0.0f};
        no_test(broken, "a matrix that cannot be turned back");
    }

    // The packed record keeps it where the shaders read it: in the padding
    // after the position and after the direction.
    {
        using openrts::renderer::detail::GpuLight;
        const auto cone = lamp(4.0f, {1.5f, 0.9f, 22.0f, 0.0f}, 96.0f, {2.0f, 0.5f, 0.5f, 0.0f}, here);
        GpuLight packed{};
        openrts::renderer::detail::pack_light(packed, cone);
        const auto test = light_cone_test(cone, glm::inverse(cone.to_light));
        check(packed.opening == test.x && packed.ahead == test.y, "packed: the test");
        check(offsetof(GpuLight, opening) == 44 && offsetof(GpuLight, ahead) == 60, "packed: the test in the padding");
    }

    if (failures == 0) std::cout << "the lamps' cone test: ok, " << with_test << " kinds of lamp of " << cases.size() << " with it\n";
    return failures == 0 ? 0 : 1;
}
