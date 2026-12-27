// The map editor's look (ui/look.hpp, docs/editor.md "The editor's look"),
// with ImGui and no window: the editor's frame (editor::Host) puts its
// style and font on its own windows and takes them off again, so ImGui's
// style and font before the frame, between its two halves (where the
// game's windows are drawn) and after it are the same; the editor's bars
// do get the look; the icons are glyphs of its fonts; the scale changes
// the sizes; the toolbar is one row in a window 1920 wide and more rows in
// a narrow one; without a project the start screen is on the Edit picture.

#include <openrts/editor/host.hpp>
#include <openrts/ui/look.hpp>
#include <openrts/ui/text.hpp>

#include <imgui.h>
#include <imgui_internal.h>

#include <cmath>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <string>

namespace {

namespace editor = openrts::editor;
namespace look = openrts::ui::look;

int failures = 0;

void check(const bool ok, const std::string& what) {
    if (!ok) {
        std::cerr << "FAIL: " << what << '\n';
        ++failures;
    }
}

[[nodiscard]] bool same(const ImVec2& a, const ImVec2& b) {
    return a.x == b.x && a.y == b.y;
}

// The style's every colour and the sizes a window is laid out by.
[[nodiscard]] bool same_style(const ImGuiStyle& a, const ImGuiStyle& b) {
    for (int i = 0; i < ImGuiCol_COUNT; ++i)
        if (std::memcmp(&a.Colors[i], &b.Colors[i], sizeof(ImVec4)) != 0) return false;
    return a.Alpha == b.Alpha && a.DisabledAlpha == b.DisabledAlpha && same(a.WindowPadding, b.WindowPadding)
           && a.WindowRounding == b.WindowRounding && a.WindowBorderSize == b.WindowBorderSize && same(a.WindowMinSize, b.WindowMinSize)
           && a.WindowMenuButtonPosition == b.WindowMenuButtonPosition && a.ChildRounding == b.ChildRounding
           && a.ChildBorderSize == b.ChildBorderSize && a.PopupRounding == b.PopupRounding && a.PopupBorderSize == b.PopupBorderSize
           && same(a.FramePadding, b.FramePadding) && a.FrameRounding == b.FrameRounding && a.FrameBorderSize == b.FrameBorderSize
           && same(a.ItemSpacing, b.ItemSpacing) && same(a.ItemInnerSpacing, b.ItemInnerSpacing) && same(a.CellPadding, b.CellPadding)
           && a.IndentSpacing == b.IndentSpacing && a.ScrollbarSize == b.ScrollbarSize && a.ScrollbarRounding == b.ScrollbarRounding
           && a.GrabMinSize == b.GrabMinSize && a.GrabRounding == b.GrabRounding && a.TabRounding == b.TabRounding
           && a.TabBorderSize == b.TabBorderSize && a.TabBarBorderSize == b.TabBarBorderSize && a.TabBarOverlineSize == b.TabBarOverlineSize
           && a.SeparatorTextBorderSize == b.SeparatorTextBorderSize && same(a.SeparatorTextPadding, b.SeparatorTextPadding)
           && a.DockingSeparatorSize == b.DockingSeparatorSize;
}

struct Seen {
    ImGuiStyle style;
    ImFont* font = nullptr;
    float font_size = 0.0f;
    int fonts = 0, colours = 0, vars = 0; // the stacks' sizes
};

[[nodiscard]] Seen see() {
    const ImGuiContext& g = *ImGui::GetCurrentContext();
    return {ImGui::GetStyle(), ImGui::GetFont(), ImGui::GetFontSize(), g.FontStack.Size, g.ColorStack.Size, g.StyleVarStack.Size};
}

[[nodiscard]] bool same(const Seen& a, const Seen& b) {
    return same_style(a.style, b.style) && a.font == b.font && a.font_size == b.font_size && a.fonts == b.fonts && a.colours == b.colours
           && a.vars == b.vars;
}

// The fonts as the viewer loads them: the program's own first, then the editor's.
void load_fonts(const float scale) {
    auto& io = ImGui::GetIO();
    io.Fonts->Clear();
    io.Fonts->AddFontDefault();
    look::install(scale);
    unsigned char* pixels = nullptr;
    int width = 0, height = 0;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
}

// The editor's style, as a scope puts it on (a scope is for inside a frame).
[[nodiscard]] ImGuiStyle look_style() {
    ImGui::NewFrame();
    ImGuiStyle style;
    {
        const look::Scope on;
        style = ImGui::GetStyle();
    }
    ImGui::Render();
    return style;
}

// A window of the game's, drawn between the editor's two halves: what it sees.
struct GameWindow {
    Seen seen;
    ImVec2 padding{};
};

// The window's width in the frames that follow.
float display_width = 1600.0f;

// One frame of the editor round a window of the game's.
GameWindow frame(editor::Host& host, Seen& before, Seen& between, Seen& after) {
    auto& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(display_width, 900.0f);
    io.DeltaTime = 1.0f / 60.0f;
    ImGui::NewFrame();
    before = see();
    editor::FrameState state;
    state.route = "a route";
    state.fps = 60.0f;
    host.begin_frame(state);
    between = see();
    GameWindow game;
    ImGui::SetNextWindowPos({300.0f, 300.0f}, ImGuiCond_Always);
    ImGui::SetNextWindowSize({300.0f, 200.0f}, ImGuiCond_Always);
    if (ImGui::Begin("the game's window")) {
        game.seen = see();
        game.padding = ImGui::GetCurrentWindow()->WindowPadding;
        ImGui::TextUnformatted("the game's text");
    }
    ImGui::End();
    host.end_frame(nullptr);
    after = see();
    ImGui::Render();
    return game;
}

} // namespace

int main() {
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path scratch = fs::temp_directory_path(ec) / "openrts_editor_look_test";
    fs::remove_all(scratch, ec);
    fs::create_directories(scratch, ec);

    ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
    ImGui::StyleColorsDark();

    // Not installed: nothing changes, the helpers still answer.
    check(!look::installed(), "not installed at first");
    check(look::scale() == 1.0f && look::px(10.0f) == 10.0f, "not installed: the scale is 1");
    check(std::strlen(look::glyph(look::Icon::play)) == 0, "not installed: an icon is no text");
    check(look::label(look::Icon::save, "Save") == "Save", "not installed: a label without its icon");

    load_fonts(1.0f);
    check(look::installed(), "installed");
    check(io.Fonts->Fonts[0] != look::font(look::Font::text) || io.Fonts->Fonts.Size == 1, "the program's own font stays the first");
    const ImFont* game_font = io.Fonts->Fonts[0];
    ImFont* text = look::font(look::Font::text);
    const bool own_font = text != game_font; // a system font was found
    if (own_font) check(text->FontSize == 16.0f, "the text font is 16 px at 100 %, got " + std::to_string(text->FontSize));

    // The icons: text of three bytes each, glyphs of the editor's fonts, drawn.
    check(std::strlen(look::glyph(look::Icon::play)) == 3, "an icon is one character");
    check(std::strlen(look::glyph(look::Icon::none)) == 0, "no icon: no text");
    check(look::label(look::Icon::save, "Save") == std::string(look::glyph(look::Icon::save)) + "Save", "a label with its icon");
    int with_glyph = 0, drawn = 0;
    for (std::size_t i = 0; i < look::icon_count; ++i) {
        const ImFontGlyph* glyph = text->FindGlyphNoFallback(static_cast<ImWchar>(0xE000 + i));
        if (!glyph) continue;
        ++with_glyph;
        // Some of its pixels are lit.
        const int x0 = static_cast<int>(glyph->U0 * static_cast<float>(io.Fonts->TexWidth) + 0.5f);
        const int y0 = static_cast<int>(glyph->V0 * static_cast<float>(io.Fonts->TexHeight) + 0.5f);
        const int x1 = static_cast<int>(glyph->U1 * static_cast<float>(io.Fonts->TexWidth) + 0.5f);
        const int y1 = static_cast<int>(glyph->V1 * static_cast<float>(io.Fonts->TexHeight) + 0.5f);
        int lit = 0;
        for (int y = y0; y < y1; ++y)
            for (int x = x0; x < x1; ++x)
                if (io.Fonts->TexPixelsAlpha8[y * io.Fonts->TexWidth + x] > 128) ++lit;
        if (lit >= 4) ++drawn;
    }
    check(with_glyph == static_cast<int>(look::icon_count), "every icon is a glyph of the text font, got " + std::to_string(with_glyph));
    check(drawn == static_cast<int>(look::icon_count), "every icon is drawn, got " + std::to_string(drawn));
    if (const ImFontGlyph* play = text->FindGlyphNoFallback(static_cast<ImWchar>(0xE000)); play && own_font)
        check(play->X1 - play->X0 >= 14.0f && play->AdvanceX > play->X1 - play->X0, "an icon is as large as the text, got "
                                                                                      + std::to_string(play->X1 - play->X0));

    {
        editor::Host host(editor::Options{
            .layout_file = scratch / "editor_layout.ini",
            .settings_file = scratch / "editor.json5",
            .version = "test",
        });
        check(host.ui_scale() == 1.0f, "the scale is the system's (1) until one is chosen");
        const ImGuiStyle own = ImGui::GetStyle();
        for (int i = 0; i < 4; ++i) {
            Seen before, between, after;
            const auto game = frame(host, before, between, after);
            const std::string n = " (frame " + std::to_string(i) + ")";
            check(same(before, between), "ImGui's style and font after the editor's first half as before it" + n);
            check(same(before, after), "ImGui's style and font after the editor's frame as before it" + n);
            check(same_style(own, after.style), "the style is ImGui's own" + n);
            check(before.font == game_font && after.font == game_font, "the font is the program's own" + n);
            check(game.seen.font == game_font && same_style(game.seen.style, own), "the game's window has the program's style and font" + n);
            check(same(game.padding, own.WindowPadding), "the game's window is laid out by the program's style" + n);
        }
        // The editor's own windows do have the look.
        const ImGuiStyle own_look = look_style();
        check(!same_style(own, own_look), "the editor's style differs from ImGui's own");
        const ImGuiWindow* toolbar = ImGui::FindWindowByName("##editor_toolbar");
        check(toolbar != nullptr, "the editor's toolbar is there");
        if (toolbar) check(same(toolbar->WindowPadding, ImVec2(look::px(8.0f), look::px(6.0f))), "the toolbar has its own padding, the look's scale in it");
        check(ImGui::FindWindowByName("###editor_edit") != nullptr, "the Edit panel is there");
        // No project is open: the start screen is on the Edit picture.
        const auto start_screen = []() -> const ImGuiWindow* {
            for (const ImGuiWindow* window : ImGui::GetCurrentContext()->Windows)
                if (std::strstr(window->Name, "##start_screen")) return window;
            return nullptr;
        };
        const ImGuiWindow* start = start_screen();
        check(start != nullptr, "without a project the start screen is on the Edit picture");
        if (start) check(start->Size.x >= 200.0f && start->Size.y >= 100.0f, "the start screen has its cards, got " + std::to_string(start->Size.y));

        // The toolbar is as high as its rows: one in a window 1920 wide, in
        // Russian and in English (by Segoe UI's widths: another system's
        // font may need more room), more in a narrow window.
        const auto toolbar_height = [&host](const float width, const openrts::ui::UiLanguage language) {
            openrts::ui::set_ui_language(language);
            display_width = width;
            Seen before, between, after;
            frame(host, before, between, after);
            frame(host, before, between, after);
            const ImGuiWindow* bar = ImGui::FindWindowByName("##editor_toolbar");
            return bar ? bar->Size.y : 0.0f;
        };
        const float one_row = 28.0f + 12.0f; // a button and the bar's padding at 100 %
        const float narrow = toolbar_height(1000.0f, openrts::ui::UiLanguage::russian);
        check(narrow > one_row + 20.0f, "a narrow window: the toolbar in more rows, got " + std::to_string(narrow));
        if (std::string(text->GetDebugName()).find("segoeui") != std::string::npos) {
            const float russian = toolbar_height(1920.0f, openrts::ui::UiLanguage::russian);
            check(russian == one_row, "1920 wide, Russian: the toolbar is one row, got " + std::to_string(russian));
            const float english = toolbar_height(1920.0f, openrts::ui::UiLanguage::english);
            check(english == one_row, "1920 wide, English: the toolbar is one row, got " + std::to_string(english));
            const float small = toolbar_height(1280.0f, openrts::ui::UiLanguage::russian);
            check(small == one_row * 2.0f - 12.0f + 4.0f, "1280 wide, Russian: the toolbar is two rows, got " + std::to_string(small));
        }
        openrts::ui::set_ui_language(openrts::ui::UiLanguage::russian);
        display_width = 1600.0f;

        // Scopes nest; one that is off does nothing.
        ImGui::NewFrame();
        const Seen outside = see();
        {
            const look::Scope on;
            const Seen inside = see();
            check(inside.font == text && !same_style(inside.style, outside.style), "a scope puts the look on");
            {
                const look::Scope again;
                check(same(see(), inside), "a scope inside a scope changes nothing");
            }
            check(same(see(), inside), "the inner scope's end leaves the look on");
            const look::Scope off(false);
            check(same(see(), inside), "a scope that is off changes nothing");
        }
        check(same(see(), outside), "the scope's end takes the look off");
        ImGui::Render();
    }
    check(fs::exists(scratch / "editor.json5"), "the editor's settings are written");

    // Another scale: the fonts and the style's sizes with it.
    const ImVec2 padding_100 = look_style().FramePadding;
    load_fonts(1.5f);
    check(look::scale() == 1.5f && look::px(10.0f) == 15.0f, "the scale is 150 %");
    if (own_font) check(look::font(look::Font::text)->FontSize == 24.0f, "the text font is 24 px at 150 %");
    check(look_style().FramePadding.x == std::trunc(padding_100.x * 1.5f), "the style's sizes are 150 % too");
    load_fonts(5.0f);
    check(look::scale() == 2.0f, "the scale is 200 % at most");

    ImGui::DestroyContext();
    fs::remove_all(scratch, ec);
    if (failures == 0) std::cout << "editor_look_test: ok\n";
    return failures == 0 ? 0 : 1;
}
