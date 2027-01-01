// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <openrts/net/wire.hpp>

// openRTS's own message format (docs/net-protocol-v2.md, item 14; docs/net.md,
// "Protocol v2"): a message is a list of tagged fields, laid out as Protocol
// Buffers lay theirs (the wire format only, no library): a field is a varint
// tag (its number << 3 | its wire type), then its value. A reader skips the
// fields it does not know, so a field added later never breaks an older
// reader, and a dump reads with `protoc --decode_raw`.
namespace openrts::net::v2 {

enum class WireType : std::uint8_t {
    varint = 0, // unsigned or zigzag-signed integers, booleans
    fixed64 = 1, // f64
    bytes = 2,   // text (UTF-8), bytes, nested messages, packed lists
    fixed32 = 5, // f32
};

// LEB128: 7 bits a byte, low first, the high bit set while more follow.
void put_varint(Bytes& out, std::uint64_t value);
// Reads one at `at`, moving it past; false when cut short or longer than ten
// bytes.
[[nodiscard]] bool get_varint(ByteView data, std::size_t& at, std::uint64_t& value);
[[nodiscard]] constexpr std::uint64_t zigzag(const std::int64_t value) noexcept {
    return (static_cast<std::uint64_t>(value) << 1) ^ static_cast<std::uint64_t>(value >> 63);
}
[[nodiscard]] constexpr std::int64_t unzigzag(const std::uint64_t value) noexcept {
    return static_cast<std::int64_t>(value >> 1) ^ -static_cast<std::int64_t>(value & 1);
}

class Writer {
public:
    void uint(std::uint32_t field, std::uint64_t value);
    void sint(std::uint32_t field, std::int64_t value);
    void boolean(std::uint32_t field, bool value) { uint(field, value ? 1 : 0); }
    void f32(std::uint32_t field, float value);
    void f64(std::uint32_t field, double value);
    void bytes(std::uint32_t field, ByteView value);
    void text(std::uint32_t field, std::string_view utf8);
    void message(std::uint32_t field, const Writer& nested) { bytes(field, nested.data()); }
    // Several unsigned integers in one field (packed): a car list.
    void uints(std::uint32_t field, std::span<const std::uint64_t> values);
    // Only when it differs from the field's default: zero, false, empty.
    void uint_if(const std::uint32_t field, const std::uint64_t value) {
        if (value != 0) uint(field, value);
    }
    void text_if(const std::uint32_t field, const std::string_view utf8) {
        if (!utf8.empty()) text(field, utf8);
    }

    [[nodiscard]] const Bytes& data() const noexcept { return data_; }
    [[nodiscard]] Bytes take() noexcept { return std::move(data_); }
    [[nodiscard]] bool empty() const noexcept { return data_.empty(); }

private:
    void tag(std::uint32_t field, WireType type);
    Bytes data_;
};

// Walks a message's fields:
//
//     Reader r(body);
//     while (r.next()) switch (r.field()) { case 1: x = r.uint(); break; }
//     if (!r.ok()) …
//
// A field left unread is skipped by the next next(). A value read as another
// wire type than it has is skipped too and reads as zero (a field whose type
// changed is a field the reader does not know); `mismatches()` counts them
// for the tests. A broken message (a cut varint, a length past the end, a
// wire type 3, 4, 6 or 7) sets ok() false and ends the walk.
class Reader {
public:
    explicit Reader(ByteView data) noexcept : data_(data) {}

    [[nodiscard]] bool next();
    [[nodiscard]] std::uint32_t field() const noexcept { return field_; }
    [[nodiscard]] WireType type() const noexcept { return type_; }
    [[nodiscard]] bool ok() const noexcept { return ok_; }
    [[nodiscard]] std::size_t mismatches() const noexcept { return mismatches_; }

    std::uint64_t uint();
    std::int64_t sint() { return unzigzag(uint()); }
    bool boolean() { return uint() != 0; }
    float f32();
    double f64();
    ByteView bytes();
    std::string text();
    Reader message() { return Reader(bytes()); }
    // A packed list; a lone unpacked value is taken as a list of one.
    std::vector<std::uint64_t> uints();

private:
    void skip();
    bool expect(WireType type);
    ByteView data_;
    std::size_t at_ = 0;
    std::uint32_t field_ = 0;
    WireType type_ = WireType::varint;
    bool pending_ = false; // the current field's value not read yet
    bool ok_ = true;
    std::size_t mismatches_ = 0;
};

} // namespace openrts::net::v2
