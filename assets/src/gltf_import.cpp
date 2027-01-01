// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/assets/gltf_import.hpp>

#define CGLTF_IMPLEMENTATION
#if defined(_MSC_VER)
#pragma warning(push, 0)
#endif
#include <cgltf.h>
#if defined(_MSC_VER)
#pragma warning(pop)
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <limits>
#include <map>

#include <openrts/assets/texture.hpp>
#include <openrts/core/json5.hpp>
#include <memory>
#include <optional>
#include <set>

#include <openrts/anim/clip.hpp>
#include <openrts/core/json5.hpp>

#include "affine.hpp"
#include "model_builder.hpp"

namespace openrts::assets {

namespace {

using detail::Affine;

constexpr double frames_per_second = 30.0;

// Past these a file is taken for a damaged one: its parts to draw, its keys.
constexpr std::size_t most_draws = 500'000, most_keys = 5'000'000;

// cgltf's files through the caller's reader (the VFS, the project's folder).
cgltf_result read_file(const cgltf_memory_options*, const cgltf_file_options* file, const char* path, cgltf_size* size, void** data) {
    const auto* reader = static_cast<const GltfFileReader*>(file->user_data);
    if (!reader || !*reader) return cgltf_result_file_not_found;
    const auto bytes = (*reader)(path);
    if (!bytes) return cgltf_result_file_not_found;
    // `*size`: what the glTF says it holds, and what is read of it.
    if (bytes->size() < *size) return cgltf_result_data_too_short;
    void* copy = std::malloc(bytes->empty() ? 1 : bytes->size());
    if (!copy) return cgltf_result_out_of_memory;
    if (!bytes->empty()) std::memcpy(copy, bytes->data(), bytes->size());
    *size = bytes->size();
    *data = copy;
    return cgltf_result_success;
}

void release_file(const cgltf_memory_options*, const cgltf_file_options*, void* data) {
    std::free(data);
}

std::optional<std::string> base64(std::string_view text) {
    static constexpr auto value = [](const char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '+' || c == '-') return 62;
        if (c == '/' || c == '_') return 63;
        return -1;
    };
    std::string out;
    out.reserve(text.size() / 4 * 3);
    std::uint32_t bits = 0;
    int count = 0;
    for (const char c : text) {
        if (c == '=' || c == '\r' || c == '\n' || c == ' ') continue;
        const int v = value(c);
        if (v < 0) return std::nullopt;
        bits = bits << 6 | static_cast<std::uint32_t>(v);
        count += 6;
        if (count >= 8) {
            count -= 8;
            out.push_back(static_cast<char>((bits >> count) & 0xFFu));
        }
    }
    return out;
}

// A string of the file with its JSON escapes undone, which cgltf leaves:
// Blender writes every letter past ASCII as one.
std::string unescaped(const char* text) {
    std::string out;
    if (!text) return out;
    const auto unit = [](const char* at) { // \uXXXX: its number, -1 none
        int value = 0;
        for (int i = 0; i < 4; ++i) {
            const int digit = cgltf_unhex(at[i]);
            if (digit < 0) return -1;
            value = value * 16 + digit;
        }
        return value;
    };
    for (const char* at = text; *at; ++at) {
        if (*at != '\\' || !at[1]) {
            out += *at;
            continue;
        }
        switch (*++at) {
        case 'b': out += '\b'; break;
        case 'f': out += '\f'; break;
        case 'n': out += '\n'; break;
        case 'r': out += '\r'; break;
        case 't': out += '\t'; break;
        case 'u': {
            auto code = unit(at + 1);
            if (code < 0) break;
            at += 4;
            if (code >= 0xD800 && code < 0xDC00 && at[1] == '\\' && at[2] == 'u') {
                if (const auto low = unit(at + 3); low >= 0xDC00 && low < 0xE000) {
                    code = 0x10000 + ((code - 0xD800) << 10) + (low - 0xDC00);
                    at += 6;
                }
            }
            if (code >= 0xD800 && code < 0xE000) code = 0xFFFD; // half a pair
            if (code < 0x80) {
                if (code) out += static_cast<char>(code);
            } else if (code < 0x800) {
                out += static_cast<char>(0xC0 | code >> 6);
                out += static_cast<char>(0x80 | (code & 0x3F));
            } else if (code < 0x10000) {
                out += static_cast<char>(0xE0 | code >> 12);
                out += static_cast<char>(0x80 | (code >> 6 & 0x3F));
                out += static_cast<char>(0x80 | (code & 0x3F));
            } else {
                out += static_cast<char>(0xF0 | code >> 18);
                out += static_cast<char>(0x80 | (code >> 12 & 0x3F));
                out += static_cast<char>(0x80 | (code >> 6 & 0x3F));
                out += static_cast<char>(0x80 | (code & 0x3F));
            }
            break;
        }
        default: out += *at; break; // a quote, a slash
        }
    }
    return out;
}

std::string text_or(const char* text, std::string other) {
    const auto own = unescaped(text);
    return own.empty() ? std::move(other) : detail::as_utf8(own);
}

// The extensions a file may require: drawn, or drawn well enough without
// (a surface's finer looks, an image's other kinds, which are said).
bool can_draw(const std::string_view extension) {
    for (const std::string_view known : {"KHR_texture_transform", "KHR_mesh_quantization", "KHR_texture_basisu", "EXT_texture_webp", "KHR_lights_punctual",
                                         "KHR_xmp_json_ld"})
        if (extension == known) return true;
    return extension.starts_with("KHR_materials_");
}

// --- the numbers ------------------------------------------------------------

// `count` elements lie in the view, each `stride` after the last: cgltf
// reads without looking.
bool fits(const cgltf_buffer_view* view, const cgltf_size offset, const cgltf_size stride, const cgltf_size element, const cgltf_size count) {
    if (count == 0) return true;
    if (!view || !view->buffer || !view->buffer->data || view->offset > view->buffer->size || view->size > view->buffer->size - view->offset) return false;
    if (element == 0 || offset > view->size || element > view->size - offset) return false;
    return count == 1 || (stride > 0 && count - 1 <= (view->size - offset - element) / stride);
}

// The most elements an accessor may have, and one with no bytes behind it (a
// sparse one's zeros).
constexpr cgltf_size most_elements = cgltf_size{1} << 25, most_zeros = cgltf_size{1} << 21;

// Whether an accessor's bytes, its sparse ones too, lie in their buffers.
bool sound(const cgltf_accessor& a) {
    const auto element = cgltf_calc_size(a.type, a.component_type);
    if (element == 0 || a.count > most_elements * 4) return false;
    if (a.buffer_view ? !fits(a.buffer_view, a.offset, a.stride, element, a.count) : a.count > most_zeros) return false;
    if (!a.is_sparse) return true;
    const auto& s = a.sparse;
    const auto index = cgltf_component_size(s.indices_component_type);
    return s.count <= a.count && fits(s.indices_buffer_view, s.indices_byte_offset, index, index, s.count)
        && fits(s.values_buffer_view, s.values_byte_offset, element, element, s.count);
}

// An accessor's numbers, all of its elements one after another (`each`: how
// many of an element); empty when it is not there, has another number of
// them than `wanted` or lies out of its buffer.
std::vector<float> numbers(const cgltf_accessor* a, const std::initializer_list<cgltf_size> wanted, cgltf_size& each) {
    each = a ? cgltf_num_components(a->type) : 0;
    if (!a || a->count == 0 || a->count > most_elements || std::find(wanted.begin(), wanted.end(), each) == wanted.end()) return {};
    if (!sound(*a) || (!a->buffer_view && !a->is_sparse)) return {};
    const auto element = cgltf_calc_size(a->type, a->component_type);
    std::vector<float> out(a->count * each, 0.0f);
    if (a->buffer_view) {
        const auto* from = cgltf_buffer_view_data(a->buffer_view) + a->offset;
        for (cgltf_size i = 0; i < a->count; ++i)
            if (!cgltf_element_read_float(from + i * a->stride, a->type, a->component_type, a->normalized, out.data() + i * each, each)) return {};
    }
    if (a->is_sparse) {
        const auto& s = a->sparse;
        const auto index = cgltf_component_size(s.indices_component_type);
        if (s.count) {
            const auto* where = cgltf_buffer_view_data(s.indices_buffer_view) + s.indices_byte_offset;
            const auto* from = cgltf_buffer_view_data(s.values_buffer_view) + s.values_byte_offset;
            for (cgltf_size i = 0; i < s.count; ++i) {
                const auto at = cgltf_component_read_index(where + i * index, s.indices_component_type);
                if (at >= a->count) return {};
                if (!cgltf_element_read_float(from + i * element, a->type, a->component_type, a->normalized, out.data() + at * each, each)) return {};
            }
        }
    }
    return out;
}

std::vector<float> numbers(const cgltf_accessor* a, const cgltf_size wanted) {
    cgltf_size each = 0;
    return numbers(a, {wanted}, each);
}

// The last accessor read for one use: primitives often share theirs.
struct Numbers {
    const cgltf_accessor* of = nullptr;
    cgltf_size each = 0;
    std::vector<float> values;

    const std::vector<float>& read(const cgltf_accessor* a, const std::initializer_list<cgltf_size> wanted) {
        if (a != of) {
            values = numbers(a, wanted, each);
            of = a;
        }
        return values;
    }
};

// --- the animations -----------------------------------------------------------

// What a sampler gives over time: `each` numbers of a key.
struct Track {
    std::vector<float> times, values;
    cgltf_size each = 0;
    cgltf_interpolation_type kind = cgltf_interpolation_type_linear;
    double fps = frames_per_second;

    [[nodiscard]] bool empty() const { return times.empty(); }
    [[nodiscard]] std::array<double, 4> key(const std::size_t i, const std::size_t part) const {
        std::array<double, 4> out{0.0, 0.0, 0.0, 0.0};
        const auto at = (kind == cgltf_interpolation_type_cubic_spline ? i * 3 + part : i) * each;
        for (std::size_t k = 0; k < each; ++k) out[k] = values[at + k];
        return out;
    }
    [[nodiscard]] std::array<double, 4> at(const double time) const {
        const auto next = static_cast<std::size_t>(std::upper_bound(times.begin(), times.end(), static_cast<float>(time)) - times.begin());
        std::array<double, 4> out;
        if (next == 0 || next == times.size() || kind == cgltf_interpolation_type_step) {
            out = key(next == 0 ? 0 : next - 1, 1);
        } else {
            const auto before = next - 1;
            const double length = double{times[next]} - times[before];
            const double t = length > 0.0 ? (time - times[before]) / length : 0.0;
            const auto a = key(before, 1);
            auto b = key(next, 1);
            if (kind == cgltf_interpolation_type_cubic_spline) {
                const auto leaving = key(before, 2), coming = key(next, 0);
                const double t2 = t * t, t3 = t2 * t;
                for (std::size_t k = 0; k < 4; ++k)
                    out[k] = (2 * t3 - 3 * t2 + 1) * a[k] + length * (t3 - 2 * t2 + t) * leaving[k] + (-2 * t3 + 3 * t2) * b[k] + length * (t3 - t2) * coming[k];
            } else {
                double wa = 1.0 - t, wb = t;
                if (each == 4) { // a turn, the short way round
                    double cosine = a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3];
                    if (cosine < 0.0) {
                        cosine = -cosine;
                        for (auto& x : b) x = -x;
                    }
                    if (cosine < 0.9995) {
                        const double angle = std::acos(cosine), sine = std::sin(angle);
                        wa = std::sin((1.0 - t) * angle) / sine;
                        wb = std::sin(t * angle) / sine;
                    }
                }
                for (std::size_t k = 0; k < 4; ++k) out[k] = wa * a[k] + wb * b[k];
            }
        }
        if (each == 4) {
            const double size = std::sqrt(out[0] * out[0] + out[1] * out[1] + out[2] * out[2] + out[3] * out[3]);
            if (!(size > 1e-9)) return {0.0, 0.0, 0.0, 1.0};
            for (auto& x : out) x /= size;
        }
        return out;
    }
    // The frames it needs, each with its own time: openRTS goes straight
    // from key to key, so a step is held until the frame before the next
    // and a curve taken frame by frame.
    void frames(std::map<std::uint32_t, double>& into) const {
        const auto frame = [this](const double time) { return static_cast<std::uint32_t>(std::lround(time * fps)); };
        for (std::size_t i = 0; i < times.size(); ++i) {
            if (i > 0 && kind == cgltf_interpolation_type_step && frame(times[i]) > frame(times[i - 1]) + 1)
                into.emplace(frame(times[i]) - 1, (std::max)(double{times[i - 1]}, (frame(times[i]) - 1) / fps));
            if (i > 0 && kind == cgltf_interpolation_type_cubic_spline)
                for (auto between = frame(times[i - 1]) + 1; between < frame(times[i]); ++between) into.emplace(between, between / fps);
            into[frame(times[i])] = times[i];
        }
    }
};

// --- the bones ------------------------------------------------------------------

[[nodiscard]] anim::Matrix34 matrix34(const Affine& a) {
    anim::Matrix34 out;
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 4; ++c) out.rows[r][c] = static_cast<float>(a.m[r][c]) + 0.0f;
    return out;
}

// The keys of a clip's track as the model has them: `made` turns what the
// file says at a time into it. A curve is taken 60 times a second, a wide
// turn between two keys in parts (openRTS goes straight from key to key).
template <class Value, class Made>
void keys_of(const Track& track, const double start, std::vector<float>& times, std::vector<Value>& values, const Made& made) {
    const auto put = [&](const double time) {
        times.push_back(static_cast<float>(time - start));
        values.push_back(made(track.at(time)));
    };
    for (std::size_t i = 0; i < track.times.size(); ++i) {
        if (i > 0 && track.kind != cgltf_interpolation_type_step) {
            const double from = track.times[i - 1], length = double{track.times[i]} - from;
            int parts = 1;
            if (track.kind == cgltf_interpolation_type_cubic_spline) {
                parts = std::clamp(static_cast<int>(std::ceil(length * 60.0)), 1, 4096);
            } else if (track.each == 4) {
                const auto a = track.key(i - 1, 1), b = track.key(i, 1);
                const double cosine = std::abs(a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3]);
                parts = std::clamp(static_cast<int>(std::ceil(std::acos((std::min)(cosine, 1.0)) / 0.12)), 1, 32);
            }
            for (int k = 1; k < parts; ++k) put(from + length * k / parts);
        }
        // Two keys at one time: the later one.
        if (!times.empty() && times.back() >= static_cast<float>(track.times[i] - start)) {
            values.back() = made(track.key(i, 1));
            continue;
        }
        put(track.times[i]);
    }
}

// What an animation's `extras` say of it: { loop, stride, events: [{ name,
// time }], curves: { name: [[time, value], ...] } }. False: nothing of loop.
bool extras_of(const char* json, anim::RawClip& clip) {
    if (!json || !*json) return false;
    const auto parsed = core::json5::parse(json);
    if (!parsed.ok() || !parsed.value->is_object()) return false;
    const auto& extras = *parsed.value;
    if (const auto* stride = extras.find("stride"); stride && stride->is_number() && std::isfinite(stride->number)) clip.stride = static_cast<float>(std::abs(stride->number));
    if (const auto* events = extras.find("events"); events && events->is_array())
        for (const auto& item : events->items) {
            const auto* name = item.is_object() ? item.find("name") : nullptr;
            const auto* time = item.is_object() ? item.find("time") : nullptr;
            if (name && name->is_string() && time && time->is_number() && std::isfinite(time->number)) clip.events.push_back({name->string, static_cast<float>(time->number)});
        }
    if (const auto* curves = extras.find("curves"); curves && curves->is_object())
        for (const auto& [name, keys] : curves->members) {
            if (!keys.is_array()) continue;
            anim::ClipCurve curve{.name = name};
            for (const auto& key : keys.items) {
                if (!key.is_array() || key.items.size() != 2 || !key.items[0].is_number() || !key.items[1].is_number()) continue;
                const auto time = static_cast<float>(key.items[0].number);
                if (!std::isfinite(time) || (!curve.times.empty() && time <= curve.times.back())) continue;
                curve.times.push_back(time);
                curve.values.push_back(static_cast<float>(key.items[1].number));
            }
            if (!curve.times.empty()) clip.curves.push_back(std::move(curve));
        }
    if (const auto* loop = extras.find("loop"); loop && loop->is_boolean()) {
        clip.loop = loop->boolean;
        return true;
    }
    return false;
}

// Whether a clip ends as it begins (but for a way over the ground): it is
// meant to go round.
[[nodiscard]] bool goes_round(const anim::Clip& clip, const std::vector<anim::Joint>& joints) {
    std::vector<anim::Transform> first(joints.size()), last(joints.size());
    for (std::size_t i = 0; i < joints.size(); ++i) first[i] = last[i] = joints[i].rest;
    clip.sample(0.0f, first);
    clip.sample(clip.duration, last);
    for (const auto& track : clip.tracks) {
        const auto& a = first[track.joint];
        const auto& b = last[track.joint];
        if (std::abs(glm::dot(a.turn, b.turn)) < 0.9986f) return false; // 6 degrees
        if (std::abs(a.move.y - b.move.y) > 0.05f) return false;
    }
    return true;
}

Track track_of(const cgltf_animation_sampler& sampler, const cgltf_size each, const double fps = frames_per_second) {
    Track out;
    out.each = each;
    out.fps = fps;
    out.kind = sampler.interpolation;
    if (sampler.interpolation != cgltf_interpolation_type_linear && sampler.interpolation != cgltf_interpolation_type_step
        && sampler.interpolation != cgltf_interpolation_type_cubic_spline)
        return {};
    out.times = numbers(sampler.input, 1);
    out.values = numbers(sampler.output, each);
    const std::size_t parts = out.kind == cgltf_interpolation_type_cubic_spline ? 3 : 1;
    if (out.times.empty() || out.values.size() < out.times.size() * parts * each) return {};
    // Times going on, within a day; numbers that are numbers.
    for (std::size_t i = 0; i < out.times.size(); ++i)
        if (!(out.times[i] >= 0.0f && out.times[i] < 86400.0f) || (i > 0 && out.times[i] < out.times[i - 1])) return {};
    for (const float v : out.values)
        if (!std::isfinite(v)) return {};
    return out;
}

} // namespace

GltfImport import_gltf(const std::string_view bytes, const std::string_view name, const GltfFileReader& read, const GltfImportOptions& options) {
    GltfImport out;
    Model& m = out.model;
    m.origin.importer = "gltf";
    m.origin.importer_version = gltf_importer_version;

    // Its buffers' files, noted as they are read (ModelImport::files).
    const GltfFileReader reader = [&](const std::string_view file) {
        auto found = read ? read(file) : std::nullopt;
        out.files.push_back({.name = std::string(file), .found = found.has_value(), .read = true});
        return found;
    };
    cgltf_options parse_options{};
    parse_options.file.read = &read_file;
    parse_options.file.release = &release_file;
    parse_options.file.user_data = const_cast<GltfFileReader*>(&reader);
    cgltf_data* parsed = nullptr;
    if (const auto result = cgltf_parse(&parse_options, bytes.data(), bytes.size(), &parsed); result != cgltf_result_success) {
        detail::fail(out, result == cgltf_result_data_too_short ? ImportText::cut_short
                              : result == cgltf_result_out_of_memory ? ImportText::too_big
                                                                     : ImportText::not_gltf);
        return out;
    }
    const std::unique_ptr<cgltf_data, decltype(&cgltf_free)> data(parsed, &cgltf_free);
    // Extensions it cannot draw without: the file is not taken.
    for (cgltf_size i = 0; i < data->extensions_required_count; ++i) {
        const std::string extension = data->extensions_required[i] ? data->extensions_required[i] : "";
        if (can_draw(extension)) continue;
        const bool packed = extension == "KHR_draco_mesh_compression" || extension == "EXT_meshopt_compression" || extension == "KHR_meshopt_compression";
        detail::fail(out, packed ? ImportText::needs_unpacked : ImportText::needs_extension, {extension});
        return out;
    }
    const std::string file_name(name);
    for (cgltf_size i = 0; i < data->buffers_count; ++i)
        if (data->buffers[i].uri) cgltf_decode_string(data->buffers[i].uri);
    if (const auto result = cgltf_load_buffers(&parse_options, data.get(), file_name.c_str()); result != cgltf_result_success) {
        std::string missing;
        for (cgltf_size i = 0; i < data->buffers_count && missing.empty(); ++i)
            if (!data->buffers[i].data && data->buffers[i].uri) missing = std::string(detail::file_part(data->buffers[i].uri));
        if (result == cgltf_result_file_not_found && !missing.empty()) detail::fail(out, ImportText::file_missing, {missing});
        else detail::fail(out, ImportText::cut_short);
        return out;
    }
    // cgltf counts through the indices itself: only when they are all there.
    if (!std::all_of(data->accessors, data->accessors + data->accessors_count, sound) || cgltf_validate(data.get()) != cgltf_result_success)
        say(out.warnings, ImportText::breaks_rules);

    // glTF's axes and metres to MSTS's: x to the right, y up, z away from
    // the front; a file that breaks the rule and has z up told by the settings.
    out.unit = options.unit > 0.0f ? options.unit : 1.0f;
    out.up = options.up == UpAxis::z ? UpAxis::z : UpAxis::y;
    const double scale = options.unit > 0.0f ? double{options.unit} * options.scale : double{options.scale};
    Affine axes;
    axes.m[0][0] = scale;
    if (out.up == UpAxis::z) {
        axes.m[1][1] = 0.0;
        axes.m[1][2] = scale;
        axes.m[2][2] = 0.0;
        axes.m[2][1] = options.mirror_z ? scale : -scale;
    } else {
        axes.m[1][1] = scale;
        axes.m[2][2] = options.mirror_z ? -scale : scale;
    }
    const auto axes_back = inverse(axes);
    if (!axes_back) {
        detail::fail(out, ImportText::damaged);
        return out;
    }

    // The default scene's nodes, parents before children.
    const cgltf_scene* scene = data->scene ? data->scene : (data->scenes_count ? &data->scenes[0] : nullptr);
    // The scene's own data (openRTS's shape export): its distance levels and
    // image table.
    std::vector<float> file_lod_distances;
    std::vector<std::string> exported_image_table;
    bool openrts_scene = false;
    bool openrts_empty = false;
    if (scene && scene->extras.data) {
        if (auto parsed = core::json5::parse(scene->extras.data); parsed.ok()) {
            if (const auto* orts = parsed.value->find("openrts"); orts) {
                if (const auto* shape = orts->find("shape"); shape && shape->is_string()) openrts_scene = true;
                if (const auto* empty = orts->find("empty"); empty && empty->is_boolean() && empty->boolean) openrts_empty = true;
                if (const auto* list = orts->find("lod_distances"); list && list->is_array()) {
                    for (const auto& value : list->items)
                        if (value.is_number() && std::isfinite(value.number) && value.number >= 0.0 && value.number <= 1e9)
                            file_lod_distances.push_back(static_cast<float>(value.number));
                }
                if (const auto* list = orts->find("image_table"); list && list->is_array()) {
                    for (const auto& value : list->items) {
                        if (!value.is_string()) continue;
                        std::string image = value.string;
                        std::replace(image.begin(), image.end(), '\\', '/');
                        exported_image_table.push_back(std::move(image));
                    }
                }
            }
        }
    }
    if (openrts_empty) {
        m.origin.importer = "gltf";
        m.origin.importer_version = gltf_importer_version;
        detail::complete_model(out, options);
        return out;
    }
    if (!exported_image_table.empty()) m.images = exported_image_table;
    std::vector<const cgltf_node*> order;
    std::map<const cgltf_node*, std::int32_t> index_of;
    if (openrts_scene) {
        // openRTS's own export keeps the shape's matrix order and numbers.
        for (cgltf_size i = 0; i < data->nodes_count && order.size() <= 65535; ++i) {
            const auto* node = &data->nodes[i];
            index_of.emplace(node, static_cast<std::int32_t>(order.size()));
            order.push_back(node);
        }
        for (std::size_t i = 0; i < order.size(); ++i) {
            const auto* parent = order[i]->parent;
            const auto found = parent ? index_of.find(parent) : index_of.end();
            m.parents.push_back(found != index_of.end() ? found->second : -1);
        }
    } else {
        std::vector<std::pair<const cgltf_node*, std::int32_t>> waiting; // the last first
        if (scene) {
            for (cgltf_size i = scene->nodes_count; i-- > 0;) waiting.emplace_back(scene->nodes[i], -1);
        } else {
            for (cgltf_size i = data->nodes_count; i-- > 0;)
                if (!data->nodes[i].parent) waiting.emplace_back(&data->nodes[i], -1);
        }
        while (!waiting.empty() && order.size() <= 65535) {
            const auto [node, parent] = waiting.back();
            waiting.pop_back();
            const auto index = static_cast<std::int32_t>(order.size());
            if (!node || !index_of.emplace(node, index).second) continue;
            order.push_back(node);
            m.parents.push_back(parent);
            for (cgltf_size c = node->children_count; c-- > 0;) waiting.emplace_back(node->children[c], index);
        }
    }
    const auto local_of = [](const cgltf_node& node) {
        cgltf_float l[16];
        cgltf_node_transform_local(&node, l);
        Affine local;
        for (std::size_t c = 0; c < 4; ++c)
            for (std::size_t r = 0; r < 3; ++r) local.m[r][c] = l[c * 4 + r];
        return local.finite() ? local : Affine{};
    };
    // A node's own space (`world`: the file's scene from it) and the one it
    // gets here, `frame`, the model from it. Its matrix as the file has it,
    // where that only turns and moves; a stretch, a slant or a mirroring
    // goes into its vertices (`into`: its new space from its old), as
    // openRTS turns a node without them. A wheel's stands along the model's
    // axes: it is turned about x, whichever way its author laid it.
    std::vector<Affine> world(order.size()), frame(order.size()), into(order.size());
    std::vector<char> own(order.size(), 1); // its matrix as in the file
    std::vector<char> ready(order.size(), 0);
    std::vector<int> level(order.size(), 0);
    m.nodes.resize(order.size());
    for (std::size_t start = 0; start < order.size(); ++start) {
        if (ready[start]) continue;
        std::vector<std::size_t> chain;
        for (std::size_t i = start; !ready[i];) {
            chain.push_back(i);
            const auto parent = m.parents[i];
            if (parent < 0) break;
            i = static_cast<std::size_t>(parent);
        }
        while (!chain.empty()) {
            const auto i = chain.back();
            chain.pop_back();
            const auto* node = order[i];
            const auto parent = m.parents[i];
            const auto above = static_cast<std::size_t>((std::max)(parent, 0));
            const auto local = local_of(*node);
            auto& stored = m.nodes[i];
            stored.name = text_or(node->name, "node" + std::to_string(i));
            world[i] = parent >= 0 ? world[above] * local : local;
            frame[i] = axes * world[i] * *axes_back;
            if (!frame[i].finite()) frame[i] = world[i] = Affine{};
            into[i] = axes;
            // openRTS's own export keeps the shape's nodes as they are;
            // other files' stretch, slant, mirror or wheel axes go into
            // their vertices.
            bool stretched = false;
            auto rigid = frame[i];
            const bool flat = !make_rigid(rigid, stretched);
            bool slanted = flat || stretched;
            for (std::size_t r = 0; r < 3; ++r)
                for (std::size_t c = 0; c < 3; ++c) slanted = slanted || std::abs(rigid.m[r][c] - frame[i].m[r][c]) > 1e-3;
            const bool wheel = !openrts_scene && detail::lower_ascii(stored.name).starts_with("wheels");
            if (!openrts_scene && (slanted || wheel)) {
                if (flat || wheel)
                    for (std::size_t r = 0; r < 3; ++r)
                        for (std::size_t c = 0; c < 3; ++c) rigid.m[r][c] = r == c ? 1.0 : 0.0;
                const bool straight = !slanted && [&] {
                    for (std::size_t r = 0; r < 3; ++r)
                        for (std::size_t c = 0; c < 3; ++c)
                            if (std::abs(rigid.m[r][c] - frame[i].m[r][c]) > 1e-6) return false;
                    return true;
                }();
                if (!straight) {
                    if (const auto back = inverse(rigid)) {
                        frame[i] = rigid;
                        into[i] = *back * axes * world[i];
                        own[i] = 0;
                    }
                }
            }
            Affine placed_here = axes * local * *axes_back;
            if (!own[i] || (parent >= 0 && !own[above])) placed_here = parent >= 0 ? inverse(frame[above]).value_or(Affine{}) * frame[i] : frame[i];
            // MSTS's rows (row vectors) are the columns; no -0.
            for (std::size_t c = 0; c < 4; ++c)
                for (std::size_t r = 0; r < 3; ++r) stored.values[c * 3 + r] = static_cast<float>(placed_here.m[r][c]) + 0.0f;
            if (const auto lod = detail::level_of_name(stored.name)) level[i] = *lod;
            else if (parent >= 0) level[i] = level[above];
            ready[i] = 1;
        }
    }
    if (m.nodes.empty()) {
        detail::fail(out, ImportText::no_faces);
        return out;
    }

    // The bones (docs/animation.md): the joints of the skins that hold a mesh
    // with every node above them, and the meshes that hang on a bone (each
    // held by its own node, as by one bone).
    struct Held {
        Affine to_bind;                   // its vertices to where the bones took hold of them
        std::vector<std::uint8_t> bones;  // the rig's, by the skin's joint (a hanging mesh: one)
    };
    auto rig = std::make_shared<anim::Rig>();
    std::vector<std::int32_t> joint_of(order.size(), -1); // the rig's, by the node
    std::map<const void*, Held> holds;                    // by the skin; a hanging mesh's by its node
    const auto hold_of = [&](const std::size_t node) -> const Held* {
        const auto it = holds.find(order[node]->skin ? static_cast<const void*>(order[node]->skin) : static_cast<const void*>(order[node]));
        return it == holds.end() ? nullptr : &it->second;
    };
    [&] {
        std::vector<char> in_rig(order.size(), 0), on_bone(order.size(), 0);
        std::vector<const cgltf_skin*> skins;
        for (const auto* node : order) {
            if (!node->mesh || !node->skin || std::find(skins.begin(), skins.end(), node->skin) != skins.end()) continue;
            skins.push_back(node->skin);
            for (cgltf_size j = 0; j < node->skin->joints_count; ++j)
                if (const auto it = index_of.find(node->skin->joints[j]); it != index_of.end()) in_rig[static_cast<std::size_t>(it->second)] = on_bone[static_cast<std::size_t>(it->second)] = 1;
        }
        if (skins.empty()) return;
        std::vector<std::size_t> hanging;
        for (std::size_t i = 0; i < order.size(); ++i) {
            if (m.parents[i] >= 0 && on_bone[static_cast<std::size_t>(m.parents[i])]) on_bone[i] = 1;
            if (on_bone[i] && order[i]->mesh && !order[i]->skin) {
                hanging.push_back(i);
                in_rig[i] = 1;
            }
        }
        for (std::size_t i = order.size(); i-- > 0;)
            if (in_rig[i] && m.parents[i] >= 0) in_rig[static_cast<std::size_t>(m.parents[i])] = 1;
        const auto say_left_out = [&] {
            say(out.warnings, ImportText::skeleton_left_out);
            holds.clear();
        };
        if (static_cast<std::size_t>(std::count(in_rig.begin(), in_rig.end(), char{1})) > anim::most_joints) return say_left_out();
        for (std::size_t i = 0; i < order.size(); ++i) {
            if (!in_rig[i]) continue;
            joint_of[i] = static_cast<std::int32_t>(rig->joints.size());
            rig->joints.push_back({.name = m.nodes[i].name,
                                   .parent = m.parents[i] >= 0 ? joint_of[static_cast<std::size_t>(m.parents[i])] : -1,
                                   .rest = anim::transform_of(matrix34(axes * local_of(*order[i]) * *axes_back))});
        }
        bool too_many = false;
        const auto bone = [&](const std::int32_t joint, const Affine& inverse_bind) {
            const anim::Bone wanted{.joint = static_cast<std::uint16_t>(joint), .inverse_bind = matrix34(inverse_bind)};
            for (std::size_t b = 0; b < rig->bones.size(); ++b) {
                if (rig->bones[b].joint != wanted.joint) continue;
                bool same = true;
                for (int r = 0; r < 3 && same; ++r)
                    for (int k = 0; k < 4; ++k) same = same && std::abs(rig->bones[b].inverse_bind.rows[r][k] - wanted.inverse_bind.rows[r][k]) <= 1e-4f * (std::max)(1.0f, std::abs(wanted.inverse_bind.rows[r][k]));
                if (same) return static_cast<std::uint8_t>(b);
            }
            if (rig->bones.size() >= anim::most_bones) {
                too_many = true;
                return std::uint8_t{0};
            }
            rig->bones.push_back(wanted);
            return static_cast<std::uint8_t>(rig->bones.size() - 1);
        };
        for (const auto* skin : skins) {
            const auto bind = numbers(skin->inverse_bind_matrices, 16);
            const auto undone_of = [&](const cgltf_size j) {
                Affine undone;
                if (bind.size() >= (j + 1) * 16)
                    for (std::size_t k = 0; k < 4; ++k)
                        for (std::size_t r = 0; r < 3; ++r) undone.m[r][k] = bind[j * 16 + k * 4 + r];
                return undone;
            };
            // All of them stand where the first bone holds them now: where
            // the model's bones have not been moved since, that is how it
            // looks at rest.
            Held held{.to_bind = axes};
            if (skin->joints_count)
                if (const auto it = index_of.find(skin->joints[0]); it != index_of.end()) held.to_bind = axes * world[static_cast<std::size_t>(it->second)] * undone_of(0);
            auto back = inverse(held.to_bind);
            if (!back || !held.to_bind.finite() || !back->finite()) {
                held.to_bind = axes;
                back = axes_back;
            }
            for (cgltf_size j = 0; j < skin->joints_count; ++j) {
                const auto it = index_of.find(skin->joints[j]);
                held.bones.push_back(it == index_of.end() ? std::uint8_t{0} : bone(joint_of[static_cast<std::size_t>(it->second)], axes * undone_of(j) * *back));
            }
            holds.emplace(skin, std::move(held));
        }
        for (const auto i : hanging) {
            const auto back = inverse(axes * world[i] * *axes_back);
            if (!back || !back->finite()) continue;
            holds.emplace(order[i], Held{.to_bind = axes * world[i], .bones = {bone(joint_of[i], *back)}});
        }
        if (too_many) say_left_out();
    }();
    // What the bones do at rest, for the bounds.
    std::vector<anim::Matrix34> at_rest;
    if (!holds.empty()) {
        std::vector<anim::Matrix34> joints;
        for (const auto& joint : rig->joints) joints.push_back(joint.parent < 0 ? anim::matrix34(joint.rest) : joints[static_cast<std::size_t>(joint.parent)] * anim::matrix34(joint.rest));
        for (const auto& bone : rig->bones) at_rest.push_back(joints[bone.joint] * bone.inverse_bind);
    }

    // The images: a file beside the model by its URI, or one it carries.
    detail::ImageFinder images(out, name, read, options);
    std::map<const cgltf_image*, std::string> image_names;
    const auto resolve_image = [&](const cgltf_image* image) -> std::string {
        if (!image) return {};
        if (const auto it = image_names.find(image); it != image_names.end()) return it->second;
        const auto uri = unescaped(image->uri);
        const std::string shown = text_or(image->name, "image" + std::to_string(cgltf_image_index(data.get(), image)));
        std::string result;
        bool mapped_to_table = false;
        if (!uri.empty() && !uri.starts_with("data:")) {
            std::string decoded = uri;
            decoded.resize(cgltf_decode_uri(decoded.data()));
            result = images.find(decoded);
            if (!exported_image_table.empty()) {
                // openRTS's own export: the scene's image table holds the
                // shape's logical images, the one the material draws (a route
                // texture's name, or one missing even in the shape). An image
                // not beside the model keeps that name: the texture resolves
                // when the model loads (route texture folders) or stays missing.
                auto leaf = [](std::string text) {
                    std::replace(text.begin(), text.end(), '\\', '/');
                    const auto slash = text.rfind('/');
                    return slash == std::string::npos ? text : text.substr(slash + 1);
                };
                const auto wanted = leaf(unescaped(image->name).empty() ? decoded : unescaped(image->name));
                for (const auto& entry : exported_image_table) {
                    if (core::fold_case(leaf(entry)) == core::fold_case(wanted)) {
                        result = entry;
                        mapped_to_table = true;
                        break;
                    }
                }
            }
        } else {
            std::string carried, kind = image->mime_type ? image->mime_type : "";
            if (!uri.empty()) {
                const auto comma = uri.find(',');
                if (comma != std::string::npos && uri.substr(0, comma).find(";base64") != std::string::npos) {
                    if (kind.empty()) kind = uri.substr(5, uri.find(';') - 5);
                    if (auto decoded = base64(std::string_view(uri).substr(comma + 1))) carried = std::move(*decoded);
                }
            } else if (const auto* from = image->buffer_view; from && from->size > 0 && fits(from, 0, 1, 1, from->size)) {
                carried.assign(reinterpret_cast<const char*>(cgltf_buffer_view_data(from)), from->size);
            }
            if (carried.empty()) say(out.warnings, ImportText::texture_unread, {shown});
            else {
                const auto kind_low = detail::lower_ascii(kind);
                std::string extension = ".png";
                if (kind_low.find("jp") != std::string::npos) extension = ".jpg";
                else if (kind_low.find("ktx") != std::string::npos) extension = ".ktx2";
                result = images.carry(std::move(carried), extension, shown);
            }
        }
        // The glTF image's own name keeps the logical name of the content it
        // came from (a shape's `body.ace` for its `body.ktx2` or `body.png`
        // export): material files and TextureChanges still match it.
        if (!result.empty() && !mapped_to_table) {
            const auto own = unescaped(image->name);
            const auto own_dot = own.find_last_of('.');
            if (own_dot != std::string::npos && own.find_first_of("/\\") == std::string::npos && texture_source(own.substr(own_dot))) {
                const auto actual = detail::file_part(result);
                const auto actual_dot = actual.find_last_of('.');
                const auto actual_stem = actual_dot == std::string_view::npos ? actual : actual.substr(0, actual_dot);
                const auto own_stem = own.substr(0, own_dot);
                if (detail::lower_ascii(actual_stem) == detail::lower_ascii(own_stem)) {
                    const auto folder = result.find_last_of("/\\");
                    result = (folder == std::string::npos ? std::string() : result.substr(0, folder + 1)) + own;
                }
            }
        }
        image_names.emplace(image, result);
        return result;
    };
    const auto image_name = [&](const cgltf_texture_view& view) -> std::string {
        if (!view.texture) return {};
        // KHR_texture_basisu: its KTX2 is drawn when it is there; the core
        // image remains the fallback of a file whose KTX2 is missing.
        if (view.texture->basisu_image) {
            if (auto ktx = resolve_image(view.texture->basisu_image); !ktx.empty()) return ktx;
        }
        if (view.texture->image) return resolve_image(view.texture->image);
        if (view.texture->webp_image) {
            const auto* other = view.texture->webp_image;
            const auto file = unescaped(other->uri).empty() ? text_or(other->name, "WebP") : std::string(detail::file_part(unescaped(other->uri)));
            say(out.warnings, ImportText::texture_kind, {file});
        }
        return {};
    };
    std::map<std::string, std::uint32_t> drawn_images;
    const auto drawn_image = [&](const std::string& image) {
        if (!exported_image_table.empty()) {
            if (const auto it = drawn_images.find(image); it != drawn_images.end()) return it->second;
            for (std::size_t k = 0; k < m.images.size(); ++k) {
                if (m.images[k] == image) {
                    drawn_images.emplace(image, static_cast<std::uint32_t>(k));
                    return static_cast<std::uint32_t>(k);
                }
            }
            for (std::size_t k = 0; k < m.images.size(); ++k) {
                const auto slash = m.images[k].find_last_of('/');
                const std::string_view base = slash == std::string::npos ? std::string_view(m.images[k]) : std::string_view(m.images[k]).substr(slash + 1);
                if (base == image) {
                    drawn_images.emplace(image, static_cast<std::uint32_t>(k));
                    return static_cast<std::uint32_t>(k);
                }
            }
        }
        const auto [it, fresh] = drawn_images.emplace(image, static_cast<std::uint32_t>(m.images.size()));
        if (fresh) m.images.push_back(image);
        return it->second;
    };

    // Where a material's textures lie: the file's uv set and its shift, turn
    // and stretch (KHR_texture_transform). A vertex has two places, so two
    // ways of laying them at most, the base colour's the first.
    struct Laid {
        cgltf_int set = 0;
        std::array<float, 6> by{1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f}; // u = by[0]·u + by[1]·v + by[2], v the next three
        bool operator==(const Laid&) const = default;
    };
    std::map<const cgltf_material*, std::vector<Laid>> laid;
    const auto place_of = [&](const cgltf_material* source, const cgltf_texture_view& view) -> std::uint8_t {
        Laid wanted{.set = view.texcoord};
        if (view.has_transform) {
            const auto& t = view.transform;
            if (t.has_texcoord) wanted.set = t.texcoord;
            const float c = std::cos(t.rotation), s = std::sin(t.rotation);
            const std::array<float, 6> by{c * t.scale[0], s * t.scale[1], t.offset[0], -s * t.scale[0], c * t.scale[1], t.offset[1]};
            if (std::all_of(by.begin(), by.end(), [](const float x) { return std::isfinite(x); })) wanted.by = by;
        }
        auto& places = laid[source];
        if (const auto it = std::find(places.begin(), places.end(), wanted); it != places.end()) return static_cast<std::uint8_t>(it - places.begin());
        if (places.size() < 2) {
            places.push_back(wanted);
            return static_cast<std::uint8_t>(places.size() - 1);
        }
        say(out.warnings, ImportText::texture_uv_transform, {text_or(source->name, "material")});
        return 0;
    };
    // The materials: one per glTF material and node (MSTS's primitive
    // states hang on a matrix; the material files select by it).
    std::vector<int> material_state_index;
    std::map<std::pair<const cgltf_material*, std::int32_t>, std::uint32_t> material_of;
    std::set<const cgltf_material*> materials_instantiated;
    const auto material = [&](const cgltf_material* source, const std::int32_t node) -> std::uint32_t {
        const auto key = std::pair{source, node};
        if (const auto it = material_of.find(key); it != material_of.end()) return it->second;
        const auto map_of = [&](const cgltf_texture_view& view) -> std::optional<formats::MaterialMap> {
            auto image = image_name(view);
            if (image.empty()) return std::nullopt;
            const auto uv = place_of(source, view);
            return formats::MaterialMap{.path = std::move(image), .from = {}, .uv = uv};
        };
        Material made;
        made.name = source ? text_or(source->name, "material") : "default";
        made.vertex_state = true;
        made.node = node;
        made.light_material = -5;
        made.shader = "TexDiff";
        made.texture_count = 1;
        // A material without a base colour texture: a small image of its
        // colour (openRTS's RTS path draws a primitive without a texture
        // black, as RTS), the factor not again.
        const auto draw_with = [&](const std::string& image) {
            made.textures.push_back({.image = drawn_image(image), .filter = "MipLinear", .mip_bias = 0.0f});
        };
        formats::MaterialPatch patch;
        // openRTS's own fields kept in the material's extras (a shape's
        // primitive state exported to glTF): the RTS renderer draws the
        // model with the same shader, light material and states.
        const core::json5::Value* orts = nullptr;
        std::optional<core::json5::Value> extras;
        if (source && source->extras.data) {
            auto parsed = core::json5::parse(source->extras.data);
            if (parsed.ok()) {
                extras = std::move(*parsed.value);
                orts = extras->find("openrts");
            }
        }
        const auto orts_text = [&](const std::string_view key) {
            const auto* value = orts ? orts->find(key) : nullptr;
            return value && value->is_string() ? value->string : std::string{};
        };
        const auto orts_number = [&](const std::string_view key) -> std::optional<double> {
            const auto* value = orts ? orts->find(key) : nullptr;
            return value && value->is_number() ? std::optional<double>(value->number) : std::nullopt;
        };
        const auto to_u32 = [](const double value) {
            const double bounded = std::isfinite(value) ? std::clamp(value, 0.0, 4294967295.0) : 0.0;
            return static_cast<std::uint32_t>(std::llround(bounded));
        };
        const auto to_i32 = [](const double value) {
            const double bounded = std::isfinite(value) ? std::clamp(value, -2147483648.0, 2147483647.0) : 0.0;
            return static_cast<std::int32_t>(std::llround(bounded));
        };
        std::vector<TextureSlot> extra_slots;
        bool has_extra_slots = false;
        if (const auto* slots = orts ? orts->find("textures") : nullptr; slots && slots->is_array()) {
            has_extra_slots = true;
            for (const auto& item : slots->items) {
                TextureSlot slot;
                if (const auto* v = item.find("image"); v && v->is_number()) slot.image = to_u32(v->number);
                if (const auto* v = item.find("filter"); v && v->is_string()) slot.filter = v->string;
                if (const auto* v = item.find("mip_bias"); v && v->is_number() && std::isfinite(v->number)) slot.mip_bias = static_cast<float>(v->number);
                extra_slots.push_back(std::move(slot));
            }
        }
        // A number of the file's within its range; one that is none (nan) is what the format takes without it.
        const auto within = [](const float x, const float low, const float high, const float otherwise) { return std::isfinite(x) ? std::clamp(x, low, high) : otherwise; };
        // openRTS's own shape export keeps the RTS primitive state in extras;
        // its glTF material is only a picture for that state (the PBR values
        // were made from it), not a second material layer.
        const bool openrts_export = orts && orts->find("index");
        if (source) {
            // Glass seen through by its transmission, not its alpha: openRTS
            // blends it, a quarter of it staying.
            const bool glass = source->has_transmission && source->transmission.transmission_factor > 0.01f && source->alpha_mode == cgltf_alpha_mode_opaque;
            const float seen = glass ? 1.0f - 0.75f * within(source->transmission.transmission_factor, 0.0f, 1.0f, 1.0f) : 1.0f;
            const bool blend = source->alpha_mode == cgltf_alpha_mode_blend || glass;
            const bool mask = source->alpha_mode == cgltf_alpha_mode_mask;
            if (blend) made.shader = "BlendATexDiff";
            if (mask) made.alpha_test = 1;
            if (source->unlit) made.light_material = -8; // full bright
            // The older way of saying it has a colour too, its gloss.
            const bool older = !source->has_pbr_metallic_roughness && source->has_pbr_specular_glossiness;
            const auto& pbr = source->pbr_metallic_roughness;
            const auto& gloss = source->pbr_specular_glossiness;
            const auto& texture = older ? gloss.diffuse_texture : pbr.base_color_texture;
            std::array<float, 4> factor{1.0f, 1.0f, 1.0f, 1.0f};
            if (older || source->has_pbr_metallic_roughness)
                for (std::size_t i = 0; i < 4; ++i) {
                    const float x = older ? gloss.diffuse_factor[i] : pbr.base_color_factor[i];
                    factor[i] = std::isfinite(x) ? x : 1.0f;
                }
            factor[3] *= seen;
            if (const auto image = image_name(texture); !image.empty()) {
                static_cast<void>(place_of(source, texture)); // the first: always read so
                draw_with(image);
                patch.base_color_factor = factor;
            } else if (!openrts_export) {
                draw_with(images.colour(factor));
            }
            if (older) {
                patch.roughness = within(1.0f - gloss.glossiness_factor, 0.0f, 1.0f, 0.0f);
                patch.metallic = 0.0f;
            } else if (source->has_pbr_metallic_roughness) {
                patch.roughness = within(pbr.roughness_factor, 0.0f, 1.0f, 1.0f);
                patch.metallic = within(pbr.metallic_factor, 0.0f, 1.0f, 1.0f);
                // Metal and fully rough, no map: glTF's own numbers where a
                // file says nothing of either. Such a metal scatters light
                // as a matte surface of its colour does, and openRTS's
                // metals only reflect the sky (black in the shade of a route
                // without one): matte.
                if (*patch.metallic == 1.0f && *patch.roughness == 1.0f && !pbr.metallic_roughness_texture.texture) patch.metallic = 0.0f;
            }
            const auto& occlusion = source->occlusion_texture;
            if (auto orm = older ? std::nullopt : map_of(pbr.metallic_roughness_texture)) {
                patch.orm = std::move(orm);
                patch.layout = formats::OrmLayout::orm;
                // Its red is glTF's occlusion only when the occlusion
                // texture is the same image; else none from it.
                if (occlusion.texture && occlusion.texture->image == pbr.metallic_roughness_texture.texture->image) patch.ao_strength = within(occlusion.scale, 0.0f, 1.0f, 1.0f);
                else if (auto ao = map_of(occlusion)) {
                    patch.ao_map = std::move(ao);
                    patch.ao_strength = within(occlusion.scale, 0.0f, 1.0f, 1.0f);
                } else {
                    patch.ao_strength = 0.0f;
                }
            } else if (auto ao = map_of(occlusion)) {
                patch.ao_map = std::move(ao);
                patch.ao_strength = within(occlusion.scale, 0.0f, 1.0f, 1.0f);
            }
            if (auto normal = map_of(source->normal_texture)) {
                patch.normal = std::move(normal);
                patch.normal_y = formats::NormalY::up;
                patch.normal_strength = within(source->normal_texture.scale, 0.0f, 2.0f, 1.0f);
            }
            if (auto emissive = map_of(source->emissive_texture)) patch.emissive = std::move(emissive);
            const auto& glow = source->emissive_factor;
            if (std::isfinite(glow[0]) && std::isfinite(glow[1]) && std::isfinite(glow[2]) && (glow[0] > 0.0f || glow[1] > 0.0f || glow[2] > 0.0f || patch.emissive))
                patch.emissive_factor = std::array{glow[0], glow[1], glow[2]};
            if (source->has_emissive_strength) patch.emissive_strength = within(source->emissive_strength.emissive_strength, 0.0f, 100.0f, 1.0f);
            patch.alpha_mode = blend ? formats::AlphaMode::blend : mask ? formats::AlphaMode::mask : formats::AlphaMode::opaque;
            if (mask) patch.alpha_cutoff = within(source->alpha_cutoff, 0.0f, 1.0f, 0.5f);
            if (source->double_sided || options.two_sided) patch.double_sided = true;
        } else {
            draw_with(images.colour({1.0f, 1.0f, 1.0f, 1.0f})); // glTF's default material: white
            if (options.two_sided) patch.double_sided = true;
        }
        if (orts) {
            if (const auto* value = orts->find("name"); value && value->is_string()) made.name = value->string;
            if (const auto* value = orts->find("shader"); value && value->is_string()) made.shader = value->string;
            if (const auto v = orts_number("vertex_state")) made.vertex_state = *v != 0.0;
            if (const auto v = orts_number("matrix_index")) made.node = to_i32(*v);
            if (const auto v = orts_number("light_material")) made.light_material = to_i32(*v);
            if (const auto v = orts_number("flags")) made.flags = to_u32(*v);
            if (const auto v = orts_number("z_bias")) made.z_bias = std::isfinite(*v) ? static_cast<float>(*v) : 0.0f;
            if (const auto v = orts_number("alpha_test")) made.alpha_test = to_u32(*v);
            if (const auto v = orts_number("z_buffer")) made.z_buffer = to_u32(*v);
            if (const auto v = orts_number("light_config")) made.light_config = to_u32(*v);
            if (const auto v = orts_number("vertex_flags")) made.vertex_flags = to_u32(*v);
            if (const auto v = orts_number("texture_count")) made.texture_count = to_u32(*v);
            if (const auto v = orts_number("image_index")) {
                const auto image = to_u32(*v);
                if (image < m.images.size() || openrts_export) {
                    if (made.textures.empty()) made.textures.push_back({});
                    made.textures[0].image = image;
                }
            }
            if (const auto* value = orts->find("filter"); value && value->is_string() && !made.textures.empty()) made.textures[0].filter = value->string;
            if (const auto v = orts_number("mip_bias"); v && std::isfinite(*v) && !made.textures.empty()) made.textures[0].mip_bias = static_cast<float>(*v);
            if (has_extra_slots) made.textures = std::move(extra_slots);
            if (openrts_export) patch = {};
        }
        const auto index = static_cast<std::uint32_t>(m.materials.size());
        int state_index = -1;
        if (orts) {
            if (const auto* value = orts->find("index"); value && value->is_number() && std::isfinite(value->number))
                state_index = static_cast<int>(std::clamp(std::lround(value->number), -1L, 65535L));
        }
        material_state_index.push_back(state_index);
        m.materials.push_back(std::move(made));
        m.material_patches.push_back(std::move(patch));
        material_of.emplace(key, index);
        materials_instantiated.insert(source);
        return index;
    };

    // The meshes, each primitive's triangles once for every way it is laid
    // into a node (a mesh on several nodes drawn from the same indices).
    struct Range {
        std::uint32_t first = 0, count = 0;           // its indices
        std::uint32_t back_first = 0, back_count = 0; // a double-sided one's back
        std::array<float, 3> low{1e30f, 1e30f, 1e30f}, high{-1e30f, -1e30f, -1e30f}; // in its node's space
    };
    struct RangeKey {
        const cgltf_primitive* primitive = nullptr;
        const void* skinned = nullptr;
        std::array<double, 12> into{};
        auto operator<=>(const RangeKey&) const = default;
    };
    std::map<RangeKey, Range> ranges;
    std::size_t work = 0, broken_faces = 0, broken_vertices = 0, packed = 0;
    bool too_detailed = false;
    Numbers read_positions, read_normals, read_uv, read_uv2, read_colours, read_colour2, read_joints, read_weights, read_more_joints, read_more_weights;
    const auto primitive_range = [&](const cgltf_primitive& primitive, const std::size_t node) -> const Range& {
        const auto* skin = order[node]->skin;
        const auto* hold = hold_of(node);
        RangeKey key{.primitive = &primitive, .skinned = hold ? static_cast<const void*>(hold) : skin ? order[node] : nullptr};
        const auto& laid_by = hold ? hold->to_bind : into[node];
        std::memcpy(key.into.data(), laid_by.m, sizeof(laid_by.m));
        if (const auto it = ranges.find(key); it != ranges.end()) return it->second;
        auto& range = ranges[key];
        if (primitive.targets_count) say(out.warnings, ImportText::shape_keys_left_out);
        const auto attribute = [&](const cgltf_attribute_type type, const cgltf_int index) -> const cgltf_accessor* {
            for (cgltf_size a = 0; a < primitive.attributes_count; ++a)
                if (primitive.attributes[a].type == type && primitive.attributes[a].index == index) return primitive.attributes[a].data;
            return nullptr;
        };
        const auto* position = attribute(cgltf_attribute_type_position, 0);
        const auto& positions = read_positions.read(position, {3});
        if (positions.empty()) {
            if (primitive.has_draco_mesh_compression) ++packed;
            else if (position && position->count) ++broken_faces;
            return range;
        }
        const auto count = positions.size() / 3;
        const auto numbers_of = [&](Numbers& cache, const cgltf_accessor* accessor, const std::initializer_list<cgltf_size> wanted) -> const std::vector<float>* {
            if (!accessor || accessor->count != position->count) return nullptr;
            const auto& values = cache.read(accessor, wanted);
            return values.empty() ? nullptr : &values;
        };
        const auto* normals = numbers_of(read_normals, attribute(cgltf_attribute_type_normal, 0), {3});
        const auto* colours = numbers_of(read_colours, attribute(cgltf_attribute_type_color, 0), {3, 4});
        const auto custom_attribute = [&](const std::string_view wanted) -> const cgltf_accessor* {
            for (cgltf_size a = 0; a < primitive.attributes_count; ++a) {
                const auto& attr = primitive.attributes[a];
                if (attr.type == cgltf_attribute_type_custom && attr.name && std::string_view(attr.name) == wanted) return attr.data;
            }
            return nullptr;
        };
        const auto* colours2 = numbers_of(read_colour2, custom_attribute("_ORTS_COLOR2"), {3, 4});
        // Where the textures lie; the second place is the file's second set
        // for a material that asks for one way only.
        const auto it = laid.find(primitive.material);
        const auto places = it == laid.end() || it->second.empty() ? std::vector<Laid>{Laid{}} : it->second;
        const auto* uv = numbers_of(read_uv, attribute(cgltf_attribute_type_texcoord, places[0].set), {2});
        const auto second = places.size() > 1 ? places[1] : Laid{.set = 1};
        const auto* uv2 = numbers_of(read_uv2, attribute(cgltf_attribute_type_texcoord, second.set), {2});

        std::vector<std::uint32_t> list;
        if (primitive.indices) {
            const auto& a = *primitive.indices;
            if (a.type != cgltf_type_scalar || a.is_sparse || !a.buffer_view || !sound(a)) {
                ++broken_faces;
                return range;
            }
            list.resize(a.count);
            for (cgltf_size i = 0; i < a.count; ++i) list[i] = static_cast<std::uint32_t>((std::min)(cgltf_accessor_read_index(&a, i), cgltf_size{0xFFFFFFFFu}));
        } else {
            list.resize(count);
            for (std::size_t i = 0; i < count; ++i) list[i] = static_cast<std::uint32_t>(i);
        }
        // Strips and fans as triangles, in glTF's order.
        if (primitive.type != cgltf_primitive_type_triangles) {
            std::vector<std::uint32_t> triangles;
            for (std::size_t i = 0; i + 2 < list.size(); ++i) {
                const bool fan = primitive.type == cgltf_primitive_type_triangle_fan;
                const auto a = fan ? list[i + 1] : list[i], b = fan ? list[i + 2] : list[i + 1 + i % 2], c = fan ? list[0] : list[i + 2 - i % 2];
                if (a != b && b != c && a != c) triangles.insert(triangles.end(), {a, b, c});
            }
            list = std::move(triangles);
        }
        list.resize(list.size() / 3 * 3);
        work += count + list.size();
        if (m.indices.size() / 3 + list.size() / 3 > detail::most_triangles || work > 40 * detail::most_triangles) {
            too_detailed = true;
            return range;
        }

        // The vertices in their node's space. A skinned mesh stands where its
        // bones hold it, whatever its node.
        const auto& by = laid_by;
        std::vector<Affine> bones; // only where they were left out: it stands as they hold it
        const std::vector<float>*joints = nullptr, *weights = nullptr;
        if (skin) {
            joints = numbers_of(read_joints, attribute(cgltf_attribute_type_joints, 0), {4});
            weights = numbers_of(read_weights, attribute(cgltf_attribute_type_weights, 0), {4});
            if (joints && weights && !hold) {
                const auto to_node = inverse(frame[node]).value_or(Affine{}) * axes;
                const auto bind = numbers(skin->inverse_bind_matrices, 16);
                for (cgltf_size j = 0; j < skin->joints_count; ++j) {
                    const auto place = index_of.find(skin->joints[j]);
                    auto bone = place != index_of.end() ? world[static_cast<std::size_t>(place->second)] : Affine{};
                    if (bind.size() >= (j + 1) * 16) {
                        Affine undone;
                        for (std::size_t c = 0; c < 4; ++c)
                            for (std::size_t r = 0; r < 3; ++r) undone.m[r][c] = bind[j * 16 + c * 4 + r];
                        bone = bone * undone;
                    }
                    bones.push_back(to_node * bone);
                }
            }
        }
        // A vertex's four heaviest bones; a file may name eight.
        const auto* more_joints = hold && skin ? numbers_of(read_more_joints, attribute(cgltf_attribute_type_joints, 1), {4}) : nullptr;
        const auto* more_weights = hold && skin ? numbers_of(read_more_weights, attribute(cgltf_attribute_type_weights, 1), {4}) : nullptr;
        const auto influence_of = [&](const std::size_t v) {
            Influence influence;
            influence.bones[0] = hold->bones.empty() ? std::uint8_t{0} : hold->bones[0];
            influence.shares[0] = 255;
            if (!skin || !joints || !weights) return influence;
            std::array<std::pair<float, std::uint8_t>, 8> all{};
            std::size_t n = 0;
            const auto take = [&](const std::vector<float>& of, const std::vector<float>& shares) {
                for (std::size_t k = 0; k < 4; ++k) {
                    const float weight = shares[v * 4 + k], joint = of[v * 4 + k];
                    if (!(weight > 0.0f) || !std::isfinite(weight) || !(joint >= 0.0f && joint < static_cast<float>(hold->bones.size()))) continue;
                    const auto b = hold->bones[static_cast<std::size_t>(joint)];
                    const auto same = std::find_if(all.begin(), all.begin() + static_cast<std::ptrdiff_t>(n), [&](const auto& one) { return one.second == b; });
                    if (same != all.begin() + static_cast<std::ptrdiff_t>(n)) same->first += weight;
                    else all[n++] = {weight, b};
                }
            };
            take(*joints, *weights);
            if (more_joints && more_weights) take(*more_joints, *more_weights);
            if (n == 0) return influence;
            std::stable_sort(all.begin(), all.begin() + static_cast<std::ptrdiff_t>(n), [](const auto& a, const auto& b) { return a.first > b.first; });
            n = (std::min<std::size_t>)(n, 4);
            float whole = 0.0f;
            for (std::size_t k = 0; k < n; ++k) whole += all[k].first;
            int left = 255;
            influence = {};
            for (std::size_t k = 0; k < n; ++k) {
                influence.bones[k] = all[k].second;
                const int share = (std::min)(left, static_cast<int>(std::lround(all[k].first / whole * 255.0f)));
                influence.shares[k] = static_cast<std::uint8_t>(share);
                left -= share;
            }
            influence.shares[0] = static_cast<std::uint8_t>(influence.shares[0] + left); // they make 255
            return influence;
        };
        const auto laid_at = [&](const std::size_t v) {
            if (bones.empty()) return by;
            Affine sum;
            for (auto& row : sum.m)
                for (auto& x : row) x = 0.0;
            double whole = 0.0;
            for (std::size_t k = 0; k < 4; ++k) {
                const double weight = (*weights)[v * 4 + k];
                const double joint = (*joints)[v * 4 + k];
                if (!(weight > 0.0) || !(joint >= 0.0 && joint < static_cast<double>(bones.size()))) continue;
                whole += weight;
                for (std::size_t r = 0; r < 3; ++r)
                    for (std::size_t c = 0; c < 4; ++c) sum.m[r][c] += weight * bones[static_cast<std::size_t>(joint)].m[r][c];
            }
            if (!(whole > 1e-6)) return by;
            for (auto& row : sum.m)
                for (auto& x : row) x /= whole;
            return sum;
        };
        const auto turned = [](const Affine& a) { // how its normals go
            auto c = cofactors(a);
            if (determinant(a) < 0.0)
                for (auto& row : c.m)
                    for (auto& x : row) x = -x;
            return c;
        };
        const auto normals_by = turned(by);
        const bool flipped = determinant(bones.empty() ? by : bones.front()) < 0.0;
        // Where each vertex a triangle asks for stands: one that is nowhere (a
        // damaged number) takes its triangles with it. Then only the vertices
        // the triangles use, in the file's order.
        enum : char { unasked, stands, nowhere };
        std::vector<char> state(count, unasked);
        std::vector<std::array<float, 3>> stand(count);
        const auto standing = [&](const std::uint32_t v) {
            if (state[v] == unasked) {
                const auto at = laid_at(v) * std::array<double, 3>{positions[v * std::size_t{3}], positions[v * std::size_t{3} + 1], positions[v * std::size_t{3} + 2]};
                bool whole = true;
                for (std::size_t c = 0; c < 3; ++c) whole = whole && std::abs(at[c]) < 1e7;
                state[v] = whole ? stands : nowhere;
                if (whole)
                    for (std::size_t c = 0; c < 3; ++c) stand[v][c] = static_cast<float>(at[c]) + 0.0f;
                else
                    ++broken_vertices;
            }
            return state[v] == stands;
        };
        std::vector<std::uint32_t> number(count, 0);
        for (std::size_t t = 0; t < list.size(); t += 3) {
            bool good = true;
            for (std::size_t k = 0; k < 3; ++k) good = good && list[t + k] < count;
            if (!good) ++broken_faces;
            for (std::size_t k = 0; k < 3; ++k) good = good && standing(list[t + k]);
            if (!good) {
                list[t] = list[t + 1] = list[t + 2] = 0xFFFFFFFFu;
                continue;
            }
            for (std::size_t k = 0; k < 3; ++k) number[list[t + k]] = 1;
        }
        const auto base = static_cast<std::uint32_t>(m.vertices.size());
        std::uint32_t used = 0;
        for (std::size_t v = 0; v < count; ++v) {
            if (!number[v]) continue;
            number[v] = used++;
            Vertex vertex{};
            for (std::size_t c = 0; c < 3; ++c) {
                vertex.position[c] = stand[v][c];
                range.low[c] = (std::min)(range.low[c], vertex.position[c]);
                range.high[c] = (std::max)(range.high[c], vertex.position[c]);
            }
            if (normals) {
                const auto turn = bones.empty() ? normals_by : turned(laid_at(v));
                const auto* n = normals->data() + v * 3;
                std::array<double, 3> to{};
                for (std::size_t r = 0; r < 3; ++r) to[r] = turn.m[r][0] * n[0] + turn.m[r][1] * n[1] + turn.m[r][2] * n[2];
                const double length = std::sqrt(to[0] * to[0] + to[1] * to[1] + to[2] * to[2]);
                const bool good = length > 0.0 && std::isfinite(length);
                for (std::size_t c = 0; c < 3; ++c) {
                    if (good) vertex.normal[c] = static_cast<float>(to[c] / length) + 0.0f;
                    else if (openrts_scene) vertex.normal[c] = 0.0f;
                    else vertex.normal[c] = c == 1 ? 1.0f : 0.0f;
                }
            }
            const auto lay = [&](const std::vector<float>* from, const Laid& how, float (&into_uv)[2]) {
                if (!from) return false;
                const float u = (*from)[v * 2], w = (*from)[v * 2 + 1];
                const float x = how.by[0] * u + how.by[1] * w + how.by[2], y = how.by[3] * u + how.by[4] * w + how.by[5];
                into_uv[0] = std::isfinite(x) ? x : 0.0f;
                into_uv[1] = std::isfinite(y) ? y : 0.0f;
                return true;
            };
            lay(uv, places[0], vertex.uv);
            if (lay(uv2, second, vertex.uv2)) {
                m.second_uv = true;
            } else {
                vertex.uv2[0] = vertex.uv[0];
                vertex.uv2[1] = vertex.uv[1];
            }
            std::array<float, 4> c{1.0f, 1.0f, 1.0f, 1.0f};
            if (colours)
                for (std::size_t k = 0; k < read_colours.each; ++k) {
                    const float x = (*colours)[v * read_colours.each + k];
                    c[k] = std::isfinite(x) ? x : 1.0f;
                }
            vertex.colour1 = detail::pack_colour(c);
            vertex.colour2 = 0;
            if (colours2) {
                std::array<float, 4> c2{1.0f, 1.0f, 1.0f, 1.0f};
                for (std::size_t k = 0; k < read_colour2.each; ++k) {
                    const float x = (*colours2)[v * read_colour2.each + k];
                    c2[k] = std::isfinite(x) ? x : 1.0f;
                }
                vertex.colour2 = detail::pack_colour(c2);
            }
            m.vertices.push_back(vertex);
            if (hold) {
                m.influences.resize(m.vertices.size());
                m.influences.back() = influence_of(v);
            }
        }
        range.first = static_cast<std::uint32_t>(m.indices.size());
        for (std::size_t t = 0; t < list.size(); t += 3) {
            if (list[t] == 0xFFFFFFFFu) continue;
            // Mirrored: the winding reversed, so the front stays the front.
            const auto a = base + number[list[t]], b = base + number[list[t + (flipped ? 2 : 1)]], c = base + number[list[t + (flipped ? 1 : 2)]];
            m.indices.insert(m.indices.end(), {a, b, c});
        }
        range.count = static_cast<std::uint32_t>(m.indices.size()) - range.first;
        // No normals: each vertex the sum of its triangles' (area weighted).
        if (!normals) {
            for (std::uint32_t i = range.first; i + 2 < range.first + range.count; i += 3) {
                const auto& a = m.vertices[m.indices[i]].position;
                const auto& b = m.vertices[m.indices[i + 1]].position;
                const auto& c = m.vertices[m.indices[i + 2]].position;
                const float u[3]{b[0] - a[0], b[1] - a[1], b[2] - a[2]}, w[3]{c[0] - a[0], c[1] - a[1], c[2] - a[2]};
                float n[3]{u[1] * w[2] - u[2] * w[1], u[2] * w[0] - u[0] * w[2], u[0] * w[1] - u[1] * w[0]};
                for (std::uint32_t k = 0; k < 3; ++k)
                    for (std::size_t j = 0; j < 3; ++j) m.vertices[m.indices[i + k]].normal[j] += n[j];
            }
            for (std::uint32_t v = base; v < base + used; ++v) {
                auto& n = m.vertices[v].normal;
                const float length = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
                if (length > 0.0f && std::isfinite(length))
                    for (auto& x : n) x /= length;
                else {
                    n[0] = n[2] = 0.0f;
                    n[1] = 1.0f;
                }
            }
        }
        // A double-sided material: its back, its own vertices facing it.
        if (options.two_sided || (primitive.material && primitive.material->double_sided)) {
            const auto back = static_cast<std::uint32_t>(m.vertices.size());
            for (std::uint32_t v = 0; v < used; ++v) {
                auto vertex = m.vertices[base + v];
                for (auto& x : vertex.normal) x = -x;
                m.vertices.push_back(vertex);
                if (hold) m.influences.push_back(m.influences[base + v]);
            }
            range.back_first = static_cast<std::uint32_t>(m.indices.size());
            for (std::uint32_t i = range.first; i < range.first + range.count; i += 3) {
                const std::array<std::uint32_t, 3> face{m.indices[i], m.indices[i + 2], m.indices[i + 1]};
                for (const auto index : face) m.indices.push_back(index - base + back);
            }
            range.back_count = static_cast<std::uint32_t>(m.indices.size()) - range.back_first;
        }
        return range;
    };

    std::array<float, 3> low{1e30f, 1e30f, 1e30f}, high{-1e30f, -1e30f, -1e30f};
    std::vector<char> drawn(order.size(), 0);
    std::vector<std::size_t> draw_orders; // parallel to m.draws; -1 when the file gives none
    std::size_t measured = 0;
    for (std::size_t i = 0; i < order.size() && !too_detailed; ++i) {
        const auto* node = order[i];
        if (!node->mesh) continue;
        const auto node_index = static_cast<std::int32_t>(i);
        for (cgltf_size p = 0; p < node->mesh->primitives_count; ++p) {
            const auto& primitive = node->mesh->primitives[p];
            if (primitive.type != cgltf_primitive_type_triangles && primitive.type != cgltf_primitive_type_triangle_strip && primitive.type != cgltf_primitive_type_triangle_fan) {
                say(out.warnings, ImportText::lines_left_out);
                continue;
            }
            // Its material first: it says where the textures lie.
            const auto material_index = material(primitive.material, node_index);
            const auto& range = primitive_range(primitive, i);
            if (range.count == 0) continue;
            if (m.draws.size() > most_draws) {
                too_detailed = true;
                break;
            }
            int primitive_level = level[i];
            std::size_t primitive_order = static_cast<std::size_t>(-1);
            if (primitive.extras.data) {
                if (auto parsed = core::json5::parse(primitive.extras.data); parsed.ok()) {
                    if (const auto* orts = parsed.value->find("openrts"); orts) {
                        if (const auto* value = orts->find("level"); value && value->is_number() && std::isfinite(value->number))
                            primitive_level = static_cast<int>(std::clamp(std::lround(value->number), 0L, 255L));
                        if (const auto* value = orts->find("order"); value && value->is_number() && std::isfinite(value->number) && value->number >= 0.0)
                            primitive_order = static_cast<std::size_t>(std::min(value->number, 1e15));
                    }
                }
            }
            const auto lod = static_cast<std::uint8_t>(std::clamp(primitive_level, 0, 255));
            const bool held = hold_of(i) != nullptr;
            drawn[i] = held ? 0 : 1;
            const auto placed_by = held ? -1 : node_index;
            m.draws.push_back({.first_index = range.first, .index_count = range.count, .material = material_index, .node = placed_by, .level = lod});
            draw_orders.push_back(primitive_order);
            if (range.back_count) {
                m.draws.push_back({.first_index = range.back_first, .index_count = range.back_count, .material = material_index, .node = placed_by, .level = lod});
                draw_orders.push_back(primitive_order);
            }
            if (held) {
                for (std::uint32_t k = range.first; k < range.first + range.count; ++k) {
                    const auto& place = m.vertices[m.indices[k]].position;
                    const auto& influence = m.influences[m.indices[k]];
                    glm::vec3 at(0.0f);
                    for (std::size_t b = 0; b < 4; ++b)
                        if (influence.shares[b]) at += at_rest[influence.bones[b]].point({place[0], place[1], place[2]}) * (static_cast<float>(influence.shares[b]) / 255.0f);
                    for (int k2 = 0; k2 < 3; ++k2) {
                        low[static_cast<std::size_t>(k2)] = (std::min)(low[static_cast<std::size_t>(k2)], at[k2]);
                        high[static_cast<std::size_t>(k2)] = (std::max)(high[static_cast<std::size_t>(k2)], at[k2]);
                    }
                }
                continue;
            }
            // The bounds in the model's space (the node's place in it): by its
            // vertices, by its box's corners when a mesh stands many times.
            const auto widen = [&](const std::array<double, 3>& at) {
                const auto placed = frame[i] * at;
                for (std::size_t c = 0; c < 3; ++c) {
                    low[c] = (std::min)(low[c], static_cast<float>(placed[c]));
                    high[c] = (std::max)(high[c], static_cast<float>(placed[c]));
                }
            };
            measured += range.count;
            if (measured <= 60'000'000) {
                for (std::uint32_t k = range.first; k < range.first + range.count; ++k) {
                    const auto& at = m.vertices[m.indices[k]].position;
                    widen({at[0], at[1], at[2]});
                }
            } else {
                for (std::size_t corner = 0; corner < 8; ++corner)
                    widen({corner & 1 ? range.high[0] : range.low[0], corner & 2 ? range.high[1] : range.low[1], corner & 4 ? range.high[2] : range.low[2]});
            }
        }
    }
    // An openRTS export also carries the primitive states no draw uses:
    // keep their materials too (their numbers are the shape's).
    for (cgltf_size i = 0; i < data->materials_count; ++i) {
        const auto* source = &data->materials[i];
        if (materials_instantiated.contains(source)) continue;
        int state_index = -1;
        std::int32_t node = -1;
        if (source->extras.data) {
            if (auto parsed = core::json5::parse(source->extras.data); parsed.ok()) {
                if (const auto* orts = parsed.value->find("openrts"); orts) {
                    if (const auto* value = orts->find("index"); value && value->is_number() && std::isfinite(value->number))
                        state_index = static_cast<int>(std::clamp(std::lround(value->number), -1L, 65535L));
                    if (const auto* value = orts->find("matrix_index"); value && value->is_number() && std::isfinite(value->number))
                        node = static_cast<std::int32_t>(std::clamp(std::lround(value->number), -1L, 65535L));
                }
            }
        }
        if (state_index >= 0) material(source, node);
    }
    // A shape exported from MSTS keeps its primitive states' numbers: place
    // each material at the state's index when every material says one.
    if (!material_state_index.empty() && std::all_of(material_state_index.begin(), material_state_index.end(), [](const int i) { return i >= 0; })) {
        const auto largest = *std::max_element(material_state_index.begin(), material_state_index.end());
        if (largest < 4096) {
            std::vector<int> slot(static_cast<std::size_t>(largest) + 1, -1);
            bool unique = true;
            for (std::size_t i = 0; i < material_state_index.size(); ++i) {
                const auto state = static_cast<std::size_t>(material_state_index[i]);
                if (slot[state] != -1) {
                    unique = false;
                    break;
                }
                slot[state] = static_cast<int>(i);
            }
            if (unique) {
                std::vector<Material> materials(slot.size());
                std::vector<formats::MaterialPatch> patches(slot.size());
                std::vector<std::uint32_t> remap(m.materials.size(), 0);
                for (std::size_t i = 0; i < m.materials.size(); ++i) {
                    const auto state = static_cast<std::size_t>(material_state_index[i]);
                    materials[state] = std::move(m.materials[i]);
                    patches[state] = std::move(m.material_patches[i]);
                    remap[i] = static_cast<std::uint32_t>(state);
                }
                for (auto& draw : m.draws) draw.material = remap[draw.material];
                m.materials = std::move(materials);
                m.material_patches = std::move(patches);
            }
        }
    }
    const bool any_model_patch = std::any_of(m.material_patches.begin(), m.material_patches.end(), [](const auto& patch) { return !patch.empty(); });
    if (!any_model_patch) m.material_patches.clear();
    // openRTS's shape export keeps each primitive's original draw number: the
    // draws go back in the shape's order.
    if (draw_orders.size() == m.draws.size() && !draw_orders.empty()
        && std::none_of(draw_orders.begin(), draw_orders.end(), [](const std::size_t o) { return o == static_cast<std::size_t>(-1); })) {
        std::vector<std::size_t> indices(draw_orders.size());
        for (std::size_t k = 0; k < indices.size(); ++k) indices[k] = k;
        std::stable_sort(indices.begin(), indices.end(), [&](const std::size_t a, const std::size_t b) { return draw_orders[a] < draw_orders[b]; });
        std::vector<Draw> ordered;
        ordered.reserve(m.draws.size());
        for (const auto k : indices) ordered.push_back(m.draws[k]);
        m.draws = std::move(ordered);
    }
    if (too_detailed) {
        detail::fail(out, ImportText::too_detailed, {">" + std::to_string(detail::most_triangles), std::to_string(detail::most_triangles)});
        return out;
    }
    if (broken_vertices) say(out.warnings, ImportText::broken_vertices, {std::to_string(broken_vertices)});
    if (broken_faces) say(out.warnings, ImportText::broken_faces, {std::to_string(broken_faces)});
    if (m.draws.empty()) {
        if (packed) detail::fail(out, ImportText::needs_unpacked, {"KHR_draco_mesh_compression"});
        else detail::fail(out, broken_faces || broken_vertices ? ImportText::damaged : ImportText::no_faces);
        return out;
    }
    m.bounds_low = low;
    m.bounds_high = high;
    detail::set_levels(m, options.lod_distances, file_lod_distances);
    if (options.lod_distances.empty() && !file_lod_distances.empty() && file_lod_distances.size() == m.level_distances.size())
        m.level_distances = file_lod_distances;

    // The animations: moves and turns at 30 frames a second. A node's place
    // is its parent's old space, its own movement and its rest undone:
    // into[parent] · L(t) · into[node]⁻¹. Bones move nothing here.
    std::vector<char> moves_something(drawn), bone(order.size(), 0);
    for (std::size_t i = order.size(); i-- > 0;)
        if (moves_something[i] && m.parents[i] >= 0) moves_something[static_cast<std::size_t>(m.parents[i])] = 1;
    for (cgltf_size s = 0; s < data->skins_count; ++s)
        for (cgltf_size j = 0; j < data->skins[s].joints_count; ++j)
            if (const auto it = index_of.find(data->skins[s].joints[j]); it != index_of.end()) bone[static_cast<std::size_t>(it->second)] = 1;
    std::size_t keys = 0;
    for (cgltf_size a = 0; a < data->animations_count && keys < most_keys; ++a) {
        const auto& source = data->animations[a];
        double rate = frames_per_second;
        bool preserve_frames = false;
        bool has_declared_frame_count = false;
        std::uint32_t declared_frame_count = 0;
        std::optional<core::json5::Value> animation_extras;
        const core::json5::Value* animation_orts = nullptr;
        if (source.extras.data) {
            if (auto parsed = core::json5::parse(source.extras.data); parsed.ok()) {
                animation_extras = std::move(*parsed.value);
                animation_orts = animation_extras->find("openrts");
                if (const auto* orts = animation_orts; orts) {
                    if (const auto* value = orts->find("frame_rate"); value && value->is_number() && std::isfinite(value->number) && value->number > 0.0
                        && value->number <= 1000.0) {
                        rate = value->number;
                        preserve_frames = true;
                    }
                    if (const auto* value = orts->find("frame_count"); value && value->is_number() && std::isfinite(value->number) && value->number >= 0.0
                        && value->number <= 1e7) {
                        declared_frame_count = static_cast<std::uint32_t>(std::lround(value->number));
                        has_declared_frame_count = true;
                    }
                }
            }
        }
        struct Moved {
            std::int32_t node = 0;
            Track move, turn, size;
        };
        std::vector<Moved> moved;
        for (cgltf_size c = 0; c < source.channels_count; ++c) {
            const auto& channel = source.channels[c];
            if (!channel.target_node || !channel.sampler) continue;
            if (channel.target_path == cgltf_animation_path_type_weights) say(out.warnings, ImportText::shape_keys_left_out);
            if (channel.target_path != cgltf_animation_path_type_translation && channel.target_path != cgltf_animation_path_type_rotation
                && channel.target_path != cgltf_animation_path_type_scale)
                continue;
            const auto found = index_of.find(channel.target_node);
            if (found == index_of.end()) continue;
            const auto at = static_cast<std::size_t>(found->second);
            if ((bone[at] || joint_of[at] >= 0) && !moves_something[at]) continue;
            auto it = std::find_if(moved.begin(), moved.end(), [&](const Moved& one) { return one.node == found->second; });
            if (it == moved.end()) it = moved.insert(moved.end(), Moved{.node = found->second});
            if (channel.target_path == cgltf_animation_path_type_translation) it->move = track_of(*channel.sampler, 3, rate);
            else if (channel.target_path == cgltf_animation_path_type_rotation) it->turn = track_of(*channel.sampler, 4, rate);
            else it->size = track_of(*channel.sampler, 3, rate);
        }
        Animation animation;
        animation.frame_rate = static_cast<std::uint32_t>(std::lround(rate));
        // Blender starts at its frame 1: the first key is the start.
        std::uint32_t first = 0xFFFFFFFFu, last = 0;
        std::vector<std::map<std::uint32_t, double>> frames(moved.size());
        for (std::size_t i = 0; i < moved.size(); ++i) {
            for (const auto* track : {&moved[i].move, &moved[i].turn, &moved[i].size})
                if (keys < most_keys) track->frames(frames[i]);
            keys += frames[i].size();
            if (!frames[i].empty()) first = (std::min)(first, frames[i].begin()->first);
        }
        for (std::size_t i = 0; i < moved.size(); ++i) {
            const auto& one = moved[i];
            const auto at = static_cast<std::size_t>(one.node);
            const auto rest = inverse(into[at]);
            if (!rest) continue;
            const auto& above = m.parents[at] >= 0 ? into[static_cast<std::size_t>(m.parents[at])] : axes;
            // The still parts of its movement: its own, a matrix's taken apart.
            const auto& node = *order[at];
            const auto local = local_of(node);
            std::array<double, 3> move{local.m[0][3], local.m[1][3], local.m[2][3]}, size{1.0, 1.0, 1.0};
            std::array<double, 4> turn{0.0, 0.0, 0.0, 1.0};
            if (node.has_matrix) {
                for (std::size_t c = 0; c < 3; ++c) size[c] = std::sqrt(local.m[0][c] * local.m[0][c] + local.m[1][c] * local.m[1][c] + local.m[2][c] * local.m[2][c]);
                bool stretched = false;
                if (const auto q = turn_of(local, stretched)) turn = *q;
            } else {
                for (std::size_t c = 0; c < 3 && node.has_scale; ++c) size[c] = node.scale[c];
                for (std::size_t c = 0; c < 4 && node.has_rotation; ++c) turn[c] = node.rotation[c];
            }
            formats::ShapeAnimationNode made{.name = m.nodes[at].name, .matrix_index = one.node};
            const auto& still = m.nodes[at].values;
            const auto close = [](const double x, const double y) { return std::abs(x - y) <= 1e-4; };
            bool moves = false, turns = false, scaled = false;
            for (const auto& [frame_number, time] : frames[i]) {
                if (!one.move.empty()) {
                    const auto v = one.move.at(time);
                    move = {v[0], v[1], v[2]};
                }
                if (!one.turn.empty()) turn = one.turn.at(time);
                if (!one.size.empty()) {
                    const auto v = one.size.at(time);
                    size = {v[0], v[1], v[2]};
                }
                const auto now = above * detail::placed(move, turn, size) * *rest;
                const auto q = now.finite() ? turn_of(now, scaled) : std::nullopt;
                if (!q) {
                    scaled = true; // shrunk to nothing
                    continue;
                }
                const auto number = preserve_frames ? frame_number : frame_number - first;
                for (std::size_t c = 0; c < 3; ++c) moves = moves || !close(now.m[c][3], still[9 + c]);
                // The turn against its rest: MSTS's rows are the columns.
                for (std::size_t r = 0; r < 3 && !turns; ++r)
                    for (std::size_t c = 0; c < 3; ++c) turns = turns || std::abs(now.m[r][c] - still[c * 3 + r]) > 1e-4;
                made.positions.push_back({.frame = number, .value = {static_cast<float>(now.m[0][3]) + 0.0f, static_cast<float>(now.m[1][3]) + 0.0f, static_cast<float>(now.m[2][3]) + 0.0f}});
                // MSTS keeps a turn's conjugate (formats::set_rotation).
                float stored[4]{static_cast<float>(-(*q)[0]) + 0.0f, static_cast<float>(-(*q)[1]) + 0.0f, static_cast<float>(-(*q)[2]) + 0.0f,
                                static_cast<float>((*q)[3])};
                // The channel's sign carries the path of an exactly
                // 180-degree turn; keep the key the same sign as its source.
                const float wanted[4]{static_cast<float>(turn[0]), static_cast<float>(turn[1]), static_cast<float>(-turn[2]),
                                      static_cast<float>(turn[3])};
                const float dot = stored[0] * wanted[0] + stored[1] * wanted[1] + stored[2] * wanted[2] + stored[3] * wanted[3];
                if (dot < 0.0f)
                    for (auto& v : stored) v = -v;
                made.rotations.push_back({.frame = number, .value = {stored[0], stored[1], stored[2], stored[3]}});
                last = (std::max)(last, number);
            }
            if (scaled) say(out.warnings, ImportText::scale_keys_left_out);
            if (!moves) made.positions.clear();
            if (!turns) made.rotations.clear();
            if (!moves && !turns) continue;
            animation.nodes.push_back(std::move(made));
        }
        // A malformed source key list (repeated or out-of-order frames) is
        // kept verbatim in extras; the sampled channels stay for other glTF
        // viewers.
        if (const auto* raw = animation_orts ? animation_orts->find("raw_nodes") : nullptr; raw && raw->is_array()) {
            std::vector<formats::ShapeAnimationNode> nodes;
            for (const auto& item : raw->items) {
                if (!item.is_object()) continue;
                formats::ShapeAnimationNode node;
                if (const auto* name = item.find("name"); name && name->is_string()) node.name = name->string;
                if (const auto* matrix = item.find("matrix_index"); matrix && matrix->is_number() && std::isfinite(matrix->number))
                    node.matrix_index = static_cast<std::int32_t>(std::clamp(std::lround(matrix->number), -1L, 65535L));
                if (const auto* list = item.find("positions"); list && list->is_array()) {
                    for (const auto& key : list->items) {
                        if (!key.is_array() || key.items.size() < 4) continue;
                        formats::ShapePositionKey made{};
                        bool ok = true;
                        for (std::size_t k = 0; k < 4; ++k) ok = ok && key.items[k].is_number() && std::isfinite(key.items[k].number);
                        if (!ok) continue;
                        made.frame = static_cast<std::uint32_t>(std::max<long>(0, std::lround(key.items[0].number)));
                        for (std::size_t k = 0; k < 3; ++k) made.value[k] = static_cast<float>(key.items[k + 1].number);
                        node.positions.push_back(made);
                    }
                }
                if (const auto* list = item.find("rotations"); list && list->is_array()) {
                    for (const auto& key : list->items) {
                        if (!key.is_array() || key.items.size() < 5) continue;
                        formats::ShapeRotationKey made{};
                        bool ok = true;
                        for (std::size_t k = 0; k < 5; ++k) ok = ok && key.items[k].is_number() && std::isfinite(key.items[k].number);
                        if (!ok) continue;
                        made.frame = static_cast<std::uint32_t>(std::max<long>(0, std::lround(key.items[0].number)));
                        for (std::size_t k = 0; k < 4; ++k) made.value[k] = static_cast<float>(key.items[k + 1].number);
                        node.rotations.push_back(made);
                    }
                }
                nodes.push_back(std::move(node));
            }
            if (!nodes.empty()) animation.nodes = std::move(nodes);
        }
        if (animation.nodes.empty()) continue;
        animation.frame_count = preserve_frames && has_declared_frame_count ? declared_frame_count : last + 1;
        m.animations.push_back(std::move(animation));
    }
    if (!holds.empty()) {
        // The bones' own: a clip for each animation that moves one, its keys
        // as the file has them.
        for (cgltf_size a = 0; a < data->animations_count && keys < most_keys; ++a) {
            const auto& source = data->animations[a];
            std::map<std::int32_t, std::array<Track, 3>> tracks; // by the rig's joint: the moves, the turns, the sizes
            double start = 1e30, end = 0.0;
            for (cgltf_size k = 0; k < source.channels_count; ++k) {
                const auto& channel = source.channels[k];
                if (!channel.target_node || !channel.sampler) continue;
                const int which = channel.target_path == cgltf_animation_path_type_translation ? 0
                                  : channel.target_path == cgltf_animation_path_type_rotation  ? 1
                                  : channel.target_path == cgltf_animation_path_type_scale     ? 2
                                                                                               : -1;
                const auto found = index_of.find(channel.target_node);
                if (which < 0 || found == index_of.end() || joint_of[static_cast<std::size_t>(found->second)] < 0) continue;
                auto track = track_of(*channel.sampler, which == 1 ? 4 : 3);
                if (track.empty()) continue;
                keys += track.times.size();
                start = (std::min)(start, double{track.times.front()});
                end = (std::max)(end, double{track.times.back()});
                tracks[joint_of[static_cast<std::size_t>(found->second)]][static_cast<std::size_t>(which)] = std::move(track);
            }
            if (tracks.empty()) continue;
            anim::RawClip raw;
            raw.name = text_or(source.name, "clip" + std::to_string(a));
            // Two of one name: the second is asked for by another.
            for (int n = 2; rig->clip(raw.name); ++n) raw.name = text_or(source.name, "clip" + std::to_string(a)) + "_" + std::to_string(n);
            raw.duration = static_cast<float>(end - start);
            const bool said = extras_of(source.extras.data, raw);
            for (const auto& [joint, three] : tracks) {
                anim::RawTrack track{.joint = static_cast<std::uint16_t>(joint)};
                keys_of(three[0], start, track.move_times, track.moves, [&](const std::array<double, 4>& v) {
                    return glm::vec3(static_cast<float>(axes.m[0][0] * v[0] + axes.m[0][1] * v[1] + axes.m[0][2] * v[2]) + 0.0f,
                                     static_cast<float>(axes.m[1][0] * v[0] + axes.m[1][1] * v[1] + axes.m[1][2] * v[2]) + 0.0f,
                                     static_cast<float>(axes.m[2][0] * v[0] + axes.m[2][1] * v[1] + axes.m[2][2] * v[2]) + 0.0f);
                });
                keys_of(three[1], start, track.turn_times, track.turns, [&](const std::array<double, 4>& v) {
                    return anim::transform_of(matrix34(axes * detail::placed({0.0, 0.0, 0.0}, v, {1.0, 1.0, 1.0}) * *axes_back)).turn;
                });
                keys_of(three[2], start, track.scale_times, track.scales, [&](const std::array<double, 4>& v) {
                    const auto size = axes * detail::placed({0.0, 0.0, 0.0}, {0.0, 0.0, 0.0, 1.0}, {v[0], v[1], v[2]}) * *axes_back;
                    return glm::vec3(static_cast<float>(size.m[0][0]), static_cast<float>(size.m[1][1]), static_cast<float>(size.m[2][2]));
                });
                track.move_step = three[0].kind == cgltf_interpolation_type_step;
                track.turn_step = three[1].kind == cgltf_interpolation_type_step;
                track.scale_step = three[2].kind == cgltf_interpolation_type_step;
                raw.tracks.push_back(std::move(track));
            }
            auto clip = anim::make_clip(std::move(raw), rig->joints);
            if (!said) clip.loop = goes_round(clip, rig->joints);
            rig->clips.push_back(std::make_shared<const anim::Clip>(std::move(clip)));
        }
        m.influences.resize(m.vertices.size());
        m.rig = std::move(rig);
    }
    detail::complete_model(out, options);
    return out;
}

GltfFiles gltf_files(const std::string_view bytes) {
    GltfFiles out;
    const cgltf_options parse_options{};
    cgltf_data* parsed = nullptr;
    if (cgltf_parse(&parse_options, bytes.data(), bytes.size(), &parsed) != cgltf_result_success) return out;
    const std::unique_ptr<cgltf_data, decltype(&cgltf_free)> data(parsed, &cgltf_free);
    const auto add = [&](const char* uri) {
        auto written = unescaped(uri);
        if (written.empty() || written.starts_with("data:")) return;
        written.resize(cgltf_decode_uri(written.data()));
        const auto file = model_file_name(written);
        auto& list = file ? out.files : out.refused;
        auto name = file ? *file : detail::as_utf8(written);
        if (std::find(list.begin(), list.end(), name) == list.end()) list.push_back(std::move(name));
    };
    for (cgltf_size i = 0; i < data->buffers_count; ++i) add(data->buffers[i].uri);
    for (cgltf_size i = 0; i < data->images_count; ++i) add(data->images[i].uri);
    return out;
}

} // namespace openrts::assets
