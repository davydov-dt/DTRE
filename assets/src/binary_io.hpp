// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Plain little-endian values, strings and arrays of them in a byte string:
// the .orc containers' sections (container.cpp, terrain_tile.cpp). Internal
// to openrts_assets.

#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace openrts::assets::detail {

class Writer {
public:
    template <class T>
    void put(const T& value) {
        static_assert(std::is_trivially_copyable_v<T>);
        out.append(reinterpret_cast<const char*>(&value), sizeof(T));
    }
    void text(std::string_view s) {
        put(static_cast<std::uint32_t>(s.size()));
        out.append(s);
    }
    template <class T>
    void pods(const std::vector<T>& v) {
        static_assert(std::is_trivially_copyable_v<T>);
        put(static_cast<std::uint32_t>(v.size()));
        if (!v.empty()) out.append(reinterpret_cast<const char*>(v.data()), v.size() * sizeof(T));
    }
    std::string out;
};

class Reader {
public:
    explicit Reader(std::string_view bytes) : in_(bytes) {}
    template <class T>
    T get() {
        static_assert(std::is_trivially_copyable_v<T>);
        T value{};
        if (at_ + sizeof(T) > in_.size()) {
            bad = true;
            return value;
        }
        std::memcpy(&value, in_.data() + at_, sizeof(T));
        at_ += sizeof(T);
        return value;
    }
    std::string text() {
        const auto n = get<std::uint32_t>();
        if (bad || at_ + n > in_.size()) {
            bad = true;
            return {};
        }
        std::string s(in_.substr(at_, n));
        at_ += n;
        return s;
    }
    template <class T>
    void pods(std::vector<T>& v) {
        const auto n = get<std::uint32_t>();
        if (bad || n > (in_.size() - at_) / (sizeof(T) ? sizeof(T) : 1)) {
            bad = true;
            return;
        }
        v.resize(n);
        if (n) std::memcpy(v.data(), in_.data() + at_, n * sizeof(T));
        at_ += n * sizeof(T);
    }
    [[nodiscard]] bool done() const { return !bad && at_ == in_.size(); }
    bool bad = false;

private:
    std::string_view in_;
    std::size_t at_ = 0;
};

} // namespace openrts::assets::detail
