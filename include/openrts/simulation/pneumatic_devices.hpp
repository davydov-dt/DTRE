// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The physical air's device data (docs/pneumatics.md, "Device data"): the
// built-in parameters (openrts/pneumatics/params.hpp), which JSON5 files in
// TRAINS/OPENRTS/PNEUMATICS on any layer of the VFS (a mod's too) may
// override, read in the order of their names, a later file over an earlier
// one. A file gives only what it changes:
//
//   { vr483: { hole_32: { bore: 0.55 } }, car: { joint: { wear: 12 } } }
//
// The trains take the set when their air is built (a coupling, a cut, a
// load), so a game started after the files changed runs with them.

#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace openrts::core {
class Vfs;
}
namespace openrts::pneumatics {
struct DeviceSet;
}

namespace openrts::simulation {

struct DeviceDataIssue {
    enum class Kind { syntax, unknown, not_number, not_object };
    Kind kind = Kind::syntax;
    std::string file;
    int line = 0;
    int column = 0;
    std::string detail; // the parser's message, or the key
};

struct DeviceDataLoad {
    std::shared_ptr<const pneumatics::DeviceSet> set;
    std::vector<std::string> files; // the files read, in order
    std::vector<std::string> changed; // the keys whose values differ from the built-in ones
    std::vector<DeviceDataIssue> issues;
};

// One file's text over `set`; its issues added to `issues`. The keys it
// gave that exist are set even when others are wrong.
void apply_device_data(std::string_view text, std::string_view file, pneumatics::DeviceSet& set, std::vector<DeviceDataIssue>& issues);
// The built-in set with every file of TRAINS/OPENRTS/PNEUMATICS over it.
[[nodiscard]] DeviceDataLoad load_device_data(const core::Vfs& vfs);

// The set the physical air builds trains with (one for the process; the
// built-in values until set).
[[nodiscard]] std::shared_ptr<const pneumatics::DeviceSet> device_data();
void set_device_data(std::shared_ptr<const pneumatics::DeviceSet> set);

// `set` as a JSON5 file: every parameter (or only those that differ from
// the built-in values), each with its unit, origin class and source in a
// comment.
[[nodiscard]] std::string device_data_json5(const pneumatics::DeviceSet& set, bool only_changed = false);
// The keys whose values in `set` differ from the built-in ones.
[[nodiscard]] std::vector<std::string> changed_device_data(const pneumatics::DeviceSet& set);

} // namespace openrts::simulation
