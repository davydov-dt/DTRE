// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/mods/shaders.hpp>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdio>
#include <fstream>
#include <optional>
#include <sstream>
#include <system_error>

#include <openrts/ui/text.hpp>

namespace openrts::mods {

namespace {

using ui::tr;
using ui::trf;

struct Token {
    enum class Kind : std::uint8_t { ident, number, punct } kind = Kind::punct;
    std::string text;
    int line = 1;
};

[[nodiscard]] bool ident_start(const char c) noexcept {
    return std::isalpha(static_cast<unsigned char>(c)) != 0 || c == '_';
}

[[nodiscard]] bool ident_part(const char c) noexcept {
    return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_';
}

// WGSL's tokens, comments (nested block comments too) left out; nullopt and
// `error` when a comment is not closed.
std::optional<std::vector<Token>> tokens_of(const std::string_view text, std::string& error) {
    static constexpr std::string_view three[] = {"<<=", ">>="};
    static constexpr std::string_view two[] = {"++", "--", "+=", "-=", "*=", "/=", "%=", "&=", "|=", "^=",
                                               "==", "!=", "<=", ">=", "&&", "||", "<<", ">>", "->"};
    std::vector<Token> out;
    int line = 1;
    std::size_t i = 0;
    while (i < text.size()) {
        const char c = text[i];
        if (c == '\n') {
            ++line;
            ++i;
            continue;
        }
        if (std::isspace(static_cast<unsigned char>(c)) != 0) {
            ++i;
            continue;
        }
        if (c == '/' && i + 1 < text.size() && text[i + 1] == '/') {
            while (i < text.size() && text[i] != '\n') ++i;
            continue;
        }
        if (c == '/' && i + 1 < text.size() && text[i + 1] == '*') {
            const int opened = line;
            int depth = 1;
            i += 2;
            while (i < text.size() && depth > 0) {
                if (text[i] == '\n') ++line;
                if (text[i] == '/' && i + 1 < text.size() && text[i + 1] == '*') {
                    ++depth;
                    i += 2;
                } else if (text[i] == '*' && i + 1 < text.size() && text[i + 1] == '/') {
                    --depth;
                    i += 2;
                } else {
                    ++i;
                }
            }
            if (depth > 0) {
                error = trf("line %d: a comment not closed", opened);
                return std::nullopt;
            }
            continue;
        }
        if (ident_start(c)) {
            const auto start = i;
            while (i < text.size() && ident_part(text[i])) ++i;
            out.push_back({Token::Kind::ident, std::string(text.substr(start, i - start)), line});
            continue;
        }
        if (std::isdigit(static_cast<unsigned char>(c)) != 0
            || (c == '.' && i + 1 < text.size() && std::isdigit(static_cast<unsigned char>(text[i + 1])) != 0)) {
            const auto start = i;
            const bool hex = c == '0' && i + 1 < text.size() && (text[i + 1] == 'x' || text[i + 1] == 'X');
            while (i < text.size()) {
                const char d = text[i];
                const char before = i > start ? text[i - 1] : '\0';
                const bool exponent_sign = (d == '+' || d == '-')
                                           && (hex ? (before == 'p' || before == 'P') : (before == 'e' || before == 'E'));
                if (ident_part(d) || d == '.' || exponent_sign) ++i;
                else break;
            }
            out.push_back({Token::Kind::number, std::string(text.substr(start, i - start)), line});
            continue;
        }
        std::string_view punct = text.substr(i, 1);
        for (const auto p : three)
            if (text.substr(i, 3) == p) punct = p;
        if (punct.size() == 1)
            for (const auto p : two)
                if (text.substr(i, 2) == p) punct = p;
        out.push_back({Token::Kind::punct, std::string(punct), line});
        i += punct.size();
    }
    return out;
}

// A whole number as WGSL writes it ("8", "8u", "8i", "0x10"); none for a float.
std::optional<long long> whole(const Token& t) {
    if (t.kind != Token::Kind::number) return std::nullopt;
    std::string s = t.text;
    if (!s.empty() && (s.back() == 'u' || s.back() == 'i')) s.pop_back();
    int base = 10;
    if (s.size() > 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        s.erase(0, 2);
        base = 16;
    }
    if (s.empty()) return std::nullopt;
    long long value = 0;
    const auto [end, error] = std::from_chars(s.data(), s.data() + s.size(), value, base);
    if (error != std::errc{} || end != s.data() + s.size()) return std::nullopt;
    return value;
}

[[nodiscard]] bool assigns(const std::string& op) {
    static constexpr std::string_view ops[] = {"=", "+=", "-=", "*=", "/=", "%=", "&=", "|=", "^=", "<<=", ">>=", "++", "--"};
    return std::find(std::begin(ops), std::end(ops), op) != std::end(ops);
}

[[nodiscard]] bool banned(const std::string& word, const ShaderKind kind) {
    static constexpr std::string_view words[] = {
        "loop", "while", "continuing", "fn", "ptr", "override", "enable", "requires", "diagnostic", "struct", "alias",
        "textureStore", "textureBarrier", "workgroupBarrier", "storageBarrier", "workgroupUniformLoad", "storage", "workgroup",
        "private", "uniform"};
    if (std::find(std::begin(words), std::end(words), word) != std::end(words)) return true;
    if (word.starts_with("atomic") || word.starts_with("texture_storage") || word.starts_with("__")) return true;
    return kind == ShaderKind::post && word == "discard";
}

[[nodiscard]] bool reads_texture(const std::string& word) {
    static constexpr std::string_view words[] = {"picture", "base_colour", "textureSample", "textureSampleLevel",
                                                 "textureSampleGrad", "textureSampleBias", "textureSampleCompare",
                                                 "textureSampleCompareLevel", "textureSampleBaseClampToEdge", "textureGather",
                                                 "textureGatherCompare", "textureLoad"};
    return std::find(std::begin(words), std::end(words), word) != std::end(words);
}

[[nodiscard]] bool is(const std::vector<Token>& t, const std::size_t i, const std::string_view text) {
    return i < t.size() && t[i].text == text;
}

struct Loop {
    int depth = 0;          // the braces' depth inside its body
    std::uint64_t times = 0;
    std::string counter;
};

} // namespace

ShaderCheck check_shader(const std::string_view body, const ShaderKind kind) {
    ShaderCheck out;
    if (body.size() > shader_most_bytes) {
        out.error = trf("a mod's shader is over %zu KB", shader_most_bytes >> 10);
        return out;
    }
    auto t = tokens_of(body, out.error);
    if (!t) return out;
    const auto& tokens = *t;
    std::vector<Loop> loops;
    std::uint64_t weight = 1;
    int depth = 0;
    bool returns = false;
    const auto fail = [&](std::string why) {
        out.error = std::move(why);
        return out;
    };
    for (std::size_t i = 0; i < tokens.size(); ++i) {
        const auto& token = tokens[i];
        if (token.kind == Token::Kind::punct) {
            if (token.text == "@") return fail(trf("line %d: attributes (@...) are the game's: a mod's shader is a function's body only", token.line));
            if (token.text == "{") {
                ++depth;
                continue;
            }
            if (token.text == "}") {
                if (depth == 0) return fail(trf("line %d: '}' without its '{'", token.line));
                if (!loops.empty() && loops.back().depth == depth) {
                    weight /= (std::max<std::uint64_t>)(loops.back().times, 1);
                    loops.pop_back();
                }
                --depth;
                continue;
            }
            static constexpr std::string_view quiet = ";,()[]:.";
            if (token.text.size() == 1 && quiet.find(token.text[0]) != std::string_view::npos) continue;
            out.expressions += weight;
        } else if (token.kind == Token::Kind::number) {
            out.expressions += weight;
        } else {
            const auto& word = token.text;
            if (banned(word, kind)) return fail(trf("line %d: '%s' is not allowed in a mod's shader", token.line, word.c_str()));
            if (word == "var" && is(tokens, i + 1, "<"))
                return fail(trf("line %d: 'var<...>': a mod's shader has its function's own variables only", token.line));
            if (word == "return") returns = true;
            if (word == "for") {
                // for ( var i [: i32|u32] = A ; i < B ; i++ | i += 1 | i = i + 1 ) {
                const auto loop_error = [&] {
                    return trf("line %d: a loop is only for (var i = A; i < B; i++) with whole numbers A and B, at most %u times", token.line,
                               shader_most_loop);
                };
                std::size_t j = i + 1;
                if (!is(tokens, j++, "(") || !is(tokens, j++, "var") || j >= tokens.size() || tokens[j].kind != Token::Kind::ident)
                    return fail(loop_error());
                const std::string counter = tokens[j++].text;
                if (is(tokens, j, ":")) {
                    if (!is(tokens, j + 1, "i32") && !is(tokens, j + 1, "u32")) return fail(loop_error());
                    j += 2;
                }
                if (!is(tokens, j++, "=") || j >= tokens.size()) return fail(loop_error());
                const auto start = whole(tokens[j++]);
                if (!start || !is(tokens, j++, ";") || !is(tokens, j++, counter)) return fail(loop_error());
                const bool inclusive = is(tokens, j, "<=");
                if (!is(tokens, j, "<") && !inclusive) return fail(loop_error());
                ++j;
                if (j >= tokens.size()) return fail(loop_error());
                const auto end = whole(tokens[j++]);
                if (!end || !is(tokens, j++, ";") || !is(tokens, j++, counter)) return fail(loop_error());
                if (is(tokens, j, "++")) {
                    ++j;
                } else if (is(tokens, j, "+=") && j + 1 < tokens.size() && whole(tokens[j + 1]) == 1) {
                    j += 2;
                } else if (is(tokens, j, "=") && is(tokens, j + 1, counter) && is(tokens, j + 2, "+") && j + 3 < tokens.size()
                           && whole(tokens[j + 3]) == 1) {
                    j += 4;
                } else {
                    return fail(loop_error());
                }
                if (!is(tokens, j++, ")") || !is(tokens, j, "{")) return fail(loop_error());
                const long long span = *end - *start + (inclusive ? 1 : 0);
                const auto times = static_cast<std::uint64_t>((std::max)(span, 0LL));
                if (times > shader_most_loop)
                    return fail(trf("line %d: the loop runs %llu times, at most %u", token.line, static_cast<unsigned long long>(times),
                                    shader_most_loop));
                out.expressions += weight * 3; // its test and step
                ++depth;                       // its body's brace
                loops.push_back({.depth = depth, .times = times, .counter = counter});
                weight *= (std::max<std::uint64_t>)(times, 1);
                i = j;
                continue;
            }
            for (const auto& loop : loops) {
                if (word != loop.counter) continue;
                if (i + 1 < tokens.size() && assigns(tokens[i + 1].text))
                    return fail(trf("line %d: the loop's counter '%s' is changed inside its loop", token.line, word.c_str()));
                if (i > 0 && tokens[i - 1].text == "&")
                    return fail(trf("line %d: the loop's counter '%s' is changed inside its loop", token.line, word.c_str()));
            }
            if (reads_texture(word) && is(tokens, i + 1, "(")) out.samples += weight;
            out.expressions += weight;
        }
        if (out.samples > shader_most_samples)
            return fail(trf("the shader reads textures %zu times a pixel (loops counted), at most %zu", out.samples, shader_most_samples));
        if (out.expressions > shader_most_expressions)
            return fail(trf("the shader has over %zu expressions a pixel (loops counted)", shader_most_expressions));
    }
    if (depth != 0) return fail(tr("a '{' without its '}'"));
    if (!returns) return fail(tr("no return: the body gives its colour with return"));
    out.ok = true;
    return out;
}

// --- the guard ---------------------------------------------------------------------

namespace {

std::map<std::uint64_t, std::string> read_list(const std::filesystem::path& file) {
    std::map<std::uint64_t, std::string> out;
    std::ifstream in(file);
    std::string line;
    while (std::getline(in, line)) {
        std::istringstream words(line);
        std::string hex, mod;
        words >> hex;
        std::getline(words >> std::ws, mod);
        std::uint64_t hash = 0;
        const auto [end, error] = std::from_chars(hex.data(), hex.data() + hex.size(), hash, 16);
        if (error == std::errc{} && end == hex.data() + hex.size() && !hex.empty()) out[hash] = mod;
    }
    return out;
}

std::string hex_of(const std::uint64_t hash) {
    char text[17];
    std::snprintf(text, sizeof text, "%016llx", static_cast<unsigned long long>(hash));
    return text;
}

} // namespace

ShaderGuard::ShaderGuard(std::filesystem::path folder)
    : marker_(folder / "shader_marker.txt"), blocklist_(folder / "shader_blocklist.txt") {
    blocked_ = read_list(blocklist_);
    std::error_code ignored;
    const auto left = read_list(marker_);
    if (left.empty()) return;
    std::filesystem::create_directories(folder, ignored);
    std::ofstream out(blocklist_, std::ios::app);
    for (const auto& [hash, mod] : left) {
        if (blocked_.contains(hash)) continue;
        blocked_[hash] = mod;
        out << hex_of(hash) << ' ' << mod << '\n';
        crashed_.push_back(mod);
    }
    out.close();
    std::filesystem::remove(marker_, ignored);
}

std::vector<std::string> ShaderGuard::take_crashed() {
    return std::exchange(crashed_, {});
}

bool ShaderGuard::blocked(const std::uint64_t hash) const {
    return blocked_.contains(hash);
}

void ShaderGuard::drawn(const std::uint64_t hash, const std::string& mod) {
    if (proven_.contains(hash)) return;
    auto [it, made] = new_.try_emplace(hash, mod, 0);
    if (made) write_marker();
    if (++it->second.second < proven_frames) return;
    new_.erase(it);
    proven_.insert(hash);
    write_marker();
}

void ShaderGuard::ended(const bool gpu_lost) {
    if (gpu_lost) return;
    std::error_code ignored;
    std::filesystem::remove(marker_, ignored);
}

void ShaderGuard::write_marker() const {
    std::error_code ignored;
    if (new_.empty()) {
        std::filesystem::remove(marker_, ignored);
        return;
    }
    std::filesystem::create_directories(marker_.parent_path(), ignored);
    std::ofstream out(marker_, std::ios::trunc);
    for (const auto& [hash, entry] : new_) out << hex_of(hash) << ' ' << entry.first << '\n';
    out.flush();
}

bool ShaderGuard::pin(const std::string& mod, const std::string& path, const std::uint64_t hash) {
    const auto [it, made] = pins_.try_emplace({mod, path}, hash);
    return made || it->second == hash;
}

bool ShaderGuard::timed(const std::uint64_t hash, const double ms, const double limit_ms) {
    if (off_.contains(hash)) return false;
    auto& run = slow_[hash];
    run = ms > limit_ms ? run + 1 : 0;
    if (run < slow_frames) return false;
    off_.insert(hash);
    return true;
}

} // namespace openrts::mods
