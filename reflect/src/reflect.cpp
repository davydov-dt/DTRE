// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/reflect/reflect.hpp>

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <string>

namespace openrts::reflect {

namespace json5 = core::json5;

bool detail::to_real(const Value& value, double& out) {
    if (const auto* real = std::get_if<double>(&value)) {
        out = *real;
        return true;
    }
    if (const auto* whole = std::get_if<std::int64_t>(&value)) {
        out = static_cast<double>(*whole);
        return true;
    }
    return false;
}

Value Member::get(const void* object) const {
    if (!type.get) return {};
    if (!property) return type.get(address(object));
    const auto value = load(object);
    return type.get(value.get());
}

bool Member::set(void* object, const Value& value) const {
    if (!type.set || read_only) return false;
    if (!property) return type.set(address(object), value);
    const auto held = load(object);
    if (!type.set(held.get(), value)) return false;
    store(object, held.get());
    return true;
}

const Member* TypeInfo::find(const std::string_view wanted) const noexcept {
    for (const auto& member : members) {
        if (member.name == wanted) return &member;
    }
    for (const auto& [old_name, now] : renamed) {
        if (old_name == wanted) return find(now);
    }
    return nullptr;
}

const Method* TypeInfo::find_method(const std::string_view wanted) const noexcept {
    for (const auto& method : methods) {
        if (method.name == wanted) return &method;
    }
    return nullptr;
}

const Event* TypeInfo::find_event(const std::string_view wanted) const noexcept {
    for (const auto& event : events) {
        if (event.name == wanted) return &event;
    }
    return nullptr;
}

namespace {

// A value's type as the types' file names it.
std::string luau_type(const ValueType& type) {
    std::string name;
    switch (type.kind) {
    case Kind::boolean: name = "boolean"; break;
    case Kind::integer:
    case Kind::real: name = "number"; break;
    case Kind::text:
    case Kind::asset:
    case Kind::choice: name = "string"; break;
    case Kind::vector: name = type.arity == 3 && !type.quaternion ? (type.scalar == Scalar::f64 ? "Vector" : "vector") : "{ number }"; break;
    case Kind::object: name = "Object"; break;
    case Kind::list:
    case Kind::structure: name = "any"; break;
    }
    return type.optional || type.kind == Kind::object ? name + "?" : name;
}

} // namespace

std::string detail::signature_text(const std::vector<Parameter>& parameters, const bool returns, const ValueType& result) {
    std::string out = "(";
    for (const auto& parameter : parameters) {
        if (out.size() > 1) out += ", ";
        out += parameter.name + ": " + luau_type(parameter.type);
    }
    out += ")";
    if (returns) out += " -> " + luau_type(result);
    return out;
}

void detail::check(TypeInfo& type) {
    if (type.version < 1) throw std::logic_error("reflect: " + type.name + ": a version is a whole number from 1");
    const bool versioned = type.version > 1 || !type.steps.empty() || type.migrate;
    if (versioned && type.find("version")) throw std::logic_error("reflect: " + type.name + ": a type with a version has no member \"version\"");
    std::stable_sort(type.steps.begin(), type.steps.end(), [](const TypeInfo::Step& a, const TypeInfo::Step& b) { return a.from < b.from; });
    for (const auto& step : type.steps) {
        if (step.from < 1 || step.from >= type.version)
            throw std::logic_error("reflect: " + type.name + ": a step from version " + std::to_string(step.from) + ", which the type never left");
    }
}

namespace {

json5::Value number(const double value, const bool single) {
    json5::Value out;
    out.kind = json5::Kind::number;
    out.number = value;
    out.single = single;
    return out;
}

json5::Value from_value(const ValueType& type, const Value& value) {
    json5::Value out;
    const bool single = type.scalar == Scalar::f32;
    if (const auto* flag = std::get_if<bool>(&value)) {
        out.kind = json5::Kind::boolean;
        out.boolean = *flag;
    } else if (const auto* whole = std::get_if<std::int64_t>(&value)) {
        out = number(static_cast<double>(*whole), false);
    } else if (const auto* real = std::get_if<double>(&value)) {
        out = number(*real, single);
    } else if (const auto* text = std::get_if<std::string>(&value)) {
        out.kind = json5::Kind::string;
        out.string = *text;
    } else if (const auto* vector = std::get_if<Vector>(&value)) {
        out.kind = json5::Kind::array;
        for (std::size_t i = 0; i < type.arity; ++i) out.items.push_back(number((*vector)[i], single));
    }
    return out;
}

// A file's value as the type's Value; none when its shape is not one.
std::optional<Value> to_value(const ValueType& type, const json5::Value& value) {
    switch (value.kind) {
    case json5::Kind::null: return Value{};
    case json5::Kind::boolean: return Value(value.boolean);
    case json5::Kind::number: return Value(value.number);
    case json5::Kind::string: return Value(value.string);
    case json5::Kind::array: {
        if (type.kind != Kind::vector || value.items.size() != type.arity) return std::nullopt;
        Vector out{};
        for (std::size_t i = 0; i < type.arity; ++i) {
            if (!value.items[i].is_number()) return std::nullopt;
            out[i] = value.items[i].number;
        }
        return Value(out);
    }
    case json5::Kind::object: return std::nullopt;
    }
    return std::nullopt;
}

std::string expected(const ValueType& type) {
    switch (type.kind) {
    case Kind::boolean: return "true or false expected";
    case Kind::integer: return "a whole number that fits expected";
    case Kind::real: return "a number expected";
    case Kind::text:
    case Kind::asset: return "a string expected";
    case Kind::vector: return "[" + std::to_string(type.arity) + " numbers] expected";
    case Kind::choice: {
        std::string names;
        for (const auto& [value, name] : type.choices) names += (names.empty() ? "" : ", ") + name;
        return "one of " + names + " expected";
    }
    case Kind::object: return "an object's id (a whole number) or null expected";
    case Kind::list: return "an array [ ] expected";
    case Kind::structure: return "an object { } expected";
    }
    return "another value expected";
}

// Where a value is ("Light.range", "CarDoors.doors[1].open"): made into
// text only for an issue.
struct Path {
    const Path* up = nullptr;
    std::string_view name; // a member's; the type's at the top
    std::size_t index = 0; // an item's, when item
    bool item = false;

    [[nodiscard]] std::string text() const {
        std::string out = up ? up->text() : std::string();
        if (item) return out + "[" + std::to_string(index) + "]";
        return (up ? out + "." : out) + std::string(name);
    }
};

void issue(Reading& reading, const json5::Value& at, const Path& path, const std::string& what) {
    reading.issues.push_back((at.line > 0 ? at.where() + ": " : std::string()) + path.text() + ": " + what);
}

void read_into(const TypeInfo& type, void* object, const json5::Value& source, Reading& reading, const Path& path, bool top);

void read_value(const ValueType& type, void* value, const json5::Value& source, Reading& reading, const Path& path) {
    if (type.kind == Kind::structure) {
        if (!source.is_object()) return issue(reading, source, path, expected(type));
        // Nested: what it does not know is told, not kept, unless the
        // structure has a place for it (t.unknown).
        read_into(*type.structure, value, source, reading, path, false);
        return;
    }
    if (type.kind == Kind::list) {
        if (!source.is_array()) return issue(reading, source, path, expected(type));
        auto count = source.items.size();
        if (type.fixed != 0 && count > type.fixed) {
            issue(reading, source, path, "at most " + std::to_string(type.fixed) + " items: the rest left out");
            count = type.fixed;
        }
        type.resize(value, count);
        for (std::size_t i = 0; i < count; ++i) {
            const Path item{.up = &path, .name = {}, .index = i, .item = true};
            read_value(*type.element, type.item(value, i), source.items[i], reading, item);
        }
        return;
    }
    const auto given = to_value(type, source);
    if (!given || !type.set(value, *given)) issue(reading, source, path, expected(type));
}

void read_into(const TypeInfo& type, void* object, const json5::Value& source, Reading& reading, const Path& path,
               const bool top) {
    if (!source.is_object()) return issue(reading, source, path, "an object { } expected");
    // An older version's members: migrated first (a copy; the file's stay).
    const json5::Value* from = &source;
    json5::Value migrated;
    if (!reading.live && (type.version > 1 || !type.steps.empty() || type.migrate)) {
        if (const int had = stored_version(type, source); had < type.version) {
            migrated = source;
            migrate(type, migrated, had);
            from = &migrated;
        }
    }
    auto* const kept = type.unknown ? type.unknown(object) : top ? reading.unknown : nullptr;
    if (type.unknown) kept->clear();
    for (const auto& [name, value] : from->members) {
        if (top && !reading.skip.empty() && name == reading.skip) continue;
        const auto* member = type.find(name);
        if (!member && name == "version" && !type.name.empty()) {
            // The members' version, not one of them (a type not known keeps
            // it with the rest). A newer build's: what this one knows of
            // them is read.
            if (!reading.live && value.is_number() && value.number > type.version)
                issue(reading, value, path,
                      "version " + json5::number(value.number) + " is a newer openRTS's (this one reads up to " + std::to_string(type.version) + ")");
            continue;
        }
        if (!member || !member->saved()) {
            if (kept) kept->emplace_back(name, value);
            else issue(reading, value, {.up = &path, .name = name}, "not a field of " + type.name + ": left out");
            continue;
        }
        const Path where{.up = &path, .name = member->name};
        if (!member->property) {
            read_value(member->type, member->address(object), value, reading, where);
            continue;
        }
        const auto held = member->load(object);
        read_value(member->type, held.get(), value, reading, where);
        member->store(object, held.get());
    }
}

} // namespace

json5::Value to_json5(const ValueType& type, const void* value) {
    if (type.kind == Kind::structure) return to_json5(*type.structure, value);
    if (type.kind == Kind::list) {
        json5::Value out;
        out.kind = json5::Kind::array;
        const auto count = type.size(value);
        out.items.reserve(count);
        for (std::size_t i = 0; i < count; ++i) out.items.push_back(to_json5(*type.element, type.item(value, i)));
        return out;
    }
    return from_value(type, type.get(value));
}

namespace {

// Meta::sparse: nothing said.
bool says_nothing(const json5::Value& value) {
    switch (value.kind) {
    case json5::Kind::null: return true;
    case json5::Kind::boolean: return !value.boolean;
    case json5::Kind::number: return value.number == 0.0;
    case json5::Kind::string: return value.string.empty();
    case json5::Kind::array: return std::all_of(value.items.begin(), value.items.end(), says_nothing);
    default: return false;
    }
}

} // namespace

json5::Value to_json5(const TypeInfo& type, const void* object) {
    json5::Value out;
    out.kind = json5::Kind::object;
    out.members.reserve(type.members.size() + 1);
    if (type.version > 1) out.members.emplace_back("version", number(type.version, false));
    for (const auto& member : type.members) {
        if (!member.saved()) continue;
        if (!member.property) {
            out.members.emplace_back(member.name, to_json5(member.type, member.address(object)));
        } else {
            const auto held = member.load(object);
            out.members.emplace_back(member.name, to_json5(member.type, held.get()));
        }
        if (member.meta.sparse && says_nothing(out.members.back().second)) out.members.pop_back();
    }
    if (type.unknown)
        for (const auto& member : *type.unknown(object)) out.members.push_back(member);
    return out;
}

void from_json5(const TypeInfo& type, void* object, const json5::Value& source, Reading& reading) {
    read_into(type, object, source, reading, Path{.up = nullptr, .name = type.name}, true);
}

void from_json5(const ValueType& type, void* value, const json5::Value& source, Reading& reading, const std::string_view name) {
    read_value(type, value, source, reading, Path{.up = nullptr, .name = name});
}

int stored_version(const TypeInfo& type, const json5::Value& source) {
    if (!source.is_object()) return 1;
    const auto* version = source.find("version");
    if (!version || !version->is_number() || !(version->number >= 1.0 && version->number <= 1e9) || version->number != std::floor(version->number))
        return 1;
    return type.find("version") ? 1 : static_cast<int>(version->number);
}

void migrate(const TypeInfo& type, json5::Value& members, const int from) {
    if (!members.is_object() || from >= type.version) return;
    if (type.migrate) {
        type.migrate(members, from);
    } else {
        for (const auto& step : type.steps) {
            if (step.from >= from && step.from < type.version) step.run(members);
        }
    }
    if (!members.is_object()) {
        members = json5::Value{};
        members.kind = json5::Kind::object;
    }
    take_member(members, "version");
    if (type.version > 1) members.members.insert(members.members.begin(), {"version", number(type.version, false)});
}

bool rename_member(json5::Value& members, const std::string_view old_name, const std::string_view name) {
    bool found = false;
    for (auto& [key, value] : members.members) {
        if (key != old_name) continue;
        key = name;
        found = true;
    }
    return found;
}

std::optional<json5::Value> take_member(json5::Value& members, const std::string_view name) {
    std::optional<json5::Value> out;
    std::erase_if(members.members, [&](auto& member) {
        if (member.first != name) return false;
        out = std::move(member.second); // the last of that name, as find() gives
        return true;
    });
    return out;
}

void set_member(json5::Value& members, const std::string_view name, json5::Value value) {
    for (auto& [key, held] : members.members) {
        if (key != name) continue;
        held = std::move(value);
        return;
    }
    members.members.emplace_back(std::string(name), std::move(value));
}

Place place_of(const TypeInfo& type, void* object, const std::string_view path) {
    Place place;
    const TypeInfo* structure = &type;
    const ValueType* at = nullptr;
    void* address = object;
    std::string walked;
    std::size_t from = 0;
    const auto fail = [&](std::string why) {
        Place failed;
        failed.error = std::move(why);
        return failed;
    };
    while (from <= path.size()) {
        const auto dot = path.find('.', from);
        const auto part = path.substr(from, dot == std::string_view::npos ? std::string_view::npos : dot - from);
        from = dot == std::string_view::npos ? path.size() + 1 : dot + 1;
        if (part.empty()) return fail("an empty name in \"" + std::string(path) + "\"");
        if (at && at->kind == Kind::list) {
            // A list's item by its number, from 1.
            std::size_t number = 0;
            for (const char c : part) {
                if (c < '0' || c > '9' || number > 100000) return fail(walked + " is a list: a number from 1 expected, \"" + std::string(part) + "\" given");
                number = number * 10 + static_cast<std::size_t>(c - '0');
            }
            if (number < 1) return fail(walked + " is a list: its items go from 1");
            if (address) {
                if (number > at->size(address)) return fail(walked + " has " + std::to_string(at->size(address)) + " items, " + std::to_string(number) + " asked for");
                address = at->item(address, number - 1);
            }
            at = at->element.get();
        } else {
            if (at && at->kind != Kind::structure) return fail(walked + " has no members");
            const auto* member = structure ? structure->find(part) : nullptr;
            if (!member) return fail((walked.empty() ? type.name : walked) + " has no member " + std::string(part));
            if (member->property) return fail(walked + (walked.empty() ? "" : ".") + std::string(part) + " is a property: not reached by a path");
            place.member = member;
            place.internal = place.internal || member->meta.internal;
            place.spawn = place.spawn || member->meta.spawn;
            if (address) address = member->address(address);
            at = &member->type;
        }
        if (at->kind == Kind::structure) structure = at->structure;
        if (!walked.empty()) walked += '.';
        walked += part;
    }
    place.type = at;
    place.address = address;
    return place;
}

json5::Value replicated_to_json5(const TypeInfo& type, const void* object, const bool whole, const std::function<bool(std::size_t)>& changed) {
    json5::Value out;
    out.kind = json5::Kind::object;
    for (std::size_t i = 0; i < type.members.size(); ++i) {
        const auto& member = type.members[i];
        if (!member.meta.replicated || !member.saved()) continue;
        if (!whole && (member.meta.initial || !changed || !changed(i))) continue;
        if (!member.property) {
            out.members.emplace_back(member.name, to_json5(member.type, member.address(object)));
        } else {
            const auto held = member.load(object);
            out.members.emplace_back(member.name, to_json5(member.type, held.get()));
        }
    }
    return out;
}

} // namespace openrts::reflect
