#include <openrts/trainz/trackfile.hpp>

#include <cmath>
#include <cstring>

namespace openrts::trainz {

namespace {

std::uint32_t le32(const char* data) {
    return static_cast<std::uint32_t>(static_cast<unsigned char>(data[0])) |
           static_cast<std::uint32_t>(static_cast<unsigned char>(data[1])) << 8 |
           static_cast<std::uint32_t>(static_cast<unsigned char>(data[2])) << 16 |
           static_cast<std::uint32_t>(static_cast<unsigned char>(data[3])) << 24;
}

std::int16_t le16s(const char* data) {
    const auto bits = static_cast<std::uint16_t>(static_cast<unsigned char>(data[0]) |
                                                 static_cast<unsigned short>(static_cast<unsigned char>(data[1])) << 8);
    return static_cast<std::int16_t>(bits);
}

float le_f32(const char* data) {
    const std::uint32_t bits = le32(data);
    float value = 0.0f;
    std::memcpy(&value, &bits, sizeof value);
    return value;
}

bool unit_vector(const std::array<float, 3>& v) {
    const double length = std::sqrt(static_cast<double>(v[0]) * v[0] + static_cast<double>(v[1]) * v[1] + static_cast<double>(v[2]) * v[2]);
    return std::isfinite(length) && length > 0.5 && length < 1.5;
}

} // namespace

TrkParseResult parse_trk_file(const std::string_view bytes) {
    TrkParseResult result;
    if (bytes.size() < 12 || le32(bytes.data()) != 8) {
        result.error = "not a Trainz trk file";
        return result;
    }
    std::size_t pos = 12;
    while (pos + 20 <= bytes.size()) {
        if (bytes.substr(pos, 4) != "tSkt") break;
        const std::uint32_t content = le32(bytes.data() + pos + 4);
        const std::uint32_t packed_user = le32(bytes.data() + pos + 8);
        const std::uint32_t length = le32(bytes.data() + pos + 12);
        if (length < 20 || length > bytes.size() - pos - 20) break;
        const char* payload = bytes.data() + pos + 20;
        TrkSegment segment;
        segment.first_vertex = le32(payload);
        segment.second_vertex = le32(payload + 4);
        segment.flags = le32(payload + 16);
        segment.kuid = kuid_from_packed(packed_user, content);
        // The payload carries the same asset id after the two vertex ids;
        // prefer it when present, since the chunk header may omit the
        // packed version bits.
        const std::uint32_t payload_content = le32(payload + 8);
        const std::uint32_t payload_user = le32(payload + 12);
        if (payload_content != 0) segment.kuid = kuid_from_packed(payload_user != 0 ? payload_user : packed_user, payload_content);
        if (length >= 62) {
            segment.length = le_f32(payload + 30);
            for (int k = 0; k < 3; ++k) {
                segment.tangent_first[static_cast<std::size_t>(k)] = le_f32(payload + 38 + k * 4);
                segment.tangent_second[static_cast<std::size_t>(k)] = le_f32(payload + 50 + k * 4);
            }
            segment.has_tangents = segment.length > 0.0f && std::isfinite(segment.length) &&
                                   unit_vector(segment.tangent_first) && unit_vector(segment.tangent_second);
        }
        result.segments.push_back(segment);
        pos += 20 + length;
    }
    return result;
}

VtxParseResult parse_vtx_file(const std::string_view bytes) {
    VtxParseResult result;
    if (bytes.size() < 12 || le32(bytes.data()) != 8) {
        result.error = "not a Trainz vtx file";
        return result;
    }
    std::size_t pos = 12;
    std::uint32_t current = le32(bytes.data() + 8);
    while (pos + 20 <= bytes.size()) {
        if (bytes.substr(pos, 4) != "xVkt") break;
        const std::uint32_t length = le32(bytes.data() + pos + 12);
        if (length < 24 || length > bytes.size() - pos - 20) break;
        const char* payload = bytes.data() + pos + 20;
        if (current != 0xffffffffu) {
            VtxVertex vertex;
            vertex.id = current;
            vertex.board_x = le16s(payload);
            vertex.board_y = le16s(payload + 2);
            vertex.x = le_f32(payload + 4);
            vertex.y = le_f32(payload + 8);
            vertex.z = le_f32(payload + 12);
            result.vertices.push_back(vertex);
        }
        current = le32(payload + length - 4);
        pos += 20 + length;
    }
    return result;
}

} // namespace openrts::trainz
