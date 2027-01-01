// The route's own signals beside the interlocking's (include/openrts/server/signalling_compare.hpp).

#include <openrts/server/signalling_compare.hpp>

#include <openrts/core/core.hpp>
#include <openrts/core/json5.hpp>
#include <openrts/core/virtual_path.hpp>
#include <openrts/formats/signal_config.hpp>
#include <openrts/signalling/canonical.hpp>
#include <openrts/signalling/reasons.hpp>
#include <openrts/signalling/route_infrastructure.hpp>
#include <openrts/signalling/world.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <ctime>
#include <deque>
#include <fstream>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

namespace openrts::server {

namespace sg = signalling;
namespace canon = signalling::canon;
using core::json5::Value;
using ui::tr;
using ui::trf;

namespace {

constexpr double tick_s = 0.1; // the World's tick, of game time

[[nodiscard]] double ms_since(const std::chrono::steady_clock::time_point from) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count();
}

// A border without a mast's lamps (АЛСО) speaks to a cab by its code alone: КЖ, Ж, З. The code as a
// lamp of its colour, from the scripts' aspect and from the interlocking's.
[[nodiscard]] MastLights code_of(const formats::SignalAspect aspect) {
    using A = formats::SignalAspect;
    switch (aspect) {
    case A::approach_1:
    case A::approach_2: return {.yellow = 1};
    case A::approach_3:
    case A::clear_1:
    case A::clear_2: return {.green = 1};
    default: return {.red = 1};
    }
}
[[nodiscard]] MastLights code_of(const sg::Aspect aspect) {
    using A = sg::Aspect;
    switch (aspect) {
    case A::off: return {};
    case A::yellow:
    case A::yellow_white:
    case A::two_yellow:
    case A::two_yellow_white:
    case A::two_yellow_flashing:
    case A::two_yellow_flashing_white:
    case A::three_yellow: return {.yellow = 1};
    case A::yellow_flashing:
    case A::green:
    case A::green_white: return {.green = 1};
    default: return {.red = 1};
    }
}

// What a picture lets past.
enum class Permit : std::uint8_t { closed, shunting, invitation, train };
[[nodiscard]] Permit permit_of(const MastLights& l) {
    if (l.yellow + l.yellow_flashing + l.green + l.green_flashing + l.stripe > 0) return Permit::train;
    if (l.white_flashing > 0) return Permit::invitation;
    return l.white > 0 ? Permit::shunting : Permit::closed;
}
[[nodiscard]] int yellows(const MastLights& l) { return l.yellow + l.yellow_flashing; }
// What it says of the next signal: closed, open at a reduced speed, open.
[[nodiscard]] int next_word(const MastLights& l) {
    if (l.yellow_flashing > 0) return 1;
    if (l.green_flashing > 0) return 2;
    return l.green > 0 ? 3 : 0;
}

[[nodiscard]] const char* key_of(const sg::SignalKind kind) {
    switch (kind) {
    case sg::SignalKind::entry: return "entry";
    case sg::SignalKind::exit: return "exit";
    case sg::SignalKind::route: return "route";
    case sg::SignalKind::shunt: return "shunt";
    case sg::SignalKind::block: return "block";
    }
    return "?";
}
[[nodiscard]] const char* words_of(const sg::SignalKind kind) {
    switch (kind) {
    case sg::SignalKind::entry: return tr("entry signals");
    case sg::SignalKind::exit: return tr("exit signals");
    case sg::SignalKind::route: return tr("route signals");
    case sg::SignalKind::shunt: return tr("shunting signals");
    case sg::SignalKind::block: return tr("block signals");
    }
    return "?";
}
[[nodiscard]] const char* words_of(const Difference d) {
    switch (d) {
    case Difference::none: return tr("the same");
    case Difference::lamps: return tr("other lamps");
    case Difference::next: return tr("another word of the next signal");
    case Difference::speed: return tr("another speed");
    case Difference::permission: return tr("one is open, the other closed");
    }
    return "?";
}
[[nodiscard]] const char* words_of(const Cause c) {
    switch (c) {
    case Cause::hand: return tr("the dispatcher's own pick in the game");
    case Cause::off_stretch: return tr("openRTS has the block signal on no stretch");
    case Cause::automatic: return tr("the route leaves the signal automatic");
    case Cause::direction: return tr("the stretch runs the other way");
    case Cause::unit: return tr("the game's signal has not followed");
    case Cause::way: return tr("the switches lead another way for the game");
    case Cause::occupancy: return tr("one sees a train, the other does not");
    case Cause::no_lamp: return tr("the mast has no such lamps");
    case Cause::lamp_unknown: return tr("openRTS does not know a lamp of the mast");
    case Cause::no_next: return tr("openRTS knows no next signal");
    case Cause::next_other: return tr("each has its own next signal");
    case Cause::next: return tr("from the next signal");
    case Cause::rule: return tr("the same seen, another picture");
    }
    return "?";
}
[[nodiscard]] const char* key_of(const sg::Aspect a) {
    using A = sg::Aspect;
    switch (a) {
    case A::red: return "red";
    case A::yellow: return "yellow";
    case A::two_yellow: return "two_yellow";
    case A::two_yellow_flashing: return "two_yellow_flashing";
    case A::green: return "green";
    case A::white: return "white";
    case A::blue: return "blue";
    case A::invitation: return "invitation";
    case A::off: return "off";
    case A::yellow_flashing: return "yellow_flashing";
    case A::yellow_white: return "yellow_white";
    case A::green_white: return "green_white";
    case A::two_yellow_white: return "two_yellow_white";
    case A::two_yellow_flashing_white: return "two_yellow_flashing_white";
    case A::three_yellow: return "three_yellow";
    }
    return "?";
}
[[nodiscard]] const char* key_of(const sg::Occupancy o) {
    return o == sg::Occupancy::free ? "free" : o == sg::Occupancy::occupied ? "occupied" : "unknown";
}
[[nodiscard]] const char* key_of(const sg::Phase p) {
    switch (p) {
    case sg::Phase::requested: return "requested";
    case sg::Phase::waiting: return "waiting";
    case sg::Phase::locked_preliminary: return "locked_preliminary";
    case sg::Phase::locked_full: return "locked_full";
    case sg::Phase::throwing: return "throwing";
    case sg::Phase::open: return "open";
    case sg::Phase::closed_by_train: return "closed_by_train";
    case sg::Phase::releasing: return "releasing";
    case sg::Phase::cancelling: return "cancelling";
    case sg::Phase::ended: return "ended";
    case sg::Phase::refused: return "refused";
    case sg::Phase::beyond: return "beyond";
    }
    return "?";
}
[[nodiscard]] const char* key_of(const simulation::UnitMode m) {
    return m == simulation::UnitMode::manual ? "manual" : m == simulation::UnitMode::open ? "open" : "automatic";
}

// The files are written beside the server's step: a disk that thinks (a virus scanner at a new file)
// holds up nobody's train.
class Writer {
public:
    Writer() : thread_([this] { run(); }) {}
    ~Writer() { close(); }
    Writer(const Writer&) = delete;
    Writer& operator=(const Writer&) = delete;
    void write(std::filesystem::path file, std::string text, const bool on) {
        {
            const std::scoped_lock lock(mutex_);
            jobs_.push_back({std::move(file), std::move(text), on});
        }
        wake_.notify_one();
    }
    // Everything given is on the disk after it.
    void close() {
        if (!thread_.joinable()) return;
        {
            const std::scoped_lock lock(mutex_);
            stop_ = true;
        }
        wake_.notify_one();
        thread_.join();
    }
    [[nodiscard]] bool failed() const { return failed_; }

private:
    struct Job {
        std::filesystem::path file;
        std::string text;
        bool on = false; // at the file's end
    };
    void run() {
        std::unique_lock lock(mutex_);
        for (;;) {
            wake_.wait(lock, [this] { return stop_ || !jobs_.empty(); });
            if (jobs_.empty()) return;
            auto jobs = std::exchange(jobs_, {});
            lock.unlock();
            for (std::size_t i = 0; i < jobs.size() && !failed_; ++i) {
                std::error_code ec;
                std::filesystem::create_directories(jobs[i].file.parent_path(), ec);
                std::ofstream out(jobs[i].file, jobs[i].on ? std::ios::binary | std::ios::app : std::ios::binary);
                out << jobs[i].text;
                while (jobs[i].on && i + 1 < jobs.size() && jobs[i + 1].on && jobs[i + 1].file == jobs[i].file) out << jobs[++i].text;
                out.flush();
                if (!out) failed_ = true;
            }
            lock.lock();
        }
    }
    std::mutex mutex_;
    std::condition_variable wake_;
    std::deque<Job> jobs_;
    bool stop_ = false;
    std::atomic<bool> failed_{false};
    std::thread thread_; // the last: it uses the others
};

[[nodiscard]] std::string file_time() {
    const std::time_t at = std::time(nullptr);
    std::tm local{};
#ifdef _WIN32
    localtime_s(&local, &at);
#else
    localtime_r(&at, &local);
#endif
    char name[32];
    std::strftime(name, sizeof name, "%Y%m%d-%H%M%S", &local);
    return name;
}

} // namespace

MastLights lights_of(const sg::Aspect aspect) {
    using A = sg::Aspect;
    switch (aspect) {
    case A::red: return {.red = 1};
    case A::yellow: return {.yellow = 1};
    case A::two_yellow: return {.yellow = 2};
    case A::two_yellow_flashing: return {.yellow = 1, .yellow_flashing = 1};
    case A::green: return {.green = 1};
    case A::white: return {.white = 1};
    case A::blue: return {.blue = 1};
    case A::invitation: return {.red = 1, .white_flashing = 1};
    case A::off: return {};
    case A::yellow_flashing: return {.yellow_flashing = 1};
    case A::yellow_white: return {.yellow = 1, .white = 1};
    case A::green_white: return {.green = 1, .white = 1};
    case A::two_yellow_white: return {.yellow = 2, .white = 1};
    case A::two_yellow_flashing_white: return {.yellow = 1, .white = 1, .yellow_flashing = 1};
    case A::three_yellow: return {.yellow = 3};
    }
    return {};
}

MastLights lights_of(const std::span<const simulation::LitLight> lit) {
    MastLights l;
    for (const auto& one : lit) {
        switch (one.colour) {
        case simulation::LightColour::red: ++l.red; break;
        case simulation::LightColour::yellow: ++(one.flashing ? l.yellow_flashing : l.yellow); break;
        case simulation::LightColour::green: ++(one.stripe ? l.stripe : one.flashing ? l.green_flashing : l.green); break;
        case simulation::LightColour::white: ++(one.flashing ? l.white_flashing : l.white); break;
        case simulation::LightColour::blue: ++l.blue; break;
        case simulation::LightColour::other: ++l.other; break;
        }
    }
    return l;
}

MastLights joined(const MastLights& a, const MastLights& b) {
    MastLights l;
    l.red = (std::max)(a.red, b.red);
    l.yellow = (std::max)(a.yellow, b.yellow);
    l.green = (std::max)(a.green, b.green);
    l.white = (std::max)(a.white, b.white);
    l.blue = (std::max)(a.blue, b.blue);
    l.stripe = (std::max)(a.stripe, b.stripe);
    l.yellow_flashing = (std::max)(a.yellow_flashing, b.yellow_flashing);
    l.green_flashing = (std::max)(a.green_flashing, b.green_flashing);
    l.white_flashing = (std::max)(a.white_flashing, b.white_flashing);
    l.other = (std::max)(a.other, b.other);
    return l;
}

std::string lights_text(const MastLights& l) {
    std::string text;
    const auto add = [&](const int count, const char* word) {
        for (int i = 0; i < count; ++i) text += (text.empty() ? "" : " + ") + std::string(word);
    };
    add(l.red, tr("red (a light)"));
    add(l.yellow_flashing, tr("yellow flashing (a light)"));
    add(l.yellow, tr("yellow (a light)"));
    add(l.green_flashing, tr("green flashing (a light)"));
    add(l.green, tr("green (a light)"));
    add(l.stripe, tr("green stripe (a light)"));
    add(l.blue, tr("blue (a light)"));
    add(l.white_flashing, tr("white flashing (a light)"));
    add(l.white, tr("white (a light)"));
    add(l.other, tr("another colour (a light)"));
    return text.empty() ? std::string(tr("no lights")) : text;
}

std::string lights_key(const MastLights& l) {
    std::string text;
    const auto add = [&](const int count, const char* key) {
        for (int i = 0; i < count; ++i) text += (text.empty() ? "" : " ") + std::string(key);
    };
    add(l.red, "R");
    add(l.yellow_flashing, "Y*");
    add(l.yellow, "Y");
    add(l.green_flashing, "G*");
    add(l.green, "G");
    add(l.stripe, "stripe");
    add(l.blue, "B");
    add(l.white_flashing, "W*");
    add(l.white, "W");
    add(l.other, "?");
    return text.empty() ? "-" : text;
}

Difference difference(const MastLights& game, const MastLights& native) {
    if (game == native) return Difference::none;
    const auto a = permit_of(game), b = permit_of(native);
    if (a != b) return Difference::permission;
    if (a == Permit::closed) {
        // A closed mast's red or blue: which of the two it has is the mast's.
        return game.dark() == native.dark() ? Difference::none : Difference::lamps;
    }
    if (a != Permit::train) return Difference::lamps;
    if (yellows(game) != yellows(native) && (yellows(game) > 1 || yellows(native) > 1)) return Difference::speed;
    if ((game.stripe > 0) != (native.stripe > 0)) return Difference::speed;
    if (next_word(game) != next_word(native)) return Difference::next;
    return Difference::lamps;
}

std::string snapshot_text(const sg::World& world, const std::int64_t start_s) {
    auto v = canon::object();
    canon::put(v, "format", canon::number(sg::format_version));
    canon::put(v, "rules", canon::number(sg::rules_version));
    canon::put(v, "infra", canon::text(world.infrastructure().hash));
    canon::put(v, "time", canon::text(sg::clock_text(world.state().tick, start_s)));
    canon::put(v, "world", world.save());
    return sg::canonical_text(v);
}

const char* key_of(const Cause cause) {
    switch (cause) {
    case Cause::hand: return "hand";
    case Cause::off_stretch: return "off_stretch";
    case Cause::automatic: return "automatic";
    case Cause::direction: return "direction";
    case Cause::unit: return "unit";
    case Cause::way: return "way";
    case Cause::occupancy: return "occupancy";
    case Cause::no_lamp: return "no_lamp";
    case Cause::lamp_unknown: return "lamp_unknown";
    case Cause::no_next: return "no_next";
    case Cause::next_other: return "next_other";
    case Cause::next: return "next";
    case Cause::rule: return "rule";
    }
    return "?";
}

const char* key_of(const Difference d) {
    switch (d) {
    case Difference::none: return "none";
    case Difference::lamps: return "lamps";
    case Difference::next: return "next";
    case Difference::speed: return "speed";
    case Difference::permission: return "permission";
    }
    return "?";
}

struct SignallingCompare::Impl {
    const sg::World& world;
    const sg::RouteBinding& binding;
    const simulation::SignalSystem& signals;
    std::filesystem::path folder;
    std::string route;
    Options opt;

    // A type's pictures by its draw states' numbers. An indicator's (a head of small white lamps
    // alone beside the mast's lenses): with no white, its letters are no lights of the mast.
    using Pictures = std::vector<MastLights>;
    std::map<std::pair<const formats::SignalType*, bool>, Pictures> pictures;
    struct Head {
        std::uint32_t head = 0;
        const Pictures* pictures = nullptr;
        float draw = -1.0f, draw_was = -1.0f; // its draw state and the one before: a script may leave it as it was
    };
    struct Watch {
        sg::SignalId id = sg::SignalId::none;
        std::vector<Head> heads;
        std::vector<std::uint32_t> units;
        MastLights has; // the most lamps of each colour a head of it lights (the yellow and the green with their flashing)
        bool unknown = false; // it has a lamp the interlocking's letters of it (Signal::lenses) have not
        MastLights game;
        sg::Aspect native = sg::Aspect::off;
        sg::Tick since = 0;
        bool code = false; // no lamps: compared by the code
        bool counted = false, first = true, seen = false;
        std::uint32_t open = 0; // its case that stands now; 0: none
    };
    std::vector<Watch> watches;
    std::map<std::uint32_t, sg::SignalId> signal_of_unit;
    std::map<sg::SignalId, std::size_t> watch_of;
    std::map<std::string, std::pair<std::size_t, std::string>> dark_types; // masts left out as they light nothing: by their heads, how many, one of them

    using GroupKey = std::tuple<Difference, Cause, sg::SignalKind, sg::Aspect, MastLights, bool>; // the last: by the code
    struct Group {
        std::uint32_t number = 0;
        std::uint64_t count = 0, at_start = 0;
        std::map<sg::SignalId, std::uint32_t> recorded; // by signal: its full records
        double seconds = 0.0, longest = 0.0;            // of the cases that ended
        std::string example;
        std::uint32_t example_case = 0;
        bool snapshot = false;
    };
    std::map<GroupKey, Group> groups;
    struct Case {
        GroupKey key;
        sg::Tick from = 0;
        bool written = false;
    };
    std::map<std::uint32_t, Case> cases; // the ones that stand

    Totals sum;
    double look_sum = 0.0;
    std::uint32_t last_case = 0;
    sg::Tick next_look = 0;
    std::int64_t start_s = 0;
    std::filesystem::path file;
    Writer writer;
    bool finished = false, begun = false;
    double latest_snapshot_ms = 0.0;

    Impl(const sg::World& w, const sg::RouteBinding& b, const simulation::SignalSystem& s, std::filesystem::path f, std::string r, const Options& o)
        : world(w), binding(b), signals(s), folder(std::move(f)), route(std::move(r)), opt(o) {
        file = folder / ("compare-" + file_time() + ".jsonl");
        bind();
    }

    [[nodiscard]] const sg::Infrastructure& in() const { return world.infrastructure(); }

    [[nodiscard]] float lens_of(const formats::SignalType& type, const bool white) const {
        float size = 0.0f;
        for (const auto& light : type.lights) {
            const auto* colour = signals.config().find_colour(light.colour);
            const auto seen = colour ? simulation::light_colour(colour->argb) : std::nullopt;
            if (!seen || *seen == simulation::LightColour::other || (*seen == simulation::LightColour::white) != white) continue;
            size = (std::max)(size, light.radius);
        }
        return size;
    }
    const Pictures* pictures_of(const formats::SignalType* type, const bool indicator) {
        const auto [it, made] = pictures.try_emplace({type, indicator});
        if (!made) return &it->second;
        std::uint32_t most = 0;
        for (const auto& d : type->draw_states) most = (std::max)(most, static_cast<std::uint32_t>(d.index));
        it->second.resize(std::size_t{most} + 1);
        simulation::SignalHead head;
        head.type = type;
        for (std::uint32_t d = 0; d <= most; ++d) {
            head.draw_state = static_cast<float>(d);
            auto& l = it->second[d] = lights_of(simulation::head_lights(head, signals.config()));
            if (indicator) l.white = l.white_flashing = 0;
        }
        return &it->second;
    }

    void bind() {
        const auto& heads = signals.heads();
        std::map<std::pair<std::uint32_t, bool>, std::vector<std::uint32_t>> by_place;
        for (std::uint32_t h = 0; h < heads.size(); ++h)
            if (heads[h].placed && heads[h].type) by_place[{heads[h].node, heads[h].forward}].push_back(h);
        for (std::size_t i = 0; i < in().signals.size() && i < binding.signal_items.size(); ++i) {
            const auto& s = in().signals[i];
            Watch w;
            w.id = static_cast<sg::SignalId>(i);
            for (const auto item : binding.signal_items[i])
                if (const auto unit = signals.unit_of_item(item); unit && std::find(w.units.begin(), w.units.end(), *unit) == w.units.end()) w.units.push_back(*unit);
            for (const auto unit : w.units) signal_of_unit.emplace(unit, w.id);
            std::vector<std::uint32_t> mast;
            for (const auto unit : w.units)
                for (const auto h : signals.unit_heads(unit))
                    if (heads[h].type) mast.push_back(h);
            // No mast, no block's end there: the interlocking shows nothing by itself.
            if (mast.empty() || s.als_only || s.through) {
                ++(mast.empty() || s.als_only ? sum.no_mast : sum.no_border);
                continue;
            }
            std::vector<const formats::SignalType*> types;
            float lens = 0.0f;
            for (const auto h : mast) {
                types.push_back(heads[h].type);
                lens = (std::max)(lens, lens_of(*heads[h].type, false));
            }
            // A white lens that stands apart is the mast's (invitation_lamps).
            if (const auto first = std::find_if(mast.begin(), mast.end(), [&](const auto h) { return heads[h].placed; }); first != mast.end()) {
                std::map<double, std::vector<std::uint32_t>> beside;
                for (const auto h : by_place[{heads[*first].node, heads[*first].forward}])
                    if (std::find(mast.begin(), mast.end(), h) == mast.end() && std::abs(heads[h].offset - heads[*first].offset) <= simulation::invitation_head_reach)
                        beside[heads[h].offset].push_back(h);
                for (const auto& [_, list] : beside) {
                    std::vector<const formats::SignalType*> apart;
                    for (const auto h : list) apart.push_back(heads[h].type);
                    if (simulation::white_lens_apart(types, apart, signals.config())) mast.insert(mast.end(), list.begin(), list.end());
                }
            }
            bool lights = false;
            for (const auto h : mast) {
                const auto* type = heads[h].type;
                const bool indicator = lens > 0.0f && lens_of(*type, false) == 0.0f && lens_of(*type, true) < 0.5f * lens;
                const auto* p = pictures_of(type, indicator);
                for (auto l : *p) {
                    lights = lights || !l.dark();
                    l.yellow = static_cast<std::uint8_t>(yellows(l));
                    l.green = static_cast<std::uint8_t>(l.green + l.green_flashing);
                    l.white = static_cast<std::uint8_t>(l.white + l.white_flashing);
                    l.yellow_flashing = l.green_flashing = l.white_flashing = 0;
                    w.has = joined(w.has, l);
                }
                w.heads.push_back({h, p});
            }
            if (!s.lenses.empty()) {
                const auto letters = [&](const std::string_view letter) {
                    int count = 0;
                    for (auto at = s.lenses.find(letter); at != std::string::npos; at = s.lenses.find(letter, at + letter.size())) ++count;
                    return count;
                };
                w.unknown = letters("Ж") < w.has.yellow || letters("З") < w.has.green;
            }
            // Heads that light nothing in any state: a train signal's still give the cab its code.
            if (!lights) w.code = std::any_of(types.begin(), types.end(), [](const auto* t) { return t->function == formats::SignalFunction::normal; });
            if (w.code) ++sum.by_code;
            if (!lights && !w.code) {
                ++sum.no_lights;
                std::string names;
                for (const auto* type : types) names += (names.empty() ? "" : " + ") + type->name;
                auto& [count, example] = dark_types[names];
                if (++count == 1) example = full_name(w.id);
                continue;
            }
            ++sum.by_kind[static_cast<std::size_t>(s.kind)];
            watch_of.emplace(w.id, watches.size());
            watches.push_back(std::move(w));
        }
        sum.signals = watches.size();
    }

    [[nodiscard]] MastLights picture(const Watch& w) const {
        MastLights l;
        const auto& heads = signals.heads();
        if (w.code) {
            auto best = formats::SignalAspect::stop;
            for (const auto& h : w.heads)
                if (heads[h.head].type->function == formats::SignalFunction::normal) best = (std::max)(best, heads[h.head].aspect());
            return code_of(best);
        }
        for (const auto& h : w.heads) {
            const float draw = heads[h.head].draw_state;
            if (draw < 0.0f || static_cast<std::size_t>(draw) >= h.pictures->size()) continue;
            l = joined(l, (*h.pictures)[static_cast<std::size_t>(draw)]);
        }
        return l;
    }

    [[nodiscard]] static MastLights native_of(const Watch& w) { return w.code ? code_of(w.native) : lights_of(w.native); }

    // --- What each of them saw

    [[nodiscard]] const sg::RouteInstance* route_from(const sg::SignalId id) const { return world.state().from_signal(in(), id); }
    [[nodiscard]] sg::SignalId native_next(const sg::SignalId id) const {
        const auto& s = in().at(id);
        if (s.kind == sg::SignalKind::block) return s.block_next;
        const auto* inst = route_from(id);
        if (!inst) return sg::SignalId::none;
        const auto& r = in().at(inst->route);
        return r.block_signal != sg::SignalId::none ? r.block_signal : r.next_signal;
    }
    [[nodiscard]] std::vector<sg::SectionId> native_ahead(const sg::SignalId id) const {
        const auto& s = in().at(id);
        if (s.kind == sg::SignalKind::block) return s.block;
        if (const auto* inst = route_from(id)) {
            const auto& r = in().at(inst->route);
            auto list = r.sections;
            if (r.track_end || r.destination == sg::SectionId::none) {
            } else if (std::find(list.begin(), list.end(), r.destination) == list.end()) {
                list.push_back(r.destination);
            }
            for (const auto b : r.block)
                if (std::find(list.begin(), list.end(), b) == list.end()) list.push_back(b);
            return list;
        }
        return s.ahead != sg::SectionId::none ? std::vector<sg::SectionId>{s.ahead} : std::vector<sg::SectionId>{};
    }
    // The mast's head the switches lead a way for: the train signal's one first.
    [[nodiscard]] std::optional<std::uint32_t> leading_head(const Watch& w) const {
        std::optional<std::uint32_t> found;
        for (const auto unit : w.units)
            for (const auto h : signals.unit_heads(unit)) {
                const auto& head = signals.heads()[h];
                if (!head.placed || !head.type || signals.route_set(h) == 0) continue;
                if (head.type->function == formats::SignalFunction::normal) return h;
                if (!found) found = h;
            }
        return found;
    }

    [[nodiscard]] Cause cause_of(const Watch& w, const Difference d) const {
        const auto& s = in().at(w.id);
        const auto& st = world.state();
        const auto native = native_of(w);
        const auto any = [&](const auto& test) { return std::any_of(w.units.begin(), w.units.end(), test); };
        if (any([&](const std::uint32_t u) { return signals.unit_pinned(u); })) return Cause::hand;
        if (s.kind == sg::SignalKind::block) {
            if (s.stretch == sg::StretchId::none) return Cause::off_stretch;
            {
                const auto& t = st.stretches[ix(s.stretch)][s.stretch_track];
                if (t.changing_until != 0 || t.dir != s.dir) return Cause::direction;
            }
        } else {
            const bool automatic = any([&](const std::uint32_t u) { return signals.unit_mode(u) == simulation::UnitMode::automatic; });
            if (automatic && permit_of(native) != Permit::train) return Cause::automatic;
            const bool open = automatic || any([&](const std::uint32_t u) { return signals.unit_mode(u) == simulation::UnitMode::open || signals.unit_held(u); });
            if (open != (permit_of(native) != Permit::closed)) return Cause::unit;
        }
        const auto head = leading_head(w);
        if (!head) {
            if (permit_of(native) != Permit::closed || w.game.dark()) return Cause::way;
        } else if (s.kind == sg::SignalKind::block || permit_of(native) == Permit::train) {
            const auto ahead = native_ahead(w.id);
            const bool free = std::all_of(ahead.begin(), ahead.end(), [&](const sg::SectionId sec) { return st.sections[ix(sec)].occupancy == sg::Occupancy::free; });
            if (free != (signals.block_state(*head) == 0)) return Cause::occupancy;
        }
        if (!w.code) {
            if (yellows(native) > w.has.yellow || (native.green + native.green_flashing > 0 && w.has.green == 0) || (native.red > 0 && w.has.red == 0) || (native.white + native.white_flashing > 0 && w.has.white == 0))
                return Cause::no_lamp;
            if (w.unknown && d != Difference::lamps) return Cause::lamp_unknown;
        }
        if (d == Difference::lamps || permit_of(native) == Permit::shunting) return Cause::rule;
        const auto next = native_next(w.id);
        const auto game_next = w.units.empty() ? std::nullopt : signals.unit_next(w.units.front());
        if (next == sg::SignalId::none && !game_next) return Cause::no_next;
        if (next == sg::SignalId::none) return Cause::no_next;
        if (!game_next) return Cause::next_other;
        const auto named = signal_of_unit.find(*game_next);
        if (named == signal_of_unit.end() || named->second != next) return Cause::next_other;
        if (const auto it = watch_of.find(next); it != watch_of.end() && difference(watches[it->second].game, native_of(watches[it->second])) != Difference::none)
            return Cause::next;
        return Cause::rule;
    }

    // --- The journal

    [[nodiscard]] std::string station_of(const sg::Signal& s) const {
        if (s.station != sg::StationId::none) return in().at(s.station).name;
        return s.stretch != sg::StretchId::none ? in().at(s.stretch).name : std::string();
    }
    [[nodiscard]] std::string full_name(const sg::SignalId id) const {
        const auto& s = in().at(id);
        const auto station = station_of(s);
        std::string track;
        if (s.station == sg::StationId::none && s.stretch != sg::StretchId::none) track = in().at(s.stretch).tracks[s.stretch_track].name + ", ";
        return station.empty() ? s.name : station + ", " + track + s.name;
    }
    static Value array(std::vector<Value> items) {
        Value v;
        v.kind = core::json5::Kind::array;
        v.items = std::move(items);
        return v;
    }
    bool line(const Value& value) {
        if (writer.failed() || sum.written >= opt.journal_bytes) return false;
        if (!begun) {
            begun = true;
            auto head = canon::object();
            canon::put(head, "journal", canon::text("openrts.signalling_compare"));
            canon::put(head, "version", canon::number(1));
            canon::put(head, "route", canon::text(route));
            canon::put(head, "infra", canon::text(in().hash));
            canon::put(head, "rules", canon::number(sg::rules_version));
            canon::put(head, "signals", canon::number(static_cast<double>(watches.size())));
            canon::put(head, "no_mast", canon::number(static_cast<double>(sum.no_mast)));
            canon::put(head, "no_border", canon::number(static_cast<double>(sum.no_border)));
            canon::put(head, "no_lights", canon::number(static_cast<double>(sum.no_lights)));
            write(head);
        }
        write(value);
        return true;
    }
    void write(const Value& value) {
        auto text = core::json5::write(value, {.strict = true}) + "\n";
        sum.written += text.size();
        writer.write(file, std::move(text), true);
    }

    [[nodiscard]] Value game_side(const Watch& w) const {
        auto side = canon::object();
        canon::put(side, "lights", canon::text(lights_key(w.game)));
        std::vector<Value> units;
        for (const auto u : w.units) {
            auto unit = canon::object();
            canon::put(unit, "unit", canon::number(u));
            canon::put(unit, "mode", canon::text(key_of(signals.unit_mode(u))));
            if (signals.unit_held(u)) canon::put(unit, "held", canon::boolean(true));
            if (signals.unit_pinned(u)) canon::put(unit, "pinned", canon::boolean(true));
            canon::put(unit, "aspect", canon::text(formats::to_string(signals.unit_aspect(u))));
            if (const auto next = signals.unit_next(u)) {
                auto n = canon::object();
                const auto named = signal_of_unit.find(*next);
                canon::put(n, "unit", canon::number(*next));
                if (named != signal_of_unit.end()) canon::put(n, "signal", canon::text(full_name(named->second)));
                canon::put(n, "aspect", canon::text(formats::to_string(signals.unit_aspect(*next))));
                // Of several train heads each its own: a script may ask the strongest or the weakest.
                std::vector<Value> each;
                for (const auto h : signals.unit_heads(*next))
                    if (const auto& head = signals.heads()[h]; head.type && head.type->function == formats::SignalFunction::normal)
                        each.push_back(canon::number(std::trunc(head.state)));
                if (each.size() > 1) canon::put(n, "heads", array(std::move(each)));
                canon::put(unit, "next", std::move(n));
            }
            std::vector<Value> heads;
            for (const auto h : signals.unit_heads(u)) {
                const auto& head = signals.heads()[h];
                auto one = canon::object();
                canon::put(one, "item", canon::number(head.track_item));
                canon::put(one, "type", canon::text(head.type ? head.type->name : std::string()));
                canon::put(one, "state", canon::number(std::trunc(head.state)));
                canon::put(one, "draw", canon::number(std::trunc(head.draw_state)));
                for (const auto& mine : w.heads)
                    if (mine.head == h && mine.draw_was >= 0.0f) canon::put(one, "draw_was", canon::number(std::trunc(mine.draw_was)));
                canon::put(one, "enabled", canon::number(std::trunc(head.enabled)));
                canon::put(one, "features", canon::number(head.features));
                canon::put(one, "route_set", canon::number(signals.route_set(h)));
                canon::put(one, "block_state", canon::number(signals.block_state(h)));
                heads.push_back(std::move(one));
            }
            canon::put(unit, "heads", array(std::move(heads)));
            units.push_back(std::move(unit));
        }
        canon::put(side, "units", array(std::move(units)));
        return side;
    }
    [[nodiscard]] Value native_side(const Watch& w) const {
        auto side = canon::object();
        const auto& st = world.state();
        canon::put(side, "aspect", canon::text(key_of(w.native)));
        canon::put(side, "lights", canon::text(lights_key(native_of(w))));
        if (const auto next = native_next(w.id); next != sg::SignalId::none) {
            auto n = canon::object();
            canon::put(n, "signal", canon::text(full_name(next)));
            canon::put(n, "aspect", canon::text(key_of(st.signals[ix(next)].shown)));
            canon::put(side, "next", std::move(n));
        }
        if (st.signals[ix(w.id)].fault != sg::LampFault::none) canon::put(side, "lamp_fault", canon::boolean(true));
        if (st.signals[ix(w.id)].blocked) canon::put(side, "blocked", canon::boolean(true));
        return side;
    }

    void record(const Watch& w, const std::uint32_t number, const Group& group, const Difference d, const Cause cause) {
        const auto& s = in().at(w.id);
        const auto& st = world.state();
        auto v = canon::object();
        canon::put(v, "case", canon::number(number));
        canon::put(v, "group", canon::number(group.number));
        canon::put(v, "time", canon::text(sg::clock_text(w.since, start_s)));
        canon::put(v, "tick", canon::number(static_cast<double>(w.since)));
        if (w.first) canon::put(v, "at_start", canon::boolean(true));
        canon::put(v, "station", canon::text(station_of(s)));
        canon::put(v, "signal", canon::text(s.name));
        canon::put(v, "key", canon::text(s.key)); // its own name among the line's: a snapshot's signals go by it
        canon::put(v, "kind", canon::text(key_of(s.kind)));
        if (w.code) canon::put(v, "by_code", canon::boolean(true)); // no lamps: the lights are the code's colours
        else {
            canon::put(v, "lenses", canon::text(s.lenses)); // as the interlocking has them, top first
            canon::put(v, "mast", canon::text(lights_key(w.has))); // the most the mast's heads light of each colour
        }
        canon::put(v, "difference", canon::text(key_of(d)));
        canon::put(v, "cause", canon::text(key_of(cause)));
        canon::put(v, "game", game_side(w));
        canon::put(v, "native", native_side(w));
        const auto* inst = route_from(w.id);
        if (inst) {
            const auto& r = in().at(inst->route);
            auto route_v = canon::object();
            canon::put(route_v, "name", canon::text(r.name));
            canon::put(route_v, "kind", canon::text(r.kind == sg::RouteKind::shunting ? "shunting" : "train"));
            canon::put(route_v, "phase", canon::text(key_of(inst->phase)));
            canon::put(route_v, "signal_open", canon::boolean(inst->signal_open));
            if (inst->invitation) canon::put(route_v, "invitation", canon::boolean(true));
            if (const auto why = sg::describe(inst->why, in(), &st); !why.empty()) canon::put(route_v, "why", canon::text(why));
            std::vector<Value> switches;
            for (const auto& set : r.switches) {
                const auto& now = st.switches[ix(set.sw)];
                auto one = canon::object();
                canon::put(one, "number", canon::text(in().at(set.sw).number));
                canon::put(one, "wanted", canon::text(set.minus ? "minus" : "plus"));
                canon::put(one, "position", canon::text(now.position == sg::Position::plus    ? "plus"
                                                        : now.position == sg::Position::minus ? "minus"
                                                        : now.position == sg::Position::moving ? "moving"
                                                                                               : "lost"));
                canon::put(one, "locked", canon::boolean(now.locked_by != sg::RouteInstanceId::none));
                switches.push_back(std::move(one));
            }
            canon::put(route_v, "switches", array(std::move(switches)));
            canon::put(v, "route", std::move(route_v));
        }
        std::vector<Value> sections;
        std::set<std::uint64_t> on;
        for (const auto sec : native_ahead(w.id)) {
            const auto& now = st.sections[ix(sec)];
            auto one = canon::object();
            canon::put(one, "name", canon::text(in().at(sec).name));
            canon::put(one, "state", canon::text(key_of(now.occupancy)));
            if (now.locked_by != sg::RouteInstanceId::none) canon::put(one, "locked", canon::boolean(true));
            if (const auto* train = st.train_in(sec)) {
                canon::put(one, "train", canon::text(train->number.empty() ? "id " + std::to_string(static_cast<std::uint64_t>(train->id)) : train->number));
            }
            sections.push_back(std::move(one));
        }
        canon::put(v, "sections", array(std::move(sections)));
        const auto stretch = s.stretch != sg::StretchId::none ? s.stretch : inst ? in().at(inst->route).stretch : sg::StretchId::none;
        if (stretch != sg::StretchId::none) {
            const auto track = s.stretch != sg::StretchId::none ? s.stretch_track : in().at(inst->route).stretch_track;
            const auto& now = st.stretches[ix(stretch)][track];
            auto one = canon::object();
            canon::put(one, "stretch", canon::text(in().at(stretch).name));
            canon::put(one, "track", canon::text(in().at(stretch).tracks[track].name));
            canon::put(one, "runs", canon::text(now.dir > 0 ? "odd" : "even"));
            canon::put(one, "by_default", canon::text(in().at(stretch).tracks[track].normal_dir > 0 ? "odd" : "even"));
            if (now.asked != 0) canon::put(one, "asked", canon::text(now.asked > 0 ? "odd" : "even"));
            if (now.changing_until != 0) canon::put(one, "changing", canon::boolean(true));
            canon::put(v, "direction", std::move(one));
        }
        if (!line(v)) ++sum.left_out;
    }

    void snapshot(const std::uint32_t group) {
        const auto began = std::chrono::steady_clock::now();
        auto text = snapshot_text(world, start_s);
        auto name = file.stem();
        name += "-group" + std::to_string(group) + ".json5";
        ++sum.snapshots;
        sum.snapshot_bytes += text.size();
        writer.write(folder / name, std::move(text), false);
        sum.snapshot_ms_max = (std::max)(sum.snapshot_ms_max, ms_since(began));
    }

    // --- The look

    void open_case(Watch& w, const Difference d) {
        const auto cause = cause_of(w, d);
        const GroupKey key{d, cause, in().at(w.id).kind, w.native, w.game, w.code};
        auto& group = groups[key];
        if (group.number == 0) group.number = static_cast<std::uint32_t>(groups.size());
        const auto number = ++last_case;
        ++group.count;
        if (w.first) ++group.at_start;
        ++sum.cases;
        if (group.example.empty()) {
            group.example = full_name(w.id);
            group.example_case = number;
        }
        Case c{.key = key, .from = w.since};
        auto& recorded = group.recorded[w.id];
        if (recorded < opt.records_a_group) {
            ++recorded;
            record(w, number, group, d, cause);
            c.written = true;
            // Of a difference that says something else to a driver, one of a kind; not as the comparison begins.
            if (!group.snapshot && !w.first && d != Difference::lamps && sum.snapshots < opt.snapshots) {
                group.snapshot = true;
                snapshot(group.number);
            }
        } else {
            ++sum.left_out;
        }
        cases.emplace(number, std::move(c));
        w.open = number;
    }
    void close_case(Watch& w, const sg::Tick now, const char* how) {
        const auto it = cases.find(w.open);
        w.open = 0;
        if (it == cases.end()) return;
        const double seconds = static_cast<double>(now - it->second.from) * tick_s;
        auto& group = groups[it->second.key];
        group.seconds += seconds;
        group.longest = (std::max)(group.longest, seconds);
        if (it->second.written) {
            auto v = canon::object();
            canon::put(v, "end", canon::number(it->first));
            canon::put(v, "time", canon::text(sg::clock_text(now, start_s)));
            canon::put(v, "seconds", canon::number(std::round(seconds * 10.0) / 10.0));
            canon::put(v, "how", canon::text(how));
            (void)line(v);
        }
        cases.erase(it);
    }

    void look(const std::int64_t clock_start) {
        const auto& st = world.state();
        if (finished || st.tick < next_look) return;
        const auto began = std::chrono::steady_clock::now();
        start_s = clock_start;
        next_look = st.tick + opt.period;
        for (auto& w : watches) {
            for (auto& h : w.heads)
                if (const float draw = signals.heads()[h.head].draw_state; draw != h.draw) h.draw_was = std::exchange(h.draw, draw);
            const auto game = picture(w);
            const auto native = st.signals[ix(w.id)].shown;
            if (!w.seen || game != w.game || native != w.native) {
                if (w.open != 0) close_case(w, st.tick, difference(game, w.code ? code_of(native) : lights_of(native)) == Difference::none ? "same" : "changed");
                if (w.seen && w.counted) w.first = false;
                w.seen = true;
                w.game = game;
                w.native = native;
                w.since = st.tick;
                w.counted = false;
                continue;
            }
        }
        // Every signal's picture of this moment is known: the causes may look at the next ones'.
        for (auto& w : watches) {
            if (w.counted || st.tick - w.since < opt.settle) continue;
            w.counted = true;
            const auto d = difference(w.game, native_of(w));
            ++(w.first ? sum.first : sum.pairs);
            if (d == Difference::none) ++(w.first ? sum.first_agreed : sum.agreed);
            else open_case(w, d);
        }
        ++sum.looks;
        const double ms = ms_since(began);
        look_sum += ms;
        sum.look_ms_max = (std::max)(sum.look_ms_max, ms);
    }

    void finish() {
        if (finished) return;
        finished = true;
        const auto now = world.state().tick;
        for (auto& w : watches)
            if (w.open != 0) close_case(w, now, "stopped");
        if (sum.looks > 0) {
            auto name = file.stem();
            name += "-summary.txt";
            auto text = status() + "\n\n" + report() + "\n";
            if (!dark_types.empty()) text += "\n" + std::string(tr("Masts without lights, by their heads' types:")) + "\n";
            for (const auto& [names, of] : dark_types) text += "  " + names + ": " + std::to_string(of.first) + ", " + of.second + "\n";
            writer.write(folder / name, std::move(text), false);
        }
        writer.close();
    }

    [[nodiscard]] std::size_t memory() const {
        std::size_t bytes = watches.capacity() * sizeof(Watch);
        for (const auto& w : watches) bytes += w.heads.capacity() * sizeof(Head) + w.units.capacity() * sizeof(std::uint32_t);
        for (const auto& [_, p] : pictures) bytes += p.capacity() * sizeof(MastLights) + 64;
        bytes += (signal_of_unit.size() + watch_of.size()) * 48 + cases.size() * (sizeof(Case) + 48);
        for (const auto& [_, g] : groups) bytes += sizeof(Group) + sizeof(GroupKey) + 48 + g.example.capacity() + g.recorded.size() * 48;
        return bytes;
    }
    [[nodiscard]] Totals totals() const {
        auto t = sum;
        t.open = cases.size();
        t.look_ms = sum.looks ? look_sum / static_cast<double>(sum.looks) : 0.0;
        t.memory = memory();
        return t;
    }
    [[nodiscard]] std::string status() const {
        const auto t = totals();
        const auto whole = [](const std::uint64_t n) { return static_cast<unsigned long long>(n); };
        const auto kind = [&](const sg::SignalKind k) { return t.by_kind[static_cast<std::size_t>(k)]; };
        std::string text = trf("the route's signals beside the interlocking's: %zu compared (entry %zu, exit %zu, route %zu, shunting %zu, block %zu), of them by the code alone %zu; left out: "
                               "borders without a mast %zu, masts where no block ends %zu, without lights %zu",
                               t.signals, kind(sg::SignalKind::entry), kind(sg::SignalKind::exit), kind(sg::SignalKind::route), kind(sg::SignalKind::shunt),
                               kind(sg::SignalKind::block), t.by_code, t.no_mast, t.no_border, t.no_lights);
        text += '\n';
        text += trf("pictures that stood compared: %llu, the same %llu (%.1f %%); as it began: %llu, the same %llu", whole(t.pairs), whole(t.agreed),
                    t.pairs ? 100.0 * static_cast<double>(t.agreed) / static_cast<double>(t.pairs) : 0.0, whole(t.first), whole(t.first_agreed));
        text += '\n';
        text += trf("differences: %llu of %zu kinds, standing now %zu", whole(t.cases), groups.size(), t.open);
        text += '\n';
        text += trf("the journal: %s, %.1f kB, snapshots %u (%.1f kB), records left out %llu", core::path_text(file).c_str(), static_cast<double>(t.written) / 1000.0,
                    static_cast<unsigned>(t.snapshots), static_cast<double>(t.snapshot_bytes) / 1000.0, whole(t.left_out));
        text += '\n';
        text += trf("a look takes %.3f ms (the longest %.2f ms, a snapshot %.1f ms), memory about %.0f kB", t.look_ms, t.look_ms_max, t.snapshot_ms_max,
                    static_cast<double>(t.memory) / 1000.0);
        return text;
    }
    [[nodiscard]] std::string report() const {
        std::vector<std::pair<const GroupKey*, const Group*>> list;
        for (const auto& [key, group] : groups) list.emplace_back(&key, &group);
        std::sort(list.begin(), list.end(), [](const auto& a, const auto& b) {
            const auto da = std::get<Difference>(*a.first), db = std::get<Difference>(*b.first);
            if (da != db) return da > db;
            return a.second->count != b.second->count ? a.second->count > b.second->count : a.second->number < b.second->number;
        });
        if (list.empty()) return tr("no differences so far");
        std::string text;
        for (const auto& [key, g] : list) {
            const auto& [d, cause, kind, native, game, code] = *key;
            if (!text.empty()) text += '\n';
            text += trf("%u. %s, %s: the route %s, openRTS %s; %s. Times %llu (as it began %llu), signals %zu, the longest %.0f s; e.g. %s (case %u)",
                        static_cast<unsigned>(g->number), words_of(d), code ? tr("borders without lamps (by the code)") : words_of(kind), lights_text(game).c_str(),
                        lights_text(code ? code_of(native) : lights_of(native)).c_str(),
                        words_of(cause), static_cast<unsigned long long>(g->count), static_cast<unsigned long long>(g->at_start), g->recorded.size(), g->longest,
                        g->example.c_str(), static_cast<unsigned>(g->example_case));
        }
        return text;
    }
};

SignallingCompare::SignallingCompare(const sg::World& world, const sg::RouteBinding& binding, const simulation::SignalSystem& signals,
                                     std::filesystem::path folder, std::string route, const Options options)
    : impl_(std::make_unique<Impl>(world, binding, signals, std::move(folder), std::move(route), options)) {}
SignallingCompare::~SignallingCompare() { finish(); }
void SignallingCompare::look(const std::int64_t start_s) { impl_->look(start_s); }
void SignallingCompare::finish() { impl_->finish(); }
SignallingCompare::Totals SignallingCompare::totals() const { return impl_->totals(); }
std::string SignallingCompare::status() const { return impl_->status(); }
std::string SignallingCompare::report() const { return impl_->report(); }
const std::filesystem::path& SignallingCompare::journal() const noexcept { return impl_->file; }

} // namespace openrts::server
