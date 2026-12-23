#include <openrts/trainz/srt.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace openrts::trainz {

namespace {

class SrtReader {
public:
    SrtReader(const std::string_view bytes) : data_(bytes) {}

    [[nodiscard]] bool ok() const { return ok_ && pos_ <= data_.size(); }
    [[nodiscard]] bool big_endian() const { return big_; }
    [[nodiscard]] std::size_t position() const { return pos_; }
    void set_big_endian(const bool big) { big_ = big; }
    void seek(const std::size_t pos) {
        if (pos > data_.size()) ok_ = false;
        else pos_ = pos;
    }
    bool skip(const std::size_t count) {
        if (!ok_ || count > data_.size() - pos_) {
            ok_ = false;
            return false;
        }
        pos_ += count;
        return true;
    }
    bool align4() {
        const std::size_t aligned = (pos_ + 3) & ~std::size_t{3};
        return skip(aligned - pos_);
    }
    std::uint8_t u8() {
        if (!ok_ || pos_ >= data_.size()) {
            ok_ = false;
            return 0;
        }
        return static_cast<std::uint8_t>(data_[pos_++]);
    }
    std::uint16_t u16() {
        if (!ok_ || pos_ + 2 > data_.size()) {
            ok_ = false;
            return 0;
        }
        const auto a = static_cast<unsigned char>(data_[pos_]);
        const auto b = static_cast<unsigned char>(data_[pos_ + 1]);
        pos_ += 2;
        return static_cast<std::uint16_t>(big_ ? (a << 8) | b : (b << 8) | a);
    }
    std::uint32_t u32() {
        if (!ok_ || pos_ + 4 > data_.size()) {
            ok_ = false;
            return 0;
        }
        const auto a = static_cast<unsigned char>(data_[pos_]);
        const auto b = static_cast<unsigned char>(data_[pos_ + 1]);
        const auto c = static_cast<unsigned char>(data_[pos_ + 2]);
        const auto d = static_cast<unsigned char>(data_[pos_ + 3]);
        pos_ += 4;
        if (big_) return static_cast<std::uint32_t>(a) << 24 | static_cast<std::uint32_t>(b) << 16 | static_cast<std::uint32_t>(c) << 8 | d;
        return static_cast<std::uint32_t>(d) << 24 | static_cast<std::uint32_t>(c) << 16 | static_cast<std::uint32_t>(b) << 8 | a;
    }
    std::int32_t i32() { return static_cast<std::int32_t>(u32()); }
    float f32() {
        const std::uint32_t bits = u32();
        float value = 0.0f;
        std::memcpy(&value, &bits, sizeof value);
        return value;
    }
    [[nodiscard]] const char* pointer() const { return data_.data(); }
    [[nodiscard]] std::size_t size() const { return data_.size(); }
    [[nodiscard]] std::string_view view(const std::size_t at, const std::size_t count) const {
        if (at > data_.size() || count > data_.size() - at) return {};
        return data_.substr(at, count);
    }

private:
    std::string_view data_;
    std::size_t pos_ = 0;
    bool ok_ = true;
    bool big_ = false;
};

float half_to_float(const std::uint16_t half) {
    const std::uint32_t sign = static_cast<std::uint32_t>(half >> 15) << 31;
    std::uint32_t exponent = (half >> 10) & 0x1f;
    std::uint32_t mantissa = half & 0x3ff;
    std::uint32_t bits = 0;
    if (exponent == 0) {
        if (mantissa == 0) {
            bits = sign;
        } else {
            exponent = 127 - 15 + 1;
            while ((mantissa & 0x400) == 0) {
                mantissa <<= 1;
                --exponent;
            }
            mantissa &= 0x3ff;
            bits = sign | exponent << 23 | mantissa << 13;
        }
    } else if (exponent == 31) {
        bits = sign | 0x7f800000u | mantissa << 13;
    } else {
        bits = sign | (exponent + 127 - 15) << 23 | mantissa << 13;
    }
    float value = 0.0f;
    std::memcpy(&value, &bits, sizeof value);
    return value;
}

std::uint32_t read_u32_at(const std::string_view bytes, const std::size_t at, const bool big) {
    if (at + 4 > bytes.size()) return 0;
    const auto a = static_cast<unsigned char>(bytes[at]);
    const auto b = static_cast<unsigned char>(bytes[at + 1]);
    const auto c = static_cast<unsigned char>(bytes[at + 2]);
    const auto d = static_cast<unsigned char>(bytes[at + 3]);
    if (big) return static_cast<std::uint32_t>(a) << 24 | static_cast<std::uint32_t>(b) << 16 | static_cast<std::uint32_t>(c) << 8 | d;
    return static_cast<std::uint32_t>(d) << 24 | static_cast<std::uint32_t>(c) << 16 | static_cast<std::uint32_t>(b) << 8 | a;
}

std::uint16_t read_u16_at(const std::string_view bytes, const std::size_t at, const bool big) {
    if (at + 2 > bytes.size()) return 0;
    const auto a = static_cast<unsigned char>(bytes[at]);
    const auto b = static_cast<unsigned char>(bytes[at + 1]);
    return static_cast<std::uint16_t>(big ? (a << 8) | b : (b << 8) | a);
}

struct PropertyRef {
    std::uint8_t format = 0xff;
    std::uint8_t offset = 0xff;
};

using PropertyMap = std::map<std::pair<std::uint8_t, std::uint8_t>, PropertyRef>;

PropertyMap property_map(const std::string_view block, const std::size_t stride) {
    PropertyMap map;
    // SRT 6.0 stores 18 attribute descriptors of 13 bytes from byte 429;
    // each lists up to four (property, component, offset) components.
    for (std::size_t a = 0; a < 18; ++a) {
        const std::size_t at = 429 + a * 13;
        if (at + 13 > block.size()) break;
        const auto format = static_cast<std::uint8_t>(block[at]);
        if (format > 2) continue;
        for (std::size_t i = 0; i < 4; ++i) {
            const auto property = static_cast<std::uint8_t>(block[at + 1 + i]);
            const auto component = static_cast<std::uint8_t>(block[at + 5 + i]);
            const auto offset = static_cast<std::uint8_t>(block[at + 9 + i]);
            if (property >= 64 || component >= 4 || offset >= stride) continue;
            map.emplace(std::pair{property, component}, PropertyRef{format, offset});
        }
    }
    return map;
}

bool read_component(const std::string_view vertices, const std::size_t base, const PropertyMap& map, const std::uint8_t property,
                    const std::uint8_t component, const bool big, float& out) {
    const auto it = map.find(std::pair{property, component});
    if (it == map.end()) return false;
    const auto at = base + it->second.offset;
    if (it->second.format == 0) {
        if (at + 4 > vertices.size()) return false;
        const std::uint32_t bits = read_u32_at(vertices, at, big);
        std::memcpy(&out, &bits, sizeof out);
        return true;
    }
    if (it->second.format == 1) {
        if (at + 2 > vertices.size()) return false;
        out = half_to_float(read_u16_at(vertices, at, big));
        return true;
    }
    if (at >= vertices.size()) return false;
    out = static_cast<float>(static_cast<unsigned char>(vertices[at])) / 255.0f * 2.0f - 1.0f;
    return true;
}

} // namespace

ImModel parse_srt(const std::string_view bytes) {
    ImModel model;
    model.info_version = 6;
    SrtReader reader(bytes);
    const auto header = bytes.substr(0, std::min<std::size_t>(16, bytes.size()));
    if (header.size() < 16 || header.substr(0, 10) != "SRT 06.0.0") {
        model.error = "not an SRT 06.0.0 file";
        return model;
    }
    reader.seek(16);
    const auto endian_byte = reader.u8();
    reader.u8(); // coordinate system
    reader.u8(); // texcoords flipped
    reader.u8(); // reserved
    reader.set_big_endian(endian_byte != 0);
    const bool big = reader.big_endian();
    for (int i = 0; i < 6; ++i) (void)reader.f32();       // extents
    (void)reader.u32();
    for (int i = 0; i < 4; ++i) (void)reader.f32();       // LOD distances
    if (!reader.skip(1308 + 31) || !reader.align4()) {    // wind, additional data
        model.error = "SRT header is truncated";
        return model;
    }
    // String table (v6: 16 byte preamble, count, padded lengths, strings).
    reader.skip(16);
    const auto string_count = reader.u32();
    if (!reader.ok() || string_count > 20000) {
        model.error = "SRT string table is invalid";
        return model;
    }
    std::vector<std::uint32_t> string_lengths(string_count);
    for (std::uint32_t i = 0; i < string_count; ++i) {
        (void)reader.u32();
        string_lengths[i] = reader.u32();
    }
    std::vector<std::string> strings;
    strings.reserve(string_count);
    for (std::uint32_t i = 0; i < string_count; ++i) {
        const auto length = string_lengths[i];
        if (!reader.ok() || length > bytes.size() - reader.position()) {
            model.error = "SRT string table runs out of the file";
            return model;
        }
        std::string text(bytes.substr(reader.position(), length));
        reader.skip(length);
        while (!text.empty() && text.back() == '\0') text.pop_back();
        strings.push_back(std::move(text));
    }
    if (!reader.align4()) {
        model.error = "SRT string table alignment is invalid";
        return model;
    }
    // Collision objects, billboards, custom data.
    const auto collision_count = reader.u32();
    if (!reader.ok() || collision_count > 100000 || !reader.skip(static_cast<std::size_t>(collision_count) * 36)) {
        model.error = "SRT collision objects are invalid";
        return model;
    }
    reader.skip(12);
    const auto billboard_count = reader.u32();
    if (!reader.ok() || billboard_count > 100000 || !reader.skip(static_cast<std::size_t>(billboard_count) * 17)) {
        model.error = "SRT billboards are invalid";
        return model;
    }
    if (!reader.align4()) return model;
    const auto cutout_vertices = reader.u32();
    const auto cutout_indices = reader.u32();
    if (!reader.ok() || (cutout_vertices > 0 && cutout_indices > 0 &&
                         !reader.skip(static_cast<std::size_t>(cutout_vertices) * 8 + static_cast<std::size_t>(cutout_indices) * 2))) {
        model.error = "SRT billboard cutouts are invalid";
        return model;
    }
    if (!reader.align4()) return model;
    if (!reader.skip(84 + 20)) { // horizontal billboard and custom data
        model.error = "SRT billboards are truncated";
        return model;
    }
    // Render states: primary blocks of 680 bytes each.
    const auto state_count = reader.u32();
    const auto has_depth = reader.u32() == 1;
    const auto has_shadow = reader.u32() == 1;
    (void)reader.u32(); // shader path string
    if (!reader.ok() || state_count > 4096) {
        model.error = "SRT render states are invalid";
        return model;
    }
    constexpr std::size_t v6_state_size = 680;
    const auto primary_base = reader.position();
    if (!reader.skip(static_cast<std::size_t>(state_count) * v6_state_size)) {
        model.error = "SRT render state blocks are truncated";
        return model;
    }
    if (has_depth && !reader.skip(static_cast<std::size_t>(state_count) * v6_state_size)) return model;
    if (has_shadow && !reader.skip(static_cast<std::size_t>(state_count) * v6_state_size)) return model;
    const auto copies = 1 + (has_depth ? 1 : 0) + (has_shadow ? 1 : 0);
    if (!reader.skip(static_cast<std::size_t>(copies) * v6_state_size)) return model;
    std::vector<std::size_t> state_offsets(state_count);
    for (std::uint32_t i = 0; i < state_count; ++i) state_offsets[i] = primary_base + static_cast<std::size_t>(i) * v6_state_size;

    // LODs and draw calls.
    const auto lod_count = reader.u32();
    if (!reader.ok() || lod_count > 256) {
        model.error = "SRT LOD table is invalid";
        return model;
    }
    struct DrawCall {
        std::int32_t render_state = 0;
        std::uint32_t vertices = 0, indices = 0;
        bool index32 = false;
    };
    struct Lod {
        std::vector<DrawCall> draws;
    };
    // The LOD table (24 bytes per LOD) is stored first, followed by the draw
    // call and bone descriptors of every LOD.
    std::vector<std::array<std::uint32_t, 6>> lod_table(lod_count);
    for (auto& words : lod_table) {
        for (auto& word : words) word = reader.u32();
    }
    if (!reader.ok()) {
        model.error = "SRT LOD table is truncated";
        return model;
    }
    std::vector<Lod> lods(lod_count);
    for (std::size_t lod_index = 0; lod_index < lod_count; ++lod_index) {
        auto& lod = lods[lod_index];
        const auto& lod_words = lod_table[lod_index];
        const auto draw_count = lod_words[0];
        const auto bone_count = lod_words[3];
        if (draw_count > 4096 || bone_count > 4096) {
            model.error = "SRT LOD descriptor is invalid";
            return model;
        }
        lod.draws.reserve(draw_count);
        for (std::uint32_t d = 0; d < draw_count; ++d) {
            std::uint32_t words[10]{};
            for (auto& word : words) word = reader.u32();
            if (!reader.ok()) break;
            DrawCall draw;
            draw.render_state = static_cast<std::int32_t>(words[2]);
            draw.vertices = words[3];
            draw.indices = words[6];
            draw.index32 = (words[7] & 0xffu) != 0;
            lod.draws.push_back(draw);
        }
        if (!reader.skip(static_cast<std::size_t>(bone_count) * 48)) break;
    }
    if (!reader.ok()) {
        model.error = "SRT geometry descriptors are truncated";
        return model;
    }
    // Vertex and index buffers.
    std::size_t chunk_number = 0;
    for (std::size_t lod_index = 0; lod_index < lods.size(); ++lod_index) {
        for (const auto& draw : lods[lod_index].draws) {
            if (draw.render_state < 0 || static_cast<std::size_t>(draw.render_state) >= state_offsets.size()) continue;
            const std::size_t block_at = state_offsets[static_cast<std::size_t>(draw.render_state)];
            const auto block = bytes.substr(block_at, v6_state_size);
            if (block.size() != v6_state_size) break;
            const std::size_t stride = static_cast<unsigned char>(block[663]);
            if (stride < 12 || stride > 2048 || draw.vertices == 0 || draw.indices == 0) continue;
            const std::size_t vertex_bytes = static_cast<std::size_t>(draw.vertices) * stride;
            const std::size_t vertex_at = reader.position();
            if (!reader.skip(vertex_bytes)) break;
            const auto vertex_view = bytes.substr(vertex_at, vertex_bytes);
            const std::size_t index_size = draw.index32 ? 4 : 2;
            const std::size_t index_bytes = static_cast<std::size_t>(draw.indices) * index_size;
            const std::size_t index_at = reader.position();
            if (!reader.skip(index_bytes) || !reader.align4()) break;
            if (draw.vertices > 2'000'000 || draw.indices > 6'000'000) continue;
            const auto map = property_map(block, stride);
            ImChunk chunk;
            chunk.index = static_cast<std::int32_t>(chunk_number++);
            chunk.version = 6;
            chunk.lod = static_cast<std::int32_t>(lod_index);
            chunk.primitive_flags = 4;
            chunk.positions.assign(static_cast<std::size_t>(draw.vertices) * 3, 0.0f);
            chunk.normals.assign(static_cast<std::size_t>(draw.vertices) * 3, 0.0f);
            chunk.uvs.assign(static_cast<std::size_t>(draw.vertices) * 2, 0.0f);
            for (std::uint32_t v = 0; v < draw.vertices; ++v) {
                const std::size_t base = static_cast<std::size_t>(v) * stride;
                float value = 0.0f;
                for (std::uint8_t c = 0; c < 3; ++c) {
                    if (read_component(vertex_view, base, map, 0, c, big, value))
                        chunk.positions[static_cast<std::size_t>(v) * 3 + c] = value;
                    if (read_component(vertex_view, base, map, 1, c, big, value))
                        chunk.normals[static_cast<std::size_t>(v) * 3 + c] = value;
                }
                if (read_component(vertex_view, base, map, 0, 3, big, value)) chunk.uvs[static_cast<std::size_t>(v) * 2] = value;
                if (read_component(vertex_view, base, map, 1, 3, big, value)) chunk.uvs[static_cast<std::size_t>(v) * 2 + 1] = value;
            }
            const std::size_t usable_indices = draw.indices / 3 * 3;
            chunk.indices.reserve(usable_indices);
            for (std::size_t i = 0; i < usable_indices; ++i) {
                const std::uint32_t value = draw.index32 ? read_u32_at(bytes, index_at + i * 4, big)
                                                         : static_cast<std::uint32_t>(read_u16_at(bytes, index_at + i * 2, big));
                chunk.indices.push_back(value < draw.vertices ? value : 0);
            }
            const auto texture_index = read_u32_at(block, 0, big);
            std::string texture;
            if (texture_index < strings.size()) texture = strings[texture_index];
            chunk.material.name = texture.empty() ? "srt_material_" + std::to_string(chunk.index) : texture;
            chunk.material.version = 6;
            chunk.material.two_sided = true;
            chunk.material.alpha_mask = true;
            if (!texture.empty()) chunk.material.textures.push_back({1, texture, 1.0f});
            model.chunks.push_back(std::move(chunk));
        }
    }
    if (!reader.ok()) {
        model.error = "SRT vertex data is truncated";
        return model;
    }
    if (model.chunks.empty()) model.error = "no readable SRT 3D geometry";
    return model;
}

} // namespace openrts::trainz
