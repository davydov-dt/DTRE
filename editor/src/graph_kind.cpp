// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "graph_kind.hpp"

#include "anim_graph.hpp"

#include <openrts/core/virtual_path.hpp>

#include <algorithm>

namespace openrts::editor {

namespace {

[[nodiscard]] std::vector<GraphKind>& kinds() {
    static std::vector<GraphKind> all{animation_graph_kind()};
    return all;
}

} // namespace

std::span<const GraphKind> graph_kinds() { return kinds(); }

const GraphKind* graph_kind_of(const std::string_view file) {
    const auto low = core::fold_case(file);
    for (const auto& kind : kinds())
        if (low.ends_with(kind.extension)) return &kind;
    return nullptr;
}

void add_graph_kind(GraphKind kind) {
    auto& all = kinds();
    // (A graph that is open has its kind by the address: none is moved.)
    all.reserve(16);
    all.push_back(std::move(kind));
}

std::string GraphPlace::name() const {
    if (!file.empty()) {
        const auto text = file.filename().u8string();
        return std::string(text.begin(), text.end());
    }
    const auto& path = !source.empty() ? source : game;
    return path.substr(path.find_last_of("/\\") + 1);
}

std::string GraphPlace::key() const {
    if (!file.empty()) {
        std::error_code ec;
        const auto whole = std::filesystem::weakly_canonical(file, ec);
        const auto text = (ec ? file : whole).generic_u8string();
        return core::fold_case(std::string_view(reinterpret_cast<const char*>(text.data()), text.size()));
    }
    return core::fold_case(game);
}

} // namespace openrts::editor
