// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/simulation/electrification.hpp>

#include <algorithm>
#include <cmath>

#include <openrts/simulation/track_network.hpp>
#include <openrts/simulation/track_traveller.hpp>
#include <openrts/simulation/train.hpp>
#include <openrts/simulation/train_route.hpp>

namespace openrts::simulation {
namespace {

// Without an .electrotype and WorksOnLineVoltages RTS reads a value it never
// set (0x503CE4); openRTS gives such an engine the commonest Russian DC line.
constexpr LineSupply fallback_supply{3000.0f, 0.0f};

[[nodiscard]] bool electric(const CarState& car) {
    return car.definition && car.definition->engine && car.definition->engine->kind == formats::EngineKind::electric;
}

} // namespace

Electrification::Electrification(formats::RouteElectrification data, const TrackNetwork& network)
    : data_(std::move(data)), network_(&network) {
    if (data_.has_database && !data_.database.sections.empty()) {
        mode_ = Mode::sections;
    } else if (data_.has_types && !data_.types.supply_types.empty()) {
        mode_ = Mode::single_type;
    } else if (data_.electrified) {
        mode_ = Mode::by_engine;
    }
    const auto& sections = data_.database.sections;
    current_.resize(sections.size());
    active_.resize(sections.size());
    for (std::size_t i = 0; i < sections.size(); ++i) {
        current_[i] = sections[i].current_source;
        for (const auto& source : sections[i].sources) active_[i].push_back(source.active);
        if (sections[i].id >= section_by_id_.size()) section_by_id_.resize(sections[i].id + 1, -1);
        section_by_id_[sections[i].id] = static_cast<int>(i);
    }
    for (const auto& node : data_.database.nodes) {
        // RTS keeps only vector nodes (0x490A14).
        const auto* n = network.node(node.node);
        if (!n || n->kind != formats::TrackNodeKind::vector) continue;
        if (node.node >= nodes_.size()) nodes_.resize(node.node + 1, nullptr);
        if (!nodes_[node.node]) nodes_[node.node] = &node;
    }
}

std::unique_ptr<Electrification> Electrification::load(const core::Vfs& vfs, const core::VirtualPath& route,
                                                        const TrackNetwork& network) {
    return std::make_unique<Electrification>(formats::load_route_electrification(vfs, route), network);
}

const formats::ElectricSubstation* Electrification::substation(const std::uint32_t id) const {
    for (const auto& s : data_.types.substations)
        if (s.id == id) return &s;
    return nullptr;
}

const formats::ElectricSupplyType* Electrification::type_of(const formats::ElectroPowerSource& source) const {
    const auto* sub = substation(source.substation);
    if (!sub) return nullptr;
    for (const auto& t : data_.types.supply_types)
        if (t.id == sub->electro_type) return &t;
    return nullptr;
}

float Electrification::source_frequency(const formats::ElectroPowerSource& source) const {
    const auto* type = type_of(source);
    return type ? type->frequency : 0.0f;
}

float Electrification::source_voltage(const formats::ElectroPowerSource& source, const TrackPoint& where) const {
    const auto* sub = substation(source.substation);
    if (!sub) return 0.0f;
    float base = sub->voltage;
    if (const auto* state = state_of(source.substation)) {
        if (state->off) return 0.0f;
        if (state->voltage >= 0.0f) base = state->voltage;
        // PROBABLE: phases count from 1 in the sources (Kuban's are all 27.5 kV).
        if (!state->phases.empty()) {
            const std::size_t k = source.phase >= 1 ? source.phase - 1u : 0u;
            base = state->phases[(std::min)(k, state->phases.size() - 1)];
        }
    }
    float voltage = source.feeder_q * 0.01f * base;
    const auto* type = type_of(source);
    // The drop per km from the substation (UseSubstationPos) or the feeder.
    const formats::RoutePosition* from = source.use_substation_position ? &sub->position
                                         : source.feeder                ? &*source.feeder
                                                                        : nullptr;
    if (voltage != 0.0f && from && type && type->voltage_drop != 0.0f) {
        const double dx = (where.tile_x - from->tile_x) * 2048.0 + where.x - from->x;
        const double dz = (where.tile_z - from->tile_z) * 2048.0 + where.z - from->z;
        const double km = std::sqrt(dx * dx + dz * dz) * 0.001;
        voltage = (std::max)(0.0f, voltage - static_cast<float>(km) * type->voltage_drop);
    }
    return voltage;
}

// Bits set in a pantograph mask.
[[nodiscard]] static unsigned raised_count(const std::uint8_t mask) {
    unsigned n = 0;
    for (std::uint8_t m = mask; m; m &= static_cast<std::uint8_t>(m - 1)) ++n;
    return n;
}

bool Electrification::wire_at(const formats::NodeElectrification& node, const double offset) const {
    const auto& pieces = node.catenary;
    if (pieces.size() == 1 && pieces[0].start <= 0.0f && pieces[0].length < 0.0f) return true;
    return std::any_of(pieces.begin(), pieces.end(), [&](const formats::CatenaryPiece& p) {
        return p.length > 0.0f && p.start <= offset && p.start + p.length >= offset;
    });
}

const formats::ElectricityPiece* Electrification::piece_at(const formats::NodeElectrification& node,
                                                           const double offset) const {
    // The last piece starting at or before the point (0x5B53A8 walks back).
    for (auto it = node.electricity.rbegin(); it != node.electricity.rend(); ++it) {
        if (it->start <= offset) return &*it;
    }
    return nullptr;
}

LinePoint Electrification::at(const std::uint32_t node, const double offset, const TrackPoint& where,
                              const formats::EngineDefinition* engine) const {
    LinePoint out;
    switch (own_voltage && mode_ != Mode::none ? Mode::by_engine : mode_) {
    case Mode::none:
        return out;
    case Mode::single_type: {
        const auto& t = data_.types.supply_types.front();
        out.state = LineState::live;
        out.supply = {t.voltage, t.frequency};
        return out;
    }
    case Mode::by_engine:
        out.state = LineState::live;
        if (engine && !engine->line_voltages.empty()) {
            const auto& r = engine->line_voltages.front();
            out.supply = {(r.min_voltage + r.max_voltage) * 0.5f, r.max_frequency};
        } else {
            out.supply = fallback_supply;
        }
        return out;
    case Mode::sections:
        break;
    }
    const auto* data = node < nodes_.size() ? nodes_[node] : nullptr;
    if (!data || !wire_at(*data, offset)) return out;
    out.state = LineState::dead;
    // The wire's BurnQ (0x5B53A8): type-1 catenary pieces over the point.
    out.burn_q = -1.0f;
    const auto burn_of = [&](const formats::CatenaryPiece& p) {
        for (const auto& t : data_.types.catenary_types) {
            if (t.id != p.type || t.type != 1) continue;
            if (out.burn_q >= 0.0f) {
                if (t.burn_q == 0.0f || (out.burn_q > 0.0f && t.burn_q > out.burn_q)) out.burn_q = t.burn_q;
            } else {
                out.burn_q = t.burn_q;
            }
        }
    };
    if (data->catenary.size() == 1 && data->catenary[0].start <= 0.0f && data->catenary[0].length < 0.0f) {
        burn_of(data->catenary[0]);
    } else {
        for (const auto& p : data->catenary)
            if (p.length > 0.0f && p.start <= offset && p.start + p.length >= offset) burn_of(p);
    }
    const auto* piece = piece_at(*data, offset);
    // The piece's own supply from the server (0x4645).
    int piece_source = -1;
    if (piece && !piece_supply_.empty()) {
        const auto k = static_cast<std::uint32_t>(piece - data->electricity.data());
        if (const auto it = piece_supply_.find(static_cast<std::uint64_t>(node) << 32 | k); it != piece_supply_.end()) {
            if (piece->section == 0) {
                // A dead piece fed from a neighbour: 1 the piece before, 2 the one after.
                if (it->second == 1 && k > 0) piece = &data->electricity[k - 1];
                if (it->second == 2 && k + 1 < data->electricity.size()) piece = &data->electricity[k + 1];
            } else if (it->second <= -2) {
                return out; // no source: dead
            } else {
                piece_source = it->second;
            }
        }
    }
    if (!piece || piece->section == 0 || piece->section >= section_by_id_.size() || section_by_id_[piece->section] < 0) {
        return out;
    }
    const auto index = static_cast<std::size_t>(section_by_id_[piece->section]);
    out.section = static_cast<int>(index);
    const auto& section = data_.database.sections[index];
    const auto& sources = section.sources;
    const auto& active = active_[index];
    const int current = current_[index];

    // An activity's automatic choice: the first source the engine works on.
    int chosen = -1;
    if (automatic_sources && sources.size() > 1 && current >= 0 && engine) {
        for (const auto& range : engine->line_voltages) {
            for (std::size_t k = 0; k < sources.size() && chosen < 0; ++k) {
                const auto* sub = substation(sources[k].substation);
                if (sub && range.contains(sub->voltage, source_frequency(sources[k]))) chosen = static_cast<int>(k);
            }
            if (chosen >= 0) break;
        }
        if (chosen >= 0) {
            out.state = LineState::live;
            out.source = chosen;
            out.supply = {source_voltage(sources[static_cast<std::size_t>(chosen)], where),
                          source_frequency(sources[static_cast<std::size_t>(chosen)])};
            if (out.supply.voltage <= 0.0f) out.state = LineState::dead;
            return out;
        }
    }
    if (piece_source >= 0 && piece_source < static_cast<int>(sources.size())) {
        const auto& source = sources[static_cast<std::size_t>(piece_source)];
        out.source = piece_source;
        out.supply = {source_voltage(source, where), source_frequency(source)};
        if (out.supply.voltage > 0.0f) out.state = LineState::live;
        return out;
    }
    if (sources.size() == 1) {
        chosen = 0;
    } else if (current >= 0) {
        chosen = current;
    }
    if (chosen >= 0) {
        // One source: it must be enabled and switched in.
        const auto flags = active[static_cast<std::size_t>(chosen)];
        if ((flags & 2u) == 0 || (flags & 1u) == 0) return out;
        const auto& source = sources[static_cast<std::size_t>(chosen)];
        out.source = chosen;
        out.supply = {source_voltage(source, where), source_frequency(source)};
        if (out.supply.voltage > 0.0f) out.state = LineState::live;
        return out;
    }
    // Several sources by their Active flags: the highest voltage; with two
    // feeding, the lower frequency of the two.
    int best = -1, second = -1;
    float best_v = 0.0f, second_v = 0.0f;
    for (std::size_t k = 0; k < sources.size(); ++k) {
        if ((active[k] & 3u) == 0) continue;
        const float v = source_voltage(sources[k], where);
        if (v <= 0.0f) continue;
        if (best < 0 || v > best_v) {
            second = best;
            second_v = best_v;
            best = static_cast<int>(k);
            best_v = v;
        } else if (second < 0 || v > second_v) {
            second = static_cast<int>(k);
            second_v = v;
        }
    }
    if (best < 0) return out;
    if (second < 0) {
        const auto flags = active[static_cast<std::size_t>(best)];
        if ((flags & 2u) == 0 || (flags & 1u) == 0) return out;
        out.supply = {best_v, source_frequency(sources[static_cast<std::size_t>(best)])};
    } else {
        out.supply = {best_v, (std::min)(source_frequency(sources[static_cast<std::size_t>(best)]),
                                         source_frequency(sources[static_cast<std::size_t>(second)]))};
    }
    out.source = best;
    out.state = LineState::live;
    return out;
}

LineSupply Electrification::apply(Train& train, const std::vector<std::uint8_t>& pantographs, const double dt) {
    const auto& cars = train.cars();
    const auto centres = train.car_centres();
    const std::size_t n = cars.size();
    const auto step = static_cast<float>(dt);
    LineSupply highest;
    std::vector<bool> done(n, false);
    std::vector<LinePoint> points(n);
    for (std::size_t i = 0; i < n; ++i) {
        if (!electric(cars[i]) || done[i]) continue;
        // The group joined by the HV bus (RTS 0x4F9FB4 sets each engine's
        // +436 / +440 so): back while this car's front and the next car's
        // rear end are connected, and on likewise.
        std::size_t lo = i, hi = i;
        while (lo > 0 && (cars[lo].cables & cable_hv_front) && (cars[lo - 1].cables & cable_hv_rear)) --lo;
        while (hi + 1 < n && (cars[hi].cables & cable_hv_rear) && (cars[hi + 1].cables & cable_hv_front)) ++hi;
        LineSupply line;
        float power = 0.0f;
        unsigned raised_total = 0;
        std::vector<float> heat(hi - lo + 1, 0.0f);
        std::vector<bool> burnt(hi - lo + 1, false);
        for (std::size_t k = lo; k <= hi; ++k) {
            if (!electric(cars[k])) continue;
            const auto& car = cars[k];
            const auto& engine = *car.definition->engine;
            float& h = heat[k - lo];
            bool b = car.line_burnt;
            h = car.line_heat;
            power += car.power;
            // The wire cools under a working pantograph (MLC_B + MLC_A x speed
            // a second); a burnt one counts its 60 s.
            const bool gradual = engine.max_line_current > 0.0f && engine.max_line_current_burn_time > 0.0f;
            if (gradual && !b) {
                h = (std::max)(h - (engine.line_current_cooling[1] * std::abs(car.velocity) + engine.line_current_cooling[0]) * step, 0.0f);
            }
            const std::uint8_t mask = k < pantographs.size() ? pantographs[k] : 0;
            if (b) {
                h += step;
                if (h > 60.0f) b = false;
            }
            burnt[k - lo] = b;
            // As 0x503CE4: a pantograph burnt at the start of the step gives
            // no line this step even if it has just cooled.
            if (!mask || car.line_burnt || k >= centres.size()) continue;
            const auto& traveller = centres[k];
            points[k] = at(traveller.node(), traveller.offset(), traveller.pose(), &engine);
            raised_total += raised_count(mask);
            if (points[k].supply.voltage != 0.0f) {
                // As 0x503CE4: the highest voltage, the frequency of the last one found.
                line.voltage = (std::max)(line.voltage, points[k].supply.voltage);
                line.frequency = points[k].supply.frequency;
            }
        }
        if (line.voltage > highest.voltage) highest = line;
        const float current_total = line.voltage > 0.0f ? power / line.voltage : 0.0f;
        for (std::size_t k = lo; k <= hi; ++k) {
            if (!electric(cars[k])) continue;
            done[k] = true;
            const auto& engine = *cars[k].definition->engine;
            train.set_line_supply(k, line.voltage, line.frequency);
            float h = heat[k - lo];
            bool b = burnt[k - lo];
            const std::uint8_t mask = k < pantographs.size() ? pantographs[k] : 0;
            const unsigned own = b || cars[k].line_burnt ? 0u : raised_count(mask);
            float current = 0.0f;
            if (own && raised_total && line.voltage > 0.0f) current = current_total * static_cast<float>(own) / static_cast<float>(raised_total);
            if (current != 0.0f && wire_burning) {
                const float per = std::abs(current) / static_cast<float>(own);
                const float limit = engine.max_line_current * engine.max_line_current_burn_time;
                bool burns = false;
                if (limit <= 0.0f) {
                    burns = engine.max_line_current > 0.0f && per > engine.max_line_current;
                } else if (points[k].burn_q > 0.0f) {
                    h += per / points[k].burn_q * step;
                    burns = h >= limit;
                }
                if (burns) {
                    h = 0.0f;
                    b = true;
                    burns_.push_back({.train = train.id(), .car = k, .current = per});
                }
            }
            train.set_line_load(k, b ? 0.0f : current, h, b);
            // The substation feeding it takes the group's power by this
            // engine's share of the pantographs (0x5B6030).
            const auto& point = points[k];
            if (!b && own && raised_total && point.section >= 0 && point.source >= 0 && step > 0.0f) {
                const auto& section = data_.database.sections[static_cast<std::size_t>(point.section)];
                const auto& source = section.sources[static_cast<std::size_t>(point.source)];
                const float share = power * static_cast<float>(own) / static_cast<float>(raised_total);
                const auto* state = state_of(source.substation);
                if (state && state->off) continue; // RTS 0x5B6030: an off substation sums nothing
                const auto key = static_cast<std::uint64_t>(source.substation) << 32 | source.phase;
                auto& load = loads_[key];
                load.substation = source.substation;
                load.phase = source.phase;
                auto& sum = energy_mj_[key];
                sum += std::llround(static_cast<double>(share) * step * 1000.0);
                load.energy = static_cast<float>(static_cast<double>(sum) / 1000.0);
            }
        }
    }
    return highest;
}

void Electrification::advance_loads(const double dt) {
    for (auto& [key, load] : loads_) {
        load.window += static_cast<float>(dt);
        if (load.window < 2.0f) continue;
        if (load.energy > 0.0f) closed_.push_back({load.substation, load.phase, load.energy, load.window});
        load.power = load.energy / load.window;
        load.energy = 0.0f;
        load.window = 0.0f;
        energy_mj_[key] = 0;
    }
}

std::vector<LineBurn> Electrification::take_burns() {
    auto out = std::exchange(burns_, {});
    std::stable_sort(out.begin(), out.end(), [](const LineBurn& a, const LineBurn& b) {
        return a.train != b.train ? a.train < b.train : a.car < b.car;
    });
    return out;
}

std::vector<SubstationLoad> Electrification::substation_loads() const {
    std::vector<SubstationLoad> out;
    for (const auto& [key, load] : loads_) out.push_back(load);
    return out;
}

void Electrification::set_substation(const std::uint32_t id, const bool off, const float voltage) {
    auto& state = substation_state_[id];
    state.off = off;
    state.voltage = voltage;
}

void Electrification::set_phase_voltages(const std::uint32_t id, std::vector<float> voltages) {
    substation_state_[id].phases = std::move(voltages);
}

void Electrification::set_section_source(const std::uint32_t section_id, const int source) {
    if (section_id >= section_by_id_.size() || section_by_id_[section_id] < 0) return;
    const auto index = static_cast<std::size_t>(section_by_id_[section_id]);
    if (file_current_.empty()) {
        file_current_ = current_;
        file_active_ = active_;
    }
    if (source >= 0) {
        set_current_source(index, source);
    } else if (source == -1) {
        current_[index] = file_current_[index]; // its own, as the route file has it
        active_[index] = file_active_[index];
    } else {
        current_[index] = -1; // "отключено": every source out
        for (auto& flags : active_[index]) flags = 0;
    }
}

void Electrification::set_piece_supply(const std::uint32_t node, const std::uint32_t piece, const int source) {
    const auto key = static_cast<std::uint64_t>(node) << 32 | piece;
    if (source == -1) {
        piece_supply_.erase(key); // the section's choice
    } else {
        piece_supply_[key] = source;
    }
}

int Electrification::piece_supply(const std::uint32_t node, const std::uint32_t piece) const {
    const auto it = piece_supply_.find(static_cast<std::uint64_t>(node) << 32 | piece);
    return it == piece_supply_.end() ? -1 : it->second;
}

std::vector<Electrification::PieceSupplyChange> Electrification::supply_route(const RouteLeg& leg, const double from, const double to,
                                                                              const Train& train) {
    std::vector<PieceSupplyChange> out;
    if (mode_ != Mode::sections || own_voltage || !(to > from)) return out;
    // The train's electric engines, the leading (first) one first.
    std::vector<const formats::EngineDefinition*> engines;
    for (const auto& car : train.cars())
        if (electric(car)) engines.push_back(&*car.definition->engine);
    if (engines.empty()) return out;
    // A section's source for the train, by section index (-1: left as it is).
    std::map<std::size_t, int> chosen;
    const auto choose = [&](const std::size_t index) {
        if (const auto it = chosen.find(index); it != chosen.end()) return it->second;
        const auto& sources = data_.database.sections[index].sources;
        int pick = -1;
        if (sources.size() > 1) {
            // The kinds of current every engine of the train works on.
            std::vector<char> fits(sources.size(), 1);
            for (std::size_t k = 0; k < sources.size(); ++k) {
                const auto* sub = substation(sources[k].substation);
                const LineSupply nominal{sub ? sub->voltage : 0.0f, source_frequency(sources[k])};
                for (const auto* engine : engines) fits[k] = fits[k] && works_on(*engine, nominal);
            }
            if (!std::all_of(fits.begin(), fits.end(), [](const char f) { return f != 0; })) {
                // As the activity's automatic choice: by the leading engine's
                // ranges in order, the level too; else the first that fits.
                for (const auto& range : engines.front()->line_voltages) {
                    for (std::size_t k = 0; k < sources.size() && pick < 0; ++k) {
                        const auto* sub = substation(sources[k].substation);
                        if (fits[k] && sub && range.contains(sub->voltage, source_frequency(sources[k]))) pick = static_cast<int>(k);
                    }
                    if (pick >= 0) break;
                }
                for (std::size_t k = 0; k < sources.size() && pick < 0; ++k)
                    if (fits[k]) pick = static_cast<int>(k);
            }
        }
        chosen[index] = pick;
        return pick;
    };
    for (const auto& span : leg.spans) {
        const double s0 = span.start, s1 = span.start + span.length();
        if (s1 <= from || s0 >= to) continue;
        const auto* data = span.node < nodes_.size() ? nodes_[span.node] : nullptr;
        if (!data) continue;
        // The part of the span inside from..to, as node offsets.
        const double a = (std::max)(from, s0) - s0, b = (std::min)(to, s1) - s0;
        const double lo = span.forward ? span.from + a : span.from - b;
        const double hi = span.forward ? span.from + b : span.from - a;
        const auto& pieces = data->electricity;
        // A piece runs from its start to the next one's (piece_at).
        for (std::size_t k = 0; k < pieces.size(); ++k) {
            const auto& piece = pieces[k];
            if (piece.start > hi || (k + 1 < pieces.size() && pieces[k + 1].start <= lo)) continue;
            if (piece.section == 0 || piece.section >= section_by_id_.size() || section_by_id_[piece.section] < 0) continue;
            const int source = choose(static_cast<std::size_t>(section_by_id_[piece.section]));
            if (source < 0) continue;
            const auto key = static_cast<std::uint64_t>(span.node) << 32 | k;
            if (const auto it = piece_supply_.find(key); it != piece_supply_.end() && it->second == source) continue;
            piece_supply_[key] = source;
            out.push_back({.node = span.node, .piece = static_cast<std::uint32_t>(k), .source = source});
        }
    }
    return out;
}

std::vector<Electrification::PieceSupplyChange> Electrification::pieces_to_section(const std::size_t section) {
    std::vector<PieceSupplyChange> out;
    for (auto it = piece_supply_.begin(); it != piece_supply_.end();) {
        const auto node = static_cast<std::uint32_t>(it->first >> 32);
        const auto k = static_cast<std::uint32_t>(it->first & 0xFFFFFFFFu);
        const auto* data = node < nodes_.size() ? nodes_[node] : nullptr;
        const auto* piece = data && k < data->electricity.size() ? &data->electricity[k] : nullptr;
        // Pieces of that section only (a dead piece fed from a neighbour is
        // no section's: left as it is).
        if (piece && piece->section != 0 && piece->section < section_by_id_.size() && section_by_id_[piece->section] == static_cast<int>(section)) {
            out.push_back({.node = node, .piece = k, .source = -1});
            it = piece_supply_.erase(it);
        } else {
            ++it;
        }
    }
    return out;
}

int Electrification::current_source(const std::size_t section) const {
    return section < current_.size() ? current_[section] : -1;
}

void Electrification::set_current_source(const std::size_t section, const int source) {
    if (section >= current_.size()) return;
    auto& active = active_[section];
    if (source < 0 || source >= static_cast<int>(active.size())) {
        current_[section] = -1;
        return;
    }
    current_[section] = source;
    // As CurrentSource in the file (0x491DC8): the chosen one switched in,
    // every source enabled.
    for (std::size_t k = 0; k < active.size(); ++k) {
        active[k] = (static_cast<int>(k) == source ? (active[k] | 1u) : (active[k] & ~1u)) | 2u;
    }
}

const formats::ElectricSupplyType* Electrification::supply_type(const std::size_t section) const {
    if (section >= data_.database.sections.size()) return nullptr;
    const auto& sources = data_.database.sections[section].sources;
    if (sources.empty()) return nullptr;
    const int current = current_[section];
    const auto& source = sources[current >= 0 ? static_cast<std::size_t>(current) : 0u];
    return type_of(source);
}

Electrification::FileWire Electrification::file_wire(const std::uint32_t node, const double offset) const {
    const auto* data = node < nodes_.size() ? nodes_[node] : nullptr;
    if (!data || !wire_at(*data, offset)) return FileWire::none;
    const auto* piece = piece_at(*data, offset);
    if (!piece || piece->section == 0 || piece->section >= section_by_id_.size() || section_by_id_[piece->section] < 0) return FileWire::neutral;
    // A docking section (both kinds) counts as alternating.
    bool dc = false;
    for (const auto& source : data_.database.sections[static_cast<std::size_t>(section_by_id_[piece->section])].sources) {
        const auto* type = type_of(source);
        if (type && type->frequency > 0.0f) return FileWire::ac;
        dc = dc || type;
    }
    return dc ? FileWire::dc : FileWire::neutral;
}

std::vector<Electrification::NeutralInsert> Electrification::neutral_inserts(const TrackTraveller& lead, const double ahead, const double behind) const {
    std::vector<NeutralInsert> out;
    if (!network_) return out;
    struct Run {
        double from{}, to{};
        FileWire wire{};
    };
    // The map's own marks of a neutral section on the way: the sidings named
    // "%1 ...", in pairs, САУТ's and the САВПЭ's (saut.cpp). A map may have
    // them where its wire has no break: Pavlovsk's Загорье - Новая, one track
    // of the two (testers 2026-12-31).
    struct Mark {
        double at{};
        std::uint32_t item{}, linked{};
        double other{}; // which way its other end lies: -1 back, 1 on, 0 not on this node
    };
    std::vector<Mark> marks;
    const auto& items = network_->database().items;
    // The way's runs of one kind of wire from the leading end on, m walked.
    const auto walk = [&](TrackTraveller walker, const double limit, const double way) {
        std::vector<Run> runs;
        double done = 0.0;
        while (done < limit) {
            const auto n = walker.node();
            const auto* node = network_->node(n);
            if (!node || node->kind != formats::TrackNodeKind::vector) break;
            const double at = walker.offset();
            const bool forward = walker.forward();
            // To the node's end; at the end a centimetre on, into the next one.
            const double step = (std::min)((std::max)(forward ? node->length - at : at, 0.01), limit - done);
            std::vector<double> cuts{0.0, step};
            if (const auto* data = n < nodes_.size() ? nodes_[n] : nullptr) {
                const auto add = [&](const double offset) {
                    if (const double d = forward ? offset - at : at - offset; d > 0.0 && d < step) cuts.push_back(d);
                };
                for (const auto& piece : data->electricity) add(piece.start);
                for (const auto& piece : data->catenary) {
                    add(piece.start);
                    if (piece.length > 0.0f) add(piece.start + piece.length);
                }
            }
            for (const auto& placed : node->items) {
                const double d = forward ? placed.offset - at : at - placed.offset;
                if (d < 0.0 || d >= step || placed.item >= items.size()) continue;
                const auto& item = items[placed.item];
                if (item.kind != formats::TrackItemKind::siding || !item.name.starts_with("%1")) continue;
                Mark mark{.at = way * (done + d), .item = static_cast<std::uint32_t>(placed.item), .linked = item.linked};
                for (const auto& other : node->items)
                    if (other.item == item.linked && other.offset != placed.offset) mark.other = (other.offset > placed.offset) == forward ? way : -way;
                marks.push_back(mark);
            }
            std::sort(cuts.begin(), cuts.end());
            for (std::size_t i = 0; i + 1 < cuts.size() && mode_ == Mode::sections; ++i) {
                if (cuts[i + 1] - cuts[i] < 0.05) continue;
                const double middle = (cuts[i] + cuts[i + 1]) * 0.5;
                const auto wire = file_wire(n, forward ? at + middle : at - middle);
                if (!runs.empty() && runs.back().wire == wire) runs.back().to = done + cuts[i + 1];
                else runs.push_back({done + cuts[i], done + cuts[i + 1], wire});
            }
            const auto moved = walker.move(step);
            done += moved.moved;
            if (moved.moved <= 1e-9 || !moved.ok()) break;
        }
        // The track ended there: no wire past it.
        if (done < limit - 0.1) runs.push_back({done, done, FileWire::none});
        return runs;
    };
    TrackTraveller turned = lead;
    turned.reverse();
    std::vector<Run> runs;
    const auto back = walk(turned, behind, -1.0);
    for (auto it = back.rbegin(); it != back.rend(); ++it) runs.push_back({-it->to, -it->from, it->wire});
    for (const auto& run : walk(lead, ahead, 1.0)) {
        if (!runs.empty() && runs.back().wire == run.wire) runs.back().to = run.to;
        else runs.push_back(run);
    }
    for (std::size_t i = 0; i < runs.size(); ++i) {
        if (runs[i].wire != FileWire::neutral) continue;
        const bool before = i > 0, after = i + 1 < runs.size();
        if ((!before && !after) || (before && runs[i - 1].wire != FileWire::ac) || (after && runs[i + 1].wire != FileWire::ac)) continue;
        out.push_back({runs[i].from, runs[i].to, before, after});
    }
    // The marks' where the wire has none of its own near.
    std::sort(marks.begin(), marks.end(), [](const Mark& a, const Mark& b) { return a.item != b.item ? a.item < b.item : std::abs(a.at) < std::abs(b.at); });
    marks.erase(std::unique(marks.begin(), marks.end(), [](const Mark& a, const Mark& b) { return a.item == b.item; }), marks.end());
    std::vector<NeutralInsert> marked;
    for (std::size_t i = 0; i < marks.size(); ++i) {
        const auto& mark = marks[i];
        const auto pair = std::find_if(marks.begin(), marks.end(), [&](const Mark& m) { return m.item == mark.linked && m.item != mark.item; });
        if (pair != marks.end()) {
            if (pair->at > mark.at) marked.push_back({mark.at, pair->at, true, true});
            continue;
        }
        if (mark.linked >= items.size()) continue;
        const bool on = mark.other != 0.0 ? mark.other > 0.0 : mark.at > 0.0;
        if (on) marked.push_back({mark.at, ahead, true, false});
        else marked.push_back({-behind, mark.at, false, true});
    }
    constexpr double same_place = 300.0; // m: the marks may stand off the wire's break by the length of a train
    const std::size_t wired = out.size();
    for (const auto& m : marked)
        if (std::none_of(out.begin(), out.begin() + static_cast<std::ptrdiff_t>(wired),
                         [&](const NeutralInsert& w) { return m.from < w.to + same_place && m.to > w.from - same_place; }))
            out.push_back(m);
    std::sort(out.begin(), out.end(), [](const NeutralInsert& a, const NeutralInsert& b) { return a.from < b.from; });
    return out;
}

std::vector<Electrification::Stretch> Electrification::stretches(const std::uint32_t node) const {
    std::vector<Stretch> out;
    if (mode_ != Mode::sections) return out;
    const auto* data = node < nodes_.size() ? nodes_[node] : nullptr;
    const auto* n = network_ ? network_->node(node) : nullptr;
    if (!data || !n || n->length <= 0.0) return out;
    std::vector<double> cuts{0.0, n->length};
    for (const auto& p : data->electricity) cuts.push_back(p.start);
    for (const auto& p : data->catenary) {
        cuts.push_back(p.start);
        if (p.length > 0.0f) cuts.push_back(p.start + p.length);
    }
    for (auto& c : cuts) c = std::clamp(c, 0.0, n->length);
    std::sort(cuts.begin(), cuts.end());
    cuts.erase(std::unique(cuts.begin(), cuts.end(), [](double a, double b) { return std::abs(a - b) < 0.01; }), cuts.end());
    for (std::size_t i = 0; i + 1 < cuts.size(); ++i) {
        const double middle = (cuts[i] + cuts[i + 1]) * 0.5;
        Stretch s{cuts[i], cuts[i + 1]};
        if (wire_at(*data, middle)) {
            s.state = LineState::dead;
            const auto* piece = piece_at(*data, middle);
            // The piece's own supply (a route's, 0x4645) as at() takes it: a
            // dead piece fed from a neighbour, a piece cut off, its own source.
            int own = -1;
            if (piece && !piece_supply_.empty()) {
                const auto k = static_cast<std::size_t>(piece - data->electricity.data());
                if (const auto it = piece_supply_.find(static_cast<std::uint64_t>(node) << 32 | k); it != piece_supply_.end()) {
                    if (piece->section == 0) {
                        if (it->second == 1 && k > 0) piece = &data->electricity[k - 1];
                        if (it->second == 2 && k + 1 < data->electricity.size()) piece = &data->electricity[k + 1];
                    } else {
                        own = it->second;
                    }
                }
            }
            if (piece && piece->section != 0 && piece->section < section_by_id_.size() && section_by_id_[piece->section] >= 0) {
                const auto index = static_cast<std::size_t>(section_by_id_[piece->section]);
                const auto& sources = data_.database.sections[index].sources;
                s.section = static_cast<int>(index);
                if (own >= 0 && own < static_cast<int>(sources.size())) {
                    s.state = LineState::live;
                    s.type = type_of(sources[static_cast<std::size_t>(own)]);
                    s.own = true;
                } else if (own <= -2) {
                    s.own = true; // cut off by its own supply: dead
                } else {
                    // The section's choice; switched off ("отключено"): no
                    // source enabled, dead.
                    const auto& active = active_[index];
                    const bool off = current_[index] < 0 && std::none_of(active.begin(), active.end(), [](const std::uint32_t f) { return (f & 3u) != 0; });
                    if (!off) {
                        s.state = LineState::live;
                        s.type = supply_type(index);
                    }
                }
            }
        }
        if (!out.empty() && out.back().state == s.state && out.back().section == s.section && out.back().type == s.type && out.back().own == s.own) {
            out.back().to = s.to;
        } else {
            out.push_back(s);
        }
    }
    return out;
}

bool Electrification::works_on(const formats::EngineDefinition& engine, const LineSupply& supply) {
    return works_on(std::span<const formats::LineVoltageRange>(engine.line_voltages), supply);
}

bool Electrification::works_on(const std::span<const formats::LineVoltageRange> voltages, const LineSupply& supply) {
    if (supply.voltage <= 0.0f) return false;
    if (voltages.empty()) return true;
    return std::any_of(voltages.begin(), voltages.end(), [&](const formats::LineVoltageRange& r) {
        return supply.frequency >= r.min_frequency && supply.frequency <= r.max_frequency;
    });
}

} // namespace openrts::simulation
