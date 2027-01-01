// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The sorting list on paper (hump_sheets.hpp): the marks of its cars, the two sheets laid out in millimetres.

#include <openrts/dispatch/hump_sheets.hpp>

#include <openrts/ui/text.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <tuple>
#include <utility>

namespace openrts::dispatch {

namespace sg = signalling;
using ui::tr;
using ui::trf;

namespace {

// --- The marks

struct Letter {
    std::string_view mark, letter;
};
// The marks that have a letter for the humping of the car.
constexpr std::array<Letter, 21> letters{{{"ТРД", "Д"}, {"ВМ", "Р"},  {"МЕХ", "М"}, {"ТРГ", "Т"}, {"ЛД", "Л"},  {"СЖ", "Е"},  {"МЕТ", "Ш"},
                                          {"НГБ", "Н"}, {"ПАС", "К"}, {"РП", "Б"},  {"НГ", "Г"},  {"АРВ", "А"}, {"РС", "Ц"},  {"ТРП", "И"},
                                          {"ПРВ", "П"}, {"ЖИВ", "Ж"}, {"ЗМЧ", "З"}, {"ДБ", "Ф"},  {"ЛВ", "Х"},  {"ОХР", "У"}, {"ЯГД", "В"}}};

// Liquefied and compressed gases of the classifier (ЕТСНГ), by the names it gives them.
constexpr std::array<std::string_view, 17> gases{"226002", "226040", "226074", "226093", "226110", "226125", "226159", "226163", "226182",
                                                 "226197", "226267", "226271", "226286", "226303", "488161", "488388", "488496"};

// What a cargo of that code is for the humping; empty: nothing is known for sure.
[[nodiscard]] std::string_view mark_of_cargo(const std::string_view code) {
    if (std::find(gases.begin(), gases.end(), code) != gases.end()) return "СЖ";
    if (code == "721484") return "МЕТ"; // methanol
    // Liquids that light easily: crude oil, petrol, kerosene, diesel fuel of a low flash point (of the others it is not
    // written), spirits.
    if (code == "201005" || code == "226017" || code == "226021" || code == "214043") return "ЛВ";
    if (code.starts_with("211") || code.starts_with("212") || code.starts_with("5940")) return "ЛВ";
    if (code.starts_with("434") || code == "531060") return "КТС"; // potash, technical salt
    if (code.starts_with("061") || code.starts_with("062") || code.starts_with("063")) return "ЖИВ";
    return {};
}

void words_of(const std::string_view text, const std::function<void(std::string_view)>& take) {
    for (std::size_t at = 0; at < text.size();) {
        const auto end = std::min(text.find_first_of(" ,", at), text.size());
        if (end > at) take(text.substr(at, end - at));
        at = end + 1;
    }
}

void add_mark(std::string& marks, const std::string_view mark) {
    bool there = mark.empty();
    words_of(marks, [&](const std::string_view had) { there = there || had == mark; });
    if (there) return;
    if (!marks.empty()) marks += ' ';
    marks += mark;
}

// --- The texts

constexpr double page_left = 10.0, page_right = 10.0, page_top = 10.0, page_bottom = 12.0;
const std::string to_write = "__________"; // what is not known, in the lines over the table

// The words of the interface's table as they are printed: an English one has after it what it is of.
std::string printed(std::string text) {
    for (const std::string_view hint : {" (a printed sheet)", " (a printed column)"})
        for (auto at = text.find(hint); at != std::string::npos; at = text.find(hint)) text.erase(at, hint.size());
    return text;
}

// Without its last character.
void shorten(std::string& text) {
    while (!text.empty() && (static_cast<unsigned char>(text.back()) & 0xC0) == 0x80) text.pop_back();
    if (!text.empty()) text.pop_back();
}

std::string cut_to(std::string text, const double width, const double size, const SheetFont& font) {
    while (!text.empty() && font.width_mm(text + "…", size) > width) shorten(text);
    while (!text.empty() && text.back() == ' ') text.pop_back();
    return text + "…";
}

// A car's number whole; a long name (its files give no number) by its end, where names differ.
std::string car_text(const std::string& number, const double width, const double size, const SheetFont& font) {
    if (font.width_mm(number, size) <= width) return number;
    std::string end = number;
    while (!end.empty() && font.width_mm("…" + end, size) > width) {
        end.erase(end.begin());
        while (!end.empty() && (static_cast<unsigned char>(end.front()) & 0xC0) == 0x80) end.erase(end.begin());
    }
    return "…" + end;
}

// A station on one line: its name, else its ЕСР code, else the name cut off.
std::string station_text(const std::string& name, const std::string& code, const double width, const double size, const SheetFont& font) {
    if (font.width_mm(name, size) <= width) return name;
    if (!code.empty()) return code;
    return cut_to(name, width, size, font);
}

std::string two(const std::size_t n) { return (n < 10 ? "0" : "") + std::to_string(n); }
std::string whole_cars(const std::int32_t tenths) { return tenths <= 0 ? std::string() : std::to_string(std::max(1, (tenths + 5) / 10)); }
std::string tonnes(const std::int32_t t) { return t > 0 ? std::to_string(t) : std::string(); }
std::string or_blank(std::string text) { return text.empty() ? to_write : text; }

// The day is not the game's to know: it is written by hand before the time.
std::string moment(const std::int32_t seconds) {
    if (seconds < 0) return to_write;
    std::array<char, 16> text{};
    std::snprintf(text.data(), text.size(), " %02d:%02d", seconds / 3600 % 24, seconds / 60 % 60);
    return to_write + text.data();
}

struct Look {
    double head_pt, head_step;  // the lines over the table
    double title_pt, title_step; // the columns' names
    double row_pt, row_step, row_pad;
    bool numbered; // the columns' numbers under their names
};
constexpr Look look_of(const HumpSheet kind) {
    return kind == HumpSheet::cuts ? Look{11.0, 5.4, 8.0, 3.3, 10.5, 4.4, 1.2, true} : Look{10.0, 4.9, 6.0, 2.5, 8.5, 3.5, 1.1, false};
}

struct Row {
    std::vector<std::vector<std::string>> cells; // each in its lines
};
struct Block {
    std::size_t cut = 0;
    std::vector<Row> rows;
};

class Layout {
public:
    Layout(const HumpSheet kind, const SheetFont& font, SheetDocument& out) : look_(look_of(kind)), edges_(hump_sheet_columns(kind)), font_(font), out_(out) { page(); }

    void text(const double x, const double base, const double size, std::string words) {
        if (words.empty()) return;
        const double width = font_.width_mm(words, size);
        out_.pages.back().texts.push_back({x, base, size, width, std::move(words)});
    }
    void rule(const double y, const double x0, const double x1, const double width) { out_.pages.back().lines.push_back({x0, y, x1, y, width}); }
    void head_line(const std::string& words) {
        for (auto& line : sheet_lines(printed(words), out_.width - page_left - page_right, look_.head_pt, 2, font_)) {
            y_ += look_.head_step;
            text(page_left, y_ - 1.2, look_.head_pt, std::move(line));
        }
    }
    void space(const double mm) { y_ += mm; }
    void titles(std::vector<std::string> names) { names_ = std::move(names); }
    void running(std::string words) { running_ = printed(std::move(words)); }

    void table_head() {
        std::vector<std::vector<std::string>> titles;
        std::size_t most = 1;
        for (std::size_t c = 0; c < names_.size(); ++c) {
            titles.push_back(sheet_lines(printed(names_[c]), edges_[c + 1] - edges_[c] - 1.0, look_.title_pt, 6, font_));
            most = std::max(most, titles.back().size());
        }
        rule(y_, edges_.front(), edges_.back(), 0.3);
        const double high = static_cast<double>(most) * look_.title_step + 1.6;
        for (std::size_t c = 0; c < titles.size(); ++c) {
            double base = y_ + (high - static_cast<double>(titles[c].size()) * look_.title_step) / 2.0 + look_.title_step * 0.78;
            for (auto& line : titles[c]) {
                text(edges_[c] + 0.5, base, look_.title_pt, std::move(line));
                base += look_.title_step;
            }
        }
        y_ += high;
        rule(y_, edges_.front(), edges_.back(), 0.2);
        if (look_.numbered) {
            for (std::size_t c = 0; c < names_.size(); ++c) text(edges_[c] + 0.5, y_ + look_.title_step, look_.title_pt, std::to_string(c + 1));
            y_ += look_.title_step + 1.2;
            rule(y_, edges_.front(), edges_.back(), 0.2);
        }
        y_ += 0.8;
        table_ = true;
    }

    // The rows of the cuts: one goes over to the next page whole, where a page has the room for it.
    void blocks(const std::vector<Block>& all, const std::vector<sg::HumpCut>& cuts) {
        for (const auto& block : all) {
            double high = 0.0;
            for (const auto& row : block.rows) high += height(row);
            const bool long_one = high > bottom() - fresh_;
            if (y_ + high > bottom() && !(long_one && y_ + height(block.rows.front()) * 6.0 <= bottom())) next();
            for (std::size_t r = 0; r < block.rows.size(); ++r) {
                const bool over = y_ + height(block.rows[r]) > bottom();
                if (over) next();
                auto cells = block.rows[r].cells;
                if (over && r > 0) { // whose cars these are, on the new page
                    cells[0] = {two(block.cut + 1)};
                    cells[1] = {cuts[block.cut].track};
                }
                draw(cells);
            }
        }
        if (all.empty()) y_ += look_.row_step;
        rule(y_ + 0.6, edges_.front(), edges_.back(), 0.2);
        y_ += 0.6;
    }

    void sums(const std::vector<std::array<std::string, 4>>& rows) {
        const double step = look_.row_step + look_.row_pad, size = look_.row_pt + 0.5;
        const double high = step * static_cast<double>(rows.size() + 2) + 1.0;
        y_ += 7.0;
        if (y_ + high > bottom()) {
            table_ = false; // the sums have a table of their own
            next();
            y_ += 3.0;
        }
        const std::array<double, 4> at{page_left + 1.0, page_left + 27.0, page_left + 76.0, page_left + 133.0};
        y_ += step;
        text(page_left, y_ - 1.2, size, printed(tr("The train in all: (a printed sheet)")));
        const std::array<const char*, 4> names{tr("Track No. (a printed sheet)"), tr("Number of cars (a printed sheet)"), tr("Length of the cuts, cond. cars (a printed sheet)"),
                                               tr("Weight of the cuts, gross (a printed sheet)")};
        y_ += step;
        for (std::size_t c = 0; c < 4; ++c) text(at[c], y_ - 1.2, size, printed(names[c]));
        for (const auto& row : rows) {
            if (y_ + step > bottom()) next();
            y_ += step;
            for (std::size_t c = 0; c < 4; ++c) text(at[c], y_ - 1.2, size, row[c]);
        }
    }

    // The pages' numbers, once it is known how many there are.
    void number_pages() {
        const auto count = out_.pages.size();
        if (count < 2) return;
        for (std::size_t p = 0; p < count; ++p) {
            auto words = printed(trf("sheet %d of %d (a printed sheet)", static_cast<int>(p + 1), static_cast<int>(count)));
            const double width = font_.width_mm(words, 9.0);
            out_.pages[p].texts.push_back({out_.width - page_right - width, page_top + 4.0, 9.0, width, std::move(words)});
        }
    }

    [[nodiscard]] double cell(const std::size_t column) const { return edges_[column + 1] - edges_[column] - 1.2; }
    [[nodiscard]] const Look& look() const { return look_; }

private:
    void page() {
        out_.pages.emplace_back();
        y_ = page_top;
    }
    void next() {
        page();
        y_ += look_.head_step;
        text(page_left, y_ - 1.2, look_.head_pt, running_);
        y_ += 2.0;
        if (table_) table_head();
        fresh_ = y_;
    }
    [[nodiscard]] double bottom() const { return out_.height - page_bottom; }
    [[nodiscard]] double height(const Row& row) const {
        std::size_t most = 1;
        for (const auto& c : row.cells) most = std::max(most, c.size());
        return static_cast<double>(most) * look_.row_step + look_.row_pad;
    }
    void draw(const std::vector<std::vector<std::string>>& cells) {
        for (std::size_t c = 0; c < cells.size(); ++c) {
            double base = y_ + look_.row_pad / 2.0 + look_.row_step * 0.8;
            for (const auto& line : cells[c]) {
                text(edges_[c] + 0.5, base, look_.row_pt, line);
                base += look_.row_step;
            }
        }
        y_ += height({cells});
    }

    Look look_;
    std::vector<double> edges_;
    const SheetFont& font_;
    SheetDocument& out_;
    std::vector<std::string> names_;
    std::string running_;
    bool table_ = false;
    double y_ = 0.0;
    double fresh_ = 60.0; // where the rows of a page begin, as far as is known
};

} // namespace

std::string car_marks(const sg::PaperCar& car) {
    std::string marks;
    if (car.kind == "passenger" || car.kind == "mail") add_mark(marks, "ПАС");
    bool known = false;
    if (car.load_kg != 0)
        words_of(car.code, [&](const std::string_view code) {
            const auto mark = mark_of_cargo(code);
            known = known || !mark.empty();
            add_mark(marks, mark);
        });
    // Dangerous, but nothing closer is known.
    if (!known && (car.dangerous || !car.danger.empty())) add_mark(marks, "ОП");
    return marks;
}

std::string humping_letters(const std::string_view marks) {
    std::string out;
    words_of(marks, [&](const std::string_view mark) {
        const auto it = std::find_if(letters.begin(), letters.end(), [&](const Letter& l) { return l.mark == mark; });
        if (it != letters.end() && out.find(it->letter) == std::string::npos) out += it->letter;
    });
    return out;
}

std::string joined_marks(const std::span<const sg::HumpCar> cars) {
    std::string marks;
    for (const auto& car : cars) words_of(car.marks, [&](const std::string_view mark) { add_mark(marks, mark); });
    return marks;
}

std::vector<std::string> sheet_lines(const std::string_view text, const double width, const double size, const int most, const SheetFont& font) {
    struct Piece {
        std::string text;
        bool spaced = false;
    };
    std::vector<Piece> pieces;
    bool spaced = false;
    for (std::size_t at = 0; at < text.size();) {
        if (text[at] == ' ' || text[at] == '\n') {
            spaced = true;
            ++at;
            continue;
        }
        auto end = at;
        while (end < text.size() && text[end] != ' ' && text[end] != '\n' && text[end] != '-') ++end;
        while (end < text.size() && text[end] == '-') ++end;
        pieces.push_back({std::string(text.substr(at, end - at)), spaced && !pieces.empty()});
        spaced = false;
        at = end;
    }
    std::vector<std::string> lines;
    std::string line;
    for (std::size_t i = 0; i < pieces.size(); ++i) {
        const std::string longer = line.empty() ? pieces[i].text : line + (pieces[i].spaced ? " " : "") + pieces[i].text;
        if (font.width_mm(longer, size) <= width) {
            line = longer;
            continue;
        }
        if (line.empty()) { // one word wider than the column
            lines.push_back(cut_to(pieces[i].text, width, size, font));
        } else if (static_cast<int>(lines.size()) + 1 >= most) {
            lines.push_back(cut_to(longer, width, size, font));
            return lines;
        } else {
            lines.push_back(std::exchange(line, {}));
            --i; // once more on a line of its own
            continue;
        }
        if (static_cast<int>(lines.size()) >= most) return lines;
    }
    if (!line.empty()) lines.push_back(std::move(line));
    return lines;
}

std::vector<double> hump_sheet_columns(const HumpSheet kind) {
    const std::vector<double> widths = kind == HumpSheet::cuts ? std::vector<double>{13.0, 20.0, 25.0, 28.0, 20.0, 22.0, 34.0, 28.0}
                                                               : std::vector<double>{10.0, 9.5, 12.5, 12.0, 18.0, 10.5, 10.5, 11.0, 11.0, 13.0, 19.5, 12.0, 12.5, 11.5, 16.5};
    std::vector<double> edges{page_left};
    for (const auto w : widths) edges.push_back(edges.back() + w);
    return edges;
}

SheetDocument hump_sheet(const HumpSheet kind, const HumpSheetData& data, const SheetFont& font) {
    SheetDocument out;
    const auto& train = data.paper.train;
    std::size_t count = 0;
    std::int32_t length = 0, weight = 0;
    bool weighed = !data.cuts.empty();
    for (const auto& c : data.cuts) {
        count += static_cast<std::size_t>(std::max(0, c.cars));
        length += c.length;
        weight += c.weight_t;
        weighed = weighed && c.weight_t > 0;
    }
    const bool known = !data.paper.cars.empty() && data.paper.cars.size() == count;
    const auto& cars = data.paper.cars;
    const char* name = kind == HumpSheet::cuts ? tr("SORTING LIST (a printed sheet)") : tr("CARS' AND SORTING LIST (a printed sheet)");
    out.title = printed(train.number.empty() ? std::string(name) : trf("%s, train %s (a printed sheet)", name, train.number.c_str()));

    Layout page(kind, font, out);
    page.running(trf("%s, train %s (a printed sheet)", name, or_blank(train.number).c_str()));
    // --- Over the table
    page.head_line(data.code.empty() ? data.station : data.station + " " + data.code);
    page.head_line(name);
    page.space(2.0);
    const auto first = known ? cars.front().number : std::string(), last = known ? cars.back().number : data.cuts.empty() ? std::string() : data.cuts.back().last;
    const auto ends = or_blank(first) + "/" + or_blank(last);
    const auto train_line = trf("Train No. %s, the train's index %s (a printed sheet)", or_blank(train.number).c_str(), to_write.c_str());
    const auto arrival = trf("Day and time of the arrival %s, park/track %s (a printed sheet)", moment(train.arrived_s).c_str(), ("____/" + (train.track.empty() ? std::string("____") : train.track)).c_str());
    // No car here is out of gauge unless a dispatcher has said so: by how much is not known then.
    const bool gauge = std::none_of(cars.begin(), cars.end(), [](const sg::HumpCar& c) { return c.oversize; });
    const auto load = trf("Cars %d Length (cond. cars) %s gross weight %s out-of-gauge index %s (a printed sheet)", static_cast<int>(count), or_blank(whole_cars(length)).c_str(),
                          or_blank(weighed ? tonnes(weight) : std::string()).c_str(), gauge ? "Н0000" : to_write.c_str());
    const auto made = trf("The sorting list is made at %s (a printed sheet)", moment(train.made_s).c_str());
    if (kind == HumpSheet::cuts) {
        page.head_line(train_line);
        page.head_line(trf("Control number of the first/last car %s (a printed sheet)", ends.c_str()));
        page.head_line(arrival);
        page.head_line(load);
        page.head_line(made);
        page.titles({tr("Cut No. (a printed column)"), tr("Track No. it goes to (a printed column)"), tr("Number of cars in the cut (a printed column)"),
                     tr("Control No. of a car of the cut (a printed column)"), tr("Weight of the cut, gross (a printed column)"), tr("Length of the cut, cond. cars (a printed column)"),
                     tr("Destination (a printed column)"), tr("Mark of the humping (a printed column)")});
    } else {
        page.head_line(trf("To be humped into %s (a printed sheet)", or_blank(data.park).c_str()));
        page.head_line(train_line);
        page.head_line(arrival);
        page.head_line(load);
        page.head_line(trf("Number of the first/last car %s (a printed sheet)", ends.c_str()));
        page.head_line(made);
        page.titles({tr("Cut No. (a printed column)"), tr("Track No. (a printed column)"), tr("Number of cars in the cut (a printed column)"), tr("No. of the car in the cut (a printed column)"),
                     tr("Car No. (a printed column)"), tr("Weight of the car (a printed column)"), tr("Weight of the cargo (a printed column)"), tr("Weight of the cut (a printed column)"),
                     tr("Length of the cut (a printed column)"), tr("Mark of the humping (a printed column)"), tr("Destination (a printed column)"), tr("Mark of a group consignment (a printed column)"),
                     tr("Consignee's code (a printed column)"), tr("Special marks (a printed column)"), tr("Note (a printed column)")});
    }
    page.space(2.5);
    page.table_head();

    // --- The rows
    const double size = page.look().row_pt;
    const auto one = [](std::string text) { return std::vector<std::string>{std::move(text)}; };
    const auto wrapped = [&](const std::string& text, const std::size_t column, const int most) { return sheet_lines(text, page.cell(column), size, most, font); };
    const auto where = [&](const std::string& to, const std::string& code, const std::size_t column) { return one(station_text(to, code, page.cell(column), size, font)); };
    std::vector<Block> blocks;
    std::size_t at = 0;
    for (std::size_t i = 0; i < data.cuts.size(); ++i) {
        const auto& c = data.cuts[i];
        const auto n = static_cast<std::size_t>(std::max(0, c.cars));
        const auto own = known ? std::span(cars).subspan(at, n) : std::span<const sg::HumpCar>();
        at += n;
        Block block;
        block.cut = i;
        if (kind == HumpSheet::cuts) {
            const auto marks = c.mark ? *c.mark : joined_marks(own);
            // Of cars for several stations: each of them.
            std::string to, code;
            bool same = true;
            for (const auto& car : own) {
                if (to.empty()) to = car.to, code = car.code;
                same = same && car.to == own.front().to;
            }
            if (!known) to = c.note.substr(0, c.note.find(" · "));
            std::vector<std::string> goes;
            if (same) goes = where(to, code, 6);
            else {
                std::vector<std::string> names;
                for (const auto& car : own)
                    if (!car.to.empty() && std::find(names.begin(), names.end(), car.to) == names.end()) {
                        names.push_back(car.to);
                        goes.push_back(station_text(car.to, car.code, page.cell(6), size, font));
                    }
            }
            block.rows.push_back({{one(std::to_string(i + 1)), one(c.track), one(std::to_string(c.cars)), one(car_text(own.empty() ? c.last : own.back().number, page.cell(3), size, font)),
                                   one(tonnes(c.weight_t)), one(whole_cars(c.length)), std::move(goes), wrapped(marks, 7, 3)}});
        } else {
            for (std::size_t k = 0; k < n; ++k) {
                Row row;
                row.cells.assign(15, {});
                if (k == 0) {
                    row.cells[0] = one(two(i + 1));
                    row.cells[1] = one(c.track);
                    row.cells[2] = one(std::to_string(c.cars));
                    row.cells[7] = one(tonnes(c.weight_t));
                    row.cells[8] = one(whole_cars(c.length));
                }
                row.cells[3] = one(two(k + 1));
                if (k < own.size()) {
                    const auto& car = own[k];
                    const auto in_tonnes = [](const std::int32_t kg) { return std::to_string((kg + 500) / 1000); };
                    row.cells[4] = one(car_text(car.number, page.cell(4), size, font));
                    if (car.weight_kg > 0) row.cells[5] = one(in_tonnes(car.weight_kg));
                    if (car.load_kg >= 0) row.cells[6] = one(in_tonnes(car.load_kg));
                    row.cells[9] = wrapped(car.roll ? *car.roll : humping_letters(car.marks), 9, 2);
                    row.cells[10] = where(car.to, car.code, 10);
                    row.cells[12] = wrapped(car.consignee, 12, 1);
                    row.cells[13] = wrapped(car.marks, 13, 3);
                    row.cells[14] = wrapped(car.note, 14, car.note == car.cargo ? 1 : 2); // the cargo's name is no reason for a second line
                }
                block.rows.push_back(std::move(row));
            }
            if (block.rows.empty()) continue;
        }
        blocks.push_back(std::move(block));
    }
    page.blocks(blocks, data.cuts);

    // --- By track
    struct Sum {
        std::string track;
        std::int32_t cars = 0, length = 0, weight = 0;
        bool weighed = true;
    };
    std::vector<Sum> sums;
    for (const auto& c : data.cuts) {
        auto it = std::find_if(sums.begin(), sums.end(), [&](const Sum& s) { return s.track == c.track; });
        if (it == sums.end()) it = sums.insert(sums.end(), Sum{.track = c.track});
        it->cars += c.cars;
        it->length += c.length;
        it->weight += c.weight_t;
        it->weighed = it->weighed && c.weight_t > 0;
    }
    // The cuts with no track last: it is written in by hand.
    std::stable_sort(sums.begin(), sums.end(), [](const Sum& a, const Sum& b) {
        return std::tuple{a.track.empty(), std::atoi(a.track.c_str()), a.track} < std::tuple{b.track.empty(), std::atoi(b.track.c_str()), b.track};
    });
    std::vector<std::array<std::string, 4>> rows;
    for (const auto& s : sums) rows.push_back({s.track, std::to_string(s.cars), whole_cars(s.length), s.weighed ? tonnes(s.weight) : std::string()});
    page.sums(rows);
    page.number_pages();
    return out;
}

} // namespace openrts::dispatch
