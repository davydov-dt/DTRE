// StillObjects::update (viewer/src/still_objects.hpp): tiles of a route come
// and go in every order, the editor changes one, the scene's origin moves,
// models come in, are made again and leave; each time what was brought over
// from the list before must be what a list made from nothing has, and so must
// what the renderer was told to keep (kept_runs(), carry_over(), each_gap()).
#include <cstdint>
#include <iostream>
#include <map>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include "still_objects.hpp"

namespace {

using namespace openrts;

struct Tile {
    std::uint64_t revision = 0;
    std::vector<renderer::StreamedInstance> instances;
};

bool same(const renderer::StillObject& a, const renderer::StillObject& b) {
    return a.model == b.model && a.transform == b.transform && a.static_flags == b.static_flags && a.transfer == b.transfer && a.forest == b.forest;
}

} // namespace

int main() {
    std::mt19937 random(20261225);
    const auto between = [&random](const int a, const int b) { return std::uniform_int_distribution<int>(a, b)(random); };
    const auto part = [&random](const float a, const float b) { return std::uniform_real_distribution<float>(a, b)(random); };

    constexpr int shape_count = 40;
    std::vector<core::VirtualPath> paths(1); // by the shape's number
    std::map<std::string, std::size_t> numbers;
    for (int k = 1; k <= shape_count; ++k) {
        paths.push_back(*core::VirtualPath::parse("SHAPES/s" + std::to_string(k) + ".s"));
        numbers[paths.back().key()] = static_cast<std::size_t>(k);
    }
    // The library: a shape's model (empty here, never drawn), in or not.
    std::vector<renderer::RenderModel> models(shape_count + 1);
    std::vector<renderer::ModelBounds> bounds(shape_count + 1);
    std::vector<bool> in(shape_count + 1, false);
    renderer::ModelLibrary::Changes library;
    viewer::StillObjects::Models asked{
        .find = [&](const core::VirtualPath& path) -> renderer::RenderModel* {
            const auto k = numbers.at(path.key());
            return in[k] ? &models[k] : nullptr;
        },
        .bounds = [&](const renderer::RenderModel& model) { return bounds[static_cast<std::size_t>(&model - models.data())]; },
    };
    const auto special = [](const renderer::StreamedInstance& instance) { return instance.uid % 11 == 0; };

    std::map<std::pair<int, int>, Tile> tiles;
    std::uint64_t revisions = 0;
    std::uint32_t uids = 0;
    formats::RoutePosition origin;
    const auto settle = [&](renderer::StreamedInstance& instance) {
        const auto& p = instance.position;
        instance.transform[3] = glm::vec4{static_cast<float>((p.tile_x - origin.tile_x) * 2048.0 + p.x - origin.x), static_cast<float>(p.y - origin.y),
                                          static_cast<float>((p.tile_z - origin.tile_z) * 2048.0 + p.z - origin.z), 1.0f};
    };
    const auto make = [&](const std::pair<int, int> key) {
        renderer::StreamedInstance made;
        made.shape = static_cast<std::uint32_t>(between(0, shape_count));
        made.source_path = paths[made.shape];
        made.position = {.tile_x = key.first, .tile_z = key.second, .x = part(-1024.0f, 1024.0f), .y = part(0.0f, 200.0f), .z = part(-1024.0f, 1024.0f)};
        made.transform = glm::mat4{glm::mat3{part(0.5f, 2.0f), part(-1.0f, 1.0f), 0.0f, 0.0f, part(0.5f, 2.0f), 0.0f, part(-1.0f, 1.0f), 0.0f, 1.0f}};
        made.kind = between(0, 5) == 0 ? formats::WorldObjectKind::forest : between(0, 5) == 0 ? formats::WorldObjectKind::transfer : formats::WorldObjectKind::static_object;
        made.uid = ++uids;
        made.static_flags = static_cast<std::uint32_t>(between(0, 1 << 20));
        settle(made);
        return made;
    };

    viewer::StillObjects brought;
    std::vector<renderer::StillObject> kept, kept_spare; // as the renderer keeps them
    int failures = 0;
    std::size_t carried = 0, worked = 0, looked = 0, moved = 0;
    for (int step = 0; step < 1500 && failures < 5; ++step) {
        bool anew = step == 0;
        // Some of these at once, as within one frame.
        for (int change = between(1, 3); change-- > 0;) {
            const int what = between(0, 99);
            const std::pair key{between(-2, 2), between(-2, 2)};
            const auto had = tiles.find(key);
            if (what < 30) { // a tile comes; now and then one of thousands, one of none
                if (had == tiles.end()) {
                    auto& tile = tiles[key];
                    tile.revision = ++revisions;
                    const int many = between(0, 9) == 0 ? 0 : between(0, 19) == 0 ? between(1500, 2500) : between(1, 60);
                    for (int k = 0; k < many; ++k) tile.instances.push_back(make(key));
                    anew = true;
                }
            } else if (what < 55) { // it goes
                if (had != tiles.end()) {
                    tiles.erase(had);
                    anew = true;
                }
            } else if (what < 65) { // the editor puts one, takes one away or moves one
                if (had != tiles.end()) {
                    auto& instances = had->second.instances;
                    const int how = between(0, 2);
                    if (how == 0 || instances.empty()) {
                        instances.push_back(make(key));
                    } else {
                        const auto at = static_cast<std::size_t>(between(0, static_cast<int>(instances.size()) - 1));
                        if (how == 1) instances.erase(instances.begin() + static_cast<std::ptrdiff_t>(at));
                        else instances[at] = make(key);
                    }
                    had->second.revision = ++revisions;
                    anew = true;
                }
            } else if (what < 70) { // the origin moves
                origin.x += static_cast<double>(between(-1000, 1000));
                origin.z += static_cast<double>(between(-1000, 1000));
                for (auto& [_, tile] : tiles)
                    for (auto& instance : tile.instances) settle(instance);
                anew = true;
            } else { // a model comes, is made again or leaves
                const auto k = static_cast<std::size_t>(between(1, shape_count));
                const auto other = [&] { return renderer::ModelBounds{.center = {part(-9.0f, 9.0f), part(0.0f, 9.0f), part(-9.0f, 9.0f)}, .radius = part(0.0f, 30.0f)}; };
                if (what < 93) {
                    in[k] = true;
                    if (between(0, 3) != 0) bounds[k] = other();
                    ++library.made;
                } else {
                    in[k] = false;
                    ++library.let_go;
                }
            }
        }
        std::vector<renderer::StreamedInstance> list;
        std::vector<renderer::VisibleTile> listed;
        for (const auto& [key, tile] : tiles) {
            listed.push_back({.tile_x = key.first, .tile_z = key.second, .revision = tile.revision, .first = list.size(), .count = tile.instances.size()});
            list.insert(list.end(), tile.instances.begin(), tile.instances.end());
        }
        const viewer::StillObjects::Listed now{.instances = list, .tiles = listed, .shapes = shape_count, .origin = origin, .library = library, .anew = anew};
        const auto& news = brought.update(now, asked, special);
        if (news.listed != anew) {
            std::cerr << "step " << step << ": the list's change is not told\n";
            ++failures;
        }
        if (news.listed) {
            renderer::carry_over(kept, kept_spare, list.size(), news.kept);
            std::size_t given = 0;
            renderer::each_gap(list.size(), news.kept, [&](const std::size_t first, const std::size_t many) {
                for (std::size_t k = first; k < first + many; ++k, ++given) kept[k] = given < news.fresh.size() ? news.fresh[given] : renderer::StillObject{};
            });
            if (given != news.fresh.size()) {
                std::cerr << "step " << step << ": " << news.fresh.size() << " worked out for " << given << " places\n";
                ++failures;
            }
            carried += list.size() - given;
            worked += given;
        }
        for (const auto k : news.placed) kept[k] = brought.object(k, list[k]);
        if (news.moved)
            for (const auto& run : news.kept)
                for (std::size_t k = run.to; k < run.to + run.count; ++k, ++moved) kept[k].transform[3] = list[k].transform[3];
        looked += news.placed.size();

        viewer::StillObjects nothing;
        auto whole = now;
        whole.anew = true;
        const auto& made = nothing.update(whole, asked, special);
        bool right = made.kept.empty() && made.fresh.size() == list.size() && kept.size() == list.size() && brought.models().size() == list.size()
                     && brought.spheres().size() == list.size();
        for (std::size_t k = 0; right && k < list.size(); ++k) {
            const auto &a = brought.spheres(), &b = nothing.spheres();
            right = brought.model(k) == nothing.model(k) && brought.special(k) == nothing.special(k) && a.x[k] == b.x[k] && a.y[k] == b.y[k] && a.z[k] == b.z[k]
                    && a.radius[k] == b.radius[k] && same(kept[k], made.fresh[k]) && same(kept[k], nothing.object(k, list[k]))
                    && kept[k].transform == list[k].transform;
            if (!right) std::cerr << "step " << step << ", place " << k << " of " << list.size() << ": not as made from nothing\n";
        }
        if (!right) {
            std::cerr << "step " << step << ": the lists differ\n";
            ++failures;
        }
    }
    if (carried == 0 || worked == 0 || looked == 0 || moved == 0) {
        std::cerr << "not everything was checked: carried " << carried << ", worked out " << worked << ", their models changed " << looked << ", moved " << moved << "\n";
        ++failures;
    }
    if (failures != 0) return 1;
    std::cout << "still objects: " << carried << " brought over, " << worked << " worked out, " << looked << " with another model, " << moved << " moved\n";
    return 0;
}
