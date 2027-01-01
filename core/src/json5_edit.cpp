// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/core/json5_edit.hpp>

#include <algorithm>
#include <utility>

#include <openrts/core/json5.hpp>

namespace openrts::core::json5 {

namespace {

constexpr std::size_t none = std::string_view::npos;

// An object's member or an array's item in the text.
struct Element {
    std::string name;            // a member's
    std::size_t begin = 0;       // the key's first byte (an item's: the value's)
    std::size_t value_begin = 0;
    std::size_t value_end = 0;
    std::size_t comma = none;    // the comma after it
};
struct Container {
    bool object = false;
    std::size_t open = 0;  // its { or [
    std::size_t close = 0; // its } or ]
    std::vector<Element> elements;
};

// Where the values of a text that parses (json5::parse) lie.
class Scanner {
public:
    explicit Scanner(const std::string_view text) : text_(text) {}

    // The first byte from `at` that is neither a blank nor in a comment.
    [[nodiscard]] std::size_t blanks(std::size_t at) const {
        while (at < text_.size()) {
            const auto c = static_cast<unsigned char>(text_[at]);
            if (c == ' ' || (c >= '\t' && c <= '\r')) {
                ++at;
            } else if (c == 0xC2 && byte(at + 1) == 0xA0) {
                at += 2;
            } else if ((c == 0xEF && byte(at + 1) == 0xBB && byte(at + 2) == 0xBF)
                       || (c == 0xE2 && byte(at + 1) == 0x80 && (byte(at + 2) == 0xA8 || byte(at + 2) == 0xA9))) {
                at += 3;
            } else if (c == '/' && (byte(at + 1) == '/' || byte(at + 1) == '*')) {
                at = comment_end(at);
            } else {
                break;
            }
        }
        return at;
    }

    // The end of the value that begins at `at`.
    [[nodiscard]] std::size_t value_end(std::size_t at) const {
        const auto c = byte(at);
        if (c == '"' || c == '\'') return string_end(at);
        if (c == '{' || c == '[') return container(at).close + 1;
        while (at < text_.size()) {
            const auto b = byte(at);
            if (b == ',' || b == '}' || b == ']' || b == ':' || b == '/' || b <= ' ' || (b >= 0x80 && blanks(at) != at)) break;
            ++at;
        }
        return at;
    }

    // The object or array that begins at `at`, and what it holds.
    [[nodiscard]] Container container(const std::size_t open) const {
        Container c{.object = byte(open) == '{', .open = open};
        std::size_t at = open + 1;
        while (true) {
            at = blanks(at);
            if (at >= text_.size() || byte(at) == '}' || byte(at) == ']') break;
            Element e{.begin = at, .value_begin = at};
            if (c.object) {
                const auto key_end = value_end(at);
                // The key as it reads (escapes in quotes): the parser's.
                const auto key = text_.substr(at, key_end - at);
                if (byte(at) == '"' || byte(at) == '\'') {
                    const auto parsed = parse(key);
                    e.name = parsed.ok() ? parsed.value->string : std::string(key);
                } else {
                    e.name = std::string(key);
                }
                e.value_begin = blanks(blanks(key_end) + 1); // after the ':'
            }
            e.value_end = value_end(e.value_begin);
            at = blanks(e.value_end);
            if (byte(at) == ',') e.comma = at++;
            c.elements.push_back(std::move(e));
        }
        c.close = at;
        return c;
    }

    // The end of the line `at` is on (its line feed, or the text's end), the
    // comments that begin on it whole.
    [[nodiscard]] std::size_t line_end(std::size_t at) const {
        while (at < text_.size() && text_[at] != '\n') at = byte(at) == '/' && (byte(at + 1) == '/' || byte(at + 1) == '*') ? comment_end(at) : at + 1;
        return at;
    }

private:
    [[nodiscard]] unsigned char byte(const std::size_t at) const { return at < text_.size() ? static_cast<unsigned char>(text_[at]) : 0; }
    [[nodiscard]] std::size_t comment_end(const std::size_t at) const {
        if (byte(at + 1) == '/') return (std::min)(text_.find('\n', at), text_.size());
        const auto end = text_.find("*/", at + 2);
        return end == none ? text_.size() : end + 2;
    }
    [[nodiscard]] std::size_t string_end(std::size_t at) const {
        const char quote = text_[at++];
        while (at < text_.size() && text_[at] != quote) at += text_[at] == '\\' ? 2 : 1;
        return (std::min)(at + 1, text_.size());
    }

    std::string_view text_;
};

struct Place {
    Scanner scan;
    Container at;
};

std::optional<Place> find(const std::string_view text, const Path& path, const bool object) {
    if (!parse(text).ok()) return std::nullopt;
    const Scanner scan(text);
    auto at = scan.blanks(0);
    for (const auto& step : path) {
        if (at >= text.size() || (text[at] != '{' && text[at] != '[')) return std::nullopt;
        const auto c = scan.container(at);
        if (const auto* name = std::get_if<std::string>(&step)) {
            if (!c.object) return std::nullopt;
            const Element* found = nullptr;
            for (const auto& e : c.elements)
                if (e.name == *name) found = &e;
            if (!found) return std::nullopt;
            at = found->value_begin;
        } else {
            const auto index = std::get<std::size_t>(step);
            if (c.object || index >= c.elements.size()) return std::nullopt;
            at = c.elements[index].value_begin;
        }
    }
    if (at >= text.size() || text[at] != (object ? '{' : '[')) return std::nullopt;
    return Place{scan, scan.container(at)};
}

[[nodiscard]] bool blank(const std::string_view text) { return text.find_first_not_of(" \t") == none; }
[[nodiscard]] std::size_t line_begin(const std::string_view text, const std::size_t at) {
    const auto feed = at == 0 ? none : text.rfind('\n', at - 1);
    return feed == none ? 0 : feed + 1;
}
[[nodiscard]] std::string indent_of(const std::string_view text, const std::size_t at) {
    const auto begin = line_begin(text, at);
    const auto line = text.substr(begin, at - begin);
    return std::string(line.substr(0, (std::min)(line.find_first_not_of(" \t"), line.size())));
}

// `line` (an item, or "key: value") put after the last of `c`'s.
std::string added(const std::string_view text, const Place& place, const std::string& line) {
    const auto& c = place.at;
    const std::string feed = text.find("\r\n") != none ? "\r\n" : "\n";
    const auto cut = [&](const std::size_t from, const std::size_t to) { return std::string(text.substr(from, to - from)); };
    if (c.elements.empty()) {
        const auto begin = line_begin(text, c.close);
        // Its own line over the closing brace's when that stands alone.
        if (begin > c.open && blank(text.substr(begin, c.close - begin)))
            return cut(0, begin) + indent_of(text, c.close) + "  " + line + "," + feed + cut(begin, text.size());
        const bool spaced = c.close > c.open + 1 && text[c.close - 1] == ' ';
        return cut(0, c.close) + (spaced ? "" : " ") + line + " " + cut(c.close, text.size());
    }
    const auto& last = c.elements.back();
    const auto after = last.comma == none ? last.value_end : last.comma + 1;
    auto end = place.scan.line_end(after);
    if (end < c.close) {
        // After the last one's line, its comment with it.
        if (end > after && text[end - 1] == '\r') --end;
        return cut(0, last.value_end) + (last.comma == none ? "," : "") + cut(last.value_end, end) + feed + indent_of(text, last.begin) + line + ","
            + cut(end, text.size());
    }
    return cut(0, last.value_end) + ", " + line + cut(last.value_end, text.size());
}

// `c`'s element `index` taken out.
std::string without(const std::string_view text, const Place& place, const std::size_t index) {
    const auto& c = place.at;
    const auto& e = c.elements[index];
    const auto end = e.comma == none ? e.value_end : e.comma + 1;
    const auto begin = line_begin(text, e.begin);
    const auto line = place.scan.line_end(end);
    // A line (or lines) of its own, with the comment after it: wholly.
    if (begin > c.open && blank(text.substr(begin, e.begin - begin)) && line < c.close && place.scan.blanks(end) > line)
        return std::string(text.substr(0, begin)) + std::string(text.substr(line + 1));
    // Among others: the blanks after it too, and with the last one the comma
    // before it (one a comment follows stays).
    if (e.comma == none && index > 0)
        if (const auto& before = c.elements[index - 1]; blank(text.substr(before.comma + 1, e.begin - before.comma - 1)))
            return std::string(text.substr(0, before.value_end)) + std::string(text.substr(e.value_end));
    const auto next = text.find_first_not_of(" \t", end);
    return std::string(text.substr(0, e.begin)) + std::string(text.substr((std::min)(next, text.size())));
}

// Never a text broken by a change of ours.
std::optional<std::string> checked(std::string text) {
    if (!parse(text).ok()) return std::nullopt;
    return text;
}

} // namespace

std::optional<std::string> set_member(const std::string_view text, const Path& path, const std::string_view name, const std::string_view value) {
    const auto place = find(text, path, true);
    if (!place) return std::nullopt;
    const Element* found = nullptr;
    for (const auto& e : place->at.elements)
        if (e.name == name) found = &e;
    if (found)
        return checked(std::string(text.substr(0, found->value_begin)) + std::string(value) + std::string(text.substr(found->value_end)));
    return checked(added(text, *place, key(name) + ": " + std::string(value)));
}

std::optional<std::string> remove_member(const std::string_view text, const Path& path, const std::string_view name) {
    std::string now(text);
    while (true) {
        const auto place = find(now, path, true);
        if (!place) return std::nullopt;
        std::size_t index = none;
        for (std::size_t i = 0; i < place->at.elements.size(); ++i)
            if (place->at.elements[i].name == name) index = i;
        if (index == none) return now;
        auto next = checked(without(now, *place, index));
        if (!next || next->size() >= now.size()) return std::nullopt;
        now = std::move(*next);
    }
}

std::optional<std::string> add_item(const std::string_view text, const Path& path, const std::string_view value) {
    const auto place = find(text, path, false);
    if (!place) return std::nullopt;
    return checked(added(text, *place, std::string(value)));
}

std::optional<std::string> remove_item(const std::string_view text, const Path& path, const std::size_t index) {
    const auto place = find(text, path, false);
    if (!place || index >= place->at.elements.size()) return std::nullopt;
    return checked(without(text, *place, index));
}

} // namespace openrts::core::json5
