// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The consist editor's model (docs/consist-editor.md, stages 1 and 2): a
// consist open as a document (formats::ConsistDocument: the .con kept
// whole), what its cars' files say (their length, mass, axles, couplers,
// model), the totals, the checks, and its edits as steps of the editor's
// undo (UndoStack, the map editor's one stack): the cars, one or several
// chosen together, and their settings as the .con says them. The cars one
// can take and the consists there are, listed from the game's files. No
// ImGui here: the window, MCP and the tests reach all of it.

#include <openrts/core/vfs.hpp>
#include <openrts/editor/undo.hpp>
#include <openrts/formats/cargo.hpp>
#include <openrts/formats/consist_document.hpp>
#include <openrts/formats/rolling_stock.hpp>

#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace openrts::simulation {
struct TrainSettings;
}

namespace openrts::editor {

// A car of the game's files: TRAINS/TRAINSET/<folder>/<name>.eng or .wag.
struct StockItem {
    std::string folder;
    std::string name;
    bool engine = false;
    auto operator<=>(const StockItem&) const = default;
};
// The car of a path TRAINS/TRAINSET/<folder>/<name>.eng or .wag (any case;
// a folder of folders is none).
[[nodiscard]] std::optional<StockItem> stock_item_of(std::string_view path);
// Every car there is, by folder, then name.
[[nodiscard]] std::vector<StockItem> list_stock(const core::Vfs& vfs);
// Every consist there is (TRAINS/CONSISTS_RTS, TRAINS/CONSISTS and the
// folders in them): virtual paths.
[[nodiscard]] std::vector<std::string> list_consists(const core::Vfs& vfs);
// The items whose name or folder has every word of `search` (no case),
// locomotives and/or wagons; at most `limit`.
[[nodiscard]] std::vector<const StockItem*> find_stock(const std::vector<StockItem>& stock, std::string_view search, bool engines, bool wagons,
                                                       std::size_t limit);

// What a car's files say.
struct ConsistCarInfo {
    bool file_there = false;
    std::string error;      // its file not read: why
    std::string title;      // the file's Name, for people ("" none)
    formats::WagonKind kind = formats::WagonKind::unknown;
    bool has_engine = false;
    float length{}, mass{}; // m, kg
    float width{}, height{}; // m
    float pair_load{};       // kg: formats::WagonDefinition::pair_load
    int axles{};
    std::string shape;      // as its file names it ("" none)
    bool shape_there = false;
    // The couplers' types (formats::Coupling::type) at the car's own front
    // and rear ends.
    std::uint8_t coupler_front{}, coupler_rear{};
    // What of its data does not hold together (car_checks.hpp), in words.
    std::vector<std::string> data_issues;
    [[nodiscard]] bool read() const noexcept { return file_there && error.empty(); }
};
// `settings`: how the game's trains brake, its data checked with them
// (car_checks.hpp); null: not checked.
[[nodiscard]] ConsistCarInfo car_info(const core::Vfs& vfs, std::string_view folder, std::string_view name, bool engine,
                                      const simulation::TrainSettings* settings = nullptr);
// The same of a car read already (with a project's data: car_data.hpp).
[[nodiscard]] ConsistCarInfo car_info(const core::Vfs& vfs, std::string_view folder, const formats::WagonDefinition& car,
                                      const simulation::TrainSettings* settings = nullptr);

struct ConsistTotals {
    std::size_t cars = 0;
    std::size_t engines = 0;
    std::size_t unread = 0; // cars whose files are not read: not in the sums
    double length = 0.0;    // m
    double mass = 0.0;      // kg, their loads' too
    double load = 0.0;      // kg: the loads the consist gives them
    int axles = 0;
};

enum class ConsistIssueKind : std::uint8_t {
    empty,         // no cars
    no_engine,     // a warning
    unnamed,       // a car's block names no file
    no_file,       // the car's .wag / .eng is not there
    unreadable,    // it is there and cannot be read
    no_model,      // it names no shape
    model_missing, // the shape's file is not there
    couplers,      // different couplers at a joint (`car` and the next)
    load_model,    // a load's shape is not there
    load_refused,  // a load that names a cargo no pickup would work on the car
    data,          // its data do not hold together (car_checks.hpp)
};
struct ConsistIssue {
    static constexpr std::size_t whole = ~std::size_t{0};
    ConsistIssueKind kind{};
    bool warning = false;
    std::size_t car = whole; // from 0; `whole`: the consist's
    std::string name;        // the car's "folder/file"
    std::string detail;      // the path missing, the reader's reason, the two couplers
};
// A problem in plain words, translated (ui::tr): one line.
[[nodiscard]] std::string consist_issue_text(const ConsistIssue& issue);
// A coupler type's name, translated.
[[nodiscard]] std::string coupler_name(std::uint8_t type);
// The problems of `cars` with what their files say (`infos`, by index).
[[nodiscard]] std::vector<ConsistIssue> check_consist(const std::vector<formats::ConsistCar>& cars, const std::vector<ConsistCarInfo>& infos);
// `loads`: the mass of each car's loads, kg (none: no loads).
[[nodiscard]] ConsistTotals consist_totals(const std::vector<formats::ConsistCar>& cars, const std::vector<ConsistCarInfo>& infos,
                                           const std::vector<double>& loads = {});

// What the game knows of cargo (docs/cargo.md), read once: the kinds, the
// cars' loading, the cargo objects every route has.
struct ConsistCargo {
    formats::CargoKinds kinds;
    formats::CargoDescriptions cars;
    std::vector<formats::CargoObject> objects;
};
[[nodiscard]] ConsistCargo load_consist_cargo(const core::Vfs& vfs);
// A kind's name as the players see it.
[[nodiscard]] std::string cargo_kind_name(const formats::CargoKind& kind);
// The loading description of a car (null: none, nothing is loaded on it).
[[nodiscard]] const formats::WagonCargoDescription* car_loading(const ConsistCargo& cargo, const formats::ConsistCar& car);
// The kinds a pickup pours into a car so described.
[[nodiscard]] std::vector<const formats::CargoKind*> kinds_for(const ConsistCargo& cargo, const formats::WagonCargoDescription* loading);
// What a FreightAnim block comes to on a car (simulation::CarCargo::take_consist_load,
// the game's own rule).
struct ConsistLoad {
    bool worked = false; // a load the pickups work; else fastened to the car
    std::string why;     // it names a cargo and is not worked: why (translated)
    double mass = 0.0;   // kg on the car
};
[[nodiscard]] ConsistLoad consist_load(const ConsistCargo& cargo, const formats::ConsistCar& car, const ConsistCarInfo& info,
                                       const formats::ConsistFreight& freight);
// The most a car may carry by its loading description, else by its loaded
// pair (simulation::CarCargo::mass_limit), kg (0: not said).
[[nodiscard]] double load_limit(const ConsistCargo& cargo, const formats::ConsistCar& car, const ConsistCarInfo& info);
// A car full of a kind: as much as a loader would pour (its room, no more
// than its limit); a car no pickup pours into: the kind alone, 1 t.
[[nodiscard]] formats::ConsistFreight full_load(const ConsistCargo& cargo, const formats::ConsistCar& car, const ConsistCarInfo& info,
                                                const formats::CargoKind& kind);
// Where the game finds a load's shape: the car's folder, TRAINS/OBJECTS, GLOBAL/SHAPES.
[[nodiscard]] std::optional<core::VirtualPath> load_shape_path(const core::Vfs& vfs, std::string_view folder, std::string_view shape);
// The models (.s) of a car's folder, by name.
[[nodiscard]] std::vector<std::string> list_car_shapes(const core::Vfs& vfs, std::string_view folder);
// A load in a few words: "Coal, 45.0 t", "star.s".
[[nodiscard]] std::string load_text(const ConsistCargo& cargo, const formats::ConsistFreight& freight);

// What to set on cars: only what is given, each on every one of them.
struct ConsistCarChange {
    std::optional<bool> cold;                       // locomotives only
    std::optional<std::optional<float>> handbrake;  // per cent; an empty one: not said
    std::optional<std::uint8_t> chocks;             // ConsistEntry::place_drag
    std::optional<formats::BrakeShoe> shoe_front, shoe_rear;
};

// How a click chooses: it alone, it added or taken away (Ctrl), all from the
// last one clicked to it (Shift).
enum class ConsistChoose : std::uint8_t { replace, toggle, range };

struct ConsistSelection {
    std::vector<std::size_t> cars; // in order
    std::size_t active = 0;        // one of them
};

// A path inside `root` (or `root` itself); false for an empty root.
[[nodiscard]] bool path_inside(const std::filesystem::path& file, const std::filesystem::path& root);

class CarDataModel;

class ConsistModel {
public:
    ConsistModel();
    ~ConsistModel();
    ConsistModel(const ConsistModel&) = delete;
    ConsistModel& operator=(const ConsistModel&) = delete;

    // The stack its steps go on (null: none kept), the game's files its
    // cars are read from (null: nothing is read), the installation it
    // never writes into.
    void set_undo(UndoStack* undo) noexcept { undo_ = undo; }
    void set_vfs(const core::Vfs* vfs);
    void set_installation(std::filesystem::path root) { installation_ = std::move(root); }
    // The cars' data of the open project (null: the files' alone): what it
    // says of a car goes into the lengths, the masses and the problems.
    void set_car_data(CarDataModel* data) noexcept { car_data_ = data; }

    // A consist open ("" done, else why not). The steps of the one open
    // before do nothing from now on.
    std::string make_new(std::string_view name);
    std::string open_file(const std::filesystem::path& file);
    // By RTS's lookup (a name) or a virtual path, from the game's files.
    std::string open_game(std::string_view name);
    std::string open_bytes(std::string_view bytes, std::string from);
    // A copy of one not saved then (the autosave): as open_bytes, but still
    // not saved, into `file` when it had one.
    std::string restore(std::string_view bytes, const std::filesystem::path& file, std::string from);
    void close();
    [[nodiscard]] bool open() const noexcept { return document_.ok(); }

    // Written to `file` (its folders made). Refused inside the
    // installation. "" done.
    std::string save(const std::filesystem::path& file);
    // Where it was last saved or opened from on the disk (empty: new, or
    // from the game's files: `from` says which).
    [[nodiscard]] const std::filesystem::path& file() const noexcept { return file_; }
    [[nodiscard]] const std::string& from() const noexcept { return from_; }
    [[nodiscard]] bool unsaved() const { return open() && !(document_ == saved_); }
    // Its file may be written by "Save" as it is (it is no content's file).
    [[nodiscard]] bool own_file() const;

    [[nodiscard]] const formats::ConsistDocument& document() const noexcept { return document_; }
    [[nodiscard]] const std::vector<formats::ConsistCar>& cars() const noexcept { return document_.cars(); }

    // Edits, each one step of the undo; "" done, else why not.
    std::string add(std::size_t at, const StockItem& car, bool flipped = false);
    std::string remove(std::size_t index);
    std::string move(std::size_t from, std::size_t to);
    std::string flip(std::size_t index);
    std::string duplicate(std::size_t index);
    // The consist's name; the one it shows (Name) with it when they are alike.
    std::string rename(std::string_view name);

    // The same with every chosen car, one step.
    std::string remove_chosen();
    std::string flip_chosen();
    // Turned round as one: their order and each of them.
    std::string turn_chosen_round();
    std::string duplicate_chosen(); // once more behind the last of them
    std::string shift_chosen(bool towards_tail);
    // Put where car `to` is (behind it when they come from ahead of it).
    std::string move_chosen(std::size_t to);
    // Put together at a joint (before car `joint`; the cars' count: behind
    // the last), in their order; the others keep theirs on either side of
    // it. They stand so already: nothing, no step.
    std::string move_chosen_to_joint(std::size_t joint);
    // Kept to be put into this consist or another one opened after it.
    std::string copy_chosen();
    std::string cut_chosen();
    std::string paste(std::size_t at);
    [[nodiscard]] std::size_t copied() const noexcept { return clipboard_.size(); }
    // Another consist's cars, all of them, before car `at`.
    std::string insert_game(std::size_t at, std::string_view name);
    std::string insert_file(std::size_t at, const std::filesystem::path& file);
    std::string insert_bytes(std::size_t at, std::string_view bytes, const std::string& from);

    // The consist's own values (nullopt: not said, the block taken out).
    std::string set_max_velocity(std::optional<float> value); // m/s
    std::string set_durability(std::optional<float> value);
    std::string set_title(std::string_view title);
    // Cars' settings and their loads (FreightAnim), one step for all of
    // `cars`: a load added, the load of a number changed (on every car that
    // has so many), taken off, or all of a car's loads put in place of those
    // it has.
    std::string change(std::span<const std::size_t> cars, const ConsistCarChange& change);
    std::string add_load(std::span<const std::size_t> cars, const formats::ConsistFreight& load);
    // Each by its car's room and limit (full_load).
    std::string add_full_load(std::span<const std::size_t> cars, std::string_view kind);
    // `edit` changes the load as it is on each car: what it leaves stays.
    using LoadEdit = std::function<void(std::size_t car, formats::ConsistFreight& load)>;
    std::string change_load(std::span<const std::size_t> cars, std::size_t load, const LoadEdit& edit);
    std::string remove_load(std::span<const std::size_t> cars, std::size_t load);
    std::string set_loads(std::span<const std::size_t> cars, const std::vector<formats::ConsistFreight>& loads);

    // What the game knows of cargo, read when first asked for.
    [[nodiscard]] const ConsistCargo& cargo();
    // The mass of each car's loads, kg.
    [[nodiscard]] const std::vector<double>& loads();
    // What the cars' files say, the totals, the problems: as of now.
    [[nodiscard]] const std::vector<ConsistCarInfo>& infos();
    [[nodiscard]] ConsistTotals totals();
    [[nodiscard]] const std::vector<ConsistIssue>& issues();
    // Grows whenever the consist shown changes (an edit, an undo, another
    // one opened).
    [[nodiscard]] std::uint64_t revision() const noexcept { return revision_; }
    // The cars chosen (one at least while there are cars, in order) and the
    // one of them the last click was on.
    [[nodiscard]] std::size_t chosen() const noexcept { return selection_.active; }
    [[nodiscard]] const std::vector<std::size_t>& selection() const noexcept { return selection_.cars; }
    [[nodiscard]] bool is_chosen(std::size_t index) const noexcept;
    void choose(std::size_t index, ConsistChoose how = ConsistChoose::replace);
    void choose_cars(std::vector<std::size_t> cars, std::size_t active);
    void choose_all();

private:
    template <typename Edit> std::string step(const char* name, ConsistSelection after, Edit&& edit);
    template <typename Edit> std::string each(const char* name, std::span<const std::size_t> cars, Edit&& edit);
    void set_document(formats::ConsistDocument document, ConsistSelection selection);
    [[nodiscard]] std::string no_cars(std::span<const std::size_t> cars) const;
    void refresh();
    const ConsistCargo& cargo_read();
    void opened(formats::ConsistDocument document, std::filesystem::path file, std::string from);

    UndoStack* undo_ = nullptr;
    const core::Vfs* vfs_ = nullptr;
    CarDataModel* car_data_ = nullptr;
    std::uint64_t car_data_revision_ = 0, train_settings_revision_ = 0;
    std::filesystem::path installation_;
    formats::ConsistDocument document_, saved_;
    std::filesystem::path file_;
    std::string from_;
    ConsistSelection selection_;
    std::size_t anchor_ = 0; // where Shift's run starts
    std::vector<std::string> clipboard_; // cars' blocks
    std::uint64_t revision_ = 0;
    // The steps on the stack reach the model through this; a new consist
    // gets a new one, so the old one's steps find theirs gone.
    struct Session;
    std::shared_ptr<Session> session_;
    // What the files say, by "folder/name.ext" (read once per generation
    // of the game's files).
    std::map<std::string, ConsistCarInfo> cache_;
    std::uint64_t cache_generation_ = ~std::uint64_t{0};
    std::vector<ConsistCarInfo> infos_;
    std::vector<double> loads_;
    std::vector<ConsistIssue> issues_;
    std::uint64_t refreshed_ = ~std::uint64_t{0};
    std::optional<ConsistCargo> cargo_;
};

} // namespace openrts::editor
