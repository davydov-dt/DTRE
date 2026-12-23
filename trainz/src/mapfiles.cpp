#include <openrts/trainz/mapfiles.hpp>

#include <openrts/trainz/chump.hpp>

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

float le_f32(const char* data) {
    const std::uint32_t bits = le32(data);
    float value = 0.0f;
    std::memcpy(&value, &bits, sizeof value);
    return value;
}

std::int16_t le16s(const char* data) {
    return static_cast<std::int16_t>(static_cast<std::uint16_t>(static_cast<unsigned char>(data[0])) |
                                     static_cast<std::uint16_t>(static_cast<unsigned char>(data[1])) << 8);
}

struct Chunk {
    std::array<char, 4> tag{};
    std::uint32_t a = 0, b = 0, length = 0, c = 0;
    std::size_t payload = 0;
};

std::vector<Chunk> chunks_of(const std::string_view bytes, std::string& error) {
    std::vector<Chunk> out;
    if (bytes.size() < 12 || le32(bytes.data()) != 8) {
        error = "not a Trainz mapfile chunk file";
        return out;
    }
    std::size_t pos = 12;
    while (pos + 20 <= bytes.size()) {
        Chunk chunk;
        for (int k = 0; k < 4; ++k) chunk.tag[static_cast<std::size_t>(k)] = bytes[pos + static_cast<std::size_t>(k)];
        bool printable = true;
        for (const char c : chunk.tag) {
            const auto u = static_cast<unsigned char>(c);
            if (u < 0x20 || u > 0x7e) printable = false;
        }
        if (!printable) break;
        chunk.a = le32(bytes.data() + pos + 4);
        chunk.b = le32(bytes.data() + pos + 8);
        chunk.length = le32(bytes.data() + pos + 12);
        chunk.c = le32(bytes.data() + pos + 16);
        if (chunk.length > bytes.size() - pos - 20) break;
        chunk.payload = pos + 20;
        out.push_back(chunk);
        pos += 20 + chunk.length;
    }
    return out;
}

bool tag_is(const std::array<char, 4>& tag, const char* text) {
    return std::memcmp(tag.data(), text, 4) == 0;
}

} // namespace

LayerFile parse_lyr_file(const std::string_view bytes) {
    LayerFile result;
    if (bytes.size() < 6) {
        result.error = "lyr file too short";
        return result;
    }
    result.version = le32(bytes.data());
    std::size_t pos = 4;
    // A layer entry's name length is a u32 before a NUL-terminated printable
    // name and a trailing flags byte. Versions 2 and 4 carry a u16 count; a
    // session's version 2 carries a short per-layer prefix before the length.
    const auto read_name = [&](std::size_t at, std::string& name, std::uint8_t& flags, std::size_t& next) -> bool {
        if (at + 4 > bytes.size()) return false;
        const std::uint32_t length = le32(bytes.data() + at);
        if (length < 2 || length > 256 || at + 4 + length >= bytes.size() + 1) return false;
        if (at + 4 + length + 1 > bytes.size()) return false;
        const std::string_view raw = bytes.substr(at + 4, length);
        if (raw.back() != '\0') return false;
        for (std::size_t k = 0; k + 1 < raw.size(); ++k) {
            const auto u = static_cast<unsigned char>(raw[k]);
            if (u < 0x20 || u > 0x7e) return false;
        }
        name.assign(raw.data(), raw.size() - 1);
        flags = static_cast<std::uint8_t>(bytes[at + 4 + length]);
        next = at + 4 + length + 1;
        return true;
    };
    // Route layer files start the names at offset 6; a session's layer adds a
    // short prefix before the length.
    for (std::size_t skip = 0; skip <= 8 && result.layers.empty(); ++skip) {
        const std::size_t at = 6 + skip;
        if (at >= bytes.size()) break;
        std::string name;
        std::uint8_t flags = 0;
        std::size_t next = 0;
        if (!read_name(at, name, flags, next)) continue;
        result.layers.push_back({std::move(name), flags});
        pos = next;
    }
    if (result.layers.empty()) {
        result.error = "lyr file has no layer names";
        return result;
    }
    while (pos + 4 < bytes.size()) {
        bool found = false;
        for (std::size_t skip = 0; skip <= 8 && pos + skip + 4 < bytes.size(); ++skip) {
            std::string name;
            std::uint8_t flags = 0;
            std::size_t next = 0;
            if (!read_name(pos + skip, name, flags, next)) continue;
            result.layers.push_back({std::move(name), flags});
            pos = next;
            found = true;
            break;
        }
        if (!found) break;
    }
    return result;
}

BookmarkFile parse_bmk_file(const std::string_view bytes) {
    BookmarkFile result;
    if (bytes.size() < 72 || le32(bytes.data()) != 8) {
        result.error = "bmk file too short or not a mapfile";
        return result;
    }
    Bookmark first;
    first.board_x = le16s(bytes.data() + 12);
    first.board_y = le16s(bytes.data() + 14);
    first.x = le_f32(bytes.data() + 16);
    first.y = le_f32(bytes.data() + 20);
    first.z = le_f32(bytes.data() + 24);
    first.angles = {le_f32(bytes.data() + 28), le_f32(bytes.data() + 32), le_f32(bytes.data() + 36)};
    result.bookmarks.push_back(first);
    // A second camera block sits at offset 156 in the 330-byte file; only
    // when its board and position are non-zero is it kept.
    if (bytes.size() >= 180) {
        const std::int32_t bx = le16s(bytes.data() + 156);
        const std::int32_t by = le16s(bytes.data() + 158);
        const float x = le_f32(bytes.data() + 160);
        const float y = le_f32(bytes.data() + 164);
        const float z = le_f32(bytes.data() + 168);
        if ((x != 0.0f || y != 0.0f || z != 0.0f) && std::isfinite(x) && std::isfinite(y) && std::isfinite(z) &&
            std::abs(x) < 5000.0f && std::abs(y) < 5000.0f && std::abs(z) < 1e5f) {
            Bookmark second;
            second.board_x = bx;
            second.board_y = by;
            second.x = x;
            second.y = y;
            second.z = z;
            second.angles = {le_f32(bytes.data() + 172), le_f32(bytes.data() + 176), le_f32(bytes.data() + 180)};
            result.bookmarks.push_back(second);
        }
    }
    return result;
}

RulerFile parse_rlr_file(const std::string_view bytes) {
    RulerFile result;
    std::string error;
    const auto chunks = chunks_of(bytes, error);
    if (!error.empty() && chunks.empty()) {
        // An empty board file is 28 bytes: version 8, kind 0x15, then -1s.
        if (bytes.size() >= 12 && le32(bytes.data()) == 8) return result;
        result.error = error;
        return result;
    }
    for (const auto& chunk : chunks) {
        if (!tag_is(chunk.tag, "eluR") || chunk.length < 24) continue;
        const char* p = bytes.data() + chunk.payload;
        Ruler ruler;
        for (int k = 0; k < 3; ++k) {
            ruler.start[static_cast<std::size_t>(k)] = le_f32(p + k * 4);
            ruler.end[static_cast<std::size_t>(k)] = le_f32(p + 16 + k * 4);
        }
        result.rulers.push_back(ruler);
    }
    return result;
}

RulerIndex parse_rlr_index(const std::string_view bytes) {
    RulerIndex result;
    if (bytes.size() < 16 || le32(bytes.data()) != 2) {
        result.error = "rlr index too short";
        return result;
    }
    const std::uint32_t count = le32(bytes.data() + 4);
    std::size_t pos = 12;
    for (std::uint32_t i = 0; i < count && pos + 9 <= bytes.size(); ++i, pos += 9) {
        RulerIndexEntry entry;
        entry.board_x = le16s(bytes.data() + pos + 5);
        entry.board_y = le16s(bytes.data() + pos + 7);
        result.boards.push_back(entry);
    }
    return result;
}

VehicleFile parse_trc_file(const std::string_view bytes) {
    VehicleFile result;
    if (bytes.size() < 12) {
        result.error = "trc file too short";
        return result;
    }
    if (le32(bytes.data()) != 8) {
        result.error = "not a Trainz trc mapfile";
        return result;
    }
    if (bytes.size() == 32) return result; // the empty route file
    std::string error;
    const auto chunks = chunks_of(bytes, error);
    if (!error.empty()) {
        result.error = error;
        return result;
    }
    for (const auto& chunk : chunks) {
        if (!tag_is(chunk.tag, "tCrt")) continue;
        const std::string_view payload = bytes.substr(chunk.payload, chunk.length);
        struct AcsBlock {
            std::size_t start = 0, end = 0;
            bool has_running_number = false;
            std::string running_number;
        };
        std::vector<AcsBlock> blocks;
        std::size_t search = 0;
        while ((search = payload.find("ACS$", search)) != std::string_view::npos) {
            if (search + 16 > payload.size()) break;
            const std::uint32_t content = le32(payload.data() + search + 12);
            const std::size_t block_end = search + 16 + static_cast<std::size_t>(content);
            if (block_end > payload.size()) {
                ++search;
                continue;
            }
            AcsBlock block{search, block_end, false, {}};
            ChumpConfig config;
            std::string parse_error;
            if (parse_chump_config(payload.substr(search, 16 + static_cast<std::size_t>(content)), config, parse_error)) {
                for (const auto& tag : config.tags) {
                    if (tag.name == "vehicle.runningnumber" && tag.type == TagType::string) {
                        block.has_running_number = true;
                        block.running_number = tag.text;
                        break;
                    }
                }
            }
            if (!block.has_running_number) {
                const std::string_view block_bytes = payload.substr(search, block_end - search);
                const auto key_at = block_bytes.find("vehicle.runningnumber");
                if (key_at != std::string_view::npos) {
                    block.has_running_number = true;
                    std::size_t at = key_at + std::strlen("vehicle.runningnumber");
                    if (at < block_bytes.size() && block_bytes[at] == '\0') ++at;
                    if (at < block_bytes.size() && block_bytes[at] == '\x03') {
                        ++at;
                        const auto nul = block_bytes.find('\0', at);
                        if (nul != std::string_view::npos && nul > at && nul - at < 128)
                            block.running_number = std::string(block_bytes.substr(at, nul - at));
                    }
                }
            }
            blocks.push_back(std::move(block));
            search = block_end;
        }
        const auto inside_block = [&](const std::size_t at) {
            for (const auto& block : blocks)
                if (at >= block.start && at < block.end) return true;
            return false;
        };
        // Each vehicle starts at its running-number chump; its display name
        // sits in a length-prefixed NUL-terminated string of the same record
        // outside the chump blocks.
        for (std::size_t bi = 0; bi < blocks.size(); ++bi) {
            if (!blocks[bi].has_running_number) continue;
            const std::size_t begin = blocks[bi].start;
            std::size_t end = payload.size();
            for (std::size_t bj = bi + 1; bj < blocks.size(); ++bj) {
                if (blocks[bj].has_running_number) {
                    end = blocks[bj].start;
                    break;
                }
            }
            if (end > begin + 320) end = begin + 320;
            Vehicle vehicle;
            vehicle.running_number = blocks[bi].running_number;
            std::size_t best_score = 0;
            for (std::size_t at = begin; at + 6 <= end; ++at) {
                if (inside_block(at)) continue;
                const std::uint32_t length = le32(payload.data() + at);
                if (length < 2 || length > 512 || at + 4 + length > end) continue;
                const std::string_view raw = payload.substr(at + 4, length);
                if (raw.back() != '\0') continue;
                bool printable = true;
                bool letter = false;
                for (std::size_t k = 0; k + 1 < raw.size(); ++k) {
                    const auto u = static_cast<unsigned char>(raw[k]);
                    if (u < 0x20 || u == 0x7f) {
                        printable = false;
                        break;
                    }
                    if ((u >= 'A' && u <= 'Z') || (u >= 'a' && u <= 'z')) letter = true;
                }
                if (!printable || !letter) continue;
                std::string text(raw.data(), raw.size() - 1);
                if (text.size() < 4) continue;
                if (!vehicle.running_number.empty() && text == vehicle.running_number) continue;
                if (text.size() > best_score) {
                    best_score = text.size();
                    vehicle.name = std::move(text);
                }
            }
            if (vehicle.name.empty()) continue;
            result.vehicles.push_back(std::move(vehicle));
        }
    }
    return result;
}

} // namespace openrts::trainz
