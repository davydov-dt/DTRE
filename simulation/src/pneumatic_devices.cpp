// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/simulation/pneumatic_devices.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <mutex>
#include <unordered_map>

#include <openrts/core/json5.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/core/virtual_path.hpp>
#include <openrts/pneumatics/params.hpp>

namespace openrts::simulation {
namespace {

namespace pn = openrts::pneumatics;
namespace json5 = openrts::core::json5;

std::mutex devices_lock;
std::shared_ptr<const pn::DeviceSet> devices;

// The value as a file shows it: six significant digits (a bore kept as an
// area reads back as 1.4100000000000001 otherwise).
double shown(const double value) {
    if (value == 0.0 || !std::isfinite(value)) return value;
    char text[32];
    std::snprintf(text, sizeof text, "%.6g", value);
    return std::strtod(text, nullptr);
}

void walk(const json5::Value& value, const std::string& key, const std::unordered_map<std::string, pn::Param*>& params,
          const std::string_view file, std::vector<DeviceDataIssue>& issues) {
    const auto issue = [&](const DeviceDataIssue::Kind kind, const json5::Value& at, std::string detail) {
        issues.push_back({.kind = kind, .file = std::string(file), .line = at.line, .column = at.column, .detail = std::move(detail)});
    };
    if (value.is_object()) {
        for (const auto& [name, member] : value.members) walk(member, key.empty() ? name : key + "." + name, params, file, issues);
        return;
    }
    if (value.is_array()) {
        for (std::size_t i = 0; i < value.items.size(); ++i) walk(value.items[i], key + "." + std::to_string(i), params, file, issues);
        return;
    }
    const auto found = params.find(key);
    if (found == params.end()) {
        // A key that names a group of parameters (a section, an orifice)
        // given a number is not an unknown one: it needs its members.
        const auto prefix = key + ".";
        const bool group = std::any_of(params.begin(), params.end(), [&](const auto& p) { return p.first.starts_with(prefix); });
        issue(group ? DeviceDataIssue::Kind::not_object : DeviceDataIssue::Kind::unknown, value, key);
        return;
    }
    if (!value.is_number() || !std::isfinite(value.number)) {
        issue(DeviceDataIssue::Kind::not_number, value, key);
        return;
    }
    found->second->set(value.number);
}

struct Node {
    std::string name;
    const pn::Param* param = nullptr;
    std::vector<Node> children;
};

void insert(Node& root, const pn::Param& param, const std::string_view key) {
    Node* at = &root;
    std::size_t from = 0;
    while (true) {
        const auto dot = key.find('.', from);
        const auto name = std::string(key.substr(from, dot == std::string_view::npos ? std::string_view::npos : dot - from));
        auto it = std::find_if(at->children.begin(), at->children.end(), [&](const Node& n) { return n.name == name; });
        if (it == at->children.end()) {
            at->children.push_back({.name = name});
            it = at->children.end() - 1;
        }
        at = &*it;
        if (dot == std::string_view::npos) break;
        from = dot + 1;
    }
    at->param = &param;
}

bool is_index(const std::string& name) {
    return !name.empty() && std::all_of(name.begin(), name.end(), [](const char c) { return c >= '0' && c <= '9'; });
}

void write_node(std::string& out, const Node& node, const int depth) {
    const std::string indent(static_cast<std::size_t>(depth) * 2, ' ');
    const bool array = !node.children.empty() && is_index(node.children.front().name);
    std::size_t next = 0; // an array's next index: the ones not given written as {} (a file of what changed)
    for (const auto& child : node.children) {
        if (array) {
            for (const auto index = static_cast<std::size_t>(std::stoul(child.name)); next < index; ++next) out += indent + "{},\n";
            ++next;
        }
        out += indent;
        if (!array) out += json5::key(child.name) + ": ";
        if (child.param) {
            const auto& p = *child.param;
            out += json5::number(shown(p.get())) + ",";
            out += " // ";
            if (!p.unit.name.empty()) out += std::string(p.unit.name) + "; ";
            out += "class " + std::to_string(static_cast<int>(p.origin));
            if (!p.source.empty() && p.source != "-") out += ": " + std::string(p.source);
            out += "\n";
            continue;
        }
        const bool child_array = !child.children.empty() && is_index(child.children.front().name);
        out += child_array ? "[\n" : "{\n";
        write_node(out, child, depth + 1);
        out += indent + (child_array ? "],\n" : "},\n");
    }
}

} // namespace

void apply_device_data(const std::string_view text, const std::string_view file, pn::DeviceSet& set, std::vector<DeviceDataIssue>& issues) {
    const auto parsed = json5::parse(text);
    if (!parsed.ok()) {
        issues.push_back({.kind = DeviceDataIssue::Kind::syntax, .file = std::string(file), .line = parsed.line, .column = parsed.column, .detail = parsed.error});
        return;
    }
    if (!parsed.value->is_object()) {
        issues.push_back({.kind = DeviceDataIssue::Kind::not_object, .file = std::string(file), .line = parsed.value->line, .column = parsed.value->column});
        return;
    }
    auto params = pn::parameters(set);
    std::unordered_map<std::string, pn::Param*> by_key;
    for (auto& p : params) by_key.emplace(p.key, &p);
    walk(*parsed.value, "", by_key, file, issues);
}

DeviceDataLoad load_device_data(const core::Vfs& vfs) {
    DeviceDataLoad out;
    auto set = std::make_shared<pn::DeviceSet>();
    if (const auto folder = core::VirtualPath::parse("TRAINS/OPENRTS/PNEUMATICS"); folder && vfs.is_directory(*folder)) {
        auto entries = vfs.list(*folder);
        std::sort(entries.begin(), entries.end(), [](const core::VfsEntry& a, const core::VfsEntry& b) { return a.path.key() < b.path.key(); });
        for (const auto& entry : entries) {
            const auto name = std::string(entry.path.filename());
            if (entry.directory || !core::fold_case(name).ends_with(".json5")) continue;
            std::string error;
            const auto text = vfs.read(entry.path, &error);
            if (!text) {
                out.issues.push_back({.kind = DeviceDataIssue::Kind::syntax, .file = name, .detail = error});
                continue;
            }
            out.files.push_back(name);
            apply_device_data(*text, name, *set, out.issues);
        }
    }
    out.changed = changed_device_data(*set);
    out.set = std::move(set);
    return out;
}

std::shared_ptr<const pn::DeviceSet> device_data() {
    const std::scoped_lock guard(devices_lock);
    if (!devices) devices = std::make_shared<const pn::DeviceSet>();
    return devices;
}

void set_device_data(std::shared_ptr<const pn::DeviceSet> set) {
    const std::scoped_lock guard(devices_lock);
    devices = set ? std::move(set) : std::make_shared<const pn::DeviceSet>();
}

std::vector<std::string> changed_device_data(const pn::DeviceSet& set) {
    pn::DeviceSet copy = set, built_in;
    const auto now = pn::parameters(copy);
    const auto before = pn::parameters(built_in);
    std::vector<std::string> out;
    for (std::size_t i = 0; i < now.size() && i < before.size(); ++i) {
        if (shown(now[i].get()) != shown(before[i].get())) out.push_back(now[i].key);
    }
    return out;
}

std::string device_data_json5(const pn::DeviceSet& set, const bool only_changed) {
    pn::DeviceSet copy = set;
    const auto params = pn::parameters(copy);
    std::vector<std::string> changed;
    if (only_changed) changed = changed_device_data(set);
    Node root;
    for (const auto& p : params) {
        if (only_changed && std::find(changed.begin(), changed.end(), p.key) == changed.end()) continue;
        insert(root, p, p.key);
    }
    std::string out = "// openRTS's pneumatics: the devices' parameters (docs/pneumatics.md, \"Device data\").\n"
                      "// Put a copy in TRAINS/OPENRTS/PNEUMATICS (any layer: the game's folder, a mod)\n"
                      "// and keep only what you change. Classes: 1 passport or drawing, 2 textbook\n"
                      "// or norm, 3 a tester's estimate, 4 the old model's, 5 needs calibration.\n"
                      "// [К]: Крылов В. И., Крылов В. В., «Автоматические тормоза подвижного состава», 1983.\n"
                      "{\n";
    write_node(out, root, 1);
    out += "}\n";
    return out;
}

} // namespace openrts::simulation
