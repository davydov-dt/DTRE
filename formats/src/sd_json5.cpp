#include <openrts/formats/sd_json5.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <utility>
#include <vector>

#include <openrts/core/json5.hpp>

namespace openrts::formats {
namespace {

using core::json5::Kind;
using core::json5::Value;

Value object() {
    Value v;
    v.kind = Kind::object;
    return v;
}
Value array() {
    Value v;
    v.kind = Kind::array;
    return v;
}
Value number(const double x, const bool single = false) {
    Value v;
    v.kind = Kind::number;
    v.number = x;
    v.single = single;
    return v;
}
Value f32(const float x) { return number(static_cast<double>(x), true); }
Value u32(const std::uint32_t x) { return number(static_cast<double>(x)); }
Value i32(const std::int32_t x) { return number(static_cast<double>(x)); }
Value boolean(const bool x) {
    Value v;
    v.kind = Kind::boolean;
    v.boolean = x;
    return v;
}
Value str(const std::string& x) {
    Value v;
    v.kind = Kind::string;
    v.string = x;
    return v;
}
void put(Value& o, std::string key, Value v) { o.members.emplace_back(std::move(key), std::move(v)); }

template <std::size_t N>
Value floats(const std::array<float, N>& a) {
    Value r = array();
    for (const float x : a) r.items.push_back(f32(x));
    return r;
}
Value float_list(const std::vector<float>& a) {
    Value r = array();
    for (const float x : a) r.items.push_back(f32(x));
    return r;
}
template <std::size_t N>
Value u32s(const std::array<std::uint32_t, N>& a) {
    Value r = array();
    for (const std::uint32_t x : a) r.items.push_back(u32(x));
    return r;
}
template <std::size_t N>
Value u16s(const std::array<std::uint16_t, N>& a) {
    Value r = array();
    for (const std::uint16_t x : a) r.items.push_back(u32(x));
    return r;
}
Value u32_list(const std::vector<std::uint32_t>& a) {
    Value r = array();
    for (const std::uint32_t x : a) r.items.push_back(u32(x));
    return r;
}
Value strings(const std::vector<std::string>& a) {
    Value r = array();
    for (const auto& x : a) r.items.push_back(str(x));
    return r;
}

std::string utf8_of_utf32(const std::u32string& text) {
    std::string out;
    for (const char32_t c : text) {
        const auto cp = static_cast<std::uint32_t>(c);
        if (cp <= 0x7F) out.push_back(static_cast<char>(cp));
        else if (cp <= 0x7FF) {
            out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else if (cp <= 0xFFFF) {
            out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    }
    return out;
}

std::u32string utf32_of_utf8(const std::string_view text) {
    std::u32string out;
    for (std::size_t i = 0; i < text.size();) {
        const auto byte = static_cast<unsigned char>(text[i]);
        std::uint32_t cp = 0xFFFD;
        std::size_t extra = 0;
        if (byte < 0x80) cp = byte;
        else if ((byte & 0xE0) == 0xC0) cp = byte & 0x1F, extra = 1;
        else if ((byte & 0xF0) == 0xE0) cp = byte & 0x0F, extra = 2;
        else if ((byte & 0xF8) == 0xF0) cp = byte & 0x07, extra = 3;
        else {
            out.push_back(0xFFFD);
            ++i;
            continue;
        }
        if (i + extra >= text.size()) {
            out.push_back(0xFFFD);
            break;
        }
        bool good = true;
        for (std::size_t k = 1; good && k <= extra; ++k) {
            const auto next = static_cast<unsigned char>(text[i + k]);
            if ((next & 0xC0) != 0x80) good = false;
            else cp = (cp << 6) | (next & 0x3F);
        }
        const std::uint32_t minimum = extra == 1 ? 0x80u : extra == 2 ? 0x800u : 0x10000u;
        good = good && (extra == 0 || cp >= minimum) && cp <= 0x10FFFF && !(cp >= 0xD800 && cp <= 0xDFFF);
        if (good) {
            out.push_back(static_cast<char32_t>(cp));
            i += extra + 1;
        } else {
            out.push_back(0xFFFD);
            ++i;
        }
    }
    return out;
}

std::string path_text(const std::filesystem::path& p) {
    const auto u8 = p.generic_u8string();
    return std::string(u8.begin(), u8.end());
}
std::filesystem::path path_of(const std::string& text) {
    return std::filesystem::path(std::u8string(text.begin(), text.end()));
}

// --- readers -----------------------------------------------------------------

const Value* member(const Value* o, const std::string_view key) { return o && o->is_object() ? o->find(key) : nullptr; }
double number_of(const Value* v, const double fallback) { return v && v->is_number() && !std::isnan(v->number) ? v->number : fallback; }
float float_of(const Value* v, const float fallback) { return v && v->is_number() ? static_cast<float>(v->number) : fallback; }
bool bool_of(const Value* v, const bool fallback) { return v && (v->is_boolean() || v->is_number()) ? (v->is_boolean() ? v->boolean : v->number != 0.0) : fallback; }
std::string string_of(const Value* v, std::string fallback = {}) { return v && v->is_string() ? v->string : std::move(fallback); }
std::uint32_t u32_of(const Value* v, const std::uint32_t fallback) {
    if (!v || !v->is_number() || std::isnan(v->number)) return fallback;
    return static_cast<std::uint32_t>(std::llround(std::clamp(v->number, 0.0, 4294967295.0)));
}
std::uint16_t u16_of(const Value* v, const std::uint16_t fallback) {
    if (!v || !v->is_number() || std::isnan(v->number)) return fallback;
    return static_cast<std::uint16_t>(std::llround(std::clamp(v->number, 0.0, 65535.0)));
}
std::int32_t i32_of(const Value* v, const std::int32_t fallback) {
    if (!v || !v->is_number() || std::isnan(v->number)) return fallback;
    return static_cast<std::int32_t>(std::llround(std::clamp(v->number, -2147483648.0, 2147483647.0)));
}
int int_of(const Value* v, const int fallback) { return i32_of(v, fallback); }

template <std::size_t N>
std::array<float, N> floats_of(const Value* v, std::array<float, N> fallback = {}) {
    if (!v || !v->is_array()) return fallback;
    for (std::size_t i = 0; i < N && i < v->items.size(); ++i) fallback[i] = float_of(&v->items[i], fallback[i]);
    return fallback;
}
std::vector<float> float_list_of(const Value* v) {
    std::vector<float> out;
    if (!v || !v->is_array()) return out;
    out.reserve(v->items.size());
    for (const auto& item : v->items) out.push_back(float_of(&item, 0.0f));
    return out;
}
template <std::size_t N>
std::array<std::uint32_t, N> u32s_of(const Value* v, std::array<std::uint32_t, N> fallback = {}) {
    if (!v || !v->is_array()) return fallback;
    for (std::size_t i = 0; i < N && i < v->items.size(); ++i) fallback[i] = u32_of(&v->items[i], fallback[i]);
    return fallback;
}
std::vector<std::uint32_t> u32_list_of(const Value* v) {
    std::vector<std::uint32_t> out;
    if (!v || !v->is_array()) return out;
    out.reserve(v->items.size());
    for (const auto& item : v->items) out.push_back(u32_of(&item, 0));
    return out;
}
template <std::size_t N>
std::array<std::uint16_t, N> u16s_of(const Value* v, std::array<std::uint16_t, N> fallback = {}) {
    if (!v || !v->is_array()) return fallback;
    for (std::size_t i = 0; i < N && i < v->items.size(); ++i) fallback[i] = u16_of(&v->items[i], fallback[i]);
    return fallback;
}
std::vector<std::string> strings_of(const Value* v) {
    std::vector<std::string> out;
    if (!v || !v->is_array()) return out;
    out.reserve(v->items.size());
    for (const auto& item : v->items) out.push_back(string_of(&item));
    return out;
}

// --- shape description ---------------------------------------------------------

Value enc_light(const ShapeLight& l) {
    Value o = object();
    put(o, "position", floats(l.position));
    put(o, "points_to", floats(l.points_to));
    put(o, "radius", floats(l.radius));
    put(o, "colour", u32(l.colour));
    put(o, "flags", str(l.flags));
    put(o, "distance", f32(l.distance));
    put(o, "attenuation", floats(l.attenuation));
    put(o, "spot_exponent", f32(l.spot_exponent));
    put(o, "source_radius", f32(l.source_radius));
    put(o, "auto_when_world_lit", f32(l.auto_when_world_lit));
    put(o, "light_fade", f32(l.light_fade));
    put(o, "array_count", u32(l.array_count));
    put(o, "array_step", floats(l.array_step));
    put(o, "candela", f32(l.candela));
    put(o, "lumens", f32(l.lumens));
    put(o, "kelvin", f32(l.kelvin));
    put(o, "projection", u32(l.projection));
    put(o, "compress_to_dxt", boolean(l.compress_to_dxt));
    put(o, "name", str(l.name));
    put(o, "shadow_priority", i32(l.shadow_priority));
    return o;
}
ShapeLight dec_light(const Value* o) {
    ShapeLight l;
    if (!o) return l;
    l.position = floats_of(member(o, "position"), l.position);
    l.points_to = floats_of(member(o, "points_to"), l.points_to);
    l.radius = floats_of(member(o, "radius"), l.radius);
    l.colour = u32_of(member(o, "colour"), l.colour);
    l.flags = string_of(member(o, "flags"), l.flags);
    l.distance = float_of(member(o, "distance"), l.distance);
    l.attenuation = floats_of(member(o, "attenuation"), l.attenuation);
    l.spot_exponent = float_of(member(o, "spot_exponent"), l.spot_exponent);
    l.source_radius = float_of(member(o, "source_radius"), l.source_radius);
    l.auto_when_world_lit = float_of(member(o, "auto_when_world_lit"), l.auto_when_world_lit);
    l.light_fade = float_of(member(o, "light_fade"), l.light_fade);
    l.array_count = u32_of(member(o, "array_count"), l.array_count);
    l.array_step = floats_of(member(o, "array_step"), l.array_step);
    l.candela = float_of(member(o, "candela"), l.candela);
    l.lumens = float_of(member(o, "lumens"), l.lumens);
    l.kelvin = float_of(member(o, "kelvin"), l.kelvin);
    l.projection = u32_of(member(o, "projection"), l.projection);
    l.compress_to_dxt = bool_of(member(o, "compress_to_dxt"), l.compress_to_dxt);
    l.name = string_of(member(o, "name"), l.name);
    l.shadow_priority = i32_of(member(o, "shadow_priority"), l.shadow_priority);
    return l;
}
Value enc_box(const WalkBox& b) {
    Value o = object();
    put(o, "rotation", floats(b.rotation));
    put(o, "translation", floats(b.translation));
    put(o, "low", floats(b.low));
    put(o, "high", floats(b.high));
    return o;
}
WalkBox dec_box(const Value* o) {
    WalkBox b;
    if (!o) return b;
    b.rotation = floats_of(member(o, "rotation"), b.rotation);
    b.translation = floats_of(member(o, "translation"), b.translation);
    b.low = floats_of(member(o, "low"), b.low);
    b.high = floats_of(member(o, "high"), b.high);
    return b;
}
Value enc_pickup_object(const PickupObject& p) {
    Value o = object();
    put(o, "types", u32s(p.types));
    put(o, "cargo", str(p.cargo));
    put(o, "capacity", floats(p.capacity));
    put(o, "speed", floats(p.speed));
    put(o, "length", f32(p.length));
    put(o, "area", floats(p.area));
    put(o, "has_area", boolean(p.has_area));
    Value pts = array();
    for (const auto& pt : p.points) pts.items.push_back(floats(pt));
    put(o, "points", std::move(pts));
    put(o, "animation", floats(p.animation));
    put(o, "crane_type", u32(p.crane_type));
    put(o, "crane_oriented", boolean(p.crane_oriented));
    return o;
}
PickupObject dec_pickup_object(const Value* o) {
    PickupObject p;
    if (!o) return p;
    p.types = u32s_of(member(o, "types"), p.types);
    p.cargo = string_of(member(o, "cargo"), p.cargo);
    p.capacity = floats_of(member(o, "capacity"), p.capacity);
    p.speed = floats_of(member(o, "speed"), p.speed);
    p.length = float_of(member(o, "length"), p.length);
    p.area = floats_of(member(o, "area"), p.area);
    p.has_area = bool_of(member(o, "has_area"), p.has_area);
    if (const auto* pts = member(o, "points"); pts && pts->is_array())
        for (const auto& pt : pts->items) p.points.push_back(floats_of<3>(&pt, {}));
    p.animation = floats_of(member(o, "animation"), p.animation);
    p.crane_type = u32_of(member(o, "crane_type"), p.crane_type);
    p.crane_oriented = bool_of(member(o, "crane_oriented"), p.crane_oriented);
    return p;
}
Value enc_cargo_box(const CargoBox& b) {
    Value o = object();
    put(o, "low", floats(b.low));
    put(o, "high", floats(b.high));
    return o;
}
CargoBox dec_cargo_box(const Value* o) {
    CargoBox b;
    if (!o) return b;
    b.low = floats_of(member(o, "low"), b.low);
    b.high = floats_of(member(o, "high"), b.high);
    return b;
}
Value enc_pickup(const PickupDescription& p) {
    Value o = object();
    put(o, "type", u32(p.type));
    put(o, "type_value", f32(p.type_value));
    put(o, "speed_min", f32(p.speed_min));
    put(o, "speed_max", f32(p.speed_max));
    put(o, "capacity", f32(p.capacity));
    put(o, "speed", f32(p.speed));
    put(o, "cargo", str(p.cargo));
    put(o, "length", f32(p.length));
    put(o, "margin", f32(p.margin));
    Value pts = array();
    for (const auto& pt : p.points) pts.items.push_back(floats(pt));
    put(o, "points", std::move(pts));
    if (p.area) put(o, "area", enc_cargo_box(*p.area));
    Value table = array();
    for (const auto& item : p.table) {
        Value e = object();
        put(e, "loading", u32(item.loading));
        put(e, "cargo", str(item.cargo));
        put(e, "object", str(item.object));
        put(e, "count", i32(item.count));
        put(e, "mass", f32(item.mass));
        table.items.push_back(std::move(e));
    }
    put(o, "table", std::move(table));
    put(o, "crane_type", i32(p.crane_type));
    put(o, "crane_oriented", i32(p.crane_oriented));
    if (p.crane_nodes) {
        Value c = object();
        put(c, "bridge", str(p.crane_nodes->bridge));
        put(c, "cabin", str(p.crane_nodes->cabin));
        put(c, "winch", str(p.crane_nodes->winch));
        put(c, "hook", str(p.crane_nodes->hook));
        put(c, "hook_height", f32(p.crane_nodes->hook_height));
        put(o, "crane_nodes", std::move(c));
    }
    put(o, "from_world", boolean(p.from_world));
    put(o, "total_speed", f32(p.total_speed));
    put(o, "point_speeds", float_list(p.point_speeds));
    return o;
}
PickupDescription dec_pickup(const Value* o) {
    PickupDescription p;
    if (!o) return p;
    p.type = static_cast<std::uint16_t>(u16_of(member(o, "type"), p.type));
    p.type_value = float_of(member(o, "type_value"), p.type_value);
    p.speed_min = float_of(member(o, "speed_min"), p.speed_min);
    p.speed_max = float_of(member(o, "speed_max"), p.speed_max);
    p.capacity = float_of(member(o, "capacity"), p.capacity);
    p.speed = float_of(member(o, "speed"), p.speed);
    p.cargo = string_of(member(o, "cargo"), p.cargo);
    p.length = float_of(member(o, "length"), p.length);
    p.margin = float_of(member(o, "margin"), p.margin);
    if (const auto* pts = member(o, "points"); pts && pts->is_array())
        for (const auto& pt : pts->items) p.points.push_back(floats_of<3>(&pt, {}));
    if (const auto* box = member(o, "area")) p.area = dec_cargo_box(box);
    if (const auto* table = member(o, "table"); table && table->is_array())
        for (const auto& e : table->items) {
            PickupDescription::Item item;
            item.loading = u32_of(member(&e, "loading"), item.loading);
            item.cargo = string_of(member(&e, "cargo"), item.cargo);
            item.object = string_of(member(&e, "object"), item.object);
            item.count = i32_of(member(&e, "count"), item.count);
            item.mass = float_of(member(&e, "mass"), item.mass);
            p.table.push_back(std::move(item));
        }
    p.crane_type = i32_of(member(o, "crane_type"), p.crane_type);
    p.crane_oriented = i32_of(member(o, "crane_oriented"), p.crane_oriented);
    if (const auto* c = member(o, "crane_nodes")) {
        PickupDescription::CraneNodes nodes;
        nodes.bridge = string_of(member(c, "bridge"), nodes.bridge);
        nodes.cabin = string_of(member(c, "cabin"), nodes.cabin);
        nodes.winch = string_of(member(c, "winch"), nodes.winch);
        nodes.hook = string_of(member(c, "hook"), nodes.hook);
        nodes.hook_height = float_of(member(c, "hook_height"), nodes.hook_height);
        p.crane_nodes = std::move(nodes);
    }
    p.from_world = bool_of(member(o, "from_world"), p.from_world);
    p.total_speed = float_of(member(o, "total_speed"), p.total_speed);
    p.point_speeds = float_list_of(member(o, "point_speeds"));
    return p;
}
Value enc_shape_description(const ShapeDescription& d) {
    Value o = object();
    put(o, "shape_file", str(path_text(d.shape_file)));
    put(o, "alternative_texture", u32(d.alternative_texture));
    put(o, "detail_level", i32(d.detail_level));
    put(o, "software_detail_level", i32(d.software_detail_level));
    put(o, "no_visual_obstruction", boolean(d.no_visual_obstruction));
    put(o, "check_details_visible", boolean(d.check_details_visible));
    put(o, "cover_terrain", u32(d.cover_terrain));
    put(o, "grass_height", f32(d.grass_height));
    put(o, "snow_height", f32(d.snow_height));
    put(o, "sub_object", boolean(d.sub_object));
    put(o, "snapable", boolean(d.snapable));
    put(o, "has_tunnel", boolean(d.has_tunnel));
    put(o, "tunnel", floats(d.tunnel));
    put(o, "has_sphere", boolean(d.has_sphere));
    put(o, "sphere", floats(d.sphere));
    Value lights = array();
    for (const auto& l : d.lights) lights.items.push_back(enc_light(l));
    put(o, "lights", std::move(lights));
    Value boxes = array();
    for (const auto& b : d.boxes) boxes.items.push_back(enc_box(b));
    put(o, "boxes", std::move(boxes));
    if (d.pickup_object) put(o, "pickup_object", enc_pickup_object(*d.pickup_object));
    if (d.pickup) put(o, "pickup", enc_pickup(*d.pickup));
    put(o, "dyntrack_length", f32(d.dyntrack_length));
    put(o, "dyntrack_subdivision", f32(d.dyntrack_subdivision));
    return o;
}
ShapeDescription dec_shape_description(const Value* o) {
    ShapeDescription d;
    if (!o) return d;
    d.shape_file = path_of(string_of(member(o, "shape_file")));
    d.alternative_texture = u32_of(member(o, "alternative_texture"), d.alternative_texture);
    d.detail_level = i32_of(member(o, "detail_level"), d.detail_level);
    d.software_detail_level = i32_of(member(o, "software_detail_level"), d.software_detail_level);
    d.no_visual_obstruction = bool_of(member(o, "no_visual_obstruction"), d.no_visual_obstruction);
    d.check_details_visible = bool_of(member(o, "check_details_visible"), d.check_details_visible);
    d.cover_terrain = u32_of(member(o, "cover_terrain"), d.cover_terrain);
    d.grass_height = float_of(member(o, "grass_height"), d.grass_height);
    d.snow_height = float_of(member(o, "snow_height"), d.snow_height);
    d.sub_object = bool_of(member(o, "sub_object"), d.sub_object);
    d.snapable = bool_of(member(o, "snapable"), d.snapable);
    d.has_tunnel = bool_of(member(o, "has_tunnel"), d.has_tunnel);
    d.tunnel = floats_of(member(o, "tunnel"), d.tunnel);
    d.has_sphere = bool_of(member(o, "has_sphere"), d.has_sphere);
    d.sphere = floats_of(member(o, "sphere"), d.sphere);
    if (const auto* lights = member(o, "lights"); lights && lights->is_array())
        for (const auto& l : lights->items) d.lights.push_back(dec_light(&l));
    if (const auto* boxes = member(o, "boxes"); boxes && boxes->is_array())
        for (const auto& b : boxes->items) d.boxes.push_back(dec_box(&b));
    if (const auto* p = member(o, "pickup_object")) d.pickup_object = dec_pickup_object(p);
    if (const auto* p = member(o, "pickup")) d.pickup = dec_pickup(p);
    d.dyntrack_length = float_of(member(o, "dyntrack_length"), d.dyntrack_length);
    d.dyntrack_subdivision = float_of(member(o, "dyntrack_subdivision"), d.dyntrack_subdivision);
    return d;
}

// --- cab description -----------------------------------------------------------

Value enc_plane(const CabPlane& p) {
    Value o = object();
    put(o, "name", str(p.name));
    put(o, "a", floats(p.a));
    put(o, "b", floats(p.b));
    return o;
}
CabPlane dec_plane(const Value* o) {
    CabPlane p;
    if (!o) return p;
    p.name = string_of(member(o, "name"), p.name);
    p.a = floats_of(member(o, "a"), p.a);
    p.b = floats_of(member(o, "b"), p.b);
    return p;
}
Value enc_trajectory(const std::vector<TrajectoryPoint>& pts) {
    Value r = array();
    for (const auto& p : pts) {
        Value o = object();
        put(o, "at", floats(p.at));
        put(o, "kind", i32(p.kind));
        r.items.push_back(std::move(o));
    }
    return r;
}
std::vector<TrajectoryPoint> dec_trajectory(const Value* v) {
    std::vector<TrajectoryPoint> out;
    if (!v || !v->is_array()) return out;
    for (const auto& item : v->items) {
        TrajectoryPoint p;
        p.at = floats_of(member(&item, "at"), p.at);
        p.kind = i32_of(member(&item, "kind"), p.kind);
        out.push_back(p);
    }
    return out;
}
Value enc_cab_animation(const CabAnimation& a) {
    Value o = object();
    put(o, "name", str(a.name));
    put(o, "anim_time", f32(a.anim_time));
    put(o, "key_frames", u32(a.key_frames));
    put(o, "flags", str(a.flags));
    put(o, "nodes", strings(a.nodes));
    put(o, "has_speed", boolean(a.has_speed));
    put(o, "speed", floats(a.speed));
    return o;
}
CabAnimation dec_cab_animation(const Value* o) {
    CabAnimation a;
    if (!o) return a;
    a.name = string_of(member(o, "name"), a.name);
    a.anim_time = float_of(member(o, "anim_time"), a.anim_time);
    a.key_frames = u32_of(member(o, "key_frames"), a.key_frames);
    a.flags = string_of(member(o, "flags"), a.flags);
    a.nodes = strings_of(member(o, "nodes"));
    a.has_speed = bool_of(member(o, "has_speed"), a.has_speed);
    a.speed = floats_of(member(o, "speed"), a.speed);
    return a;
}
Value enc_cab_switch(const CabSwitch& s) {
    Value o = object();
    put(o, "id", u32(s.id));
    put(o, "name", str(s.name));
    put(o, "hint", str(s.hint));
    put(o, "state_hints", strings(s.state_hints));
    put(o, "position", floats(s.position));
    put(o, "radius", f32(s.radius));
    put(o, "num_states", u32(s.num_states));
    put(o, "initial_state", u32(s.initial_state));
    put(o, "fixed_state", u32(s.fixed_state));
    put(o, "flags", u32(s.flags));
    put(o, "keys", strings(s.keys));
    put(o, "anim_time", f32(s.anim_time));
    put(o, "precision", floats(s.precision));
    put(o, "parent", i32(s.parent));
    put(o, "toggle_lights", u32_list(s.toggle_lights));
    put(o, "toggle_animations", u32_list(s.toggle_animations));
    put(o, "unlock_doors", u32_list(s.unlock_doors));
    put(o, "triggers", u16s(s.triggers));
    put(o, "hide_nodes", strings(s.hide_nodes));
    put(o, "show_nodes", strings(s.show_nodes));
    return o;
}
CabSwitch dec_cab_switch(const Value* o) {
    CabSwitch s;
    if (!o) return s;
    s.id = u32_of(member(o, "id"), s.id);
    s.name = string_of(member(o, "name"), s.name);
    s.hint = string_of(member(o, "hint"), s.hint);
    s.state_hints = strings_of(member(o, "state_hints"));
    s.position = floats_of(member(o, "position"), s.position);
    s.radius = float_of(member(o, "radius"), s.radius);
    s.num_states = u32_of(member(o, "num_states"), s.num_states);
    s.initial_state = u32_of(member(o, "initial_state"), s.initial_state);
    s.fixed_state = u32_of(member(o, "fixed_state"), s.fixed_state);
    s.flags = u32_of(member(o, "flags"), s.flags);
    s.keys = strings_of(member(o, "keys"));
    s.anim_time = float_of(member(o, "anim_time"), s.anim_time);
    s.precision = floats_of(member(o, "precision"), s.precision);
    s.parent = i32_of(member(o, "parent"), s.parent);
    s.toggle_lights = u32_list_of(member(o, "toggle_lights"));
    s.toggle_animations = u32_list_of(member(o, "toggle_animations"));
    s.unlock_doors = u32_list_of(member(o, "unlock_doors"));
    s.triggers = u16s_of(member(o, "triggers"), s.triggers);
    s.hide_nodes = strings_of(member(o, "hide_nodes"));
    s.show_nodes = strings_of(member(o, "show_nodes"));
    return s;
}
Value enc_animation_node(const CabAnimationNode& a) {
    Value o = object();
    put(o, "name", str(a.name));
    Value shortcuts = array();
    for (const auto& track : a.shortcuts) {
        Value t = array();
        for (const std::uint16_t frame : track) t.items.push_back(u32(frame));
        shortcuts.items.push_back(std::move(t));
    }
    put(o, "shortcuts", std::move(shortcuts));
    return o;
}
CabAnimationNode dec_animation_node(const Value* o) {
    CabAnimationNode a;
    if (!o) return a;
    a.name = string_of(member(o, "name"), a.name);
    if (const auto* shortcuts = member(o, "shortcuts"); shortcuts && shortcuts->is_array())
        for (const auto& track : shortcuts->items) {
            std::vector<std::uint16_t> frames;
            if (track.is_array())
                for (const auto& frame : track.items) frames.push_back(static_cast<std::uint16_t>(u16_of(&frame, 0)));
            a.shortcuts.push_back(std::move(frames));
        }
    return a;
}
Value enc_screen_frame(const ScreenFrame& f) {
    Value o = object();
    put(o, "has", u32(f.has));
    put(o, "texture", u32(f.texture));
    put(o, "area", floats(f.area));
    put(o, "uv", floats(f.uv));
    put(o, "activation", floats(f.activation));
    return o;
}
ScreenFrame dec_screen_frame(const Value* o) {
    ScreenFrame f;
    if (!o) return f;
    f.has = u32_of(member(o, "has"), f.has);
    f.texture = u32_of(member(o, "texture"), f.texture);
    f.area = floats_of(member(o, "area"), f.area);
    f.uv = floats_of(member(o, "uv"), f.uv);
    f.activation = floats_of(member(o, "activation"), f.activation);
    return f;
}
Value enc_screen_object(const ScreenObject& s) {
    Value o = object();
    put(o, "type", u32(static_cast<std::uint32_t>(s.type)));
    put(o, "sub_id", i32(s.sub_id));
    put(o, "id", i32(s.id));
    put(o, "hint", str(s.hint));
    put(o, "flags", u32(s.flags));
    put(o, "area", floats(s.area));
    put(o, "uv", floats(s.uv));
    put(o, "activation", floats(s.activation));
    put(o, "textures", strings(s.textures));
    put(o, "shader", u32(s.shader));
    put(o, "initial_state", i32(s.initial_state));
    put(o, "anim_flags", u32(s.anim_flags));
    put(o, "anim_time", f32(s.anim_time));
    put(o, "fade", f32(s.fade));
    put(o, "blink", f32(s.blink));
    put(o, "colour", u32(s.colour));
    put(o, "parent", i32(s.parent));
    put(o, "center", floats(s.center));
    put(o, "range", floats(s.range));
    put(o, "bar_style", u32(s.bar_style));
    put(o, "link", i32(s.link));
    put(o, "char_width", floats(s.char_width));
    put(o, "char_height", floats(s.char_height));
    put(o, "char_spacing", floats(s.char_spacing));
    put(o, "line_spacing", floats(s.line_spacing));
    put(o, "h_align", u32(s.h_align));
    put(o, "v_align", u32(s.v_align));
    put(o, "chars_per_row", u32(s.chars_per_row));
    put(o, "alphabet", str(utf8_of_utf32(s.alphabet)));
    put(o, "max_length", u32(s.max_length));
    put(o, "grid_rows", u32s(s.grid_rows));
    put(o, "grid_columns", u32s(s.grid_columns));
    put(o, "sector_shape", u32(s.sector_shape));
    put(o, "sector_fill", u32(s.sector_fill));
    put(o, "sector_granularity", f32(s.sector_granularity));
    Value frames = array();
    for (const auto& f : s.frames) frames.items.push_back(enc_screen_frame(f));
    put(o, "frames", std::move(frames));
    put(o, "anim_time_scale", float_list(s.anim_time_scale));
    put(o, "copy_screen", i32(s.copy_screen));
    put(o, "copy_subobject", i32(s.copy_subobject));
    return o;
}
ScreenObject dec_screen_object(const Value* o) {
    ScreenObject s;
    if (!o) return s;
    s.type = static_cast<ScreenObjectType>(std::clamp<int>(int_of(member(o, "type"), static_cast<int>(s.type)), 0, 6));
    s.sub_id = i32_of(member(o, "sub_id"), s.sub_id);
    s.id = i32_of(member(o, "id"), s.id);
    s.hint = string_of(member(o, "hint"), s.hint);
    s.flags = u32_of(member(o, "flags"), s.flags);
    s.area = floats_of(member(o, "area"), s.area);
    s.uv = floats_of(member(o, "uv"), s.uv);
    s.activation = floats_of(member(o, "activation"), s.activation);
    s.textures = strings_of(member(o, "textures"));
    s.shader = u32_of(member(o, "shader"), s.shader);
    s.initial_state = i32_of(member(o, "initial_state"), s.initial_state);
    s.anim_flags = u32_of(member(o, "anim_flags"), s.anim_flags);
    s.anim_time = float_of(member(o, "anim_time"), s.anim_time);
    s.fade = float_of(member(o, "fade"), s.fade);
    s.blink = float_of(member(o, "blink"), s.blink);
    s.colour = u32_of(member(o, "colour"), s.colour);
    s.parent = i32_of(member(o, "parent"), s.parent);
    s.center = floats_of(member(o, "center"), s.center);
    s.range = floats_of(member(o, "range"), s.range);
    s.bar_style = u32_of(member(o, "bar_style"), s.bar_style);
    s.link = i32_of(member(o, "link"), s.link);
    s.char_width = floats_of(member(o, "char_width"), s.char_width);
    s.char_height = floats_of(member(o, "char_height"), s.char_height);
    s.char_spacing = floats_of(member(o, "char_spacing"), s.char_spacing);
    s.line_spacing = floats_of(member(o, "line_spacing"), s.line_spacing);
    s.h_align = u16_of(member(o, "h_align"), s.h_align);
    s.v_align = u16_of(member(o, "v_align"), s.v_align);
    s.chars_per_row = u16_of(member(o, "chars_per_row"), s.chars_per_row);
    s.alphabet = utf32_of_utf8(string_of(member(o, "alphabet")));
    s.max_length = u16_of(member(o, "max_length"), s.max_length);
    s.grid_rows = u32s_of(member(o, "grid_rows"), s.grid_rows);
    s.grid_columns = u32s_of(member(o, "grid_columns"), s.grid_columns);
    s.sector_shape = u32_of(member(o, "sector_shape"), s.sector_shape);
    s.sector_fill = u32_of(member(o, "sector_fill"), s.sector_fill);
    s.sector_granularity = float_of(member(o, "sector_granularity"), s.sector_granularity);
    if (const auto* frames = member(o, "frames"); frames && frames->is_array())
        for (const auto& f : frames->items) s.frames.push_back(dec_screen_frame(&f));
    s.anim_time_scale = float_list_of(member(o, "anim_time_scale"));
    s.copy_screen = i32_of(member(o, "copy_screen"), s.copy_screen);
    s.copy_subobject = i32_of(member(o, "copy_subobject"), s.copy_subobject);
    return s;
}
Value enc_cab_screen(const CabScreen& s) {
    Value o = object();
    put(o, "present", boolean(s.present));
    put(o, "top_left", floats(s.top_left));
    put(o, "top_right", floats(s.top_right));
    put(o, "bottom_right", floats(s.bottom_right));
    put(o, "reference_screen", i32(s.reference_screen));
    Value objects = array();
    for (const auto& obj : s.objects) objects.items.push_back(enc_screen_object(obj));
    put(o, "objects", std::move(objects));
    Value copies = array();
    for (const auto& c : s.copies) {
        Value e = object();
        put(e, "screen", i32(c.screen));
        put(e, "start", u32(c.start));
        put(e, "count", u32(c.count));
        put(e, "insert_before", i32(c.insert_before));
        put(e, "increment_id", u32(c.increment_id));
        copies.items.push_back(std::move(e));
    }
    put(o, "copies", std::move(copies));
    return o;
}
CabScreen dec_cab_screen(const Value* o) {
    CabScreen s;
    if (!o) return s;
    s.present = bool_of(member(o, "present"), s.present);
    s.top_left = floats_of(member(o, "top_left"), s.top_left);
    s.top_right = floats_of(member(o, "top_right"), s.top_right);
    s.bottom_right = floats_of(member(o, "bottom_right"), s.bottom_right);
    s.reference_screen = i32_of(member(o, "reference_screen"), s.reference_screen);
    if (const auto* objects = member(o, "objects"); objects && objects->is_array())
        for (const auto& obj : objects->items) s.objects.push_back(dec_screen_object(&obj));
    if (const auto* copies = member(o, "copies"); copies && copies->is_array())
        for (const auto& e : copies->items) {
            CabScreen::Copy c;
            c.screen = i32_of(member(&e, "screen"), c.screen);
            c.start = u32_of(member(&e, "start"), c.start);
            c.count = u32_of(member(&e, "count"), c.count);
            c.insert_before = i32_of(member(&e, "insert_before"), c.insert_before);
            c.increment_id = u32_of(member(&e, "increment_id"), c.increment_id);
            s.copies.push_back(c);
        }
    return s;
}
Value enc_cab_display(const CabDisplay& d) {
    Value o = object();
    put(o, "id", u32(d.id));
    put(o, "name", str(d.name));
    put(o, "hint", str(d.hint));
    put(o, "position", floats(d.position));
    put(o, "radius", f32(d.radius));
    put(o, "type", u32(static_cast<std::uint32_t>(d.type)));
    put(o, "flags", u32(d.flags));
    put(o, "range", floats(d.range));
    put(o, "granularity", f32(d.granularity));
    put(o, "initial_state", u32(d.initial_state));
    put(o, "anim_speed", f32(d.anim_speed));
    put(o, "screen_subobjects", u32(d.screen_subobjects));
    put(o, "screen", enc_cab_screen(d.screen));
    put(o, "fade", f32(d.fade));
    put(o, "blink", f32(d.blink));
    put(o, "state_nodes", strings(d.state_nodes));
    return o;
}
CabDisplay dec_cab_display(const Value* o) {
    CabDisplay d;
    if (!o) return d;
    d.id = u32_of(member(o, "id"), d.id);
    d.name = string_of(member(o, "name"), d.name);
    d.hint = string_of(member(o, "hint"), d.hint);
    d.position = floats_of(member(o, "position"), d.position);
    d.radius = float_of(member(o, "radius"), d.radius);
    d.type = static_cast<CabDisplayType>(std::clamp<int>(int_of(member(o, "type"), static_cast<int>(d.type)), 0, 3));
    d.flags = u32_of(member(o, "flags"), d.flags);
    d.range = floats_of(member(o, "range"), d.range);
    d.granularity = float_of(member(o, "granularity"), d.granularity);
    d.initial_state = u32_of(member(o, "initial_state"), d.initial_state);
    d.anim_speed = float_of(member(o, "anim_speed"), d.anim_speed);
    d.screen_subobjects = u32_of(member(o, "screen_subobjects"), d.screen_subobjects);
    d.screen = dec_cab_screen(member(o, "screen"));
    d.fade = float_of(member(o, "fade"), d.fade);
    d.blink = float_of(member(o, "blink"), d.blink);
    d.state_nodes = strings_of(member(o, "state_nodes"));
    return d;
}
Value enc_cab_light(const CabLight& l) {
    Value o = object();
    put(o, "name", str(l.name));
    put(o, "position", floats(l.position));
    put(o, "points_to", floats(l.points_to));
    put(o, "radius", floats(l.radius));
    put(o, "spot_exponent", f32(l.spot_exponent));
    put(o, "colour", u32(l.colour));
    put(o, "fade", floats(l.fade));
    put(o, "flags", str(l.flags));
    put(o, "global_id", u32(l.global_id));
    put(o, "source_radius", f32(l.source_radius));
    put(o, "attenuation", floats(l.attenuation));
    put(o, "auto_when_world_lit", f32(l.auto_when_world_lit));
    put(o, "projection", u32(l.projection));
    put(o, "compress_to_dxt", boolean(l.compress_to_dxt));
    return o;
}
CabLight dec_cab_light(const Value* o) {
    CabLight l;
    if (!o) return l;
    l.name = string_of(member(o, "name"), l.name);
    l.position = floats_of(member(o, "position"), l.position);
    l.points_to = floats_of(member(o, "points_to"), l.points_to);
    l.radius = floats_of(member(o, "radius"), l.radius);
    l.spot_exponent = float_of(member(o, "spot_exponent"), l.spot_exponent);
    l.colour = u32_of(member(o, "colour"), l.colour);
    l.fade = floats_of(member(o, "fade"), l.fade);
    l.flags = string_of(member(o, "flags"), l.flags);
    l.global_id = u32_of(member(o, "global_id"), l.global_id);
    l.source_radius = float_of(member(o, "source_radius"), l.source_radius);
    l.attenuation = floats_of(member(o, "attenuation"), l.attenuation);
    l.auto_when_world_lit = float_of(member(o, "auto_when_world_lit"), l.auto_when_world_lit);
    l.projection = u32_of(member(o, "projection"), l.projection);
    l.compress_to_dxt = bool_of(member(o, "compress_to_dxt"), l.compress_to_dxt);
    return l;
}
Value enc_texture_change(const CabTextureChange& c) {
    Value o = object();
    put(o, "texture", u32(c.texture));
    put(o, "file", str(c.file));
    put(o, "values", u32s(c.values));
    return o;
}
CabTextureChange dec_texture_change(const Value* o) {
    CabTextureChange c;
    if (!o) return c;
    c.texture = u32_of(member(o, "texture"), c.texture);
    c.file = string_of(member(o, "file"), c.file);
    c.values = u32s_of(member(o, "values"), c.values);
    return c;
}
Value enc_signalization(const CabSignalization& s) {
    Value o = object();
    put(o, "present", boolean(s.present));
    put(o, "block_check_ahead", u32(s.block_check_ahead));
    put(o, "lights", strings(s.lights));
    Value aspects = array();
    for (const auto& a : s.aspects) aspects.items.push_back(u32_list(a));
    put(o, "aspects", std::move(aspects));
    put(o, "scripted", boolean(s.scripted));
    return o;
}
CabSignalization dec_signalization(const Value* o) {
    CabSignalization s;
    if (!o) return s;
    s.present = bool_of(member(o, "present"), s.present);
    s.block_check_ahead = u32_of(member(o, "block_check_ahead"), s.block_check_ahead);
    s.lights = strings_of(member(o, "lights"));
    if (const auto* aspects = member(o, "aspects"); aspects && aspects->is_array())
        for (const auto& a : aspects->items) s.aspects.push_back(u32_list_of(&a));
    s.scripted = bool_of(member(o, "scripted"), s.scripted);
    return s;
}
Value enc_chair(const CabChair& c) {
    Value o = object();
    put(o, "position", floats(c.position));
    put(o, "seated", floats(c.seated));
    put(o, "standing", floats(c.standing));
    put(o, "window", floats(c.window));
    put(o, "start_direction", floats(c.start_direction));
    put(o, "radius", f32(c.radius));
    put(o, "name", str(c.name));
    put(o, "head_out_window", str(c.head_out_window));
    return o;
}
CabChair dec_chair(const Value* o) {
    CabChair c;
    if (!o) return c;
    c.position = floats_of(member(o, "position"), c.position);
    c.seated = floats_of(member(o, "seated"), c.seated);
    c.standing = floats_of(member(o, "standing"), c.standing);
    c.window = floats_of(member(o, "window"), c.window);
    c.start_direction = floats_of(member(o, "start_direction"), c.start_direction);
    c.radius = float_of(member(o, "radius"), c.radius);
    c.name = string_of(member(o, "name"), c.name);
    c.head_out_window = string_of(member(o, "head_out_window"), c.head_out_window);
    return c;
}
Value enc_seat(const CabSeat& s) {
    Value o = object();
    put(o, "position", floats(s.position));
    put(o, "aisle", floats(s.aisle));
    put(o, "seated", floats(s.seated));
    put(o, "radius", f32(s.radius));
    put(o, "area", floats(s.area));
    put(o, "head_out_window", str(s.head_out_window));
    return o;
}
CabSeat dec_seat(const Value* o) {
    CabSeat s;
    if (!o) return s;
    s.position = floats_of(member(o, "position"), s.position);
    s.aisle = floats_of(member(o, "aisle"), s.aisle);
    s.seated = floats_of(member(o, "seated"), s.seated);
    s.radius = float_of(member(o, "radius"), s.radius);
    s.area = floats_of(member(o, "area"), s.area);
    s.head_out_window = string_of(member(o, "head_out_window"), s.head_out_window);
    return s;
}
Value enc_area(const CabArea& a) {
    Value o = object();
    put(o, "name", str(a.name));
    put(o, "x1", f32(a.x1));
    put(o, "z1", f32(a.z1));
    put(o, "x2", f32(a.x2));
    put(o, "z2", f32(a.z2));
    put(o, "nodes", strings(a.nodes));
    return o;
}
CabArea dec_area(const Value* o) {
    CabArea a;
    if (!o) return a;
    a.name = string_of(member(o, "name"), a.name);
    a.x1 = float_of(member(o, "x1"), a.x1);
    a.z1 = float_of(member(o, "z1"), a.z1);
    a.x2 = float_of(member(o, "x2"), a.x2);
    a.z2 = float_of(member(o, "z2"), a.z2);
    a.nodes = strings_of(member(o, "nodes"));
    return a;
}
Value enc_cab_door(const CabDoor& d) {
    Value o = object();
    put(o, "name", str(d.name));
    put(o, "from", str(d.from));
    put(o, "to", str(d.to));
    put(o, "position", floats(d.position));
    put(o, "radius", f32(d.radius));
    put(o, "plane", enc_plane(d.plane));
    put(o, "trajectory", enc_trajectory(d.trajectory));
    put(o, "anim_time", f32(d.anim_time));
    put(o, "has_position", boolean(d.has_position));
    put(o, "global_id", u32(d.global_id));
    put(o, "can_be_opened", boolean(d.can_be_opened));
    put(o, "opened", boolean(d.opened));
    put(o, "parent", i32(d.parent));
    put(o, "sound_closed", f32(d.sound_closed));
    put(o, "sound_open", f32(d.sound_open));
    put(o, "sms_triggers", u16s(d.sms_triggers));
    return o;
}
CabDoor dec_cab_door(const Value* o) {
    CabDoor d;
    if (!o) return d;
    d.name = string_of(member(o, "name"), d.name);
    d.from = string_of(member(o, "from"), d.from);
    d.to = string_of(member(o, "to"), d.to);
    d.position = floats_of(member(o, "position"), d.position);
    d.radius = float_of(member(o, "radius"), d.radius);
    d.plane = dec_plane(member(o, "plane"));
    d.trajectory = dec_trajectory(member(o, "trajectory"));
    d.anim_time = float_of(member(o, "anim_time"), d.anim_time);
    d.has_position = bool_of(member(o, "has_position"), d.has_position);
    d.global_id = u32_of(member(o, "global_id"), d.global_id);
    d.can_be_opened = bool_of(member(o, "can_be_opened"), d.can_be_opened);
    d.opened = bool_of(member(o, "opened"), d.opened);
    d.parent = i32_of(member(o, "parent"), d.parent);
    d.sound_closed = float_of(member(o, "sound_closed"), d.sound_closed);
    d.sound_open = float_of(member(o, "sound_open"), d.sound_open);
    d.sms_triggers = u16s_of(member(o, "sms_triggers"), d.sms_triggers);
    return d;
}
Value enc_cab_window(const CabWindow& w) {
    Value o = object();
    put(o, "name", str(w.name));
    put(o, "can_open", boolean(w.can_open));
    put(o, "opened", boolean(w.opened));
    put(o, "head_out", floats(w.head_out));
    put(o, "position", floats(w.position));
    put(o, "has_position", boolean(w.has_position));
    put(o, "radius", f32(w.radius));
    put(o, "anim_time", f32(w.anim_time));
    put(o, "sound_closed", f32(w.sound_closed));
    put(o, "sound_open", f32(w.sound_open));
    put(o, "sms_triggers", u16s(w.sms_triggers));
    put(o, "parent", i32(w.parent));
    return o;
}
CabWindow dec_cab_window(const Value* o) {
    CabWindow w;
    if (!o) return w;
    w.name = string_of(member(o, "name"), w.name);
    w.can_open = bool_of(member(o, "can_open"), w.can_open);
    w.opened = bool_of(member(o, "opened"), w.opened);
    w.head_out = floats_of(member(o, "head_out"), w.head_out);
    w.position = floats_of(member(o, "position"), w.position);
    w.has_position = bool_of(member(o, "has_position"), w.has_position);
    w.radius = float_of(member(o, "radius"), w.radius);
    w.anim_time = float_of(member(o, "anim_time"), w.anim_time);
    w.sound_closed = float_of(member(o, "sound_closed"), w.sound_closed);
    w.sound_open = float_of(member(o, "sound_open"), w.sound_open);
    w.sms_triggers = u16s_of(member(o, "sms_triggers"), w.sms_triggers);
    w.parent = i32_of(member(o, "parent"), w.parent);
    return w;
}
Value enc_closeup_background(const CabCloseUpBackground& b) {
    Value o = object();
    put(o, "texture", str(b.texture));
    put(o, "uv", floats(b.uv));
    return o;
}
CabCloseUpBackground dec_closeup_background(const Value* o) {
    CabCloseUpBackground b;
    if (!o) return b;
    b.texture = string_of(member(o, "texture"), b.texture);
    b.uv = floats_of(member(o, "uv"), b.uv);
    return b;
}
Value enc_closeup_scene(const CabCloseUpScene& s) {
    Value o = object();
    put(o, "name", str(s.name));
    put(o, "hint", str(s.hint));
    put(o, "position", floats(s.position));
    put(o, "radius", f32(s.radius));
    put(o, "colour", u32(s.colour));
    put(o, "has_colour", boolean(s.has_colour));
    put(o, "shader", u32(s.shader));
    put(o, "to_left", i32(s.to_left));
    put(o, "to_right", i32(s.to_right));
    put(o, "to_top", i32(s.to_top));
    put(o, "to_bottom", i32(s.to_bottom));
    put(o, "camera_position", floats(s.camera_position));
    put(o, "camera_direction", floats(s.camera_direction));
    put(o, "camera_fov", f32(s.camera_fov));
    put(o, "cabin_visible", boolean(s.cabin_visible));
    put(o, "reference_closeup", i32(s.reference_closeup));
    Value backgrounds = array();
    for (const auto& b : s.backgrounds) backgrounds.items.push_back(enc_closeup_background(b));
    put(o, "backgrounds", std::move(backgrounds));
    Value objects = array();
    for (const auto& obj : s.objects) objects.items.push_back(enc_screen_object(obj));
    put(o, "objects", std::move(objects));
    put(o, "subobject_count", u32(s.subobject_count));
    return o;
}
CabCloseUpScene dec_closeup_scene(const Value* o) {
    CabCloseUpScene s;
    if (!o) return s;
    s.name = string_of(member(o, "name"), s.name);
    s.hint = string_of(member(o, "hint"), s.hint);
    s.position = floats_of(member(o, "position"), s.position);
    s.radius = float_of(member(o, "radius"), s.radius);
    s.colour = u32_of(member(o, "colour"), s.colour);
    s.has_colour = bool_of(member(o, "has_colour"), s.has_colour);
    s.shader = u32_of(member(o, "shader"), s.shader);
    s.to_left = i32_of(member(o, "to_left"), s.to_left);
    s.to_right = i32_of(member(o, "to_right"), s.to_right);
    s.to_top = i32_of(member(o, "to_top"), s.to_top);
    s.to_bottom = i32_of(member(o, "to_bottom"), s.to_bottom);
    s.camera_position = floats_of(member(o, "camera_position"), s.camera_position);
    s.camera_direction = floats_of(member(o, "camera_direction"), s.camera_direction);
    s.camera_fov = float_of(member(o, "camera_fov"), s.camera_fov);
    s.cabin_visible = bool_of(member(o, "cabin_visible"), s.cabin_visible);
    s.reference_closeup = i32_of(member(o, "reference_closeup"), s.reference_closeup);
    if (const auto* v = member(o, "backgrounds"); v && v->is_array())
        for (const auto& x : v->items) s.backgrounds.push_back(dec_closeup_background(&x));
    if (const auto* v = member(o, "objects"); v && v->is_array())
        for (const auto& x : v->items) s.objects.push_back(dec_screen_object(&x));
    s.subobject_count = u32_of(member(o, "subobject_count"), s.subobject_count);
    return s;
}
Value enc_cab(const CabDescription& c) {
    Value o = object();
    Value switches = array();
    for (const auto& s : c.switches) switches.items.push_back(enc_cab_switch(s));
    put(o, "switches", std::move(switches));
    Value anim_nodes = array();
    for (const auto& a : c.animation_nodes) anim_nodes.items.push_back(enc_animation_node(a));
    put(o, "animation_nodes", std::move(anim_nodes));
    put(o, "switch_count", u32(c.switch_count));
    put(o, "display_count", u32(c.display_count));
    Value displays = array();
    for (const auto& d : c.displays) displays.items.push_back(enc_cab_display(d));
    put(o, "displays", std::move(displays));
    Value lights = array();
    for (const auto& l : c.lights) lights.items.push_back(enc_cab_light(l));
    put(o, "lights", std::move(lights));
    Value changes = array();
    for (const auto& t : c.texture_changes) changes.items.push_back(enc_texture_change(t));
    put(o, "texture_changes", std::move(changes));
    Value animations = array();
    for (const auto& a : c.animations) animations.items.push_back(enc_cab_animation(a));
    put(o, "animations", std::move(animations));
    put(o, "signalization", enc_signalization(c.signalization));
    put(o, "interior_doors", u32(c.interior_doors));
    Value chairs = array();
    for (const auto& x : c.chairs) chairs.items.push_back(enc_chair(x));
    put(o, "chairs", std::move(chairs));
    Value seats = array();
    for (const auto& x : c.seats) seats.items.push_back(enc_seat(x));
    put(o, "seats", std::move(seats));
    Value areas = array();
    for (const auto& x : c.areas) areas.items.push_back(enc_area(x));
    put(o, "areas", std::move(areas));
    Value planes = array();
    for (const auto& x : c.planes) planes.items.push_back(enc_plane(x));
    put(o, "planes", std::move(planes));
    Value ledges = array();
    for (const auto& x : c.ledges) ledges.items.push_back(enc_trajectory(x));
    put(o, "ledges", std::move(ledges));
    Value doors = array();
    for (const auto& x : c.doors) doors.items.push_back(enc_cab_door(x));
    put(o, "doors", std::move(doors));
    Value windows = array();
    for (const auto& x : c.windows) windows.items.push_back(enc_cab_window(x));
    put(o, "windows", std::move(windows));
    put(o, "exterior_nodes", strings(c.exterior_nodes));
    Value closeups = array();
    for (const auto& x : c.closeups) closeups.items.push_back(enc_closeup_scene(x));
    put(o, "closeups", std::move(closeups));
    return o;
}
CabDescription dec_cab(const Value* o) {
    CabDescription c;
    if (!o) return c;
    if (const auto* v = member(o, "switches"); v && v->is_array())
        for (const auto& x : v->items) c.switches.push_back(dec_cab_switch(&x));
    if (const auto* v = member(o, "animation_nodes"); v && v->is_array())
        for (const auto& x : v->items) c.animation_nodes.push_back(dec_animation_node(&x));
    c.switch_count = u32_of(member(o, "switch_count"), c.switch_count);
    c.display_count = u32_of(member(o, "display_count"), c.display_count);
    if (const auto* v = member(o, "displays"); v && v->is_array())
        for (const auto& x : v->items) c.displays.push_back(dec_cab_display(&x));
    if (const auto* v = member(o, "lights"); v && v->is_array())
        for (const auto& x : v->items) c.lights.push_back(dec_cab_light(&x));
    if (const auto* v = member(o, "texture_changes"); v && v->is_array())
        for (const auto& x : v->items) c.texture_changes.push_back(dec_texture_change(&x));
    if (const auto* v = member(o, "animations"); v && v->is_array())
        for (const auto& x : v->items) c.animations.push_back(dec_cab_animation(&x));
    c.signalization = dec_signalization(member(o, "signalization"));
    c.interior_doors = u32_of(member(o, "interior_doors"), c.interior_doors);
    if (const auto* v = member(o, "chairs"); v && v->is_array())
        for (const auto& x : v->items) c.chairs.push_back(dec_chair(&x));
    if (const auto* v = member(o, "seats"); v && v->is_array())
        for (const auto& x : v->items) c.seats.push_back(dec_seat(&x));
    if (const auto* v = member(o, "areas"); v && v->is_array())
        for (const auto& x : v->items) c.areas.push_back(dec_area(&x));
    if (const auto* v = member(o, "planes"); v && v->is_array())
        for (const auto& x : v->items) c.planes.push_back(dec_plane(&x));
    if (const auto* v = member(o, "ledges"); v && v->is_array())
        for (const auto& x : v->items) c.ledges.push_back(dec_trajectory(&x));
    if (const auto* v = member(o, "doors"); v && v->is_array())
        for (const auto& x : v->items) c.doors.push_back(dec_cab_door(&x));
    if (const auto* v = member(o, "windows"); v && v->is_array())
        for (const auto& x : v->items) c.windows.push_back(dec_cab_window(&x));
    c.exterior_nodes = strings_of(member(o, "exterior_nodes"));
    if (const auto* v = member(o, "closeups"); v && v->is_array())
        for (const auto& x : v->items) c.closeups.push_back(dec_closeup_scene(&x));
    return c;
}

// --- exterior details ----------------------------------------------------------

Value enc_exterior_door(const ExteriorDoor& d) {
    Value o = object();
    put(o, "name", str(d.name));
    put(o, "from", str(d.from));
    put(o, "to", str(d.to));
    put(o, "position", floats(d.position));
    put(o, "has_position", boolean(d.has_position));
    put(o, "radius", f32(d.radius));
    put(o, "plane", enc_plane(d.plane));
    put(o, "has_plane", boolean(d.has_plane));
    put(o, "trajectory", enc_trajectory(d.trajectory));
    put(o, "anim_time", f32(d.anim_time));
    put(o, "global_id", u32(d.global_id));
    put(o, "can_be_opened", boolean(d.can_be_opened));
    put(o, "parent", i32(d.parent));
    return o;
}
ExteriorDoor dec_exterior_door(const Value* o) {
    ExteriorDoor d;
    if (!o) return d;
    d.name = string_of(member(o, "name"), d.name);
    d.from = string_of(member(o, "from"), d.from);
    d.to = string_of(member(o, "to"), d.to);
    d.position = floats_of(member(o, "position"), d.position);
    d.has_position = bool_of(member(o, "has_position"), d.has_position);
    d.radius = float_of(member(o, "radius"), d.radius);
    d.plane = dec_plane(member(o, "plane"));
    d.has_plane = bool_of(member(o, "has_plane"), d.has_plane);
    d.trajectory = dec_trajectory(member(o, "trajectory"));
    d.anim_time = float_of(member(o, "anim_time"), d.anim_time);
    d.global_id = u32_of(member(o, "global_id"), d.global_id);
    d.can_be_opened = bool_of(member(o, "can_be_opened"), d.can_be_opened);
    d.parent = i32_of(member(o, "parent"), d.parent);
    return d;
}
Value enc_wagon_object(const WagonObject& w) {
    Value o = object();
    put(o, "kind", str(w.kind));
    put(o, "nodes", strings(w.nodes));
    put(o, "num_states", u32(w.num_states));
    put(o, "first_state_invisible", boolean(w.first_state_invisible));
    put(o, "state_key_frames", float_list(w.state_key_frames));
    put(o, "start_state", u32(w.start_state));
    put(o, "num_key_frames", u32(w.num_key_frames));
    put(o, "anim_time", f32(w.anim_time));
    put(o, "shape", str(w.shape));
    put(o, "position", floats(w.position));
    put(o, "direction", floats(w.direction));
    return o;
}
WagonObject dec_wagon_object(const Value* o) {
    WagonObject w;
    if (!o) return w;
    w.kind = string_of(member(o, "kind"), w.kind);
    w.nodes = strings_of(member(o, "nodes"));
    w.num_states = u32_of(member(o, "num_states"), w.num_states);
    w.first_state_invisible = bool_of(member(o, "first_state_invisible"), w.first_state_invisible);
    w.state_key_frames = float_list_of(member(o, "state_key_frames"));
    w.start_state = u32_of(member(o, "start_state"), w.start_state);
    w.num_key_frames = u32_of(member(o, "num_key_frames"), w.num_key_frames);
    w.anim_time = float_of(member(o, "anim_time"), w.anim_time);
    w.shape = string_of(member(o, "shape"), w.shape);
    w.position = floats_of(member(o, "position"), w.position);
    w.direction = floats_of(member(o, "direction"), w.direction);
    return w;
}
Value enc_ladder(const ExteriorLadder& l) {
    Value o = object();
    put(o, "from", str(l.from));
    put(o, "to", str(l.to));
    put(o, "position", floats(l.position));
    put(o, "radius", f32(l.radius));
    put(o, "trajectory", enc_trajectory(l.trajectory));
    return o;
}
ExteriorLadder dec_ladder(const Value* o) {
    ExteriorLadder l;
    if (!o) return l;
    l.from = string_of(member(o, "from"), l.from);
    l.to = string_of(member(o, "to"), l.to);
    l.position = floats_of(member(o, "position"), l.position);
    l.radius = float_of(member(o, "radius"), l.radius);
    l.trajectory = dec_trajectory(member(o, "trajectory"));
    return l;
}
Value enc_ext_plane(const ExteriorPlane& p) {
    Value o = object();
    put(o, "a", floats(p.a));
    put(o, "b", floats(p.b));
    put(o, "exit", boolean(p.exit));
    put(o, "front", boolean(p.front));
    put(o, "back", boolean(p.back));
    return o;
}
ExteriorPlane dec_ext_plane(const Value* o) {
    ExteriorPlane p;
    if (!o) return p;
    p.a = floats_of(member(o, "a"), p.a);
    p.b = floats_of(member(o, "b"), p.b);
    p.exit = bool_of(member(o, "exit"), p.exit);
    p.front = bool_of(member(o, "front"), p.front);
    p.back = bool_of(member(o, "back"), p.back);
    return p;
}
Value enc_exterior(const ExteriorDetails& e) {
    Value o = object();
    put(o, "interior_parts", strings(e.interior_parts));
    Value animations = array();
    for (const auto& a : e.animations) animations.items.push_back(enc_cab_animation(a));
    put(o, "animations", std::move(animations));
    put(o, "doors", strings(e.doors));
    Value door_details = array();
    for (const auto& d : e.door_details) door_details.items.push_back(enc_exterior_door(d));
    put(o, "door_details", std::move(door_details));
    Value objects = array();
    for (const auto& w : e.wagon_objects) objects.items.push_back(enc_wagon_object(w));
    put(o, "wagon_objects", std::move(objects));
    Value ladders = array();
    for (const auto& l : e.ladders) ladders.items.push_back(enc_ladder(l));
    put(o, "ladders", std::move(ladders));
    Value planes = array();
    for (const auto& p : e.planes) planes.items.push_back(enc_ext_plane(p));
    put(o, "planes", std::move(planes));
    Value ledges = array();
    for (const auto& l : e.ledges) {
        Value o2 = object();
        put(o2, "points", enc_trajectory(l.points));
        ledges.items.push_back(std::move(o2));
    }
    put(o, "ledges", std::move(ledges));
    return o;
}
ExteriorDetails dec_exterior(const Value* o) {
    ExteriorDetails e;
    if (!o) return e;
    e.interior_parts = strings_of(member(o, "interior_parts"));
    if (const auto* v = member(o, "animations"); v && v->is_array())
        for (const auto& x : v->items) e.animations.push_back(dec_cab_animation(&x));
    e.doors = strings_of(member(o, "doors"));
    if (const auto* v = member(o, "door_details"); v && v->is_array())
        for (const auto& x : v->items) e.door_details.push_back(dec_exterior_door(&x));
    if (const auto* v = member(o, "wagon_objects"); v && v->is_array())
        for (const auto& x : v->items) e.wagon_objects.push_back(dec_wagon_object(&x));
    if (const auto* v = member(o, "ladders"); v && v->is_array())
        for (const auto& x : v->items) e.ladders.push_back(dec_ladder(&x));
    if (const auto* v = member(o, "planes"); v && v->is_array())
        for (const auto& x : v->items) e.planes.push_back(dec_ext_plane(&x));
    if (const auto* v = member(o, "ledges"); v && v->is_array())
        for (const auto& x : v->items) {
            ExteriorLedge l;
            l.points = dec_trajectory(member(&x, "points"));
            e.ledges.push_back(std::move(l));
        }
    return e;
}

std::optional<core::VirtualPath> sidecar_of(const core::VirtualPath& file) {
    return core::VirtualPath::parse(std::string(file.str()) + ".json5");
}

} // namespace

std::string encode_sd_json5(const SdJson5& data) {
    Value root = object();
    put(root, "format", str(std::string(sd_json5_format)));
    if (data.has_shape) put(root, "description", enc_shape_description(data.shape));
    if (data.has_cab) put(root, "cab", enc_cab(data.cab));
    if (data.has_exterior) put(root, "exterior", enc_exterior(data.exterior));
    return core::json5::write(root) + "\n";
}

SdJson5 parse_sd_json5(const std::string_view text) {
    SdJson5 out;
    const auto parsed = core::json5::parse(text);
    if (!parsed.ok()) {
        out.error = parsed.error;
        return out;
    }
    const auto* root = &*parsed.value;
    if (!root->is_object()) {
        out.error = "not a JSON5 object";
        return out;
    }
    const auto* format = member(root, "format");
    if (!format || !format->is_string() || format->string != sd_json5_format) {
        out.error = "not " + std::string(sd_json5_format);
        return out;
    }
    if (const auto* d = member(root, "description")) {
        out.has_shape = true;
        out.shape = dec_shape_description(d);
    }
    if (const auto* c = member(root, "cab")) {
        out.has_cab = true;
        out.cab = dec_cab(c);
    }
    if (const auto* e = member(root, "exterior")) {
        out.has_exterior = true;
        out.exterior = dec_exterior(e);
    }
    return out;
}

std::string encode_repaint_json5(const Repaint& repaint) {
    Value root = object();
    put(root, "format", str(std::string(repaint_json5_format)));
    put(root, "shape", str(repaint.shape));
    put(root, "description", str(repaint.description));
    Value textures = array();
    for (const auto& [from, to] : repaint.textures) {
        Value entry = object();
        put(entry, "from", str(from));
        put(entry, "to", str(to));
        textures.items.push_back(std::move(entry));
    }
    put(root, "textures", std::move(textures));
    return core::json5::write(root) + "\n";
}

RepaintJson5 parse_repaint_json5(const std::string_view text) {
    RepaintJson5 out;
    const auto parsed = core::json5::parse(text);
    if (!parsed.ok()) {
        out.error = parsed.error;
        return out;
    }
    const auto* root = &*parsed.value;
    if (!root->is_object()) {
        out.error = "not a JSON5 object";
        return out;
    }
    const auto* format = member(root, "format");
    if (!format || !format->is_string() || format->string != repaint_json5_format) {
        out.error = "not " + std::string(repaint_json5_format);
        return out;
    }
    Repaint repaint;
    repaint.shape = string_of(member(root, "shape"));
    repaint.description = string_of(member(root, "description"));
    if (const auto* textures = member(root, "textures"); textures && textures->is_array()) {
        for (const auto& entry : textures->items) {
            auto from = string_of(member(&entry, "from"));
            auto to = string_of(member(&entry, "to"));
            if (!from.empty() || !to.empty()) repaint.textures.emplace_back(std::move(from), std::move(to));
        }
    }
    if (repaint.shape.empty()) {
        out.error = "no shape";
        return out;
    }
    out.value = std::move(repaint);
    return out;
}

Repaint load_repaint(const core::Vfs& vfs, const core::VirtualPath& file) {
    if (const auto sidecar = sidecar_of(file); sidecar && vfs.exists(*sidecar)) {
        if (const auto text = vfs.read(*sidecar)) {
            auto parsed = parse_repaint_json5(*text);
            if (parsed.ok()) return *parsed.value;
        }
        return {};
    }
    const auto bytes = vfs.read(file);
    if (!bytes) return {};
    return parse_repaint(*bytes);
}

CabDescription load_cab_description(const core::Vfs& vfs, const core::VirtualPath& file) {
    if (const auto sidecar = sidecar_of(file); sidecar && vfs.exists(*sidecar)) {
        if (const auto text = vfs.read(*sidecar)) {
            auto parsed = parse_sd_json5(*text);
            if (!parsed.ok()) {
                CabDescription failed;
                failed.error = sidecar->str() + ": " + parsed.error;
                return failed;
            }
            if (!parsed.has_cab) {
                CabDescription failed;
                failed.error = "no ESD_Interior block";
                return failed;
            }
            return parsed.cab;
        }
    }
    const auto bytes = vfs.read(file);
    if (!bytes) {
        CabDescription failed;
        failed.error = "cannot read " + file.str();
        return failed;
    }
    return parse_cab_description(*bytes);
}

ExteriorDetails load_exterior_details(const core::Vfs& vfs, const core::VirtualPath& file) {
    if (const auto sidecar = sidecar_of(file); sidecar && vfs.exists(*sidecar)) {
        if (const auto text = vfs.read(*sidecar)) {
            auto parsed = parse_sd_json5(*text);
            if (parsed.ok() && parsed.has_exterior) return parsed.exterior;
        }
    }
    const auto bytes = vfs.read(file);
    if (!bytes) return {};
    return parse_exterior_details(*bytes);
}

} // namespace openrts::formats
