#include <openrts/trainz/obs.hpp>

#include <cstring>

namespace openrts::trainz {

namespace {

std::uint32_t u32_at(const std::string_view bytes, const std::size_t at) {
    return static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[at])) |
           static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[at + 1])) << 8 |
           static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[at + 2])) << 16 |
           static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[at + 3])) << 24;
}

float f32_at(const std::string_view bytes, const std::size_t at) {
    const auto bits = u32_at(bytes, at);
    float value = 0.0f;
    std::memcpy(&value, &bits, sizeof value);
    return value;
}

std::int16_t i16_at(const std::string_view bytes, const std::size_t at) {
    return static_cast<std::int16_t>(static_cast<std::uint16_t>(static_cast<unsigned char>(bytes[at])) |
                                     static_cast<std::uint16_t>(static_cast<unsigned char>(bytes[at + 1])) << 8);
}

bool printable_tag(const char* tag) {
    for (int i = 0; i < 4; ++i) {
        const auto c = static_cast<unsigned char>(tag[i]);
        if (c != 0 && (c < 0x20 || c > 0x7e)) return false;
    }
    return true;
}

} // namespace

ObsParseResult parse_obs(const std::string_view bytes) {
    ObsParseResult result;
    if (bytes.size() < 8) {
        result.warning = "obs file too short";
        return result;
    }
    std::size_t pos = 8;
    while (pos + 20 <= bytes.size()) {
        const std::uint32_t uid = u32_at(bytes, pos);
        if (uid == 0xffffffffu) break;
        const char* tag = bytes.data() + pos + 4;
        if (!printable_tag(tag)) break;
        const std::uint32_t content = u32_at(bytes, pos + 8);
        const std::uint32_t user_version = u32_at(bytes, pos + 12);
        const std::uint32_t payload_size = u32_at(bytes, pos + 16);
        if (payload_size > bytes.size() - pos - 20) break;
        const std::size_t payload = pos + 20;
        const auto placement_at = [&]() -> std::size_t {
            if (payload_size < 21) return static_cast<std::size_t>(-1);
            const auto first = static_cast<unsigned char>(bytes[payload]);
            if (first == 1) return payload; // sbom: the placement block directly
            if (first != 5) return static_cast<std::size_t>(-1);
            // Other object classes: a 10-byte wrapper, optional saved
            // properties as an ACS$ chump, then the placement block.
            if (payload_size >= 26 && std::string_view(bytes.data() + payload + 10, 4) == "ACS$") {
                const auto content_length = u32_at(bytes, payload + 22);
                const std::size_t at = payload + 26 + content_length;
                if (content_length <= payload_size - 26 && at + 21 <= payload + payload_size &&
                    static_cast<unsigned char>(bytes[at]) == 1)
                    return at;
                return static_cast<std::size_t>(-1);
            }
            if (payload + 10 + 21 > payload + payload_size) return static_cast<std::size_t>(-1);
            if (static_cast<unsigned char>(bytes[payload + 10]) == 1) return payload + 10;
            return static_cast<std::size_t>(-1);
        }();
        if (placement_at != static_cast<std::size_t>(-1)) {
            ObsObject object;
            object.uid = uid;
            object.kuid = kuid_from_packed(user_version, content);
            for (int k = 0; k < 4; ++k) object.tag[static_cast<std::size_t>(k)] = tag[k];
            object.board_x = i16_at(bytes, placement_at + 1);
            object.board_y = i16_at(bytes, placement_at + 3);
            object.x = f32_at(bytes, placement_at + 5);
            object.y = f32_at(bytes, placement_at + 9);
            object.z = f32_at(bytes, placement_at + 13);
            object.rotation = f32_at(bytes, placement_at + 17);
            result.objects.push_back(object);
        }
        pos += 20 + static_cast<std::size_t>(payload_size);
    }
    return result;
}

} // namespace openrts::trainz
