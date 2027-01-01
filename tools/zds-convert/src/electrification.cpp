// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "electrification.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <optional>

#include "msts_text.hpp"

namespace openrts::zds {
namespace {

constexpr double tile_size = 2048.0;
// A dead run between live elements up to this long keeps its wire: a
// neutral section (ZDS's Kyiv routes: 100 m to 1.7 km on track 1 every 20 to
// 65 km of their 25 kV lines).
constexpr double neutral_longest = 2000.0;
// An electrosection's longest: its substation in its middle is at most half
// of it away (the voltage drop: 50 V/km AC, 20 V/km DC, so 1.5 kV and
// 0.2 kV at most).
constexpr double section_longest_ac = 60000.0;
constexpr double section_longest_dc = 20000.0;

enum class Current : std::uint8_t { none, ac, dc };

[[nodiscard]] Current current_of(const std::int32_t voltage) {
    const auto v = std::abs(voltage);
    return v == 0 ? Current::none : v >= 10 ? Current::ac : Current::dc;
}

struct ElementState {
    Current wire = Current::none; // the wire over it (none: no catenary)
    bool live = false;            // fed (a neutral section has the wire, no voltage)
    std::uint32_t section{};      // its electrosection, when live
};

struct Section {
    std::uint32_t id{};
    Current kind{};
    std::size_t track{}, first{}, last{};
    std::string name;
    std::size_t substation_element{}; // where its substation stands, on its track
    std::string substation_name;
};

// A distance as RTS's editor writes it: no exponent, no trailing zeros.
[[nodiscard]] std::string metres(const double value) {
    auto text = format("%.2f", value);
    while (!text.empty() && text.back() == '0') text.pop_back();
    if (!text.empty() && text.back() == '.') text.pop_back();
    return text == "-0" || text.empty() ? std::string("0") : text;
}

[[nodiscard]] std::string quoted(std::string text) {
    std::replace(text.begin(), text.end(), '"', '\'');
    return "\"" + text + "\"";
}

} // namespace

Electrification make_electrification(const ElectrificationInput& input) {
    Electrification out;
    std::array<std::vector<ElementState>, 2> state;
    std::array<std::size_t, 2> count{};
    for (std::size_t t = 0; t < 2; ++t) {
        count[t] = (std::min)({input.voltage[t].size(), input.along[t].empty() ? std::size_t{0} : input.along[t].size() - 1, input.at[t].size()});
        state[t].resize(count[t]);
        for (std::size_t e = 0; e < count[t]; ++e) {
            const auto c = current_of(input.voltage[t][e]);
            state[t][e] = {.wire = c, .live = c != Current::none};
            out.ac = out.ac || c == Current::ac;
            out.dc = out.dc || c == Current::dc;
        }
        // The dead runs: a short one between live elements keeps the wire of
        // the one before it (a neutral section), the others have none.
        for (std::size_t e = 0; e < count[t];) {
            if (state[t][e].wire != Current::none) {
                ++e;
                continue;
            }
            auto f = e;
            while (f + 1 < count[t] && state[t][f + 1].wire == Current::none) ++f;
            if (e > 0 && f + 1 < count[t] && input.along[t][f + 1] - input.along[t][e] <= neutral_longest)
                for (auto k = e; k <= f; ++k) state[t][k].wire = state[t][e - 1].wire;
            e = f + 1;
        }
    }
    if (!out.ac && !out.dc) return out;

    // The station of a track nearest a point along it, within `reach` m.
    const auto nearest_station = [&](const std::size_t t, const double along, const double reach) {
        const ElectrificationInput::Station* best = nullptr;
        double best_distance = reach;
        for (const auto& station : input.stations) {
            const auto e = station.element[t];
            if (e < 0 || static_cast<std::size_t>(e) >= count[t]) continue;
            const double d = std::abs(input.along[t][static_cast<std::size_t>(e)] - along);
            if (d <= best_distance) {
                best_distance = d;
                best = &station;
            }
        }
        return best;
    };
    std::vector<Section> sections;
    // A live stretch [a, b] of one kind of current: its sections.
    const auto add_sections = [&](const std::size_t t, const std::size_t a, const std::size_t b, const Current kind) {
        const double from = input.along[t][a], to = input.along[t][b + 1];
        const double longest = kind == Current::ac ? section_longest_ac : section_longest_dc;
        const auto parts = (std::max)(std::size_t{1}, static_cast<std::size_t>(std::ceil((to - from) / longest - 1e-9)));
        std::size_t first = a;
        for (std::size_t i = 0; i < parts && first <= b; ++i) {
            std::size_t last = b;
            if (i + 1 < parts) {
                const double end = from + (to - from) * static_cast<double>(i + 1) / static_cast<double>(parts);
                last = first;
                while (last + 1 <= b && input.along[t][last + 1] < end) ++last;
            }
            Section s{.id = static_cast<std::uint32_t>(sections.size() + 1), .kind = kind, .track = t, .first = first, .last = last};
            const double start = input.along[t][first], finish = input.along[t][last + 1], middle = (start + finish) * 0.5;
            if (const auto* station = nearest_station(t, middle, (finish - start) * 0.25)) {
                s.substation_element = static_cast<std::size_t>(station->element[t]);
                s.substation_name = "ТП " + station->name;
            } else {
                auto e = first;
                while (e < last && input.along[t][e + 1] <= middle) ++e;
                s.substation_element = e;
                const auto km = e < input.ordinate[t].size() ? (input.ordinate[t][e] + 500) / 1000 : static_cast<std::int64_t>(middle / 1000.0);
                s.substation_name = "ТП " + std::to_string(km) + " км";
            }
            // Named by the stations at its ends.
            const auto* at_start = nearest_station(t, start, 1e30);
            const auto* at_end = nearest_station(t, finish, 1e30);
            if (!at_start || !at_end) s.name = "Участок " + std::to_string(s.id);
            else if (at_start == at_end) s.name = at_start->name;
            else s.name = at_start->name + " - " + at_end->name;
            for (auto e = first; e <= last; ++e)
                if (state[t][e].live) state[t][e].section = s.id;
            sections.push_back(std::move(s));
            first = last + 1;
        }
    };
    // Track 1's live stretches.
    for (std::size_t e = 0; e < count[0];) {
        if (!state[0][e].live) {
            ++e;
            continue;
        }
        auto f = e;
        while (f + 1 < count[0] && state[0][f + 1].live && state[0][f + 1].wire == state[0][e].wire) ++f;
        add_sections(0, e, f, state[0][e].wire);
        e = f + 1;
    }
    // Track 2: the section of track 1's nearest live element of its kind.
    std::array<bool, 3> on_one{};
    for (const auto& s : state[0])
        if (s.live) on_one[static_cast<std::size_t>(s.wire)] = true;
    const auto nearest_on_one = [&](const std::size_t e) {
        const auto p = input.at[1][e];
        const auto distance = [&](const std::size_t k) {
            const auto d = input.at[0][k] - p;
            return d.x * d.x + d.z * d.z;
        };
        const auto search = [&](const std::size_t from, const std::size_t to) {
            std::size_t best = from;
            for (auto k = from; k <= to; ++k)
                if (distance(k) < distance(best)) best = k;
            return best;
        };
        // The numbers run side by side: near the same number first.
        constexpr std::size_t window = 400;
        auto best = search(e > window ? e - window : 0, (std::min)(count[0] - 1, e + window));
        if (distance(best) > 300.0 * 300.0) best = search(0, count[0] - 1);
        return best;
    };
    for (std::size_t e = 0; e < count[1]; ++e) {
        auto& s = state[1][e];
        if (!s.live || count[0] == 0 || !on_one[static_cast<std::size_t>(s.wire)]) continue;
        const auto j = nearest_on_one(e);
        for (std::size_t d = 0; d <= count[0]; ++d) {
            const bool below = j >= d, above = j + d < count[0];
            if (!below && !above) break;
            if (below && state[0][j - d].live && state[0][j - d].wire == s.wire) {
                s.section = state[0][j - d].section;
                break;
            }
            if (above && state[0][j + d].live && state[0][j + d].wire == s.wire) {
                s.section = state[0][j + d].section;
                break;
            }
        }
    }
    // ... else sections of its own.
    for (std::size_t e = 0; e < count[1];) {
        if (!state[1][e].live || state[1][e].section != 0) {
            ++e;
            continue;
        }
        auto f = e;
        while (f + 1 < count[1] && state[1][f + 1].live && state[1][f + 1].section == 0 && state[1][f + 1].wire == state[1][e].wire) ++f;
        add_sections(1, e, f, state[1][e].wire);
        e = f + 1;
    }

    // The kinds' numbers: supply type and catenary type alike, AC first.
    std::array<std::uint32_t, 3> type{};
    std::uint32_t next_type = 1;
    if (out.ac) type[static_cast<std::size_t>(Current::ac)] = next_type++;
    if (out.dc) type[static_cast<std::size_t>(Current::dc)] = next_type++;
    const auto type_of = [&](const Current c) { return type[static_cast<std::size_t>(c)]; };

    // Each vector node: its electrosections (0: dead) and its wire.
    std::string nodes_text;
    for (const auto& node : input.nodes) {
        if (node.track > 1) continue;
        const auto t = node.track;
        struct Piece {
            std::uint32_t section{};
            double start{};
        };
        struct Wire {
            Current kind{};
            double start{}, end{};
        };
        std::vector<Piece> pieces;
        std::vector<Wire> wires;
        for (const auto& element : node.elements) {
            if (element.index >= count[t]) continue;
            const auto& s = state[t][element.index];
            const std::uint32_t section = s.live ? s.section : 0u;
            if (pieces.empty()) {
                pieces.push_back({section, 0.0});
            } else if (pieces.back().section != section) {
                if (pieces.back().start >= element.offset - 0.005) {
                    // The piece before has no length: this one instead.
                    pieces.back().section = section;
                    if (pieces.size() >= 2 && pieces[pieces.size() - 2].section == section) pieces.pop_back();
                } else {
                    pieces.push_back({section, element.offset});
                }
            }
            if (s.wire == Current::none || element.length <= 0.0) continue;
            if (!wires.empty() && wires.back().kind == s.wire && element.offset - wires.back().end < 0.01) wires.back().end = element.offset + element.length;
            else wires.push_back({s.wire, element.offset, element.offset + element.length});
        }
        if (wires.empty()) continue;
        nodes_text += format("\tSection ( %u\r\n", node.node) + format("\t\tElectricity ( %zu ", pieces.size());
        for (const auto& piece : pieces) nodes_text += std::to_string(piece.section) + " " + metres(piece.start) + " 00000000  ";
        nodes_text += ")\r\n";
        // The whole node's wire: start 0, length -1 (RTS: any other piece needs a length).
        if (wires.size() == 1 && wires.front().start <= 0.01 && wires.front().end >= node.length - 0.01) {
            nodes_text += format("\t\tCatenary ( 1 %u 0 -1 -1 00000000 ) \r\n", type_of(wires.front().kind));
        } else {
            nodes_text += format("\t\tCatenary ( %zu ", wires.size());
            for (std::size_t k = 0; k < wires.size(); ++k)
                nodes_text += (k ? "  " : "") + std::to_string(type_of(wires[k].kind)) + " " + metres(wires[k].start) + " " +
                              metres(wires[k].end - wires[k].start) + " -1 00000000";
            nodes_text += " ) \r\n";
        }
        nodes_text += "\t)\r\n";
        ++out.nodes;
    }

    // The .electrotype: the kinds of current, the wires, the substations.
    std::string types = "SIMRTS@@@@@@@@@@JINX0D0e______\r\n\r\n\r\nElectricSupplyTypes ( \r\n";
    if (out.ac)
        types += format("\tElectricSupplyType ( \r\n\t\tID ( %u )\r\n", type_of(Current::ac)) +
                 "\t\tName ( \"Переменный ток\" )\r\n\t\tColour ( ff1e90ff )\r\n\t\tVoltage ( 27500 )\r\n\t\tFrequency ( 50 )\r\n"
                 "\t\tVoltageDrop ( 50 ) \r\n\t)\r\n";
    if (out.dc)
        types += format("\tElectricSupplyType ( \r\n\t\tID ( %u )\r\n", type_of(Current::dc)) +
                 "\t\tName ( \"Постоянный ток\" )\r\n\t\tColour ( ffffaa00 )\r\n\t\tVoltage ( 3300 )\r\n\t\tFrequency ( 0 )\r\n"
                 "\t\tVoltageDrop ( 20 ) \r\n\t)\r\n";
    types += ")\r\n\r\nCatenaryTypes ( \r\n";
    if (out.ac)
        types += format("\tCatenaryType ( \r\n\t\tID ( %u )\r\n", type_of(Current::ac)) +
                 "\t\tName ( \"КС переменного тока\" )\r\n\t\tColour ( ff1e90ff )\r\n\t\tPosition ( 0 5.7 )\r\n\t\tType ( 1 )\r\n"
                 "\t\tNumWires ( 1 )\r\n\t\tBurnQ ( 1 ) \r\n\t)\r\n";
    if (out.dc)
        types += format("\tCatenaryType ( \r\n\t\tID ( %u )\r\n", type_of(Current::dc)) +
                 "\t\tName ( \"КС постоянного тока\" )\r\n\t\tColour ( ffffaa00 )\r\n\t\tPosition ( 0 5.7 )\r\n\t\tType ( 1 )\r\n"
                 "\t\tNumWires ( 2 )\r\n\t\tBurnQ ( 1 ) \r\n\t)\r\n";
    types += ")\r\n\r\nElectricSubstations ( \r\n";
    for (const auto& s : sections) {
        const auto p = input.at[s.track][(std::min)(s.substation_element, count[s.track] - 1)];
        const auto offset = [](const double v) { return static_cast<std::int32_t>(std::floor((v + tile_size * 0.5) / tile_size)); };
        const auto dx = offset(p.x), dz = offset(p.z);
        const bool ac = s.kind == Current::ac;
        types += format("\tElectricSubstation ( \r\n\t\tID ( %u )\r\n", s.id) + "\t\tName ( " + quoted(s.substation_name) + " )\r\n" +
                 format("\t\tElectroType ( %u )\r\n", type_of(s.kind)) +
                 format("\t\tPosition ( %d %d %f %f %f )\r\n", input.origin_tile_x + dx, input.origin_tile_z + dz, p.x - dx * tile_size, 0.0,
                        p.z - dz * tile_size) +
                 format("\t\tPhaseNum ( 3 )\r\n\t\tPower ( %d )\r\n\t\tVoltage ( %d )\r\n", ac ? 40 : 50, ac ? 27500 : 3300) +
                 "\t\tPowerDecline ( 0.9 0.2 ) \r\n\t)\r\n";
    }
    types += ")\r\n";

    // The .electrodb: the electrosections, a substation each, and the nodes.
    std::string database = "SIMRTS@@@@@@@@@@JINX0D1e______\r\n\r\n\r\n" + format("ElectroSections ( %zu \r\n", sections.size());
    for (const auto& s : sections) {
        database += format("\tElectroSection ( \r\n\t\tID ( %u )\r\n", s.id) + "\t\tName ( " + quoted(s.name) + " )\r\n" +
                    format("\t\tBasicCatenaryType ( %u )\r\n", type_of(s.kind)) + "\t\tPowerSources ( 1 \r\n\t\t\tPowerSource ( \r\n" +
                    format("\t\t\t\tSubstation ( %u )\r\n", s.id) +
                    "\t\t\t\tPhase ( 1 )\r\n\t\t\t\tActive ( 3 )\r\n\t\t\t\tUseSubstationPos ( 1 )\r\n\t\t\t\tFeederQ ( 100 ) \r\n\t\t\t) \r\n\t\t) \r\n\t)\r\n";
    }
    database += ")\r\n\r\n" + format("SectionElectrification ( %zu \r\n", out.nodes) + nodes_text + ")\r\n";

    out.types = std::move(types);
    out.database = std::move(database);
    out.substations = sections.size();
    out.sections = sections.size();
    return out;
}

} // namespace openrts::zds
