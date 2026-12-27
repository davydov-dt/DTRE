#pragma once

// The cars of a real train and its locomotives, for a console's card of the
// train (docs/native-signalling-implementation.md, "The card's window"): what
// message 74 has no room for. A console asks for it while such a window is
// open and gets it whole, or word that nothing has changed; a ДСП or a ДНЦ
// writes into it what the game does not know (wire::Type::papers, "sig_papers").

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace openrts::signalling {

// What a dispatcher writes for a car: over what the game knows of it, if it knows anything.
enum class CarField : std::uint8_t { destination, consignee, oversize, dangerous, note, cargo };
inline constexpr std::size_t car_fields = 6;
// The most characters of one such text (code points).
inline constexpr std::size_t car_text_limit = 60;

struct PaperCar {
    std::uint64_t id = 0; // the car's lasting number in the session: what is written goes with the car
    std::string number;   // the eight digits its files give it; empty: they give none
    std::string name;     // as its file calls it
    std::string kind;     // a word of car_kinds (train_sheets.hpp), "gondola"; empty: not known
    bool traction = false;     // a vehicle with an engine
    bool dangerous = false;    // by its cargo, whatever is written
    std::int32_t tare_kg = -1; // -1: not known
    std::int32_t load_kg = -1; // 0: empty; -1: not known
    // The game's: the cargo's name, where the car goes to be worked (action 1 to be loaded, 2 unloaded,
    // 0 nowhere) and on what tracks. With what is written over them.
    std::string cargo, destination, tracks;
    std::uint8_t action = 0;
    std::string consignee, oversize, danger, note; // written only
    friend bool operator==(const PaperCar&, const PaperCar&) = default;
};

// A locomotive's run in one train under one number.
struct LocoTrip {
    std::string number;       // the train's; empty: it had none
    std::string from, to;     // the first and the latest station of it; empty: not known, or none reached yet
    std::int64_t start_s = 0; // seconds after the session's start
    std::int64_t end_s = 0;
    std::int32_t metres = 0;
    friend bool operator==(const LocoTrip&, const LocoTrip&) = default;
};
struct PaperLoco {
    std::uint64_t id = 0; // its lasting number
    std::string name;
    std::string depot;       // written
    std::int64_t metres = 0; // run in the session
    std::vector<LocoTrip> trips; // the oldest first
    friend bool operator==(const PaperLoco&, const PaperLoco&) = default;
};

struct TrainPapers {
    enum class Part : std::uint8_t { cars, locos }; // a console takes what its open windows show
    std::uint64_t train = 0;
    Part part = Part::cars;
    std::uint64_t revision = 0; // of the part's text; the same as the console has seen: the rest is left out
    bool same = false;
    std::string from, to;         // the train's stations of formation and destination, written
    std::vector<PaperCar> cars; // from the head
    std::vector<PaperLoco> locos;
    std::string error; // why what was asked was not written
};

struct PapersAsk {
    enum class What : std::uint8_t { cars, locos, write_cars, write_ends, write_depot };
    std::uint64_t train = 0;
    What what = What::cars;
    std::uint64_t seen = 0;           // cars, locos: the revision the console has
    std::vector<std::uint64_t> ids;   // write_cars, write_depot: whose, by PaperCar::id
    CarField field = CarField::destination;
    std::string text;                 // write_cars, write_depot; empty: taken off
    std::string from, to;             // write_ends
    [[nodiscard]] bool writes() const noexcept { return what != What::cars && what != What::locos; }
};

[[nodiscard]] std::string papers_ask_text(const PapersAsk& ask);
[[nodiscard]] std::string papers_ask_from(std::string_view text, PapersAsk& out);
[[nodiscard]] std::string papers_text(const TrainPapers& consist);
[[nodiscard]] std::string papers_from(std::string_view text, TrainPapers& out);
// A dispatcher's words as they are kept: one line, no spaces around it, car_text_limit characters at most.
[[nodiscard]] std::string car_text(std::string_view words);

} // namespace openrts::signalling
