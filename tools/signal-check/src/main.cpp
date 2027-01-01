// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// openrts-signal-check <installation root> [route...] [--asm <file>] [--dump <file>] [--run [consist]]
//
// For each route (all routes by default): reads sigcfg.dat, compiles its
// script files as RTS does, and checks the world signals against the
// configuration and the track database. With --asm the compiled scripts of
// the (single) route are compared line by line with RTS's own text assembly
// (sigscr.dat.asm, written by RTS with SignalScriptsGenerateAsm); --dump
// writes openRTS's assembly for comparison. --run builds the signal system
// on the track network, evaluates every head with no train, then drives a
// consist from each route path's start and reports the signals it meets.
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <vector>

#include <openrts/assets/route_content.hpp>
#include <openrts/core/core.hpp>
#include <openrts/core/installation.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/formats/ace_file.hpp>
#include <openrts/formats/route_world.hpp>
#include <openrts/formats/signal_config.hpp>
#include <openrts/formats/signal_script.hpp>
#include <openrts/formats/rolling_stock.hpp>
#include <openrts/formats/shape_binary.hpp>
#include <openrts/formats/shape_file.hpp>
#include <openrts/formats/track_database.hpp>
#include <openrts/formats/train_path.hpp>
#include <openrts/simulation/signal_reading.hpp>
#include <openrts/simulation/signals.hpp>
#include <openrts/simulation/track_network.hpp>
#include <openrts/simulation/train.hpp>

namespace {

using namespace openrts;

// RTS writes UTF-16 LE without a BOM; ASCII is all the assembly contains.
std::string read_utf16_ascii(const std::string& path) {
    std::ifstream file(core::utf8_path(path), std::ios::binary);
    std::string bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    std::size_t start = (bytes.size() >= 2 && static_cast<unsigned char>(bytes[0]) == 0xFF && static_cast<unsigned char>(bytes[1]) == 0xFE) ? 2 : 0;
    std::string text;
    for (std::size_t i = start; i + 1 < bytes.size(); i += 2) {
        const auto c = static_cast<unsigned char>(bytes[i]) | (static_cast<unsigned char>(bytes[i + 1]) << 8);
        text.push_back(c < 0x80 ? static_cast<char>(c) : '?');
    }
    return text;
}

std::vector<std::string> lines(const std::string& text) {
    std::vector<std::string> result;
    std::size_t start = 0;
    while (start <= text.size()) {
        auto end = text.find("\r\n", start);
        if (end == std::string::npos) end = text.size();
        result.push_back(text.substr(start, end - start));
        if (end == text.size()) break;
        start = end + 2;
    }
    return result;
}

int compare_assembly(const std::string& ours, const std::string& reference_path) {
    const auto reference = read_utf16_ascii(reference_path);
    if (reference.empty()) {
        std::printf("  --asm: cannot read %s\n", reference_path.c_str());
        return 1;
    }
    const auto a = lines(ours);
    const auto b = lines(reference);
    std::size_t differences = 0;
    for (std::size_t i = 0; i < (std::max)(a.size(), b.size()); ++i) {
        const auto& x = i < a.size() ? a[i] : std::string("<end>");
        const auto& y = i < b.size() ? b[i] : std::string("<end>");
        if (x == y) continue;
        if (differences < 10) std::printf("  line %zu: openRTS '%s' | RTS '%s'\n", i + 1, x.c_str(), y.c_str());
        ++differences;
    }
    std::printf("  assembly vs RTS: %zu lines, %zu differ\n", b.size(), differences);
    return differences == 0 ? 0 : 1;
}

// --head N: print one head's links and script inputs after the first update.
std::optional<std::uint32_t> debug_head;

const char* aspect_name(float state) {
    return formats::to_string(static_cast<formats::SignalAspect>(std::clamp(static_cast<int>(state), 0, 9)));
}

int run_route(const core::Vfs& vfs, const core::VirtualPath& route, const formats::SignalConfig& config,
              const formats::SignalScriptFile& scripts, std::vector<formats::WorldObjectPlacement> placements,
              const std::string& consist_name) {
    std::string error;
    auto network = simulation::TrackNetwork::load(vfs, route, &error);
    if (!network) {
        std::printf("  run: network: %s\n", error.c_str());
        return 1;
    }
    auto shared_config = std::make_shared<formats::SignalConfig>(config);
    auto shared_scripts = std::make_shared<formats::SignalScriptFile>(scripts);
    simulation::SignalSystem signals(*network, shared_config, shared_scripts, placements);
    // The same system evaluating every head every step: the results must match.
    simulation::SignalSystem reference(*network, shared_config, shared_scripts, std::move(placements));
    reference.set_full_evaluation(true);
    std::size_t mismatches = 0;
    const auto compare = [&] {
        for (std::size_t h = 0; h < signals.heads().size(); ++h) {
            const auto& a = signals.heads()[h];
            const auto& b = reference.heads()[h];
            // Heads whose runs read stale locals depend on how often they ran.
            if (signals.stats().always_run_heads && signals.reads_stale(static_cast<std::uint32_t>(h))) continue;
            if (const auto x = simulation::reading_of(a), y = simulation::reading_of(b); x.state != y.state || x.draw_state != y.draw_state) ++mismatches;
        }
    };
    const auto start = std::chrono::steady_clock::now();
    signals.update({}, simulation::train_step);
    reference.update({}, simulation::train_step);
    compare();
    if (debug_head && *debug_head < signals.heads().size()) {
        const auto h = *debug_head;
        const auto& head = signals.heads()[h];
        std::printf("  head %u: type %s, item %u, node %u at %.1f %s, aspect %s draw %.0f\n", h,
                    head.type ? head.type->name.c_str() : "?", head.track_item, head.node, head.offset,
                    head.forward ? "forward" : "backward", aspect_name(simulation::reading_of(head).state), simulation::reading_of(head).draw_state);
        for (const auto& [junction, branch] : head.links) {
            const auto* state = network->junction(junction);
            std::printf("    link: junction %u branch %u (selected %u, main %u)\n", junction, branch,
                        state ? state->selected : 99u, state ? state->main_route : 99u);
        }
        std::printf("    route_set %d, block_state %d\n", signals.route_set(h, 0), signals.block_state(h, 0));
        const auto& items = network->database().items;
        if (head.track_item < items.size()) {
            for (const auto& dir : items[head.track_item].signal_directions) {
                std::printf("    TrSignalDir: junction %u values %u %u %u\n", dir.junction, dir.values[0], dir.values[1], dir.values[2]);
            }
        }
    }
    const auto first_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    std::map<std::string, int> by_aspect;
    for (const auto& head : signals.heads()) ++by_aspect[aspect_name(simulation::reading_of(head).state)];
    std::printf("  run: %zu heads, %zu always-run, %zu without script, %zu unplaced; first evaluation %.1f ms\n",
                signals.stats().heads, signals.stats().always_run_heads, signals.stats().without_script,
                signals.stats().unplaced, first_ms);
    std::printf("  aspects with no train:");
    for (const auto& [name, count] : by_aspect) std::printf(" %s %d", name.c_str(), count);
    std::printf("\n");
    signals.update({}, simulation::train_step);
    reference.update({}, simulation::train_step);
    compare();
    std::printf("  second step: %zu free runs\n", signals.stats().free_runs);

    const auto consist = formats::load_consist(vfs, consist_name);
    if (!consist.ok()) {
        std::printf("  run: consist %s: %s\n", consist_name.c_str(), consist.error.c_str());
        return 0;
    }
    std::vector<formats::WagonDefinition> stock;
    stock.reserve(consist.entries.size());
    std::vector<simulation::CarSetup> cars;
    for (const auto& entry : consist.entries) {
        stock.push_back(formats::load_wagon(vfs, entry.folder, entry.name, entry.engine));
        cars.push_back({.definition = &stock.back(), .flipped = entry.flipped});
    }
    std::size_t path_count = 0;
    for (const auto& path : formats::load_train_paths(vfs, route)) {
        if (!path.ok()) continue;
        // The every-step reference is slow on large routes: compare on the
        // first paths, drive the others with the changed-only system alone.
        const bool with_reference = path_count++ < 3;
        const auto start_point = path.points[path.nodes.front().point].position;
        const auto location = network->locate({.tile_x = start_point.tile_x, .tile_z = start_point.tile_z,
                                               .x = start_point.x, .y = start_point.y, .z = start_point.z},
                                              20.0);
        if (!location) continue;
        simulation::Train train(cars);
        simulation::TrackTraveller front(*network, location->node, location->offset, true);
        front.move(train.length());
        if (!train.place(*network, front.node(), front.offset(), front.forward(), &error)) continue;
        auto driver = simulation::attach_keyboard_driver(train);
        if (!driver) return 0;
        driver->reverser = 1;
        driver->throttle = driver->notches / 3;
        const simulation::Train* list[] = {&train};
        std::size_t passed = 0, at_danger = 0, steps = 0, free_runs = 0, chain_runs = 0;
        std::size_t white_marker_steps = 0, distance_steps = 0;
        double run_ms = 0.0;
        std::string first_seen;
        for (int i = 0; i < 20 * 180; ++i) {
            train.step();
            const auto t0 = std::chrono::steady_clock::now();
            signals.update(list, simulation::train_step);
            run_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            if (with_reference) {
                reference.update(list, simulation::train_step);
                compare();
            }
            ++steps;
            free_runs += signals.stats().free_runs;
            chain_runs += signals.stats().chain_runs;
            // A DISTANCE head at RESTRICTING before the first train signal
            // (the КЛУБ's white marker, klub.cpp): seen this step.
            {
                bool seen = false;
                for (const auto& p : signals.positions(train, true)) {
                    if (p.flags & 1u) break;
                    if ((p.flags & 2u) && p.aspect[1] == 2) seen = true;
                }
                if (seen) ++white_marker_steps;
                bool has_distance = false;
                for (const auto& p : signals.positions(train, true)) has_distance = has_distance || (p.flags & 2u);
                if (has_distance) ++distance_steps;
            }
            const auto ahead = signals.ahead(train);
            if (first_seen.empty() && ahead.valid) {
                first_seen = std::string(formats::to_string(ahead.aspect)) + " at "
                    + std::to_string(static_cast<int>(ahead.distance)) + " m";
            }
            for (const auto& pass : signals.take_passes()) {
                ++passed;
                if (pass.at_danger()) ++at_danger;
            }
            // Obey: brake for a stop aspect within 400 m.
            if (ahead.valid && ahead.aspect <= formats::SignalAspect::stop_and_proceed && ahead.distance < 400.0) {
                driver->throttle = 0;
                driver->brake = simulation::DriverHandles::BrakeHandle::emergency;
            }
            if (train.speed() == 0.0 && driver->brake == simulation::DriverHandles::BrakeHandle::emergency && i > 200) break;
        }
        std::printf("  path %s: a white marker before the train signal %zu steps, a DISTANCE head ahead %zu\n", path.file.c_str(), white_marker_steps, distance_steps);
        std::printf("  path %s: first signal %s; passed %zu (%zu at danger); %.1f km/h at the end; %.3f ms/step, "
                    "%.1f free + %.1f chain runs/step\n",
                    path.file.c_str(), first_seen.empty() ? "none" : first_seen.c_str(), passed, at_danger,
                    train.speed() * 3.6, run_ms / static_cast<double>(steps),
                    static_cast<double>(free_runs) / static_cast<double>(steps),
                    static_cast<double>(chain_runs) / static_cast<double>(steps));
    }
    std::printf("  changed-only vs every-step evaluation: %zu head-step mismatches\n", mismatches);
    return mismatches == 0 ? 0 : 1;
}

} // namespace

int main(int argc, char** argv) {
    core::Utf8CommandLine command_line(argc, argv);
    core::utf8_console();
    if (argc < 2) {
        std::fprintf(stderr, "usage: openrts-signal-check <installation root> [route...] [--asm <file>] [--dump <file>]\n");
        return 2;
    }
    const std::filesystem::path root = core::utf8_path(argv[1]);
    std::vector<std::string> routes;
    std::string asm_reference;
    std::string dump;
    bool list_shunting = false;
    bool run = false;
    std::string consist_name = "1,5VL10k-1654+943b";
    for (int i = 2; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--head" && i + 1 < argc) {
            debug_head = static_cast<std::uint32_t>(std::stoul(argv[++i]));
            run = true;
        } else if (arg == "--run") {
            run = true;
            if (i + 1 < argc && argv[i + 1][0] != '-') consist_name = argv[++i];
        } else if (arg == "--lenses" && i + 1 < argc) {
            // Every signal shape of a route: the lights whose Position lies
            // behind a surface of the shape within 15 cm towards where the
            // lens faces (the glass in front of the light quad, which the
            // viewer then draws in front of it: SignalView::lens_front).
            core::Vfs shape_vfs;
            core::mount_installation(shape_vfs, root, core::load_installation_config(root));
            shape_vfs.build_index();
            const std::string route_name = argv[++i];
            const auto route = *core::VirtualPath::parse("ROUTES/" + route_name);
            const auto config = formats::load_signal_config(shape_vfs, route);
            if (!config.ok()) {
                std::printf("sigcfg: %s\n", config.error.c_str());
                return 1;
            }
            const auto lower = [](std::string s) {
                for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                return s;
            };
            std::size_t shapes_checked = 0, lights_checked = 0, lights_behind = 0, lights_turned = 0;
            for (const auto& shape : config.shapes) {
                std::optional<core::VirtualPath> file;
                for (const auto* folder : {"SHAPES", "../../GLOBAL/SHAPES"}) {
                    const auto candidate = route.resolve(std::string(folder) + "/" + shape.file);
                    if (candidate && shape_vfs.exists(*candidate)) {
                        file = candidate;
                        break;
                    }
                }
                if (!file) continue;
                const auto body = formats::load_binary_shape_body(shape_vfs, *file);
                if (!body.ok()) continue;
                const auto model = formats::parse_binary_shape_model(*body.body);
                ++shapes_checked;
                std::vector<std::array<float, 3>> triangles;
                for (const auto& draw : model.draws) {
                    if (draw.level != 0) continue;
                    for (std::uint32_t k = 0; k < draw.index_count; ++k) {
                        const auto index = model.indices[draw.first_index + k];
                        if (index >= model.vertices.size()) break;
                        std::array<float, 3> p{model.vertices[index].position[0], model.vertices[index].position[1], model.vertices[index].position[2]};
                        for (std::int32_t m = draw.matrix_index, guard = 0; m >= 0 && static_cast<std::size_t>(m) < model.matrices.size() && guard < 64; ++guard) {
                            const auto& v = model.matrices[static_cast<std::size_t>(m)].values;
                            p = {p[0] * v[0] + p[1] * v[3] + p[2] * v[6] + v[9], p[0] * v[1] + p[1] * v[4] + p[2] * v[7] + v[10],
                                 p[0] * v[2] + p[1] * v[5] + p[2] * v[8] + v[11]};
                            m = static_cast<std::size_t>(m) < model.hierarchy.size() ? model.hierarchy[static_cast<std::size_t>(m)] : -1;
                        }
                        triangles.push_back(p);
                    }
                    triangles.resize(triangles.size() / 3 * 3);
                }
                std::set<std::string> done;
                for (const auto& sub : shape.sub_objects) {
                    if (sub.kind != formats::SignalSubObjectKind::signal_head) continue;
                    const auto* type = config.find_type(sub.signal_type);
                    if (!type) continue;
                    std::array<float, 3> offset{};
                    for (const auto& matrix : model.matrices) {
                        if (lower(matrix.name) == lower(sub.name)) {
                            offset = {matrix.values[9], matrix.values[10], matrix.values[11]};
                            break;
                        }
                    }
                    for (const auto& light : type->lights) {
                        if (light.radius <= 0.02f) continue; // "No Light"
                        const float x = offset[0] - light.position[0];
                        const float y = light.position[1] + offset[1];
                        const float z = offset[2] - light.position[2];
                        const auto key = type->name + "/" + std::to_string(light.index) + "/" + std::to_string(x) + "/" + std::to_string(y);
                        if (!done.insert(key).second) continue;
                        ++lights_checked;
                        // Every lens faces -Z in shape space (RTS's one-sided
                        // light quad, SignalView::lens_front); the viewer took
                        // the side of z until 2026-11-15, which turned these.
                        if (z > 0.0f) {
                            ++lights_turned;
                            std::printf("  %-40s %-28s light %u (%s): z %+.3f, faced +Z before\n", shape.file.c_str(), type->name.c_str(),
                                        light.index, light.colour.c_str(), z);
                        }
                        const float toward = -1.0f;
                        float front = z;
                        for (std::size_t t = 0; t + 2 < triangles.size(); t += 3) {
                            const auto& a = triangles[t];
                            const auto& b = triangles[t + 1];
                            const auto& c = triangles[t + 2];
                            const float det = (b[0] - a[0]) * (c[1] - a[1]) - (c[0] - a[0]) * (b[1] - a[1]);
                            if (std::fabs(det) < 1e-9f) continue;
                            const float wb = ((x - a[0]) * (c[1] - a[1]) - (c[0] - a[0]) * (y - a[1])) / det;
                            const float wc = ((b[0] - a[0]) * (y - a[1]) - (x - a[0]) * (b[1] - a[1])) / det;
                            const float wa = 1.0f - wb - wc;
                            if (wa < 0.0f || wb < 0.0f || wc < 0.0f) continue;
                            const float hit = wa * a[2] + wb * b[2] + wc * c[2];
                            const float ahead = (hit - z) * toward;
                            if (ahead > 0.0f && ahead <= 0.15f && (hit - front) * toward > 0.0f) front = hit;
                        }
                        if (front != z) {
                            ++lights_behind;
                            std::printf("  %-40s %-28s light %u (%s): %3ld mm behind the glass\n", shape.file.c_str(), type->name.c_str(), light.index,
                                        light.colour.c_str(), std::lround(std::fabs(front - z) * 1000.0f));
                        }
                    }
                }
            }
            std::printf("%zu shapes, %zu lights, %zu behind a surface, %zu with z above 0 (faced +Z before)\n", shapes_checked,
                        lights_checked, lights_behind, lights_turned);
            return 0;
        } else if (arg == "--rays" && i + 3 < argc) {
            // Debug: rays along +Z through a shape at "x:y,x:y,..." (shape
            // space, root): every surface met, its z, draw, shader, and the
            // texture's alpha there (what stands in front of a light quad).
            // --rays <shape> <texture folder> <points>
            core::Vfs shape_vfs;
            core::mount_installation(shape_vfs, root, core::load_installation_config(root));
            shape_vfs.build_index();
            const auto body = formats::load_binary_shape_body(shape_vfs, *core::VirtualPath::parse(argv[++i]));
            const auto folder = *core::VirtualPath::parse(argv[++i]);
            const std::string points = argv[++i];
            if (!body.ok()) return 1;
            const auto model = formats::parse_binary_shape_model(*body.body);
            std::map<std::size_t, formats::AceDecodeResult> images;
            const auto alpha_at = [&](const std::uint32_t prim_state, const float u, const float v) -> int {
                if (prim_state >= model.primitive_states.size()) return -1;
                const auto& state = model.primitive_states[prim_state];
                if (state.texture_count == 0 || state.texture_index >= model.textures.size()) return -1;
                const auto image = model.textures[state.texture_index].image_index;
                if (image >= model.images.size()) return -1;
                auto [it, inserted] = images.try_emplace(image);
                if (inserted) {
                    if (const auto file = folder.resolve(model.images[image].filename().string())) it->second = formats::decode_ace_rgba(shape_vfs, *file);
                }
                if (!it->second.ok()) return -2;
                const auto& picture = *it->second.image;
                const auto wrap = [](const float t) { return t - std::floor(t); };
                const auto px = (std::min)(static_cast<std::uint32_t>(wrap(u) * static_cast<float>(picture.width)), picture.width - 1);
                const auto py = (std::min)(static_cast<std::uint32_t>(wrap(v) * static_cast<float>(picture.height)), picture.height - 1);
                return picture.pixels[(static_cast<std::size_t>(py) * picture.width + px) * 4 + 3];
            };
            const auto to_root = [&](std::int32_t m, std::array<float, 3> p) {
                for (int guard = 0; m >= 0 && guard < 64; ++guard) {
                    const auto& v = model.matrices[static_cast<std::size_t>(m)].values;
                    p = {p[0] * v[0] + p[1] * v[3] + p[2] * v[6] + v[9], p[0] * v[1] + p[1] * v[4] + p[2] * v[7] + v[10],
                         p[0] * v[2] + p[1] * v[5] + p[2] * v[8] + v[11]};
                    m = static_cast<std::size_t>(m) < model.hierarchy.size() ? model.hierarchy[static_cast<std::size_t>(m)] : -1;
                }
                return p;
            };
            std::size_t start = 0;
            while (start < points.size()) {
                auto end = points.find(',', start);
                if (end == std::string::npos) end = points.size();
                const auto item = points.substr(start, end - start);
                start = end + 1;
                const auto colon = item.find(':');
                if (colon == std::string::npos) continue;
                const float x = std::stof(item.substr(0, colon));
                const float y = std::stof(item.substr(colon + 1));
                std::printf("ray x %.3f y %.3f:\n", x, y);
                std::vector<std::tuple<float, std::size_t, std::uint32_t, float, float>> hits;
                for (std::size_t d = 0; d < model.draws.size(); ++d) {
                    const auto& draw = model.draws[d];
                    if (draw.level != 0) continue;
                    for (std::uint32_t k = 0; k + 2 < draw.index_count; k += 3) {
                        const auto& a = model.vertices[model.indices[draw.first_index + k]];
                        const auto& b = model.vertices[model.indices[draw.first_index + k + 1]];
                        const auto& c = model.vertices[model.indices[draw.first_index + k + 2]];
                        const auto pa = to_root(draw.matrix_index, {a.position[0], a.position[1], a.position[2]});
                        const auto pb = to_root(draw.matrix_index, {b.position[0], b.position[1], b.position[2]});
                        const auto pc = to_root(draw.matrix_index, {c.position[0], c.position[1], c.position[2]});
                        const float det = (pb[0] - pa[0]) * (pc[1] - pa[1]) - (pc[0] - pa[0]) * (pb[1] - pa[1]);
                        if (std::fabs(det) < 1e-9f) continue;
                        const float wb = ((x - pa[0]) * (pc[1] - pa[1]) - (pc[0] - pa[0]) * (y - pa[1])) / det;
                        const float wc = ((pb[0] - pa[0]) * (y - pa[1]) - (x - pa[0]) * (pb[1] - pa[1])) / det;
                        const float wa = 1.0f - wb - wc;
                        if (wa < 0.0f || wb < 0.0f || wc < 0.0f) continue;
                        hits.emplace_back(wa * pa[2] + wb * pb[2] + wc * pc[2], d, draw.primitive_state_index,
                                          wa * a.uv[0] + wb * b.uv[0] + wc * c.uv[0], wa * a.uv[1] + wb * b.uv[1] + wc * c.uv[1]);
                    }
                }
                std::sort(hits.begin(), hits.end());
                for (const auto& [z, d, prim, u, v] : hits) {
                    const auto shader = prim < model.primitive_states.size() && model.primitive_states[prim].shader_index < model.shader_names.size()
                                            ? model.shader_names[model.primitive_states[prim].shader_index]
                                            : std::string("?");
                    std::printf("  z %7.3f  draw %zu prim %u %-14s uv %.3f %.3f alpha %d\n", z, d, prim, shader.c_str(), u, v, alpha_at(prim, u, v));
                }
            }
            return 0;
        } else if (arg == "--shape" && i + 1 < argc) {
            // Debug: a shape's matrices (names and translations).
            core::Vfs shape_vfs;
            core::mount_installation(shape_vfs, root, core::load_installation_config(root));
            shape_vfs.build_index();
            const auto body = formats::load_binary_shape_body(shape_vfs, *core::VirtualPath::parse(argv[++i]));
            if (!body.ok()) return 1;
            const auto model = formats::parse_binary_shape_model(*body.body);
            for (std::size_t m = 0; m < model.matrices.size(); ++m) {
                const auto& v = model.matrices[m].values;
                std::printf("%2zu %-20s parent %2d  t %7.3f %7.3f %7.3f  x(%5.2f %5.2f %5.2f) y(%5.2f %5.2f %5.2f)\n", m,
                            model.matrices[m].name.c_str(), m < model.hierarchy.size() ? model.hierarchy[m] : -9, v[9], v[10],
                            v[11], v[0], v[1], v[2], v[3], v[4], v[5]);
            }
            // Root-space extent of the geometry above 2 m (the heads), by node.
            const auto node_world = [&](std::int32_t m) {
                // (x, y, z) -> root, through the hierarchy (row-vector matrices).
                return [&, m](float x, float y, float z) {
                    auto current = m;
                    for (int guard = 0; current >= 0 && guard < 64; ++guard) {
                        const auto& v = model.matrices[static_cast<std::size_t>(current)].values;
                        const float nx = x * v[0] + y * v[3] + z * v[6] + v[9];
                        const float ny = x * v[1] + y * v[4] + z * v[7] + v[10];
                        const float nz = x * v[2] + y * v[5] + z * v[8] + v[11];
                        x = nx; y = ny; z = nz;
                        current = static_cast<std::size_t>(current) < model.hierarchy.size() ? model.hierarchy[static_cast<std::size_t>(current)] : -1;
                    }
                    return std::array<float, 3>{x, y, z};
                };
            };
            float lo[3] = {1e9f, 1e9f, 1e9f}, hi[3] = {-1e9f, -1e9f, -1e9f};
            for (const auto& draw : model.draws) {
                if (draw.level != 0) continue;
                const auto transform = node_world(draw.matrix_index);
                for (std::uint32_t k = 0; k < draw.index_count; ++k) {
                    const auto& vertex = model.vertices[model.indices[draw.first_index + k]];
                    const auto p = transform(vertex.position[0], vertex.position[1], vertex.position[2]);
                    if (p[1] < 2.0f) continue;
                    for (int a = 0; a < 3; ++a) {
                        lo[a] = (std::min)(lo[a], p[a]);
                        hi[a] = (std::max)(hi[a], p[a]);
                    }
                }
            }
            // Per 0.3 m height band, the z extent of geometry near x = 0
            // (lenses, hoods, mast) to see which side the heads face.
            for (float band = 0.0f; band < 9.0f; band += 0.3f) {
                float zlo = 1e9f, zhi = -1e9f, xlo = 1e9f, xhi = -1e9f;
                for (const auto& draw : model.draws) {
                    if (draw.level != 0) continue;
                    const auto transform = node_world(draw.matrix_index);
                    for (std::uint32_t k = 0; k < draw.index_count; ++k) {
                        const auto& vertex = model.vertices[model.indices[draw.first_index + k]];
                        const auto p = transform(vertex.position[0], vertex.position[1], vertex.position[2]);
                        if (p[1] < band || p[1] >= band + 0.3f) continue;
                        xlo = (std::min)(xlo, p[0]);
                        xhi = (std::max)(xhi, p[0]);
                        if (std::abs(p[0]) > 0.1f) continue;
                        zlo = (std::min)(zlo, p[2]);
                        zhi = (std::max)(zhi, p[2]);
                    }
                }
                if (xlo < xhi) std::printf("  y %.1f..%.1f: x %.2f..%.2f, z near x=0 %.2f..%.2f\n", band, band + 0.3f, xlo, xhi, zlo, zhi);
            }
            for (std::size_t s = 0; s < model.primitive_states.size(); ++s) {
                const auto& state = model.primitive_states[s];
                std::printf("prim state %zu: shader %s, alpha test %u, z mode %u, texture slot %u, flags %08x\n", s,
                            state.shader_index < model.shader_names.size() ? model.shader_names[state.shader_index].c_str() : "?",
                            state.alpha_test_mode, state.z_buffer_mode, state.texture_index, state.flags);
            }
            for (std::size_t s = 0; s < model.primitive_states.size(); ++s) {
                const auto& state = model.primitive_states[s];
                if (state.vertex_state_index >= 0 && static_cast<std::size_t>(state.vertex_state_index) < model.vertex_states.size()) {
                    const auto& vs = model.vertex_states[static_cast<std::size_t>(state.vertex_state_index)];
                    std::printf("prim state %zu: vertex state %d flags %08x matrix %d light material %d\n", s,
                                state.vertex_state_index, vs.flags, vs.matrix_index, vs.light_material_index);
                }
            }
            for (std::size_t di = 0; di < model.draws.size(); ++di) {
                const auto& draw = model.draws[di];
                std::printf("draw %zu: prim state %u, matrix %d, %u triangles\n", di, draw.primitive_state_index,
                            draw.matrix_index, draw.index_count / 3);
            }
            {
                // Vertex normal spread: are they really per face?
                std::map<std::array<int, 3>, std::size_t> directions;
                float longest = 0.0f, shortest = 1e9f;
                for (const auto& vertex : model.vertices) {
                    const float x = vertex.normal[0], y = vertex.normal[1], z = vertex.normal[2];
                    const float length = std::sqrt(x * x + y * y + z * z);
                    longest = (std::max)(longest, length);
                    shortest = (std::min)(shortest, length);
                    ++directions[{static_cast<int>(std::lround(x * 2)), static_cast<int>(std::lround(y * 2)), static_cast<int>(std::lround(z * 2))}];
                }
                std::printf("normals: %zu vertices, length %.3f..%.3f, %zu coarse directions\n", model.vertices.size(), shortest, longest,
                            directions.size());
                for (const auto& [key, count] : directions) {
                    std::printf("  (%d %d %d)/2: %zu\n", key[0], key[1], key[2], count);
                }
            }
            // Coplanar overlaps: triangles of different draw ranges lying in
            // the same plane and overlapping (z-fighting in any renderer).
            {
                struct Tri {
                    std::array<float, 3> p[3];
                    std::array<float, 3> n;
                    float d;
                    std::size_t draw;
                };
                std::vector<Tri> tris;
                for (std::size_t di = 0; di < model.draws.size(); ++di) {
                    const auto& draw = model.draws[di];
                    if (draw.level != 0) continue;
                    const auto transform = node_world(draw.matrix_index);
                    for (std::uint32_t k = 0; k + 2 < draw.index_count; k += 3) {
                        Tri tri{};
                        for (int c = 0; c < 3; ++c) {
                            const auto& v = model.vertices[model.indices[draw.first_index + k + c]];
                            tri.p[c] = transform(v.position[0], v.position[1], v.position[2]);
                        }
                        const float ax = tri.p[1][0] - tri.p[0][0], ay = tri.p[1][1] - tri.p[0][1], az = tri.p[1][2] - tri.p[0][2];
                        const float bx = tri.p[2][0] - tri.p[0][0], by = tri.p[2][1] - tri.p[0][1], bz = tri.p[2][2] - tri.p[0][2];
                        float nx = ay * bz - az * by, ny = az * bx - ax * bz, nz = ax * by - ay * bx;
                        const float len = std::sqrt(nx * nx + ny * ny + nz * nz);
                        if (len < 1e-6f) continue;
                        tri.n = {nx / len, ny / len, nz / len};
                        tri.d = tri.n[0] * tri.p[0][0] + tri.n[1] * tri.p[0][1] + tri.n[2] * tri.p[0][2];
                        tri.draw = di;
                        tris.push_back(tri);
                    }
                }
                std::map<std::pair<std::size_t, std::size_t>, std::size_t> pairs;
                std::map<std::pair<std::size_t, std::size_t>, float> gaps;
                for (std::size_t ti = 0; ti < tris.size(); ++ti) {
                    for (std::size_t j = ti + 1; j < tris.size(); ++j) {
                        const auto& a = tris[ti];
                        const auto& b = tris[j];
                        if (a.draw == b.draw) continue;
                        const float dot = a.n[0] * b.n[0] + a.n[1] * b.n[1] + a.n[2] * b.n[2];
                        if (std::abs(dot) < 0.999f) continue;
                        // b's vertices on a's plane, and b's centroid inside a's bounds.
                        bool coplanar = true;
                        for (int c = 0; c < 3; ++c) {
                            const float dist = a.n[0] * b.p[c][0] + a.n[1] * b.p[c][1] + a.n[2] * b.p[c][2] - a.d;
                            if (std::abs(dist) > 0.002f) coplanar = false;
                        }
                        if (!coplanar) continue;
                        std::array<float, 3> centre{};
                        for (int c = 0; c < 3; ++c)
                            for (int e = 0; e < 3; ++e) centre[e] += b.p[c][e] / 3.0f;
                        bool inside = true;
                        for (int e = 0; e < 3; ++e) {
                            const float low = (std::min)({a.p[0][e], a.p[1][e], a.p[2][e]}) - 0.001f;
                            const float high = (std::max)({a.p[0][e], a.p[1][e], a.p[2][e]}) + 0.001f;
                            if (centre[e] < low || centre[e] > high) inside = false;
                        }
                        if (inside) {
                            ++pairs[{a.draw, b.draw}];
                            float worst = 0.0f;
                            for (int c = 0; c < 3; ++c) {
                                worst = (std::max)(worst, std::abs(a.n[0] * b.p[c][0] + a.n[1] * b.p[c][1] + a.n[2] * b.p[c][2] - a.d));
                            }
                            auto& gap = gaps[{a.draw, b.draw}];
                            gap = (std::max)(gap, worst);
                        }
                    }
                }
                for (const auto& [key, count] : pairs) {
                    const auto& da = model.draws[key.first];
                    const auto& db = model.draws[key.second];
                    std::printf("coplanar: draw %zu (prim state %u, matrix %d) x draw %zu (prim state %u, matrix %d): %zu triangles\n",
                                key.first, da.primitive_state_index, da.matrix_index, key.second, db.primitive_state_index,
                                db.matrix_index, count);
                    std::printf("  largest plane gap %.5f m; z bias %.3f / %.3f\n", gaps[key],
                                model.primitive_states[da.primitive_state_index].z_bias,
                                model.primitive_states[db.primitive_state_index].z_bias);
                }
            }
            std::printf("geometry above 2 m: x %.2f..%.2f  y %.2f..%.2f  z %.2f..%.2f\n", lo[0], hi[0], lo[1], hi[1], lo[2], hi[2]);
            for (std::size_t level = 0; level < (std::max)(model.level_distances.size(), std::size_t{1}); ++level) {
                std::size_t draws = 0, triangles = 0;
                for (const auto& draw : model.draws) {
                    if (draw.level != level) continue;
                    ++draws;
                    triangles += draw.index_count / 3;
                }
                std::printf("level %zu: up to %.0f m, %zu draws, %zu triangles\n", level,
                            level < model.level_distances.size() ? model.level_distances[level] : 0.0f, draws, triangles);
            }
            return 0;
        } else if (arg == "--asm" && i + 1 < argc) {
            asm_reference = argv[++i];
        } else if (arg == "--dump" && i + 1 < argc) {
            dump = argv[++i];
        } else if (arg == "--shunting") {
            list_shunting = true;
        } else {
            routes.push_back(arg);
        }
    }
    core::Vfs vfs;
    core::mount_installation(vfs, root, core::load_installation_config(root));
    vfs.build_index();
    if (routes.empty()) {
        for (const auto& entry : vfs.list(*core::VirtualPath::parse("ROUTES"))) {
            if (entry.directory && vfs.exists(*entry.path.resolve(std::string_view("sigcfg.dat")))) {
                routes.emplace_back(entry.path.filename());
            }
        }
    }

    int failures = 0;
    std::size_t total_scripts = 0, total_errors = 0, total_heads = 0;
    for (const auto& name : routes) {
        const auto route = *core::VirtualPath::parse("ROUTES/" + name);
        std::printf("%s\n", name.c_str());
        const auto config = formats::load_signal_config(vfs, route);
        if (!config.ok()) {
            std::printf("  sigcfg: %s\n", config.error.c_str());
            ++failures;
            continue;
        }
        const auto scripts = formats::load_signal_scripts(vfs, route, config);
        std::size_t errors = 0, stale = 0;
        std::map<std::string, int> builtins;
        for (const auto& script : scripts.scripts) {
            if (!script.ok()) ++errors;
            if (script.reads_stale_local) ++stale;
        }
        std::size_t without_script = 0;
        for (const auto& type : config.types) {
            if (!scripts.find(type.name)) ++without_script;
        }
        std::printf("  sigcfg: %zu types, %zu shapes, %zu light textures; %zu warnings\n", config.types.size(),
                    config.shapes.size(), config.light_textures.size(), config.warnings.size());
        std::printf("  scripts: %zu compiled, %zu with errors, %zu read a local before writing it, %zu types without a script\n",
                    scripts.scripts.size(), errors, stale, without_script);
        std::size_t shown = 0;
        for (const auto& message : scripts.messages) {
            if (shown++ < 8) std::printf("    %s\n", message.c_str());
        }
        if (scripts.messages.size() > 8) std::printf("    ... %zu messages\n", scripts.messages.size());
        total_scripts += scripts.scripts.size();
        total_errors += errors;

        // World signals against sigcfg and the TDB.
        const auto tdb = formats::load_track_database(vfs, route);
        std::size_t objects = 0, heads = 0, unknown_shape = 0, missing_item = 0, not_signal_item = 0, unknown_type = 0;
        std::vector<formats::WorldObjectPlacement> placements;
        // Those the cab's devices take for shunting signals (simulation::shunting_signal), by their heads' types.
        std::map<std::string, std::size_t> shunting;
        std::size_t shunting_count = 0;
        // Through the route's content: a built route's tiles are scenes.
        const auto content = assets::RouteContent::open(vfs, route);
        for (const auto& [_, tile_file] : content->world_tiles()) {
            const auto tile = content->read_world_tile(tile_file);
            for (const auto& object : tile.objects) {
                if (object.kind != formats::WorldObjectKind::signal) continue;
                ++objects;
                placements.push_back(object);
                const auto* shape = config.find_shape(core::path_text(object.shape_file.filename()));
                if (!shape) ++unknown_shape;
                std::vector<const formats::SignalType*> types;
                for (const auto& unit : object.signal_units) {
                    ++heads;
                    if (unit.track_item >= tdb.items.size()) {
                        ++missing_item;
                        continue;
                    }
                    const auto& item = tdb.items[unit.track_item];
                    if (item.kind != formats::TrackItemKind::signal) {
                        ++not_signal_item;
                        continue;
                    }
                    const auto* type = config.find_type(item.name);
                    if (!type) ++unknown_type;
                    types.push_back(type);
                }
                if (simulation::shunting_signal(types, config)) {
                    ++shunting_count;
                    auto key = core::path_text(object.shape_file.filename()) + ":";
                    for (const auto* type : types) key += " " + (type ? type->name : std::string("?"));
                    ++shunting[key];
                }
            }
        }
        total_heads += heads;
        std::printf("  world: %zu signals, %zu heads; %zu unknown shapes, %zu heads without a TDB item, %zu on a non-signal item, %zu of an unknown type\n",
                    objects, heads, unknown_shape, missing_item, not_signal_item, unknown_type);
        std::printf("  shunting signals by their lamps: %zu\n", shunting_count);
        if (list_shunting)
            for (const auto& [what, count] : shunting) std::printf("    %zu x %s\n", count, what.c_str());
        if (errors) ++failures;
        if (!dump.empty()) {
            std::ofstream(core::utf8_path(dump), std::ios::binary) << scripts.assembly();
            std::printf("  assembly written to %s\n", dump.c_str());
        }
        if (!asm_reference.empty()) failures += compare_assembly(scripts.assembly(), asm_reference);
        if (run) failures += run_route(vfs, route, config, scripts, std::move(placements), consist_name);
    }
    std::printf("total: %zu scripts, %zu with errors, %zu heads\n", total_scripts, total_errors, total_heads);
    return failures == 0 ? 0 : 1;
}
