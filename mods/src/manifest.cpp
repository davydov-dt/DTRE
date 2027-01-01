// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/mods/manifest.hpp>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>

#include <openrts/core/virtual_path.hpp>
#include <openrts/ui/text.hpp>

namespace openrts::mods {

using ui::tr;
using ui::trf;

namespace {

struct PermissionName {
    Permission permission;
    const char* name;
    const char* label;
};

constexpr PermissionName permission_names[] = {
    {Permission::trains, "trains", "work the trains it has control rights on"},
    {Permission::cardata, "cardata", "change the cars' data: mass, brake forces, couplers, a locomotive's power"},
    {Permission::track, "track", "the dispatcher's work: switches, signals, routes"},
    {Permission::world, "world", "the world's objects, the weather"},
    {Permission::time, "time", "the time and the pause"},
    {Permission::players, "players", "messages and windows to players"},
    {Permission::files, "files", "files on the server"},
    {Permission::native, "native", "native modules (DLL): programs of its own with full access to this computer"},
};

// "1", "1.0", 1 → major, minor.
bool parse_api(const core::json5::Value& value, std::string& text, int& major, int& minor) {
    if (value.is_number()) {
        if (!(value.number >= 0.0) || value.number != std::floor(value.number) || value.number > 1000.0) return false;
        major = static_cast<int>(value.number);
        minor = 0;
        text = std::to_string(major) + ".0";
        return true;
    }
    if (!value.is_string()) return false;
    const std::string_view s = value.string;
    const auto dot = s.find('.');
    const auto first = s.substr(0, dot);
    const auto second = dot == std::string_view::npos ? std::string_view("0") : s.substr(dot + 1);
    const auto number = [](const std::string_view part, int& out) {
        if (part.empty() || part.size() > 4) return false;
        const auto [end, error] = std::from_chars(part.data(), part.data() + part.size(), out);
        return error == std::errc{} && end == part.data() + part.size();
    };
    if (!number(first, major) || !number(second, minor)) return false;
    text = std::to_string(major) + "." + std::to_string(minor);
    return true;
}

bool valid_version(const std::string_view version) {
    if (version.empty() || version.size() > 32) return false;
    bool digit = false;
    for (const char c : version) {
        if (c >= '0' && c <= '9') {
            digit = true;
        } else if (c == '.') {
            if (!digit) return false;
            digit = false;
        } else {
            return false;
        }
    }
    return digit;
}

std::string text_of(const core::json5::Value* value) {
    return value && value->is_string() ? value->string : std::string{};
}

} // namespace

const char* to_string(const Permission permission) noexcept {
    for (const auto& p : permission_names) {
        if (p.permission == permission) return p.name;
    }
    return "?";
}

std::optional<Permission> parse_permission(const std::string_view name) noexcept {
    for (const auto& p : permission_names) {
        if (name == p.name) return p.permission;
    }
    return std::nullopt;
}

const char* permission_label(const Permission permission) noexcept {
    for (const auto& p : permission_names) {
        if (p.permission == permission) return tr(p.label);
    }
    return "?";
}

bool Manifest::has(const Permission permission) const noexcept {
    return std::find(permissions.begin(), permissions.end(), permission) != permissions.end();
}

bool Manifest::has_native(const std::string_view module) const noexcept {
    return std::find(native.begin(), native.end(), module) != native.end();
}

bool Manifest::depends_on(const std::string_view other) const noexcept {
    return std::any_of(dependencies.begin(), dependencies.end(), [&](const auto& d) { return d.first == other; });
}

bool valid_mod_id(const std::string_view id) noexcept {
    if (id.empty() || id.size() > 64) return false;
    return std::all_of(id.begin(), id.end(), [](const char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_'; });
}

int compare_versions(std::string_view a, std::string_view b) noexcept {
    while (!a.empty() || !b.empty()) {
        const auto take = [](std::string_view& s) {
            const auto dot = s.find('.');
            const auto part = s.substr(0, dot);
            s = dot == std::string_view::npos ? std::string_view{} : s.substr(dot + 1);
            long long n = 0;
            std::from_chars(part.data(), part.data() + part.size(), n);
            return n;
        };
        const auto x = take(a), y = take(b);
        if (x != y) return x < y ? -1 : 1;
    }
    return 0;
}

std::string pascal_case(const std::string_view snake) {
    std::string out;
    out.reserve(snake.size());
    bool upper = true;
    for (const char c : snake) {
        if (c == '_') {
            upper = true;
            continue;
        }
        out.push_back(upper ? static_cast<char>(std::toupper(static_cast<unsigned char>(c))) : c);
        upper = false;
    }
    return out;
}

std::string snake_case(const std::string_view name) {
    std::string out;
    out.reserve(name.size() + 4);
    for (std::size_t i = 0; i < name.size(); ++i) {
        const char c = name[i];
        if (std::isupper(static_cast<unsigned char>(c))) {
            if (i > 0) out.push_back('_');
            out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
        } else {
            out.push_back(c);
        }
    }
    return out;
}

std::optional<Manifest> parse_manifest(const std::string_view text, std::string& error) {
    const auto parsed = core::json5::parse(text);
    if (!parsed.ok()) {
        error = trf("mod.json5: %s", parsed.error.c_str());
        return std::nullopt;
    }
    const auto& root = *parsed.value;
    if (!root.is_object()) {
        error = tr("mod.json5: an object { id: ..., name: ..., ... } expected");
        return std::nullopt;
    }
    Manifest m;
    m.id = text_of(root.find("id"));
    if (!valid_mod_id(m.id)) {
        error = trf("mod.json5: id \"%s\": letters a-z, digits and _ expected", m.id.c_str());
        return std::nullopt;
    }
    if (m.id == "native") {
        error = tr("mod.json5: id \"native\" is taken: require(\"@native/...\") loads native modules");
        return std::nullopt;
    }
    m.name = text_of(root.find("name"));
    if (m.name.empty()) m.name = m.id;
    m.version = text_of(root.find("version"));
    if (!valid_version(m.version)) {
        error = trf("mod.json5: version \"%s\": numbers with dots expected (\"1.0.0\")", m.version.c_str());
        return std::nullopt;
    }
    const auto* api = root.find("api");
    if (!api || !parse_api(*api, m.api, m.api_major, m.api_minor)) {
        error = tr("mod.json5: api, the version of the mods' API the mod was written for (\"1.0\"), expected");
        return std::nullopt;
    }
    m.description = text_of(root.find("description"));
    m.license = text_of(root.find("license"));
    if (const auto* dependencies = root.find("dependencies"); dependencies && !dependencies->is_null()) {
        if (!dependencies->is_object()) {
            error = tr("mod.json5: dependencies: { mod_id: \"lowest version\" } expected");
            return std::nullopt;
        }
        for (const auto& [id, version] : dependencies->members) {
            if (!valid_mod_id(id) || id == m.id) {
                error = trf("mod.json5: dependencies: \"%s\" is not another mod's id", id.c_str());
                return std::nullopt;
            }
            std::string lowest = version.is_string() ? version.string : std::string{};
            if (!lowest.empty() && !valid_version(lowest)) {
                error = trf("mod.json5: dependencies: %s: version \"%s\": numbers with dots expected", id.c_str(), lowest.c_str());
                return std::nullopt;
            }
            m.dependencies.emplace_back(id, std::move(lowest));
        }
    }
    if (const auto* permissions = root.find("permissions"); permissions && !permissions->is_null()) {
        if (!permissions->is_array()) {
            error = tr("mod.json5: permissions: a list [\"track\", ...] expected");
            return std::nullopt;
        }
        for (const auto& item : permissions->items) {
            const auto permission = item.is_string() ? parse_permission(item.string) : std::nullopt;
            if (!permission) {
                error = trf("mod.json5: permissions: \"%s\" is not one (trains, cardata, track, world, time, players, files, native)",
                            item.is_string() ? item.string.c_str() : "?");
                return std::nullopt;
            }
            if (!m.has(*permission)) m.permissions.push_back(*permission);
        }
    }
    if (const auto* native = root.find("native"); native && !native->is_null()) {
        if (!native->is_array()) {
            error = tr("mod.json5: native: a list of the native modules' names [\"mylib\", ...] expected");
            return std::nullopt;
        }
        for (const auto& item : native->items) {
            if (!item.is_string() || !valid_mod_id(item.string)) {
                error = trf("mod.json5: native: \"%s\" is not a native module's name (a-z, 0-9, _)", item.is_string() ? item.string.c_str() : "?");
                return std::nullopt;
            }
            if (!m.has_native(item.string)) m.native.push_back(item.string);
        }
        if (!m.native.empty() && !m.has(Permission::native)) {
            error = tr("mod.json5: native: a mod with native modules asks for the permission \"native\"");
            return std::nullopt;
        }
    }
    if (const auto* settings = root.find("settings"); settings && !settings->is_null()) {
        if (!settings->is_object()) {
            error = tr("mod.json5: settings: { name: { default: ..., label: \"...\" } } expected");
            return std::nullopt;
        }
        for (const auto& [name, spec] : settings->members) {
            const auto* value = spec.is_object() ? spec.find("default") : nullptr;
            if (!value || value->is_array() || value->is_object()) {
                error = trf("mod.json5: settings: %s: a default (a number, text or yes/no) expected", name.c_str());
                return std::nullopt;
            }
            Setting s{.name = name, .value = *value, .initial = *value, .label = text_of(spec.find("label"))};
            if (s.label.empty()) s.label = name;
            if (const auto* min = spec.find("min"); min && min->is_number()) s.min = min->number;
            if (const auto* max = spec.find("max"); max && max->is_number()) s.max = max->number;
            if (value->is_number() && ((s.min && value->number < *s.min) || (s.max && value->number > *s.max))) {
                error = trf("mod.json5: settings: %s: the default is out of its min and max", name.c_str());
                return std::nullopt;
            }
            m.settings.push_back(std::move(s));
        }
    }
    return m;
}

bool Setting::fits(const core::json5::Value& candidate) const noexcept {
    if (candidate.kind != initial.kind) return false;
    if (candidate.is_number()) {
        if (!std::isfinite(candidate.number)) return false;
        if ((min && candidate.number < *min) || (max && candidate.number > *max)) return false;
    }
    return true;
}

std::optional<core::json5::Value> Setting::parse(const std::string_view typed) const {
    const auto parsed = core::json5::parse(typed);
    if (parsed.ok() && fits(*parsed.value)) return *parsed.value;
    if (initial.is_boolean()) {
        // As value_text shows it, in either language, and as typed at a console.
        const auto word = core::fold_case(typed);
        const auto said = [&](std::initializer_list<std::string_view> words) {
            return std::any_of(words.begin(), words.end(), [&](std::string_view w) { return word == core::fold_case(w); });
        };
        core::json5::Value flag;
        flag.kind = core::json5::Kind::boolean;
        if (said({"yes", "on", "1", "да", "вкл", tr("yes")})) flag.boolean = true;
        else if (said({"no", "off", "0", "нет", "выкл", tr("no")})) flag.boolean = false;
        else return std::nullopt;
        return flag;
    }
    if (initial.is_string()) {
        core::json5::Value text;
        text.kind = core::json5::Kind::string;
        text.string = std::string(typed);
        return text;
    }
    return std::nullopt;
}

bool same_value(const core::json5::Value& a, const core::json5::Value& b) noexcept {
    if (a.kind != b.kind) return false;
    switch (a.kind) {
    case core::json5::Kind::boolean: return a.boolean == b.boolean;
    case core::json5::Kind::number: return a.number == b.number;
    case core::json5::Kind::string: return a.string == b.string;
    case core::json5::Kind::null: return true;
    default: return false;
    }
}

std::string value_text(const core::json5::Value& value) {
    switch (value.kind) {
    case core::json5::Kind::boolean: return value.boolean ? tr("yes") : tr("no");
    case core::json5::Kind::number: return core::json5::number(value.number);
    case core::json5::Kind::string: return core::json5::quote(value.string);
    default: return core::json5::write(value);
    }
}

std::string api_mismatch(const Manifest& manifest) {
    if (manifest.api_major == api_major) {
        if (manifest.api_minor <= api_minor) return {};
        return trf("the mod needs API %s, this openRTS has %s: update openRTS", manifest.api.c_str(), std::string(api_version).c_str());
    }
    if (manifest.api_major > api_major)
        return trf("the mod needs API %s, this openRTS has %s: update openRTS", manifest.api.c_str(), std::string(api_version).c_str());
    return trf("the mod was written for API %d, this openRTS runs API %d: the mod needs an update", manifest.api_major, api_major);
}

} // namespace openrts::mods
