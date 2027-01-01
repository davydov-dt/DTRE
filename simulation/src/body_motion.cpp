// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/simulation/body_motion.hpp>

#include <openrts/formats/rolling_stock.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <utility>

namespace openrts::simulation {
namespace {

constexpr double pi = 3.14159265358979323846;

// SplitMix64.
struct Sequence {
    std::uint64_t state;
    std::uint64_t next() {
        std::uint64_t z = (state += 0x9E3779B97F4A7C15ull);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        return z ^ (z >> 31);
    }
    // In [0, 1).
    double unit() { return static_cast<double>(next() >> 11) * (1.0 / 9007199254740992.0); }
};

constexpr std::uint64_t track_salt = 0x7A11E5ull;
constexpr int waves = 5;      // sines a channel
constexpr double taper = 12.0; // m: the errors fade in from a node's ends

// m: the suspension's roll centre below the centre of mass (also used by
// settle_body).
constexpr float suspension_height = 1.0f;

// One channel of a node's errors: `waves` sines between `shortest` and
// `longest` m, the longer ones larger (as measured track: the error grows
// with the wavelength), `rms` m in all; each averaged over `wheelbase`.
struct Channel {
    std::array<double, waves> wavelength{}, phase{}, amplitude{};
    double rms = 0.0, power = 0.0, root = 0.0;
};

Channel channel_waves(Sequence& s, const double wheelbase, const double rms, const double shortest, const double longest) {
    Channel c;
    c.rms = rms;
    for (int k = 0; k < waves; ++k) {
        const double wavelength = shortest * std::pow(longest / shortest, (k + s.unit()) / waves);
        const double phase = 2.0 * pi * s.unit();
        const double weight = std::pow(wavelength / longest, 0.6);
        const double x = pi * wheelbase / wavelength;
        const double average = x > 1e-6 ? std::sin(x) / x : 1.0;
        c.wavelength[k] = wavelength;
        c.phase[k] = phase;
        c.amplitude[k] = weight * average;
        c.power += weight * weight * 0.5;
    }
    c.root = std::sqrt(c.power);
    return c;
}

// The errors at `offset` along the node: the same sums as before the
// waves were kept, to the last bit.
double channel_at(const Channel& c, const double offset) {
    double sum = 0.0;
    for (int k = 0; k < waves; ++k) sum += c.amplitude[k] * std::sin(2.0 * pi * offset / c.wavelength[k] + c.phase[k]);
    return c.power > 0.0 ? c.rms * sum / c.root : 0.0;
}

// A node's three channels for one wheelbase, worked out once. Every bogie
// of every moving car asks each frame, a network game's other trains too:
// 60 pow and sin a bogie were two thirds of the other trains' update in a
// test with 60 trains (2026-12-21; owner's report of 2026-12-19: the
// trains' part of the frame grew from 1 to 7 ms as some forty players
// joined and drove). Only the sines along the node change with the
// offset. Kept per thread (the trains may step on several), a small table
// by node: a train's cars lie on a few nodes.
struct NodeWaves {
    std::uint32_t node = 0;
    double wheelbase = -1.0; // none yet
    std::array<Channel, 3> channels{};
};

const NodeWaves& node_waves(const std::uint32_t node, const double wheelbase) {
    thread_local std::array<NodeWaves, 128> kept;
    auto& w = kept[(static_cast<std::size_t>(node) * 2u + (wheelbase != 0.0 ? 1u : 0u)) % kept.size()];
    if (w.node == node && w.wheelbase == wheelbase) return w;
    Sequence s{(static_cast<std::uint64_t>(node) << 20) ^ track_salt};
    // One average track everywhere (a tester who drove them, 2026-11-15:
    // no good and bad lines for a start). Until then each node from good to
    // worn (0.6..1.6) and a short one (jointed) 1.3 times rougher.
    static_cast<void>(s.unit()); // the draw that chose the quality: the waves stay as they were
    w.node = node;
    w.wheelbase = wheelbase;
    w.channels[0] = channel_waves(s, wheelbase, 0.0025, 6.0, 40.0);
    w.channels[1] = channel_waves(s, wheelbase, 0.0025, 8.0, 50.0);
    // The rails' level difference over the 1.5 m between them: 1.5 mm rms
    // (2.5 until 2026-11-15; a tester: the roll is very small).
    w.channels[2] = channel_waves(s, wheelbase, 0.0015, 6.0, 35.0);
    return w;
}

[[nodiscard]] float smoothstep(const float from, const float to, const float x) {
    const float t = std::clamp((x - from) / (to - from), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

// How much of the line's errors aside reaches the body at `speed` m/s.
[[nodiscard]] float lateral_follow(const float speed) { return smoothstep(1.5f, 15.0f, speed); }

// Generalized coordinates q: lateral x, vertical y, longitudinal z, roll
// (the top towards the lateral axis), pitch (the front up), yaw (the front
// towards the lateral axis). A point on the body at longitudinal offset z_b
// and at height -h (the suspension) moves by:
//   lateral:  x_b = x + z_b * yaw - h * roll
//   vertical: y_b = y + z_b * pitch
//   along:    z_b = z + h * pitch
// Each bogie has half of the suspension's stiffness and damping along the
// three axes and the roll pair; the body's inertia is its mass and its
// moments about the roll, pitch and yaw axes.
struct System {
    static constexpr int dof = 6;
    double k[dof][dof]{};
    double c[dof][dof]{};
    double inv_m[dof]{};
    double mass{1000.0};
    double half_base{7.5};
    double height{suspension_height};
};

using Jacobian = std::array<double, System::dof>;

void add_spring(System& system, const Jacobian& j, const double stiffness, const double damping) {
    for (int i = 0; i < System::dof; ++i) {
        for (int l = 0; l < System::dof; ++l) {
            system.k[i][l] += stiffness * j[i] * j[l];
            system.c[i][l] += damping * j[i] * j[l];
        }
    }
}

void build_system(const BodyModes& modes, const float base, System& system) {
    system = {};
    system.mass = (std::max)(static_cast<double>(modes.mass), 1000.0);
    const double m = system.mass;
    const double roll_inertia = (std::max)(static_cast<double>(modes.roll_inertia), 1.0);
    const double pitch_inertia = (std::max)(static_cast<double>(modes.pitch_inertia), 1.0);
    const double yaw_inertia = (std::max)(static_cast<double>(modes.yaw_inertia), 1.0);
    system.inv_m[0] = system.inv_m[1] = system.inv_m[2] = 1.0 / m;
    system.inv_m[3] = 1.0 / roll_inertia;
    system.inv_m[4] = 1.0 / pitch_inertia;
    system.inv_m[5] = 1.0 / yaw_inertia;
    system.half_base = (std::max)(static_cast<double>(base), 2.0) * 0.5;
    system.height = modes.suspension_height > 0.01f ? modes.suspension_height : suspension_height;
    const double h = system.height;
    const double offsets[2] = {system.half_base, -system.half_base};
    for (int b = 0; b < 2; ++b) {
        const double z = offsets[b];
        const Jacobian lateral{1.0, 0.0, 0.0, -h, 0.0, z};
        const Jacobian vertical{0.0, 1.0, 0.0, 0.0, z, 0.0};
        const Jacobian longitudinal{0.0, 0.0, 1.0, 0.0, h, 0.0};
        const Jacobian roll{0.0, 0.0, 0.0, 1.0, 0.0, 0.0};
        add_spring(system, lateral, 0.5 * modes.lateral_stiffness, 0.5 * modes.lateral_damping);
        add_spring(system, vertical, 0.5 * modes.vertical_stiffness, 0.5 * modes.vertical_damping);
        add_spring(system, longitudinal, 0.5 * modes.longitudinal_stiffness, 0.5 * modes.longitudinal_damping);
        add_spring(system, roll, 0.5 * modes.roll_stiffness, 0.5 * modes.roll_damping);
    }
}

} // namespace

TrackIrregularity track_irregularity(const std::uint32_t node, const double length, const double offset) {
    return bogie_irregularity(node, length, offset, 0.0);
}

TrackIrregularity bogie_irregularity(const std::uint32_t node, const double length, const double offset, const double wheelbase) {
    const double edge = (std::min)(offset, length - offset);
    if (!(edge > 0.0)) return {};
    double fade = (std::min)(edge / taper, 1.0);
    fade = fade * fade * (3.0 - 2.0 * fade);
    const auto& w = node_waves(node, wheelbase);
    const double scale = fade;
    TrackIrregularity result;
    result.vertical = static_cast<float>(channel_at(w.channels[0], offset) * scale);
    result.lateral = static_cast<float>(channel_at(w.channels[1], offset) * scale);
    result.cross_level = static_cast<float>(channel_at(w.channels[2], offset) * scale / 1.5);
    return result;
}

float joint_depth(const std::uint32_t node, const double index) {
    Sequence s{(static_cast<std::uint64_t>(node) << 24) ^ static_cast<std::uint64_t>(static_cast<std::int64_t>(index) * 2654435761ll) ^ 0x10147ull};
    return static_cast<float>(0.0012 + 0.0026 * s.unit());
}

BodyModes body_modes(const formats::WagonDefinition& wagon, const float mass, const std::uint64_t seed) {
    Sequence s{seed};
    const auto spread = [&](const double amount) { return 1.0 + amount * (2.0 * s.unit() - 1.0); };
    const double m = (std::max)(static_cast<double>(mass), 1000.0);
    const double length = wagon.length > 0.0f ? std::clamp(static_cast<double>(wagon.length), 6.0, 60.0) : 20.0;
    const double width = wagon.width > 0.0f ? std::clamp(static_cast<double>(wagon.width), 1.5, 4.0) : 3.0;
    // Tall shape bounds include roof gear and pantographs; the body's own
    // height is what the roll inertia needs.
    const double height = wagon.height > 0.0f ? std::clamp(static_cast<double>(wagon.height), 2.4, 4.2) : 3.5;

    double bounce_hz = 1.5;
    double bounce_zeta = 0.2;
    // Lateral natural frequency relative to the bounce (it is softer than
    // the vertical pair); roll sits a little below the bounce as the body
    // rolls about a centre below it.
    double sway_ratio = 0.8;
    double roll_ratio = 0.85;
    double lateral_zeta = 0.42;
    double roll_zeta = 0.4;
    switch (wagon.kind) {
    case formats::WagonKind::passenger:
        bounce_hz = 1.1;
        bounce_zeta = 0.34;
        sway_ratio = 0.8;
        roll_ratio = 0.85;
        lateral_zeta = 0.45;
        roll_zeta = 0.4;
        break;
    case formats::WagonKind::engine:
        // A locomotive's secondary suspension is stiffer and better damped
        // than a passenger car's.
        bounce_hz = 1.45;
        bounce_zeta = 0.45;
        sway_ratio = 0.9;
        roll_ratio = 0.9;
        lateral_zeta = 0.5;
        roll_zeta = 0.5;
        break;
    case formats::WagonKind::freight:
        // Stiff, and lower when loaded.
        bounce_hz = std::clamp(2.3 * std::sqrt((std::max)(static_cast<double>(wagon.mass), 1000.0) / m), 1.3, 2.6);
        bounce_zeta = 0.23;
        sway_ratio = 0.8;
        roll_ratio = 0.9;
        lateral_zeta = 0.35;
        roll_zeta = 0.3;
        break;
    default:
        break;
    }

    // Vertical pair: the car's own springs and dampers in N/m and N*s/m
    // (held to a suspension's range, not an RTS oscillator's); an absent
    // field falls back to the kind. Unlike RTS's default mass * 30 /
    // mass * 1.25, a real file's damping is kept rather than raised to a
    // floor (EP20: 2.8e5 gives zeta 0.11, the old floor made it 0.24).
    double k_vertical{};
    if (wagon.frame_spring_stiffness > 0.0) {
        k_vertical = wagon.frame_spring_stiffness;
        const double f = std::clamp(std::sqrt(k_vertical / m) / (2.0 * pi), 0.5, 3.5);
        k_vertical = m * std::pow(2.0 * pi * f, 2.0);
    } else {
        const double f = bounce_hz * spread(0.08);
        k_vertical = m * std::pow(2.0 * pi * f, 2.0);
    }
    double c_vertical{};
    if (wagon.frame_spring_damping > 0.0) {
        const double zeta = std::clamp(wagon.frame_spring_damping / (2.0 * std::sqrt(k_vertical * m)), 0.05, 1.2);
        c_vertical = 2.0 * zeta * std::sqrt(k_vertical * m);
    } else {
        const double zeta = std::clamp(bounce_zeta * spread(0.15), 0.05, 1.2);
        c_vertical = 2.0 * zeta * std::sqrt(k_vertical * m);
    }
    // Every car's springs differ a little (manufacturing), so cars of one
    // kind do not swing in step.
    k_vertical *= spread(0.04);
    c_vertical *= spread(0.08);
    const double omega_v = std::sqrt(k_vertical / m);

    // Lateral and longitudinal pairs, in N/m and N*s/m: only the vertical
    // pair is in the content, so their stiffness follows the bounce
    // frequency and the kind; roll stiffness follows the body's roll
    // inertia and its frequency; longitudinal is its own (2 Hz).
    const double k_lateral = k_vertical * sway_ratio * sway_ratio;
    const double c_lateral = 2.0 * lateral_zeta * std::sqrt(k_lateral * m) * spread(0.08);
    const double k_longitudinal = m * std::pow(2.0 * pi * 2.0 * spread(0.05), 2.0);
    const double c_longitudinal = 2.0 * 0.35 * std::sqrt(k_longitudinal * m) * spread(0.08);

    const double roll_inertia = m * (width * width + height * height) / 12.0;
    const double pitch_inertia = m * length * length / 12.0;
    const double yaw_inertia = m * (length * length + width * width) / 12.0;
    const double k_roll = roll_inertia * std::pow(roll_ratio * omega_v, 2.0);
    const double c_roll = 2.0 * roll_zeta * std::sqrt(k_roll * roll_inertia) * spread(0.08);

    BodyModes modes;
    modes.mass = static_cast<float>(m);
    modes.roll_inertia = static_cast<float>(roll_inertia);
    modes.pitch_inertia = static_cast<float>(pitch_inertia);
    modes.yaw_inertia = static_cast<float>(yaw_inertia);
    modes.lateral_stiffness = static_cast<float>(k_lateral);
    modes.vertical_stiffness = static_cast<float>(k_vertical);
    modes.longitudinal_stiffness = static_cast<float>(k_longitudinal);
    modes.lateral_damping = static_cast<float>(c_lateral);
    modes.vertical_damping = static_cast<float>(c_vertical);
    modes.longitudinal_damping = static_cast<float>(c_longitudinal);
    modes.roll_stiffness = static_cast<float>(k_roll);
    modes.roll_damping = static_cast<float>(c_roll);
    modes.suspension_height = suspension_height;
    modes.hunting_wavelength = static_cast<float>(16.0 + 12.0 * s.unit());
    modes.hunting_amplitude = static_cast<float>(0.005 * (wagon.kind == formats::WagonKind::engine ? 0.6 : 1.0) *
                                                 (0.7 + 0.6 * s.unit()));
    modes.swell_length = static_cast<float>(120.0 + 220.0 * s.unit());
    return modes;
}

void step_body(BodyMotion& motion, const BodyModes& modes, const float dt) {
    auto& in = motion.input;
    if (!motion.started) {
        motion.last[0] = in.bogie[0];
        motion.last[1] = in.bogie[1];
        motion.started = true;
    }
    const float base = (std::max)(in.base, 2.0f);
    const float v = in.speed;

    System system;
    build_system(modes, base, system);
    const double h_suspension = system.height;

    double q[System::dof] = {motion.shift[0], motion.shift[1], motion.shift[2],
                             motion.turn[0], motion.turn[1], motion.turn[2]};
    double rate[System::dof] = {motion.shift_rate[0], motion.shift_rate[1], motion.shift_rate[2],
                                motion.turn_rate[0], motion.turn_rate[1], motion.turn_rate[2]};

    // Kicks at the bogies: a joint or a junction under one end pitches the
    // body, under both lifts it; a lateral one yaws and sways it. These are
    // velocity changes at the bogie points, mapped onto the body's axes.
    {
        const double down = static_cast<double>(in.kick_vertical[0]) + in.kick_vertical[1];
        rate[1] -= down * 0.5;
        rate[4] += (static_cast<double>(in.kick_vertical[1]) - in.kick_vertical[0]) / base;
        const double side = static_cast<double>(in.kick_lateral[0]) + in.kick_lateral[1];
        rate[0] += side * 0.5;
        rate[5] += (static_cast<double>(in.kick_lateral[0]) - in.kick_lateral[1]) / base;
    }

    // The bogies' hunting: from 5 m/s it grows to its full size at 25 m/s,
    // swelling and fading along the way; the rear bogie at its own phase
    // and a slightly longer wave.
    const double hunting = static_cast<double>(modes.hunting_amplitude) * smoothstep(5.0f, 25.0f, v);
    const double swell_angle = 2.0 * pi * motion.travelled / (std::max)(modes.swell_length, 1.0f) +
                               static_cast<double>(motion.seed % 628) * 0.01;
    const double swell_wave = 0.5 + 0.5 * std::sin(swell_angle);
    const double swell = 0.35 + 0.65 * swell_wave * swell_wave;
    const double wavelengths[2] = {(std::max)(static_cast<double>(modes.hunting_wavelength), 4.0),
                                   (std::max)(static_cast<double>(modes.hunting_wavelength), 4.0) * 1.04};
    // The line's errors aside: at walking pace the wheelsets take them in
    // their play in the gauge, and they reach the body as the speed grows
    // (none to some 5 km/h, 3 % at 10, a fifth at 20, half at 30, all from
    // 54 km/h).
    const double follow = lateral_follow(v);
    // The curve's lateral acceleration and the train's pull/brake are body
    // forces at the centre of mass; the suspension's levers turn them into
    // roll (outwards in a curve) and pitch (the front up under power, down
    // under braking).
    const double pull = std::clamp(static_cast<double>(in.lateral_acceleration), -2.5, 2.5);
    const double acceleration = std::clamp(static_cast<double>(in.acceleration), -5.0, 5.0);
    double external[System::dof]{};
    external[0] = -system.mass * pull;
    external[2] = -system.mass * acceleration;

    constexpr int steps = 8;
    const double h = static_cast<double>(dt) / steps;
    const auto at = [&](const int k, const float f) {
        TrackIrregularity t;
        t.vertical = motion.last[k].vertical + (in.bogie[k].vertical - motion.last[k].vertical) * f;
        t.lateral = motion.last[k].lateral + (in.bogie[k].lateral - motion.last[k].lateral) * f;
        t.cross_level = motion.last[k].cross_level + (in.bogie[k].cross_level - motion.last[k].cross_level) * f;
        return t;
    };
    for (int j = 0; j < steps; ++j) {
        const float f0 = static_cast<float>(j) / steps;
        const float f1 = static_cast<float>(j + 1) / steps;
        const TrackIrregularity a0 = at(0, f0), b0 = at(1, f0), a1 = at(0, f1), b1 = at(1, f1);
        double u[3][2]{};  // base displacement per bogie: lateral, vertical, cross level
        double ud[3][2]{}; // its rate
        for (int b = 0; b < 2; ++b) {
            const TrackIrregularity& now = b == 0 ? a1 : b1;
            const TrackIrregularity& then = b == 0 ? a0 : b0;
            const double hunt_rate = 2.0 * pi * v / wavelengths[b];
            motion.hunting[b] += static_cast<float>(hunt_rate * h);
            if (motion.hunting[b] > static_cast<float>(pi)) motion.hunting[b] -= static_cast<float>(2.0 * pi);
            const double y = hunting * swell * std::sin(motion.hunting[b]);
            const double y_rate = hunting * swell * std::cos(motion.hunting[b]) * hunt_rate;
            u[0][b] = now.lateral * follow + y;
            ud[0][b] = (now.lateral - then.lateral) * follow / h + y_rate;
            u[1][b] = now.vertical;
            ud[1][b] = (now.vertical - then.vertical) / h;
            u[2][b] = now.cross_level;
            ud[2][b] = (now.cross_level - then.cross_level) / h;
        }
        double force[System::dof] = {external[0], external[1], external[2], external[3], external[4], external[5]};
        for (int b = 0; b < 2; ++b) {
            const double z = b == 0 ? system.half_base : -system.half_base;
            const double f_lateral = 0.5 * (modes.lateral_stiffness * u[0][b] + modes.lateral_damping * ud[0][b]);
            const double f_vertical = 0.5 * (modes.vertical_stiffness * u[1][b] + modes.vertical_damping * ud[1][b]);
            const double f_roll = 0.5 * (modes.roll_stiffness * u[2][b] + modes.roll_damping * ud[2][b]);
            // J_x * f_lateral, J_y * f_vertical, J_roll * f_roll.
            force[0] += f_lateral;
            force[3] += -h_suspension * f_lateral + f_roll;
            force[5] += z * f_lateral;
            force[1] += f_vertical;
            force[4] += z * f_vertical;
        }
        double acceleration_q[System::dof]{};
        for (int i = 0; i < System::dof; ++i) {
            double f = force[i];
            for (int l = 0; l < System::dof; ++l)
                f -= system.k[i][l] * q[l] + system.c[i][l] * rate[l];
            acceleration_q[i] = f * system.inv_m[i];
        }
        for (int i = 0; i < System::dof; ++i) rate[i] += acceleration_q[i] * h;
        for (int i = 0; i < System::dof; ++i) q[i] += rate[i] * h;
    }

    // The bump stops.
    const double limits[System::dof] = {0.06, 0.05, 0.05, 0.05, 0.02, 0.01};
    for (int i = 0; i < System::dof; ++i) {
        if (q[i] > limits[i]) {
            q[i] = limits[i];
            if (rate[i] > 0.0) rate[i] = 0.0;
        } else if (q[i] < -limits[i]) {
            q[i] = -limits[i];
            if (rate[i] < 0.0) rate[i] = 0.0;
        }
    }
    for (int axis = 0; axis < 3; ++axis) {
        motion.shift[axis] = static_cast<float>(q[axis]);
        motion.shift_rate[axis] = static_cast<float>(rate[axis]);
        motion.turn[axis] = static_cast<float>(q[axis + 3]);
        motion.turn_rate[axis] = static_cast<float>(rate[axis + 3]);
    }

    // The throws and knocks, in sub-steps short enough for their
    // frequencies. A knock: a start at a size's pace (the spring's first
    // swing peaks at about the size). A throw: the bogie's end pushed aside
    // and back smoothly (a raised cosine) under a stiff, well damped spring:
    // no step in the body's speed, so no blow.
    {
        constexpr float two_pi = 2.0f * static_cast<float>(pi);
        constexpr float throw_w = two_pi * 2.5f, throw_zeta = 0.65f;
        constexpr float knock_w = two_pi * 7.0f, knock_zeta = 0.5f;
        for (int k = 0; k < 2; ++k) {
            if (in.throw_lateral[k] != 0.0f) {
                motion.push[k] = in.throw_lateral[k];
                motion.push_length[k] = (std::max)(in.throw_time, 0.05f);
                motion.push_clock[k] = 0.0f;
            }
            motion.knocked_rate[k] += 1.83f * knock_w * in.knock[k];
        }
        constexpr int fast_steps = 20;
        const float fh = dt / static_cast<float>(fast_steps);
        for (int j = 0; j < fast_steps; ++j) {
            for (int k = 0; k < 2; ++k) {
                float pushed = 0.0f, pushed_rate = 0.0f;
                if (motion.push_length[k] > 0.0f) {
                    const float length = motion.push_length[k];
                    const float phase = two_pi * motion.push_clock[k] / length;
                    pushed = motion.push[k] * 0.5f * (1.0f - std::cos(phase));
                    pushed_rate = motion.push[k] * 0.5f * two_pi / length * std::sin(phase);
                    motion.push_clock[k] += fh;
                    if (motion.push_clock[k] >= length) motion.push_length[k] = 0.0f;
                }
                motion.jolt_rate[k] +=
                    (-throw_w * throw_w * (motion.jolt[k] - pushed) - 2.0f * throw_zeta * throw_w * (motion.jolt_rate[k] - pushed_rate)) * fh;
                motion.jolt[k] += motion.jolt_rate[k] * fh;
                motion.knocked_rate[k] += (-knock_w * knock_w * motion.knocked[k] - 2.0f * knock_zeta * knock_w * motion.knocked_rate[k]) * fh;
                motion.knocked[k] += motion.knocked_rate[k] * fh;
            }
        }
        for (int k = 0; k < 2; ++k) {
            if (std::abs(motion.jolt[k]) < 1e-7f && std::abs(motion.jolt_rate[k]) < 1e-6f) motion.jolt[k] = motion.jolt_rate[k] = 0.0f;
            if (std::abs(motion.knocked[k]) < 1e-7f && std::abs(motion.knocked_rate[k]) < 1e-6f) motion.knocked[k] = motion.knocked_rate[k] = 0.0f;
        }
    }
    // The pose: aside by the ends' mean, yawed by their difference; down by
    // the knocks' mean, pitched (the front down) by theirs; a little roll
    // with the throw.
    for (int axis = 0; axis < 3; ++axis) {
        motion.pose_shift[axis] = motion.shift[axis];
        motion.pose_turn[axis] = motion.turn[axis];
    }
    motion.pose_shift[0] += 0.5f * (motion.jolt[0] + motion.jolt[1]);
    motion.pose_turn[2] += (motion.jolt[0] - motion.jolt[1]) / base;
    motion.pose_turn[0] += 0.25f * 0.5f * (motion.jolt[0] + motion.jolt[1]);
    motion.pose_shift[1] -= 0.5f * (motion.knocked[0] + motion.knocked[1]);
    motion.pose_turn[1] += (motion.knocked[1] - motion.knocked[0]) / base;

    motion.last[0] = in.bogie[0];
    motion.last[1] = in.bogie[1];
    motion.travelled += v * dt;
    if (motion.travelled > 1.0e6f) motion.travelled -= 1.0e6f;
    for (int k = 0; k < 2; ++k) {
        in.kick_vertical[k] = 0.0f;
        in.kick_lateral[k] = 0.0f;
        in.throw_lateral[k] = 0.0f;
        in.knock[k] = 0.0f;
    }
}

void settle_body(BodyMotion& motion) {
    const auto& in = motion.input;
    const float base = (std::max)(in.base, 2.0f);
    // step_body's still pose with no speed (so none of the line's errors
    // aside reaches it), no curve, pull or hunting: the vertical pair puts
    // the body on the levels of the two bogies, the roll pair on their cross
    // level, and the lateral pair follows the shifted centre of mass h*roll
    // below it.
    const float follow = lateral_follow(0.0f);
    const float x[2] = {in.bogie[0].lateral * follow, in.bogie[1].lateral * follow};
    const float y[2] = {in.bogie[0].vertical, in.bogie[1].vertical};
    const float roll[2] = {in.bogie[0].cross_level, in.bogie[1].cross_level};
    const float mean_x = (x[0] + x[1]) * 0.5f;
    const float mean_roll = (roll[0] + roll[1]) * 0.5f;
    motion.shift[0] = mean_x + suspension_height * mean_roll;
    motion.shift[1] = (y[0] + y[1]) * 0.5f;
    motion.shift[2] = 0.0f;
    motion.turn[0] = mean_roll;
    motion.turn[1] = (y[0] - y[1]) / base;
    motion.turn[2] = (x[0] - x[1]) / base;
    for (int axis = 0; axis < 3; ++axis) {
        motion.shift_rate[axis] = motion.turn_rate[axis] = 0.0f;
        motion.pose_shift[axis] = motion.shift[axis];
        motion.pose_turn[axis] = motion.turn[axis];
    }
    for (int k = 0; k < 2; ++k) {
        motion.jolt[k] = motion.jolt_rate[k] = motion.push[k] = motion.push_length[k] = motion.push_clock[k] = 0.0f;
        motion.knocked[k] = motion.knocked_rate[k] = 0.0f;
        motion.last[k] = in.bogie[k];
    }
    motion.started = true;
}

void reverse_body(BodyMotion& motion) {
    // The lateral and the longitudinal axes turn about; roll and pitch with
    // them, the yaw stays.
    for (auto* values : {motion.shift, motion.shift_rate}) {
        values[0] = -values[0];
        values[2] = -values[2];
    }
    for (auto* values : {motion.turn, motion.turn_rate}) {
        values[0] = -values[0];
        values[1] = -values[1];
    }
    std::swap(motion.hunting[0], motion.hunting[1]);
    for (auto* pair : {motion.last, motion.input.bogie}) {
        std::swap(pair[0], pair[1]);
        for (int k = 0; k < 2; ++k) {
            pair[k].lateral = -pair[k].lateral;
            pair[k].cross_level = -pair[k].cross_level;
        }
    }
    std::swap(motion.input.kick_vertical[0], motion.input.kick_vertical[1]);
    std::swap(motion.input.kick_lateral[0], motion.input.kick_lateral[1]);
    motion.input.kick_lateral[0] = -motion.input.kick_lateral[0];
    motion.input.kick_lateral[1] = -motion.input.kick_lateral[1];
    std::swap(motion.input.throw_lateral[0], motion.input.throw_lateral[1]);
    motion.input.throw_lateral[0] = -motion.input.throw_lateral[0];
    motion.input.throw_lateral[1] = -motion.input.throw_lateral[1];
    std::swap(motion.input.knock[0], motion.input.knock[1]);
    // The ends swap; aside is the other way.
    std::swap(motion.jolt[0], motion.jolt[1]);
    std::swap(motion.jolt_rate[0], motion.jolt_rate[1]);
    std::swap(motion.push[0], motion.push[1]);
    std::swap(motion.push_length[0], motion.push_length[1]);
    std::swap(motion.push_clock[0], motion.push_clock[1]);
    for (int k = 0; k < 2; ++k) {
        motion.jolt[k] = -motion.jolt[k];
        motion.jolt_rate[k] = -motion.jolt_rate[k];
        motion.push[k] = -motion.push[k];
    }
    std::swap(motion.knocked[0], motion.knocked[1]);
    std::swap(motion.knocked_rate[0], motion.knocked_rate[1]);
    // The pose follows the next step; until then the springs alone, turned.
    for (int axis = 0; axis < 3; ++axis) {
        motion.pose_shift[axis] = motion.shift[axis];
        motion.pose_turn[axis] = motion.turn[axis];
    }
}

} // namespace openrts::simulation
