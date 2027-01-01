// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "together.hpp"

#include <openrts/core/core.hpp>
#include <openrts/signalling/world.hpp>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <map>
#include <memory>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace openrts::tools {

namespace sg = signalling;

namespace {

// A line whose stretches run one way or the other and have no consent to ask: every departure can be set in one of the two.
std::shared_ptr<const sg::Infrastructure> open_line(const sg::Infrastructure& in, const bool turned) {
    auto copy = std::make_shared<sg::Infrastructure>(in);
    for (auto& stretch : copy->stretches)
        for (auto& track : stretch.tracks) {
            track.semi_automatic = false;
            if (turned) track.normal_dir = static_cast<std::int8_t>(-track.normal_dir);
        }
    return copy;
}

// By line of a file: "R <map>", "S <station>", "<route's key>\t<who it can stand with, a hex digit for four>".
struct Before {
    std::unordered_map<std::string, std::string> rows; // by station and key: the bits
    std::map<std::string, std::vector<std::string>> keys; // by station, in the matrix's order
};

char digit(const unsigned v) { return static_cast<char>(v < 10 ? '0' + v : 'a' + (v - 10)); }
bool bit(const std::string& hex, const std::size_t at) {
    if (at / 4 >= hex.size()) return false;
    const char c = hex[at / 4];
    const unsigned v = c <= '9' ? static_cast<unsigned>(c - '0') : static_cast<unsigned>(c - 'a') + 10u;
    return (v >> (at % 4)) & 1u;
}

Before read(const std::string& path, const std::string& map) {
    Before found;
    std::ifstream f(core::utf8_path(path), std::ios::binary);
    std::string line, station;
    bool mine = false;
    while (std::getline(f, line)) {
        if (line.rfind("R ", 0) == 0) mine = line.substr(2) == map;
        else if (!mine) continue;
        else if (line.rfind("S ", 0) == 0) station = line.substr(2);
        else if (const auto tab = line.find('\t'); tab != std::string::npos) {
            const auto key = line.substr(0, tab);
            found.rows[station + "\n" + key] = line.substr(tab + 1);
            found.keys[station].push_back(key);
        }
    }
    return found;
}

} // namespace

Together together_report(const sg::Infrastructure& in, const std::string& name, const std::string& out, const std::string& against, const bool list) {
    Together all;
    const auto began = std::chrono::steady_clock::now();
    const auto lines = {open_line(in, false), open_line(in, true)};
    struct Bench {
        std::unique_ptr<sg::World> world;
        std::shared_ptr<const sg::WorldCopy> empty;
    };
    std::vector<Bench> benches;
    for (const auto& line : lines) {
        Bench b;
        b.world = std::make_unique<sg::World>(line, sg::game_settings(), 1);
        b.empty = b.world->copy();
        benches.push_back(std::move(b));
    }
    std::ofstream file;
    if (!out.empty()) {
        file.open(core::utf8_path(out), std::ios::binary | std::ios::app);
        file << "R " << name << '\n';
    }
    const auto before = against.empty() ? Before{} : read(against, name);
    const auto asked = [&](const sg::RouteId id) {
        const auto& r = in.at(id);
        return sg::SetRoute{.start = r.start, .kind = r.kind, .route = id};
    };
    const sg::Actor server{0, 0, sg::Role::server, {}};
    const sg::Field field;
    std::uint64_t number = 0;
    for (const auto& station : in.stations) {
        const auto& ids = station.routes;
        const auto n = ids.size();
        if (n == 0) continue;
        all.routes += n;
        // What stands against each with nothing set: the direction of its stretch, in one of the two lines.
        std::vector<std::vector<sg::Reason>> alone[2];
        for (std::size_t w = 0; w < 2; ++w)
            for (const auto id : ids) alone[w].push_back(benches[w].world->preview(asked(id)).reasons);
        std::vector<std::vector<char>> with(n, std::vector<char>(n, 0));
        std::map<std::pair<std::size_t, std::size_t>, std::string> why; // of the pairs the file has as standing together
        std::vector<const std::string*> rows(n, nullptr);
        std::unordered_map<std::string, std::size_t> place; // in the file's matrix
        if (const auto it = before.keys.find(station.name); it != before.keys.end())
            for (std::size_t i = 0; i < it->second.size(); ++i) place[it->second[i]] = i;
        std::vector<std::size_t> column(n, ~std::size_t{0});
        for (std::size_t i = 0; i < n; ++i) {
            const auto& key = in.at(ids[i]).key;
            if (const auto it = before.rows.find(station.name + "\n" + key); it != before.rows.end()) rows[i] = &it->second;
            if (const auto it = place.find(key); it != place.end()) column[i] = it->second;
        }
        for (std::size_t i = 0; i < n; ++i) {
            const std::size_t w = alone[0][i].empty() ? 0 : 1;
            if (!alone[w][i].empty()) {
                ++all.never;
                if (list) std::printf("    never: %s: %s\n", in.at(ids[i]).key.c_str(), sg::describe(alone[w][i], in).c_str());
                continue;
            }
            auto& world = *benches[w].world;
            sg::Command c;
            c.id = ++number;
            c.actor = server;
            c.body = asked(ids[i]);
            world.submit(std::move(c));
            sg::TickOutput told;
            world.tick(field, told);
            for (std::size_t k = 0; k < n; ++k) {
                if (k == i) continue;
                auto reasons = world.preview(asked(ids[k])).reasons;
                std::erase_if(reasons, [&](const sg::Reason& r) { return std::find(alone[w][k].begin(), alone[w][k].end(), r) != alone[w][k].end(); });
                if (reasons.empty()) with[i][k] = 1;
                else if (rows[i] && column[k] != ~std::size_t{0} && bit(*rows[i], column[k])) why[{i, k}] = sg::describe(reasons, in);
            }
            world.assign(*benches[w].empty);
        }
        std::size_t here = 0, lost = 0, gained = 0, was = 0;
        std::map<std::string, std::size_t> kinds;
        for (std::size_t i = 0; i < n; ++i)
            for (std::size_t k = i + 1; k < n; ++k) {
                const bool now = with[i][k] && with[k][i];
                here += now;
                if (!rows[i] || !rows[k] || column[i] == ~std::size_t{0} || column[k] == ~std::size_t{0}) continue;
                const bool old = bit(*rows[i], column[k]) && bit(*rows[k], column[i]);
                was += old;
                if (now == old) continue;
                ++(now ? gained : lost);
                const auto a = why.find({i, k}), b = why.find({k, i});
                const auto text = now ? std::string("now together") : a != why.end() ? a->second : b != why.end() ? b->second : std::string("?");
                ++kinds[text];
                if (list) std::printf("    %s: %s | %s: %s\n", now ? "gained" : "lost", in.at(ids[i]).name.c_str(), in.at(ids[k]).name.c_str(), text.c_str());
            }
        all.pairs += n * (n - 1) / 2;
        all.together += here;
        all.lost += lost;
        all.gained += gained;
        if (lost + gained != 0) {
            std::printf("  %s: routes %zu, pairs together %zu, before %zu: lost %zu, gained %zu\n", station.name.c_str(), n, here, was, lost, gained);
            std::vector<std::pair<std::size_t, std::string>> most;
            for (const auto& [text, count] : kinds) most.emplace_back(count, text);
            std::sort(most.rbegin(), most.rend());
            for (std::size_t i = 0; i < most.size() && (list || i < 12); ++i) std::printf("      %zu: %s\n", most[i].first, most[i].second.c_str());
        }
        if (file.is_open()) {
            file << "S " << station.name << '\n';
            for (std::size_t i = 0; i < n; ++i) {
                std::string hex((n + 3) / 4, '0');
                for (std::size_t q = 0; q < hex.size(); ++q) {
                    unsigned v = 0;
                    for (std::size_t b = 0; b < 4 && q * 4 + b < n; ++b) v |= with[i][q * 4 + b] ? 1u << b : 0u;
                    hex[q] = digit(v);
                }
                file << in.at(ids[i]).key << '\t' << hex << '\n';
            }
        }
    }
    std::printf("%s: routes %zu (never set %zu), pairs of one station %zu, together %zu%s; %.1f s\n", name.c_str(), all.routes, all.never, all.pairs, all.together,
                against.empty() ? "" : ("; lost " + std::to_string(all.lost) + ", gained " + std::to_string(all.gained)).c_str(),
                std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count());
    return all;
}

} // namespace openrts::tools
