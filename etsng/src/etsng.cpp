// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The ЕТСНГ cargo classifier (include/openrts/etsng/etsng.hpp).

#include <openrts/etsng/etsng.hpp>

#include <openrts/core/virtual_path.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <tuple>
#include <utility>

#include "etsng_data.inc"

namespace openrts::etsng {

namespace {

[[nodiscard]] bool figure(const char c) { return c >= '0' && c <= '9'; }
[[nodiscard]] bool figures(const std::string_view text) { return !text.empty() && std::all_of(text.begin(), text.end(), figure); }

// A letter or a figure; a byte of a letter that is not ASCII counts whole (UTF-8).
[[nodiscard]] bool letter(const char c) { return figure(c) || (c >= 'a' && c <= 'z') || (static_cast<unsigned char>(c) & 0x80) != 0; }

// The small letters, ё as е, one space between the words.
[[nodiscard]] std::string plain(const std::string_view text) {
    const auto small = core::fold_case(text);
    std::string out;
    out.reserve(small.size());
    for (std::size_t i = 0; i < small.size(); ++i) {
        if (small[i] == '\xD1' && i + 1 < small.size() && small[i + 1] == '\x91') { // ё
            out += "\xD0\xB5";                                                     // е
            ++i;
        } else if (small[i] == ' ' || small[i] == '\t') {
            if (!out.empty() && out.back() != ' ') out += ' ';
        } else {
            out += small[i];
        }
    }
    if (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

[[nodiscard]] std::vector<std::string_view> words_of(const std::string_view text) {
    std::vector<std::string_view> words;
    for (std::size_t at = 0; at < text.size();) {
        if (!letter(text[at])) {
            ++at;
            continue;
        }
        std::size_t end = at;
        while (end < text.size() && letter(text[end])) ++end;
        words.push_back(text.substr(at, end - at));
        at = end;
    }
    return words;
}

constexpr int no_match = 99;

// How a word stands in a name: 0 as a word of it, 1 at the beginning of one, 2 within one.
[[nodiscard]] int how(const std::string_view name, const std::string_view word) {
    int best = no_match;
    for (auto at = name.find(word); at != std::string_view::npos && best > 0; at = name.find(word, at + 1)) {
        const bool begins = at == 0 || !letter(name[at - 1]);
        const bool ends = at + word.size() == name.size() || !letter(name[at + word.size()]);
        best = std::min(best, begins && ends ? 0 : begins ? 1 : 2);
    }
    return best;
}

[[nodiscard]] int name_rank(const std::string_view name, const std::string_view text, const std::vector<std::string_view>& words) {
    if (name == text) return 0;
    if (name.starts_with(text)) return letter(name[text.size()]) && letter(text.back()) ? 2 : 1;
    int worst = 0;
    bool leads = false; // one of them begins the name: "каменный уголь" is УГОЛЬ КАМЕННЫЙ before a fuel (of it)
    for (const auto word : words) {
        const int h = how(name, word);
        if (h == no_match) return no_match;
        worst = std::max(worst, h);
        leads = leads || name.starts_with(word);
    }
    return 3 + worst * 2 + (leads ? 0 : 1);
}

[[nodiscard]] char control(const std::string_view code) {
    for (const int first : {1, 3}) {
        int sum = 0;
        for (int i = 0; i < 5; ++i) sum += (code[static_cast<std::size_t>(i)] - '0') * (first + i);
        if (sum % 11 < 10) return static_cast<char>('0' + sum % 11);
    }
    return '0';
}

struct KindCode {
    std::string_view kind, code;
};
// The game's cargo kinds with codes: RTS's (formats::CargoKinds), then openRTS's own (packs/cargo, openRTSCargo.dat).
// A position of the classifier where it is called as the kind is, else its item "not named elsewhere". Left out, for
// want of a single code: ore (of iron it is a kind of its own), PORODA, RESIN (of oil, of coal, synthetic); electricity,
// mail, food, luggage, message; container, which goes by what is in it.
constexpr KindCode kind_codes[] = {
    {"diesel", "214005"},     {"gasoline", "211007"},   {"alcohol", "594002"},        {"gas", "226074"},      {"sand", "231072"},
    {"water", "602016"},      {"coal", "161005"},       {"gravel", "232431"},         {"grain", "018057"},    {"slate", "191068"},
    {"iron_ore", "141162"},   {"fertilizer", "436190"}, {"cement", "281000"},         {"metal", "315013"},    {"oil", "201005"},
    {"chemical", "757720"},   {"mazut", "221032"},
    {"ASH", "235035"},        {"CLAY", "231015"},       {"GYPSUM", "233044"},         {"SHALE", "191068"},    {"GLASSSHARDS", "241163"},
    {"WOODCHIPS", "103071"},  {"SALT", "531003"},       {"COKE", "171083"},           {"SLAG", "235088"},     {"CASTIRON", "311008"},
    {"SINTER", "141016"},     {"OILCAKE", "542050"},    {"KEROSENE", "212009"},       {"BITUMEN", "222073"},  {"LIQUIDNITROGEN", "488015"},
    {"METHANOL", "721484"},   {"VEGETABLEOIL", "556301"}, {"SYRUP", "515138"},        {"MILK", "551007"},     {"WINE", "591042"},
    {"AMMONIA", "488161"},    {"PELLETS", "141114"},    {"STONE", "232153"},          {"SUGARBEET", "044009"}, {"BEETPULP", "542072"},
    {"LIMESTONE", "232130"},  {"CLINKER", "245003"},      {"WHEAT", "011005"},         {"RYE", "012008"},       {"BARLEY", "014003"},
    {"CORN", "015006"},       {"PEAS", "018038"},       {"OILMEAL", "542224"},        {"BRAN", "505032"},     {"SUNFLOWER", "021098"},
    {"RAPESEED", "021083"},
};

[[nodiscard]] bool same_id(const std::string_view a, const std::string_view b) {
    const auto low = [](const char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; };
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [&](const char x, const char y) { return low(x) == low(y); });
}

} // namespace

std::string Classifier::read(std::string text) {
    *this = {};
    text_ = std::move(text);
    const std::string_view whole = text_;
    std::string_view group;
    std::size_t line = 0;
    const auto wrong = [&](const char* what) {
        const auto at = std::to_string(line);
        *this = {};
        return "etsng.tsv, line " + at + ": " + what;
    };
    for (std::size_t at = 0; at < whole.size();) {
        auto end = whole.find('\n', at);
        if (end == std::string_view::npos) end = whole.size();
        auto row = whole.substr(at, end - at);
        at = end + 1;
        ++line;
        if (!row.empty() && row.back() == '\r') row.remove_suffix(1);
        if (row.empty() || row.front() == '#') continue;
        const auto tab = row.find('\t');
        if (tab == std::string_view::npos || tab + 1 == row.size()) return wrong("a word, a tab and a name");
        const auto word = row.substr(0, tab), name = row.substr(tab + 1);
        if (word == "edition") {
            edition_ = name;
        } else if (word == "group") {
            group = name;
            groups_.push_back(name);
        } else if (group.empty()) {
            return wrong("a code before its group");
        } else if (!is_code(word)) {
            return wrong("not a code");
        } else {
            all_.push_back({word, name, group});
        }
    }
    std::sort(all_.begin(), all_.end(), [](const Cargo& a, const Cargo& b) { return a.code < b.code; });
    const auto twice = std::adjacent_find(all_.begin(), all_.end(), [](const Cargo& a, const Cargo& b) { return a.code == b.code; });
    if (twice != all_.end()) return wrong(("a code twice: " + std::string(twice->code)).c_str());
    for (const auto& c : all_) plain_.push_back(plain(c.name));
    return {};
}

const Cargo* Classifier::find(const std::string_view code) const {
    const auto it = std::lower_bound(all_.begin(), all_.end(), code, [](const Cargo& c, const std::string_view v) { return c.code < v; });
    return it != all_.end() && it->code == code ? &*it : nullptr;
}

const Cargo* Classifier::typed(const std::string_view text) const {
    std::string code;
    for (const char c : text) {
        if (c == ' ') continue;
        if (!figure(c)) return nullptr;
        code += c;
    }
    if (code.size() < 5 || code.size() > 6) return nullptr;
    return find(std::string(6 - code.size(), '0') + code);
}

std::vector<const Cargo*> Classifier::search(const std::string_view text) const {
    const auto asked = plain(text);
    std::string code;
    for (const char c : asked)
        if (c != ' ') code += c;
    std::vector<std::tuple<int, bool, const Cargo*>> found;
    if (code.empty()) return {};
    if (figures(code)) {
        const auto short_of_zero = "0" + code;
        for (const auto& c : all_) {
            const int rank = c.code == code ? 0 : c.code.starts_with(code) ? 1 : c.code.starts_with(short_of_zero) ? 2 : no_match;
            if (rank != no_match) found.emplace_back(rank, false, &c);
        }
    } else {
        const auto words = words_of(asked);
        if (words.empty()) return {};
        for (std::size_t i = 0; i < all_.size(); ++i) {
            const int rank = name_rank(plain_[i], asked, words);
            if (rank != no_match) found.emplace_back(rank, all_[i].code.substr(3, 2) != "00", &all_[i]);
        }
    }
    // The codes are in their order already.
    std::stable_sort(found.begin(), found.end(), [](const auto& a, const auto& b) {
        return std::pair(std::get<0>(a), std::get<1>(a)) < std::pair(std::get<0>(b), std::get<1>(b));
    });
    std::vector<const Cargo*> out;
    out.reserve(found.size());
    for (const auto& f : found) out.push_back(std::get<2>(f));
    return out;
}

std::optional<std::string_view> Classifier::group_of(const std::string_view codes) const {
    std::string_view group;
    for (std::size_t at = 0; at < codes.size();) {
        const auto end = std::min(codes.find(", ", at), codes.size());
        const auto* cargo = find(codes.substr(at, end - at));
        if (!cargo || (!group.empty() && group != cargo->group)) return std::nullopt;
        group = cargo->group;
        at = end + 2;
    }
    return group;
}

const Classifier& classifier() {
    static const Classifier built_in = [] {
        Classifier c;
        // What is built in is read by the test (tests/etsng_test.cpp): an error here leaves it empty.
        (void)c.read(std::string(reinterpret_cast<const char*>(etsng_data), sizeof etsng_data - 1));
        return c;
    }();
    return built_in;
}

bool is_code(const std::string_view text) { return text.size() == 6 && figures(text) && text[5] == control(text); }

std::string_view code_of_kind(const std::string_view kind) {
    for (const auto& k : kind_codes)
        if (same_id(k.kind, kind)) return k.code;
    return {};
}

std::vector<std::string_view> kinds_of_code(const std::string_view code) {
    std::vector<std::string_view> kinds;
    for (const auto& k : kind_codes)
        if (k.code == code) kinds.push_back(k.kind);
    return kinds;
}

} // namespace openrts::etsng
