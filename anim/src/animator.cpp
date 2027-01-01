// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/anim/animator.hpp>

#include <algorithm>
#include <array>
#include <cmath>

namespace openrts::anim {

namespace {

// The poses a pose is put together from, a thread's own.
[[nodiscard]] std::span<Transform> scratch(const std::size_t depth, const std::size_t joints) {
    thread_local std::vector<Pose> poses;
    if (poses.size() <= depth) poses.resize(depth + 1);
    auto& pose = poses[depth];
    if (pose.size() < joints) pose.resize(joints);
    return std::span(pose).first(joints);
}

[[nodiscard]] std::uint32_t mixed(std::uint32_t x) noexcept {
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}

} // namespace

Animator::Animator(std::shared_ptr<const Program> program, const std::uint32_t seed) : program_(std::move(program)), random_(mixed(seed + 0x9e3779b9u) | 1u) {
    for (const auto& p : program_->parameters) values_.push_back(p.otherwise);
    states_.resize(program_->nodes.size());
    layer_weights_.assign(program_->layers.size(), -1.0f);
    curves_.assign(program_->curves.size(), 0.0f);
}

void Animator::change(std::shared_ptr<const Program> program) {
    if (!program || program == program_) return;
    const auto old = std::exchange(program_, std::move(program));
    std::vector<float> values;
    for (const auto& p : program_->parameters) {
        const auto was = old->parameter(p.name);
        values.push_back(was != none && old->parameters[was].type == p.type ? values_[was] : p.otherwise);
    }
    std::vector<State> states(program_->nodes.size());
    const bool same_joints = old->rest.size() == program_->rest.size();
    decltype(kept_) kept;
    for (std::uint32_t i = 0; i < states.size(); ++i) {
        const auto was = old->node(program_->nodes[i].path);
        if (was == none || old->nodes[was].kind != program_->nodes[i].kind) continue;
        auto state = states_[was];
        state.link = none; // (the links may lie otherwise now)
        // Its children by their paths too.
        const auto child = [&](const std::uint32_t c) -> std::uint32_t {
            if (c == none || c == held) return c;
            const auto& path = old->nodes[old->nodes[was].children[c].node].path;
            const auto& children = program_->nodes[i].children;
            for (std::uint32_t k = 0; k < children.size(); ++k)
                if (program_->nodes[children[k].node].path == path) return k;
            return none;
        };
        state.now = child(state.now);
        state.was = child(state.was);
        if (program_->nodes[i].kind == Program::Node::Kind::machine || program_->nodes[i].kind == Program::Node::Kind::random) {
            if (state.now == none) continue; // it begins anew
            if (state.was == held) {
                const auto pose = std::find_if(kept_.begin(), kept_.end(), [&](const auto& k) { return k.first == was; });
                if (same_joints && pose != kept_.end()) kept.emplace_back(i, pose->second);
                else state.was = none;
            }
        }
        states[i] = state;
    }
    values_ = std::move(values);
    states_ = std::move(states);
    kept_ = std::move(kept);
    layer_weights_.assign(program_->layers.size(), -1.0f);
    curves_.assign(program_->curves.size(), 0.0f);
}

void Animator::set(const std::uint32_t parameter, float value) noexcept {
    if (parameter >= values_.size() || !std::isfinite(value)) return;
    const auto& p = program_->parameters[parameter];
    if (p.type == graph::ParameterType::trigger) return;
    if (p.type == graph::ParameterType::boolean) value = value != 0.0f ? 1.0f : 0.0f;
    if (p.type == graph::ParameterType::integer) value = std::round(value);
    if (p.min) value = (std::max)(value, *p.min);
    if (p.max) value = (std::min)(value, *p.max);
    values_[parameter] = value;
}

bool Animator::set(const std::string_view parameter, const float value) noexcept {
    const auto index = program_->parameter(parameter);
    if (index == none || program_->parameters[index].type == graph::ParameterType::trigger) return false;
    set(index, value);
    return true;
}

float Animator::value(const std::string_view parameter) const noexcept {
    const auto index = program_->parameter(parameter);
    return index == none ? 0.0f : values_[index];
}

bool Animator::fire(const std::string_view trigger) noexcept {
    const auto index = program_->parameter(trigger);
    if (index == none || program_->parameters[index].type != graph::ParameterType::trigger) return false;
    values_[index] = 1.0f;
    return true;
}

bool Animator::forget(const std::string_view trigger) noexcept {
    const auto index = program_->parameter(trigger);
    if (index == none || program_->parameters[index].type != graph::ParameterType::trigger) return false;
    values_[index] = 0.0f;
    return true;
}

float Animator::chance() noexcept {
    random_ ^= random_ << 13;
    random_ ^= random_ >> 17;
    random_ ^= random_ << 5;
    return static_cast<float>(random_ >> 8) * (1.0f / 16777216.0f);
}

float Animator::number(const Program::Number& n) const noexcept { return n.parameter == none ? n.value : values_[n.parameter]; }

float Animator::share_of(const State& state) const noexcept {
    if (state.was == none) return 1.0f;
    const float t = state.length > 0.0f ? std::clamp(state.time / state.length, 0.0f, 1.0f) : 1.0f;
    return state.smooth ? t * t * (3.0f - 2.0f * t) : t;
}

void Animator::say(const std::string& event, const std::uint32_t node, const bool loud) {
    // Nobody takes them: they do not grow for ever.
    if (loud && !event.empty() && events_.size() < 256) events_.push_back({event, node});
}

void Animator::begin(const std::uint32_t index) {
    const auto& node = program_->nodes[index];
    auto& state = states_[index];
    state = {};
    state.running = true;
    using Kind = Program::Node::Kind;
    if (node.kind == Kind::clip) {
        state.phase = node.scatter ? chance() : node.start;
        if (node.spread > 0.0f) state.pace = 1.0f + node.spread * (chance() * 2.0f - 1.0f);
        return;
    }
    if (node.kind == Kind::blend1d || node.kind == Kind::blend2d) {
        state.at = {node.x == none ? 0.0f : values_[node.x], node.y == none ? 0.0f : values_[node.y]};
        for (const auto& child : node.children) begin(child.node);
        // Those in step begin together, at the first one's place.
        for (const auto& child : node.children)
            if (child.in_step) {
                state.phase = states_[child.node].phase;
                break;
            }
        set_phase(index, state.phase);
    }
}

bool Animator::has_phase(const std::uint32_t index) const noexcept {
    const auto kind = program_->nodes[index].kind;
    return kind != Program::Node::Kind::machine && kind != Program::Node::Kind::random;
}

void Animator::set_phase(const std::uint32_t index, const float phase) noexcept {
    const auto& node = program_->nodes[index];
    if (!has_phase(index)) return;
    states_[index].phase = phase;
    for (const auto& child : node.children)
        if (child.in_step) set_phase(child.node, phase);
}

float Animator::turns_of(const std::uint32_t index) const noexcept {
    const auto& node = program_->nodes[index];
    const auto& state = states_[index];
    using Kind = Program::Node::Kind;
    if (node.kind == Kind::clip) return state.turns;
    if (node.kind == Kind::blend1d || node.kind == Kind::blend2d) {
        std::array<float, Program::most_blended> w{};
        const auto heaviest = weights(index, w);
        return node.children[heaviest].in_step ? state.turns : turns_of(node.children[heaviest].node);
    }
    return state.now < node.children.size() ? turns_of(node.children[state.now].node) : 0.0f;
}

std::size_t Animator::weights(const std::uint32_t index, const std::span<float> out) const noexcept {
    const auto& node = program_->nodes[index];
    const auto n = (std::min)(node.children.size(), out.size());
    const auto at = states_[index].at;
    if (node.kind == Program::Node::Kind::blend1d) {
        // Between the two it lies between.
        std::size_t above = 0;
        while (above < n && node.children[above].at.x <= at.x) ++above;
        if (above == 0) out[0] = 1.0f;
        else if (above == n) out[n - 1] = 1.0f;
        else {
            const float a = node.children[above - 1].at.x, b = node.children[above].at.x;
            out[above] = (at.x - a) / (b - a);
            out[above - 1] = 1.0f - out[above];
        }
    } else {
        // Each one's share falls to nothing at every other one's place, along
        // the line between the two.
        float sum = 0.0f;
        for (std::size_t i = 0; i < n; ++i) {
            const auto from = at - node.children[i].at;
            float w = 1.0f;
            for (std::size_t j = 0; j < n && w > 0.0f; ++j) {
                if (j == i) continue;
                const auto to = node.children[j].at - node.children[i].at;
                w = (std::min)(w, 1.0f - glm::dot(from, to) / glm::dot(to, to));
            }
            out[i] = std::clamp(w, 0.0f, 1.0f);
            sum += out[i];
        }
        if (sum > 1e-6f) {
            for (std::size_t i = 0; i < n; ++i) out[i] /= sum;
        } else {
            out[0] = 1.0f;
        }
    }
    return static_cast<std::size_t>(std::max_element(out.begin(), out.begin() + static_cast<std::ptrdiff_t>(n)) - out.begin());
}

Animator::Pace Animator::pace(const std::uint32_t index) const noexcept {
    const auto& node = program_->nodes[index];
    if (node.kind == Program::Node::Kind::clip) {
        const float speed = number(node.speed) * states_[index].pace;
        // Standing still is a very long turn.
        return {std::abs(speed) > 1e-4f ? node.clip->duration / speed : 1e9f, node.clip->stride};
    }
    if (!has_phase(index)) return {};
    std::array<float, Program::most_blended> w{};
    weights(index, w);
    float sum = 0.0f;
    Pace out{0.0f, 0.0f};
    for (std::size_t i = 0; i < node.children.size(); ++i) {
        if (!node.children[i].in_step || !(w[i] > 0.0f)) continue;
        const auto p = pace(node.children[i].node);
        out.period += p.period * w[i];
        out.stride += p.stride * w[i];
        sum += w[i];
    }
    if (sum > 0.0f) return {out.period / sum, out.stride / sum};
    return {};
}

void Animator::turn(const std::uint32_t index, const float turns, const bool loud) {
    const auto& node = program_->nodes[index];
    auto& state = states_[index];
    if (node.kind != Program::Node::Kind::clip) {
        std::array<float, Program::most_blended> w{};
        const auto heaviest = weights(index, w);
        state.phase += turns;
        state.phase -= std::floor(state.phase);
        state.turns += std::abs(turns);
        for (std::size_t i = 0; i < node.children.size(); ++i)
            if (node.children[i].in_step) turn(node.children[i].node, turns, loud && i == heaviest);
        return;
    }
    const float before = state.phase;
    float after = before + turns;
    state.turns += std::abs(turns);
    const auto& events = node.clip->events;
    const float length = (std::max)(node.clip->duration, 1e-6f);
    if (loud && !events.empty() && turns != 0.0f && std::abs(turns) < 4.0f) {
        // Those between the two, once for each time they are passed.
        const float low = (std::min)(before, after), high = (std::max)(before, after);
        const bool first = !node.loop && before <= 0.0f && turns > 0.0f; // one at the very beginning
        for (float whole = std::floor(low); whole <= high; whole += 1.0f) {
            if (!node.loop && whole != 0.0f) continue;
            for (const auto& event : events) {
                const float at = whole + std::clamp(event.time / length, 0.0f, node.loop ? 0.999999f : 1.0f);
                const bool passed = turns > 0.0f ? (at > low || (first && at <= 0.0f)) && at <= high : at >= low && at < high;
                if (passed) say(event.name, index, true);
            }
        }
    }
    if (node.loop) after -= std::floor(after);
    else after = std::clamp(after, 0.0f, 1.0f);
    state.phase = after;
}

void Animator::advance(const std::uint32_t index, const float seconds, const bool loud) {
    const auto& node = program_->nodes[index];
    if (!states_[index].running) begin(index);
    using Kind = Program::Node::Kind;
    if (node.kind == Kind::clip || node.kind == Kind::blend1d || node.kind == Kind::blend2d) {
        auto& state = states_[index];
        std::size_t heaviest = 0;
        if (node.kind != Kind::clip) {
            const glm::vec2 to{node.x == none ? 0.0f : values_[node.x], node.y == none ? 0.0f : values_[node.y]};
            state.at = node.smooth > 0.0f ? to + (state.at - to) * std::exp(-3.0f * seconds / node.smooth) : to;
            std::array<float, Program::most_blended> w{};
            heaviest = weights(index, w);
            for (std::size_t i = 0; i < node.children.size(); ++i)
                if (!node.children[i].in_step) advance(node.children[i].node, seconds, loud && i == heaviest);
        }
        const auto p = pace(index);
        if (node.ground_speed != none) turn(index, p.stride > 1e-4f ? values_[node.ground_speed] * seconds / p.stride : 0.0f, loud);
        else turn(index, p.period != 0.0f ? seconds / p.period : 0.0f, loud);
        return;
    }
    if (states_[index].now == none) {
        std::uint32_t first = node.begin;
        if (node.kind == Kind::random) {
            next_by_chance(index, loud);
            first = none;
        }
        if (first != none) enter(index, first, 0.0f, true, false, Program::Transition::Interrupt::any, loud);
    } else if (node.kind == Kind::machine) {
        transitions(index, loud);
    } else {
        next_by_chance(index, loud);
    }
    auto& state = states_[index];
    const bool there = share_of(state) >= 0.5f;
    const auto now = node.children[state.now].node;
    advance(now, seconds, loud && there);
    if (state.was != none && state.was != held) {
        const auto was = node.children[state.was].node;
        advance(was, seconds, loud && !there);
        if (state.sync) set_phase(was, states_[now].phase);
    }
    if (state.was != none) {
        state.time += seconds;
        if (state.time >= state.length) {
            if (state.was == held) std::erase_if(kept_, [&](const auto& k) { return k.first == index; });
            state.was = none;
        }
    }
}

void Animator::enter(const std::uint32_t machine, const std::uint32_t child, const float time, const bool smooth, const bool sync, const Program::Transition::Interrupt interrupt,
                     const bool loud) {
    const auto& node = program_->nodes[machine];
    auto& state = states_[machine];
    const auto before = state.now;
    float phase = -1.0f;
    if (before != none) {
        if (sync && has_phase(node.children[before].node)) phase = states_[node.children[before].node].phase;
        say(node.children[before].exit, node.children[before].node, loud);
        if (time > 0.0f && (state.was != none || child == before)) {
            // Broken off on the way (or once more from the beginning): from
            // the pose as it is, held.
            auto it = std::find_if(kept_.begin(), kept_.end(), [&](const auto& k) { return k.first == machine; });
            Pose now(program_->rest.size());
            const auto curves = curves_;
            evaluate(machine, now, 1, 0.0f);
            curves_ = curves;
            if (it == kept_.end()) kept_.emplace_back(machine, std::move(now));
            else it->second = std::move(now);
            state.was = held;
        } else {
            state.was = time > 0.0f ? before : none;
        }
    }
    state.now = child;
    state.time = 0.0f;
    state.length = time;
    state.smooth = smooth;
    state.sync = sync && state.was != held;
    state.interrupt = interrupt;
    state.link = none;
    begin(node.children[child].node);
    if (phase >= 0.0f) set_phase(node.children[child].node, phase);
    say(node.children[child].enter, node.children[child].node, loud);
}

void Animator::transitions(const std::uint32_t machine, const bool loud) {
    const auto& node = program_->nodes[machine];
    const auto& state = states_[machine];
    using Interrupt = Program::Transition::Interrupt;
    const bool on_the_way = state.was != none;
    if (on_the_way && state.interrupt == Interrupt::never) return;
    const float turns = turns_of(node.children[state.now].node);
    for (const auto& t : node.transitions) {
        const bool forced = t.from == none;
        if (!forced && (t.from != state.now || (on_the_way && state.interrupt == Interrupt::forced))) continue;
        // From any state, but not over and over into the one it is in.
        if (forced && t.to == state.now) continue;
        if (t.after >= 0.0f && turns < t.after) continue;
        if (!std::all_of(t.when.begin(), t.when.end(), [&](const Program::Condition& c) {
                return graph::Condition{.is = c.is, .value = c.value}.holds(values_[c.parameter]);
            }))
            continue;
        for (const auto& c : t.when)
            if (program_->parameters[c.parameter].type == graph::ParameterType::trigger) values_[c.parameter] = 0.0f;
        enter(machine, t.to, t.time, t.smooth, t.sync, t.interrupt, loud);
        states_[machine].link = t.link;
        return;
    }
}

void Animator::next_by_chance(const std::uint32_t index, const bool loud) {
    const auto& node = program_->nodes[index];
    const auto& state = states_[index];
    if (state.now != none) {
        if (state.was != none || node.children.size() < 2) return;
        const auto& child = node.children[state.now];
        const float period = std::abs(pace(child.node).period);
        if (turns_of(child.node) < child.turns - (period > 1e-3f ? (std::min)(node.fade / period, child.turns * 0.5f) : 0.0f)) return;
    }
    float sum = 0.0f;
    for (std::uint32_t i = 0; i < node.children.size(); ++i)
        if (i != state.now) sum += node.children[i].chance;
    if (!(sum > 0.0f)) return;
    float at = chance() * sum;
    std::uint32_t chosen = none;
    for (std::uint32_t i = 0; i < node.children.size(); ++i) {
        if (i == state.now || !(node.children[i].chance > 0.0f)) continue;
        chosen = i;
        at -= node.children[i].chance;
        if (at < 0.0f) break;
    }
    if (chosen != none) enter(index, chosen, state.now == none ? 0.0f : node.fade, true, false, Program::Transition::Interrupt::any, loud);
}

void Animator::update(const float seconds) {
    if (!(seconds >= 0.0f)) return;
    const float dt = (std::min)(seconds, 1.0f);
    for (std::size_t i = 0; i < program_->layers.size(); ++i) {
        const auto& layer = program_->layers[i];
        const float to = std::clamp(number(layer.weight), 0.0f, 1.0f);
        auto& weight = layer_weights_[i];
        if (weight < 0.0f || !(layer.fade > 0.0f)) weight = to;
        else weight += std::clamp(to - weight, -dt / layer.fade, dt / layer.fade);
        advance(layer.node, dt, weight >= 0.5f);
    }
}

void Animator::evaluate(const std::uint32_t index, const std::span<Transform> out, const std::size_t depth, const float weight) {
    const auto& node = program_->nodes[index];
    const auto& state = states_[index];
    using Kind = Program::Node::Kind;
    switch (node.kind) {
    case Kind::clip: {
        std::copy(program_->rest.begin(), program_->rest.end(), out.begin());
        const float time = state.phase * node.clip->duration;
        node.clip->sample(time, out);
        for (std::size_t i = 0; i < node.curves.size(); ++i) curves_[node.curves[i]] += node.clip->curves[i].at(time) * weight;
        return;
    }
    case Kind::blend1d:
    case Kind::blend2d: {
        std::array<float, Program::most_blended> w{};
        const auto heaviest = weights(index, w);
        if (w[heaviest] > 0.9995f) return evaluate(node.children[heaviest].node, out, depth, weight);
        PoseSum sum;
        sum.begin(out);
        const auto part = scratch(depth, out.size());
        for (std::size_t i = 0; i < node.children.size(); ++i) {
            if (!(w[i] > 0.0f)) continue;
            evaluate(node.children[i].node, part, depth + 1, weight * w[i]);
            sum.add(part, w[i]);
        }
        sum.end();
        return;
    }
    case Kind::machine:
    case Kind::random: {
        if (state.now == none) {
            std::copy(program_->rest.begin(), program_->rest.end(), out.begin());
            return;
        }
        const auto now = node.children[state.now].node;
        const float share = share_of(state);
        if (state.was == none || share >= 1.0f) return evaluate(now, out, depth, weight);
        if (state.was == held) {
            const auto pose = std::find_if(kept_.begin(), kept_.end(), [&](const auto& k) { return k.first == index; });
            const auto& from = pose != kept_.end() ? pose->second : program_->rest;
            std::copy(from.begin(), from.end(), out.begin());
        } else {
            evaluate(node.children[state.was].node, out, depth, weight * (1.0f - share));
        }
        const auto part = scratch(depth, out.size());
        evaluate(now, part, depth + 1, weight * share);
        blend(out, part, share);
        return;
    }
    }
}

void Animator::pose(std::span<Transform> out) {
    out = out.first((std::min)(out.size(), program_->rest.size()));
    if (out.size() != program_->rest.size()) return;
    std::fill(curves_.begin(), curves_.end(), 0.0f);
    bool first = true;
    for (std::size_t i = 0; i < program_->layers.size(); ++i) {
        const auto& layer = program_->layers[i];
        const float weight = layer_weights_[i] < 0.0f ? std::clamp(number(layer.weight), 0.0f, 1.0f) : layer_weights_[i];
        if (first && !layer.additive && layer.mask.empty() && weight >= 1.0f) {
            evaluate(layer.node, out, 1, 1.0f);
            first = false;
            continue;
        }
        if (first) std::copy(program_->rest.begin(), program_->rest.end(), out.begin());
        first = false;
        if (!(weight > 0.0f)) continue;
        const auto part = scratch(0, out.size());
        if (!layer.additive)
            for (auto& c : curves_) c *= 1.0f - weight;
        evaluate(layer.node, part, 1, weight);
        if (layer.additive) add(out, part, program_->rest, weight, layer.mask);
        else blend(out, part, weight, layer.mask);
    }
    if (first) std::copy(program_->rest.begin(), program_->rest.end(), out.begin());
}

float Animator::curve(const std::string_view name) const noexcept {
    for (std::size_t i = 0; i < program_->curves.size(); ++i)
        if (program_->curves[i] == name) return curves_[i];
    return 0.0f;
}

std::uint32_t Animator::machine(const std::string_view path) const noexcept {
    for (std::uint32_t i = 0; i < program_->nodes.size(); ++i) {
        const auto& node = program_->nodes[i];
        if ((node.kind == Program::Node::Kind::machine || node.kind == Program::Node::Kind::random) && (path.empty() || node.path == path)) return i;
    }
    return none;
}

std::string_view Animator::state(const std::string_view path) const noexcept {
    const auto index = machine(path);
    if (index == none || states_[index].now == none) return {};
    const std::string_view full = program_->nodes[program_->nodes[index].children[states_[index].now].node].path;
    return full.substr(full.rfind('/') + 1);
}

float Animator::share(const std::string_view path) const noexcept {
    const auto index = machine(path);
    return index == none ? 1.0f : share_of(states_[index]);
}

void Animator::played(const std::uint32_t index, const float weight, std::vector<Playing>& out) const {
    const auto& node = program_->nodes[index];
    const auto& state = states_[index];
    out[index].weight += weight;
    if (!state.running) return;
    if (has_phase(index)) out[index].phase = state.phase;
    using Kind = Program::Node::Kind;
    if (node.kind == Kind::blend1d || node.kind == Kind::blend2d) {
        std::array<float, Program::most_blended> w{};
        weights(index, w);
        for (std::size_t i = 0; i < node.children.size() && i < w.size(); ++i) played(node.children[i].node, weight * w[i], out);
        return;
    }
    if (node.kind == Kind::clip || state.now == none) return;
    const float share = share_of(state);
    out[index].share = share;
    if (state.was != none) out[index].link = state.link;
    out[node.children[state.now].node].current = true;
    played(node.children[state.now].node, weight * share, out);
    if (state.was != none && state.was != held) played(node.children[state.was].node, weight * (1.0f - share), out);
}

std::vector<Animator::Playing> Animator::playing() const {
    std::vector<Playing> out(program_->nodes.size());
    for (std::size_t i = 0; i < program_->layers.size(); ++i) {
        const float weight = layer_weights_[i] < 0.0f ? std::clamp(number(program_->layers[i].weight), 0.0f, 1.0f) : layer_weights_[i];
        played(program_->layers[i].node, weight, out);
    }
    return out;
}

bool Animator::go(const std::string_view path) {
    bool done = false;
    for (std::uint32_t i = 0; i < program_->nodes.size(); ++i) {
        const auto& node = program_->nodes[i];
        if (node.kind != Program::Node::Kind::machine && node.kind != Program::Node::Kind::random) continue;
        for (std::uint32_t k = 0; k < node.children.size(); ++k) {
            const std::string_view child = program_->nodes[node.children[k].node].path;
            if (path != child && !(path.size() > child.size() && path.starts_with(child) && path[child.size()] == '/')) continue;
            // (An outer one's node begins anew, and the inner ones in it.)
            states_[i].running = true;
            if (states_[i].now != k || path == child) enter(i, k, 0.0f, true, false, Program::Transition::Interrupt::any, false);
            done = true;
            break;
        }
    }
    return done;
}

float Animator::phase(const std::string_view path) const noexcept {
    const auto index = program_->node(path);
    return index == none ? 0.0f : states_[index].phase;
}

} // namespace openrts::anim
