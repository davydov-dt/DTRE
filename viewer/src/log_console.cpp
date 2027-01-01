// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "log_console.hpp"

#include <algorithm>
#include <array>
#include <cfloat>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <deque>
#include <iostream>
#include <iterator>
#include <mutex>
#include <streambuf>

#ifdef OPENRTS_HAS_IMGUI
#include <imgui.h>
#include <imgui_internal.h>
#include <openrts/ui/game_view.hpp>
#include <openrts/ui/layout.hpp>
#include <openrts/ui/look.hpp>
#endif

#include "hud_style.hpp"
#include "ui_text.hpp"

namespace openrts::viewer {
namespace {

constexpr std::size_t kept_most = 5000;
constexpr std::size_t line_most = 4000; // a longer line is cut there

struct Store {
    std::mutex mutex;
    std::deque<LogLine> lines;
    std::uint64_t first = 0; // the number of lines.front()
    LogCounts counts;
    std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
};

Store& store() {
    static Store* kept = new Store; // never destroyed: written to while the program ends
    return *kept;
}

void keep(std::string text) {
    auto& s = store();
    const auto level = classify_log_line(text);
    const auto category = classify_log_category(text);
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - s.start).count();
    const std::lock_guard lock(s.mutex);
    s.lines.push_back({seconds, level, category, std::move(text)});
    ++s.counts.lines;
    if (level == LogLevel::warning) ++s.counts.warnings;
    if (level == LogLevel::error) ++s.counts.errors;
    while (s.lines.size() > kept_most) {
        s.lines.pop_front();
        ++s.first;
    }
}

// Each thread's line not ended yet, per stream (their characters arrive
// between other threads' ones). Plain character arrays: a thread_local
// std::string on MinGW's emulated TLS frees its storage before the thread's
// C++ destructors run (at thread exit), and the destructor then reads the
// reused block (heap corruption when loading on several threads).
struct PendingLine {
    std::array<char, line_most> text{};
    std::size_t size = 0;
};
thread_local PendingLine pending_out;
thread_local PendingLine pending_err;

// A stream's characters to where they went and, by lines, to the store.
class TeeBuffer final : public std::streambuf {
public:
    TeeBuffer(std::streambuf* original, const bool error) : original_(original), error_(error) {}

protected:
    int_type overflow(const int_type c) override {
        if (traits_type::eq_int_type(c, traits_type::eof())) return traits_type::not_eof(c);
        const char ch = traits_type::to_char_type(c);
        put(&ch, 1);
        return c;
    }
    std::streamsize xsputn(const char* s, const std::streamsize n) override {
        if (n > 0) put(s, static_cast<std::size_t>(n));
        return n;
    }
    int sync() override {
        const std::lock_guard lock(write_mutex());
        return original_ ? original_->pubsync() : 0;
    }

private:
    static std::mutex& write_mutex() {
        static auto* mutex = new std::mutex;
        return *mutex;
    }
    void put(const char* s, const std::size_t n) {
        {
            const std::lock_guard lock(write_mutex());
            if (original_) original_->sputn(s, static_cast<std::streamsize>(n));
        }
        auto& pending = error_ ? pending_err : pending_out;
        for (std::size_t i = 0; i < n; ++i) {
            const char c = s[i];
            if (c == '\n') {
                keep(std::string(pending.text.data(), pending.size));
                pending.size = 0;
            } else if (c != '\r' && pending.size < line_most) {
                pending.text[pending.size++] = c;
            }
        }
    }

    std::streambuf* original_;
    bool error_;
};

[[nodiscard]] bool has(const std::string& lower, const char* word) {
    return lower.find(word) != std::string::npos;
}

} // namespace

void start_log_capture() {
    static bool started = false;
    if (started) return;
    started = true;
    (void)store();
    // Never destroyed: the streams keep them to the end.
    std::cout.rdbuf(new TeeBuffer(std::cout.rdbuf(), false));
    std::cerr.rdbuf(new TeeBuffer(std::cerr.rdbuf(), true));
}

LogLines log_lines_from(const std::uint64_t from) {
    auto& s = store();
    const std::lock_guard lock(s.mutex);
    LogLines out;
    out.first = (std::max)(from, s.first);
    out.next = s.first + s.lines.size();
    for (auto n = out.first; n < out.next; ++n) {
        out.lines.push_back(s.lines[static_cast<std::size_t>(n - s.first)]);
        out.lines.back().number = n;
    }
    return out;
}

LogCounts log_counts() {
    auto& s = store();
    const std::lock_guard lock(s.mutex);
    return s.counts;
}

void clear_log() {
    auto& s = store();
    const std::lock_guard lock(s.mutex);
    s.first += s.lines.size();
    s.lines.clear();
}

namespace {

// Latin and Cyrillic capitals made small (UTF-8: А..П D0 90..9F -> D0 B0..BF,
// Р..Я D0 A0..AF -> D1 80..8F, Ё D0 81 -> D1 91).
std::string lower_case(const std::string_view text) {
    std::string out(text);
    for (std::size_t i = 0; i < out.size(); ++i) {
        auto& c = out[i];
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
            continue;
        }
        if (static_cast<unsigned char>(c) != 0xD0 || i + 1 >= out.size()) continue;
        const auto next = static_cast<unsigned char>(out[i + 1]);
        if (next >= 0x90 && next <= 0x9F) {
            out[i + 1] = static_cast<char>(next + 0x20);
        } else if (next >= 0xA0 && next <= 0xAF) {
            c = static_cast<char>(0xD1);
            out[i + 1] = static_cast<char>(next - 0x20);
        } else if (next == 0x81) {
            c = static_cast<char>(0xD1);
            out[i + 1] = static_cast<char>(0x91);
        }
        ++i;
    }
    return out;
}

// The words that mark a line, English and Russian (the log is in the
// interface's language since 2026-12-03: a Russian error line says
// "ошибка", "не удалось" or "сбой", a warning one of the warning words).
constexpr const char* no_error_words[] = {"errors 0", "0 errors", "no errors", "ошибок 0", "0 ошибок", "без ошибок", "ошибок нет"};
constexpr const char* error_words[] = {"error", "failed", "failure", "fail:", "crash", "exception", "fatal",
                                       "шибк", "не удалось", "сбой", "исключение", "аварийн"};
constexpr const char* warning_words[] = {"warning", "not found", "missing", "cannot", "can't", "could not", "unknown", "left off",
                                         "not a ", "invalid", "out of range", "skipped", "ignored", "not supported", "over budget",
                                         "is not read", "not taken", "редупрежд", "не найден", "неизвестн", "пропущен", "не поддерживается",
                                         "неверн", "вне диапазона", "не читается", "не прочитан", "не принят", "проигнорирован",
                                         "не хватает", "превышен", "нельзя"};

} // namespace

LogCategory classify_log_category(std::string_view text) {
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) text.remove_prefix(1);
    const auto lower = lower_case(text.substr(0, 64));
    const auto starts = [&](const auto& words) {
        return std::any_of(std::begin(words), std::end(words), [&](const char* w) { return std::string_view(lower).starts_with(w); });
    };
    // The game's own words (Russian) and the English some parts still write.
    constexpr const char* performance[] = {"perf"};
    constexpr const char* project[] = {"сборка", "проект", "конвертац", "converted", "converting", "build:", "перенос", "mcp"};
    constexpr const char* graphics[] = {"графика", "видеокарта", "surface format", "renderer", "тени", "сглаживание", "кадр hdr",
                                        "Запрошенный графический", "dlss", "taa", "vr", "openxr", "шейдер", "shader"};
    constexpr const char* content[] = {"материал", "текстура", "огонь светофора", "светофор", "контент", "основа", "assets", "загрузка",
                                       "подгрузка", "груз", "горячая перезагрузка", "просеки", "модель", "shape", "звук", "sound", "маршрут"};
    constexpr const char* network[] = {"сеть", "сервер", "mp:", "mp ", "net:", "игрок", "диспетчер"};
    if (starts(performance)) return LogCategory::performance;
    if (starts(project)) return LogCategory::project;
    if (starts(graphics)) return LogCategory::graphics;
    if (starts(content)) return LogCategory::content;
    if (starts(network)) return LogCategory::network;
    return LogCategory::general;
}

LogLevel classify_log_line(const std::string_view text) {
    const auto lower = lower_case(text);
    const auto any = [&](const auto& words) { return std::any_of(std::begin(words), std::end(words), [&](const char* w) { return has(lower, w); }); };
    // Reports of none ("errors 0", "0 errors") are not errors.
    if (!any(no_error_words) && any(error_words)) return LogLevel::error;
    if (any(warning_words)) return LogLevel::warning;
    return LogLevel::info;
}

#ifdef OPENRTS_HAS_IMGUI
namespace {

// The bytes of the UTF-8 character starting with `lead`.
std::size_t utf8_bytes(const char lead) {
    const auto c = static_cast<unsigned char>(lead);
    return c < 0x80 ? 1 : (c >> 5) == 0x6 ? 2 : (c >> 4) == 0xE ? 3 : (c >> 3) == 0x1E ? 4 : 1;
}

// The chosen part of the lines shown, a line per line.
std::string chosen_text(const LogConsole& console, const std::vector<const LogLine*>& rows) {
    auto low = console.anchor, high = console.caret;
    if (high < low) std::swap(low, high);
    std::string out;
    bool first = true;
    for (const auto* line : rows) {
        if (line->number < low.line || line->number > high.line) continue;
        const std::size_t size = line->text.size();
        const std::size_t from = line->number == low.line ? (std::min)(low.byte, size) : 0;
        const std::size_t to = line->number == high.line ? (std::min)(high.byte, size) : size;
        if (!first) out += '\n';
        if (to > from) out.append(line->text, from, to - from);
        first = false;
    }
    return out;
}

} // namespace

void draw_log_console(LogConsole& console) {
    // Ctrl+F2 (F2 alone saves the game, as in RTS).
    if (console.editor) {
        console.open = true;
    } else if (ImGui::IsKeyPressed(ImGuiKey_F2, false) && ImGui::GetIO().KeyCtrl && !ImGui::GetIO().WantTextInput) {
        console.open = !console.open;
        if (console.open) ImGui::SetNextWindowFocus();
    }
    if (!console.open) return;
    // The new lines since the last frame.
    {
        auto fresh = log_lines_from(console.next);
        if (fresh.first > console.next && !console.lines.empty() && fresh.first >= console.next + kept_most) console.lines.clear();
        for (auto& line : fresh.lines) console.lines.push_back(std::move(line));
        if (console.lines.size() > kept_most) console.lines.erase(console.lines.begin(), console.lines.end() - static_cast<std::ptrdiff_t>(kept_most));
        console.next = fresh.next;
    }
    ImGui::SetNextWindowSize({860.0f, 420.0f}, ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos({40.0f, 60.0f}, ImGuiCond_FirstUseEver);
    // In the map editor: its Log, docked, in its look.
    const ui::look::Scope editor_look(console.editor);
    if (console.editor) ui::dockable_next_window();
    hud::push_window_style(20.0f, 16.0f, true);
    ImGui::SetNextWindowBgAlpha(0.96f);
    const std::string title = std::string(console.editor ? tr("Log") : tr("Console (Ctrl+F2): the game's messages")) + "###console";
    if (!ImGui::Begin(title.c_str(), console.editor ? nullptr : &console.open, ImGuiWindowFlags_NoCollapse)) {
        ImGui::End();
        hud::pop_window_style();
        return;
    }
    hud::push_window_font();
    const auto counts = log_counts();
    const char* shown[] = {tr("Everything"), tr("Warnings and errors"), tr("Errors")};
    ImGui::SetNextItemWidth(200.0f);
    ImGui::Combo("##shown", &console.shown, shown, 3);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(240.0f);
    ImGui::InputTextWithHint("##filter", tr("words to find"), console.filter, sizeof console.filter);
    ImGui::SameLine();
    ImGui::Checkbox(tr("Follow the newest"), &console.follow);
    ImGui::SameLine();
    // Its label says what it copies: the chosen text, else every line shown.
    const bool some_chosen = console.chosen && !(console.anchor == console.caret);
    const std::string copy_label = std::string(some_chosen ? tr("Copy the chosen (Ctrl+C)") : tr("Copy all shown")) + "###copy";
    ui::same_line_for(copy_label.c_str());
    const bool copy = ImGui::Button(copy_label.c_str());
    ui::same_line_for(tr("Clear##log"));
    if (ImGui::Button(tr("Clear##log"))) {
        clear_log();
        console.lines.clear();
        console.next = log_lines_from(0).next;
        console.chosen = console.choosing = false;
    }
    // The kinds shown, each with its lines here; a hidden kind's warnings and
    // errors still shown.
    {
        std::size_t per_kind[log_category_count]{};
        for (const auto& line : console.lines) ++per_kind[static_cast<std::size_t>(line.category)];
        const char* kinds[log_category_count] = {tr("Other messages"), tr("Content loading"), tr("Graphics"), tr("Project and building"), tr("Network"),
                                                 tr("Performance (perf)")};
        ImGui::TextUnformatted(tr("Show:"));
        for (std::size_t i = 0; i < log_category_count; ++i) {
            const std::string label = std::string(kinds[i]) + " (" + std::to_string(per_kind[i]) + ")##kind" + std::to_string(i);
            ui::same_line_if_fits(ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x + ImGui::CalcTextSize(label.c_str(), nullptr, true).x);
            ImGui::Checkbox(label.c_str(), &console.categories[i]);
        }
        ImGui::SameLine();
        ImGui::TextDisabled("%s", tr("(warnings and errors always)"));
    }
    ImGui::TextDisabled(tr("%llu lines, of them %llu warnings and %llu errors since the start (also in openrts.log)"),
                        static_cast<unsigned long long>(counts.lines), static_cast<unsigned long long>(counts.warnings),
                        static_cast<unsigned long long>(counts.errors));
    ImGui::TextDisabled("%s", tr("Drag over the text to choose it, a double click chooses a line, Ctrl+A all; Ctrl+C copies."));
    const bool focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    // The lines shown: by level and the words (any case).
    std::string filter(console.filter);
    for (auto& c : filter) c = static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
    std::vector<const LogLine*> rows;
    rows.reserve(console.lines.size());
    for (const auto& line : console.lines) {
        if (console.shown == 1 && line.level == LogLevel::info) continue;
        if (console.shown == 2 && line.level != LogLevel::error) continue;
        if (line.level == LogLevel::info && !console.categories[static_cast<std::size_t>(line.category)]) continue;
        if (!filter.empty()) {
            std::string lower(line.text);
            for (auto& c : lower) c = static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
            if (lower.find(filter) == std::string::npos) continue;
        }
        rows.push_back(&line);
    }
    const auto& io = ImGui::GetIO();
    const bool keys = focused && !io.WantTextInput;
    if (keys && io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_A, false) && !rows.empty()) {
        console.anchor = {rows.front()->number, 0};
        console.caret = {rows.back()->number, rows.back()->text.size()};
        console.chosen = true;
        console.choosing = false;
    }
    if (copy || (keys && io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_C, false))) {
        std::string text;
        if (some_chosen) {
            text = chosen_text(console, rows);
        } else if (copy) {
            for (const auto* line : rows) text += line->text + "\n";
        }
        if (!text.empty()) ImGui::SetClipboardText(text.c_str());
    }
    ImGui::Separator();
    // The lines in the monospace font (the editor's look has a proportional
    // one; in the game it is the window's own).
    ImGui::PushFont(ui::look::font(ui::look::Font::mono));
    if (ImGui::BeginChild("##lines", {0.0f, 0.0f}, ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar)) {
        // Every line one row high, its text after the time at one place:
        // a point on the screen gives the line and the byte under it.
        const float row_height = ImGui::GetTextLineHeightWithSpacing();
        const ImVec2 origin = ImGui::GetCursorScreenPos(); // the first row's top left, scrolled
        float time_width = ImGui::CalcTextSize("00:00.0").x;
        if (!rows.empty() && rows.back()->seconds >= 6000.0) time_width = ImGui::CalcTextSize("000:00.0").x;
        const float text_offset = ImGui::GetCursorPosX() + time_width + ImGui::GetStyle().ItemSpacing.x;
        const float text_x = origin.x + time_width + ImGui::GetStyle().ItemSpacing.x;
        ImFont* font = ImGui::GetFont();
        const float font_size = ImGui::GetFontSize();
        const auto width = [&](const std::string& text, const std::size_t from, const std::size_t to) {
            return to > from ? font->CalcTextSizeA(font_size, FLT_MAX, 0.0f, text.data() + from, text.data() + to).x : 0.0f;
        };
        const auto mark_at = [&](const ImVec2 point) {
            const auto count = static_cast<long long>(rows.size());
            const auto row = static_cast<long long>(std::floor((point.y - origin.y) / row_height));
            if (row < 0) return LogConsole::TextMark{rows.front()->number, 0};
            if (row >= count) return LogConsole::TextMark{rows.back()->number, rows.back()->text.size()};
            const auto& text = rows[static_cast<std::size_t>(row)]->text;
            const float x = point.x - text_x;
            std::size_t byte = 0;
            float at = 0.0f;
            while (byte < text.size()) {
                const std::size_t next = (std::min)(byte + utf8_bytes(text[byte]), text.size());
                const float w = width(text, byte, next);
                if (x < at + w * 0.5f) break;
                at += w;
                byte = next;
            }
            return LogConsole::TextMark{rows[static_cast<std::size_t>(row)]->number, byte};
        };
        // The mouse: a press over the text begins a choice (Shift: extends
        // it), a drag moves its end, past the edges scrolling that way.
        const ImRect inner = ImGui::GetCurrentWindowRead()->InnerRect;
        const ImGuiID choose_id = ImGui::GetID("##choose");
        const bool over_text = ImGui::IsWindowHovered() && inner.Contains(io.MousePos) && !rows.empty();
        if (over_text) ImGui::SetMouseCursor(ImGuiMouseCursor_TextInput);
        if (over_text && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            const auto mark = mark_at(io.MousePos);
            if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                const auto line = std::find_if(rows.begin(), rows.end(), [&](const LogLine* l) { return l->number == mark.line; });
                console.anchor = {mark.line, 0};
                console.caret = {mark.line, line != rows.end() ? (*line)->text.size() : 0};
                console.choosing = false;
            } else {
                if (!(io.KeyShift && console.chosen)) console.anchor = mark;
                console.caret = mark;
                console.choosing = true;
            }
            console.chosen = true;
            // Held by the choice: the window does not move with the drag.
            ImGui::SetActiveID(choose_id, ImGui::GetCurrentWindow());
            ImGui::FocusWindow(ImGui::GetCurrentWindow());
        }
        if (console.choosing) {
            if (!ImGui::IsMouseDown(ImGuiMouseButton_Left) || rows.empty()) {
                console.choosing = false;
                if (ImGui::GetActiveID() == choose_id) ImGui::ClearActiveID();
            } else {
                ImGui::KeepAliveID(choose_id);
                console.caret = mark_at(io.MousePos);
                if (io.MousePos.y < inner.Min.y) ImGui::SetScrollY(ImGui::GetScrollY() - row_height);
                if (io.MousePos.y > inner.Max.y) ImGui::SetScrollY(ImGui::GetScrollY() + row_height);
                if (io.MousePos.x < inner.Min.x) ImGui::SetScrollX(ImGui::GetScrollX() - font_size);
                if (io.MousePos.x > inner.Max.x) ImGui::SetScrollX(ImGui::GetScrollX() + font_size);
            }
        }
        auto low = console.anchor, high = console.caret;
        if (high < low) std::swap(low, high);
        const bool show_choice = console.chosen && !(low == high);
        const ImU32 choice_colour = ImGui::GetColorU32(ImGuiCol_TextSelectedBg);
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(rows.size()), row_height);
        while (clipper.Step()) {
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                const auto& line = *rows[static_cast<std::size_t>(i)];
                const float top = ImGui::GetCursorScreenPos().y;
                // The chosen part of this line, under its text (a line
                // chosen to its end and on: a space more, the line's break).
                if (show_choice && line.number >= low.line && line.number <= high.line) {
                    const std::size_t size = line.text.size();
                    const std::size_t from = line.number == low.line ? (std::min)(low.byte, size) : 0;
                    const std::size_t to = line.number == high.line ? (std::min)(high.byte, size) : size;
                    const float x0 = text_x + width(line.text, 0, from);
                    float x1 = text_x + width(line.text, 0, to);
                    if (line.number != high.line) x1 += ImGui::CalcTextSize(" ").x;
                    if (x1 > x0) ImGui::GetWindowDrawList()->AddRectFilled({x0, top}, {x1, top + row_height}, choice_colour);
                }
                const int minutes = static_cast<int>(line.seconds / 60.0);
                ImGui::TextDisabled("%02d:%04.1f", minutes, line.seconds - minutes * 60.0);
                ImGui::SameLine(text_offset);
                const ImVec4 colour = line.level == LogLevel::error     ? ImVec4{1.0f, 0.45f, 0.40f, 1.0f}
                                      : line.level == LogLevel::warning ? ImVec4{1.0f, 0.82f, 0.35f, 1.0f}
                                                                        : ImGui::GetStyleColorVec4(ImGuiCol_Text);
                ImGui::PushStyleColor(ImGuiCol_Text, colour);
                ImGui::TextUnformatted(line.text.c_str());
                ImGui::PopStyleColor();
            }
        }
        // Following the newest lines, not while a choice is made.
        if (console.follow && !console.choosing && ImGui::GetScrollY() < ImGui::GetScrollMaxY()) ImGui::SetScrollHereY(1.0f);
    }
    ImGui::EndChild();
    ImGui::PopFont();
    hud::pop_window_font();
    ImGui::End();
    hud::pop_window_style();
}
#else
void draw_log_console(LogConsole&) {}
#endif

} // namespace openrts::viewer
