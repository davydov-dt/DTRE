#include <openrts/trainz/im.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

namespace openrts::trainz {

namespace {

constexpr std::uint32_t max_vertices = 20'000'000;
constexpr std::uint32_t max_indices = 100'000'000;
constexpr std::uint32_t max_strings = 1'000'000;
constexpr std::uint32_t max_uv_sets = 32;

struct Reader {
    const char* data = nullptr;
    std::size_t pos = 0;
    std::size_t end = 0;
    bool failed = false;

    Reader() = default;
    Reader(const char* bytes, const std::size_t start, const std::size_t finish) : data(bytes), pos(start), end(finish) {}

    [[nodiscard]] std::size_t remaining() const { return pos <= end ? end - pos : 0; }
    [[nodiscard]] bool ok() const { return !failed; }
    [[nodiscard]] std::uint8_t u8() {
        if (remaining() < 1) {
            failed = true;
            return 0;
        }
        return static_cast<std::uint8_t>(data[pos++]);
    }
    [[nodiscard]] std::uint16_t u16() {
        if (remaining() < 2) {
            failed = true;
            return 0;
        }
        const auto value = static_cast<std::uint8_t>(data[pos]) | static_cast<std::uint16_t>(static_cast<std::uint8_t>(data[pos + 1])) << 8;
        pos += 2;
        return static_cast<std::uint16_t>(value);
    }
    [[nodiscard]] std::uint32_t u32() {
        if (remaining() < 4) {
            failed = true;
            return 0;
        }
        const auto value = static_cast<std::uint32_t>(static_cast<std::uint8_t>(data[pos])) |
                           static_cast<std::uint32_t>(static_cast<std::uint8_t>(data[pos + 1])) << 8 |
                           static_cast<std::uint32_t>(static_cast<std::uint8_t>(data[pos + 2])) << 16 |
                           static_cast<std::uint32_t>(static_cast<std::uint8_t>(data[pos + 3])) << 24;
        pos += 4;
        return value;
    }
    [[nodiscard]] float f32() {
        const std::uint32_t bits = u32();
        float value = 0.0f;
        std::memcpy(&value, &bits, sizeof value);
        return value;
    }
    void skip(const std::size_t count) {
        if (count > remaining()) {
            failed = true;
            pos = end;
            return;
        }
        pos += count;
    }
    [[nodiscard]] std::string_view peek4() const {
        if (remaining() < 4) return {};
        return std::string_view(data + pos, 4);
    }
    [[nodiscard]] std::string_view bytes(const std::size_t count) {
        if (count > remaining()) {
            failed = true;
            return {};
        }
        const std::string_view out(data + pos, count);
        pos += count;
        return out;
    }
    [[nodiscard]] Reader sub(const std::size_t count) {
        if (count > remaining()) {
            failed = true;
            return {};
        }
        Reader out(data, pos, pos + count);
        pos += count;
        return out;
    }
    [[nodiscard]] std::string jet_string() {
        if (remaining() < 4) {
            failed = true;
            return {};
        }
        const std::uint32_t raw_length = u32();
        const bool wide = (raw_length & 0x40000000u) != 0;
        const std::uint32_t length = raw_length & 0x3fffffffu;
        if (length > max_strings || length > remaining()) {
            failed = true;
            return {};
        }
        const auto raw = bytes(length);
        std::size_t count = raw.size();
        while (count > 0 && raw[count - 1] == '\0') --count;
        if (!wide) return std::string(raw.substr(0, count));
        std::string out;
        count -= count % 2;
        for (std::size_t i = 0; i < count; i += 2) {
            const auto code = static_cast<std::uint16_t>(static_cast<unsigned char>(raw[i]) | static_cast<unsigned char>(raw[i + 1]) << 8);
            if (code == 0) continue;
            if (code < 0x80) {
                out.push_back(static_cast<char>(code));
            } else if (code < 0x800) {
                out.push_back(static_cast<char>(0xc0 | (code >> 6)));
                out.push_back(static_cast<char>(0x80 | (code & 0x3f)));
            } else {
                out.push_back(static_cast<char>(0xe0 | (code >> 12)));
                out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3f)));
                out.push_back(static_cast<char>(0x80 | (code & 0x3f)));
            }
        }
        return out;
    }
};

bool is_padding(const std::string_view text) {
    for (const char c : text)
        if (c != 0) return false;
    return true;
}

bool parse_mat_layout(Reader& r, const std::int32_t version, const bool with_name, const std::int32_t chunk_index, ImMaterial& out) {
    ImMaterial material;
    material.version = version;
    material.name = "material_" + std::to_string(chunk_index);
    if (with_name) {
        const auto name = r.jet_string();
        if (!r.ok()) return false;
        if (!name.empty()) material.name = name;
        if (version >= 102) {
            const std::uint32_t property_count = r.u32();
            if (!r.ok() || property_count > 100000) return false;
            for (std::uint32_t i = 0; i < property_count; ++i) {
                (void)r.jet_string();
                (void)r.jet_string();
                if (!r.ok()) return false;
            }
        }
    }
    const std::uint32_t two_sided = r.u32();
    if (!r.ok() || two_sided > 1) return false;
    material.two_sided = two_sided != 0;
    material.opacity = version >= 102 ? r.f32() : 1.0f;
    for (int i = 0; i < 3; ++i) material.ambient[i] = r.f32();
    for (int i = 0; i < 3; ++i) material.diffuse[i] = r.f32();
    for (int i = 0; i < 3; ++i) material.specular[i] = r.f32();
    for (int i = 0; i < 3; ++i) material.emissive[i] = r.f32();
    material.shininess = r.f32();
    const std::uint32_t texture_count = r.u32();
    if (!r.ok() || texture_count > 4096) return false;
    for (std::uint32_t i = 0; i < texture_count; ++i) {
        ImTextureSlot slot;
        slot.slot_type = r.u32();
        slot.source = r.jet_string();
        slot.amount = r.f32();
        if (!r.ok()) return false;
        material.textures.push_back(std::move(slot));
    }
    if (!r.ok()) return false;
    out = std::move(material);
    return true;
}

bool parse_material(Reader& r, const std::int32_t chunk_index, ImMaterial& out) {
    const auto version_raw = r.u32();
    if (!r.ok()) return false;
    const auto version = static_cast<std::int32_t>(version_raw);
    const std::size_t payload_start = r.pos;
    const bool candidates[2] = {version >= 102, version < 102};
    const int count = version >= 102 ? 1 : 2;
    for (int i = 0; i < count; ++i) {
        const bool with_name = candidates[i];
        Reader trial(r.data, payload_start, r.end);
        if (parse_mat_layout(trial, version, with_name, chunk_index, out)) return true;
    }
    return false;
}

struct Geometry {
    std::int32_t version = 0;
    std::uint32_t primitive_flags = 4;
    std::uint32_t vertex_count = 0;
    std::uint32_t index_count = 0;
    std::uint32_t face_normal_count = 0;
    std::uint32_t texcoord_sets = 1;
    bool use_tangents = false;
    std::vector<float> positions;
    std::vector<float> uvs;
    std::vector<float> normals;
    std::vector<std::uint32_t> indices;
};

bool parse_geometry_body(Reader r, const Geometry& shape, const int index_size, Geometry& out) {
    const std::size_t min_bytes = static_cast<std::size_t>(shape.vertex_count) * (12 + shape.texcoord_sets * 8) +
                                  static_cast<std::size_t>(shape.index_count) * index_size +
                                  static_cast<std::size_t>(shape.vertex_count) * 12 +
                                  static_cast<std::size_t>(shape.face_normal_count) * 12 +
                                  (shape.version >= 201 && shape.use_tangents ? static_cast<std::size_t>(shape.vertex_count) * 12 : 0);
    if (min_bytes > r.remaining()) return false;
    Geometry geometry = shape;
    geometry.positions.reserve(static_cast<std::size_t>(shape.vertex_count) * 3);
    geometry.uvs.reserve(static_cast<std::size_t>(shape.vertex_count) * 2);
    for (std::uint32_t v = 0; v < shape.vertex_count; ++v) {
        for (int k = 0; k < 3; ++k) geometry.positions.push_back(r.f32());
        for (std::uint32_t set = 0; set < shape.texcoord_sets; ++set) {
            const float u = r.f32();
            const float w = r.f32();
            if (set == 0) {
                geometry.uvs.push_back(u);
                geometry.uvs.push_back(w);
            }
        }
        if (!r.ok()) return false;
    }
    geometry.indices.reserve(shape.index_count);
    std::uint32_t maximum = 0;
    for (std::uint32_t i = 0; i < shape.index_count; ++i) {
        const std::uint32_t value = index_size == 2 ? static_cast<std::uint32_t>(r.u16()) : r.u32();
        if (!r.ok()) return false;
        if (value > maximum) maximum = value;
        geometry.indices.push_back(value);
    }
    if (shape.index_count != 0 && maximum >= shape.vertex_count) return false;
    geometry.normals.reserve(static_cast<std::size_t>(shape.vertex_count) * 3);
    for (std::uint32_t v = 0; v < shape.vertex_count; ++v) {
        for (int k = 0; k < 3; ++k) geometry.normals.push_back(r.f32());
        if (!r.ok()) return false;
    }
    if (shape.face_normal_count != 0) r.skip(static_cast<std::size_t>(shape.face_normal_count) * 12);
    if (shape.version == 104) {
        const std::size_t color_bytes = static_cast<std::size_t>(shape.vertex_count) * 4;
        if (r.remaining() >= color_bytes && color_bytes > 0) r.skip(color_bytes);
    }
    if (shape.version >= 201 && shape.use_tangents) r.skip(static_cast<std::size_t>(shape.vertex_count) * 12);
    if (!r.ok()) return false;
    out = std::move(geometry);
    return true;
}

bool parse_geometry(Reader& r, const std::int32_t chunk_index, Geometry& out) {
    const auto version_raw = r.u32();
    if (!r.ok()) return false;
    const auto version = static_cast<std::int32_t>(version_raw);
    Geometry shape;
    shape.version = version;
    shape.primitive_flags = version >= 101 ? r.u32() : 4;
    const bool tangents = version >= 201 ? r.u32() != 0 : false;
    shape.use_tangents = tangents;
    (void)r.f32(); // area
    shape.vertex_count = r.u32();
    const std::uint32_t primitive_count = r.u32();
    if (version >= 101) {
        shape.index_count = r.u32();
        shape.face_normal_count = r.u32();
    } else {
        const std::uint32_t stride = shape.primitive_flags == 2 ? 2 : (shape.primitive_flags == 1 ? 1 : 3);
        shape.index_count = primitive_count * stride;
        shape.face_normal_count = 0;
    }
    shape.texcoord_sets = (version == 103 || version == 104) ? r.u32() : 1;
    const std::uint32_t max_influences = version >= 102 ? r.u32() : 0;
    (void)max_influences;
    if (version >= 200) (void)r.jet_string();
    if (!r.ok()) return false;
    if (shape.vertex_count > max_vertices || shape.index_count > max_indices || shape.texcoord_sets < 1 ||
        shape.texcoord_sets > max_uv_sets) {
        return false;
    }
    const std::size_t base_start = r.pos;
    const bool wide_first = shape.vertex_count > 65535;
    const int order[2] = {wide_first ? 4 : 2, wide_first ? 2 : 4};
    for (const int index_size : order) {
        Reader trial(r.data, base_start, r.end);
        if (parse_geometry_body(std::move(trial), shape, index_size, out)) {
            (void)chunk_index;
            return true;
        }
    }
    return false;
}

bool parse_mesh_chunk(Reader r, const std::int32_t fallback_index, ImChunk& out) {
    const auto version_raw = r.u32();
    if (!r.ok()) return false;
    out.version = static_cast<std::int32_t>(version_raw);
    std::int32_t chunk_index = fallback_index;
    if (r.remaining() >= 4) {
        const auto next = r.peek4();
        if (next != "MATL" && next != "GEOM" && next != "NINF") chunk_index = static_cast<std::int32_t>(r.u32());
    }
    out.index = chunk_index;
    bool has_material = false;
    bool has_geometry = false;
    Geometry geometry;
    while (r.remaining() >= 8) {
        const auto id = r.bytes(4);
        const std::uint32_t size = r.u32();
        if (!r.ok()) break;
        Reader payload = r.sub(size);
        if (!r.ok()) break;
        if (id == "MATL") {
            ImMaterial material;
            if (parse_material(payload, chunk_index, material)) {
                out.material = std::move(material);
                has_material = true;
            }
        } else if (id == "GEOM") {
            Geometry parsed;
            if (parse_geometry(payload, chunk_index, parsed)) {
                geometry = std::move(parsed);
                has_geometry = true;
            }
        }
    }
    if (!has_material) {
        out.material.name = "material_" + std::to_string(fallback_index);
        out.material.version = 0;
    }
    if (!has_geometry) return false;
    out.primitive_flags = static_cast<std::int32_t>(geometry.primitive_flags);
    out.positions = std::move(geometry.positions);
    out.uvs = std::move(geometry.uvs);
    out.normals = std::move(geometry.normals);
    out.indices = std::move(geometry.indices);
    return true;
}

} // namespace

ImModel parse_im(const std::string_view bytes) {
    ImModel out;
    if (bytes.size() < 4) {
        out.error = "file is too small to be an Indexed Mesh";
        return out;
    }
    Reader r;
    if (bytes.starts_with("JIRF")) {
        if (bytes.size() < 12) {
            out.error = "truncated JIRF header";
            return out;
        }
        const auto bits = [&](const std::size_t at) {
            return static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[at])) |
                   static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[at + 1])) << 8 |
                   static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[at + 2])) << 16 |
                   static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[at + 3])) << 24;
        };
        std::size_t resource_end = 8 + static_cast<std::size_t>(bits(4));
        if (resource_end > bytes.size() || resource_end < 12) resource_end = bytes.size();
        r = Reader(bytes.data(), 8, resource_end);
        if (r.bytes(4) != "IDXM") {
            out.error = "JIRF resource is not an IDXM indexed mesh";
            return out;
        }
    } else if (bytes.starts_with("IDXM")) {
        r = Reader(bytes.data(), 4, bytes.size());
    } else {
        out.error = "not a Trainz Indexed Mesh (missing JIRF/IDXM header)";
        return out;
    }

    while (r.remaining() > 0) {
        if (r.remaining() < 8) break;
        const std::size_t peek_size = (std::min)(r.remaining(), std::size_t{64});
        if (is_padding(std::string_view(r.data + r.pos, peek_size))) break;
        const auto id = r.bytes(4);
        const std::uint32_t size = r.u32();
        if (!r.ok()) break;
        if (size > r.remaining()) {
            out.warnings.push_back("stopped at a truncated chunk");
            break;
        }
        Reader payload = r.sub(size);
        if (id == "INFO") {
            const auto version_raw = payload.u32();
            if (!payload.ok()) continue;
            out.info_version = static_cast<std::int32_t>(version_raw);
            payload.skip(12); // position
            payload.skip(16); // rotation
            (void)payload.u32(); // chunk count
            if (version_raw >= 102 && payload.remaining() >= 8) payload.skip(8);
            if (version_raw >= 104 && payload.remaining() >= 24) payload.skip(24);
        } else if (id == "ATCH") {
            // Attachment points: version (100), count, then each: name
            // length (padded bytes incl. NUL), name bytes, 3x3 matrix and
            // position, all floats in Trainz model axes.
            const auto version = payload.u32();
            const auto count = payload.u32();
            if (!payload.ok() || version != 100 || count > 10000) continue;
            for (std::uint32_t i = 0; i < count && payload.ok(); ++i) {
                const auto name_size = payload.u32();
                if (!payload.ok() || name_size == 0 || name_size > 256) {
                    payload.failed = true;
                    break;
                }
                const auto raw_name = payload.bytes(name_size);
                if (!payload.ok()) break;
                std::string name(raw_name);
                if (const auto nul = name.find('\0'); nul != std::string::npos) name.resize(nul);
                ImAttachment attachment;
                attachment.name = std::move(name);
                for (float& value : attachment.matrix) value = payload.f32();
                for (float& value : attachment.position) value = payload.f32();
                if (payload.ok()) out.attachments.push_back(std::move(attachment));
            }
        } else if (id == "CHNK" || id == "ATTR") {
            ImChunk chunk;
            if (parse_mesh_chunk(payload, static_cast<std::int32_t>(out.chunks.size()), chunk)) {
                out.chunks.push_back(std::move(chunk));
            } else {
                out.warnings.push_back("skipped a damaged mesh chunk");
            }
        }
    }
    if (out.chunks.empty()) out.error = "no readable CHNK/ATTR geometry sections found";
    return out;
}

} // namespace openrts::trainz
