// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "shader_loops.hpp"

#include <openrts/renderer/gpu_work_hooks.hpp>
#include <openrts/renderer/shader_directory.hpp>

#include <webgpu/wgpu.h>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdlib>

namespace openrts::renderer::detail {
namespace {

// Past it a limit says nothing (and sums and products stay exact).
constexpr double most_limit = 1e6;

[[nodiscard]] bool word_char(const char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; }

// The text without its comments: blanks in their place, the lines kept.
[[nodiscard]] std::string without_comments(const std::string_view code) {
    std::string out(code);
    int depth = 0;
    bool line = false;
    for (std::size_t i = 0; i < out.size(); ++i) {
        if (out[i] == '\n') {
            line = false;
            continue;
        }
        const bool two = i + 1 < out.size();
        if (!line && two && out[i] == '/' && out[i + 1] == '*') {
            ++depth;
            out[i] = out[i + 1] = ' ';
            ++i;
        } else if (depth > 0 && two && out[i] == '*' && out[i + 1] == '/') {
            --depth;
            out[i] = out[i + 1] = ' ';
            ++i;
        } else if (depth > 0 || line) {
            out[i] = ' ';
        } else if (two && out[i] == '/' && out[i + 1] == '/') {
            line = true;
            out[i] = ' ';
        }
    }
    return out;
}

[[nodiscard]] std::string_view trimmed(std::string_view text) {
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front()))) text.remove_prefix(1);
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) text.remove_suffix(1);
    return text;
}

// The next place of `word` as a whole word, from `at`.
[[nodiscard]] std::size_t find_word(const std::string_view text, const std::string_view word, std::size_t at = 0) {
    for (at = text.find(word, at); at != std::string_view::npos; at = text.find(word, at + 1)) {
        const auto end = at + word.size();
        if ((at == 0 || (!word_char(text[at - 1]) && text[at - 1] != '.')) && (end >= text.size() || !word_char(text[end]))) return at;
    }
    return std::string_view::npos;
}

// The bracket that closes the one at `at`; npos without.
[[nodiscard]] std::size_t closing(const std::string_view text, const std::size_t at) {
    const char open = text[at];
    const char close = open == '(' ? ')' : open == '{' ? '}' : ']';
    int depth = 0;
    for (std::size_t i = at; i < text.size(); ++i) {
        if (text[i] == open) ++depth;
        else if (text[i] == close && --depth == 0) return i;
    }
    return std::string_view::npos;
}

// The parts of `text` between `separator`s outside every bracket.
[[nodiscard]] std::vector<std::string_view> split(const std::string_view text, const char separator) {
    std::vector<std::string_view> parts;
    int depth = 0;
    std::size_t first = 0;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (c == '(' || c == '[' || c == '{') ++depth;
        else if (c == ')' || c == ']' || c == '}') --depth;
        else if (c == separator && depth == 0) {
            parts.push_back(trimmed(text.substr(first, i - first)));
            first = i + 1;
        }
    }
    parts.push_back(trimmed(text.substr(first)));
    return parts;
}

// What a value lies between by the text alone; either side may be unknown.
struct Range {
    std::optional<double> low;
    std::optional<double> high;
    bool is_unsigned = false; // surely a u32 (WGSL mixes it with no other type)

    [[nodiscard]] bool known() const { return low && high; }
};

[[nodiscard]] Range tidy(Range r) {
    if (r.low && !(std::abs(*r.low) <= most_limit)) r.low.reset();
    if (r.high && !(std::abs(*r.high) <= most_limit)) r.high.reset();
    if (r.is_unsigned && !r.low) r.low = 0.0;
    return r;
}

[[nodiscard]] Range unknown(const bool is_unsigned = false) { return tidy({std::nullopt, std::nullopt, is_unsigned}); }

// A function of the text: from its "fn" to the bracket that closes it.
struct Function {
    std::size_t first = 0;
    std::size_t end = 0;
};

[[nodiscard]] std::vector<Function> functions_of(const std::string_view text) {
    std::vector<Function> functions;
    for (std::size_t at = find_word(text, "fn"); at != std::string_view::npos; at = find_word(text, "fn", at + 1)) {
        const auto open = text.find('{', at);
        const auto end = open == std::string_view::npos ? open : closing(text, open);
        functions.push_back({at, (std::min)(end, text.size())});
    }
    return functions;
}

// The function around `place`; none: the module's own level.
[[nodiscard]] const Function* function_at(const std::vector<Function>& functions, const std::size_t place) {
    const auto next = std::upper_bound(functions.begin(), functions.end(), place, [](const std::size_t at, const Function& f) { return at < f.first; });
    if (next == functions.begin() || (next - 1)->end < place) return nullptr;
    return &*(next - 1);
}

class Reader {
public:
    Reader(const std::string_view code, const std::string_view more)
        : code_(code), more_(more), functions_(functions_of(code)), more_functions_(functions_of(more)) {}

    // The value of `text` as it stands at `at` of the code (a `let` is looked
    // up above it, within its function). A sum, a difference and a product
    // go round past the ends of their type: what cannot be told not to is not
    // known.
    [[nodiscard]] Range value(const std::string_view text, const std::size_t at, const int depth = 0) const {
        Parser parser{*this, trimmed(text), at, depth};
        const auto found = depth > 8 ? Range{} : parser.sum();
        return parser.at == parser.text.size() ? tidy(found) : Range{};
    }

private:
    struct Parser {
        const Reader& reader;
        std::string_view text;
        std::size_t place;
        int depth;
        std::size_t at = 0;

        void blanks() {
            while (at < text.size() && std::isspace(static_cast<unsigned char>(text[at]))) ++at;
        }
        [[nodiscard]] bool take(const char c) {
            blanks();
            if (at >= text.size() || text[at] != c) return false;
            // Not the first half of <<, &&, ||.
            if (at + 1 < text.size() && text[at + 1] == c && c == '&') return false;
            ++at;
            return true;
        }

        [[nodiscard]] Range sum() {
            auto left = masked();
            for (;;) {
                if (take('+')) {
                    const auto right = masked();
                    const bool is_unsigned = left.is_unsigned || right.is_unsigned;
                    left = left.known() && right.known() ? tidy({*left.low + *right.low, *left.high + *right.high, is_unsigned}) : unknown(is_unsigned);
                } else if (take('-')) {
                    const auto right = masked();
                    const bool is_unsigned = left.is_unsigned || right.is_unsigned;
                    // An unsigned value goes round below nought, and which
                    // it is the text does not always tell.
                    left = left.known() && right.known() && *left.low >= *right.high
                             ? tidy({*left.low - *right.high, *left.high - *right.low, is_unsigned})
                             : unknown(is_unsigned);
                } else {
                    blanks();
                    return left;
                }
            }
        }

        // A whole number's bits under a constant's: no more than it. (WGSL
        // wants brackets round it beside any other operator.)
        [[nodiscard]] Range masked() {
            auto left = product();
            while (take('&')) {
                const auto right = product();
                const auto over = right.low && *right.low >= 0.0 ? right.high : left.low && *left.low >= 0.0 ? left.high : std::nullopt;
                left = tidy({over ? std::optional(0.0) : std::nullopt, over, left.is_unsigned || right.is_unsigned});
            }
            return left;
        }

        [[nodiscard]] Range product() {
            auto left = unary();
            for (;;) {
                const bool times = take('*');
                if (!times && !take('/')) return left;
                const auto right = unary();
                const bool is_unsigned = left.is_unsigned || right.is_unsigned;
                const bool positive = left.known() && *left.low >= 0.0 && right.low && *right.low >= 0.0;
                auto to = unknown(is_unsigned);
                if (times && positive && right.high && *left.high * *right.high <= most_limit) to = {0.0, *left.high * *right.high, is_unsigned};
                if (!times && positive && *right.low > 0.0) to = tidy({0.0, *left.high / *right.low, is_unsigned});
                left = to;
            }
        }

        [[nodiscard]] Range unary() {
            if (take('-')) {
                const auto r = unary();
                return {r.high ? std::optional(-*r.high) : std::nullopt, r.low ? std::optional(-*r.low) : std::nullopt};
            }
            if (take('(')) {
                const auto r = sum();
                return take(')') ? r : Range{};
            }
            blanks();
            const auto first = at;
            while (at < text.size() && (word_char(text[at]) || (text[at] == '.' && at > first && std::isdigit(static_cast<unsigned char>(text[first]))))) ++at;
            const auto word = text.substr(first, at - first);
            if (word.empty()) {
                at = text.size() + 1; // not read: no value
                return {};
            }
            if (std::isdigit(static_cast<unsigned char>(word[0]))) {
                double number = 0.0;
                const auto read = std::from_chars(word.data(), word.data() + word.size(), number);
                const auto rest = word.substr(static_cast<std::size_t>(read.ptr - word.data()));
                if (rest != "" && rest != "u" && rest != "i" && rest != "f") return {};
                return tidy({number, number, rest == "u"});
            }
            if (take('(')) {
                const auto end = closing(text, at - 1);
                if (end == std::string_view::npos) return {};
                const auto inner = text.substr(at, end - at);
                at = end + 1;
                return after(called(word, inner));
            }
            return after(reader.named(word, place, depth));
        }

        // A member or an element of it: not known.
        [[nodiscard]] Range after(const Range r) {
            bool more = false;
            for (blanks(); at < text.size() && (text[at] == '.' || text[at] == '['); blanks()) {
                more = true;
                if (text[at] == '[') {
                    const auto end = closing(text, at);
                    at = end == std::string_view::npos ? text.size() + 1 : end + 1;
                } else {
                    ++at;
                    while (at < text.size() && word_char(text[at])) ++at;
                }
            }
            return more ? Range{} : r;
        }

        [[nodiscard]] Range called(const std::string_view name, const std::string_view inner) const {
            std::vector<Range> of;
            for (const auto part : split(inner, ',')) of.push_back(reader.value(part, place, depth + 1));
            const auto least = [](const std::optional<double>& a, const std::optional<double>& b) {
                return a && b ? std::optional((std::min)(*a, *b)) : std::nullopt;
            };
            const auto most = [](const std::optional<double>& a, const std::optional<double>& b) {
                return a && b ? std::optional((std::max)(*a, *b)) : std::nullopt;
            };
            const auto either = [](const std::optional<double>& a, const std::optional<double>& b, const bool lower) {
                if (!a || !b) return a ? a : b;
                return std::optional(lower ? (std::min)(*a, *b) : (std::max)(*a, *b));
            };
            const auto whole = [](const Range& r, const bool is_unsigned = false) {
                return tidy({r.low ? std::optional(std::floor(*r.low)) : std::nullopt, r.high ? std::optional(std::ceil(*r.high)) : std::nullopt, is_unsigned});
            };
            // One side known holds the other: min's high, max's low.
            if (of.size() == 2 && (name == "min" || name == "max")) {
                const bool is_unsigned = of[0].is_unsigned || of[1].is_unsigned;
                if (name == "min") return tidy({least(of[0].low, of[1].low), either(of[0].high, of[1].high, true), is_unsigned});
                return tidy({either(of[0].low, of[1].low, false), most(of[0].high, of[1].high), is_unsigned});
            }
            if (name == "clamp" && of.size() == 3) {
                // Its low end over its high one: whatever the card makes of it.
                const bool is_unsigned = of[0].is_unsigned || of[1].is_unsigned || of[2].is_unsigned;
                if (!of[1].high || !of[2].low || *of[1].high > *of[2].low) return unknown(is_unsigned);
                return tidy({of[1].low, of[2].high, is_unsigned});
            }
            if (name == "select" && of.size() == 3)
                return tidy({least(of[0].low, of[1].low), most(of[0].high, of[1].high), of[0].is_unsigned || of[1].is_unsigned});
            if (of.size() == 1 && (name == "ceil" || name == "floor" || name == "f32")) return whole(of[0]);
            // Below nought a great u32, a great u32 below nought.
            if (of.size() == 1 && name == "u32") return of[0].known() && *of[0].low >= 0.0 ? whole(of[0], true) : unknown(true);
            if (of.size() == 1 && name == "i32") return of[0].high ? whole(of[0]) : unknown();
            return reader.returned(name, depth);
        }
    };

    // `name` as declared above `place`: a parameter or a `var` hides what is
    // outside the function; then the module's constants.
    [[nodiscard]] Range named(const std::string_view name, const std::size_t place, const int depth) const {
        if (const auto* function = function_at(functions_, place)) {
            const auto body = code_.substr(function->first, place - function->first);
            // The nearest declaration above whose block is still open.
            std::optional<Range> nearest;
            for (std::size_t at = find_word(body, name); at != std::string_view::npos; at = find_word(body, name, at + 1)) {
                const auto before = trimmed(body.substr(0, at));
                const bool fixed = ends_with_word(before, "let") || ends_with_word(before, "const");
                const bool parameter = !before.empty() && (before.back() == '(' || before.back() == ',' || before.back() == ')')
                                       && trimmed(body.substr(at + name.size())).starts_with(':');
                if (!fixed && !ends_with_word(before, "var") && !after_template(before) && !parameter) continue;
                if (!still_open(body.substr(at))) continue;
                // In a `for`'s head it ends with the loop, which is not looked
                // at here: not known.
                const bool head = fixed && trimmed(before.substr(0, before.size() - (before.ends_with("let") ? 3 : 5))).ends_with("(");
                nearest = fixed && !head ? initial(body, at + name.size(), function->first + at, depth) : Range{};
            }
            if (nearest) return *nearest;
        }
        for (const bool here : {true, false}) {
            const auto text = here ? code_ : more_;
            for (std::size_t at = find_word(text, name); at != std::string_view::npos; at = find_word(text, name, at + 1)) {
                if (function_at(here ? functions_ : more_functions_, at)) continue;
                const auto before = trimmed(text.substr(0, at));
                if (ends_with_word(before, "const")) return initial(text, at + name.size(), std::string_view::npos, depth);
                if (ends_with_word(before, "override") || after_template(before)) return {};
            }
        }
        return {};
    }

    [[nodiscard]] static bool ends_with_word(const std::string_view text, const std::string_view word) {
        return text.ends_with(word) && (text.size() == word.size() || !word_char(text[text.size() - word.size() - 1]));
    }

    // "var<private>" right before.
    [[nodiscard]] static bool after_template(const std::string_view text) {
        const auto open = text.ends_with(">") ? text.rfind('<') : std::string_view::npos;
        return open != std::string_view::npos && ends_with_word(trimmed(text.substr(0, open)), "var");
    }

    // The block `text` starts in has not ended by its end.
    [[nodiscard]] static bool still_open(const std::string_view text) {
        int depth = 0;
        for (const char c : text) {
            if (c == '{') ++depth;
            else if (c == '}' && --depth < 0) return false;
        }
        return true;
    }

    // The value after a declared name: "= …;", its type passed over.
    [[nodiscard]] Range initial(const std::string_view text, const std::size_t at, const std::size_t place, const int depth) const {
        const auto equals = text.find('=', at);
        const auto end = text.find(';', at);
        if (equals == std::string_view::npos || end == std::string_view::npos || equals > end) return {};
        return value(text.substr(equals + 1, end - equals - 1), place, depth + 1);
    }

    // What a function of the shader returns: each of its returns.
    [[nodiscard]] Range returned(const std::string_view name, const int depth) const {
        for (const auto& function : functions_) {
            if (!is_called(code_, function, name)) continue;
            std::optional<Range> all;
            const auto body = code_.substr(0, function.end);
            for (std::size_t r = find_word(body, "return", function.first); r != std::string_view::npos; r = find_word(body, "return", r + 1)) {
                const auto stop = body.find(';', r);
                if (stop == std::string_view::npos) return {};
                const auto one = value(body.substr(r + 6, stop - r - 6), r, depth + 1);
                // Each end known only where every return's is.
                all = all ? Range{all->low && one.low ? std::optional((std::min)(*all->low, *one.low)) : std::nullopt,
                                  all->high && one.high ? std::optional((std::max)(*all->high, *one.high)) : std::nullopt, one.is_unsigned}
                          : one;
            }
            return all.value_or(Range{});
        }
        for (const auto& function : more_functions_)
            if (is_called(more_, function, name)) return Reader{more_, code_}.returned(name, depth + 1);
        return {};
    }

    [[nodiscard]] static bool is_called(const std::string_view text, const Function& function, const std::string_view name) {
        const auto after = trimmed(text.substr(function.first + 2, function.end - function.first - 2));
        return after.starts_with(name) && after.size() > name.size() && !word_char(after[name.size()]);
    }

    std::string_view code_;
    std::string_view more_;
    std::vector<Function> functions_; // in order
    std::vector<Function> more_functions_;
};

// `name` is given a value, or its address is taken, anywhere in `body`.
[[nodiscard]] bool written(const std::string_view body, const std::string_view name) {
    for (std::size_t at = find_word(body, name); at != std::string_view::npos; at = find_word(body, name, at + 1)) {
        auto after = trimmed(body.substr(at + name.size()));
        while (after.starts_with(")")) after = trimmed(after.substr(1)); // (i) = …
        if (after.starts_with("=") && !after.starts_with("==")) return true;
        if (after.size() > 1 && std::string_view("+-*/%&|^").find(after[0]) != std::string_view::npos && after[1] == '=') return true;
        if (after.starts_with("++") || after.starts_with("--") || after.starts_with("<<=") || after.starts_with(">>=")) return true;
        // &name: a pointer to it; a && name is not one.
        const auto before = trimmed(body.substr(0, at));
        if (before.ends_with("&") && !before.ends_with("&&")) return true;
        // Declared again inside: the name is another's there.
        if (before.ends_with("var") || before.ends_with("let") || before.ends_with("const")) return true;
    }
    return false;
}

// A `for`'s three parts and its body: what its counter stays under.
[[nodiscard]] std::optional<std::uint64_t> counted(const Reader& reader, const std::string_view head, const std::string_view body, const std::size_t place) {
    const auto parts = split(head, ';');
    if (parts.size() != 3 || !parts[0].starts_with("var ")) return std::nullopt;
    const auto equals = parts[0].find('=');
    if (equals == std::string_view::npos) return std::nullopt;
    auto name = trimmed(parts[0].substr(4, equals - 4));
    if (const auto colon = name.find(':'); colon != std::string_view::npos) name = trimmed(name.substr(0, colon));

    // Up to: name < limit, name <= limit.
    if (!parts[1].starts_with(name) || (parts[1].size() > name.size() && word_char(parts[1][name.size()]))) return std::nullopt;
    auto test = trimmed(parts[1].substr(name.size()));
    if (!test.starts_with("<") || test.starts_with("<<")) return std::nullopt;
    const bool with_it = test.starts_with("<=");
    test = trimmed(test.substr(with_it ? 2 : 1));
    if (test.find("&&") != std::string_view::npos || test.find("||") != std::string_view::npos) return std::nullopt;
    const auto limit = reader.value(test, place).high;
    if (!limit) return std::nullopt;

    // By a constant: name = name + step, name += step, name++.
    auto next = parts[2];
    if (!next.starts_with(name)) return std::nullopt;
    next = trimmed(next.substr(name.size()));
    if (next != "++") {
        if (next.starts_with("+=")) {
            next = trimmed(next.substr(2));
        } else {
            if (!next.starts_with("=")) return std::nullopt;
            next = trimmed(next.substr(1));
            if (!next.starts_with(name)) return std::nullopt;
            next = trimmed(next.substr(name.size()));
            if (!next.starts_with("+")) return std::nullopt;
            next = trimmed(next.substr(1));
        }
        // Its high end known too: a great step goes over the limit and round.
        const auto step = reader.value(next, place);
        if (!step.known() || !(*step.low >= 1.0)) return std::nullopt;
    }
    if (written(body, name) || written(test, name) || written(next, name)) return std::nullopt;
    return static_cast<std::uint64_t>((std::max)(std::ceil(*limit) + (with_it ? 1.0 : 0.0), 0.0));
}

[[nodiscard]] std::string on_one_line(const std::string_view text) {
    std::string out;
    for (const char c : text) {
        if (!std::isspace(static_cast<unsigned char>(c))) out += c;
        else if (!out.empty() && out.back() != ' ') out += ' ';
    }
    return out;
}

} // namespace

std::vector<ShaderLoop> shader_loops(const std::string_view code, const std::string_view more) {
    const auto text = without_comments(code);
    const auto others = without_comments(more);
    const std::string_view view{text};
    const Reader reader{view, others};
    std::vector<ShaderLoop> loops;
    std::vector<std::pair<std::size_t, ShaderLoop>> found;
    for (const std::string_view word : {"for", "while", "loop"}) {
        for (std::size_t at = find_word(view, word); at != std::string_view::npos; at = find_word(view, word, at + 1)) {
            ShaderLoop loop;
            const auto open = view.find(word == "loop" ? '{' : '(', at);
            const auto close = open == std::string_view::npos ? open : closing(view, open);
            if (word == "loop" || close == std::string_view::npos) {
                loop.head = word;
            } else {
                loop.head = on_one_line(view.substr(at, close + 1 - at));
                const auto body = view.find('{', close);
                const auto end = body == std::string_view::npos ? body : closing(view, body);
                if (word == "for" && end != std::string_view::npos)
                    loop.limit = counted(reader, view.substr(open + 1, close - open - 1), view.substr(body, end - body), at);
            }
            found.emplace_back(at, std::move(loop));
        }
    }
    std::sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::size_t line = 1;
    std::size_t read = 0;
    for (auto& [at, loop] : found) {
        for (; read < at; ++read) line += view[read] == '\n';
        loop.line = line;
        loops.push_back(std::move(loop));
    }
    return loops;
}

bool shader_loops_end(const std::string_view code) {
    const auto loops = shader_loops(code);
    return std::all_of(loops.begin(), loops.end(), [](const ShaderLoop& loop) { return loop.limit.has_value(); });
}

WGPUShaderModule create_own_shader_module(const WGPUDevice device, const WGPUShaderModuleDescriptor* const descriptor) {
#ifdef WGPU_OPENRTS_SHADER_MODULE_CHECKS
    static const bool guard = [] {
        const char* value = std::getenv("OPENRTS_LOOP_GUARD");
        return value && *value && std::string_view(value) != "0";
    }();
    if (!guard && !shader_directory()) {
        for (const auto* part = descriptor->nextInChain; part; part = part->next) {
            if (part->sType != WGPUSType_ShaderSourceWGSL) continue;
            const auto& code = reinterpret_cast<const WGPUShaderSourceWGSL*>(part)->code;
            const auto text = code.length == WGPU_STRLEN ? std::string_view(code.data) : std::string_view(code.data, code.length);
            if (!shader_loops_end(text)) break;
            const WGPUShaderModuleChecks checks{
                .chain = {.next = descriptor->nextInChain, .sType = static_cast<WGPUSType>(WGPUSType_ShaderModuleChecks)},
                .skipLoopBounding = 1,
            };
            auto without = *descriptor;
            without.nextInChain = &checks.chain;
            return wgpuDeviceCreateShaderModule(device, &without);
        }
    }
#endif
    return wgpuDeviceCreateShaderModule(device, descriptor);
}

} // namespace openrts::renderer::detail
