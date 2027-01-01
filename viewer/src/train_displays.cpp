// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "train_displays.hpp"

#if defined(OPENRTS_HAS_WGPU) && defined(OPENRTS_HAS_RMLUI)
#include "display_canvas.hpp"
#include "display_script.hpp"
#include "rml_render.hpp"
#include "ui_text.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <unordered_map>
#include <unordered_set>

#include <openrts/core/system_fonts.hpp>

#include <RmlUi/Core.h>
#include <glm/geometric.hpp>
#include <glm/mat4x4.hpp>
#include <glm/matrix.hpp>
#include <glm/vec2.hpp>
#include <openrts/assets/model.hpp>
#include <openrts/assets/model_loader.hpp>
#include <openrts/assets/texture.hpp>
#include <openrts/formats/shape_override.hpp>
#include <openrts/renderer/model_assets.hpp>

namespace openrts::viewer {
namespace {

using formats::CanvasCommand;
using ui::tr;
using ui::trf;

[[nodiscard]] std::string lower(std::string_view text) {
    std::string out(text);
    for (auto& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

// A path of the operating system's (a font of Windows'), not of the game's.
[[nodiscard]] bool system_path(const std::string& path) {
    return path.size() > 2 && path[1] == ':' && (path[2] == '/' || path[2] == '\\');
}

// A value's start text: a number when it reads whole as one.
[[nodiscard]] DisplayValue start_value(const std::string& text) {
    DisplayValue value{.text = text};
    if (!text.empty()) {
        char* end = nullptr;
        const double figure = std::strtod(text.c_str(), &end);
        if (end && *end == '\0') {
            value.number = true;
            value.figure = figure;
        }
    }
    return value;
}

void put(Rml::Variant& variant, const DisplayValue& value) {
    if (value.boolean) {
        variant = value.figure != 0.0;
    } else if (value.number) {
        variant = value.figure;
    } else {
        variant = Rml::String(value.text);
    }
}

[[nodiscard]] bool same(const DisplayValue& a, const DisplayValue& b) {
    return a.number == b.number && a.boolean == b.boolean && (a.number || a.boolean ? a.figure == b.figure : a.text == b.text);
}

[[nodiscard]] DisplayValue number_value(const double figure) { return {.number = true, .figure = figure}; }
[[nodiscard]] DisplayValue text_value(std::string text) { return {.text = std::move(text)}; }
[[nodiscard]] DisplayValue bool_value(const bool yes) { return {.figure = yes ? 1.0 : 0.0, .boolean = true}; }

[[nodiscard]] ScriptValue script_value(const DisplayValue& value) {
    ScriptValue out;
    if (value.boolean) {
        out.kind = ScriptValue::Kind::boolean;
        out.boolean = value.figure != 0.0;
    } else if (value.number) {
        out.kind = ScriptValue::Kind::number;
        out.number = value.figure;
    } else {
        out.kind = ScriptValue::Kind::text;
        out.text = value.text;
    }
    return out;
}

[[nodiscard]] DisplayValue display_value(const ScriptValue& value) {
    switch (value.kind) {
    case ScriptValue::Kind::number: return number_value(value.number);
    case ScriptValue::Kind::boolean: return bool_value(value.boolean);
    case ScriptValue::Kind::text: return text_value(value.text);
    case ScriptValue::Kind::none: break;
    }
    return text_value({});
}

// MSTS's 3x4 matrix (row vectors) as a column-vector matrix.
[[nodiscard]] glm::mat4 shape_matrix(const formats::ShapeMatrix& shape) {
    const auto& v = shape.values;
    glm::mat4 result{1.0f};
    result[0] = glm::vec4{v[0], v[1], v[2], 0.0f};
    result[1] = glm::vec4{v[3], v[4], v[5], 0.0f};
    result[2] = glm::vec4{v[6], v[7], v[8], 0.0f};
    result[3] = glm::vec4{v[9], v[10], v[11], 1.0f};
    return result;
}

// The nodes' places in the shape: at rest, or posed as the model renderer
// poses them (ModelRenderer::submit_posed).
[[nodiscard]] std::vector<glm::mat4> node_worlds(const assets::Model& rig, const std::span<const renderer::NodeAdjustment> adjustments) {
    const auto count = rig.nodes.size();
    std::vector<glm::mat4> local(count);
    for (std::size_t i = 0; i < count; ++i) local[i] = shape_matrix(rig.nodes[i]);
    for (const auto& adjustment : adjustments) {
        if (adjustment.matrix < 0 || static_cast<std::size_t>(adjustment.matrix) >= count) continue;
        const auto m = static_cast<std::size_t>(adjustment.matrix);
        if (adjustment.frame >= 0.0f && !rig.animations.empty()) local[m] = shape_matrix(assets::animate_node(rig, 0, m, adjustment.frame));
        local[m] *= adjustment.local;
    }
    std::vector<glm::mat4> world(count, glm::mat4{1.0f});
    for (std::size_t i = 0; i < count; ++i) {
        glm::mat4 result{1.0f};
        std::int32_t index = static_cast<std::int32_t>(i);
        std::size_t guard = 0;
        while (index >= 0 && static_cast<std::size_t>(index) < count && guard++ <= count) {
            result = local[static_cast<std::size_t>(index)] * result;
            index = static_cast<std::size_t>(index) < rig.parents.size() ? rig.parents[static_cast<std::size_t>(index)] : -1;
        }
        world[i] = result;
    }
    return world;
}

// Where a ray meets a triangle (either face): its distance in the ray's
// steps and the barycentric weights of the second and third corner.
[[nodiscard]] std::optional<std::array<float, 3>> ray_triangle(const glm::vec3& origin, const glm::vec3& direction, const glm::vec3& a,
                                                               const glm::vec3& b, const glm::vec3& c) {
    const glm::vec3 e1 = b - a, e2 = c - a;
    const glm::vec3 p = glm::cross(direction, e2);
    const float det = glm::dot(e1, p);
    if (std::fabs(det) < 1e-12f) return std::nullopt;
    const float inverse = 1.0f / det;
    const glm::vec3 s = origin - a;
    const float u = glm::dot(s, p) * inverse;
    if (u < 0.0f || u > 1.0f) return std::nullopt;
    const glm::vec3 q = glm::cross(s, e1);
    const float v = glm::dot(direction, q) * inverse;
    if (v < 0.0f || u + v > 1.0f) return std::nullopt;
    const float t = glm::dot(e2, q) * inverse;
    if (t <= 0.0f) return std::nullopt;
    return std::array<float, 3>{t, u, v};
}

// The RmlUi instances made, the one alive and ready (TrainDisplays::live_generation).
std::uint64_t displays_made = 0;
std::uint64_t live_displays = 0;

// The names a document's elements give its data model: data-event-*'s
// handlers ("done" of data-event-click="done(1)") and data-for's lists
// ("Stations" of data-for="s : Stations").
void scan_document(const std::string& text, std::vector<std::string>& events, std::vector<std::string>& lists) {
    const auto name_at = [&](std::size_t at) {
        while (at < text.size() && (text[at] == ' ' || text[at] == '\t')) ++at;
        std::size_t end = at;
        while (end < text.size() && (std::isalnum(static_cast<unsigned char>(text[end])) || text[end] == '_')) ++end;
        return text.substr(at, end - at);
    };
    for (std::size_t at = text.find("data-event-"); at != std::string::npos; at = text.find("data-event-", at + 1)) {
        const auto quote = text.find_first_of("\"'", at);
        const auto equals = text.find('=', at);
        if (quote == std::string::npos || equals == std::string::npos || equals > quote) continue;
        const auto name = name_at(quote + 1);
        if (!name.empty() && std::find(events.begin(), events.end(), name) == events.end()) events.push_back(name);
    }
    for (std::size_t at = text.find("data-for"); at != std::string::npos; at = text.find("data-for", at + 1)) {
        const auto quote = text.find_first_of("\"'", at);
        if (quote == std::string::npos) continue;
        const auto close = text.find(text[quote], quote + 1);
        if (close == std::string::npos) continue;
        auto inside = text.substr(quote + 1, close - quote - 1);
        const auto colon = inside.find(':');
        const auto name = name_at(colon == std::string::npos ? 0 : colon + 1);
        const auto list = colon == std::string::npos ? std::string{} : [&] {
            std::size_t from = colon + 1;
            while (from < inside.size() && inside[from] == ' ') ++from;
            std::size_t end = from;
            while (end < inside.size() && (std::isalnum(static_cast<unsigned char>(inside[end])) || inside[end] == '_')) ++end;
            return inside.substr(from, end - from);
        }();
        (void)name;
        if (!list.empty() && std::find(lists.begin(), lists.end(), list) == lists.end()) lists.push_back(list);
    }
}

// The style sheets a document links (<link ... href="...">), for watching.
[[nodiscard]] std::vector<std::string> linked_sheets(const std::string& text) {
    std::vector<std::string> out;
    for (std::size_t at = text.find("<link"); at != std::string::npos; at = text.find("<link", at + 1)) {
        const auto end = text.find('>', at);
        const auto href = text.find("href", at);
        if (href == std::string::npos || (end != std::string::npos && href > end)) continue;
        const auto quote = text.find_first_of("\"'", href);
        if (quote == std::string::npos) continue;
        const auto close = text.find(text[quote], quote + 1);
        if (close == std::string::npos) continue;
        out.push_back(text.substr(quote + 1, close - quote - 1));
    }
    return out;
}

// RmlUi's clock and its messages (to the journal, the first ones).
class SystemInterface final : public Rml::SystemInterface {
public:
    double GetElapsedTime() override {
        return std::chrono::duration<double>(std::chrono::steady_clock::now() - started_).count();
    }
    bool LogMessage(const Rml::Log::Type type, const Rml::String& message) override {
        if (type == Rml::Log::LT_DEBUG || type == Rml::Log::LT_INFO) return true;
        if (told_++ < 40) std::cout << trf("displays: %s", message.c_str()) << std::endl;
        return true;
    }
    // A document's links from its folder in the game's files (a "/" first:
    // from the game's root).
    void JoinPath(Rml::String& translated, const Rml::String& document_path, const Rml::String& path) override {
        // A script mod's document ("~mods/<n>/client/ui/x.rml", mod_ui.cpp;
        // no "scheme:", which RmlUi would take for a URL's): "/openrts/..."
        // the game's own, another "/x" from the mod's root, the rest beside
        // the document, never out of the mod.
        if (document_path.rfind("~mods/", 0) == 0) {
            const auto first = document_path.find('/', 6);
            const Rml::String root = first == Rml::String::npos ? document_path + '/' : document_path.substr(0, first + 1);
            if (path.rfind("/openrts/", 0) == 0) {
                translated = path.substr(1);
                return;
            }
            const auto inner = document_path.substr(root.size());
            const auto slash = inner.find_last_of('/');
            const auto folder = core::VirtualPath::parse(slash == Rml::String::npos ? Rml::String{} : inner.substr(0, slash));
            const bool rooted = !path.empty() && (path[0] == '/' || path[0] == '\\');
            const auto joined = rooted || !folder || folder->str().empty() ? core::VirtualPath::parse(rooted ? path.substr(1) : path)
                                                                           : folder->resolve(path);
            translated = root + (joined ? joined->str() : Rml::String{});
            return;
        }
        if (system_path(path)) {
            translated = path;
            return;
        }
        if (!path.empty() && (path[0] == '/' || path[0] == '\\')) {
            translated = path.substr(1);
            return;
        }
        // RmlUi gives a document's path or its folder's with a '/' at the
        // end (an image's): the folder is what stands before the last '/'.
        const auto slash = document_path.find_last_of("/\\");
        const auto folder = core::VirtualPath::parse(slash == Rml::String::npos ? Rml::String{} : document_path.substr(0, slash));
        const auto joined = folder && !folder->str().empty() ? folder->resolve(path) : core::VirtualPath::parse(path);
        translated = joined ? joined->str() : path;
    }
    void reset_told() noexcept { told_ = 0; }

private:
    std::chrono::steady_clock::time_point started_ = std::chrono::steady_clock::now();
    int told_ = 0;
};

// The documents, their style sheets, pictures and fonts from the game's
// files (mods over the install), a system font from its own path.
class FileInterface final : public Rml::FileInterface {
public:
    explicit FileInterface(const core::Vfs& vfs) : vfs_(vfs) {}

    Rml::FileHandle Open(const Rml::String& path) override {
        auto file = std::make_unique<File>();
        if (mods) {
            if (auto text = mods(path)) {
                file->data = std::move(*text);
                return reinterpret_cast<Rml::FileHandle>(file.release());
            }
            if (path.rfind("~mods/", 0) == 0) return 0;
        }
        if (system_path(path)) {
            std::ifstream in(std::filesystem::u8path(path), std::ios::binary);
            if (!in) return 0;
            file->data.assign(std::istreambuf_iterator<char>(in), {});
        } else {
            const auto at = core::VirtualPath::parse(path);
            if (!at) return 0;
            auto text = vfs_.read(*at);
            if (!text) return 0;
            file->data = std::move(*text);
        }
        return reinterpret_cast<Rml::FileHandle>(file.release());
    }
    void Close(const Rml::FileHandle handle) override { delete reinterpret_cast<File*>(handle); }
    size_t Read(void* buffer, const size_t size, const Rml::FileHandle handle) override {
        auto* file = reinterpret_cast<File*>(handle);
        const size_t count = (std::min)(size, file->data.size() - file->at);
        std::memcpy(buffer, file->data.data() + file->at, count);
        file->at += count;
        return count;
    }
    bool Seek(const Rml::FileHandle handle, const long offset, const int origin) override {
        auto* file = reinterpret_cast<File*>(handle);
        const long base = origin == SEEK_SET ? 0 : origin == SEEK_CUR ? static_cast<long>(file->at) : static_cast<long>(file->data.size());
        const long to = base + offset;
        if (to < 0 || static_cast<size_t>(to) > file->data.size()) return false;
        file->at = static_cast<size_t>(to);
        return true;
    }
    size_t Tell(const Rml::FileHandle handle) override { return reinterpret_cast<File*>(handle)->at; }
    size_t Length(const Rml::FileHandle handle) override { return reinterpret_cast<File*>(handle)->data.size(); }
    // The script mods' files (TrainDisplays::set_mod_hooks).
    TrainDisplays::ModFiles mods;

private:
    struct File {
        std::string data;
        size_t at = 0;
    };
    const core::Vfs& vfs_;
};

// The built-in variables (DisplayInputs) by name.
constexpr const char* builtin_names[] = {
    "Train",  "Speed",         "Time",       "Hours",      "Minutes",       "Seconds",   "Car",       "Cars",
    "CarName", "CarKind",      "CarUid",     "Pipe",       "Cylinder",      "Auxiliary", "MainReservoir", "Equalising",
    "LineVoltage", "LineCurrent", "Gradient", "Load",      "LoadMass",      "DoorsLeft", "DoorsRight", "Limit",
    "LimitAhead", "LimitAheadDistance", "Signal", "SignalColour", "SignalDistance", "SignalSpeed", "CabSignal", "CabSignalCode",
    "Station", "StationDistance", "Km",      "Picket",     "Ordinate",      "Date",      "Day",       "Month",
    "Year",
};

[[nodiscard]] float rounded(const float value, const float step) { return std::round(value / step) * step; }

// The built-in variables' values.
[[nodiscard]] DisplayValue builtin(const DisplayInputs& in, const std::string& name) {
    const auto seconds = static_cast<long long>(std::floor(std::fmod(std::fmod(in.clock, 86400.0) + 86400.0, 86400.0)));
    if (name == "Train") return text_value(in.train);
    if (name == "Speed") return number_value(in.speed_kmh);
    if (name == "Time") {
        char text[16];
        std::snprintf(text, sizeof text, "%02lld:%02lld", seconds / 3600, seconds / 60 % 60);
        return text_value(text);
    }
    if (name == "Hours") return number_value(static_cast<double>(seconds / 3600));
    if (name == "Minutes") return number_value(static_cast<double>(seconds / 60 % 60));
    if (name == "Seconds") return number_value(static_cast<double>(seconds % 60));
    if (name == "Car") return number_value(in.car);
    if (name == "Cars") return number_value(in.cars);
    if (name == "CarName") return text_value(in.car_name);
    if (name == "CarKind") return text_value(in.car_kind);
    if (name == "CarUid") return number_value(in.car_uid);
    // Pressures to a hundredth of an atmosphere: no redrawing for noise.
    if (name == "Pipe") return number_value(rounded(in.pipe, 0.01f));
    if (name == "Cylinder") return number_value(rounded(in.cylinder, 0.01f));
    if (name == "Auxiliary") return number_value(rounded(in.auxiliary, 0.01f));
    if (name == "MainReservoir") return number_value(rounded(in.main_reservoir, 0.01f));
    if (name == "Equalising") return number_value(rounded(in.equalising.value_or(0.0f), 0.01f));
    if (name == "LineVoltage") return number_value(std::round(in.line_voltage));
    if (name == "LineCurrent") return number_value(std::round(in.line_current));
    if (name == "Gradient") return number_value(rounded(in.gradient, 0.1f));
    if (name == "Load") return number_value(std::round(in.load_percent));
    if (name == "LoadMass") return number_value(rounded(in.load_mass, 0.1f));
    if (name == "DoorsLeft") return number_value(rounded(in.doors_left, 0.01f));
    if (name == "DoorsRight") return number_value(rounded(in.doors_right, 0.01f));
    if (name == "Limit") return number_value(std::round(in.limit_kmh));
    if (name == "LimitAhead") return number_value(std::round(in.limit_ahead_kmh));
    if (name == "LimitAheadDistance") return number_value(std::round(in.limit_ahead_m));
    if (name == "Signal") return bool_value(in.signal);
    if (name == "SignalColour") return text_value(in.signal_colour);
    if (name == "SignalDistance") return number_value(std::round(in.signal_m));
    if (name == "SignalSpeed") return number_value(std::round(in.signal_kmh));
    if (name == "CabSignal") return text_value(in.cab_signal);
    if (name == "CabSignalCode") return number_value(in.cab_signal_code);
    if (name == "Station") return text_value(in.station);
    if (name == "StationDistance") return number_value(std::round(in.station_m));
    if (name == "Km" || name == "Picket" || name == "Ordinate") {
        if (!in.ordinate) return number_value(0.0);
        const double km = std::floor(*in.ordinate);
        if (name == "Km") return number_value(km);
        if (name == "Picket") return number_value(std::floor((*in.ordinate - km) * 10.0) + 1.0);
        return number_value(std::round(*in.ordinate * 1000.0) / 1000.0);
    }
    if (name == "Date" || name == "Day" || name == "Month" || name == "Year") {
        // The computer's date: the game has no calendar of its own.
        const std::time_t now = std::time(nullptr);
        std::tm local{};
#ifdef _WIN32
        localtime_s(&local, &now);
#else
        localtime_r(&now, &local);
#endif
        if (name == "Day") return number_value(local.tm_mday);
        if (name == "Month") return number_value(local.tm_mon + 1);
        if (name == "Year") return number_value(local.tm_year + 1900);
        char text[16];
        std::snprintf(text, sizeof text, "%02d.%02d.%04d", local.tm_mday, local.tm_mon + 1, local.tm_year + 1900);
        return text_value(text);
    }
    return {};
}

// A display's list (data-for): its items, each a value or fields by name.
struct DisplayList {
    struct Row {
        std::unordered_map<std::string, DisplayValue> fields; // "" the item itself
    };
    std::vector<Row> rows;
};

const DisplayValue empty_value{};

class ValueDefinition final : public Rml::VariableDefinition {
public:
    ValueDefinition() : Rml::VariableDefinition(Rml::DataVariableType::Scalar) {}
    bool Get(void* ptr, Rml::Variant& variant) override {
        put(variant, *static_cast<const DisplayValue*>(ptr));
        return true;
    }
};

class RowDefinition final : public Rml::VariableDefinition {
public:
    explicit RowDefinition(ValueDefinition& value) : Rml::VariableDefinition(Rml::DataVariableType::Struct), value_(value) {}
    // {{it}} of a plain list.
    bool Get(void* ptr, Rml::Variant& variant) override {
        const auto& fields = static_cast<const DisplayList::Row*>(ptr)->fields;
        const auto it = fields.find(std::string{});
        put(variant, it == fields.end() ? empty_value : it->second);
        return true;
    }
    Rml::DataVariable Child(void* ptr, const Rml::DataAddressEntry& address) override {
        auto& fields = static_cast<DisplayList::Row*>(ptr)->fields;
        const auto it = fields.find(address.name);
        return {&value_, it == fields.end() ? const_cast<DisplayValue*>(&empty_value) : &it->second};
    }

private:
    ValueDefinition& value_;
};

class ListDefinition final : public Rml::VariableDefinition {
public:
    explicit ListDefinition(RowDefinition& row) : Rml::VariableDefinition(Rml::DataVariableType::Array), row_(row) {}
    int Size(void* ptr) override { return static_cast<int>(static_cast<DisplayList*>(ptr)->rows.size()); }
    Rml::DataVariable Child(void* ptr, const Rml::DataAddressEntry& address) override {
        auto& rows = static_cast<DisplayList*>(ptr)->rows;
        if (address.index < 0 || static_cast<std::size_t>(address.index) >= rows.size()) return {};
        return {&row_, &rows[static_cast<std::size_t>(address.index)]};
    }

private:
    RowDefinition& row_;
};

ValueDefinition value_definition;
RowDefinition row_definition(value_definition);
ListDefinition list_definition(row_definition);

constexpr std::size_t list_rows_max = 256;

// The canvas drawn with RmlUi's own drawing (its geometry, its textures,
// its fonts) into the display's image.
class RmlPainter final : public CanvasPainter {
public:
    RmlPainter(Rml::RenderManager& manager, std::string folder) : manager_(manager), folder_(std::move(folder)) {}

    void fill(const std::span<const CanvasVertex> vertices, const std::span<const int> indices, const std::string& material) override {
        Rml::Mesh mesh;
        mesh.vertices.reserve(vertices.size());
        for (const auto& v : vertices) {
            const unsigned a = v.colour.a;
            mesh.vertices.push_back({{v.x, v.y},
                                     Rml::ColourbPremultiplied(static_cast<Rml::byte>(v.colour.r * a / 255), static_cast<Rml::byte>(v.colour.g * a / 255),
                                                               static_cast<Rml::byte>(v.colour.b * a / 255), static_cast<Rml::byte>(a)),
                                     {v.u, v.v}});
        }
        mesh.indices.assign(indices.begin(), indices.end());
        auto geometry = manager_.MakeGeometry(std::move(mesh));
        if (material.empty()) {
            geometry.Render({0.0f, 0.0f});
        } else {
            geometry.Render({0.0f, 0.0f}, manager_.LoadTexture(material, folder_));
        }
    }
    void text(const CanvasFont& font, const float x, const float y, const CanvasColour colour, const std::string_view text) override {
        auto* engine = Rml::GetFontEngineInterface();
        const auto face = face_of(font);
        if (!engine || !face) return;
        const auto& metrics = engine->GetFontMetrics(face);
        Rml::TexturedMeshList meshes;
        const Rml::String language;
        const Rml::TextShapingContext shaping{language};
        const unsigned a = colour.a;
        engine->GenerateString(manager_, face, effects(face), Rml::StringView(text.data(), text.data() + text.size()),
                               {std::round(x), std::round(y + metrics.ascent)},
                               Rml::ColourbPremultiplied(static_cast<Rml::byte>(colour.r * a / 255), static_cast<Rml::byte>(colour.g * a / 255),
                                                         static_cast<Rml::byte>(colour.b * a / 255), static_cast<Rml::byte>(a)),
                               1.0f, shaping, meshes);
        for (auto& mesh : meshes) {
            auto geometry = manager_.MakeGeometry(std::move(mesh.mesh));
            geometry.Render({0.0f, 0.0f}, mesh.texture);
        }
    }
    float text_width(const CanvasFont& font, const std::string_view text) override { return measure(font, text).first; }
    float line_height(const CanvasFont& font) override { return measure(font, {}).second; }
    void scissor(const std::optional<CanvasRect>& rect) override {
        if (!rect) {
            manager_.DisableScissorRegion();
            return;
        }
        manager_.SetScissorRegion(Rml::Rectanglei::FromPositionSize(
            {static_cast<int>(std::floor(rect->x)), static_cast<int>(std::floor(rect->y))},
            {static_cast<int>(std::ceil(rect->w)), static_cast<int>(std::ceil(rect->h))}));
    }

    // A font's face by its family (Arial when it has none such). RmlUi
    // keeps the families in lower case, as its style sheets give them.
    static Rml::FontFaceHandle face_of(const CanvasFont& font) {
        auto* engine = Rml::GetFontEngineInterface();
        if (!engine) return 0;
        const int size = (std::max)(1, static_cast<int>(std::lround(font.size)));
        const auto style = font.italic ? Rml::Style::FontStyle::Italic : Rml::Style::FontStyle::Normal;
        const auto weight = font.bold ? Rml::Style::FontWeight::Bold : Rml::Style::FontWeight::Normal;
        if (const auto face = engine->GetFontFaceHandle(lower(font.family), style, weight, size)) return face;
        return engine->GetFontFaceHandle("arial", style, weight, size);
    }
    // A line's width and height, px.
    static std::pair<float, float> measure(const CanvasFont& font, const std::string_view text) {
        auto* engine = Rml::GetFontEngineInterface();
        const auto face = face_of(font);
        if (!engine || !face) return {static_cast<float>(text.size()) * font.size * 0.5f, font.size * 1.2f};
        const Rml::String language;
        const Rml::TextShapingContext shaping{language};
        const float width =
            text.empty() ? 0.0f
                         : static_cast<float>(engine->GetStringWidth(face, Rml::StringView(text.data(), text.data() + text.size()), shaping));
        return {width, engine->GetFontMetrics(face).line_spacing};
    }

private:
    Rml::FontEffectsHandle effects(const Rml::FontFaceHandle face) {
        auto* engine = Rml::GetFontEngineInterface();
        return engine ? engine->PrepareFontEffects(face, {}) : 0;
    }

    Rml::RenderManager& manager_;
    std::string folder_;
};

enum class Placement {
    whole,   // over every primitive with its image
    overlay, // over a part of its image, glowing: on those triangles after the scene
    canvas,  // over a part of its image, lit: into a copy of the image
    plane,   // on a plane of its own
};

// A shape's triangles with an image (its nearest level), for the displays
// over a part of one and for the mouse.
struct Triangle {
    std::int32_t node = -1;
    std::array<glm::vec3, 3> position;
    std::array<glm::vec2, 3> uv;
};

} // namespace

struct TrainDisplays::Impl {
    // One display of one car's shape: its context, document, script and image.
    struct Instance {
        std::string context_name;
        Rml::Context* context = nullptr;
        Rml::DataModelHandle model;
        std::uint32_t target = 0;
        std::shared_ptr<const renderer::GpuTexture> texture;
        std::uint32_t car = 0;
        std::string shape_key;
        std::size_t index = 0;   // in its shape's displays
        std::string display;     // its name, lower case
        std::string name;        // as declared
        float rate = 30.0f;
        bool glow = true;
        Placement placement = Placement::whole;
        std::uint32_t width = 0, height = 0;
        // The shape's images it covers: every one of its file name (a shape
        // may list one image twice).
        std::vector<std::uint32_t> images;
        glm::vec4 uv_rect{0.0f, 0.0f, 1.0f, 1.0f}; // over a part: u, v, width, height in the image
        // On a plane: its corners at rest (top left, top right, bottom
        // right, bottom left) and the node it moves with.
        std::array<glm::vec3, 4> corners{};
        std::int32_t node = -1;
        float offset = 0.001f;
        std::unordered_set<std::string> bound;                 // its variables
        std::unordered_map<std::string, DisplayValue> values; // its own (declared, then the DLL's and its script's)
        std::unordered_map<std::string, DisplayList> lists;
        std::unordered_map<std::string, DisplayValue> shown_builtins; // as last drawn
        std::vector<CanvasCommand> dll_canvas, script_canvas;
        std::unique_ptr<DisplayScript> script;
        bool script_failed = false;
        bool told_dropped = false; // the journal told its commands past the limit
        DisplayInputs inputs;
        std::uint64_t seen = 0;            // the frame it was last drawn in
        double drawn_at = -1e9;            // s (steady)
        bool rebuild = false;              // a variable it does not have was set
        bool broken = false;               // its document did not load: not tried again
        // Last frame: its nodes' poses, its triangles on the scene (the
        // shape's coordinates), whether the mouse may work it.
        std::vector<renderer::ScreenImageVertex> surface;
        std::vector<glm::mat4> worlds; // its nodes posed, over an image in the driven cab
        bool clickable = false;
    };
    struct ShapeDisplays {
        std::vector<formats::ShapeOverride::Display> displays;
        std::vector<std::string> documents; // resolved paths, by display ("" none)
        std::vector<std::string> scripts;   // their source, by display ("" none)
        std::vector<std::string> script_names;
        std::vector<std::vector<std::string>> events, lists; // the documents' names
        std::string folder;                  // the shape's, with a '/' at the end
        std::vector<core::VirtualPath> files; // watched
    };
    struct ShapeGeometry {
        bool tried = false;
        std::unordered_map<std::uint32_t, std::vector<Triangle>> by_image;
    };
    struct ImageCopy {
        std::uint32_t width = 0, height = 0;
        std::vector<std::uint8_t> pixels;
    };

    const core::Vfs& vfs;
    std::unique_ptr<RmlRender> render;
    std::unique_ptr<SystemInterface> system;
    std::unique_ptr<FileInterface> files;
    bool initialised = false;
    std::unordered_map<std::string, ShapeDisplays> shapes; // by shape key
    std::unordered_map<std::string, ShapeGeometry> geometry;
    std::unordered_map<std::string, std::unique_ptr<Instance>> instances;
    // A DLL's values: car -> display (lower case) -> variable -> value.
    std::unordered_map<std::uint32_t, std::unordered_map<std::string, std::unordered_map<std::string, DisplayValue>>> dll_values;
    std::unordered_map<std::uint32_t, std::unordered_map<std::string, std::unordered_map<std::string, DisplayList>>> dll_lists;
    std::unordered_map<std::uint32_t, std::unordered_map<std::string, std::vector<CanvasCommand>>> dll_canvases;
    std::unordered_set<std::string> fonts_loaded;
    std::vector<DisplayEvent> events;
    Instance* hovered = nullptr;
    std::uint64_t frame = 1;
    std::size_t drawn_last = 0;
    int told_built = 0;
    int told_scripts = 0;
    std::uint32_t next_context = 1;
    bool watch = false;
    // The script mods' (set_mod_hooks), this RmlUi's number.
    TrainDisplays::ModFiles mod_files;
    TrainDisplays::ModScreens mod_screens;
    TrainDisplays::ModObjectScreens mod_object_screens;
    std::function<bool()> any_mod_screens;
    std::uint64_t generation = 0;
    bool reload_due = false; // read anew before the next frame's displays (this frame's images still drawn)
    double watched_at = 0.0;
    std::size_t watched_signature = 0;

    explicit Impl(const core::Vfs& v) : vfs(v) {}
    // Every display let go and its files forgotten (reload()).
    void read_anew();

    ~Impl() {
        for (auto& [key, instance] : instances) destroy(*instance);
        instances.clear();
        if (initialised) Rml::Shutdown();
    }

    void destroy(Instance& instance) {
        if (hovered == &instance) hovered = nullptr;
        if (instance.context) Rml::RemoveContext(instance.context_name);
        instance.context = nullptr;
        instance.model = {};
        instance.texture.reset();
        if (instance.target && render) render->release_target(instance.target);
        instance.target = 0;
        instance.bound.clear();
        instance.shown_builtins.clear();
    }

    void load_font(const std::string& path, const bool fallback) {
        if (!fonts_loaded.insert(lower(path)).second) return;
        if (!Rml::LoadFontFace(path, fallback)) std::cout << trf("displays: font '%s' not loaded", path.c_str()) << std::endl;
    }

    const ShapeDisplays& displays_of(const core::VirtualPath& shape) {
        const auto key = shape.key();
        if (const auto it = shapes.find(key); it != shapes.end()) return it->second;
        ShapeDisplays found;
        found.folder = shape.parent().str();
        if (!found.folder.empty()) found.folder += '/';
        found.files.push_back(renderer::shape_override_path(shape));
        auto over = renderer::find_shape_override(vfs, shape);
        for (auto& display : over.displays) {
            std::string document, script, script_name;
            std::vector<std::string> events, lists;
            if (!display.document.empty()) {
                const auto path = shape.parent().resolve(display.document);
                if (!path) continue;
                document = path->str();
                found.files.push_back(*path);
                if (const auto text = vfs.read(*path)) {
                    scan_document(*text, events, lists);
                    for (const auto& sheet : linked_sheets(*text)) {
                        if (sheet.empty() || sheet[0] == '/' || sheet[0] == '\\') {
                            if (const auto from_root = core::VirtualPath::parse(sheet.empty() ? sheet : sheet.substr(1)))
                                found.files.push_back(*from_root);
                        } else if (const auto beside = path->parent().resolve(sheet)) {
                            found.files.push_back(*beside);
                        }
                    }
                }
            }
            if (!display.script.empty()) {
                const auto path = shape.parent().resolve(display.script);
                if (!path) continue;
                found.files.push_back(*path);
                const auto text = vfs.read(*path);
                if (!text) {
                    std::cout << trf("displays: script '%s' not found", path->str().c_str()) << std::endl;
                } else {
                    script = *text;
                    script_name = path->str();
                }
            }
            for (const auto& font : display.fonts) {
                if (const auto path = shape.parent().resolve(font)) load_font(path->str(), false);
            }
            found.documents.push_back(std::move(document));
            found.scripts.push_back(std::move(script));
            found.script_names.push_back(std::move(script_name));
            found.events.push_back(std::move(events));
            found.lists.push_back(std::move(lists));
            found.displays.push_back(std::move(display));
        }
        return shapes.emplace(key, std::move(found)).first->second;
    }

    // The shape's nearest level's triangles by image (read once).
    const ShapeGeometry& geometry_of(const core::VirtualPath& shape) {
        auto& found = geometry[shape.key()];
        if (found.tried) return found;
        found.tried = true;
        auto loaded = assets::load_msts_shape(vfs, shape);
        const auto& model = loaded.model;
        if (!model.ok()) return found;
        for (const auto& draw : model.draws) {
            if (draw.level != 0 || draw.material >= model.materials.size()) continue;
            const auto* slot = model.materials[draw.material].drawn_texture();
            if (!slot) continue;
            auto& list = found.by_image[slot->image];
            for (std::uint32_t k = 0; k + 2 < draw.index_count; k += 3) {
                Triangle triangle{.node = draw.node};
                bool ok = true;
                for (int c = 0; c < 3; ++c) {
                    const auto at = draw.first_index + k + static_cast<std::uint32_t>(c);
                    if (at >= model.indices.size() || model.indices[at] >= model.vertices.size()) {
                        ok = false;
                        break;
                    }
                    const auto& v = model.vertices[model.indices[at]];
                    triangle.position[c] = {v.position[0], v.position[1], v.position[2]};
                    triangle.uv[c] = {v.uv[0], v.uv[1]};
                }
                if (ok) list.push_back(triangle);
            }
        }
        return found;
    }

    // The shape's image `index` as painted: straight RGBA8.
    std::optional<ImageCopy> image_of(const core::VirtualPath& shape, const std::string& name) {
        for (const auto& candidate : renderer::shape_texture_candidates(shape, name, {})) {
            auto decoded = assets::load_texture_image(vfs, candidate);
            if (!decoded.ok() || decoded.image->pixels.empty()) continue;
            return ImageCopy{decoded.image->width, decoded.image->height, std::move(decoded.image->pixels)};
        }
        return std::nullopt;
    }

    // A value a script reads: its own, else a built-in one.
    static ScriptValue script_get(const Instance& instance, const std::string& name) {
        if (const auto it = instance.values.find(name); it != instance.values.end()) return script_value(it->second);
        const auto value = builtin(instance.inputs, name);
        if (value.number || value.boolean || !value.text.empty()) return script_value(value);
        return {};
    }

    void set_own(Instance& instance, const std::string& variable, const DisplayValue& value) {
        auto& own = instance.values[variable];
        if (same(own, value) && instance.bound.contains(variable)) return;
        own = value;
        if (!instance.context) return;
        if (instance.bound.contains(variable)) {
            instance.model.DirtyVariable(variable);
        } else {
            instance.rebuild = true; // its data model is made anew with it
        }
    }

    // A context, its data model and its document for `instance`.
    bool build(Instance& instance, const formats::ShapeOverride::Display& display, const ShapeDisplays& found, const std::uint32_t width,
               const std::uint32_t height) {
        instance.target = render->create_target(width, height, display.samples);
        if (!instance.target) return false;
        instance.context_name = "display" + std::to_string(next_context++);
        instance.context = Rml::CreateContext(instance.context_name, {static_cast<int>(width), static_cast<int>(height)}, render.get());
        if (!instance.context) return false;
        // Its own variables: declared, with the DLL's already given.
        for (const auto& [key, start] : display.values) {
            if (!instance.values.contains(key)) instance.values[key] = start_value(start);
        }
        if (const auto car = dll_values.find(instance.car); car != dll_values.end()) {
            if (const auto values = car->second.find(instance.display); values != car->second.end()) {
                for (const auto& [key, value] : values->second) instance.values[key] = value;
            }
        }
        // Its script, drawn once already: the values it sets are its
        // document's too (bound below, as declared ones).
        if (!instance.script && !instance.script_failed && !found.scripts[instance.index].empty()) {
            std::string error;
            instance.script = DisplayScript::load(found.scripts[instance.index], found.script_names[instance.index], error);
            if (!instance.script) {
                instance.script_failed = true;
                if (told_scripts++ < 20) std::cout << trf("displays: script: %s", error.c_str()) << std::endl;
            }
        }
        if (instance.script) {
            auto* context = instance.context;
            instance.context = nullptr; // set_own: no rebuild for a value not bound yet
            draw_script(instance, system ? system->GetElapsedTime() : 0.0);
            instance.context = context;
        }
        for (const auto& list : found.lists[instance.index]) instance.lists.try_emplace(list);
        if (const auto car = dll_lists.find(instance.car); car != dll_lists.end()) {
            if (const auto lists = car->second.find(instance.display); lists != car->second.end()) {
                for (const auto& [key, list] : lists->second) instance.lists[key] = list;
            }
        }
        auto constructor = instance.context->CreateDataModel("model");
        if (!constructor) return false;
        Instance* self = &instance;
        for (const char* name : builtin_names) {
            const std::string key = name;
            if (instance.values.contains(key) || instance.lists.contains(key)) continue; // the display's own wins
            constructor.BindFunc(key, [self, key](Rml::Variant& variant) { put(variant, builtin(self->inputs, key)); });
            instance.bound.insert(key);
        }
        for (const auto& [key, value] : instance.values) {
            if (instance.lists.contains(key)) continue;
            const std::string name = key;
            constructor.BindFunc(name, [self, name](Rml::Variant& variant) {
                if (const auto it = self->values.find(name); it != self->values.end()) put(variant, it->second);
            });
            instance.bound.insert(name);
        }
        for (auto& [key, list] : instance.lists) {
            constructor.BindCustomDataVariable(key, Rml::DataVariable(&list_definition, &list));
            instance.bound.insert(key);
        }
        // Its buttons: the player's clicks for the car's DLL.
        std::vector<DisplayEvent>* queue = &events;
        for (const auto& event : found.events[instance.index]) {
            const std::string name = event;
            constructor.BindEventCallback(name, [this, self, queue, name](Rml::DataModelHandle, Rml::Event&, const Rml::VariantList& arguments) {
                DisplayEvent out{.car = self->car, .display = self->display, .event = name};
                if (!arguments.empty()) {
                    out.value = arguments[0].Get<Rml::String>();
                    out.number = arguments[0].Get<double>();
                }
                // Its own script hears it too (function Event).
                if (self->script) {
                    const auto frame = script_frame(*self, 0.0);
                    std::string error;
                    if (!self->script->event(frame, out.event, out.value, error)) {
                        if (told_scripts++ < 20) std::cout << trf("displays: script: %s", error.c_str()) << std::endl;
                        self->script.reset();
                        self->script_failed = true;
                    }
                }
                if (queue->size() < 256) queue->push_back(std::move(out));
            });
        }
        instance.model = constructor.GetModelHandle();
        const auto& document = found.documents[instance.index];
        if (!document.empty()) {
            auto* loaded = instance.context->LoadDocument(document);
            if (!loaded) {
                std::cout << trf("displays: document '%s' not loaded", document.c_str()) << std::endl;
                return false;
            }
            loaded->Show();
        }
        if (const auto canvases = dll_canvases.find(instance.car); canvases != dll_canvases.end()) {
            if (const auto canvas = canvases->second.find(instance.display); canvas != canvases->second.end()) instance.dll_canvas = canvas->second;
        }
        return true;
    }

    // Its triangles this frame for the scene (the shape's coordinates).
    void place(Instance& instance, const assets::Model* rig, const core::VirtualPath& shape, const DisplayPlacing& placing) {
        instance.surface.clear();
        if (instance.placement == Placement::plane) {
            auto corners = instance.corners;
            if (instance.node >= 0 && rig && static_cast<std::size_t>(instance.node) < rig->nodes.size()) {
                const auto rest = node_worlds(*rig, {});
                const auto posed = node_worlds(*rig, placing.adjustments);
                const auto move = posed[static_cast<std::size_t>(instance.node)] * glm::inverse(rest[static_cast<std::size_t>(instance.node)]);
                for (auto& c : corners) c = glm::vec3(move * glm::vec4(c, 1.0f));
            }
            const glm::vec2 uv[4] = {{0.0f, 0.0f}, {1.0f, 0.0f}, {1.0f, 1.0f}, {0.0f, 1.0f}};
            for (const int k : {0, 1, 2, 0, 2, 3})
                instance.surface.push_back({.position = corners[static_cast<std::size_t>(k)], .uv = uv[k], .lift = instance.offset});
            return;
        }
        if (instance.placement != Placement::overlay) return;
        const auto& found = geometry_of(shape);
        std::vector<glm::mat4> worlds;
        if (rig) worlds = node_worlds(*rig, placing.adjustments);
        const auto r = instance.uv_rect;
        for (const auto image : instance.images) {
            const auto it = found.by_image.find(image);
            if (it == found.by_image.end()) continue;
            for (const auto& triangle : it->second) {
                // Its part of the image: none of the rect, none drawn.
                float u0 = 1e9f, v0 = 1e9f, u1 = -1e9f, v1 = -1e9f;
                for (const auto& uv : triangle.uv) {
                    u0 = (std::min)(u0, uv.x);
                    v0 = (std::min)(v0, uv.y);
                    u1 = (std::max)(u1, uv.x);
                    v1 = (std::max)(v1, uv.y);
                }
                if (u1 <= r.x || v1 <= r.y || u0 >= r.x + r.z || v0 >= r.y + r.w) continue;
                const glm::mat4 world = triangle.node >= 0 && static_cast<std::size_t>(triangle.node) < worlds.size()
                                            ? worlds[static_cast<std::size_t>(triangle.node)]
                                            : glm::mat4{1.0f};
                for (int c = 0; c < 3; ++c) {
                    const auto& uv = triangle.uv[static_cast<std::size_t>(c)];
                    instance.surface.push_back({.position = glm::vec3(world * glm::vec4(triangle.position[static_cast<std::size_t>(c)], 1.0f)),
                                                .uv = {(uv.x - r.x) / r.z, (uv.y - r.y) / r.w},
                                                .lift = instance.offset});
                }
            }
        }
    }

    // Where its part of the image lies in the shape at rest: its top left,
    // top right and bottom right corners, for a Plane in the same place (the
    // log tells the display's author, who need not open the model).
    std::optional<std::array<glm::vec3, 3>> part_corners(const Instance& instance, const core::VirtualPath& shape, const assets::Model& rig) {
        const auto& found = geometry_of(shape);
        const auto rest = node_worlds(rig, {});
        const auto r = instance.uv_rect;
        const glm::vec2 wanted[3] = {{r.x, r.y}, {r.x + r.z, r.y}, {r.x + r.z, r.y + r.w}};
        std::array<glm::vec3, 3> out{};
        for (int k = 0; k < 3; ++k) {
            bool placed = false;
            for (const auto image : instance.images) {
                const auto it = found.by_image.find(image);
                if (it == found.by_image.end()) continue;
                for (const auto& t : it->second) {
                    // The corner's weights in the triangle's UV.
                    const glm::vec2 e1 = t.uv[1] - t.uv[0], e2 = t.uv[2] - t.uv[0], p = wanted[k] - t.uv[0];
                    const float det = e1.x * e2.y - e1.y * e2.x;
                    if (std::fabs(det) < 1e-12f) continue;
                    const float b = (p.x * e2.y - p.y * e2.x) / det, c = (e1.x * p.y - e1.y * p.x) / det;
                    constexpr float slack = 1e-3f;
                    if (b < -slack || c < -slack || b + c > 1.0f + slack) continue;
                    const glm::vec3 local = t.position[0] * (1.0f - b - c) + t.position[1] * b + t.position[2] * c;
                    const glm::mat4 world = t.node >= 0 && static_cast<std::size_t>(t.node) < rest.size() ? rest[static_cast<std::size_t>(t.node)]
                                                                                                          : glm::mat4{1.0f};
                    out[static_cast<std::size_t>(k)] = glm::vec3(world * glm::vec4(local, 1.0f));
                    placed = true;
                    break;
                }
                if (placed) break;
            }
            if (!placed) return std::nullopt;
        }
        return out;
    }

    // The display's pixel under a point of an image's UV.
    [[nodiscard]] std::optional<glm::vec2> document_point(const Instance& instance, glm::vec2 uv) const {
        if (instance.placement == Placement::whole) {
            uv -= glm::floor(uv);
        } else if (instance.placement != Placement::plane) {
            const auto r = instance.uv_rect;
            uv = {(uv.x - r.x) / r.z, (uv.y - r.y) / r.w};
        }
        if (uv.x < 0.0f || uv.y < 0.0f || uv.x > 1.0f || uv.y > 1.0f) return std::nullopt;
        return glm::vec2{uv.x * static_cast<float>(instance.width), uv.y * static_cast<float>(instance.height)};
    }

    // What its script is given: its size, name, place, values.
    DisplayScriptFrame script_frame(Instance& instance, const double now) {
        DisplayScriptFrame frame{.width = static_cast<float>(instance.width),
                                 .height = static_cast<float>(instance.height),
                                 .name = instance.name,
                                 .car = instance.inputs.car,
                                 .time = now};
        Instance* self = &instance;
        frame.get = [self](const std::string& name) { return script_get(*self, name); };
        frame.set = [this, self](const std::string& name, const ScriptValue& value) { set_own(*self, name, display_value(value)); };
        frame.measure = [](const CanvasFont& font, const std::string_view text) { return RmlPainter::measure(font, text); };
        return frame;
    }

    void draw_script(Instance& instance, const double now) {
        if (instance.script) {
            const auto frame = script_frame(instance, now);
            std::string error;
            if (!instance.script->draw(frame, instance.script_canvas, error)) {
                if (told_scripts++ < 20) std::cout << trf("displays: script: %s", error.c_str()) << std::endl;
                instance.script.reset();
                instance.script_failed = true;
            } else if (instance.script->dropped() > 0 && !instance.told_dropped && told_scripts++ < 20) {
                instance.told_dropped = true;
                std::cout << trf("displays: the script of '%s' draws %zu commands past the %zu a drawing may have (left out)", instance.name.c_str(),
                                 instance.script->dropped(), formats::canvas_max_commands)
                          << std::endl;
            }
        }
    }
};

TrainDisplays::TrainDisplays(const WGPUDevice device, const core::Vfs& vfs) : impl_(std::make_unique<Impl>(vfs)) {
    auto& impl = *impl_;
    const core::Vfs* files = &vfs;
    impl.generation = ++displays_made;
    Impl* self = &impl;
    impl.render = std::make_unique<RmlRender>(device, [files, self](const std::string& source, std::uint32_t& width, std::uint32_t& height,
                                                                    std::vector<std::uint8_t>& rgba) {
        // A script mod's picture (PNG, BMP, TGA).
        if (self->mod_files) {
            if (const auto bytes = self->mod_files(source)) {
                const auto dot = source.find_last_of('.');
                auto image = assets::import_image(*bytes, dot == std::string::npos ? std::string_view{} : std::string_view(source).substr(dot));
                if (!image.ok() || image.image.pixels.empty()) return false;
                width = image.image.width;
                height = image.image.height;
                rgba = std::move(image.image.pixels);
                return true;
            }
            if (source.rfind("~mods/", 0) == 0) return false;
        }
        const auto path = core::VirtualPath::parse(source);
        if (!path) return false;
        auto decoded = assets::load_texture_image(*files, *path);
        if (!decoded.ok() || decoded.image->pixels.empty()) return false;
        width = decoded.image->width;
        height = decoded.image->height;
        rgba = std::move(decoded.image->pixels);
        return true;
    });
    if (!impl.render->ready()) {
        std::cout << tr("displays: their drawing on the GPU did not start") << std::endl;
        return;
    }
    impl.system = std::make_unique<SystemInterface>();
    impl.files = std::make_unique<FileInterface>(vfs);
    Rml::SetSystemInterface(impl.system.get());
    Rml::SetFileInterface(impl.files.get());
    Rml::SetRenderInterface(impl.render.get());
    impl.initialised = Rml::Initialise();
    if (!impl.initialised) {
        std::cout << tr("displays: RmlUi did not start") << std::endl;
        return;
    }
    // Windows' fonts, the first a fallback for letters others lack; a
    // display's own (its Font) load as it is first drawn.
    for (const auto& file : core::system_font_files({"arial.ttf", "Arial", "arialbd.ttf", "Arial Bold", "ariali.ttf", "Arial Italic", "arialbi.ttf",
                                                     "Arial Bold Italic", "consola.ttf", "Consolas", "consolab.ttf", "Consolas Bold", "segoeui.ttf",
                                                     "Segoe UI", "segoeuib.ttf", "Segoe UI Bold", "times.ttf", "Times New Roman", "timesbd.ttf",
                                                     "Times New Roman Bold", "DejaVuSans.ttf", "DejaVuSans-Bold.ttf"}))
        impl.load_font(file, impl.fonts_loaded.empty());
    live_displays = impl.generation;
}

TrainDisplays::~TrainDisplays() {
    if (impl_ && live_displays == impl_->generation) live_displays = 0;
}

std::uint64_t TrainDisplays::live_generation() noexcept {
    return live_displays;
}

void TrainDisplays::set_mod_hooks(ModFiles files, ModScreens screens, std::function<bool()> any_screens) {
    auto& impl = *impl_;
    impl.mod_files = files;
    if (impl.files) impl.files->mods = std::move(files);
    impl.mod_screens = std::move(screens);
    impl.any_mod_screens = std::move(any_screens);
}

void TrainDisplays::set_mod_object_screens(ModObjectScreens screens) {
    impl_->mod_object_screens = std::move(screens);
}

void TrainDisplays::mod_object_overrides(const std::uint64_t object, const renderer::RenderModel& model, renderer::ModelRenderer& renderer,
                                         std::vector<renderer::TextureOverride>& out) {
    if (ready() && impl_->mod_object_screens) impl_->mod_object_screens(object, model, renderer, out);
}

namespace {

// The canvas moved by (x, y): a window's document stands there in its context.
class ShiftedPainter final : public CanvasPainter {
public:
    ShiftedPainter(CanvasPainter& inner, const float x, const float y) : inner_(inner), x_(x), y_(y) {}
    void fill(const std::span<const CanvasVertex> vertices, const std::span<const int> indices, const std::string& material) override {
        if (x_ == 0.0f && y_ == 0.0f) {
            inner_.fill(vertices, indices, material);
            return;
        }
        std::vector<CanvasVertex> moved(vertices.begin(), vertices.end());
        for (auto& v : moved) {
            v.x += x_;
            v.y += y_;
        }
        inner_.fill(moved, indices, material);
    }
    void text(const CanvasFont& font, const float x, const float y, const CanvasColour colour, const std::string_view text) override {
        inner_.text(font, x + x_, y + y_, colour, text);
    }
    float text_width(const CanvasFont& font, const std::string_view text) override { return inner_.text_width(font, text); }
    float line_height(const CanvasFont& font) override { return inner_.line_height(font); }
    void scissor(const std::optional<CanvasRect>& rect) override {
        if (!rect) {
            inner_.scissor(std::nullopt);
            return;
        }
        inner_.scissor(CanvasRect{rect->x + x_, rect->y + y_, rect->w, rect->h});
    }

private:
    CanvasPainter& inner_;
    float x_, y_;
};

} // namespace

std::size_t TrainDisplays::draw_mod_canvas(Rml::Context& context, const std::span<const formats::CanvasCommand> commands, const float x,
                                           const float y, const float width, const float height, const std::string& folder) {
    if (commands.empty()) return 0;
    RmlPainter painter(context.GetRenderManager(), folder);
    ShiftedPainter shifted(painter, x, y);
    context.GetRenderManager().ResetState();
    const auto drawn = run_canvas(commands, shifted, width, height);
    context.GetRenderManager().ResetState();
    return drawn;
}

RmlRender* TrainDisplays::rml_render() noexcept {
    return ready() ? impl_->render.get() : nullptr;
}

std::uint64_t TrainDisplays::generation() const noexcept {
    return impl_->generation;
}

bool TrainDisplays::ready() const noexcept { return impl_->initialised && impl_->render && impl_->render->ready(); }

bool TrainDisplays::has_displays(const core::VirtualPath& shape) {
    if (!ready()) return false;
    if (impl_->any_mod_screens && impl_->any_mod_screens()) return true;
    if (impl_->reload_due) impl_->read_anew();
    return !impl_->displays_of(shape).displays.empty();
}

void TrainDisplays::add_overrides(const std::uint32_t car, const core::VirtualPath& shape, const renderer::RenderModel& model,
                                  const DisplayInputs& inputs, renderer::ModelRenderer& renderer, std::vector<renderer::TextureOverride>& out,
                                  const DisplayPlacing& placing) {
    if (!ready()) return;
    auto& impl = *impl_;
    if (impl.mod_screens) impl.mod_screens(car, model, renderer, out);
    if (impl.reload_due) impl.read_anew();
    const auto& found = impl.displays_of(shape);
    if (found.displays.empty()) return;
    const auto* rig = model.rig();
    for (std::size_t d = 0; d < found.displays.size(); ++d) {
        const auto& display = found.displays[d];
        const auto key = std::to_string(car) + '|' + shape.key() + '|' + std::to_string(d);
        auto& slot = impl.instances[key];
        if (!slot) {
            slot = std::make_unique<Impl::Instance>();
            auto& made = *slot;
            made.car = car;
            made.shape_key = shape.key();
            made.index = d;
            made.display = lower(display.name);
            made.name = display.name;
            made.rate = display.rate;
            made.glow = display.glow;
            made.offset = display.offset;
            if (display.plane) {
                made.placement = Placement::plane;
                const auto& p = *display.plane;
                made.corners[0] = {p[0], p[1], p[2]};
                made.corners[1] = {p[3], p[4], p[5]};
                made.corners[2] = {p[6], p[7], p[8]};
                made.corners[3] = made.corners[0] + (made.corners[2] - made.corners[1]);
                if (!display.matrix.empty()) {
                    if (rig) {
                        const auto wanted = lower(display.matrix);
                        for (std::size_t i = 0; i < rig->nodes.size(); ++i) {
                            if (lower(rig->nodes[i].name) == wanted) {
                                made.node = static_cast<std::int32_t>(i);
                                break;
                            }
                        }
                    }
                    if (made.node < 0)
                        std::cout << trf("displays: '%s' has no matrix '%s' for display '%s'", shape.str().c_str(), display.matrix.c_str(),
                                         display.name.c_str())
                                  << std::endl;
                }
            } else {
                made.placement = !display.rect ? Placement::whole : display.glow ? Placement::overlay : Placement::canvas;
                if (rig) {
                    for (std::size_t i = 0; i < rig->images.size(); ++i) {
                        const auto& name = rig->images[i];
                        const auto slash = name.find_last_of("/\\");
                        if (lower(slash == std::string::npos ? name : name.substr(slash + 1)) == display.image)
                            made.images.push_back(static_cast<std::uint32_t>(i));
                    }
                }
                if (made.images.empty()) {
                    std::cout << trf("displays: '%s' has no image '%s' for display '%s'", shape.str().c_str(), display.image.c_str(),
                                     display.name.c_str())
                              << std::endl;
                    made.broken = true;
                }
            }
        }
        auto& instance = *slot;
        if (instance.broken) {
            instance.seen = impl.frame; // kept, so the log tells it once
            continue;
        }
        if (instance.rebuild && instance.context) {
            impl.destroy(instance);
            instance.rebuild = false;
        }
        if (!instance.context) {
            // Over a part of an image: that part's place in it (its pixels
            // need the image's size), the image itself when lit.
            std::optional<Impl::ImageCopy> copy;
            std::uint32_t rect_w = 0, rect_h = 0;
            if (instance.placement == Placement::overlay || instance.placement == Placement::canvas) {
                const auto& r = *display.rect;
                const bool need_pixels = instance.placement == Placement::canvas || !display.rect_uv;
                if (need_pixels && rig) copy = impl.image_of(shape, rig->images[instance.images.front()]);
                if (need_pixels && !copy) {
                    std::cout << trf("displays: image '%s' of '%s' not read for display '%s'", display.image.c_str(), shape.str().c_str(),
                                     display.name.c_str())
                              << std::endl;
                    instance.broken = true;
                    continue;
                }
                if (display.rect_uv) {
                    instance.uv_rect = {r[0], r[1], r[2], r[3]};
                } else {
                    const float iw = static_cast<float>(copy->width), ih = static_cast<float>(copy->height);
                    instance.uv_rect = {r[0] / iw, r[1] / ih, r[2] / iw, r[3] / ih};
                }
                if (copy) {
                    rect_w = static_cast<std::uint32_t>(std::lround(instance.uv_rect.z * static_cast<float>(copy->width)));
                    rect_h = static_cast<std::uint32_t>(std::lround(instance.uv_rect.w * static_cast<float>(copy->height)));
                }
            }
            // Its size: the display's Size, else its part's pixels, else 512 x 256.
            const bool sized = display.width != 0 && display.height != 0;
            const bool by_part = !sized && rect_w > 0 && rect_h > 0 && rect_w <= 4096 && rect_h <= 4096;
            const std::uint32_t width = sized ? display.width : by_part ? rect_w : 512;
            const std::uint32_t height = sized ? display.height : by_part ? rect_h : 256;
            instance.width = width;
            instance.height = height;
            if (!impl.build(instance, display, found, width, height)) {
                impl.destroy(instance);
                instance.broken = true;
                continue;
            }
            if (instance.placement == Placement::canvas) {
                const auto& r = instance.uv_rect;
                const auto x = static_cast<std::uint32_t>(std::lround(r.x * static_cast<float>(copy->width)));
                const auto y = static_cast<std::uint32_t>(std::lround(r.y * static_cast<float>(copy->height)));
                if (!impl.render->set_canvas(instance.target, copy->width, copy->height, copy->pixels, x, y, (std::max)(rect_w, 1u),
                                             (std::max)(rect_h, 1u))) {
                    std::cout << trf("displays: image '%s' of '%s' not read for display '%s'", display.image.c_str(), shape.str().c_str(),
                                     display.name.c_str())
                              << std::endl;
                    impl.destroy(instance);
                    instance.broken = true;
                    continue;
                }
            }
            instance.texture = renderer.wrap_texture(impl.render->target_view(instance.target));
            instance.drawn_at = -1e9;
            if ((instance.placement == Placement::overlay || instance.placement == Placement::canvas) && rig && impl.told_built < 20) {
                if (const auto c = impl.part_corners(instance, shape, *rig)) {
                    std::cout << trf("displays: the part of the image for display '%s' lies at Plane ( %.4f %.4f %.4f  %.4f %.4f %.4f  %.4f %.4f %.4f )",
                                     display.name.c_str(), (*c)[0].x, (*c)[0].y, (*c)[0].z, (*c)[1].x, (*c)[1].y, (*c)[1].z, (*c)[2].x,
                                     (*c)[2].y, (*c)[2].z)
                              << std::endl;
                } else {
                    std::cout << trf("displays: the part of the image for display '%s' is not all on the shape's faces", display.name.c_str())
                              << std::endl;
                }
            }
            if (impl.told_built++ < 20)
                std::cout << trf("displays: '%s' of car %u on '%s', %ux%u", display.name.c_str(), car, shape.str().c_str(), width, height)
                          << std::endl;
        }
        instance.inputs = inputs;
        instance.seen = impl.frame;
        instance.clickable = placing.clickable;
        // The mouse finds a display over an image on its triangles as posed.
        if (placing.clickable && rig && (instance.placement == Placement::whole || instance.placement == Placement::canvas)) {
            instance.worlds = node_worlds(*rig, placing.adjustments);
        } else {
            instance.worlds.clear();
        }
        if (!instance.texture) continue;
        if (instance.placement == Placement::whole || instance.placement == Placement::canvas) {
            const bool unlit = instance.placement == Placement::whole && instance.glow;
            for (const auto image : instance.images) out.push_back({.image = image, .texture = instance.texture, .unlit = unlit});
            continue;
        }
        impl.place(instance, rig, shape, placing);
        if (placing.surfaces && !instance.surface.empty())
            placing.surfaces->push_back({.view = impl.render->target_view(instance.target), .vertices = instance.surface, .glow = instance.glow});
    }
}

void TrainDisplays::set_value(const std::uint32_t car, const std::string_view display, const std::string_view key, DisplayValue value) {
    auto& impl = *impl_;
    const auto name = lower(display);
    const std::string variable(key);
    // The DLLs send theirs every step: only a change goes further.
    auto& values = impl.dll_values[car][name];
    if (const auto found = values.find(variable); found != values.end() && same(found->second, value)) return;
    values[variable] = value;
    for (auto& [instance_key, instance] : impl.instances) {
        if (instance->car != car || instance->display != name) continue;
        impl.set_own(*instance, variable, value);
    }
}

void TrainDisplays::set_list_size(const std::uint32_t car, const std::string_view display, const std::string_view list, std::size_t size) {
    auto& impl = *impl_;
    size = (std::min)(size, list_rows_max);
    const auto name = lower(display);
    const std::string key(list);
    auto& kept = impl.dll_lists[car][name][key];
    if (kept.rows.size() == size) return;
    kept.rows.resize(size);
    for (auto& [instance_key, instance] : impl.instances) {
        if (instance->car != car || instance->display != name) continue;
        const bool had = instance->lists.contains(key);
        instance->lists[key].rows.resize(size);
        if (!instance->context) continue;
        if (had && instance->bound.contains(key)) {
            instance->model.DirtyVariable(key);
        } else {
            instance->rebuild = true;
        }
    }
}

void TrainDisplays::set_list_value(const std::uint32_t car, const std::string_view display, const std::string_view list, const std::size_t index,
                                   const std::string_view field, DisplayValue value) {
    if (index >= list_rows_max) return;
    auto& impl = *impl_;
    const auto name = lower(display);
    const std::string key(list), field_name(field);
    auto& kept = impl.dll_lists[car][name][key];
    if (kept.rows.size() <= index) kept.rows.resize(index + 1);
    auto& slot = kept.rows[index].fields[field_name];
    if (same(slot, value)) return;
    slot = value;
    for (auto& [instance_key, instance] : impl.instances) {
        if (instance->car != car || instance->display != name) continue;
        const bool had = instance->lists.contains(key);
        auto& rows = instance->lists[key].rows;
        if (rows.size() <= index) rows.resize(index + 1);
        rows[index].fields[field_name] = value;
        if (!instance->context) continue;
        if (had && instance->bound.contains(key)) {
            instance->model.DirtyVariable(key);
        } else {
            instance->rebuild = true;
        }
    }
}

void TrainDisplays::set_canvas(const std::uint32_t car, const std::string_view display, std::vector<formats::CanvasCommand> commands) {
    auto& impl = *impl_;
    const auto name = lower(display);
    if (commands.size() > formats::canvas_max_commands) commands.resize(formats::canvas_max_commands);
    for (auto& [instance_key, instance] : impl.instances) {
        if (instance->car == car && instance->display == name) instance->dll_canvas = commands;
    }
    impl.dll_canvases[car][name] = std::move(commands);
}

void TrainDisplays::forget(const std::uint32_t car) {
    auto& impl = *impl_;
    impl.dll_values.erase(car);
    impl.dll_lists.erase(car);
    impl.dll_canvases.erase(car);
    for (auto it = impl.instances.begin(); it != impl.instances.end();) {
        if (it->second->car == car) {
            impl.destroy(*it->second);
            it = impl.instances.erase(it);
        } else {
            ++it;
        }
    }
}

void TrainDisplays::render(const WGPUCommandEncoder encoder) {
    auto& impl = *impl_;
    impl.drawn_last = 0;
    if (!ready()) return;
    const double now = impl.system->GetElapsedTime();
    if (impl.watch && now - impl.watched_at >= 1.0) {
        impl.watched_at = now;
        std::size_t signature = 0;
        for (const auto& [key, found] : impl.shapes) {
            for (const auto& file : found.files) {
                const auto text = impl.vfs.read(file);
                signature = signature * 1000003u ^ std::hash<std::string>{}(file.key() + '\n' + text.value_or(std::string{}));
            }
        }
        if (impl.watched_signature != 0 && signature != impl.watched_signature) {
            std::cout << tr("displays: their files changed, read anew") << std::endl;
            reload();
        }
        impl.watched_signature = signature;
    }
    for (auto it = impl.instances.begin(); it != impl.instances.end();) {
        auto& instance = *it->second;
        // Not drawn for a while (the car far away, the cab left): let go.
        if (impl.frame - instance.seen > 600) {
            impl.destroy(instance);
            it = impl.instances.erase(it);
            continue;
        }
        ++it;
        if (!instance.context || instance.seen + 1 < impl.frame) continue;
        if (now - instance.drawn_at < 1.0 / static_cast<double>(instance.rate) - 1e-4) continue;
        instance.drawn_at = now;
        // Its script first: what it sets its document shows this drawing.
        const auto shape = impl.shapes.find(instance.shape_key);
        impl.draw_script(instance, now);
        // The built-in variables that changed.
        for (const char* name : builtin_names) {
            if (!instance.bound.contains(name) || instance.values.contains(name)) continue;
            auto value = builtin(instance.inputs, name);
            auto& shown = instance.shown_builtins[name];
            if (same(shown, value)) continue;
            shown = std::move(value);
            instance.model.DirtyVariable(name);
        }
        instance.context->Update();
        impl.render->begin(instance.target);
        instance.context->Render();
        if (!instance.dll_canvas.empty() || !instance.script_canvas.empty()) {
            const std::string folder = shape == impl.shapes.end() ? std::string{} : shape->second.folder;
            RmlPainter painter(instance.context->GetRenderManager(), folder);
            const float w = static_cast<float>(instance.width), h = static_cast<float>(instance.height);
            instance.context->GetRenderManager().ResetState();
            run_canvas(instance.dll_canvas, painter, w, h);
            run_canvas(instance.script_canvas, painter, w, h);
            instance.context->GetRenderManager().ResetState();
        }
        impl.render->end();
        ++impl.drawn_last;
    }
    impl.render->encode(encoder);
    ++impl.frame;
}

std::optional<DisplayHit> TrainDisplays::pick(const std::uint32_t car, const core::VirtualPath& shape, const glm::vec3& origin,
                                              const glm::vec3& direction, const float reach) {
    if (!ready()) return std::nullopt;
    auto& impl = *impl_;
    const auto key = shape.key();
    std::optional<DisplayHit> best;
    const float length = glm::length(direction);
    if (length <= 0.0f) return std::nullopt;
    const glm::vec3 along = direction / length;
    for (auto& [instance_key, slot] : impl.instances) {
        auto& instance = *slot;
        if (instance.car != car || instance.shape_key != key || !instance.clickable || !instance.context || instance.seen + 2 < impl.frame)
            continue;
        const auto consider = [&](const float t, const glm::vec2 uv) {
            if (t > reach || (best && t >= best->distance)) return;
            const auto point = impl.document_point(instance, uv);
            if (!point) return;
            best = DisplayHit{.instance = instance_key, .display = instance.name, .distance = t, .x = point->x, .y = point->y};
        };
        if (instance.placement == Placement::plane || instance.placement == Placement::overlay) {
            for (std::size_t k = 0; k + 2 < instance.surface.size(); k += 3) {
                const auto& a = instance.surface[k];
                const auto& b = instance.surface[k + 1];
                const auto& c = instance.surface[k + 2];
                const auto hit = ray_triangle(origin, along, a.position, b.position, c.position);
                if (!hit) continue;
                const auto [t, u, v] = *hit;
                const glm::vec2 uv = a.uv * (1.0f - u - v) + b.uv * u + c.uv * v;
                // The surface's UV is the display's already.
                if (t > reach || (best && t >= best->distance) || uv.x < 0.0f || uv.y < 0.0f || uv.x > 1.0f || uv.y > 1.0f) continue;
                best = DisplayHit{.instance = instance_key,
                                  .display = instance.name,
                                  .distance = t,
                                  .x = uv.x * static_cast<float>(instance.width),
                                  .y = uv.y * static_cast<float>(instance.height)};
            }
            continue;
        }
        // Over an image: its triangles as posed last frame.
        const auto& found = impl.geometry_of(shape);
        for (const auto image : instance.images) {
            const auto it = found.by_image.find(image);
            if (it == found.by_image.end()) continue;
            for (const auto& triangle : it->second) {
                const glm::mat4 world = triangle.node >= 0 && static_cast<std::size_t>(triangle.node) < instance.worlds.size()
                                            ? instance.worlds[static_cast<std::size_t>(triangle.node)]
                                            : glm::mat4{1.0f};
                const auto corner = [&](const int c) { return glm::vec3(world * glm::vec4(triangle.position[static_cast<std::size_t>(c)], 1.0f)); };
                const auto hit = ray_triangle(origin, along, corner(0), corner(1), corner(2));
                if (!hit) continue;
                const auto [t, u, v] = *hit;
                consider(t, triangle.uv[0] * (1.0f - u - v) + triangle.uv[1] * u + triangle.uv[2] * v);
            }
        }
    }
    return best;
}

bool TrainDisplays::hover(const std::optional<DisplayHit>& hit) {
    auto& impl = *impl_;
    Impl::Instance* now = nullptr;
    if (hit) {
        if (const auto it = impl.instances.find(hit->instance); it != impl.instances.end() && it->second->context) now = it->second.get();
    }
    if (impl.hovered && impl.hovered != now && impl.hovered->context) impl.hovered->context->ProcessMouseLeave();
    impl.hovered = now;
    if (!now) return false;
    now->context->ProcessMouseMove(static_cast<int>(hit->x), static_cast<int>(hit->y), 0);
    // A button under it: an element (or one it lies in) with a click's handler.
    for (auto* element = now->context->GetHoverElement(); element; element = element->GetParentNode()) {
        if (element->HasAttribute("data-event-click") || element->HasAttribute("data-event-mousedown")) return true;
    }
    return false;
}

void TrainDisplays::press() {
    auto& impl = *impl_;
    if (impl.hovered && impl.hovered->context) impl.hovered->context->ProcessMouseButtonDown(0, 0);
}

void TrainDisplays::release() {
    auto& impl = *impl_;
    if (impl.hovered && impl.hovered->context) impl.hovered->context->ProcessMouseButtonUp(0, 0);
}

bool TrainDisplays::click(const std::uint32_t car, const std::string_view display, const float x, const float y) {
    auto& impl = *impl_;
    const auto name = lower(display);
    for (auto& [key, instance] : impl.instances) {
        if (instance->car != car || instance->display != name || !instance->context) continue;
        instance->context->Update();
        instance->context->ProcessMouseMove(static_cast<int>(x), static_cast<int>(y), 0);
        instance->context->ProcessMouseButtonDown(0, 0);
        instance->context->ProcessMouseButtonUp(0, 0);
        instance->context->ProcessMouseLeave();
        return true;
    }
    return false;
}

std::vector<DisplayEvent> TrainDisplays::take_events() {
    std::vector<DisplayEvent> out;
    out.swap(impl_->events);
    return out;
}

void TrainDisplays::reload() { impl_->reload_due = true; }

void TrainDisplays::Impl::read_anew() {
    reload_due = false;
    for (auto& [key, instance] : instances) destroy(*instance);
    instances.clear();
    shapes.clear();
    geometry.clear();
    hovered = nullptr;
    Rml::Factory::ClearStyleSheetCache();
    Rml::Factory::ClearTemplateCache();
    Rml::ReleaseTextures(render.get());
    system->reset_told();
    told_built = 0;
    told_scripts = 0;
    watched_signature = 0;
}

void TrainDisplays::set_watch(const bool on) noexcept { impl_->watch = on; }

bool TrainDisplays::watching() const noexcept { return impl_->watch; }

std::size_t TrainDisplays::alive() const noexcept { return impl_->instances.size(); }

std::size_t TrainDisplays::drawn() const noexcept { return impl_->drawn_last; }

} // namespace openrts::viewer
#endif
