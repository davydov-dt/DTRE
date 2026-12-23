#include <openrts/trainz/lzss.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <vector>

namespace openrts::trainz {

namespace {

struct Mode {
    int window_bits;
    int high_symbols;
    int low_bits;
};

constexpr Mode mode_table[3] = {{8, 16, 4}, {12, 64, 6}, {14, 64, 8}};

struct LengthCode {
    int base;
    int extra;
};

constexpr LengthCode len_table[16] = {{0, 0}, {1, 0}, {2, 0}, {3, 0}, {4, 0}, {5, 1}, {7, 1}, {9, 2},
                                      {13, 2}, {17, 3}, {25, 3}, {33, 4}, {49, 4}, {65, 5}, {97, 5}, {129, 7}};

constexpr int first_length_symbol = 0x100;
constexpr int end_of_stream_symbol = 0x110;
constexpr int literal_symbols = 0x111;
constexpr int leaf = 0x8000;
constexpr int unparented = -2;

class Reader {
public:
    explicit Reader(const std::string_view data) : data_(data) {}

    bool byte(std::uint8_t& out) {
        if (position_ >= data_.size()) return false;
        out = static_cast<std::uint8_t>(data_[position_++]);
        return true;
    }
    bool u16(std::uint16_t& out) {
        std::uint8_t low = 0, high = 0;
        if (!byte(low) || !byte(high)) return false;
        out = static_cast<std::uint16_t>(low | high << 8);
        return true;
    }
    bool u32(std::uint32_t& out) {
        std::uint8_t b[4];
        for (auto& value : b)
            if (!byte(value)) return false;
        out = static_cast<std::uint32_t>(b[0]) | static_cast<std::uint32_t>(b[1]) << 8 |
              static_cast<std::uint32_t>(b[2]) << 16 | static_cast<std::uint32_t>(b[3]) << 24;
        return true;
    }
    [[nodiscard]] bool at_end() const { return position_ >= data_.size(); }
    [[nodiscard]] std::size_t position() const { return position_; }
    void advance(const std::size_t count) { position_ = (std::min)(position_ + count, data_.size()); }
    [[nodiscard]] const std::string_view slice(const std::size_t count) const {
        const auto n = (std::min)(count, data_.size() - (std::min)(position_, data_.size()));
        return data_.substr((std::min)(position_, data_.size()), n);
    }

private:
    std::string_view data_;
    std::size_t position_ = 0;
};

void copy_match(std::string& out, const std::int64_t distance, const int length) {
    for (int i = 0; i < length; ++i) {
        if (distance > 0 && static_cast<std::size_t>(distance) <= out.size()) {
            out.push_back(out[out.size() - static_cast<std::size_t>(distance)]);
        } else {
            out.push_back('\0');
        }
    }
}

bool decode_byte_lzss(const std::string_view payload, const std::size_t size, std::string& out) {
    Reader reader(payload);
    out.clear();
    out.reserve(size);
    std::uint32_t flags = 0;
    int left = 0;
    std::size_t guard = 0;
    const std::size_t guard_max = size * 16 + 1024;
    const auto bit = [&]() -> int {
        if (left == 0) {
            if (!reader.u32(flags)) return -1;
            left = 32;
        }
        const int value = static_cast<int>(flags & 1u);
        flags >>= 1;
        --left;
        return value;
    };
    while (out.size() < size && !reader.at_end()) {
        if (++guard > guard_max) return false;
        const int first = bit();
        if (first < 0) return false;
        if (first == 0) {
            std::uint8_t value = 0;
            if (!reader.byte(value)) return false;
            out.push_back(static_cast<char>(value));
            continue;
        }
        int code = 0;
        for (int k = 0; k < 3; ++k) {
            const int value = bit();
            if (value < 0) return false;
            code |= value << k;
        }
        if (code == 7) {
            std::uint8_t value = 0;
            if (!reader.byte(value)) return false;
            code = value;
        }
        std::uint8_t distance = 0;
        if (!reader.byte(distance)) return false;
        copy_match(out, distance, code + 3);
        if (out.size() > size) out.resize(size);
    }
    out.resize(size);
    return true;
}

bool decode_token_lzss(const std::string_view payload, const std::size_t size, const int mode, std::string& out) {
    const auto& parameters = mode_table[mode];
    const std::uint32_t window_mask = (1u << parameters.window_bits) - 1u;
    const int length_mask = (1 << (16 - parameters.window_bits)) - 1;
    Reader reader(payload);
    out.clear();
    out.reserve(size);
    std::uint32_t flags = 0;
    std::uint32_t mask = 0;
    const auto bit = [&]() -> int {
        mask = (mask << 1) & 0xffffffffu;
        if (mask == 0) {
            if (!reader.u32(flags)) return -1;
            mask = 1;
        }
        return (flags & mask) ? 1 : 0;
    };
    std::size_t guard = 0;
    const std::size_t guard_max = size * 16 + 1024;
    while (out.size() < size && !reader.at_end()) {
        if (++guard > guard_max) return false;
        const int a = bit();
        if (a < 0) return false;
        if (a != 0) {
            std::uint16_t token = 0;
            if (!reader.u16(token)) return false;
            int code = static_cast<int>((token >> parameters.window_bits) & length_mask);
            if (code == length_mask) {
                std::uint8_t value = 0;
                if (!reader.byte(value)) return false;
                code = value;
            }
            copy_match(out, token & window_mask, code + 3);
        } else {
            const int b = bit();
            if (b < 0) return false;
            if (b != 0) {
                std::uint8_t count = 0;
                if (!reader.byte(count)) return false;
                const auto slice = reader.slice(count + 3u);
                out.append(slice);
                reader.advance(count + 3u);
            } else {
                std::uint8_t value = 0;
                if (!reader.byte(value)) return false;
                out.push_back(static_cast<char>(value));
            }
        }
        if (out.size() > size) out.resize(size);
    }
    out.resize(size);
    return true;
}

class AdaptiveHuffman {
public:
    explicit AdaptiveHuffman(const int symbols) {
        leaves_ = (symbols + 1) & ~1;
        const int total = leaves_ * 2 - 1;
        root_ = total - 1;
        freq_.assign(total + 1, 0);
        son_.assign(total, 0);
        prnt_.assign(total, 0);
        s2n_.assign(leaves_, 0);
        for (int leaf_index = 0; leaf_index < leaves_; ++leaf_index) {
            freq_[leaf_index] = 1;
            son_[leaf_index] = leaf | leaf_index;
            s2n_[leaf_index] = leaf_index;
        }
        int first = 0;
        int node = leaves_;
        while (node < total) {
            freq_[node] = freq_[first] + freq_[first + 1];
            son_[node] = first;
            prnt_[first] = prnt_[first + 1] = node;
            first += 2;
            ++node;
        }
        prnt_[root_] = -1;
        // The sentinel is larger than any weight the update loop adds.
        freq_[total] = 0x7fffffff;
    }

    template <typename GetBit>
    int decode(GetBit&& getbit) {
        int node = son_[root_];
        while ((node & leaf) == 0) node = son_[node + getbit()];
        const int symbol = node & 0x7fff;
        update(symbol);
        return symbol;
    }

private:
    void shift_up(const int slot) {
        const int child = son_[slot];
        if ((child & leaf) != 0)
            s2n_[child & 0x7fff] += 1;
        else {
            prnt_[child] += 1;
            prnt_[child + 1] += 1;
        }
    }

    void update(const int symbol) {
        if (freq_[root_] >= 0x8000) rebuild();
        int node = s2n_[symbol];
        for (;;) {
            freq_[node] += 1;
            const int weight = freq_[node];
            if (freq_[node + 1] < weight) {
                int other = node + 2;
                while (freq_[other] < weight) ++other;
                --other;
                const int moved = son_[other];
                const int mine = son_[node];
                if ((moved & leaf) != 0)
                    s2n_[moved & 0x7fff] = node;
                else
                    prnt_[moved] = prnt_[moved + 1] = node;
                if ((mine & leaf) != 0)
                    s2n_[mine & 0x7fff] = other;
                else
                    prnt_[mine] = prnt_[mine + 1] = other;
                freq_[node] = freq_[other];
                freq_[other] = weight;
                son_[node] = moved;
                son_[other] = mine;
                node = other;
            }
            node = prnt_[node];
            if (node == root_) break;
        }
        freq_[root_] += 1;
    }

    void rebuild() {
        int leaves_left = leaves_;
        for (int node = 0; node <= root_; ++node) {
            if ((son_[node] & leaf) != 0) freq_[node] = (freq_[node] + 1) >> 1;
            prnt_[node] = unparented;
        }
        int slot = 0;
        int pair = 0;
        for (;;) {
            while (pair < root_ && prnt_[pair] != unparented) ++pair;
            if (pair >= root_) break;
            const int first = pair;
            pair += 2;
            while (slot <= root_) {
                if ((son_[slot] & leaf) != 0)
                    --leaves_left;
                else if (prnt_[slot] == unparented)
                    break;
                ++slot;
            }
            const int weight = freq_[first] + freq_[first + 1];
            int position = slot;
            freq_[position] = weight;
            int following = slot + 1;
            slot = following;
            if (freq_[position - 1] > weight) {
                int walk = position - 1;
                for (;;) {
                    shift_up(walk);
                    --walk;
                    if (!(freq_[walk] > weight)) break;
                }
                ++walk;
                for (int i = position; i > walk; --i) {
                    freq_[i] = freq_[i - 1];
                    son_[i] = son_[i - 1];
                }
                position = walk;
            } else if (leaves_left > 0) {
                int walker = following;
                for (;;) {
                    while ((son_[walker] & leaf) == 0 && walker < root_) ++walker;
                    if (walker == root_ || freq_[walker] >= weight) break;
                    freq_[position] = freq_[walker];
                    son_[position] = son_[walker];
                    prnt_[position] = unparented;
                    s2n_[son_[walker] & 0x7fff] = position;
                    --leaves_left;
                    son_[walker] = 0;
                    position = following;
                    following = position + 1;
                    slot = following;
                    if (leaves_left == 0) break;
                }
            }
            freq_[position] = weight;
            son_[position] = first;
            prnt_[first] = prnt_[first + 1] = position;
        }
        prnt_[root_] = -1;
    }

    int leaves_ = 0;
    int root_ = 0;
    std::vector<int> freq_, son_, prnt_, s2n_;
};

bool decode_huffman(const std::string_view payload, const std::size_t size, const int mode, std::string& out) {
    const auto& parameters = mode_table[mode];
    const std::uint32_t window_mask = (1u << parameters.window_bits) - 1u;
    std::size_t position = 0;
    const auto getbit = [&]() -> int {
        const std::size_t byte_index = position >> 3;
        const int value = byte_index < payload.size() ? static_cast<unsigned char>(payload[byte_index]) : 0;
        const int bit = (value >> (position & 7)) & 1;
        ++position;
        return bit;
    };
    const auto getbits = [&](const int count) -> int {
        int value = 0;
        for (int i = 0; i < count; ++i) value |= getbit() << i;
        return value;
    };
    AdaptiveHuffman literals(literal_symbols);
    AdaptiveHuffman highs(parameters.high_symbols);
    out.clear();
    out.reserve(size);
    std::size_t guard = 0;
    const std::size_t guard_max = size * 16 + 1024;
    while (out.size() < size) {
        if (++guard > guard_max) return false;
        const int symbol = literals.decode(getbit);
        if (symbol == end_of_stream_symbol) break;
        if (symbol < first_length_symbol) {
            out.push_back(static_cast<char>(symbol));
            continue;
        }
        const int index = symbol - first_length_symbol;
        if (index < 0 || index >= 16) return false;
        const auto [base, extra] = len_table[index];
        const int length = base + getbits(extra) + 3;
        const int high = highs.decode(getbit);
        const std::int64_t distance = ((high << parameters.low_bits) + getbits(parameters.low_bits)) & window_mask;
        copy_match(out, distance, length);
        if (out.size() > size) out.resize(size);
    }
    out.resize(size);
    return true;
}

} // namespace

std::optional<std::string> decode_blob(const std::string_view blob, std::string& error) {
    if (blob.size() < 5) {
        error = "the tag is too short to hold a compressed file";
        return std::nullopt;
    }
    const auto size = static_cast<std::uint32_t>(static_cast<unsigned char>(blob[0])) |
                      static_cast<std::uint32_t>(static_cast<unsigned char>(blob[1])) << 8 |
                      static_cast<std::uint32_t>(static_cast<unsigned char>(blob[2])) << 16 |
                      static_cast<std::uint32_t>(static_cast<unsigned char>(blob[3])) << 24;
    const auto header = static_cast<unsigned char>(blob[4]);
    const int mode = (header >> 4) & 3;
    const int method = header & 0x0f;
    const auto payload = blob.substr(5);
    std::string decoded;
    bool ok = true;
    if (method == 0) {
        if (payload.size() < size) {
            error = "the file says it is " + std::to_string(size) + " bytes and came out " + std::to_string(payload.size()) + " bytes long";
            return std::nullopt;
        }
        decoded.assign(payload.substr(0, size));
    } else if (mode == 0) {
        ok = decode_byte_lzss(payload, size, decoded);
    } else if (mode == 3) {
        error = "header byte names a mode the game never writes";
        return std::nullopt;
    } else if (method < 7) {
        ok = decode_token_lzss(payload, size, mode, decoded);
    } else {
        ok = decode_huffman(payload, size, mode, decoded);
    }
    if (!ok || decoded.size() != size) {
        error = "the file says it is " + std::to_string(size) + " bytes and came out " + std::to_string(decoded.size()) + " bytes long";
        return std::nullopt;
    }
    return decoded;
}

} // namespace openrts::trainz
