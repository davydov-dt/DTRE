// A train display's canvas (docs/train-displays.md, "The canvas"): the
// commands' checks (formats/display_canvas.hpp), their carrying out into
// triangles and texts (viewer/src/display_canvas), and a display's Luau
// script drawing with Garry's Mod's surface functions
// (viewer/src/display_script): a running line, colours, texts measured,
// the display's variables read and set, a script that loops for ever
// stopped. No GPU.
#include <cmath>
#include <iostream>
#include <string>
#include <vector>

#include <openrts/formats/display_canvas.hpp>

#include "../viewer/src/display_canvas.hpp"
#include "../viewer/src/display_script.hpp"

namespace {

using namespace openrts;
using formats::CanvasCommand;
using formats::CanvasOp;

int failures = 0;

void check(const bool condition, const std::string& what) {
    if (!condition) {
        std::cerr << "FAIL: " << what << '\n';
        ++failures;
    }
}

// What a painter was asked for.
struct Recorder final : viewer::CanvasPainter {
    struct Fill {
        std::vector<viewer::CanvasVertex> vertices;
        std::vector<int> indices;
        std::string material;
    };
    struct Text {
        viewer::CanvasFont font;
        float x, y;
        viewer::CanvasColour colour;
        std::string text;
    };
    std::vector<Fill> fills;
    std::vector<Text> texts;
    std::vector<std::optional<viewer::CanvasRect>> scissors;

    void fill(std::span<const viewer::CanvasVertex> vertices, std::span<const int> indices, const std::string& material) override {
        fills.push_back({{vertices.begin(), vertices.end()}, {indices.begin(), indices.end()}, material});
    }
    void text(const viewer::CanvasFont& font, const float x, const float y, const viewer::CanvasColour colour, std::string_view text) override {
        texts.push_back({font, x, y, colour, std::string(text)});
    }
    // Each byte 10 px of a 20 px font, a line 1.25 of the size.
    float text_width(const viewer::CanvasFont& font, std::string_view text) override {
        return static_cast<float>(text.size()) * font.size * 0.5f;
    }
    float line_height(const viewer::CanvasFont& font) override { return font.size * 1.25f; }
    void scissor(const std::optional<viewer::CanvasRect>& rect) override { scissors.push_back(rect); }
};

[[nodiscard]] bool near(const float a, const float b) { return std::fabs(a - b) < 1e-3f; }

void commands_checked() {
    check(formats::canvas_command_valid({CanvasOp::rect, {1, 2, 3, 4}, {}}), "a rect of four numbers taken");
    check(!formats::canvas_command_valid({CanvasOp::rect, {1, 2, 3}, {}}), "a rect of three numbers refused");
    check(!formats::canvas_command_valid({CanvasOp::rect, {1, 2, 3, NAN}, {}}), "a rect with NaN refused");
    check(!formats::canvas_command_valid({CanvasOp::rect, {1, 2, 3, 1e9f}, {}}), "a rect far off refused");
    check(formats::canvas_command_valid({CanvasOp::draw_color, {255, 0, 0}, {}}), "a colour without alpha taken");
    check(!formats::canvas_command_valid({CanvasOp::poly, {0, 0, 0, 0, 1, 1, 0, 0}, {}}), "a polygon of two points refused");
    check(!formats::canvas_command_valid({CanvasOp::poly, {0, 0, 0, 0, 1, 1, 0, 0, 2, 2, 0}, {}}), "a polygon's half point refused");
    check(!formats::canvas_command_valid({CanvasOp::scissor, {1, 2}, {}}), "a scissor of two numbers refused");
    check(formats::canvas_command_valid({CanvasOp::scissor, {}, {}}), "a scissor without numbers taken (off)");
    check(!formats::canvas_command_valid({static_cast<CanvasOp>(99), {}, {}}), "an unknown command refused");
    check(!formats::canvas_command_valid({CanvasOp::text, {}, std::string(formats::canvas_max_text + 1, 'a')}), "a text too long refused");
}

void commands_carried_out() {
    const std::vector<CanvasCommand> list = {
        {CanvasOp::draw_color, {255, 0, 0, 128}, {}},
        {CanvasOp::rect, {10, 20, 30, 40}, {}},
        {CanvasOp::outlined_rect, {0, 0, 100, 50, 2}, {}},
        {CanvasOp::line, {0, 0, 10, 0, 2}, {}},
        {CanvasOp::rect, {1, 2}, {}}, // left out
        {CanvasOp::material, {}, "arrow.png"},
        {CanvasOp::textured_rect_uv, {0, 0, 64, 32, 0.5f, 0, 1, 1}, {}},
        {CanvasOp::textured_rect_rotated, {50, 50, 20, 10, 90}, {}},
        {CanvasOp::text_color, {0, 255, 0}, {}},
        {CanvasOp::font, {20, 1}, "Consolas"},
        {CanvasOp::text_pos, {100, 5}, {}},
        {CanvasOp::text, {}, "abc"},
        {CanvasOp::text, {}, "de"},
        {CanvasOp::text, {1}, "xy"},
        {CanvasOp::scissor, {-10, 10, 50, 1000}, {}},
        {CanvasOp::circle, {50, 50, 10, 0}, {}},
        {CanvasOp::circle, {50, 50, 10, 2}, {}},
    };
    Recorder painter;
    const auto drawn = viewer::run_canvas(list, painter, 200.0f, 100.0f);
    check(drawn == 10, "ten of the commands draw (one left out), got " + std::to_string(drawn));
    check(painter.fills.size() == 7, "seven shapes filled");
    if (painter.fills.size() == 7) {
        const auto& rect = painter.fills[0];
        check(rect.vertices.size() == 4 && rect.indices.size() == 6 && rect.material.empty(), "a rect: two triangles untextured");
        check(rect.vertices[0].colour.r == 255 && rect.vertices[0].colour.a == 128, "a rect in the draw colour");
        check(near(rect.vertices[2].x, 40) && near(rect.vertices[2].y, 60), "a rect's far corner");
        check(painter.fills[1].indices.size() == 24, "an outlined rect: four bars");
        const auto& line = painter.fills[2];
        check(near(line.vertices[0].y, 1) && near(line.vertices[3].y, -1), "a line two pixels wide about its axis");
        const auto& uv = painter.fills[3];
        check(uv.material == "arrow.png" && near(uv.vertices[0].u, 0.5f) && near(uv.vertices[1].u, 1.0f), "a textured rect's UV");
        const auto& turned = painter.fills[4];
        // 90° counter-clockwise: the top left corner (-10, -5) goes to (-5, +10) below left.
        check(near(turned.vertices[0].x, 45) && near(turned.vertices[0].y, 60), "a rect turned 90 degrees counter-clockwise");
        check(painter.fills[5].indices.size() == 3 * 16 && painter.fills[6].indices.size() == 6 * 16, "a disc and a ring");
    }
    check(painter.texts.size() == 3, "three texts drawn");
    if (painter.texts.size() == 3) {
        check(painter.texts[0].font.family == "Consolas" && painter.texts[0].font.bold && near(painter.texts[0].font.size, 20),
              "the text in its font");
        check(painter.texts[0].colour.g == 255 && painter.texts[0].colour.r == 0, "the text in its colour");
        check(near(painter.texts[0].x, 100) && near(painter.texts[1].x, 130), "the next text goes on after the first");
        check(near(painter.texts[2].x, 150 - 10), "a centred text about its position");
    }
    check(painter.scissors.size() == 2 && painter.scissors[0] && near(painter.scissors[0]->x, 0) && near(painter.scissors[0]->w, 40)
              && near(painter.scissors[0]->h, 90) && !painter.scissors[1],
          "the scissor kept on the display, lifted at the end");
}

void limit_kept() {
    std::vector<CanvasCommand> many(formats::canvas_max_commands + 10, CanvasCommand{CanvasOp::rect, {0, 0, 1, 1}, {}});
    Recorder painter;
    check(viewer::run_canvas(many, painter, 10, 10) == formats::canvas_max_commands, "no more commands than the limit drawn");
}

const char* const ticker = R"(
-- A running line, as in Garry's Mod.
local shown = 0
function Draw(display)
    shown += 1
    surface.SetDrawColor(0, 0, 0, 255)
    surface.DrawRect(0, 0, display.Width, display.Height)
    surface.SetFont("Arial", 20, true)
    surface.SetTextColor(255, 200, 0)
    surface.SetTextPos(CurTime() % 100, 0)
    surface.DrawText("Строка")
    local w, h = surface.GetTextSize("Строка")
    local x, y = surface.GetTextPos()
    surface.SetDrawColor({r = 1, g = 2, b = 3})
    surface.DrawPoly({{x = 0, y = 0}, {x = 10, y = 0}, {x = 10, y = 10, u = 1, v = 1}})
    surface.SetScissor(0, 0, 10, 10)
    surface.SetScissor()
    display:Set("Shown", shown)
    display:Set("Width", w)
    display:Set("After", x)
    display:Set("Speed2", (display:Get("Speed") or 0) * 2)
end
)";

void script_draws() {
    std::string error;
    auto script = viewer::DisplayScript::load(ticker, "ticker.luau", error);
    check(script != nullptr, "the running line loads: " + error);
    if (!script) return;
    std::vector<std::pair<std::string, viewer::ScriptValue>> set;
    viewer::DisplayScriptFrame frame{.width = 256, .height = 64, .name = "Ticker", .car = 1, .time = 123.5};
    frame.get = [](const std::string& name) {
        viewer::ScriptValue value;
        if (name == "Speed") {
            value.kind = viewer::ScriptValue::Kind::number;
            value.number = 40.0;
        }
        return value;
    };
    frame.set = [&](const std::string& name, const viewer::ScriptValue& value) { set.emplace_back(name, value); };
    frame.measure = [](const viewer::CanvasFont& font, std::string_view text) {
        return std::pair{static_cast<float>(text.size()) * font.size * 0.5f, font.size * 1.25f};
    };
    std::vector<CanvasCommand> out;
    check(script->draw(frame, out, error), "the running line draws: " + error);
    check(out.size() == 10, "the running line's commands, got " + std::to_string(out.size()));
    if (out.size() == 10) {
        check(out[0].op == CanvasOp::draw_color && near(out[0].values[3], 255), "the draw colour");
        check(out[1].op == CanvasOp::rect && near(out[1].values[2], 256) && near(out[1].values[3], 64), "a rect over the display");
        check(out[2].op == CanvasOp::font && out[2].text == "Arial" && near(out[2].values[0], 20) && near(out[2].values[1], 1), "the font");
        check(out[4].op == CanvasOp::text_pos && near(out[4].values[0], 23.5f), "CurTime() % 100 places the text");
        check(out[5].op == CanvasOp::text && out[5].text == "Строка", "the text in Cyrillic");
        check(out[6].op == CanvasOp::draw_color && near(out[6].values[0], 1) && near(out[6].values[3], 255), "a Color table");
        check(out[7].op == CanvasOp::poly && out[7].values.size() == 12 && near(out[7].values[10], 1), "a polygon with its UV");
        check(out[8].op == CanvasOp::scissor && out[8].values.size() == 4 && out[9].values.empty(), "the scissor set and lifted");
        Recorder painter;
        check(viewer::run_canvas(out, painter, 256, 64) == 3, "the script's commands carried out");
    }
    check(set.size() == 4, "the script set its variables");
    if (set.size() == 4) {
        check(set[0].first == "Shown" && set[0].second.number == 1.0, "a variable kept between drawings (1st)");
        check(set[1].first == "Width" && near(static_cast<float>(set[1].second.number), 12 * 10), "GetTextSize measured (12 bytes)");
        check(near(static_cast<float>(set[2].second.number), 23.5f + 120), "DrawText moved the text's place on");
        check(set[3].second.number == 80.0, "display:Get read a variable");
    }
    set.clear();
    check(script->draw(frame, out, error) && !set.empty() && set[0].second.number == 2.0, "a variable kept between drawings (2nd)");
}

void script_hears_buttons() {
    std::string error;
    auto script = viewer::DisplayScript::load(R"(
local pressed = 0
function Event(display, name, value)
    if name == "horn" then pressed += tonumber(value) end
    surface.DrawRect(0, 0, 1, 1) -- nothing drawn from here
end
function Draw(display)
    display:Set("Pressed", pressed)
end
)", "buttons.luau", error);
    check(script != nullptr, "a script with Event loads: " + error);
    if (!script) return;
    double pressed = -1.0;
    viewer::DisplayScriptFrame frame;
    frame.set = [&](const std::string& name, const viewer::ScriptValue& value) {
        if (name == "Pressed") pressed = value.number;
    };
    std::vector<CanvasCommand> out;
    check(script->event(frame, "horn", "2", error) && script->event(frame, "other", "5", error), "its Event called: " + error);
    check(script->draw(frame, out, error) && pressed == 2.0 && out.empty(), "the button's click seen by its Draw");
    auto without = viewer::DisplayScript::load("function Draw(d) end", "plain.luau", error);
    check(without && without->event(frame, "horn", "1", error), "a script without Event: a click is nothing to it");
}

void scripts_refused() {
    std::string error;
    check(!viewer::DisplayScript::load("local x = 1", "none.luau", error) && error.find("Draw") != std::string::npos,
          "a script without Draw refused");
    check(!viewer::DisplayScript::load("function Draw( end", "bad.luau", error) && error.find("bad.luau") != std::string::npos,
          "a script that does not compile refused with its name");
    auto loop = viewer::DisplayScript::load("function Draw(d) while true do end end", "loop.luau", error);
    check(loop != nullptr, "a looping script loads");
    if (loop) {
        std::vector<CanvasCommand> out;
        viewer::DisplayScriptFrame frame;
        check(!loop->draw(frame, out, error) && error.find("operations limit") != std::string::npos, "a script looping for ever stopped");
    }
    auto bad = viewer::DisplayScript::load("function Draw(d) surface.DrawRect(1, 2) end", "args.luau", error);
    if (bad) {
        std::vector<CanvasCommand> out;
        viewer::DisplayScriptFrame frame;
        check(!bad->draw(frame, out, error) && !error.empty(), "a missing number is an error");
    }
    auto many = viewer::DisplayScript::load("function Draw(d) for i = 1, 2000 do surface.DrawRect(0, 0, 1, 1) end end", "many.luau", error);
    if (many) {
        std::vector<CanvasCommand> out;
        viewer::DisplayScriptFrame frame;
        check(many->draw(frame, out, error) && out.size() == formats::canvas_max_commands && many->dropped() == 2000 - formats::canvas_max_commands,
              "no more commands than the limit kept, the rest counted");
    }
}

} // namespace

int main() {
    commands_checked();
    commands_carried_out();
    limit_kept();
    script_draws();
    script_hears_buttons();
    scripts_refused();
    if (failures) {
        std::cerr << failures << " check(s) failed\n";
        return 1;
    }
    std::cout << "display canvas: all checks passed\n";
    return 0;
}
