// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// "Why does it show that" in a console's windows (include/openrts/dispatch/why_block.hpp).

#include <openrts/dispatch/why_block.hpp>

#include <openrts/ui/text.hpp>

#include <cstdlib>
#include <utility>

namespace openrts::dispatch {

namespace sg = signalling;
using ui::tr;

namespace {

[[nodiscard]] Node node_of(const sg::WhyLine& l) {
    Node n;
    n.text = std::string(sg::part_text(l.part)) + ": " + l.text;
    n.icon = l.verdict == sg::Verdict::met ? "ok" : l.verdict == sg::Verdict::unmet ? "fail" : l.verdict == sg::Verdict::unseen ? "warn" : "";
    return n;
}

} // namespace

Node why_node(const sg::Explanation& e, const WhyShown& shown, const std::string& before, std::string action) {
    Node root;
    root.text = before + e.summary;
    root.tone = e.open ? Tone::normal : Tone::warn;
    root.open = shown.open;
    root.action = std::move(action);
    for (const auto& l : e.lines) {
        Node n = node_of(l);
        if (l.object.kind != sg::ObjectRef::none && shown.can_show && shown.can_show(l.object)) {
            n.action = std::string(why_show) + std::to_string(static_cast<int>(l.object.kind)) + ":" + std::to_string(l.object.id) + ":" + std::to_string(l.object.track);
            n.selected = shown.object && *shown.object == l.object;
        }
        root.children.push_back(std::move(n));
    }
    return root;
}

std::vector<Block> why_blocks(const sg::Explanation& e, const WhyShown& shown) {
    std::vector<Block> blocks;
    if (e.summary.empty()) return blocks;
    Block heading;
    heading.kind = "heading";
    heading.text = tr("Why so?");
    blocks.push_back(std::move(heading));
    Block tree;
    tree.kind = "tree";
    tree.nodes.push_back(why_node(e, shown, {}, std::string(why_toggle)));
    blocks.push_back(std::move(tree));
    return blocks;
}

Block why_block(const sg::GameExplanation& e, const bool open) {
    Block tree;
    tree.kind = "tree";
    Node root;
    root.text = e.summary;
    root.open = open;
    root.action = why_game_toggle;
    for (const auto& l : e.lines) root.children.push_back(node_of(l));
    tree.nodes.push_back(std::move(root));
    return tree;
}

std::optional<sg::ObjectRef> why_object(const std::string_view action) {
    if (!action.starts_with(why_show)) return std::nullopt;
    const std::string text(action.substr(why_show.size()));
    char* end = nullptr;
    const auto kind = std::strtoul(text.c_str(), &end, 10);
    if (!end || *end != ':' || kind == 0 || kind > sg::ObjectRef::road) return std::nullopt;
    const auto id = std::strtoull(end + 1, &end, 10);
    if (!end || *end != ':') return std::nullopt;
    return sg::ObjectRef{static_cast<sg::ObjectRef::Kind>(kind), id, static_cast<std::uint8_t>(std::strtoul(end + 1, nullptr, 10))};
}

} // namespace openrts::dispatch
