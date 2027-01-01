// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The map editor's look (docs/editor.md, "The editor's look"): one place
// for its colours, spacing, fonts and icons, and the few widgets its
// windows share: a button with an icon, a card, a section's header, a
// row of a form, an empty state, a message that fades. Kin to the start
// menu's (viewer/src/menu_style.hpp): the same calm dark, one accent.
//
// It is not ImGui's style of the whole program. Scope puts it on round the
// editor's own windows and takes it off again, so the game's windows (the
// inspector on F12, the panel, the console, the HUD in the Play tab) look
// as they always did; ImGui's style after the editor's frame is the one
// before it (tests/editor_look_test.cpp).
//
// A window that moves to it: `const ui::look::Scope look;` before its
// Begin when it may be drawn outside Host's frame, then the helpers below
// in place of plain buttons, CollapsingHeader and two-column tables. Sizes
// in its code go through px() or come from the font's size, never plain
// pixels: the interface scales (100..200 %).

#include <imgui.h>

#include <cstddef>
#include <string>
#include <vector>

namespace openrts::ui::look {

// --- Colours -------------------------------------------------------------

namespace colour {
// Surfaces, from the deepest: the window behind the docks and the bars, a
// docked window's body, what lies on it (a card, a popup, a table's head),
// an input.
inline constexpr ImVec4 base{0.086f, 0.094f, 0.114f, 1.0f};
inline constexpr ImVec4 panel{0.108f, 0.118f, 0.142f, 1.0f};
inline constexpr ImVec4 raised{0.140f, 0.153f, 0.184f, 1.0f};
inline constexpr ImVec4 field{0.168f, 0.184f, 0.221f, 1.0f};
inline constexpr ImVec4 field_hovered{0.203f, 0.223f, 0.267f, 1.0f};
inline constexpr ImVec4 field_active{0.235f, 0.260f, 0.313f, 1.0f};
inline constexpr ImVec4 button{0.185f, 0.203f, 0.244f, 1.0f};
inline constexpr ImVec4 button_hovered{0.230f, 0.254f, 0.305f, 1.0f};
inline constexpr ImVec4 button_active{0.268f, 0.298f, 0.358f, 1.0f};
inline constexpr ImVec4 border{0.208f, 0.227f, 0.272f, 1.0f};
inline constexpr ImVec4 border_soft{0.160f, 0.175f, 0.210f, 1.0f};
// The rim of a field, a tick box, a round switch, a button, a popup: an
// empty box is seen on the panel.
inline constexpr ImVec4 rim{0.315f, 0.345f, 0.415f, 1.0f};
// Text: what is read, what explains, what is off.
inline constexpr ImVec4 text{0.900f, 0.918f, 0.948f, 1.0f};
inline constexpr ImVec4 text_dim{0.610f, 0.645f, 0.710f, 1.0f};
inline constexpr ImVec4 text_faint{0.440f, 0.470f, 0.530f, 1.0f};
// The one accent: what is chosen, what is on, the main button.
inline constexpr ImVec4 accent{0.235f, 0.510f, 0.910f, 1.0f};
inline constexpr ImVec4 accent_hovered{0.330f, 0.590f, 0.965f, 1.0f};
inline constexpr ImVec4 accent_soft{0.172f, 0.290f, 0.470f, 1.0f};
inline constexpr ImVec4 accent_text{0.480f, 0.700f, 1.000f, 1.0f};
// States.
inline constexpr ImVec4 good{0.345f, 0.760f, 0.480f, 1.0f};
inline constexpr ImVec4 warn{0.960f, 0.745f, 0.330f, 1.0f};
inline constexpr ImVec4 bad{0.945f, 0.435f, 0.415f, 1.0f};
// The axes, as the gizmo draws them.
inline constexpr ImVec4 axis_x{0.905f, 0.365f, 0.375f, 1.0f};
inline constexpr ImVec4 axis_y{0.490f, 0.775f, 0.345f, 1.0f};
inline constexpr ImVec4 axis_z{0.335f, 0.575f, 0.970f, 1.0f};
} // namespace colour

enum class Tone : unsigned char { neutral, accent, good, warn, bad };
[[nodiscard]] ImVec4 tone_colour(Tone tone);
[[nodiscard]] ImU32 u32(const ImVec4& colour, float alpha = 1.0f);

// --- Icons ---------------------------------------------------------------

// openRTS's own, drawn by ui/src/look_icons.cpp into the editor's fonts as
// glyphs: glyph() in any label ("icon label", a menu item, a tree's node).
enum class Icon : unsigned char {
    play, pause, stop, build, save, undo, redo,
    cursor, move, rotate, scale, terrain, track, signal,
    globe, cube, pivot, centre, magnet, ruler, grid, eye, eye_off, layers, camera,
    folder, file, file_plus, convert, download, package, image,
    search, plus, minus, close, check, chevron_right, chevron_down, dots, info, warning, error, help,
    trash, copy, edit, lock, refresh,
    light, sound, tree, object, map, train, plug, terminal, list, sliders, clock, compass, pin, fullscreen,
    tile, speed_post, crossing, prefab, road,
    plane, wedge, cylinder, ball, stairs, block, graph,
    count_,
    none = 255,
};
inline constexpr std::size_t icon_count = static_cast<std::size_t>(Icon::count_);

// The icon as text (UTF-8, a private-use character); "" for Icon::none.
[[nodiscard]] const char* glyph(Icon icon);
// "icon  label": the icon, a gap, the label ("label##id" kept).
[[nodiscard]] std::string label(Icon icon, const char* text);

// --- Fonts, scale, the scope ---------------------------------------------

enum class Font : unsigned char { text, bold, caption, heading, title, mono };

// The editor's fonts and icons into the current ImGui context's atlas
// (after ui::load_fonts() and every other font), its style made, all at
// `scale` (1 .. 2). Before the first frame; again between frames when the
// scale changes (the atlas cleared and the others loaded first, the
// backend's font texture made again after).
void install(float scale);
[[nodiscard]] bool installed();
// 1 when not installed.
[[nodiscard]] float scale();
// `pixels` at 100 % as whole pixels at the scale.
[[nodiscard]] float px(float pixels);
// The current font where the editor's is missing (not installed).
[[nodiscard]] ImFont* font(Font which);

// The look on (its style in place of ImGui's, its text font pushed) until
// the scope ends; nothing when `on` is false or it is not installed.
// Scopes nest. Inside a frame only (after ImGui::NewFrame).
class Scope {
public:
    explicit Scope(bool on = true);
    ~Scope();
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;

private:
    bool on_ = false;
};

// One of the editor's fonts pushed until the scope ends.
class FontScope {
public:
    explicit FontScope(Font which);
    ~FontScope();
    FontScope(const FontScope&) = delete;
    FontScope& operator=(const FontScope&) = delete;
};

// --- Buttons -------------------------------------------------------------

struct ButtonLook {
    bool selected = false;     // the chosen one of a group, a toggle that is on: the accent
    bool primary = false;      // the window's main action: the accent
    bool quiet = false;        // no background until the mouse is over it (a toolbar's)
    bool enabled = true;
    bool menu = false;         // opens a menu: a small arrow after the label
    const char* key = nullptr; // the key that does the same, shown small after the label
    Tone tone = Tone::neutral; // the icon's and the label's colour (a warning's button)
    float width = 0.0f;        // 0: as wide as its content
};

// A button: its icon (Icon::none: no icon), its label ("label##id"; empty
// with an id: the icon alone). True when pressed.
bool button(Icon icon, const char* label, const ButtonLook& look = {});
// How wide button() draws it (a toolbar that wraps).
[[nodiscard]] float button_width(Icon icon, const char* label, const ButtonLook& look = {});
// A thin vertical line between the groups of a toolbar, as high as a button.
void toolbar_divider();
[[nodiscard]] float toolbar_divider_width();

// A toolbar that wraps. Its items are measured in one pass, so the bar can
// be as high as its rows, and drawn where they were put in the next; both
// passes make the same calls:
//     flow.measure(room);  items(flow);  flow.arrange();  // rows(), height()
//     flow.draw();         items(flow);  flow.done();
// where items() says `if (flow.item(button_width(...), group)) button(...)`
// for each. Groups stand apart, a thin line between them inside a row. The
// items marked `right` (the last ones) stand at the right edge: beside the
// others when there is room, else in a row of their own.
class Flow {
public:
    // The measuring pass begins: `room` is a row's width.
    void measure(float room);
    // An item `width` wide. True in the drawing pass, the cursor at its place.
    bool item(float width, int group = 0, bool right = false);
    // The measured items put in rows.
    void arrange();
    // The drawing pass begins, the first row at the cursor.
    void draw();
    // The drawing pass ends: the cursor under the rows.
    void done();
    [[nodiscard]] bool drawing() const noexcept { return drawing_; }
    [[nodiscard]] int rows() const noexcept { return rows_; }
    // The rows' height, the gaps between them in it.
    [[nodiscard]] float height() const noexcept;

private:
    struct Place {
        float width = 0.0f;
        int group = 0;
        bool right = false;
        float x = 0.0f;
        int row = 0;
        bool line = false; // the groups' line before it
    };
    std::vector<Place> places_;
    std::size_t next_ = 0;
    bool drawing_ = false;
    float room_ = 0.0f;
    float row_height_ = 0.0f;
    int rows_ = 1;
    ImVec2 origin_{};
};

// --- Sections, forms, cards ----------------------------------------------

// A section's title over what follows: bold, a line to the right edge.
void section(const char* title, Icon icon = Icon::none);

// A card that opens and closes (the Inspector's components): its header
// (an arrow, the title) and, while open, its body between begin and end.
// True when open: draw the body, then end_card() either way.
// Right after begin_card the header is the last item (a context menu:
// BeginPopupContextItem).
bool begin_card(const char* id, const char* title, Icon icon = Icon::none, bool open_at_first = true);
void end_card();

// A form's rows: the labels in one column (`label_share` of the width),
// the fields in the other, both as wide as the window allows; a long
// label wraps.
bool begin_form(const char* id, float label_share = 0.40f);
// The next row: its label, then the cursor in the field's column, the next
// item filling it. `marked`: a value other than where it comes from (a
// prefab's, a car's file), its label in the accent's colour.
void form_row(const char* label, bool marked = false);
// A row whose field needs the whole width: its label over it.
void form_wide(const char* label);
// How wide the field's column is.
[[nodiscard]] float form_field_width();
void end_form();

// Three (or two, four) numbers, each behind its axis' colour and letter
// (X Y Z W): in a row as wide as the next item would be, one under another
// when the row has no room for the numbers. `format` as DragScalar takes
// it. True when one changed.
bool drag_axes(const char* id, double* values, int count, float speed, const char* format, bool read_only = false);
// The width a row of `count` of them needs.
[[nodiscard]] float axes_width(int count);

// A text field to search by: a lens before it, a cross after it once
// there is text. True when the text changed.
bool search_field(const char* id, const char* hint, char* text, std::size_t size);

// A panel to put things on (BeginChild with the card's colours and
// padding); size as BeginChild takes it.
bool begin_panel(const char* id, ImVec2 size = {0.0f, 0.0f}, ImGuiChildFlags flags = 0);
void end_panel();

// A large card that is a button (the start screen's): its icon, its title
// and a line under it. True when pressed.
bool tile_button(const char* id, Icon icon, const char* title, const char* note, ImVec2 size, bool enabled = true);
// A card with a picture that is a button (a recent project): the picture
// 16:9 over the title and a dim line; without a picture (0) the icon on a
// quiet ground. The title wraps into `title_lines` lines (1 or 2: the
// cards of a row take the same number, picture_card_lines), dots only
// where even they are not enough. True when pressed.
bool picture_card(const char* id, ImTextureID picture, Icon icon, const char* title, const char* line, float width, bool enabled = true,
                  int title_lines = 1);
// How high such a card is.
[[nodiscard]] float picture_card_height(float width, int title_lines = 1);
// How many lines the title takes on a card `width` wide: 1 or 2.
[[nodiscard]] int picture_card_lines(const char* title, float width);

// --- Dialogs ---------------------------------------------------------------

// A modal dialog of the editor's (ImGui::OpenPopup with its name first):
// `width` wide at 100 %, as high as its content, in the window's middle
// when it appears. True while open: its content, then end_dialog().
[[nodiscard]] bool begin_dialog(const char* title, float width = 560.0f);
void end_dialog();
// The dialog's buttons at its bottom right: the main one in the accent,
// `other` (a second answer) when given, then the way back; one under
// another when the row has no room. With `keys` Enter presses the main one
// while it is enabled, Esc the way back.
enum class DialogChoice : unsigned char { none, ok, cancel, other };
[[nodiscard]] DialogChoice dialog_buttons(const char* ok, const char* cancel, bool ok_enabled = true, bool keys = true,
                                          const char* other = nullptr);

// A checkbox whose label wraps at the window's edge; a click on the label
// is a click on the box. True when it changed.
bool checkbox(const char* label, bool* value);
// Before a checkbox or a radio button with `label` in a row of them:
// beside the last item when it fits in the row, else a row lower.
// (ui::same_line_for counts a button's padding, less than a box takes.)
void same_line_for_box(const char* label);

// --- Small things --------------------------------------------------------

// What a state is called, in its colour on a rounded ground ("built", "3 errors").
void chip(const char* text, Tone tone = Tone::neutral);
// A round mark in the tone's colour, in the text's line.
void dot(Tone tone);
// A key's name as a small cap ("Q", "Ctrl+S"), in the text's line.
void key_cap(const char* key);
// Dim text that wraps at the window's edge.
void hint(const char* text);
// Text in a tone's colour that wraps, an icon before it.
void note(Icon icon, const char* text, Tone tone = Tone::warn);
// A row's text in the line of the item before it (a tree's node drawn
// without a label): as much of it as the window shows, then "...". The
// row is as wide as the whole text, so a window that scrolls sideways
// shows the rest.
void row_text(const char* text);
// What else is said of the row, after its text: dim, or in a tone's colour.
void row_note(const char* text, Tone tone = Tone::neutral);

// Nothing here yet: a large dim icon, a title and a line saying what to
// do, in the middle of what is left of the window.
void empty_state(Icon icon, const char* title, const char* text);

// --- Messages that fade --------------------------------------------------

// A short message ("Saved", "Built") shown over the picture for a few
// seconds; the newest lowest. One with a `key` takes the place of the last
// one with that key (the camera's speed as the wheel turns). Nothing
// without ImGui (a test that saves).
void toast(Icon icon, const std::string& text, Tone tone = Tone::neutral, float seconds = 2.6f, const char* key = nullptr);
// Draws the messages still shown, the lowest one's bottom middle at
// `anchor`; a long one wraps at `width`.
void draw_toasts(ImDrawList* list, ImVec2 anchor, float width);
// How many are shown (tests).
[[nodiscard]] int toast_count();

// --- Over the picture ----------------------------------------------------

// A line on a dark rounded ground over the picture (the chosen tool's):
// an icon, a name in bold, a key's cap and dim words after them, its
// bottom left corner at `corner`; the words wrap at `width`. Returns its
// top.
float picture_line(ImDrawList* list, ImVec2 corner, float width, Icon icon, const char* name, const char* key, const char* words);

} // namespace openrts::ui::look
