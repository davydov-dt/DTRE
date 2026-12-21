// The budgets of openRTS's own Luau scripts (docs/scripting.md, "Budgets"):
// the air distributors' scripts, the trains' displays' and the track
// formulas' count operations, the same on every computer; the real time
// limit is only the emergency watchdog. What the scripts compute does not
// depend on the budget: the same bytes with the usual budgets and with
// none at all.
//
// `--dump <file>`: what the scripts compute in fixed scenarios (a ВР 292's
// pressures on the stand, a display's commands, a formula's geometry) as
// exact numbers: two builds' dumps compared byte by byte show that a change
// of the script library changed nothing in them.
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include <openrts/formats/display_canvas.hpp>
#include <openrts/script/luau.hpp>
#include <openrts/simulation/distributor.hpp>
#include <openrts/track/formula.hpp>

#include <lua.h>

#include "../viewer/src/display_script.hpp"

namespace {

using namespace openrts;

int failures = 0;

void check(const bool condition, const std::string& what) {
    if (!condition) {
        ++failures;
        std::cerr << "FAILED: " << what << '\n';
    }
}

std::string read(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

// A number's bits: equal texts are equal numbers, nothing rounded.
std::string bits(const float v) {
    std::uint32_t raw;
    std::memcpy(&raw, &v, sizeof raw);
    char text[16];
    std::snprintf(text, sizeof text, "%08x", raw);
    return text;
}
std::string bits(const double v) {
    std::uint64_t raw;
    std::memcpy(&raw, &v, sizeof raw);
    char text[24];
    std::snprintf(text, sizeof text, "%016llx", static_cast<unsigned long long>(raw));
    return text;
}

// A display that draws in loops: a scale with ticks and numbers, a bar by
// the speed, a running line.
const char* const display_source = R"(
local frames = 0
local function scale(x, y, w, from, to, step)
    for v = from, to, step do
        local at = x + (v - from) / (to - from) * w
        surface.DrawLine(at, y, at, y + (v % (step * 5) == 0 and 12 or 6))
        if v % (step * 5) == 0 then
            surface.SetTextPos(at - 6, y + 14)
            surface.DrawText(tostring(v))
        end
    end
end
function Draw(display)
    frames += 1
    local speed = display:Get("Speed") or 0
    surface.SetDrawColor(0, 0, 0, 255)
    surface.DrawRect(0, 0, display.Width, display.Height)
    surface.SetFont("Arial", 14, false)
    surface.SetTextColor(255, 255, 255)
    surface.SetDrawColor(200, 200, 200, 255)
    scale(10, 10, display.Width - 20, 0, 160, 2)
    surface.SetDrawColor(40, 200, 40, 255)
    surface.DrawRect(10, 40, (display.Width - 20) * math.min(speed / 160, 1), 8)
    local sum = 0
    for i = 1, 200 do sum += math.sin(i * 0.1 + CurTime()) * speed end
    surface.SetTextPos((CurTime() * 30) % display.Width, 60)
    surface.DrawText(string.format("%.3f %d", sum, frames))
    display:Set("Sum", sum)
end
)";

std::string distributor_dump() {
    using namespace simulation;
    std::string out, error;
    const std::string path = std::string(OPENRTS_SOURCE_DIR) + "/sdk/luau/vr292.luau";
    for (const auto plug : {DistributorPlug::short_train, DistributorPlug::long_train}) {
        auto script = ScriptDistributor::load(read(path), "vr292.luau", error);
        check(script != nullptr, "the Luau 292 loads: " + error);
        if (!script) return out;
        DistributorCar car;
        car.kind = DistributorKind::vr292;
        car.auxiliary_volume = distributor_auxiliary_volume(car.kind);
        car.mass = 70000.0f;
        car.full_cylinder = 3.8f;
        car.plug = plug;
        const auto report = run_stand(car, script.get());
        check(report.error.empty(), "the Luau 292 runs on the stand: " + report.error);
        out += "vr292 plug " + std::to_string(static_cast<int>(plug)) + " samples " + std::to_string(report.samples.size()) + "\n";
        for (const auto& s : report.samples)
            out += bits(s.time) + " " + bits(s.pipe) + " " + bits(s.auxiliary) + " " + bits(s.cylinder) + " " + bits(s.reference) + " " +
                   (s.braking ? "1" : "0") + "\n";
        out += "totals " + bits(report.charged) + " " + bits(report.step_cylinder) + " " + bits(report.step_fill) + " " + bits(report.release) + " " +
               bits(report.full_cylinder) + " " + bits(report.creep) + " " + bits(report.emergency_fill) + "\n";
    }
    return out;
}

std::string display_dump() {
    std::string out, error;
    auto script = viewer::DisplayScript::load(display_source, "scale.luau", error);
    check(script != nullptr, "the display's script loads: " + error);
    if (!script) return out;
    for (int n = 0; n < 120; ++n) {
        viewer::DisplayScriptFrame frame{.width = 320, .height = 96, .name = "Scale", .car = 1, .time = 10.0 + n / 30.0};
        const double speed = 80.0 + 60.0 * std::sin(n * 0.05);
        frame.get = [speed](const std::string& name) {
            viewer::ScriptValue value;
            if (name == "Speed") {
                value.kind = viewer::ScriptValue::Kind::number;
                value.number = speed;
            }
            return value;
        };
        std::string set;
        frame.set = [&set](const std::string& name, const viewer::ScriptValue& value) { set += name + "=" + bits(value.number) + " "; };
        frame.measure = [](const viewer::CanvasFont& font, std::string_view text) {
            return std::pair{static_cast<float>(text.size()) * font.size * 0.5f, font.size * 1.25f};
        };
        std::vector<formats::CanvasCommand> commands;
        check(script->draw(frame, commands, error), "the display draws: " + error);
        out += "frame " + std::to_string(n) + " commands " + std::to_string(commands.size()) + " " + set + "\n";
        for (const auto& c : commands) {
            out += std::to_string(static_cast<int>(c.op));
            for (const float v : c.values) out += " " + bits(v);
            out += " |" + c.text + "\n";
        }
    }
    return out;
}

std::string formula_dump() {
    std::string out;
    std::vector<track::FormulaText> formulas;
    {
        track::FormulaText text;
        track::PresetSettings settings;
        settings.radius = 300.0;
        settings.transition = 120.0;
        settings.cant = 90.0;
        track::apply_preset(text, track::FormulaPreset::clothoid, settings);
        formulas.push_back(text);
    }
    {
        // Formulas of the author's own: a curve that swings, a cant in steps, a grade.
        track::FormulaText text;
        text.length = 400.0;
        text.curvature = "math.sin(s / L * math.pi * 2) / 400 + (s > 200 and 1 / 900 or 0)";
        text.cant = "math.floor(s / 50) * 10";
        text.grade = "5 * math.cos(s / 80)";
        formulas.push_back(text);
    }
    for (std::size_t n = 0; n < formulas.size(); ++n) {
        const track::FormulaShape shape(formulas[n]);
        check(shape.ok(), "formula " + std::to_string(n) + " runs" + (shape.errors().empty() ? std::string() : ": " + track::formula_error_message(shape.errors()[0])));
        out += "formula " + std::to_string(n) + " steps " + std::to_string(shape.steps()) + " length " + bits(shape.length()) + "\n";
        for (double s = 0.0; s <= shape.length(); s += 0.5) {
            const auto p = shape.at(s);
            out += bits(p.position.x) + " " + bits(p.position.y) + " " + bits(p.heading) + " " + bits(p.height) + " " + bits(p.grade) + " " + bits(p.cant) +
                   " " + bits(p.curvature) + "\n";
        }
    }
    return out;
}

std::string dump() {
    return distributor_dump() + display_dump() + formula_dump();
}

using script::Budget;
using script::Kind;

constexpr Kind kinds[] = {Kind::other, Kind::distributor, Kind::stock_rules, Kind::display, Kind::track_formula};

// The least budget of one call with which `scenario` still gives `wanted`.
std::uint64_t least_call_budget(const Kind kind, const std::string& wanted, std::string (*scenario)()) {
    const auto usual = script::budget(kind);
    const int before = failures;
    std::uint64_t low = 0, high = usual.call_operations; // low fails, high passes
    while (high - low > 1) {
        const auto middle = low + (high - low) / 2;
        auto tried = usual;
        tried.call_operations = middle;
        script::set_budget(kind, tried);
        const int had = failures;
        std::cerr.setstate(std::ios::failbit); // the tries that stop are expected
        const bool same = scenario() == wanted && failures == had;
        std::cerr.clear();
        (same ? high : low) = middle;
    }
    script::set_budget(kind, usual);
    failures = before;
    return high;
}

// A function `f` of a chunk called in a state of `kind`: how it stopped.
struct Ran {
    bool ok = false;
    script::Stop stop = script::Stop::none;
    std::uint64_t operations = 0;
    std::string error;
};
Ran run(const Kind kind, const std::string& source) {
    Ran out;
    const auto chunk = script::compile(source, "t.luau", out.error);
    script::Vm vm(kind);
    if (!chunk || !vm.run(*chunk, out.error)) {
        out.stop = vm.last_stop();
        out.operations = vm.last_operations();
        return out;
    }
    lua_State* t = vm.thread();
    lua_getglobal(t, "f");
    out.ok = vm.call(0, 0, out.error);
    out.stop = vm.last_stop();
    out.operations = vm.last_operations();
    return out;
}

void budgets() {
    // What the scripts compute does not depend on the budget: the same
    // bytes with the usual budgets and with none at all.
    const auto distributor = distributor_dump();
    const auto display = display_dump();
    const auto formula = formula_dump();
    check(distributor.size() > 50000 && display.size() > 50000 && formula.size() > 50000,
          "the scenarios compute something: " + std::to_string(distributor.size()) + " + " + std::to_string(display.size()) + " + " +
              std::to_string(formula.size()) + " bytes");
    std::vector<Budget> usual;
    for (const auto kind : kinds) {
        usual.push_back(script::budget(kind));
        script::set_budget(kind, Budget{.load_operations = 0, .call_operations = 0, .watchdog = std::chrono::milliseconds(60000)});
    }
    check(distributor_dump() == distributor, "a ВР 292's pressures on the stand: the same bits without a budget");
    check(display_dump() == display, "a display's commands and variables: the same bits without a budget");
    check(formula_dump() == formula, "a formula's geometry: the same bits without a budget");
    for (std::size_t n = 0; n < usual.size(); ++n) script::set_budget(kinds[n], usual[n]);
    check(distributor_dump() == distributor && display_dump() == display && formula_dump() == formula, "and the same again: nothing kept between runs");

    // The usual budgets leave room: what these scenarios need at most.
    const auto step_needs = least_call_budget(Kind::distributor, distributor, distributor_dump);
    const auto draw_needs = least_call_budget(Kind::display, display, display_dump);
    const auto value_needs = least_call_budget(Kind::track_formula, formula, formula_dump);
    std::cout << "  operations a call: a ВР 292's step " << step_needs << " of " << script::budget(Kind::distributor).call_operations
              << ", a display's Draw " << draw_needs << " of " << script::budget(Kind::display).call_operations << ", a formula's value "
              << value_needs << " of " << script::budget(Kind::track_formula).call_operations << "\n";
    check(step_needs * 20 <= script::budget(Kind::distributor).call_operations, "a ВР 292's step: 20 times under its budget");
    check(draw_needs * 20 <= script::budget(Kind::display).call_operations, "a display drawing a scale in loops: 20 times under its budget");
    check(value_needs * 1000 <= script::budget(Kind::track_formula).call_operations, "a formula's value: 1000 times under its budget");

    // Each kind its own: one's budget changed, the others' are as they were.
    {
        auto small = script::budget(Kind::display);
        small.call_operations = 777;
        script::set_budget(Kind::display, small);
        check(script::budget(Kind::display).call_operations == 777 && script::budget(Kind::distributor).call_operations == usual[1].call_operations
                  && script::budget(Kind::track_formula).call_operations == usual[4].call_operations,
              "a kind's budget is its own");
        script::set_budget(Kind::display, usual[3]);
        check(usual[1].call_operations != usual[3].call_operations && usual[3].call_operations != usual[4].call_operations,
              "the kinds' usual budgets differ");
    }
}

void stops() {
    const std::string endless = "function f() while true do end end\n";
    // Stopped by the count, at the same operation every time and whatever
    // the processor's speed: one past the budget.
    for (const auto kind : {Kind::distributor, Kind::display, Kind::track_formula, Kind::stock_rules}) {
        const auto most = script::budget(kind).call_operations;
        const auto first = run(kind, endless);
        const auto second = run(kind, endless);
        check(!first.ok && first.stop == script::Stop::operations && first.error.find("operations limit") != std::string::npos,
              "an endless loop stopped by the operations: " + first.error);
        check(first.operations == most + 1 && second.operations == first.operations,
              "at the same operation each time: " + std::to_string(first.operations) + " and " + std::to_string(second.operations));
    }
    // The chunk itself (its top level) under the load budget.
    {
        const auto loading = run(Kind::display, "while true do end\nfunction f() end\n");
        check(!loading.ok && loading.stop == script::Stop::operations && loading.operations == script::budget(Kind::display).load_operations + 1,
              "a chunk that never ends stopped as it loads: " + std::to_string(loading.operations));
    }
    // A script within its budget: counted, not stopped; the count is the
    // same each time.
    {
        const std::string sums = "function f() local x = 0 for i = 1, 1000 do x += i end return x end\n";
        const auto a = run(Kind::distributor, sums);
        const auto b = run(Kind::distributor, sums);
        check(a.ok && a.stop == script::Stop::none && a.operations >= 1000 && a.operations < 1100 && a.operations == b.operations,
              "a loop of 1000 rounds: about 1000 operations, the same each time: " + std::to_string(a.operations));
    }
    // An error of the script's own is not a budget's.
    {
        const auto broken = run(Kind::display, "function f() error('own') end\n");
        check(!broken.ok && broken.stop == script::Stop::error && broken.error.find("own") != std::string::npos, "a script's own error told as such");
    }
    // The watchdog stays: without a budget of operations the real time stops a script that hangs.
    {
        const auto usual = script::budget(Kind::other);
        script::set_budget(Kind::other, Budget{.load_operations = 0, .call_operations = 0, .watchdog = std::chrono::milliseconds(50)});
        const auto started = std::chrono::steady_clock::now();
        const auto hung = run(Kind::other, endless);
        const auto took = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
        script::set_budget(Kind::other, usual);
        check(!hung.ok && hung.stop == script::Stop::watchdog && hung.error.find("real time") != std::string::npos, "the watchdog stops a script that hangs: " + hung.error);
        check(took >= 0.04 && took < 5.0, "after its real time: " + std::to_string(took) + " s");
    }
    // A state's own watchdog (set_time_limit) before its kind's.
    {
        std::string error;
        const auto usual = script::budget(Kind::other);
        script::set_budget(Kind::other, Budget{.load_operations = 0, .call_operations = 0, .watchdog = std::chrono::milliseconds(60000)});
        const auto chunk = script::compile(endless, "own.luau", error);
        script::Vm vm(Kind::other);
        check(chunk && vm.run(*chunk, error), "a chunk for the state's own watchdog: " + error);
        vm.set_time_limit(std::chrono::milliseconds(30));
        lua_getglobal(vm.thread(), "f");
        check(!vm.call(0, 0, error) && vm.last_stop() == script::Stop::watchdog, "a state's own watchdog kept");
        script::set_budget(Kind::other, usual);
    }
}

// The formulas: a value that never ends, a stretch whose formulas together
// take too much, both by the count.
void formulas() {
    track::FormulaText text;
    text.length = 100.0;
    text.curvature = "(function() while true do end end)()";
    const track::FormulaShape endless(text);
    check(!endless.ok() && endless.errors().front().message == "the formula ran past its operations limit",
          "a formula that never ends: stopped by its operations");
    text.length = 4000.0;
    text.curvature = "(function() local x = 0 for i = 1, 4000 do x += i end return x * 0 end)()";
    const track::FormulaShape heavy(text);
    check(!heavy.ok() && heavy.errors().front().message.starts_with("the formulas take too many operations (over 50 million for the stretch)"),
          "a stretch of heavy formulas: stopped by the stretch's operations"
              + (heavy.errors().empty() ? std::string() : ": " + heavy.errors().front().message));
    // The heaviest formula named, with what one value of it costs.
    if (!heavy.errors().empty()) {
        const auto& e = heavy.errors().front();
        const auto cost = e.arguments.size() == 1 ? std::strtoull(e.arguments[0].c_str(), nullptr, 10) : 0;
        check(e.field == track::FormulaField::curvature && cost >= 4000 && cost < 4100,
              "the heavy formula named with its cost a value: " + track::formula_error_message(e));
    }
    const track::FormulaShape again(text);
    check(!again.ok() && again.errors().front().at == heavy.errors().front().at, "at the same place each time");
    text.length = 100.0;
    const track::FormulaShape light(text);
    check(light.ok(), "the same formulas on a short stretch are built");
}

} // namespace

int main(int argc, char** argv) {
    if (argc == 3 && std::string(argv[1]) == "--dump") {
        const auto text = dump();
        std::ofstream out(argv[2], std::ios::binary);
        out << text;
        std::cout << "script budget: dumped " << text.size() << " bytes\n";
        return failures == 0 ? 0 : 1;
    }
    budgets();
    stops();
    formulas();
    if (failures == 0) std::cout << "script budget: all checks passed\n";
    return failures == 0 ? 0 : 1;
}
