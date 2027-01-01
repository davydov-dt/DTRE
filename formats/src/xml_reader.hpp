// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// A small XML reader (geo_marks.cpp): the document's elements one after
// another, their names without the namespace's prefix. Comments,
// processing instructions and the document type are passed over; of the
// entities only the five of XML and the numbers are taken, any other (a
// document type's own) stays as it is written, never expanded.

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace openrts::formats::detail {

// A character as UTF-8 at the end of `out` (one that is none: U+FFFD).
void put_utf8(std::string& out, std::uint32_t character);

class XmlReader {
public:
    enum class Event : std::uint8_t {
        start,    // name(), attribute(); an empty element's end comes next
        end,      // name()
        text,     // text(): a run of it, or a CDATA section
        finished, // the root element ended (what follows it is not read)
        failed,   // failure(), line()
    };
    enum class Failure : std::uint8_t { none, no_element, broken_tag, wrong_end, cut_short, too_deep };

    // `text`: UTF-8, kept by the caller.
    XmlReader(std::string_view text, std::size_t most_depth) : text_(text), most_depth_(most_depth) {}

    Event next();
    [[nodiscard]] std::string_view name() const noexcept { return name_; }
    [[nodiscard]] const std::string& text() const noexcept { return value_; }
    // The started element's attribute by its name without a prefix (nullptr: none).
    [[nodiscard]] const std::string* attribute(std::string_view name) const;
    [[nodiscard]] Failure failure() const noexcept { return failure_; }
    [[nodiscard]] const std::string& detail() const noexcept { return detail_; }
    // The line being read, from 1.
    [[nodiscard]] std::size_t line() const;

private:
    struct Attribute {
        std::string_view name;
        std::string value;
    };
    Event fail(Failure failure, std::size_t at, std::string detail = {});
    Event start_tag();
    Event end_tag();
    bool skip_doctype();
    // Up to and with `end`; false: it never comes.
    bool skip_past(std::string_view end);
    [[nodiscard]] std::string_view read_name();
    void skip_space();
    void decode(std::string_view raw, std::string& out) const;

    std::string_view text_;
    std::size_t most_depth_;
    std::size_t at_ = 0;
    std::vector<std::string_view> open_; // the elements open here, as written
    bool empty_element_ = false;         // the element just started ends at once
    bool done_ = false;
    std::string_view name_;
    std::vector<Attribute> attributes_;
    std::string value_;
    Failure failure_ = Failure::none;
    std::size_t failed_at_ = 0;
    std::string detail_;
};

} // namespace openrts::formats::detail
