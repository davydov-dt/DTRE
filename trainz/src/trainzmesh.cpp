#include <openrts/trainz/trainzmesh.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace openrts::trainz {

namespace {

std::uint32_t be32(const std::string_view bytes, const std::size_t at) {
    return static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[at])) << 24 |
           static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[at + 1])) << 16 |
           static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[at + 2])) << 8 |
           static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[at + 3]));
}

std::uint32_t le32(const std::string_view bytes, const std::size_t at) {
    return static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[at])) |
           static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[at + 1])) << 8 |
           static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[at + 2])) << 16 |
           static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[at + 3])) << 24;
}

float le_f32(const std::string_view bytes, const std::size_t at) {
    const auto bits = le32(bytes, at);
    float value = 0.0f;
    std::memcpy(&value, &bits, sizeof value);
    return value;
}

std::uint16_t le16(const std::string_view bytes, const std::size_t at) {
    return static_cast<std::uint16_t>(static_cast<unsigned char>(bytes[at]) |
                                      static_cast<unsigned short>(static_cast<unsigned char>(bytes[at + 1])) << 8);
}

std::string lower(std::string_view text) {
    std::string out(text);
    for (auto& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

struct FormatLayout {
    int stride = 0;
    int position = -1;
    int normal = -1;
    int uv0 = -1;
};

FormatLayout parse_format(const std::string& format, const int stride) {
    FormatLayout out;
    out.stride = stride;
    std::size_t pos = format.find('_');
    pos = pos == std::string::npos ? 0 : pos + 1;
    int offset = 0;
    while (pos < format.size()) {
        const std::size_t start = pos;
        while (pos < format.size() && std::isalpha(static_cast<unsigned char>(format[pos]))) ++pos;
        const std::size_t letters_end = pos;
        while (pos < format.size() && std::isdigit(static_cast<unsigned char>(format[pos]))) ++pos;
        const std::size_t digits_end = pos;
        if (pos < format.size() && std::isalpha(static_cast<unsigned char>(format[pos]))) ++pos;
        if (digits_end == letters_end || pos == start) {
            ++pos;
            continue;
        }
        int count = 0;
        for (std::size_t i = letters_end; i < digits_end; ++i) count = count * 10 + (format[i] - '0');
        const char type = format[pos - 1];
        const int size = type == 'f' ? 4 : (type == 'h' || type == 'H' ? 2 : 1);
        const std::string name = format.substr(start, letters_end - start);
        const std::string raw = format.substr(start, pos - start);
        if (name == "P" && out.position < 0) out.position = offset;
        else if (name == "N" && out.normal < 0) out.normal = offset;
        else if (out.uv0 < 0 && raw.size() >= 2 && raw[0] == 'T' && raw[1] == '0') out.uv0 = offset;
        offset += count * size;
    }
    return out;
}

bool is_printable(const std::string_view text) {
    for (const unsigned char c : text)
        if (c < 0x20 || c > 0x7e) return false;
    return true;
}

bool looks_like_texture(const std::string& value) {
    const auto low = lower(value);
    if (low.empty() || low.size() > 260) return false;
    if (low.find(' ') != std::string::npos) return false;
    if (low.find(".texture") != std::string::npos) return true;
    for (const char* ext : {".tga", ".png", ".jpg", ".jpeg", ".bmp", ".dds"}) {
        if (low.size() >= std::strlen(ext) && low.ends_with(ext)) return true;
    }
    return false;
}

std::vector<std::string> material_strings(const std::string_view block) {
    std::vector<std::string> out;
    std::size_t cursor = 0;
    while (cursor < block.size()) {
        const auto nul = block.find('\0', cursor);
        if (nul == std::string_view::npos) break;
        const auto text = block.substr(cursor, nul - cursor);
        if (!text.empty() && cursor >= 4 && is_printable(text) && le32(block, cursor - 4) == text.size() + 1)
            out.emplace_back(text);
        cursor = nul + 1;
    }
    return out;
}

std::string choose_diffuse(const std::vector<std::string>& strings) {
    for (std::size_t i = 0; i + 1 < strings.size(); ++i) {
        const auto key = lower(strings[i]);
        if (key.find("albedo") != std::string::npos || key.find("diffuse") != std::string::npos || key == "txmain" ||
            key == "txprimary" || key == "txtex") {
            if (looks_like_texture(strings[i + 1])) return strings[i + 1];
        }
    }
    for (const auto& value : strings) {
        const auto low = lower(value);
        if (!looks_like_texture(value)) continue;
        if (low.compare(0, 2, "$p") == 0) continue;
        if (low.find("normal") != std::string::npos || low.find("bump") != std::string::npos ||
            low.find("nrm") != std::string::npos || low.find("param") != std::string::npos ||
            low.find("detail") != std::string::npos || low.find("spec") != std::string::npos)
            continue;
        return value;
    }
    return {};
}

} // namespace

ImModel parse_trainzmesh(const std::string_view bytes) {
    ImModel model;
    if (bytes.size() < 64 || bytes.substr(0, 4) != "tzMF") {
        model.error = "not a trainzmesh (missing tzMF header)";
        return model;
    }
    const std::uint32_t header_chunks = be32(bytes, 16);
    const std::uint32_t header_triangles = be32(bytes, 24);
    struct Descriptor {
        std::size_t format_at = 0;
        std::string format;
        std::uint32_t vertices = 0, indices = 0, stride = 0;
        std::size_t data = 0, data_end = 0;
    };
    std::vector<Descriptor> descriptors;
    for (std::size_t i = 0; i + 3 < bytes.size(); ++i) {
        if (!(bytes[i] == 'S' && bytes[i + 1] == '0' && bytes[i + 2] == '_')) continue;
        if (i < 4) continue;
        const auto nul = bytes.find('\0', i);
        if (nul == std::string_view::npos || nul - i > 80) continue;
        const std::string format(bytes.substr(i, nul - i));
        if (!is_printable(format)) continue;
        if (le32(bytes, i - 4) != format.size() + 1) continue;
        const std::size_t counts = nul + 1;
        if (counts + 12 > bytes.size()) continue;
        const std::uint32_t vertices = be32(bytes, counts);
        const std::uint32_t indices = be32(bytes, counts + 4);
        const std::uint32_t stride = be32(bytes, counts + 8);
        if (vertices == 0 || indices == 0 || stride < 12 || vertices > 2'000'000 || indices > 6'000'000 || stride > 4096)
            continue;
        const std::size_t data = counts + 12;
        const std::uint64_t total = static_cast<std::uint64_t>(vertices) * stride + static_cast<std::uint64_t>(indices) * 2;
        if (data + total > bytes.size()) continue;
        Descriptor descriptor;
        descriptor.format_at = i;
        descriptor.format = format;
        descriptor.vertices = vertices;
        descriptor.indices = indices;
        descriptor.stride = stride;
        descriptor.data = data;
        descriptor.data_end = data + static_cast<std::size_t>(total);
        descriptors.push_back(std::move(descriptor));
    }
    std::stable_sort(descriptors.begin(), descriptors.end(), [](const Descriptor& a, const Descriptor& b) { return a.format_at < b.format_at; });
    // Select a non-overlapping subsequence that agrees with the tzMF header
    // (chunk count and total triangle count); this rejects lookalike strings
    // inside material blocks or vertex data.
    const std::size_t wanted_chunks =
        header_chunks > 0 && header_chunks <= 4096 ? static_cast<std::size_t>(header_chunks) : 0;
    std::vector<Descriptor> chunks;
    const auto matches_header = [&](const std::vector<Descriptor>& candidate) {
        if (!wanted_chunks) return true;
        if (candidate.size() != wanted_chunks) return false;
        std::uint64_t triangles = 0;
        for (const auto& chunk : candidate) triangles += chunk.indices / 3;
        return header_triangles == 0 || triangles == header_triangles;
    };
    std::vector<Descriptor> current;
    const auto search = [&](auto&& self, const std::size_t start) -> bool {
        if (current.size() == wanted_chunks) return matches_header(current);
        for (std::size_t i = start; i < descriptors.size(); ++i) {
            const auto& descriptor = descriptors[i];
            if (!current.empty() && current.back().data_end + 21 > descriptor.format_at) continue;
            current.push_back(descriptor);
            if (self(self, i + 1)) return true;
            current.pop_back();
        }
        return false;
    };
    bool found = wanted_chunks != 0 && search(search, 0);
    if (!found) {
        // No usable header count (or it did not match): greedy non-overlapping pass.
        current.clear();
        std::size_t covered = 0;
        for (const auto& descriptor : descriptors) {
            if (descriptor.format_at < covered) continue;
            covered = descriptor.data_end;
            current.push_back(descriptor);
            if (wanted_chunks && current.size() == wanted_chunks) break;
        }
        found = !current.empty();
    }
    chunks = std::move(current);
    if (!found || chunks.empty()) {
        model.error = "no trainzmesh geometry chunks";
        return model;
    }
    for (std::size_t ci = 0; ci < chunks.size(); ++ci) {
        const auto& descriptor = chunks[ci];
        const std::size_t material_end = (ci + 1 < chunks.size() && chunks[ci + 1].format_at >= 25)
                                             ? (std::min)(bytes.size(), chunks[ci + 1].format_at - 21)
                                             : bytes.size();
        const std::size_t material_begin = (std::min)(descriptor.data_end, material_end);
        const auto strings = material_strings(bytes.substr(material_begin, material_end - material_begin));
        const auto layout = parse_format(descriptor.format, static_cast<int>(descriptor.stride));
        const int position_offset = layout.position >= 0 ? layout.position : 0;
        const int normal_offset = layout.normal;
        const int uv_offset = layout.uv0;
        const auto stride = static_cast<std::size_t>(descriptor.stride);
        const auto vertex_count = static_cast<std::size_t>(descriptor.vertices);
        const auto index_count = static_cast<std::size_t>(descriptor.indices);
        if (position_offset < 0 || static_cast<std::uint32_t>(position_offset + 12) > descriptor.stride) continue;
        if (normal_offset >= 0 && static_cast<std::size_t>(normal_offset) + 12 > stride) continue;
        if (uv_offset >= 0 && static_cast<std::size_t>(uv_offset) + 8 > stride) continue;
        ImChunk chunk;
        chunk.index = static_cast<std::int32_t>(ci);
        chunk.version = 2;
        chunk.lod = 0;
        chunk.primitive_flags = 4;
        chunk.positions.resize(vertex_count * 3);
        chunk.normals.assign(vertex_count * 3, 0.0f);
        chunk.uvs.assign(vertex_count * 2, 0.0f);
        for (std::size_t v = 0; v < vertex_count; ++v) {
            const std::size_t base = descriptor.data + v * stride;
            for (int k = 0; k < 3; ++k)
                chunk.positions[v * 3 + static_cast<std::size_t>(k)] = le_f32(bytes, base + static_cast<std::size_t>(position_offset) + static_cast<std::size_t>(k) * 4);
            if (normal_offset >= 0) {
                for (int k = 0; k < 3; ++k)
                    chunk.normals[v * 3 + static_cast<std::size_t>(k)] =
                        le_f32(bytes, base + static_cast<std::size_t>(normal_offset) + static_cast<std::size_t>(k) * 4);
            }
            if (uv_offset >= 0) {
                for (int k = 0; k < 2; ++k)
                    chunk.uvs[v * 2 + static_cast<std::size_t>(k)] =
                        le_f32(bytes, base + static_cast<std::size_t>(uv_offset) + static_cast<std::size_t>(k) * 4);
            }
        }
        chunk.indices.resize(index_count);
        const std::size_t index_base = descriptor.data + vertex_count * stride;
        for (std::size_t i = 0; i < index_count; ++i) {
            const auto value = static_cast<std::uint32_t>(le16(bytes, index_base + i * 2));
            chunk.indices[i] = value < vertex_count ? value : 0;
        }
        const std::string type = strings.empty() ? std::string{} : strings[0];
        const std::string name = strings.size() > 1 ? strings[1] : type;
        chunk.material.name = name.empty() ? "material_" + std::to_string(ci) : name;
        chunk.material.version = 2;
        const auto diffuse = choose_diffuse(strings);
        if (!diffuse.empty()) chunk.material.textures.push_back({1, diffuse, 1.0f});
        model.chunks.push_back(std::move(chunk));
    }
    if (model.chunks.empty()) model.error = "no readable trainzmesh chunks";
    return model;
}

} // namespace openrts::trainz
