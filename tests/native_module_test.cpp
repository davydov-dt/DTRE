// Native modules of mods (docs/mods-api.md, "Native modules"): the SDK's
// example module (sdk/native/examples/hello, built with the tests; its file
// is this test's argument) loaded through the mods host, and every rule
// that keeps a program from loading: no permission, not named, natives off,
// the file not confirmed by its hash, a mod not installed by hand, a
// server's part. The players' part of a mod never carries a program.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <vector>

#include <openrts/core/sha256.hpp>
#include <openrts/mods/bundle.hpp>
#include <openrts/mods/catalog.hpp>
#include <openrts/mods/host.hpp>
#include <openrts/mods/manifest.hpp>

#include "test_temp.hpp"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace fs = std::filesystem;
using namespace openrts;

namespace {

int failures = 0;

void check(const bool condition, const std::string& what) {
    if (!condition) {
        ++failures;
        std::cerr << "FAILED: " << what << '\n';
    }
}

void write(const fs::path& file, const std::string_view text) {
    fs::create_directories(file.parent_path());
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
}

std::string read(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

bool contains(const std::string& text, const std::string_view part) {
    return text.find(part) != std::string::npos;
}

std::string manifest(const std::string& id, const std::string& extra = {}) {
    return "{ id: \"" + id + "\", name: \"" + id + "\", version: \"1.0.0\", api: \"1.0\"" + (extra.empty() ? "" : ", " + extra) + " }";
}

struct NoWorld final : mods::World {
    mods::Outcome apply(const mods::Command&) override { return {}; }
};

std::string debug_of(const mods::ModHost& host, const std::string& id, const std::string& name) {
    for (const auto& s : host.status()) {
        if (s.id != id) continue;
        for (const auto& [n, v] : s.debug) {
            if (n == name) return v;
        }
    }
    return {};
}

mods::ModStatus status_of(const mods::ModHost& host, const std::string& id) {
    for (auto& s : host.status()) {
        if (s.id == id) return s;
    }
    return {};
}

std::string errors_of(const mods::ModStatus& s) {
    std::string out = s.why;
    for (const auto& e : s.errors) out += " | " + e.text;
    return out;
}

const mods::ModHost::NativeModule* module_of(const std::vector<mods::ModHost::NativeModule>& all, const std::string& mod) {
    for (const auto& m : all) {
        if (m.mod == mod) return &m;
    }
    return nullptr;
}

using State = mods::ModHost::NativeState;

// What the mod's Luau does with the module; a refusal is kept as told.
const char* const user = R"luau(
local time = require('@openrts/time')
local util = require('@openrts/util')
local components = require('@openrts/components')
local ok, hello = pcall(require, '@native/hello')
if not ok then
    util.Debug('refused', tostring(hello))
    return
end
util.Debug('loaded', 'yes')
util.Debug('greet', hello.Greet('Kuban'))
util.Debug('sum', hello.Sum({ 1, 2, 3.5 }))
local counter = hello.Counter(10)
counter:Add(5)
util.Debug('counter', counter:Value())
util.Debug('kind', typeof(counter))
local second = hello.Counter()
util.Debug('live', hello.Live())
hello.Keep(function(x) return x * 2, 'kept' end)
local a, b = hello.CallKept(21)
util.Debug('kept', `{a} {b}`)
hello.Keep(function() error('the kept one fails') end)
local called, why = pcall(hello.CallKept)
util.Debug('kept_error', `{called} {why}`)
local mine, theirs = hello.Describe('Light'), components.Describe('Light')
util.Debug('describe', `{mine ~= nil and #mine.Fields == #theirs.Fields and #mine.Fields > 0} {hello.Describe('Nothing') == nil}`)
local failed, said = pcall(hello.Fail, 'boom')
util.Debug('fail', `{failed} {said}`)
local bad, told = pcall(hello.Sum, 5)
util.Debug('bad', `{bad} {told}`)
local wrong, object = pcall(counter.Add, {}, 1)
util.Debug('wrong_object', `{wrong} {object}`)
util.Debug('folder', hello.Folder())
util.Debug('time', hello.GameTime())
-- time.Step is the server's: there the module itself listens to it.
if SERVER then hello.CountSteps() end
local frames = 0
local event = SERVER and time.Step or time.Frame
event:Connect(function()
    frames += 1
    util.Debug('steps', SERVER and hello.Steps() or `{frames} {hello.Greet('frame')}`)
    if BUSY then hello.Busy(BUSY) util.Debug('busy', 'done') end
end)
)luau";

// A mod that cannot go on without its module: no pcall around the require.
const char* const strict_user = R"luau(
local time = require('@openrts/time')
local util = require('@openrts/util')
local hello = require('@native/hello')
util.Debug('loaded', 'yes')
hello.CountSteps()
time.Step:Connect(function() util.Debug('steps', hello.Steps()) end)
)luau";

struct Run {
    mods::ModHost host;
    NoWorld world;
    mods::Snapshot seen{};
    std::vector<std::string> journal;

    explicit Run(const mods::Side side, const mods::Limits& limits = {}) : host(side, limits) {
        host.set_log([this](mods::LogLevel, const std::string& line) { journal.push_back(line); });
    }
    void tick() {
        seen.tick += 1;
        if (host.side() == mods::Side::server) {
            host.slot(seen, 0.05);
            host.apply(1, world);
        } else {
            host.frame(seen, 0.05);
        }
        seen.now += 0.05;
    }
    [[nodiscard]] std::string said() const {
        std::string all;
        for (const auto& line : journal) all += line + "\n";
        return all;
    }
};

mods::ModHost::NativePolicy policy(const fs::path& root, const bool on, std::vector<std::string> allowed = {}) {
    mods::ModHost::NativePolicy p;
    p.enabled = on;
    p.allowed = std::move(allowed);
    p.shadow = root / "shadow";
    return p;
}

std::size_t files_in(const fs::path& folder) {
    std::error_code ec;
    std::size_t count = 0;
    for (fs::recursive_directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
        if (it->is_regular_file(ec)) ++count;
    }
    return count;
}

// The example loaded as it should be, and what its functions give.
void loads_and_runs(const fs::path& root, const std::string& hash) {
    Run run(mods::Side::server);
    run.host.set_native(policy(root, true, {hash}));
    run.host.load(mods::load_order(mods::server_mods(root, {"native_hello"})).mods, run.seen);
    const auto status = status_of(run.host, "native_hello");
    check(status.state == mods::ModState::running && debug_of(run.host, "native_hello", "loaded") == "yes",
          "the example module loads: " + errors_of(status) + debug_of(run.host, "native_hello", "refused"));
    const auto value = [&](const char* name) { return debug_of(run.host, "native_hello", name); };
    check(value("greet") == "Hello, Kuban!", "a string in, a string out: " + value("greet"));
    check(value("sum") == "6.5", "a table walked: " + value("sum"));
    check(value("counter") == "15" && value("kind") == "HelloCounter", "an object of the module's own, its methods and its type's name: " + value("counter") + " " + value("kind"));
    check(value("live") == "2", "two objects alive: " + value("live"));
    check(value("kept") == "42 kept", "a kept Luau function called back, every result: " + value("kept"));
    check(contains(value("kept_error"), "false") && contains(value("kept_error"), "the kept one fails"), "its error comes through the module: " + value("kept_error"));
    check(value("describe") == "true true", "reflection from native code as from Luau: " + value("describe"));
    check(contains(value("fail"), "false") && contains(value("fail"), "boom") && contains(value("fail"), "hello"),
          "the module's own error is a Luau error with the module's name: " + value("fail"));
    check(contains(value("bad"), "false") && contains(value("bad"), "a table expected"), "a wrong argument told: " + value("bad"));
    check(contains(value("wrong_object"), "false") && contains(value("wrong_object"), "HelloCounter"), "a method on another value refused: " + value("wrong_object"));
    check(fs::path(value("folder")) == root / "MODS_OPENRTS" / "native_hello" / "native" / "server", "the module knows where it is installed: " + value("folder"));
    for (int i = 0; i < 3; ++i) run.tick();
    check(value("steps") == "3", "the module's function connected to time.Step: " + value("steps"));
    check(contains(run.said(), "hello: the native module is open"), "the module's line in the mod's journal: " + run.said());

    const auto modules = run.host.native_modules();
    const auto* m = module_of(modules, "native_hello");
    check(m && m->name == "hello" && m->state == State::loaded && m->hash == hash && m->why.empty(), "the list: loaded, with its SHA-256");
    check(m && fs::path(m->file) == root / "MODS_OPENRTS" / "native_hello" / "native" / "server" / "hello.win64.dll", "the list: its file");
    // Loaded from a copy: the mod's own file is free (a rebuild overwrites it).
    check(files_in(root / "shadow") == 1, "one copy loaded: " + std::to_string(files_in(root / "shadow")));
    const auto installed = root / "MODS_OPENRTS" / "native_hello" / "native" / "server" / "hello.win64.dll";
    const auto bytes = read(installed);
    std::error_code ec;
    fs::remove(installed, ec);
    check(!ec && !fs::exists(installed), "the installed file is not held while the module runs");
    write(installed, bytes);
}

// The host gone: the objects finalized, close() called, the copy removed.
void closes(const fs::path& root, const std::string& hash) {
    std::vector<std::string> journal;
    {
        Run run(mods::Side::server);
        run.host.set_native(policy(root, true, {hash}));
        run.host.load(mods::load_order(mods::server_mods(root, {"native_hello"})).mods, run.seen);
        run.tick();
        run.host.set_log([&journal](mods::LogLevel, const std::string& line) { journal.push_back(line); });
    }
    std::string all;
    for (const auto& line : journal) all += line + "\n";
    check(contains(all, "hello: closed after 1 steps, 0 counters left"), "close() after the objects' finalizers (two were alive): " + all);
    check(files_in(root / "shadow") == 0, "the loaded copy removed: " + std::to_string(files_in(root / "shadow")));
}

std::string last_refusal; // what the last refused require said

// One refusal: the mod `id` on a host with `rules`; its require raises `why`.
void refused(const fs::path& root, const std::string& id, const mods::ModHost::NativePolicy& rules, const std::string& what, const State state,
             const std::vector<std::string_view>& why, const std::string& from = {}) {
    Run run(mods::Side::server);
    run.host.set_native(rules);
    auto catalog = mods::load_order(mods::server_mods(root, {id}));
    if (!from.empty()) {
        for (auto& mod : catalog.mods) mod.from = from;
    }
    run.host.load(std::move(catalog.mods), run.seen);
    const auto said = debug_of(run.host, id, "refused");
    last_refusal = said;
    bool told = !said.empty() && debug_of(run.host, id, "loaded").empty();
    for (const auto part : why) told = told && contains(said, part);
    check(told, what + ": refused with the reason: " + said + errors_of(status_of(run.host, id)));
    const auto modules = run.host.native_modules();
    const auto* m = module_of(modules, id);
    if (state == State::refused && !m) return; // a mod that does not name it: not in the list
    check(m && m->state == state && !m->why.empty(), what + ": the list tells its state and why");
    check(files_in(root / "shadow") == 0, what + ": nothing was copied or loaded");
}

void rules(const fs::path& root, const std::string& hash) {
    // Off by default.
    refused(root, "native_hello", mods::ModHost::NativePolicy{.shadow = root / "shadow"}, "natives off (the default)", State::off, {"hello"});
    {
        Run run(mods::Side::server);
        run.host.load(mods::load_order(mods::server_mods(root, {"native_hello"})).mods, run.seen);
        const auto modules = run.host.native_modules();
        const auto* m = module_of(modules, "native_hello");
        check(m && m->state == State::off && m->hash == hash, "a host nobody gave the rules: off, the file's hash shown all the same");
    }
    // On, this file not confirmed: its hash is told, to confirm it.
    refused(root, "native_hello", policy(root, true), "not confirmed", State::unconfirmed, {hash});
    refused(root, "native_hello", policy(root, true, {std::string(64, '0')}), "another file confirmed", State::unconfirmed, {hash});
    // The hash is of the bytes: upper case as the admin may type it.
    {
        std::string upper = hash;
        std::transform(upper.begin(), upper.end(), upper.begin(), [](const unsigned char c) { return static_cast<char>(std::toupper(c)); });
        Run run(mods::Side::server);
        run.host.set_native(policy(root, true, {upper}));
        run.host.load(mods::load_order(mods::server_mods(root, {"native_hello"})).mods, run.seen);
        check(debug_of(run.host, "native_hello", "loaded") == "yes", "a hash typed in capitals is the same hash");
    }
    // The mod's manifest: the permission and the name, both.
    {
        // Named without the permission: the manifest itself is refused, the mod does not load.
        const auto without = mods::server_mods(root, {"no_right"});
        std::string problems;
        for (const auto& p : without.problems) problems += p + "\n";
        check(without.mods.empty() && contains(problems, "native"), "native modules named without the permission \"native\": the mod is not loaded: " + problems);
    }
    refused(root, "not_named", policy(root, true, {hash}), "the module not named in mod.json5", State::refused, {"native"});
    // Only from a mod put in MODS_OPENRTS by hand.
    refused(root, "native_hello", policy(root, true, {hash}), "a mod from a pack", State::refused, {"MODS_OPENRTS"}, "packs");
    // Files that are no module, each confirmed by its hash all the same:
    // refused by what the loader itself sees in the file, before the
    // system is asked (its answer to such a file is a window on the screen).
    const auto broken = [&](const std::string& what, const std::string& bytes, const std::vector<std::string_view>& why) {
        write(root / "MODS_OPENRTS" / "not_a_dll" / "native" / "server" / "hello.win64.dll", bytes);
        refused(root, "not_a_dll", policy(root, true, {core::sha256_hex(bytes)}), what, State::refused, why);
    };
    const std::string dll = read(root / "MODS_OPENRTS" / "native_hello" / "native" / "server" / "hello.win64.dll");
    broken("a file that is not a DLL", "not a program", {"hello"});
    broken("an empty file", "", {"hello"});
    broken("a DLL cut in half (a copy broken off)", dll.substr(0, dll.size() / 2), {"hello"});
    broken("a DLL cut to its headers", dll.substr(0, 1024), {"hello"});
    broken("only \"MZ\"", std::string("MZ") + std::string(100, '\0'), {"hello"});
#ifdef _WIN32
    {
        // An EXE's mark instead of a DLL's; another processor's.
        const std::size_t pe = static_cast<unsigned char>(dll[0x3c]) | (static_cast<unsigned char>(dll[0x3d]) << 8);
        std::string exe = dll;
        exe[pe + 23] = static_cast<char>(exe[pe + 23] & ~0x20);
        broken("an EXE", exe, {"hello"});
        std::string x86 = dll;
        x86[pe + 4] = 0x4c;
        x86[pe + 5] = 0x01;
        broken("a DLL for another processor", x86, {"hello"});
        // Whole by its headers, damaged inside (the image's alignment): this
        // one the system itself refuses, with an error code and no window.
        std::string damaged = dll;
        damaged[pe + 24 + 32] = 3; // SectionAlignment
        damaged[pe + 24 + 33] = damaged[pe + 24 + 34] = damaged[pe + 24 + 35] = 0;
        const auto began = std::chrono::steady_clock::now();
        broken("a DLL damaged inside", damaged, {"hello"});
        const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count();
        check(s < 5.0, "a damaged DLL is refused at once (no window waited for): " + std::to_string(s) + " s");
        // The system's own refusal (its error code), not the loader's look at the headers.
        check(contains(last_refusal, "(") && (contains(last_refusal, "193") || contains(last_refusal, "ошибка") || contains(last_refusal, "error")),
              "a damaged DLL: the system's error code told: " + last_refusal);
        std::cout << "  a damaged DLL, the system's windows on: " << last_refusal << " (" << s << " s)\n";
    }
#endif
    write(root / "MODS_OPENRTS" / "not_a_dll" / "native" / "server" / "hello.win64.dll", "not a program");
    // No such file.
    refused(root, "no_file", policy(root, true, {hash}), "no file", State::missing, {"hello.win64.dll"});
    // The id "native" is the modules' own.
    const auto taken = mods::server_mods(root, {"native"});
    check(taken.mods.empty() && !taken.problems.empty(), "a mod may not be called \"native\"");
}

// A server's mod at a player: nothing it brought is a program; its module
// is the player's own, of the same mod installed by hand.
void servers_mods(const fs::path& root, const std::string& hash) {
    const auto load = [&](Run& run, const fs::path& installed, const bool as_download) {
        auto rules = policy(root, true, {hash});
        rules.installed = installed;
        if (!as_download) run.host.set_servers_mods(true);
        run.host.set_native(rules);
        auto catalog = mods::load_order(mods::server_mods(root, {"native_hello"}));
        for (auto& mod : catalog.mods) mod.from = "server";
        run.host.load(std::move(catalog.mods), run.seen);
    };
    for (const bool as_download : {false, true}) {
        const std::string what = as_download ? "a downloaded part" : "a servers' mods host";
        // Not installed by the player: a plain line that says what is needed.
        Run without(mods::Side::client);
        load(without, root / "nothing_here", as_download);
        const auto said = debug_of(without.host, "native_hello", "refused");
        check(contains(said, "hello") && contains(said, "native_hello") && debug_of(without.host, "native_hello", "loaded").empty(),
              what + ": the module is needed and not installed: " + said);
        const auto modules = without.host.native_modules();
        const auto* m = module_of(modules, "native_hello");
        check(m && m->state == State::missing, what + ": the list says it is missing");
        check(files_in(root / "shadow") == 0, what + ": the file the part itself carries is never loaded");
        // Installed by hand in the player's MODS_OPENRTS: that one loads.
        Run with(mods::Side::client);
        load(with, root / "MODS_OPENRTS", as_download);
        check(debug_of(with.host, "native_hello", "loaded") == "yes", what + ": the player's own copy of the module loads: " + debug_of(with.host, "native_hello", "refused"));
        check(fs::path(debug_of(with.host, "native_hello", "folder")) == root / "MODS_OPENRTS" / "native_hello" / "native" / "client", what + ": from the player's folder");
        with.tick();
        check(debug_of(with.host, "native_hello", "steps") == "1 Hello, frame!", what + ": it runs at the player (time.Frame): " + debug_of(with.host, "native_hello", "steps"));
    }
}

// The players' part of a mod carries no program; a part that does is refused whole.
void bundles(const fs::path& root, const std::string& dll) {
    check(mods::program_bytes(dll), "a DLL's bytes are a program's");
    check(mods::program_bytes(std::string("\x7f" "ELF") + std::string(60, '\0')), "an ELF's too");
    check(!mods::program_bytes("MZ") && !mods::program_bytes("return { MZ = 1 }") && !mods::program_bytes(""), "a text is not");
    auto catalog = mods::server_mods(root, {"native_hello"});
    check(catalog.mods.size() == 1, "the mod found");
    if (catalog.mods.empty()) return;
    check(!mods::executable_in(catalog.mods[0]).empty(), "the mod on disk has programs");
    std::string error;
    const auto bundle = mods::make_bundle(catalog.mods[0], root / "bundles", error);
    check(bundle.has_value(), "the players' part made: " + error);
    if (!bundle) return;
    check(!contains(bundle->bytes, "hello.win64.dll") && !contains(bundle->bytes, "tool.bin") && contains(bundle->bytes, "client/main.luau"),
          "the part holds the client's files, not the module and not the stray program");
    std::vector<std::string> problems;
    const auto part = mods::open_mod(root / "bundles" / "native_hello.zip", "native_hello", "server", problems);
    check(part.has_value() && mods::executable_in(*part).empty(), "the part as a player gets it has no program");
    // A part made by other hands with a program inside: told, to be refused whole.
    auto rogue = catalog.mods[0];
    rogue.from = "server";
    check(!mods::executable_in(rogue).empty(), "a part with a program is found out");
}

// A new build of the module: another file, to be confirmed again; then the
// mod's reload closes the old one and loads the new.
void reloads(const fs::path& root, const std::string& hash, const std::string& dll) {
    Run run(mods::Side::server);
    run.host.set_native(policy(root, true, {hash}));
    run.host.load(mods::load_order(mods::server_mods(root, {"reload_hello"})).mods, run.seen);
    run.tick();
    check(debug_of(run.host, "reload_hello", "loaded") == "yes" && files_in(root / "shadow") == 1, "reload: the first build runs");
    // The rebuilt file (the same program with bytes after its end): written
    // over the installed one while the old build runs.
    const auto installed = root / "MODS_OPENRTS" / "reload_hello" / "native" / "server" / "hello.win64.dll";
    const std::string rebuilt = dll + std::string(64, '\x01');
    write(installed, rebuilt);
    check(read(installed) == rebuilt, "reload: the installed file written over while the module runs");
    const auto new_hash = core::sha256_hex(rebuilt);
    check(run.host.changed_on_disk() == std::vector<std::string>{"reload_hello"}, "reload: the module's file changed: the mod is found changed");
    // Not confirmed yet: the old build runs on.
    auto result = run.host.reload("reload_hello");
    check(!result.ok, "reload: the new file is not confirmed: the reload does not go through: " + result.message);
    run.tick();
    check(debug_of(run.host, "reload_hello", "steps") == "2", "reload: the old build runs on: " + debug_of(run.host, "reload_hello", "steps"));
    {
        const auto modules = run.host.native_modules();
        const auto* m = module_of(modules, "reload_hello");
        check(m && m->hash == new_hash && m->state == State::unconfirmed, "reload: the list shows the new file waiting to be confirmed");
    }
    // Confirmed: the reload closes the old build and loads the new.
    run.host.set_native(policy(root, true, {hash, new_hash}));
    run.journal.clear();
    result = run.host.reload("reload_hello");
    check(result.ok, "reload: with the new file confirmed it goes through: " + result.message);
    const auto said = run.said();
    check(contains(said, "hello: closed after 2 steps"), "reload: the old build's close(): " + said);
    run.tick();
    check(debug_of(run.host, "reload_hello", "steps") == "1", "reload: the new build counts from its own start: " + debug_of(run.host, "reload_hello", "steps"));
    const auto modules = run.host.native_modules();
    const auto* m = module_of(modules, "reload_hello");
    check(m && m->hash == new_hash && m->state == State::loaded, "reload: the list shows the new build loaded");
    check(files_in(root / "shadow") == 1, "reload: the old build's copy removed, the new one's there: " + std::to_string(files_in(root / "shadow")));
    write(installed, dll);
}

// Native code is not interrupted: its time is seen after the call, and a
// call past the watchdog pauses the mod.
void time_measured(const fs::path& root, const std::string& hash) {
    mods::Limits limits;
    limits.hang = std::chrono::milliseconds(40);
    Run run(mods::Side::server, limits);
    run.host.set_native(policy(root, true, {hash}));
    run.host.load(mods::load_order(mods::server_mods(root, {"busy_hello"})).mods, run.seen);
    check(debug_of(run.host, "busy_hello", "loaded") == "yes", "time: the module loads: " + debug_of(run.host, "busy_hello", "refused"));
    const auto began = std::chrono::steady_clock::now();
    run.tick();
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count();
    const auto status = status_of(run.host, "busy_hello");
    check(ms >= 140.0, "time: the native call ran to its end (150 ms asked, the watchdog 40 ms): " + std::to_string(ms) + " ms");
    check(status.state == mods::ModState::paused, "time: the mod is paused after it: " + errors_of(status));
    check(debug_of(run.host, "busy_hello", "busy").empty(), "time: its Luau code after the call did not go on");
}

// The copies of games that ended are swept at the first load; a running
// game's folder is left (its copy may be written and not loaded yet).
void sweeps(const fs::path& root, const std::string& hash) {
    auto rules = policy(root, true, {hash});
    rules.shadow = root / "sweep";
    const auto ended = rules.shadow / "3999999996" / "old.dll"; // no such process
#ifdef _WIN32
    const auto running = rules.shadow / "4" / "theirs.dll"; // the System process: always there
#else
    const auto running = rules.shadow / "1" / "theirs.dll"; // init
#endif
    write(ended, "an ended game's copy");
    write(running, "a running game's copy");
    Run run(mods::Side::server);
    run.host.set_native(rules);
    run.host.load(mods::load_order(mods::server_mods(root, {"native_hello"})).mods, run.seen);
    check(debug_of(run.host, "native_hello", "loaded") == "yes", "sweep: the module loads");
    check(!fs::exists(ended.parent_path()), "sweep: an ended game's copies removed");
    check(fs::exists(running), "sweep: a running game's copies left");
}

// A mod with a module for the server's side only: the player's side of the
// same mod lists nothing (nothing is missing there until it is asked for).
void other_side_only(const fs::path& root, const std::string& hash) {
    Run run(mods::Side::client);
    run.host.set_native(policy(root, true, {hash}));
    run.host.load(mods::load_order(mods::server_mods(root, {"native_hello"})).mods, run.seen); // the folder's mod, on the player's side
    const auto listed = run.host.native_modules();
    check(listed.empty(), "a module shipped for the other side only is not listed as missing: " + std::to_string(listed.size()));
}

// The SDK's example as it is shipped: its mod folder with the built module in it.
void example_mod(const fs::path& root, const std::string& hash, const std::string& dll) {
    const auto shipped = fs::path(OPENRTS_SOURCE_DIR) / "sdk" / "native" / "examples" / "hello" / "mod";
    const auto installed = root / "example" / "MODS_OPENRTS" / "native_hello";
    std::error_code ec;
    fs::create_directories(installed.parent_path(), ec);
    fs::copy(shipped, installed, fs::copy_options::recursive, ec);
    check(!ec, "the example's mod copied: " + ec.message());
    write(installed / "native" / "server" / "hello.win64.dll", dll);
    Run run(mods::Side::server);
    run.host.set_native(policy(root, true, {hash}));
    auto catalog = mods::load_order(mods::server_mods(root / "example", {"native_hello"}));
    std::string problems;
    for (const auto& p : catalog.problems) problems += p + "\n";
    check(catalog.mods.size() == 1, "the example's manifest reads: " + problems);
    run.host.load(std::move(catalog.mods), run.seen);
    run.tick();
    run.tick();
    const auto status = status_of(run.host, "native_hello");
    check(status.state == mods::ModState::running && status.errors.empty(), "the example's mod runs: " + errors_of(status));
    check(debug_of(run.host, "native_hello", "counter") == "15" && debug_of(run.host, "native_hello", "doubled") == "42" &&
              debug_of(run.host, "native_hello", "steps") == "2",
          "the example's mod: its counter, its kept function, its steps: " + debug_of(run.host, "native_hello", "counter") + " " +
              debug_of(run.host, "native_hello", "doubled") + " " + debug_of(run.host, "native_hello", "steps"));
    check(contains(run.said(), "Hello, openRTS!") && contains(run.said(), "2 + 3 + 4 = 9"), "the example's lines in the journal: " + run.said());
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::cerr << "usage: openrts_native_module_test <hello.win64.dll>\n";
        return 2;
    }
    const std::string dll = read(fs::path(argv[1]));
    if (dll.empty()) {
        std::cerr << "FAILED: the example module is not built: " << argv[1] << '\n';
        return 1;
    }
    const std::string hash = core::sha256_hex(dll);
#ifdef _WIN32
    // The system's error windows as a game started by a double click has
    // them (ctest and a console may turn them off for their children): the
    // loader itself must keep them away.
    SetErrorMode(0);
#endif
    const auto root = tests::test_temp_folder("openrts-native-module-test");
    std::error_code ec;
    fs::remove_all(root, ec);
    const auto mods_folder = root / "MODS_OPENRTS";
    const std::string native = "permissions: [\"native\"], native: [\"hello\"]";
    // The example's mod, with this test's Luau; a stray program beside the client's files.
    write(mods_folder / "native_hello" / "mod.json5", manifest("native_hello", native));
    write(mods_folder / "native_hello" / "server" / "main.luau", user);
    write(mods_folder / "native_hello" / "client" / "main.luau", user);
    write(mods_folder / "native_hello" / "client" / "tool.bin", dll);
    write(mods_folder / "native_hello" / "native" / "server" / "hello.win64.dll", dll);
    write(mods_folder / "native_hello" / "native" / "client" / "hello.win64.dll", dll);
    // The same with a call that works past the watchdog.
    write(mods_folder / "busy_hello" / "mod.json5", manifest("busy_hello", native));
    write(mods_folder / "busy_hello" / "server" / "main.luau", std::string("BUSY = 0.15\n") + user);
    write(mods_folder / "busy_hello" / "native" / "server" / "hello.win64.dll", dll);
    write(mods_folder / "reload_hello" / "mod.json5", manifest("reload_hello", native));
    write(mods_folder / "reload_hello" / "server" / "main.luau", strict_user);
    write(mods_folder / "reload_hello" / "native" / "server" / "hello.win64.dll", dll);
    // Mods that may not load it.
    write(mods_folder / "no_right" / "mod.json5", manifest("no_right", "native: [\"hello\"]"));
    write(mods_folder / "no_right" / "server" / "main.luau", user);
    write(mods_folder / "no_right" / "native" / "server" / "hello.win64.dll", dll);
    write(mods_folder / "not_named" / "mod.json5", manifest("not_named", "permissions: [\"native\"]"));
    write(mods_folder / "not_named" / "server" / "main.luau", user);
    write(mods_folder / "not_named" / "native" / "server" / "hello.win64.dll", dll);
    write(mods_folder / "not_a_dll" / "mod.json5", manifest("not_a_dll", native));
    write(mods_folder / "not_a_dll" / "server" / "main.luau", user);
    write(mods_folder / "not_a_dll" / "native" / "server" / "hello.win64.dll", "not a program");
    write(mods_folder / "no_file" / "mod.json5", manifest("no_file", native));
    write(mods_folder / "no_file" / "server" / "main.luau", user);
    write(mods_folder / "native" / "mod.json5", manifest("native"));
    write(mods_folder / "native" / "server" / "main.luau", "");

    loads_and_runs(root, hash);
    closes(root, hash);
    rules(root, hash);
    servers_mods(root, hash);
    bundles(root, dll);
    reloads(root, hash, dll);
    time_measured(root, hash);
    example_mod(root, hash, dll);
    sweeps(root, hash);
    other_side_only(root / "example", hash);

    fs::remove_all(root, ec);
    if (failures == 0) std::cout << "native module: all checks passed\n";
    return failures == 0 ? 0 : 1;
}
