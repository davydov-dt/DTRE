// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/anim/program.hpp>

#include <algorithm>
#include <cmath>

#include <openrts/anim/schema.hpp>
#include <openrts/ui/text.hpp>

namespace openrts::anim {

using ui::tr;
using ui::trf;

std::uint32_t Program::parameter(const std::string_view name) const noexcept {
    for (std::size_t i = 0; i < parameters.size(); ++i)
        if (parameters[i].name == name) return static_cast<std::uint32_t>(i);
    return none;
}

std::uint32_t Program::node(const std::string_view path) const noexcept {
    for (std::size_t i = 0; i < nodes.size(); ++i)
        if (nodes[i].path == path) return static_cast<std::uint32_t>(i);
    return none;
}

namespace {

// The clip as what it does beyond its own beginning, laid on the pose at
// rest: such a one is added whatever it is mixed with.
[[nodiscard]] Clip from_its_start(const Clip& clip, const Rig& rig) {
    Clip out = clip;
    Pose start(rig.joints.size());
    for (std::size_t i = 0; i < start.size(); ++i) start[i] = rig.joints[i].rest;
    clip.sample(0.0f, start);
    const auto pack = [](const float x) { return static_cast<std::int16_t>(std::lround(std::clamp(x, -1.0f, 1.0f) * 32767.0f)); };
    for (const auto& track : out.tracks) {
        const auto& rest = rig.joints[track.joint].rest;
        const auto& first = start[track.joint];
        const auto after = glm::conjugate(first.turn) * rest.turn;
        for (std::uint32_t i = 0; i < track.turn.count; ++i) {
            auto& key = out.turns[track.turn.first + i];
            const auto q = glm::normalize(glm::quat(static_cast<float>(key[3]), static_cast<float>(key[0]), static_cast<float>(key[1]), static_cast<float>(key[2])) * after);
            key = {pack(q.x), pack(q.y), pack(q.z), pack(q.w)};
        }
        for (std::uint32_t i = 0; i < track.move.count; ++i) out.vectors[track.move.first + i] += rest.move - first.move;
        for (std::uint32_t i = 0; i < track.scale.count; ++i) out.vectors[track.scale.first + i] *= rest.scale / glm::max(glm::abs(first.scale), glm::vec3(1e-6f)) * glm::sign(first.scale);
    }
    return out;
}

class Making {
public:
    Making(const graph::Document& document, std::shared_ptr<const Rig> rig, std::vector<graph::Message>& messages)
        : document_(document), messages_(messages), program_(std::make_shared<Program>()) {
        program_->rig = std::move(rig);
    }

    [[nodiscard]] std::shared_ptr<const Program> run() {
        auto found = graph::check(document_, graph_schema());
        const bool broken = graph::has_errors(found);
        messages_.insert(messages_.end(), std::make_move_iterator(found.begin()), std::make_move_iterator(found.end()));
        if (broken) return nullptr;
        rest_pose(*program_->rig, program_->rest);
        for (const auto& p : document_.parameters) {
            Program::Parameter made{.name = p.name, .type = p.type, .otherwise = static_cast<float>(p.otherwise)};
            if (p.min) made.min = static_cast<float>(*p.min);
            if (p.max) made.max = static_cast<float>(*p.max);
            program_->parameters.push_back(std::move(made));
        }
        for (const auto& node : document_.nodes) {
            Program::Layer layer;
            layer.additive = node.properties.text_or("layer", "over") == "add";
            layer.weight = number(node.properties, "weight", 1.0f);
            layer.fade = static_cast<float>(node.properties.number_or("fade", 0.0));
            if (const auto name = node.properties.text_or("mask", ""); !name.empty()) layer.mask = mask(name, node);
            starts_ = layer.additive && node.properties.text_or("base", "start") == "start";
            layer.node = make(node, node.id);
            program_->layers.push_back(std::move(layer));
        }
        if (failed_) return nullptr;
        // Of a layer: its own, and one on every floor of the nodes in it.
        std::size_t deepest = 1;
        for (const auto& layer : program_->layers) deepest = (std::max)(deepest, 1 + depth(layer.node));
        program_->poses = deepest;
        return program_;
    }

private:
    void say(const std::string& where, const int line, const int column, std::string text, const graph::Message::Severity severity = graph::Message::Severity::error) {
        messages_.push_back({.severity = severity, .text = std::move(text), .where = where, .line = line, .column = column});
        if (severity == graph::Message::Severity::error) failed_ = true;
    }

    [[nodiscard]] std::size_t depth(const std::uint32_t node) const {
        std::size_t deepest = 0;
        for (const auto& child : program_->nodes[node].children) deepest = (std::max)(deepest, depth(child.node));
        return deepest + 1;
    }

    [[nodiscard]] Program::Number number(const graph::Properties& from, const std::string_view name, const float otherwise) const {
        const auto* v = from.find(name);
        if (v && v->is_string()) return {otherwise, program_->parameter(v->string)};
        return {v && v->is_number() ? static_cast<float>(v->number) : otherwise, Program::none};
    }

    [[nodiscard]] std::uint32_t parameter(const graph::Properties& from, const std::string_view name) const {
        const auto* v = from.find(name);
        return v && v->is_string() ? program_->parameter(v->string) : Program::none;
    }

    // The joints' shares of a mask: 1 for the named ones and what hangs on them.
    [[nodiscard]] std::vector<float> mask(const std::string& name, const graph::Node& layer) {
        const auto& joints = program_->rig->joints;
        std::vector<float> out(joints.size(), 0.0f);
        const auto* list = document_.properties.find("masks");
        const graph::Value* record = nullptr;
        for (const auto& item : list->items)
            if (const auto* own = item.find("name"); own && own->is_string() && own->string == name) record = &item;
        if (!record) return out; // check() has seen to it
        const auto* wide = record->find("soft");
        const int soft = wide && wide->is_number() ? static_cast<int>(wide->number) : 0;
        const auto each = [&](const char* member, const bool in) {
            const auto* names = record->find(member);
            if (!names) return;
            for (const auto& bone : names->items) {
                const auto joint = program_->rig->joint(bone.string);
                if (joint < 0) {
                    // Others' skeletons may lack a finger: the layer still plays.
                    say(layer.id, bone.line, bone.column, trf("the skeleton has no bone \"%s\"", bone.string.c_str()), graph::Message::Severity::warning);
                    continue;
                }
                // How far below the named one each is.
                std::vector<int> below(joints.size(), -1);
                below[static_cast<std::size_t>(joint)] = 0;
                for (std::size_t i = 0; i < joints.size(); ++i) {
                    if (const auto parent = joints[i].parent; below[i] < 0 && parent >= 0 && below[static_cast<std::size_t>(parent)] >= 0)
                        below[i] = below[static_cast<std::size_t>(parent)] + 1;
                    if (below[i] < 0) continue;
                    out[i] = in ? (std::max)(out[i], (std::min)(1.0f, static_cast<float>(below[i] + 1) / static_cast<float>(soft + 1))) : 0.0f;
                }
            }
        };
        each("bones", true);
        each("without", false);
        return out;
    }

    [[nodiscard]] std::shared_ptr<const Clip> clip_of(const graph::Node& from, const std::string& path) {
        const auto name = from.properties.text_or("clip", "");
        auto clip = program_->rig->clip(name);
        if (!clip) {
            std::string have;
            for (const auto& c : program_->rig->clips) {
                if (have.size() > 200) {
                    have += ", ...";
                    break;
                }
                have += (have.empty() ? "" : ", ") + c->name;
            }
            const auto* v = from.properties.find("clip");
            say(path, v->line ? v->line : from.line, v->line ? v->column : from.column,
                have.empty() ? trf("no clip \"%s\": the model has no clips", name.c_str()) : trf("no clip \"%s\": the model has %s", name.c_str(), have.c_str()));
            return nullptr;
        }
        if (const auto bone = from.properties.text_or("travel", ""); !bone.empty()) {
            const auto joint = program_->rig->joint(bone);
            if (joint < 0) say(path, from.line, from.column, trf("the skeleton has no bone \"%s\"", bone.c_str()));
            else clip = std::make_shared<const Clip>(without_travel(*clip, *program_->rig, static_cast<std::uint16_t>(joint)));
        }
        if (starts_) clip = std::make_shared<const Clip>(from_its_start(*clip, *program_->rig));
        return clip;
    }

    // Whether what a node plays goes over the ground.
    [[nodiscard]] bool a_gait(const std::uint32_t node) const {
        const auto& n = program_->nodes[node];
        if (n.kind == Program::Node::Kind::clip) return n.clip && n.clip->stride > 0.0f;
        return std::any_of(n.children.begin(), n.children.end(), [&](const Program::Child& c) { return a_gait(c.node); });
    }

    std::uint32_t make(const graph::Node& from, const std::string& path) {
        const auto index = static_cast<std::uint32_t>(program_->nodes.size());
        program_->nodes.emplace_back();
        Program::Node node;
        node.path = path;
        if (from.kind == "clip") {
            node.kind = Program::Node::Kind::clip;
            node.clip = clip_of(from, path);
            node.speed = number(from.properties, "speed", 1.0f);
            node.loop = from.properties.boolean_or("loop", !node.clip || node.clip->loop);
            node.start = static_cast<float>(from.properties.number_or("start", 0.0));
            node.scatter = from.properties.boolean_or("scatter", false);
            node.spread = static_cast<float>(from.properties.number_or("spread", 0.0));
            node.ground_speed = parameter(from.properties, "ground_speed");
            if (node.clip) {
                if (node.ground_speed != Program::none && !(node.clip->stride > 0.0f))
                    say(path, from.line, from.column, trf("the clip \"%s\" goes nowhere: name the bone that travels in \"travel\"", node.clip->name.c_str()), graph::Message::Severity::warning);
                for (const auto& curve : node.clip->curves) {
                    auto it = std::find(program_->curves.begin(), program_->curves.end(), curve.name);
                    node.curves.push_back(static_cast<std::uint32_t>(it - program_->curves.begin()));
                    if (it == program_->curves.end()) program_->curves.push_back(curve.name);
                }
            }
            program_->nodes[index] = std::move(node);
            return index;
        }
        for (const auto& child : from.nodes) {
            Program::Child made;
            made.chance = static_cast<float>(child.properties.number_or("chance", 1.0));
            made.turns = static_cast<float>(child.properties.number_or("turns", 1.0));
            made.enter = child.properties.text_or("enter", "");
            made.exit = child.properties.text_or("exit", "");
            if (const auto* at = child.properties.find("value"); at && at->is_number()) made.at.x = static_cast<float>(at->number);
            else if (at && at->is_array() && at->items.size() == 2) made.at = {static_cast<float>(at->items[0].number), static_cast<float>(at->items[1].number)};
            made.node = make(child, path + "/" + child.id);
            node.children.push_back(std::move(made));
        }
        const auto child_named = [&](const std::string_view id) {
            const auto it = std::find_if(from.nodes.begin(), from.nodes.end(), [&](const graph::Node& n) { return n.id == id; });
            return it == from.nodes.end() ? Program::none : static_cast<std::uint32_t>(it - from.nodes.begin());
        };
        if (from.kind == "blend1d" || from.kind == "blend2d") {
            node.kind = from.kind == "blend1d" ? Program::Node::Kind::blend1d : Program::Node::Kind::blend2d;
            node.x = parameter(from.properties, "x");
            node.y = parameter(from.properties, "y");
            node.smooth = static_cast<float>(from.properties.number_or("smooth", 0.0));
            node.in_step = from.properties.boolean_or("sync", true);
            if (node.children.size() > Program::most_blended) say(path, from.line, from.column, trf("a blend of at most %d nodes", static_cast<int>(Program::most_blended)));
            node.ground_speed = parameter(from.properties, "ground_speed");
            for (auto& child : node.children) {
                const auto kind = program_->nodes[child.node].kind;
                const bool has_phase = kind != Program::Node::Kind::machine && kind != Program::Node::Kind::random;
                // Among gaits one that stands keeps its own time.
                child.in_step = node.in_step && has_phase && (node.ground_speed == Program::none || a_gait(child.node));
            }
            if (node.kind == Program::Node::Kind::blend1d)
                std::stable_sort(node.children.begin(), node.children.end(), [](const Program::Child& a, const Program::Child& b) { return a.at.x < b.at.x; });
            for (std::size_t i = 0; i < node.children.size(); ++i)
                for (std::size_t j = 0; j < i; ++j)
                    if (node.children[i].at == node.children[j].at) {
                        say(path, from.line, from.column, tr("two nodes of the blend at one place"));
                        i = node.children.size() - 1;
                        break;
                    }
        } else if (from.kind == "machine") {
            node.kind = Program::Node::Kind::machine;
            if (const auto start = from.properties.text_or("start", ""); !start.empty()) node.begin = child_named(start);
            for (const auto& link : from.links) {
                Program::Transition t;
                t.link = static_cast<std::uint32_t>(&link - from.links.data());
                t.from = link.from == graph::any_node ? Program::none : child_named(link.from);
                t.to = child_named(link.to);
                t.after = static_cast<float>(link.properties.number_or("after", -1.0));
                t.time = static_cast<float>(link.properties.number_or("time", 0.2));
                t.smooth = link.properties.text_or("curve", "smooth") == "smooth";
                t.sync = link.properties.boolean_or("sync", false);
                const auto interrupt = link.properties.text_or("interrupt", "any");
                t.interrupt = interrupt == "never" ? Program::Transition::Interrupt::never : interrupt == "forced" ? Program::Transition::Interrupt::forced : Program::Transition::Interrupt::any;
                if (const auto* when = link.properties.find("when")) {
                    for (const auto& line : when->items) {
                        std::string error;
                        const auto condition = graph::read_condition(line.string, error);
                        if (!condition) continue; // check() has seen to it
                        t.when.push_back({.parameter = program_->parameter(condition->parameter), .is = condition->is, .value = condition->value});
                    }
                }
                if (t.when.empty() && t.after < 0.0f) {
                    // With nothing said: when it has been played.
                    t.after = 1.0f;
                    if (t.from == Program::none) {
                        say(path + ": * -> " + link.to, link.line, link.column, tr("a transition from any state needs a condition"));
                        continue;
                    }
                }
                node.transitions.push_back(std::move(t));
            }
        } else {
            node.kind = Program::Node::Kind::random;
            node.fade = static_cast<float>(from.properties.number_or("time", 0.4));
            if (std::none_of(node.children.begin(), node.children.end(), [](const Program::Child& c) { return c.chance > 0.0f; }))
                say(path, from.line, from.column, tr("none of its nodes has a chance"));
        }
        program_->nodes[index] = std::move(node);
        return index;
    }

    const graph::Document& document_;
    std::vector<graph::Message>& messages_;
    std::shared_ptr<Program> program_;
    bool failed_ = false;
    bool starts_ = false; // the layer being made is added from each clip's beginning
};

} // namespace

std::shared_ptr<const Program> make_program(const graph::Document& document, std::shared_ptr<const Rig> rig, std::vector<graph::Message>& messages) {
    if (!rig) return nullptr;
    return Making(document, std::move(rig), messages).run();
}

std::shared_ptr<const Program> play_one(std::shared_ptr<const Rig> rig, std::shared_ptr<const Clip> clip) {
    if (!rig || !clip) return nullptr;
    auto program = std::make_shared<Program>();
    rest_pose(*rig, program->rest);
    Program::Node node;
    node.path = "clip";
    node.loop = clip->loop;
    for (const auto& curve : clip->curves) {
        node.curves.push_back(static_cast<std::uint32_t>(program->curves.size()));
        program->curves.push_back(curve.name);
    }
    node.clip = std::move(clip);
    program->nodes.push_back(std::move(node));
    program->layers.push_back({});
    program->poses = 2;
    program->rig = std::move(rig);
    return program;
}

} // namespace openrts::anim
