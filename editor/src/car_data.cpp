// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/editor/car_data.hpp>

#include <openrts/assets/car_model.hpp>
#include <openrts/core/core.hpp>
#include <openrts/core/hash.hpp>
#include <openrts/editor/car_tree.hpp>
#include <openrts/project/build.hpp>
#include <openrts/simulation/car_data.hpp>
#include <openrts/simulation/stock_rules.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <set>
#include <utility>

namespace openrts::editor {

using ui::tr;
using ui::trf;
namespace json5 = core::json5;

namespace {

constexpr std::string_view engine_prefix = "engine.";
// Lists no field of which is kept: standing(), stand(), put_attach().
constexpr std::string_view lamps_field = "lights", points_field = "attached";

// A field of a car by its path, the engine's own ones too.
reflect::Place place_in(const formats::WagonDefinition& car, const std::string_view path) {
    // Read only: place_of gives addresses, nothing is written through them.
    auto& open = const_cast<formats::WagonDefinition&>(car);
    if (path.starts_with(engine_prefix)) {
        if (!car.engine) return {};
        return reflect::place_of(reflect::type_of<formats::EngineDefinition>(), &*open.engine, path.substr(engine_prefix.size()));
    }
    return reflect::place_of(reflect::type_of<formats::WagonDefinition>(), &open, path);
}

std::optional<json5::Value> value_in(const formats::WagonDefinition& car, const std::string_view path) {
    const auto place = place_in(car, path);
    if (!place.type || !place.address) return std::nullopt;
    return reflect::to_json5(*place.type, place.address);
}

bool same(const std::optional<json5::Value>& a, const std::optional<json5::Value>& b) {
    return a.has_value() == b.has_value() && (!a || same_data(*a, *b));
}

formats::CarValue car_value(const reflect::ValueType& type, const json5::Value& value) {
    switch (value.kind) {
    case json5::Kind::boolean: return value.boolean;
    case json5::Kind::number:
        if (type.kind == reflect::Kind::integer) return static_cast<std::int64_t>(value.number);
        return value.number;
    case json5::Kind::string: return value.string;
    default: return std::monostate{};
    }
}

// The word of a '|'-parted list; none: "".
std::string_view word_at(std::string_view words, std::size_t index) {
    for (; !words.empty(); --index) {
        const auto end = (std::min)(words.find('|'), words.size());
        if (index == 0) return words.substr(0, end);
        words.remove_prefix((std::min)(end + 1, words.size()));
    }
    return {};
}

// The fields under one member (or a list's item), each by its path.
// `under`: what is said of it so far (its path, group, item).
void list_fields(const reflect::Member& member, const reflect::ValueType& type, const void* address, CarDataField under, std::vector<CarDataField>& out) {
    if (type.kind == reflect::Kind::structure && type.structure) {
        for (const auto& inner : type.structure->members) {
            if (!inner.address) continue;
            auto field = under;
            field.path += "." + inner.name;
            if (!inner.meta.group.empty()) field.group = inner.meta.group;
            field.internal = field.internal || inner.meta.internal;
            list_fields(inner, inner.type, inner.address(address), std::move(field), out);
        }
        return;
    }
    if (type.kind == reflect::Kind::list && type.element) {
        std::vector<CarDataField> items;
        for (std::size_t i = 0; i < type.size(address); ++i) {
            auto field = under;
            field.path += "." + std::to_string(i + 1);
            field.item = word_at(member.meta.items, i);
            if (field.item.empty()) field.item = std::to_string(i + 1);
            list_fields(member, *type.element, type.item(address, i), std::move(field), items);
        }
        // The car's two ends: each one's field knows the other's.
        if (type.fixed == 2 && type.element->kind == reflect::Kind::structure && items.size() % 2 == 0) {
            const auto half = items.size() / 2;
            for (std::size_t i = 0; i < half; ++i) {
                items[i].twin = items[half + i].path;
                items[half + i].twin = items[i].path;
            }
        }
        // A list whose items the project cannot keep is one field, its length.
        if (std::any_of(items.begin(), items.end(), [](const CarDataField& field) { return field.kept; })) {
            out.insert(out.end(), items.begin(), items.end());
            return;
        }
    }
    under.member = &member;
    under.type = &type;
    under.kept = !under.internal && formats::CarCompanion::keeps(under.path);
    out.push_back(std::move(under));
}

std::vector<CarDataField> list_fields(const formats::WagonDefinition& car) {
    std::vector<CarDataField> out;
    const auto all = [&](const reflect::TypeInfo& type, const void* object, const std::string& prefix) {
        for (const auto& member : type.members)
            if (member.address)
                list_fields(member, member.type, member.address(object), {.path = prefix + member.name, .group = member.meta.group, .internal = member.meta.internal}, out);
    };
    all(reflect::type_of<formats::WagonDefinition>(), &car, "");
    if (car.engine) all(reflect::type_of<formats::EngineDefinition>(), &*car.engine, std::string(engine_prefix));
    return out;
}

// A number with no more digits than a person reads in it.
std::string number_text(const double value) {
    if (value == 0.0) return "0";
    if (!std::isfinite(value)) return "?";
    const auto size = static_cast<int>(std::floor(std::log10(std::abs(value))));
    char buffer[400];
    std::snprintf(buffer, sizeof buffer, "%.*f", std::clamp(4 - size, 0, 9), value);
    std::string text = buffer;
    if (text.find('.') != std::string::npos) {
        while (text.back() == '0') text.pop_back();
        if (text.back() == '.') text.pop_back();
    }
    return text == "-0" ? "0" : text;
}

std::optional<std::string> file_bytes(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return std::nullopt;
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

const CarDataField* field_of(const std::vector<CarDataField>& fields, const std::string_view path) {
    const auto it = std::find_if(fields.begin(), fields.end(), [&](const CarDataField& field) { return field.path == path; });
    return it == fields.end() ? nullptr : &*it;
}

const core::VirtualPath& trainset() {
    static const auto path = core::VirtualPath::parse("TRAINS/TRAINSET").value_or(core::VirtualPath{});
    return path;
}

// Why the description refuses a value (its type, its limits).
std::string refusal(const CarDataField& field, const simulation::CarDataResult& result) {
    const auto label = car_data_label(field);
    json5::Value limit;
    limit.kind = json5::Kind::number;
    limit.number = result.limit;
    switch (result.error) {
    case simulation::CarDataError::none: return {};
    case simulation::CarDataError::finite: return trf("%s: a number is expected", label.c_str());
    case simulation::CarDataError::below: return trf("%s: no less than %s", label.c_str(), car_data_text(field, limit).c_str());
    case simulation::CarDataError::above: return trf("%s: no more than %s", label.c_str(), car_data_text(field, limit).c_str());
    case simulation::CarDataError::whole: return trf("%s: a list: set its values one by one", label.c_str());
    case simulation::CarDataError::internal: return trf("%s: the engine's own, only shown", label.c_str());
    default: return trf("%s: this value does not fit", label.c_str());
    }
}

// The six numbers of a place, by their fields' names (simulation/car_data.cpp).
constexpr std::pair<const char*, float formats::CarPlace::*> place_numbers[] = {
    {"x", &formats::CarPlace::x},     {"y", &formats::CarPlace::y},         {"z", &formats::CarPlace::z},
    {"yaw", &formats::CarPlace::yaw}, {"pitch", &formats::CarPlace::pitch}, {"roll", &formats::CarPlace::roll}};

// `wanted` as a person sets it: to the millimetre and the hundredth of a
// degree; a number that did not move as it `was`.
formats::CarPlace set_by_hand(const formats::CarPlace& wanted, const formats::CarPlace& was) {
    formats::CarPlace out;
    for (const auto& [name, number] : place_numbers) {
        const bool turn = number == &formats::CarPlace::yaw || number == &formats::CarPlace::pitch || number == &formats::CarPlace::roll;
        const double finer = turn ? 100.0 : 1000.0, low = was.*number;
        double value = std::isfinite(wanted.*number) ? wanted.*number : low;
        if (turn) value = formats::whole_turn(static_cast<float>(value));
        else value = std::clamp(value, -200.0, 200.0);
        const double apart = turn ? std::abs(static_cast<double>(formats::whole_turn(static_cast<float>(value - low)))) : std::abs(value - low);
        out.*number = apart < 0.5 / finer ? was.*number : static_cast<float>(std::round(value * finer) / finer + 0.0);
    }
    return out;
}

} // namespace

bool same_data(const json5::Value& a, const json5::Value& b) {
    if (a.kind != b.kind) return false;
    switch (a.kind) {
    case json5::Kind::null: return true;
    case json5::Kind::boolean: return a.boolean == b.boolean;
    case json5::Kind::number: return a.number == b.number || (std::isnan(a.number) && std::isnan(b.number));
    case json5::Kind::string: return core::fold_case(a.string) == core::fold_case(b.string);
    case json5::Kind::array:
        return a.items.size() == b.items.size() && std::equal(a.items.begin(), a.items.end(), b.items.begin(), same_data);
    case json5::Kind::object:
        return a.members.size() == b.members.size() && std::equal(a.members.begin(), a.members.end(), b.members.begin(), [](const auto& x, const auto& y) {
                   return x.first == y.first && same_data(x.second, y.second);
               });
    }
    return false;
}

ShownUnit shown_unit(const std::string_view unit, const double value) {
    struct Unit {
        std::string_view own, shown;
        double scale;
    };
    static constexpr Unit units[] = {{"kg", "t", 1000.0}, {"N", "kN", 1000.0}, {"watts", "kW", 1000.0}, {"N/m", "kN/m", 1000.0}, {"m/s", "km/h", 1.0 / 3.6}};
    for (const auto& known : units) {
        if (known.own != unit) continue;
        if (value != 0.0 && std::abs(value) / known.scale < 0.1) break;
        return {tr(std::string(known.shown).c_str()), known.scale};
    }
    return {unit.empty() ? std::string() : std::string(tr(std::string(unit).c_str())), 1.0};
}

CarDataSide car_data_side(const CarDataField& field) {
    // What the driver works with, whatever it stands under.
    static constexpr std::string_view handles[] = {"engine.throttle_notches", "engine.max_slaves", "engine.sanding_speed", "engine.max_sanding_time"};
    // What of the car itself is seen of it.
    static constexpr std::string_view seen[] = {"name", "display_name", "kind", "width", "height", "passenger_capacity"};
    const auto one_of = [&](const auto& paths) { return std::find(std::begin(paths), std::end(paths), field.path) != std::end(paths); };
    if (field.group == "The game's own" || one_of(handles)) return CarDataSide::control;
    if (field.group == "Models and sounds" || one_of(seen)) return CarDataSide::look;
    if (field.group == "Car" || field.group == "Couplers" || field.group == "Drag and adhesion" || field.group == "Derailment") return CarDataSide::physics;
    return CarDataSide::systems;
}

std::string car_data_name(const CarDataField& field) {
    return field.member && !field.member->meta.label.empty() ? std::string(tr(std::string(field.member->meta.label).c_str())) : field.path;
}

std::string car_data_label(const CarDataField& field) {
    if (!field.member || field.member->meta.label.empty()) return field.path;
    return field.item.empty() ? car_data_name(field) : car_data_name(field) + ", " + tr(field.item.c_str());
}

std::vector<std::string> car_data_words(const CarDataField& field) {
    std::vector<std::string> out;
    if (!field.member || !field.type) return out;
    const auto& meta = field.member->meta;
    if (field.type->kind == reflect::Kind::choice) {
        for (std::size_t i = 0; i < field.type->choices.size(); ++i) {
            const auto name = word_at(meta.names, i);
            out.emplace_back(tr(name.empty() ? field.type->choices[i].second.c_str() : std::string(name).c_str()));
        }
        return out;
    }
    const auto words = meta.names.empty() ? meta.bits : meta.names;
    for (std::size_t i = 0;; ++i) {
        const auto word = word_at(words, i);
        if (word.empty()) return out;
        out.emplace_back(tr(std::string(word).c_str()));
    }
}

std::string car_data_text(const CarDataField& field, const json5::Value& value) {
    switch (value.kind) {
    case json5::Kind::null: return tr("not given");
    case json5::Kind::boolean: return value.boolean ? tr("yes") : tr("no");
    case json5::Kind::string: {
        if (!field.type || field.type->kind != reflect::Kind::choice) return value.string;
        const auto& choices = field.type->choices;
        for (std::size_t i = 0; i < choices.size(); ++i)
            if (choices[i].second == value.string)
                if (const auto name = field.member ? word_at(field.member->meta.names, i) : std::string_view(); !name.empty()) return tr(std::string(name).c_str());
        return tr(value.string.c_str());
    }
    case json5::Kind::number: {
        if (field.member && value.number >= 0.0 && value.number < 65536.0) {
            const auto whole = static_cast<std::size_t>(value.number);
            if (const auto name = word_at(field.member->meta.names, whole); !name.empty()) return tr(std::string(name).c_str());
            if (!field.member->meta.bits.empty()) {
                std::string all;
                for (std::size_t bit = 0; bit < 16; ++bit)
                    if (const auto name = word_at(field.member->meta.bits, bit); (whole >> bit & 1u) != 0 && !name.empty())
                        all += (all.empty() ? "" : ", ") + std::string(tr(std::string(name).c_str()));
                return all.empty() ? tr("none") : all;
            }
        }
        const auto unit = shown_unit(field.member ? field.member->meta.unit : std::string_view(), value.number);
        return number_text(value.number / unit.scale) + (unit.name.empty() ? "" : " " + unit.name);
    }
    case json5::Kind::array: return trf("%s items", std::to_string(value.items.size()).c_str());
    case json5::Kind::object: return {};
    }
    return {};
}

// A car's files, read for the game's files as they are.
struct CarDataModel::Car {
    std::string key;           // its companion's path, folded
    core::VirtualPath path;    // the same as written
    StockItem item;
    formats::CarSource source;
    formats::CarCompanion content; // the companion among the game's files (empty: none)
    formats::WagonDefinition file; // without the project's data
    formats::WagonDefinition bare; // without the stock rules either
    bool ruled = false;            // `bare` is another
    std::vector<CarDataField> fields;
    formats::WagonDefinition now;  // with the project's data
    formats::CarCompanion read_with; // what `now` was read with
    bool own = false;                // `now` is not `file`
    std::vector<bool> said;          // of `fields`: which ones the project's companion says otherwise
};

// A car's companion of the project.
struct CarDataModel::Kept {
    std::string path;            // its path among the game's files
    std::filesystem::path file;  // the project's file
    std::optional<std::string> disk; // its bytes as last read or written (none: no file)
    formats::CarCompanion saved; // what it says; without one, what the game's files say
    formats::CarCompanion now;
    std::uint64_t taken = 0; // how many times another program's text was taken
};

struct CarDataModel::Session {
    CarDataModel* model = nullptr;
};

CarDataModel::CarDataModel() : session_(std::make_shared<Session>(Session{this})) {}

CarDataModel::~CarDataModel() {
    session_->model = nullptr;
}

void CarDataModel::set_vfs(const core::Vfs* vfs) {
    const auto generation = vfs ? vfs->generation() : 0;
    if (vfs_ == vfs && generation_ == generation) return;
    vfs_ = vfs;
    generation_ = generation;
    cars_.clear();
    rules_.reset();
    ++revision_;
}

void CarDataModel::set_project(const std::filesystem::path& root) {
    if (root == project_) return;
    project_ = root;
    kept_.clear();
    session_->model = nullptr;
    session_ = std::make_shared<Session>(Session{this});
    ++revision_;
    if (project_.empty()) return;
    // <project>/Trains/TRAINSET/<folder>/<car>.wag.openrts
    const auto each = [](const std::filesystem::path& folder, const auto& take) {
        std::error_code error;
        for (auto it = std::filesystem::directory_iterator(folder, error); !error && it != std::filesystem::directory_iterator(); it.increment(error)) take(it->path());
    };
    each(project_ / "Trains" / "TRAINSET", [&](const std::filesystem::path& folder) {
        each(folder, [&](const std::filesystem::path& file) {
            const auto name = core::path_text(file.filename());
            const auto low = core::fold_case(name);
            if (!low.ends_with(".wag.openrts") && !low.ends_with(".eng.openrts")) return;
            const auto path = trainset().resolve(core::path_text(folder.filename()) + "/" + name);
            const auto bytes = file_bytes(file);
            if (!path || !bytes) return;
            std::string why;
            const auto companion = formats::CarCompanion::parse(*bytes, why);
            if (!companion) return; // no text: the game reads nothing in it either
            kept_[path->key()] = std::make_unique<Kept>(Kept{.path = path->str(), .file = file, .disk = *bytes, .saved = *companion, .now = *companion});
        });
    });
}

const formats::WagonRules& CarDataModel::rules() {
    if (!rules_) {
        std::string messages; // the game itself tells them
        const auto stock = simulation::StockRules::load(*vfs_, messages);
        rules_ = stock && stock->scripts() > 0 ? stock->hook() : formats::WagonRules{};
    }
    return *rules_;
}

formats::WagonDefinition CarDataModel::load(const Car& car, const formats::CarCompanion& companion) {
    return formats::load_wagon(*vfs_, car.item.folder, car.item.name, car.item.engine, rules(), companion.bytes());
}

CarDataModel::Car& CarDataModel::read(const StockItem& item) {
    const auto path = formats::wagon_override_path(item.folder, item.name, item.engine);
    auto& held = cars_[path.key()];
    if (!held) {
        held = std::make_unique<Car>();
        auto& car = *held;
        car.key = path.key();
        car.path = path;
        car.item = item;
        if (!vfs_) {
            car.file.error = tr("the game's files are not read yet");
        } else {
            car.source = formats::CarSource::load(*vfs_, item.folder, item.name, item.engine);
            std::string why;
            if (auto content = formats::CarCompanion::parse(car.source.companion(), why)) car.content = std::move(*content);
            car.file = formats::load_wagon(*vfs_, item.folder, item.name, item.engine, rules());
            car.ruled = static_cast<bool>(rules());
            if (car.ruled) car.bare = formats::load_wagon(*vfs_, item.folder, item.name, item.engine);
            car.fields = list_fields(car.file);
            car.said.assign(car.fields.size(), false);
        }
    }
    read_now(*held);
    return *held;
}

void CarDataModel::read_now(Car& car) {
    const auto& companion = companion_of(car);
    const bool own = !(companion == car.content);
    if (own == car.own && (!own || companion == car.read_with)) return;
    car.own = own;
    car.read_with = companion;
    car.said.assign(car.fields.size(), false);
    if (!own) return;
    car.now = load(car, companion);
    std::vector<std::string_view> paths;
    paths.reserve(car.fields.size());
    for (const auto& field : car.fields) paths.push_back(field.kept ? std::string_view(field.path) : std::string_view());
    car.said = companion.changes(car.source, paths);
    for (std::size_t i = 0; i < car.fields.size(); ++i)
        if (const auto& path = car.fields[i].path; path == lamps_field || path == points_field) car.said[i] = !same(value_in(car.now, path), value_in(car.file, path));
}

const formats::CarCompanion& CarDataModel::companion_of(const Car& car) const {
    const auto it = kept_.find(car.key);
    return it == kept_.end() ? car.content : it->second->now;
}

const formats::WagonDefinition& CarDataModel::car(const StockItem& item) {
    const auto& car = read(item);
    return car.own ? car.now : car.file;
}

const formats::WagonDefinition& CarDataModel::file(const StockItem& item) {
    return read(item).file;
}

const std::vector<CarDataField>& CarDataModel::fields(const StockItem& item) {
    return read(item).fields;
}

const CarDataField* CarDataModel::field(const StockItem& item, const std::string_view path) {
    return field_of(fields(item), path);
}

std::optional<CarDataValue> CarDataModel::value(const StockItem& item, const std::string_view path, const bool where) {
    const auto& car = read(item);
    auto now = value_in(car.own ? car.now : car.file, path);
    auto file = value_in(car.file, path);
    if (!now || !file) return std::nullopt;
    CarDataValue out{.now = std::move(*now), .file = std::move(*file)};
    if (const auto* field = car.own ? field_of(car.fields, path) : nullptr; field && car.said[static_cast<std::size_t>(field - car.fields.data())]) {
        out.changed = !same_data(out.now, out.file);
        out.from = CarDataFrom::project;
    }
    if (!where) return out;
    const auto layer = car.source.says(path);
    const bool ruled = car.ruled && !same(value_in(car.bare, path), out.file);
    out.given = layer || ruled;
    if (out.from == CarDataFrom::project) return out;
    if (layer) {
        switch (*layer) {
        case formats::CarLayer::file: out.from = CarDataFrom::file; break;
        case formats::CarLayer::rts: out.from = CarDataFrom::rts; break;
        case formats::CarLayer::companion: out.from = CarDataFrom::content; break;
        }
    }
    // The rules go over the car's files and under the companion.
    if (ruled && out.from != CarDataFrom::content) out.from = CarDataFrom::rules;
    return out;
}

std::vector<std::string> CarDataModel::changed(const StockItem& item) {
    std::vector<std::string> out;
    const auto& car = read(item);
    if (!car.own) return out;
    for (std::size_t i = 0; i < car.fields.size(); ++i)
        if (const auto& path = car.fields[i].path; car.said[i] && !same(value_in(car.now, path), value_in(car.file, path))) out.push_back(path);
    return out;
}

std::string CarDataModel::refused(const std::filesystem::path& file) const {
    if (path_inside(file, installation_))
        return trf("%s is inside the game's folder: the consist editor never writes there", core::path_text(file).c_str());
    if (!path_inside(file, project_ / "Trains")) return trf("%s is outside the project", core::path_text(file).c_str());
    return {};
}

std::filesystem::path CarDataModel::companion_file(const StockItem& item) const {
    if (project_.empty()) return {};
    const auto path = formats::wagon_override_path(item.folder, item.name, item.engine);
    if (const auto it = kept_.find(path.key()); it != kept_.end()) return it->second->file;
    if (!(path.parent().parent() == trainset())) return {}; // a folder of folders is no car's
    return project_ / "Trains" / "TRAINSET" / core::utf8_path(path.str().substr(trainset().str().size() + 1));
}

std::string CarDataModel::in_project(const std::filesystem::path& file) const {
    const auto text = file.lexically_relative(project_).generic_u8string();
    return {text.begin(), text.end()};
}

std::string CarDataModel::locked(const StockItem& item) {
    if (project_.empty()) return tr("Open a project: a car's data are kept in it");
    const auto& car = read(item);
    if (!car.source.read()) return trf("The car's file is not read: %s", car.file.error.empty() ? car.source.error().c_str() : car.file.error.c_str());
    const auto file = companion_file(item);
    if (file.empty()) return trf("%s is no car of TRAINS/TRAINSET", (item.folder + "/" + item.name).c_str());
    return refused(file);
}

// The words as they were before the change, to the letter, when nothing but
// blank text tells them apart.
void CarDataModel::settle(const Car& car, formats::CarCompanion& companion) const {
    if (const auto kept = kept_.find(car.key); kept != kept_.end() && companion.same_words(kept->second->saved)) companion = kept->second->saved;
    else if (companion.same_words(car.content)) companion = car.content;
}

std::string CarDataModel::set_one(Car& car, const CarDataField& field, const json5::Value& value, formats::CarCompanion& companion) {
    // Its type and limits, as the description has them.
    simulation::CarDataStore wish;
    const auto before = load(car, companion);
    if (const auto result = wish.set(1, before, field.path, value, {}, true); !result.ok()) return refusal(field, result);
    const auto wanted = value_in(*wish.definition(1), field.path);
    if (same(wanted, value_in(before, field.path))) return {};
    if (same(wanted, value_in(car.file, field.path))) {
        // The files' own value: nothing to keep.
        auto less = companion;
        reset_one(car, field, less);
        if (same(value_in(load(car, less), field.path), wanted)) {
            companion = std::move(less);
            return {};
        }
    }
    auto next = companion;
    if (!next.set(car.source, field.path, car_value(*field.type, *wanted))) return trf("%s: a car's file has no words for this value", car_data_label(field).c_str());
    auto read = load(car, next);
    // What is said with it stays as it was: a coupler takes the other one's
    // number where it has none of its own, the stock rules leave the
    // governor's two pressures at once.
    bool more = false;
    for (const auto& other : car.fields) {
        if (&other == &field || !other.kept || !formats::CarCompanion::together(field.path, other.path)) continue;
        const auto was = value_in(before, other.path);
        if (same(was, value_in(read, other.path))) continue;
        more = next.set(car.source, other.path, car_value(*other.type, *was)) || more;
    }
    if (more) read = load(car, next);
    if (!read.error.empty() && read.error != before.error)
        return trf("%s: with %s the game does not read the car (%s)", car_data_label(field).c_str(), car_data_text(field, *wanted).c_str(), read.error.c_str());
    if (const auto got = value_in(read, field.path); !same(got, wanted)) {
        // Read only with something else the car lacks: what it is.
        if (field.path == "brakes.max_handbrake_force" && !(read.brakes.equipment & 8))
            return trf("%s: the car has no handbrake, tick it in its brake equipment first", car_data_label(field).c_str());
        if (field.path == "interior_sound" && read.interior.empty()) return trf("%s: the car has no salon to hear it in", car_data_label(field).c_str());
        return trf("%s: the game would read %s instead", car_data_label(field).c_str(), got ? car_data_text(field, *got).c_str() : "-");
    }
    companion = std::move(next);
    settle(car, companion);
    return {};
}

void CarDataModel::reset_one(Car& car, const CarDataField& field, formats::CarCompanion& companion) {
    companion.reset(car.source, field.path);
    // What was said only to keep the others as they were goes with it.
    const auto wanted = value_in(car.file, field.path);
    auto read = load(car, companion);
    for (const auto& other : car.fields) {
        if (&other == &field || !other.kept || !formats::CarCompanion::together(field.path, other.path)) continue;
        if (!companion.changes(car.source, other.path) || !same(value_in(read, other.path), value_in(car.file, other.path))) continue;
        auto less = companion;
        less.reset(car.source, other.path);
        auto again = load(car, less);
        const bool as_was = std::all_of(car.fields.begin(), car.fields.end(), [&](const CarDataField& one) {
            if (!one.kept || !formats::CarCompanion::together(field.path, one.path)) return true;
            return same(value_in(again, one.path), &one == &field ? wanted : value_in(read, one.path));
        });
        if (!as_was) continue;
        companion = std::move(less);
        read = std::move(again);
    }
    // Something else said there keeps the files' value away (one of the
    // governor's two pressures: the stock rules leave both to the companion):
    // it is said outright.
    if (wanted && !same(value_in(read, field.path), wanted)) {
        auto more = companion;
        if (more.set(car.source, field.path, car_value(*field.type, *wanted)) && same(value_in(load(car, more), field.path), wanted)) companion = std::move(more);
    }
    settle(car, companion);
}

void CarDataModel::set_train_settings(const simulation::TrainSettings& settings) {
    const auto& was = train_settings_;
    const bool same_brakes = was.brake_model == settings.brake_model && was.limit_brake_force == settings.limit_brake_force &&
                             was.brake_force_factor == settings.brake_force_factor && was.freight_auto_mode == settings.freight_auto_mode;
    train_settings_ = settings;
    if (!same_brakes) ++revision_, ++train_settings_revision_;
}

void CarDataModel::put_over(const std::string& key, const formats::CarCompanion& from, const formats::CarCompanion& to) {
    const auto it = kept_.find(key);
    if (it == kept_.end()) return;
    const std::string_view path = it->second->path;
    const auto item = stock_item_of(path.substr(0, path.size() - std::string_view(".openrts").size()));
    if (!item || !vfs_) return;
    auto& car = read(*item);
    const auto was = load(car, from), wanted = load(car, to);
    auto now = it->second->now;
    for (const auto& field : car.fields) {
        if (!field.kept) continue;
        const auto value = value_in(wanted, field.path), before = value_in(was, field.path);
        if (!value || same(value, before) || !same(value_in(load(car, now), field.path), before)) continue;
        (void)set_one(car, field, *value, now);
    }
    carry_lamps(car, was, wanted, now, true);
    carry_points(car, was, wanted, now, true);
    carry_mirrors(was, wanted, now);
    put(key, now);
}

void CarDataModel::put(const std::string& key, const formats::CarCompanion& companion) {
    const auto it = kept_.find(key);
    if (it == kept_.end()) return;
    it->second->now = companion;
    ++revision_;
}

template <typename Change> std::string CarDataModel::edit(const std::span<const StockItem> items, const std::string& name, Change&& change) {
    struct Done {
        std::string key;
        formats::CarCompanion before, after;
        std::uint64_t taken = 0; // Kept::taken then
    };
    std::vector<Done> done;
    std::set<std::string> seen;
    for (const auto& item : items) {
        if (const auto why = locked(item); !why.empty()) return why;
        auto& car = read(item);
        if (!seen.insert(car.key).second) continue;
        if (const auto why = take_outside(car.key); !why.empty()) return why;
        read_now(car);
        const auto before = companion_of(car);
        auto after = before;
        if (const auto why = change(car, after); !why.empty()) return items.size() > 1 ? trf("%s: %s", item.name.c_str(), why.c_str()) : why;
        if (after == before) continue;
        if (!kept_.contains(car.key))
            kept_[car.key] = std::make_unique<Kept>(Kept{.path = car.path.str(), .file = companion_file(item), .saved = car.content, .now = car.content});
        done.push_back({car.key, before, std::move(after), kept_[car.key]->taken});
    }
    if (done.empty()) return {};
    const auto steps = std::make_shared<const std::vector<Done>>(std::move(done));
    if (undo_) {
        std::size_t bytes = 256;
        for (const auto& one : *steps) bytes += one.before.text().size() + one.after.text().size() + 128;
        const std::weak_ptr<Session> session = session_;
        const auto way = [session, steps](const bool back) {
            return [session, steps, back] {
                const auto held = session.lock();
                if (!held || !held->model) return;
                for (const auto& one : *steps) {
                    const auto kept = held->model->kept_.find(one.key);
                    if (kept == held->model->kept_.end()) continue;
                    // To the letter over the text it was made of; over
                    // another program's, the values it changed.
                    if (kept->second->taken == one.taken) held->model->put(one.key, back ? one.before : one.after);
                    else held->model->put_over(one.key, back ? one.after : one.before, back ? one.before : one.after);
                }
            };
        };
        undo_->push({.name = name, .undo = way(true), .redo = way(false), .bytes = bytes});
    }
    for (const auto& one : *steps) put(one.key, one.after);
    return {};
}

namespace {

// A step's name after its fields' (the first of them says which).
std::string step_name(const char* format, const CarDataField* field, const std::string& path, const std::size_t fields) {
    auto label = field ? car_data_label(*field) : path;
    if (field && fields > 1 && field->member && !field->member->meta.label.empty()) label = tr(std::string(field->member->meta.label).c_str());
    return trf(format, label.c_str());
}

} // namespace

std::string CarDataModel::set(const std::span<const StockItem> items, const std::string_view path, const json5::Value& value) {
    return set(items, std::vector<std::string>{std::string(path)}, value);
}

std::string CarDataModel::set(const std::span<const StockItem> items, const std::vector<std::string>& paths, const json5::Value& value) {
    if (items.empty() || paths.empty()) return {};
    return edit(items, step_name("Car data: %s", field(items.front(), paths.front()), paths.front(), paths.size()), [&](Car& car, formats::CarCompanion& companion) -> std::string {
        for (const auto& path : paths) {
            const auto* one = field_of(car.fields, path);
            if (!one) return trf("the car has no data named %s", path.c_str());
            if (!one->kept) return trf("%s: only shown", car_data_label(*one).c_str());
            if (auto why = set_one(car, *one, value, companion); !why.empty()) return why;
        }
        return {};
    });
}

std::string CarDataModel::set_bit(const std::span<const StockItem> items, const std::vector<std::string>& paths, const unsigned bit, const bool on) {
    if (items.empty() || paths.empty() || bit >= 32) return {};
    return edit(items, step_name("Car data: %s", field(items.front(), paths.front()), paths.front(), paths.size()), [&](Car& car, formats::CarCompanion& companion) -> std::string {
        for (const auto& path : paths) {
            const auto* one = field_of(car.fields, path);
            if (!one) return trf("the car has no data named %s", path.c_str());
            if (!one->kept) return trf("%s: only shown", car_data_label(*one).c_str());
            auto value = value_in(load(car, companion), path);
            if (!value || value->kind != json5::Kind::number) return trf("%s: a number is expected", car_data_label(*one).c_str());
            const auto now = static_cast<std::uint64_t>((std::max)(value->number, 0.0)), one_bit = std::uint64_t{1} << bit;
            value->number = static_cast<double>(on ? now | one_bit : now & ~one_bit);
            if (auto why = set_one(car, *one, *value, companion); !why.empty()) return why;
        }
        return {};
    });
}

std::string CarDataModel::reset(const std::span<const StockItem> items, const std::vector<std::string>& paths) {
    if (items.empty()) return {};
    const auto name = paths.empty() ? std::string(tr("The car's data as in its files")) : step_name("As in the file: %s", field(items.front(), paths.front()), paths.front(), paths.size());
    return edit(items, name, [&](Car& car, formats::CarCompanion& companion) -> std::string {
        for (const auto& path : paths) {
            const auto* one = field_of(car.fields, path);
            if (!one) return trf("the car has no data named %s", path.c_str());
            if (one->kept) reset_one(car, *one, companion);
            else if (one->path == lamps_field) companion.reset_lights(car.source), settle(car, companion);
            else if (one->path == points_field) companion.reset_attached(car.source), settle(car, companion);
        }
        if (!paths.empty()) return {};
        for (std::size_t i = 0; i < car.fields.size(); ++i) {
            if (!car.said[i]) continue;
            if (car.fields[i].kept) companion.reset(car.source, car.fields[i].path);
            else if (car.fields[i].path == lamps_field) companion.reset_lights(car.source);
            else companion.reset_attached(car.source);
        }
        reset_mirrors(car, companion, {});
        settle(car, companion);
        return {};
    });
}

// What stands in the car by its data

std::optional<CarDataModel::Standing> CarDataModel::standing(const StockItem& item, const std::string_view key) {
    const auto& car = read(item);
    const auto now = part_place(car.own ? car.now : car.file, key);
    if (!now) return std::nullopt;
    auto file = part_place(car.file, key);
    const auto* point = attach_of(car.own ? car.now : car.file, key);
    if (const auto* theirs = attach_of(car.file, key); point && theirs && core::fold_case(point->node) != core::fold_case(theirs->node)) file.reset(); // by another node: its numbers say nothing here
    return Standing{.now = *now, .file = file.value_or(*now), .changed = file && !(*file == *now), .leans = key == "load" || point};
}

std::string CarDataModel::stand_one(Car& car, const std::string_view key, const formats::CarPlace& place, formats::CarCompanion& companion) {
    const auto before = load(car, companion);
    const auto was = part_place(before, key);
    if (!was) return trf("the car has no part named %s", std::string(key).c_str());
    if (place == *was) return {};
    if (key == "load") {
        for (const auto& [name, number] : place_numbers) {
            if (place.*number == (*was).*number) continue;
            const auto* field = field_of(car.fields, std::string("freight_place.") + name);
            if (!field) return trf("the car has no part named %s", std::string(key).c_str());
            json5::Value value;
            value.kind = json5::Kind::number;
            value.number = place.*number;
            if (auto why = set_one(car, *field, value, companion); !why.empty()) return why;
        }
        return {};
    }
    if (const auto* point = attach_of(before, key)) {
        auto put = *point;
        put.place = place;
        return put_point(car, put, put.name, companion);
    }
    // A lamp: every state of it goes with the first.
    const auto index = static_cast<std::size_t>(std::atoi(std::string(key.substr(key.find(':') + 1)).c_str()));
    auto lights = before.lights;
    auto& light = lights[index];
    for (auto& state : light.states) {
        auto at = formats::light_place(light, state);
        for (const auto& [name, number] : place_numbers) {
            const float apart = at.*number - (*was).*number;
            at.*number = apart == 0.0f ? place.*number : place.*number + apart; // the first's to the digit
        }
        at.roll = 0.0f;
        formats::place_light(light, state, at);
    }
    auto next = companion;
    next.put_light(car.source, lights, index);
    const auto read = load(car, next);
    if (const auto got = part_place(read, key); !read.error.empty() || !got || std::abs(got->x - place.x) + std::abs(got->y - place.y) + std::abs(got->z - place.z) > 1e-3f ||
                                                std::abs(formats::whole_turn(got->yaw - place.yaw)) + std::abs(got->pitch - place.pitch) > 1e-2f)
        return tr("the game would not read the lamp there");
    // As the files have them all: they need not be said.
    if (same(value_in(read, lamps_field), value_in(car.file, lamps_field))) next.reset_lights(car.source);
    companion = std::move(next);
    settle(car, companion);
    return {};
}

void CarDataModel::carry_lamps(Car& car, const formats::WagonDefinition& was, const formats::WagonDefinition& is, formats::CarCompanion& companion, const bool there) {
    for (std::size_t i = 0; i < is.lights.size(); ++i) {
        const auto key = "lamp:" + std::to_string(i);
        const auto to = part_place(is, key), from = part_place(was, key);
        if (!to || !from || *to == *from) continue;
        if (there && part_place(load(car, companion), key) != from) continue;
        (void)stand_one(car, key, *to, companion);
    }
}

// The points with names

std::string CarDataModel::put_point(Car& car, const formats::CarAttach& attach, const std::string_view was, formats::CarCompanion& companion) {
    const auto before = load(car, companion);
    auto next = companion;
    const auto old = was.empty() ? std::string() : attach_key(was), key = attach_key(attach.name);
    // The files' own of the name to the last word: nothing to keep.
    if (const auto* theirs = attach_of(car.file, key); theirs && *theirs == attach) next.reset_attach(car.source, attach.name);
    else next.put_attach(attach, was);
    if (!old.empty() && old != key) next.take_attach(car.source, was);
    const auto read = load(car, next);
    const auto* got = attach_of(read, key);
    const auto near_by = [](const formats::CarPlace& a, const formats::CarPlace& b) {
        return std::all_of(std::begin(place_numbers), std::end(place_numbers), [&](const auto& number) { return std::abs(a.*number.second - b.*number.second) < 1e-3f; });
    };
    if (read.error != before.error || !got || got->node != attach.node || got->model != attach.model || got->shown != attach.shown || !near_by(got->place, attach.place))
        return trf("The game cannot read such a point: %s", attach.name.c_str());
    // A word of its name or its file's the game takes for one of the car's.
    for (const auto& field : car.fields)
        if (field.path != points_field && !same(value_in(before, field.path), value_in(read, field.path)))
            return trf("The name %s would change %s in the car: give it another one", attach.name.c_str(), car_data_label(field).c_str());
    companion = std::move(next);
    settle(car, companion);
    return {};
}

void CarDataModel::carry_points(Car& car, const formats::WagonDefinition& was, const formats::WagonDefinition& is, formats::CarCompanion& companion, const bool there) {
    const auto find = [](const formats::WagonDefinition& in, const std::string& name) {
        const auto* point = attach_of(in, attach_key(name));
        return point ? std::optional(*point) : std::nullopt;
    };
    std::vector<std::string> names;
    for (const auto* list : {&was.attached, &is.attached})
        for (const auto& one : *list) names.push_back(one.name);
    std::set<std::string> seen;
    for (const auto& name : names) {
        if (!seen.insert(attach_key(name)).second) continue;
        const auto from = find(was, name), to = find(is, name);
        if (from == to || (there && find(load(car, companion), name) != from)) continue;
        if (to) (void)put_point(car, *to, to->name, companion);
        else companion.take_attach(car.source, name);
    }
}

std::string CarDataModel::put_attach(const StockItem& item, const formats::CarAttach& attach, const std::string_view was, const std::string& step) {
    auto wanted = attach;
    wanted.name = formats::attach_name(attach.name);
    if (wanted.name.empty()) return tr("A point needs a name");
    const auto& now = car(item);
    const auto* old = was.empty() ? nullptr : attach_of(now, attach_key(was));
    if (!was.empty() && !old) return trf("the car has no part named %s", std::string(was).c_str());
    if (const auto* other = attach_of(now, attach_key(wanted.name)); other && other != old) return trf("The car already has a point named %s", other->name.c_str());
    if (!old && now.attached.size() >= formats::most_attached) return trf("A car has %d points at most", static_cast<int>(formats::most_attached));
    wanted.place = set_by_hand(attach.place, old ? old->place : formats::CarPlace{});
    if (old && *old == wanted) return {};
    const std::string before(was);
    return edit(std::span(&item, 1), step, [&](Car& car, formats::CarCompanion& companion) { return put_point(car, wanted, before, companion); });
}

std::string CarDataModel::take_attach(const StockItem& item, const std::string_view name) {
    const auto* point = attach_of(car(item), attach_key(name));
    if (!point) return trf("the car has no part named %s", std::string(name).c_str());
    const auto taken = point->name;
    return edit(std::span(&item, 1), trf("Deleted: %s", taken.c_str()), [&](Car& car, formats::CarCompanion& companion) -> std::string {
        companion.take_attach(car.source, taken);
        settle(car, companion);
        return {};
    });
}

// The marks of its mirrors

void CarDataModel::carry_mirrors(const formats::WagonDefinition& was, const formats::WagonDefinition& is, formats::CarCompanion& companion) {
    const auto among = [](const std::vector<formats::CarMirror>& all, const formats::CarMirror& one) {
        return std::find_if(all.begin(), all.end(), [&](const formats::CarMirror& other) { return other.about(one); });
    };
    for (const auto& mark : was.mirrors)
        if (among(is.mirrors, mark) == is.mirrors.end()) companion.drop_mirror(mark);
    for (const auto& mark : is.mirrors)
        if (const auto before = among(was.mirrors, mark); before == was.mirrors.end() || before->mirror != mark.mirror) companion.put_mirror(mark);
}

void CarDataModel::reset_mirrors(const Car& car, formats::CarCompanion& companion, const std::string_view node) {
    const auto of_node = [&](const formats::CarMirror& mark) { return node.empty() || core::fold_case(mark.node) == core::fold_case(std::string(node)); };
    for (const auto& mark : formats::parse_wagon(companion.text()).mirrors)
        if (of_node(mark)) companion.drop_mirror(mark);
    for (const auto& mark : formats::parse_wagon(car.content.text()).mirrors)
        if (of_node(mark)) companion.put_mirror(mark);
}

std::string CarDataModel::mark_mirror(const StockItem& item, const formats::CarMirror& mark) {
    const auto& now = car(item);
    const auto says = [&](const formats::WagonDefinition& in) {
        return std::any_of(in.mirrors.begin(), in.mirrors.end(), [&](const formats::CarMirror& one) { return one.about(mark) && one.mirror == mark.mirror; });
    };
    if (says(now)) return {};
    if (now.mirrors.size() >= formats::most_mirror_marks) return trf("A car has %d marks of mirrors at most", static_cast<int>(formats::most_mirror_marks));
    const auto step = mark.mirror ? trf("A mirror: %s", mark.node.c_str()) : trf("Not a mirror: %s", mark.node.c_str());
    return edit(std::span(&item, 1), step, [&](Car& car, formats::CarCompanion& companion) -> std::string {
        auto next = companion;
        next.put_mirror(mark);
        if (!says(load(car, next))) return trf("The game cannot read the node's name: %s", mark.node.c_str());
        companion = std::move(next);
        settle(car, companion);
        return {};
    });
}

std::string CarDataModel::unmark_mirrors(const StockItem& item, const std::string_view node) {
    if (node.empty()) return {};
    return edit(std::span(&item, 1), trf("A mirror as found: %s", std::string(node).c_str()), [&](Car& car, formats::CarCompanion& companion) -> std::string {
        reset_mirrors(car, companion, node);
        settle(car, companion);
        return {};
    });
}

void CarDataModel::files_moved(const std::vector<std::pair<std::string, std::string>>& moved) {
    // As a car's file names them: from Content, from its SHAPES.
    std::map<std::string, std::string> names;
    static constexpr std::string_view shapes = "shapes/";
    for (const auto& [from, to] : moved) {
        const auto was = core::fold_case(from), is = core::fold_case(to);
        names.emplace(was, to);
        if (was.starts_with(shapes)) names.emplace(was.substr(shapes.size()), is.starts_with(shapes) ? to.substr(shapes.size()) : to);
    }
    if (names.empty() || !vfs_) return;
    std::vector<std::string> keys;
    for (const auto& [key, kept] : kept_) keys.push_back(key);
    for (const auto& key : keys) {
        (void)take_outside(key); // it cannot: said when it is changed or saved
        const auto& kept = *kept_.at(key);
        if (kept.now == kept.saved) continue;
        const auto item = stock_item_of(std::string_view(kept.path).substr(0, kept.path.size() - std::string_view(".openrts").size()));
        if (!item) continue;
        auto companion = kept.now;
        bool any = false;
        for (auto point : load(read(*item), companion).attached) {
            const auto to = names.find(core::fold_case(point.model));
            if (to == names.end() || !assets::freight_model_path(*vfs_, item->folder, point.model).empty()) continue; // the car's own of that name
            point.model = to->second;
            companion.put_attach(point);
            any = true;
        }
        if (any) put(key, companion);
    }
}

std::string CarDataModel::free_attach_name(const StockItem& item, const std::string_view wanted) {
    const auto& now = car(item);
    auto name = formats::attach_name(wanted);
    if (name.empty()) name = tr("Point");
    for (int number = 2; attach_of(now, attach_key(name)); ++number) name = formats::attach_name(wanted.empty() ? std::string_view(tr("Point")) : wanted) + " " + std::to_string(number);
    return name;
}

std::string CarDataModel::stand(const StockItem& item, const std::string_view key, const formats::CarPlace& place, const std::string_view name) {
    const auto standing = this->standing(item, key);
    if (!standing) return trf("the car has no part named %s", std::string(key).c_str());
    auto wanted = set_by_hand(place, standing->now);
    if (!standing->leans) wanted.roll = standing->now.roll;
    const auto& now = standing->now;
    const bool moved = wanted.x != now.x || wanted.y != now.y || wanted.z != now.z;
    const std::string of(name);
    return edit(std::span(&item, 1), moved ? trf("Moved: %s", of.c_str()) : trf("Turned: %s", of.c_str()),
                [&](Car& car, formats::CarCompanion& companion) { return stand_one(car, key, wanted, companion); });
}

std::string CarDataModel::stand_back(const StockItem& item, const std::string_view key, const std::string_view name) {
    const auto standing = this->standing(item, key);
    if (!standing) return trf("the car has no part named %s", std::string(key).c_str());
    return edit(std::span(&item, 1), trf("As in the file: %s", std::string(name).c_str()),
                [&](Car& car, formats::CarCompanion& companion) { return stand_one(car, key, standing->file, companion); });
}

formats::CarCompanion CarDataModel::content_companion(const std::string& path) const {
    if (!vfs_) return {};
    const auto parsed = core::VirtualPath::parse(path);
    if (!parsed || !vfs_->exists(*parsed)) return {};
    std::string why;
    return formats::CarCompanion::parse(vfs_->read(*parsed).value_or(std::string()), why).value_or(formats::CarCompanion{});
}

std::string CarDataModel::take_outside(const std::string& key) {
    const auto it = kept_.find(key);
    if (it == kept_.end()) return {};
    auto& kept = *it->second;
    const auto bytes = file_bytes(kept.file);
    if (bytes == kept.disk) return {};
    if (std::error_code error; !bytes && std::filesystem::exists(kept.file, error))
        return trf("%s cannot be read: another program holds it", in_project(kept.file).c_str());
    std::string why;
    auto theirs = bytes ? formats::CarCompanion::parse(*bytes, why) : std::optional(content_companion(kept.path));
    if (!theirs) return trf("%s was changed by another program and is no text now: %s", in_project(kept.file).c_str(), why.c_str());
    auto now = *theirs;
    if (const auto item = stock_item_of(std::string_view(kept.path).substr(0, kept.path.size() - std::string_view(".openrts").size()));
        item && vfs_ && !(kept.now == kept.saved)) {
        // What was changed here goes over it.
        auto& car = read(*item);
        const auto was = load(car, kept.saved), is = load(car, kept.now);
        for (const auto& field : car.fields) {
            const auto value = value_in(is, field.path);
            if (field.kept && value && !same(value, value_in(was, field.path))) (void)now.set(car.source, field.path, car_value(*field.type, *value));
        }
        carry_lamps(car, was, is, now, false);
        carry_points(car, was, is, now, false);
        carry_mirrors(was, is, now);
    }
    kept.now = std::move(now);
    kept.saved = std::move(*theirs);
    kept.disk = bytes;
    ++kept.taken; // the steps kept are of the text there was
    ++revision_;
    return {};
}

bool CarDataModel::unsaved(const StockItem& item) const {
    const auto it = kept_.find(formats::wagon_override_path(item.folder, item.name, item.engine).key());
    return it != kept_.end() && !(it->second->now == it->second->saved);
}

bool CarDataModel::keeps(const StockItem& item) const {
    const auto it = kept_.find(formats::wagon_override_path(item.folder, item.name, item.engine).key());
    return it != kept_.end() && (it->second->disk || !(it->second->now == it->second->saved));
}

bool CarDataModel::unsaved() const {
    return (typed_.waits && typed_.waits()) || std::any_of(kept_.begin(), kept_.end(), [](const auto& one) { return !(one.second->now == one.second->saved); });
}

std::vector<std::string> CarDataModel::unsaved_files() const {
    std::vector<std::string> out;
    for (const auto& [key, kept] : kept_)
        if (!(kept->now == kept->saved)) out.push_back(kept->path.substr(kept->path.find_last_of('/') + 1));
    return out;
}

std::string CarDataModel::save() {
    // What is being typed is meant to be saved with the rest.
    if (typed_.waits && typed_.waits())
        if (auto why = typed_.take(); !why.empty()) return why;
    std::string first;
    for (auto& [key, kept] : kept_) {
        if (kept->now == kept->saved) continue;
        auto why = refused(kept->file);
        if (why.empty()) why = take_outside(key);
        if (why.empty()) {
            // One that says what the game's files say is not needed.
            const auto bytes = kept->now.bytes();
            const bool needed = !kept->now.same_words(content_companion(kept->path));
            std::error_code error;
            if (needed) {
                std::filesystem::create_directories(kept->file.parent_path(), error);
                if (!project::write_file_atomically(kept->file, bytes)) why = trf("%s cannot be written", in_project(kept->file).c_str());
                else kept->disk = bytes;
            } else {
                if (kept->disk && !std::filesystem::remove(kept->file, error)) why = trf("%s cannot be deleted", in_project(kept->file).c_str());
                else kept->disk.reset();
            }
        }
        if (why.empty()) kept->saved = kept->now;
        else if (first.empty()) first = why;
        ++revision_;
    }
    return first;
}

namespace {

const std::string car_kind = "car";

} // namespace

void CarDataModel::unsaved_parts(std::vector<UnsavedPart>& out) const {
    for (const auto& [key, kept] : kept_)
        if (!(kept->now == kept->saved)) out.push_back({.unit = {car_kind, kept->path}, .version = core::hash64(kept->now.bytes())});
}

project::AutosaveStore::Make CarDataModel::unsaved_files(const UnsavedPart& part) const {
    const auto path = core::VirtualPath::parse(part.unit.name);
    const auto it = path ? kept_.find(path->key()) : kept_.end();
    if (it == kept_.end()) return {};
    const auto& kept = *it->second;
    project::AutosaveFile file{.path = in_project(kept.file)};
    if (kept.now.same_words(content_companion(kept.path))) file.removed = true;
    else file.bytes = kept.now.bytes();
    return [file] { return std::vector<project::AutosaveFile>{file}; };
}

std::string CarDataModel::restore(const project::AutosaveCopy& copy) {
    std::vector<std::unique_ptr<Kept>> all;
    for (const auto& part : copy.parts) {
        if (part.unit.kind != car_kind || part.files.empty()) continue;
        const auto& file = part.files.front();
        auto kept = std::make_unique<Kept>(Kept{.path = part.unit.name, .file = project_ / core::utf8_path(file.path), .saved = content_companion(part.unit.name)});
        kept->now = kept->saved;
        std::string why;
        if (!file.removed) {
            auto now = formats::CarCompanion::parse(file.bytes, why);
            if (!now) return trf("%s: %s", part.unit.name.c_str(), why.c_str());
            kept->now = std::move(*now);
        }
        if (why = refused(kept->file); !why.empty()) return why;
        all.push_back(std::move(kept));
    }
    for (auto& kept : all) {
        const auto path = core::VirtualPath::parse(kept->path);
        if (!path) continue;
        if (const auto it = kept_.find(path->key()); it != kept_.end()) it->second->now = std::move(kept->now);
        else kept_[path->key()] = std::move(kept);
    }
    if (!all.empty()) ++revision_;
    return {};
}

std::map<std::string, std::string> CarDataModel::companions() const {
    std::map<std::string, std::string> out;
    for (const auto& [key, kept] : kept_) {
        // One the project has no file of and says nothing new: the game's own.
        if (!kept->disk && kept->now == kept->saved) continue;
        out.emplace(kept->path, kept->now.bytes());
    }
    return out;
}

} // namespace openrts::editor
