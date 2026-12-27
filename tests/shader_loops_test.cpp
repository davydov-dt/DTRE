// The shaders' loops surely end (renderer/src/shader_loops.hpp). The program's
// own modules are made without wgpu's count on every loop, and a loop without
// an end is undefined behaviour there: so each loop under renderer/shaders has
// to count up to a limit with a constant over it. A limit from a buffer goes
// through min(…, constant). A ray query's loop ("while (rayQueryProceed(…))")
// is the card's own: a module with one keeps wgpu's count, so the ray effects'
// files may hold loops not proven.
//
//   openrts_shader_loops_test [--table]   every loop with its limit
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "../renderer/src/shader_loops.hpp"

namespace {

using openrts::renderer::detail::shader_loops;
using openrts::renderer::detail::shader_loops_end;

int failures = 0;

void check(const bool condition, const std::string& what) {
    if (!condition) {
        ++failures;
        std::cout << "FAIL: " << what << '\n';
    }
}

// One loop in a function's body after `before`: its limit; -1: not proven.
void limit(const std::string& loop, const std::int64_t expected, const std::string& before = {}, const std::string& module = {}) {
    const auto code = module + "\nfn f(size: u32) {\n" + before + "\n" + loop + "\n}\n";
    const auto loops = shader_loops(code);
    const auto got = loops.empty() ? -2 : loops[0].limit ? static_cast<std::int64_t>(*loops[0].limit) : -1;
    check(got == expected, "'" + before + " " + loop + "': " + std::to_string(got) + ", not " + std::to_string(expected));
}

// The ray effects' files: a module of theirs with a loop not proven keeps
// wgpu's count (create_own_shader_module).
[[nodiscard]] bool may_keep_the_count(const std::string& name) {
    return name.starts_with("effects/ray_") || name.starts_with("effects/radiance_");
}

} // namespace

int main(const int argc, char** argv) {
    const bool table = argc > 1 && std::string_view(argv[1]) == "--table";

    // Proven.
    limit("for (var i = 0u; i < 9u; i = i + 1u) { x = x + 1.0; }", 9);
    limit("for (var i = 0; i <= 3; i++) { }", 4);
    limit("for (var i: i32 = 0; i < 16; i += 4) { }", 16);
    limit("for (var y = -r; y <= r; y = y + 1) { }", 6, "let r = min(i32(c.size.y), 5);");
    limit("for (var i = 0u; i < count; i = i + 1u) { }", 8, "let count = min(u32(u.count.x), 8u);");
    limit("for (var i = 0u; i < min(count, 64u); i = i + 1u) { }", 64, "var count = 0u;");
    limit("for (var i = 0; i < steps; i = i + 1) { }", 40, "let steps = i32(clamp(ceil(way / 100.0), 16.0, 40.0));");
    limit("for (var i = 0; i < steps; i = i + 1) { }", 32, "let steps = select(16, 32, fine);");
    limit("for (var i = 0u; i < 6u * per_face; i = i + 64u) { }", 6 * 24 * 24, "let per_face = grid * grid;", "const grid = 24u;");
    limit("for (var i = 0u; i < layers(); i = i + 1u) { }", 15, "", "fn layers() -> u32 { return select(draw.data.w & 15u, 0u, plain); }");
    limit("for (var i = 0; i < few(ring); i = i + 1) { }", 9, "", "fn few(ring: u32) -> i32 { return min(frame.counts[ring], 9); }");
    limit("for (var i = 0; i < few(ring); i = i + 1) { }", -1, "", "fn few(ring: u32) -> i32 { if (ring > 2u) { return 4; } return frame.counts[ring]; }");
    limit("for (var i = 0; i <= few(ring) - 1; i = i + 1) { }", -1, "", "fn few(ring: u32) -> i32 { return min(frame.counts[ring], 9); }");
    limit("for (var i = 0; i < 4; i = i + 1) { /* i = 0; */ // i = 0;\n if (i == 2 || a[i] > 1.0) { continue; } }", 4);
    limit("for (var i = 0u; i < min(frame.counts[ring / 4u][ring % 4u], 9u); i = i + 1u) { }", 9);

    // Not proven: the limit is the buffer's, the program's, or none.
    limit("for (var i = 0u; i < effects.flags.w; i = i + 1u) { }", -1);
    limit("for (var i = 0u; i < count; i = i + 1u) { }", -1, "let count = u32(u.count.x);");
    limit("for (var i = 0u; i < count; i = i + 1u) { }", -1, "let count = min(cars.count, arrayLength(&cars.boxes));");
    limit("for (var i = 0u; i < count; i = i + 1u) { }", -1, "var count = 4u; count = lamps.count;");
    limit("for (var i = 0u; i < max(count, 4u); i = i + 1u) { }", -1);
    limit("for (var i = 0u; i < size; i = i + 1u) { }", -1);
    limit("for (var i = 0; i < steps; i = i + 1) { }", -1, "", "override steps: i32 = 6;");
    limit("for (var i = 0u; i < unknown(); i = i + 1u) { }", -1);
    limit("for (var i = 0u; i < few - more; i = i + 1u) { }", -1, "let few = 2u; let more = 3u;");
    // Not proven: the limit may go round past the ends of its type.
    limit("for (var i = 0u; i <= min(count, 8u) - 1u; i = i + 1u) { }", -1, "let count = lamps.count;");
    limit("for (var i = 0; i <= min(left, 8) - 1; i = i + 1) { }", -1, "let left = i32(lamps.count);");
    limit("for (var i = 0; i <= min(left, 8) + min(right, 8); i = i + 1) { }", -1, "let left = i32(u.a.x); let right = i32(u.a.y);");
    limit("for (var i = 0u; i < 1000000u * 1000000u - 1u; i = i + 1u) { }", -1);
    limit("for (var i = 0; i <= max(i32(u32(lamps.count)), 0) - 1; i = i + 1) { }", -1);
    limit("for (var i = 0; i < clamp(steps, least, 40); i = i + 1) { }", -1, "let steps = i32(u.a.x); let least = i32(u.a.y);");
    limit("for (var i = 0u; i <= max(min(count, 8u), 1u) - 1u; i = i + 1u) { }", 8, "let count = lamps.count;");
    limit("for (var i = 0u; i < min(count, 8u) + 1u; i = i + 1u) { }", 9, "let count = lamps.count;");
    // Another's value of the same name: a parameter hides the module's
    // constant, one of another function or of a block that has ended is not it.
    limit("for (var i = 0u; i < size; i = i + 1u) { }", -1, "", "const size = 4u;");
    limit("for (var i = 0u; i < half(9u); i = i + 1u) { }", -1, "", "const size = 4u;\nfn half(size: u32) -> u32 { return size; }");
    limit("for (var i = 0u; i < few; i = i + 1u) { }", -1, "", "fn other() -> u32 { const few = 4u; return few; }\nvar<private> few: u32;");
    limit("for (var i = 0u; i < few; i = i + 1u) { }", -1, "{ let few = 4u; }", "var<private> few: u32;");
    limit("for (var i = 0u; i < few; i = i + 1u) { }", -1, "var<function> few: u32 = lamps.count;", "const few = 4u;");
    limit("for (var i = 0u; i < few; i = i + 1u) { }", 4, "let few = 4u; { let few = lamps.count; }");
    // Not proven: the counter does not go up to it.
    limit("for (var i = 4u; i >= 0u; i = i - 1u) { }", -1);
    limit("for (var i = 0u; i < 4u; i = i + 0u) { }", -1);
    limit("for (var i = 0u; i < 4u; i = i * 2u) { }", -1);
    limit("for (var i = 0u; i < 4u; i = i + step) { }", -1, "let step = u32(u.step.x);");
    limit("for (var i = 0u; i < 4u; i = i + max(step, 1u)) { }", -1, "let step = u.step;");
    limit("for (var i = 0u; i < 4u; i = i + clamp(step, 1u, 3u)) { }", 4, "let step = u.step;");
    limit("for (var i = 0u; i != 5u; i = i + 2u) { }", -1);
    limit("for (var i = 0u; ; i = i + 1u) { break; }", -1);
    limit("for (var i = 0u; i < 4u; i = i + 1u) { if (again) { i = 0u; } }", -1);
    limit("for (var i = 0u; i < 4u; i = i + 1u) { step_back(&i); }", -1);
    limit("for (var i = 0u; i < 4u; i = i + 1u) { (i) = 0u; }", -1);
    limit("for (var i = 0u; i < back(&i); i = i + 1u) { }", -1, "", "fn back(at: ptr<function, u32>) -> u32 { *at = 0u; return 4u; }");
    limit("for (var i = 0u; i < 4u || more; i = i + 1u) { }", -1);
    // Not proven, whatever is inside.
    limit("while (at > 0u) { at = at - 1u; }", -1);
    limit("loop { break; }", -1);
    check(!shader_loops_end("fn f() { for (var i = 0; i < 4; i = i + 1) { while (rayQueryProceed(&rq)) { } } }"), "a ray query inside a counted loop");
    check(shader_loops_end("fn wait_for_it() { let a = b.loop; } // while, for (;;)"), "no loop at all");
    {
        const auto loops = shader_loops("// one\n/* two\n three */ fn f() {\n    for (var i = 0; i < 2; i = i + 1) {\n        loop { break; }\n    }\n}\n");
        check(loops.size() == 2 && loops[0].line == 4 && loops[1].line == 5, "the lines counted through comments");
    }

    // The program's own, every piece with the others to look names up in.
    const std::filesystem::path folder = std::filesystem::path(OPENRTS_SOURCE_DIR) / "renderer" / "shaders";
    std::vector<std::pair<std::string, std::string>> pieces;
    for (const auto& entry : std::filesystem::recursive_directory_iterator(folder)) {
        if (entry.path().extension() != ".wgsl") continue;
        std::ifstream file(entry.path(), std::ios::binary);
        std::string text{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
        std::erase(text, '\r');
        pieces.emplace_back(std::filesystem::relative(entry.path(), folder).generic_string(), std::move(text));
    }
    std::sort(pieces.begin(), pieces.end());
    check(pieces.size() > 40, "the shaders found in " + folder.string() + " (" + std::to_string(pieces.size()) + ")");
    std::size_t total = 0;
    std::size_t proven = 0;
    std::string whole;
    for (const auto& [name, text] : pieces) {
        std::string others;
        for (const auto& [other, code] : pieces)
            if (other != name) others += code;
        whole += text;
        for (const auto& loop : shader_loops(text, others)) {
            ++total;
            if (loop.limit) ++proven;
            if (table) std::cout << name << ':' << loop.line << " | " << loop.head << " | " << (loop.limit ? std::to_string(*loop.limit) : "-") << '\n';
            check(loop.limit || may_keep_the_count(name),
                name + ":" + std::to_string(loop.line) + ": '" + loop.head
                    + "' has no constant over it: min(…, a constant) round its limit, and a plain counter up to it (docs/shaders.md)");
        }
    }
    check(total > 100, "the loops found (" + std::to_string(total) + ")");

    // It is read at every start: for a text of the models' size, how long.
    const auto since = std::chrono::steady_clock::now();
    static_cast<void>(shader_loops(whole));
    const std::chrono::duration<double, std::milli> took = std::chrono::steady_clock::now() - since;
    std::cout << total << " loops, " << proven << " proven to end; " << whole.size() / 1024 << " KB read in " << took.count() << " ms\n";
    if (failures == 0) std::cout << "shader loops: ok\n";
    return failures == 0 ? 0 : 1;
}
