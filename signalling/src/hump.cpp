// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The work of a hump yard beside the interlocking (include/openrts/signalling/hump.hpp).

#include <openrts/signalling/hump.hpp>

#include "hump_braking.hpp"

#include <openrts/core/json5.hpp>
#include <openrts/signalling/canonical.hpp>
#include <openrts/signalling/flanks.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <cmath>
#include <map>

namespace openrts::signalling {

using core::json5::Value;
using ui::tr;
using ui::trf;

namespace {

constexpr Tick zero_ticks = 5;    // «00»: half a second
constexpr Tick beat_ticks = 10;   // a retarder held by a button: so long without a word from the console, it is let go
constexpr std::uint32_t stood_ticks = 20; // a cut that stands on the switches so long is told of
constexpr std::uint8_t most_tries = 2;    // of one switch for one cut: a switch that goes back is tried once more

template <class T> [[nodiscard]] bool has(const std::vector<T>& list, const T& value) {
    return std::find(list.begin(), list.end(), value) != list.end();
}

constexpr const char* ask_words[] = {"watch", "mode", "add", "clear", "replace_down", "replace_up", "brake", "latch", "list", "program", "uncouple", "automatic", "lower"};

[[nodiscard]] Value cuts_value(const std::vector<HumpCut>& cuts) {
    Value list = canon::array();
    for (const auto& c : cuts) {
        Value row = canon::array();
        row.items = {canon::text(c.track), canon::number(c.cars), canon::number(c.weight_t), canon::number(c.length), canon::text(c.note), canon::text(c.last)};
        if (c.mark) row.items.push_back(canon::text(*c.mark));
        list.items.push_back(std::move(row));
    }
    return list;
}
// The cars as rows; the mark of the humping written by hand is the last word, left out where there is none.
[[nodiscard]] Value cars_value(const std::vector<HumpCar>& cars) {
    Value list = canon::array();
    for (const auto& c : cars) {
        Value row = canon::array();
        row.items = {canon::text(c.number), canon::text(c.to), canon::text(c.cargo), canon::number(c.weight_kg), canon::number(c.load_kg), canon::text(c.code),
                     canon::text(c.consignee), canon::text(c.marks), canon::text(c.note), canon::boolean(c.oversize)};
        if (c.roll) row.items.push_back(canon::text(*c.roll));
        list.items.push_back(std::move(row));
    }
    return list;
}
[[nodiscard]] Value train_value(const HumpTrain& t) {
    Value v = canon::object();
    canon::put(v, "number", canon::text(t.number));
    canon::put(v, "track", canon::text(t.track));
    canon::put(v, "arrived", canon::number(t.arrived_s));
    canon::put(v, "made", canon::number(t.made_s));
    canon::put(v, "car_mm", canon::number(t.car_mm));
    return v;
}
void put_paper(Value& v, const HumpPaper& paper) {
    if (!paper.cars.empty()) canon::put(v, "cars", cars_value(paper.cars));
    if (paper.train != HumpTrain{}) canon::put(v, "train", train_value(paper.train));
}
[[nodiscard]] std::int32_t whole(const Value* v, const std::int64_t most = 1'000'000) {
    return static_cast<std::int32_t>(std::clamp<std::int64_t>(canon::integer(v), -1, most));
}
[[nodiscard]] std::string short_text(const Value* v, const std::size_t most = 120) {
    auto text = canon::string(v);
    if (text.size() > most) {
        auto end = most;
        while (end > 0 && (static_cast<unsigned char>(text[end]) & 0xC0) == 0x80) --end;
        text.resize(end);
    }
    return text;
}
[[nodiscard]] std::vector<HumpCut> cuts_from(const Value* v) {
    std::vector<HumpCut> cuts;
    if (!v || !v->is_array()) return cuts;
    for (const auto& row : v->items) {
        if (cuts.size() >= hump_list_most) break;
        if (!row.is_array() || row.items.size() < 6) continue;
        cuts.push_back({.track = short_text(&row.items[0], 16),
                        .cars = std::max(0, whole(&row.items[1], 200)),
                        .weight_t = std::max(0, whole(&row.items[2])),
                        .length = std::max(0, whole(&row.items[3])),
                        .note = short_text(&row.items[4]),
                        .last = short_text(&row.items[5], 32),
                        .mark = row.items.size() > 6 ? std::optional{short_text(&row.items[6], 40)} : std::nullopt});
    }
    return cuts;
}
[[nodiscard]] HumpPaper paper_from(const Value& v) {
    HumpPaper paper;
    if (const Value* cars = v.find("cars"); cars && cars->is_array())
        for (const auto& row : cars->items) {
            if (paper.cars.size() >= hump_cars_most) break;
            if (!row.is_array() || row.items.size() < 10) continue;
            paper.cars.push_back({.number = short_text(&row.items[0], 60),
                                  .to = short_text(&row.items[1]),
                                  .cargo = short_text(&row.items[2]),
                                  .weight_kg = std::max(0, whole(&row.items[3])),
                                  .load_kg = whole(&row.items[4]),
                                  .code = short_text(&row.items[5], 12),
                                  .consignee = short_text(&row.items[6], 12),
                                  .marks = short_text(&row.items[7], 60),
                                  .roll = row.items.size() > 10 ? std::optional{short_text(&row.items[10], 40)} : std::nullopt,
                                  .note = short_text(&row.items[8]),
                                  .oversize = canon::flag(&row.items[9])});
        }
    if (const Value* t = v.find("train"); t && t->is_object()) {
        paper.train.number = short_text(t->find("number"), 16);
        paper.train.track = short_text(t->find("track"), 16);
        if (const auto* n = t->find("arrived")) paper.train.arrived_s = whole(n, 86399);
        if (const auto* n = t->find("made")) paper.train.made_s = whole(n, 86399);
        paper.train.car_mm = std::max(0, whole(t->find("car_mm")));
    }
    return paper;
}

[[nodiscard]] std::string parsed(const std::string_view text, Value& out) {
    auto result = core::json5::parse(text);
    if (!result.ok() || !result.value->is_object()) return trf("a «%s» message does not read (%s)", "hump", result.ok() ? tr("not an object") : result.error.c_str());
    out = std::move(*result.value);
    return {};
}

} // namespace

bool is_hump_message(const std::string_view text) noexcept {
    // It begins so: hump_ask_text, hump_view_text.
    const auto at = text.find("hump");
    return at != std::string_view::npos && at < 16 && text.find("what") < at;
}

std::string hump_ask_text(const HumpAsk& ask) {
    Value v = canon::object();
    canon::put(v, "what", canon::text("hump"));
    canon::put(v, "ask", canon::text(ask_words[static_cast<std::size_t>(ask.what)]));
    if (!ask.track.empty()) canon::put(v, "track", canon::text(ask.track));
    if (ask.brake >= 0) canon::put(v, "brake", canon::number(ask.brake));
    if (ask.row != 0) canon::put(v, "row", canon::number(ask.row));
    if (ask.on) canon::put(v, "on", canon::boolean(true));
    if (ask.what == HumpAsk::What::list) {
        canon::put(v, "cuts", cuts_value(ask.cuts));
        put_paper(v, ask.paper);
    }
    return core::json5::write(v);
}

std::string hump_ask_from(const std::string_view text, HumpAsk& out) {
    Value v;
    if (auto error = parsed(text, v); !error.empty()) return error;
    const auto word = canon::string(v.find("ask"));
    const auto it = std::find(std::begin(ask_words), std::end(ask_words), word);
    if (it == std::end(ask_words)) return trf("an unknown word «%s» (%s)", word.c_str(), v.where().c_str());
    out = {};
    out.what = static_cast<HumpAsk::What>(it - std::begin(ask_words));
    out.track = short_text(v.find("track"), 16);
    if (const auto* n = v.find("brake")) out.brake = whole(n, 1000);
    out.row = std::max(0, whole(v.find("row"), 1000));
    out.on = canon::flag(v.find("on"));
    out.cuts = cuts_from(v.find("cuts"));
    out.paper = paper_from(v);
    return {};
}

std::string hump_view_text(const HumpView& h, const Infrastructure& in, const bool list) {
    Value v = canon::object();
    canon::put(v, "what", canon::text("hump"));
    canon::put(v, "station", canon::text(h.station == StationId::none ? std::string() : in.at(h.station).name));
    canon::put(v, "program", canon::boolean(h.program));
    Value queue = canon::array();
    for (const auto& t : h.queue) {
        Value row = canon::array();
        row.items = {canon::text(t.track), canon::number(t.row)};
        queue.items.push_back(std::move(row));
    }
    canon::put(v, "queue", std::move(queue));
    if (h.zero) canon::put(v, "zero", canon::boolean(true));
    if (h.replacing) canon::put(v, "replacing", canon::boolean(true));
    if (h.uncouple) canon::put(v, "uncouple", canon::boolean(true));
    if (h.automatic) canon::put(v, "automatic", canon::boolean(true));
    canon::put(v, "gone", canon::number(h.gone));
    Value cuts = canon::array();
    for (const auto& c : h.cuts) {
        Value row = canon::array();
        row.items = {canon::number(c.number), canon::text(c.track),  canon::text(c.meant),       canon::number(c.row), canon::text(c.at == SectionId::none ? std::string() : in.at(c.at).key),
                     canon::number(c.cars),   canon::number(c.speed_kmh), canon::boolean(c.standing)};
        cuts.items.push_back(std::move(row));
    }
    canon::put(v, "cuts", std::move(cuts));
    const auto numbers = [](const auto& list) {
        Value row = canon::array();
        for (const auto n : list) row.items.push_back(canon::number(n));
        return row;
    };
    canon::put(v, "brakes", numbers(h.brakes));
    if (!h.exits.empty()) canon::put(v, "exits", numbers(h.exits));
    if (!h.aims.empty()) canon::put(v, "aims", numbers(h.aims));
    if (!h.push.empty()) canon::put(v, "push", numbers(h.push));
    if (h.warning.kind != HumpView::Warning::Kind::none) {
        Value row = canon::array();
        row.items = {canon::number(static_cast<int>(h.warning.kind)), canon::number(h.warning.ahead), canon::number(h.warning.behind), canon::text(h.warning.where)};
        canon::put(v, "warning", std::move(row));
    }
    canon::put(v, "on_track", numbers(h.on_track));
    canon::put(v, "metres", numbers(h.metres));
    Value lying = canon::array();
    for (const auto& l : h.lying) {
        Value row = canon::array();
        row.items = {canon::number(l.track), canon::number(l.edge), canon::number(l.from), canon::number(l.to), canon::boolean(l.rolling)};
        lying.items.push_back(std::move(row));
    }
    canon::put(v, "lying", std::move(lying));
    canon::put(v, "air", canon::number(h.air));
    if (h.compressor) canon::put(v, "compressor", canon::boolean(true));
    if (list) {
        canon::put(v, "list", cuts_value(h.list));
        put_paper(v, h.paper);
    }
    if (!h.code.empty()) canon::put(v, "code", canon::text(h.code));
    if (h.notes != 0) {
        canon::put(v, "note", canon::text(h.note));
        canon::put(v, "notes", canon::number(h.notes));
    }
    return core::json5::write(v);
}

std::string hump_view_from(const std::string_view text, const Infrastructure& in, HumpView& out) {
    Value v;
    if (auto error = parsed(text, v); !error.empty()) return error;
    HumpView h;
    h.station = in.station(canon::string(v.find("station")));
    h.program = canon::flag(v.find("program"), true);
    if (const Value* queue = v.find("queue"); queue && queue->is_array())
        for (const auto& row : queue->items)
            if (row.is_array() && row.items.size() >= 2) h.queue.push_back({short_text(&row.items[0], 16), whole(&row.items[1], 1000)});
    h.zero = canon::flag(v.find("zero"));
    h.replacing = canon::flag(v.find("replacing"));
    h.uncouple = canon::flag(v.find("uncouple"));
    h.automatic = canon::flag(v.find("automatic"));
    h.gone = static_cast<std::uint32_t>(canon::integer(v.find("gone")));
    if (const Value* cuts = v.find("cuts"); cuts && cuts->is_array())
        for (const auto& row : cuts->items) {
            if (!row.is_array() || row.items.size() < 8) continue;
            h.cuts.push_back({.number = static_cast<std::uint32_t>(canon::integer(&row.items[0])),
                              .track = short_text(&row.items[1], 16),
                              .meant = short_text(&row.items[2], 16),
                              .row = whole(&row.items[3], 1000),
                              .at = in.section(canon::string(&row.items[4])),
                              .cars = whole(&row.items[5], 1000),
                              .speed_kmh = whole(&row.items[6], 1000),
                              .standing = canon::flag(&row.items[7])});
        }
    const auto numbers = [&](const char* key, auto& list) {
        if (const Value* row = v.find(key); row && row->is_array())
            for (const auto& n : row->items) list.push_back(static_cast<typename std::decay_t<decltype(list)>::value_type>(std::clamp<std::int64_t>(canon::integer(&n), 0, 100000)));
    };
    numbers("brakes", h.brakes);
    numbers("exits", h.exits);
    numbers("aims", h.aims);
    numbers("push", h.push);
    if (const Value* row = v.find("warning"); row && row->is_array() && row->items.size() >= 4)
        h.warning = {.kind = static_cast<HumpView::Warning::Kind>(std::clamp(whole(&row->items[0], 4), 0, 4)),
                     .ahead = static_cast<std::uint32_t>(std::max(0, whole(&row->items[1], 1'000'000))),
                     .behind = static_cast<std::uint32_t>(std::max(0, whole(&row->items[2], 1'000'000))),
                     .where = short_text(&row->items[3], 64)};
    numbers("on_track", h.on_track);
    numbers("metres", h.metres);
    if (const Value* lying = v.find("lying"); lying && lying->is_array())
        for (const auto& row : lying->items) {
            if (!row.is_array() || row.items.size() < 5) continue;
            h.lying.push_back({.track = static_cast<std::uint16_t>(std::clamp(whole(&row.items[0], 65535), 0, 65535)),
                               .edge = static_cast<std::uint16_t>(std::clamp(whole(&row.items[1], 65535), 0, 65535)),
                               .from = std::max(0, whole(&row.items[2], 100000)),
                               .to = std::max(0, whole(&row.items[3], 100000)),
                               .rolling = canon::flag(&row.items[4])});
        }
    h.air = whole(v.find("air"));
    h.compressor = canon::flag(v.find("compressor"));
    if (const Value* list = v.find("list")) {
        h.list = cuts_from(list);
        h.paper = paper_from(v);
    } else {
        h.list = std::move(out.list);
        h.paper = std::move(out.paper);
    }
    h.code = short_text(v.find("code"), 12);
    h.note = canon::string(v.find("note"));
    h.notes = static_cast<std::uint32_t>(canon::integer(v.find("notes")));
    out = std::move(h);
    return {};
}

HumpControl::HumpControl(const Infrastructure& in, const std::size_t hump) : in_(in), index_(hump), braking_(std::make_unique<Braking>()) {
    const auto& h = this->hump();
    view_.station = h.station;
    for (const auto sw : h.tree)
        if (const auto sec = in_.at(sw).section; !has(tree_, sec)) tree_.push_back(sec);
    if (!has(tree_, h.gate)) tree_.push_back(h.gate);
    brakes_.resize(h.brakes.size());
    view_.brakes.assign(h.brakes.size(), 0);
    view_.on_track.assign(h.tracks.size(), 0);
    view_.metres.assign(h.tracks.size(), 0);
    air_ = h.air.full;
    view_.air = h.air.full / 10;
    if (std::any_of(h.push.begin(), h.push.end(), [](const std::int32_t speed) { return speed > 0; })) view_.push.assign(h.push.begin(), h.push.end());
}

const Hump::Track* HumpControl::track(const std::string_view number) const {
    const auto& tracks = hump().tracks;
    const auto it = std::find_if(tracks.begin(), tracks.end(), [&](const Hump::Track& t) { return t.number == number; });
    return it != tracks.end() ? &*it : nullptr;
}

bool HumpControl::on_tree(const SectionId section) const { return has(tree_, section); }

void HumpControl::say(const bool alarm, std::string text) {
    notes_.push_back({alarm, text});
    tell(std::move(text));
}

void HumpControl::tell(std::string text) {
    view_.note = std::move(text);
    ++view_.notes;
}

// The list's next rows go into the program as it empties.
void HumpControl::feed() {
    if (!feeding_ || !view_.program) return;
    while (view_.queue.size() < hump_program_most && fed_ < view_.list.size()) {
        const auto row = fed_++;
        if (track(view_.list[row].track)) view_.queue.push_back({view_.list[row].track, static_cast<std::int32_t>(row)});
        else tell(trf("Cut %d of the list has no track of this hump: it is left out", static_cast<int>(row) + 1));
    }
    if (fed_ >= view_.list.size()) feeding_ = false;
}

void HumpControl::ask(const HumpAsk& a, const Tick now) {
    using W = HumpAsk::What;
    // The far retarders have no button.
    if ((a.what == W::brake || a.what == W::latch || a.what == W::lower) && a.brake >= 0 && static_cast<std::size_t>(a.brake) < brakes_.size() && hump().brakes[static_cast<std::size_t>(a.brake)].rest) return;
    const auto known = [&] {
        if (track(a.track)) return true;
        tell(trf("There is no track %s on this hump", a.track.empty() ? "?" : a.track.c_str()));
        return false;
    };
    switch (a.what) {
    case W::watch: break;
    case W::mode:
        if (!a.on && view_.queue.size() > 1) {
            tell(tr("One cut at a time: empty the program first"));
            break;
        }
        view_.program = a.on;
        break;
    case W::add:
        if (!known()) break;
        if (view_.queue.size() >= (view_.program ? hump_program_most : 1)) {
            tell(view_.program ? trf("The program is full: %d cuts", static_cast<int>(hump_program_most)) : std::string(tr("One cut at a time (М): it has its track already")));
            break;
        }
        view_.queue.push_back({a.track, -1});
        feeding_ = false;
        break;
    case W::clear:
        view_.queue.clear();
        feeding_ = false;
        front_tries_.clear();
        break;
    case W::replace_down:
        view_.replacing = true;
        insert_ = now < zero_until_;
        replace_at_ = shifts_;
        break;
    case W::replace_up: {
        if (!view_.replacing) break;
        view_.replacing = false;
        if (insert_) {
            if (a.track.empty() || !known()) break;
            if (view_.queue.size() >= (view_.program ? hump_program_most : 1)) {
                tell(trf("The program is full: %d cuts", static_cast<int>(hump_program_most)));
                break;
            }
            view_.queue.insert(view_.queue.begin(), {a.track, -1});
            front_tries_.clear();
            break;
        }
        // The cut it was about has gone meanwhile: the one that stands first now was not to be touched.
        if (shifts_ != replace_at_) {
            tell(tr("The cut has gone already: nothing is replaced"));
            break;
        }
        if (view_.queue.empty()) {
            tell(tr("There is no cut in the program to replace"));
            break;
        }
        if (a.track.empty()) {
            view_.queue.erase(view_.queue.begin());
            feed();
        } else if (known()) {
            auto& task = view_.queue.front();
            task.track = a.track;
            if (task.row >= 0 && static_cast<std::size_t>(task.row) < view_.list.size()) view_.list[static_cast<std::size_t>(task.row)].track = a.track;
        }
        front_tries_.clear();
        break;
    }
    case W::brake:
        if (a.brake < 0 || static_cast<std::size_t>(a.brake) >= brakes_.size()) break;
        // One worked by presses stays where a press has put it; the button's repeats are not presses.
        if (!hump().brakes[static_cast<std::size_t>(a.brake)].held) {
            auto& b = brakes_[static_cast<std::size_t>(a.brake)];
            if (a.on && !b.held) b.latched = !b.latched;
            b.held = a.on;
            break;
        }
        brakes_[static_cast<std::size_t>(a.brake)].held = a.on;
        brakes_[static_cast<std::size_t>(a.brake)].beat = now;
        if (a.on) brakes_[static_cast<std::size_t>(a.brake)].lowered = false;
        break;
    case W::latch:
        if (a.brake < 0 || static_cast<std::size_t>(a.brake) >= brakes_.size()) break;
        brakes_[static_cast<std::size_t>(a.brake)].latched = a.on;
        if (a.on) brakes_[static_cast<std::size_t>(a.brake)].lowered = false;
        break;
    case W::automatic: {
        if (view_.automatic == a.on) break;
        view_.automatic = a.on;
        notes_.push_back({false, a.on ? std::string(tr("The retarders of the hump: automatic braking")) : std::string(tr("The retarders of the hump: braking by hand"))});
        for (std::size_t i = 0; i < brakes_.size(); ++i)
            if (!hump().brakes[i].rest) brakes_[i].works = brakes_[i].lowered = false;
        over_.clear();
        braking_->next_plan = 0;
        view_.exits.clear();
        view_.aims.clear();
        if (!a.on) break;
        const auto& brakes = hump().brakes; // by position
        view_.exits.assign(brakes.size(), 0);
        for (std::size_t i = brakes.size(); i-- > 0;) {
            const auto after = [&](const std::size_t k) {
                return brakes[k].position > brakes[i].position && !brakes[k].rest && std::any_of(brakes[i].tracks.begin(), brakes[i].tracks.end(), [&](const std::uint16_t t) { return has(brakes[k].tracks, t); });
            };
            view_.exits[i] = brakes[i].rest ? hump_exit_rest : brakes[i].exit;
            for (std::size_t k = i + 1; k < brakes.size() && view_.exits[i] == 0; ++k)
                if (after(k)) view_.exits[i] = hump_exit_by_next;
            if (view_.exits[i] == 0) view_.exits[i] = hump_exit_by_join;
        }
        break;
    }
    case W::lower: {
        if (!view_.automatic || a.brake < 0 || static_cast<std::size_t>(a.brake) >= brakes_.size()) break;
        auto& b = brakes_[static_cast<std::size_t>(a.brake)];
        b.lowered = a.on;
        // The one ahead of those over it.
        const auto o = std::find_if(over_.begin(), over_.end(), [&](const Over& one) { return one.brake == static_cast<std::size_t>(a.brake); });
        b.lowered_for = a.on && o != over_.end() ? o->lead : 0;
        break;
    }
    case W::list:
        view_.list = a.cuts;
        view_.paper = a.paper;
        fed_ = std::min(fed_, view_.list.size());
        break;
    case W::program:
        if (view_.list.empty()) {
            tell(tr("The sorting list is empty"));
            break;
        }
        view_.program = true;
        view_.queue.clear();
        fed_ = std::min(static_cast<std::size_t>(a.row), view_.list.size());
        feeding_ = true;
        front_tries_.clear();
        feed();
        break;
    case W::uncouple: view_.uncouple = a.on; break;
    }
}

void HumpControl::vacate() {
    for (auto& b : brakes_) b.latched = b.held = b.lowered = false; // the automation goes on
    view_.replacing = false;
    view_.uncouple = false;
}

std::int32_t HumpControl::force(const std::size_t brake) const {
    if (brake >= brakes_.size() || !brakes_[brake].raised) return 0;
    const auto& b = brakes_[brake];
    const bool hand = b.latched || (hump().brakes[brake].held && b.held);
    return static_cast<std::int32_t>(std::lround(hump().brakes[brake].force * air_share() * (hand ? 1.0 : b.grade)));
}

// The usual pressure and above gives all of the force, less gives so much less.
double HumpControl::air_share() const { return std::clamp(air_ / std::max(1.0, static_cast<double>(hump().air.starts)), 0.0, 1.0); }

const Hump::Track* HumpControl::goes_to(const HumpCars::Body& body) const {
    for (const auto& t : hump().tracks)
        if (has(body.sections, t.section)) return &t;
    if (const auto c = std::find_if(cuts_.begin(), cuts_.end(), [&](const Cut& cut) { return cut.lead == body.lead; }); c != cuts_.end()) return track(c->track);
    if (const auto c = std::find(coming_.begin(), coming_.end(), body.lead); c != coming_.end())
        if (const auto n = static_cast<std::size_t>(c - coming_.begin()); n < view_.queue.size()) return track(view_.queue[n].track);
    return nullptr;
}

bool HumpControl::comes_to(const State& state, const HumpCars::Body& body, const std::size_t brake) const {
    const auto& h = hump();
    const auto& b = h.brakes[brake];
    if (const auto* goes = goes_to(body)) return has(b.tracks, static_cast<std::uint16_t>(goes - h.tracks.data()));
    // With no task: whether the switches lead it to this one of the position's retarders before it. Those that all of
    // these are past alike are behind it or decide nothing.
    std::vector<std::uint16_t> among;
    for (const auto& r : body.reaches)
        if (r.brake < h.brakes.size() && h.brakes[r.brake].position == b.position) among.insert(among.end(), h.brakes[r.brake].tracks.begin(), h.brakes[r.brake].tracks.end());
    const auto shared = [&](const SwitchSetting& w) { return std::all_of(among.begin(), among.end(), [&](const std::uint16_t t) { return has(h.tracks[t].way, w); }); };
    return std::any_of(b.tracks.begin(), b.tracks.end(), [&](const std::uint16_t t) {
        return std::all_of(h.tracks[t].way.begin(), h.tracks[t].way.end(), [&](const SwitchSetting& w) { return shared(w) || state.switches[ix(w.sw)].position == (w.minus ? Position::minus : Position::plus); });
    });
}

// Where the cuts are, the new ones, those that have come to their tracks.
void HumpControl::follow(const State& state, const HumpCars& cars) {
    const auto& h = hump();
    const bool lit = std::any_of(h.approaches.begin(), h.approaches.end(), [&](const Hump::Approach& a) {
        const auto aspect = state.signals[ix(a.signal)].hump;
        return aspect != Aspect::red && aspect != Aspect::white;
    });
    const auto body_of = [&](const std::uint64_t lead) {
        const auto it = std::find_if(cars.bodies.begin(), cars.bodies.end(), [&](const HumpCars::Body& b) { return b.lead == lead; });
        return it != cars.bodies.end() ? &*it : nullptr;
    };
    const auto name = [](const Cut& c) { return c.track.empty() ? std::string(tr("(no track)")) : c.track; };
    for (std::size_t i = 0; i < cuts_.size();) {
        auto& c = cuts_[i];
        const auto* body = body_of(c.lead);
        const auto drop = [&] { cuts_.erase(cuts_.begin() + static_cast<std::ptrdiff_t>(i)); };
        if (!body) {
            // Its first car is behind another one now: it has run up to standing cars and coupled to them.
            if (!c.arrived && c.passed < (track(c.track) ? track(c.track)->way.size() : 0))
                say(true, trf("The cut to track %s has run into the cars before it on the hump", name(c).c_str()));
            drop();
            continue;
        }
        const auto on = [&](const SectionId sec) { return has(body->sections, sec); };
        if (!c.arrived) {
            const Hump::Track* there = nullptr;
            for (const auto& t : h.tracks)
                if (on(t.section)) there = &t;
            if (there) {
                c.arrived = true;
                if (const auto& meant = c.meant.empty() ? c.track : c.meant; !meant.empty() && meant != there->number)
                    say(true, trf("The cut to track %s has gone to track %s", meant.c_str(), there->number.c_str()));
                c.track = there->number;
                c.passed = there->way.size();
            }
        }
        const bool on_hump = std::any_of(body->sections.begin(), body->sections.end(), [&](const SectionId sec) { return on_tree(sec); });
        if (!on_hump) {
            if (!c.arrived && c.passed == 0) {
                // Drawn back to the approach track: its task is the next one again.
                if (!c.track.empty() && view_.queue.size() < hump_program_most) view_.queue.insert(view_.queue.begin(), {c.meant.empty() ? c.track : c.meant, c.row});
                if (view_.gone > 0) --view_.gone;
            }
            drop();
            continue;
        }
        // The switches its first car has come onto.
        while (!c.arrived) {
            const auto* to = track(c.track);
            if (!to || c.passed >= to->way.size()) break;
            const auto& w = to->way[c.passed];
            if (!on(in_.at(w.sw).section)) break;
            const auto& s = state.switches[ix(w.sw)];
            if (s.position == Position::moving || s.position == Position::lost) break; // how it lies is seen in a moment
            if (s.position == (w.minus ? Position::minus : Position::plus)) {
                ++c.passed;
                continue;
            }
            // It lies the other way: the cut follows the last one that has gone so, or goes as the switches lie.
            const auto meant = c.meant.empty() ? c.track : c.meant;
            const Cut* ahead = nullptr;
            std::size_t place = 0;
            for (std::size_t k = 0; k < i; ++k) {
                const auto* other = track(cuts_[k].track);
                if (!other) continue;
                for (std::size_t n = 0; n < other->way.size(); ++n)
                    if (other->way[n].sw == w.sw && other->way[n].minus != w.minus && cuts_[k].passed > n) {
                        ahead = &cuts_[k];
                        place = n;
                    }
            }
            c.stray = true;
            c.meant = meant;
            if (ahead) {
                say(true, trf("The cut to track %s has caught up with the one to track %s at switch %s and follows it", meant.c_str(), name(*ahead).c_str(), in_.at(w.sw).number.c_str()));
                c.track = ahead->track;
                c.passed = place + 1;
            } else {
                say(true, trf("The cut to track %s has gone the wrong way at switch %s", meant.c_str(), in_.at(w.sw).number.c_str()));
                c.track.clear();
                c.passed = 0;
            }
        }
        // A cut that stands on the switches: the next one runs into it. One still coupled to a locomotive may stand there.
        c.stands = body->standing && !body->engine ? c.stands + 1 : 0;
        if (c.stands == 0) c.alarmed = false;
        if (c.stands >= stood_ticks && !c.alarmed) {
            c.alarmed = true;
            say(true, trf("A cut stands on the hump: %s", in_.at(body->sections.front()).name.c_str()));
        }
        ++i;
    }
    std::erase_if(coming_, [&](const std::uint64_t lead) {
        const auto* body = body_of(lead);
        return !body || body->engine;
    });
    for (const auto& a : h.approaches) {
        const auto aspect = state.signals[ix(a.signal)].hump;
        if (aspect == Aspect::red || aspect == Aspect::white) continue;
        for (const auto& body : cars.bodies) {
            if (body.engine || body.standing || std::find(coming_.begin(), coming_.end(), body.lead) != coming_.end()) continue;
            if ((a.section != SectionId::none && has(body.sections, a.section)) || std::any_of(a.sections.begin(), a.sections.end(), [&](const SectionId s) { return has(body.sections, s); }))
                if (std::none_of(cuts_.begin(), cuts_.end(), [&](const Cut& c) { return c.lead == body.lead; })) coming_.push_back(body.lead);
        }
    }
    if (lit || !coming_.empty())
        for (const auto& body : cars.bodies) {
            if (body.engine && body.cars == 0) continue; // a locomotive alone is no cut
            const auto came = std::find(coming_.begin(), coming_.end(), body.lead);
            if (!lit && came == coming_.end()) continue;
            if (!has(body.sections, h.gate) || std::any_of(cuts_.begin(), cuts_.end(), [&](const Cut& c) { return c.lead == body.lead; })) continue;
            if (came != coming_.end()) coming_.erase(came);
            Cut c;
            c.lead = body.lead;
            c.number = ++view_.gone;
            if (!view_.queue.empty()) {
                c.track = view_.queue.front().track;
                c.row = view_.queue.front().row;
                view_.queue.erase(view_.queue.begin());
                feed();
                if (view_.queue.empty() && view_.program) tell(tr("The program is empty: the next cut has no track"));
            } else {
                say(true, tr("A cut has gone with no track in the program: it goes as the switches lie"));
            }
            ++shifts_;
            zero_until_ = state.tick + zero_ticks;
            front_tries_.clear();
            cuts_.push_back(std::move(c));
        }
    view_.cuts.clear();
    for (const auto& c : cuts_) {
        const auto* body = body_of(c.lead);
        if (!body) continue;
        view_.cuts.push_back({.number = c.number, .track = c.track, .meant = c.meant != c.track ? c.meant : std::string(), .row = c.row, .at = body->sections.front(), .cars = body->cars,
                              .speed_kmh = body->speed_kmh, .standing = c.stands >= stood_ticks});
    }
}

// Each switch before the cut that comes to it first: the whole way of a cut at once, as far as no cut before it still
// has to pass a switch of it.
void HumpControl::switches(const State& state, const bool lit, Step& out) {
    std::vector<SwitchId> claimed;
    const auto claim = [&](const Hump::Track& to, const std::size_t from, Tries& tries) {
        for (std::size_t k = from; k < to.way.size(); ++k) {
            const auto& w = to.way[k];
            const auto sec = in_.at(w.sw).section;
            if (has(claimed, w.sw)) continue;
            claimed.push_back(w.sw);
            const auto& s = state.switches[ix(w.sw)];
            if (s.minus == w.minus || s.position == Position::moving || s.position == Position::lost || s.blocked || s.local) continue;
            const auto& at = state.sections[ix(sec)];
            if (at.occupancy != Occupancy::free || at.locked_by != RouteInstanceId::none || s.locked_by != RouteInstanceId::none || flank_holder(in_, state, w.sw)) continue;
            auto tried = std::find_if(tries.begin(), tries.end(), [&](const auto& t) { return t.first == w.sw; });
            if (tried == tries.end()) tried = tries.insert(tries.end(), {w.sw, std::uint8_t{0}});
            if (tried->second >= most_tries) continue;
            ++tried->second;
            out.commands.push_back(ThrowSwitch{w.sw, w.minus, false});
        }
    };
    bool before_head = false;
    for (auto& c : cuts_) {
        if (c.arrived) continue;
        if (c.passed == 0) before_head = true;
        if (const auto* to = track(c.track)) claim(*to, c.passed, c.tries);
    }
    if ((lit || !coming_.empty()) && !before_head && !view_.queue.empty())
        if (const auto* to = track(view_.queue.front().track)) claim(*to, 0, front_tries_);
}

void HumpControl::brakes(const State& state, const HumpCars& cars, Step& out) {
    const auto& h = hump();
    automation(state, cars);
    for (std::size_t i = 0; i < brakes_.size(); ++i) {
        auto& b = brakes_[i];
        if (h.brakes[i].held && b.held && state.tick > b.beat + beat_ticks) b.held = false;
        const bool raised = b.latched || (h.brakes[i].held && b.held) || b.works;
        if (raised && !b.raised) air_ = std::max(0.0, air_ - static_cast<double>(h.air.lift) * static_cast<double>(h.brakes[i].retarders.size()));
        b.raised = raised;
        view_.brakes[i] = static_cast<std::uint8_t>((view_.brakes[i] & HumpView::under) | (raised ? HumpView::raised : 0) | (b.latched ? HumpView::stays : 0) | (b.works ? HumpView::works : 0) |
                                                    (b.lowered ? HumpView::lowered : 0));
    }
    if (air_ <= h.air.starts) view_.compressor = true;
    if (view_.compressor) air_ += static_cast<double>(h.air.refill) / 10.0;
    if (air_ >= h.air.full) {
        air_ = h.air.full;
        view_.compressor = false;
    }
    view_.air = static_cast<std::int32_t>(std::floor(air_ / 10.0));
    if (air_ < h.air.closes)
        for (const auto& a : h.approaches) {
            const auto aspect = state.signals[ix(a.signal)].hump;
            if (aspect == Aspect::red || aspect == Aspect::white) continue;
            out.commands.push_back(LightHump{a.signal, Aspect::red});
            say(true, trf("Hump signal %s closes: the retarders' air is %d.%02d kg/cm²", in_.at(a.signal).name.c_str(), view_.air / 100, view_.air % 100));
        }
}

// Which retarders a cut is over, and which the nearest one comes to on each position. The cars a locomotive still
// pushes are no cut yet.
void HumpControl::aim(const State& state, const HumpCars& cars) {
    const auto& h = hump();
    std::vector<std::uint8_t> bits(h.brakes.size(), 0);
    struct Nearest {
        std::int32_t to = 0;
        std::size_t brake = 0;
    };
    std::map<std::uint8_t, Nearest> nearest; // by position
    for (const auto& body : cars.bodies) {
        if (body.engine || body.cars == 0) continue;
        const bool on_yard = body.sections.size() == 1 && std::any_of(h.tracks.begin(), h.tracks.end(), [&](const Hump::Track& t) { return t.section == body.sections.front(); });
        for (const auto& r : body.reaches) {
            if (r.brake >= h.brakes.size() || r.left <= 0) continue;
            if (r.to <= 0) {
                // Cars that have come to their place on a track are no cut any more; one just stopped by the retarder is.
                constexpr auto holds = HumpView::under | HumpView::raised;
                if (!on_yard || !body.standing || (view_.brakes[r.brake] & holds) == holds) bits[r.brake] |= HumpView::under;
                continue;
            }
            if (body.standing || !comes_to(state, body, r.brake)) continue;
            const auto [it, first] = nearest.try_emplace(h.brakes[r.brake].position, Nearest{r.to, r.brake});
            if (!first && r.to < it->second.to) it->second = {r.to, r.brake};
        }
    }
    for (const auto& [position, n] : nearest) bits[n.brake] |= HumpView::next;
    for (std::size_t i = 0; i < bits.size(); ++i) view_.brakes[i] = static_cast<std::uint8_t>((view_.brakes[i] & ~(HumpView::under | HumpView::next)) | bits[i]);
}

std::vector<std::size_t> hump_aim(const Hump& hump, const HumpView& view, const std::uint8_t position) {
    std::vector<std::size_t> under, next;
    for (std::size_t i = 0; i < std::min(hump.brakes.size(), view.brakes.size()); ++i) {
        if (hump.brakes[i].position != position) continue;
        if ((view.brakes[i] & HumpView::under) != 0) under.push_back(i);
        if ((view.brakes[i] & HumpView::next) != 0) next.push_back(i);
    }
    return under.empty() ? next : under;
}

HumpControl::Step HumpControl::step(const State& state, const HumpCars& cars) {
    Step out;
    follow(state, cars);
    const auto& h = hump();
    const Hump::Approach* open = nullptr;
    for (const auto& a : h.approaches)
        if (const auto aspect = state.signals[ix(a.signal)].hump; aspect != Aspect::red && aspect != Aspect::white) open = &a;
    switches(state, open != nullptr, out);
    brakes(state, cars, out);
    aim(state, cars);
    view_.zero = state.tick < zero_until_;
    if (cars.on_track.size() == view_.on_track.size()) view_.on_track = cars.on_track;
    if (cars.metres.size() == view_.metres.size()) view_.metres = cars.metres;
    view_.lying = cars.lying;
    // The coupling after the cut, by its row of the list.
    if (view_.uncouple && open)
        for (const auto& body : cars.bodies) {
            // What the locomotive pushes: a cut whose first cars are on the hump already, or the next one.
            if (!body.engine || body.standing) continue;
            const auto c = std::find_if(cuts_.begin(), cuts_.end(), [&](const Cut& cut) { return cut.lead == body.lead; });
            const bool before = open->section != SectionId::none && has(body.sections, open->section);
            const auto row = c != cuts_.end() ? c->row : before && coming_.size() < view_.queue.size() ? view_.queue[coming_.size()].row : -1;
            if (row < 0 || static_cast<std::size_t>(row) >= view_.list.size()) continue;
            if (const auto count = view_.list[static_cast<std::size_t>(row)].cars; count > 0 && count <= body.cars) out.uncouple = Step::Uncouple{body.lead, count};
        }
    out.notes = std::exchange(notes_, {});
    return out;
}

} // namespace openrts::signalling
