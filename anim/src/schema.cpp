// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/anim/schema.hpp>

namespace openrts::anim {

namespace {

using graph::LinkKind;
using graph::NodeKind;
using graph::ParameterType;
using graph::PropertyKind;
using graph::PropertyType;
using graph::Schema;

[[nodiscard]] Schema made() {
    const std::vector<ParameterType> numbers{ParameterType::real, ParameterType::integer};
    const std::vector<ParameterType> levels{ParameterType::real, ParameterType::integer, ParameterType::boolean};
    const std::vector<std::string> kinds{"clip", "blend1d", "blend2d", "machine", "random"};

    const PropertyType ground{.name = "ground_speed", .kind = PropertyKind::parameter, .label = "Speed over the ground", .unit = "m/s", .parameters = {ParameterType::real}};
    const PropertyType smooth{.name = "smooth", .kind = PropertyKind::real, .label = "Follow the parameter in", .unit = "s", .otherwise = graph::number(0.0), .min = 0.0, .max = 10.0};
    const PropertyType sync{.name = "sync", .kind = PropertyKind::boolean, .label = "Step together", .otherwise = graph::boolean(true)};

    Schema s;
    s.kind = std::string(graph_kind);
    s.label = "Animation";
    s.parameters = {ParameterType::real, ParameterType::integer, ParameterType::boolean, ParameterType::trigger};
    s.properties = {
        {.name = "masks", .kind = PropertyKind::records, .label = "Bone masks",
         .fields = {
             {.name = "name", .kind = PropertyKind::text, .label = "Name", .required = true},
             {.name = "bones", .kind = PropertyKind::texts, .label = "Bones with all that hangs on them", .required = true, .refers = "bone"},
             {.name = "without", .kind = PropertyKind::texts, .label = "But not these", .refers = "bone"},
             {.name = "soft", .kind = PropertyKind::integer, .label = "Bones the edge is spread over", .otherwise = graph::number(0.0), .min = 0.0, .max = 16.0},
         }},
    };

    s.nodes.push_back({
        .name = "clip",
        .label = "Clip",
        .group = "Poses",
        .properties = {
            {.name = "clip", .kind = PropertyKind::reference, .label = "Clip", .required = true, .refers = "clip"},
            {.name = "speed", .kind = PropertyKind::real, .label = "Speed", .otherwise = graph::number(1.0), .min = -10.0, .max = 10.0, .parameters = numbers, .or_parameter = true},
            {.name = "loop", .kind = PropertyKind::boolean, .label = "Loop"},
            {.name = "start", .kind = PropertyKind::real, .label = "Starts at", .otherwise = graph::number(0.0), .min = 0.0, .max = 1.0},
            {.name = "scatter", .kind = PropertyKind::boolean, .label = "Each starts at a place of its own", .otherwise = graph::boolean(false)},
            {.name = "spread", .kind = PropertyKind::real, .label = "Speed differs by", .otherwise = graph::number(0.0), .min = 0.0, .max = 0.9},
            ground,
            {.name = "travel", .kind = PropertyKind::text, .label = "Bone whose way over the ground is taken away", .refers = "bone"},
        },
    });
    s.nodes.push_back({
        .name = "blend1d",
        .label = "Blend by one number",
        .group = "Blends",
        .properties = {{.name = "x", .kind = PropertyKind::parameter, .label = "Parameter", .required = true, .parameters = numbers}, smooth, sync, ground},
        .contains = kinds,
        .child_properties = {{.name = "value", .kind = PropertyKind::real, .label = "At", .required = true}},
        .least = 1,
        .place_by = "value",
    });
    s.nodes.push_back({
        .name = "blend2d",
        .label = "Blend by two numbers",
        .group = "Blends",
        .properties = {
            {.name = "x", .kind = PropertyKind::parameter, .label = "Parameter across", .required = true, .parameters = numbers},
            {.name = "y", .kind = PropertyKind::parameter, .label = "Parameter up", .required = true, .parameters = numbers},
            smooth, sync, ground,
        },
        .contains = kinds,
        .child_properties = {{.name = "value", .kind = PropertyKind::point, .label = "At", .required = true}},
        .least = 1,
        .place_by = "value",
    });
    s.nodes.push_back({
        .name = "machine",
        .label = "State machine",
        .group = "States and transitions",
        .properties = {{.name = "start", .kind = PropertyKind::node, .label = "Starts with"}},
        .contains = kinds,
        .child_properties = {
            {.name = "enter", .kind = PropertyKind::text, .label = "Event on entering"},
            {.name = "exit", .kind = PropertyKind::text, .label = "Event on leaving"},
        },
        .links = LinkKind{
            .name = "transition",
            .label = "Transition",
            .properties = {
                {.name = "when", .kind = PropertyKind::conditions, .label = "When all of these hold"},
                {.name = "after", .kind = PropertyKind::real, .label = "Not before this much of it was played", .min = 0.0, .max = 1000.0},
                {.name = "time", .kind = PropertyKind::real, .label = "Time", .unit = "s", .otherwise = graph::number(0.2), .min = 0.0, .max = 30.0},
                {.name = "curve", .kind = PropertyKind::choice, .label = "Course", .otherwise = graph::text("smooth"), .choices = {{"smooth", "Smooth"}, {"linear", "Even"}}},
                {.name = "sync", .kind = PropertyKind::boolean, .label = "Keep the step", .otherwise = graph::boolean(false)},
                {.name = "interrupt", .kind = PropertyKind::choice, .label = "May be broken off", .otherwise = graph::text("any"),
                 .choices = {{"any", "By any next transition"}, {"forced", "Only by one from any state"}, {"never", "Never"}}},
            },
            .from_any = true,
            .to_itself = true,
        },
        .least = 1,
    });
    s.nodes.push_back({
        .name = "random",
        .label = "One after another, by chance",
        .group = "States and transitions",
        .properties = {{.name = "time", .kind = PropertyKind::real, .label = "Crossfade", .unit = "s", .otherwise = graph::number(0.4), .min = 0.0, .max = 30.0}},
        .contains = kinds,
        .child_properties = {
            {.name = "chance", .kind = PropertyKind::real, .label = "Chance", .otherwise = graph::number(1.0), .min = 0.0, .max = 1000.0},
            {.name = "turns", .kind = PropertyKind::real, .label = "Times played", .otherwise = graph::number(1.0), .min = 0.05, .max = 1000.0},
            {.name = "enter", .kind = PropertyKind::text, .label = "Event on entering"},
            {.name = "exit", .kind = PropertyKind::text, .label = "Event on leaving"},
        },
        .least = 1,
    });

    // The layers, the lowest first.
    s.top = {
        .name = "layers",
        .label = "Layers",
        .contains = kinds,
        .child_properties = {
            {.name = "layer", .kind = PropertyKind::choice, .label = "Layer", .otherwise = graph::text("over"), .choices = {{"over", "Over those below"}, {"add", "Added to those below"}}},
            {.name = "weight", .kind = PropertyKind::real, .label = "Weight", .otherwise = graph::number(1.0), .min = 0.0, .max = 1.0, .parameters = levels, .or_parameter = true},
            {.name = "fade", .kind = PropertyKind::real, .label = "Weight's fade", .unit = "s", .otherwise = graph::number(0.0), .min = 0.0, .max = 30.0},
            {.name = "mask", .kind = PropertyKind::entry, .label = "Bone mask", .refers = "masks"},
            {.name = "base", .kind = PropertyKind::choice, .label = "Added from", .otherwise = graph::text("start"), .choices = {{"start", "Each clip's beginning"}, {"rest", "The pose at rest"}}},
        },
        .least = 1,
        .ordered = true,
    };
    return s;
}

} // namespace

const graph::Schema& graph_schema() {
    static const Schema schema = made();
    return schema;
}

} // namespace openrts::anim
