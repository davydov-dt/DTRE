// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The electrification files written as RTS has them (docs/electrification.md):
// what parse_electric_types and parse_electro_database read.

#include <openrts/formats/electrification.hpp>

#include <charconv>
#include <cstdio>

namespace openrts::formats {

namespace {

std::string number(const float value) { // as short as reads back the same
    char buffer[64];
    const auto end = std::to_chars(buffer, buffer + sizeof buffer, value, std::chars_format::fixed).ptr;
    return {buffer, end};
}
std::string fixed(const double value) {
    char buffer[40];
    std::snprintf(buffer, sizeof buffer, "%.6f", value);
    return buffer;
}
std::string hex(const std::uint32_t value) {
    char buffer[16];
    std::snprintf(buffer, sizeof buffer, "%08x", value);
    return buffer;
}
// Its quotes and line ends left out (RTS's reader has no escapes).
std::string text(const std::string_view value) {
    std::string out = "\"";
    for (const char c : value)
        if (c != '"' && c != '\\' && static_cast<unsigned char>(c) >= 0x20) out.push_back(c);
    return out + "\"";
}

class Writer {
public:
    explicit Writer(const std::string_view header) { out_ = std::string(header) + "\r\n\r\n\r\n"; }
    void open(const std::string_view name, const std::string& values = {}) {
        line(std::string(name) + " ( " + values);
        ++depth_;
    }
    void close() {
        --depth_;
        line(")");
    }
    void value(const std::string_view name, const std::string& values) { line(std::string(name) + " ( " + values + " )"); }
    void gap() { out_ += "\r\n"; }
    [[nodiscard]] std::string bytes() const { return utf16_file_bytes(out_); }

private:
    std::string out_;
    int depth_ = 0;
    void line(const std::string& s) { out_ += std::string(static_cast<std::size_t>(depth_), '\t') + s + "\r\n"; }
};

std::string place(const RoutePosition& p) {
    return std::to_string(p.tile_x) + " " + std::to_string(p.tile_z) + " " + fixed(p.x) + " " + fixed(p.y) + " " + fixed(p.z);
}

} // namespace

std::string write_electric_types(const ElectricTypes& types) {
    Writer w("SIMRTS@@@@@@@@@@JINX0D0e______");
    w.open("ElectricSupplyTypes");
    for (const auto& t : types.supply_types) {
        w.open("ElectricSupplyType");
        w.value("ID", std::to_string(t.id));
        w.value("Name", text(t.name));
        w.value("Colour", hex(t.colour));
        w.value("Voltage", number(t.voltage));
        w.value("Frequency", number(t.frequency));
        w.value("VoltageDrop", number(t.voltage_drop));
        w.close();
    }
    w.close();
    w.gap();
    w.open("CatenaryTypes");
    for (const auto& t : types.catenary_types) {
        w.open("CatenaryType");
        w.value("ID", std::to_string(t.id));
        w.value("Name", text(t.name));
        w.value("Colour", hex(t.colour));
        w.value("Position", number(t.position[0]) + " " + number(t.position[1]));
        w.value("Type", std::to_string(t.type));
        w.value("NumWires", std::to_string(t.num_wires));
        w.value("BurnQ", number(t.burn_q));
        w.close();
    }
    w.close();
    w.gap();
    w.open("ElectricSubstations");
    for (const auto& s : types.substations) {
        w.open("ElectricSubstation");
        w.value("ID", std::to_string(s.id));
        w.value("Name", text(s.name));
        w.value("ElectroType", std::to_string(s.electro_type));
        w.value("Position", place(s.position));
        w.value("PhaseNum", std::to_string(s.phases));
        w.value("Power", number(s.power));
        w.value("Voltage", number(s.voltage));
        w.value("PowerDecline", number(s.power_decline[0]) + " " + number(s.power_decline[1]));
        w.close();
    }
    w.close();
    return w.bytes();
}

std::string write_electro_database(const ElectroDatabase& database) {
    Writer w("SIMRTS@@@@@@@@@@JINX0D1e______");
    w.open("ElectroSections", std::to_string(database.sections.size()));
    for (const auto& s : database.sections) {
        w.open("ElectroSection");
        w.value("ID", std::to_string(s.id));
        w.value("Name", text(s.name));
        if (s.current_source >= 0) w.value("CurrentSource", std::to_string(s.current_source));
        w.value("BasicCatenaryType", std::to_string(s.basic_catenary_type));
        w.open("PowerSources", std::to_string(s.sources.size()));
        for (const auto& p : s.sources) {
            w.open("PowerSource");
            w.value("Substation", std::to_string(p.substation));
            w.value("Phase", std::to_string(p.phase));
            w.value("Active", std::to_string(p.active));
            if (p.feeder) w.value("FeederPos", place(*p.feeder));
            if (p.use_substation_position) w.value("UseSubstationPos", "1");
            w.value("FeederQ", number(p.feeder_q));
            w.close();
        }
        w.close();
        w.close();
    }
    w.close();
    w.gap();
    w.open("SectionElectrification", std::to_string(database.nodes.size()));
    for (const auto& n : database.nodes) {
        w.open("Section", std::to_string(n.node));
        if (!n.electricity.empty()) {
            auto values = std::to_string(n.electricity.size());
            for (const auto& p : n.electricity) values += " " + std::to_string(p.section) + " " + fixed(p.start) + " " + hex(p.flags);
            w.value("Electricity", values);
        }
        if (!n.catenary.empty()) {
            auto values = std::to_string(n.catenary.size());
            for (const auto& p : n.catenary)
                values += " " + std::to_string(p.type) + " " + fixed(p.start) + " " + fixed(p.length) + " " + number(p.unknown) + " " + hex(p.flags);
            w.value("Catenary", values);
        }
        w.close();
    }
    w.close();
    return w.bytes();
}

} // namespace openrts::formats
