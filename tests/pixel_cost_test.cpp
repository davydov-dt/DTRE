// What a pixel pays for in the models' shader (docs/shaders.md, "What a pixel
// pays for"), counted in its WGSL without a video card: the texture reads and
// the length of the code a pipeline's constants leave, each function as many
// times as it is called (a driver's compiler lays it out so). An ordinary
// primitive's pipeline (`plain`) must not grow unseen: between v0.75.1 and
// v0.78.0 a cab on a Radeon RX 580 went from 72 to 32 frames a second
// (testers 2026-12-25), and what its driver's code has more is the mask
// layers and the second UV set, in every primitive's shader, had it them or
// not: 25 registers, though hardly an instruction more is run. What a driver
// makes of the text is looked at by hand; the document says how.
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace {

int failures = 0;

void check(const bool condition, const std::string& what) {
    if (!condition) {
        ++failures;
        std::cerr << "FAILED: " << what << '\n';
    }
}

using Words = std::vector<std::string>;
using Part = std::span<const std::string>;

[[nodiscard]] bool opens(const std::string& w) { return w == "(" || w == "[" || w == "{"; }
[[nodiscard]] bool closes(const std::string& w) { return w == ")" || w == "]" || w == "}"; }

// The types and forms written with parameters in <>.
[[nodiscard]] bool takes_parameters(const std::string& w) {
    static const std::set<std::string, std::less<>> named{"vec2", "vec3", "vec4", "array", "bitcast", "ptr", "atomic", "var"};
    return named.contains(w) || w.starts_with("texture_") || (w.size() == 6 && w.starts_with("mat") && w[4] == 'x');
}

// The words of a piece of WGSL without its comments. A type with its
// parameters (vec4<f32>) is one word: its brackets are no comparison.
[[nodiscard]] Words words_of(const std::string_view code) {
    const auto digit = [](const char c) { return std::isdigit(static_cast<unsigned char>(c)) != 0; };
    const auto letter = [](const char c) { return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_'; };
    Words raw;
    for (std::size_t i = 0; i < code.size();) {
        const char c = code[i];
        const auto two = code.substr(i, 2);
        if (std::isspace(static_cast<unsigned char>(c)) != 0) {
            ++i;
            continue;
        }
        if (two == "//" || two == "/*") {
            const auto end = code.find(two == "//" ? "\n" : "*/", i + 2);
            i = end == std::string_view::npos ? code.size() : end + (two == "//" ? 1 : 2);
            continue;
        }
        std::size_t end = i + 1;
        if (digit(c) || (c == '.' && end < code.size() && digit(code[end]))) {
            const bool hex = two == "0x" || two == "0X";
            while (end < code.size()
                   && (letter(code[end]) || code[end] == '.'
                       || (!hex && (code[end] == '-' || code[end] == '+') && (code[end - 1] == 'e' || code[end - 1] == 'E'))))
                ++end;
        } else if (letter(c)) {
            while (end < code.size() && letter(code[end])) ++end;
        } else if (two == "&&" || two == "||" || two == "==" || two == "!=" || two == "<=" || two == ">=" || two == "->") {
            ++end;
        }
        raw.emplace_back(code.substr(i, end - i));
        i = end;
    }
    Words words;
    for (std::size_t i = 0; i < raw.size(); ++i) {
        auto word = raw[i];
        if (takes_parameters(word) && i + 1 < raw.size() && raw[i + 1] == "<") {
            int depth = 0;
            do {
                ++i;
                if (raw[i] == "<") ++depth;
                if (raw[i] == ">") --depth;
                word += raw[i];
            } while (depth > 0 && i + 1 < raw.size());
        }
        words.push_back(std::move(word));
    }
    return words;
}

// Where the bracket opened at `at` closes.
[[nodiscard]] std::size_t closing(const Part part, const std::size_t at) {
    int depth = 0;
    for (std::size_t i = at; i < part.size(); ++i) {
        if (opens(part[i])) ++depth;
        if (closes(part[i]) && --depth == 0) return i;
    }
    throw std::runtime_error("a bracket is not closed");
}

[[nodiscard]] std::size_t position(const Part part, const std::string_view word, std::size_t from) {
    while (from < part.size() && part[from] != word) ++from;
    if (from == part.size()) throw std::runtime_error("no '" + std::string(word) + "' where one is expected");
    return from;
}

// The parts of an expression between its `at`s outside brackets.
[[nodiscard]] std::vector<Part> split(const Part part, const std::string_view at) {
    std::vector<Part> parts;
    std::size_t from = 0;
    int depth = 0;
    for (std::size_t i = 0; i < part.size(); ++i) {
        if (opens(part[i])) ++depth;
        if (closes(part[i])) --depth;
        if (depth == 0 && part[i] == at) {
            parts.push_back(part.subspan(from, i - from));
            from = i + 1;
        }
    }
    parts.push_back(part.subspan(from));
    return parts;
}

// What an expression is worth before the shader runs: a truth, a number, or
// nothing known.
using Known = std::variant<std::monostate, bool, double>;
[[nodiscard]] std::optional<bool> truth(const Known& value) {
    const auto* b = std::get_if<bool>(&value);
    return b ? std::optional<bool>(*b) : std::nullopt;
}

// The names with a known value where some code stands: a function's
// parameters, where it is called with one.
using Scope = std::map<std::string, Known, std::less<>>;

struct Cost {
    std::size_t reads = 0;       // of textures, written in the code (a loop's once)
    std::size_t length = 0;      // words but for the punctuation
    std::set<std::string> names; // everything it names
    std::set<std::string> calls; // of functions the module has not (WGSL's own, types)
};

// A shader's module with a pipeline's constants in its `override`s.
class Shader {
public:
    Shader(const Words& words, const std::map<std::string, bool>& constants) {
        const Part all(words);
        for (std::size_t i = 0; i < all.size(); ++i) {
            if (all[i] == "override") {
                const auto end = position(all, ";", i);
                overrides_[all[i + 1]] = all[end - 1] == "true";
                i = end;
            } else if (all[i] == "fn") {
                Function function;
                const auto taken = closing(all, i + 2);
                for (const auto parameter : split(all.subspan(i + 3, taken - i - 3), ","))
                    if (!parameter.empty()) function.parameters.push_back(parameter[position(parameter, ":", 0) - 1]);
                const auto body = position(all, "{", taken);
                const auto end = closing(all, body);
                function.body = all.subspan(body + 1, end - body - 1);
                functions_[all[i + 1]] = std::move(function);
                i = end;
            } else if (all[i] == "{") {
                i = closing(all, i);
            }
        }
        for (const auto& [name, value] : constants) {
            check(overrides_.contains(name), "the shader has the constant " + name);
            overrides_[name] = value;
        }
    }

    [[nodiscard]] Cost cost(const std::string& entry) const {
        Cost cost;
        std::vector<std::string> inside{entry};
        statements(functions_.at(entry).body, {}, cost, inside);
        return cost;
    }

private:
    struct Function {
        std::vector<std::string> parameters;
        Part body;
    };

    [[nodiscard]] Known known(Part e, const Scope& scope) const {
        while (!e.empty() && e.front() == "(" && closing(e, 0) + 1 == e.size()) e = e.subspan(1, e.size() - 2);
        if (e.empty()) return {};
        for (const bool any : {true, false}) { // || of any true, && of any false
            const auto parts = split(e, any ? "||" : "&&");
            if (parts.size() < 2) continue;
            bool all_known = true;
            for (const auto part : parts) {
                const auto value = truth(known(part, scope));
                if (value == any) return any;
                if (!value) all_known = false;
            }
            return all_known ? Known{!any} : Known{};
        }
        for (const char* compare : {"==", "!=", "<=", ">=", "<", ">"}) {
            const auto parts = split(e, compare);
            if (parts.size() != 2) continue;
            const auto a = known(parts[0], scope);
            const auto b = known(parts[1], scope);
            if (a.index() == 0 || a.index() != b.index()) return {};
            const std::string_view op(compare);
            return op == "==" ? a == b : op == "!=" ? a != b : op == "<=" ? a <= b : op == ">=" ? a >= b : op == "<" ? a < b : a > b;
        }
        if (e.front() == "!") {
            const auto value = truth(known(e.subspan(1), scope));
            return value ? Known{!*value} : Known{};
        }
        const auto& word = e.front();
        if (e.size() == 1) {
            if (word == "true" || word == "false") return word == "true";
            if (const auto found = scope.find(word); found != scope.end()) return found->second;
            if (const auto found = overrides_.find(word); found != overrides_.end()) return found->second;
            if (std::isdigit(static_cast<unsigned char>(word.front())) != 0) return std::strtod(word.c_str(), nullptr);
            return {};
        }
        if (e[1] == "(" && closing(e, 1) + 1 == e.size()) {
            if (word == "select") {
                const auto parts = split(e.subspan(2, e.size() - 3), ",");
                const auto chosen = truth(known(parts.at(2), scope));
                return chosen ? known(parts[*chosen ? 1 : 0], scope) : Known{};
            }
            return returned(word);
        }
        return {};
    }
    // What a function of one `return` gives, known whatever it is called with.
    [[nodiscard]] Known returned(const std::string& name) const {
        const auto found = functions_.find(name);
        if (found == functions_.end()) return {};
        const auto body = found->second.body;
        if (body.empty() || body.front() != "return" || std::count(body.begin(), body.end(), ";") != 1) return {};
        return known(body.subspan(1, body.size() - 2), {});
    }

    // An expression without what is never worked out: past a known operand
    // of && or ||, a select's other value.
    [[nodiscard]] Words worked(const Part e, const Scope& scope) const {
        Words out;
        const auto add = [&](const Part part) {
            auto words = worked(part, scope);
            out.insert(out.end(), std::make_move_iterator(words.begin()), std::make_move_iterator(words.end()));
        };
        if (const auto sides = split(e, "="); sides.size() == 2) {
            add(sides[0]);
            out.emplace_back("=");
            add(sides[1]);
            return out;
        }
        if (!e.empty() && e.front() == "return") {
            out.emplace_back("return");
            add(e.subspan(1));
            return out;
        }
        for (const bool any : {true, false}) {
            const auto parts = split(e, any ? "||" : "&&");
            if (parts.size() < 2) continue;
            bool first = true;
            for (const auto part : parts) {
                const auto value = truth(known(part, scope));
                if (value == any) break;
                if (value) continue;
                if (!first) out.emplace_back(any ? "||" : "&&");
                first = false;
                add(part);
            }
            return out;
        }
        for (std::size_t i = 0; i < e.size(); ++i) {
            if (e[i] == "select" && i + 1 < e.size() && e[i + 1] == "(") {
                const auto end = closing(e, i + 1);
                const auto parts = split(e.subspan(i + 2, end - i - 2), ",");
                if (const auto chosen = truth(known(parts.at(2), scope))) {
                    add(parts[*chosen ? 1 : 0]);
                    i = end;
                    continue;
                }
            }
            out.push_back(e[i]);
            if (e[i] == "(" || e[i] == "[") {
                const auto end = closing(e, i);
                const auto parts = split(e.subspan(i + 1, end - i - 1), ",");
                for (std::size_t p = 0; p < parts.size(); ++p) {
                    if (p > 0) out.emplace_back(",");
                    add(parts[p]);
                }
                out.push_back(e[end]);
                i = end;
            }
        }
        return out;
    }

    void expression(const Part e, const Scope& scope, Cost& cost, std::vector<std::string>& inside) const {
        const auto words = worked(e, scope);
        for (std::size_t i = 0; i < words.size(); ++i) {
            const auto& word = words[i];
            if (word.size() == 1 && std::string_view("()[],;:.{}").find(word.front()) != std::string_view::npos) continue;
            ++cost.length;
            if (word.starts_with("textureSample") || word.starts_with("textureLoad") || word.starts_with("textureGather")) ++cost.reads;
            if (const auto called = functions_.find(word); called != functions_.end()) {
                if (returned(word).index() != 0) continue; // a constant
                if (std::find(inside.begin(), inside.end(), word) != inside.end()) throw std::runtime_error(word + " calls itself");
                const auto& [parameters, body] = called->second;
                const auto given = split(Part(words).subspan(i + 2, closing(words, i + 1) - i - 2), ",");
                Scope its;
                for (std::size_t k = 0; k < parameters.size() && k < given.size(); ++k)
                    if (const auto value = known(given[k], scope); value.index() != 0) its[parameters[k]] = value;
                inside.push_back(word);
                statements(body, its, cost, inside);
                inside.pop_back();
            } else {
                cost.names.insert(word);
                if (i + 1 < words.size() && words[i + 1] == "(") cost.calls.insert(word);
            }
        }
    }

    // The end of an `else if` chain from its `if`: after its last block.
    [[nodiscard]] static std::size_t chain_end(const Part code, std::size_t at) {
        for (;;) {
            at = closing(code, position(code, "{", at)) + 1;
            if (at >= code.size() || code[at] != "else") return at;
        }
    }

    // Gives whether the code always ends in it (a return; in a loop's block a
    // break or continue too): what stands after it is never run.
    bool statements(const Part code, const Scope& scope, Cost& cost, std::vector<std::string>& inside) const {
        for (std::size_t i = 0; i < code.size();) {
            if (code[i] == "if") {
                const auto body = position(code, "{", i);
                const auto end = closing(code, body);
                const auto condition = code.subspan(i + 1, body - i - 1);
                const auto taken = truth(known(condition, scope));
                if (!taken) {
                    ++cost.length;
                    expression(condition, scope, cost, inside);
                }
                const bool ends = taken != false && statements(code.subspan(body + 1, end - body - 1), scope, cost, inside);
                bool other_ends = false;
                i = end + 1;
                if (i < code.size() && code[i] == "else") {
                    const auto from = i + 1;
                    i = chain_end(code, from);
                    // `else if`: a statement of its own; `else {`: its block.
                    if (taken != true)
                        other_ends = statements(code[from] == "if" ? code.subspan(from, i - from) : code.subspan(from + 1, i - from - 2), scope,
                                                cost, inside);
                }
                if (taken ? ends || other_ends : ends && other_ends) return true;
                continue;
            }
            if (code[i] == "for") {
                const auto body = position(code, "{", i);
                const auto end = closing(code, body);
                expression(code.subspan(i, body - i), scope, cost, inside);
                statements(code.subspan(body + 1, end - body - 1), scope, cost, inside);
                i = end + 1;
                continue;
            }
            if (code[i] == ";" || opens(code[i]) || closes(code[i])) {
                ++i;
                continue;
            }
            const auto end = i + split(code.subspan(i), ";").front().size();
            expression(code.subspan(i, end - i), scope, cost, inside);
            if (code[i] == "return" || code[i] == "break" || code[i] == "continue") return true;
            i = end;
        }
        return false;
    }

    std::map<std::string, bool, std::less<>> overrides_;
    std::map<std::string, Function, std::less<>> functions_;
};

[[nodiscard]] Words read(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    check(static_cast<bool>(in), "read " + file.string());
    return words_of(std::string{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()});
}

// The members of `draw` (the primitive's copy) that are arrays.
[[nodiscard]] std::set<std::string> draw_arrays(const Words& words) {
    std::set<std::string> arrays;
    const Part all(words);
    for (std::size_t i = 0; i + 2 < all.size(); ++i) {
        if (all[i] != "struct" || all[i + 1] != "Draw") continue;
        for (auto k = i + 3; all[k] != "}"; ++k)
            if (all[k] == ":" && all[k + 1].starts_with("array<")) arrays.insert(all[k - 1]);
        return arrays;
    }
    throw std::runtime_error("no struct Draw in the shader");
}

} // namespace

int main() try {
    const auto folder = std::filesystem::path(OPENRTS_SOURCE_DIR) / "renderer" / "shaders";
    // The module as create_shader_module puts it together (model_renderer.cpp)
    // on a video card without ray queries.
    const std::set<std::string> pieces{"common/light_shapes", "model/interface",         "common/fog_ring", "common/effects_struct",
                                       "common/effects_main", "common/ray_shadow_off", "common/pbr",      "model/experimental"};
    Words module;
    std::set<std::string> elsewhere; // the functions of the other pieces
    for (const auto& piece : pieces) {
        const auto words = read(folder / (piece + ".wgsl"));
        module.insert(module.end(), words.begin(), words.end());
    }
    for (const auto& entry : std::filesystem::recursive_directory_iterator(folder)) {
        if (entry.path().extension() != ".wgsl") continue;
        if (pieces.contains(std::filesystem::relative(entry.path(), folder).replace_extension().generic_string())) continue;
        const auto words = read(entry.path());
        for (std::size_t i = 0; i + 1 < words.size(); ++i)
            if (words[i] == "fn") elsewhere.insert(words[i + 1]);
    }

    // The most an ordinary primitive's pixel may read and go through: what it
    // did on 2026-12-25 and four in a hundred over. Past it something came in
    // for every primitive, in the scene or not. If only some have it, leave
    // it out by `!plain` and Impl::plain_for (model_renderer.cpp); if all do,
    // see what a driver makes of it (docs/shaders.md) and raise the number.
    struct Variant {
        const char* name;
        std::map<std::string, bool> constants;
        std::size_t reads, length;
    };
    const std::vector<Variant> variants{
        {"an opaque primitive", {{"hdr_output", true}}, 17, 8200},
        {"a cut-out after its depth", {{"hdr_output", true}, {"alpha_test", true}, {"alpha_to_coverage", true}, {"cut_before", true}}, 17, 8400},
        {"a blended primitive", {{"hdr_output", true}, {"blended", true}}, 7, 7450},
    };
    for (const auto& variant : variants) {
        auto constants = variant.constants;
        constants["plain"] = false;
        const auto whole = Shader(module, constants).cost("fs_main");
        constants["plain"] = true;
        const auto plain = Shader(module, constants).cost("fs_main");
        const std::string name(variant.name);
        std::cout << name << ": " << plain.reads << " texture reads, " << plain.length << " words (at most " << variant.reads << ", "
                  << variant.length << "); with openRTS's maps " << whole.reads << ", " << whole.length << '\n';
        check(plain.reads <= variant.reads, name + " reads textures at most " + std::to_string(variant.reads) + " times: " + std::to_string(plain.reads));
        check(plain.length <= variant.length, name + "'s code is at most " + std::to_string(variant.length) + " words: " + std::to_string(plain.length));
        for (const auto& used : plain.names) {
            if (used.ends_with("_texture")) check(used == "source_texture" || used == "ao_texture", name + " reads its own texture alone, not " + used);
            check(used != "mod_materials" && used != "rain_wiped", name + " leaves out " + used);
        }
        // The count sees what the whole shader has.
        for (const char* map : {"orm_texture", "normal_texture", "emissive_texture", "snow_texture", "mask_texture"})
            check(whole.names.contains(map), name + " with a material reads " + map);
        check(whole.length > plain.length && whole.reads > plain.reads, name + " with a material is longer");
        for (const auto& called : whole.calls) check(!elsewhere.contains(called), "the piece with " + called + " is missing here");
    }

    // An array of `draw` indexed by a variable keeps the whole of it in
    // registers for the whole shader (the mask layers': 16 of the RX 580's
    // 256, v0.76.0): the buffer (`draws`) is read there.
    const auto arrays = draw_arrays(module);
    check(arrays.contains("layers"), "the primitive's mask layers are an array");
    for (std::size_t i = 0; i + 5 < module.size(); ++i) {
        if (module[i] != "draw" || module[i + 1] != "." || module[i + 3] != "[" || !arrays.contains(module[i + 2])) continue;
        const bool number = std::isdigit(static_cast<unsigned char>(module[i + 4].front())) != 0 && module[i + 5] == "]";
        check(number, "draw." + module[i + 2] + " is indexed by a variable: read it from the buffer");
    }

    if (failures != 0) {
        std::cerr << failures << " check(s) failed\n";
        return 1;
    }
    std::cout << "pixel cost: ok\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << "FAILED: " << error.what() << '\n';
    return 1;
}
