// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The consist editor's data of a car (docs/consist-editor.md, stage 3):
// what its .wag or .eng, the files over it and the stock rules come to
// (formats::load_wagon), field by field as the description has them
// (simulation/car_data.hpp: the one the mods read), and an open project's
// own values over them. The project keeps them as the car's companion,
// <project>/Trains/TRAINSET/<folder>/<car>.wag.openrts
// (formats::CarCompanion), so they are the file's: every car of that file
// has them. A value set is read back as the game will read it, and kept
// only when it comes out as it was meant. The content's files are never
// written. Every edit is a step of the editor's one undo (UndoStack). No
// ImGui here: the inspector, MCP and the tests reach all of it.

#include <openrts/core/json5.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/editor/consist.hpp>
#include <openrts/editor/undo.hpp>
#include <openrts/editor/unsaved.hpp>
#include <openrts/formats/car_companion.hpp>
#include <openrts/formats/rolling_stock.hpp>
#include <openrts/reflect/reflect.hpp>
#include <openrts/simulation/train.hpp>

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

namespace openrts::editor {

// Where a value comes from, the later over the earlier.
enum class CarDataFrom : std::uint8_t {
    nowhere, // no file says it: the game's own default
    file,    // the car's .wag / .eng
    rts,     // its .rtswag / .rtseng
    rules,   // the stock rules (TRAINS/OPENRTS/STOCK/*.luau)
    content, // its .openrts companion among the game's files (a mod's)
    project, // the project's
};

// A field of a car's data: one value, a list's item by itself; a list no
// value of which is kept (the lamps) as a whole.
struct CarDataField {
    std::string path;                        // "couplings.2.break_tension"
    const reflect::Member* member = nullptr; // its label, unit and limits
    const reflect::ValueType* type = nullptr;
    std::string_view group; // what it stands under (reflect::Meta::group), its structure's when it has none
    std::string item;       // of a list's item: which one ("at the front", "2")
    std::string twin;       // the same field of the car's other end (a coupler's): its path
    bool kept = false;      // a project can keep another value of it
    bool internal = false;  // the engine's own: only shown
};

// The four sides of a car its data are shown by (docs/car-editor.md).
enum class CarDataSide : std::uint8_t { look, physics, systems, control };
[[nodiscard]] CarDataSide car_data_side(const CarDataField& field);

struct CarDataValue {
    core::json5::Value now;  // as the game reads it with the project's data
    core::json5::Value file; // without them
    CarDataFrom from = CarDataFrom::nowhere;
    bool changed = false;    // the project says another value
    bool given = true;       // some file without them says it (looked for as `from` is)
};

// The same value: a number to the last digit, a file's name whatever its
// letters' case (the game reads the files' text in lower case).
[[nodiscard]] bool same_data(const core::json5::Value& a, const core::json5::Value& b);

// The unit a number of the data is shown in and how many of the field's
// own make one: t, kN, kW and km/h for kg, N, W and m/s; a number too small
// for it stays in its own.
struct ShownUnit {
    std::string name; // translated ("" none)
    double scale = 1.0;
};
[[nodiscard]] ShownUnit shown_unit(std::string_view unit, double value);
// A field's name and a value of it for people, translated: "Mass", "61.5 t".
[[nodiscard]] std::string car_data_label(const CarDataField& field);
[[nodiscard]] std::string car_data_text(const CarDataField& field, const core::json5::Value& value);
// Without which of the car's ends it is: "Breaks at, stretched".
[[nodiscard]] std::string car_data_name(const CarDataField& field);
// The words a number or a text of the field stands for, in its values'
// order: a choice's, a coupler's kinds, the bits of a set. Empty: plain.
[[nodiscard]] std::vector<std::string> car_data_words(const CarDataField& field);

class CarDataModel {
public:
    CarDataModel();
    ~CarDataModel();
    CarDataModel(const CarDataModel&) = delete;
    CarDataModel& operator=(const CarDataModel&) = delete;

    // The stack its steps go on (null: none kept), the game's files (null:
    // nothing is read; given again after they changed, the cars are read
    // again), the installation it never writes into.
    void set_undo(UndoStack* undo) noexcept { undo_ = undo; }
    void set_vfs(const core::Vfs* vfs);
    void set_installation(std::filesystem::path root) { installation_ = std::move(root); }
    // The folder of the project open (empty: none): the companions it has
    // are read. Another one: what was changed and not saved is dropped
    // (unsaved() is asked about before), the steps kept do nothing.
    void set_project(const std::filesystem::path& root);
    // How the game's trains brake now (the player's settings): what the
    // checks of the cars' data and their curves count with.
    void set_train_settings(const simulation::TrainSettings& settings);
    [[nodiscard]] const simulation::TrainSettings& train_settings() const noexcept { return train_settings_; }
    [[nodiscard]] std::uint64_t train_settings_revision() const noexcept { return train_settings_revision_; } // grows as they change
    [[nodiscard]] const std::filesystem::path& project() const noexcept { return project_; }

    // The car as the game reads it with the project's data, and without
    // them; not read: their error. The car's until its data or the game's
    // files change.
    [[nodiscard]] const formats::WagonDefinition& car(const StockItem& item);
    [[nodiscard]] const formats::WagonDefinition& file(const StockItem& item);
    // Its fields in the description's order.
    [[nodiscard]] const std::vector<CarDataField>& fields(const StockItem& item);
    [[nodiscard]] const CarDataField* field(const StockItem& item, std::string_view path);
    // Without `where` it says only the project's values from the files' (the
    // files' text is not looked through: quick, for many cars at once).
    [[nodiscard]] std::optional<CarDataValue> value(const StockItem& item, std::string_view path, bool where = true);
    // The fields the project changes.
    [[nodiscard]] std::vector<std::string> changed(const StockItem& item);

    // Why its data cannot be changed ("" they can): no project is open, its
    // file is not read.
    [[nodiscard]] std::string locked(const StockItem& item);
    // One value on every one of `items` (each file's once), one step; "" done,
    // else why not and nothing is changed. The files' own value: as reset.
    std::string set(std::span<const StockItem> items, std::string_view path, const core::json5::Value& value);
    // The same value in several fields (both couplers'), one step.
    std::string set(std::span<const StockItem> items, const std::vector<std::string>& paths, const core::json5::Value& value);
    // One bit of a value that is a set of them (meta.bits), each car's
    // others left as they are; one step.
    std::string set_bit(std::span<const StockItem> items, const std::vector<std::string>& paths, unsigned bit, bool on);
    // Back to what the files say (no `paths`: every field and every lamp).
    std::string reset(std::span<const StockItem> items, const std::vector<std::string>& paths = {});

    // What stands in the car where its own data say, by its part's key in
    // the car's tree (part_place, car_tree.hpp): its second model, a lamp,
    // a point (by the node it is on, if it is on one).
    struct Standing {
        formats::CarPlace now, file; // with the project's data, and without them
        bool changed = false;        // the project has it elsewhere
        bool leans = true;           // it may lean to its side (a lamp cannot)
    };
    [[nodiscard]] std::optional<Standing> standing(const StockItem& item, std::string_view key);
    // It stands there from now on: one step, `name` in its name (the
    // part's). To the millimetre and the hundredth of a degree; what was not
    // moved keeps its own digits. "" done.
    std::string stand(const StockItem& item, std::string_view key, const formats::CarPlace& place, std::string_view name);
    // Where the files have it again.
    std::string stand_back(const StockItem& item, std::string_view key, std::string_view name);

    // The car's points with names and the models on them (formats::CarAttach):
    // a new one, or `attach` in place of the one named `was`; one step named
    // `step`. "" done, else why not.
    std::string put_attach(const StockItem& item, const formats::CarAttach& attach, std::string_view was, const std::string& step);
    std::string take_attach(const StockItem& item, std::string_view name);
    // What is said of the car's mirrors by hand (formats::CarMirror): this
    // one, in place of what was said of the same node and point; nothing of
    // `node` any more, but what the files under say. One step each; "" done.
    std::string mark_mirror(const StockItem& item, const formats::CarMirror& mark);
    std::string unmark_mirrors(const StockItem& item, std::string_view node);
    // Files of the project's Content are called otherwise now (first ->
    // second, paths in Content): what the companions on the disk were
    // changed to is taken in, the points not saved yet name them so too.
    void files_moved(const std::vector<std::pair<std::string, std::string>>& moved);
    // `wanted`, or with a number after it when the car has one of the name.
    [[nodiscard]] std::string free_attach_name(const StockItem& item, std::string_view wanted);

    // A value being typed in a field that has not been left: `waits`, there
    // is one; `take`, as Enter takes it ("" taken, else why not). Whoever
    // asks unsaved() or saves has it counted and taken first.
    struct Typed {
        std::function<bool()> waits;
        std::function<std::string()> take;
    };
    void set_typed(Typed typed) { typed_ = std::move(typed); }

    // Changes in no file yet: a car's, any car's, the companions' names.
    [[nodiscard]] bool unsaved(const StockItem& item) const;
    // The project says something of this car's file, saved or not.
    [[nodiscard]] bool keeps(const StockItem& item) const;
    [[nodiscard]] bool unsaved() const;
    [[nodiscard]] std::vector<std::string> unsaved_files() const;
    // Every changed companion into the project (one that says nothing over
    // the files is taken away); "" done.
    std::string save();
    // What save() would write, for the autosave ("car", by the companion's
    // path in the game's files), and one of them as its file
    // (editor/unsaved.hpp); a copy's put back, not saved ("" done).
    void unsaved_parts(std::vector<UnsavedPart>& out) const;
    [[nodiscard]] project::AutosaveStore::Make unsaved_files(const UnsavedPart& part) const;
    std::string restore(const project::AutosaveCopy& copy);
    // The project's companion of a car (empty: no project).
    [[nodiscard]] std::filesystem::path companion_file(const StockItem& item) const;

    // The project's companions as they are now, saved or not, by their
    // paths in the game's files: what the game is to read in their place.
    [[nodiscard]] std::map<std::string, std::string> companions() const;
    // Grows whenever something of the above is another.
    [[nodiscard]] std::uint64_t revision() const noexcept { return revision_; }

private:
    struct Car;
    struct Kept;
    struct Session;

    Car& read(const StockItem& item);
    void read_now(Car& car);
    [[nodiscard]] formats::WagonDefinition load(const Car& car, const formats::CarCompanion& companion);
    [[nodiscard]] const formats::WagonRules& rules();
    // The companion in force: the project's, else the one of the game's files.
    [[nodiscard]] const formats::CarCompanion& companion_of(const Car& car) const;
    void put(const std::string& key, const formats::CarCompanion& companion);
    [[nodiscard]] formats::CarCompanion content_companion(const std::string& path) const;
    template <typename Change> std::string edit(std::span<const StockItem> items, const std::string& name, Change&& change);
    // A step's way from `from` to `to` over a companion another program has
    // changed since: the values it changed, where they still stand.
    void put_over(const std::string& key, const formats::CarCompanion& from, const formats::CarCompanion& to);
    std::string set_one(Car& car, const CarDataField& field, const core::json5::Value& value, formats::CarCompanion& companion);
    void reset_one(Car& car, const CarDataField& field, formats::CarCompanion& companion);
    void settle(const Car& car, formats::CarCompanion& companion) const;
    // `key` at `place` in `companion`; "" done.
    std::string stand_one(Car& car, std::string_view key, const formats::CarPlace& place, formats::CarCompanion& companion);
    // The lamps moved between `was` and `is`, moved in `companion` too;
    // `there`: only one that stands in it where it did in `was`.
    void carry_lamps(Car& car, const formats::WagonDefinition& was, const formats::WagonDefinition& is, formats::CarCompanion& companion, bool there);
    // The same of the points: made, changed and taken away.
    void carry_points(Car& car, const formats::WagonDefinition& was, const formats::WagonDefinition& is, formats::CarCompanion& companion, bool there);
    // The same of the marks of its mirrors.
    void carry_mirrors(const formats::WagonDefinition& was, const formats::WagonDefinition& is, formats::CarCompanion& companion);
    // The marks of `node` ("" all) out of the companion, the content's own back.
    void reset_mirrors(const Car& car, formats::CarCompanion& companion, std::string_view node);
    std::string put_point(Car& car, const formats::CarAttach& attach, std::string_view was, formats::CarCompanion& companion);
    // What another program wrote into the project's file since: taken, with
    // the values changed here over it. "" done.
    std::string take_outside(const std::string& key);
    [[nodiscard]] std::string in_project(const std::filesystem::path& file) const; // a companion as errors name it
    [[nodiscard]] std::string refused(const std::filesystem::path& file) const;

    Typed typed_;
    UndoStack* undo_ = nullptr;
    const core::Vfs* vfs_ = nullptr;
    std::uint64_t generation_ = ~std::uint64_t{0};
    std::filesystem::path installation_, project_;
    std::optional<formats::WagonRules> rules_;
    simulation::TrainSettings train_settings_;
    std::uint64_t train_settings_revision_ = 0;
    // By the companion's path in the game's files, folded.
    std::map<std::string, std::unique_ptr<Car>> cars_;
    std::map<std::string, std::unique_ptr<Kept>> kept_;
    // The steps on the stack reach the model through this; another project
    // gets a new one, so the old one's steps find theirs gone.
    std::shared_ptr<Session> session_;
    std::uint64_t revision_ = 0;
};

} // namespace openrts::editor
