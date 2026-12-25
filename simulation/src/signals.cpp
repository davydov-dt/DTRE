#include <openrts/simulation/signals.hpp>

#include <algorithm>
#include <cmath>
#include <set>
#include <tuple>

#include <openrts/core/core.hpp>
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
    const auto value = static_cast<int>(state);
    return static_cast<formats::SignalAspect>(std::clamp(value, 0, 9));
}

struct SignalSystem::Impl {
    TrackNetwork* network = nullptr;
    std::vector<std::vector<std::uint32_t>> node_heads; // by node: heads sorted by offset
    std::map<const formats::SignalScript*, std::vector<float>> locals;
    std::map<std::uint32_t, std::vector<Interval>> occupancy, previous_occupancy;
    std::vector<std::pair<std::uint32_t, bool>> junctions; // by node: selected, occupied
    std::vector<std::vector<std::uint32_t>> dep_nodes, dep_junctions;
    std::vector<char> dirty, in_chain, was_in_chain, always, stale;
    std::function<std::optional<double>(const Train&)> authority;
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
        std::vector<std::optional<UnitDefaults>> defaults;
        std::vector<int> lowest;   // +2: the lowest function of its heads
        // [0] the unit itself, then the units ahead of its first head as
        // the junctions stand (its next signal +48 and theirs, 0x40D1D8).
        std::vector<std::vector<ChainNode>> chains;
        std::vector<char> rerun;                   // to run at the next step whatever changed
        std::vector<char> changed, changed_before; // its aspect changed this step / the last
        std::vector<std::uint32_t> selected;       // by node: the branches the chains were walked on
        std::vector<std::uint32_t> closed;         // take_closed
    } dispatch;
    std::set<std::string> shown_as_normal; // signal types (signal_name_key), set_shown_as_normal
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
    stats_.heads = n;
}

SignalSystem::~SignalSystem() = default;

namespace {

// The walks of block_state and route_set over the network.
struct Walker {
    const TrackNetwork& network;
    const std::vector<SignalHead>& heads;
    const std::vector<std::vector<std::uint32_t>>& node_heads;
    const std::map<std::uint32_t, std::vector<Interval>>& occupancy;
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
        std::set<std::pair<std::uint32_t, bool>> visited;
        while (true) {
            const auto* info = network.node(node);
            if (!info || !visited.insert({node, forward}).second) return found_train ? 1 : 0;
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
            const auto step = next_vector_node(network, node, forward, result, junctions);
            if (!step) return result == MoveStop::junction_obstructed ? 2 : (found_train ? 1 : 0);
            node = step->node;
            forward = step->forward;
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
        std::set<std::pair<std::uint32_t, bool>> visited;
        while (true) {
            const auto* info = network.node(node);
            if (!info || !visited.insert({node, forward}).second) return count;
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
            const auto step = next_vector_node(network, node, forward, result, junctions);
            if (!step) {
                if (result == MoveStop::junction_obstructed) return 0;
                return head.links.empty() ? count + 1 : count;
            }
            for (const auto& pass : step->junctions) {
                const auto* state = network.junction(pass.junction);
                if (!state) continue;
                for (const auto& [junction, branch] : head.links) {
                    if (junction == pass.junction && branch == state->selected) {
                        ++count;
                        if (found) return count;
                    }
                }
            }
            node = step->node;
            forward = step->forward;
            first = false;
        }
    }
};

} // namespace

int SignalSystem::block_state(const std::uint32_t head, const int mask) const {
    if (head >= heads_.size()) return 0;
    Walker walker{*impl_->network, heads_, impl_->node_heads, impl_->occupancy};
    return walker.block_state(heads_[head], mask, false);
}

int SignalSystem::route_set(const std::uint32_t head, const int mask) const {
    if (head >= heads_.size()) return 0;
    Walker walker{*impl_->network, heads_, impl_->node_heads, impl_->occupancy};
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
    std::vector<char> written(locals.size(), 0);
    bool stale = false;
    const auto read = [&](const formats::SignalOperand& o) {
        if (o.kind == SignalOperandKind::local && o.index < written.size() && !written[o.index]) stale = true;
    };
    const auto write = [&](const formats::SignalOperand& o) {
        if (o.kind == SignalOperandKind::local && o.index < written.size()) written[o.index] = 1;
    };
    impl.dep_nodes[index].clear();
    impl.dep_junctions[index].clear();
    Walker walker = walker_template;
    walker.nodes = &impl.dep_nodes[index];
    walker.junctions = &impl.dep_junctions[index];

    float registers[16]{};
    float arguments[8]{};
    std::size_t argument_count = 0;
    float immediate_a{};
    float immediate_b{};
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
    const auto chain_heads = [&](std::size_t k) -> const std::vector<std::uint32_t>& { return (*chain)[k].heads; };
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
                    for (const auto h : chain_heads(k)) {
                        if (function_of(h) != fn) continue;
                        found = true;
                        result = (std::max)(result, heads[h].state);
                    }
                }
                if (found) break;
            }
            return result;
        }
        case SignalBuiltin::next_sig_mr: {
            if (!chain) return 0.0f;
            float result = 0.0f;
            for (auto k = self + 1; k < chain->size(); ++k) {
                bool found = false;
                for (const auto h : chain_heads(k)) {
                    if (function_of(h) != fn) continue;
                    if (!found) result = heads[h].state;
                    found = true;
                    result = (std::min)(result, heads[h].state);
                }
                if (found) break;
            }
            return result;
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
            bool any = false;
            for (auto k = self + 1; k < chain->size() && !any; ++k) {
                for (const auto h : chain_heads(k)) {
                    bool listed = false;
                    for (std::size_t a = 0; a < argument_count; ++a) {
                        if (function_of(h) == static_cast<int>(static_cast<std::int64_t>(arguments[a]))) listed = true;
                    }
                    if (!listed) continue;
                    any = true;
                    result = (std::min)(result, heads[h].state);
                }
            }
            return any ? result : 0.0f;
        }
        case SignalBuiltin::this_sig_mr: {
            if (!chain) return -1.0f;
            float result = 0.0f;
            bool found = false;
            for (const auto h : chain_heads(self)) {
                if (h == index) break;
                if (function_of(h) != fn) continue;
                if (!found) result = heads[h].state;
                found = true;
                result = (std::min)(result, heads[h].state);
            }
            return result;
        }
        case SignalBuiltin::this_sig_lr: {
            if (!chain) return -1.0f;
            float result = -1.0f;
            for (const auto h : chain_heads(self)) {
                if (h != index && function_of(h) == fn && heads[h].state > result) result = heads[h].state;
            }
            return result;
        }
        default:
            return 0.0f;
        }
    };

    const auto& code = head.script->code;
    for (std::size_t pc = 0, guard = 0; pc < code.size() && guard < 100000; ++guard) {
        const SignalInstruction& in = code[pc];
        switch (in.op) {
        case SignalOp::mov:
            read(in.b);
            write(in.a);
            break;
        case SignalOp::call:
            write(in.a);
            break;
        case SignalOp::jmp:
        case SignalOp::jz:
        case SignalOp::ret:
            break;
        default:
            read(in.a);
            read(in.b);
            write(in.a);
            break;
        }
        auto& a = operand(in.a, immediate_a);
        const auto truncated = [](float v) { return static_cast<std::int64_t>(v); };
        switch (in.op) {
        case SignalOp::mov: a = operand(in.b, immediate_b); break;
        case SignalOp::call: a = call(in.builtin); argument_count = 0; break;
        case SignalOp::push:
            if (argument_count < 8) arguments[argument_count++] = a;
            break;
        case SignalOp::jmp: pc = in.target; continue;
        case SignalOp::jz:
            if (registers[0] == 0.0f) {
                pc = in.target;
                continue;
            }
            break;
        case SignalOp::cmpe: a = truncated(a) == truncated(operand(in.b, immediate_b)) ? 1.0f : 0.0f; break;
        case SignalOp::cmpne: a = truncated(a) == truncated(operand(in.b, immediate_b)) ? 0.0f : 1.0f; break;
        case SignalOp::cmpg: a = truncated(a) <= truncated(operand(in.b, immediate_b)) ? 0.0f : 1.0f; break;
        case SignalOp::cmpge: a = truncated(a) < truncated(operand(in.b, immediate_b)) ? 0.0f : 1.0f; break;
        case SignalOp::cmpl: a = truncated(a) >= truncated(operand(in.b, immediate_b)) ? 0.0f : 1.0f; break;
        case SignalOp::cmple: a = truncated(a) > truncated(operand(in.b, immediate_b)) ? 0.0f : 1.0f; break;
        case SignalOp::cmpef: a = a == operand(in.b, immediate_b) ? 1.0f : 0.0f; break;
        case SignalOp::cmpnef: a = a == operand(in.b, immediate_b) ? 0.0f : 1.0f; break;
        case SignalOp::cmpgf: a = a <= operand(in.b, immediate_b) ? 0.0f : 1.0f; break;
        case SignalOp::cmpgef: a = a < operand(in.b, immediate_b) ? 0.0f : 1.0f; break;
        case SignalOp::cmplf: a = a >= operand(in.b, immediate_b) ? 0.0f : 1.0f; break;
        case SignalOp::cmplef: a = a > operand(in.b, immediate_b) ? 0.0f : 1.0f; break;
        case SignalOp::op_and: a = (a == 0.0f || operand(in.b, immediate_b) == 0.0f) ? 0.0f : 1.0f; break;
        case SignalOp::op_or: a = (a == 0.0f && operand(in.b, immediate_b) == 0.0f) ? 0.0f : 1.0f; break;
        case SignalOp::op_xor: a = truncated(operand(in.b, immediate_b)) != truncated(a) ? 1.0f : 0.0f; break;
        case SignalOp::op_not: a = a == 0.0f ? 1.0f : 0.0f; break;
        case SignalOp::neg: a = -a; break;
        case SignalOp::round:
            if (a != 0.0f) {
                const auto whole = truncated(a);
                a = static_cast<float>(a - static_cast<float>(whole) < 0.5f ? whole : whole + 1);
            }
            break;
        case SignalOp::ret: pc = code.size(); continue;
        }
        ++pc;
    }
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
    std::set<std::uint32_t> changed_nodes;
    for (const auto& [node, intervals] : impl.occupancy) {
        const auto it = impl.previous_occupancy.find(node);
        if (it == impl.previous_occupancy.end() || !same(it->second, intervals)) changed_nodes.insert(node);
    }
    for (const auto& [node, intervals] : impl.previous_occupancy) {
        if (!impl.occupancy.contains(node)) changed_nodes.insert(node);
    }
    std::set<std::uint32_t> changed_junctions;
    for (std::uint32_t n = 1; n < network.node_count(); ++n) {
        const auto* state = network.junction(n);
        if (!state) continue;
        const std::pair now{state->selected, state->occupied};
        if (impl.junctions[n] != now) {
            changed_junctions.insert(n);
            impl.junctions[n] = now;
        }
    }
    for (std::size_t h = 0; h < heads_.size(); ++h) {
        if (impl.dirty[h]) continue;
        for (const auto node : impl.dep_nodes[h]) {
            if (changed_nodes.contains(node)) {
                impl.dirty[h] = 1;
                break;
            }
        }
        if (impl.dirty[h]) continue;
        for (const auto junction : impl.dep_junctions[h]) {
            if (changed_junctions.contains(junction)) {
                impl.dirty[h] = 1;
                break;
            }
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
                    if (fn != 1 && fn != c.min_function) continue;
                    if (c.head == SignalAhead::no_head) c.head = h;
                    if (c.aspect < head.state) {
                        c.aspect = static_cast<float>(static_cast<std::int64_t>(head.state));
                        c.head = h;
                        if (head.speed > c.speed || head.speed < 0.0f) c.speed = head.speed;
                    }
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

    const Walker walker{network, heads_, impl.node_heads, impl.occupancy};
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
                if (obeyed && chain_node.head == SignalAhead::no_head) chain_node.head = h;
                if (obeyed && chain_node.aspect < head.state) {
                    chain_node.aspect = static_cast<float>(static_cast<std::int64_t>(head.state));
                    chain_node.head = h;
                    if (head.speed > chain_node.speed || head.speed < 0.0f) chain_node.speed = head.speed;
                }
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
        const auto lead = train->leading_end();
        if (!lead) continue;
        {
            const auto front = train->front_end();
            state.lead_is_front = !front || (front->node() == lead->node() && std::abs(front->offset() - lead->offset()) < 1e-3
                                             && front->forward() == lead->forward());
        }
        const double passing = std::abs(train->speed()) * dt * 1.5;
        const auto authority = impl.authority ? impl.authority(*train) : std::nullopt;
        const auto flags = impl.train_settings.find(train->id());
        const TrainSignalSettings* settings = flags == impl.train_settings.end() ? nullptr : &flags->second;
        run_pass(*lead, state.chain, authority, false, passing, settings);
        // The player's train: the other end too, also when it stands or
        // backs off (0x508520 runs both passes for train types 1 and 4). A
        // train with a path has nothing reserved that way. Other trains run
        // the front pass when moving forward or flag +4 bit 0x80 is clear,
        // the rear one when moving back or it is set; what the flag is is
        // UNKNOWN, so they keep the end they last moved towards.
        if (impl.player && impl.player(*train)) {
            if (const auto other = train->trailing_end()) {
                run_pass(*other, state.other_chain, std::nullopt, authority.has_value(), passing, settings);
            }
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

void SignalSystem::set_authority(std::function<std::optional<double>(const Train&)> authority) {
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
            const auto state_value = static_cast<std::uint32_t>((std::max)(static_cast<std::int64_t>(head.state), std::int64_t{0}));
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

std::vector<LitLight> head_lights(const SignalHead& head, const formats::SignalConfig& config) {
    std::vector<LitLight> out;
    if (!head.type || head.draw_state < 0.0f) return out;
    const auto draw = static_cast<std::uint32_t>(head.draw_state);
    const formats::SignalDrawState* state = nullptr;
    for (const auto& candidate : head.type->draw_states)
        if (candidate.index == draw) state = &candidate;
    if (!state) return out;
    for (const auto& lit : state->lights) {
        const formats::SignalLight* light = nullptr;
        for (const auto& candidate : head.type->lights)
            if (candidate.index == lit.light) light = &candidate;
        if (!light) continue;
        const auto* colour = config.find_colour(light->colour);
        if (!colour) continue;
        const auto seen = light_colour(colour->argb);
        if (!seen) continue;
        out.push_back({.colour = *seen, .argb = colour->argb, .flashing = lit.flashing, .height = light->position[1]});
    }
    std::stable_sort(out.begin(), out.end(), [](const LitLight& a, const LitLight& b) { return a.height > b.height; });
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
    const Walker walker{*impl.network, heads_, impl.node_heads, impl.occupancy};
    auto& chain = d.chains[unit];
    for (std::size_t k = 0; k < chain.size(); ++k) {
        chain[k].aspect = k == 0 ? 0.0f : static_cast<float>(d.aspect[chain[k].object]);
        chain[k].speed = -1.0f;
        chain[k].mode = 0.0f;
    }
    const auto enabled = static_cast<float>(static_cast<int>(d.mode[unit]));
    int best = 0;
    for (const auto h : d.heads[unit]) {
        auto& head = heads_[h];
        head.enabled = enabled;
        impl.stale[h] = run_head(impl, heads_, h, &chain, 0, *config_, walker);
        impl.dirty[h] = 0;
        ++stats_.free_runs;
        // 0x40CBB4 also counts a type shown as normal (flag 0x100); 0x40CD40 not.
        if (head.type && (static_cast<int>(head.type->function) == d.lowest[unit] ||
                          (step && impl.shown_as_normal.contains(head.type->name)))) {
            best = (std::max)(best, static_cast<int>(static_cast<std::int64_t>(head.state)));
        }
    }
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
    // of a unit ahead.
    for (std::uint32_t u = 0; u < d.heads.size(); ++u) {
        if (d.mode[u] == UnitMode::manual) continue;
        bool due = full_evaluation_ || d.rerun[u];
        for (const auto h : d.heads[u]) due = due || impl.dirty[h] || impl.always[h] || impl.stale[h];
        const auto& chain = d.chains[u];
        for (std::size_t k = 1; k < chain.size() && !due; ++k) {
            due = d.changed[chain[k].object] || d.changed_before[chain[k].object];
        }
        if (due) run_unit(u, true);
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
    d.defaults.assign(n, std::nullopt);
    d.lowest.assign(n, 5);
    d.rerun.assign(n, char{1});
    d.changed.assign(n, char{0});
    d.changed_before.assign(n, char{0});
    d.closed.clear();
    for (std::uint32_t u = 0; u < n; ++u) {
        for (const auto h : d.heads[u]) {
            if (heads_[h].type) d.lowest[u] = (std::min)(d.lowest[u], static_cast<int>(heads_[h].type->function));
        }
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

std::optional<TrackPoint> rts_moved_place(const TrackNetwork& network, const std::uint32_t node_index, const formats::TrackItem& item,
                                          TrackNetwork* const walk_on) {
    if (!item.has_position) return std::nullopt;
    const TrackPoint at{.tile_x = item.tile_x, .tile_z = item.tile_z, .x = item.x, .y = item.y, .z = item.z};
    // 0x402F80 moves it from where 0x429BB4 finds it on its node: the
    // first point, walking each section from its start in steps of 5 m
    // (a section whose start is farther than its length + 0.1 m skipped),
    // within 2.6 m of it; then 20 m along the track, the way against the
    // node for direction 0, along it for 1 (as the route databases have it).
    const auto* node = network.node(node_index);
    if (!node) return std::nullopt;
    std::optional<double> found;
    for (const auto& section : node->sections) {
        const auto start = network.point(node_index, section.start);
        if (!start || distance(*start, at) > section.length + 0.1) continue;
        for (double along = 0.0; along < section.length && !found; along += 5.0) {
            const auto p = network.point(node_index, section.start + along);
            if (p && distance(*p, at) < 2.6) found = section.start + along;
        }
        if (found) break;
    }
    if (!found) return std::nullopt;
    const double to = *found + (item.signal_direction != 0 ? 20.0 : -20.0);
    if (to >= 0.0 && to <= node->length) return network.point(node_index, to);
    if (!walk_on) return std::nullopt;
    TrackTraveller walk(*walk_on, node_index, *found, item.signal_direction != 0);
    if (!walk.move(20.0).ok()) return std::nullopt;
    return walk.pose();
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

std::vector<std::vector<std::uint32_t>> rts_signal_name_items(const TrackNetwork& network, const formats::RouteDatabase& database,
                                                              TrackNetwork* const walk_on) {
    const auto objects = rts_signal_objects(network.database());
    std::vector<std::optional<TrackPoint>> places(objects.size());
    for (std::size_t o = 0; o < objects.size(); ++o) places[o] = rts_object_place(network, objects[o], walk_on);
    const auto records = rts_signal_records(objects, places, database);
    std::vector<std::vector<std::uint32_t>> out(database.signal_units.size());
    std::vector<char> done(database.signal_units.size(), 0);
    for (std::size_t o = 0; o < objects.size(); ++o) {
        const auto r = records[o];
        if (r < 0 || static_cast<std::size_t>(r) >= out.size()) continue;
        done[static_cast<std::size_t>(r)] = 1;
        if (!database.signal_units[static_cast<std::size_t>(r)].name.empty()) out[static_cast<std::size_t>(r)] = objects[o].items;
    }
    // openRTS: a named unit still without an object (its place computed a
    // little off RTS's, or past the objects' count) takes the nearest object
    // no unit has whose place is within 3 m: never a neighbour's, the other
    // way's object of a mast standing 20 m off.
    std::vector<std::tuple<double, std::size_t, std::size_t>> candidates; // metres, unit, object
    for (std::size_t u = 0; u < database.signal_units.size(); ++u) {
        if (done[u] || database.signal_units[u].name.empty()) continue;
        for (std::size_t o = 0; o < objects.size(); ++o) {
            if (records[o] >= 0 || !places[o] || objects[o].items.empty()) continue;
            if (const double d = metres_between(*places[o], database.signal_units[u]); d <= 3.0) candidates.emplace_back(d, u, o);
        }
    }
    std::sort(candidates.begin(), candidates.end());
    std::vector<char> taken(objects.size(), 0);
    for (const auto& [d, u, o] : candidates) {
        if (done[u] || taken[o]) continue;
        done[u] = 1;
        taken[o] = 1;
        out[u] = objects[o].items;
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

void SignalSystem::set_unit_mode(const std::uint32_t unit, const UnitMode mode) {
    auto& d = impl_->dispatch;
    if (!dispatched_ || unit >= d.mode.size()) return;
    d.mode[unit] = mode;
    d.pinned[unit] = 0;
    run_unit(unit);
}

void SignalSystem::hold_aspect(const std::uint32_t unit, const formats::SignalAspect aspect, const bool pinned) {
    auto& d = impl_->dispatch;
    if (!dispatched_ || unit >= d.mode.size()) return;
    d.mode[unit] = UnitMode::manual;
    run_unit(unit);
    int wanted = static_cast<int>(aspect);
    d.pinned[unit] = pinned ? 1 : 0;
    d.changed[unit] = 1;
    // The head of the unit's lowest function whose type has it, on the way
    // the junctions are set: a signal of several heads (one per way out, by
    // their links) lights the one for the way taken, as its heads' scripts
    // take it (route_set); a head with no links counts as set, of several
    // set the one with most links met. None set: the first that has it.
    // Until 2026-12-06 the first that had it, whatever its way: on
    // Pavlovsk's station signals a shunting order's white went to a head of
    // another way, dark or red (testers).
    const Walker walker{*impl_->network, heads_, impl_->node_heads, impl_->occupancy};
    std::optional<std::uint32_t> chosen, first, on_way;
    int chosen_links = -1, way_links = -1;
    for (const auto h : d.heads[unit]) {
        const auto& head = heads_[h];
        if (!head.type || static_cast<int>(head.type->function) != d.lowest[unit]) continue;
        const int set = walker.route_set(head, 0);
        const int links = head.links.empty() ? 0 : set;
        if (set > 0 && links > way_links) {
            on_way = h;
            way_links = links;
        }
        if (!type_has(*head.type, wanted)) continue;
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
