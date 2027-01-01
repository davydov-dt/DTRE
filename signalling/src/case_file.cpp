// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// A case's file and the consoles' messages about the cases (include/openrts/signalling/case_file.hpp).

#include <openrts/signalling/case_file.hpp>

#include <openrts/signalling/canonical.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <array>

namespace openrts::signalling {

using core::json5::Value;
using ui::tr;
using ui::trf;

namespace {

constexpr const char* header =
    "// openRTS: a case of the interlocking: a signal somebody says shows a wrong light, with the\n"
    "// last minutes of its line (docs/signalling-recordings.md, \"The case's file\"). Open it in\n"
    "// openrts-arm. It has no name of who said it, no address, no chat.\n";
// The head stands on one line of its own, so that a list reads no more than that.
constexpr std::string_view head_begins = "  head: ";
constexpr std::string_view card_begins = "  card: ";
constexpr std::string_view history_begins = "  history: ";

constexpr std::array<std::string_view, 4> whats{"case_report", "case_list", "case_open", "case_history"};

Value head_value(const CaseHead& h) {
    Value v = canon::object();
    const auto text = [&](const char* key, const std::string& value) {
        if (!value.empty()) canon::put(v, key, canon::text(value));
    };
    text("made", h.made);
    text("time", h.time);
    canon::put(v, "tick", canon::number(static_cast<double>(h.tick)));
    text("route", h.route);
    text("infra", h.infra);
    text("roads", h.roads);
    text("corrections", h.corrections);
    text("program", h.program);
    canon::put(v, "rules", canon::number(h.rules));
    text("from", h.from);
    text("signal", h.signal);
    text("station", h.station);
    text("name", h.name);
    text("words", h.words);
    text("expected", h.expected);
    text("game", h.game);
    text("native", h.native);
    text("file", h.file);
    if (h.bytes != 0) canon::put(v, "bytes", canon::number(static_cast<double>(h.bytes)));
    return v;
}
CaseHead head_from(const Value& v) {
    CaseHead h;
    const auto text = [&](const char* key, std::string& to) { to = canon::string(v.find(key)); };
    text("made", h.made);
    text("time", h.time);
    h.tick = static_cast<Tick>(canon::integer(v.find("tick")));
    text("route", h.route);
    text("infra", h.infra);
    text("roads", h.roads);
    text("corrections", h.corrections);
    text("program", h.program);
    h.rules = static_cast<int>(canon::integer(v.find("rules")));
    text("from", h.from);
    text("signal", h.signal);
    text("station", h.station);
    text("name", h.name);
    text("words", h.words);
    text("expected", h.expected);
    text("game", h.game);
    text("native", h.native);
    text("file", h.file);
    h.bytes = static_cast<std::uint64_t>(canon::integer(v.find("bytes")));
    return h;
}

std::string one_line(const Value& v) {
    return core::json5::write(v, {.strict = true});
}

// A value as a member of an object printed by hand: canonical_text's own indent, two more.
std::string member(const Value& v) {
    auto text = canonical_text(v);
    while (!text.empty() && text.back() == '\n') text.pop_back();
    std::string out;
    out.reserve(text.size() + text.size() / 16);
    for (const char c : text) {
        out += c;
        if (c == '\n') out += "  ";
    }
    return out;
}

std::string newer(const int format) {
    return trf("the file is of format %d, made by a newer program: this one reads up to format %d", format, case_format);
}

} // namespace

std::string write_case(const SignalCase& one) {
    std::string out = header;
    out += "{\n  format: " + std::to_string(case_format) + ",\n";
    out += std::string(head_begins) + one_line(head_value(one.head)) + ",\n";
    if (one.card.is_object()) out += std::string(card_begins) + member(one.card) + ",\n";
    out += std::string(history_begins) + member(history_value(one.history)) + ",\n}\n";
    return out;
}

bool is_case(const std::string_view text) {
    const auto at = text.find(head_begins);
    return at != std::string_view::npos && at < 2000;
}

std::string world_snapshot(const World& world, const std::int64_t start_s) {
    auto v = canon::object();
    canon::put(v, "format", canon::number(format_version));
    canon::put(v, "rules", canon::number(rules_version));
    canon::put(v, "infra", canon::text(world.infrastructure().hash));
    canon::put(v, "time", canon::text(clock_text(world.state().tick, start_s)));
    canon::put(v, "world", world.save());
    return canonical_text(v);
}

bool is_world_snapshot(const std::string_view text) {
    return text.substr(0, 2000).find("\n  world: {") != std::string_view::npos;
}

std::string read_case_head(const std::string_view text, CaseHead& out) {
    const auto at = text.find(head_begins);
    if (at == std::string_view::npos) return tr("it is no case of the interlocking");
    if (const auto format = text.find("  format: "); format < at)
        if (const int n = std::atoi(std::string(text.substr(format + 10, 8)).c_str()); n > case_format) return newer(n);
    auto line = text.substr(at + head_begins.size());
    line = line.substr(0, line.find('\n'));
    if (line.ends_with('\r')) line.remove_suffix(1);
    if (line.ends_with(',')) line.remove_suffix(1);
    const auto read = core::json5::parse(line);
    if (!read.ok()) return read.error;
    if (!read.value->is_object()) return tr("it is no case of the interlocking");
    out = head_from(*read.value);
    return {};
}

std::string read_case(const std::string_view text, std::shared_ptr<const Infrastructure> infra, SignalCase& out) {
    auto read = core::json5::parse(text);
    if (!read.ok()) return read.error;
    const Value& root = *read.value;
    const Value* head = root.is_object() ? root.find("head") : nullptr;
    const Value* history = head ? root.find("history") : nullptr;
    if (!history) return tr("it is no case of the interlocking");
    if (const auto format = canon::integer(root.find("format"), 0); format > case_format) return newer(static_cast<int>(format));
    SignalCase one;
    one.head = head_from(*head);
    if (const Value* card = root.find("card")) one.card = *card;
    if (auto error = history_from(*history, std::move(infra), one.history); !error.empty()) return error;
    out = std::move(one);
    return {};
}

std::string looked_at_line(const std::string_view text, std::string& infra, std::string& route) {
    if (is_case(text)) {
        CaseHead head;
        auto error = read_case_head(text, head);
        infra = head.infra;
        route = head.route;
        return error;
    }
    const auto parsed = core::json5::parse(text);
    if (!parsed.ok()) return trf("the file cannot be read: %s", parsed.error.c_str());
    const auto& v = *parsed.value;
    infra = v.is_object() ? canon::string(v.find("infra")) : std::string();
    if (infra.empty() || (!v.find("world") && !v.find("sim"))) return tr("it is neither a case nor a snapshot");
    return {};
}

std::string read_looked_at(const std::string_view text, std::shared_ptr<const Infrastructure> infra, SignalCase& out) {
    if (is_case(text)) return read_case(text, std::move(infra), out);
    const auto parsed = core::json5::parse(text);
    if (!parsed.ok()) return trf("the file cannot be read: %s", parsed.error.c_str());
    const auto& v = *parsed.value;
    if (canon::string(v.find("infra")) != infra->hash) return tr("the snapshot is of another line");
    if (canon::integer(v.find("rules"), 0) > rules_version) return tr("the file was written by a newer program");
    // A server's own is of the interlocking alone; a trainer's has it among the rest.
    const auto* sim = v.find("sim");
    const auto* world = sim ? sim->find("world") : v.find("world");
    if (!world) return tr("the snapshot has no state");
    out = {};
    std::string error;
    auto& h = out.history;
    h.infra = infra;
    h.rules = static_cast<int>(canon::integer(v.find("rules"), 0));
    h.base.world = world_from(*world, *infra, error);
    if (!h.base.world) return error;
    h.end = h.base.tick();
    h.end_world = h.base.world;
    if (sim) {
        h.base.start_s = canon::integer(sim->find("start_s"), 0);
    } else if (const auto time = canon::string(v.find("time")); time.size() == 8) {
        const auto two = [&](const std::size_t at) { return static_cast<std::int64_t>(std::atoi(time.substr(at, 2).c_str())); };
        const auto now = two(0) * 3600 + two(3) * 60 + two(6) - static_cast<std::int64_t>(h.end / ticks_per_second);
        h.base.start_s = (now % 86400 + 86400) % 86400;
    }
    out.head.tick = h.end;
    out.head.infra = infra->hash;
    out.head.time = clock_text(h.end, h.base.start_s);
    return {};
}

std::string roads_hash(const Infrastructure& in) {
    if (in.road_crossings.empty()) return {};
    std::string text;
    for (const auto& road : in.road_crossings) {
        text += road.name + '|' + std::to_string(ix(road.station)) + '|' + std::to_string(road.notice_mm);
        for (const auto& place : road.places) text += '|' + std::to_string(place.edge) + ':' + std::to_string(place.at_mm);
        text += '\n';
    }
    return hash_text(text);
}

std::string case_words(const std::string_view words) {
    std::string out;
    std::size_t count = 0;
    bool space = false;
    for (std::size_t i = 0; i < words.size();) {
        const auto c = static_cast<unsigned char>(words[i]);
        std::size_t length = c < 0x80 ? 1 : c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 0;
        if (length == 0 || i + length > words.size()) { // a byte of no character
            ++i;
            continue;
        }
        if (length == 1 && (c <= ' ' || c == 0x7F)) {
            space = !out.empty();
            ++i;
            continue;
        }
        bool whole = true;
        for (std::size_t k = 1; k < length; ++k) whole = whole && (static_cast<unsigned char>(words[i + k]) & 0xC0) == 0x80;
        if (!whole) {
            ++i;
            continue;
        }
        if (count + (space ? 1 : 0) >= case_words_limit) break;
        if (std::exchange(space, false)) {
            out += ' ';
            ++count;
        }
        out += words.substr(i, length);
        ++count;
        i += length;
    }
    return out;
}

const std::vector<Aspect>& case_aspects() {
    static const std::vector<Aspect> list{Aspect::red,          Aspect::yellow,     Aspect::yellow_flashing, Aspect::yellow_green, Aspect::green,     Aspect::two_yellow, Aspect::two_yellow_flashing,
                                          Aspect::three_yellow, Aspect::green_white, Aspect::yellow_white,    Aspect::two_yellow_white, Aspect::two_yellow_flashing_white,
                                          Aspect::white,        Aspect::blue,       Aspect::invitation,      Aspect::off};
    return list;
}

// --- Between a console and the server

bool is_case_message(const std::string_view text) {
    return text.substr(0, 64).find("case_") != std::string_view::npos;
}

std::string case_ask_text(const CaseAsk& ask) {
    Value v = canon::object();
    canon::put(v, "what", canon::text(std::string(whats[static_cast<std::size_t>(ask.what)])));
    if (!ask.signal.empty()) canon::put(v, "signal", canon::text(ask.signal));
    if (!ask.words.empty()) canon::put(v, "words", canon::text(ask.words));
    if (!ask.expected.empty()) canon::put(v, "expected", canon::text(ask.expected));
    if (!ask.file.empty()) canon::put(v, "file", canon::text(ask.file));
    return one_line(v);
}

namespace {
std::string what_from(const Value& v, CaseAsk::What& out) {
    const auto word = canon::string(v.find("what"));
    const auto it = std::find(whats.begin(), whats.end(), word);
    if (it == whats.end()) return "sig_papers: what of the cases?";
    out = static_cast<CaseAsk::What>(it - whats.begin());
    return {};
}
} // namespace

std::string case_ask_from(const std::string_view text, CaseAsk& out) {
    const auto read = core::json5::parse(text);
    if (!read.ok()) return read.error;
    const Value& v = *read.value;
    CaseAsk ask;
    if (!v.is_object()) return "sig_papers: what of the cases?";
    if (auto error = what_from(v, ask.what); !error.empty()) return error;
    ask.signal = canon::string(v.find("signal"));
    ask.words = case_words(canon::string(v.find("words")));
    ask.expected = canon::string(v.find("expected"));
    if (!ask.expected.empty() && !aspect_from(ask.expected)) ask.expected.clear();
    ask.file = canon::string(v.find("file"));
    out = std::move(ask);
    return {};
}

std::string case_answer_text(const CaseAnswer& answer) {
    Value v = canon::object();
    canon::put(v, "what", canon::text(std::string(whats[static_cast<std::size_t>(answer.what)])));
    if (!answer.error.empty()) canon::put(v, "error", canon::text(answer.error));
    if (!answer.file.empty()) canon::put(v, "file", canon::text(answer.file));
    if (!answer.text.empty()) canon::put(v, "text", canon::text(answer.text));
    if (!answer.cases.empty()) {
        Value list;
        list.kind = core::json5::Kind::array;
        for (const auto& h : answer.cases) list.items.push_back(head_value(h));
        canon::put(v, "cases", std::move(list));
    }
    return one_line(v);
}

std::string case_answer_from(const std::string_view text, CaseAnswer& out) {
    const auto read = core::json5::parse(text);
    if (!read.ok()) return read.error;
    const Value& v = *read.value;
    CaseAnswer answer;
    if (!v.is_object()) return "sig_papers: what of the cases?";
    if (auto error = what_from(v, answer.what); !error.empty()) return error;
    answer.error = canon::string(v.find("error"));
    answer.file = canon::string(v.find("file"));
    answer.text = canon::string(v.find("text"));
    if (const Value* list = v.find("cases"); list && list->is_array())
        for (const auto& one : list->items)
            if (one.is_object()) answer.cases.push_back(head_from(one));
    out = std::move(answer);
    return {};
}

} // namespace openrts::signalling
