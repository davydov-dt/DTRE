// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/core/mod_list.hpp>

#include <algorithm>
#include <fstream>
#include <iterator>
#include <optional>
#include <system_error>

#include <openrts/core/installation.hpp>
#include <openrts/core/virtual_path.hpp>

namespace openrts::core {
namespace fs = std::filesystem;
namespace {

// A line without its ending, which stays in its place when lines change.
struct Line {
    std::string text;
    std::string ending;
};

// A line of [Mods] naming a mod: "name" or "number = name", then perhaps
// "; comment", as load_installation_config reads it.
struct Entry {
    std::size_t line = 0;
    std::string name;
    std::optional<int> number;
    bool has_key = false;                     // "key = name"
    std::size_t key_at = 0, key_size = 0;
    std::size_t value_at = 0;
    bool commented = false;                   // has a comment of its own
    bool live = true;                         // false: a later line has its number
};

constexpr std::string_view blanks = " \t\r";

[[nodiscard]] std::pair<std::size_t, std::size_t> trimmed(const std::string_view text, std::size_t from, std::size_t to) {
    while (from < to && blanks.find(text[from]) != std::string_view::npos) ++from;
    while (to > from && blanks.find(text[to - 1]) != std::string_view::npos) --to;
    return {from, to};
}

[[nodiscard]] std::vector<Line> split_lines(const std::string_view text) {
    std::vector<Line> lines;
    std::size_t at = 0;
    while (at < text.size()) {
        const auto end = text.find('\n', at);
        if (end == std::string_view::npos) {
            lines.push_back({std::string(text.substr(at)), {}});
            break;
        }
        const bool cr = end > at && text[end - 1] == '\r';
        lines.push_back({std::string(text.substr(at, end - at - (cr ? 1 : 0))), cr ? "\r\n" : "\n"});
        at = end + 1;
    }
    return lines;
}

[[nodiscard]] std::string joined(const std::vector<Line>& lines) {
    std::string text;
    for (const auto& line : lines) text += line.text + line.ending;
    return text;
}

struct Section {
    std::optional<std::size_t> header; // the first [Mods] line
    std::vector<Entry> entries;        // in the file's order
};

[[nodiscard]] Section read_section(const std::vector<Line>& lines) {
    Section out;
    bool inside = false;
    for (std::size_t i = 0; i < lines.size(); ++i) {
        const std::string_view text = lines[i].text;
        const std::size_t begin = i == 0 && text.starts_with("\xEF\xBB\xBF") ? 3 : 0;
        const auto comment = text.find(';', begin);
        const auto [from, to] = trimmed(text, begin, comment == std::string_view::npos ? text.size() : comment);
        if (from == to) continue;
        if (text[from] == '[' && text[to - 1] == ']') {
            const auto [a, b] = trimmed(text, from + 1, to - 1);
            inside = a < b && fold_case(text.substr(a, b - a)) == "mods";
            if (inside && !out.header) out.header = i;
            continue;
        }
        if (!inside) continue;
        Entry entry{.line = i, .value_at = from, .commented = comment != std::string_view::npos};
        auto value_end = to;
        if (const auto equals = text.find('=', from); equals != std::string_view::npos && equals < to) {
            const auto [a, b] = trimmed(text, from, equals);
            const auto [c, d] = trimmed(text, equals + 1, to);
            if (c == d) continue; // "3 =": names nothing
            entry.has_key = true;
            entry.key_at = a;
            entry.key_size = b - a;
            entry.value_at = c;
            value_end = d;
            try {
                entry.number = std::stoi(std::string(text.substr(a, b - a)));
            } catch (...) {
            }
        }
        entry.name = std::string(text.substr(entry.value_at, value_end - entry.value_at));
        if (entry.number)
            for (auto& earlier : out.entries)
                if (earlier.number == entry.number) earlier.live = false;
        out.entries.push_back(std::move(entry));
    }
    return out;
}

[[nodiscard]] bool same_name(const std::string_view a, const std::string_view b) { return fold_case(a) == fold_case(b); }

[[nodiscard]] bool same_list(const std::vector<std::string>& a, const std::vector<std::string>& b) {
    return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](const auto& x, const auto& y) { return same_name(x, y); });
}

// Each mod once, where its last line has it: mounted twice, its later place
// is the one that counts.
[[nodiscard]] std::vector<std::string> without_repeats(const std::vector<std::string>& mods) {
    std::vector<std::string> out;
    for (std::size_t i = 0; i < mods.size(); ++i) {
        const bool again = std::any_of(mods.begin() + static_cast<std::ptrdiff_t>(i) + 1, mods.end(), [&](const auto& later) { return same_name(later, mods[i]); });
        if (!again) out.push_back(mods[i]);
    }
    return out;
}

// The entry's line with this number before the name (nullopt: as it is).
[[nodiscard]] std::string numbered(const Entry& entry, std::string text, const std::optional<int> number) {
    if (!number) return text;
    if (entry.has_key) return text.replace(entry.key_at, entry.key_size, std::to_string(*number));
    return text.insert(entry.value_at, std::to_string(*number) + " = ");
}

// `renumber`: every line given a number, 1 and on (the last resort: names
// with a "=", lines with and without numbers mixed).
[[nodiscard]] std::string rewritten(const std::string_view text, const std::vector<std::string>& mods, const bool renumber) {
    auto lines = split_lines(text);
    const auto section = read_section(lines);
    std::string eol = "\r\n";
    for (const auto& line : lines)
        if (!line.ending.empty()) {
            eol = line.ending;
            break;
        }

    // The entries kept, one for each mod: its last live line.
    std::vector<const Entry*> load_order;
    for (const auto& entry : section.entries)
        if (entry.live) load_order.push_back(&entry);
    std::stable_sort(load_order.begin(), load_order.end(), [](const Entry* a, const Entry* b) {
        if (a->number && b->number) return *a->number < *b->number;
        return a->number.has_value() && !b->number; // the numbered first
    });
    std::vector<const Entry*> kept(mods.size(), nullptr);
    std::vector<const Entry*> kept_in_order;
    for (std::size_t i = 0; i < load_order.size(); ++i) {
        const auto* entry = load_order[i];
        const auto at = std::find_if(mods.begin(), mods.end(), [&](const auto& mod) { return same_name(mod, entry->name); });
        const bool again = std::any_of(load_order.begin() + static_cast<std::ptrdiff_t>(i) + 1, load_order.end(),
                                       [&](const Entry* later) { return same_name(later->name, entry->name); });
        if (at == mods.end() || again) continue;
        kept[static_cast<std::size_t>(at - mods.begin())] = entry;
        kept_in_order.push_back(entry);
    }

    // The rest of the mods' lines: out, or commented out where there is a
    // comment to keep or a line that was not in force anyway.
    std::vector<bool> gone(lines.size(), false);
    for (const auto& entry : section.entries) {
        if (std::find(kept_in_order.begin(), kept_in_order.end(), &entry) != kept_in_order.end()) continue;
        if (entry.commented || !entry.live) lines[entry.line].text.insert(0, ";");
        else gone[entry.line] = true;
    }

    // Numbers: as the file has them. New ones follow the highest.
    const bool any_number = std::any_of(kept_in_order.begin(), kept_in_order.end(), [](const Entry* e) { return e->number.has_value(); });
    const bool all_numbers = std::all_of(kept_in_order.begin(), kept_in_order.end(), [](const Entry* e) { return e->number.has_value(); });
    const bool in_order = std::equal(kept_in_order.begin(), kept_in_order.end(), kept.begin()); // only additions, at the end
    std::vector<std::optional<int>> numbers(mods.size());
    const bool number_all = renumber || (any_number && !all_numbers && !in_order);
    if (number_all) {
        for (std::size_t i = 0; i < mods.size(); ++i) numbers[i] = static_cast<int>(i) + 1;
    } else if (all_numbers) { // a file without mods too: numbered, as the docs write it
        std::vector<int> used;
        for (const auto* entry : kept_in_order) used.push_back(*entry->number);
        while (used.size() < mods.size()) used.push_back(used.empty() ? 1 : used.back() + 1);
        for (std::size_t i = 0; i < mods.size(); ++i) numbers[i] = used[i];
    }

    std::vector<std::string> texts(mods.size());
    for (std::size_t i = 0; i < mods.size(); ++i) {
        const bool as_it_is = kept[i] != nullptr && in_order && !number_all;
        if (kept[i] != nullptr) texts[i] = as_it_is ? lines[kept[i]->line].text : numbered(*kept[i], lines[kept[i]->line].text, numbers[i]);
        else texts[i] = (numbers[i] ? std::to_string(*numbers[i]) + " = " : std::string()) + mods[i];
    }

    // Where they go: the kept entries' places (each its own when nothing
    // moved), the new ones after the last mod's line, else under the header
    // and the comments right below it.
    std::vector<std::size_t> places;
    for (const auto* entry : kept_in_order) places.push_back(entry->line);
    if (!in_order || number_all) std::sort(places.begin(), places.end());
    for (std::size_t i = 0; i < places.size(); ++i) lines[places[i]].text = texts[i];
    std::vector<Line> added;
    for (std::size_t i = places.size(); i < mods.size(); ++i) added.push_back({texts[i], eol});

    std::optional<std::size_t> after;
    if (!section.entries.empty()) {
        after = section.entries.back().line;
    } else if (section.header) {
        after = section.header;
        while (*after + 1 < lines.size()) {
            const std::string_view next = lines[*after + 1].text;
            const auto [from, to] = trimmed(next, 0, next.size());
            if (from == to || next[from] != ';') break;
            ++*after;
        }
    }
    if (!added.empty()) {
        if (!after) { // no [Mods] yet: at the end, a blank line before it
            if (!lines.empty()) {
                if (lines.back().ending.empty()) lines.back().ending = eol;
                const std::string_view last = lines.back().text;
                if (const auto [from, to] = trimmed(last, 0, last.size()); from != to) lines.push_back({{}, eol});
            }
            lines.push_back({"[Mods]", eol});
            after = lines.size() - 1;
            gone.resize(lines.size(), false);
        }
        if (lines[*after].ending.empty()) { // the file's last line had no ending: nor has it now
            lines[*after].ending = eol;
            added.back().ending.clear();
        }
    }
    std::vector<Line> out;
    for (std::size_t i = 0; i < lines.size(); ++i) {
        if (!gone[i]) out.push_back(std::move(lines[i]));
        if (after && i == *after) out.insert(out.end(), added.begin(), added.end());
    }
    return joined(out);
}

[[nodiscard]] bool read_file(const fs::path& file, std::string& text) {
    std::error_code ec;
    if (!fs::exists(file, ec)) return true; // made with the first mod
    std::ifstream in(file, std::ios::binary);
    if (!in.is_open()) return false;
    text.assign(std::istreambuf_iterator<char>(in), {});
    return !in.bad();
}

// A file beside it renamed over it: a failure leaves the old one.
[[nodiscard]] bool write_file(fs::path file, const std::string& text) {
    std::error_code ec;
    if (fs::is_symlink(file, ec)) file = fs::canonical(file, ec);
    auto beside = file;
    beside += ".new";
    bool written = false;
    if (std::ofstream out(beside, std::ios::binary | std::ios::trunc); out) {
        out.write(text.data(), static_cast<std::streamsize>(text.size()));
        out.close();
        written = out.good();
    }
    if (written) {
        fs::rename(beside, file, ec);
        written = !ec;
    }
    if (!written) fs::remove(beside, ec);
    return written;
}

template <typename Change> ModListResult change_list(const fs::path& root, const Change& change) {
    const auto file = root / "openrts.ini";
    std::string text;
    if (!read_file(file, text)) return ModListResult::not_read;
    text = installation_text(std::move(text)); // written back as UTF-8
    const auto now = without_repeats(parse_installation_config(text).mods);
    auto mods = now;
    change(mods);
    if (same_list(mods, now)) return ModListResult::done;
    auto result = ModListResult::done;
    const auto changed = with_mod_list(text, mods, &result);
    if (!changed) return result;
    return write_file(file, *changed) ? ModListResult::done : ModListResult::not_written;
}

[[nodiscard]] auto find_mod(std::vector<std::string>& mods, const std::string& mod) {
    return std::find_if(mods.begin(), mods.end(), [&](const auto& listed) { return same_name(listed, mod); });
}

} // namespace

std::optional<std::string> with_mod_list(const std::string_view text, const std::vector<std::string>& mods, ModListResult* why) {
    if (text.find('\0') != std::string_view::npos || text.starts_with("\xFF\xFE") || text.starts_with("\xFE\xFF")) {
        if (why) *why = ModListResult::not_text;
        return std::nullopt;
    }
    if (same_list(parse_installation_config(text).mods, mods)) return std::string(text);
    for (const bool renumber : {false, true}) {
        auto out = rewritten(text, mods, renumber);
        // Read back the way the game reads it.
        if (same_list(parse_installation_config(out).mods, mods)) return out;
    }
    if (why) *why = ModListResult::bad_name;
    return std::nullopt;
}

std::vector<std::string> listed_mods(const fs::path& root) { return without_repeats(load_installation_config(root).mods); }

ModListResult set_mod_listed(const fs::path& root, const std::string& mod, const bool listed) {
    return change_list(root, [&](std::vector<std::string>& mods) {
        const auto at = find_mod(mods, mod);
        if (listed && at == mods.end()) mods.push_back(mod);
        if (!listed && at != mods.end()) mods.erase(at);
    });
}

ModListResult move_listed_mod(const fs::path& root, const std::string& mod, const int by) {
    return change_list(root, [&](std::vector<std::string>& mods) {
        const auto at = find_mod(mods, mod);
        if (at == mods.end()) return;
        const auto from = at - mods.begin();
        const auto to = std::clamp<std::ptrdiff_t>(from + by, 0, static_cast<std::ptrdiff_t>(mods.size()) - 1);
        auto name = std::move(*at);
        mods.erase(at);
        mods.insert(mods.begin() + to, std::move(name));
    });
}

} // namespace openrts::core
