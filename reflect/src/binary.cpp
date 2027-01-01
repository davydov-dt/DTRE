// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/reflect/binary.hpp>

#include <bit>
#include <cmath>
#include <cstring>
#include <string_view>
#include <unordered_map>

namespace openrts::reflect::binary {

namespace json5 = core::json5;

namespace {

constexpr char magic[4] = {'O', 'R', 'T', 'B'};
constexpr int max_depth = 128;

enum Tag : std::uint8_t {
    tag_null = 0,
    tag_false = 1,
    tag_true = 2,
    tag_whole = 3,  // zigzag varint
    tag_single = 4, // 4 bytes, little-endian
    tag_double = 5, // 8 bytes, little-endian
    tag_string = 6, // the table's index
    tag_array = 7,  // its count, the items
    tag_object = 8, // its count, (the key's index, the value) each
};

class Writer {
public:
    std::vector<std::uint8_t> run(const json5::Value& root) {
        collect(root);
        std::vector<std::uint8_t> out(std::begin(magic), std::end(magic));
        out.push_back(version);
        out_ = &out;
        varint(strings_.size());
        for (const auto& text : strings_) {
            varint(text.size());
            out.insert(out.end(), text.begin(), text.end());
        }
        value(root);
        return out;
    }

private:
    void collect(const json5::Value& value) {
        if (value.kind == json5::Kind::string) index(value.string);
        for (const auto& item : value.items) collect(item);
        for (const auto& [key, member] : value.members) {
            index(key);
            collect(member);
        }
    }

    std::uint64_t index(const std::string& text) {
        const auto [it, added] = indices_.try_emplace(text, strings_.size());
        if (added) strings_.push_back(text);
        return it->second;
    }

    void varint(std::uint64_t value) {
        while (value >= 0x80) {
            out_->push_back(static_cast<std::uint8_t>(value | 0x80));
            value >>= 7;
        }
        out_->push_back(static_cast<std::uint8_t>(value));
    }

    template <typename U>
    void little(const U bits) {
        for (std::size_t i = 0; i < sizeof(U); ++i) out_->push_back(static_cast<std::uint8_t>(bits >> (8 * i)));
    }

    void value(const json5::Value& value) {
        switch (value.kind) {
        case json5::Kind::null: out_->push_back(tag_null); return;
        case json5::Kind::boolean: out_->push_back(value.boolean ? tag_true : tag_false); return;
        case json5::Kind::number: {
            const double number = value.number;
            // Whole ones as varints (a float's too: written back the same),
            // but not -0 or past 2^53.
            if (std::isfinite(number) && number == std::floor(number) && std::abs(number) < 9007199254740992.0 &&
                !(number == 0.0 && std::signbit(number))) {
                const auto whole = static_cast<std::int64_t>(number);
                out_->push_back(tag_whole);
                varint((static_cast<std::uint64_t>(whole) << 1) ^ static_cast<std::uint64_t>(whole >> 63));
            } else if (value.single) {
                out_->push_back(tag_single);
                little(std::bit_cast<std::uint32_t>(static_cast<float>(number)));
            } else {
                out_->push_back(tag_double);
                little(std::bit_cast<std::uint64_t>(number));
            }
            return;
        }
        case json5::Kind::string:
            out_->push_back(tag_string);
            varint(indices_.at(value.string));
            return;
        case json5::Kind::array:
            out_->push_back(tag_array);
            varint(value.items.size());
            for (const auto& item : value.items) this->value(item);
            return;
        case json5::Kind::object:
            out_->push_back(tag_object);
            varint(value.members.size());
            for (const auto& [key, member] : value.members) {
                varint(indices_.at(key));
                this->value(member);
            }
            return;
        }
    }

    std::unordered_map<std::string, std::uint64_t> indices_;
    std::vector<std::string> strings_;
    std::vector<std::uint8_t>* out_ = nullptr;
};

class Reader {
public:
    explicit Reader(const std::span<const std::uint8_t> bytes) : bytes_(bytes) {}

    Decoded run() {
        Decoded out;
        if (bytes_.size() < 5 || std::memcmp(bytes_.data(), magic, 4) != 0) {
            out.error = "not an openRTS built file (no ORTB at its start)";
            return out;
        }
        if (bytes_[4] > version) {
            out.error = "made by a newer openRTS (its version " + std::to_string(bytes_[4]) + ", this one reads up to " +
                        std::to_string(version) + ")";
            return out;
        }
        pos_ = 5;
        std::uint64_t count = 0;
        if (!varint(count) || count > remaining()) return fail(out, "the string table's count");
        strings_.reserve(static_cast<std::size_t>(count));
        for (std::uint64_t i = 0; i < count; ++i) {
            std::uint64_t length = 0;
            if (!varint(length) || length > remaining()) return fail(out, "a string's length");
            strings_.emplace_back(reinterpret_cast<const char*>(bytes_.data() + pos_), static_cast<std::size_t>(length));
            pos_ += static_cast<std::size_t>(length);
        }
        json5::Value root;
        if (!value(root, 0)) return fail(out, why_);
        if (pos_ != bytes_.size()) return fail(out, "bytes after the end");
        out.value = std::move(root);
        return out;
    }

private:
    Decoded& fail(Decoded& out, const std::string& what) {
        out.value.reset();
        out.error = "byte " + std::to_string(pos_) + ": " + what;
        return out;
    }

    [[nodiscard]] std::size_t remaining() const noexcept { return bytes_.size() - pos_; }

    bool varint(std::uint64_t& out) {
        out = 0;
        for (int shift = 0; shift < 64; shift += 7) {
            if (pos_ >= bytes_.size()) return false;
            const auto byte = bytes_[pos_++];
            out |= static_cast<std::uint64_t>(byte & 0x7F) << shift;
            if ((byte & 0x80) == 0) return true;
        }
        return false;
    }

    template <typename U>
    bool little(U& out) {
        if (remaining() < sizeof(U)) return false;
        out = 0;
        for (std::size_t i = 0; i < sizeof(U); ++i) out |= static_cast<U>(static_cast<U>(bytes_[pos_ + i]) << (8 * i));
        pos_ += sizeof(U);
        return true;
    }

    bool string(std::string& out) {
        std::uint64_t index = 0;
        if (!varint(index) || index >= strings_.size()) return bad("a string's index");
        out = strings_[static_cast<std::size_t>(index)];
        return true;
    }

    bool bad(const char* what) {
        why_ = what;
        return false;
    }

    bool value(json5::Value& out, const int depth) {
        if (depth > max_depth) return bad("nested too deep");
        if (pos_ >= bytes_.size()) return bad("the data ends early");
        switch (bytes_[pos_++]) {
        case tag_null: return true;
        case tag_false:
        case tag_true:
            out.kind = json5::Kind::boolean;
            out.boolean = bytes_[pos_ - 1] == tag_true;
            return true;
        case tag_whole: {
            std::uint64_t zigzag = 0;
            if (!varint(zigzag)) return bad("a whole number");
            out.kind = json5::Kind::number;
            out.number = static_cast<double>(static_cast<std::int64_t>((zigzag >> 1) ^ (~(zigzag & 1) + 1)));
            return true;
        }
        case tag_single: {
            std::uint32_t bits = 0;
            if (!little(bits)) return bad("a float");
            out.kind = json5::Kind::number;
            out.number = std::bit_cast<float>(bits);
            out.single = true;
            return true;
        }
        case tag_double: {
            std::uint64_t bits = 0;
            if (!little(bits)) return bad("a double");
            out.kind = json5::Kind::number;
            out.number = std::bit_cast<double>(bits);
            return true;
        }
        case tag_string:
            out.kind = json5::Kind::string;
            return string(out.string);
        case tag_array: {
            std::uint64_t count = 0;
            if (!varint(count) || count > remaining()) return bad("an array's count");
            out.kind = json5::Kind::array;
            out.items.resize(static_cast<std::size_t>(count));
            for (auto& item : out.items) {
                if (!value(item, depth + 1)) return false;
            }
            return true;
        }
        case tag_object: {
            std::uint64_t count = 0;
            if (!varint(count) || count > remaining()) return bad("an object's count");
            out.kind = json5::Kind::object;
            out.members.resize(static_cast<std::size_t>(count));
            for (auto& [key, member] : out.members) {
                if (!string(key) || !value(member, depth + 1)) return false;
            }
            return true;
        }
        default: return bad("an unknown tag");
        }
    }

    std::span<const std::uint8_t> bytes_;
    std::size_t pos_ = 0;
    std::vector<std::string> strings_;
    std::string why_;
};

} // namespace

std::vector<std::uint8_t> encode(const json5::Value& value) {
    return Writer().run(value);
}

Decoded decode(const std::span<const std::uint8_t> bytes) {
    return Reader(bytes).run();
}

} // namespace openrts::reflect::binary
