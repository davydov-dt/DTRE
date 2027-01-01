// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/simulation/signals.hpp>

#include "signal_machine.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <set>
#include <span>
#include <tuple>
#include <utility>

#include <openrts/core/core.hpp>
#include <openrts/simulation/signal_reading.hpp>
#include <openrts/simulation/track_traveller.hpp>
#include <openrts/simulation/train.hpp>

namespace openrts::simulation {
namespace {

using formats::SignalBuiltin;
using formats::SignalInstruction;
using formats::SignalOp;
using formats::SignalOperandKind;

constexpr double walk_limit = 30000.0;   // m; RTS walks are unbounded
constexpr std::size_t chain_limit = 16;  // objects per train chain (0x508520)
constexpr std::uint32_t no_index = 0xFFFFFFFFu;

struct Interval {
    double low{};
    double high{};
    std::uint64_t train{}; // whose cars (Train::id)
};

// One object of a train's chain (RTS 56-byte chain node).
struct ChainNode {
    std::uint32_t object{};
    std::vector<std::uint32_t> heads;
    double distance{};
    int min_function = 5;
    float aspect{}; // obeyed aspect, filled from the far end
    float speed = -1.0f;
    float mode{};   // the object's signal mode (RTS chain node +12)
    std::uint32_t head = SignalAhead::no_head; // the obeyed head giving `aspect`
};

struct TrainState {
    std::vector<ChainNode> chain;       // ahead of the leading end
    std::vector<ChainNode> other_chain; // ahead of the other end (the player's train)
    bool lead_is_front = true;          // the leading end is the train's front
    SignalAhead ahead;
    std::uint32_t nearest_object = no_index;
    double nearest_distance{};
    float nearest_aspect{};
};

// The nodes (each way) a walk has been on: a mark each, good for one walk, so
// a walk takes no memory of its own.
class Visited {
public:
    void begin(const std::size_t nodes) {
        if (marks_.size() != nodes * 2) marks_.assign(nodes * 2, 0);
        if (++walk_ == 0) {
            std::fill(marks_.begin(), marks_.end(), 0u);
            walk_ = 1;
        }
    }
    // Whether the walk comes here the first time.
    [[nodiscard]] bool insert(const std::uint32_t node, const bool forward) {
        auto& mark = marks_[std::size_t{node} * 2 + (forward ? 1 : 0)];
        return std::exchange(mark, walk_) != walk_;
    }

private:
    std::vector<std::uint32_t> marks_;
    std::uint32_t walk_ = 0;
};

// One more head a train obeys at an object: the object's aspect is the
// highest of them, with the speed of the head that gives it (no limit, -1,
// over any).
void obey(ChainNode& node, const std::uint32_t h, const SignalHead& head) {
    const auto shown = reading_of(head);
    if (node.head == SignalAhead::no_head) node.head = h;
    if (node.aspect < shown.state) {
        node.aspect = static_cast<float>(static_cast<std::int64_t>(shown.state));
        node.head = h;
        if (shown.speed > node.speed || shown.speed < 0.0f) node.speed = shown.speed;
    }
}

[[nodiscard]] bool same(const std::vector<Interval>& a, const std::vector<Interval>& b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (std::abs(a[i].low - b[i].low) > 1e-3 || std::abs(a[i].high - b[i].high) > 1e-3) return false;
    }
    return true;
}

// The walk mask of block_state / route_set (0x48106C): which functions end it.
[[nodiscard]] std::uint32_t walk_mask(const int argument, const int function) {
    std::uint32_t mask = 2;
    const auto lower = [&](std::uint32_t value) {
        if (function > 1) value |= 4u;
        if (function > 2) value |= 8u;
        if (function > 3) value |= 0x10u;
        if (function > 4) value |= 0x20u;
        return value;
    };
    switch (argument) {
    case 1: mask = (1u << function) | 2u; break;
    case 2: mask = 1u << function; break;
    case 3: mask = 0xFFFFu; break;
    case 4: mask = lower(2u); break;
    case 5: mask = lower((1u << function) | 2u); break;
    default: break;
    }
    return mask;
}

} // namespace

formats::SignalAspect SignalHead::aspect() const noexcept {
    return reading_of(*this).aspect();
}

struct SignalSystem::Impl {
    TrackNetwork* network = nullptr;
    std::vector<std::vector<std::uint32_t>> node_heads; // by node: heads sorted by offset
    std::vector<char> shunting;                         // by object: shunting_signal()
    std::map<const formats::SignalScript*, std::vector<float>> locals;
    std::map<std::uint32_t, std::vector<Interval>> occupancy, previous_occupancy;
    std::vector<std::pair<std::uint32_t, bool>> junctions; // by node: selected, occupied
    // By node (a vector node, a junction): the heads whose runs have looked at
    // it. A head stays listed; its last run's own lists (dep_nodes,
    // dep_junctions) say whether it still does.
    std::vector<std::vector<std::uint32_t>> looked_at_by;
    // Of the walks and runs, their memory used again.
    Visited visited;
    NodeStep step;
    std::vector<std::uint32_t> had_nodes, had_junctions;
    std::vector<char> written;
    std::vector<std::vector<std::uint32_t>> dep_nodes, dep_junctions;
    std::vector<char> dirty, in_chain, was_in_chain, always, stale;
    std::function<std::optional<ReservedWay>(const Train&)> authority;
    std::function<bool(const Train&)> player;
    std::map<std::uint32_t, SignalOverride> overrides;            // by head
    std::map<std::uint64_t, TrainSignalSettings> train_settings;  // by train id
    std::map<std::uint64_t, TrainState> trains;
    std::vector<SignalPass> passes;
    // The head being run, for dependency recording.
    std::uint32_t running = no_index;
    // The RTS server's way (set_dispatched), by signal unit (RTS object).
    struct Dispatch {
        std::vector<std::vector<std::uint32_t>> items; // by unit: its TDB signal items
        std::vector<std::uint32_t> unit_node;           // by unit: its vector node
        std::set<std::uint32_t> moved;                 // items 0x402F80 moves 20 m (unit_places)
        std::vector<std::vector<std::uint32_t>> heads; // by unit: its heads
        std::map<std::uint32_t, std::uint32_t> unit_of_item;
        std::vector<std::uint32_t> unit_of_head;
        std::vector<UnitMode> mode;
        std::vector<int> aspect;   // RTS object +0
        std::vector<char> pinned;  // +17: the dispatcher picked the aspect
        std::vector<char> held;    // an aspect is held on it (hold_aspect), till its next mode
        std::vector<std::optional<UnitDefaults>> defaults;
        std::vector<int> lowest;   // +2: the lowest function of its heads
        std::vector<char> shunting; // shunting_signal() of its heads
        // [0] the unit itself, then the units ahead of its first head as
        // the junctions stand (its next signal +48 and theirs, 0x40D1D8).
        std::vector<std::vector<ChainNode>> chains;
        std::vector<char> rerun;                   // to run at the next step whatever changed
        std::vector<char> changed, changed_before; // its aspect changed this step / the last
        std::vector<std::uint32_t> selected;       // by node: the branches the chains were walked on
        std::vector<std::uint32_t> closed;         // take_closed
    } dispatch;
    std::set<std::string> shown_as_normal; // signal types (signal_name_key), set_shown_as_normal

    // What a unit shows (RTS object +0): the strongest of its heads of its
    // lowest function; at the step's runs (`at_step`, 0x40CBB4) a type shown as
    // normal counts too (flag 0x100), at the others (0x40CD40) not.
    [[nodiscard]] int unit_shows(const std::vector<SignalHead>& heads, const std::uint32_t unit, const bool at_step) const {
        int best = 0;
        for (const auto h : dispatch.heads[unit]) {
            const auto& head = heads[h];
            if (head.type && (static_cast<int>(head.type->function) == dispatch.lowest[unit] || (at_step && shown_as_normal.contains(head.type->name))))
                best = (std::max)(best, reading_of(head).number());
        }
        return best;
    }
};

SignalSystem::SignalSystem(TrackNetwork& network, std::shared_ptr<const formats::SignalConfig> config,
                           std::shared_ptr<const formats::SignalScriptFile> scripts,
                           std::vector<formats::WorldObjectPlacement> signals)
    : impl_(std::make_unique<Impl>()), config_(std::move(config)), scripts_(std::move(scripts)) {
    auto& impl = *impl_;
    impl.network = &network;
    impl.node_heads.resize(network.node_count());
    // TDB item -> (node, offset).
    std::map<std::uint32_t, std::pair<std::uint32_t, double>> item_place;
    for (std::uint32_t n = 1; n < network.node_count(); ++n) {
        if (const auto* node = network.node(n)) {
            for (const auto& entry : node->items) item_place.emplace(entry.item, std::pair{n, entry.offset});
        }
    }
    const auto& items = network.database().items;
    for (auto& placement : signals) {
        if (placement.kind != formats::WorldObjectKind::signal) continue;
        const auto object_index = static_cast<std::uint32_t>(objects_.size());
        SignalObject object{.placement = placement};
        const auto* shape = config_->find_shape(core::path_text(placement.shape_file.filename()));
        std::uint32_t features = 0;
        if (shape) {
            for (const auto& sub : shape->sub_objects) {
                if (sub.index >= 32 || !(placement.signal_sub_objects & (1u << sub.index))) continue;
                if (sub.kind == formats::SignalSubObjectKind::user && sub.user + 5 < 32) features |= 1u << (sub.user + 5);
                if (sub.kind == formats::SignalSubObjectKind::number_plate) features |= 0x10u;
                if (sub.kind == formats::SignalSubObjectKind::gradient_plate) features |= 0x20u;
            }
        }
        for (const auto& unit : placement.signal_units) {
            SignalHead head{.object = object_index, .sub_object = unit.sub_object, .track_item = unit.track_item, .features = features};
            if (unit.track_item < items.size() && items[unit.track_item].kind == formats::TrackItemKind::signal) {
                const auto& item = items[unit.track_item];
                head.type = config_->find_type(item.name);
                if (head.type) head.script = scripts_->find(head.type->name);
                head.forward = item.signal_direction == 0;
                for (const auto& link : item.signal_directions) head.links.emplace_back(link.junction, link.values[1]);
                if (const auto it = item_place.find(unit.track_item); it != item_place.end()) {
                    head.placed = true;
                    head.node = it->second.first;
                    head.offset = it->second.second;
                }
            }
            if (!head.type) messages_.push_back("signal head on item " + std::to_string(unit.track_item) + ": unknown type");
            object.heads.push_back(static_cast<std::uint32_t>(heads_.size()));
            heads_.push_back(head);
        }
        objects_.push_back(std::move(object));
    }
    for (std::uint32_t h = 0; h < heads_.size(); ++h) {
        const auto& head = heads_[h];
        if (head.placed && head.node < impl.node_heads.size()) impl.node_heads[head.node].push_back(h);
        if (!head.script) ++stats_.without_script;
        if (!head.placed) ++stats_.unplaced;
    }
    for (auto& list : impl.node_heads) {
        std::sort(list.begin(), list.end(), [&](std::uint32_t a, std::uint32_t b) { return heads_[a].offset < heads_[b].offset; });
    }
    const auto n = heads_.size();
    impl.dep_nodes.resize(n);
    impl.dep_junctions.resize(n);
    impl.dirty.assign(n, char{1});
    impl.in_chain.assign(n, char{0});
    impl.was_in_chain.assign(n, char{0});
    impl.always.assign(n, char{0});
    impl.stale.assign(n, char{0});
    for (std::size_t h = 0; h < n; ++h) {
        const auto* script = heads_[h].script;
        if (!script) continue;
        // Scripts reading neighbouring heads run every step; a run that read
        // a local before writing it (RTS keeps locals) is repeated too.
        impl.always[h] = std::any_of(script->builtins_used.begin(), script->builtins_used.end(), [](SignalBuiltin b) {
            return b == SignalBuiltin::this_sig_lr || b == SignalBuiltin::this_sig_mr;
        });
        impl.locals.try_emplace(script, std::vector<float>(script->locals.size(), 0.0f));
    }
    impl.junctions.assign(network.node_count(), {no_index, false});
    impl.looked_at_by.resize(network.node_count());
    stats_.heads = n;
    impl.shunting.assign(objects_.size(), char{0});
    for (std::size_t o = 0; config_ && o < objects_.size(); ++o) {
        std::vector<const formats::SignalType*> types;
        for (const auto h : objects_[o].heads)
            if (h < n) types.push_back(heads_[h].type);
        impl.shunting[o] = shunting_signal(types, *config_);
    }
}

SignalSystem::~SignalSystem() = default;

namespace {

// The walks of block_state and route_set over the network.
struct Walker {
    const TrackNetwork& network;
    const std::vector<SignalHead>& heads;
    const std::vector<std::vector<std::uint32_t>>& node_heads;
    const std::map<std::uint32_t, std::vector<Interval>>& occupancy;
    Visited& visited;
    NodeStep& step;
    std::vector<std::uint32_t>* nodes = nullptr;
    std::vector<std::uint32_t>* junctions = nullptr;

    // The nearest head on `node` strictly within (low, high) along the walk
    // direction whose function is in `mask`; returns its offset.
    [[nodiscard]] std::optional<double> stop_on(std::uint32_t node, bool forward, double low, double high, std::uint32_t mask) const {
        std::optional<double> best;
        if (node >= node_heads.size()) return best;
        for (const auto h : node_heads[node]) {
            const auto& other = heads[h];
            if (other.forward != forward || !other.type) continue;
            if (!(mask & (1u << static_cast<int>(other.type->function)))) continue;
            if (other.offset <= low || other.offset >= high) continue;
            if (forward) {
                high = other.offset;
            } else {
                low = other.offset;
            }
            best = other.offset;
        }
        return best;
    }

    [[nodiscard]] bool occupied(std::uint32_t node, std::optional<std::pair<double, double>> range) const {
        const auto it = occupancy.find(node);
        if (it == occupancy.end()) return false;
        if (!range) return !it->second.empty();
        // Strictly inside: a train whose end only touches a bound (a head
        // standing exactly at the signal) is not in the block yet; otherwise
        // the signal drops in the very step the head reaches it and the pass
        // reads as one at danger.
        constexpr double touch = 0.01;
        for (const auto& interval : it->second) {
            if (interval.high > range->first + touch && interval.low < range->second - touch) return true;
        }
        return false;
    }

    void record_node(std::uint32_t node) const {
        if (nodes && std::find(nodes->begin(), nodes->end(), node) == nodes->end()) nodes->push_back(node);
    }

    // 0x48106C.
    [[nodiscard]] int block_state(const SignalHead& head, int argument, bool shunting) const {
        if (!head.placed || !head.type) return 0;
        const auto mask = walk_mask(argument, static_cast<int>(head.type->function));
        auto node = head.node;
        bool forward = head.forward;
        bool first = true;
        bool found_train = false;
        double walked = 0.0;
        visited.begin(network.node_count());
        while (true) {
            const auto* info = network.node(node);
            if (!info || !visited.insert(node, forward)) return found_train ? 1 : 0;
            record_node(node);
            double low = -1.0;
            double high = info->length + 1.0;
            if (first) {
                if (forward) {
                    low = head.offset;
                } else {
                    high = head.offset;
                }
            }
            const auto stop = stop_on(node, forward, low, high, mask);
            if (stop) {
                if (forward) {
                    high = *stop;
                } else {
                    low = *stop;
                }
            }
            if (!found_train && !shunting) {
                const bool bounded = first || stop.has_value();
                found_train = occupied(node, bounded ? std::optional{std::pair{low, high}} : std::nullopt);
            }
            if (stop) return found_train ? 1 : 0;
            walked += first ? (forward ? info->length - head.offset : head.offset) : info->length;
            if (walked > walk_limit) return found_train ? 1 : 0;
            MoveStop result = MoveStop::completed;
            if (!next_vector_node(network, node, forward, result, junctions, step)) {
                return result == MoveStop::junction_obstructed ? 2 : (found_train ? 1 : 0);
            }
            node = step.node;
            forward = step.forward;
            first = false;
        }
    }

    // 0x480CCC.
    [[nodiscard]] int route_set(const SignalHead& head, int argument) const {
        if (!head.placed || !head.type) return 0;
        const auto mask = walk_mask(argument, static_cast<int>(head.type->function));
        auto node = head.node;
        bool forward = head.forward;
        bool first = true;
        bool found = false;
        int count = 0;
        double walked = 0.0;
        visited.begin(network.node_count());
        while (true) {
            const auto* info = network.node(node);
            if (!info || !visited.insert(node, forward)) return count;
            record_node(node);
            double low = -1.0;
            double high = info->length + 1.0;
            if (first) {
                if (forward) {
                    low = head.offset;
                } else {
                    high = head.offset;
                }
            }
            if (stop_on(node, forward, low, high, mask)) found = true;
            if (found) {
                if (head.links.empty()) return 1;
                if (count) return count;
            }
            walked += first ? (forward ? info->length - head.offset : head.offset) : info->length;
            if (walked > walk_limit) return count;
            MoveStop result = MoveStop::completed;
            if (!next_vector_node(network, node, forward, result, junctions, step)) {
                if (result == MoveStop::junction_obstructed) return 0;
                return head.links.empty() ? count + 1 : count;
            }
            for (const auto& pass : step.junctions) {
                const auto* state = network.junction(pass.junction);
                if (!state) continue;
                for (const auto& [junction, branch] : head.links) {
                    if (junction == pass.junction && branch == state->selected) {
                        ++count;
                        if (found) return count;
                    }
                }
            }
            node = step.node;
            forward = step.forward;
            first = false;
        }
    }
};

} // namespace

int SignalSystem::block_state(const std::uint32_t head, const int mask) const {
    if (head >= heads_.size()) return 0;
    Walker walker{*impl_->network, heads_, impl_->node_heads, impl_->occupancy, impl_->visited, impl_->step};
    return walker.block_state(heads_[head], mask, false);
}

int SignalSystem::route_set(const std::uint32_t head, const int mask) const {
    if (head >= heads_.size()) return 0;
    Walker walker{*impl_->network, heads_, impl_->node_heads, impl_->occupancy, impl_->visited, impl_->step};
    return walker.route_set(heads_[head], mask);
}

std::vector<std::pair<std::string, float>> SignalSystem::locals(const std::uint32_t head) const {
    std::vector<std::pair<std::string, float>> result;
    if (head >= heads_.size() || !heads_[head].script) return result;
    const auto* script = heads_[head].script;
    const auto it = impl_->locals.find(script);
    for (std::size_t i = 0; i < script->locals.size(); ++i) {
        result.emplace_back(script->locals[i], it != impl_->locals.end() && i < it->second.size() ? it->second[i] : 0.0f);
    }
    return result;
}

namespace {

// The draw state and speed of an aspect in the type's table (def_draw_state,
// 0x47A138); -1 draw state when the aspect is not listed.
[[nodiscard]] std::pair<int, float> aspect_entry(const formats::SignalType& type, int aspect) {
    for (const auto& entry : type.aspects) {
        if (static_cast<int>(entry.aspect) != aspect) continue;
        // The draw state's own number (scripts also assign these numbers).
        const auto draw = entry.draw_state_index >= 0 && static_cast<std::size_t>(entry.draw_state_index) < type.draw_states.size()
            ? static_cast<int>(type.draw_states[static_cast<std::size_t>(entry.draw_state_index)].index)
            : -1;
        return {draw, entry.speed};
    }
    return {-1, -1.0f};
}

} // namespace

// Runs head `index` (0x499948). `chain` and `self`: its train chain and its
// node there, or none for a free run.
// Returns whether the run read a local before writing it: its result then
// depends on earlier runs, so the head runs again next step.
static bool run_head(SignalSystem::Impl& impl, std::vector<SignalHead>& heads, const std::uint32_t index,
                     std::vector<ChainNode>* chain, const std::size_t self, const formats::SignalConfig& config,
                     const Walker& walker_template) {
    auto& head = heads[index];
    // openRTS's signalling answers for it: what it said stands.
    if (head.answerer != SignalAnswerer::map) return false;
    if (!head.script || !head.script->ok() || !head.type) return false;
    head.speed = -1.0f;
    // In a chain the mode comes from the chain (0x499948): an object's first
    // head takes the next object's mode unless that is SHUNT or FAILED, its
    // other heads take their object's. A FAILED head keeps its mode.
    auto* node = chain && self < chain->size() ? &(*chain)[self] : nullptr;
    if (node && static_cast<int>(head.mode) != 2) {
        if (!node->heads.empty() && node->heads.front() == index) {
            if (self + 1 < chain->size()) {
                const float next = (*chain)[self + 1].mode;
                if (next != 1.0f && next != 2.0f) head.mode = next;
            }
        } else {
            head.mode = node->mode;
        }
    }
    const auto found = impl.overrides.find(index);
    const SignalOverride* forced = found == impl.overrides.end() ? nullptr : &found->second;
    if (forced && forced->mode) head.mode = static_cast<float>(*forced->mode);
    // An override's draw state: -2 is the type's for the aspect shown.
    const auto forced_draw = [&](const int draw) {
        if (draw != -2) return static_cast<float>(draw);
        return static_cast<float>((std::max)(aspect_entry(*head.type, static_cast<int>(head.state)).first, 0));
    };
    const auto mode = static_cast<int>(head.mode);
    if (mode == 2 || mode == 3) {
        // FAILED / EXCL: no script. The override's aspect, else FAILED; its
        // draw state, else none (dark); its speed, else RTS's default for
        // failed heads (UNKNOWN value: the type's speed for the aspect here).
        const int aspect = forced && forced->aspect ? static_cast<int>(*forced->aspect) : 9;
        head.state = static_cast<float>(aspect);
        head.speed = forced && forced->speed ? *forced->speed : aspect_entry(*head.type, aspect).second;
        head.draw_state = forced && forced->draw_state ? forced_draw(*forced->draw_state) : -1.0f;
        return false;
    }
    auto& locals = impl.locals[head.script];
    auto& written = impl.written;
    written.assign(locals.size(), 0);
    bool stale = false;
    const auto read = [&](const formats::SignalOperand& o) {
        if (o.kind == SignalOperandKind::local && o.index < written.size() && !written[o.index]) stale = true;
    };
    const auto write = [&](const formats::SignalOperand& o) {
        if (o.kind == SignalOperandKind::local && o.index < written.size()) written[o.index] = 1;
    };
    std::swap(impl.dep_nodes[index], impl.had_nodes);
    std::swap(impl.dep_junctions[index], impl.had_junctions);
    impl.dep_nodes[index].clear();
    impl.dep_junctions[index].clear();
    Walker walker = walker_template;
    walker.nodes = &impl.dep_nodes[index];
    walker.junctions = &impl.dep_junctions[index];

    float registers[16]{};
    float arguments[8]{};
    std::size_t argument_count = 0;
    const auto operand = [&](const formats::SignalOperand& o, float& immediate) -> float& {
        switch (o.kind) {
        case SignalOperandKind::local:
            if (o.index < locals.size()) return locals[o.index];
            break;
        case SignalOperandKind::head:
            switch (o.index) {
            case 7: return head.state;
            case 8: return head.draw_state;
            case 9: return head.enabled;
            case 13: return head.mode;
            default: break;
            }
            break;
        case SignalOperandKind::immediate:
            immediate = o.value;
            return immediate;
        case SignalOperandKind::reg:
            if (o.index < 16) return registers[o.index];
            break;
        default:
            break;
        }
        immediate = 0.0f;
        return immediate;
    };
    const auto chain_heads = [&](std::size_t k) -> std::span<const std::uint32_t> { return (*chain)[k].heads; };
    const auto function_of = [&](std::uint32_t h) { return heads[h].type ? static_cast<int>(heads[h].type->function) : 0; };

    const auto call = [&](SignalBuiltin builtin) -> float {
        const float first = arguments[0];
        const auto fn = static_cast<int>(static_cast<std::int64_t>(first));
        switch (builtin) {
        case SignalBuiltin::block_state: {
            const int argument = argument_count ? static_cast<int>(static_cast<std::int64_t>(first)) : 0;
            const bool shunting = !config.shunting_auto_mode && static_cast<int>(head.mode) == 1;
            return static_cast<float>(walker.block_state(head, argument, shunting));
        }
        case SignalBuiltin::route_set: {
            const int argument = argument_count ? static_cast<int>(static_cast<std::int64_t>(first)) : 0;
            return static_cast<float>(walker.route_set(head, argument));
        }
        case SignalBuiltin::next_sig_lr: {
            if (!chain) return 0.0f;
            float result = 0.0f;
            for (auto k = self + 1; k < chain->size(); ++k) {
                bool found = false;
                if (fn == 1) {
                    if ((*chain)[k].min_function == 1) {
                        result = (*chain)[k].aspect;
                        found = true;
                    }
                } else {
                    found = highest_state(heads, chain_heads(k), [&](const std::uint32_t h) { return function_of(h) == fn; }, result);
                }
                if (found) break;
            }
            return result;
        }
        case SignalBuiltin::next_sig_mr: {
            if (!chain) return 0.0f;
            float result = std::numeric_limits<float>::infinity();
            for (auto k = self + 1; k < chain->size(); ++k)
                if (lowest_state(heads, chain_heads(k), [&](const std::uint32_t h) { return function_of(h) == fn; }, result)) return result;
            return 0.0f;
        }
        case SignalBuiltin::def_draw_state: {
            const auto [draw, speed] = aspect_entry(*head.type, fn);
            if (draw < 0) return 0.0f;
            head.speed = speed;
            return static_cast<float>(draw);
        }
        case SignalBuiltin::sig_feature: {
            if (first >= 32.0f) {
                if (fn == 32) return (head.features & 0x10u) ? 1.0f : 0.0f;
                if (fn == 33) return (head.features & 0x20u) ? 1.0f : 0.0f;
                return 1.0f;
            }
            const auto bit = static_cast<int>(static_cast<std::int64_t>(first + 5.0f));
            return bit >= 0 && bit < 32 && (head.features & (1u << bit)) ? 1.0f : 0.0f;
        }
        case SignalBuiltin::dist_multi_sig_mr: {
            if (!chain) return 0.0f;
            float result = 7.0f;
            const auto listed = [&](const std::uint32_t h) {
                for (std::size_t a = 0; a < argument_count; ++a)
                    if (function_of(h) == static_cast<int>(static_cast<std::int64_t>(arguments[a]))) return true;
                return false;
            };
            for (auto k = self + 1; k < chain->size(); ++k)
                if (lowest_state(heads, chain_heads(k), listed, result)) return result;
            return 0.0f;
        }
        case SignalBuiltin::this_sig_mr: {
            if (!chain) return -1.0f;
            // Its mast's heads before it.
            const auto own = chain_heads(self);
            const auto before = own.first(static_cast<std::size_t>(std::find(own.begin(), own.end(), index) - own.begin()));
            float result = std::numeric_limits<float>::infinity();
            return lowest_state(heads, before, [&](const std::uint32_t h) { return function_of(h) == fn; }, result) ? result : 0.0f;
        }
        case SignalBuiltin::this_sig_lr: {
            if (!chain) return -1.0f;
            float result = -1.0f;
            static_cast<void>(highest_state(heads, chain_heads(self), [&](const std::uint32_t h) { return h != index && function_of(h) == fn; }, result));
            return result;
        }
        default:
            return 0.0f;
        }
    };

    run_signal_code(head.script->code, registers, arguments, argument_count, operand, call, read, write);
    // Listed with what it looked at this time and not the last.
    const auto list = [&](const std::vector<std::uint32_t>& now, const std::vector<std::uint32_t>& had) {
        if (now == had) return;
        for (const auto n : now) {
            if (n >= impl.looked_at_by.size()) continue;
            auto& by = impl.looked_at_by[n];
            if (std::find(by.begin(), by.end(), index) == by.end()) by.push_back(index);
        }
    };
    list(impl.dep_nodes[index], impl.had_nodes);
    list(impl.dep_junctions[index], impl.had_junctions);
    if (node) {
        node->mode = head.mode;
        // A mode the script set spreads to the objects beyond (0x50B6F4),
        // FAILED heads excepted; not when an override holds the head.
        if (!forced && head.mode != 0.0f && self + 1 < chain->size() && (*chain)[self + 1].mode != head.mode) {
            for (auto k = self + 1; k < chain->size(); ++k) {
                auto& beyond = (*chain)[k];
                beyond.mode = head.mode;
                for (const auto h : beyond.heads) {
                    if (static_cast<int>(heads[h].mode) != 2) heads[h].mode = head.mode;
                }
            }
        }
    }
    if (forced) {
        if (forced->aspect) head.state = static_cast<float>(*forced->aspect);
        if (forced->speed) head.speed = *forced->speed;
        if (forced->draw_state) head.draw_state = forced_draw(*forced->draw_state);
    }
    // SHUNT mode without RTS_ShuntingAutoMode: proceed aspects become RESTRICTING.
    if (!config.shunting_auto_mode && static_cast<int>(head.mode) == 1) {
        const auto aspect = static_cast<std::int64_t>(head.state);
        if (aspect >= 3 && aspect <= 7) {
            head.state = 2.0f;
            const auto [draw, speed] = aspect_entry(*head.type, 2);
            head.speed = speed;
            if (draw >= 0) head.draw_state = static_cast<float>(draw);
        }
    }
    return stale;
}

void SignalSystem::update(const std::span<const Train* const> trains, const double dt) {
    auto& impl = *impl_;
    const auto& network = *impl.network;
    stats_.chain_runs = 0;
    stats_.free_runs = 0;

    // 1. Occupancy: every train's extent, walked from the rear to the front.
    impl.previous_occupancy = std::move(impl.occupancy);
    impl.occupancy.clear();
    for (const auto* train : trains) {
        if (!train || !train->placed()) continue;
        const auto rear = train->rear_end();
        if (!rear) continue;
        auto node = rear->node();
        auto offset = rear->offset();
        bool forward = rear->forward();
        double remaining = train->length();
        for (std::size_t guard = 0; guard < 1000 && remaining > 1e-6; ++guard) {
            const auto* info = network.node(node);
            if (!info) break;
            const double available = forward ? info->length - offset : offset;
            const double take = (std::min)(available, remaining);
            impl.occupancy[node].push_back(forward ? Interval{offset, offset + take, train->id()} : Interval{offset - take, offset, train->id()});
            remaining -= take;
            if (remaining <= 1e-6) break;
            MoveStop stop = MoveStop::completed;
            const auto step = next_vector_node(network, node, forward, stop);
            if (!step) break;
            node = step->node;
            forward = step->forward;
            const auto* next = network.node(node);
            offset = forward ? 0.0 : (next ? next->length : 0.0);
        }
    }
    for (auto& [node, intervals] : impl.occupancy) {
        std::sort(intervals.begin(), intervals.end(), [](const Interval& a, const Interval& b) { return a.low < b.low; });
    }
    // The heads whose last run looked at what changed run again.
    const auto changed = [&](const std::uint32_t n, const std::vector<std::vector<std::uint32_t>>& looked_at) {
        if (n >= impl.looked_at_by.size()) return;
        for (const auto h : impl.looked_at_by[n]) {
            if (!impl.dirty[h] && std::find(looked_at[h].begin(), looked_at[h].end(), n) != looked_at[h].end()) impl.dirty[h] = 1;
        }
    };
    for (const auto& [node, intervals] : impl.occupancy) {
        const auto it = impl.previous_occupancy.find(node);
        if (it == impl.previous_occupancy.end() || !same(it->second, intervals)) changed(node, impl.dep_nodes);
    }
    for (const auto& [node, intervals] : impl.previous_occupancy) {
        if (!impl.occupancy.contains(node)) changed(node, impl.dep_nodes);
    }
    for (std::uint32_t n = 1; n < network.node_count(); ++n) {
        const auto* state = network.junction(n);
        if (!state) continue;
        const std::pair now{state->selected, state->occupied};
        if (impl.junctions[n] != now) {
            changed(n, impl.dep_junctions);
            impl.junctions[n] = now;
        }
    }

    // Flash timers.
    const auto flash = [&] {
        for (auto& head : heads_) {
            if (!head.type || head.type->flash_on <= 0.0f) continue;
            head.flash_timer += static_cast<float>(dt);
            if (head.flash_timer > head.type->flash_on + head.type->flash_off) head.flash_timer = 0.0f;
        }
    };
    if (dispatched_) {
        dispatch_step(trains, dt);
        flash();
        // The trains' chains as they see the heads the dispatcher and the
        // units set, nothing evaluated (2026-11-30: a train the server runs
        // got no signal: its DLLs' ALSN dead, the КЛУБ white, the САУТ 0):
        // the objects ahead of the leading end (and of the other for a
        // player's train), up to three NORMAL ones, for positions() and ahead().
        std::set<std::uint64_t> alive;
        const auto walk = [&](const TrackTraveller& from, std::vector<ChainNode>& chain) {
            chain.clear();
            auto node = from.node();
            double offset = from.offset();
            bool forward = from.forward();
            double walked = 0.0;
            std::uint32_t normals = 0;
            std::set<std::pair<std::uint32_t, bool>> visited;
            bool done = false;
            while (!done) {
                const auto* info = network.node(node);
                if (!info || !visited.insert({node, forward}).second) break;
                std::vector<std::uint32_t> here;
                if (node < impl.node_heads.size()) {
                    for (const auto h : impl.node_heads[node]) {
                        const auto& head = heads_[h];
                        if (head.forward != forward) continue;
                        if (forward ? head.offset < offset : head.offset > offset) continue;
                        here.push_back(h);
                    }
                }
                std::stable_sort(here.begin(), here.end(), [&](const std::uint32_t a, const std::uint32_t b) {
                    return std::abs(heads_[a].offset - offset) < std::abs(heads_[b].offset - offset);
                });
                for (const auto h : here) {
                    const auto& head = heads_[h];
                    const int fn = head.type ? static_cast<int>(head.type->function) : 5;
                    if (!chain.empty() && chain.back().object == head.object) {
                        chain.back().heads.push_back(h);
                        chain.back().min_function = (std::min)(chain.back().min_function, fn);
                        continue;
                    }
                    if (chain.size() >= chain_limit || normals >= 3) {
                        done = true;
                        break;
                    }
                    ChainNode c;
                    c.object = head.object;
                    c.heads = {h};
                    c.distance = walked + std::abs(head.offset - offset);
                    c.min_function = fn;
                    chain.push_back(std::move(c));
                    if (fn == 1) ++normals;
                }
                if (done) break;
                walked += forward ? info->length - offset : offset;
                if (walked > walk_limit) break;
                MoveStop stop = MoveStop::completed;
                const auto step = next_vector_node(network, node, forward, stop);
                if (!step) break;
                node = step->node;
                forward = step->forward;
                const auto* next = network.node(node);
                offset = forward ? 0.0 : (next ? next->length : 0.0);
            }
            std::erase_if(chain, [&](const ChainNode& c) { return static_cast<int>(heads_[c.heads.front()].mode) == 3; });
            // As run_pass evaluates an object: the highest aspect of its
            // obeyed heads, the speed of the head that gives it (no limit,
            // -1, over any; 2026-11-30: a stop head's 0 beside a green one
            // gave the КЛУБ a stop at a green signal, 17 km/h at 214 m).
            for (auto& c : chain) {
                c.aspect = 0.0f;
                c.speed = -1.0f;
                c.head = SignalAhead::no_head;
                for (const auto h : c.heads) {
                    const auto& head = heads_[h];
                    const int fn = head.type ? static_cast<int>(head.type->function) : 0;
                    if (fn == 1 || fn == c.min_function) obey(c, h, head);
                }
            }
        };
        for (const auto* train : trains) {
            if (!train || !train->placed()) continue;
            alive.insert(train->id());
            auto& state = impl.trains[train->id()];
            const auto lead = train->leading_end();
            const auto front = train->front_end();
            state.lead_is_front = !front || !lead ||
                                  (front->node() == lead->node() && std::abs(front->offset() - lead->offset()) < 1e-3 && front->forward() == lead->forward());
            if (lead) {
                walk(*lead, state.chain);
            } else {
                state.chain.clear();
            }
            state.other_chain.clear();
            if (impl.player && impl.player(*train))
                if (const auto other = train->trailing_end()) walk(*other, state.other_chain);
            state.ahead = {};
            for (const auto& c : state.chain) {
                if (c.min_function != 1) continue;
                state.ahead = {.valid = true,
                               .object = c.object,
                               .distance = c.distance,
                               .aspect = static_cast<formats::SignalAspect>(std::clamp(static_cast<int>(c.aspect), 0, 9)),
                               .speed = c.speed,
                               .head = c.head};
                break;
            }
        }
        std::erase_if(impl.trains, [&](const auto& entry) { return !alive.contains(entry.first); });
        return;
    }

    const Walker walker{network, heads_, impl.node_heads, impl.occupancy, impl.visited, impl.step};
    std::swap(impl.in_chain, impl.was_in_chain);
    std::fill(impl.in_chain.begin(), impl.in_chain.end(), char{0});

    // 2. Train chains (0x508520). One pass: collect the objects ahead of
    // `from` and run them from the farthest to the nearest. `authority`: the
    // reserved way ahead of `from`; `off_path`: every head runs with
    // `enabled` 0 (the far end of a train that has a path).
    // Whether a train obeys heads of function `fn` (besides NORMAL, which all
    // obey) when they are an object's lowest function.
    const auto obeys = [](const TrainSignalSettings* settings, const int fn) {
        if (fn == 1) return true;
        if (!settings) return false;
        return (fn == 2 && settings->obey_shunting) || (fn == 3 && settings->obey_distance) || (fn == 5 && settings->obey_info);
    };
    const auto run_pass = [&](const TrackTraveller& from, std::vector<ChainNode>& chain, const std::optional<double> authority,
                              const bool off_path, const double passing, const TrainSignalSettings* settings) {
        chain.clear();
        auto node = from.node();
        double offset = from.offset();
        bool forward = from.forward();
        double walked = 0.0;
        std::uint32_t normal_count = 0;
        std::uint32_t needed = 1; // train +164 (0 for player trains, PROBABLE) + 1
        std::set<std::pair<std::uint32_t, bool>> visited;
        bool done = false;
        while (!done && chain.size() < chain_limit) {
            const auto* info = network.node(node);
            if (!info || !visited.insert({node, forward}).second) break;
            std::vector<std::uint32_t> here;
            if (node < impl.node_heads.size()) {
                for (const auto h : impl.node_heads[node]) {
                    const auto& head = heads_[h];
                    if (head.forward != forward) continue;
                    if (forward ? head.offset < offset : head.offset > offset) continue;
                    here.push_back(h);
                }
            }
            if (!forward) std::reverse(here.begin(), here.end());
            for (const auto h : here) {
                const auto& head = heads_[h];
                const double distance = walked + std::abs(head.offset - offset);
                if (!chain.empty() && chain.back().object == head.object) {
                    chain.back().heads.push_back(h);
                    continue;
                }
                if (chain.size() >= chain_limit || normal_count >= needed) {
                    done = true;
                    break;
                }
                chain.push_back({.object = head.object, .heads = {h}, .distance = distance});
            }
            // Recount NORMAL objects and the look-ahead length (heads of one
            // object can sit at the same item position in any order).
            normal_count = 0;
            for (std::size_t k = 0; k < chain.size(); ++k) {
                auto& chain_node = chain[k];
                chain_node.min_function = 5;
                bool normal = false;
                for (const auto h : chain_node.heads) {
                    const auto fn = heads_[h].type ? static_cast<int>(heads_[h].type->function) : 5;
                    if (fn == 1) {
                        chain_node.min_function = 1;
                        normal = true;
                    } else if (fn < chain_node.min_function) {
                        chain_node.min_function = fn;
                    }
                }
                if (normal) ++normal_count;
                if ((normal_count == 1 || k == 0) && normal) {
                    for (const auto h : chain_node.heads) {
                        if (heads_[h].type) needed = (std::max)(needed, heads_[h].type->num_clear_ahead + 2);
                    }
                }
            }
            if (done) break;
            walked += forward ? info->length - offset : offset;
            if (walked > walk_limit) break;
            MoveStop stop = MoveStop::completed;
            const auto step = next_vector_node(network, node, forward, stop);
            if (!step) break;
            node = step->node;
            forward = step->forward;
            const auto* next = network.node(node);
            offset = forward ? 0.0 : (next ? next->length : 0.0);
        }
        // Objects whose first head is EXCL are left out (0x508520).
        std::erase_if(chain, [&](const ChainNode& c) { return static_cast<int>(heads_[c.heads.front()].mode) == 3; });
        // A signal the train passes this step (within `passing`) does not
        // count: with it the farthest one ran disabled and showed stop for
        // that step, and ALSN dropped to КЖ for 100-200 ms at every block
        // signal (testers 2026-11-26: САВПЭ "впереди красный").
        std::uint32_t passed_normals = 0;
        for (const auto& c : chain)
            if (c.min_function == 1 && c.distance <= passing) ++passed_normals;
        const bool count_reached = normal_count - (std::min)(passed_normals, normal_count) >= needed;
        // The train's mode flags (0x508520): SHUNT or NORMAL for every object
        // and head of its chain, FAILED heads excepted.
        for (auto& chain_node : chain) {
            chain_node.mode = 0.0f;
            if (!settings || !settings->mode) continue;
            chain_node.mode = *settings->mode == SignalMode::shunt ? 1.0f : 0.0f;
            for (const auto h : chain_node.heads) {
                if (static_cast<int>(heads_[h].mode) != 2) heads_[h].mode = chain_node.mode;
            }
        }

        // Evaluate from the farthest to the nearest.
        bool seen_normal = false;
        for (std::size_t k = chain.size(); k-- > 0;) {
            auto& chain_node = chain[k];
            chain_node.aspect = 0.0f;
            chain_node.speed = -1.0f;
            chain_node.head = SignalAhead::no_head;
            float enabled = 2.0f;
            if (chain_node.min_function == 1) {
                if (!seen_normal && count_reached) enabled = 0.0f;
                seen_normal = true;
            }
            if (off_path || (authority && chain_node.distance > *authority + 1.0)) enabled = 0.0f;
            for (const auto h : chain_node.heads) {
                auto& head = heads_[h];
                head.enabled = enabled;
                impl.stale[h] = run_head(impl, heads_, h, &chain, k, *config_, walker);
                ++stats_.chain_runs;
                head.enabled = chain_node.distance > passing ? 2.0f : 0.0f;
                impl.in_chain[h] = 1;
                impl.dirty[h] = 0;
                const int fn = head.type ? static_cast<int>(head.type->function) : 0;
                const bool obeyed = fn == 1 || (fn == chain_node.min_function && obeys(settings, fn));
                if (obeyed) obey(chain_node, h, head);
            }
        }
    };

    std::set<std::uint64_t> alive;
    for (const auto* train : trains) {
        if (!train || !train->placed()) continue;
        alive.insert(train->id());
        auto& state = impl.trains[train->id()];
        state.chain.clear();
        state.other_chain.clear();
        auto lead = train->leading_end();
        if (!lead) continue;
        auto other = train->trailing_end();
        const bool was_front = state.lead_is_front;
        {
            const auto front = train->front_end();
            state.lead_is_front = !front || (front->node() == lead->node() && std::abs(front->offset() - lead->offset()) < 1e-3
                                             && front->forward() == lead->forward());
        }
        const double passing = std::abs(train->speed()) * dt * 1.5;
        const auto authority = impl.authority ? impl.authority(*train) : std::nullopt;
        // A train on a path looks along it, unless it runs the other way now.
        // Given to the end it last moved by, the way back from a reverse
        // point opened no signal while the train stood (testers 2026-12-25:
        // an exit signal a scenario tells the player to wait for stayed at
        // danger), and a traffic train saw the signals behind it.
        bool on_way = !authority || authority->front_leads == state.lead_is_front;
        if (!on_way && other) {
            const double speed = train->speed();
            const bool runs_against = std::abs(speed) >= 0.1 && (speed > 0.0) == state.lead_is_front;
            if (!runs_against) {
                std::swap(lead, other);
                state.lead_is_front = !state.lead_is_front;
                on_way = true;
            }
        }
        // The other end leads: its signals are not the ones the last step
        // watched, and none of those was passed.
        if (state.lead_is_front != was_front) state.nearest_object = no_index;
        const auto flags = impl.train_settings.find(train->id());
        const TrainSignalSettings* settings = flags == impl.train_settings.end() ? nullptr : &flags->second;
        const auto reserved = authority ? std::optional{authority->ahead} : std::nullopt;
        run_pass(*lead, state.chain, on_way ? reserved : std::nullopt, !on_way, passing, settings);
        // The player's train: the other end too, also when it stands or
        // backs off (0x508520 runs both passes for train types 1 and 4). A
        // train with a path has its way at one end only. Other trains run
        // the front pass when moving forward or flag +4 bit 0x80 is clear,
        // the rear one when moving back or it is set; what the flag is is
        // UNKNOWN, so they keep the end they last moved towards.
        if (impl.player && impl.player(*train)) {
            if (other) run_pass(*other, state.other_chain, on_way ? std::nullopt : reserved, authority && on_way, passing, settings);
        }
        // What the train sees, and passes.
        state.ahead = {};
        for (const auto& chain_node : state.chain) {
            if (!obeys(settings, chain_node.min_function)) continue;
            state.ahead = {.valid = true,
                           .object = chain_node.object,
                           .distance = chain_node.distance,
                           .aspect = static_cast<formats::SignalAspect>(std::clamp(static_cast<int>(chain_node.aspect), 0, 9)),
                           .speed = chain_node.speed,
                           .head = chain_node.head};
            break;
        }
        const auto nearest = state.ahead.valid ? state.ahead.object : no_index;
        if (state.nearest_object != no_index && nearest != state.nearest_object
            && state.nearest_distance < std::abs(train->speed()) * dt * 4.0 + 1.0) {
            impl.passes.push_back({.train = train->id(),
                                   .object = state.nearest_object,
                                   .aspect = static_cast<formats::SignalAspect>(std::clamp(static_cast<int>(state.nearest_aspect), 0, 9))});
        }
        // The aspect a pass is judged by is the one shown while the train was
        // still beyond the passing distance (RTS 0x508520: an object being
        // passed now is no longer run for the train); at the signal itself
        // the train's own front may already count in its block.
        const bool new_object = nearest != state.nearest_object;
        state.nearest_object = nearest;
        state.nearest_distance = state.ahead.valid ? state.ahead.distance : 0.0;
        if (new_object || state.nearest_distance > passing + 0.5) {
            state.nearest_aspect = state.ahead.valid ? static_cast<float>(state.ahead.aspect) : 0.0f;
        }
    }
    std::erase_if(impl.trains, [&](const auto& entry) { return !alive.contains(entry.first); });

    // 3. Free-running heads (0x479AFC): no train chain this step.
    stats_.always_run_heads = 0;
    for (std::uint32_t h = 0; h < heads_.size(); ++h) {
        if (impl.in_chain[h]) continue;
        auto& head = heads_[h];
        if (impl.was_in_chain[h]) impl.dirty[h] = 1;
        const int mode = static_cast<int>(head.mode);
        if (mode != 2 && mode != 3) head.mode = 0.0f;
        head.enabled = 0.0f;
        if (!full_evaluation_ && !impl.dirty[h] && !impl.always[h] && !impl.stale[h]) continue;
        impl.stale[h] = run_head(impl, heads_, h, nullptr, 0, *config_, walker);
        impl.dirty[h] = 0;
        ++stats_.free_runs;
    }
    for (std::size_t h = 0; h < heads_.size(); ++h) {
        if (impl.always[h] || impl.stale[h]) ++stats_.always_run_heads;
    }
    flash();
}

void SignalSystem::set_authority(std::function<std::optional<ReservedWay>(const Train&)> authority) {
    impl_->authority = std::move(authority);
}

void SignalSystem::set_player(std::function<bool(const Train&)> is_player) {
    impl_->player = std::move(is_player);
}

void SignalSystem::set_override(const std::uint32_t head, const SignalOverride& value) {
    if (head >= heads_.size()) return;
    impl_->overrides[head] = value;
    impl_->dirty[head] = 1;
}

void SignalSystem::clear_override(const std::uint32_t head) {
    if (head >= heads_.size()) return;
    if (impl_->overrides.erase(head)) {
        // The override's mode goes with it (a free run would keep FAILED or
        // EXCL otherwise).
        heads_[head].mode = 0.0f;
        impl_->dirty[head] = 1;
    }
}

void SignalSystem::set_answerer(const std::uint32_t head, const SignalAnswerer who) {
    if (head >= heads_.size() || heads_[head].answerer == who) return;
    heads_[head].answerer = who;
    if (who != SignalAnswerer::map) return; // it shows what it showed until answer()
    heads_[head].mode = 0.0f;
    impl_->dirty[head] = 1;
    const auto& d = impl_->dispatch;
    if (dispatched_ && head < d.unit_of_head.size() && d.unit_of_head[head] != no_index)
        set_unit_mode(d.unit_of_head[head], d.mode[d.unit_of_head[head]]);
}

bool SignalSystem::answer(const std::uint32_t head, const SignalAnswer& value) {
    if (head >= heads_.size() || heads_[head].answerer != SignalAnswerer::openrts) return false;
    auto& h = heads_[head];
    const auto was = h.state;
    const auto state = static_cast<float>(static_cast<int>(value.aspect));
    const auto draw = static_cast<float>(value.draw_state);
    if (was == state && h.draw_state == draw && h.speed == value.speed) return true;
    h.state = state;
    h.draw_state = draw;
    h.speed = value.speed;
    // The unit's aspect at once, and the units before it at the next step. In
    // the game's way a train's chain reads the head as it stands, each step.
    auto& d = impl_->dispatch;
    if (dispatched_ && head < d.unit_of_head.size() && d.unit_of_head[head] != no_index) {
        const auto unit = d.unit_of_head[head];
        const int shows = impl_->unit_shows(heads_, unit, d.mode[unit] != UnitMode::manual);
        // Whichever head it is: the scripts before it may ask for any function.
        if (h.state != was || shows != d.aspect[unit]) {
            d.changed[unit] = 1;
            d.rerun[unit] = 1; // its own heads that keep the map's scripts (a route indicator) may look at it too
        }
        d.aspect[unit] = shows;
    }
    return true;
}

const SignalOverride* SignalSystem::override_of(const std::uint32_t head) const {
    const auto it = impl_->overrides.find(head);
    return it == impl_->overrides.end() ? nullptr : &it->second;
}

void SignalSystem::set_train_settings(const std::uint64_t train, const TrainSignalSettings& settings) {
    impl_->train_settings[train] = settings;
}

TrainSignalSettings SignalSystem::train_settings(const std::uint64_t train) const {
    const auto it = impl_->train_settings.find(train);
    return it == impl_->train_settings.end() ? TrainSignalSettings{} : it->second;
}

bool SignalSystem::reads_stale(const std::uint32_t head) const {
    return head < impl_->stale.size() && (impl_->stale[head] || impl_->always[head]);
}

SignalAhead SignalSystem::ahead(const Train& train) const {
    const auto it = impl_->trains.find(train.id());
    return it == impl_->trains.end() ? SignalAhead{} : it->second.ahead;
}

std::vector<SignalPosition> SignalSystem::positions(const Train& train, const bool front) const {
    std::vector<SignalPosition> out;
    const auto it = impl_->trains.find(train.id());
    if (it == impl_->trains.end()) return out;
    const auto& state = it->second;
    const auto& chain = front == state.lead_is_front ? state.chain : state.other_chain;
    for (const auto& node : chain) {
        SignalPosition p;
        p.object = node.object;
        p.distance = node.distance;
        p.speed = node.speed;
        p.shunting = node.object < impl_->shunting.size() && impl_->shunting[node.object];
        // 0x508520: NORMAL -> Aspect[0] (flag 1), DISTANCE -> [1] (2),
        // SHUNTING -> [2] (4), INFO -> [3] (8); the highest state of each.
        for (const auto h : node.heads) {
            const auto& head = heads_[h];
            const int fn = head.type ? static_cast<int>(head.type->function) : 0;
            int slot = -1;
            switch (fn) {
            case 1: slot = 0; p.flags |= 1u; break;
            case 3: slot = 1; p.flags |= 2u; break;
            case 2: slot = 2; p.flags |= 4u; break;
            case 5: slot = 3; p.flags |= 8u; break;
            default: break;
            }
            if (slot < 0) continue;
            const auto state_value = static_cast<std::uint32_t>((std::max)(reading_of(head).number(), 0));
            p.aspect[slot] = (std::max)(p.aspect[slot], state_value);
        }
        out.push_back(p);
    }
    return out;
}

std::optional<double> SignalSystem::other_train(const Train& train, const bool front, const double reach) const {
    const auto& impl = *impl_;
    if (!impl.network) return std::nullopt;
    const auto& network = *impl.network;
    // Both ends face the train's front: behind the rear is the other way.
    const auto end = front ? train.front_end() : train.rear_end();
    if (!end) return std::nullopt;
    auto node = end->node();
    double offset = end->offset();
    bool forward = front ? end->forward() : !end->forward();
    constexpr double touch = 0.01; // a car only touching the end: coupled up, not ahead
    double walked = 0.0;
    std::set<std::pair<std::uint32_t, bool>> visited;
    while (walked <= reach) {
        const auto* info = network.node(node);
        if (!info || !visited.insert({node, forward}).second) break;
        std::optional<double> nearest;
        if (const auto it = impl.occupancy.find(node); it != impl.occupancy.end()) {
            for (const auto& interval : it->second) {
                if (interval.train == train.id()) continue;
                if (forward ? interval.high <= offset + touch : interval.low >= offset - touch) continue;
                const double at = forward ? (std::max)(interval.low, offset) - offset : offset - (std::min)(interval.high, offset);
                if (!nearest || at < *nearest) nearest = at;
            }
        }
        if (nearest) return walked + *nearest <= reach ? std::optional{walked + *nearest} : std::nullopt;
        walked += forward ? info->length - offset : offset;
        MoveStop stop = MoveStop::completed;
        const auto step = next_vector_node(network, node, forward, stop);
        if (!step) break;
        node = step->node;
        forward = step->forward;
        const auto* next = network.node(node);
        offset = forward ? 0.0 : (next ? next->length : 0.0);
    }
    return std::nullopt;
}

std::vector<SignalPosition> SignalSystem::positions_ahead(const Train& train) const {
    const auto it = impl_->trains.find(train.id());
    return it == impl_->trains.end() ? std::vector<SignalPosition>{} : positions(train, it->second.lead_is_front);
}

std::vector<SignalPass> SignalSystem::take_passes() {
    return std::exchange(impl_->passes, {});
}

bool SignalSystem::take_new(const std::span<const Train* const> trains) {
    const bool unknown = std::any_of(trains.begin(), trains.end(), [&](const Train* train) {
        return train && train->placed() && !impl_->trains.contains(train->id());
    });
    if (unknown) update(trains, 0.0);
    return unknown;
}

// ---- the RTS server's way (rts_server.exe, UnitMode) ------------------------------

namespace {

constexpr double next_signal_reach = 50000.0; // m: how far 0x40D1D8 looks for a unit's next signal
const std::vector<std::uint32_t> no_list;

[[nodiscard]] bool type_has(const formats::SignalType& type, const int aspect) {
    return std::any_of(type.aspects.begin(), type.aspects.end(),
                       [&](const formats::SignalAspectEntry& e) { return static_cast<int>(e.aspect) == aspect; });
}

} // namespace

bool head_dark(const SignalHead& head) {
    if (!head.type || head.draw_state < 0.0f) return true;
    const auto draw = static_cast<std::uint32_t>(head.draw_state);
    for (const auto& state : head.type->draw_states)
        if (state.index == draw) return state.lights.empty() && state.semaphore_position < 0.0f;
    return true;
}

// By hue, a light far from white; whitish ones (a route light's 255 215 183,
// a white's 215 243 255) are white. The test install's LightsTabs: red
// 255 20 28 .. 255 60 60, yellow 255 142 13 .. 255 220 0, green 0 255 130
// and 60 255 60, blue 31 117 254 and 75 75 255 (2026-12-21).
std::optional<LightColour> light_colour(const std::array<std::uint8_t, 4>& argb) {
    const float r = argb[1], g = argb[2], b = argb[3];
    const float high = (std::max)({r, g, b}), low = (std::min)({r, g, b});
    if (argb[0] == 0 || high < 16.0f) return std::nullopt;
    const float chroma = high - low;
    if (chroma / high < 0.35f) return LightColour::white;
    float hue;
    if (high == r) hue = 60.0f * std::fmod((g - b) / chroma, 6.0f);
    else if (high == g) hue = 60.0f * ((b - r) / chroma + 2.0f);
    else hue = 60.0f * ((r - g) / chroma + 4.0f);
    if (hue < 0.0f) hue += 360.0f;
    if (hue < 18.0f || hue >= 320.0f) return LightColour::red;
    if (hue < 75.0f) return LightColour::yellow;
    if (hue < 175.0f) return LightColour::green;
    if (hue < 265.0f) return LightColour::blue;
    return LightColour::other;
}

namespace {
float lens_size(const formats::SignalType& type, const formats::SignalConfig& config);
} // namespace

std::vector<LitLight> head_lights(const SignalHead& head, const formats::SignalConfig& config) {
    std::vector<LitLight> out;
    const auto* state = head_picture(head);
    if (!state) return out;
    const float lens = lens_size(*head.type, config);
    for (const auto& lit : state->lights) {
        const formats::SignalLight* light = nullptr;
        for (const auto& candidate : head.type->lights)
            if (candidate.index == lit.light) light = &candidate;
        if (!light) continue;
        const auto* colour = config.find_colour(light->colour);
        if (!colour) continue;
        const auto seen = light_colour(colour->argb);
        if (!seen || (*seen == LightColour::white && light->radius < 0.5f * lens)) continue;
        out.push_back({.colour = *seen, .argb = colour->argb, .flashing = lit.flashing, .height = light->position[1]});
    }
    std::stable_sort(out.begin(), out.end(), [](const LitLight& a, const LitLight& b) { return a.height > b.height; });
    // The green stripes (every NORMAL head of the test installs with three greens lit has them
    // 0.22 m apart in a row; the second stripe's row 0.3 m under the first).
    for (std::size_t k = 0; k < out.size(); ++k) {
        std::size_t end = k + 1;
        while (end < out.size() && out[end].colour == out[k].colour && out[end].flashing == out[k].flashing
               && out[k].height - out[end].height < 0.05f)
            ++end;
        if (out[k].colour != LightColour::green || end - k < 3) continue;
        out[k].stripe = true;
        out.erase(out.begin() + static_cast<std::ptrdiff_t>(k) + 1, out.begin() + static_cast<std::ptrdiff_t>(end));
    }
    return out;
}

namespace {

std::optional<LightColour> lamp_colour(const formats::SignalLight& light, const formats::SignalConfig& config) {
    const auto* colour = config.find_colour(light.colour);
    return colour ? light_colour(colour->argb) : std::nullopt;
}

// A lens's size on a head: its largest red, yellow, green or blue lamp (the test installs' white
// lenses are 0.8 of it or more, a route indicator's lamps under 0.25: 2026-12-25).
float lens_size(const formats::SignalType& type, const formats::SignalConfig& config) {
    float size = 0.0f;
    for (const auto& light : type.lights) {
        const auto colour = lamp_colour(light, config);
        if (colour == LightColour::red || colour == LightColour::yellow || colour == LightColour::green || colour == LightColour::blue)
            size = (std::max)(size, light.radius);
    }
    return size;
}

// Does a head of the type show this aspect by a white lens, no coloured one lit with it? `mast`: the
// lenses' size of its mast, for a head of white lamps alone.
bool lights_white(const formats::SignalType& type, const int aspect, const float mast, const formats::SignalConfig& config) {
    const int draw = aspect_entry(type, aspect).first;
    const auto state = std::find_if(type.draw_states.begin(), type.draw_states.end(), [&](const auto& s) { return static_cast<int>(s.index) == draw; });
    if (state == type.draw_states.end()) return false;
    float size = lens_size(type, config);
    if (size <= 0.0f) size = mast;
    bool white = false;
    for (const auto& lit : state->lights)
        for (const auto& light : type.lights) {
            if (light.index != lit.light) continue;
            const auto colour = lamp_colour(light, config);
            if (!colour || *colour == LightColour::other) continue;
            if (*colour != LightColour::white) return false;
            white = white || light.radius >= 0.5f * size;
        }
    return white;
}

// The same of a mast: the largest of its heads'.
float lens_size(const std::span<const formats::SignalType* const> types, const formats::SignalConfig& config) {
    float size = 0.0f;
    for (const auto* type : types)
        if (type) size = (std::max)(size, lens_size(*type, config));
    return size;
}

} // namespace

InvitationLamps invitation_lamps(const std::span<const formats::SignalType* const> types, const formats::SignalConfig& config) {
    InvitationLamps out;
    const float mast = lens_size(types, config);
    for (const auto* type : types) {
        if (!type) continue;
        float size = lens_size(*type, config);
        if (size <= 0.0f) size = mast; // a head of white lamps alone: by the mast's lenses
        for (const auto& light : type->lights) {
            const auto colour = lamp_colour(light, config);
            if (type->function == formats::SignalFunction::normal && (colour == LightColour::yellow || colour == LightColour::green)) out.train = true;
            if (colour == LightColour::white && light.radius >= 0.5f * size) out.white = true;
        }
    }
    return out;
}

bool shunting_signal(const std::span<const formats::SignalType* const> types, const formats::SignalConfig& config) {
    const float size = lens_size(types, config);
    bool white = false;
    for (const auto* type : types) {
        if (!type) continue;
        // The white and red signal covering a bridge or a crossing opens to trains with its white (CLEAR_2).
        const bool opens = std::any_of(type->aspects.begin(), type->aspects.end(), [](const formats::SignalAspectEntry& entry) {
            return entry.aspect == formats::SignalAspect::clear_1 || entry.aspect == formats::SignalAspect::clear_2;
        });
        for (const auto& light : type->lights) {
            const auto colour = lamp_colour(light, config);
            if (colour == LightColour::yellow || colour == LightColour::green) return false;
            if (colour == LightColour::white && light.radius >= 0.5f * size && !opens) white = true;
        }
    }
    return white && size > 0.0f; // with a red or a blue lens: a white one alone is a marker
}

bool white_lens_apart(const std::span<const formats::SignalType* const> mast, const std::span<const formats::SignalType* const> apart,
                      const formats::SignalConfig& config) {
    const float size = lens_size(mast, config);
    if (size <= 0.0f || lens_size(apart, config) > 0.0f) return false;
    for (const auto* type : apart) {
        if (!type) continue;
        for (const auto& light : type->lights)
            if (lamp_colour(light, config) == LightColour::white && light.radius >= 0.5f * size) return true;
    }
    return false;
}

InvitationLamps invitation_lamps(const std::span<const SignalHead> all, const std::span<const std::uint32_t> heads, const formats::SignalConfig& config) {
    std::vector<const formats::SignalType*> types;
    types.reserve(heads.size());
    const SignalHead* at = nullptr; // the mast's place: its first placed head
    for (const auto h : heads) {
        if (h >= all.size()) continue;
        if (all[h].type) types.push_back(all[h].type);
        if (!at && all[h].placed) at = &all[h];
    }
    auto out = invitation_lamps(types, config);
    if (!out.missing() || !at) return out;
    // Its white lens standing apart: the heads of another signal on the mast's node, facing its way,
    // within the reach; those at one offset are one signal's.
    std::map<double, std::vector<const formats::SignalType*>> beside;
    for (std::uint32_t h = 0; h < all.size(); ++h) {
        const auto& head = all[h];
        if (!head.placed || !head.type || head.node != at->node || head.forward != at->forward) continue;
        if (std::abs(head.offset - at->offset) > invitation_head_reach) continue;
        if (std::find(heads.begin(), heads.end(), h) != heads.end()) continue;
        beside[head.offset].push_back(head.type);
    }
    for (const auto& group : beside)
        if (white_lens_apart(types, group.second, config)) out.white = true;
    return out;
}

// 0x402F80: per vector node in TDB order, per signal item in TrItemRefs
// order, a unit for the first item of each place (offset) and direction,
// holding every item of the node at that place and direction
// (rts_signal_objects).
void SignalSystem::build_units() {
    auto& impl = *impl_;
    auto& d = impl.dispatch;
    d.items.clear();
    d.heads.clear();
    d.unit_of_item.clear();
    d.unit_node.clear();
    d.moved.clear();
    for (auto& object : rts_signal_objects(impl.network->database())) {
        const auto unit = static_cast<std::uint32_t>(d.items.size());
        for (const auto item : object.items) d.unit_of_item[item] = unit;
        if (object.moved) d.moved.insert(object.items.front());
        d.unit_node.push_back(object.node);
        d.items.push_back(std::move(object.items));
    }
    d.heads.assign(d.items.size(), {});
    d.unit_of_head.assign(heads_.size(), no_index);
    for (std::uint32_t h = 0; h < heads_.size(); ++h) {
        const auto it = d.unit_of_item.find(heads_[h].track_item);
        if (it == d.unit_of_item.end()) continue;
        d.heads[it->second].push_back(h);
        d.unit_of_head[h] = it->second;
    }
}

void SignalSystem::build_chains() {
    auto& impl = *impl_;
    auto& d = impl.dispatch;
    const auto& network = *impl.network;
    d.selected.assign(network.node_count(), no_index);
    for (std::uint32_t n = 1; n < network.node_count(); ++n) {
        if (const auto* state = network.junction(n)) d.selected[n] = state->selected;
    }
    d.chains.assign(d.heads.size(), {});
    for (std::uint32_t u = 0; u < d.heads.size(); ++u) {
        auto& chain = d.chains[u];
        chain.push_back({.object = u, .heads = d.heads[u], .min_function = d.lowest[u]});
        d.rerun[u] = 1;
        const SignalHead* first = nullptr;
        for (const auto h : d.heads[u]) {
            if (heads_[h].placed) {
                first = &heads_[h];
                break;
            }
        }
        if (!first) continue;
        // The units ahead of its first head, the way it faces, in order
        // (each with its heads facing that way).
        auto node = first->node;
        double offset = first->offset;
        bool forward = first->forward;
        double walked = 0.0;
        std::set<std::pair<std::uint32_t, bool>> visited;
        bool done = false;
        while (!done) {
            const auto* info = network.node(node);
            if (!info || !visited.insert({node, forward}).second) break;
            if (node < impl.node_heads.size()) {
                const auto& list = impl.node_heads[node];
                for (std::size_t i = 0; i < list.size(); ++i) {
                    const auto h = list[forward ? i : list.size() - 1 - i];
                    const auto& head = heads_[h];
                    const auto unit = d.unit_of_head[h];
                    if (unit == no_index || unit == u || head.forward != forward) continue;
                    if (forward ? head.offset < offset : head.offset > offset) continue;
                    if (chain.back().object == unit) {
                        chain.back().heads.push_back(h);
                        continue;
                    }
                    if (chain.size() >= chain_limit) {
                        done = true;
                        break;
                    }
                    chain.push_back({.object = unit,
                                     .heads = {h},
                                     .distance = walked + std::abs(head.offset - offset),
                                     .min_function = d.lowest[unit]});
                }
            }
            if (done) break;
            walked += forward ? info->length - offset : offset;
            if (walked > next_signal_reach) break;
            MoveStop stop = MoveStop::completed;
            const auto step = next_vector_node(network, node, forward, stop);
            if (!step) break;
            node = step->node;
            forward = step->forward;
            const auto* next = network.node(node);
            offset = forward ? 0.0 : (next ? next->length : 0.0);
        }
    }
}

// 0x40CD40: the unit's heads run with `enabled` = its mode, seeing the units
// ahead at their aspects; its aspect is the strongest of its heads of its
// lowest function.
void SignalSystem::run_unit(const std::uint32_t unit, const bool step) {
    auto& impl = *impl_;
    auto& d = impl.dispatch;
    if (unit >= d.chains.size()) return;
    const Walker walker{*impl.network, heads_, impl.node_heads, impl.occupancy, impl.visited, impl.step};
    auto& chain = d.chains[unit];
    for (std::size_t k = 0; k < chain.size(); ++k) {
        chain[k].aspect = k == 0 ? 0.0f : static_cast<float>(d.aspect[chain[k].object]);
        chain[k].speed = -1.0f;
        chain[k].mode = 0.0f;
    }
    const auto enabled = static_cast<float>(static_cast<int>(d.mode[unit]));
    const bool closed = d.mode[unit] == UnitMode::manual && d.shunting[unit] != 0;
    constexpr int white_aspect = static_cast<int>(formats::SignalAspect::restricting);
    for (const auto h : d.heads[unit]) {
        auto& head = heads_[h];
        head.enabled = enabled;
        impl.stale[h] = run_head(impl, heads_, h, &chain, 0, *config_, walker);
        impl.dirty[h] = 0;
        ++stats_.free_runs;
        // A closed shunting signal shows its closing aspect, never the white: the scripts of the white and
        // blue ones (T_Small_WBW and its like) do not read `enabled`, they turn white wherever the switches
        // lead to a signal at red, set by nobody (testers 2026-12-26: Kuban's Староминская-Тимашевская,
        // М10 and М6 white after a cancel, М8 with the switches thrown). rts_server.exe keeps what the one
        // run gave.
        if (closed && head.answerer == SignalAnswerer::map && head.type && reading_of(head).number() == white_aspect) {
            for (const auto aspect : {formats::SignalAspect::stop_and_proceed, formats::SignalAspect::stop}) {
                if (!type_has(*head.type, static_cast<int>(aspect))) continue;
                const auto [draw, speed] = aspect_entry(*head.type, static_cast<int>(aspect));
                head.state = static_cast<float>(static_cast<int>(aspect));
                head.draw_state = static_cast<float>(draw);
                head.speed = speed;
                break;
            }
        }
    }
    const int best = impl.unit_shows(heads_, unit, step);
    if (best != d.aspect[unit]) d.changed[unit] = 1;
    d.aspect[unit] = best;
    d.rerun[unit] = 0;
}

void SignalSystem::dispatch_step(const std::span<const Train* const> trains, const double dt) {
    auto& impl = *impl_;
    auto& d = impl.dispatch;
    const auto& network = *impl.network;
    stats_.free_runs = 0;
    std::swap(d.changed_before, d.changed);
    std::fill(d.changed.begin(), d.changed.end(), char{0});
    // A junction thrown: every unit's next signals again (0x40CE20 renews
    // those behind it).
    for (std::uint32_t n = 1; n < network.node_count() && n < d.selected.size(); ++n) {
        const auto* state = network.junction(n);
        if (state && state->selected != d.selected[n]) {
            build_chains();
            break;
        }
    }
    // A train's leading end reaching an open signal closes it (0x45A1DC): the
    // heads facing its way within its step (and a metre) ahead.
    for (const auto* train : trains) {
        if (!train || !train->placed()) continue;
        const double speed = std::abs(train->speed());
        if (speed < 1e-3) continue;
        const auto lead = train->leading_end();
        if (!lead) continue;
        const double reach = speed * dt + 1.0;
        // The server knows a player's train from its positions, late and
        // carried on at its last speed: closed as its head reached it, an
        // open signal went red in front of the driver, his КЛУБ braking on
        // КЖ (testers 2026-11-28). Closed once the head is past it by 5 m
        // and a second's run.
        const double margin = 5.0 + speed;
        TrackTraveller back(*impl.network, lead->node(), lead->offset(), !lead->forward());
        back.move(margin);
        auto node = back.node();
        double offset = back.offset();
        bool forward = !back.forward();
        double walked = 0.0;
        std::set<std::pair<std::uint32_t, bool>> visited;
        while (walked <= reach) {
            const auto* info = network.node(node);
            if (!info || !visited.insert({node, forward}).second) break;
            if (node < impl.node_heads.size()) {
                for (const auto h : impl.node_heads[node]) {
                    const auto& head = heads_[h];
                    const auto unit = d.unit_of_head[h];
                    if (unit == no_index || head.forward != forward) continue;
                    const double ahead = forward ? head.offset - offset : offset - head.offset;
                    if (ahead < 0.0 || walked + ahead > reach) continue;
                    if (d.mode[unit] != UnitMode::open) continue;
                    d.mode[unit] = UnitMode::manual;
                    run_unit(unit);
                    d.closed.push_back(unit);
                }
            }
            walked += forward ? info->length - offset : offset;
            MoveStop stop = MoveStop::completed;
            const auto step = next_vector_node(network, node, forward, stop);
            if (!step) break;
            node = step->node;
            forward = step->forward;
            const auto* next = network.node(node);
            offset = forward ? 0.0 : (next ? next->length : 0.0);
        }
    }
    // Every open or automatic unit (0x40CBB4), when something it reads
    // changed: its track (block_state, route_set), the junctions, the aspect
    // of a unit ahead. A manual unit that only repeats (no train or shunting
    // head: a repeater, a distance signal) runs so too, with `enabled` 0,
    // unless an aspect is held on it. Its script, not reading `enabled`,
    // gives what the signal ahead shows, and run once at its closing it
    // kept that whatever that signal did later (testers 2026-12-12:
    // Uspensk's Богурово, a train received on track 1, the exit signal red
    // and its repeater green: the train's head had closed the repeater
    // while the exit was still open). rts_server.exe runs no manual unit.
    for (std::uint32_t u = 0; u < d.heads.size(); ++u) {
        const bool manual = d.mode[u] == UnitMode::manual;
        if (manual && (d.held[u] || d.lowest[u] < static_cast<int>(formats::SignalFunction::distance))) continue;
        bool due = full_evaluation_ || d.rerun[u];
        for (const auto h : d.heads[u]) due = due || impl.dirty[h] || impl.always[h] || impl.stale[h];
        const auto& chain = d.chains[u];
        for (std::size_t k = 1; k < chain.size() && !due; ++k) {
            due = d.changed[chain[k].object] || d.changed_before[chain[k].object];
        }
        if (due) run_unit(u, !manual);
    }
}

void SignalSystem::set_dispatched(const bool on) {
    auto& impl = *impl_;
    auto& d = impl.dispatch;
    dispatched_ = on;
    std::fill(impl.dirty.begin(), impl.dirty.end(), char{1});
    if (!on) {
        d = {};
        return;
    }
    build_units();
    const auto n = d.heads.size();
    d.mode.assign(n, UnitMode::manual);
    d.aspect.assign(n, 0);
    d.pinned.assign(n, char{0});
    d.held.assign(n, char{0});
    d.defaults.assign(n, std::nullopt);
    d.lowest.assign(n, 5);
    d.shunting.assign(n, char{0});
    d.rerun.assign(n, char{1});
    d.changed.assign(n, char{0});
    d.changed_before.assign(n, char{0});
    d.closed.clear();
    std::vector<const formats::SignalType*> types;
    for (std::uint32_t u = 0; u < n; ++u) {
        types.clear();
        for (const auto h : d.heads[u]) {
            if (!heads_[h].type) continue;
            d.lowest[u] = (std::min)(d.lowest[u], static_cast<int>(heads_[h].type->function));
            types.push_back(heads_[h].type);
        }
        d.shunting[u] = shunting_signal(types, *config_) ? 1 : 0;
    }
    impl.trains.clear();
    impl.passes.clear();
    std::fill(impl.in_chain.begin(), impl.in_chain.end(), char{0});
    std::fill(impl.was_in_chain.begin(), impl.was_in_chain.end(), char{0});
    build_chains();
    // 0x402F80: manual, each run once with `enabled` 0.
    for (std::uint32_t u = 0; u < n; ++u) run_unit(u);
    std::fill(d.changed.begin(), d.changed.end(), char{0});
}

std::size_t SignalSystem::unit_count() const {
    return dispatched_ ? impl_->dispatch.heads.size() : 0;
}

std::vector<TrackPoint> SignalSystem::unit_places(const std::uint32_t unit) const {
    const auto& impl = *impl_;
    const auto& d = impl.dispatch;
    if (unit >= d.items.size() || d.items[unit].empty()) return {};
    const auto first = d.items[unit].front();
    const auto& db = impl.network->database();
    if (first >= db.items.size() || !db.items[first].has_position) return {};
    const auto& item = db.items[first];
    const TrackPoint at{.tile_x = item.tile_x, .tile_z = item.tile_z, .x = item.x, .y = item.y, .z = item.z};
    if (!d.moved.contains(first)) return {at};
    const auto node_index = unit < d.unit_node.size() ? d.unit_node[unit] : 0u;
    if (const auto moved = rts_moved_place(*impl.network, node_index, item, impl.network)) return {*moved};
    return {};
}

namespace {

// Where 0x429BB4 finds an item on its node, metres from the node's start (rts_moved_place).
std::optional<double> found_on_node(const TrackNetwork& network, const std::uint32_t node_index, const formats::TrackItem& item) {
    if (!item.has_position) return std::nullopt;
    const TrackPoint at{.tile_x = item.tile_x, .tile_z = item.tile_z, .x = item.x, .y = item.y, .z = item.z};
    // 0x402F80 moves it from where 0x429BB4 finds it on its node: the
    // first point, walking each section from its start in steps of 5 m
    // (a section whose start is farther than its length + 0.1 m skipped),
    // within 2.6 m of it; then 20 m along the track, the way against the
    // node for direction 0, along it for 1 (as the route databases have it).
    const auto* node = network.node(node_index);
    if (!node) return std::nullopt;
    for (const auto& section : node->sections) {
        const auto start = network.point(node_index, section.start);
        if (!start || distance(*start, at) > section.length + 0.1) continue;
        for (double along = 0.0; along < section.length; along += 5.0) {
            const auto p = network.point(node_index, section.start + along);
            if (p && distance(*p, at) < 2.6) return section.start + along;
        }
    }
    return std::nullopt;
}

} // namespace

std::optional<TrackPoint> rts_moved_place(const TrackNetwork& network, const std::uint32_t node_index, const formats::TrackItem& item,
                                          TrackNetwork* const walk_on) {
    const auto found = found_on_node(network, node_index, item);
    if (!found) return std::nullopt;
    const auto* node = network.node(node_index);
    const double to = *found + (item.signal_direction != 0 ? 20.0 : -20.0);
    if (to >= 0.0 && to <= node->length) return network.point(node_index, to);
    if (!walk_on) return std::nullopt;
    TrackTraveller walk(*walk_on, node_index, *found, item.signal_direction != 0);
    if (!walk.move(20.0).ok()) return std::nullopt;
    return walk.pose();
}

std::vector<TrackPoint> rts_moved_places(const TrackNetwork& network, const std::uint32_t node_index, const formats::TrackItem& item) {
    std::vector<TrackPoint> places;
    const auto found = found_on_node(network, node_index, item);
    if (!found) return places;
    struct Walk {
        std::uint32_t node;
        double offset;
        bool forward;
        double left;
    };
    std::vector<Walk> walks{{node_index, *found, item.signal_direction != 0, 20.0}};
    // 20 m have few switches in them; the bound is for a broken database.
    for (std::size_t i = 0; i < walks.size() && walks.size() < 64; ++i) {
        const auto w = walks[i];
        const auto* node = network.node(w.node);
        const double room = w.forward ? node->length - w.offset : w.offset;
        if (w.left <= room) {
            if (const auto p = network.point(w.node, w.offset + (w.forward ? w.left : -w.left))) places.push_back(*p);
            continue;
        }
        // Through the junctions there: a branch onto the trunk, the trunk onto every branch (a pin's
        // direction to a junction: 1 its trunk; to a vector node: 1 its start).
        if (node->pins.size() < 2) continue;
        std::vector<formats::TrackPin> pins{node->pins[w.forward ? 1 : 0]};
        for (std::size_t k = 0; k < pins.size() && pins.size() < 64; ++k) {
            const auto pin = pins[k];
            const auto* next = network.node(pin.node);
            if (!next) continue;
            if (next->kind == formats::TrackNodeKind::vector) {
                walks.push_back({pin.node, pin.direction == 1 ? 0.0 : next->length, pin.direction == 1, w.left - room});
            } else if (next->kind == formats::TrackNodeKind::junction && next->pins.size() > 1) {
                if (pin.direction == 1) pins.insert(pins.end(), next->pins.begin() + 1, next->pins.end());
                else pins.push_back(next->pins.front());
            }
        }
    }
    return places;
}

std::vector<RtsSignalObject> rts_signal_objects(const formats::TrackDatabase& db) {
    std::vector<RtsSignalObject> objects;
    std::set<std::uint32_t> owned; // items already in an object
    std::set<std::uint32_t> moved; // items 0x402F80 moves
    const auto signal = [&](const std::uint32_t item) { return item < db.items.size() && db.items[item].kind == formats::TrackItemKind::signal; };
    const auto same = [&](const std::uint32_t a, const std::uint32_t b) {
        return db.items[a].distance == db.items[b].distance && db.items[a].signal_direction == db.items[b].signal_direction;
    };
    for (const auto& node : db.nodes) {
        if (node.kind != formats::TrackNodeKind::vector) continue;
        const auto& refs = node.items;
        for (std::size_t k = 0; k < refs.size(); ++k) {
            if (!signal(refs[k])) continue;
            bool first = true;
            for (std::size_t j = 0; j < k && first; ++j) {
                if (signal(refs[j]) && same(refs[j], refs[k])) first = false;
            }
            if (!first) continue;
            auto& object = objects.emplace_back();
            object.node = node.index;
            for (std::size_t m = k; m < refs.size(); ++m) {
                if (signal(refs[m]) && same(refs[m], refs[k]) && owned.insert(refs[m]).second) object.items.push_back(refs[m]);
            }
            // The first item after it at this place facing the other way is
            // moved 20 m along the track (0x402F80).
            for (std::size_t m = k + 1; m < refs.size(); ++m) {
                if (signal(refs[m]) && db.items[refs[m]].distance == db.items[refs[k]].distance &&
                    db.items[refs[m]].signal_direction != db.items[refs[k]].signal_direction) {
                    moved.insert(refs[m]);
                    break;
                }
            }
        }
    }
    for (auto& object : objects) object.moved = !object.items.empty() && moved.contains(object.items.front());
    return objects;
}

std::optional<TrackPoint> rts_object_place(const TrackNetwork& network, const RtsSignalObject& object, TrackNetwork* const walk_on) {
    if (object.items.empty()) return std::nullopt;
    const auto& db = network.database();
    const auto first = object.items.front();
    if (first >= db.items.size() || !db.items[first].has_position) return std::nullopt;
    const auto& item = db.items[first];
    if (!object.moved) return TrackPoint{.tile_x = item.tile_x, .tile_z = item.tile_z, .x = item.x, .y = item.y, .z = item.z};
    return rts_moved_place(network, object.node, item, walk_on);
}

namespace {

// 0x41F418: the place within 0.2 m of the unit's Position in x, y and z, on its tile.
bool stands_at(const TrackPoint& p, const formats::RouteSignalUnit& unit) {
    return p.tile_x == unit.position.tile_x && p.tile_z == unit.position.tile_z && std::abs(p.x - unit.position.x) <= 0.2 &&
           std::abs(p.y - unit.position.y) <= 0.2 && std::abs(p.z - unit.position.z) <= 0.2;
}

double metres_between(const TrackPoint& p, const formats::RouteSignalUnit& unit) {
    const double dx = (p.tile_x - unit.position.tile_x) * 2048.0 + p.x - unit.position.x;
    const double dz = (p.tile_z - unit.position.tile_z) * 2048.0 + p.z - unit.position.z;
    const double dy = p.y - unit.position.y;
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

} // namespace

std::vector<std::int32_t> rts_signal_records(const std::vector<RtsSignalObject>& objects, const std::vector<std::optional<TrackPoint>>& places,
                                             const formats::RouteDatabase& database) {
    std::vector<std::int32_t> records(objects.size(), -1);
    const auto at = [&](const std::size_t object, const formats::RouteSignalUnit& unit) {
        return object < places.size() && places[object] && stands_at(*places[object], unit);
    };
    const auto count = (std::min)(database.signal_units.size(), objects.size());
    for (std::size_t i = 0; i < count; ++i) {
        const auto& unit = database.signal_units[i];
        std::optional<std::size_t> object;
        if (objects[i].items.size() == unit.items && at(i, unit)) object = i;
        for (std::size_t o = 0; !object && o < objects.size(); ++o) {
            if (o != i && at(o, unit)) object = o;
        }
        if (object) records[*object] = static_cast<std::int32_t>(i);
    }
    return records;
}

RtsObjectUnits rts_object_units(const TrackNetwork& network, const formats::RouteDatabase& database, TrackNetwork* const walk_on) {
    RtsObjectUnits out;
    out.objects = rts_signal_objects(network.database());
    const auto& objects = out.objects;
    auto& places = out.places;
    places.resize(objects.size());
    for (std::size_t o = 0; o < objects.size(); ++o) places[o] = rts_object_place(network, objects[o], walk_on);
    out.units = rts_signal_records(objects, places, database);
    auto& records = out.units;
    std::vector<char> done(database.signal_units.size(), 0);
    for (const auto r : records)
        if (r >= 0 && static_cast<std::size_t>(r) < done.size()) done[static_cast<std::size_t>(r)] = 1;
    // openRTS: a named unit still without an object (its place computed a
    // little off RTS's, or past the objects' count) takes the nearest object
    // no unit has whose place is within 3 m: never a neighbour's, the other
    // way's object of a mast standing 20 m off. A moved object's 20 m may run
    // over a switch: by whichever branch the unit's place lies on, the switch
    // where it lay when RTS wrote the file or not (testers 2026-12-28:
    // Pavlovsk's Немцово, М6 14 m past a switch, had no name and was on no
    // console).
    std::vector<std::tuple<double, std::size_t, std::size_t>> candidates; // metres, unit, object
    std::vector<std::vector<TrackPoint>> free_places(objects.size());
    for (std::size_t o = 0; o < objects.size(); ++o) {
        if (records[o] >= 0 || objects[o].items.empty()) continue;
        const auto first = objects[o].items.front();
        if (objects[o].moved && first < network.database().items.size())
            free_places[o] = rts_moved_places(network, objects[o].node, network.database().items[first]);
        if (places[o]) free_places[o].push_back(*places[o]);
    }
    for (std::size_t u = 0; u < database.signal_units.size(); ++u) {
        if (done[u] || database.signal_units[u].name.empty()) continue;
        for (std::size_t o = 0; o < objects.size(); ++o) {
            double nearest = 3.0;
            bool there = false;
            for (const auto& p : free_places[o])
                if (const double d = metres_between(p, database.signal_units[u]); d <= nearest) {
                    nearest = d;
                    there = true;
                }
            if (there) candidates.emplace_back(nearest, u, o);
        }
    }
    std::sort(candidates.begin(), candidates.end());
    std::vector<char> taken(objects.size(), 0);
    for (const auto& [d, u, o] : candidates) {
        if (done[u] || taken[o]) continue;
        done[u] = 1;
        taken[o] = 1;
        records[o] = static_cast<std::int32_t>(u);
    }
    return out;
}

std::vector<std::vector<std::uint32_t>> rts_signal_name_items(const TrackNetwork& network, const formats::RouteDatabase& database,
                                                              TrackNetwork* const walk_on) {
    const auto on = rts_object_units(network, database, walk_on);
    std::vector<std::vector<std::uint32_t>> out(database.signal_units.size());
    for (std::size_t o = 0; o < on.objects.size(); ++o) {
        const auto r = static_cast<std::size_t>(on.units[o]);
        if (on.units[o] >= 0 && r < out.size() && !database.signal_units[r].name.empty()) out[r] = on.objects[o].items;
    }
    return out;
}

std::map<std::uint32_t, std::string> rts_signal_names(const TrackNetwork& network, const formats::RouteDatabase& database, TrackNetwork* const walk_on) {
    std::map<std::uint32_t, std::string> names;
    const auto items = rts_signal_name_items(network, database, walk_on);
    for (std::size_t u = 0; u < items.size(); ++u) {
        for (const auto item : items[u]) names[item] = database.signal_units[u].name;
    }
    return names;
}

std::string signal_object_name(const SignalSystem& signals, const std::uint32_t object, const std::map<std::uint32_t, std::string>& item_names) {
    if (object >= signals.objects().size()) return {};
    std::vector<const std::string*> seen;
    std::string name;
    for (const auto h : signals.objects()[object].heads) {
        if (h >= signals.heads().size()) continue;
        const auto it = item_names.find(signals.heads()[h].track_item);
        if (it == item_names.end() || it->second.empty()) continue;
        if (std::any_of(seen.begin(), seen.end(), [&](const std::string* s) { return *s == it->second; })) continue;
        seen.push_back(&it->second);
        if (!name.empty()) name += " / ";
        name += it->second;
    }
    return name;
}

formats::RoutePosition signal_name_place(const formats::RoutePosition& item, const float heading, const formats::RoutePosition& mast) {
    const double dx = (mast.tile_x - item.tile_x) * 2048.0 + mast.x - item.x;
    const double dz = (mast.tile_z - item.tile_z) * 2048.0 + mast.z - item.z;
    const double along_x = std::sin(static_cast<double>(heading));
    const double along_z = std::cos(static_cast<double>(heading));
    const double metres = dx * along_x + dz * along_z;
    auto place = item;
    if (std::abs(metres) > 25.0) return place;
    place.x += static_cast<decltype(place.x)>(metres * along_x);
    place.z += static_cast<decltype(place.z)>(metres * along_z);
    return place;
}

const std::vector<std::uint32_t>& SignalSystem::unit_items(const std::uint32_t unit) const {
    const auto& d = impl_->dispatch;
    return unit < d.items.size() ? d.items[unit] : no_list;
}

const std::vector<std::uint32_t>& SignalSystem::unit_heads(const std::uint32_t unit) const {
    const auto& d = impl_->dispatch;
    return unit < d.heads.size() ? d.heads[unit] : no_list;
}

std::optional<std::uint32_t> SignalSystem::unit_of_item(const std::uint32_t item) const {
    const auto& d = impl_->dispatch;
    const auto it = d.unit_of_item.find(item);
    if (it == d.unit_of_item.end()) return std::nullopt;
    return it->second;
}

UnitMode SignalSystem::unit_mode(const std::uint32_t unit) const {
    const auto& d = impl_->dispatch;
    return dispatched_ && unit < d.mode.size() ? d.mode[unit] : UnitMode::manual;
}

formats::SignalAspect SignalSystem::unit_aspect(const std::uint32_t unit) const {
    const auto& d = impl_->dispatch;
    if (!dispatched_ || unit >= d.aspect.size()) return formats::SignalAspect::stop;
    return static_cast<formats::SignalAspect>(std::clamp(d.aspect[unit], 0, 9));
}

bool SignalSystem::unit_pinned(const std::uint32_t unit) const {
    const auto& d = impl_->dispatch;
    return dispatched_ && unit < d.pinned.size() && d.pinned[unit];
}

bool SignalSystem::unit_held(const std::uint32_t unit) const {
    const auto& d = impl_->dispatch;
    return dispatched_ && unit < d.held.size() && d.held[unit] != 0;
}

std::optional<std::uint32_t> SignalSystem::unit_next(const std::uint32_t unit) const {
    const auto& d = impl_->dispatch;
    if (!dispatched_ || unit >= d.chains.size()) return std::nullopt;
    const auto& chain = d.chains[unit];
    for (std::size_t k = 1; k < chain.size(); ++k)
        if (chain[k].min_function == static_cast<int>(formats::SignalFunction::normal)) return chain[k].object;
    return std::nullopt;
}

void SignalSystem::set_unit_mode(const std::uint32_t unit, const UnitMode mode) {
    auto& d = impl_->dispatch;
    if (!dispatched_ || unit >= d.mode.size()) return;
    d.mode[unit] = mode;
    d.pinned[unit] = 0;
    d.held[unit] = 0;
    run_unit(unit);
}

void SignalSystem::hold_aspect(const std::uint32_t unit, const formats::SignalAspect aspect, const bool pinned) {
    auto& d = impl_->dispatch;
    if (!dispatched_ || unit >= d.mode.size()) return;
    // openRTS's signalling answers for all of it: not the map's to hold.
    const auto the_maps = [&](const std::uint32_t h) { return heads_[h].answerer == SignalAnswerer::map; };
    if (!d.heads[unit].empty() && std::none_of(d.heads[unit].begin(), d.heads[unit].end(), the_maps)) return;
    d.mode[unit] = UnitMode::manual;
    run_unit(unit);
    int wanted = static_cast<int>(aspect);
    d.pinned[unit] = pinned ? 1 : 0;
    d.held[unit] = 1;
    d.changed[unit] = 1;
    // openRTS's signalling answers for some: those stay as it said, the others (an indicator) go dark as the ones not
    // chosen do below.
    if (unit_lit(unit)) {
        for (const auto h : d.heads[unit])
            if (the_maps(h)) heads_[h].draw_state = -1.0f;
        return;
    }
    // The head of the unit's lowest function whose type has it, on the way
    // the junctions are set: a signal of several heads (one per way out, by
    // their links) lights the one for the way taken, as its heads' scripts
    // take it (route_set); a head with no links counts as set, of several
    // set the one with most links met. None set: the first that has it.
    // Until 2026-12-06 the first that had it, whatever its way: on
    // Pavlovsk's station signals a shunting order's white went to a head of
    // another way, dark or red (testers).
    // A shunting white goes to a head that lights a white lens for it, when the mast has one: Kuban's exit
    // signals have heads whose RESTRICTING is drawn "White" and lights their red lens, and one of those,
    // its way set, was picked: red on the track, white on the console (testers 2026-12-26: Ч3, ЧII, ЧIV of
    // Староминская-Тимашевская, НМI and НМII of Краснодар-1).
    bool by_lens = false;
    std::vector<const formats::SignalType*> types;
    for (const auto h : d.heads[unit]) types.push_back(heads_[h].type);
    const float mast = lens_size(types, *config_);
    const auto white_lit = [&](const formats::SignalType& type) { return lights_white(type, wanted, mast, *config_); };
    if (wanted == static_cast<int>(formats::SignalAspect::restricting))
        for (const auto h : d.heads[unit]) {
            const auto* type = heads_[h].type;
            by_lens = by_lens || (the_maps(h) && type && static_cast<int>(type->function) == d.lowest[unit] && type_has(*type, wanted) && white_lit(*type));
        }
    const Walker walker{*impl_->network, heads_, impl_->node_heads, impl_->occupancy, impl_->visited, impl_->step};
    std::optional<std::uint32_t> chosen, first, on_way;
    int chosen_links = -1, way_links = -1;
    for (const auto h : d.heads[unit]) {
        const auto& head = heads_[h];
        if (!the_maps(h) || !head.type || static_cast<int>(head.type->function) != d.lowest[unit]) continue;
        const int set = walker.route_set(head, 0);
        const int links = head.links.empty() ? 0 : set;
        if (set > 0 && links > way_links) {
            on_way = h;
            way_links = links;
        }
        if (!type_has(*head.type, wanted) || (by_lens && !white_lit(*head.type))) continue;
        if (!first) first = h;
        if (set <= 0) continue;
        if (links > chosen_links) {
            chosen = h;
            chosen_links = links;
        }
    }
    // A train aspect (above RESTRICTING) the head of the way set has not,
    // another way's has: the set head's nearest more restrictive one, not
    // the other way's lit (testers 2026-12-12: CLEAR_2 asked, the main
    // track's head went green and the side track's set route went dark). A
    // shunting white still goes to the first head that has it.
    if (!chosen && first && on_way && wanted > static_cast<int>(formats::SignalAspect::restricting)) {
        for (int a = wanted - 1; a >= 0; --a) {
            if (!type_has(*heads_[*on_way].type, a)) continue;
            chosen = on_way;
            wanted = a;
            break;
        }
    }
    if (!chosen) chosen = first;
    d.aspect[unit] = wanted;
    if (chosen) {
        auto& head = heads_[*chosen];
        const auto [draw, speed] = aspect_entry(*head.type, wanted);
        head.state = static_cast<float>(wanted);
        head.draw_state = static_cast<float>(draw);
        head.speed = speed;
    }
    for (const auto h : d.heads[unit]) {
        if (!the_maps(h)) continue;
        auto& head = heads_[h];
        if (chosen) {
            if (h != *chosen) head.draw_state = -1.0f;
            continue;
        }
        head.state = static_cast<float>(wanted);
        if (!head.type) continue;
        for (const int fallback : {wanted, 0, 1}) {
            if (!type_has(*head.type, fallback)) continue;
            head.draw_state = static_cast<float>(aspect_entry(*head.type, fallback).first);
            break;
        }
    }
}

bool SignalSystem::unit_lit(const std::uint32_t unit) const {
    const auto& list = unit_heads(unit);
    return std::any_of(list.begin(), list.end(), [&](const std::uint32_t h) { return heads_[h].answerer == SignalAnswerer::openrts; });
}

void SignalSystem::set_defaults(const std::uint32_t unit, const UnitDefaults& defaults) {
    auto& d = impl_->dispatch;
    if (unit < d.defaults.size()) d.defaults[unit] = defaults;
}

std::optional<UnitDefaults> SignalSystem::defaults(const std::uint32_t unit) const {
    const auto& d = impl_->dispatch;
    return unit < d.defaults.size() ? d.defaults[unit] : std::nullopt;
}

void SignalSystem::restore_defaults(const std::uint32_t unit) {
    const auto& d = impl_->dispatch;
    if (!dispatched_ || unit >= d.defaults.size() || !d.defaults[unit]) return;
    // 0x41F39C sets the mode and runs the unit once (0x40CD40); a manual
    // one's DefaultAspect goes to 0x40C714, which holds an aspect on the
    // unit the console has selected (dword_54C70C), not on this one: none
    // at the load, so a manual unit shows what its scripts give with mode 0
    // (Kuban: STOP_AND_PROCEED, red). CONFIRMED by the live capture's
    // snapshot 40 s after the start: no head dark (-1), 932 at aspect 1.
    set_unit_mode(unit, d.defaults[unit]->mode);
}

std::vector<std::uint32_t> SignalSystem::take_closed() {
    return std::exchange(impl_->dispatch.closed, {});
}

void SignalSystem::set_defaults_from_state() {
    auto& d = impl_->dispatch;
    if (!dispatched_) return;
    for (std::uint32_t u = 0; u < d.mode.size(); ++u) {
        d.defaults[u] = UnitDefaults{.mode = d.mode[u], .aspect = static_cast<formats::SignalAspect>(std::clamp(d.aspect[u], 0, 9))};
    }
}

void SignalSystem::set_shown_as_normal(const std::string_view type, const bool on) {
    auto& impl = *impl_;
    const auto key = formats::signal_name_key(type);
    if (on) {
        impl.shown_as_normal.insert(key);
    } else {
        impl.shown_as_normal.erase(key);
    }
    // The units with such a head run again.
    auto& d = impl.dispatch;
    for (std::uint32_t u = 0; u < d.heads.size(); ++u) {
        for (const auto h : d.heads[u]) {
            if (heads_[h].type && heads_[h].type->name == key) d.rerun[u] = 1;
        }
    }
}

bool SignalSystem::shown_as_normal(const formats::SignalType& type) const {
    return impl_->shown_as_normal.contains(type.name);
}

std::vector<std::string> SignalSystem::shown_as_normal_types() const {
    std::vector<std::string> names;
    for (const auto& key : impl_->shown_as_normal) {
        const auto* type = config_->find_type(key);
        names.push_back(type ? type->display_name : key);
    }
    return names;
}

} // namespace openrts::simulation
