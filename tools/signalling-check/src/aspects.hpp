// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// --aspects: the table of what a signal shows (include/openrts/signalling/aspect_table.hpp), checked and looked at.

#include <openrts/signalling/aspect_table.hpp>

#include <cstddef>
#include <map>
#include <memory>
#include <string>

namespace openrts::tools {

// Where the rules answer on the lines gone through: routes and signals, by the rule's name.
struct AspectUse {
    struct Count {
        std::size_t routes = 0, signals = 0;
    };
    std::map<std::string, Count> rules;
    std::size_t lines = 0;
};

// The file's table, or the one built in (`file` empty). Null: what is wrong with it is printed.
std::shared_ptr<const signalling::AspectTable> read_aspects(const std::string& file);
// Another table beside the built-in one: the situations in which they show different lights.
void compare_aspects(const signalling::AspectTable& table);
// Which rules a line's routes come to, whatever the next signal shows; with another table than the built-in
// one, the routes whose signals show other lights (`list`: each).
void aspects_on_line(const signalling::AspectTable& table, const signalling::Infrastructure& in, const std::string& name, bool list, AspectUse& all);
// The table's rules in its order, with their use when lines were gone through.
void print_aspects(const signalling::AspectTable& table, const AspectUse& use);

} // namespace openrts::tools
