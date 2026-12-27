// Script mods, stage 1 (docs/mods-api.md, "the base"), headless: manifests,
// where mods are found and their load order, the host of each side (require,
// MOD, util, time, events, commands and their refusals, Vector and Location,
// JSON5, handles by the reflection), the sandbox and its limits, and the
// SDK's examples (the stage-1 one run, the others' manifests and scripts
// checked). `--bench` measures the choices of stage 1 (the Vector's form,
// the handles' __index).

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <iostream>
#include <map>
#include <string>
#include <thread>
#include <vector>

#include <lua.h>
#include <lualib.h>

#include <openrts/core/json5.hpp>
#include <openrts/core/zip_archive.hpp>
#include <openrts/mods/catalog.hpp>
#include <openrts/mods/host.hpp>
#include <openrts/mods/manifest.hpp>
#include <openrts/mods/objects.hpp>
#include <openrts/mods/view.hpp>
#include <openrts/mods/world_data.hpp>
#include <openrts/scene/components.hpp>
#include <openrts/scene/scene.hpp>
#include <openrts/scene/scene_file.hpp>
#include <openrts/script/luau.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/formats/rolling_stock.hpp>
#include <openrts/core/hash.hpp>
#include <openrts/mods/shaders.hpp>
#include <openrts/simulation/car_data.hpp>
#include <openrts/simulation/state_text.hpp>
#include <openrts/simulation/stock_rules.hpp>
#include <openrts/trainplugin/native_plugin.hpp>
#include <openrts/trainplugin/script_plugin.hpp>
#include <openrts/ui/text.hpp>

#include "test_temp.hpp"

namespace fs = std::filesystem;
using namespace openrts;

namespace {

int failures = 0;

void check(const bool condition, const std::string& what) {
    if (!condition) {
        std::cerr << "FAIL: " << what << '\n';
        ++failures;
    }
}

void write(const fs::path& file, const std::string_view text) {
    fs::create_directories(file.parent_path());
    std::ofstream out(file, std::ios::binary);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
}

bool contains(const std::string& text, const std::string_view part) {
    return text.find(part) != std::string::npos;
}

// The world the mods' commands change in the tests: the clock and the pause.
struct TestWorld final : mods::World {
    double time_of_day = 12.0 * 3600.0;
    double speed = 1.0;
    bool paused = false;
    std::vector<std::string> applied;

    mods::Outcome apply(const mods::Command& command) override {
        applied.push_back(command.mod + " " + command.kind);
        const auto& argument = command.arguments.front();
        if (command.kind == "time.set_time_of_day") time_of_day = std::get<double>(argument);
        else if (command.kind == "time.set_speed") speed = std::get<double>(argument);
        else if (command.kind == "time.set_paused") paused = std::get<bool>(argument);
        else return {.ok = false, .refusal = mods::Refusal::rule, .reason = "unknown"};
        return {};
    }
};

// One server tick as ServerSession runs it: the slot, phase 1's commands, the step.
struct Ticker {
    mods::ModHost& host;
    TestWorld& world;
    mods::Snapshot seen{};

    void tick(const double dt) {
        seen.tick += 1;
        seen.time_of_day = world.time_of_day;
        seen.paused = world.paused;
        seen.speed = world.speed;
        const double step = world.paused ? 0.0 : dt * world.speed;
        host.slot(seen, step);
        host.apply(1, world);
        seen.now += step;
        world.time_of_day = std::fmod(world.time_of_day + step, 86400.0);
    }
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

const mods::ModStatus* status_of(const std::vector<mods::ModStatus>& all, const std::string& id) {
    for (const auto& s : all) {
        if (s.id == id) return &s;
    }
    return nullptr;
}

std::string errors_of(const mods::ModStatus& s) {
    std::string out;
    for (const auto& e : s.errors) out += e.text + "\n";
    return out;
}

// --- manifests ------------------------------------------------------------------

void test_manifest() {
    std::string error;
    const auto m = mods::parse_manifest(R"(// a comment
{
  id: "station_auto",
  name: "Автоматика",
  version: "1.2.0",
  api: "1.0",
  dependencies: { base_lib: "1.1" },
  permissions: ["track", "players"],
  settings: {
    freight_track: { default: "", label: "Путь" },
    distance: { default: 2500, label: "Дистанция", min: 500, max: 10000 },
  },
})",
                                        error);
    check(m.has_value(), "a manifest reads: " + error);
    if (m) {
        check(m->id == "station_auto" && m->version == "1.2.0" && m->api_major == 1 && m->api_minor == 0, "its id, version, api");
        check(m->has(mods::Permission::track) && m->has(mods::Permission::players) && !m->has(mods::Permission::time), "its permissions");
        check(m->depends_on("base_lib") && !m->depends_on("other"), "its dependencies");
        check(m->settings.size() == 2 && m->settings[1].name == "distance" && m->settings[1].value.number == 2500.0, "its settings");
        check(mods::api_mismatch(*m).empty(), "API 1.0 runs");
    }
    const auto api_number = mods::parse_manifest(R"({ id: "a", name: "A", version: "1", api: 1 })", error);
    check(api_number && api_number->api == "1.0", "api: 1 is 1.0");
    for (const auto* bad : {R"({ id: "Bad-Id", name: "A", version: "1", api: "1.0" })", R"({ id: "a", name: "A", version: "one", api: "1.0" })",
                            R"({ id: "a", name: "A", version: "1", api: "1.0", permissions: ["everything"] })",
                            R"({ id: "a", name: "A", version: "1" })", R"({ id: "a", name: "A", version: "1", api: "1.0",
                                settings: { n: { default: 20, label: "N", max: 10 } } })",
                            R"([1, 2])"}) {
        error.clear();
        check(!mods::parse_manifest(bad, error) && !error.empty(), std::string("a wrong manifest refused: ") + bad);
    }
    const auto newer = mods::parse_manifest(R"({ id: "a", name: "A", version: "1", api: "1.9" })", error);
    check(newer && !mods::api_mismatch(*newer).empty(), "a newer minor API is told");
    const auto major = mods::parse_manifest(R"({ id: "a", name: "A", version: "1", api: "2.0" })", error);
    check(major && !mods::api_mismatch(*major).empty(), "another major API is told");
    check(mods::compare_versions("1.10", "1.9") > 0 && mods::compare_versions("1.0", "1") == 0 && mods::compare_versions("0.9.1", "1") < 0,
          "versions compare by numbers");
    check(mods::pascal_case("half_angle") == "HalfAngle" && mods::snake_case("HalfAngle") == "half_angle" && mods::snake_case("TcMax") == "tc_max",
          "names: snake_case and PascalCase");
}

// --- where mods are found, their order --------------------------------------------

std::string manifest(const std::string& id, const std::string& extra = {}) {
    return "{ id: \"" + id + "\", name: \"" + id + "\", version: \"1.0.0\", api: \"1.0\"" + (extra.empty() ? "" : ", " + extra) + " }";
}

void test_catalog(const fs::path& root) {
    const auto mods_folder = root / "MODS_OPENRTS";
    write(mods_folder / "alpha" / "mod.json5", manifest("alpha", "dependencies: { beta: \"1.0\" }"));
    write(mods_folder / "beta" / "mod.json5", manifest("beta"));
    write(mods_folder / "wrong_id" / "mod.json5", manifest("other"));
    write(mods_folder / "plain" / "TRAINS" / "readme.txt", "a plain mod, no scripts");
    {
        core::ZipWriter zip(mods_folder / "zipped.zip");
        (void)zip.add("mod.json5", manifest("zipped"), {});
        (void)zip.add("server/main.luau", "print('zipped')\n", {});
        check(zip.finish(), "a zipped mod written");
    }
    core::InstallationConfig config;
    config.mods = {"alpha", "beta", "wrong_id", "plain", "zipped.zip"}; // as [Mods] names them
    const auto player = mods::player_mods(root, config);
    std::vector<std::string> ids;
    for (const auto& m : player.mods) ids.push_back(m.manifest.id);
    check(ids == std::vector<std::string>{"alpha", "beta", "zipped"}, "the player's script mods: [Mods] with a mod.json5");
    check(player.problems.size() == 1 && contains(player.problems.front(), "wrong_id"), "an id not the folder's name is told");
    const auto zipped = std::find_if(player.mods.begin(), player.mods.end(), [](const auto& m) { return m.manifest.id == "zipped"; });
    check(zipped != player.mods.end() && zipped->archive && zipped->files->exists(*core::VirtualPath::parse("server/main.luau")),
          "a zipped mod's files");
    const auto ordered = mods::load_order(player);
    ids.clear();
    for (const auto& m : ordered.mods) ids.push_back(m.manifest.id);
    check(ids == std::vector<std::string>{"beta", "alpha", "zipped"}, "a dependency first");

    // The start menu's list: everything there, on or not.
    write(root / "openrts.ini", "[Mods]\n1 = zipped.zip\n2 = gone\n3 = alpha\n4 = PLAIN\n");
    const auto installed = mods::installed_mods(root);
    std::vector<std::string> shown;
    for (const auto& m : installed) shown.push_back(m.file + (m.on ? "+" : "") + (m.there ? "" : "?") + (m.script ? "s" : "") + (m.problem.empty() ? "" : "!"));
    std::string all;
    for (const auto& m : shown) all += " " + m;
    check(shown == std::vector<std::string>{"zipped.zip+s", "gone+?", "alpha+s", "PLAIN+", "betas", "wrong_ids!"}, "the installed mods: on, in order; the rest by name:" + all);
    check(installed.size() == 6 && installed[0].name == "zipped" && installed[0].version == "1.0.0", "a zipped mod's name and version");

    const auto server = mods::server_mods(root, {"zipped", "alpha", "nowhere", "Bad Id"});
    check(server.mods.size() == 2 && server.problems.size() == 2, "the server's list: found and not found");
    const auto missing = mods::load_order(server);
    check(missing.mods.size() == 1 && missing.mods.front().manifest.id == "zipped", "a mod whose dependency is missing is left out");

    write(mods_folder / "c1" / "mod.json5", manifest("c1", "dependencies: { c2: \"1\" }"));
    write(mods_folder / "c2" / "mod.json5", manifest("c2", "dependencies: { c1: \"1\" }"));
    write(mods_folder / "c3" / "mod.json5", manifest("c3", "dependencies: { c1: \"1\" }"));
    write(mods_folder / "old" / "mod.json5", manifest("old", "dependencies: { beta: \"2.0\" }"));
    write(mods_folder / "future" / "mod.json5", "{ id: \"future\", name: \"F\", version: \"1\", api: \"2.0\" }");
    const auto tangled = mods::load_order(mods::server_mods(root, {"c1", "c2", "c3", "beta", "old", "future", "beta"}));
    ids.clear();
    for (const auto& m : tangled.mods) ids.push_back(m.manifest.id);
    check(ids == std::vector<std::string>{"beta"}, "a cycle, its dependent, a too old dependency, another API left out");
    std::string told;
    for (const auto& p : tangled.problems) told += p + "\n";
    check(contains(told, "c1") && contains(told, "c3") && contains(told, "old") && contains(told, "future"), "each one told:\n" + told);
}

// --- the host -----------------------------------------------------------------------

constexpr const char* basics_shared = R"luau(
local util = require("@openrts/util")
local world = require("@openrts/world")
local lib = require("./lib")
assert(lib.Twice(2) == 4)
assert(require("./lib") == lib, "require gives the same module")
assert(require("./lib.luau") == lib, "with its extension too")
assert(MOD.Id == "basics" and MOD.Version == "1.2.0" and MOD.Api == "1.0" and MOD.Name == "Basics")
assert(MOD.Settings.Greeting == "hi" and MOD.Settings.Count == 3)
assert(SERVER ~= CLIENT)
assert(MOD.Side == (if SERVER then "server" else "client"))
local ok, err = pcall(function() MOD.Id = "x" end)
assert(not ok, "MOD is read only")
ok = pcall(function() MOD.Settings.Count = 4 end)
assert(not ok, "MOD.Settings is read only")

-- Vector
local a = Vector.new(1, 2, 3)
local b = Vector.new(4, 6, 3)
assert(a.X == 1 and a.Y == 2 and a.Z == 3)
assert((b - a):Length() == 5)
assert(a:Distance(b) == 5 and a:DistanceXYZ(4, 6, 3) == 5)
assert(a + b == Vector.new(5, 8, 6))
assert(a * 2 == Vector.new(2, 4, 6) and 2 * a == a * 2 and -a == Vector.new(-1, -2, -3))
local x, y, z = a:Unpack()
assert(x == 1 and y == 2 and z == 3)
assert(a:Offset(1, 1, 1) == Vector.new(2, 3, 4))
local far = Vector.new(4000000.25, 10, -3000000.5)
local near = far:Offset(1.5, 0, -2)
local here = near:ToLocal(far)
assert(typeof(here) == "vector" and here.x == 1.5 and here.z == -2)
assert(far:Add(here) == near, "a double position back from a float offset")
assert(typeof(a) == "Vector" and tostring(a) == "Vector(1, 2, 3)", tostring(a))
ok = pcall(function() a.X = 5 end)
assert(not ok, "a Vector cannot be changed")
ok = pcall(Vector.new, 0 / 0, 1, 2)
assert(not ok, "NaN refused")
assert(Vector.Zero == Vector.new(0, 0, 0))

-- Location
local p = Vector.new(2048 * 3 + 100, 5, -2048 * 2 - 10)
local at = world.ToLocation(p)
assert(at.TileX == 3 and at.TileZ == -2 and at.X == 100 and at.Y == 5 and at.Z == -10, tostring(at))
assert(world.FromLocation(at) == p)
assert(Location.new(3, -2, 100, 5, -10) == at)
ok = pcall(Location.new, 1.5, 0, 0, 0, 0)
assert(not ok, "a tile is a whole number")

-- JSON5
local text = util.Json5.Encode({ b = 1, a = { 1, 2, "x" }, c = true, v = Vector.new(1, 2, 3) })
assert(text == '{a:[1,2,"x"],b:1,c:true,v:{X:1,Y:2,Z:3}}', text)
local json = util.Json5.Encode({ a = 1 }, { Json = true, Indent = true })
assert(json == '{\n  "a": 1\n}', json)
local back = util.Json5.Decode("{ a: [1, 2, 'x'], b: { c: null }, // a comment\n }")
assert(back.a[3] == "x" and back.b.c == nil)
ok = pcall(util.Json5.Encode, { f = print })
assert(not ok, "a function is not written")
local loop = {}
loop.self = loop
ok, err = pcall(util.Json5.Encode, loop)
assert(not ok, "a cycle is not written")
ok = pcall(util.Json5.Decode, "{ a: }")
assert(not ok, "wrong JSON5 is an error")

-- units
assert(math.abs(util.Units.KmhToMs(36) - 10) < 1e-12 and math.abs(util.Units.MsToKmh(10) - 36) < 1e-12)
assert(math.abs(util.Units.AtmToMPa(5) - 0.4903325) < 1e-12 and math.abs(util.Units.MPaToAtm(0.0980665) - 1) < 1e-12)
assert(util.ApiVersion == "1.0")

-- texts: the player's language over Russian, then the key
assert(tr("hello") == "Привет", tr("hello"))
assert(trf("count", 3, "x") == "Счёт: 3 x", trf("count", 3, "x"))
assert(tr("missing.key") == "missing.key")

-- what later stages bring (stage 3's ui is built)
assert(require("@openrts/ui") ~= nil)
assert(require("@openrts/trains") ~= nil)
ok = pcall(require, "@openrts/nothing")
assert(not ok)
-- stage 4's world objects are there
assert(type(world.Find) == "function" and world.Find(12345) == nil)
ok = pcall(require, "lib")
assert(not ok, "a bare path is an error")
ok = pcall(require, "../../outside")
assert(not ok, "no path above the mod")
ok = pcall(require, "@other_mod/x")
assert(not ok, "only dependencies")

-- the sandbox
ok = pcall(function() string.foo = 1 end)
assert(not ok, "the libraries are frozen")
assert(io == nil and loadstring == nil and os.execute == nil and dofile == nil)

-- the described types
local components = require("@openrts/components")
local light = components.Describe("Light")
assert(light and light.Name == "Light")
local found = false
for _, field in light.Fields do
    if field.Name == "HalfAngle" then found = field.Max == 90 and field.Kind == "real" end
end
assert(found, "Light.HalfAngle described")
assert(table.find(components.Types(), "Light") ~= nil)
assert(components.Describe("Nothing") == nil)

shared_value = 42 -- a file's own global
print("basics: shared ok")
)luau";

constexpr const char* basics_server = R"luau(
local util = require("@openrts/util")
local time = require("@openrts/time")
assert(shared_value == nil, "each file its own globals")
local steps, fired, every, once = 0, 0, 0, 0
time.Step:Connect(function(dt)
    steps += 1
end)
util.After(1.5, function() fired += 1 end)
local repeating = util.Every(1, function() every += 1 end)
assert(repeating.Active)
time.Step:Once(function() once += 1 end)
time.Step:Connect(function() error("handler boom") end)
local ok, err = pcall(time.SetSpeed, 2)
assert(not ok, "no permission time")
ok = pcall(function() time.Frame:Connect(function() end) end)
assert(not ok, "time.Frame is the players'")
ok = pcall(util.After, -1, function() end)
assert(not ok, "a negative time")
ok = pcall(util.After, 0 / 0, function() end)
assert(not ok, "NaN")
local cancelled = util.After(0.1, function() fired += 100 end)
cancelled:Cancel()
assert(not cancelled.Active)
local temporary = time.Step:Connect(function() steps += 1000 end)
temporary:Disconnect()
assert(not temporary.Connected)
MOD.SettingsChanged:Connect(function(name)
    util.Debug("setting", name .. "=" .. tostring(MOD.Settings[name]))
end)
MOD.Unloading:Connect(function() print("basics: unloading") end)
time.Step:Connect(function()
    util.Debug("state", util.Json5.Encode({ steps = steps, fired = fired, every = every, once = once, now = time.Now() }))
end)
)luau";

constexpr const char* basics_client = R"luau(
local util = require("@openrts/util")
local time = require("@openrts/time")
local frames = 0
time.Frame:Connect(function(dt)
    frames += 1
    util.Debug("frames", frames)
end)
local ok = pcall(function() time.Step:Connect(function() end) end)
assert(not ok, "time.Step is the server's")
ok = pcall(time.SetSpeed, 2)
assert(not ok, "a client sets no time")
ok = pcall(require, "../server/main")
assert(not ok, "the server's files are not the client's")
)luau";

constexpr const char* clockwork_server = R"luau(
local time = require("@openrts/time")
local util = require("@openrts/util")
local results = {}
local first = time.SetSpeed(5)
local second = time.SetSpeed(10)
assert(first.Status == "refused" and first.Refusal == "conflict", "the later command replaces the earlier")
second.Finished:Connect(function(ok) results.speed = ok end)
local day = time.SetTimeOfDay(8 * 3600)
assert(day.Status == "queued")
day.Finished:Connect(function(ok) results.day = ok end)
local ok = pcall(function() day.Status = "done" end)
assert(not ok, "a command is read only")
ok = pcall(time.SetSpeed, 0.5)
assert(not ok, "a speed below 1")
time.PauseChanged:Connect(function(paused)
    results.paused = paused
    if paused then time.SetPaused(false) end
end)
local n = 0
time.Step:Connect(function()
    n += 1
    if n == 2 then
        local c = time.SetSpeed(20)
        c.Finished:Connect(function(done, reason, refusal) results.conflict = refusal end)
    elseif n == 3 then
        time.SetPaused(true)
    elseif n == 4 then
        local limited = 0
        for i = 1, 300 do
            local c = time.SetTimeOfDay(i)
            if c.Status == "refused" and c.Refusal == "limit" then limited += 1 end
        end
        results.limited = limited
    end
    util.Debug("results", util.Json5.Encode(results))
end)
)luau";

constexpr const char* runaway_server = R"luau(
local time = require("@openrts/time")
local util = require("@openrts/util")
local n = 0
time.Step:Connect(function()
    n += 1
    if n == 2 then while true do end end
    if n == 3 then
        pcall(function() while true do end end)
        while true do end -- the deadline stays: caught once, it stops the call still
    end
end)
time.Step:Connect(function() util.Debug("alive", n) end)
)luau";

constexpr const char* hog_server = R"luau(
local time = require("@openrts/time")
local kept = {}
time.Step:Connect(function()
    for i = 1, 1000 do table.insert(kept, buffer.create(1048576)) end
end)
)luau";

constexpr const char* objects_server = R"luau(
local objects = require("@openrts/test_objects")
local util = require("@openrts/util")
local time = require("@openrts/time")
local h = objects.Get(7)
assert(h == objects.Get(7), "one handle per object")
assert(h.Id == 7 and typeof(h) == "Object")
assert(h.Range == 10 and h.Kind == "cone" and h.HalfAngle == 30)
local ok, err = pcall(function() h.Range = -1 end)
assert(not ok and string.find(err, "Light.Range"), err)
ok = pcall(function() h.Kind = "square" end)
assert(not ok, "a choice not among them")
ok = pcall(function() h.Range = "far" end)
assert(not ok, "a text for a number")
ok = pcall(function() h.Id = 3 end)
assert(not ok, "the id is not written")
h.Range = 25
assert(h.Range == 10, "a command: applied in phase 1")
h.Note = "mine"
assert(h.Note == "mine" and h:GetTable().Note == "mine", "the mod's own table")
local seen = {}
seen[h] = true
assert(seen[objects.Get(7)], "a handle as a key")
local n = 0
time.Step:Connect(function()
    n += 1
    if n == 2 then util.Debug("range", h.Range) end
    util.Debug("valid", IsValid(h))
    local read = pcall(function() return h.Range end)
    util.Debug("gone", if read then "read" else "error")
end)
)luau";

// The test's objects: lights by id, the handles' kind over them.
struct Objects {
    std::map<std::uint64_t, scene::Light> lights;
    const reflect::TypeInfo* light_type = nullptr;
    mods::ModHost* host = nullptr;
    int kind = -1;
};

int objects_get(lua_State* l) {
    auto* objects = static_cast<Objects*>(lua_tolightuserdata(l, lua_upvalueindex(1)));
    objects->host->push_handle(l, objects->kind, static_cast<std::uint64_t>(luaL_checknumber(l, 1)));
    return 1;
}

void add_objects(mods::ModHost& host, Objects& objects) {
    objects.host = &host;
    mods::HandleKind kind;
    kind.name = "Object";
    kind.find = [&objects](const std::uint64_t id) -> void* {
        const auto it = objects.lights.find(id);
        return it == objects.lights.end() ? nullptr : &it->second;
    };
    kind.type = [&objects](std::uint64_t) { return objects.light_type; };
    objects.kind = host.add_handle_kind(std::move(kind));
    host.add_module("test_objects", [&objects](lua_State* l) {
        lua_createtable(l, 0, 1);
        lua_pushlightuserdata(l, &objects);
        lua_pushcclosure(l, objects_get, "Get", 1);
        lua_setfield(l, -2, "Get");
    });
}

void make_host_mods(const fs::path& root) {
    const auto folder = root / "MODS_OPENRTS";
    write(folder / "basics" / "mod.json5", R"({
  id: "basics", name: "Basics", version: "1.2.0", api: "1.0",
  settings: {
    greeting: { default: "hi", label: "Greeting" },
    count: { default: 3, label: "Count", min: 1, max: 10 },
  },
})");
    write(folder / "basics" / "shared" / "lib.luau", "local M = {}\nfunction M.Twice(x) return x * 2 end\nreturn M\n");
    write(folder / "basics" / "shared" / "main.luau", basics_shared);
    write(folder / "basics" / "server" / "main.luau", basics_server);
    write(folder / "basics" / "client" / "main.luau", basics_client);
    write(folder / "basics" / "locale" / "ru.json5", R"({ hello: "Привет", count: "Счёт: {1} {2}" })");
    write(folder / "basics" / "locale" / "en.json5", R"({ hello: "Hello" })");
    write(folder / "clockwork" / "mod.json5", manifest("clockwork", "permissions: [\"time\"]"));
    write(folder / "clockwork" / "server" / "main.luau", clockwork_server);
    write(folder / "runaway" / "mod.json5", manifest("runaway"));
    write(folder / "runaway" / "server" / "main.luau", runaway_server);
    write(folder / "hog" / "mod.json5", manifest("hog"));
    write(folder / "hog" / "server" / "main.luau", hog_server);
    write(folder / "stuck" / "mod.json5", manifest("stuck"));
    write(folder / "stuck" / "server" / "main.luau", "while true do end\n");
    write(folder / "after_stuck" / "mod.json5", manifest("after_stuck", "dependencies: { stuck: \"1\" }"));
    write(folder / "after_stuck" / "server" / "main.luau", "print('after_stuck ran')\n");
    write(folder / "broken" / "mod.json5", manifest("broken"));
    write(folder / "broken" / "server" / "main.luau", "local x = = 1\n");
    write(folder / "objects" / "mod.json5", manifest("objects", "permissions: [\"world\"]"));
    write(folder / "objects" / "server" / "main.luau", objects_server);
    write(folder / "uses_basics" / "mod.json5", manifest("uses_basics", "dependencies: { basics: \"1.2\" }"));
    write(folder / "uses_basics" / "server" / "main.luau",
          "local lib = require('@basics/shared/lib')\nassert(lib.Twice(5) == 10)\nprint('uses_basics: ok')\n");
    write(folder / "cycle" / "mod.json5", manifest("cycle"));
    write(folder / "cycle" / "shared" / "a.luau", "return require('./b')\n");
    write(folder / "cycle" / "shared" / "b.luau", "return require('./a')\n");
    write(folder / "cycle" / "server" / "main.luau",
          "local ok, err = pcall(require, '../shared/a')\nassert(not ok and string.find(err, 'a.luau'), err)\nprint('cycle: told')\n");
}

void test_server_host(const fs::path& root) {
    make_host_mods(root);
    std::vector<std::string> journal;
    mods::Limits limits;
    limits.call_ops = 2'000'000;
    limits.main_file_ops = 8'000'000;
    limits.memory = 24u << 20;
    mods::ModHost host(mods::Side::server, limits);
    host.set_log([&journal](mods::LogLevel, const std::string& line) { journal.push_back(line); });
    Objects objects;
    scene::Registry registry;
    scene::register_scene_components(registry);
    objects.light_type = registry.find("Light");
    objects.lights[7].range = 10.0f;
    objects.lights[7].half_angle = 30.0f;
    add_objects(host, objects);

    auto catalog = mods::load_order(
        mods::server_mods(root, {"basics", "runaway", "hog", "stuck", "after_stuck", "broken", "objects", "uses_basics", "cycle"}));
    check(catalog.problems.empty(), "the test mods found");
    TestWorld world;
    Ticker ticker{host, world};
    ticker.seen.time_of_day = world.time_of_day;
    host.load(std::move(catalog.mods), ticker.seen);
    std::string all;
    for (const auto& line : journal) all += line + "\n";
    auto status = host.status();
    const auto state = [&status](const std::string& id) {
        const auto* s = status_of(status, id);
        return s ? s->state : mods::ModState::failed;
    };
    for (const auto* id : {"basics", "runaway", "hog", "objects", "uses_basics", "cycle"}) {
        const auto* s = status_of(status, id);
        check(s && s->state == mods::ModState::running && s->errors.empty(),
              std::string("mod ") + id + " loads: " + (s ? errors_of(*s) : "missing") + all);
    }
    check(state("stuck") == mods::ModState::failed, "a main file past its time: not loaded");
    check(state("after_stuck") == mods::ModState::failed, "a mod depending on one not loaded: not loaded");
    check(state("broken") == mods::ModState::failed && contains(status_of(status, "broken")->why, "main.luau"), "a syntax error: not loaded, the file named");
    check(contains(all, "basics: shared ok") && contains(all, "uses_basics: ok") && contains(all, "cycle: told"), "the main files ran:\n" + all);
    check(!contains(all, "after_stuck ran"), "after_stuck did not run");

    // Ticks of 0.5 s.
    for (int i = 0; i < 5; ++i) ticker.tick(0.5);
    const auto basics = core::json5::parse(debug_of(host, "basics", "state"));
    check(basics.ok(), "basics' state: " + debug_of(host, "basics", "state"));
    if (basics.ok()) {
        const auto number = [&basics](const char* name) {
            const auto* v = basics.value->find(name);
            return v ? v->number : -1.0;
        };
        check(number("steps") == 5.0 && number("once") == 1.0, "time.Step each tick, Once once: " + debug_of(host, "basics", "state"));
        check(number("fired") == 1.0 && number("every") == 2.0, "util.After at 1.5 s, util.Every each 1 s: " + debug_of(host, "basics", "state"));
        check(number("now") == 2.0, "time.Now in game seconds");
    }
    status = host.status();
    const auto* b = status_of(status, "basics");
    check(b && b->errors.size() == 1 && b->errors.front().count == 5 && contains(b->errors.front().text, "handler boom"),
          "a handler's error written once, counted, the others called");
    check(b && contains(b->errors.front().text, "server/main.luau"), "the error names its file");

    // The clock's commands, in a host of their own.
    {
        mods::ModHost clock(mods::Side::server);
        std::vector<std::string> lines;
        clock.set_log([&lines](mods::LogLevel, const std::string& line) { lines.push_back(line); });
        auto one = mods::load_order(mods::server_mods(root, {"clockwork"}));
        TestWorld w;
        Ticker t{clock, w};
        clock.load(std::move(one.mods), t.seen);
        t.tick(0.5);
        check(w.speed == 10.0 && w.time_of_day >= 8.0 * 3600.0 && w.time_of_day < 8.0 * 3600.0 + 10.0,
              "the commands of the main file applied in the first tick, the later one of two");
        // n == 2: speed 20; n == 3: paused, resumed in PauseChanged; n == 4: 300 commands.
        for (int i = 0; i < 5; ++i) t.tick(0.5);
        const auto results = core::json5::parse(debug_of(clock, "clockwork", "results"));
        check(results.ok(), "clockwork's results");
        if (results.ok()) {
            const auto* speed = results.value->find("speed");
            const auto* day = results.value->find("day");
            check(speed && speed->boolean && day && day->boolean, "Finished(true) the slot after: " + debug_of(clock, "clockwork", "results"));
            const auto* paused = results.value->find("paused");
            check(paused && paused->is_boolean() && !paused->boolean, "PauseChanged: paused, then resumed by the mod");
            const auto* limited = results.value->find("limited");
            check(limited && limited->number == 300.0 - 256.0, "over 256 commands a tick: refused, limit");
        }
        check(w.speed == 20.0 && !w.paused, "the speed set, the pause undone");
        check(std::abs(w.time_of_day - 256.0) < 30.0, "the last of the commands that were not over the limit applied");
        const auto s = clock.status();
        check(!s.empty() && s.front().errors.empty(), "clockwork ran: " + (s.empty() ? std::string() : errors_of(s.front())));
    }
    // A conflict with a person: the console set the speed in the tick the mod asked for another.
    {
        mods::ModHost other(mods::Side::server);
        std::vector<std::string> lines;
        other.set_log([&lines](mods::LogLevel, const std::string& line) { lines.push_back(line); });
        auto one = mods::load_order(mods::server_mods(root, {"clockwork"}));
        TestWorld w;
        Ticker t{other, w};
        other.load(std::move(one.mods), t.seen);
        t.tick(0.5);
        w.speed = 3.0;
        other.changed_by("time.speed", "the console", 3.0);
        t.tick(0.5);
        t.tick(0.5);
        const auto r = core::json5::parse(debug_of(other, "clockwork", "results"));
        const auto* conflict = r.ok() ? r.value->find("conflict") : nullptr;
        check(conflict && conflict->string == "conflict" && w.speed == 3.0, "a person's change wins over a mod's command: " + debug_of(other, "clockwork", "results"));
    }

    // The limits: a call past its time stopped and its mod paused at once
    // (2026-12-18: run again it would hold every tick up as long), its next
    // handler not called; the misbehaving mods' own test goes further.
    check(debug_of(host, "runaway", "alive") == "1", "runaway's next handler not called once it is paused: " + debug_of(host, "runaway", "alive"));
    const auto* r = status_of(status, "runaway");
    check(r && r->error_count == 1 && r->state == mods::ModState::paused, "a call stopped, the mod paused: " + (r ? errors_of(*r) + r->why : ""));
    const auto* hog = status_of(status, "hog");
    check(hog && hog->error_count >= 1 && hog->memory <= limits.memory + (1u << 20), "a mod over its memory stopped: " + (hog ? errors_of(*hog) : ""));

    // Handles.
    check(debug_of(host, "objects", "range") == "25", "a field written by a command, applied in phase 1: " + debug_of(host, "objects", "range"));
    check(objects.lights[7].range == 25.0f, "the object changed");
    objects.lights.erase(7);
    host.forget(objects.kind, 7);
    status = host.status();
    const auto* o = status_of(status, "objects");
    check(o && o->errors.empty(), "objects ran: " + (o ? errors_of(*o) : ""));

    // A setting changed: MOD.Settings at once, SettingsChanged at the next slot.
    core::json5::Value five;
    five.kind = core::json5::Kind::number;
    five.number = 5.0;
    check(host.set_setting("basics", "count", five), "a setting set");
    ticker.tick(0.5);
    check(debug_of(host, "basics", "setting") == "Count=5", "MOD.SettingsChanged: " + debug_of(host, "basics", "setting"));

    // The world paused: timers and Step stand.
    world.paused = true;
    const auto before = debug_of(host, "basics", "state");
    ticker.tick(0.5);
    ticker.tick(0.5);
    check(debug_of(host, "basics", "state") == before, "paused: no Step, no timers");
    world.paused = false;

    // The admin's pause.
    check(host.pause("basics") && !host.pause("basics"), "the admin pauses a mod");
    const auto paused_state = debug_of(host, "basics", "state");
    ticker.tick(0.5);
    check(debug_of(host, "basics", "state") == paused_state, "a paused mod's handlers stand");
    check(host.resume("basics"), "and resumes it");
    ticker.tick(0.5);
    check(debug_of(host, "basics", "state") != paused_state, "resumed: Step again");
    // Once deleted, the handle tells (ticks 3 and on of objects).
    check(debug_of(host, "objects", "valid") == "false" && debug_of(host, "objects", "gone") == "error", "a deleted object's handle");

    // Over its time a tick on average: a warning, then paused.
    {
        mods::Limits tight;
        tight.tick_average_ms = 0.001;
        tight.average_window = 0.0;
        mods::ModHost slow(mods::Side::server, tight);
        std::vector<std::string> lines;
        slow.set_log([&lines](mods::LogLevel, const std::string& line) { lines.push_back(line); });
        write(root / "MODS_OPENRTS" / "slow" / "mod.json5", manifest("slow"));
        write(root / "MODS_OPENRTS" / "slow" / "server" / "main.luau",
              "local time = require('@openrts/time')\ntime.Step:Connect(function() local s = 0 for i = 1, 20000 do s += i end end)\n");
        auto one = mods::load_order(mods::server_mods(root, {"slow"}));
        TestWorld w;
        Ticker t{slow, w};
        slow.load(std::move(one.mods), t.seen);
        for (int i = 0; i < 4; ++i) t.tick(0.1);
        const auto s = slow.status();
        check(!s.empty() && s.front().state == mods::ModState::paused, "a mod over its average time paused");
    }

    journal.clear();
    host.unload();
    all.clear();
    for (const auto& line : journal) all += line + "\n";
    check(contains(all, "basics: unloading"), "MOD.Unloading: " + all);
}

void test_client_host(const fs::path& root) {
    std::vector<std::string> journal;
    mods::ModHost host(mods::Side::client);
    host.set_log([&journal](mods::LogLevel, const std::string& line) { journal.push_back(line); });
    Objects objects;
    scene::Registry registry;
    scene::register_scene_components(registry);
    objects.light_type = registry.find("Light");
    objects.lights[7].range = 10.0f;
    add_objects(host, objects);
    auto catalog = mods::load_order(mods::server_mods(root, {"basics", "objects"}));
    mods::Snapshot seen{};
    host.load(std::move(catalog.mods), seen);
    std::string all;
    for (const auto& line : journal) all += line + "\n";
    auto status = host.status();
    const auto* basics = status_of(status, "basics");
    check(basics && basics->state == mods::ModState::running && basics->errors.empty(), "the client loads basics: " + (basics ? errors_of(*basics) : "") + all);
    for (int i = 0; i < 3; ++i) {
        seen.tick += 1;
        host.frame(seen, 1.0 / 60.0);
    }
    check(debug_of(host, "basics", "frames") == "3", "time.Frame each frame: " + debug_of(host, "basics", "frames"));
    std::string error;
    check(!host.run("objects", "local h = require('@openrts/test_objects').Get(7)\nh.Range = 3\n", "client/test.luau", error) && contains(error, "Light.Range"),
          "a client writes no server's field: " + error);
    check(objects.lights[7].range == 10.0f, "and nothing changed");
}

// --- the hot reload (§9.3) ------------------------------------------------------------------

constexpr const char* mod_prelude = "local time = require('@openrts/time')\nlocal util = require('@openrts/util')\n";
using Ms = std::chrono::duration<double, std::milli>;

// A version of the mod "reloader": its steps counted and kept across a
// reload by MOD.Save / MOD.Load, its version and its timer's count told.
std::string reloader_main(const int version, const std::string& extra = {}) {
    return std::string(mod_prelude) + "local lib = require('../shared/lib')\n" +
           "local steps, ticks = 0, 0\n"
           "MOD.Save = function() return { steps = steps } end\n"
           "MOD.Load = function(saved) if saved then steps = saved.steps end end\n"
           "time.Step:Connect(function() steps += 1 util.Debug('steps', steps) util.Debug('version', " +
           std::to_string(version) +
           ") end)\n"
           "util.Every(1, function() ticks += 1 util.Debug('ticks', ticks) end)\n"
           "MOD.Unloading:Connect(function() print('reloader " +
           std::to_string(version) + " unloading') end)\n"
           "util.Debug('lib', lib.Word)\nutil.Debug('count', MOD.Settings.Count)\n" + extra;
}

void test_reload(const fs::path& root) {
    const auto folder = root / "MODS_OPENRTS";
    write(folder / "reloader" / "mod.json5", manifest("reloader", "permissions: [\"time\"], settings: { count: { default: 3, label: \"N\", min: 1, max: 10 } }"));
    write(folder / "reloader" / "shared" / "lib.luau", "return { Word = 'one' }\n");
    write(folder / "reloader" / "server" / "main.luau", reloader_main(1));
    write(folder / "user_of" / "mod.json5", manifest("user_of", "dependencies: { reloader: \"1.0\" }"));
    write(folder / "user_of" / "server" / "main.luau",
          std::string(mod_prelude) + "local lib = require('@reloader/shared/lib')\nutil.Debug('word', lib.Word)\n");
    write(folder / "bystander" / "mod.json5", manifest("bystander"));
    write(folder / "bystander" / "server" / "main.luau", std::string(mod_prelude) + "local n = 0\ntime.Step:Connect(function() n += 1 util.Debug('n', n) end)\n");
    mods::Limits limits;
    limits.call_ops = 2'000'000;
    limits.main_file_ops = 8'000'000;
    limits.memory = 16u << 20;
    mods::ModHost host(mods::Side::server, limits);
    std::vector<std::string> journal;
    host.set_log([&journal](mods::LogLevel, const std::string& line) { journal.push_back(line); });
    auto catalog = mods::load_order(mods::server_mods(root, {"reloader", "user_of", "bystander"}));
    TestWorld world;
    Ticker ticker{host, world};
    host.load(std::move(catalog.mods), ticker.seen);
    for (int i = 0; i < 4; ++i) ticker.tick(0.5);
    check(debug_of(host, "reloader", "steps") == "4" && debug_of(host, "reloader", "ticks") == "1", "reloader runs: " + debug_of(host, "reloader", "steps"));
    check(host.changed_on_disk().empty(), "nothing changed on disk yet");
    core::json5::Value seven;
    seven.kind = core::json5::Kind::number;
    seven.number = 7.0;
    check(host.set_setting("reloader", "count", seven), "a setting set before the reload");

    // A new version: the state kept by Save/Load, the old handlers and timer gone,
    // the dependent reloaded with it and seeing the new file, the setting kept.
    write(folder / "reloader" / "shared" / "lib.luau", "return { Word = 'two' }\n");
    write(folder / "reloader" / "server" / "main.luau", reloader_main(2));
    const auto changed = host.changed_on_disk();
    check(changed == std::vector<std::string>{"reloader"}, "the changed mod found on disk");
    journal.clear();
    auto result = host.reload("reloader");
    check(result.ok && result.reloaded == std::vector<std::string>{"reloader", "user_of"}, "reloaded, its dependent after it: " + result.message);
    std::string all;
    for (const auto& line : journal) all += line + "\n";
    check(contains(all, "reloader 1 unloading"), "the old version's MOD.Unloading: " + all);
    check(host.changed_on_disk().empty(), "after the reload nothing waits");
    check(debug_of(host, "reloader", "lib") == "two" && debug_of(host, "user_of", "word") == "two", "the new files read by both");
    check(debug_of(host, "reloader", "count") == "7", "the setting chosen kept: " + debug_of(host, "reloader", "count"));
    ticker.tick(0.5);
    ticker.tick(0.5);
    check(debug_of(host, "reloader", "steps") == "6" && debug_of(host, "reloader", "version") == "2",
          "MOD.Load got the steps; one Step handler, the new one's: " + debug_of(host, "reloader", "steps"));
    auto status = host.status();
    const auto* r = status_of(status, "reloader");
    check(r && r->connections == 2 && r->timers == 1 && r->reloads == 1, "the old version's handlers and timer dropped: " +
                                                                                (r ? std::to_string(r->connections) + " " + std::to_string(r->timers) : ""));
    check(debug_of(host, "bystander", "n") == "6", "the other mod stepped all along");

    // Versions that fail: a syntax error, an error in the main file, in
    // MOD.Load, a hang; each time the old one runs on, nothing of the new left.
    const std::pair<const char*, std::string> broken[] = {
        {"a syntax error", reloader_main(3, "local x = = 1\n")},
        {"an error in the main file", reloader_main(3, "time.Step:Connect(function() end)\nerror('main boom')\n")},
        {"an error in MOD.Load", reloader_main(3, "MOD.Load = function() error('load boom') end\n")},
        {"a hang in the main file", reloader_main(3, "while true do end\n")},
        {"a missing dependency", reloader_main(3)},
    };
    for (const auto& [what, code] : broken) {
        write(folder / "reloader" / "server" / "main.luau", code);
        if (std::string(what) == "a missing dependency")
            write(folder / "reloader" / "mod.json5", manifest("reloader", "permissions: [\"time\"], dependencies: { nowhere: \"1\" }"));
        const auto began = std::chrono::steady_clock::now();
        result = host.reload("reloader");
        const double took = Ms(std::chrono::steady_clock::now() - began).count();
        ticker.tick(0.5);
        status = host.status();
        r = status_of(status, "reloader");
        check(!result.ok && r && r->state == mods::ModState::running && debug_of(host, "reloader", "version") == "2" && r->connections == 2 &&
                  r->timers == 1 && contains(r->reload_note, "работает старая"),
              std::string(what) + ": the old version runs on: " + result.message + " / " + (r ? r->reload_note : ""));
        check(took < 400.0, std::string(what) + ": the reload took " + std::to_string(took) + " ms");
        check(host.changed_on_disk().empty(), std::string(what) + ": not tried again until the files change");
    }
    write(folder / "reloader" / "mod.json5", manifest("reloader", "permissions: [\"time\"], settings: { count: { default: 3, label: \"N\", min: 1, max: 10 } }"));

    // A version whose MOD.Save fails: the old one runs on.
    write(folder / "reloader" / "server" / "main.luau", reloader_main(4, "MOD.Save = function() error('save boom') end\n"));
    check(host.reload("reloader").ok, "version 4 loads");
    write(folder / "reloader" / "server" / "main.luau", reloader_main(5));
    result = host.reload("reloader");
    check(!result.ok && contains(result.message, "MOD.Save"), "a failing MOD.Save keeps the old version: " + result.message);
    ticker.tick(0.5);
    check(debug_of(host, "reloader", "version") == "4", "version 4 runs on");
    // Reloaded without its state (the console's `mod reload <id> fresh`): Save not asked.
    result = host.reload("reloader", false);
    ticker.tick(0.5);
    check(result.ok && debug_of(host, "reloader", "version") == "5" && debug_of(host, "reloader", "steps") == "1",
          "a fresh reload: MOD.Save not called, MOD.Load(nil): " + result.message + " " + debug_of(host, "reloader", "steps"));

    // A paused mod reloaded runs again.
    check(host.pause("reloader"), "paused");
    result = host.reload("reloader");
    status = host.status();
    check(result.ok && status_of(status, "reloader")->state == mods::ModState::running, "a paused mod reloaded runs: " + result.message);
    // A dependent whose new version fails: the whole set stays old, no mix
    // of old and new (the user, 2026-12-18).
    write(folder / "reloader" / "server" / "main.luau", reloader_main(8));
    write(folder / "user_of" / "server" / "main.luau", "local x = = 1\n");
    result = host.reload("reloader");
    ticker.tick(0.5);
    status = host.status();
    check(!result.ok && result.failed == "user_of" && result.reloaded.empty() && debug_of(host, "reloader", "version") == "5" &&
              status_of(status, "user_of")->state == mods::ModState::running && contains(status_of(status, "reloader")->reload_note, "старая версия"),
          "a dependent's failure keeps the mod and the dependent old: " + result.message);
    check(host.changed_on_disk().empty(), "the set not tried again until the files change");
    write(folder / "user_of" / "server" / "main.luau",
          std::string(mod_prelude) + "local lib = require('@reloader/shared/lib')\nutil.Debug('word', lib.Word)\n");

    // Memory: a version holding 10 of its 16 MB reloads (both counted until the switch).
    write(folder / "reloader" / "server" / "main.luau", reloader_main(6, "local big = buffer.create(10 * 1024 * 1024)\n"));
    check(host.reload("reloader").ok, "a 10 MB version loads");
    write(folder / "reloader" / "server" / "main.luau", reloader_main(7, "local big = buffer.create(10 * 1024 * 1024)\n"));
    result = host.reload("reloader");
    status = host.status();
    r = status_of(status, "reloader");
    check(result.ok && r && r->memory < 13u << 20, "reloaded beside its old 10 MB, the old freed: " + result.message + " " +
                                                         std::to_string(r ? r->memory >> 10 : 0) + " KB");
    ticker.tick(0.5);
    check(debug_of(host, "reloader", "version") == "7", "version 7 runs");
    check(!host.reload("nowhere").ok, "a mod not loaded is told");

    // The saved settings: written where they differ from mod.json5, read back over it.
    {
        const auto settings_folder = root / "mod_settings";
        auto opened = mods::open_mod(folder / "reloader", "reloader", "MODS_OPENRTS", journal);
        check(opened.has_value(), "reloader opens");
        if (opened) {
            auto chosen = opened->manifest;
            chosen.settings.front().value = seven;
            std::string error;
            check(mods::save_settings(chosen.id, chosen.settings, settings_folder, error) && fs::exists(settings_folder / "reloader.json5"), "settings written: " + error);
            auto read = opened->manifest;
            std::vector<std::string> problems;
            mods::apply_saved_settings(read, settings_folder, problems);
            check(problems.empty() && read.settings.front().value.number == 7.0, "settings read back");
            write(settings_folder / "reloader.json5", "{ count: 50, gone: 1 }");
            read = opened->manifest;
            mods::apply_saved_settings(read, settings_folder, problems);
            check(problems.size() == 1 && read.settings.front().value.number == 3.0, "a value out of its range told, the default kept");
            check(mods::save_settings(opened->manifest.id, opened->manifest.settings, settings_folder, error) && !fs::exists(settings_folder / "reloader.json5"),
                  "all at their defaults: the file removed");
            const auto& setting = opened->manifest.settings.front();
            check(setting.parse("5") && !setting.parse("11") && !setting.parse("text") && !setting.parse("true"), "a typed value checked");
            mods::Setting flag;
            flag.initial.kind = core::json5::Kind::boolean;
            const auto yes = flag.parse("да"), no = flag.parse("off"), plain = flag.parse("false");
            check(yes && yes->boolean && no && !no->boolean && plain && !plain->boolean && !flag.parse("maybe"), "yes and no typed in words");
        }
    }
}

// Single player's two sides reloaded as one (the user, 2026-12-18): one
// side or a dependent failing keeps every old version on both sides.
void test_reload_together(const fs::path& root) {
    const auto folder = root / "MODS_OPENRTS";
    const auto main_of = [](const int version, const std::string& extra = {}) {
        return std::string(mod_prelude) + "util.Debug('version', " + std::to_string(version) + ")\n" + extra;
    };
    write(folder / "twosided" / "mod.json5", manifest("twosided"));
    write(folder / "twosided" / "shared" / "word.luau", "return { Word = 'one' }\n");
    write(folder / "twodep" / "mod.json5", manifest("twodep", "dependencies: { twosided: \"1.0\" }"));
    const auto write_side = [&](const char* mod, const char* side, const int version, const std::string& extra = {}) {
        write(folder / mod / side / "main.luau", main_of(version, extra));
    };
    for (const char* side : {"server", "client"}) {
        write_side("twosided", side, 1);
        write_side("twodep", side, 1, "local w = require('@twosided/shared/word')\nutil.Debug('word', w.Word)\n");
    }
    mods::Limits limits;
    limits.call_ops = 2'000'000;
    limits.main_file_ops = 8'000'000;
    mods::ModHost server(mods::Side::server, limits), client(mods::Side::client, limits);
    std::vector<std::string> journal;
    for (auto* host : {&server, &client}) {
        host->set_log([&journal](mods::LogLevel, const std::string& line) { journal.push_back(line); });
        TestWorld world;
        Ticker ticker{*host, world};
        host->load(mods::load_order(mods::server_mods(root, {"twosided", "twodep"})).mods, ticker.seen);
    }
    const std::vector<mods::ModHost*> both{&server, &client};
    const auto versions = [&] {
        return debug_of(server, "twosided", "version") + debug_of(client, "twosided", "version") + debug_of(server, "twodep", "version") +
               debug_of(client, "twodep", "version");
    };
    check(versions() == "1111", "both sides load: " + versions());
    const auto old_on_both = [&](const char* what, const mods::ReloadResult& r, const char* failed) {
        bool notes = true;
        for (auto* host : both) {
            for (const auto& s : host->status()) notes = notes && s.state == mods::ModState::running;
        }
        check(!r.ok && r.failed == failed && versions() == "1111" && notes, std::string(what) + ": every old version runs on both sides: " + versions() + " " + r.message);
        check(server.changed_on_disk().empty() && client.changed_on_disk().empty(), std::string(what) + ": not tried again until the files change");
    };
    // 1. The server's side fails, the players' side would load.
    write_side("twosided", "server", 2, "error('server boom')\n");
    write_side("twosided", "client", 2);
    auto r = mods::reload_together(both, "twosided");
    old_on_both("the server's side failing", r, "twosided");
    check(contains(r.message, "server boom") || contains(r.message, "стороне сервера"), "the server's failure told: " + r.message);
    // 2. The players' side fails, the server's would load.
    write_side("twosided", "server", 3);
    write_side("twosided", "client", 3, "local x = = 1\n");
    r = mods::reload_together(both, "twosided");
    old_on_both("the players' side failing", r, "twosided");
    {
        const auto status = server.status();
        check(contains(status_of(status, "twosided")->reload_note, "стороне игроков"), "the server's side told the players' side failed: " +
                                                                                            status_of(status, "twosided")->reload_note);
    }
    // 3. A dependent fails on one side: the mod and the dependent stay old on both.
    write_side("twosided", "client", 4);
    write_side("twosided", "server", 4);
    write(folder / "twosided" / "shared" / "word.luau", "return { Word = 'two' }\n");
    write_side("twodep", "client", 4, "error('dependent boom')\n");
    r = mods::reload_together(both, "twosided");
    old_on_both("a dependent failing", r, "twodep");
    check(debug_of(client, "twodep", "word") == "one" && debug_of(server, "twodep", "word") == "one", "the dependents keep the old shared file");
    // 4. All of it loads: everything switches.
    write_side("twodep", "client", 4, "local w = require('@twosided/shared/word')\nutil.Debug('word', w.Word)\n");
    write_side("twodep", "server", 4, "local w = require('@twosided/shared/word')\nutil.Debug('word', w.Word)\n");
    r = mods::reload_together(both, "twosided");
    check(r.ok && versions() == "4444" && debug_of(client, "twodep", "word") == "two" && r.reloaded.size() == 4,
          "all loaded: both sides switched, the dependents with the new shared file: " + versions() + " " + r.message);
}

// --- stage 2: trains, track, players, world, net, storage ---------------------------------

// A world for stage 2's modules (WorldData) that also applies their
// commands (World), as the server's adapter does.
struct FakeWorld final : mods::WorldData, mods::World {
    std::vector<mods::TrainData> train_list;
    std::vector<mods::PlayerData> player_list;
    std::vector<mods::SwitchData> switch_list;
    std::vector<mods::SignalData> signal_list;
    std::vector<mods::SegmentData> segment_list;
    std::vector<mods::StationRouteData> route_list;
    std::vector<mods::PlatformData> platform_list;
    mods::WeatherData sky;
    std::vector<std::string> applied, messages;
    std::uint64_t next_segment = 100;
    std::map<std::uint64_t, std::vector<mods::CarComponentSpec>> car_specs; // stage 5: a car's levels 1 - 3
    mutable std::size_t specs_asked = 0;
    std::map<std::uint64_t, mods::CarEngineState> engine_states; // stage 6

    mods::RouteInfo route() const override { return {"testroute", "Тестовый", "TestRoute"}; }
    mods::WeatherData weather() const override { return sky; }
    std::vector<mods::TrainData> trains() const override { return train_list; }
    std::vector<mods::CarComponentSpec> car_components(const mods::CarData& car) const override {
        ++specs_asked;
        const auto it = car_specs.find(car.id);
        return it == car_specs.end() ? std::vector<mods::CarComponentSpec>{} : it->second;
    }
    std::optional<mods::CarEngineState> car_engine_state(const mods::CarData& car) const override {
        const auto it = engine_states.find(car.id);
        if (it == engine_states.end()) return std::nullopt;
        return it->second;
    }
    std::vector<mods::PlayerData> players() const override { return player_list; }
    std::vector<mods::SwitchData> switches() const override { return switch_list; }
    std::vector<mods::SignalData> signals() const override { return signal_list; }
    std::vector<mods::SegmentData> segments() const override { return segment_list; }
    std::vector<std::string> stations() const override { return {"Станция"}; }
    std::vector<mods::StationRouteData> station_routes(std::string_view) const override { return route_list; }
    std::vector<mods::PlatformData> platforms() const override { return platform_list; }
    std::vector<mods::RouteChoiceData> next(std::uint32_t, bool back) const override {
        return {{.route = 7, .back = back, .main_track = true, .distance = 120.0}};
    }
    std::optional<mods::TrackPlace> locate(const mods::Point& p) const override { return mods::TrackPlace{5, p.x, true, p}; }
    std::optional<double> ground_height(double, double) const override { return 10.0; }
    std::optional<std::pair<double, double>> lat_lon(const mods::Point& p) const override { return std::pair{45.0 + p.z / 111000.0, 39.0}; }
    bool message(std::uint64_t player, const std::string& text, const std::string& kind, std::string&) override {
        messages.push_back(std::to_string(player) + " " + text + " " + kind);
        return true;
    }

    mods::TrainData* train(const double number) {
        for (auto& t : train_list) {
            if (t.number == static_cast<std::uint32_t>(number)) return &t;
        }
        return nullptr;
    }

    mods::Outcome apply(const mods::Command& c) override {
        applied.push_back(c.mod + " " + c.kind);
        const auto number = [&c](const std::size_t at) { return std::get<double>(c.arguments.at(at)); };
        if (c.kind == "train.go" || c.kind == "train.stop") {
            train(number(1))->traffic_moving = std::get<bool>(c.arguments[0]);
        } else if (c.kind == "train.kind") {
            train(number(1))->kind = std::get<std::string>(c.arguments[0]);
        } else if (c.kind == "switch.throw") {
            for (auto& s : switch_list) {
                if (s.id != static_cast<std::uint64_t>(number(1))) continue;
                if (s.locked) return {.ok = false, .refusal = mods::Refusal::rule, .reason = "locked"};
                s.branch = static_cast<std::uint32_t>(number(0));
            }
        } else if (c.kind == "track.segment") {
            const auto id = next_segment++;
            segment_list.push_back(
                {.id = id, .train = static_cast<std::uint32_t>(number(1)), .route = static_cast<std::uint64_t>(number(0)), .by = "mod " + c.mod});
            return {.result_kind = "Segment", .result = id};
        } else if (c.kind == "world.weather") {
            sky.kind = std::get<std::string>(c.arguments[0]);
        }
        return {};
    }
};

mods::TrainData fake_train(const std::uint32_t number, const std::vector<std::uint64_t>& cars, const std::string& kind = "traffic") {
    mods::TrainData t{.number = number, .name = "Поезд " + std::to_string(number), .kind = kind, .length = 20.0 * static_cast<double>(cars.size()),
                      .version = number * 10ull};
    for (const auto id : cars) {
        t.cars.push_back({.id = id,
                          .train = number,
                          .name = "car" + std::to_string(id),
                          .kind = id % 2 ? "engine" : "freight",
                          .mass = 80000.0,
                          .place = mods::TrackPlace{5, static_cast<double>(id), true, mods::Point{static_cast<double>(id), 0.0, 0.0}}});
    }
    t.head = t.cars.front().place;
    t.rear = t.cars.back().place;
    return t;
}

// A server tick with stage 2's phases (§2.2): the slot, phases 1, 3, 4, the outputs.
struct Ticker2 {
    mods::ModHost& host;
    FakeWorld& world;
    mods::Snapshot seen{};
    void tick() {
        seen.tick += 1;
        host.slot(seen, 0.05);
        host.apply(1, world);
        host.apply(3, world);
        host.apply(4, world);
        host.end_tick(0.05);
        seen.now += 0.05;
    }
};

// Stage 3's fakes (the view at a player, the server's forms).

std::string json_of(const core::json5::Value& v) {
    return core::json5::write(v);
}

std::string member_of(const core::json5::Value& object, const std::string& key) {
    for (const auto& [k, v] : object.members) {
        if (k == key) return json_of(v);
    }
    return {};
}

// The game's side of ui, sound, input and render: what a mod asked, kept.
struct FakeView final : mods::View {
    struct Doc {
        mods::DocumentSpec spec;
        std::optional<mods::ScreenSpec> screen;
        bool open = true;
        bool visible = true;
        std::map<std::string, std::string> model; // member → JSON5
        std::vector<formats::CanvasCommand> canvas;
        std::vector<std::string> places; // "car 2 screen.ace", "object 7 sign.ace"
    };
    struct Voice {
        mods::SoundSpec spec;
        bool playing = true;
        double volume = 1.0;
    };
    std::map<std::uint64_t, Doc> docs;
    std::map<std::uint64_t, Voice> voices;
    std::map<std::string, std::pair<std::string, std::string>> keys;
    std::vector<mods::UiEvent> events;
    std::vector<std::uint64_t> closed;
    std::vector<std::string> pressed, messages, element_changes;
    std::size_t shapes = 0;
    std::optional<std::uint64_t> under_cursor;
    std::uint64_t next = 0;

    std::size_t open_documents(const bool screens) const {
        return static_cast<std::size_t>(std::count_if(docs.begin(), docs.end(), [&](const auto& d) { return d.second.open && d.second.screen.has_value() == screens; }));
    }
    std::size_t playing_count() const {
        return static_cast<std::size_t>(std::count_if(voices.begin(), voices.end(), [](const auto& v) { return v.second.playing; }));
    }
    std::uint64_t open(const mods::DocumentSpec& spec, std::string& error) override {
        if (spec.text.empty()) {
            error = "empty";
            return 0;
        }
        const auto id = ++next;
        auto& d = docs[id];
        d.spec = spec;
        d.visible = spec.visible;
        for (const auto& [k, v] : spec.model.members) d.model[k] = json_of(v);
        return id;
    }
    std::uint64_t open_screen(const mods::ScreenSpec& spec, std::string& error) override {
        const auto id = open(spec.document, error);
        if (id) docs[id].screen = spec;
        return id;
    }
    void set_model(const std::uint64_t doc, const std::string& member, const core::json5::Value& value) override { docs[doc].model[member] = json_of(value); }
    void set_visible(const std::uint64_t doc, const bool visible) override { docs[doc].visible = visible; }
    void close(const std::uint64_t doc) override { docs[doc].open = false; }
    void set_canvas(const std::uint64_t doc, std::vector<formats::CanvasCommand> commands) override { docs[doc].canvas = std::move(commands); }
    void place(const std::uint64_t doc, const std::uint64_t car, const std::uint64_t object, const std::string& surface, const bool on) override {
        auto& places = docs[doc].places;
        const auto name = (car ? "car " + std::to_string(car) : "object " + std::to_string(object)) + " " + surface;
        std::erase(places, name);
        if (on) places.push_back(name);
    }
    std::optional<std::string> element(const std::uint64_t, const std::string& id) override {
        if (id == "title") return std::string("Заголовок");
        return std::nullopt;
    }
    bool set_element(const std::uint64_t, const std::string& id, const std::string& what, const std::string& name, const std::string& value) override {
        element_changes.push_back(id + " " + what + " " + name + " " + value);
        return id == "title";
    }
    std::vector<mods::UiEvent> take_events() override { return std::exchange(events, {}); }
    std::vector<std::uint64_t> take_closed() override { return std::exchange(closed, {}); }
    void message(const std::string& text, const std::string& kind) override { messages.push_back(text + " " + kind); }
    std::uint64_t play(const mods::SoundSpec& spec, std::string&) override {
        const auto id = ++next;
        voices[id] = {.spec = spec, .volume = spec.volume};
        return id;
    }
    bool playing(const std::uint64_t sound) const override {
        const auto it = voices.find(sound);
        return it != voices.end() && it->second.playing;
    }
    void set_volume(const std::uint64_t sound, const double volume) override { voices[sound].volume = volume; }
    void stop(const std::uint64_t sound) override { voices[sound].playing = false; }
    void bind(const std::string& id, const std::string& key, const std::string& label) override { keys[id] = {key, label}; }
    void unbind(const std::string& id) override { keys.erase(id); }
    std::string key_of(const std::string& id) const override {
        const auto it = keys.find(id);
        return it == keys.end() ? std::string() : it->second.first;
    }
    std::vector<std::string> take_pressed() override { return std::exchange(pressed, {}); }
    std::optional<std::uint64_t> car_under_cursor() const override { return under_cursor; }
    std::optional<std::pair<mods::Point, mods::Point>> ray; // stage 6: the mouse's ray
    std::optional<std::pair<mods::Point, mods::Point>> cursor_ray() const override { return ray; }
    void line(const mods::Point&, const mods::Point&, std::uint32_t, double) override { ++shapes; }
    void text(const mods::Point&, const std::string&, std::uint32_t, double) override { ++shapes; }
    std::optional<mods::CameraData> camera() const override { return mods::CameraData{.position = {1, 2, 3}, .forward = {0, 0, 1}, .up = {0, 1, 0}, .fov = 55.0}; }
};

// The server's side of ui.ShowTo.
struct FakeForms final : mods::Forms {
    std::map<std::uint64_t, mods::FormSpec> open_forms;
    std::vector<std::pair<std::uint64_t, std::string>> updates; // form, its members as JSON5
    std::vector<std::uint64_t> closed;
    std::vector<mods::FormReply> replies;
    std::uint64_t next = 0;
    std::uint64_t open(const mods::FormSpec& spec, std::string& error) override {
        if (spec.player != 1) {
            error = "нет такого игрока";
            return 0;
        }
        open_forms[++next] = spec;
        return next;
    }
    void set_model(const std::uint64_t form, const core::json5::Value& members) override { updates.emplace_back(form, json_of(members)); }
    void close(const std::uint64_t form) override {
        closed.push_back(form);
        open_forms.erase(form);
    }
    std::vector<mods::FormReply> take() override { return std::exchange(replies, {}); }
};

constexpr const char* watcher_main = R"luau(
local trains = require('@openrts/trains')
local track = require('@openrts/track')
local players = require('@openrts/players')
local world = require('@openrts/world')
local seen = {}
local function note(s) table.insert(seen, s) util.Debug('log', table.concat(seen, ';')) end
trains.Added:Connect(function(t) note('added ' .. t.Number) end)
trains.Removed:Connect(function(t) note('removed ' .. t.Number .. ' ' .. t.Name) end)
trains.Coupled:Connect(function(t, cars) note('coupled ' .. t.Number .. ' ' .. #cars) end)
trains.Parted:Connect(function(t, p) note('parted ' .. t.Number .. ' ' .. p.Number) end)
trains.Stopped:Connect(function(t) note('stopped ' .. t.Number) end)
trains.Started:Connect(function(t) note('started ' .. t.Number) end)
trains.KindChanged:Connect(function(t, old) note('kind ' .. t.Number .. ' ' .. old .. '>' .. t.Kind) end)
trains.CrewChanged:Connect(function(t) note('crew ' .. t.Number) end)
track.SwitchChanged:Connect(function(s) note('switch ' .. s.Id .. ' ' .. s.Branch) end)
track.SignalChanged:Connect(function(s, old) note('signal ' .. s.Name .. ' ' .. old .. '>' .. s.Aspect) end)
track.SegmentChanged:Connect(function(s) if s.Id == 100 then note('segment ' .. s.Id .. ' ' .. s.State) end end)
players.Joined:Connect(function(p) note('joined ' .. p.Nick) end)
players.Left:Connect(function(p) note('left ' .. p.Nick .. ' ' .. tostring(p.Connected)) end)
world.WeatherChanged:Connect(function(w) note('weather ' .. w.Kind) end)
)luau";

constexpr const char* stage2_reads = R"luau(
local t = trains.Get(25)
local c = t:Cars()
util.Debug('read', t.Number .. ' ' .. t.Name .. ' ' .. t.Kind .. ' ' .. #c .. ' ' .. c[1].Name .. ' ' .. tostring(c[1].Train == t) .. ' ' ..
  trains.Car(3).Train.Number .. ' ' .. tostring(trains.Get(99)) .. ' ' .. t.Head.Track .. ' ' .. typeof(t))
local o = trains.Get(30)
local crew = o:GetCrew()
util.Debug('crew', crew:GetDriver():GetPlayer().Nick .. ' ' .. crew:GetDriver():GetCab().Id .. ' ' .. tostring(crew:GetAssistant()) .. ' ' ..
  tostring(o:CanControl(players.ByNick('Ann'), 'BrakeValve395')) .. ' ' .. tostring(o:CanControl(MOD, 'BrakeValve395')) .. ' ' ..
  tostring(t:CanControl(MOD, 'Controller')) .. ' ' .. o:GetOwners()[1].Nick .. ' ' .. o:GetAuthority().Kind .. ' ' .. #trains.Near(Vector.new(2, 0, 0), 5))
local ok, e = pcall(function() t.Speed = 3 end)
util.Debug('ro', tostring(ok) .. ' ' .. tostring(e))
)luau";

constexpr const char* stage2_commands = R"luau(
local go = trains.Get(25):Go()
go.Finished:Connect(function(ok, why, refusal) util.Debug('go', tostring(ok) .. ' ' .. tostring(refusal)) end)
local stop = trains.Get(30):Stop()
stop.Finished:Connect(function(ok, why, refusal) util.Debug('stop', tostring(ok) .. ' ' .. tostring(refusal) .. ' ' .. tostring(why)) end)
local kind = trains.Get(25):SetKind('loose')
kind.Finished:Connect(function(ok, why, refusal) util.Debug('kind', tostring(ok) .. ' ' .. tostring(refusal)) end)
)luau";

constexpr const char* stage2_track = R"luau(
local s = track.Switch(12)
util.Debug('sw', s.Branch .. '/' .. s.Branches .. ' ' .. #track.SwitchesNear(Vector.new(100, 0, 0), 10) .. ' ' .. track.Signal('Н1').Aspect .. ' ' ..
  track.Routes('Станция')[1].Name .. ' ' .. track.Next(trains.Get(25))[1].Route.Id .. ' ' .. track.Locate(Vector.new(7, 0, 0)).Offset .. ' ' ..
  track.PlatformAt({ Track = 5, Offset = 120 }).Name .. ' ' .. track.StationAt({ Track = 5, Offset = 60 }) .. ' ' .. track.Stations()[1])
s:Throw(1).Finished:Connect(function(ok) util.Debug('throw', tostring(ok)) end)
track.Switch(13):Throw(1).Finished:Connect(function(ok, why) util.Debug('locked', tostring(ok) .. ' ' .. why) end)
local q = track.QueueSegment(trains.Get(25), track.Routes('Станция')[1], { Priority = 2 })
q.Finished:Connect(function(ok) util.Debug('seg', tostring(ok) .. ' ' .. q.Result.State .. ' ' .. q.Result.Train.Number .. ' ' .. q.Result.Route.Name) end)
)luau";

constexpr const char* stage2_limit = R"luau(
local refused = 0
for i = 1, 70 do
  track.QueueSegment(trains.Get(25), track.Routes('Станция')[1]).Finished:Connect(function(ok, why, r)
    if r == 'limit' then refused += 1 util.Debug('limit', refused) end
  end)
end
)luau";

constexpr const char* stage2_players_world = R"luau(
local ann = players.ByNick('Ann')
util.Debug('ann', ann.Id .. ' ' .. ann.Role .. ' ' .. ann.Seat.Id .. ' ' .. ann.Position.X .. ' ' .. #ann:OwnedTrains() .. ' ' ..
  select(2, ann:CrewTrain()) .. ' ' .. #players.All())
ann:Message('привет', 'hint')
local lat, lon = world.ToLatLon(Vector.new(0, 0, 111000))
local hit = world.Raycast(Vector.new(0, 50, 0), vector.create(0, -1, 0), 100)
util.Debug('world', world.Route.Name .. ' ' .. world.Weather.Kind .. ' ' .. world.Season .. ' ' .. world.GroundHeight(Vector.new(3, 0, 4)) .. ' ' ..
  string.format('%.2f', hit.Distance) .. ' ' .. lat .. ' ' .. lon .. ' ' .. tostring(world.Raycast(Vector.new(0, 50, 0), vector.create(0, 1, 0), 100)))
world.SetWeather('snow')
local ok, e = pcall(function() return trains.Place end)
util.Debug('later', tostring(ok) .. ' ' .. tostring(e))
)luau";

void test_stage2_world(const fs::path& root) {
    const auto folder = root / "MODS_OPENRTS";
    write(folder / "watcher" / "mod.json5", manifest("watcher", "permissions: [\"trains\", \"track\", \"players\", \"world\"]"));
    write(folder / "watcher" / "server" / "main.luau", std::string(mod_prelude) + watcher_main);
    mods::ModHost host(mods::Side::server);
    std::vector<std::string> journal;
    host.set_log([&journal](mods::LogLevel, const std::string& line) { journal.push_back(line); });
    FakeWorld world;
    world.train_list = {fake_train(25, {1, 2, 3}), fake_train(30, {10, 11}, "player")};
    world.train_list[1].owners = {1};
    world.train_list[1].crew = {{.player = 1, .role = "driver", .cab = 10}};
    world.player_list = {{.id = 1, .nick = "Ann", .role = "player", .seat = 10, .position = mods::Point{1, 2, 3}}};
    world.switch_list = {{.id = 12, .branch = 0, .branches = 2, .position = mods::Point{100, 0, 0}}, {.id = 13, .branches = 2, .locked = true}};
    world.signal_list = {{.id = 40, .name = "Н1", .aspect = "STOP", .mode = "manual"}};
    world.route_list = {{.id = 7, .name = "Н1 => 2П", .station = "Станция", .from = "Н1", .to = "2П", .flags = 1}};
    world.platform_list = {{.id = 3, .name = "Платформа 1", .station = "Станция", .length = 200.0, .place = mods::TrackPlace{5, 50.0, true, {}}}};
    host.set_world_data(&world);
    Ticker2 ticker{host, world};
    host.load(mods::load_order(mods::server_mods(root, {"watcher"})).mods, ticker.seen);
    ticker.tick();
    std::string all;
    for (const auto& line : journal) all += line + "\n";
    auto status = host.status();
    check(status_of(status, "watcher") && status_of(status, "watcher")->errors.empty(), "watcher loads: " + all);
    std::string error;
    const auto run_mod = [&](const std::string& code) {
        error.clear();
        return host.run("watcher",
                        std::string(mod_prelude) +
                            "local trains = require('@openrts/trains')\nlocal track = require('@openrts/track')\n"
                            "local players = require('@openrts/players')\nlocal world = require('@openrts/world')\n" +
                            code,
                        "server/test.luau", error);
    };
    // Run, then told (the message's `error` read after the run).
    const auto run = [&](const std::string& code) {
        const bool ok = run_mod(code);
        if (!ok) std::cerr << "run: " << error << '\n';
        return ok;
    };
    // Reads: the train, its cars, its crew and rights, the same handle each time.
    check(run(stage2_reads), "stage 2 reads run: " + error);
    check(debug_of(host, "watcher", "read") == "25 Поезд 25 traffic 3 car1 true 25 nil 5 Train", "a train read: " + debug_of(host, "watcher", "read"));
    check(debug_of(host, "watcher", "crew") == "Ann 10 nil true false true Ann server 1", "its crew and rights: " + debug_of(host, "watcher", "crew"));
    check(contains(debug_of(host, "watcher", "ro"), "false") && contains(debug_of(host, "watcher", "ro"), "Speed"), "a train's member is read only");
    // Commands: stale after a change; on a crewed train refused as rights; Go done.
    check(run(stage2_commands), "train commands made: " + error);
    world.train(25)->version = 999; // changed after Go and SetKind were made: stale
    ticker.tick();
    ticker.tick();
    check(debug_of(host, "watcher", "go") == "false stale" && debug_of(host, "watcher", "kind") == "false stale",
          "a changed train: its commands stale: " + debug_of(host, "watcher", "go"));
    check(contains(debug_of(host, "watcher", "stop"), "false rights") && contains(debug_of(host, "watcher", "stop"), "watcher"),
          "a crewed train: refused as rights, naming the mod: " + debug_of(host, "watcher", "stop"));
    check(run("trains.Get(25):Go().Finished:Connect(function(ok) util.Debug('go2', tostring(ok)) end)"), "Go again: " + error);
    ticker.tick();
    ticker.tick();
    check(debug_of(host, "watcher", "go2") == "true" && world.train(25)->traffic_moving, "Go done by the world");
    // Track: a switch thrown in phase 4, a locked one refused by its owner; a segment queued with its Result.
    check(run(stage2_track), "track reads and commands: " + error);
    check(debug_of(host, "watcher", "sw") == "0/2 1 STOP Н1 => 2П 7 7 Платформа 1 Станция Станция", "track read: " + debug_of(host, "watcher", "sw"));
    ticker.tick();
    ticker.tick();
    check(debug_of(host, "watcher", "throw") == "true" && world.switch_list[0].branch == 1, "a switch thrown");
    check(debug_of(host, "watcher", "locked") == "false locked", "a locked switch refused by its owner: " + debug_of(host, "watcher", "locked"));
    check(debug_of(host, "watcher", "seg") == "true waiting 25 Н1 => 2П", "a segment queued, Command.Result its handle: " + debug_of(host, "watcher", "seg"));
    // A mod's queued segments: 64 at once (one queued before).
    check(run(stage2_limit), "70 segments asked: " + error);
    ticker.tick();
    ticker.tick();
    check(debug_of(host, "watcher", "limit") == "7", "64 queued segments a mod: " + debug_of(host, "watcher", "limit"));
    world.segment_list.resize(1);
    // Players, the world.
    check(run(stage2_players_world), "players and world: " + error);
    check(debug_of(host, "watcher", "ann") == "1 player 10 1 1 driver 1", "a player read: " + debug_of(host, "watcher", "ann"));
    check(world.messages == std::vector<std::string>{"1 привет hint"}, "player:Message sent at once");
    check(debug_of(host, "watcher", "world") == "Тестовый clear summer 10 40.00 46 39 nil", "the world read: " + debug_of(host, "watcher", "world"));
    check(contains(debug_of(host, "watcher", "later"), "false") && contains(debug_of(host, "watcher", "later"), "Place"),
          "a planned member says so: " + debug_of(host, "watcher", "later"));
    // Events of the last tick: compared with the world the last slot saw.
    ticker.tick();
    ticker.tick(); // the weather snow by the command
    world.train_list[0].cars.pop_back(); // car 3 leaves 25 ...
    world.train_list[0].version += 1;
    world.train_list.push_back(fake_train(26, {3}));  // ... as train 26: parted
    world.train_list.push_back(fake_train(40, {50})); // added
    world.train_list[0].speed = 5.0;                  // started
    world.train_list[1].crew.clear();                 // crew changed
    world.switch_list[0].branch = 0;                  // switch changed
    world.signal_list[0].aspect = "CLEAR_2";          // signal changed
    world.segment_list[0].state = "set";              // segment changed
    world.player_list.push_back({.id = 2, .nick = "Bob"});
    ticker.tick();
    world.train_list.erase(world.train_list.begin() + 1); // 30 removed
    world.train_list[0].kind = "static";                  // kind changed
    world.train_list[0].speed = 0.0;                      // stopped
    world.segment_list.clear();                           // cancelled
    world.player_list.pop_back();                         // Bob left
    ticker.tick();
    const auto log = debug_of(host, "watcher", "log");
    for (const char* event : {"weather snow", "parted 25 26", "added 40", "started 25", "crew 30", "switch 12 0", "signal Н1 STOP>CLEAR_2", "segment 100 set",
                              "joined Bob", "removed 30 Поезд 30", "kind 25 traffic>static", "stopped 25", "segment 100 cancelled", "left Bob false"}) {
        check(contains(log, event), std::string("event ") + event + ": " + log);
    }
    // The client reads; its commands are the server's.
    write(folder / "reader" / "mod.json5", manifest("reader", "permissions: [\"trains\"]"));
    write(folder / "reader" / "client" / "main.luau", std::string(mod_prelude) + R"luau(
local trains = require('@openrts/trains')
local players = require('@openrts/players')
util.Debug('n', #trains.All() .. ' ' .. players.Local.Nick)
local ok, e = pcall(function() trains.Get(25):Go() end)
util.Debug('go', tostring(ok) .. ' ' .. tostring(e))
)luau");
    struct LocalWorld final : mods::WorldData {
        FakeWorld& w;
        explicit LocalWorld(FakeWorld& f) : w(f) {}
        std::vector<mods::TrainData> trains() const override { return w.train_list; }
        std::vector<mods::PlayerData> players() const override { return w.player_list; }
        std::uint64_t local_player() const override { return 1; }
    } here(world);
    mods::ModHost client(mods::Side::client);
    client.set_world_data(&here);
    mods::Snapshot seen;
    client.load(mods::load_order(mods::server_mods(root, {"reader"})).mods, seen);
    check(debug_of(client, "reader", "n") == "3 Ann", "the client reads trains and players.Local: " + debug_of(client, "reader", "n"));
    check(contains(debug_of(client, "reader", "go"), "false") && contains(debug_of(client, "reader", "go"), "net"),
          "a client's command: the server's, through net: " + debug_of(client, "reader", "go"));
}

constexpr const char* talker_events = R"luau(
local net = require('@openrts/net')
return { Ping = net.Event('ping'), Big = net.Event('big', { MaxSize = 100 }), Flood = net.Event('flood', { MaxRate = 5 }) }
)luau";

constexpr const char* talker_server = R"luau(
local ev = require('../shared/events')
local got = 0
ev.Ping.OnServer:Connect(function(p, n, v, t)
  util.Debug('got', p.Id .. ' ' .. n .. ' ' .. v.X .. ' ' .. t.a .. ' ' .. #t.list)
  ev.Ping:FireClient(p, 'pong', { 1, 2, 3 })
end)
ev.Flood.OnServer:Connect(function() got += 1 util.Debug('flood', got) end)
)luau";

constexpr const char* talker_storage = R"luau(
local storage = require('@openrts/storage')
storage.Save:Set('count', 5)
storage.Save:Set('table', { a = 1, b = { 'x' } })
storage.Server:Write('stats.json', 'hello')
storage.Server:Append('stats.json', ' world')
util.Debug('files', storage.Server:Read('stats.json') .. ' ' .. #storage.Server:List() .. ' ' .. storage.Save:Get('table').b[1] .. ' ' .. #storage.Save:Keys())
util.Debug('bad', tostring(pcall(function() storage.Server:Write('../x', 'y') end)))
util.Debug('big', tostring(pcall(function() storage.Server:Write('big.txt', string.rep('z', 17 * 1024 * 1024)) end)))
util.Debug('save4', tostring(pcall(function() storage.Save:Set('huge', string.rep('z', 5 * 1024 * 1024)) end)))
util.Debug('player', tostring(pcall(function() storage.Player:Set('k', 1) end)))
)luau";

void test_stage2_net_storage(const fs::path& root) {
    const auto folder = root / "MODS_OPENRTS";
    write(folder / "talker" / "mod.json5", manifest("talker", "permissions: [\"files\"]"));
    write(folder / "talker" / "shared" / "events.luau", talker_events);
    write(folder / "talker" / "server" / "main.luau", std::string(mod_prelude) + talker_server);
    write(folder / "talker" / "client" / "main.luau",
          std::string(mod_prelude) + "local ev = require('../shared/events')\nev.Ping.OnClient:Connect(function(word, list) util.Debug('back', word .. #list) end)\n");
    mods::ModHost server(mods::Side::server), client(mods::Side::client);
    std::vector<std::string> journal;
    server.set_log([&journal](mods::LogLevel, const std::string& line) { journal.push_back(line); });
    FakeWorld world;
    world.player_list = {{.id = 7, .nick = "Ann"}};
    server.set_world_data(&world);
    server.set_net([&client](mods::NetMessage m) { client.receive(std::move(m)); });
    client.set_net([&server](mods::NetMessage m) {
        m.player = 7; // the transport knows who sent it
        server.receive(std::move(m));
    });
    const auto storage_root = root / "storage";
    std::error_code ignored;
    fs::remove_all(storage_root, ignored);
    server.set_storage({.server_files = storage_root / "files", .save_folder = storage_root / "save"});
    client.set_storage({.player_folder = storage_root / "player"});
    Ticker2 ticker{server, world};
    server.load(mods::load_order(mods::server_mods(root, {"talker"})).mods, ticker.seen);
    mods::Snapshot frame;
    client.load(mods::load_order(mods::server_mods(root, {"talker"})).mods, frame);
    std::string error;
    const auto prelude = std::string(mod_prelude) + "local ev = require('../shared/events')\n";
    {
        const bool ran_ok = client.run("talker", prelude + "ev.Ping:FireServer(5, Vector.new(1, 2, 3), { a = 'x', list = { 1, 2 } })\n", "client/test.luau", error);
        check(ran_ok, "FireServer: " + error);
    }
    ticker.tick();
    check(debug_of(server, "talker", "got") == "7 5 1 x 2", "OnServer: the player and the values unpacked: " + debug_of(server, "talker", "got"));
    client.frame(frame, 1.0 / 60.0);
    check(debug_of(client, "talker", "back") == "pong3", "FireClient reaches OnClient: " + debug_of(client, "talker", "back"));
    // MaxSize: the sender's error; MaxRate: the rest dropped before the handler, told in the journal.
    check(!client.run("talker", prelude + "ev.Big:FireServer(string.rep('x', 200))\n", "client/test.luau", error) && contains(error, "100"),
          "over MaxSize: an error at the sender: " + error);
    const auto began = std::chrono::steady_clock::now();
    {
        const bool ran_ok = client.run("talker", prelude + "for i = 1, 10000 do ev.Flood:FireServer(i) end\n", "client/test.luau", error);
        check(ran_ok, "a flood fired: " + error);
    }
    ticker.tick();
    const double took = Ms(std::chrono::steady_clock::now() - began).count();
    std::string all;
    for (const auto& line : journal) all += line + "\n";
    check(debug_of(server, "talker", "flood") == "5" && contains(all, "flood"),
          "a flood: MaxRate handled, the rest dropped and told: " + debug_of(server, "talker", "flood"));
    check(took < 500.0, "a flood of 10000 events: " + std::to_string(took) + " ms");
    std::cout << "mods: a client's flood of 10000 net events: " << took << " ms, " << debug_of(server, "talker", "flood") << " handled\n";
    // The server's sending: 64 KB a second to a player, the rest waits.
    std::size_t arrived = 0;
    server.set_net([&arrived](mods::NetMessage) { ++arrived; });
    {
        const bool ran_ok = server.run("talker", prelude + "for i = 1, 20 do ev.Ping:FireAll(string.rep('y', 15000)) end\n", "server/test.luau", error);
        check(ran_ok, "20 × 15 KB fired: " + error);
    }
    server.end_tick(0.0);
    check(arrived == 4, "64 KB at once to a player: " + std::to_string(arrived));
    server.end_tick(1.0);
    check(arrived == 8, "64 KB more a second later: " + std::to_string(arrived));
    // Storage: the save kept and read back by a new host; the server's files; names and limits.
    {
        const bool ran_ok = server.run("talker", std::string(mod_prelude) + talker_storage, "server/test.luau", error);
        check(ran_ok, "storage on the server: " + error);
    }
    check(debug_of(server, "talker", "files") == "hello world 1 x 2", "storage.Server and storage.Save: " + debug_of(server, "talker", "files"));
    check(debug_of(server, "talker", "bad") == "false" && debug_of(server, "talker", "big") == "false" && debug_of(server, "talker", "save4") == "false" &&
              debug_of(server, "talker", "player") == "false",
          "a folder in a name, a 17 MB file, a 5 MB save, the player's storage on the server: errors");
    // Fast writes wait on their thread, not the tick.
    const auto writes = std::chrono::steady_clock::now();
    {
        const bool ran_ok = server.run("talker",
                     std::string(mod_prelude) +
                         "local storage = require('@openrts/storage')\nlocal s = string.rep('w', 1024)\nfor i = 1, 2000 do storage.Server:Append('log.txt', s) end\n",
                     "server/test.luau", error);
        check(ran_ok, "2000 appends: " + error);
    }
    const double writing = Ms(std::chrono::steady_clock::now() - writes).count();
    check(writing < 300.0, "2000 appends of 1 KB queued in " + std::to_string(writing) + " ms");
    std::cout << "mods: 2000 storage appends of 1 KB queued in " << writing << " ms\n";
    {
        const bool ran_ok = client.run("talker",
                     std::string(mod_prelude) +
                         "local storage = require('@openrts/storage')\nstorage.Player:Set('window', { x = 10 })\n"
                         "util.Debug('p', tostring(pcall(function() storage.Player:Set('big', string.rep('z', 2 * 1024 * 1024)) end)))\n",
                     "client/test.luau", error);
        check(ran_ok, "storage.Player: " + error);
    }
    check(debug_of(client, "talker", "p") == "false", "storage.Player: 1 MB");
    server.save_storage();
    server.unload();
    client.unload();
    mods::ModHost again(mods::Side::server);
    again.set_storage({.server_files = storage_root / "files", .save_folder = storage_root / "save"});
    mods::Snapshot s2;
    again.load(mods::load_order(mods::server_mods(root, {"talker"})).mods, s2);
    {
        const bool ran_ok = again.run("talker",
                    std::string(mod_prelude) +
                        "local storage = require('@openrts/storage')\nutil.Debug('again', storage.Save:Get('count') .. ' ' .. storage.Server:Read('stats.json') .. ' ' .. "
                        "#storage.Server:Read('log.txt'))\n",
                    "server/test.luau", error);
        check(ran_ok, "storage read back: " + error);
    }
    check(debug_of(again, "talker", "again") == "5 hello world 2048000", "the save and the files kept: " + debug_of(again, "talker", "again"));
    mods::ModHost client2(mods::Side::client);
    client2.set_storage({.player_folder = storage_root / "player"});
    mods::Snapshot s3;
    client2.load(mods::load_order(mods::server_mods(root, {"talker"})).mods, s3);
    check(client2.run("talker", std::string(mod_prelude) + "local storage = require('@openrts/storage')\nutil.Debug('w', storage.Player:Get('window').x)\n",
                      "client/test.luau", error) &&
              debug_of(client2, "talker", "w") == "10",
          "storage.Player kept: " + error + debug_of(client2, "talker", "w"));
}

// --- misbehaving mods ---------------------------------------------------------------------

// The user, 2026-12-18: a loop, memory used up or a hang in one mod holds up
// neither the server's tick, the frame nor the other mods, and every limit
// holds as set. Each case on its own host beside a calm mod, the times
// measured (printed: what the limits do in fact).

constexpr const char* calm_server = R"luau(
local n = 0
time.Step:Connect(function() n += 1 util.Debug("steps", n) end)
util.Debug("fenv", tostring(getfenv) .. " " .. tostring(setfenv))
)luau";

void test_misbehaving(const fs::path& root) {
    const auto folder = root / "MODS_OPENRTS";
    const auto mod = [&](const std::string& id, const std::string& side, const std::string& code) {
        write(folder / id / "mod.json5", manifest(id));
        write(folder / id / side / "main.luau", std::string(mod_prelude) + code);
    };
    mod("calm", "server", calm_server);
    std::cout << "mods: what the limits do in fact\n";

    // (1) Hangs: each stopped at the call's limit, its mod paused, the next
    // ticks as quick as before, the calm mod stepping every tick.
    struct Hang {
        const char* id;
        const char* code;
    };
    const Hang hangs[] = {
        {"spin_loop", "time.Step:Connect(function() while true do end end)"},
        {"spin_pcall", "time.Step:Connect(function() while true do pcall(function() while true do end end) end end)"},
        {"spin_coroutine", "time.Step:Connect(function() while true do coroutine.resume(coroutine.create(function() while true do end end)) end end)"},
        {"spin_xpcall", "time.Step:Connect(function() while true do xpcall(function() error('x') end, function() while true do end end) end end)"},
        {"spin_pattern", "time.Step:Connect(function() string.find(string.rep('a', 5000), string.rep('a*', 15) .. 'b') end)"},
        {"spin_sort", "time.Step:Connect(function() local t = {} for i = 1, 200 do t[i] = i end table.sort(t, function() while true do end end) end)"},
        {"spin_tostring", "time.Step:Connect(function() print(setmetatable({}, {__tostring = function() while true do end end})) end)"},
        {"spin_timer", "util.Every(0, function() while true do end end)"},
    };
    for (const auto& hang : hangs) {
        mod(hang.id, "server", hang.code);
        mods::Limits limits;
        limits.call_ops = 2'000'000;
        mods::ModHost host(mods::Side::server, limits);
        std::vector<std::string> journal;
        host.set_log([&journal](mods::LogLevel, const std::string& line) { journal.push_back(line); });
        auto catalog = mods::load_order(mods::server_mods(root, {hang.id, "calm"}));
        check(catalog.problems.empty(), std::string(hang.id) + ": found");
        TestWorld world;
        Ticker ticker{host, world};
        host.load(std::move(catalog.mods), ticker.seen);
        auto began = std::chrono::steady_clock::now();
        ticker.tick(0.5);
        const double first = Ms(std::chrono::steady_clock::now() - began).count();
        double later = 0.0;
        for (int i = 0; i < 5; ++i) {
            began = std::chrono::steady_clock::now();
            ticker.tick(0.5);
            later = std::max(later, Ms(std::chrono::steady_clock::now() - began).count());
        }
        const auto status = host.status();
        const auto* s = status_of(status, hang.id);
        std::cout << "  " << hang.id << ": the tick " << static_cast<int>(first) << " ms (the limit: 2 million operations), then at most " << later
                  << " ms\n";
        check(first <= 2000.0, std::string(hang.id) + ": stopped at the limit: " + std::to_string(first) + " ms");
        check(later < 30.0, std::string(hang.id) + ": the next ticks quick: " + std::to_string(later) + " ms");
        check(s && s->state == mods::ModState::paused && s->error_count >= 1, std::string(hang.id) + ": paused: " + (s ? s->why + " " + errors_of(*s) : ""));
        check(debug_of(host, "calm", "steps") == "6", std::string(hang.id) + ": the calm mod stepped every tick: " + debug_of(host, "calm", "steps"));
        // Resumed by the admin: stopped and paused again, nothing else.
        check(host.resume(hang.id), std::string(hang.id) + ": resumed");
        began = std::chrono::steady_clock::now();
        ticker.tick(0.5);
        const double again = Ms(std::chrono::steady_clock::now() - began).count();
        check(again <= 2000.0 && status_of(host.status(), hang.id)->state == mods::ModState::paused,
              std::string(hang.id) + ": resumed, stopped and paused again: " + std::to_string(again) + " ms");
    }

    // (2) Errors, not hangs: deep recursion ends in an error at once.
    {
        mod("deep", "server", "local function f() return 1 + f() end\nlocal function g() pcall(g) end\n"
                              "time.Step:Connect(function() f() end)\ntime.Step:Connect(function() g() util.Debug('g', 'back') end)");
        mods::ModHost host(mods::Side::server);
        auto catalog = mods::load_order(mods::server_mods(root, {"deep", "calm"}));
        TestWorld world;
        Ticker ticker{host, world};
        host.load(std::move(catalog.mods), ticker.seen);
        const auto began = std::chrono::steady_clock::now();
        ticker.tick(0.5);
        const double took = Ms(std::chrono::steady_clock::now() - began).count();
        const auto status = host.status();
        const auto* s = status_of(status, "deep");
        std::cout << "  deep recursion: " << took << " ms\n";
        check(s && s->state == mods::ModState::running && s->error_count == 1 && debug_of(host, "deep", "g") == "back" && took < 200.0,
              "deep recursion: an error at once, the mod goes on: " + (s ? errors_of(*s) : "") + std::to_string(took));
        check(debug_of(host, "calm", "fenv") == "nil nil", "no getfenv, no setfenv: " + debug_of(host, "calm", "fenv"));
    }

    // (3) Memory: a mod filling its memory stops at its limit (reported at
    // most 1 MB over), one huge allocation is refused without being made,
    // and a mod making lots of garbage beside them is not stopped.
    {
        mod("fill", "server", "local kept = {}\ntime.Step:Connect(function() while true do table.insert(kept, {1, 2, 3, 4}) end end)");
        mod("huge", "server",
            "time.Step:Connect(function()\n"
            "    local a = pcall(string.rep, 'x', 2^30)\n"
            "    local b = pcall(buffer.create, 2^30)\n"
            "    local c = pcall(table.create, 2^27)\n"
            "    util.Debug('huge', tostring(a) .. tostring(b) .. tostring(c))\n"
            "end)");
        mod("garbage", "server", "time.Step:Connect(function() for i = 1, 300000 do local t = {i, i, i} end util.Debug('garbage', 'ok') end)");
        mods::Limits limits;
        limits.memory = 16u << 20;
        mods::ModHost host(mods::Side::server, limits);
        auto catalog = mods::load_order(mods::server_mods(root, {"fill", "huge", "garbage", "calm"}));
        TestWorld world;
        Ticker ticker{host, world};
        host.load(std::move(catalog.mods), ticker.seen);
        double most = 0.0;
        for (int i = 0; i < 6; ++i) {
            const auto began = std::chrono::steady_clock::now();
            ticker.tick(0.5);
            if (i > 0) most = std::max(most, Ms(std::chrono::steady_clock::now() - began).count());
        }
        const auto status = host.status();
        const auto* fill = status_of(status, "fill");
        const auto* garbage = status_of(status, "garbage");
        std::cout << "  memory: fill " << (fill ? fill->memory >> 10 : 0) << " KB of " << (limits.memory >> 10) << " KB, garbage "
                  << (garbage ? garbage->memory >> 10 : 0) << " KB, ticks after the first at most " << most << " ms\n";
        check(fill && fill->error_count >= 1 && fill->memory <= limits.memory + (1u << 20) && contains(errors_of(*fill), "16"),
              "fill: stopped at its memory: " + (fill ? errors_of(*fill) : ""));
        check(debug_of(host, "huge", "huge") == "falsefalsefalse", "huge allocations refused: " + debug_of(host, "huge", "huge"));
        check(garbage && garbage->error_count == 0 && debug_of(host, "garbage", "garbage") == "ok",
              "garbage beside a full mod: not stopped: " + (garbage ? errors_of(*garbage) : ""));
        check(debug_of(host, "calm", "steps") == "6", "memory: the calm mod stepped every tick: " + debug_of(host, "calm", "steps"));
    }

    // (4) Timers and handlers held to their limits; one cancelled frees its place.
    {
        mod("many", "server",
            "local timers, handlers, last = 0, 0, nil\n"
            "for i = 1, 100000 do local ok, t = pcall(util.After, 1000, function() end) if not ok then break end timers += 1 last = t end\n"
            "for i = 1, 100000 do if not pcall(function() time.Step:Connect(function() end) end) then break end handlers += 1 end\n"
            "last:Cancel()\n"
            "util.Debug('counts', timers .. ' ' .. handlers .. ' ' .. tostring(pcall(util.After, 1, function() end)))");
        mods::Limits limits;
        limits.timers = 64;
        limits.connections = 64;
        mods::ModHost host(mods::Side::server, limits);
        auto catalog = mods::load_order(mods::server_mods(root, {"many"}));
        TestWorld world;
        Ticker ticker{host, world};
        host.load(std::move(catalog.mods), ticker.seen);
        check(debug_of(host, "many", "counts") == "64 64 true", "timers and handlers held to 64, a cancelled one's place free: " + debug_of(host, "many", "counts"));
        ticker.tick(0.5);
        ticker.tick(0.5);
        const auto many = host.status();
        const auto* s = status_of(many, "many");
        check(s && s->timers == 64 && s->connections == 64 && s->state == mods::ModState::running,
              "many: its timers and handlers counted: " + (s ? std::to_string(s->timers) + " " + std::to_string(s->connections) : ""));
    }

    // (5) The journal: a mod printing 2000 lines a tick writes at most 200
    // at once and 50 a second after, the rest counted and told.
    {
        mod("flood", "server", "time.Step:Connect(function() for i = 1, 2000 do print('line', i) end end)");
        mods::ModHost host(mods::Side::server);
        std::vector<std::string> journal;
        host.set_log([&journal](mods::LogLevel, const std::string& line) { journal.push_back(line); });
        auto catalog = mods::load_order(mods::server_mods(root, {"flood"}));
        TestWorld world;
        Ticker ticker{host, world};
        host.load(std::move(catalog.mods), ticker.seen);
        const auto began = std::chrono::steady_clock::now();
        for (int i = 0; i < 5; ++i) ticker.tick(0.5);
        const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count();
        const auto mine = [&journal] {
            return static_cast<std::size_t>(std::count_if(journal.begin(), journal.end(), [](const std::string& line) { return contains(line, "line\t"); }));
        };
        const auto written = mine();
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        ticker.tick(0.5);
        bool told = false;
        for (const auto& line : journal) told = told || contains(line, "не записано");
        std::cout << "  print: 10000 lines in " << seconds * 1000.0 << " ms, " << written << " written\n";
        check(written <= 200 + static_cast<std::size_t>(50.0 * seconds) + 2, "flood: at most 200 lines at once and 50 a second: " + std::to_string(written));
        check(told, "flood: the lines not written told");
        const auto flood = host.status();
        const auto* s = status_of(flood, "flood");
        check(s && s->lines.size() == 64, "flood: the window keeps its last 64");
    }

    // (6) The client: a hang in time.Frame stopped at the limit and paused;
    // a mod over its frame budget goes every other frame, then is paused.
    {
        mod("spin_frame", "client", "time.Frame:Connect(function() while true do end end)");
        mod("slow_frame", "client", "time.Frame:Connect(function() local t = os.clock() while os.clock() - t < 0.003 do end end)");
        mods::Limits limits;
        limits.call_ops = 2'000'000;
        limits.average_window = 0.1;
        mods::ModHost host(mods::Side::client, limits);
        std::vector<std::string> journal;
        host.set_log([&journal](mods::LogLevel, const std::string& line) { journal.push_back(line); });
        auto catalog = mods::load_order(mods::server_mods(root, {"spin_frame", "slow_frame"}));
        mods::Snapshot seen{};
        host.load(std::move(catalog.mods), seen);
        const auto frame = [&] {
            seen.tick += 1;
            const auto began = std::chrono::steady_clock::now();
            host.frame(seen, 1.0 / 60.0);
            return Ms(std::chrono::steady_clock::now() - began).count();
        };
        const double first = frame();
        int frames = 1;
        while (frames < 1000 && status_of(host.status(), "slow_frame")->state == mods::ModState::running) {
            (void)frame();
            ++frames;
        }
        double after = 0.0;
        for (int i = 0; i < 10; ++i) after = std::max(after, frame());
        const auto status = host.status();
        const auto* spin = status_of(status, "spin_frame");
        const auto* slow = status_of(status, "slow_frame");
        bool halved = false;
        for (const auto& line : journal) halved = halved || contains(line, "через кадр");
        std::cout << "  client: the hung frame " << static_cast<int>(first) << " ms (the limit: 2 million operations), the slow mod paused after " << frames
                  << " frames, then frames at most " << after << " ms\n";
        check(first <= 2000.0 && spin && spin->state == mods::ModState::paused, "client: a hung frame stopped at the limit, the mod paused: " + std::to_string(first));
        check(slow && slow->state == mods::ModState::paused && halved, "client: over its budget: every other frame, then paused: " + (slow ? slow->why : ""));
        check(after < 20.0, "client: the frames quick after: " + std::to_string(after));
    }

    // (7) net and storage (stage 2): a mod firing 1 MB to everyone every
    // tick and writing 200 MB of files at once: the sending held to 64 KB
    // a second a player, the queue to 4 MB, the writes waiting to 64 MB,
    // the tick quick.
    {
        write(folder / "spammer" / "mod.json5", manifest("spammer", "permissions: [\"files\"]"));
        write(folder / "spammer" / "server" / "main.luau",
              std::string(mod_prelude) +
                  "local net = require('@openrts/net')\nlocal storage = require('@openrts/storage')\n"
                  "local ev = net.Event('spam', { MaxSize = 65536 })\nlocal chunk = string.rep('s', 60000)\nlocal big = string.rep('f', 2 * 1024 * 1024)\n"
                  "local refused, n = 0, 0\n"
                  "time.Step:Connect(function()\n"
                  "  n += 1\n"
                  "  for i = 1, 16 do ev:FireAll(chunk) end\n"
                  "  if n <= 2 then for i = 1, 100 do if not pcall(function() storage.Server:Write('f' .. i .. '.bin', big) end) then refused += 1 end end end\n"
                  "  util.Debug('refused', refused)\n"
                  "end)");
        mods::ModHost host(mods::Side::server);
        std::vector<std::string> journal;
        host.set_log([&journal](mods::LogLevel, const std::string& line) { journal.push_back(line); });
        std::size_t sent = 0;
        host.set_net([&sent](mods::NetMessage m) { sent += m.body.size(); });
        const auto files = root / "spam_files";
        std::error_code ignored;
        fs::remove_all(files, ignored);
        host.set_storage({.server_files = files});
        auto catalog = mods::load_order(mods::server_mods(root, {"spammer", "calm"}));
        TestWorld world;
        Ticker ticker{host, world};
        host.load(std::move(catalog.mods), ticker.seen);
        double most = 0.0;
        for (int i = 0; i < 20; ++i) {
            const auto began = std::chrono::steady_clock::now();
            ticker.tick(0.05);
            host.end_tick(0.05);
            most = std::max(most, Ms(std::chrono::steady_clock::now() - began).count());
        }
        const auto* s = status_of(host.status(), "spammer");
        std::cout << "  net and storage: " << sent / 1024 << " KB sent in 1 s of ticks, " << debug_of(host, "spammer", "refused")
                  << " writes refused, ticks at most " << most << " ms\n";
        check(sent <= (64u << 10) + 20u * 3277u + 65536u, "spam: the sending held to 64 KB a second: " + std::to_string(sent));
        check(std::stoi("0" + debug_of(host, "spammer", "refused")) > 0, "spam: the files held to their quotas");
        check(s && s->state == mods::ModState::running, "spam: the mod runs on, held, not stopped: " + (s ? s->why + " " + errors_of(*s) : std::string()));
        check(debug_of(host, "calm", "steps") == "20", "spam: the calm mod stepped every tick: " + debug_of(host, "calm", "steps"));
        check(most < 400.0, "spam: the ticks: " + std::to_string(most) + " ms");
        host.unload();
        fs::remove_all(files, ignored);
    }

    // (8) ui, sound, input, render (stage 3): a player's mod opening a
    // document, playing 100 sounds, binding keys and drawing 5000 lines
    // every frame: held to 16 documents (an error), 32 sounds (the oldest
    // stops), 32 keys (an error), 4096 lines a frame (the rest not drawn);
    // a server's mod's at half. The frames quick, the mod running on.
    {
        write(folder / "hog" / "mod.json5", manifest("hog"));
        write(folder / "hog" / "client" / "ui" / "x.rml", "<rml><body>x</body></rml>");
        write(folder / "hog" / "client" / "x.wav", "RIFF");
        write(folder / "hog" / "client" / "main.luau",
              std::string(mod_prelude) +
                  "local ui = require('@openrts/ui')\nlocal sound = require('@openrts/sound')\nlocal input = require('@openrts/input')\n"
                  "local render = require('@openrts/render')\n"
                  "local refused, keys, n = 0, 0, 0\n"
                  "time.Frame:Connect(function()\n"
                  "  n += 1\n"
                  "  if not pcall(function() ui.Open('ui/x.rml') end) then refused += 1 end\n"
                  "  for i = 1, 100 do sound.Play('x.wav') end\n"
                  "  if not pcall(function() input.Bind('k' .. n, 'F' .. (n % 12 + 1), 'клавиша ' .. n, function() end) end) then keys += 1 end\n"
                  "  for i = 1, 5000 do render.Line(Vector.new(0, 0, 0), Vector.new(i, 0, 0)) end\n"
                  "  util.Debug('refused', refused .. ' ' .. keys)\n"
                  "end)");
        for (const bool servers : {false, true}) {
            // Its time is not what is measured here: its frame budget wide.
            auto limits = servers ? mods::servers_mods_limits() : mods::Limits{};
            limits.frame_average_ms = 100.0;
            FakeView view; // outlives the host: its documents closed at the host's end
            mods::ModHost host(mods::Side::client, limits);
            host.set_servers_mods(servers);
            host.set_log([](mods::LogLevel, const std::string&) {});
            host.set_view(&view);
            host.load(mods::load_order(mods::server_mods(root, {"hog"})).mods, {});
            mods::Snapshot seen{};
            double most = 0.0;
            std::size_t shapes_most = 0, playing_most = 0;
            for (int i = 0; i < 40; ++i) {
                seen.tick += 1;
                const auto shapes_before = view.shapes;
                const auto began = std::chrono::steady_clock::now();
                host.frame(seen, 1.0 / 60.0);
                most = std::max(most, Ms(std::chrono::steady_clock::now() - began).count());
                shapes_most = std::max(shapes_most, view.shapes - shapes_before);
                playing_most = std::max(playing_most, view.playing_count());
            }
            const auto status = host.status();
            const auto* s = status_of(status, "hog");
            std::cout << "  ui and sound" << (servers ? " (a server's mod)" : "") << ": " << view.open_documents(false) << " documents open, at most "
                      << playing_most << " sounds playing, " << view.keys.size() << " keys, at most " << shapes_most << " lines a frame, refused "
                      << debug_of(host, "hog", "refused") << ", frames at most " << most << " ms\n";
            check(view.open_documents(false) == limits.documents, "hog: documents held to the limit: " + std::to_string(view.open_documents(false)));
            check(playing_most <= limits.sounds, "hog: sounds held to the limit, the oldest stopped: " + std::to_string(playing_most));
            check(view.keys.size() == limits.keys, "hog: keys held to the limit: " + std::to_string(view.keys.size()));
            check(shapes_most == limits.debug_shapes, "hog: debug lines held a frame: " + std::to_string(shapes_most));
            check(s && s->state == mods::ModState::running, "hog: the mod runs on, held");
            check(most < 250.0, "hog: the frames: " + std::to_string(most) + " ms");
        }
    }

    // (9) Forms (stage 3): a server's mod writing a form's model 10000
    // times a tick and opening forms until refused: one message a form a
    // tick, 256 forms at most.
    {
        write(folder / "formhog" / "mod.json5", manifest("formhog", "permissions: [\"players\"]"));
        write(folder / "formhog" / "client" / "f.rml", "<rml><body>f</body></rml>");
        write(folder / "formhog" / "server" / "main.luau",
              std::string(mod_prelude) +
                  "local ui = require('@openrts/ui')\nlocal players = require('@openrts/players')\n"
                  "local ann = players.ByNick('Ann')\nlocal first = ui.ShowTo(ann, 'f.rml', { N = 0 })\nlocal refused = 0\n"
                  "time.Step:Connect(function()\n"
                  "  for i = 1, 10000 do first.Model.N = i end\n"
                  "  for i = 1, 100 do if not pcall(function() ui.ShowTo(ann, 'f.rml') end) then refused += 1 end end\n"
                  "  util.Debug('refused', refused)\n"
                  "end)");
        FakeWorld world;
        world.player_list = {{.id = 1, .nick = "Ann"}};
        FakeForms forms;
        mods::ModHost host(mods::Side::server);
        host.set_log([](mods::LogLevel, const std::string&) {});
        host.set_world_data(&world);
        host.set_forms(&forms);
        Ticker2 ticker{host, world};
        host.load(mods::load_order(mods::server_mods(root, {"formhog"})).mods, ticker.seen);
        double most = 0.0;
        for (int i = 0; i < 5; ++i) {
            const auto began = std::chrono::steady_clock::now();
            ticker.tick();
            most = std::max(most, Ms(std::chrono::steady_clock::now() - began).count());
        }
        std::cout << "  forms: " << forms.open_forms.size() << " open, " << forms.updates.size() << " model messages in 5 ticks, refused "
                  << debug_of(host, "formhog", "refused") << ", ticks at most " << most << " ms\n";
        check(forms.open_forms.size() == mods::Limits{}.forms, "formhog: forms held to the limit: " + std::to_string(forms.open_forms.size()));
        check(forms.updates.size() == 5 && contains(forms.updates.back().second, "10000"), "formhog: one model message a tick, the latest value");
        check(most < 400.0, "formhog: the ticks: " + std::to_string(most) + " ms");
        host.unload();
    }

    // (10) World objects (stage 4): a component's endless Tick stopped at
    // the call's limit, its mod paused, the calm mod stepping on.
    {
        write(folder / "tickhog" / "mod.json5", manifest("tickhog", "permissions: [\"world\"]"));
        write(folder / "tickhog" / "components" / "Spin.luau", "function COMPONENT:Tick(dt) while true do end end\n");
        write(folder / "tickhog" / "server" / "main.luau",
              std::string(mod_prelude) + "local world = require('@openrts/world')\nworld.Create('spin', { Components = { Spin = {} } })\n");
        mods::Limits limits;
        limits.call_ops = 2'000'000;
        mods::ModHost host(mods::Side::server, limits);
        host.set_log([](mods::LogLevel, const std::string&) {});
        FakeWorld world;
        host.set_world_data(&world);
        Ticker2 ticker{host, world};
        host.load(mods::load_order(mods::server_mods(root, {"tickhog", "calm"})).mods, ticker.seen);
        double first = 0.0, after = 0.0;
        for (int i = 0; i < 8; ++i) {
            const auto began = std::chrono::steady_clock::now();
            ticker.tick();
            const double took = Ms(std::chrono::steady_clock::now() - began).count();
            if (i < 3) first = std::max(first, took);
            else after = std::max(after, took);
        }
        const auto status = host.status();
        const auto* s = status_of(status, "tickhog");
        std::cout << "  a component's endless Tick: the tick " << first << " ms, then at most " << after << " ms; calm stepped "
                  << debug_of(host, "calm", "steps") << " times\n";
        check(s && s->state == mods::ModState::paused, "tickhog: the mod paused");
        check(debug_of(host, "calm", "steps") == "8", "tickhog: the calm mod steps every tick: " + debug_of(host, "calm", "steps"));
        check(first < 250.0 && after < 20.0, "tickhog: the ticks held: " + std::to_string(first) + " / " + std::to_string(after) + " ms");
        host.unload();
    }

    // (11) A mod making objects past its 10 000: the rest refused (limit),
    // the ticks quick.
    {
        write(folder / "maker" / "mod.json5", manifest("maker", "permissions: [\"world\"]"));
        write(folder / "maker" / "server" / "main.luau",
              std::string(mod_prelude) +
                  "local world = require('@openrts/world')\nlocal refused, done = 0, 0\n"
                  "time.Step:Connect(function()\n"
                  "  for i = 1, 4000 do\n"
                  "    world.Create('o').Finished:Connect(function(ok, why, refusal)\n"
                  "      if ok then done += 1 elseif refusal == 'limit' then refused += 1 end\n"
                  "      util.Debug('made', done .. ' ' .. refused)\n"
                  "    end)\n"
                  "  end\n"
                  "end)\n");
        mods::Limits limits;
        limits.commands = 5000;
        mods::ModHost host(mods::Side::server, limits);
        host.set_log([](mods::LogLevel, const std::string&) {});
        FakeWorld world;
        world.player_list = {{.id = 1, .nick = "Ann"}};
        host.set_world_data(&world);
        std::size_t sent = 0;
        host.set_objects_out([&sent](std::uint64_t, std::string body) { sent += body.size(); });
        Ticker2 ticker{host, world};
        host.load(mods::load_order(mods::server_mods(root, {"maker"})).mods, ticker.seen);
        double most = 0.0;
        for (int i = 0; i < 5; ++i) {
            const auto began = std::chrono::steady_clock::now();
            ticker.tick();
            most = std::max(most, Ms(std::chrono::steady_clock::now() - began).count());
        }
        std::cout << "  objects: " << host.object_count() << " made, made/refused " << debug_of(host, "maker", "made") << ", ticks at most " << most
                  << " ms, " << sent / 1024 << " KB to a player in 5 ticks of 50 ms\n";
        check(sent > 300u * 1024u && sent < 700u * 1024u, "maker: a player's objects held to 512 KB a second: " + std::to_string(sent));
        check(host.object_count() == 10000, "maker: 10 000 objects at most: " + std::to_string(host.object_count()));
        check(debug_of(host, "maker", "made") == "10000 6000", "maker: the rest refused: " + debug_of(host, "maker", "made"));
        check(most < 1000.0, "maker: the ticks: " + std::to_string(most) + " ms");
        host.unload();
    }
}

// --- the SDK's examples -------------------------------------------------------------------

void test_examples() {
    const fs::path examples = fs::path(OPENRTS_SOURCE_DIR) / "sdk" / "mods" / "examples";
    // Every example: its manifest reads, its scripts compile.
    std::size_t scripts = 0;
    for (const auto& entry : fs::directory_iterator(examples)) {
        if (!entry.is_directory()) continue;
        std::vector<std::string> problems;
        const auto mod = mods::open_mod(entry.path(), entry.path().filename().string(), "sdk", problems);
        check(mod.has_value() && problems.empty(), "the example's manifest: " + entry.path().filename().string() + (problems.empty() ? "" : ": " + problems.front()));
        for (const auto& file : fs::recursive_directory_iterator(entry.path())) {
            if (file.path().extension() != ".luau") continue;
            std::ifstream in(file.path(), std::ios::binary);
            const std::string source((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            std::string error;
            check(script::compile(source, file.path().filename().string(), error).has_value(), "compiles: " + file.path().string() + ": " + error);
            ++scripts;
        }
    }
    check(scripts >= 8, "the examples' scripts found");
    // Its shader passes the load's check (§1.17).
    {
        std::ifstream in(examples / "sepia_pass" / "client" / "shaders" / "sepia.wgsl", std::ios::binary);
        const std::string body((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        const auto r = mods::check_shader(body, mods::ShaderKind::post);
        check(!body.empty() && r.ok && r.samples == 5, "sepia_pass's shader passes its check: " + r.error);
    }

    // The stage-1 example runs: the clock's speed at night, an hour told.
    std::vector<std::string> problems;
    auto day_clock = mods::open_mod(examples / "day_clock", "day_clock", "sdk", problems);
    check(day_clock.has_value(), "day_clock opens");
    if (!day_clock) return;
    std::vector<std::string> journal;
    mods::ModHost host(mods::Side::server);
    host.set_log([&journal](mods::LogLevel, const std::string& line) { journal.push_back(line); });
    TestWorld world;
    world.time_of_day = 21.0 * 3600.0 + 3590.0; // 21:59:50
    Ticker ticker{host, world};
    ticker.seen.time_of_day = world.time_of_day;
    std::vector<mods::ModSource> list;
    list.push_back(std::move(*day_clock));
    host.load(std::move(list), ticker.seen);
    for (int i = 0; i < 30; ++i) ticker.tick(1.0);
    std::string all;
    for (const auto& line : journal) all += line + "\n";
    const auto status = host.status();
    check(!status.empty() && status.front().errors.empty(), "day_clock runs: " + (status.empty() ? std::string() : errors_of(status.front())) + all);
    check(world.speed == 10.0, "night: the clock 10 times faster (its setting)");
    check(contains(all, "22:00"), "the hour told: " + all);
    world.time_of_day = 6.0 * 3600.0 - 2.0;
    for (int i = 0; i < 5; ++i) ticker.tick(1.0);
    check(world.speed == 1.0, "morning: the clock's pace back to 1");
    // Its hot reload: the hours told handed over by MOD.Save and MOD.Load.
    const auto told = [&host]() -> std::string {
        for (const auto& s : host.status()) {
            for (const auto& [name, value] : s.debug)
                if (name == "told") return value;
        }
        return {};
    };
    const auto before = told();
    const auto reloaded = host.reload("day_clock");
    check(reloaded.ok && !before.empty() && told() == before, "day_clock reloaded, its count kept: " + before + " / " + told() + " " + reloaded.message);
    for (int i = 0; i < 3; ++i) ticker.tick(1.0);
    check(host.status().front().errors.empty() && world.speed == 1.0, "day_clock runs on after its reload");
}

// Stage 2's example: station_stats counts a stop at a platform, sends the
// summary to a player through net and writes its files for a site.
void test_station_stats(const fs::path& root) {
    const fs::path examples = fs::path(OPENRTS_SOURCE_DIR) / "sdk" / "mods" / "examples";
    // A copy with a players' side that shows what arrives (station_board,
    // its window, comes with stage 3's ui).
    const auto copy = root / "MODS_OPENRTS" / "station_stats";
    std::error_code ignored;
    fs::remove_all(copy, ignored);
    fs::create_directories(copy);
    fs::copy(examples / "station_stats", copy, fs::copy_options::recursive);
    write(copy / "client" / "main.luau",
          "local util = require('@openrts/util')\nlocal events = require('../shared/events')\n"
          "events.Update.OnClient:Connect(function(s) local t = s.Stations[1]\n"
          "  util.Debug('summary', t and (t.Name .. ' ' .. t.Arrivals .. ' ' .. t.Departures .. ' ' .. t.AverageDwell) or 'none') end)\n");
    std::vector<std::string> problems;
    auto server_side = mods::open_mod(copy, "station_stats", "sdk", problems);
    auto client_side = mods::open_mod(copy, "station_stats", "sdk", problems);
    check(server_side && client_side, "station_stats opens");
    if (!server_side || !client_side) return;
    mods::ModHost server(mods::Side::server), client(mods::Side::client);
    std::vector<std::string> journal;
    server.set_log([&journal](mods::LogLevel, const std::string& line) { journal.push_back(line); });
    FakeWorld world;
    world.train_list = {fake_train(25, {1, 2})};
    world.train_list[0].speed = 5.0;
    world.player_list = {{.id = 7, .nick = "Ann"}};
    world.platform_list = {{.id = 3, .name = "Платформа 1", .station = "Станция", .length = 200.0, .place = mods::TrackPlace{5, 0.0, true, {}}}};
    server.set_world_data(&world);
    std::vector<mods::NetMessage> sent;
    server.set_net([&sent](mods::NetMessage m) { sent.push_back(std::move(m)); });
    const auto files = root / "station_stats_files";
    fs::remove_all(files, ignored);
    server.set_storage({.server_files = files / "server", .save_folder = files / "save"});
    Ticker2 ticker{server, world};
    std::vector<mods::ModSource> list;
    list.push_back(std::move(*server_side));
    server.load(std::move(list), ticker.seen);
    std::vector<mods::ModSource> client_list;
    client_list.push_back(std::move(*client_side));
    mods::Snapshot frame;
    client.load(std::move(client_list), frame);
    ticker.tick();
    world.train_list[0].speed = 0.0; // stops at the platform: its head on it
    for (int i = 0; i < 20 * 5; ++i) ticker.tick();
    world.train_list[0].speed = 5.0; // leaves after 5 s
    for (int i = 0; i < 20 * 11; ++i) ticker.tick(); // util.Every(10): the summary to everyone
    std::string all;
    for (const auto& line : journal) all += line + "\n";
    const auto status = server.status();
    check(!status.empty() && status.front().errors.empty(), "station_stats runs: " + (status.empty() ? std::string() : errors_of(status.front())) + all);
    check(!sent.empty() && sent.back().name == "station_stats/update", "station_stats sends its summary: " + std::to_string(sent.size()));
    for (auto& m : sent) client.receive(m);
    client.frame(frame, 1.0 / 60.0);
    check(debug_of(client, "station_stats", "summary") == "Станция 1 1 0.1", "station_stats: a stop counted, sent to the player: " + debug_of(client, "station_stats", "summary"));
    server.unload(); // MOD.Unloading: its files and the save written
    std::ifstream csv(files / "server" / "station_stats" / "stations.csv", std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(csv)), std::istreambuf_iterator<char>());
    check(contains(text, "Станция;1;1;0,1"), "station_stats: stations.csv for the site: " + text);
    check(fs::exists(files / "save" / "station_stats.json5"), "station_stats: kept in the save");
    fs::remove_all(files, ignored);
}

// --- stage 3: what the players' mods show, play and listen to; the forms ------------------

constexpr const char* viewer3_main = R"luau(
local ui = require('@openrts/ui')
local sound = require('@openrts/sound')
local input = require('@openrts/input')
local render = require('@openrts/render')
local trains = require('@openrts/trains')
local doc = ui.Open('ui/a.rml', { Model = { Count = 1, Name = 'x' }, Visible = false, Title = 'Окно' })
util.Debug('doc', typeof(doc) .. ' ' .. tostring(doc.Visible) .. ' ' .. doc.Model.Count .. ' ' .. doc.Model.Name .. ' ' .. doc.Path)
doc.Model.Count = 2
doc.Model.List = { 1, 2, 3 }
doc:Show()
local clicks = 0
doc:On('refresh', function(e)
  clicks += 1
  util.Debug('click', clicks .. ' ' .. e.Name .. ' ' .. e.Value .. ' ' .. tostring(e.Number) .. ' ' .. (e.Values.who or ''))
end)
doc:On('Closed', function() util.Debug('closed', tostring(doc.Visible)) end)
local el = doc:GetElementById('title')
el.InnerRml = 'Привет'
el:SetClass('big', true)
util.Debug('el', tostring(doc:GetElementById('none')) .. ' ' .. el.ElementId .. ' ' .. el.InnerRml .. ' ' .. tostring(el == doc:GetElementById('title')))
ui.Open('ui/b.rml')
local bell = sound.Play('sounds/bell.wav', { Volume = 0.5, Loop = true })
bell.Volume = 0.25
local car = trains.Car(1)
sound.At(car, 'sounds/bell.wav', { Range = 50 })
local key = input.Bind('toggle', 'Ctrl+Shift+I', 'Показать окно', function() util.Debug('key', 'pressed') end)
render.Line(Vector.new(0, 0, 0), Vector.new(1, 0, 0), '#ff0000', 2)
render.Text(Vector.new(0, 1, 0), 'метка')
local screen = ui.Screen(car, 'board', { Surface = 'screen.ace', Document = 'ui/a.rml', Size = vector.create(256, 128, 0), Rate = 10 })
util.Debug('cam', render.Camera.Fov .. ' ' .. render.Camera.Position.Y .. ' ' .. tostring(input.CarUnderCursor()) .. ' ' .. screen.Name .. ' ' .. screen.Car.Id)
ui.Message('сообщение', 'hint')
util.Debug('key', key.Name .. ' ' .. key.Key .. ' ' .. key.Label .. ' ' .. tostring(bell.Playing) .. ' ' .. bell.Volume)
)luau";

void test_stage3_view(const fs::path& root) {
    const auto folder = root / "MODS_OPENRTS" / "viewer3";
    write(folder / "mod.json5", manifest("viewer3"));
    write(folder / "client" / "main.luau", std::string(mod_prelude) + viewer3_main);
    write(folder / "client" / "ui" / "a.rml", "<rml><body data-model=\"model\"><h1 id=\"title\">{{Name}}</h1></body></rml>");
    write(folder / "shared" / "ui" / "b.rml", "<rml><body>b</body></rml>");
    write(folder / "client" / "sounds" / "bell.wav", "RIFF");
    write(folder / "server" / "main.luau", std::string(mod_prelude) +
                                                "local ui = require('@openrts/ui')\n"
                                                "local ok, e = pcall(function() ui.Open('ui/a.rml') end)\nutil.Debug('server', tostring(ok) .. ' ' .. tostring(e))\n");
    FakeView view;
    FakeWorld world;
    world.train_list = {fake_train(25, {1, 2})};
    mods::ModHost host(mods::Side::client);
    std::vector<std::string> journal;
    host.set_log([&journal](mods::LogLevel, const std::string& line) { journal.push_back(line); });
    host.set_world_data(&world);
    host.set_view(&view);
    mods::Snapshot seen{};
    host.load(mods::load_order(mods::server_mods(root, {"viewer3"})).mods, seen);
    std::string all;
    for (const auto& line : journal) all += line + "\n";
    {
        const auto status = host.status();
        const auto* s = status_of(status, "viewer3");
        check(s && s->state == mods::ModState::running && s->errors.empty(), "stage 3: viewer3 runs: " + (s ? errors_of(*s) : "") + all);
    }
    check(debug_of(host, "viewer3", "doc") == "Document false 1 x client/ui/a.rml", "a document opened hidden, its model read: " + debug_of(host, "viewer3", "doc"));
    check(view.docs.size() == 3 && view.docs[1].spec.title == "Окно" && view.docs[1].spec.mod == "viewer3" && contains(view.docs[1].spec.text, "title"),
          "ui.Open: the document's text to the view: " + std::to_string(view.docs.size()));
    check(view.docs[1].model["Count"] == "2" && view.docs[1].model["Name"] == "\"x\"" && contains(view.docs[1].model["List"], "1") && view.docs[1].visible,
          "doc.Model.X = v: each member to the view, Show: " + view.docs[1].model["Count"] + " " + view.docs[1].model["List"]);
    check(view.docs[2].spec.path == "shared/ui/b.rml", "a document from shared/: " + view.docs[2].spec.path);
    check(debug_of(host, "viewer3", "el") == "nil title Заголовок true", "elements by id, the same handle: " + debug_of(host, "viewer3", "el"));
    check(view.element_changes.size() == 2 && view.element_changes[0] == "title InnerRml  Привет" && view.element_changes[1] == "title Class big 1",
          "an element changed: " + (view.element_changes.empty() ? std::string() : view.element_changes[0]));
    check(view.voices.size() == 2 && view.voices[3].volume == 0.25 && view.voices[3].spec.loop && view.voices[3].spec.path == "client/sounds/bell.wav" &&
              view.voices[4].spec.car == 1 && view.voices[4].spec.range == 50.0,
          "sounds: flat, its volume changed; on a car: " + std::to_string(view.voices.size()));
    check(view.keys["viewer3/toggle"] == std::pair<std::string, std::string>{"Ctrl+Shift+I", "Показать окно"}, "a key bound with its label, under the mod's id");
    check(view.shapes == 2, "a debug line and label drawn");
    check(view.docs[5].screen && view.docs[5].screen->surface == "screen.ace" && view.docs[5].screen->car == 1 && view.docs[5].screen->rate == 10.0 &&
              view.docs[5].spec.width == 256 && view.docs[5].spec.height == 128,
          "ui.Screen: on the car's surface, its size and rate");
    check(debug_of(host, "viewer3", "cam") == "55 2 nil board 1", "render.Camera, input.CarUnderCursor, the screen read: " + debug_of(host, "viewer3", "cam"));
    check(view.messages.size() == 1 && view.messages[0] == "сообщение hint", "ui.Message");
    check(debug_of(host, "viewer3", "key") == "toggle Ctrl+Shift+I Показать окно true 0.25", "a binding and a sound read: " + debug_of(host, "viewer3", "key"));
    // The player's click, his closing, his key: handlers called in the next frame.
    view.events.push_back({.document = 1, .name = "refresh", .value = "5", .number = 5.0, .values = {{"who", "Ann"}}});
    view.events.push_back({.document = 1, .name = "unknown"});
    view.closed.push_back(1);
    view.pressed.push_back("viewer3/toggle");
    seen.tick += 1;
    host.frame(seen, 1.0 / 60.0);
    check(debug_of(host, "viewer3", "click") == "1 refresh 5 5 Ann", "a click: its handler with the event: " + debug_of(host, "viewer3", "click"));
    check(debug_of(host, "viewer3", "closed") == "false", "the player closed it: Closed, hidden");
    check(debug_of(host, "viewer3", "key") == "pressed", "the key pressed: its handler");
    // Errors: what is not there, out of the mod, the server's, code in a document.
    std::string error;
    const auto fails = [&](const std::string& code, const std::string& part) {
        error.clear();
        const bool ok = host.run("viewer3", std::string(mod_prelude) + "local ui = require('@openrts/ui')\nlocal input = require('@openrts/input')\n" + code,
                                 "client/test.luau", error);
        check(!ok && contains(error, part), "an error: " + code + ": " + error);
    };
    fails("ui.Open('ui/none.rml')", "none.rml");
    fails("ui.Open('../../../x.rml')", "x.rml");
    fails("input.Bind('a b', 'K', 'метка', function() end)", "input.Bind");
    fails("local d = ui.Open('ui/a.rml')\nd:GetElementById('title'):SetAttribute('onclick', 'x')", "on");
    fails("ui.ShowTo(nil, 'ui/a.rml')", "ui.ShowTo");
    fails("local d = ui.Open('ui/a.rml')\nd.Path = 'x'", "Path");
    fails("local d = ui.Open('ui/a.rml')\nd:Draw(5)", "function");
    // A closed document: its handle no longer valid, the view told.
    error.clear();
    const bool closed = host.run("viewer3", std::string(mod_prelude) + "local ui = require('@openrts/ui')\nlocal o = ui.Open('ui/b.rml')\no:Close()\nutil.Debug('valid', tostring(IsValid(o)))",
                                 "client/test.luau", error);
    check(closed, "Close: " + error);
    check(!view.docs[view.next].open && debug_of(host, "viewer3", "valid") == "false", "Document:Close: closed in the view, the handle not valid");
    // A reload: the old version's documents, sounds and keys gone, the new one's made.
    const auto reloaded = host.reload("viewer3");
    check(reloaded.ok, "viewer3 reloaded: " + reloaded.message);
    check(!view.docs[1].open && !view.docs[5].open && !view.voices[3].playing && view.open_documents(false) == 2 && view.keys.size() == 1,
          "a reload: the old documents closed, sounds stopped, the new ones open: " + std::to_string(view.open_documents(false)));
    host.unload();
    check(view.open_documents(false) == 0 && view.open_documents(true) == 0 && view.keys.empty() && view.playing_count() == 0,
          "unloaded: every document closed, every key unbound, every sound stopped");
    // On the server, ui.Open is the players'.
    mods::ModHost server(mods::Side::server);
    server.set_log([](mods::LogLevel, const std::string&) {});
    mods::Snapshot none{};
    server.load(mods::load_order(mods::server_mods(root, {"viewer3"})).mods, none);
    check(contains(debug_of(server, "viewer3", "server"), "false") && contains(debug_of(server, "viewer3", "server"), "ui.ShowTo"),
          "the server opens no documents: " + debug_of(server, "viewer3", "server"));
}

constexpr const char* former_main = R"luau(
local ui = require('@openrts/ui')
local players = require('@openrts/players')
local ann = players.ByNick('Ann')
local form = ui.ShowTo(ann, 'ui/form.rml', { Track = 1 }, { Title = 'Бланк', Closable = false })
util.Debug('form', typeof(form) .. ' ' .. form.Player.Nick .. ' ' .. form.Model.Track)
form.Model.Track = 2
form.Model.Note = 'x'
form.Model.Track = 3
form.OnEvent:Connect(function(name, values, value) util.Debug('ev', name .. ' ' .. (values.track or '') .. ' ' .. value) end)
form.Closed:Connect(function() util.Debug('fclosed', 'yes') util.After(0, function() util.Debug('fvalid', tostring(IsValid(form))) end) end)
local f, why = ui.ShowTo(players.ByNick('Bob'), 'ui/form.rml')
util.Debug('bob', tostring(f) .. ' ' .. tostring(why))
)luau";

void test_stage3_forms(const fs::path& root) {
    const auto folder = root / "MODS_OPENRTS";
    write(folder / "former" / "mod.json5", manifest("former", "permissions: [\"players\"]"));
    write(folder / "former" / "server" / "main.luau", std::string(mod_prelude) + former_main);
    write(folder / "former" / "client" / "ui" / "form.rml", "<rml><body data-model=\"model\">{{Track}}</body></rml>");
    write(folder / "noperm" / "mod.json5", manifest("noperm"));
    write(folder / "noperm" / "server" / "main.luau", std::string(mod_prelude) +
                                                          "local ui = require('@openrts/ui')\nlocal players = require('@openrts/players')\n"
                                                          "local ok, e = pcall(function() ui.ShowTo(players.ByNick('Ann'), 'ui/form.rml') end)\n"
                                                          "util.Debug('perm', tostring(ok) .. ' ' .. tostring(e))\n");
    FakeWorld world;
    world.player_list = {{.id = 1, .nick = "Ann"}, {.id = 2, .nick = "Bob"}};
    FakeForms forms; // outlives the host
    mods::ModHost host(mods::Side::server);
    std::vector<std::string> journal;
    host.set_log([&journal](mods::LogLevel, const std::string& line) { journal.push_back(line); });
    host.set_world_data(&world);
    host.set_forms(&forms);
    Ticker2 ticker{host, world};
    host.load(mods::load_order(mods::server_mods(root, {"former", "noperm"})).mods, ticker.seen);
    std::string all;
    for (const auto& line : journal) all += line + "\n";
    check(debug_of(host, "former", "form") == "Form Ann 1", "ui.ShowTo: a form at the player: " + debug_of(host, "former", "form") + all);
    check(forms.open_forms.size() == 1 && forms.open_forms[1].player == 1 && forms.open_forms[1].mod == "former" && forms.open_forms[1].source == "client/ui/form.rml" &&
              forms.open_forms[1].title == "Бланк" && !forms.open_forms[1].closable && member_of(forms.open_forms[1].model, "Track") == "1" &&
              contains(forms.open_forms[1].document, "{{Track}}"),
          "the form's document, model and options to the server");
    check(contains(debug_of(host, "former", "bob"), "nil") && contains(debug_of(host, "former", "bob"), "нет такого игрока"),
          "a form refused: nil and why: " + debug_of(host, "former", "bob"));
    check(contains(debug_of(host, "noperm", "perm"), "false") && contains(debug_of(host, "noperm", "perm"), "players"),
          "no permission 'players': refused: " + debug_of(host, "noperm", "perm"));
    check(forms.updates.empty(), "the model's changes wait for the tick's outputs");
    ticker.tick();
    check(forms.updates.size() == 1 && contains(forms.updates[0].second, "Track: 3") && contains(forms.updates[0].second, "Note"),
          "the model's changes in one message, the latest value: " + (forms.updates.empty() ? std::string() : forms.updates[0].second));
    ticker.tick();
    check(forms.updates.size() == 1, "nothing changed: nothing sent");
    forms.replies.push_back({.form = 1, .player = 1, .name = "accept", .value = "1", .values = {{"track", "3"}}});
    ticker.tick();
    check(debug_of(host, "former", "ev") == "accept 3 1", "the player's click: OnEvent(name, values, value): " + debug_of(host, "former", "ev"));
    forms.replies.push_back({.form = 1, .player = 1, .closed = true});
    forms.open_forms.erase(1); // the server's forms forget it as they pass it on
    ticker.tick();
    check(debug_of(host, "former", "fclosed") == "yes", "the player closed it: Closed");
    ticker.tick();
    check(debug_of(host, "former", "fvalid") == "false", "a closed form's handle not valid: " + debug_of(host, "former", "fvalid"));
    std::string error;
    const bool made = host.run("former", "local ui = require('@openrts/ui')\nlocal players = require('@openrts/players')\n"
                                         "local f = ui.ShowTo(players.ByNick('Ann'), 'ui/form.rml')\nf:Close()",
                               "server/test.luau", error);
    check(made, "Form:Close: " + error);
    check(forms.closed.size() == 1 && forms.open_forms.empty(), "Form:Close: closed at the player");
    const bool another = host.run("former", "local ui = require('@openrts/ui')\nlocal players = require('@openrts/players')\n"
                                            "ui.ShowTo(players.ByNick('Ann'), 'ui/form.rml')",
                                  "server/test.luau", error);
    check(another, "another form: " + error);
    host.unload();
    check(forms.open_forms.empty() && forms.closed.size() == 2, "unloaded: its forms closed at the players");
}

// Stage 3's example: station_board's window shows what station_stats
// sends; its key shows it and asks the server, its buttons ask again and hide it.
void test_station_board(const fs::path& root) {
    const fs::path examples = fs::path(OPENRTS_SOURCE_DIR) / "sdk" / "mods" / "examples";
    const auto folder = root / "MODS_OPENRTS";
    std::error_code ignored;
    for (const char* id : {"station_stats", "station_board"}) {
        fs::remove_all(folder / id, ignored);
        fs::create_directories(folder / id);
        fs::copy(examples / id, folder / id, fs::copy_options::recursive);
    }
    FakeView view;
    mods::ModHost server(mods::Side::server), client(mods::Side::client);
    std::vector<std::string> journal;
    server.set_log([&journal](mods::LogLevel, const std::string& line) { journal.push_back("server: " + line); });
    client.set_log([&journal](mods::LogLevel, const std::string& line) { journal.push_back("client: " + line); });
    FakeWorld world;
    world.train_list = {fake_train(25, {1, 2})};
    world.train_list[0].speed = 5.0;
    world.player_list = {{.id = 7, .nick = "Ann"}};
    world.platform_list = {{.id = 3, .name = "Платформа 1", .station = "Станция", .length = 200.0, .place = mods::TrackPlace{5, 0.0, true, {}}}};
    server.set_world_data(&world);
    client.set_world_data(&world);
    std::vector<mods::NetMessage> to_client, to_server;
    server.set_net([&to_client](mods::NetMessage m) { to_client.push_back(std::move(m)); });
    client.set_net([&to_server](mods::NetMessage m) { to_server.push_back(std::move(m)); });
    const auto files = root / "station_board_files";
    server.set_storage({.server_files = files / "server", .save_folder = files / "save"});
    client.set_view(&view);
    Ticker2 ticker{server, world};
    server.load(mods::load_order(mods::server_mods(root, {"station_stats"})).mods, ticker.seen);
    mods::Snapshot frame;
    client.load(mods::load_order(mods::server_mods(root, {"station_stats", "station_board"})).mods, frame);
    const auto client_frame = [&]() {
        frame.tick += 1;
        client.frame(frame, 1.0 / 60.0);
    };
    const auto deliver = [&]() {
        for (auto& m : std::exchange(to_server, {})) {
            m.player = 7;
            server.receive(std::move(m));
        }
        ticker.tick();
        for (auto& m : std::exchange(to_client, {})) client.receive(std::move(m));
        client_frame();
    };
    // A stop at the platform counted.
    ticker.tick();
    world.train_list[0].speed = 0.0;
    for (int i = 0; i < 20 * 5; ++i) ticker.tick();
    world.train_list[0].speed = 5.0;
    ticker.tick();
    to_client.clear();
    std::string all;
    for (const auto& line : journal) all += line + "\n";
    {
        const auto status = client.status();
        const auto* board = status_of(status, "station_board");
        check(board && board->state == mods::ModState::running && board->errors.empty(), "station_board runs: " + (board ? errors_of(*board) : "") + all);
    }
    check(view.docs.size() == 1 && !view.docs[1].visible && view.docs[1].model["Empty"] == "true" && view.docs[1].spec.path == "client/ui/stats.rml",
          "station_board: its window opened hidden, its model given: " + std::to_string(view.docs.size()));
    check(view.keys["station_board/toggle"] == std::pair<std::string, std::string>{"Ctrl+Shift+I", "Окно статистики станций: показать / скрыть"},
          "station_board: its key with its label from locale/ru.json5");
    bool texts = false;
    for (const auto& [key, text] : view.docs[1].spec.texts) texts = texts || (key == "board.title" && text == "Статистика станций");
    check(texts, "station_board: the mod's texts given to its document for {{'key' | tr}}");
    // The key: the window shown, the summary asked and drawn.
    view.pressed.push_back("station_board/toggle");
    client_frame();
    check(view.docs[1].visible && to_server.size() == 1 && to_server[0].name == "station_stats/request", "station_board: the key shows it and asks the server");
    deliver();
    check(contains(view.docs[1].model["Stations"], "Станция") && view.docs[1].model["Empty"] == "false" && view.docs[1].model["Updated"].size() > 2,
          "station_board: the summary in its model: " + view.docs[1].model["Stations"]);
    // Its buttons: refresh asks again, close hides it.
    view.events.push_back({.document = 1, .name = "refresh"});
    client_frame();
    check(to_server.size() == 1 && to_server[0].name == "station_stats/request", "station_board: «Обновить сейчас» asks the server");
    view.events.push_back({.document = 1, .name = "close"});
    client_frame();
    check(!view.docs[1].visible, "station_board: «Закрыть окно» hides it");
    client.unload();
    server.unload();
    fs::remove_all(files, ignored);
}

// Stage 3's other example: station_auto's panel opens at a dispatcher, not
// at a player; its button turns the automation off and the panel shows it.
void test_station_auto(const fs::path& root) {
    const fs::path examples = fs::path(OPENRTS_SOURCE_DIR) / "sdk" / "mods" / "examples";
    const auto folder = root / "MODS_OPENRTS";
    std::error_code ignored;
    fs::remove_all(folder / "station_auto", ignored);
    fs::create_directories(folder / "station_auto");
    fs::copy(examples / "station_auto", folder / "station_auto", fs::copy_options::recursive);
    FakeWorld world;
    world.player_list = {{.id = 1, .nick = "Ann", .role = "dispatcher"}, {.id = 2, .nick = "Bob"}};
    FakeForms forms; // outlives the host
    mods::ModHost host(mods::Side::server);
    std::vector<std::string> journal;
    host.set_log([&journal](mods::LogLevel, const std::string& line) { journal.push_back(line); });
    host.set_world_data(&world);
    host.set_forms(&forms);
    Ticker2 ticker{host, world};
    host.load(mods::load_order(mods::server_mods(root, {"station_auto"})).mods, ticker.seen);
    for (int i = 0; i < 50; ++i) ticker.tick(); // its look every 2 s: no trains here
    std::string all;
    for (const auto& line : journal) all += line + "\n";
    {
        const auto status = host.status();
        const auto* mod = status_of(status, "station_auto");
        check(mod && mod->state == mods::ModState::running && mod->errors.empty(), "station_auto runs: " + (mod ? errors_of(*mod) : "") + all);
    }
    check(forms.open_forms.size() == 1 && forms.open_forms[1].player == 1 && forms.open_forms[1].source == "client/ui/panel.rml" &&
              forms.open_forms[1].title == "Автоматика станции Ильская" && member_of(forms.open_forms[1].model, "Enabled") == "true",
          "station_auto: its panel at the dispatcher alone: " + std::to_string(forms.open_forms.size()));
    forms.replies.push_back({.form = 1, .player = 1, .name = "toggle"});
    ticker.tick();
    ticker.tick();
    bool shown = false;
    for (const auto& [form, members] : forms.updates) shown = shown || (form == 1 && contains(members, "Enabled") && contains(members, "false") && contains(members, "выключена (Ann)"));
    std::string updates;
    for (const auto& [form, members] : forms.updates) updates += members + "\n";
    check(shown, "station_auto: its button turns it off, the panel shows it: " + updates);
    host.unload();
}

// --- the measurements of stage 1 ---------------------------------------------------------

double run_bench(mods::ModHost& host, const std::string& id, const char* source) {
    std::string error;
    const auto began = std::chrono::steady_clock::now();
    if (!host.run(id, source, "server/bench.luau", error)) std::cerr << "bench: " << error << '\n';
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count();
}

double run_bench(mods::ModHost& host, const std::string& id, const std::string& source) {
    return run_bench(host, id, source.c_str());
}

// --- calls across the border, both ways: Luau from C++ and C++ from Luau ---------------

int bench_add(lua_State* l) {
    lua_pushnumber(l, luaL_checknumber(l, 1) + luaL_checknumber(l, 2));
    return 1;
}

// A userdata's method by __namecall and the method's atom, as the mods' handles do.
int bench_namecall(lua_State* l) {
    int atom = -1;
    lua_namecallatom(l, &atom);
    if (atom != 1) luaL_error(l, "no such method");
    lua_pushnumber(l, luaL_checknumber(l, 2) + luaL_checknumber(l, 3));
    return 1;
}

double ms_since(const std::chrono::steady_clock::time_point began) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count();
}

int bare_native = 0; // functions given native code by bare_run

// Runs a chunk in a bare state (no sandbox, no time limit's hook); its ms.
double bare_run(lua_State* l, const std::string& source) {
    std::string error;
    const auto chunk = script::compile(source, "bench", error);
    if (!chunk) {
        std::cerr << "bench: " << error << '\n';
        return 0.0;
    }
    if (luau_load(l, "bench", chunk->bytecode.data(), chunk->bytecode.size(), 0) != 0) {
        std::cerr << "bench: " << lua_tostring(l, -1) << '\n';
        lua_pop(l, 1);
        return 0.0;
    }
    bare_native += script::compile_native(l);
    const auto began = std::chrono::steady_clock::now();
    if (lua_pcall(l, 0, 0, 0) != 0) {
        std::cerr << "bench: " << lua_tostring(l, -1) << '\n';
        lua_pop(l, 1);
    }
    return ms_since(began);
}

void bench_calls(const fs::path& root) {
    constexpr int n = 1000000;
    const std::string count = std::to_string(n);
    const auto ns = [n](const double ms) { return ms * 1e6 / n; };
    std::cout << "\ncalls across the border, " << n << " each (ns a call; the loop's own cost taken off where said):\n";

    // (1) Luau's own VM, bare: the floor.
    lua_State* l = luaL_newstate();
    luaL_openlibs(l);
    script::prepare_native(l);
    bare_native = 0;
    lua_callbacks(l)->useratom = [](lua_State*, const char* s, size_t) -> int16_t { return std::string_view(s) == "Add" ? 1 : -1; };
    lua_pushcfunction(l, bench_add, "add");
    lua_setglobal(l, "add");
    lua_newuserdata(l, 1);
    lua_createtable(l, 0, 1);
    lua_pushcfunction(l, bench_namecall, "__namecall");
    lua_setfield(l, -2, "__namecall");
    lua_setmetatable(l, -2);
    lua_setglobal(l, "obj");
    bare_run(l, "function luau_add(a, b) return a + b end");
    // Frozen globals, as every engine state has (luaL_sandbox): without a safe
    // environment Luau looks math.sqrt up every time instead of its fast call.
    luaL_sandbox(l);
    const std::string loop = "local s = 0 for i = 1, " + count + " do ";
    bare_run(l, loop + "s += i + 1 end");
    const double empty = bare_run(l, loop + "s += i + 1 end");
    bare_run(l, loop + "s += add(i, 1) end");
    const double c_fn = bare_run(l, loop + "s += add(i, 1) end");
    bare_run(l, loop + "s += obj:Add(i, 1) end");
    const double method = bare_run(l, loop + "s += obj:Add(i, 1) end");
    const double luau_fn = bare_run(l, "local function f(a, b) return a + b end " + loop + "s += f(i, 1) end");
    lua_getglobal(l, "luau_add");
    const int fn = lua_gettop(l);
    double sum = 0.0;
    auto began = std::chrono::steady_clock::now();
    for (int i = 0; i < n; ++i) {
        lua_pushvalue(l, fn);
        lua_pushnumber(l, i);
        lua_pushnumber(l, 1);
        if (lua_pcall(l, 2, 1, 0) != 0) break;
        sum += lua_tonumber(l, -1);
        lua_pop(l, 1);
    }
    const double pcall = ms_since(began);
    began = std::chrono::steady_clock::now();
    for (int i = 0; i < n; ++i) {
        lua_pushvalue(l, fn);
        lua_pushnumber(l, i);
        lua_pushnumber(l, 1);
        lua_call(l, 2, 1);
        sum += lua_tonumber(l, -1);
        lua_pop(l, 1);
    }
    const double call = ms_since(began);
    // Pure computing, no border: where native code shows.
    const std::string compute = "local s = 0.0 for i = 1, " + std::to_string(n * 10) + " do s += math.sqrt(i) * 0.5 + (i % 7) end";
    bare_run(l, compute);
    const double computing = bare_run(l, compute);
    const std::string sieve = "local n = 2000000 local p = table.create(n, true) local c = 0 "
                              "for i = 2, n do if p[i] then c += 1 for j = i * i, n, i do p[j] = false end end end";
    bare_run(l, sieve);
    const double sieving = bare_run(l, sieve);
    lua_close(l);
    std::cout << "bare Luau VM (" << bare_native << " functions given native code):\n"
              << "  pure Luau, 10M rounds of sqrt, *, %, +: " << computing << " ms\n"
              << "  pure Luau, a sieve of Eratosthenes to 2M (tables): " << sieving << " ms\n"
              << "  Luau -> C++, a C function add(i, 1): " << ns(c_fn - empty) << '\n'
              << "  Luau -> C++, a userdata's method obj:Add(i, 1) by __namecall: " << ns(method - empty) << '\n'
              << "  Luau -> Luau, a local function f(i, 1), for scale: " << ns(luau_fn - empty) << '\n'
              << "  C++ -> Luau, lua_pcall of a Luau function (2 numbers in, 1 out): " << ns(pcall) << '\n'
              << "  C++ -> Luau, lua_call of the same: " << ns(call) << '\n';

    // (2) The engine's sandboxed VM (train plugins): the time limit's hook and the error path.
    {
        script::Vm vm;
        std::string error;
        const auto chunk = script::compile("function luau_add(a, b) return a + b end", "bench", error);
        if (chunk && vm.run(*chunk, error)) {
            lua_State* t = vm.thread();
            began = std::chrono::steady_clock::now();
            for (int i = 0; i < n; ++i) {
                lua_getglobal(t, "luau_add");
                lua_pushnumber(t, i);
                lua_pushnumber(t, 1);
                if (!vm.call(2, 1, error)) break;
                sum += lua_tonumber(t, -1);
                lua_pop(t, 1);
            }
            std::cout << "sandboxed VM (script::Vm, as train plugins):\n  C++ -> Luau, Vm::call of a Luau function: " << ns(ms_since(began)) << '\n';
        } else {
            std::cerr << "bench: " << error << '\n';
        }
    }

    // (3) The mods' host: its sandbox, limits and accounting.
    write(root / "MODS_OPENRTS" / "callbench" / "mod.json5", manifest("callbench", "permissions: [\"time\"]"));
    write(root / "MODS_OPENRTS" / "callbench" / "server" / "main.luau", "return nil\n");
    mods::Limits limits;
    limits.call_ops = UINT64_MAX;
    limits.hang = std::chrono::minutes(10);
    limits.tick_average_ms = 1000.0;
    mods::ModHost host(mods::Side::server, limits);
    host.set_log([](mods::LogLevel, const std::string&) {});
    host.add_module("bench_api", [](lua_State* s) {
        lua_createtable(s, 0, 1);
        lua_pushcfunction(s, bench_add, "Add");
        lua_setfield(s, -2, "Add");
    });
    auto one = mods::load_order(mods::server_mods(root, {"callbench"}));
    host.load(std::move(one.mods), {});
    const std::string api = "local api = require(\"@openrts/bench_api\") local Add = api.Add ";
    run_bench(host, "callbench", api + loop + "s += i + 1 end");
    const double host_empty = run_bench(host, "callbench", api + loop + "s += i + 1 end");
    run_bench(host, "callbench", api + loop + "s += Add(i, 1) end");
    const double host_local = run_bench(host, "callbench", api + loop + "s += Add(i, 1) end");
    const double host_field = run_bench(host, "callbench", api + loop + "s += api.Add(i, 1) end");
    const std::string mod_compute = "local s = 0.0 for i = 1, " + std::to_string(n * 10) + " do s += math.sqrt(i) * 0.5 + (i % 7) end";
    run_bench(host, "callbench", mod_compute);
    const double host_compute = run_bench(host, "callbench", mod_compute);
    // C++ -> Luau as the engine does it: the slot fires time.Step to every handler.
    constexpr int slots = 10000;
    constexpr int handlers = 100;
    mods::Snapshot world;
    const auto run_slots = [&host, &world]() {
        const auto t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < slots; ++i) {
            ++world.tick;
            world.now += 0.05;
            host.slot(world, 0.05);
        }
        return ms_since(t0);
    };
    run_slots();
    const double slot_empty = run_slots();
    run_bench(host, "callbench",
              "local time = require(\"@openrts/time\") local n = 0 for k = 1, " + std::to_string(handlers) +
                  " do time.Step:Connect(function(dt) n += 1 end) end");
    run_slots();
    const double slot_full = run_slots();
    std::cout << "the mods' host (sandbox, limits, accounting):\n"
              << "  Luau -> C++, a module's function kept in a local, Add(i, 1): " << ns(host_local - host_empty) << '\n'
              << "  Luau -> C++, the same through the module's table, api.Add(i, 1): " << ns(host_field - host_empty) << '\n'
              << "  pure Luau in a mod, 10M rounds of sqrt, *, %, +: " << host_compute << " ms\n"
              << "  C++ -> Luau, time.Step to " << handlers << " handlers, " << slots << " slots: "
              << (slot_full - slot_empty) * 1e6 / (static_cast<double>(slots) * handlers) << " a handler's call; an empty slot "
              << slot_empty * 1e3 / slots << " us\n";
    if (sum < 0.0) std::cout << sum << '\n';
}

void bench_once(const fs::path& root) {
    write(root / "MODS_OPENRTS" / "bench" / "mod.json5", manifest("bench", "permissions: [\"world\"]"));
    const char* vectors = R"luau(
local a = Vector.new(1000000.5, 20, -2000000.25)
local d = Vector.new(0.5, 0, 0.25)
local s = 0
for i = 1, 200000 do
    local p = a + d * i
    s += p.X + p.Y + p.Z
    s += p:Length()
end
)luau";
    const char* reads = R"luau(
local a = Vector.new(1000000.5, 20, -2000000.25)
local s = 0
for i = 1, 1000000 do s += a.X + a.Y + a.Z end
)luau";
    const char* unpacks = R"luau(
local a = Vector.new(1000000.5, 20, -2000000.25)
local s = 0
for i = 1, 1000000 do
    local x, y, z = a:Unpack()
    s += x + y + z
end
)luau";
    for (const bool tables : {false, true}) {
        mods::use_table_vectors(tables);
        mods::Limits limits;
        limits.call_ops = UINT64_MAX;
    limits.hang = std::chrono::minutes(10);
        mods::ModHost host(mods::Side::server, limits);
        host.set_log([](mods::LogLevel, const std::string&) {});
        auto one = mods::load_order(mods::server_mods(root, {"bench"}));
        host.load(std::move(one.mods), {});
        run_bench(host, "bench", vectors);
        const double made = run_bench(host, "bench", vectors);
        const double read = run_bench(host, "bench", reads);
        const double unpacked = run_bench(host, "bench", unpacks);
        std::cout << "Vector as " << (tables ? "a table   " : "a userdata") << ": 200k (+, *, X+Y+Z, Length) " << made << " ms; 1M reads of X, Y, Z " << read
                  << " ms; 1M Unpack() " << unpacked << " ms\n";
    }
    mods::use_table_vectors(false);
    // Handles: 1000 objects, a field read and written each tick through the C __index.
    mods::Limits limits;
    limits.call_ops = UINT64_MAX;
    limits.hang = std::chrono::minutes(10);
    mods::ModHost host(mods::Side::server, limits);
    host.set_log([](mods::LogLevel, const std::string&) {});
    Objects objects;
    scene::Registry registry;
    scene::register_scene_components(registry);
    objects.light_type = registry.find("Light");
    for (std::uint64_t i = 1; i <= 1000; ++i) objects.lights[i].range = 10.0f;
    add_objects(host, objects);
    auto one = mods::load_order(mods::server_mods(root, {"bench"}));
    host.load(std::move(one.mods), {});
    const char* handles = R"luau(
local objects = require("@openrts/test_objects")
local list = {}
for i = 1, 1000 do list[i] = objects.Get(i) end
local s = 0
for round = 1, 100 do
    for _, h in list do s += h.Range + h.Id end
end
)luau";
    const char* own = R"luau(
local objects = require("@openrts/test_objects")
local list = {}
for i = 1, 1000 do list[i] = objects.Get(i) end
for round = 1, 100 do
    for _, h in list do h.Count = (h.Count or 0) + 1 end
end
)luau";
    // The same reads through an __index written in Luau over a plain table:
    // the least a Luau __index costs (its call and a table's lookup), no engine.
    const char* luau_index = R"luau(
local fields = { Range = 10 }
local meta = { __index = function(t, k) return fields[k] end }
local list = {}
for i = 1, 1000 do list[i] = setmetatable({ Id = i }, meta) end
local s = 0
for round = 1, 100 do
    for _, h in list do s += h.Range + h.Id end
end
)luau";
    run_bench(host, "bench", handles);
    const double fields = run_bench(host, "bench", handles);
    const double tables = run_bench(host, "bench", own);
    run_bench(host, "bench", luau_index);
    const double in_luau = run_bench(host, "bench", luau_index);
    std::cout << "the same reads, an __index in Luau over a plain table (no engine): " << in_luau << " ms\n";
    std::cout << "handles, C __index: 100 rounds over 1000 handles, Range + Id " << fields << " ms (" << fields * 1e6 / 200000.0
              << " ns a read); the own table's field read and written " << tables << " ms\n";
    bench_calls(root);
}

// Everything twice: Luau's interpreter, then its native code (as the game runs it).
void bench(const fs::path& root) {
    std::cout << "native code supported: " << (script::native_supported() ? "yes" : "no") << '\n';
    const std::pair<script::NativeMode, const char*> modes[] = {
        {script::NativeMode::off, "interpreter only (OPENRTS_LUAU_NATIVE=0)"},
        {script::NativeMode::worth_it, "native code, the functions Luau thinks worth it (the default)"},
        {script::NativeMode::all, "native code, every function (OPENRTS_LUAU_NATIVE=all)"},
    };
    for (const auto& [mode, what] : modes) {
        script::set_native_mode(mode);
        std::cout << "\n===== " << what << " =====\n";
        bench_once(root);
    }
    script::set_native_mode(script::NativeMode::worth_it);
}

// --- stage 5: train plugins in Luau ----------------------------------------------------

// A cab for the plugins' tests: the example's names.
formats::CabDescription plugin_cab() {
    formats::CabDescription cab;
    const auto add = [&cab](const std::uint32_t id, const char* name, const std::uint32_t states, const std::uint32_t initial) {
        formats::CabSwitch s;
        s.id = id;
        s.name = name;
        s.num_states = states;
        s.initial_state = initial;
        cab.switches.push_back(s);
    };
    add(0, "C_MAIN", 6, 0);
    add(1, "C_REVERSER", 3, 1);
    add(2, "K_GV", 2, 1);
    add(3, "K_PANTO", 2, 1);
    add(4, "C_BRAKE", 2, 0);
    formats::CabDisplay ammeter;
    ammeter.id = 0;
    ammeter.name = "AMMETER";
    formats::CabDisplay lamp;
    lamp.id = 1;
    lamp.name = "L_GV";
    cab.displays = {ammeter, lamp};
    return cab;
}

formats::WagonDefinition plugin_engine() {
    formats::WagonDefinition d;
    d.name = "TestLoco";
    d.mass = 90000.0f;
    d.engine.emplace();
    d.engine->kind = formats::EngineKind::electric;
    d.engine->num_axles = 4;
    d.engine->parameters.push_back({.name = "testforce", .value = 250.0f});
    return d;
}

// The plugins' limits in the tests: the Scripts window's copy every step.
trainplugin::ScriptLimits plugin_limits() {
    trainplugin::ScriptLimits limits;
    limits.status_s = 0.0;
    return limits;
}

std::vector<std::string> plugin_journal;

// The car's default module in the tests: it pulls 123 N.
struct TestFallback final : simulation::CarModule {
    [[nodiscard]] std::string_view name() const override { return "keyboard"; }
    void step(double, const simulation::EngineInputs&, simulation::EngineDemands& demands) override {
        demands = {};
        demands.force = 123.0f;
    }
};

std::string plugin_value(const std::string& file_part, const std::string& name) {
    for (const auto& p : trainplugin::script_plugins()) {
        if (!contains(p.file, file_part)) continue;
        for (const auto& [n, v] : p.values)
            if (n == name) return v;
    }
    return {};
}

std::optional<trainplugin::ScriptPluginStatus> plugin_status(const std::string& file_part) {
    for (const auto& p : trainplugin::script_plugins())
        if (contains(p.file, file_part)) return p;
    return std::nullopt;
}

// What the Scripts window says of every plugin (the failed checks' detail).
std::string plugins_said() {
    std::string out;
    for (const auto& p : trainplugin::script_plugins()) {
        out += "\n  " + p.file + ": steps " + std::to_string(p.steps) + ", skipped " + std::to_string(p.skipped) + ", " + std::to_string(p.step_ms) +
               " ms" + (p.failed ? ", failed: " + p.error : "");
        for (const auto& [n, v] : p.values) out += "; " + n + "=" + v;
        for (const auto& line : p.lines) out += " | " + line;
    }
    return out;
}

struct PluginBench {
    std::shared_ptr<core::Vfs> vfs = std::make_shared<core::Vfs>();
    formats::CabDescription cab = plugin_cab();
    formats::WagonDefinition engine = plugin_engine();
    fs::path folder;

    explicit PluginBench(const fs::path& root) : folder(root) {
        fs::create_directories(folder);
        vfs->mount_directory(folder);
        vfs->build_index();
    }
    void put(const std::string& name, const std::string& text) {
        write(folder / "TRAINS" / "TRAINSET" / "Test" / name, text);
        (void)vfs->rescan_all();
    }
    std::unique_ptr<trainplugin::NativeLocomotive> load(const std::string& name, std::string& error) {
        const auto path = core::VirtualPath::parse("TRAINS/TRAINSET/Test/" + name);
        return trainplugin::NativeLocomotive::load_script(vfs, *path, engine, &cab, &error);
    }
};

void test_stage5_plugin(const fs::path& root) {
    trainplugin::set_script_limits(plugin_limits());
    trainplugin::set_script_log([](const std::string& line) { plugin_journal.push_back(line); });
    PluginBench bench(root / "plugin_api");
    bench.put("lib/h.luau", "return { k = 1000 }\n");
    bench.put("logic.luau", R"(
local h = require("lib/h")
local count = 0
function OnInit()
	Cab:SetSwitch("K_GV", 0)
	Debug("init", Loco.Name .. " " .. Loco.Kind .. " " .. Loco.Mass .. " " .. Param("TestForce", 1) .. " " .. Param("Missing", 7) .. " " .. Loco.Axles)
end
function OnSwitchRequest(name, from, to)
	if name == "K_GV" and to == 1 then return Cab:Switch("C_MAIN") == 0 end
	if name == "C_BRAKE" then return nil end
	return true
end
function OnSwitched(name, previous)
	Debug("switched", name .. " " .. previous .. "->" .. Cab:Switch(name))
	Sound:Post(7, true)
	Sound:Post(8)
end
function OnStep(dt)
	count += 1
	Debug("wire", Train:Wire(1))
	Train:SetWire(1, count)
	Engine.Force = Cab:Switch("C_MAIN") * h.k
	Engine.Pantographs = 3
	Engine.MainSwitch = Cab:Switch("K_GV") == 1
	Engine.Equalising = 4.5
	Cab:Display("AMMETER").Value = Engine.Force / 10
	Cab:Display("L_GV").State = 2
	Debug("count", count)
	Debug("acceleration", Loco.Acceleration)
	if Loco.Speed > 30 then ShowMessage("fast") end
	if Loco.Speed > 40 then Loco.Speed = 1 end
	print("step", count)
end
function OnSave() return { count = count, list = { 1, 2, 3 }, nested = { a = "x" } } end
function OnLoad(data) count = data.count + 1000; Debug("loaded", data.nested.a .. #data.list) end
)");
    std::string error;
    auto loco = bench.load("logic.luau", error);
    check(loco != nullptr, "a Luau plugin loads: " + error);
    if (!loco) return;
    loco->set_fallback(std::make_unique<TestFallback>());
    check(plugin_value("logic.luau", "init") == "TestLoco electric 90000 250 7 4", "OnInit sees Loco and Param: " + plugin_value("logic.luau", "init"));
    auto& controls = loco->cab().controls();
    check(controls[2].state == 0.0f, "OnInit's Cab:SetSwitch moved K_GV");
    simulation::EngineInputs inputs{.speed = 0.0f, .train_pipe = 5.0f, .main_reservoir = 8.0f};
    simulation::EngineDemands demands;
    loco->step(0.05, inputs, demands);
    check(plugin_value("logic.luau", "wire").empty() || plugin_value("logic.luau", "wire") == "0", "a wire reads 0 at first");
    // A refusal, a move, OnSwitched.
    check(loco->operate(0, 2.0f), "C_MAIN moves");
    loco->step(0.05, inputs, demands);
    check(!loco->operate(2, 1.0f), "K_GV refused past notch 0 (OnSwitchRequest false)");
    check(loco->operate(4, 1.0f), "a handler that returns nothing lets the control move");
    loco->step(0.05, inputs, demands);
    check(controls[0].state == 2.0f, "C_MAIN got there");
    loco->step(0.05, inputs, demands);
    check(demands.force == 2000.0f, "Engine.Force reaches the demands: " + std::to_string(demands.force));
    check(loco->outputs().pantographs == 3 && demands.equalising == 4.5f, "Engine's fields reach the outputs");
    check(plugin_value("logic.luau", "switched") == "C_BRAKE 0->1", "OnSwitched with the previous state: " + plugin_value("logic.luau", "switched"));
    check(loco->cab().indicators()[0].value == 200.0f && loco->cab().indicators()[1].state == 2, "Cab:Display's Value and State");
    const auto cab_sounds = loco->take_sounds(true);
    const auto outside = loco->take_sounds(false);
    check(!cab_sounds.empty() && cab_sounds.front() == 7 && !outside.empty() && outside.front() == 8, "Sound:Post in the cab and outside");
    check(plugin_value("logic.luau", "wire") == "3", "a wire read sees the step before: " + plugin_value("logic.luau", "wire"));
    // Loco.Acceleration from the speed's change.
    inputs.speed = 1.0f;
    loco->step(0.5, inputs, demands);
    check(plugin_value("logic.luau", "acceleration") == "2", "Loco.Acceleration: " + plugin_value("logic.luau", "acceleration") + plugins_said());
    // ShowMessage to the crew.
    inputs.speed = 35.0f;
    loco->step(0.05, inputs, demands);
    const auto messages = loco->take_messages();
    check(messages.size() == 1 && messages.front() == "fast", "ShowMessage reaches the crew");
    const auto status = plugin_status("logic.luau");
    check(status && !status->lines.empty() && contains(status->lines.back(), "step"), "print lines kept for the Scripts window");
    check(status && status->memory > 0 && status->memory <= status->memory_limit && status->steps >= 6, "its memory and steps counted");
    // A saved game: OnSave's data, OnLoad on another plugin.
    simulation::StateWriter out;
    loco->save(out, "car0.");
    auto second = bench.load("logic.luau", error);
    check(second != nullptr, "a second plugin of the same file");
    if (second) {
        second->restore(simulation::StateReader(out.text()), "car0.");
        check(plugin_value("logic.luau", "loaded") == "x3", "OnLoad gets OnSave's data: " + plugin_value("logic.luau", "loaded"));
        second.reset();
    }
    // Its file changed: read anew, OnSave's data handed to the new one.
    bench.put("logic.luau", R"(
local count = 0
function OnStep(dt) count += 1; Engine.Force = 5; Debug("new", count) end
function OnLoad(data) count = data.count; Debug("handed", data.count) end
)");
    std::this_thread::sleep_for(std::chrono::milliseconds(1100));
    loco->step(0.05, inputs, demands);
    check(demands.force == 5.0f, "the new file drives after its change: " + std::to_string(demands.force));
    check(!plugin_value("logic.luau", "handed").empty(), "OnLoad got the old one's OnSave");
    check(plugin_status("logic.luau") && plugin_status("logic.luau")->reloads == 1, "one reload counted");
    // A file that does not compile: the old one goes on.
    bench.put("logic.luau", "function OnStep( end\n");
    std::this_thread::sleep_for(std::chrono::milliseconds(1100));
    loco->step(0.05, inputs, demands);
    const auto kept = plugin_status("logic.luau");
    check(demands.force == 5.0f && kept && !kept->failed && contains(kept->error, "logic.luau:1"), "a broken file is not taken: " + (kept ? kept->error : ""));
    // An error: the fallback drives (the read-only Loco written).
    bench.put("logic.luau", "function OnStep() if Loco.Speed > 40 then Loco.Speed = 1 end end\n");
    auto third = bench.load("logic.luau", error);
    check(third != nullptr, "the third file loads");
    if (third) {
        third->set_fallback(std::make_unique<TestFallback>());
        inputs.speed = 45.0f;
        third->step(0.05, inputs, demands);
        check(third->failed() && demands.force == 123.0f, "an error stops the plugin: the default module drives" + plugins_said());
        check(contains(third->failure(), "logic.luau:1") && contains(third->failure(), "Loco.Speed"), "the error names the file, the line and the field: " + third->failure());
        const auto told = third->take_messages();
        check(!told.empty(), "the crew is told it stopped");
    }
    // Unknown names list the cab's.
    bench.put("names.luau", "function OnStep() Cab:Switch(\"NO_SUCH\") end\n");
    auto fourth = bench.load("names.luau", error);
    if (fourth) {
        fourth->step(0.05, inputs, demands);
        check(fourth->failed() && contains(fourth->failure(), "NO_SUCH") && contains(fourth->failure(), "C_MAIN, C_REVERSER"),
              "an unknown control lists the cab's: " + fourth->failure());
    }
    // StepRate: sub-steps.
    bench.put("rate.luau", "StepRate = 100\nlocal n = 0\nfunction OnStep(dt) n += 1; Debug(\"n\", n); Debug(\"dt\", dt) end\n");
    auto fifth = bench.load("rate.luau", error);
    if (fifth) {
        fifth->step(0.05, inputs, demands);
        check(plugin_value("rate.luau", "n") == "5" && plugin_value("rate.luau", "dt") == "0.01", "StepRate: 5 sub-steps of 0.01 s: " + plugin_value("rate.luau", "n"));
    }
    // Errors at load: a file that is not there, one that does not compile, a require outside.
    check(!bench.load("missing.luau", error) && !error.empty(), "a missing file is said");
    bench.put("syntax.luau", "local x = \n");
    check(!bench.load("syntax.luau", error) && contains(error, "syntax.luau:"), "a syntax error names the file: " + error);
    bench.put("outside.luau", "local x = require(\"../../secret\")\n");
    check(!bench.load("outside.luau", error) && contains(error, "secret"), "require outside the plugin's folder refused: " + error);
    bench.put("track.luau", "function OnInit() Track:Items(100) end\n");
    check(!bench.load("track.luau", error) && contains(error, "Track:Items"), "Track:Items says it comes later: " + error);
    check(trainplugin::NativeLocomotive::is_script("a/logic.LUAU") && !trainplugin::NativeLocomotive::is_script("cab/my.dll"), "is_script by the extension");
}

// Misbehaving train plugins (§1.6): none holds up the step past its call's
// limit or takes memory past its VM's.
void test_plugin_misbehaving(const fs::path& root) {
    auto limits = plugin_limits();
    limits.call_ops = 400'000;
    limits.start_ops = 4'000'000;
    trainplugin::set_script_limits(limits);
    PluginBench bench(root / "plugin_bad");
    simulation::EngineInputs inputs{.speed = 0.0f, .train_pipe = 5.0f, .main_reservoir = 8.0f};
    simulation::EngineDemands demands;
    std::string error;
    const auto timed = [&](trainplugin::NativeLocomotive& loco, const int steps) {
        const auto start = std::chrono::steady_clock::now();
        for (int i = 0; i < steps; ++i) loco.step(0.02, inputs, demands);
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    };
    // The limits themselves are checked on every run. A bound on the real
    // time a whole scenario took depends on the machine's load too (the
    // tests run eight at once): only that bound may take another attempt.
    constexpr int attempts = 3;
    // (1) An endless loop; (2) one with a pcall inside.
    for (const auto& [name, text] : std::vector<std::pair<std::string, std::string>>{
             {"loop.luau", "function OnStep() while true do end end\n"},
             {"loop_pcall.luau", "function OnStep() while true do pcall(function() while true do end end) end end\n"}}) {
        bench.put(name, text);
        double ms = 0.0;
        for (int attempt = 0; attempt < attempts; ++attempt) {
            auto loco = bench.load(name, error);
            check(loco != nullptr, name + " loads");
            if (!loco) break;
            loco->set_fallback(std::make_unique<TestFallback>());
            ms = timed(*loco, 5);
            check(loco->failed(), name + ": stopped at its call's limit");
            check(demands.force == 123.0f, name + ": the default module drives");
            if (ms < 200.0) break;
        }
        check(ms < 200.0, name + ": stopped in time, " + std::to_string(ms) + " ms for 5 steps");
        std::cout << "train plugins: " << name << " stopped, 5 steps in " << ms << " ms\n";
    }
    // (3) Its memory filled: an error past 8 MB, never more (every step run:
    // the average's skipping would slow the filling down).
    // The call's time limit is (1) and (2)'s: here it is out of the way, a
    // step near the memory limit is long by the collector alone, and longer
    // on a loaded machine.
    auto every_step = limits;
    every_step.step_average_ops = 1e18;
    every_step.call_ops = UINT64_MAX;
    every_step.step_cpu_ms = every_step.step_cpu_most_ms = 1e9;
    every_step.hang = std::chrono::minutes(1);
    trainplugin::set_script_limits(every_step);
    bench.put("memory.luau", "local t = {}\nfunction OnStep() for i = 1, 20000 do t[#t + 1] = string.rep(\"x\", 100) .. i end Debug(\"n\", #t) end\n");
    if (auto loco = bench.load("memory.luau", error)) {
        std::size_t most = 0;
        for (int i = 0; i < 50 && !loco->failed(); ++i) {
            loco->step(0.02, inputs, demands);
            if (const auto s = plugin_status("memory.luau")) most = std::max(most, s->memory);
        }
        check(loco->failed() && most <= limits.memory, "memory.luau: stopped at its memory, at most " + std::to_string(most >> 10) + " KB");
        check(contains(loco->failure(), "8") && !contains(loco->failure(), "лимит операций") && !contains(loco->failure(), "operations limit") &&
                  !contains(loco->failure(), "завис") && !contains(loco->failure(), "hung"),
              "the failure says its memory: " + loco->failure());
        std::cout << "train plugins: memory.luau stopped at " << (most >> 10) << " KB of " << (limits.memory >> 10) << '\n';
    }
    // (4) Garbage, 1 MB a step: collected, it runs on.
    bench.put("garbage.luau", "function OnStep() for i = 1, 2000 do local s = string.rep(\"y\", 500) .. i end end\n");
    if (auto loco = bench.load("garbage.luau", error)) {
        for (int i = 0; i < 40; ++i) loco->step(0.02, inputs, demands);
        const auto s = plugin_status("garbage.luau");
        check(!loco->failed() && s && s->memory <= limits.memory, "garbage.luau: collected, runs on: " + loco->failure());
        std::cout << "train plugins: garbage.luau at " << (s ? s->memory >> 10 : 0) << " KB after 40 MB made\n";
    }
    trainplugin::set_script_limits(limits);
    // (5) Legal but slow (0.6 ms a step): steps skipped, the average held.
    // Its steps' average is of operations (Luau's safe points, counted): the
    // same steps are skipped whatever the machine and its load. 60 000 loop
    // rounds a step against 10 000 on average: run twice, the same steps
    // skipped; the second time every step is held up 2 ms outside the plugin.
    bench.put("slow.luau", "function OnStep() local x = 0 for i = 1, 60000 do x += i end end\n");
    {
        std::uint64_t skipped[2]{}, steps[2]{};
        double ops = 0.0;
        for (int run = 0; run < 2; ++run) {
            auto loco = bench.load("slow.luau", error);
            check(loco != nullptr, "slow.luau loads");
            if (!loco) break;
            for (int i = 0; i < 400; ++i) {
                loco->step(0.02, inputs, demands);
                if (run == 1 && i % 40 == 0) std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }
            const auto s = plugin_status("slow.luau");
            skipped[run] = s ? s->skipped : 0;
            steps[run] = s ? s->steps : 0;
            ops = s ? s->step_ops : 0.0;
            check(!loco->failed() && s && s->skipped > 150, "slow.luau: its steps skipped: " + std::to_string(skipped[run]));
        }
        check(skipped[0] == skipped[1] && steps[0] == steps[1] && skipped[0] + steps[0] == 400,
              "slow.luau: the same steps skipped in both runs: " + std::to_string(skipped[0]) + " and " + std::to_string(skipped[1]));
        std::cout << "train plugins: slow.luau " << skipped[0] << " of 400 steps skipped in each of two runs, " << ops << " operations a step on average\n";
    }
    // The processor's time is a guard apart: over its average a warning and
    // no step skipped; far over it the plugin is stopped.
    bench.put("load.luau", "function OnStep() local x = 0 for i = 1, 2000 do x += i end end\n");
    {
        auto guard = limits;
        guard.step_cpu_ms = 1e-7;
        trainplugin::set_script_limits(guard);
        plugin_journal.clear();
        auto loco = bench.load("load.luau", error);
        check(loco != nullptr, "load.luau loads");
        if (loco) {
            for (int i = 0; i < 100; ++i) loco->step(0.02, inputs, demands);
            const auto s = plugin_status("load.luau");
            bool warned = false;
            for (const auto& line : plugin_journal) warned = warned || contains(line, "load.luau") && (contains(line, "нагружает") || contains(line, "loads the game"));
            check(!loco->failed() && s && s->skipped == 0 && s->steps == 100 && warned,
                  "load.luau: over the processor's time on average: a warning, every step run: " + std::to_string(s ? s->skipped : 0) + " skipped");
            std::cout << "train plugins: load.luau " << (s ? s->step_ops : 0.0) << " operations, " << (s ? s->step_ms * 1000.0 : 0.0)
                      << " µs of the processor a step on average\n";
        }
        guard.step_cpu_most_ms = 1e-7;
        trainplugin::set_script_limits(guard);
        loco = bench.load("load.luau", error);
        if (loco) {
            for (int i = 0; i < 5; ++i) loco->step(0.02, inputs, demands);
            check(loco->failed() && (contains(loco->failure(), "процессорного") || contains(loco->failure(), "processor")),
                  "load.luau: far over the processor's time: stopped: " + loco->failure());
        }
        // The watchdog: a call that hangs past its real time, its operations not limited.
        guard = limits;
        guard.call_ops = UINT64_MAX;
        guard.hang = std::chrono::milliseconds(30);
        trainplugin::set_script_limits(guard);
        loco = bench.load("loop.luau", error);
        if (loco) {
            const auto start = std::chrono::steady_clock::now();
            loco->step(0.02, inputs, demands);
            const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
            check(loco->failed() && (contains(loco->failure(), "завис") || contains(loco->failure(), "hung")) && ms >= 25.0 && ms < 2000.0,
                  "loop.luau: the watchdog stops a call that hangs: " + std::to_string(ms) + " ms: " + loco->failure());
        }
        trainplugin::set_script_limits(limits);
    }
    // (6) Floods: messages, sounds, lines.
    bench.put("flood.luau", "function OnStep() for i = 1, 1000 do ShowMessage(\"m\" .. i); Sound:Post(1); print(\"line\", i) end end\n");
    if (auto loco = bench.load("flood.luau", error)) {
        loco->step(0.02, inputs, demands);
        const auto sounds = loco->take_sounds(false);
        const auto said = loco->take_messages();
        check(sounds.size() == 64 && said.size() <= 10 && !loco->failed(), "flood.luau: 64 sounds, at most 10 messages: " + std::to_string(sounds.size()) + ", " + std::to_string(said.size()));
        std::size_t written = 0;
        for (const auto& line : plugin_journal) written += contains(line, "flood.luau] line") ? 1 : 0;
        check(written <= 200, "flood.luau: at most 200 lines to the journal: " + std::to_string(written));
    }
    // (7) A main file that never ends; (8) an OnInit that errs.
    bench.put("endless.luau", "while true do end\n");
    double ms = 0.0;
    for (int attempt = 0; attempt < attempts; ++attempt) {
        const auto start = std::chrono::steady_clock::now();
        check(!bench.load("endless.luau", error), "endless.luau: not loaded");
        ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        if (ms < 400.0) break;
    }
    check(ms < 400.0, "endless.luau: stopped at the start's limit: " + std::to_string(ms) + " ms");
    bench.put("init.luau", "function OnInit() error(\"broken\") end\n");
    check(!bench.load("init.luau", error) && contains(error, "broken"), "an OnInit's error stops the load: " + error);
    trainplugin::set_script_limits(plugin_limits());
}

// Stage 5's example: the teaching locomotive.
void test_example_simple_loco() {
    trainplugin::set_script_limits(plugin_limits());
    const fs::path examples = fs::path(OPENRTS_SOURCE_DIR) / "sdk" / "mods" / "examples" / "simple_loco";
    auto vfs = std::make_shared<core::Vfs>();
    vfs->mount_directory(examples);
    vfs->build_index();
    const auto cab = plugin_cab();
    const auto engine = plugin_engine();
    std::string error;
    auto loco = trainplugin::NativeLocomotive::load_script(vfs, *core::VirtualPath::parse("TRAINS/TRAINSET/openRTS_SimpleLoco/logic.luau"), engine, &cab, &error);
    check(loco != nullptr, "simple_loco loads: " + error);
    if (!loco) return;
    loco->set_fallback(std::make_unique<TestFallback>());
    auto& c = loco->cab().controls();
    check(c[2].state == 0.0f && c[3].state == 0.0f, "simple_loco: a cold locomotive at the start");
    simulation::EngineInputs inputs{.speed = 0.0f, .train_pipe = 5.0f, .main_reservoir = 8.0f};
    simulation::EngineDemands demands;
    const auto steps = [&](const int n) {
        for (int i = 0; i < n; ++i) loco->step(0.05, inputs, demands);
    };
    check(loco->operate(3, 1.0f), "the pantograph goes up");
    steps(2);
    check(loco->operate(0, 1.0f), "notch 1");
    steps(2);
    check(!loco->operate(2, 1.0f), "the main switch refused past notch 0");
    check(loco->operate(0, 0.0f), "notch 0");
    steps(2);
    check(loco->operate(2, 1.0f), "the main switch closes at notch 0");
    steps(2);
    const auto sounds = loco->take_sounds(true);
    check(!sounds.empty() && sounds.front() == 20, "the main switch's sound");
    check(loco->operate(1, 2.0f) && loco->operate(0, 3.0f), "forward, notch 3");
    steps(3);
    check(demands.force == 30000.0f && loco->outputs().main_switch == 1 && loco->outputs().pantographs == 1, "simple_loco pulls 3 notches: " + std::to_string(demands.force));
    check(loco->cab().indicators()[0].value == 300.0f && loco->cab().indicators()[1].state == 0, "its ammeter and lamp");
    inputs.speed = 10.0f;
    steps(1);
    check(!loco->operate(1, 1.0f), "the reverser refused while moving");
    // The teaching brake: vents the pipe.
    check(loco->operate(4, 1.0f), "the teaching brake applied");
    steps(2);
    check(demands.train_pipe_rate < 0.0f && demands.equalising == 3.5f, "the pipe vented (RTS's air), its valve at 3.5 atm (openRTS's)");
    inputs.speed = 30.0f;
    steps(1);
    const auto said = loco->take_messages();
    check(said.size() == 1, "the warning past 100 km/h");
    check(plugin_value("openRTS_SimpleLoco/logic.luau", "ГВ включался, раз") == "1", "its Debug values");
    simulation::StateWriter out;
    loco->save(out, "c.");
    check(contains(out.text(), "c.luau"), "simple_loco saves its count");
    check(!loco->failed(), "simple_loco ran without an error: " + loco->failure());
}

} // namespace

// --- stage 4: the world's objects and components ------------------------------------------

constexpr const char* barrier_class = R"luau(local util = require('@openrts/util')
COMPONENT.Label = "Шлагбаум"
COMPONENT.Version = 2
COMPONENT.Relevance = "Near"
COMPONENT.Radius = 500
COMPONENT.Fields = {
    Open = { Default = false, Label = "Открыт", Replicated = true },
    Angle = { Default = 0, Min = 0, Max = 90, Unit = "°", Replicated = true },
    Secret = { Default = "s" },
    Kind = { Default = "road", Choices = { "road", "rail" }, Replicated = "Initial" },
    Anchor = { Default = Vector.new(1, 2, 3), Replicated = true },
}
local ticks = 0
function COMPONENT:Start() util.Debug('start', self.Object.Name .. ' ' .. tostring(self.Angle)) end
function COMPONENT:Tick(dt) ticks += 1 util.Debug('ticks', ticks) end
function COMPONENT:FieldChanged(name, old) util.Debug('changed', name .. ' ' .. tostring(old) .. ' ' .. tostring(self[name])) end
function COMPONENT:Destroy() util.Debug('destroy', self.Object.Name) end
function COMPONENT:Save() return { ticks = ticks } end
function COMPONENT:Load(data) util.Debug('load', tostring(data.ticks > 0)) end
function COMPONENT:Toggle() return not self.Open end
)luau";

void test_stage4_objects(const fs::path& root) {
    const auto folder = root / "MODS_OPENRTS";
    write(folder / "barrier" / "mod.json5", manifest("barrier", "permissions: [\"world\"]"));
    write(folder / "barrier" / "components" / "Barrier.luau", barrier_class);
    write(folder / "barrier" / "server" / "main.luau", std::string(mod_prelude) + "local world = require('@openrts/world')\n");
    write(folder / "barrier" / "client" / "main.luau", std::string(mod_prelude) + "local world = require('@openrts/world')\n");
    mods::ModHost server(mods::Side::server), client(mods::Side::client);
    std::string journal;
    server.set_log([&journal](mods::LogLevel, const std::string& line) { journal += line + "\n"; });
    client.set_log([&journal](mods::LogLevel, const std::string& line) { journal += line + "\n"; });
    FakeWorld world;
    world.player_list = {{.id = 7, .nick = "Ann", .position = mods::Point{0, 0, 0}}};
    server.set_world_data(&world);
    std::size_t bodies = 0, bytes = 0;
    server.set_objects_out([&](const std::uint64_t player, std::string body) {
        check(player == 7, "world objects to Ann");
        ++bodies;
        bytes += body.size();
        client.receive_objects(std::move(body));
    });
    Ticker2 ticker{server, world};
    server.load(mods::load_order(mods::server_mods(root, {"barrier"})).mods, ticker.seen);
    mods::Snapshot frame;
    client.load(mods::load_order(mods::server_mods(root, {"barrier"})).mods, frame);
    const auto client_frame = [&] {
        frame.tick += 1;
        client.frame(frame, 1.0 / 60.0);
    };
    const auto prelude = std::string(mod_prelude) + "local world = require('@openrts/world')\nlocal components = require('@openrts/components')\n";
    std::string error;
    const auto on_server = [&](const std::string& code, const std::string& what) {
        error.clear();
        check(server.run("barrier", prelude + code, "server/test.luau", error), what + ": " + error);
    };
    const auto on_client = [&](const std::string& code, const std::string& what) {
        error.clear();
        check(client.run("barrier", prelude + code, "client/test.luau", error), what + ": " + error);
    };
    // (1) The class: described as the engine's are, its short name and its full one.
    on_server("local d = components.Describe('barrier/Barrier')\n"
              "local names = {}\nfor _, f in d.Fields do table.insert(names, f.Name .. ':' .. f.Kind) end\n"
              "util.Debug('describe', d.Label .. ' ' .. table.concat(names, ' ') .. ' ' .. table.concat(d.Methods, ' '))\n"
              "util.Debug('types', tostring(table.find(components.Types(), 'barrier/Barrier') ~= nil))\n",
              "components.Describe");
    const auto described = debug_of(server, "barrier", "describe");
    check(contains(described, "Шлагбаум") && contains(described, "Angle:real") && contains(described, "Kind:choice") &&
              contains(described, "Anchor:vector") && contains(described, "Toggle"),
          "the class described: " + described);
    check(debug_of(server, "barrier", "types") == "true", "the class among the types");
    // (2) world.Create: a command applied in phase 1, its Result the object;
    // Start the slot after, with the fields given.
    on_server("local c = world.Create('gate', { Position = Vector.new(100, 0, 50), Rotation = vector.create(0, 90, 0), Tags = { 'gate' },\n"
              "  Components = { Barrier = { Angle = 10, Secret = 'x' }, Model = { File = 'barrier/gate.s' } } })\n"
              "c.Finished:Connect(function(ok, why) util.Debug('created', tostring(ok) .. ' ' .. (if c.Result then c.Result.Name else tostring(why))) end)\n"
              "util.Debug('before', #world.FindByName('gate'))\n",
              "world.Create");
    check(debug_of(server, "barrier", "before") == "0", "world.Create: nothing before phase 1");
    ticker.tick();
    ticker.tick();
    check(debug_of(server, "barrier", "created") == "true gate", "world.Create done: " + debug_of(server, "barrier", "created"));
    check(debug_of(server, "barrier", "start") == "gate 10", "Start with the fields given: " + debug_of(server, "barrier", "start"));
    check(server.object_count() == 1, "the server has the object");
    on_server("local g = world.FindByName('gate')[1]\n"
              "local b = g:Get('Barrier')\n"
              "util.Debug('found', tostring(world.Find(g.Id) ~= nil) .. ' ' .. #world.WithTag('gate') .. ' ' .. #world.WithComponent('barrier/Barrier') .. ' ' ..\n"
              "  #world.InRadius(Vector.new(100, 0, 60), 20) .. ' ' .. #world.InRadius(Vector.new(0, 0, 0), 20) .. ' ' .. tostring(g:HasTag('gate')) .. ' ' ..\n"
              "  b.Type .. ' ' .. tostring(b.Secret) .. ' ' .. tostring(b:Toggle()) .. ' ' .. g.Transform.Position.X .. ' ' .. math.round(g.Transform.Rotation.Y))\n",
              "world.Find…");
    check(debug_of(server, "barrier", "found") == "true 1 1 1 0 true barrier/Barrier x true 100 90", "the finds: " + debug_of(server, "barrier", "found"));
    // (3) The client has it (Near: Ann at 0, 0, 0 is within 500 m): the
    // replicated fields, not Secret; its Start there too.
    client_frame();
    check(client.object_count() == 1, "the client has the server's object: " + std::to_string(client.object_count()));
    on_client("local g = world.FindByName('gate')[1]\nlocal b = g:Get('Barrier')\n"
              "util.Debug('replica', tostring(b.Angle) .. ' ' .. tostring(b.Secret) .. ' ' .. b.Kind .. ' ' .. b.Anchor.Y .. ' ' .. g.Transform.Position.Z)\n",
              "the client reads the replica");
    check(debug_of(client, "barrier", "replica") == "10 s road 2 50", "replicated fields only: " + debug_of(client, "barrier", "replica"));
    check(debug_of(client, "barrier", "start") == "gate 10", "Start on the client: " + debug_of(client, "barrier", "start"));
    const auto drawn = client.drawn_objects();
    check(drawn.size() == 1 && drawn[0].model == "barrier/gate.s" && std::abs(drawn[0].position.x - 100.0) < 1e-9,
          "the model drawn at its place: " + std::to_string(drawn.size()));
    // A replica is the server's: a client's write is an error; Visual is the client's own.
    {
        error.clear();
        const bool wrote = client.run("barrier", prelude + "world.FindByName('gate')[1]:Get('Barrier').Open = true\n", "client/test.luau", error);
        check(!wrote && contains(error, "net"), "a client writes a replica: an error: " + error);
    }
    on_client("local g = world.FindByName('gate')[1]\ng.Visual.Offset = vector.create(0, 1, 0)\ng.Visual.Scale = vector.create(2, 2, 2)\n", "Visual");
    const auto moved = client.drawn_objects();
    check(moved.size() == 1 && std::abs(moved[0].position.y - 1.0) < 1e-6 && std::abs(moved[0].scale[0] - 2.0f) < 1e-6f,
          "Visual moves the drawing only: " + (moved.empty() ? std::string("none") : std::to_string(moved[0].position.y)));
    {
        error.clear();
        const bool wrote = server.run("barrier", prelude + "world.FindByName('gate')[1].Visual.Visible = false\n", "server/test.luau", error);
        check(!wrote, "Visual on the server: an error");
    }
    // (4) A field written on the server: a command; FieldChanged with the old
    // value on both sides; Initial fields not sent again.
    on_server("local b = world.FindByName('gate')[1]:Get('Barrier')\nb.Open = true\nb.Kind = 'rail'\nutil.Debug('open', tostring(b.Open))\n", "a field written");
    check(debug_of(server, "barrier", "open") == "false", "a field's write waits for phase 1");
    const auto bodies_before = bodies;
    ticker.tick();
    ticker.tick();
    check(contains(debug_of(server, "barrier", "changed"), "false") || contains(debug_of(server, "barrier", "changed"), "road"),
          "FieldChanged on the server: " + debug_of(server, "barrier", "changed"));
    check(bodies > bodies_before, "the change sent");
    client_frame();
    on_client("local b = world.FindByName('gate')[1]:Get('Barrier')\nutil.Debug('replica2', tostring(b.Open) .. ' ' .. b.Kind)\n", "the change read");
    check(debug_of(client, "barrier", "replica2") == "true road", "the change arrived, Initial kept: " + debug_of(client, "barrier", "replica2"));
    check(debug_of(client, "barrier", "changed") == "Open false true", "FieldChanged on the client: " + debug_of(client, "barrier", "changed"));
    // A wrong value: an error at the writer.
    {
        error.clear();
        const bool wrote = server.run("barrier", prelude + "world.FindByName('gate')[1]:Get('Barrier').Angle = 200\n", "server/test.luau", error);
        check(!wrote, "Angle 200 past Max 90: an error");
    }
    // (5) The client's own view objects: made at once, never sent.
    on_client("local c = world.Create('flag', { Position = Vector.new(1, 2, 3), Components = { Model = { File = 'x/flag.s' } } })\n"
              "util.Debug('own', c.Status .. ' ' .. c.Result.Name)\nc.Result.Name = 'flag2'\nutil.Debug('own2', c.Result.Name)\n",
              "a client's own object");
    check(debug_of(client, "barrier", "own") == "done flag" && debug_of(client, "barrier", "own2") == "flag2",
          "a client's object at once: " + debug_of(client, "barrier", "own") + " / " + debug_of(client, "barrier", "own2"));
    check(client.object_count() == 2 && client.drawn_objects().size() == 2, "the client has its own beside the server's");
    // A model of the mod's own files: "@<mod>/<path>", drawn from them; another mod's: not drawn.
    on_client("world.Create('own', { Components = { Model = { File = '@barrier/models/a.s' } } })\n"
              "world.Create('other', { Components = { Model = { File = '@nobody/models/a.s' } } })\n",
              "a mod's own model");
    {
        const auto with_own = client.drawn_objects();
        const auto own = std::find_if(with_own.begin(), with_own.end(), [](const auto& d) { return d.model == "@barrier/models/a.s"; });
        check(with_own.size() == 3 && own != with_own.end() && own->files != nullptr,
              "a mod's own model drawn from its files: " + std::to_string(with_own.size()));
    }
    on_client("for _, o in world.FindByName('own') do o:Destroy() end\nfor _, o in world.FindByName('other') do o:Destroy() end\n", "gone again");
    client_frame();
    // (6) Ticks: the server's in the slot, the client's every frame.
    const auto ticks_before = debug_of(server, "barrier", "ticks");
    ticker.tick();
    check(debug_of(server, "barrier", "ticks") != ticks_before, "Tick on the server");
    // (7) Near: Ann goes 3 km away, the object leaves her; back, it comes again.
    world.player_list[0].position = mods::Point{3000, 0, 0};
    for (int k = 0; k < 25; ++k) ticker.tick();
    client_frame();
    check(client.object_count() == 1, "out of Near: the server's object gone from the client: " + std::to_string(client.object_count()));
    check(debug_of(client, "barrier", "destroy") == "gate", "its Destroy on the client: " + debug_of(client, "barrier", "destroy"));
    world.player_list[0].position = mods::Point{0, 0, 0};
    for (int k = 0; k < 25; ++k) ticker.tick();
    client_frame();
    check(client.object_count() == 2, "back in Near: the object again: " + std::to_string(client.object_count()));
    on_client("util.Debug('again', world.FindByName('gate')[1]:Get('Barrier').Kind)\n", "Initial again");
    check(debug_of(client, "barrier", "again") == "rail", "whole again with its Initial fields: " + debug_of(client, "barrier", "again"));
    // (8) Reload: the components rebound (Save → Load), the object kept.
    {
        const auto r = server.reload("barrier");
        check(r.ok, "reload: " + r.why);
    }
    ticker.tick();
    check(server.object_count() == 1, "the object outlives its mod's reload");
    check(debug_of(server, "barrier", "load") == "true", "Load with what Save gave: " + debug_of(server, "barrier", "load"));
    // (9) Destroy: a command, Destroy the slot after, gone from the client.
    on_server("world.FindByName('gate')[1]:Destroy()\n", "Destroy");
    ticker.tick();
    ticker.tick();
    check(server.object_count() == 0, "destroyed on the server: " + std::to_string(server.object_count()));
    check(debug_of(server, "barrier", "destroy") == "gate", "Destroy called: " + debug_of(server, "barrier", "destroy"));
    client_frame();
    check(client.object_count() == 1, "gone from the client, its own kept: " + std::to_string(client.object_count()));
    // (10) The server leaves: its objects go, the client's own stay.
    on_server("world.Create('post', { Position = Vector.new(5, 0, 5) })\n", "one more");
    ticker.tick();
    client_frame();
    check(client.object_count() == 2, "one more from the server");
    client.server_objects_gone();
    client_frame();
    check(client.object_count() == 1, "the server gone: its objects with it");
    std::cout << "mods: world objects: " << bodies << " messages, " << bytes << " bytes to the client\n";
    server.unload();
    client.unload();

    // (11) The editor's catalog: the classes as the scenes' types, a scene
    // file with a mod's component written and read back.
    {
        mods::ComponentCatalog catalog(mods::load_order(mods::server_mods(root, {"barrier"})).mods);
        check(catalog.problems().empty(), "the catalog: " + (catalog.problems().empty() ? std::string() : catalog.problems().front()));
        scene::Registry registry;
        scene::register_scene_components(registry);
        catalog.register_types(registry);
        const auto* type = registry.find("barrier/Barrier");
        check(type != nullptr && catalog.label(*type) == "Шлагбаум", "the class a scene type with its label");
        if (type) {
            scene::Scene scene;
            auto& o = scene.create("gate");
            auto made = registry.make("barrier/Barrier");
            auto* c = made ? &o.add(std::move(made)) : nullptr;
            const auto* angle = type->find("angle");
            check(c && angle && angle->set(c->data(), reflect::Value{45.0}), "a field set in the editor");
            const auto text = scene::save_scene(scene);
            check(contains(text, "barrier/Barrier") && contains(text, "angle: 45"), "the scene file: " + text);
            const auto loaded = scene::load_scene(text, registry);
            const auto* back = loaded.ok() ? loaded.scene->ordered().front()->components().back().get() : nullptr;
            check(back && back->type_name() == "barrier/Barrier" && angle && std::get<double>(angle->get(back->data())) == 45.0,
                  "read back: " + loaded.error);
        }
    }
}

// Stage 4's example: the barrier put by the server closes while a train is
// near; the player's game swings the drawn arm down over its Seconds.
// Stage 5: a car's mods' components (§6.4): the four levels, the car's
// methods, Tick in the slot, replication by Near / Crew, Emit, the limits.
constexpr const char* lamp_class = R"luau(local util = require('@openrts/util')
COMPONENT.Label = "Лампа"
COMPONENT.Relevance = "Near"
COMPONENT.Radius = 500
COMPONENT.Fields = {
    Lit = { Default = false, Replicated = true },
    Blink = { Default = 1.0, Min = 0, Max = 4 },
    Colour = { Default = "orange", Choices = { "orange", "red" }, Replicated = true },
    Offset = { Default = vector.create(1, 2, 3), Replicated = true },
}
local starts, destroys = 0, 0
function COMPONENT:Start()
    starts += 1
    util.Debug('lamp start ' .. self.Car.Id, tostring(self.Blink) .. ' ' .. self.Colour .. ' ' .. self.Offset.Y)
end
function COMPONENT:Tick(dt)
    if SERVER then
        local moving = self.Car.Speed > 0
        if self.Lit ~= moving then
            self.Lit = moving
            self:Emit('lit', moving, self.Car.Id)
        end
    end
    util.Debug('lamp tick ' .. self.Car.Id, tostring(self.Lit))
end
function COMPONENT:Destroy() destroys += 1 util.Debug('lamp destroys', destroys) end
)luau";

constexpr const char* cab_class = R"luau(local util = require('@openrts/util')
COMPONENT.Relevance = "Crew"
COMPONENT.Fields = { Needle = { Default = 0, Replicated = true } }
)luau";

constexpr const char* slow_class = R"luau(local util = require('@openrts/util')
COMPONENT.Fields = {}
local runs = 0
function COMPONENT:Tick(dt)
    runs += 1
    local x = 0
    for i = 1, 400000 do x += i end
    util.Debug('slow runs', runs)
end
)luau";

void test_stage5_car_components(const fs::path& root) {
    using Spec = mods::CarComponentSpec;
    const auto folder = root / "MODS_OPENRTS";
    write(folder / "lamp" / "mod.json5", manifest("lamp"));
    write(folder / "lamp" / "components" / "Lamp.luau", lamp_class);
    write(folder / "lamp" / "components" / "CabLamp.luau", cab_class);
    write(folder / "lamp" / "components" / "Slow.luau", slow_class);
    write(folder / "lamp" / "server" / "main.luau",
          std::string(mod_prelude) + "local components = require('@openrts/components')\n"
                                     "components.Emitted:Connect(function(c, word, on, car) util.Debug('word', word .. ' ' .. tostring(on) .. ' ' .. car .. ' ' .. c.Type) end)\n");
    write(folder / "lamp" / "client" / "main.luau", std::string(mod_prelude));
    write(folder / "other" / "mod.json5", manifest("other"));
    write(folder / "other" / "server" / "main.luau", std::string(mod_prelude));
    mods::ModHost server(mods::Side::server), client(mods::Side::client);
    std::string journal;
    server.set_log([&journal](mods::LogLevel, const std::string& line) { journal += line + "\n"; });
    client.set_log([&journal](mods::LogLevel, const std::string& line) { journal += line + "\n"; });
    FakeWorld world;
    world.player_list = {{.id = 7, .nick = "Ann", .position = mods::Point{0, 0, 0}}};
    world.train_list = {fake_train(1, {11, 12, 13})};
    // Car 11: the pack adds the lamp (Blink 2), its file (lower-cased) sets Blink 3 and a colour.
    // Car 12: the pack adds it, its file removes it. Car 13: the crew's lamp, a bad field, a ghost.
    world.car_specs[11] = {Spec{.level = 1, .type = "lamp/Lamp", .fields = {{"Blink", "2"}}},
                           Spec{.level = 2, .type = "lamp/lamp", .act = Spec::Act::set, .fields = {{"blink", "3"}, {"colour", "RED"}, {"offset", "0 5 0"}}}};
    world.car_specs[12] = {Spec{.level = 1, .type = "Lamp"}, Spec{.level = 2, .type = "lamp/lamp", .act = Spec::Act::remove}};
    world.car_specs[13] = {Spec{.level = 2, .type = "cablamp", .fields = {{"nope", "1"}, {"needle", "x"}}}, Spec{.level = 1, .type = "ghost/Thing"},
                           Spec{.level = 1, .type = "Lamp"}, Spec{.level = 1, .type = "lamp/Lamp"}};
    server.set_world_data(&world);
    client.set_world_data(&world);
    server.set_objects_out([&](const std::uint64_t, std::string body) { client.receive_objects(std::move(body)); });
    Ticker2 ticker{server, world};
    server.load(mods::load_order(mods::server_mods(root, {"lamp", "other"})).mods, ticker.seen);
    mods::Snapshot frame;
    client.load(mods::load_order(mods::server_mods(root, {"lamp"})).mods, frame);
    const auto client_frame = [&] {
        frame.tick += 1;
        client.frame(frame, 1.0 / 60.0);
    };
    const auto prelude = std::string(mod_prelude) + "local trains = require('@openrts/trains')\nlocal world = require('@openrts/world')\n";
    std::string error;
    const auto on_server = [&](const std::string& mod, const std::string& code, const std::string& what) {
        error.clear();
        return server.run(mod, prelude + code, "server/test.luau", error);
    };
    ticker.tick();
    ticker.tick();
    check(world.specs_asked == 3, "each car's levels asked once: " + std::to_string(world.specs_asked));
    // (1) The levels: 11 has the lamp of the pack with the file's fields; 12 not (the file removed it).
    check(on_server("lamp",
                    "local a, b, c = trains.Car(11), trains.Car(12), trains.Car(13)\n"
                    "local l = a:Get('lamp')\n"
                    "util.Debug('levels', tostring(a:Has('Lamp')) .. ' ' .. tostring(b:Has('lamp/Lamp')) .. ' ' .. tostring(a:ComponentLevel('Lamp')) .. ' ' ..\n"
                    "  tostring(b:ComponentLevel('Lamp')) .. ' ' .. tostring(c:ComponentLevel('CabLamp')) .. ' ' .. #a:Components() .. ' ' .. #c:Components() .. ' ' ..\n"
                    "  l.Type .. ' ' .. l.Blink .. ' ' .. l.Colour .. ' ' .. l.Offset.Y .. ' ' .. l.Car.Id .. ' ' .. l.Object.Id .. ' ' .. tostring(a:Get('Doors')))\n"
                    "util.Debug('hidden', #world.WithComponent('lamp/Lamp') .. ' ' .. #world.FindByName('lamp/Lamp'))\n",
                    "the car's components"),
          "the car's components: " + error);
    check(debug_of(server, "lamp", "levels") == "true false pack definition definition 1 2 lamp/Lamp 3 red 5 11 11 nil",
          "the levels resolved: " + debug_of(server, "lamp", "levels"));
    check(debug_of(server, "lamp", "hidden") == "0 0", "a car's objects are not the world's: " + debug_of(server, "lamp", "hidden"));
    check(debug_of(server, "lamp", "lamp start 11") == "3 red 5", "Start with the levels' fields: " + debug_of(server, "lamp", "lamp start 11"));
    check(contains(journal, "ghost/Thing") && contains(journal, "nope") && contains(journal, "Needle: «x»") && contains(journal, "lamp/Lamp"),
          "the journal tells a missing type, a field and a value that do not fit, a type named twice:\n" + journal);
    // (2) Tick in the slot: the car moves, the lamp's own field written
    // without the permission "world" (its own class), its word emitted.
    world.train_list[0].cars[0].speed = 5.0;
    for (int k = 0; k < 3; ++k) ticker.tick();
    check(debug_of(server, "lamp", "lamp tick 11") == "true", "the lamp lit by its Tick: " + debug_of(server, "lamp", "lamp tick 11"));
    check(debug_of(server, "lamp", "word") == "lit true 11 lamp/Lamp", "components.Emitted: " + debug_of(server, "lamp", "word"));
    // (3) At the player: the replicated fields of the near car's lamp (not
    // Blink: no Replicated, the server's only); the crew's lamp not sent.
    client_frame();
    error.clear();
    check(client.run("lamp",
                     prelude + "local l = trains.Car(11):Get('Lamp')\n"
                               "util.Debug('replica', tostring(l and l.Lit) .. ' ' .. tostring(l and l.Blink) .. ' ' .. tostring(l and l.Colour) .. ' ' ..\n"
                               "  tostring(l and l.Car.Id) .. ' ' .. tostring(trains.Car(13):Has('CabLamp')) .. ' ' .. tostring(trains.Car(11):ComponentLevel('Lamp')))\n",
                     "client/test.luau", error),
          "the client reads the car's components: " + error);
    check(debug_of(client, "lamp", "replica") == "true 1 red 11 false nil", "the replica: " + debug_of(client, "lamp", "replica"));
    check(debug_of(client, "lamp", "lamp start 11") == "1 red 5", "Start at the player: " + debug_of(client, "lamp", "lamp start 11"));
    // A player's writes and adds: errors; Emit: the server's.
    error.clear();
    check(!client.run("lamp", prelude + "trains.Car(11):AddComponent('CabLamp')\n", "client/test.luau", error) && contains(error, "net"),
          "car:AddComponent at a player: an error: " + error);
    error.clear();
    check(!client.run("lamp", prelude + "trains.Car(11):Get('Lamp'):Emit('x')\n", "client/test.luau", error) && contains(error, "Emit"),
          "Emit at a player: an error: " + error);
    // (4) Ann joins the crew: the crew's lamp comes (at the next look at her share).
    world.train_list[0].crew = {{.player = 7, .role = "driver"}};
    for (int k = 0; k < 22; ++k) ticker.tick();
    client_frame();
    error.clear();
    check(client.run("lamp", prelude + "util.Debug('crew', tostring(trains.Car(13):Has('CabLamp')))\n", "client/test.luau", error) &&
              debug_of(client, "lamp", "crew") == "true",
          "the crew's lamp at a crew member: " + debug_of(client, "lamp", "crew") + error);
    // (5) The instance: AddComponent and RemoveComponent as commands; another mod's class needs "world".
    check(on_server("lamp", "local c = trains.Car(12):AddComponent('Lamp', { Blink = 4 })\n"
                            "c.Finished:Connect(function(ok, why) util.Debug('added', tostring(ok) .. ' ' .. (if c.Result then c.Result.Type else tostring(why))) end)\n"
                            "trains.Car(11):RemoveComponent('lamp/Lamp')\n",
                    "the instance"),
          "car:AddComponent: " + error);
    check(!on_server("other", "trains.Car(12):AddComponent('lamp/CabLamp')\n", "another mod's class") && contains(error, "world"),
          "another mod's class without the permission: an error: " + error);
    ticker.tick();
    ticker.tick();
    check(debug_of(server, "lamp", "added") == "true lamp/Lamp", "car:AddComponent done: " + debug_of(server, "lamp", "added"));
    check(on_server("lamp",
                    "local a, b = trains.Car(11), trains.Car(12)\n"
                    "util.Debug('instance', tostring(a:Has('Lamp')) .. ' ' .. a:ComponentLevel('Lamp') .. ' ' .. tostring(b:Has('Lamp')) .. ' ' ..\n"
                    "  b:ComponentLevel('Lamp') .. ' ' .. b:Get('Lamp').Blink)\n",
                    "the instance read"),
          "the instance read: " + error);
    check(debug_of(server, "lamp", "instance") == "false instance true instance 4", "the instance level: " + debug_of(server, "lamp", "instance"));
    check(debug_of(server, "lamp", "lamp destroys") == "1", "Destroy of the removed lamp: " + debug_of(server, "lamp", "lamp destroys"));
    // (6) The train leaves: its cars' components go (Destroy), at the player too.
    world.train_list.clear();
    for (int k = 0; k < 8; ++k) ticker.tick();
    client_frame();
    check(debug_of(server, "lamp", "lamp destroys") == "3", "the cars gone, their lamps destroyed: " + debug_of(server, "lamp", "lamp destroys"));
    check(server.object_count() == 0, "no car objects left on the server: " + std::to_string(server.object_count()));
    check(client.object_count() == 0, "none at the player: " + std::to_string(client.object_count()));
    // (7) The limit: a car's components over 0.2 ms a tick on average skip ticks.
    world.train_list = {fake_train(2, {21})};
    world.car_specs[21] = {Spec{.level = 1, .type = "Slow"}};
    for (int k = 0; k < 120; ++k) ticker.tick();
    std::uint64_t skipped = 0;
    std::size_t on_cars = 0;
    for (const auto& st : server.status()) {
        if (st.id != "lamp") continue;
        skipped = st.car_ticks_skipped;
        on_cars = st.car_components;
    }
    const auto runs = std::stoi("0" + debug_of(server, "lamp", "slow runs"));
    check(on_cars == 1 && skipped > 10 && runs < 110, "a slow car's Ticks skipped: " + std::to_string(skipped) + " skipped, " + std::to_string(runs) + " runs");
    std::cout << "car components: the slow car ran " << runs << " of 120 ticks, " << skipped << " skipped\n";
}

// Stage 5's misbehaving car components (§1.6): a car's Tick that never
// ends is stopped at the call's limit (its mod paused, the next ticks
// quick, the calm mod stepping); a flood of Emit stops at the tick's 256.
void test_car_components_misbehaving(const fs::path& root) {
    using Spec = mods::CarComponentSpec;
    const auto folder = root / "MODS_OPENRTS";
    write(folder / "spin_car" / "mod.json5", manifest("spin_car"));
    write(folder / "spin_car" / "components" / "Spin.luau", "COMPONENT.Fields = {}\nfunction COMPONENT:Tick() while true do end end\n");
    write(folder / "spin_car" / "server" / "main.luau", std::string(mod_prelude));
    write(folder / "flood_car" / "mod.json5", manifest("flood_car"));
    write(folder / "flood_car" / "components" / "Flood.luau",
          "local util = require('@openrts/util')\nCOMPONENT.Fields = {}\n"
          "function COMPONENT:Tick()\n  local sent = 0\n  for i = 1, 400 do if pcall(function() self:Emit('w', i) end) then sent += 1 end end\n"
          "  util.Debug('sent', sent)\nend\n");
    write(folder / "flood_car" / "server" / "main.luau",
          std::string(mod_prelude) + "local components = require('@openrts/components')\nlocal heard = 0\n"
                                     "components.Emitted:Connect(function() heard += 1 util.Debug('heard', heard) end)\n");
    write(folder / "calm" / "mod.json5", manifest("calm"));
    write(folder / "calm" / "server" / "main.luau", std::string(mod_prelude) + calm_server);
    {
        mods::Limits limits;
        limits.call_ops = 2'000'000;
        mods::ModHost host(mods::Side::server, limits);
        std::vector<std::string> journal;
        host.set_log([&journal](mods::LogLevel, const std::string& line) { journal.push_back(line); });
        FakeWorld world;
        world.train_list = {fake_train(3, {31})};
        world.car_specs[31] = {Spec{.level = 1, .type = "Spin"}};
        host.set_world_data(&world);
        Ticker2 ticker{host, world};
        host.load(mods::load_order(mods::server_mods(root, {"spin_car", "calm"})).mods, ticker.seen);
        auto began = std::chrono::steady_clock::now();
        ticker.tick();
        const double first = Ms(std::chrono::steady_clock::now() - began).count();
        double later = 0.0;
        for (int i = 0; i < 5; ++i) {
            began = std::chrono::steady_clock::now();
            ticker.tick();
            later = std::max(later, Ms(std::chrono::steady_clock::now() - began).count());
        }
        const auto status = host.status();
        const auto* st = status_of(status, "spin_car");
        std::cout << "  spin_car: the tick " << static_cast<int>(first) << " ms (the limit: 2 million operations), then at most " << later << " ms\n";
        check(first <= 2000.0, "a car's endless Tick stopped at the limit: " + std::to_string(first) + " ms");
        check(later < 30.0, "a car's endless Tick: the next ticks quick: " + std::to_string(later) + " ms");
        check(st && st->state == mods::ModState::paused, "a car's endless Tick: its mod paused");
        check(debug_of(host, "calm", "steps") == "6", "a car's endless Tick: the calm mod stepped every tick: " + debug_of(host, "calm", "steps"));
    }
    {
        mods::ModHost host(mods::Side::server);
        FakeWorld world;
        world.train_list = {fake_train(4, {41})};
        world.car_specs[41] = {Spec{.level = 1, .type = "Flood"}};
        host.set_world_data(&world);
        Ticker2 ticker{host, world};
        host.load(mods::load_order(mods::server_mods(root, {"flood_car"})).mods, ticker.seen);
        ticker.tick();
        ticker.tick();
        ticker.tick();
        check(debug_of(host, "flood_car", "sent") == "256", "Emit: 256 a tick: " + debug_of(host, "flood_car", "sent"));
        check(debug_of(host, "flood_car", "heard") == "512", "Emitted: the words of two ticks heard: " + debug_of(host, "flood_car", "heard"));
    }
}

void test_car_component_sources(const fs::path& root) {
    // Level 2: a car's file (ORTSComponents), lower-cased as RTS reads it.
    const auto wagon = formats::parse_wagon(
        "SIMISA@@@@@@@@@@JINX0D0t______\n"
        "Wagon ( TestCar\n"
        "  Type ( Carriage )\n"
        "  Size ( 3.2m 4.5m 24m )\n"
        "  Mass ( 50t )\n"
        "  ORTSComponents (\n"
        "    Component ( \"door_lamp/DoorLamp\" Blink ( 2 ) Offset ( 1.45 3.1 0 ) Node ( \"Lamp Glass\" ) )\n"
        "    SetComponent ( \"other/Thing\" Speed ( 0.8 ) )\n"
        "    RemoveComponent ( \"pack/Sign\" )\n"
        "  )\n"
        ")\n");
    using Act = formats::CarComponentEntry::Act;
    check(wagon.components.size() == 3, "three entries in the file: " + std::to_string(wagon.components.size()));
    if (wagon.components.size() == 3) {
        const auto& a = wagon.components[0];
        check(a.type == "door_lamp/doorlamp" && a.act == Act::add && a.fields.size() == 3 && a.fields[0].first == "blink" && a.fields[0].second == "2" &&
                  a.fields[1].second == "1.45 3.1 0" && a.fields[2].second == "lamp glass",
              "Component with its fields: " + a.type);
        check(wagon.components[1].act == Act::set && wagon.components[1].fields.size() == 1, "SetComponent");
        check(wagon.components[2].act == Act::remove && wagon.components[2].type == "pack/sign", "RemoveComponent");
    }
    // Level 1: the stock rules' c.components, each rule adding to the list.
    const auto stock = root / "stock_rules";
    write(stock / "TRAINS" / "OPENRTS" / "STOCK" / "a.luau",
          "function car(c)\n  c.components = c.components or {}\n  table.insert(c.components, 'door_lamp/DoorLamp')\nend\n");
    write(stock / "TRAINS" / "OPENRTS" / "STOCK" / "b.luau",
          "function car(c)\n  table.insert(c.components, { Type = 'other/Thing', Speed = 0.5, On = true })\n"
          "  table.insert(c.components, { Type = 'pack/Sign', Remove = true })\n  table.insert(c.components, 5)\nend\n");
    auto vfs = std::make_shared<core::Vfs>();
    vfs->mount_directory(stock);
    vfs->build_index();
    std::string messages;
    const auto rules = simulation::StockRules::load(*vfs, messages);
    check(rules != nullptr, "the stock rules loaded: " + messages);
    if (rules) {
        const auto given = rules->apply(wagon, "TestCar", "testcar.wag", false);
        check(given.components.size() == 3, "the rules' components: " + std::to_string(given.components.size()));
        if (given.components.size() == 3) {
            check(given.components[0].type == "door_lamp/DoorLamp" && given.components[0].act == Act::add, "a rule's name");
            const auto& t = given.components[1];
            bool speed = false, on = false;
            for (const auto& [k, v] : t.fields) {
                speed = speed || (k == "Speed" && v == "0.5");
                on = on || (k == "On" && v == "true");
            }
            check(t.type == "other/Thing" && speed && on, "a rule's table with fields");
            check(given.components[2].act == Act::remove, "a rule's removal");
        }
        check(contains(rules->take_messages(), "entry 4"), "a wrong entry told");
    }
}

// Stage 6 (§1.14): render.Light, input.ObjectUnderCursor, the engine's own
// components of cars, the debugger.
constexpr const char* lights6_lib = R"(local util = require('@openrts/util')
local render = require('@openrts/render')
local input = require('@openrts/input')
local world = require('@openrts/world')
local trains = require('@openrts/trains')
local M = {}
function M.start()
  M.point = render.Light(Vector.new(10, 5, 20), { Colour = '#ff8000', Intensity = 2, Range = 15 })
  M.onCar = render.Light(trains.Car(2), { Offset = Vector.new(1, 2, 3) })
  local made = world.Create('lamp', { Position = Vector.new(100, 0, 0), Components = { Model = { File = 'x/lamp.s' } } })
  M.lamp = made.Result
  M.onObject = render.Light(M.lamp, { Offset = Vector.new(0, 4, 0), Range = 30 })
  util.Debug('kinds', typeof(M.point) .. ' ' .. tostring(M.point.Range) .. ' ' .. tostring(M.point.Enabled))
end
function M.under() local o = input.ObjectUnderCursor() util.Debug('under', o and o.Name or 'none') end
function M.many() for k = 1, 70 do render.Light(Vector.new(k, 0, 0)) end end
function M.short() render.Light(Vector.new(0, 0, 0), { Seconds = 0.05 }) end
return M
)";

// Its lines are the debugger's: step()'s `count += inner` is line 20.
constexpr const char* engine6_lib = R"(local util = require('@openrts/util')
local trains = require('@openrts/trains')
local M = {}
function M.read()
  local d = trains.Car(1):Get('Doors')
  local p = trains.Car(1):Get('Pantographs')
  local l = trains.Car(1):Get('lights')
  local c = trains.Car(1):Get('Cargo')
  util.Debug('doors', tostring(d.Open) .. ' ' .. tostring(d.Left) .. ' ' .. tostring(d.Right) .. ' ' .. #d.Doors .. ' ' .. d.Doors[2].Name .. ' ' .. d.Doors[2].Open)
  util.Debug('panto', tostring(p.Wanted[1]) .. ' ' .. tostring(p.Up[1]) .. ' ' .. tostring(p.Wanted[2]))
  util.Debug('lights', tostring(l.Lit[1]) .. ' ' .. tostring(l.Lit[2]) .. ' ' .. l.Shining)
  util.Debug('cargo', tostring(c.Loadable) .. ' ' .. c.LoadMass .. ' ' .. c.Loads[1].Cargo)
  util.Debug('none', tostring(trains.Car(2):Get('Doors')) .. ' ' .. tostring(trains.Car(2):Has('Doors')) .. ' ' .. tostring(trains.Car(1):Has('Doors')))
  local ok, e = pcall(function() d.Open = false end)
  util.Debug('readonly', tostring(ok))
end
local count = 0
function M.step(n)
  local inner = n * 2
  count += inner
  return count
end
return M
)";

// Visual:Node (after stage 6): an object's and a car's nodes posed.
constexpr const char* nodes7_lib = R"(local util = require('@openrts/util')
local world = require('@openrts/world')
local trains = require('@openrts/trains')
local M = {}
function M.start()
  local made = world.Create('gate', { Position = Vector.new(0, 0, 0), Components = { Model = { File = 'x/gate.s' } } })
  M.gate = made.Result
  M.arm = M.gate.Visual:Node('Arm')
  M.arm.Rotation = vector.create(0, 0, 90)
  M.arm.Scale = vector.create(1, 2, 1)
  M.arm.Offset = vector.create(0, 0.5, 0)
  M.lamp = M.gate.Visual:Node('lamp')
  M.lamp.Visible = false
  M.lamp.Animation = 0.5
  M.panto = trains.Car(2).Visual:Node('PANTOGRAPHBOTTOM1')
  M.panto.Animation = 1
  util.Debug('same', tostring(rawequal(M.arm, M.gate.Visual:Node('ARM'))) .. ' ' .. typeof(M.arm) .. ' ' .. M.arm.Name .. ' ' .. tostring(M.lamp.Animation) .. ' ' .. tostring(M.arm.Animation))
end
function M.bad(what)
  local ok, e = pcall(function()
    if what == 'scale' then M.arm.Scale = vector.create(0, 200, 0)
    elseif what == 'animation' then M.arm.Animation = 2
    elseif what == 'name' then M.gate.Visual:Node('')
    elseif what == 'many' then for k = 1, 10 do M.gate.Visual:Node('n' .. k) end
    end
  end)
  util.Debug('bad', tostring(ok) .. ' ' .. tostring(e))
end
return M
)";

// render.MaterialParam and render.PostEffect (after stage 6).
constexpr const char* render8_lib = R"(local util = require('@openrts/util')
local world = require('@openrts/world')
local trains = require('@openrts/trains')
local render = require('@openrts/render')
local M = {}
function M.start()
  M.gate = world.Create('gate', { Position = Vector.new(0, 0, 0), Components = { Model = { File = 'x/gate.s' } } }).Result
  render.MaterialParam(M.gate, 'Colour', vector.create(2, 1, 0.5))
  render.MaterialParam(M.gate, 'Emission', '#ff0000')
  render.MaterialParam(trains.Car(2), 'Colour', 0.5)
  M.grade = render.PostEffect('Grade', { Saturation = 0.5, Brightness = 2, Tint = vector.create(1, 0.9, 0.8) })
  M.vignette = render.PostEffect('Vignette', { Strength = 0.7, Colour = '#202020' })
  util.Debug('kinds', typeof(M.grade) .. ' ' .. M.grade.Kind .. ' ' .. tostring(M.grade.Saturation) .. ' ' .. tostring(M.vignette.Strength))
end
function M.try(what)
  local ok, e = pcall(function()
    if what == 'name' then render.MaterialParam(M.gate, 'Shine', 1)
    elseif what == 'range' then render.MaterialParam(M.gate, 'Colour', 20)
    elseif what == 'target' then render.MaterialParam(5, 'Colour', 1)
    elseif what == 'effect' then render.PostEffect('Blur')
    elseif what == 'field' then M.vignette.Saturation = 1
    elseif what == 'many' then render.PostEffect('Grade') render.PostEffect('Grade') render.PostEffect('Grade')
    elseif what == 'reset' then render.MaterialParam(M.gate, 'Colour', nil) render.MaterialParam(M.gate, 'Emission', nil)
    end
  end)
  util.Debug('try', tostring(ok) .. ' ' .. tostring(e))
end
return M
)";

// render.Target and Draw (after stage 6).
constexpr const char* target9_lib = R"(local util = require('@openrts/util')
local world = require('@openrts/world')
local trains = require('@openrts/trains')
local render = require('@openrts/render')
local M = {}
function M.start()
  M.sign = world.Create('sign', { Position = Vector.new(0, 0, 0), Components = { Model = { File = 'x/sign.s' } } }).Result
  M.t = render.Target('clock', { Size = vector.create(256, 128), Rate = 2 })
  M.t:Draw(function(s)
    s.Clear('#102030')
    s.SetDrawColor(255, 0, 0)
    s.DrawRect(10, 10, 50, 20)
    s.SetFont('Arial', 24, true)
    s.SetTextColor('#ffffff')
    s.SetTextPos(128, 64)
    s.DrawText('12:00', 1)
    s.SetMaterial('ui/dial.png')
    s.DrawTexturedRectRotated(64, 64, 32, 32, 45)
    s.DrawPoly({ { x = 0, y = 0 }, { x = 10, y = 0 }, { x = 0, y = 10 } })
  end)
  M.t:ShowOn(M.sign, 'Sign.ace')
  M.t:ShowOn(trains.Car(2), 'screen.ace')
  util.Debug('target', M.t.Name .. ' ' .. tostring(M.t.Size.X) .. 'x' .. tostring(M.t.Size.Y) .. ' ' .. typeof(M.t))
end
function M.try(what)
  local ok, e = pcall(function()
    if what == 'outside' then
      local keep
      M.t:Draw(function(s) keep = s end)
      keep.DrawRect(0, 0, 1, 1)
    elseif what == 'path' then M.t:Draw(function(s) s.SetMaterial('../x.png') end)
    elseif what == 'huge' then M.t:Draw(function(s) s.DrawRect(0, 0, 1e9, 1) end)
    elseif what == 'size' then render.Target('big', { Size = vector.create(4096, 16) })
    elseif what == 'nested' then M.t:Draw(function(s) M.t:Draw(function() end) end)
    elseif what == 'throws' then M.t:Draw(function(s) s.DrawRect(0, 0, 1, 1) error('boom') end)
    elseif what == 'many' then for i = 1, 5 do render.Target('t' .. i) end
    elseif what == 'shown' then M.t:ShowOn(5, 'x.ace')
    elseif what == 'hide' then M.t:Hide(M.sign)
    elseif what == 'clear' then M.t:Draw(nil)
    elseif what == 'destroy' then M.t:Destroy()
    end
  end)
  util.Debug('try', tostring(ok) .. ' ' .. tostring(e))
end
return M
)";

// render.PostEffect "Shader" (§1.17).
constexpr const char* shader10_lib = R"(local util = require('@openrts/util')
local render = require('@openrts/render')
local M = {}
function M.start()
  M.good = render.PostEffect('Shader', { Shader = 'shaders/tint.wgsl', Params = { 0.5, vector.create(1, 2, 3) } })
  M.bad = render.PostEffect('Shader', { Shader = 'shaders/loop.wgsl' })
  util.Debug('shaders', M.good.Kind .. ' ' .. tostring(M.good.Error) .. ' ' .. tostring(M.bad.Error ~= nil) .. ' ' .. M.good.Shader)
end
function M.grade()
  local ok, e = pcall(function() render.PostEffect('Grade') end)
  local ok2, e2 = pcall(function() render.PostEffect('Shader', { Shader = 'shaders/tint.wgsl' }) end)
  util.Debug('server', tostring(ok) .. ' ' .. tostring(ok2) .. ' ' .. tostring(e2))
end
return M
)";

void test_stage6(const fs::path& root) {
    const auto folder = root / "MODS_OPENRTS";
    write(folder / "lights6" / "mod.json5", manifest("lights6", "permissions: [\"world\"]"));
    write(folder / "lights6" / "client" / "lib6.luau", lights6_lib);
    write(folder / "lights6" / "client" / "main.luau", std::string(mod_prelude) + "require('./lib6').start()\n");
    // (1) Lights at a player: a point, a car's frame, an object's; Enabled, Destroy, the limit, Seconds.
    {
        FakeView view;
        FakeWorld world;
        auto train = fake_train(25, {1, 2, 3});
        // Along +z: the head car at z 40, the second at 20, the third at 0.
        for (std::size_t k = 0; k < train.cars.size(); ++k) train.cars[k].place->position = mods::Point{0.0, 0.0, 40.0 - 20.0 * static_cast<double>(k)};
        train.head = mods::TrackPlace{5, 0, true, mods::Point{0, 0, 50}};
        train.rear = mods::TrackPlace{5, 0, true, mods::Point{0, 0, -10}};
        world.train_list = {train};
        mods::ModHost host(mods::Side::client);
        std::string journal;
        host.set_log([&journal](mods::LogLevel, const std::string& line) { journal += line + "\n"; });
        host.set_world_data(&world);
        host.set_view(&view);
        mods::Snapshot seen{};
        host.load(mods::load_order(mods::server_mods(root, {"lights6"})).mods, seen);
        const auto frame = [&] {
            seen.tick += 1;
            host.frame(seen, 1.0 / 60.0);
        };
        frame();
        check(debug_of(host, "lights6", "kinds") == "LightHandle 15 true", "render.Light's handle: " + debug_of(host, "lights6", "kinds") + journal);
        auto lights = host.drawn_lights();
        check(lights.size() == 3, "three lights drawn: " + std::to_string(lights.size()));
        const auto find = [&](const double x, const double y, const double z) {
            return std::find_if(lights.begin(), lights.end(), [&](const mods::DrawnLight& d) {
                return std::abs(d.position.x - x) < 1e-3 && std::abs(d.position.y - y) < 1e-3 && std::abs(d.position.z - z) < 1e-3;
            });
        };
        const auto point = find(10, 5, 20);
        check(point != lights.end() && std::abs(point->colour[0] - 2.0f) < 1e-3f && std::abs(point->colour[1] - 2.0f * 128.0f / 255.0f) < 1e-3f &&
                  point->colour[2] == 0.0f && point->range == 15.0f,
              "a point light: its colour times its intensity, its range");
        // The second car faces the head (+z): x its right (+x), y up, z its front.
        check(find(1, 2, 23) != lights.end(), "a car's light by its frame");
        check(find(100, 4, 0) != lights.end(), "an object's light at its place");
        std::string error;
        check(host.run("lights6", "local m = require('./lib6')\nm.onCar.Enabled = false\nm.point:Destroy()\n", "client/test.luau", error), "Enabled and Destroy: " + error);
        frame();
        check(host.drawn_lights().size() == 1, "a light off and one destroyed are not drawn: " + std::to_string(host.drawn_lights().size()));
        check(!host.run("lights6", "require('./lib6').many()\n", "client/test.luau", error) && contains(error, "64"), "over 64 lights: an error: " + error);
        check(host.run("lights6", "for k = 1, 61 do end\n", "client/test.luau", error), "");
        // Seconds: gone after its time.
        check(host.run("lights6", "local m = require('./lib6')\nm.onCar:Destroy()\nm.short()\n", "client/test.luau", error), "a short light: " + error);
        const auto before = host.drawn_lights().size();
        std::this_thread::sleep_for(std::chrono::milliseconds(80));
        frame();
        check(host.drawn_lights().size() + 1 == before, "a light's Seconds ran out: " + std::to_string(before) + " → " + std::to_string(host.drawn_lights().size()));
        // (2) The object under the mouse: the ray from (100, 1, -50) along +z passes 1 m from the lamp.
        view.ray = std::pair{mods::Point{100, 1, -50}, mods::Point{0, 0, 1}};
        check(host.run("lights6", "require('./lib6').under()\n", "client/test.luau", error), "ObjectUnderCursor: " + error);
        check(debug_of(host, "lights6", "under") == "lamp", "the object under the mouse: " + debug_of(host, "lights6", "under"));
        view.ray = std::pair{mods::Point{100, 1, -50}, mods::Point{1, 0, 0}};
        check(host.run("lights6", "require('./lib6').under()\n", "client/test.luau", error) && debug_of(host, "lights6", "under") == "none", "none off the ray");
        view.ray.reset();
        check(host.run("lights6", "require('./lib6').under()\n", "client/test.luau", error) && debug_of(host, "lights6", "under") == "none", "none off the picture");
        // A lamp's object destroyed: its light goes.
        check(host.run("lights6", "require('./lib6').lamp:Destroy()\n", "client/test.luau", error), "the lamp destroyed: " + error);
        frame();
        frame();
        const auto left = host.drawn_lights();
        check(std::none_of(left.begin(), left.end(), [](const mods::DrawnLight& d) { return std::abs(d.position.x - 100.0) < 1e-3; }),
              "an object's light goes with it");
    }
    // (3) The engine's own components of cars, read only; (4) the debugger.
    write(folder / "engine6" / "mod.json5", manifest("engine6"));
    write(folder / "engine6" / "server" / "lib6.luau", engine6_lib);
    write(folder / "engine6" / "server" / "main.luau", std::string(mod_prelude) + "require('./lib6')\n");
    {
        FakeWorld world;
        world.train_list = {fake_train(25, {1, 2})};
        mods::CarEngineState state;
        state.doors_known = true;
        state.doors = {{.name = "door_r1", .group = 1, .open = 0.0}, {.name = "door_l1", .group = 2, .open = 0.5}};
        state.sides_open = 2;
        state.pantographs_known = true;
        state.pantographs_wanted = 1;
        state.pantographs_up = 1;
        state.lights_known = true;
        state.lights = {true, false};
        state.cargo_known = true;
        state.loadable = true;
        state.loads = {{"13", 20000.0}};
        state.load_mass = 20000.0;
        world.engine_states[1] = state;
        mods::ModHost host(mods::Side::server);
        std::string journal;
        host.set_log([&journal](mods::LogLevel, const std::string& line) { journal += line + "\n"; });
        host.set_world_data(&world);
        Ticker2 ticker{host, world};
        host.load(mods::load_order(mods::server_mods(root, {"engine6"})).mods, ticker.seen);
        ticker.tick();
        std::string error;
        check(host.run("engine6", "require('./lib6').read()\n", "server/test.luau", error), "the engine's components read: " + error + journal);
        check(debug_of(host, "engine6", "doors") == "true true false 2 door_l1 0.5", "Doors: " + debug_of(host, "engine6", "doors"));
        check(debug_of(host, "engine6", "panto") == "true true false", "Pantographs: " + debug_of(host, "engine6", "panto"));
        check(debug_of(host, "engine6", "lights") == "true false 1", "Lights, by any case: " + debug_of(host, "engine6", "lights"));
        check(debug_of(host, "engine6", "cargo") == "true 20000 13", "Cargo: " + debug_of(host, "engine6", "cargo"));
        check(debug_of(host, "engine6", "none") == "nil false true", "a car without them: nil, Has false: " + debug_of(host, "engine6", "none"));
        check(debug_of(host, "engine6", "readonly") == "false", "read only");
        // The debugger: a breakpoint in step(), passed twice, its locals kept; the mod running on.
        const auto line = host.set_breakpoint("engine6", "server/lib6.luau", 20, error);
        check(line.has_value(), "a breakpoint set: " + error);
        const bool ran = host.run("engine6", std::string(mod_prelude) + "local m = require('./lib6')\nutil.Debug('step', m.step(3) + m.step(4))\n", "server/test.luau", error);
        check(ran, "the mod ran on: " + error);
        check(debug_of(host, "engine6", "step") == "20", "its code ran as without it: " + debug_of(host, "engine6", "step"));
        const auto points = host.breakpoints();
        check(points.size() == 1 && points[0].hits >= 1, "the breakpoint passed: " + std::to_string(points.empty() ? 0 : points[0].hits));
        if (!points.empty()) {
            const auto& b = points[0];
            bool n = false;
            for (const auto& [name, value] : b.locals) n = n || (name == "n" && value == "4");
            check(n && !b.stack.empty() && contains(b.stack.front(), "server/lib6.luau:20"), "its last pass's locals and stack: " + (b.stack.empty() ? std::string() : b.stack.front()));
        }
        const auto status = host.status();
        const auto* s = status_of(status, "engine6");
        check(s && s->breakpoints.size() == 1, "the status carries it (the Scripts window)");
        // As one request: read only refuses a change; breakpoints listed; unbreak.
        check(contains(host.command("{command: 'break', mod: 'engine6', file: 'server/main.luau', line: 17}", false), "ok: false"), "read only: no break");
        check(contains(host.command("{command: 'breakpoints'}", false), "server/lib6.luau"), "command: breakpoints");
        check(contains(host.command("{command: 'status'}", false), "engine6"), "command: status");
        check(contains(host.command("{command: 'break', mod: 'engine6', file: 'server/nope.luau', line: 1}", true), "ok: false"), "an unloaded file refused");
        check(contains(host.command("{command: 'unbreak', mod: 'engine6', file: 'server/lib6.luau'}", true), "ok: true") && host.breakpoints().empty(),
              "command: unbreak");
        check(host.run("engine6", std::string(mod_prelude) + "util.Debug('step', require('./lib6').step(1))\n", "server/test.luau", error) && debug_of(host, "engine6", "step") == "16", "it runs on after: " + debug_of(host, "engine6", "step"));
    }
}

// `arm` "": the whole model swung; a node's name: that node (Visual:Node).
void test_example_barrier(const std::string& arm) {
    const fs::path folder = fs::path(OPENRTS_SOURCE_DIR) / "sdk" / "mods" / "examples" / "barrier";
    std::vector<std::string> problems;
    auto for_server = mods::open_mod(folder, "barrier", "sdk", problems);
    auto for_client = mods::open_mod(folder, "barrier", "sdk", problems);
    check(for_server && for_client && problems.empty(), "barrier opens");
    if (!for_server || !for_client) return;
    bool has_arm = false;
    for (auto& setting : for_server->manifest.settings) {
        if (setting.name != "arm") continue;
        setting.value = core::json5::Value{.kind = core::json5::Kind::string, .string = arm};
        has_arm = true;
    }
    check(has_arm, "barrier has the setting arm");
    mods::ModHost server(mods::Side::server), client(mods::Side::client);
    std::string journal;
    server.set_log([&journal](mods::LogLevel, const std::string& line) { journal += line + "\n"; });
    client.set_log([&journal](mods::LogLevel, const std::string& line) { journal += line + "\n"; });
    FakeWorld world;
    world.player_list = {{.id = 1, .nick = "Ann", .position = mods::Point{100, 0, 0}}};
    world.train_list = {fake_train(25, {1, 2, 3})};
    server.set_world_data(&world);
    server.set_objects_out([&client](std::uint64_t, std::string body) { client.receive_objects(std::move(body)); });
    Ticker2 ticker{server, world};
    {
        std::vector<mods::ModSource> list;
        list.push_back(std::move(*for_server));
        server.load(std::move(list), ticker.seen);
    }
    mods::Snapshot frame;
    {
        std::vector<mods::ModSource> list;
        list.push_back(std::move(*for_client));
        client.load(std::move(list), frame);
    }
    const auto frames = [&](const int n) {
        for (int k = 0; k < n; ++k) {
            frame.tick += 1;
            client.frame(frame, 1.0 / 60.0);
        }
    };
    // The arm's angle as drawn: the Visual's turn about z (heading 0), or
    // its node's (the object itself not turned then).
    const auto angle = [&client, &arm]() -> double {
        const auto drawn = client.drawn_objects();
        if (drawn.size() != 1) return -1.0;
        if (arm.empty()) return 2.0 * std::atan2(static_cast<double>(drawn[0].rotation[2]), static_cast<double>(drawn[0].rotation[3])) * 180.0 / 3.14159265358979;
        if (drawn[0].nodes.size() != 1 || drawn[0].nodes[0].name != arm || std::abs(drawn[0].rotation[2]) > 1e-6f) return -2.0;
        const auto& q = drawn[0].nodes[0].rotation;
        return 2.0 * std::atan2(static_cast<double>(q[2]), static_cast<double>(q[3])) * 180.0 / 3.14159265358979;
    };
    ticker.tick(); // made, sent open
    frames(1);
    check(std::abs(angle() - 85.0) < 0.5, "the barrier drawn raised: " + std::to_string(angle()));
    // The train near: Open false, sent within half a second (NetRate 2).
    for (int k = 0; k < 12; ++k) ticker.tick();
    check(contains(journal, "шлагбаум поставлен") && contains(journal, "опущен"), "the server put it and closed it: " + journal);
    frames(60);
    const double after_second = angle();
    check(after_second > 65.0 && after_second < 76.0, "a second later the arm partly down: " + std::to_string(after_second));
    frames(360);
    check(std::abs(angle()) < 0.5, "six seconds later down: " + std::to_string(angle()));
    // The train gone: open again.
    world.train_list.clear();
    for (int k = 0; k < 12; ++k) ticker.tick();
    check(contains(journal, "поднят"), "the train gone: raised");
    frames(420);
    check(std::abs(angle() - 85.0) < 0.5, "the arm up again: " + std::to_string(angle()));
    const auto status = server.status();
    check(!status.empty() && status.front().errors.empty(), "barrier runs without errors: " + (status.empty() ? std::string() : errors_of(status.front())));
    const auto client_status = client.status();
    check(!client_status.empty() && client_status.front().errors.empty(),
          "barrier's client part runs without errors: " + (client_status.empty() ? std::string() : errors_of(client_status.front())));
}

void test_visual_nodes(const fs::path& root) {
    const auto folder = root / "MODS_OPENRTS";
    write(folder / "nodes7" / "mod.json5", manifest("nodes7", "permissions: [\"world\"]"));
    write(folder / "nodes7" / "client" / "lib7.luau", nodes7_lib);
    write(folder / "nodes7" / "client" / "main.luau", std::string(mod_prelude) + "require('./lib7').start()\n");
    FakeView view;
    FakeWorld world;
    world.train_list = {fake_train(25, {1, 2, 3})};
    mods::Limits limits;
    limits.nodes = 6;
    mods::ModHost host(mods::Side::client, limits);
    std::string journal;
    host.set_log([&journal](mods::LogLevel, const std::string& line) { journal += line + "\n"; });
    host.set_world_data(&world);
    host.set_view(&view);
    mods::Snapshot seen{};
    host.load(mods::load_order(mods::server_mods(root, {"nodes7"})).mods, seen);
    const auto frame = [&] {
        seen.tick += 1;
        host.frame(seen, 1.0 / 60.0);
    };
    frame();
    check(debug_of(host, "nodes7", "same") == "true VisualNode Arm 0.5 nil", "Visual:Node: one handle a name, any case: " + debug_of(host, "nodes7", "same") + journal);
    const auto objects = host.drawn_objects();
    check(objects.size() == 1 && objects[0].nodes.size() == 2, "the gate drawn with its two nodes");
    if (objects.size() == 1 && objects[0].nodes.size() == 2) {
        const auto& nodes = objects[0].nodes;
        const auto arm = std::find_if(nodes.begin(), nodes.end(), [](const mods::DrawnNode& n) { return n.name == "Arm"; });
        const auto lamp = std::find_if(nodes.begin(), nodes.end(), [](const mods::DrawnNode& n) { return n.name == "lamp"; });
        check(arm != nodes.end() && lamp != nodes.end(), "the nodes by their names");
        if (arm != nodes.end() && lamp != nodes.end()) {
            // 90 degrees about z: the quaternion (0, 0, sin 45, cos 45).
            check(std::abs(arm->rotation[2] - 0.70710677f) < 1e-4f && std::abs(arm->rotation[3] - 0.70710677f) < 1e-4f, "the arm's turn");
            check(arm->scale[1] == 2.0f && arm->offset[1] == 0.5f && arm->visible && arm->animation < 0.0f, "the arm's scale and offset, its own pose");
            check(!lamp->visible && lamp->animation == 0.5f, "the lamp hidden, half its animation");
        }
    }
    const auto cars = host.drawn_cars();
    check(cars.size() == 1 && cars[0].car == 2 && cars[0].nodes.size() == 1 && cars[0].nodes[0].animation == 1.0f,
          "the car's node: its pantograph raised");
    std::string error;
    const auto bad = [&](const char* what) {
        check(host.run("nodes7", std::string("require('./lib7').bad('") + what + "')\n", "client/test.luau", error), what + std::string(": ") + error);
        return debug_of(host, "nodes7", "bad");
    };
    check(contains(bad("scale"), "false") && contains(debug_of(host, "nodes7", "bad"), "Scale"), "Scale out of range: an error: " + debug_of(host, "nodes7", "bad"));
    check(contains(bad("animation"), "false"), "Animation 2: an error");
    check(contains(bad("name"), "false"), "an empty name: an error");
    check(contains(bad("many"), "false") && contains(debug_of(host, "nodes7", "bad"), "6"), "over the limit: an error: " + debug_of(host, "nodes7", "bad"));
    // Reset: back to the shape's own pose.
    check(host.run("nodes7", "local m = require('./lib7')\nm.lamp:Reset()\n", "client/test.luau", error), "Reset: " + error);
    frame();
    const auto after = host.drawn_objects();
    check(after.size() == 1 && std::none_of(after[0].nodes.begin(), after[0].nodes.end(), [](const mods::DrawnNode& n) { return n.name == "lamp"; }),
          "Reset: the lamp's pose forgotten");
    // The car gone: its nodes go; the object destroyed: its nodes go.
    world.train_list.clear();
    check(host.run("nodes7", "require('./lib7').gate:Destroy()\n", "client/test.luau", error), "the gate destroyed: " + error);
    frame();
    frame();
    check(host.drawn_cars().empty() && host.drawn_objects().empty(), "nodes go with their car and object");
    // The server does not draw: Visual there is an error.
    {
        FakeWorld server_world;
        server_world.train_list = {fake_train(25, {1, 2})};
        write(folder / "nodes7s" / "mod.json5", manifest("nodes7s"));
        write(folder / "nodes7s" / "server" / "main.luau", std::string(mod_prelude) + "local trains = require('@openrts/trains')\nlocal ok, e = pcall(function() return trains.Car(1).Visual end)\nutil.Debug('server', tostring(ok) .. ' ' .. tostring(e))\n");
        mods::ModHost server(mods::Side::server);
        server.set_world_data(&server_world);
        mods::Snapshot s{};
        server.load(mods::load_order(mods::server_mods(root, {"nodes7s"})).mods, s);
        check(contains(debug_of(server, "nodes7s", "server"), "false") && contains(debug_of(server, "nodes7s", "server"), "CLIENT"),
              "a car's Visual on the server: an error: " + debug_of(server, "nodes7s", "server"));
    }
}

void test_render_mods(const fs::path& root) {
    const auto folder = root / "MODS_OPENRTS";
    write(folder / "render8" / "mod.json5", manifest("render8", "permissions: [\"world\"]"));
    write(folder / "render8" / "client" / "lib8.luau", render8_lib);
    write(folder / "render8" / "client" / "main.luau", std::string(mod_prelude) + "require('./lib8').start()\n");
    FakeView view;
    FakeWorld world;
    world.train_list = {fake_train(25, {1, 2, 3})};
    const auto run = [&](mods::ModHost& host) {
        std::string journal;
        host.set_log([&journal](mods::LogLevel, const std::string& line) { journal += line + "\n"; });
        host.set_world_data(&world);
        host.set_view(&view);
        mods::Snapshot seen{};
        host.load(mods::load_order(mods::server_mods(root, {"render8"})).mods, seen);
        seen.tick += 1;
        host.frame(seen, 1.0 / 60.0);
        return journal;
    };
    {
        mods::ModHost host(mods::Side::client);
        const auto journal = run(host);
        check(debug_of(host, "render8", "kinds") == "PostEffect Grade 0.5 0.7", "render.PostEffect's handle: " + debug_of(host, "render8", "kinds") + journal);
        const auto objects = host.drawn_objects();
        check(objects.size() == 1 && objects[0].tint == std::array<float, 3>{2.0f, 1.0f, 0.5f} && objects[0].emission == std::array<float, 3>{1.0f, 0.0f, 0.0f},
              "MaterialParam: the object's colour and emission");
        const auto cars = host.drawn_cars();
        check(cars.size() == 1 && cars[0].car == 2 && cars[0].tint == std::array<float, 3>{0.5f, 0.5f, 0.5f} && cars[0].nodes.empty(),
              "MaterialParam: a car's colour, a number its grey");
        auto post = host.drawn_post();
        check(post.saturation == 0.5f && post.brightness == 2.0f && std::abs(post.tint[2] - 0.8f) < 1e-6f && post.vignette == 0.7f
                  && std::abs(post.vignette_colour[0] - 32.0f / 255.0f) < 1e-6f,
              "PostEffect: the grade and the vignette");
        std::string error;
        const auto attempt = [&](const char* what) {
            check(host.run("render8", std::string("require('./lib8').try('") + what + "')\n", "client/test.luau", error), what + std::string(": ") + error);
            return debug_of(host, "render8", "try");
        };
        check(contains(attempt("name"), "false") && contains(debug_of(host, "render8", "try"), "Colour, Emission"), "an unknown parameter: an error");
        check(contains(attempt("range"), "false"), "a colour over 16: an error");
        check(contains(attempt("target"), "false"), "a number as the target: an error");
        check(contains(attempt("effect"), "false") && contains(debug_of(host, "render8", "try"), "Grade, Vignette"), "an unknown effect: an error");
        check(contains(attempt("field"), "false"), "a vignette's Saturation: an error");
        check(contains(attempt("many"), "false") && contains(debug_of(host, "render8", "try"), "4"), "over 4 post effects: an error");
        check(contains(attempt("reset"), "true") && host.drawn_objects()[0].tint == std::array<float, 3>{1.0f, 1.0f, 1.0f}, "both back: as authored");
        check(host.run("render8", "local m = require('./lib8')\nm.vignette.Enabled = false\nm.grade:Destroy()\n", "client/test.luau", error), "Enabled, Destroy: " + error);
        post = host.drawn_post();
        // The two Grades left by 'many' (each 1), the vignette off.
        check(post.saturation == 1.0f && post.brightness == 1.0f && post.vignette == 0.0f, "an effect off or destroyed: none");
        // The car gone: its colours go.
        world.train_list.clear();
        mods::Snapshot later{};
        later.tick = 5;
        host.frame(later, 1.0 / 60.0);
        check(host.drawn_cars().empty(), "a car's colours go with it");
        world.train_list = {fake_train(25, {1, 2, 3})};
    }
    {
        // A server's mods at a player: no post effects.
        mods::ModHost host(mods::Side::client, mods::servers_mods_limits());
        (void)run(host);
        const auto status = host.status();
        check(!status.empty() && contains(errors_of(status.front()), "PostEffect"), "a server's mod: no post effects: " + (status.empty() ? std::string() : errors_of(status.front())));
    }
}

void test_targets(const fs::path& root) {
    const auto folder = root / "MODS_OPENRTS";
    write(folder / "target9" / "mod.json5", manifest("target9", "permissions: [\"world\"]"));
    write(folder / "target9" / "client" / "lib9.luau", target9_lib);
    write(folder / "target9" / "client" / "main.luau", std::string(mod_prelude) + "require('./lib9').start()\n");
    write(folder / "target9" / "client" / "ui" / "w.rml", "<rml><body>w</body></rml>");
    FakeView view;
    FakeWorld world;
    world.train_list = {fake_train(25, {1, 2, 3})};
    mods::Limits limits;
    limits.targets = 4;
    mods::ModHost host(mods::Side::client, limits);
    std::string journal;
    host.set_log([&journal](mods::LogLevel, const std::string& line) { journal += line + "\n"; });
    host.set_world_data(&world);
    host.set_view(&view);
    mods::Snapshot seen{};
    host.load(mods::load_order(mods::server_mods(root, {"target9"})).mods, seen);
    check(debug_of(host, "target9", "target") == "clock 256x128 Target", "render.Target's handle: " + debug_of(host, "target9", "target") + journal);
    const FakeView::Doc* target = nullptr;
    for (const auto& [id, d] : view.docs)
        if (d.screen && d.screen->target) target = &d;
    check(target && target->screen->rate == 2.0 && target->spec.width == 256 && target->spec.height == 128, "the target opened in the view");
    if (!target) return;
    check(target->canvas.size() == 11 && target->canvas[0].op == formats::CanvasOp::draw_color && target->canvas[1].op == formats::CanvasOp::rect
              && target->canvas[1].values == std::vector<float>{0, 0, 256, 128} && target->canvas[0].values[2] == float(0x30),
          "Draw: Clear fills the image in its colour: " + std::to_string(target->canvas.size()));
    check(target->canvas[7].op == formats::CanvasOp::text && target->canvas[7].text == "12:00" && target->canvas[7].values == std::vector<float>{1},
          "Draw: centred text");
    check(target->canvas[8].op == formats::CanvasOp::material && target->canvas[8].text == "ui/dial.png", "Draw: the mod's image");
    check(target->canvas[10].op == formats::CanvasOp::poly && target->canvas[10].values.size() == 12, "Draw: a polygon");
    check(target->places.size() == 2 && target->places[1] == "car 2 screen.ace" && target->places[0].ends_with(" sign.ace")
              && target->places[0].starts_with("object "),
          "ShowOn: an object's image and a car's, names folded");
    std::string error;
    const auto attempt = [&](const char* what) {
        check(host.run("target9", std::string("require('./lib9').try('") + what + "')\n", "client/test.luau", error), what + std::string(": ") + error);
        return debug_of(host, "target9", "try");
    };
    check(contains(attempt("path"), "false"), "an image's path with '..': an error");
    check(contains(attempt("huge"), "false"), "a number out of reach: an error");
    check(contains(attempt("size"), "false") && contains(debug_of(host, "target9", "try"), "2048"), "a target over 2048 px: an error");
    check(contains(attempt("nested"), "false"), "Draw in Draw: an error");
    check(contains(attempt("throws"), "false") && contains(debug_of(host, "target9", "try"), "boom"), "an error in Draw: the mod's");
    check(target->canvas.size() == 11, "a failed Draw keeps the drawing before it");
    check(contains(attempt("outside"), "false") && contains(debug_of(host, "target9", "try"), "Draw"), "the surface outside Draw: an error");
    check(contains(attempt("many"), "false") && contains(debug_of(host, "target9", "try"), "4"), "over 4 targets: an error");
    check(contains(attempt("shown"), "false"), "ShowOn a number: an error");
    check(contains(attempt("hide"), "true") && target->places.size() == 1 && target->places[0] == "car 2 screen.ace", "Hide(object): off it");
    check(contains(attempt("clear"), "true") && target->canvas.empty(), "Draw(nil): no drawing");
    // Document:Draw too (a window's drawing by code).
    check(host.run("target9", "local ui = require('@openrts/ui')\nlocal d = ui.Open('ui/w.rml')\nd:Draw(function(s) s.DrawLine(0, 0, 5, 5, 2) end)\n", "client/test.luau", error),
          "Document:Draw: " + error + journal);
    bool window_drawn = false;
    for (const auto& [id, d] : view.docs)
        if (!d.screen && d.canvas.size() == 1 && d.canvas[0].op == formats::CanvasOp::line) window_drawn = true;
    check(window_drawn, "Document:Draw: the window's drawing");
    check(contains(attempt("destroy"), "true"), "Destroy");
    bool closed = false;
    for (const auto& [id, d] : view.docs)
        if (d.screen && d.screen->target && d.screen->name == "clock") closed = !d.open;
    check(closed, "Destroy closes the target in the view");
}

void test_shader_check() {
    const auto checked = [](const std::string_view body) { return mods::check_shader(body, mods::ShaderKind::post); };
    const auto refused = [&](const std::string_view body, const std::string& part, const std::string& what) {
        const auto r = checked(body);
        check(!r.ok && contains(r.error, part), what + ": " + r.error);
    };
    auto r = checked("let c = picture(in.uv);\nreturn vec4<f32>(c.rgb * 0.5, 1.0);");
    check(r.ok && r.samples == 1, "a plain shader passes: " + r.error);
    refused("loop { }\nreturn vec4<f32>(0.0);", "loop", "loop: refused");
    refused("while (true) { }\nreturn vec4<f32>(0.0);", "while", "while: refused");
    refused("for (;;) { }\nreturn vec4<f32>(0.0);", "for (var i", "for (;;): refused");
    refused("var k = 0;\nfor (var i = 0; i < 10; i++) {\n  i = 0;\n}\nreturn vec4<f32>(0.0);", "«i»", "the counter set back in its loop: refused");
    refused("for (var i = 0u; i < 4u; i += 1u) { let p = &i; }\nreturn vec4<f32>(0.0);", "«i»", "the counter's address taken: refused");
    refused("for (var i = 0; i < 1000; i++) { }\nreturn vec4<f32>(0.0);", "1000", "a loop of 1000: refused");
    refused("var c = vec4<f32>(0.0);\nfor (var i = 0; i < 32; i++) { c += picture(in.uv + vec2<f32>(f32(i) * 0.001, 0.0)); }\nreturn c / 32.0;", "32",
            "32 texture reads in a loop: refused");
    r = checked("var c = vec4<f32>(0.0);\nfor (var i = 0; i < 8; i++) { c += picture(in.uv + vec2<f32>(f32(i) * 0.001, 0.0)); }\nreturn c / 8.0;");
    check(r.ok && r.samples == 8, "8 reads in a loop of 8: passes, " + std::to_string(r.samples));
    refused("var x = 0.0;\nfor (var i = 0; i < 64; i++) { for (var j = 0; j < 64; j++) { x += 1.0; } }\nreturn vec4<f32>(x);", "4096",
            "64 x 64 loops: over the expressions");
    refused("@group(0) @binding(5) var t: texture_2d<f32>;\nreturn vec4<f32>(0.0);", "@", "a binding of its own: refused");
    refused("var<private> x: f32;\nreturn vec4<f32>(0.0);", "var", "var<private>: refused");
    refused("textureStore(t, vec2<i32>(0), vec4<f32>(0.0));\nreturn vec4<f32>(0.0);", "textureStore", "textureStore: refused");
    refused("let a = atomicLoad(x);\nreturn vec4<f32>(0.0);", "atomicLoad", "atomics: refused");
    refused("discard;\nreturn vec4<f32>(0.0);", "discard", "discard in a pass: refused");
    refused("let c = 1.0;", "return", "no return: refused");
    refused("/* not closed\nreturn vec4<f32>(0.0);", "1", "a comment not closed: refused");
    refused(std::string(70 * 1024, ' ') + "return vec4<f32>(0.0);", "64", "over 64 KB: refused");
}

void test_shader_guard(const fs::path& root) {
    const auto folder = root / "shader_guard";
    fs::remove_all(folder);
    fs::create_directories(folder);
    const auto text_of = [](const fs::path& file) {
        std::ifstream in(file);
        return std::string(std::istreambuf_iterator<char>(in), {});
    };
    // A forged marker: the last run "crashed" while 0x1234 of the mod rain was new.
    write(folder / "shader_marker.txt", "0000000000001234 rain\n");
    mods::ShaderGuard guard(folder);
    check(guard.blocked(0x1234) && !fs::exists(folder / "shader_marker.txt"), "a forged marker: its shader blocked, the marker gone");
    check(guard.take_crashed() == std::vector<std::string>{"rain"} && guard.take_crashed().empty(), "the player told which mod, once");
    check(contains(text_of(folder / "shader_blocklist.txt"), "0000000000001234 rain"), "the blocklist keeps it");
    // A new shader marked while it proves itself, unmarked after 300 frames.
    guard.drawn(0xabc, "snow");
    check(contains(text_of(folder / "shader_marker.txt"), "0000000000000abc snow"), "a new shader: marked before its first frame");
    for (int i = 1; i < mods::ShaderGuard::proven_frames; ++i) guard.drawn(0xabc, "snow");
    check(!fs::exists(folder / "shader_marker.txt"), "after 300 frames: no marker");
    // The GPU lost while one is new: the next start blocks it.
    {
        mods::ShaderGuard lost(folder);
        lost.drawn(0x77, "fog");
        lost.ended(true);
    }
    {
        mods::ShaderGuard next(folder);
        check(next.blocked(0x77) && next.blocked(0x1234) && next.take_crashed() == std::vector<std::string>{"fog"}, "the GPU lost: blocked at the next start");
    }
    // A normal end within its 300 frames: not blocked.
    {
        mods::ShaderGuard normal(folder);
        normal.drawn(0x88, "fog");
        normal.ended(false);
    }
    check(!fs::exists(folder / "shader_marker.txt"), "a normal end: no marker");
    {
        mods::ShaderGuard next(folder);
        check(!next.blocked(0x88), "a normal end: not blocked");
    }
    // A server's shader pinned by its hash.
    check(guard.pin("m", "client/a.wgsl", 1) && guard.pin("m", "client/a.wgsl", 1) && !guard.pin("m", "client/a.wgsl", 2), "pinned by its hash");
    // Over 2 ms 30 frames in a row: off; a fast frame between starts the count again.
    bool off = false;
    for (int i = 0; i < 29; ++i) off = off || guard.timed(5, 3.0);
    check(!off && !guard.switched_off(5), "29 slow frames: still on");
    check(guard.timed(5, 3.0) && guard.switched_off(5), "the 30th slow frame: off");
    for (int i = 0; i < 29; ++i) (void)guard.timed(6, 2.5);
    (void)guard.timed(6, 1.0);
    for (int i = 0; i < 29; ++i) (void)guard.timed(6, 2.5);
    check(!guard.switched_off(6), "a fast frame between: still on");
    fs::remove_all(folder);
}

void test_post_shaders(const fs::path& root) {
    const auto folder = root / "MODS_OPENRTS";
    const std::string tint = "let c = picture(in.uv);\nreturn vec4<f32>(c.rgb * in.params[0].x, 1.0);\n";
    write(folder / "shader10" / "mod.json5", manifest("shader10", ""));
    write(folder / "shader10" / "client" / "lib10.luau", shader10_lib);
    write(folder / "shader10" / "client" / "main.luau", std::string(mod_prelude) + "require('./lib10').start()\n");
    write(folder / "shader10" / "client" / "shaders" / "tint.wgsl", tint);
    write(folder / "shader10" / "client" / "shaders" / "loop.wgsl", "loop { }\nreturn vec4<f32>(0.0);\n");
    FakeView view;
    {
        mods::ModHost host(mods::Side::client);
        std::string journal;
        host.set_log([&journal](mods::LogLevel, const std::string& line) { journal += line + "\n"; });
        host.set_view(&view);
        mods::Snapshot seen{};
        host.load(mods::load_order(mods::server_mods(root, {"shader10"})).mods, seen);
        check(debug_of(host, "shader10", "shaders") == "Shader nil true client/shaders/tint.wgsl", "the shader's handle: " + debug_of(host, "shader10", "shaders") + journal);
        check(contains(journal, "loop.wgsl") && contains(journal, "loop"), "a shader that fails its check: the journal says why");
        auto drawn = host.drawn_post_shaders();
        check(drawn.size() == 1 && drawn[0].mod == "shader10" && drawn[0].params[0][0] == 0.5f && drawn[0].params[1] == std::array<float, 4>{1, 2, 3, 0}
                  && drawn[0].hash == core::hash64(tint) && drawn[0].body && *drawn[0].body == tint,
              "drawn: the checked one with its params and hash");
        if (!drawn.empty()) host.shader_failed(drawn[0].id, "too slow");
        check(host.drawn_post_shaders().empty() && contains(journal, "too slow"), "the game's failure: not drawn, the journal told");
        check(host.drawn_post().vignette == 0.0f && host.drawn_post().saturation == 1.0f, "a shader is no built-in post effect");
    }
    {
        // A server's mods at a player: shaders allowed (behind the player's setting), the built-in effects not.
        mods::ModHost host(mods::Side::client, mods::servers_mods_limits());
        host.set_view(&view);
        mods::Snapshot seen{};
        host.load(mods::load_order(mods::server_mods(root, {"shader10"})).mods, seen);
        std::string error;
        check(host.run("shader10", "require('./lib10').grade()\n", "client/test.luau", error), "server grade: " + error);
        check(debug_of(host, "shader10", "server").starts_with("false true"), "a server's mod: Grade refused, Shader made: " + debug_of(host, "shader10", "server"));
    }
}

// --- the described methods and events (reflect::Method, reflect::Event) ---------------------

// A type with methods called by values and an event, the handles' kind over it.
struct Gate {
    bool open = false;
    float angle = 40.0f;
    std::string title = "gate";
    int slot = 3;
    double balance = 0.0;
    std::string items;

    void deposit(const double amount) { balance += amount; }
    void add_item(const std::string& item) { items += item + ";"; }
    [[nodiscard]] double angle_at(const double share) const { return static_cast<double>(angle) * share; }
    bool swing(const float degrees, const std::optional<bool> fast) {
        if (degrees > 90.0f) return false;
        angle = degrees;
        open = degrees > 0.0f || fast.value_or(false);
        return true;
    }
    void reset() {
        angle = 0.0f;
        open = false;
    }
};

void describe(reflect::Type<Gate>& type) {
    using namespace reflect;
    type.name("Gate");
    type.field("open", &Gate::open);
    type.field("angle", &Gate::angle);
    type.field("title", &Gate::title);
    type.field("slot", &Gate::slot, {.internal = true});
    type.method("angle_at", &Gate::angle_at, {.parameters = {"share"}});
    // Setters: the latest of a mod stays. The others: all done, in order.
    type.method("swing", &Gate::swing, {.side = Side::server, .phase = Phase::command, .policy = Policy::replace, .parameters = {"degrees", "fast"}});
    type.method("reset", &Gate::reset, {.phase = Phase::command, .policy = Policy::replace});
    type.method("deposit", &Gate::deposit, {.phase = Phase::command, .parameters = {"amount"}});
    type.method("add_item", &Gate::add_item, {.phase = Phase::command, .parameters = {"item"}});
    type.field("balance", &Gate::balance);
    type.field("items", &Gate::items);
    type.method("label", [](const Gate& gate, const std::string& prefix) { return prefix + gate.title; }, {.parameters = {"prefix"}});
    type.method("neighbours", {.side = Side::client, .signature = "() -> number"});
    type.method("planned", {.signature = "() -> ()"});
    type.event("opened", {.signature = "(angle: number)"});
}

struct Gates {
    std::map<std::uint64_t, Gate> gates;
    mods::ModHost* host = nullptr;
    int kind = -1;
    int called = 0;
};

int gates_get(lua_State* l) {
    auto* gates = static_cast<Gates*>(lua_tolightuserdata(l, lua_upvalueindex(1)));
    gates->host->push_handle(l, gates->kind, static_cast<std::uint64_t>(luaL_checknumber(l, 1)));
    return 1;
}

void add_gates(mods::ModHost& host, Gates& gates, const bool own = false) {
    gates.host = &host;
    host.add_type(reflect::type_of<Gate>());
    mods::HandleKind kind;
    kind.name = "Gate";
    kind.find = [&gates](const std::uint64_t id) -> void* {
        const auto it = gates.gates.find(id);
        return it == gates.gates.end() ? nullptr : &it->second;
    };
    kind.type = [](std::uint64_t) { return &reflect::type_of<Gate>(); };
    kind.called = [&gates](std::uint64_t, const reflect::Method&) { ++gates.called; };
    if (own) kind.own = [](std::uint64_t) { return true; };
    gates.kind = host.add_handle_kind(std::move(kind));
    check(host.bind_method(reflect::type_of<Gate>(), "neighbours",
                           [](lua_State* l, const std::uint64_t id) {
                               lua_pushnumber(l, static_cast<double>(id) + 1.0);
                               return 1;
                           }),
          "a described method bound");
    check(!host.bind_method(reflect::type_of<Gate>(), "nothing", [](lua_State*, std::uint64_t) { return 0; }), "one not described: not bound");
    host.add_module("test_gates", [&gates](lua_State* l) {
        lua_createtable(l, 0, 1);
        lua_pushlightuserdata(l, &gates);
        lua_pushcclosure(l, gates_get, "Get", 1);
        lua_setfield(l, -2, "Get");
    });
}

constexpr const char* gates_server = R"luau(
local gates = require("@openrts/test_gates")
local components = require("@openrts/components")
local util = require("@openrts/util")
local time = require("@openrts/time")
local g = gates.Get(1)
-- read: at once, by values
assert(g:AngleAt(0.5) == 20, "AngleAt")
assert(g:Label("the ") == "the gate", "Label")
local ok, err = pcall(function() return g:AngleAt("far") end)
assert(not ok and string.find(err, "Gate:AngleAt", 1, true), err)
ok, err = pcall(function() return g:AngleAt() end)
assert(not ok and string.find(err, "Share", 1, true), err)
ok, err = pcall(function() return g:AngleAt(1, 2) end)
assert(not ok and string.find(err, "Gate:AngleAt", 1, true), err)
-- the sides, one not built, one not there
ok, err = pcall(function() return g:Neighbours() end)
assert(not ok and string.find(err, "Gate:Neighbours", 1, true), err)
ok, err = pcall(function() return g:Planned() end)
assert(not ok and string.find(err, "Gate:Planned", 1, true), err)
ok, err = pcall(function() return g:Nothing() end)
assert(not ok and string.find(err, "Nothing", 1, true), err)
-- a field the engine keeps to itself
assert(g.Slot == nil, "an internal field is not Luau's")
ok = pcall(function() g.Slot = 5 end)
assert(ok and g.Slot == 5 and g:GetTable().Slot == 5, "the name is the mod's own")
-- the description
local d = components.Describe("Gate")
assert(d and table.concat(d.Methods, " ") == "AddItem AngleAt Deposit Label Neighbours Planned Reset Swing", table.concat(d.Methods, " "))
assert(#d.Events == 1 and d.Events[1] == "Opened")
for _, field in d.Fields do assert(field.Name ~= "Slot", "an internal field is not described") end
-- a command: applied in phase 1
local c = g:Swing(30)
assert(c.Status == "queued" and g.Angle == 40, "a command: applied in phase 1")
local results = { heard = 0 }
c.Finished:Connect(function(done) results.swing = done end)
g.Opened:Connect(function(angle) results.heard = angle end)
local n = 0
time.Step:Connect(function()
    n += 1
    if n == 2 then
        results.angle = g.Angle
        local far = g:Swing(120)
        far.Finished:Connect(function(done, reason, refusal) results.far = refusal end)
        local first = g:Reset()
        local second = g:Reset()
        results.replaced = first.Refusal
        second.Finished:Connect(function(done) results.reset = done end)
        -- commands in order: none replaces another, each is done
        local a = g:Deposit(100)
        local b = g:Deposit(200)
        local c = g:Deposit(100)
        results.kept = a.Status .. " " .. b.Status
        c.Finished:Connect(function(done) results.deposits = done end)
        g:AddItem("ticket")
        g:AddItem("shawarma")
    elseif n == 3 then
        results.after = g.Angle
        results.balance = g.Balance
        results.items = g.Items
        local gone = gates.Get(2):Swing(10, true)
        gone.Finished:Connect(function(done, reason, refusal) results.gone = refusal end)
    end
    util.Debug("results", util.Json5.Encode(results))
end)
)luau";

constexpr const char* gates_other = R"luau(
local gates = require("@openrts/test_gates")
local util = require("@openrts/util")
local time = require("@openrts/time")
local g = gates.Get(1)
assert(g:AngleAt(1) == 40, "reading needs no permission")
local ok, err = pcall(function() return g:Swing(1) end)
util.Debug("refused", tostring(not ok and string.find(err, "world", 1, true) ~= nil))
)luau";

void test_described_methods(const fs::path& root) {
    const auto folder = root / "MODS_OPENRTS";
    write(folder / "gates" / "mod.json5", manifest("gates", "permissions: [\"world\"]"));
    write(folder / "gates" / "server" / "main.luau", gates_server);
    write(folder / "gates_other" / "mod.json5", manifest("gates_other"));
    write(folder / "gates_other" / "server" / "main.luau", gates_other);
    {
        std::vector<std::string> journal;
        mods::ModHost host(mods::Side::server);
        host.set_log([&journal](mods::LogLevel, const std::string& line) { journal.push_back(line); });
        Gates gates;
        gates.gates[1] = Gate{};
        gates.gates[2] = Gate{};
        add_gates(host, gates);
        auto catalog = mods::load_order(mods::server_mods(root, {"gates", "gates_other"}));
        TestWorld world;
        Ticker ticker{host, world};
        host.load(std::move(catalog.mods), ticker.seen);
        std::string all;
        for (const auto& line : journal) all += line + " | ";
        const auto status = host.status();
        for (const auto* id : {"gates", "gates_other"}) {
            const auto* s = status_of(status, id);
            check(s && s->state == mods::ModState::running && s->errors.empty(), std::string("mod ") + id + " loads: " + (s ? errors_of(*s) : "missing") + all);
        }
        check(debug_of(host, "gates_other", "refused") == "true", "a command method without the kind's permission: an error");
        ticker.tick(0.5);
        check(gates.gates[1].angle == 30.0f && gates.gates[1].open && gates.called == 1, "Swing(30) applied in phase 1, the kind told");
        host.fire_event(gates.kind, 1, "opened", [](lua_State* l) {
            lua_pushnumber(l, 30.0);
            return 1;
        });
        host.fire_event(gates.kind, 2, "opened", [](lua_State* l) {
            lua_pushnumber(l, 99.0);
            return 1;
        });
        ticker.tick(0.5); // n == 2: Swing(120), Reset twice
        check(gates.gates[1].angle == 0.0f && !gates.gates[1].open && gates.called == 7,
              "Reset applied once; Swing(120) refused by the method; three deposits and two items");
        // n == 3: a method of a thing deleted before phase 1.
        ticker.seen.tick += 1;
        host.slot(ticker.seen, 0.5);
        gates.gates.erase(2);
        host.apply(1, world);
        ticker.seen.now += 0.5;
        ticker.tick(0.5);
        const auto text = debug_of(host, "gates", "results");
        const auto results = core::json5::parse(text);
        check(results.ok(), "gates' results: " + text);
        if (results.ok()) {
            const auto is = [&results](const char* name, const core::json5::Value& wanted) {
                const auto* v = results.value->find(name);
                return v && core::json5::write(*v) == core::json5::write(wanted);
            };
            const auto word = [](const char* text) {
                core::json5::Value v;
                v.kind = core::json5::Kind::string;
                v.string = text;
                return v;
            };
            const auto number = [](const double n) {
                core::json5::Value v;
                v.kind = core::json5::Kind::number;
                v.number = n;
                return v;
            };
            const auto yes = [] {
                core::json5::Value v;
                v.kind = core::json5::Kind::boolean;
                v.boolean = true;
                return v;
            }();
            check(is("swing", yes) && is("angle", number(30.0)), "Finished(true) for Swing(30): " + text);
            check(is("heard", number(30.0)), "the described event: its own thing's handlers only: " + text);
            check(is("far", word("rule")), "a method's own false: refused by rule: " + text);
            check(is("replaced", word("conflict")) && is("reset", yes), "the later call of a method replaces the earlier: " + text);
            check(is("after", number(0.0)) && is("gone", word("stale")), "a thing deleted: stale: " + text);
            check(is("kept", word("queued queued")) && is("deposits", yes) && is("balance", number(400.0)) && is("items", word("ticket;shawarma;")),
                  "commands in order: Deposit(100), (200), (100) and both AddItem done: " + text);
        }
    }
    {
        // At a player: a server's method and a command on the server's state are errors.
        mods::ModHost host(mods::Side::client);
        Gates gates;
        gates.gates[1] = Gate{};
        add_gates(host, gates);
        auto catalog = mods::load_order(mods::server_mods(root, {"gates_other"}));
        mods::Snapshot seen{};
        host.load(std::move(catalog.mods), seen);
        const std::string prelude = "local g = require('@openrts/test_gates').Get(1) ";
        std::string error;
        check(host.run("gates_other", prelude + "assert(g:AngleAt(0.5) == 20 and g:Neighbours() == 2)", "client/test.luau", error),
              "a player reads, calls the players' method: " + error);
        check(!host.run("gates_other", prelude + "g:Swing(5)", "client/test.luau", error) && contains(error, "Gate:Swing"),
              "the server's method at a player: " + error);
        check(!host.run("gates_other", prelude + "g:Reset()", "client/test.luau", error) && contains(error, "Gate:Reset"),
              "a command on the server's state at a player: " + error);
        check(gates.gates[1].angle == 40.0f && gates.called == 0, "and nothing changed");
    }
    {
        // A player's own thing: done at once.
        mods::ModHost host(mods::Side::client);
        Gates gates;
        gates.gates[1] = Gate{};
        add_gates(host, gates, true);
        auto catalog = mods::load_order(mods::server_mods(root, {"gates_other"}));
        mods::Snapshot seen{};
        host.load(std::move(catalog.mods), seen);
        std::string error;
        check(host.run("gates_other", "local g = require('@openrts/test_gates').Get(1) local c = g:Reset() assert(c.Status == 'done' and g.Angle == 0)",
                       "client/test.luau", error),
              "a player's own thing: the method done at once: " + error);
        check(gates.called == 1, "the kind told");
    }
}

// --- a class's Version and Migrate; only the changed fields sent ------------------------------

constexpr const char* signal_class_1 = R"luau(
COMPONENT.Label = "Signal"
COMPONENT.Fields = {
    Turn = { Default = 0, Replicated = true },
    Name = { Default = "signal", Replicated = true },
    Colour = { Default = vector.create(1, 0, 0) },
}
)luau";

constexpr const char* signal_class_3 = R"luau(
COMPONENT.Label = "Signal"
COMPONENT.Version = 3
COMPONENT.Fields = {
    Angle = { Default = 0, Replicated = true },
    Title = { Default = "signal", Replicated = true },
    Colour = { Default = vector.create(1, 0, 0) },
}
-- Version 1 had Turn in half degrees; version 2 called the title Name.
function COMPONENT:Migrate(fields, from)
    assert(self == COMPONENT, "self is the class")
    if from < 2 then
        fields.Angle = (fields.Turn or 0) * 2
        fields.Turn = nil
    end
    if from < 3 then
        fields.Title = fields.Name
        fields.Name = nil
    end
    if fields.Title == "broken" then error("no such signal") end
end
)luau";

std::string replaced(std::string text, const std::string_view what, const std::string_view with) {
    const auto at = text.find(what);
    if (at != std::string::npos) text.replace(at, what.size(), with);
    return text;
}

// A car's data from Luau (§6.5): car:GetData reads its file's value by the
// description, car:SetData sets this car's own by a command (the mod's
// `cardata`), car:ResetData gives the file's back; a field set only as the
// car is made, the engine's own and one not there raise; the server's set
// values reach a player on the car (the components' own path).
struct CarDataWorld {
    formats::WagonDefinition wagon;
    simulation::CarDataStore store;
    std::vector<std::string> done;

    CarDataWorld() {
        wagon.name = "gondola";
        wagon.mass = 80000.0f;
        wagon.brakes.max_brake_force = 90000.0f;
        wagon.shape = "gondola.s";
    }
    const formats::WagonDefinition& of(const std::uint64_t car) const {
        const auto* own = store.definition(car);
        return own ? *own : wagon;
    }
};

struct CarDataFake final : mods::WorldData, mods::World {
    CarDataWorld& data;
    std::vector<mods::TrainData> train_list;
    std::vector<mods::PlayerData> player_list;
    explicit CarDataFake(CarDataWorld& d) : data(d) {}
    mods::RouteInfo route() const override { return {"testroute", "Тестовый", "TestRoute"}; }
    std::vector<mods::TrainData> trains() const override { return train_list; }
    std::vector<mods::PlayerData> players() const override { return player_list; }
    std::optional<core::json5::Value> car_data(const mods::CarData& car, const std::string_view path, std::string& error) const override {
        simulation::CarDataResult result;
        auto value = simulation::CarDataStore::get(data.of(car.id), path, result);
        if (!value) error = result.detail;
        return value;
    }
    mods::Outcome apply(const mods::Command& c) override {
        const auto car = static_cast<std::uint64_t>(std::get<double>(c.arguments.at(2)));
        if (c.kind == "train.car_data") {
            core::json5::Value value;
            if (const auto* number = std::get_if<double>(&c.arguments[0])) {
                value.kind = core::json5::Kind::number;
                value.number = *number;
            } else if (const auto* text = std::get_if<std::string>(&c.arguments[0])) {
                value.kind = core::json5::Kind::string;
                value.string = *text;
            }
            const auto path = std::get<std::string>(c.arguments.at(3));
            const auto result = data.store.set(car, data.of(car), path, value, c.mod);
            if (!result.ok()) return {.ok = false, .refusal = mods::Refusal::rule, .reason = result.detail};
            data.done.push_back("set " + std::to_string(car) + " " + path);
        } else if (c.kind == "train.car_data_reset") {
            (void)data.store.reset(car, std::get<std::string>(c.arguments.at(0)));
            data.done.push_back("reset " + std::to_string(car));
        }
        return {};
    }
};

// A train about to be made (trains.Spawning), as the server gives it: its
// cars' data in the same store, Spawn fields too.
struct FakeDraft final : mods::TrainDraft {
    CarDataWorld& data;
    explicit FakeDraft(CarDataWorld& d) : data(d) {}
    std::optional<core::json5::Value> car_data(const std::size_t car, const std::string_view path, std::string& error) const override {
        simulation::CarDataResult result;
        auto value = simulation::CarDataStore::get(data.of(cars[car].id), path, result);
        if (!value) error = result.detail;
        return value;
    }
    bool set_car_data(const std::size_t car, const std::string_view path, const core::json5::Value& value, const std::string& mod, std::string& error) override {
        const auto result = data.store.set(cars[car].id, data.of(cars[car].id), path, value, mod, true);
        if (!result.ok()) error = "the engine refused " + std::string(path) + " (" + result.detail + ")";
        return result.ok();
    }
    bool reset_car_data(const std::size_t car, const std::string_view path) override { return data.store.reset(cars[car].id, path); }
};

void test_car_data(const fs::path& root) {
    const auto folder = root / "MODS_OPENRTS";
    write(folder / "tuner" / "mod.json5", manifest("tuner", "permissions: [\"cardata\"]"));
    write(folder / "driver" / "mod.json5", manifest("driver", "permissions: [\"trains\"]"));
    write(folder / "driver" / "server" / "main.luau", std::string(mod_prelude));
    write(folder / "tuner" / "server" / "main.luau", std::string(mod_prelude));
    write(folder / "tuner" / "client" / "main.luau", std::string(mod_prelude));
    write(folder / "idle" / "mod.json5", manifest("idle"));
    write(folder / "idle" / "server" / "main.luau", std::string(mod_prelude));
    mods::ModHost server(mods::Side::server), client(mods::Side::client);
    std::string journal;
    server.set_log([&journal](mods::LogLevel, const std::string& line) { journal += line + "\n"; });
    client.set_log([&journal](mods::LogLevel, const std::string& line) { journal += line + "\n"; });
    CarDataWorld data;
    CarDataFake world(data);
    world.player_list = {{.id = 7, .nick = "Ann", .position = mods::Point{0, 0, 0}}};
    world.train_list = {fake_train(1, {11, 12}), fake_train(2, {21})};
    world.train_list[1].owners = {7}; // a player's train: its data is the world's rule all the same
    for (auto* host : {&server, &client}) {
        host->set_world_data(&world);
        host->set_car_data_types(reflect::type_of<formats::WagonDefinition>(), reflect::type_of<formats::EngineDefinition>());
    }
    // A player who joins later, with none of the server's mods: his game's own host.
    mods::ModHost late(mods::Side::client);
    late.set_world_data(&world);
    late.set_car_data_types(reflect::type_of<formats::WagonDefinition>(), reflect::type_of<formats::EngineDefinition>());
    server.set_objects_out([&](const std::uint64_t player, std::string body) { (player == 8 ? late : client).receive_objects(std::move(body)); });
    mods::Snapshot seen, frame, late_frame;
    server.load(mods::load_order(mods::server_mods(root, {"tuner", "idle", "driver"})).mods, seen);
    client.load(mods::load_order(mods::server_mods(root, {"tuner"})).mods, frame);
    late.load({}, late_frame);
    // A tick as the session's: the slot, the phases, what was set told to the host, the outputs.
    std::size_t told = 0;
    const auto tick = [&] {
        seen.tick += 1;
        server.slot(seen, 0.05);
        server.apply(1, world);
        server.apply(3, world);
        server.apply(4, world);
        for (; told < data.done.size(); ++told) {
            const auto car = std::stoull(data.done[told].substr(data.done[told].find(' ') + 1));
            server.car_data_changed(car, core::json5::write(data.store.fields(car)), core::json5::write(data.store.sources(car)));
        }
        server.end_tick(0.05);
        seen.now += 0.05;
        frame.tick += 1;
        client.frame(frame, 1.0 / 60.0);
        late_frame.tick += 1;
        late.frame(late_frame, 1.0 / 60.0);
    };
    const auto prelude = std::string(mod_prelude) + "local trains = require('@openrts/trains')\nlocal components = require('@openrts/components')\n";
    std::string error;
    const auto run = [&](mods::ModHost& host, const std::string& mod, const std::string& code) {
        error.clear();
        return host.run(mod, prelude + code, "test.luau", error);
    };
    tick();
    // (1) Read: the file's values by the description, PascalCase paths.
    check(run(server, "tuner",
              "local c = trains.Car(11)\n"
              "util.Debug('read', c:GetData('Mass') .. ' ' .. c:GetData('Brakes.MaxBrakeForce') .. ' ' .. c:GetData('Shape') .. ' ' .. tostring(c:GetData('Couplings.1.Rigid')) ..\n"
              "  ' ' .. tostring(c:GetData('DraftGear')))\n"),
          "car:GetData: " + error);
    check(debug_of(server, "tuner", "read") == "80000 90000 gondola.s false file", "the file's values: " + debug_of(server, "tuner", "read"));
    check(!run(server, "tuner", "trains.Car(11):GetData('Nope')\n") && contains(error, "Nope"), "no such field raises: " + error);
    check(!run(server, "tuner", "trains.Car(11):GetData('Engine.LibraryModule')\n") && contains(error, "Engine.LibraryModule"),
          "the engine's own raises: " + error);
    check(!run(server, "tuner", "trains.Car(11):GetData('Engine.MaxForce')\n") && contains(error, "Engine.MaxForce"), "an engine's value of a wagon raises: " + error);
    // (2) The description: the types listed, a field's Spawn flag, no internal fields.
    check(run(server, "tuner",
              "local d, e = components.Describe('CarData'), components.Describe('EngineData')\n"
              "local spawn, live, closed = {}, {}, 0\n"
              "for _, f in d.Fields do if f.Name == 'Shape' or f.Name == 'Mass' then (f.Spawn and spawn or live)[#(f.Spawn and spawn or live) + 1] = f.Name .. ':' .. f.Unit end end\n"
              "for _, f in e.Fields do if f.Name == 'LibraryModule' or f.Name == 'CabView' then closed += 1 end end\n"
              "util.Debug('described', table.concat(spawn, ',') .. ' | ' .. table.concat(live, ',') .. ' | ' .. closed .. ' ' .. tostring(components.Describe('BrakeData') ~= nil))\n"),
          "components.Describe('CarData'): " + error);
    check(debug_of(server, "tuner", "described") == "Shape: | Mass:кг | 0 true", "Spawn, the unit (in the interface's language), no internal fields: " + debug_of(server, "tuner", "described"));
    // (3) Set: a command; this car's value changes, its neighbour of the same file keeps the file's.
    check(run(server, "tuner",
              "local c = trains.Car(11)\n"
              "local cmds = { c:SetData('Mass', 61000), c:SetData('Brakes.MaxBrakeForce', 120000), trains.Car(21):SetData('Mass', 50000) }\n"
              "util.Debug('queued', cmds[1].Status .. ' ' .. c:GetData('Mass'))\n"),
          "car:SetData: " + error);
    check(debug_of(server, "tuner", "queued") == "queued 80000", "a command, not a write: " + debug_of(server, "tuner", "queued"));
    tick();
    check(run(server, "tuner",
              "util.Debug('set', trains.Car(11):GetData('Mass') .. ' ' ..\n"
              "  trains.Car(11):GetData('Brakes.MaxBrakeForce') .. ' ' .. trains.Car(12):GetData('Mass') .. ' ' .. trains.Car(21):GetData('Mass'))\n"),
          "after the tick: " + error);
    check(debug_of(server, "tuner", "set") == "61000 120000 80000 50000", "set for the car alone, an owned train's too: " + debug_of(server, "tuner", "set"));
    check(data.wagon.mass == 80000.0f && data.done.size() == 3, "the file's definition is not written");
    // (4) What cannot be set: raised when asked, before any command.
    check(!run(server, "tuner", "trains.Car(11):SetData('Shape', 'other.s')\n") && contains(error, "Shape"), "set only as the car is made: " + error);
    check(!run(server, "tuner", "trains.Car(11):SetData('Brakes', 1)\n") && contains(error, "Brakes"), "a structure whole: " + error);
    check(!run(server, "tuner", "trains.Car(11):SetData('Mass', 'heavy')\n") && contains(error, "Mass"), "a wrong type: " + error);
    check(!run(server, "tuner", "trains.Car(11):SetData('Mass', 0)\n") && contains(error, "Mass"), "below the field's range: " + error);
    check(!run(server, "tuner", "trains.Car(11):SetData('Engine.TrainPlugin', 'x')\n") && contains(error, "Engine.TrainPlugin"), "the engine's own: " + error);
    check(!run(server, "idle", "trains.Car(11):SetData('Mass', 1000)\n") && contains(error, "cardata"), "no permission `cardata`: " + error);
    check(!run(server, "driver", "trains.Car(11):SetData('Mass', 1000)\n") && contains(error, "cardata") &&
              !run(server, "driver", "trains.Car(11):ResetData()\n") && contains(error, "cardata"),
          "the permission `trains` is not it: " + error);
    check(run(server, "driver", "util.Debug('read', trains.Car(11):GetData('Mass'))\n") && debug_of(server, "driver", "read") == "61000",
          "reading needs no permission: " + error);
    check(!run(server, "tuner", "trains.Car(11):SetData('Mass', 0/0)\n") && contains(error, "Mass"), "not a number: " + error);
    check(!run(server, "tuner", "trains.Car(11):SetData('Mass', math.huge)\n") && contains(error, "Mass"), "an infinity: " + error);
    check(!run(server, "tuner", "trains.Car(11):SetData('Brakes.MaxBrakeForce', -1)\n") && contains(error, "MaxBrakeForce"), "a negative force: " + error);
    check(!run(server, "tuner", "trains.Car(11):SetData('Couplings.3.BreakTension', 1e6)\n") && contains(error, "Couplings.3.BreakTension"),
          "a list's item that is not there, said at the call: " + error);
    check(data.done.size() == 3, "none of them reached the world");
    // (5) At the player: the server's set values, on the car; no writes there.
    tick();
    check(run(client, "tuner",
              "local c = trains.Car(11)\n"
              "util.Debug('seen', c:GetData('Mass') .. ' ' .. c:GetData('Brakes.MaxBrakeForce') .. ' ' .. trains.Car(21):GetData('Mass') .. ' ' .. #c:Components())\n"),
          "car:GetData at a player: " + error);
    check(debug_of(client, "tuner", "seen") == "61000 120000 50000 0", "the player reads what the server set: " + debug_of(client, "tuner", "seen"));
    check(!run(client, "tuner", "trains.Car(11):SetData('Mass', 1000)\n") && contains(error, "net"), "a player's mod does not set it: " + error);
    // Who set what goes with the values: the game shows it beside them and
    // sets the same on the trains it computes itself.
    const auto sets_of = [](const mods::ModHost& host) {
        std::string out;
        for (const auto& set : host.car_data_sets()) out += std::to_string(set.car) + " " + set.fields + " " + set.by + "\n";
        return out;
    };
    const auto sent = sets_of(client);
    check(client.car_data_sets().size() == 2 && contains(sent, "11 ") && contains(sent, "61000") && contains(sent, "\"tuner\""),
          "the player's game has what is set for each car and by which mod: " + sent);
    // A player who joins after the values were set gets all that is in force.
    check(late.car_data_sets().empty(), "the late player is not there yet");
    world.player_list.push_back({.id = 8, .nick = "Bob", .position = mods::Point{0, 0, 0}});
    tick();
    tick();
    const auto late_has = sets_of(late);
    check(late_has == sent, "a player who joined later has the same set: " + late_has + " / " + sent);
    // (6) Reset: one field, then all; the player follows.
    check(run(server, "tuner", "trains.Car(11):ResetData('Mass')\n"), "car:ResetData: " + error);
    tick();
    tick();
    check(run(client, "tuner", "local c = trains.Car(11)\nutil.Debug('reset', c:GetData('Mass') .. ' ' .. c:GetData('Brakes.MaxBrakeForce'))\n"), "after a reset: " + error);
    check(debug_of(client, "tuner", "reset") == "80000 120000", "one field back at the player: " + debug_of(client, "tuner", "reset"));
    check(run(server, "tuner", "trains.Car(11):ResetData()\n"), "car:ResetData(): " + error);
    tick();
    tick();
    check(run(client, "tuner", "local c = trains.Car(11)\nutil.Debug('reset2', c:GetData('Mass') .. ' ' .. c:GetData('Brakes.MaxBrakeForce'))\n"), "after the whole reset: " + error);
    check(debug_of(client, "tuner", "reset2") == "80000 90000", "all back at the player: " + debug_of(client, "tuner", "reset2"));
    // (6a) Before a train is built (trains.Spawning): its draft read and
    // changed at once, Spawn fields too; a wrong value is refused with its
    // reason and the rest stands; the draft is over after the event.
    check(run(server, "tuner",
              "local kept, time = nil, require('@openrts/time')\n"
              "local function stale(name)\n"
              "  local ok1, why1 = pcall(kept.SetData, kept, 'Mass', 1000)\n"
              "  local ok2, why2 = pcall(kept.GetData, kept, 'Mass')\n"
              "  util.Debug(name, tostring(ok1) .. ' ' .. tostring(ok2) .. ' ' .. why1 .. ' / ' .. why2)\n"
              "end\n"
              "time.Step:Connect(function() if kept then stale('after') end end)\n"
              "trains.Spawning:Connect(function(draft)\n"
              "  if kept then stale('next'); return end\n"
              "  local car = draft.Cars[2]\n"
              "  local seen = draft.Number .. ' ' .. draft.Kind .. ' ' .. #draft.Cars .. ' ' .. car.Index .. ' ' .. car.Id .. ' ' .. car.File .. ' ' .. tostring(car.Flipped)\n"
              "  car:SetData('Length', car:GetData('Length') + 2.5)\n"
              "  car:SetData('Mass', 50000)\n"
              "  local ok1, why1 = pcall(car.SetData, car, 'Length', -3)\n"
              "  local ok2, why2 = pcall(car.SetData, car, 'Couplings.3.BreakTension', 1e6)\n"
              "  local ok3, why3 = pcall(car.SetData, car, 'Engine.LibraryModule', 'x.dll')\n"
              "  draft.Cars[1]:SetData('Mass', 70000)\n"
              "  local had = draft.Cars[1]:ResetData('Mass')\n"
              "  util.Debug('draft', seen .. ' | ' .. car:GetData('Length') .. ' ' .. car:GetData('Mass') .. ' | ' .. tostring(ok1) .. ' ' .. tostring(ok2) .. ' ' .. tostring(ok3) ..\n"
              "    ' | ' .. tostring(had) .. ' ' .. draft.Cars[1]:GetData('Mass'))\n"
              "  util.Debug('why', why1 .. ' / ' .. why2 .. ' / ' .. why3)\n"
              "  kept = car\n"
              "end)\n"),
          "trains.Spawning connects: " + error);
    check(run(server, "idle", "trains.Spawning:Connect(function(draft) util.Debug('reads', draft.Cars[1]:GetData('Mass')); draft.Cars[1]:SetData('Mass', 1) end)\n"),
          "a mod without the permission connects too: " + error);
    {
        FakeDraft draft(data);
        draft.number = 3;
        draft.kind = "loose";
        draft.cars = {{.id = 31, .file = "test\\gondola.wag"}, {.id = 32, .file = "test\\gondola.wag", .flipped = true}};
        const float file_length = data.wagon.length;
        server.train_spawning(draft);
        const auto told = debug_of(server, "tuner", "draft");
        check(told == "3 loose 2 2 32 test\\gondola.wag true | " + std::to_string(static_cast<int>(file_length + 2.5f)) + ".5 50000 | false false false | true 80000",
              "the draft: its cars, a Spawn field and a live one set at once, wrong values refused, a reset: " + told);
        const auto why = debug_of(server, "tuner", "why");
        check(contains(why, "Length") && contains(why, "Couplings.3.BreakTension") && contains(why, "the engine refused") && contains(why, "Engine.LibraryModule"),
              "each refusal says why: " + why);
        check(std::abs(data.of(32).length - (file_length + 2.5f)) < 1e-3f && data.of(32).mass == 50000.0f && data.of(31).mass == 80000.0f &&
                  data.wagon.length == file_length,
              "the cars as the train will be built of them; the file's own untouched");
        check(contains(core::json5::write(data.store.sources(32)), "tuner"), "who set it is kept");
        check(debug_of(server, "idle", "reads") == "80000" && data.of(31).mass == 80000.0f, "without `cardata` the draft is read, not changed");
        bool refused = false;
        for (const auto& m : server.status()) {
            if (m.id != "idle") continue;
            for (const auto& e : m.errors) refused = refused || contains(e.text, "cardata");
        }
        check(refused, "its error names the permission");
        // After the event the draft is over, also while another train is made.
        tick();
        const auto after = debug_of(server, "tuner", "after");
        check(after.rfind("false false ", 0) == 0 && contains(after, "Spawning"), "after the event the draft is over: " + after);
        FakeDraft second(data);
        second.number = 4;
        second.cars = {{.id = 41, .file = "test\\gondola.wag"}, {.id = 42, .file = "test\\gondola.wag"}};
        server.train_spawning(second);
        const auto next = debug_of(server, "tuner", "next");
        check(next.rfind("false false ", 0) == 0 && contains(next, "Spawning") && !data.store.definition(42),
              "an earlier draft's car does not reach the next train's: " + next);
    }
    // (7) The example (sdk/mods/examples/car_tuning): a train appears, its
    // cars are tuned by the settings' rule in the same tick, before the
    // world steps: the freight wagon's brake force, the locomotive's couplers.
    std::vector<std::string> problems;
    auto example = mods::open_mod(fs::path(OPENRTS_SOURCE_DIR) / "sdk" / "mods" / "examples" / "car_tuning", "car_tuning", "sdk", problems);
    check(example.has_value() && problems.empty(), "car_tuning opens" + (problems.empty() ? std::string() : ": " + problems.front()));
    if (!example) return;
    CarDataWorld stock;
    stock.wagon.couplings[0].break_tension = stock.wagon.couplings[1].break_tension = 2.0e6f;
    CarDataFake yard(stock);
    mods::ModHost host(mods::Side::server);
    host.set_log([&journal](mods::LogLevel, const std::string& line) { journal += line + "\n"; });
    host.set_world_data(&yard);
    host.set_car_data_types(reflect::type_of<formats::WagonDefinition>(), reflect::type_of<formats::EngineDefinition>());
    mods::Snapshot at;
    std::vector<mods::ModSource> list;
    list.push_back(std::move(*example));
    host.load(std::move(list), at);
    const auto step = [&] {
        at.tick += 1;
        host.slot(at, 0.05);
        host.apply(1, yard);
        host.apply(3, yard);
        host.apply(4, yard);
        host.end_tick(0.05);
        at.now += 0.05;
    };
    step();
    yard.train_list = {fake_train(5, {51, 52})}; // 51 a locomotive, 52 a freight wagon
    step();
    const auto status = host.status();
    check(!status.empty() && status.front().errors.empty(), "car_tuning runs: " + (status.empty() ? std::string() : errors_of(status.front())));
    check(stock.done == std::vector<std::string>{"set 51 couplings.1.break_tension", "set 51 couplings.2.break_tension", "set 52 brakes.max_brake_force"},
          "the train appeared: its cars tuned in that tick: " + std::to_string(stock.done.size()));
    check(std::abs(stock.of(52).brakes.max_brake_force - 76500.0f) < 1.0f && std::abs(stock.of(51).couplings[1].break_tension - 2.4e6f) < 1.0f &&
              stock.wagon.brakes.max_brake_force == 90000.0f,
          "85 % of the file's brake force, 120 % of the couplers', the file's own untouched");
    step();
    check(stock.done.size() == 3, "set once: nothing is polled after");
}

// A mod's three budgets (§1.6): its operations are counted, the same on any
// run, and they alone hold work back; the processor's time is the load's
// guard; the watchdog stops a call that hangs.
bool budget_sleeps = false;
int budget_sleep(lua_State*) {
    if (budget_sleeps) std::this_thread::sleep_for(std::chrono::milliseconds(15));
    return 0;
}

void test_budgets(const fs::path& root) {
    const auto folder = root / "MODS_OPENRTS";
    write(folder / "counted" / "mod.json5", manifest("counted"));
    write(folder / "counted" / "server" / "main.luau",
          std::string(mod_prelude) + "local wait = require('@openrts/budget_test')\n"
                                     "local steps, late = 0, 0\n"
                                     "time.Step:Connect(function() steps += 1 local x = 0 for i = 1, 30000 do x += i end wait.Sleep()\n"
                                     "  util.Debug('steps', steps) end)\n"
                                     "time.Step:Connect(function() late += 1 util.Debug('late', late) end)\n");
    // Two runs: in the second the mod's handler waits 15 ms in the host each
    // tick (a slow machine, a loaded one). The same operations, the same
    // work done; the wait is no processor time.
    std::uint64_t ops[2]{};
    std::string steps[2], late[2];
    double cpu[2]{}, real[2]{};
    for (int run = 0; run < 2; ++run) {
        mods::Limits limits;
        limits.tick_most_ops = 20'000; // the first Step handler alone is over it: the second waits
        limits.tick_average_ms = 5.0;
        limits.average_window = 0.0;
        mods::ModHost host(mods::Side::server, limits);
        host.set_log([](mods::LogLevel, const std::string&) {});
        budget_sleeps = run == 1;
        host.add_module("budget_test", [](lua_State* s) {
            lua_createtable(s, 0, 1);
            lua_pushcfunction(s, budget_sleep, "Sleep");
            lua_setfield(s, -2, "Sleep");
        });
        auto one = mods::load_order(mods::server_mods(root, {"counted"}));
        TestWorld world;
        Ticker ticker{host, world};
        host.load(std::move(one.mods), ticker.seen);
        const auto began = std::chrono::steady_clock::now();
        for (int i = 0; i < 10; ++i) ticker.tick(0.05);
        real[run] = Ms(std::chrono::steady_clock::now() - began).count() / 10.0;
        const auto status = host.status();
        const auto* s = status_of(status, "counted");
        check(s && s->state == mods::ModState::running, std::string("budgets: the mod runs on") + (run ? " (held up 15 ms a tick)" : ""));
        ops[run] = s ? s->last_ops : 0;
        cpu[run] = s ? s->average_ms : 0.0;
        steps[run] = debug_of(host, "counted", "steps");
        late[run] = debug_of(host, "counted", "late");
    }
    std::cout << "mods' budgets: " << ops[0] << " and " << ops[1] << " operations a tick; the processor's " << cpu[0] << " and " << cpu[1]
              << " ms a tick on average; real " << real[0] << " and " << real[1] << " ms a tick\n";
    check(ops[0] > 30000 && ops[0] == ops[1], "budgets: the same operations a tick in both runs: " + std::to_string(ops[0]) + ", " + std::to_string(ops[1]));
    check(steps[0] == "10" && steps[1] == "10" && late[0] == late[1], "budgets: the same work done: steps " + steps[0] + "/" + steps[1] + ", the second handler " +
                                                                           late[0] + "/" + late[1]);
    check(late[0].empty(), "budgets: over its operations a tick the rest of the mod's work waits (never run here): " + late[0]);
    check(real[1] > 14.0 && cpu[1] < 5.0, "budgets: a wait is real time, not the processor's: " + std::to_string(cpu[1]) + " ms of " + std::to_string(real[1]));

    // The watchdog: its operations not limited, a call hangs past its real time.
    write(folder / "hanger" / "mod.json5", manifest("hanger"));
    write(folder / "hanger" / "server" / "main.luau", std::string(mod_prelude) + "time.Step:Connect(function() while true do end end)\n");
    mods::Limits limits;
    limits.call_ops = UINT64_MAX;
    limits.hang = std::chrono::milliseconds(40);
    mods::ModHost host(mods::Side::server, limits);
    host.set_log([](mods::LogLevel, const std::string&) {});
    auto one = mods::load_order(mods::server_mods(root, {"hanger"}));
    TestWorld world;
    Ticker ticker{host, world};
    host.load(std::move(one.mods), ticker.seen);
    const auto began = std::chrono::steady_clock::now();
    ticker.tick(0.05);
    const double ms = Ms(std::chrono::steady_clock::now() - began).count();
    const auto status = host.status();
    const auto* s = status_of(status, "hanger");
    check(s && s->state == mods::ModState::paused && (contains(s->why, "завис") || contains(s->why, "hung")) && ms >= 35.0 && ms < 2000.0,
          "budgets: the watchdog stops a call that hangs: " + std::to_string(ms) + " ms: " + (s ? s->why : ""));
}

void test_class_versions(const fs::path& root) {
    const auto folder = root / "MODS_OPENRTS" / "migrator";
    const std::string world_prelude = std::string(mod_prelude) + "local world = require('@openrts/world') ";
    write(folder / "mod.json5", manifest("migrator", "permissions: [\"world\"]"));
    write(folder / "server" / "main.luau", world_prelude);
    write(folder / "client" / "main.luau", world_prelude);
    write(folder / "components" / "Signal.luau", signal_class_1);
    {
        // (1) A reload to a newer Version: the fields through Migrate.
        mods::ModHost server(mods::Side::server), client(mods::Side::client);
        std::string journal;
        server.set_log([&journal](mods::LogLevel, const std::string& line) { journal += line + " | "; });
        FakeWorld world;
        world.player_list = {{.id = 7, .nick = "Ann", .position = mods::Point{0, 0, 0}}};
        server.set_world_data(&world);
        std::vector<std::string> bodies;
        server.set_objects_out([&](std::uint64_t, std::string body) {
            bodies.push_back(body);
            client.receive_objects(std::move(body));
        });
        Ticker2 ticker{server, world};
        server.load(mods::load_order(mods::server_mods(root, {"migrator"})).mods, ticker.seen);
        mods::Snapshot frame;
        client.load(mods::load_order(mods::server_mods(root, {"migrator"})).mods, frame);
        std::string error;
        const auto on_server = [&](const std::string& code, const std::string& what) {
            error.clear();
            check(server.run("migrator", world_prelude + code, "server/test.luau", error), what + ": " + error + journal);
        };
        on_server("world.Create('mast', { Components = { Signal = { Turn = 21, Name = 'south', Colour = vector.create(0, 1, 0) }, "
                  "Light = { Range = 40, Intensity = 2 } } })",
                  "an object with a class of version 1");
        ticker.tick();
        ticker.tick();
        check(server.object_count() == 1, "the object made: " + journal);
        // (2) Only the changed fields are sent: of the engine's components
        // as of the mods' classes, the Transform among them.
        const auto sent_from = bodies.size();
        std::string whole;
        for (const auto& body : bodies) whole += body;
        check(contains(whole, "range: 40") && contains(whole, "intensity: 2") && contains(whole, "half_angle:") && contains(whole, "scale:") &&
                  contains(whole, "turn: 21") && !contains(whole, "colour: [0, 1, 0]"),
              "new to a player: every replicated field, none of the others: " + whole);
        on_server("local o = world.FindByName('mast')[1] o:Get('Light').Range = 55 o.Transform.Position = Vector.new(5, 0, 7) "
                  "o:Get('Signal').Turn = 30",
                  "three fields written");
        ticker.tick();
        ticker.tick();
        std::string part;
        for (std::size_t k = sent_from; k < bodies.size(); ++k) part += bodies[k];
        check(contains(part, "range: 55") && contains(part, "position:") && contains(part, "turn: 30"), "the changed fields sent: " + part);
        check(!contains(part, "intensity:") && !contains(part, "half_angle:") && !contains(part, "scale:") && !contains(part, "rotation:") &&
                  !contains(part, "name:"),
              "and only they: " + part);
        frame.tick += 1;
        client.frame(frame, 1.0 / 60.0);
        error.clear();
        check(client.run("migrator",
                         world_prelude + "local o = world.FindByName('mast')[1] local l = o:Get('Light') "
                                         "assert(l.Range == 55 and l.Intensity == 2 and o.Transform.Position.X == 5 and o:Get('Signal').Turn == 30)",
                         "client/test.luau", error),
              "the player has them, the rest kept: " + error);
        // The reload.
        write(folder / "components" / "Signal.luau", signal_class_3);
        const auto r = server.reload("migrator");
        check(r.ok, "reload: " + r.why);
        ticker.tick();
        on_server("local s = world.FindByName('mast')[1]:Get('Signal') "
                  "util.Debug('migrated', s.Angle .. ' ' .. s.Title .. ' ' .. s.Colour.y .. ' ' .. tostring(s.Turn))",
                  "the fields after the reload");
        check(debug_of(server, "migrator", "migrated") == "60 south 1 nil",
              "a reload to Version 3: Migrate(fields, 1): " + debug_of(server, "migrator", "migrated") + journal);
        server.unload();
        client.unload();
    }
    {
        // (3) The editor's catalog: a scene's file of an older Version read
        // through Migrate, written with the Version; a newer one kept whole.
        mods::ComponentCatalog catalog(mods::load_order(mods::server_mods(root, {"migrator"})).mods);
        check(catalog.problems().empty(), "the catalog: " + (catalog.problems().empty() ? std::string() : catalog.problems().front()));
        scene::Registry registry;
        scene::register_scene_components(registry);
        catalog.register_types(registry);
        const auto* type = registry.find("migrator/Signal");
        check(type && type->version == 3 && type->migrate, "the class's Version in its description");
        if (!type) return;
        scene::Scene scene;
        auto& o = scene.create("mast");
        o.add(registry.make("migrator/Signal"));
        const auto text = scene::save_scene(scene);
        check(contains(text, "version: 3") && contains(text, "angle: 0") && contains(text, "title: \"signal\""), "the scene file has the Version: " + text);
        const auto* angle = type->find("angle");
        const auto* title = type->find("title");
        const auto component_of = [](const scene::LoadResult& loaded) -> scene::Component* {
            return loaded.ok() ? loaded.scene->ordered().front()->components().back().get() : nullptr;
        };
        // Version 1 (none written), version 2, a newer one.
        const auto v1 = replaced(replaced(replaced(text, "version: 3, ", ""), "angle: 0", "turn: 21"), "title: \"signal\"", "name: \"south\"");
        check(!contains(v1, "version: 3") && contains(v1, "turn: 21") && contains(v1, "name: \"south\""), "an old file made: " + v1);
        {
            const auto loaded = scene::load_scene(v1, registry);
            auto* back = component_of(loaded);
            check(back && back->type_name() == "migrator/Signal" && std::get<double>(angle->get(back->data())) == 42.0 &&
                      std::get<std::string>(title->get(back->data())) == "south" && back->unknown.empty(),
                  "a file of version 1: migrated: " + loaded.error);
            check(loaded.ok() && contains(scene::save_scene(*loaded.scene), "version: 3") && contains(scene::save_scene(*loaded.scene), "angle: 42"),
                  "saved again as version 3");
        }
        {
            const auto v2 = replaced(replaced(text, "version: 3", "version: 2"), "title: \"signal\"", "name: \"east\"");
            const auto loaded = scene::load_scene(v2, registry);
            auto* back = component_of(loaded);
            check(back && std::get<std::string>(title->get(back->data())) == "east" && std::get<double>(angle->get(back->data())) == 0.0,
                  "a file of version 2: the last step only");
        }
        {
            // Migrate fails: told, the members read by their names.
            const auto bad = replaced(replaced(replaced(text, "version: 3, ", ""), "angle: 0", "angle: 7"), "title: \"signal\"", "name: \"broken\"");
            const auto loaded = scene::load_scene(bad, registry);
            auto* back = component_of(loaded);
            check(back && std::get<double>(angle->get(back->data())) == 7.0 && back->unknown.size() == 1, "Migrate failed: the members as they are");
        }
        {
            const auto v9 = replaced(replaced(text, "version: 3", "version: 9"), "angle: 0", "angle: 5, hinge: \"left\"");
            const auto loaded = scene::load_scene(v9, registry);
            auto* back = component_of(loaded);
            check(back && dynamic_cast<scene::Unknown*>(back) != nullptr, "a newer Version: kept as it is");
            bool told = false;
            for (const auto& w : loaded.warnings) told = told || contains(w, "version 9");
            check(told, "and told");
            check(loaded.ok() && contains(scene::save_scene(*loaded.scene), "version: 9") && contains(scene::save_scene(*loaded.scene), "hinge: \"left\""),
                  "written back whole");
        }
    }
}

int main(int argc, char** argv) {
    ui::set_ui_language(ui::UiLanguage::russian);
    const auto root = tests::test_temp_folder("openrts-mods-test");
    std::error_code ignored;
    fs::remove_all(root, ignored);
    fs::create_directories(root);
    if (argc > 1 && std::string(argv[1]) == "--bench") {
        bench(root);
        fs::remove_all(root, ignored);
        return 0;
    }
    test_manifest();
    test_catalog(root);
    test_server_host(root);
    test_client_host(root);
    test_reload(root);
    test_reload_together(root);
    test_stage2_world(root);
    test_stage2_net_storage(root);
    test_misbehaving(root);
    test_examples();
    test_station_stats(root);
    test_stage3_view(root);
    test_stage3_forms(root);
    test_station_board(root);
    test_station_auto(root);
    test_described_methods(root);
    test_class_versions(root);
    test_car_data(root);
    test_budgets(root);
    test_stage4_objects(root);
    test_example_barrier("");
    test_example_barrier("Arm");
    test_stage6(root);
    test_visual_nodes(root);
    test_render_mods(root);
    test_targets(root);
    test_shader_check();
    test_shader_guard(root);
    test_post_shaders(root);
    test_stage5_car_components(root);
    test_car_components_misbehaving(root);
    test_car_component_sources(root);
    test_stage5_plugin(root);
    test_plugin_misbehaving(root);
    test_example_simple_loco();
    fs::remove_all(root, ignored);
    if (failures == 0) std::cout << "mods: all checks passed\n";
    return failures == 0 ? 0 : 1;
}
