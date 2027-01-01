// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/industry/labels.hpp>

#include <algorithm>
#include <array>
#include <initializer_list>
#include <utility>

#include <openrts/core/virtual_path.hpp>

namespace openrts::industry {

namespace {

std::string trimmed(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n')) s.remove_suffix(1);
    return std::string(s);
}

bool starts(const std::string_view s, const std::string_view with) { return s.substr(0, with.size()) == with; }

// Case folded, «ё» as «е».
std::string folded(const std::string_view text) {
    auto out = core::fold_case(text);
    constexpr std::string_view yo = "ё", ye = "е";
    for (auto at = out.find(yo); at != std::string::npos; at = out.find(yo, at)) out.replace(at, yo.size(), ye);
    return out;
}

std::vector<std::string_view> letters(const std::string_view s) {
    std::vector<std::string_view> out;
    for (std::size_t i = 0; i < s.size();) {
        const auto c = static_cast<unsigned char>(s[i]);
        const std::size_t n = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : 4;
        out.push_back(s.substr(i, (std::min)(n, s.size() - i)));
        i += n;
    }
    return out;
}

// The words of a folded text: cut at spaces and every ASCII sign, the
// quotes and the long dashes.
std::vector<std::string> tokens(const std::string_view text) {
    std::vector<std::string> out;
    std::string word;
    const auto end = [&] {
        if (!word.empty()) out.push_back(std::exchange(word, {}));
    };
    for (const auto letter : letters(text)) {
        const char c = letter[0];
        const bool ascii = static_cast<unsigned char>(c) < 0x80;
        const bool sign = ascii ? !((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) : letter == "«" || letter == "»" || letter == "–" || letter == "—";
        if (sign) end();
        else word += letter;
    }
    end();
    return out;
}

bool one_of(const std::string_view word, const std::initializer_list<std::string_view> exact) {
    return std::find(exact.begin(), exact.end(), word) != exact.end();
}
bool begins(const std::string_view word, const std::initializer_list<std::string_view> with) {
    return std::any_of(with.begin(), with.end(), [&](const std::string_view w) { return starts(word, w); });
}
bool numeric(const std::string_view word) { return !word.empty() && word[0] >= '0' && word[0] <= '9'; }

// «погр.» alone, not a beginning: Погребище is a town.
bool loading_word(const std::string_view w) {
    return one_of(w, {"погр", "пог"}) || begins(w, {"погруз", "загруз", "отгруз", "завантаж", "навантаж"});
}
bool unloading_word(const std::string_view w) {
    return one_of(w, {"выгр", "выг", "разгр", "слив", "вигр", "розгр", "злив"})
           || begins(w, {"выгруз", "разгруз", "вигруз", "розгруз", "розвантаж", "вивантаж"});
}

bool service_words(const std::vector<std::string>& words) {
    for (std::size_t i = 0; i < words.size(); ++i) {
        const auto& w = words[i];
        if (one_of(w, {"запр", "птол", "депо", "тч", "тчэ", "вчд", "вчдэ"})) return true;
        if (begins(w, {"экип", "екіп", "заправ", "канав", "мойк", "промыв", "ремонт", "рембаз", "домкрат", "локомотив", "тепловоз", "электровоз", "замен",
                       "гараж"}))
            return true;
        // «ТО-4», «ТР-3».
        if (one_of(w, {"то", "тр"}) && i + 1 < words.size() && numeric(words[i + 1])) return true;
    }
    return false;
}

bool idle_words(const std::vector<std::string>& words) {
    return std::any_of(words.begin(), words.end(), [](const std::string& w) {
        return w == "парк"
               || begins(w, {"выстав", "выстов", "ходов", "отсто", "вытяж", "обходн", "обводн", "соединит", "станцион", "приемо", "ожидан", "подбор",
                             "ранжир", "отсев", "сбороч", "тупик", "предохр"});
    });
}

// Words of a purpose that name no cargo.
bool names_nothing(const std::string_view w) {
    return numeric(w) || letters(w).size() < 2
           || begins(w, {"сып", "сип", "груз", "товар", "матер", "налив", "сыр", "жидк", "цистерн", "хоппер", "кран", "склад", "рамп", "терминал", "эстакад", "эстокад",
                         "площадк", "завод", "комбинат", "нов", "стар", "путь", "точка", "бункер", "котельн", "мелк", "ппжт", "баз"})
           || one_of(w, {"рез", "и", "в", "на", "для"});
}

// «ПЧ-7», «ППЖТ.1»: whose the track is, not what is done on it.
bool owner_only(const std::vector<std::string>& words) {
    return !words.empty() && std::all_of(words.begin(), words.end(), [](const std::string& w) { return numeric(w) || one_of(w, {"пч", "эч", "шч", "пмс", "ппжт"}); });
}

// I, IIА, VIIБ: a main track.
bool main_track(const std::string_view number) {
    const auto l = letters(number);
    std::size_t roman = 0;
    while (roman < l.size() && (l[roman] == "I" || l[roman] == "V" || l[roman] == "X" || l[roman] == "І")) ++roman;
    return roman > 0 && l.size() <= roman + 1;
}

// A name without what the cutting left at its ends.
std::string clean(std::string_view text) {
    std::string out;
    for (const char c : trimmed(text)) {
        if (c == ' ' && !out.empty() && out.back() == ' ') continue;
        out += c;
    }
    const auto loose = [](const char c) { return c == ' ' || c == '-' || c == ',' || c == ':' || c == ';'; };
    while (!out.empty() && loose(out.back())) out.pop_back();
    std::size_t from = 0;
    while (from < out.size() && loose(out[from])) ++from;
    return out.substr(from);
}

// Takes the (…) and […] out of `text`; what they say, but «Н/Э» (no wire).
std::vector<std::string> take_brackets(std::string& text) {
    std::vector<std::string> out;
    for (;;) {
        const auto open = text.find_first_of("([");
        if (open == std::string::npos) return out;
        const auto close = text.find(text[open] == '(' ? ')' : ']', open);
        const auto end = close == std::string::npos ? text.size() : close;
        auto inside = clean(std::string_view(text).substr(open + 1, end - open - 1));
        text.replace(open, (close == std::string::npos ? text.size() : close + 1) - open, " ");
        if (!inside.empty() && folded(inside) != "н/э") out.push_back(std::move(inside));
    }
}

} // namespace

bool same_word(const std::string_view a, const std::string_view b) {
    if (a == b) return true;
    const auto x = letters(a), y = letters(b);
    const auto shorter = (std::min)(x.size(), y.size());
    std::size_t same = 0;
    while (same < shorter && x[same] == y[same]) ++same;
    return same >= (std::max)(std::size_t{3}, (shorter * 2 + 2) / 3);
}

SidingLabel read_label(const std::string_view written, const bool platform) {
    SidingLabel out;
    const auto text = trimmed(written);
    if (text.empty() || text[0] == '%') {
        out.name = text;
        return out;
    }

    // Its parts: the name, the track's number, the purpose.
    constexpr std::string_view marker = " п.";
    std::vector<std::string> said;
    if (const auto at = text.find(marker); at != std::string::npos && at > 0) {
        out.name = clean(std::string_view(text).substr(0, at));
        auto rest = trimmed(std::string_view(text).substr(at + marker.size()));
        const auto end = (std::min)(rest.find_first_of(" (["), rest.size());
        out.number = clean(std::string_view(rest).substr(0, end));
        rest.erase(0, end);
        auto inside = take_brackets(rest);
        if (auto outside = clean(rest); !outside.empty()) said.push_back(std::move(outside));
        for (auto& s : inside) said.push_back(std::move(s));
    } else {
        auto rest = text;
        said = take_brackets(rest);
        out.name = clean(rest);
        // «Весёлый кут 13», «Одесса - Порт погрузка угля 2», «3».
        const auto space = out.name.find_last_of(' ');
        const auto last = space == std::string::npos ? std::string_view(out.name) : std::string_view(out.name).substr(space + 1);
        if (numeric(last) && letters(last).size() <= 4) {
            out.number = std::string(last);
            out.name = space == std::string::npos ? std::string{} : clean(std::string_view(out.name).substr(0, space));
        }
    }
    for (const auto& s : said) out.purpose += (out.purpose.empty() ? "" : ", ") + s;

    // The direction: in the purpose, else in the name («Дачная погрузка песка»).
    const auto name_words = tokens(folded(out.name));
    const auto purpose_words = tokens(folded(out.purpose));
    const auto directed = [](const std::vector<std::string>& words) {
        return std::any_of(words.begin(), words.end(), [](const std::string& w) { return loading_word(w) || unloading_word(w) || w == "налив"; });
    };
    const bool numbered = !out.number.empty();
    const auto& speaking = directed(purpose_words) || (!purpose_words.empty() && !directed(name_words)) || (numbered && !directed(name_words))
                               ? purpose_words
                               : name_words;
    std::size_t after = 0;
    for (std::size_t i = 0; i < speaking.size(); ++i) {
        const bool load = loading_word(speaking[i]), unload = unloading_word(speaking[i]);
        if ((load || unload) && after == 0) after = i + 1;
        out.loads = out.loads || load;
        out.unloads = out.unloads || unload;
    }
    if (!out.loads && !out.unloads) {
        const auto pour = std::find(speaking.begin(), speaking.end(), "налив");
        if (pour != speaking.end()) {
            out.loads = true;
            after = static_cast<std::size_t>(pour - speaking.begin()) + 1;
        }
    }
    const auto gather = [&](const std::size_t from) {
        for (std::size_t i = from; i < speaking.size(); ++i)
            if (!loading_word(speaking[i]) && !unloading_word(speaking[i]) && !names_nothing(speaking[i])) out.words.push_back(speaking[i]);
    };
    gather(after);
    // «Нефтебаза - Выгрузка»: before it, in the purpose only (a name is a place's).
    if (out.words.empty() && after > 0 && &speaking == &purpose_words) gather(0);

    if (platform || starts(folded(out.name), "о.п.")) return out;
    if (out.loads || out.unloads) out.kind = LabelKind::work;
    else if (service_words(name_words) || service_words(purpose_words)) out.kind = LabelKind::service;
    else if (idle_words(purpose_words) || (!numbered && idle_words(name_words))) out.kind = LabelKind::idle;
    else if ((!out.purpose.empty() && !owner_only(purpose_words)) || !numbered) out.kind = LabelKind::purpose;
    else if (!main_track(out.number)) out.kind = LabelKind::plain;
    return out;
}

} // namespace openrts::industry
