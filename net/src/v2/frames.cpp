// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/net/v2/frames.hpp>

namespace openrts::net::v2 {

void append_frame(Bytes& out, const std::uint32_t type, const ByteView body) {
    Bytes head;
    put_varint(head, type);
    put_varint(out, head.size() + body.size());
    out.insert(out.end(), head.begin(), head.end());
    out.insert(out.end(), body.begin(), body.end());
}

Bytes make_frame(const std::uint32_t type, const ByteView body) {
    Bytes out;
    out.reserve(body.size() + 8);
    append_frame(out, type, body);
    return out;
}

void FrameReader::feed(const ByteView data) {
    if (!error_.empty() || data.empty()) return;
    // Drop what was taken before growing: the buffer stays about one frame.
    if (at_ > 0 && at_ * 2 >= buffer_.size()) {
        buffer_.erase(buffer_.begin(), buffer_.begin() + static_cast<std::ptrdiff_t>(at_));
        at_ = 0;
    }
    buffer_.insert(buffer_.end(), data.begin(), data.end());
}

std::optional<Message> FrameReader::next() {
    if (!error_.empty()) return std::nullopt;
    const ByteView data(buffer_.data() + at_, buffer_.size() - at_);
    std::size_t at = 0;
    std::uint64_t size = 0;
    if (!get_varint(data, at, size)) {
        // Cut short is "wait for more"; ten bytes and still no end is broken.
        if (data.size() >= 10) error_ = "a frame size longer than ten bytes";
        return std::nullopt;
    }
    if (size > largest_) {
        error_ = "a frame of " + std::to_string(size) + " bytes, over the limit of " + std::to_string(largest_);
        return std::nullopt;
    }
    if (size == 0) {
        error_ = "an empty frame";
        return std::nullopt;
    }
    if (data.size() - at < size) return std::nullopt;
    const auto whole = data.subspan(at, static_cast<std::size_t>(size));
    std::size_t inner = 0;
    std::uint64_t type = 0;
    if (!get_varint(whole, inner, type) || type == 0 || type > 0xFFFFFFFFu) {
        error_ = "a frame without a message type";
        return std::nullopt;
    }
    Message frame{static_cast<std::uint32_t>(type), Bytes(whole.begin() + static_cast<std::ptrdiff_t>(inner), whole.end())};
    at_ += at + static_cast<std::size_t>(size);
    if (at_ == buffer_.size()) {
        buffer_.clear();
        at_ = 0;
    }
    return frame;
}

} // namespace openrts::net::v2
