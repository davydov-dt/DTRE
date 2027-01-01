// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/net/v2/codec.hpp>

#include <bit>
#include <cstring>

namespace openrts::net::v2 {

void put_varint(Bytes& out, std::uint64_t value) {
    while (value >= 0x80) {
        out.push_back(static_cast<std::uint8_t>(value | 0x80));
        value >>= 7;
    }
    out.push_back(static_cast<std::uint8_t>(value));
}

bool get_varint(const ByteView data, std::size_t& at, std::uint64_t& value) {
    value = 0;
    for (int shift = 0; shift < 70; shift += 7) {
        if (at >= data.size()) return false;
        const auto byte = data[at++];
        // The tenth byte holds the 64th bit alone.
        if (shift == 63 && byte > 1) return false;
        value |= static_cast<std::uint64_t>(byte & 0x7F) << shift;
        if ((byte & 0x80) == 0) return true;
    }
    return false;
}

void Writer::tag(const std::uint32_t field, const WireType type) {
    put_varint(data_, (static_cast<std::uint64_t>(field) << 3) | static_cast<std::uint64_t>(type));
}

void Writer::uint(const std::uint32_t field, const std::uint64_t value) {
    tag(field, WireType::varint);
    put_varint(data_, value);
}

void Writer::sint(const std::uint32_t field, const std::int64_t value) { uint(field, zigzag(value)); }

void Writer::f32(const std::uint32_t field, const float value) {
    tag(field, WireType::fixed32);
    const auto bits = std::bit_cast<std::uint32_t>(value);
    for (int i = 0; i < 4; ++i) data_.push_back(static_cast<std::uint8_t>(bits >> (8 * i)));
}

void Writer::f64(const std::uint32_t field, const double value) {
    tag(field, WireType::fixed64);
    const auto bits = std::bit_cast<std::uint64_t>(value);
    for (int i = 0; i < 8; ++i) data_.push_back(static_cast<std::uint8_t>(bits >> (8 * i)));
}

void Writer::bytes(const std::uint32_t field, const ByteView value) {
    tag(field, WireType::bytes);
    put_varint(data_, value.size());
    data_.insert(data_.end(), value.begin(), value.end());
}

void Writer::text(const std::uint32_t field, const std::string_view utf8) {
    bytes(field, ByteView(reinterpret_cast<const std::uint8_t*>(utf8.data()), utf8.size()));
}

void Writer::uints(const std::uint32_t field, const std::span<const std::uint64_t> values) {
    Bytes packed;
    for (const auto v : values) put_varint(packed, v);
    bytes(field, packed);
}

bool Reader::next() {
    if (!ok_) return false;
    if (pending_) skip();
    if (!ok_ || at_ >= data_.size()) return false;
    std::uint64_t tag = 0;
    if (!get_varint(data_, at_, tag)) {
        ok_ = false;
        return false;
    }
    const auto type = static_cast<std::uint8_t>(tag & 7);
    if (type != 0 && type != 1 && type != 2 && type != 5) {
        ok_ = false;
        return false;
    }
    field_ = static_cast<std::uint32_t>(tag >> 3);
    type_ = static_cast<WireType>(type);
    pending_ = true;
    return true;
}

void Reader::skip() {
    pending_ = false;
    switch (type_) {
    case WireType::varint: {
        std::uint64_t ignored = 0;
        if (!get_varint(data_, at_, ignored)) ok_ = false;
        return;
    }
    case WireType::fixed64:
        if (data_.size() - at_ < 8) ok_ = false;
        else at_ += 8;
        return;
    case WireType::fixed32:
        if (data_.size() - at_ < 4) ok_ = false;
        else at_ += 4;
        return;
    case WireType::bytes: {
        std::uint64_t size = 0;
        if (!get_varint(data_, at_, size) || size > data_.size() - at_) ok_ = false;
        else at_ += static_cast<std::size_t>(size);
        return;
    }
    }
}

bool Reader::expect(const WireType type) {
    if (!pending_ || !ok_) return false;
    if (type_ == type) return true;
    ++mismatches_;
    skip();
    return false;
}

std::uint64_t Reader::uint() {
    if (!expect(WireType::varint)) return 0;
    pending_ = false;
    std::uint64_t value = 0;
    if (!get_varint(data_, at_, value)) {
        ok_ = false;
        return 0;
    }
    return value;
}

float Reader::f32() {
    if (!expect(WireType::fixed32)) return 0.0f;
    pending_ = false;
    if (data_.size() - at_ < 4) {
        ok_ = false;
        return 0.0f;
    }
    std::uint32_t bits = 0;
    for (int i = 0; i < 4; ++i) bits |= static_cast<std::uint32_t>(data_[at_ + i]) << (8 * i);
    at_ += 4;
    return std::bit_cast<float>(bits);
}

double Reader::f64() {
    if (!expect(WireType::fixed64)) return 0.0;
    pending_ = false;
    if (data_.size() - at_ < 8) {
        ok_ = false;
        return 0.0;
    }
    std::uint64_t bits = 0;
    for (int i = 0; i < 8; ++i) bits |= static_cast<std::uint64_t>(data_[at_ + i]) << (8 * i);
    at_ += 8;
    return std::bit_cast<double>(bits);
}

ByteView Reader::bytes() {
    if (!expect(WireType::bytes)) return {};
    pending_ = false;
    std::uint64_t size = 0;
    if (!get_varint(data_, at_, size) || size > data_.size() - at_) {
        ok_ = false;
        return {};
    }
    const auto out = data_.subspan(at_, static_cast<std::size_t>(size));
    at_ += static_cast<std::size_t>(size);
    return out;
}

std::string Reader::text() {
    const auto view = bytes();
    return std::string(reinterpret_cast<const char*>(view.data()), view.size());
}

std::vector<std::uint64_t> Reader::uints() {
    std::vector<std::uint64_t> out;
    if (pending_ && type_ == WireType::varint) {
        out.push_back(uint());
        return out;
    }
    const auto packed = bytes();
    std::size_t at = 0;
    while (at < packed.size()) {
        std::uint64_t value = 0;
        if (!get_varint(packed, at, value)) {
            ok_ = false;
            out.clear();
            return out;
        }
        out.push_back(value);
    }
    return out;
}

} // namespace openrts::net::v2
