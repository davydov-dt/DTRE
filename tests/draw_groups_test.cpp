// The main pass's draws kept between frames (renderer/src/draw_groups.hpp)
// against a plain frame's: the groups met, each with its count, sorted by
// their keys, whatever models come and go between the frames.
#include <algorithm>
#include <cstdint>
#include <iostream>
#include <iterator>
#include <map>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include "draw_groups.hpp"

namespace {

using openrts::renderer::detail::DrawGroupKey;
using openrts::renderer::detail::DrawGroups;

int failures = 0;

void check(const bool condition, const std::string& what) {
    if (!condition) {
        ++failures;
        std::cout << "FAIL: " << what << '\n';
    }
}

struct Model {
    std::uint64_t epoch = 0;
    std::map<std::uint32_t, std::uint32_t> groups; // by primitive
};

[[nodiscard]] bool same(const DrawGroupKey& x, const DrawGroupKey& y) { return !(x < y) && !(y < x); }

} // namespace

int main() {
    std::mt19937 random(20261225);
    const auto below = [&random](const std::uint32_t n) { return std::uniform_int_distribution<std::uint32_t>(0, n - 1)(random); };
    // Addresses to stand for the buffers, the bindings and the models.
    std::vector<int> places(4096);

    DrawGroups groups;
    std::map<std::uint32_t, Model> models; // by their place in `places`
    const auto key_of = [&places](const std::uint32_t model, const std::uint32_t draw) {
        return DrawGroupKey{.phase = static_cast<std::uint8_t>((model * 7 + draw) % 5),
                            .kind = static_cast<std::uint8_t>(model % 3),
                            .pipeline = static_cast<std::uint8_t>(draw % 4 == 0 ? 5 : 1),
                            .buffers = &places[model % 6],
                            .binding = &places[(model * 13 + draw) % 97],
                            .model = &places[model],
                            .draw = draw};
    };

    std::size_t walked = 0;
    for (int frame = 0; frame < 3000; ++frame) {
        // Now and then every number void (another way of drawing).
        if (frame % 701 == 700) groups.clear();
        // Models gone, some by another thread.
        for (std::uint32_t gone = below(4); gone > 0 && !models.empty(); --gone) {
            const auto it = std::next(models.begin(), below(static_cast<std::uint32_t>(models.size())));
            std::vector<std::uint32_t> ids;
            for (const auto& [_, id] : it->second.groups) ids.push_back(id);
            const auto epoch = it->second.epoch;
            if (frame % 5 == 0) {
                std::thread([&] { groups.let_go(epoch, ids); }).join();
            } else {
                groups.let_go(epoch, ids);
            }
            models.erase(it);
        }
        groups.begin();
        std::vector<std::pair<DrawGroupKey, std::uint32_t>> plain; // the key and the instances' count
        std::map<std::uint32_t, std::uint32_t> counts;             // by number
        for (std::uint32_t instance = below(300); instance > 0; --instance) {
            const auto which = below(400);
            auto& model = models[which];
            if (model.epoch != groups.epoch()) {
                model.groups.clear();
                model.epoch = groups.epoch();
            }
            for (std::uint32_t draw = 0; draw < 1 + which % 5; ++draw) {
                auto it = model.groups.find(draw);
                if (it == model.groups.end()) it = model.groups.emplace(draw, groups.add(key_of(which, draw))).first;
                groups.meet(it->second);
                if (counts[it->second]++ == 0) plain.emplace_back(key_of(which, draw), it->second);
            }
        }
        for (auto& [_, id] : plain) id = counts.at(id);
        std::sort(plain.begin(), plain.end(), [](const auto& x, const auto& y) { return x.first < y.first; });
        std::size_t at = 0;
        bool right = true;
        groups.walk([&](const std::uint32_t id, const DrawGroupKey& key, const std::uint32_t count) {
            right = right && id < groups.size() && at < plain.size() && same(key, plain[at].first) && count == plain[at].second;
            ++at;
        });
        walked += at;
        check(right && at == plain.size(), "frame " + std::to_string(frame) + ": the groups met, in their order, with their counts");
        if (failures > 5) break;
    }
    check(walked > 100000, "enough groups walked: " + std::to_string(walked));
    // The numbers of the models gone are given again.
    check(groups.size() < 20000, "the numbers do not grow without end: " + std::to_string(groups.size()));

    if (failures == 0) std::cout << "draw groups: ok, " << walked << " walked, " << groups.size() << " numbers\n";
    return failures == 0 ? 0 : 1;
}
