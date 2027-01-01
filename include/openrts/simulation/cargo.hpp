// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Cargo on cars and the pickups that load them, as RTS does it
// (docs/reverse/cargo.md, rts1.exe 0x4E59A0 and its helpers). Geometry-free:
// the caller says which car is in a pickup's reach and where; this keeps the
// rules so a server can run them as well as the game.

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <openrts/formats/cargo.hpp>

namespace openrts::reflect {
template <typename T>
class Type;
} // namespace openrts::reflect

namespace openrts::formats {
struct ConsistFreight;
struct WagonDefinition;
} // namespace openrts::formats

namespace openrts::simulation {

class CarCargo;
class Train;

// One load on a car: a bulk cargo in an area, or cargo objects.
struct CarLoad {
    std::uint16_t cargo{};      // the kind's code (formats::CargoKind), 0 none
    std::string object;         // a CargoObject's id; "" for bulk
    int area{};                 // 1..n the car's loading area, 0 the car as a whole
    float volume{};             // m³ of bulk
    float mass{};               // kg, all of it (count objects)
    int count = 1;              // objects stacked here
    std::array<float, 3> position{}; // objects: the stack's base centre, in the car
    std::array<float, 3> extent{};   // objects: one object's size
    // The loaded file's own cargo (openRTS; WagonDefinition::own_load,
    // docs/cargo.md, "The loaded file's own cargo"): all of it, kg, as the
    // file has it, `mass` what is left of it; `cargo` 0: not said which. 0:
    // a load like any other.
    float whole{};
    [[nodiscard]] bool own() const noexcept { return whole > 0.0f; }
    // Seen, not kept: how many of the stack's top objects are still on a
    // crane's hook (not drawn in place), and how high over its place the
    // lowest of them hangs, m (the crane's lowering, cargo_view.hpp).
    int arriving{};
    float lift{};
};
// Which cargo the loaded cars of a train being put on the track have
// (docs/cargo.md, "The loaded file's own cargo").
struct OwnCargoChoice {
    std::uint16_t kind{}; // a kind's code; 0 not named
    bool mixed = false;   // each car its own, one of the kinds it takes
    std::uint32_t cars{}; // the first so many from the head that take it; 0 all
    [[nodiscard]] bool named() const noexcept { return mixed || kind != 0; }
};
// Names the own cargoes of a train's cars, head first (nullptr: a car with
// none): each one's place in the list if it was named. `train` (its number)
// and the car's place pick a mixed train's kinds, so the same train gets the
// same ones. The rest stay as they are.
std::vector<std::size_t> name_own_cargoes(std::span<CarCargo* const> cars, const formats::CargoKinds& kinds, const OwnCargoChoice& choice, std::uint32_t train);

// OPENRTS_TEST_PLACE (automated captures): a consist being placed, with the
// cargo of its loaded cars, "<node> <offset> <show|put> <kind's code|mix>
// <cars> <consist>".
struct TestPlace {
    std::uint32_t node{};
    double offset{};
    bool put = false;
    OwnCargoChoice cargo;
    std::string consist;
};
[[nodiscard]] std::optional<TestPlace> read_test_place(const std::string& text);

// For the reflection (car_reflect.cpp): what a load is, not how it is seen
// (arriving, lift).
void describe(reflect::Type<CarLoad>& type);

// Where the crane puts an object along an area (the "Load cargo" dialog's
// Placement: Center, Front, Back, Manual).
enum class CargoPlacement : std::uint8_t { center, front, back, manual };

// A car's cargo: its loading description (RTSCargo.dat's WagonType), its
// Size box and what lies in it.
class CarCargo {
public:
    CarCargo() = default;
    // `pair_load`: what its loaded pair carries, kg (WagonDefinition::pair_load).
    // `own_load`: what the car's own file carries, kg (WagonDefinition::own_load):
    // it lies on the car from the start, its kind not said, and is the most
    // the car takes once it is out.
    CarCargo(const formats::WagonCargoDescription* description, std::array<float, 3> size, float pair_load = 0.0f, float own_load = 0.0f);
    // The WagonType of a car's file; a loaded one's of a pair (`own_load`: its
    // WagonDefinition::own_load) by its empty one's name, the installation's
    // WagonTypes naming the empty ones alone (*Hopper*e.wag). nullptr: none.
    [[nodiscard]] static const formats::WagonCargoDescription* wagon_type(const formats::CargoDescriptions& descriptions, std::string_view file, float own_load);
    // The car of a file by its WagonType, its size, its pair's load and its
    // own. `size`: another than the definition's.
    [[nodiscard]] static CarCargo of(const formats::CargoDescriptions& descriptions, std::string_view file, const formats::WagonDefinition& definition,
                                     std::optional<std::array<float, 3>> size = {});

    [[nodiscard]] const formats::WagonCargoDescription* description() const noexcept { return description_; }
    [[nodiscard]] bool loadable() const noexcept { return description_ != nullptr; }
    [[nodiscard]] std::uint32_t loading() const noexcept;
    [[nodiscard]] const std::vector<CarLoad>& loads() const noexcept { return loads_; }
    [[nodiscard]] bool empty() const noexcept { return loads_.empty(); }

    // The room for bulk (rts1.exe 0x501D80): an area's box (1..n), else the
    // areas' summed volume, else Capacity times the Size box.
    [[nodiscard]] float room(int area = 0) const;
    [[nodiscard]] float bulk_volume(int area = 0) const;
    // Of these kinds (codes; empty: any), and the file's own cargo nobody has named.
    [[nodiscard]] float bulk_volume_of(std::span<const std::uint16_t> kinds) const;
    // How much bulk of `kind` it takes yet, m³ (into `area`, 0 anywhere): its
    // room left, capped by its mass limit (what move_bulk would move).
    [[nodiscard]] float space_for(const formats::CargoKind& kind, int area = 0) const;
    // How full, 0..100 (RTS's percent, by volume or by mass, the larger);
    // over 100: loaded over its limit (a consist's load, an old save's).
    [[nodiscard]] float fill_percent() const;
    // The load's mass and its limit: MaximumWeight times the Size box; a car
    // poured into whose WagonType gives none, its loaded pair's load
    // (openRTS's own, docs/cargo.md, "A car's weight limit"); 0 none.
    [[nodiscard]] float load_mass() const;
    [[nodiscard]] float mass_limit() const;
    // The loads' mass over what the car's file weighs with: its own cargo is
    // in the file's mass, so 0 for a loaded file as it came, less than 0
    // once some of it is out.
    [[nodiscard]] float mass_over_file() const;
    // The file's own cargo, whole and left (0 none or out), and what is left
    // of it as a load (nullptr: none).
    [[nodiscard]] float own_load() const noexcept { return own_load_; }
    [[nodiscard]] const CarLoad* own_left() const noexcept;
    // Its own cargo is out: the car is its empty pair.
    [[nodiscard]] bool emptied() const noexcept { return own_load_ > 0.0f && !own_left(); }
    // Says which cargo its own is (nullptr: not said), what is left of it as
    // it is. False: it has none left, or the car does not take such a kind.
    bool name_own_load(const formats::CargoKind* kind);
    // Whether a car with this WagonType takes a kind as its own cargo.
    [[nodiscard]] bool may_be_own(const formats::CargoKind& kind) const noexcept;
    // Whether a pickup of these loading types unloads the car's own cargo
    // while nobody has said which it is: any that works such a car.
    [[nodiscard]] bool own_unloads_at(std::uint32_t pickup_loading) const noexcept;
    // The area a bulk load falls in at car-local z (with `margin`), 1..n; 0
    // the car as a whole (no areas); nullopt none there.
    [[nodiscard]] std::optional<int> area_at(float z, float margin) const;

    // Adds bulk of `kind` (positive) or takes it (negative), capped by the
    // room and the mass limit; returns the volume moved (signed).
    // Taken, it is any bulk there; `only`: as bulk_volume_of's kinds.
    float move_bulk(const formats::CargoKind& kind, float volume, int area = 0, std::span<const std::uint16_t> only = {});
    // Places `count` objects; returns how many went on, and why the rest
    // did not ("Wagon maximum weight limit reached", "Failed to place cargo
    // in the selected area").
    int place_objects(const formats::CargoObject& object, std::uint16_t cargo, float mass, int count, int area,
                      CargoPlacement placement, bool centred, std::string* why = nullptr);
    // The consist's own load (a FreightAnim block of the car's entry in the
    // .con; docs/cargo.md, "Loaded from the start") put on the car as if a
    // pickup had: a bulk or liquid kind (FreightAnimCargoType) into the areas
    // a loader pours it in, each its share by its room (or into the one
    // FreightAnimContainerID names), a cargo object (CargoObjectID) where the
    // consist places it. The mass and volume are the consist's (one missing:
    // by the kind's density; an object's own), over the car's limit too: RTS
    // weighs the car so, and no pickup adds to it. Returns what it loaded as
    // one load; nullopt: the car is as it was, `why` the reason (English, a
    // tr() key), "" for a block that names no cargo a pickup works (an object
    // fastened to the car).
    std::optional<CarLoad> take_consist_load(const formats::ConsistFreight& freight, const formats::CargoKinds& kinds,
                                             std::span<const formats::CargoObject> objects, std::string* why = nullptr);
    // Whether anything of such a load is on the car (the same bulk kind, the
    // same object).
    [[nodiscard]] bool carries(const CarLoad& load) const;
    // Takes one load (its index in loads()), or every load of an area (0:
    // all).
    bool unload(std::size_t index);
    void unload_all(int area = 0);
    // The loads as they are saved and sent: loads(), and for a car emptied
    // of its file's own cargo that cargo with nothing left of it.
    [[nodiscard]] std::vector<CarLoad> kept() const;
    // The loads as they were saved or sent. The file's own cargo among them:
    // that much of this file's; not a word of it (a save, a program from
    // before 2026-12-27, a car nobody touched): whole, as the file has it.
    void restore(std::vector<CarLoad> loads);
    // The loads to change in place (a crane's lowering: CarLoad::arriving
    // and lift only).
    [[nodiscard]] std::vector<CarLoad>& loads_seen() noexcept { return loads_; }
    // How far its LoadingAnimation has played (0 shut .. 1 open: hatches,
    // a dump car tipped), seen only; and which of them plays (1 loading,
    // 2 unloading).
    float opening{};
    std::uint32_t opening_for = 2;

private:
    [[nodiscard]] formats::CargoBox area_box(int area) const;
    [[nodiscard]] float box_volume() const noexcept { return size_[0] * size_[1] * size_[2]; }
    [[nodiscard]] bool poured_into() const noexcept;
    [[nodiscard]] float own_volume() const;
    [[nodiscard]] bool bulk(const CarLoad& load) const noexcept;

    const formats::WagonCargoDescription* description_ = nullptr;
    std::array<float, 3> size_{}; // width, height, length
    float pair_load_{};           // kg, 0 none
    float own_load_{};            // kg, 0 none
    std::vector<CarLoad> loads_;
};
// For the reflection (car_reflect.cpp): the loads (loads(), restore()); read
// only how full, the load's mass and its limit. Its description and size
// come from the car's definition, its opening is seen only.
void describe(reflect::Type<CarCargo>& type);
// The loads' mass over the car's file's (CarCargo::mass_over_file), for one
// who has the loads as they are sent and the car's definition alone: the
// server's own run of a train.
[[nodiscard]] float mass_over_file(const std::vector<CarLoad>& loads, float own_load) noexcept;

// A pickup's state (rts1.exe pickup +65): Num3 cycles off, ready, active;
// Ctrl+Num3 unloads; done and empty are set by the loading.
enum class PickupState : std::uint8_t { off = 0, ready = 1, active = 2, done = 3, empty = 4, unloading = 5 };

// Where a car stands to one of a pickup's points this frame (the caller's
// geometry: the PickupPoints fastened to the track; docs/cargo.md, "Several
// points").
struct PickupReach {
    std::size_t point{}; // the point's index in PickupDescription::points (0: a pickup without points)
    int area{};          // bulk: the car's area under it (0 the car as a whole)
    float distance{};    // m from the point to the middle of what it fills: a car at two points goes to the nearer
    // In the point's reach; false: only within the margin just past it,
    // which keeps a car the point serves already (no flicker at the edge)
    // and takes no new one.
    bool inside = true;
};

// A car as a pickup sees it this frame.
struct PickupCar {
    CarCargo* cargo = nullptr;
    float speed{};             // |m/s|
    std::optional<int> area;   // bulk: the area under the pickup's point (0 the whole car), nullopt not under it
    bool in_reach = false;     // under it / beside it / in the crane's area
    // A locomotive: its train and place in it (a fuel rack fills a diesel,
    // a sand box any engine; rts1.exe 0x4E59A0 types 7 and 10).
    Train* train = nullptr;
    std::size_t index{};
    bool engine = false;
    bool diesel = false;
    // The car's id, the same frame after frame whatever order the cars come
    // in (its train's id and place; the server's lasting number when the
    // caller has it): a point keeps its car by it. 0: its place in the cars
    // given.
    std::uint64_t id{};
    // The points it stands at. Empty: `in_reach` and `area` stand for the
    // pickup's only point (the cranes always so).
    std::vector<PickupReach> reach;
    // Served by another pickup this frame (two objects whose points overlap
    // the same car): this one leaves it alone.
    bool taken = false;
};

// One car one point worked on this frame.
struct PickupWork {
    int car = -1;          // index into the cars given
    std::size_t point{};   // the point serving it
    int area{};            // bulk: the area it pours into (0 the car as a whole)
    float volume{};        // m³ moved (+ loaded, - unloaded); litres / seconds into a locomotive
    bool pouring = false;  // bulk falling now (its stream drawn)
    bool engine = false;   // fuel or sand into a locomotive
};

// What a pickup did this frame.
struct PickupStep {
    int car = -1;           // the car it worked on: its first point's (index into the cars given)
    float volume{};         // m³ moved by all its points (+ loaded, - unloaded)
    bool pouring = false;   // bulk falling now (its stream drawn, its sound)
    bool too_fast = false;  // a car in reach outside SpeedRange
    bool unsuitable = false; // a car in reach that cannot take it
    bool other_cargo = false; // a car in reach with none but cargo not taken here (Pickup::takes, set_only), or its cargo not loaded here (set_only)
    bool engine = false;    // it fuelled or sanded a locomotive (volume: litres / seconds)
    bool dialog = false;    // a crane / platform with a car standing in reach: its dialog may open
    std::vector<PickupWork> work; // each car served, by its point (in the points' order)
};

class Pickup {
public:
    Pickup(formats::PickupDescription description, const formats::CargoKinds& kinds);

    [[nodiscard]] const formats::PickupDescription& description() const noexcept { return description_; }
    [[nodiscard]] PickupState state() const noexcept { return state_; }
    void set_state(PickupState state) noexcept { state_ = state; }
    // The cargo kind it loads (bulk and liquid pickups), else nullptr (a
    // trestle loads none).
    [[nodiscard]] const formats::CargoKind* cargo() const noexcept { return cargo_; }
    // Its stock, kg; negative: no limit (RTS: CargoTable's mass, else none).
    [[nodiscard]] float stock() const noexcept { return stock_; }
    [[nodiscard]] bool crane() const noexcept;  // 12, 14, 15: the dialog
    [[nodiscard]] bool unloads() const noexcept; // 13 empties cars
    // A trestle's: the kinds it empties cars of, by its CargoType or its
    // CargoTable's bulk items (openRTS's own, docs/cargo.md, "A trestle for
    // given cargoes"), as they are written; empty: any.
    [[nodiscard]] const std::vector<std::uint16_t>& takes() const noexcept { return takes_; }
    // The names among them the game knows no poured cargo by: left out.
    [[nodiscard]] const std::vector<std::string>& takes_unknown() const noexcept { return takes_unknown_; }
    // Num3 (rts1.exe 0x4210FC): off, ready, active, off; `unload` (Ctrl)
    // asks the unloading state where the type allows it. Returns the text
    // RTS shows ("Pickup ready" ...), or nullptr.
    const char* toggle(bool unload);
    // One frame of loading (rts1.exe 0x4E59A0's bulk, liquid and trestle
    // branches; the cranes only report a standing car). Each point serves
    // one car at a time and each car is served by one point; a point keeps
    // its car while the car stays at it, a free point takes the nearest car
    // free (docs/cargo.md, "Several points").
    PickupStep step(float dt, std::span<PickupCar> cars);
    // The stock after a crane took `mass` of an item (CargoTable's).
    void take(float mass);
    // Its stock is somebody else's (a works', industry/works.hpp): as much as this now, kg.
    void set_stock(const float mass) noexcept { stock_ = mass > 0.0f ? mass : 0.0f; }
    // And its cargoes (a works'): of the poured ones only these are loaded,
    // emptied or drained here, whatever its file says; nullopt: its file's
    // word again. A cargo nobody has named is taken as ever, and a
    // locomotive gets its supplies.
    void set_only(const std::optional<std::vector<std::uint16_t>>& kinds);
    // Its points: PickupPoints, 1 without them (its origin).
    [[nodiscard]] std::size_t point_count() const noexcept;
    // A point's rate, in PickupCapacity's units: its own (openRTS's
    // PointSpeeds), else PickupSpeed (1 when none is given).
    [[nodiscard]] float point_speed(std::size_t point) const noexcept;
    // Which car each point serves now (PickupCar::id, else its place in the
    // cars given), kept from frame to frame; in the points' order.
    struct Served {
        std::size_t point{};
        std::uint64_t car{};
    };
    [[nodiscard]] const std::vector<Served>& served() const noexcept { return served_; }

private:
    formats::PickupDescription description_;
    const formats::CargoKind* cargo_ = nullptr;
    std::vector<std::uint16_t> takes_;
    std::vector<std::uint16_t> file_takes_; // as its file says, without set_only
    std::vector<std::uint16_t> drains_;     // a rack's, by set_only; empty: any
    bool limited_ = false;                  // set_only
    bool refused_ = false;                  // by it: what the pickup pours
    std::vector<std::string> takes_unknown_;
    PickupState state_ = PickupState::off;
    float stock_ = -1.0f;
    std::vector<Served> served_;
};

} // namespace openrts::simulation
