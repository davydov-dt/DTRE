// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "xml_reader.hpp"

#include <algorithm>
#include <charconv>

namespace openrts::formats::detail {
namespace {

[[nodiscard]] bool space(const char c) noexcept {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

[[nodiscard]] bool name_end(const char c) noexcept {
    return space(c) || c == '>' || c == '/' || c == '=' || c == '<' || c == '"' || c == '\'';
}

[[nodiscard]] std::string_view without_prefix(const std::string_view name) {
    const auto colon = name.rfind(':');
    return colon == std::string_view::npos ? name : name.substr(colon + 1);
}

} // namespace

void put_utf8(std::string& out, std::uint32_t c) {
    if (c == 0 || c > 0x10FFFF || (c >= 0xD800 && c <= 0xDFFF)) c = 0xFFFD;
    if (c < 0x80) {
        out += static_cast<char>(c);
    } else if (c < 0x800) {
        out += static_cast<char>(0xC0 | (c >> 6));
        out += static_cast<char>(0x80 | (c & 0x3F));
    } else if (c < 0x10000) {
        out += static_cast<char>(0xE0 | (c >> 12));
        out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (c & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | (c >> 18));
        out += static_cast<char>(0x80 | ((c >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (c & 0x3F));
    }
}

std::size_t XmlReader::line() const {
    const auto to = (std::min)(failure_ == Failure::none ? at_ : failed_at_, text_.size());
    return 1 + static_cast<std::size_t>(std::count(text_.begin(), text_.begin() + static_cast<std::ptrdiff_t>(to), '\n'));
}

const std::string* XmlReader::attribute(const std::string_view name) const {
    for (const auto& a : attributes_)
        if (a.name == name) return &a.value;
    return nullptr;
}

XmlReader::Event XmlReader::fail(const Failure failure, const std::size_t at, std::string detail) {
    failure_ = failure;
    failed_at_ = at;
    detail_ = std::move(detail);
    return Event::failed;
}

bool XmlReader::skip_past(const std::string_view end) {
    const auto found = text_.find(end, at_);
    if (found == std::string_view::npos) return false;
    at_ = found + end.size();
    return true;
}

void XmlReader::skip_space() {
    while (at_ < text_.size() && space(text_[at_])) ++at_;
}

std::string_view XmlReader::read_name() {
    const auto from = at_;
    while (at_ < text_.size() && !name_end(text_[at_])) ++at_;
    return text_.substr(from, at_ - from);
}

// "<!DOCTYPE ... [ ... ]>": its quotes, comments and brackets followed to
// where it ends, nothing in it taken.
bool XmlReader::skip_doctype() {
    std::size_t brackets = 0;
    while (at_ < text_.size()) {
        const char c = text_[at_];
        if (text_.compare(at_, 4, "<!--") == 0) {
            if (!skip_past("-->")) return false;
            continue;
        }
        ++at_;
        if (c == '"' || c == '\'') {
            if (!skip_past(std::string_view(&c, 1))) return false;
        } else if (c == '[') {
            ++brackets;
        } else if (c == ']') {
            if (brackets > 0) --brackets;
        } else if (c == '>' && brackets == 0) {
            return true;
        }
    }
    return false;
}

void XmlReader::decode(const std::string_view raw, std::string& out) const {
    out.clear();
    out.reserve(raw.size());
    std::size_t i = 0;
    while (i < raw.size()) {
        const auto and_sign = raw.find('&', i);
        if (and_sign == std::string_view::npos) {
            out.append(raw.substr(i));
            return;
        }
        out.append(raw.substr(i, and_sign - i));
        // An entity's name is short: a '&' with no ';' near it is a '&'.
        const auto end = raw.substr(and_sign, 12).find(';');
        if (end == std::string_view::npos) {
            out += '&';
            i = and_sign + 1;
            continue;
        }
        const auto entity = raw.substr(and_sign + 1, end - 1);
        i = and_sign + end + 1;
        if (entity == "amp") out += '&';
        else if (entity == "lt") out += '<';
        else if (entity == "gt") out += '>';
        else if (entity == "quot") out += '"';
        else if (entity == "apos") out += '\'';
        else if (entity.size() > 1 && entity[0] == '#') {
            const bool hex = entity[1] == 'x' || entity[1] == 'X';
            const auto digits = entity.substr(hex ? 2 : 1);
            std::uint32_t c = 0;
            const auto [at, failed] = std::from_chars(digits.data(), digits.data() + digits.size(), c, hex ? 16 : 10);
            if (digits.empty() || failed != std::errc{} || at != digits.data() + digits.size()) c = 0xFFFD;
            put_utf8(out, c);
        } else {
            out.append(raw.substr(and_sign, end + 1));
        }
    }
}

XmlReader::Event XmlReader::start_tag() {
    const auto from = at_;
    ++at_; // '<'
    const auto name = read_name();
    if (name.empty()) return fail(Failure::broken_tag, from);
    attributes_.clear();
    for (;;) {
        skip_space();
        if (at_ >= text_.size()) return fail(Failure::cut_short, from);
        if (text_[at_] == '>') {
            ++at_;
            break;
        }
        if (text_[at_] == '/') {
            if (at_ + 1 >= text_.size()) return fail(Failure::cut_short, from);
            if (text_[at_ + 1] != '>') return fail(Failure::broken_tag, at_);
            at_ += 2;
            empty_element_ = true;
            break;
        }
        const auto attribute_at = at_;
        const auto attribute = read_name();
        skip_space();
        if (attribute.empty() || at_ >= text_.size() || text_[at_] != '=') return fail(Failure::broken_tag, attribute_at, std::string(name));
        ++at_;
        skip_space();
        if (at_ >= text_.size() || (text_[at_] != '"' && text_[at_] != '\'')) return fail(Failure::broken_tag, attribute_at, std::string(name));
        const char quote = text_[at_++];
        const auto end = text_.find(quote, at_);
        if (end == std::string_view::npos) return fail(Failure::broken_tag, attribute_at, std::string(name));
        // A namespace's own declaration is no attribute.
        if (attribute != "xmlns" && !attribute.starts_with("xmlns:")) {
            attributes_.push_back({.name = without_prefix(attribute), .value = {}});
            decode(text_.substr(at_, end - at_), attributes_.back().value);
        }
        at_ = end + 1;
    }
    if (open_.size() >= most_depth_) return fail(Failure::too_deep, from);
    open_.push_back(name);
    name_ = without_prefix(name);
    return Event::start;
}

XmlReader::Event XmlReader::end_tag() {
    const auto from = at_;
    at_ += 2; // "</"
    const auto name = read_name();
    skip_space();
    if (at_ >= text_.size()) return fail(Failure::cut_short, from);
    if (name.empty() || text_[at_] != '>') return fail(Failure::broken_tag, from);
    ++at_;
    if (open_.empty() || open_.back() != name)
        return fail(Failure::wrong_end, from, "</" + std::string(name) + ">" + (open_.empty() ? std::string() : ", </" + std::string(open_.back()) + ">"));
    open_.pop_back();
    done_ = open_.empty();
    name_ = without_prefix(name);
    return Event::end;
}

XmlReader::Event XmlReader::next() {
    if (failure_ != Failure::none) return Event::failed;
    if (empty_element_) {
        empty_element_ = false;
        name_ = without_prefix(open_.back());
        open_.pop_back();
        done_ = open_.empty();
        return Event::end;
    }
    if (done_) return Event::finished;
    for (;;) {
        if (at_ >= text_.size()) return open_.empty() ? fail(Failure::no_element, text_.size()) : fail(Failure::cut_short, text_.size(), std::string(open_.back()));
        if (text_[at_] != '<') {
            // Text between the tags (before the root: nothing of the document's).
            auto end = text_.find('<', at_);
            if (end == std::string_view::npos) end = text_.size();
            const auto raw = text_.substr(at_, end - at_);
            at_ = end;
            if (open_.empty()) continue;
            decode(raw, value_);
            return Event::text;
        }
        const auto from = at_;
        const auto rest = text_.substr(at_, 9);
        if (rest.starts_with("<!--")) {
            at_ += 4;
            if (!skip_past("-->")) return fail(Failure::broken_tag, from);
            continue;
        }
        if (rest.starts_with("<![CDATA[")) {
            at_ += 9;
            const auto begin = at_;
            if (open_.empty() || !skip_past("]]>")) return fail(Failure::broken_tag, from);
            value_.assign(text_.substr(begin, at_ - 3 - begin));
            return Event::text;
        }
        if (rest.starts_with("<?")) {
            if (!skip_past("?>")) return fail(Failure::broken_tag, from);
            continue;
        }
        if (rest.starts_with("<!")) {
            at_ += 2;
            if (!skip_doctype()) return fail(Failure::broken_tag, from);
            continue;
        }
        return rest.starts_with("</") ? end_tag() : start_tag();
    }
}

} // namespace openrts::formats::detail
