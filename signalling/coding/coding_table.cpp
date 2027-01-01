// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The coding table (include/openrts/signalling/coding.hpp): its text read and checked. There are few cases, so each is
// answered once, here.

#include <openrts/signalling/coding.hpp>

#include <openrts/core/json5.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <initializer_list>
#include <optional>
#include <set>
#include <span>
#include <stdexcept>
#include <utility>

#include "coding_cis.inc"

namespace openrts::signalling {

using core::json5::Value;
using ui::tr;
using ui::trf;

namespace {

constexpr std::string_view format_name = "openrts.signalling.coding";
constexpr int format_number = 1;

using Words = std::span<const std::string_view>;
constexpr std::string_view permit_words[]{"none", "stop", "invitation", "shunting", "train"};
constexpr std::string_view speed_words[]{"none", "full", "reduced"};
constexpr std::string_view next_words[]{"none", "closed", "reduced", "open"};
constexpr std::string_view cab_words[]{"none", "red_yellow", "yellow", "green"};

std::string listed(const Words words) {
    std::string text;
    for (const auto w : words) text += (text.empty() ? "" : ", ") + std::string(w);
    return text;
}

// A signal open for a train says its speed; any other neither that nor what is next.
constexpr bool possible(const std::size_t permit, const std::size_t speed, const std::size_t next) {
    return static_cast<Permit>(permit) == Permit::train ? speed != 0 : speed == 0 && next == 0;
}

} // namespace

struct CodingTableReader {
    std::vector<std::string>& errors;
    std::shared_ptr<CodingTable> table = std::make_shared<CodingTable>();

    void fail(std::string text) { errors.push_back(std::move(text)); }
    void only(const std::string& what, const Value& v, const std::initializer_list<std::string_view> keys) {
        std::set<std::string_view> seen;
        for (const auto& [key, value] : v.members) {
            if (std::find(keys.begin(), keys.end(), key) == keys.end())
                fail(trf("%s: «%s» is not known (line %d); there are: %s", what.c_str(), key.c_str(), value.line, listed(Words(keys.begin(), keys.size())).c_str()));
            else if (!seen.insert(key).second) fail(trf("%s: «%s» is written twice (line %d)", what.c_str(), key.c_str(), value.line));
        }
    }
    std::optional<std::size_t> word(const std::string& what, const char* key, const Value* v, const Words words) {
        const auto text = v && v->is_string() ? v->string : std::string("?");
        for (std::size_t i = 0; v && i < words.size(); ++i)
            if (words[i] == text) return i;
        if (!v) fail(trf("%s: there is no «%s»; it may be: %s", what.c_str(), key, listed(words).c_str()));
        else fail(trf("%s: «%s» has no word «%s» (line %d); there are: %s", what.c_str(), key, text.c_str(), v->line, listed(words).c_str()));
        return std::nullopt;
    }
    // One word or a list of them, a bit each; the condition not written: every word.
    std::uint32_t mask(const std::string& what, const Value& when, const char* key, const Words words) {
        const auto* v = when.find(key);
        if (!v) return ~0u;
        std::uint32_t out = 0;
        for (const auto& one : v->is_array() ? std::span<const Value>(v->items) : std::span<const Value>(v, 1))
            if (const auto w = word(what, key, &one, words)) out |= 1u << *w;
        if (v->is_array() && v->items.empty()) fail(trf("%s: «%s» is an empty list (line %d)", what.c_str(), key, v->line));
        return out;
    }

    void read_settings(const Value& v) {
        const std::string what = "coded";
        only(what, v, {"side_tracks", "diverging", "invitation", "semi_automatic"});
        for (const auto& [key, to] : {std::pair{"side_tracks", &table->settings_.side_tracks}, std::pair{"diverging", &table->settings_.diverging},
                                      std::pair{"invitation", &table->settings_.invitation}, std::pair{"semi_automatic", &table->settings_.semi_automatic}}) {
            const auto* m = v.find(key);
            if (m && m->is_boolean()) *to = m->boolean;
            else fail(trf("%s: «%s» is true or false (line %d)", what.c_str(), key, m ? m->line : v.line));
        }
    }

    void read_rules(const Value& list) {
        std::array<bool, std::tuple_size_v<decltype(CodingTable::answers_)>> met{};
        for (const auto& v : list.items) {
            const auto* given = v.find("name");
            const auto name = given && given->is_string() ? given->string : std::string();
            const auto what = trf("rule «%s» (line %d)", name.c_str(), v.line);
            only(what, v, {"name", "when", "code"});
            if (name.empty() || !std::all_of(name.begin(), name.end(), [](const char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '.'; }))
                fail(trf("%s: a name is of small Latin letters, digits, «_» and «.»", what.c_str()));
            if (std::find(table->rules_.begin(), table->rules_.end(), name) != table->rules_.end()) fail(trf("%s: the name is taken", what.c_str()));
            const auto* when = v.find("when");
            if (!when || !when->is_object()) {
                fail(trf("%s: there are no conditions «when»", what.c_str()));
                continue;
            }
            only(what, *when, {"permit", "speed", "next"});
            const auto permit = mask(what, *when, "permit", permit_words), speed = mask(what, *when, "speed", speed_words), next = mask(what, *when, "next", next_words);
            const auto code = word(what, "code", v.find("code"), cab_words);
            const auto rule = static_cast<std::uint8_t>(table->rules_.size());
            table->rules_.push_back(name);
            bool used = false;
            for (std::size_t p = 0; p < CodingTable::permits; ++p)
                for (std::size_t s = 0; s < CodingTable::speeds; ++s)
                    for (std::size_t n = 0; n < CodingTable::nexts; ++n) {
                        const auto at = CodingTable::place(static_cast<Permit>(p), static_cast<SpeedHere>(s), static_cast<NextWord>(n));
                        if (met[at] || !possible(p, s, n) || !(permit >> p & 1u) || !(speed >> s & 1u) || !(next >> n & 1u)) continue;
                        met[at] = used = true;
                        table->answers_[at] = {static_cast<CabCode>(code.value_or(0)), rule};
                        // The code of a way on only where a train is let past.
                        if (static_cast<Permit>(p) != Permit::train && code.value_or(0) > static_cast<std::size_t>(CabCode::red_yellow))
                            fail(trf("%s: the code «%s» where no train is let past («permit: %s»)", what.c_str(), std::string(cab_words[*code]).c_str(), std::string(permit_words[p]).c_str()));
                    }
            if (!used) fail(trf("%s is never used: the rules above take all it is for", what.c_str()));
        }
        if (table->rules_.size() > 200) fail(tr("the coding table has too many rules"));
        for (std::size_t p = 0; p < CodingTable::permits; ++p)
            for (std::size_t s = 0; s < CodingTable::speeds; ++s)
                for (std::size_t n = 0; n < CodingTable::nexts; ++n)
                    if (possible(p, s, n) && !met[CodingTable::place(static_cast<Permit>(p), static_cast<SpeedHere>(s), static_cast<NextWord>(n))])
                        fail(trf("no rule for: %s", ("permit: " + std::string(permit_words[p]) + ", speed: " + std::string(speed_words[s]) + ", next: " + std::string(next_words[n])).c_str()));
    }

    void read(const Value& root) {
        const auto* format = root.find("format");
        const auto* version = root.find("version");
        if (!format || !format->is_string() || format->string != format_name || !version || !version->is_number() || version->number != format_number) {
            fail(trf("the coding table: «format: \"%s\"» and «version: %d» are expected", std::string(format_name).c_str(), format_number));
            return;
        }
        only(tr("the coding table"), root, {"format", "version", "profile", "coded", "rules"});
        const auto *coded = root.find("coded"), *rules = root.find("rules");
        if (coded && coded->is_object()) read_settings(*coded);
        else fail(trf("the coding table has no «%s»", "coded"));
        if (rules && rules->is_array()) read_rules(*rules);
        else fail(trf("the coding table has no «%s»", "rules"));
    }
};

std::shared_ptr<const CodingTable> CodingTable::read(const std::string_view text, std::vector<std::string>& errors) {
    const auto before = errors.size();
    const auto parsed = core::json5::parse(text);
    if (!parsed.ok()) {
        errors.push_back(trf("line %d: %s", parsed.line, parsed.error.c_str()));
        return nullptr;
    }
    CodingTableReader reader{errors};
    reader.read(*parsed.value);
    return errors.size() == before ? reader.table : nullptr;
}

std::string_view CodingTable::built_in_text() { return {reinterpret_cast<const char*>(coding_cis), sizeof coding_cis - 1}; }

const std::shared_ptr<const CodingTable>& CodingTable::built_in() {
    static const auto table = [] {
        std::vector<std::string> errors;
        auto read = CodingTable::read(built_in_text(), errors);
        // Not to be met: openrts.signalling_coding reads the same text.
        if (!read) throw std::logic_error("signalling/data/cis/coding.json5: " + (errors.empty() ? std::string() : errors.front()));
        return read;
    }();
    return table;
}

} // namespace openrts::signalling
