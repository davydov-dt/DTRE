#include <openrts/trainz/gnd.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>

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

bool plausible_entry(const std::string_view bytes, const std::size_t at) {
    if (at + 12 > bytes.size()) return false;
    const float weight = f32_at(bytes, at);
    const std::uint32_t cid = u32_at(bytes, at + 4);
    const std::uint32_t a = u32_at(bytes, at + 8);
    if (!std::isfinite(weight) || weight <= 0.001f || weight > 1000.0f) return false;
    if (cid == 0 || cid >= 0x80000000u) return false;
    if ((a & 0x01ffffffu) == 0) return false;
    return true;
}

struct CellTerm {
    std::uint8_t slot = 0;
    std::uint8_t weight = 0;
};

bool parse_cell_at(const std::string_view bytes, std::size_t& pos, std::array<CellTerm, 8>& terms, int& count, float& height) {
    const std::size_t n = bytes.size();
    // 0xfe 0x00 0x00 marks an empty border cell with no stored height.
    if (pos + 3 <= n && static_cast<unsigned char>(bytes[pos]) == 0xfe) {
        count = 0;
        height = std::numeric_limits<float>::quiet_NaN();
        pos += 3;
        return true;
    }
    if (pos + 7 <= n && static_cast<unsigned char>(bytes[pos]) == 0xfd) {
        const auto slot = static_cast<unsigned char>(bytes[pos + 1]);
        if (slot >= 64) return false;
        height = f32_at(bytes, pos + 3);
        terms[0] = {slot, 253};
        count = 1;
        pos += 7;
    } else {
        std::size_t k = 0;
        bool terminated = false;
        while (pos + k < n && k < 180) {
            const auto byte = static_cast<unsigned char>(bytes[pos + k]);
            if (byte == 0xff) {
                terminated = true;
                break;
            }
            if (pos + k + 3 > n) break;
            if (k % 3 == 0) {
                const auto slot = static_cast<unsigned char>(bytes[pos + k]);
                if (slot >= 64) return false;
            }
            k += 3;
        }
        if (!terminated || k == 0) return false;
        const int entry_count = static_cast<int>(k / 3);
        if (entry_count > 8) return false;
        for (int i = 0; i < entry_count; ++i) {
            const std::size_t at = pos + static_cast<std::size_t>(i) * 3;
            terms[static_cast<std::size_t>(i)] = {static_cast<std::uint8_t>(bytes[at]), static_cast<std::uint8_t>(bytes[at + 1])};
        }
        count = entry_count;
        pos += k + 1;
        if (pos + 4 > n) return false;
        height = f32_at(bytes, pos);
        pos += 4;
    }
    return std::isfinite(height) && height >= -20000.0f && height <= 20000.0f;
}

bool parse_grid(const std::string_view bytes, const std::size_t start, const int stride, GndBoard& board) {
    const int cells = stride * stride;
    board.stride = stride;
    board.grid_samples = stride == 148 ? 145 : 73;
    board.spacing = stride == 148 ? 5.0 : 10.0;
    board.heights.assign(static_cast<std::size_t>(cells), std::numeric_limits<float>::quiet_NaN());
    board.cell_layer.assign(static_cast<std::size_t>(cells), 0);
    board.cell_second.assign(static_cast<std::size_t>(cells), 255);
    board.cell_weight.assign(static_cast<std::size_t>(cells), 0);
    board.cell_second_weight.assign(static_cast<std::size_t>(cells), 0);
    std::size_t pos = start;
    std::array<CellTerm, 8> terms{};
    for (int cell = 0; cell < cells; ++cell) {
        int count = 0;
        float height = 0.0f;
        if (!parse_cell_at(bytes, pos, terms, count, height)) return false;
        board.heights[static_cast<std::size_t>(cell)] = height;
        int best = -1, second = -1;
        int best_weight = 0, second_weight = 0;
        for (int i = 0; i < count; ++i) {
            const int slot = terms[static_cast<std::size_t>(i)].slot;
            const int weight = terms[static_cast<std::size_t>(i)].weight;
            if (slot == best) {
                best_weight += weight;
            } else if (slot == second) {
                second_weight += weight;
            } else if (weight > best_weight) {
                second = best;
                second_weight = best_weight;
                best = slot;
                best_weight = weight;
            } else if (weight > second_weight) {
                second = slot;
                second_weight = weight;
            }
        }
        board.cell_layer[static_cast<std::size_t>(cell)] = static_cast<std::uint8_t>(best < 0 ? 0 : best);
        board.cell_weight[static_cast<std::size_t>(cell)] = static_cast<std::uint8_t>((std::min)(best_weight, 255));
        board.cell_second[static_cast<std::size_t>(cell)] = static_cast<std::uint8_t>(second < 0 ? 255 : second);
        board.cell_second_weight[static_cast<std::size_t>(cell)] = static_cast<std::uint8_t>((std::min)(second_weight, 255));
    }
    // Empty border cells have no height; continue the terrain from their
    // nearest filled neighbours instead of dropping the board.
    for (int pass = 0; pass < 8; ++pass) {
        bool missing = false;
        std::vector<float> filled = board.heights;
        for (int col = 0; col < stride; ++col) {
            for (int row = 0; row < stride; ++row) {
                const std::size_t index = static_cast<std::size_t>(col) * static_cast<std::size_t>(stride) +
                                          static_cast<std::size_t>(row);
                if (std::isfinite(board.heights[index])) continue;
                missing = true;
                float sum = 0.0f;
                int count_neighbours = 0;
                const auto add = [&](const int cc, const int rr) {
                    if (cc < 0 || rr < 0 || cc >= stride || rr >= stride) return;
                    const float value = board.heights[static_cast<std::size_t>(cc) * static_cast<std::size_t>(stride) +
                                                      static_cast<std::size_t>(rr)];
                    if (!std::isfinite(value)) return;
                    sum += value;
                    ++count_neighbours;
                };
                add(col - 1, row);
                add(col + 1, row);
                add(col, row - 1);
                add(col, row + 1);
                if (count_neighbours > 0) filled[index] = sum / static_cast<float>(count_neighbours);
            }
        }
        board.heights = std::move(filled);
        if (!missing) break;
    }
    for (auto& height : board.heights)
        if (!std::isfinite(height)) height = 0.0f;
    return true;
}

} // namespace

GndParseResult parse_gnd(const std::string_view bytes) {
    GndParseResult result;
    if (bytes.size() < 1012 + 8 || bytes.size() < 16) {
        result.error = "gnd file too short";
        return result;
    }
    const std::uint32_t version = u32_at(bytes, 0);
    if (version != 0x15) {
        result.error = "unsupported gnd version " + std::to_string(version);
        return result;
    }
    GndBoard board;
    std::size_t pos = 8;
    int slot = 0;
    int used = 0;
    while (pos + 4 <= (std::min)(bytes.size(), std::size_t{1008})) {
        if (pos + 12 <= bytes.size() && plausible_entry(bytes, pos)) {
            if (slot > 63) break;
            if (board.layers.size() <= static_cast<std::size_t>(slot)) board.layers.resize(static_cast<std::size_t>(slot) + 1);
            GndLayer layer;
            layer.kuid = kuid_from_packed(u32_at(bytes, pos + 8), u32_at(bytes, pos + 4));
            layer.valid = true;
            board.layers[static_cast<std::size_t>(slot)] = layer;
            ++used;
            pos += 12;
            ++slot;
        } else if (u32_at(bytes, pos) == 0) {
            pos += 4;
            ++slot;
        } else {
            break;
        }
    }
    if (used == 0) {
        result.error = "gnd header has no ground texture layers";
        return result;
    }
    const std::size_t header_end = 1008 + 8 * static_cast<std::size_t>(used);
    if (header_end + 4 > bytes.size()) {
        result.error = "gnd header runs past the file";
        return result;
    }
    const std::uint32_t sparse_count = u32_at(bytes, header_end);
    std::size_t stream_start = header_end + 4;
    if (sparse_count <= 100000 && static_cast<std::size_t>(sparse_count) * 8 <= bytes.size() - stream_start)
        stream_start += static_cast<std::size_t>(sparse_count) * 8;
    else
        stream_start = header_end;
    // 10 m boards store 76 x 76 cells; 5 m boards 148 x 148. A stream that
    // ends after 5776 cells with the tail marker is a 10 m board.
    bool parsed10 = parse_grid(bytes, stream_start, 76, board);
    if (parsed10) {
        const std::size_t end10 = stream_start + [&] {
            std::size_t p = stream_start;
            std::array<CellTerm, 8> terms{};
            int count = 0;
            float height = 0.0f;
            for (int i = 0; i < 76 * 76; ++i) parse_cell_at(bytes, p, terms, count, height);
            return p - stream_start;
        }();
        const bool tail = end10 >= bytes.size() ||
                          (end10 + 2 <= bytes.size() && ((bytes[end10] == 0 && bytes[end10 + 1] == 0) ||
                                                        (static_cast<unsigned char>(bytes[end10]) == 0x88 &&
                                                         static_cast<unsigned char>(bytes[end10 + 1]) == 0xa4)));
        if (!tail) parsed10 = false;
    }
    if (!parsed10) {
        GndBoard five;
        if (!parse_grid(bytes, stream_start, 148, five)) {
            result.error = "gnd cell data does not decode";
            return result;
        }
        board = std::move(five);
    }
    board.ok = true;
    result.board = std::move(board);
    return result;
}

} // namespace openrts::trainz
