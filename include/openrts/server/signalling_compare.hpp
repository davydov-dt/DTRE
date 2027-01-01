#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>

#include <openrts/signalling/infrastructure.hpp>
#include <openrts/signalling/state.hpp>
#include <openrts/simulation/signals.hpp>

// The route's own signals beside the interlocking's (docs/server.md, "The two
// signallings compared"). With the interlocking on the route both work out
// what every signal shows: the route's scripts light the game's masts, the
// interlocking's rules the dispatchers' consoles. This looks at both and
// writes down where they differ.
//
// It only looks: everything it is given is const, and it writes nothing but
// its own journal. Neither side is the right one: a difference is recorded
// with what each of them saw, never put right.
//
// The two follow each other with a delay (a unit opened runs at once, the
// signal before it at the game's next step), so a pair of pictures counts
// once it has stood `settle` ticks of game time.
namespace openrts::signalling {
class World;
struct RouteBinding;
} // namespace openrts::signalling

namespace openrts::server {

// What a mast shows, by its lamps. The heads of a mast light one set of
// lenses: of a colour lit by several heads the most any one of them lights.
struct MastLights {
    std::uint8_t red = 0, yellow = 0, green = 0, white = 0, blue = 0, stripe = 0;
    std::uint8_t yellow_flashing = 0, green_flashing = 0, white_flashing = 0;
    std::uint8_t other = 0;
    [[nodiscard]] bool dark() const noexcept { return *this == MastLights{}; }
    friend bool operator==(const MastLights&, const MastLights&) = default;
    friend auto operator<=>(const MastLights&, const MastLights&) = default;
};
[[nodiscard]] MastLights lights_of(signalling::Aspect aspect);
[[nodiscard]] MastLights lights_of(std::span<const simulation::LitLight> lit);
[[nodiscard]] MastLights joined(const MastLights& a, const MastLights& b);
// «Ж миг. + Ж», «К», «нет огней»: in the interface's language.
[[nodiscard]] std::string lights_text(const MastLights& lights);
// The same as a key of the journal's: "Y* Y", "R", "-".
[[nodiscard]] std::string lights_key(const MastLights& lights);

// How far apart two pictures are, the worst first at the end.
enum class Difference : std::uint8_t {
    none,
    lamps,      // the same meaning by other lamps
    next,       // the same speed past it, another word about the next signal
    speed,      // another speed past it
    permission, // one lets a train (a shunting move) past, the other does not
};
[[nodiscard]] Difference difference(const MastLights& game, const MastLights& native);

// Where the two part, as far as their inputs tell it. The order is the order
// they are looked at in.
enum class Cause : std::uint8_t {
    hand,        // the dispatcher holds the game's signal at their own pick
    off_stretch, // a block signal the line has on no stretch: the interlocking's is dark
    automatic,  // the route database leaves the unit automatic: it opens with no route of the interlocking's
    direction,  // the stretch runs the other way or its direction is being changed: the interlocking's is dark
    unit,       // the game's unit is not open where the interlocking's signal is, or the other way round
    way,        // the switches lead no way for the game's heads, or another one
    occupancy,  // one sees the track ahead free, the other taken
    no_lamp,      // the mast has not the lamps the interlocking shows
    lamp_unknown, // the mast has a lamp the interlocking does not know of
    no_next,    // the interlocking knows no next signal there
    next_other, // the next signal of the one is not the other's
    next,       // the next signal differs itself: the difference comes from there
    rule,       // the same seen, another picture
};
[[nodiscard]] const char* key_of(Cause cause);
[[nodiscard]] const char* key_of(Difference difference);

// The interlocking as `signalling snapshot` writes it: its whole state with the clock and the line's hash.
[[nodiscard]] std::string snapshot_text(const signalling::World& world, std::int64_t start_s);

class SignallingCompare {
public:
    struct Options {
        std::uint64_t period = 5;             // ticks between two looks
        std::uint64_t settle = 20;            // ticks a pair of pictures stands before it counts
        std::uint32_t records_a_group = 3;    // full records of one signal in one group; the rest are counted
        std::uint32_t snapshots = 24;         // the interlocking's snapshots a session, one a group
        std::uint64_t journal_bytes = 32u << 20; // the journal's size it stops writing at
    };
    // `folder`: where its files go (made at the first record).
    SignallingCompare(const signalling::World& world, const signalling::RouteBinding& binding, const simulation::SignalSystem& signals,
                      std::filesystem::path folder, std::string route, Options options);
    ~SignallingCompare(); // finish()
    SignallingCompare(const SignallingCompare&) = delete;
    SignallingCompare& operator=(const SignallingCompare&) = delete;

    // After the game followed the interlocking. `start_s`: the game's clock at tick 0.
    void look(std::int64_t start_s);
    // The open cases closed, the summary written; it looks no more.
    void finish();

    struct Totals {
        std::size_t signals = 0;      // compared
        std::size_t by_kind[5] = {};  // ... of them, by SignalKind
        std::size_t by_code = 0;      // ... and those without lamps (АЛСО), by the cab signal's code
        std::size_t no_mast = 0;      // left out: a border made on the line where the route has no mast
        std::size_t no_border = 0;    // ... a mast where no block ends (Signal::through)
        std::size_t no_lights = 0;    // ... heads that light nothing in any state
        std::uint64_t looks = 0;
        std::uint64_t pairs = 0;      // pictures of one signal that stood, compared (the first ones left out)
        std::uint64_t agreed = 0;     // ... of them the same
        std::uint64_t first = 0, first_agreed = 0; // as the comparison began
        std::uint64_t cases = 0;      // differences, the first ones too
        std::size_t open = 0;         // that stand now
        std::uint64_t written = 0;    // bytes
        std::uint64_t left_out = 0;   // records not written: a group's limit, the journal's size
        std::uint32_t snapshots = 0;
        std::uint64_t snapshot_bytes = 0;
        double look_ms = 0.0, look_ms_max = 0.0; // the mean and the longest
        double snapshot_ms_max = 0.0;
        std::size_t memory = 0;       // bytes, about
    };
    [[nodiscard]] Totals totals() const;
    [[nodiscard]] std::string status() const; // a few lines for the console
    [[nodiscard]] std::string report() const; // the groups, the worst and the most frequent first
    [[nodiscard]] const std::filesystem::path& journal() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace openrts::server
