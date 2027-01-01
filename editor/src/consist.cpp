// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/editor/consist.hpp>

#include <openrts/core/core.hpp>
#include <openrts/editor/car_checks.hpp>
#include <openrts/editor/car_data.hpp>
#include <openrts/project/build.hpp>
#include <openrts/simulation/cargo.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iterator>
#include <system_error>

namespace openrts::editor {

using ui::tr;
using ui::trf;

namespace {

constexpr const char* trainset = "TRAINS/TRAINSET";

std::string lower_extension(const core::VirtualPath& path) {
    return core::fold_case(path.extension());
}

void collect_consists(const core::Vfs& vfs, const core::VirtualPath& folder, std::vector<std::string>& out, const int depth) {
    for (const auto& entry : vfs.list(folder)) {
        if (entry.directory) {
            if (depth < 8) collect_consists(vfs, entry.path, out, depth + 1);
        } else if (lower_extension(entry.path) == ".con") {
            out.push_back(entry.path.str());
        }
    }
}

std::vector<std::string> words_of(const std::string_view text) {
    std::vector<std::string> words;
    const auto folded = core::fold_case(text);
    std::size_t at = 0;
    while (at < folded.size()) {
        while (at < folded.size() && folded[at] == ' ') ++at;
        auto end = at;
        while (end < folded.size() && folded[end] != ' ') ++end;
        if (end > at) words.push_back(folded.substr(at, end - at));
        at = end;
    }
    return words;
}

std::string car_label(const formats::ConsistCar& car) {
    return car.folder + "/" + car.name;
}

} // namespace

std::optional<StockItem> stock_item_of(const std::string_view path) {
    const auto parsed = core::VirtualPath::parse(path);
    if (!parsed) return std::nullopt;
    const auto extension = lower_extension(*parsed);
    if (extension != ".eng" && extension != ".wag") return std::nullopt;
    const auto folder = parsed->parent();
    if (core::fold_case(folder.parent().str()) != core::fold_case(trainset)) return std::nullopt;
    const auto file = parsed->filename();
    return StockItem{.folder = std::string(folder.filename()), .name = std::string(file.substr(0, file.size() - 4)), .engine = extension == ".eng"};
}

std::vector<StockItem> list_stock(const core::Vfs& vfs) {
    std::vector<StockItem> stock;
    const auto root = core::VirtualPath::parse(trainset);
    if (!root) return stock;
    for (const auto& folder : vfs.list(*root)) {
        if (!folder.directory) continue;
        const std::string folder_name(folder.path.filename());
        for (const auto& entry : vfs.list(folder.path)) {
            if (entry.directory) continue;
            const auto extension = lower_extension(entry.path);
            if (extension != ".eng" && extension != ".wag") continue;
            const auto file = entry.path.filename();
            stock.push_back({.folder = folder_name, .name = std::string(file.substr(0, file.size() - 4)), .engine = extension == ".eng"});
        }
    }
    std::sort(stock.begin(), stock.end(), [](const StockItem& a, const StockItem& b) {
        const auto fa = core::fold_case(a.folder), fb = core::fold_case(b.folder);
        if (fa != fb) return fa < fb;
        return core::fold_case(a.name) < core::fold_case(b.name);
    });
    return stock;
}

std::vector<std::string> list_consists(const core::Vfs& vfs) {
    std::vector<std::string> consists;
    for (const char* folder : {"TRAINS/CONSISTS_RTS", "TRAINS/CONSISTS"})
        if (const auto path = core::VirtualPath::parse(folder)) collect_consists(vfs, *path, consists, 0);
    return consists;
}

std::vector<const StockItem*> find_stock(const std::vector<StockItem>& stock, const std::string_view search, const bool engines, const bool wagons,
                                         const std::size_t limit) {
    std::vector<const StockItem*> found;
    const auto words = words_of(search);
    for (const auto& item : stock) {
        if (found.size() >= limit) break;
        if (item.engine ? !engines : !wagons) continue;
        if (!words.empty()) {
            const auto text = core::fold_case(item.folder + "/" + item.name);
            if (!std::all_of(words.begin(), words.end(), [&](const std::string& word) { return text.find(word) != std::string::npos; })) continue;
        }
        found.push_back(&item);
    }
    return found;
}

ConsistCarInfo car_info(const core::Vfs& vfs, const std::string_view folder, const std::string_view name, const bool engine,
                        const simulation::TrainSettings* settings) {
    ConsistCarInfo info;
    const auto path = formats::wagon_path(folder, name, engine);
    info.file_there = !path.empty() && vfs.exists(path);
    if (!info.file_there) return info;
    return car_info(vfs, folder, formats::load_wagon(vfs, folder, name, engine), settings);
}

ConsistCarInfo car_info(const core::Vfs& vfs, const std::string_view folder, const formats::WagonDefinition& car, const simulation::TrainSettings* settings) {
    ConsistCarInfo info;
    info.file_there = true;
    if (!car.ok()) {
        info.error = car.error;
        return info;
    }
    info.title = car.display_name;
    info.kind = car.kind;
    info.has_engine = car.engine.has_value();
    info.length = car.length;
    info.mass = car.mass;
    info.width = car.width;
    info.height = car.height;
    info.pair_load = car.pair_load;
    info.axles = axles_of(car);
    if (settings)
        for (auto& issue : check_car(car, *settings)) info.data_issues.push_back(std::move(issue.text));
    info.shape = car.shape;
    if (!car.shape.empty()) {
        const auto shape = core::VirtualPath::parse(std::string(trainset) + "/" + std::string(folder) + "/" + car.shape);
        info.shape_there = shape && vfs.exists(*shape);
    }
    // RTS: couplings[0] at the joint behind the car, [1] at the one ahead.
    info.coupler_front = car.couplings[1].type;
    info.coupler_rear = car.couplings[0].type;
    return info;
}

std::string coupler_name(const std::uint8_t type) {
    switch (type) {
    case 0: return tr("automatic coupler");
    case 1: return tr("bar coupling");
    case 2: return tr("chain coupling");
    default: return tr("another coupling");
    }
}

std::string consist_issue_text(const ConsistIssue& issue) {
    const auto number = issue.car + 1;
    switch (issue.kind) {
    case ConsistIssueKind::empty: return tr("The consist is empty: add a car");
    case ConsistIssueKind::no_engine: return tr("No locomotive in the consist");
    case ConsistIssueKind::unnamed: return trf("Car %zu: its block names no file", number);
    case ConsistIssueKind::no_file: return trf("Car %zu (%s): its file is not there: %s", number, issue.name.c_str(), issue.detail.c_str());
    case ConsistIssueKind::unreadable: return trf("Car %zu (%s): its file cannot be read: %s", number, issue.name.c_str(), issue.detail.c_str());
    case ConsistIssueKind::no_model: return trf("Car %zu (%s): its file names no model", number, issue.name.c_str());
    case ConsistIssueKind::model_missing: return trf("Car %zu (%s): its model is not there: %s", number, issue.name.c_str(), issue.detail.c_str());
    case ConsistIssueKind::couplers: return trf("Cars %zu and %zu: different couplers (%s)", number, number + 1, issue.detail.c_str());
    case ConsistIssueKind::load_model: return trf("Car %zu (%s): its load's model is not there: %s", number, issue.name.c_str(), issue.detail.c_str());
    case ConsistIssueKind::load_refused: return trf("Car %zu (%s): pickups will not work its load: %s", number, issue.name.c_str(), issue.detail.c_str());
    case ConsistIssueKind::data: return trf("Car %zu (%s): %s", number, issue.name.c_str(), issue.detail.c_str());
    }
    return {};
}

std::vector<ConsistIssue> check_consist(const std::vector<formats::ConsistCar>& cars, const std::vector<ConsistCarInfo>& infos) {
    std::vector<ConsistIssue> issues;
    if (cars.empty()) {
        issues.push_back({.kind = ConsistIssueKind::empty});
        return issues;
    }
    bool engine = false;
    for (std::size_t i = 0; i < cars.size(); ++i) {
        const auto& car = cars[i];
        engine = engine || car.engine;
        if (car.name.empty()) {
            issues.push_back({.kind = ConsistIssueKind::unnamed, .car = i});
            continue;
        }
        if (i >= infos.size()) continue;
        const auto& info = infos[i];
        const auto label = car_label(car);
        if (!info.file_there) {
            issues.push_back({.kind = ConsistIssueKind::no_file, .car = i, .name = label, .detail = formats::wagon_path(car.folder, car.name, car.engine).str()});
        } else if (!info.error.empty()) {
            issues.push_back({.kind = ConsistIssueKind::unreadable, .car = i, .name = label, .detail = info.error});
        } else if (info.shape.empty()) {
            issues.push_back({.kind = ConsistIssueKind::no_model, .car = i, .name = label});
        } else if (!info.shape_there) {
            issues.push_back({.kind = ConsistIssueKind::model_missing, .car = i, .name = label, .detail = info.shape});
        }
    }
    // Each joint: the rear end of the car ahead against the front end of the
    // car behind (a turned car's ends change places).
    for (std::size_t i = 0; i + 1 < cars.size() && i + 1 < infos.size(); ++i) {
        if (!infos[i].read() || !infos[i + 1].read()) continue;
        const auto ahead = cars[i].flipped ? infos[i].coupler_front : infos[i].coupler_rear;
        const auto behind = cars[i + 1].flipped ? infos[i + 1].coupler_rear : infos[i + 1].coupler_front;
        if (ahead == behind) continue;
        issues.push_back({.kind = ConsistIssueKind::couplers, .warning = true, .car = i, .detail = coupler_name(ahead) + " / " + coupler_name(behind)});
    }
    if (!engine) issues.push_back({.kind = ConsistIssueKind::no_engine, .warning = true});
    return issues;
}

ConsistTotals consist_totals(const std::vector<formats::ConsistCar>& cars, const std::vector<ConsistCarInfo>& infos, const std::vector<double>& loads) {
    ConsistTotals totals;
    totals.cars = cars.size();
    for (std::size_t i = 0; i < cars.size(); ++i) {
        totals.engines += cars[i].engine ? 1 : 0;
        if (i >= infos.size() || !infos[i].read()) {
            ++totals.unread;
            continue;
        }
        totals.length += infos[i].length;
        totals.mass += infos[i].mass;
        totals.axles += infos[i].axles;
        if (i < loads.size()) {
            totals.load += loads[i];
            totals.mass += loads[i];
        }
    }
    return totals;
}

ConsistCargo load_consist_cargo(const core::Vfs& vfs) {
    return {.kinds = formats::load_cargo_kinds(vfs), .cars = formats::load_cargo_descriptions(vfs), .objects = formats::load_cargo_objects(vfs, std::nullopt)};
}

std::string cargo_kind_name(const formats::CargoKind& kind) {
    if (kind.own) return ui::ui_language() == ui::UiLanguage::russian && !kind.russian_name.empty() ? kind.russian_name : kind.name;
    return tr(kind.name.c_str());
}

const formats::WagonCargoDescription* car_loading(const ConsistCargo& cargo, const formats::ConsistCar& car) {
    return cargo.cars.find(car.name + (car.engine ? ".eng" : ".wag"));
}

std::vector<const formats::CargoKind*> kinds_for(const ConsistCargo& cargo, const formats::WagonCargoDescription* loading) {
    std::vector<const formats::CargoKind*> kinds;
    if (!loading) return kinds;
    const auto bits = simulation::CarCargo(loading, {}).loading() & formats::cargo_poured;
    for (const auto& kind : cargo.kinds.all())
        if (kind.loading & bits) kinds.push_back(&kind);
    return kinds;
}

ConsistLoad consist_load(const ConsistCargo& cargo, const formats::ConsistCar& car, const ConsistCarInfo& info, const formats::ConsistFreight& freight) {
    std::string why;
    simulation::CarCargo on(car_loading(cargo, car), {info.width, info.height, info.length}, info.pair_load);
    if (const auto load = on.take_consist_load(freight, cargo.kinds, cargo.objects, &why)) return {.worked = true, .mass = load->mass};
    return {.why = why.empty() ? std::string() : std::string(tr(why.c_str())), .mass = (std::max)(static_cast<double>(freight.mass), 0.0)};
}

double load_limit(const ConsistCargo& cargo, const formats::ConsistCar& car, const ConsistCarInfo& info) {
    const auto* loading = car_loading(cargo, car);
    return loading ? simulation::CarCargo(loading, {info.width, info.height, info.length}, info.pair_load).mass_limit() : 0.0;
}

formats::ConsistFreight full_load(const ConsistCargo& cargo, const formats::ConsistCar& car, const ConsistCarInfo& info, const formats::CargoKind& kind) {
    const auto* loading = car_loading(cargo, car);
    const simulation::CarCargo empty(loading, {info.width, info.height, info.length}, info.pair_load);
    formats::ConsistFreight load{.mass = 1000.0f, .cargo_type = kind.id};
    const bool poured = loading && (empty.loading() & kind.loading) && (kind.loading & formats::cargo_poured);
    if (!poured || kind.density <= 0.0f) return load;
    // Down to a tenth of a tonne and of a cubic metre.
    const float volume = std::floor(empty.space_for(kind) * 10.0f + 0.01f) / 10.0f;
    if (volume <= 0.0f) return load;
    load.volume = volume;
    load.mass = (std::max)(std::floor(volume * kind.density / 100.0f) * 100.0f, 100.0f);
    return load;
}

std::optional<core::VirtualPath> load_shape_path(const core::Vfs& vfs, const std::string_view folder, const std::string_view shape) {
    if (shape.empty()) return std::nullopt;
    for (const auto& base : {std::string(trainset) + "/" + std::string(folder) + "/", std::string("TRAINS/OBJECTS/"), std::string("GLOBAL/SHAPES/")})
        if (auto path = core::VirtualPath::parse(base + std::string(shape)); path && vfs.exists(*path)) return path;
    return std::nullopt;
}

std::vector<std::string> list_car_shapes(const core::Vfs& vfs, const std::string_view folder) {
    std::vector<std::string> shapes;
    if (folder.empty()) return shapes;
    const auto root = core::VirtualPath::parse(std::string(trainset) + "/" + std::string(folder));
    if (!root) return shapes;
    for (const auto& entry : vfs.list(*root))
        if (!entry.directory && lower_extension(entry.path) == ".s") shapes.emplace_back(entry.path.filename());
    std::sort(shapes.begin(), shapes.end(), [](const std::string& a, const std::string& b) { return core::fold_case(a) < core::fold_case(b); });
    return shapes;
}

std::string load_text(const ConsistCargo& cargo, const formats::ConsistFreight& freight) {
    std::string text;
    if (freight.remove) {
        text = freight.shape.empty() ? std::string(tr("the car's own load taken off")) : trf("taken off: %s", freight.shape.c_str());
    } else if (!freight.cargo_object.empty()) {
        const auto object = std::find_if(cargo.objects.begin(), cargo.objects.end(),
                                         [&](const formats::CargoObject& o) { return core::fold_case(o.id) == core::fold_case(freight.cargo_object); });
        text = object != cargo.objects.end() && !object->name.empty() ? object->name : freight.cargo_object;
    } else if (!freight.cargo_type.empty()) {
        const auto* kind = cargo.kinds.find(std::string_view(freight.cargo_type));
        text = kind ? cargo_kind_name(*kind) : freight.cargo_type;
    } else if (!freight.shape.empty()) {
        text = freight.shape;
    } else if (!freight.service_object.empty()) {
        text = freight.service_object;
    } else {
        text = tr("a load with no name");
    }
    if (freight.mass > 0.0f) text += trf(", %.1f t", static_cast<double>(freight.mass) / 1000.0);
    return text;
}

bool path_inside(const std::filesystem::path& file, const std::filesystem::path& root) {
    if (root.empty()) return false;
    std::error_code error;
    const auto full = std::filesystem::weakly_canonical(file, error);
    if (error) return true; // not to be told apart: taken as inside
    const auto base = std::filesystem::weakly_canonical(root, error);
    if (error) return true;
    const auto a = core::fold_case(core::path_text(full.lexically_normal()));
    auto b = core::fold_case(core::path_text(base.lexically_normal()));
    while (!b.empty() && (b.back() == '/' || b.back() == '\\')) b.pop_back();
    if (a.size() < b.size() || a.compare(0, b.size(), b) != 0) return false;
    return a.size() == b.size() || a[b.size()] == '/' || a[b.size()] == '\\';
}

struct ConsistModel::Session {
    ConsistModel* model = nullptr;
};

ConsistModel::ConsistModel() = default;

ConsistModel::~ConsistModel() {
    if (session_) session_->model = nullptr;
}

void ConsistModel::set_vfs(const core::Vfs* vfs) {
    if (vfs_ == vfs) return;
    vfs_ = vfs;
    cache_.clear();
    cargo_.reset();
    cache_generation_ = ~std::uint64_t{0};
    refreshed_ = ~std::uint64_t{0};
}

bool ConsistModel::is_chosen(const std::size_t index) const noexcept {
    return std::binary_search(selection_.cars.begin(), selection_.cars.end(), index);
}

void ConsistModel::choose_cars(std::vector<std::size_t> chosen, const std::size_t active) {
    std::sort(chosen.begin(), chosen.end());
    chosen.erase(std::unique(chosen.begin(), chosen.end()), chosen.end());
    while (!chosen.empty() && chosen.back() >= cars().size()) chosen.pop_back();
    if (cars().empty()) {
        selection_ = {};
        return;
    }
    if (chosen.empty()) chosen.push_back((std::min)(active, cars().size() - 1));
    selection_.active = std::binary_search(chosen.begin(), chosen.end(), active) ? active : chosen.front();
    selection_.cars = std::move(chosen);
}

void ConsistModel::choose(std::size_t index, const ConsistChoose how) {
    if (cars().empty()) return choose_cars({}, 0);
    index = (std::min)(index, cars().size() - 1);
    if (how == ConsistChoose::range) {
        const auto from = (std::min)(anchor_, cars().size() - 1);
        std::vector<std::size_t> run;
        for (auto i = (std::min)(from, index); i <= (std::max)(from, index); ++i) run.push_back(i);
        return choose_cars(std::move(run), index);
    }
    anchor_ = index;
    if (how == ConsistChoose::replace) return choose_cars({index}, index);
    auto chosen = selection_.cars;
    if (is_chosen(index) && chosen.size() > 1) {
        std::erase(chosen, index);
        // The nearest one left is the active one.
        const auto near = std::min_element(chosen.begin(), chosen.end(), [&](const std::size_t a, const std::size_t b) {
            return (a > index ? a - index : index - a) < (b > index ? b - index : index - b);
        });
        const auto active = selection_.active == index ? *near : selection_.active;
        return choose_cars(std::move(chosen), active);
    }
    chosen.push_back(index);
    choose_cars(std::move(chosen), index);
}

void ConsistModel::choose_all() {
    std::vector<std::size_t> all(cars().size());
    for (std::size_t i = 0; i < all.size(); ++i) all[i] = i;
    choose_cars(std::move(all), selection_.active);
}

void ConsistModel::set_document(formats::ConsistDocument document, ConsistSelection selection) {
    document_ = std::move(document);
    ++revision_;
    choose_cars(std::move(selection.cars), selection.active);
    anchor_ = selection_.active;
}

void ConsistModel::opened(formats::ConsistDocument document, std::filesystem::path file, std::string from) {
    if (session_) session_->model = nullptr;
    session_ = std::make_shared<Session>();
    session_->model = this;
    saved_ = document;
    file_ = std::move(file);
    from_ = std::move(from);
    set_document(std::move(document), {});
}

std::string ConsistModel::make_new(const std::string_view name) {
    auto document = formats::ConsistDocument::make(name.empty() ? std::string_view("consist") : name);
    if (!document.ok()) return document.error();
    opened(std::move(document), {}, {});
    // Nothing of it is on the disk yet.
    saved_ = {};
    return {};
}

std::string ConsistModel::open_bytes(const std::string_view bytes, std::string from) {
    auto document = formats::ConsistDocument::parse(bytes);
    if (!document.ok()) return trf("%s is not a consist: %s", from.c_str(), document.error().c_str());
    opened(std::move(document), {}, std::move(from));
    return {};
}

std::string ConsistModel::restore(const std::string_view bytes, const std::filesystem::path& file, std::string from) {
    if (auto error = open_bytes(bytes, std::move(from)); !error.empty()) return error;
    file_ = file;
    saved_ = {};
    return {};
}

std::string ConsistModel::open_file(const std::filesystem::path& file) {
    std::ifstream input(file, std::ios::binary);
    if (!input) return trf("%s cannot be opened", core::path_text(file).c_str());
    const std::string bytes((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    if (const auto error = open_bytes(bytes, core::path_text(file)); !error.empty()) return error;
    file_ = file;
    return {};
}

std::string ConsistModel::open_game(const std::string_view name) {
    if (!vfs_) return tr("the game's files are not read yet");
    const auto path = formats::find_consist(*vfs_, name);
    if (!path) return trf("no consist %s among the game's files", std::string(name).c_str());
    std::string error;
    const auto bytes = vfs_->read(*path, &error);
    if (!bytes) return trf("%s cannot be opened", path->str().c_str()) + (error.empty() ? std::string() : ": " + error);
    return open_bytes(*bytes, path->str());
}

void ConsistModel::close() {
    if (session_) session_->model = nullptr;
    session_.reset();
    document_ = {};
    saved_ = {};
    file_.clear();
    from_.clear();
    selection_ = {};
    ++revision_;
}

bool ConsistModel::own_file() const {
    return !file_.empty() && !path_inside(file_, installation_);
}

std::string ConsistModel::save(const std::filesystem::path& file) {
    if (!open()) return tr("no consist is open");
    if (file.empty()) return tr("give the consist's file a name");
    if (path_inside(file, installation_))
        return trf("%s is inside the game's folder: the consist editor never writes there", core::path_text(file).c_str());
    std::error_code error;
    if (file.has_parent_path()) std::filesystem::create_directories(file.parent_path(), error);
    if (!project::write_file_atomically(file, document_.bytes())) return trf("%s cannot be written", core::path_text(file).c_str());
    saved_ = document_;
    file_ = file;
    from_ = core::path_text(file);
    return {};
}

template <typename Edit> std::string ConsistModel::step(const char* name, ConsistSelection selection_after, Edit&& edit) {
    if (!open()) return tr("no consist is open");
    auto after = document_;
    edit(after);
    if (after == document_) return {};
    if (undo_) {
        auto was = std::make_shared<const formats::ConsistDocument>(document_);
        auto now = std::make_shared<const formats::ConsistDocument>(after);
        const std::weak_ptr<Session> session = session_;
        const auto put = [session](const std::shared_ptr<const formats::ConsistDocument>& document, const ConsistSelection& selection) {
            return [session, document, selection] {
                if (const auto held = session.lock(); held && held->model) held->model->set_document(*document, selection);
            };
        };
        undo_->push({.name = name, .undo = put(was, selection_), .redo = put(now, selection_after), .bytes = was->text().size() + now->text().size() + 256});
    }
    set_document(std::move(after), std::move(selection_after));
    return {};
}

namespace {

// `count` cars from `first` on, the first (or the last) the active one.
ConsistSelection run_of(const std::size_t first, const std::size_t count, const bool last_active = false) {
    ConsistSelection selection;
    for (std::size_t i = 0; i < count; ++i) selection.cars.push_back(first + i);
    selection.active = last_active && count > 0 ? first + count - 1 : first;
    return selection;
}

// Where the cars of `selection` stand once order[i] is at place i.
ConsistSelection after_order(const std::vector<std::size_t>& order, const ConsistSelection& selection) {
    ConsistSelection out;
    for (std::size_t i = 0; i < order.size(); ++i) {
        if (std::binary_search(selection.cars.begin(), selection.cars.end(), order[i])) out.cars.push_back(i);
        if (order[i] == selection.active) out.active = i;
    }
    return out;
}

} // namespace

std::string ConsistModel::add(std::size_t at, const StockItem& car, const bool flipped) {
    if (car.name.empty() || car.folder.empty()) return tr("choose a car to add");
    at = (std::min)(at, cars().size());
    return step(tr("Add a car"), run_of(at, 1), [&](formats::ConsistDocument& document) { document.insert(at, car.engine, car.name, car.folder, flipped); });
}

std::string ConsistModel::remove(const std::size_t index) {
    if (index >= cars().size()) return tr("no such car in the consist");
    return step(tr("Remove a car"), run_of(index, 1), [&](formats::ConsistDocument& document) { document.remove(index); });
}

std::string ConsistModel::move(const std::size_t from, const std::size_t to) {
    if (from >= cars().size() || to >= cars().size()) return tr("no such car in the consist");
    return step(tr("Move a car"), run_of(to, 1), [&](formats::ConsistDocument& document) { document.move(from, to); });
}

std::string ConsistModel::flip(const std::size_t index) {
    if (index >= cars().size()) return tr("no such car in the consist");
    return step(tr("Turn a car round"), run_of(index, 1), [&](formats::ConsistDocument& document) { document.set_flipped(index, !document.cars()[index].flipped); });
}

std::string ConsistModel::duplicate(const std::size_t index) {
    if (index >= cars().size()) return tr("no such car in the consist");
    return step(tr("Copy a car"), run_of(index + 1, 1), [&](formats::ConsistDocument& document) { document.duplicate(index); });
}

std::string ConsistModel::rename(const std::string_view name) {
    if (name.empty()) return tr("give the consist a name");
    return step(tr("Rename the consist"), selection_, [&](formats::ConsistDocument& document) {
        const bool alike = document.title() == document.name();
        document.set_name(name);
        if (alike) document.set_title(name);
    });
}

// The cars given are there ("" they are).
std::string ConsistModel::no_cars(const std::span<const std::size_t> chosen) const {
    if (!open()) return tr("no consist is open");
    if (chosen.empty() || std::any_of(chosen.begin(), chosen.end(), [&](const std::size_t i) { return i >= cars().size(); })) return tr("no such car in the consist");
    return {};
}

// One step with `edit` run on each of the cars, those whose block names no
// file left out: the game reads nothing of them.
template <typename Edit> std::string ConsistModel::each(const char* name, const std::span<const std::size_t> chosen, Edit&& edit) {
    if (auto error = no_cars(chosen); !error.empty()) return error;
    std::vector<std::size_t> named;
    for (const auto i : chosen)
        if (!cars()[i].name.empty()) named.push_back(i);
    if (named.empty()) return tr("the car's block names no file: it has no settings");
    return step(name, selection_, [&](formats::ConsistDocument& document) {
        for (const auto i : named) edit(document, i);
    });
}

std::string ConsistModel::remove_chosen() {
    if (selection_.cars.size() == 1) return remove(selection_.active);
    if (auto error = no_cars(selection_.cars); !error.empty()) return error;
    return step(tr("Remove cars"), run_of(selection_.cars.front(), 1), [&](formats::ConsistDocument& document) { document.remove(selection_.cars); });
}

std::string ConsistModel::flip_chosen() {
    if (selection_.cars.size() == 1) return flip(selection_.active);
    if (auto error = no_cars(selection_.cars); !error.empty()) return error;
    return step(tr("Turn cars round"), selection_, [&](formats::ConsistDocument& document) {
        for (const auto i : selection_.cars) document.set_flipped(i, !document.cars()[i].flipped);
    });
}

std::string ConsistModel::turn_chosen_round() {
    if (selection_.cars.size() == 1) return flip(selection_.active);
    if (auto error = no_cars(selection_.cars); !error.empty()) return error;
    // Their places taken by them from the last to the first.
    const auto& chosen = selection_.cars;
    std::vector<std::size_t> order(cars().size());
    for (std::size_t i = 0; i < order.size(); ++i) order[i] = i;
    for (std::size_t i = 0; i < chosen.size(); ++i) order[chosen[i]] = chosen[chosen.size() - 1 - i];
    return step(tr("Turn the group round"), after_order(order, selection_), [&](formats::ConsistDocument& document) {
        for (const auto i : chosen) document.set_flipped(i, !document.cars()[i].flipped);
        document.reorder(order);
    });
}

std::string ConsistModel::duplicate_chosen() {
    if (selection_.cars.size() == 1) return duplicate(selection_.active);
    if (auto error = no_cars(selection_.cars); !error.empty()) return error;
    const auto at = selection_.cars.back() + 1;
    return step(tr("Copy cars"), run_of(at, selection_.cars.size()),
                [&](formats::ConsistDocument& document) { document.insert_blocks(at, document.blocks(selection_.cars)); });
}

std::string ConsistModel::shift_chosen(const bool towards_tail) {
    if (auto error = no_cars(selection_.cars); !error.empty()) return error;
    // Each one place, those at the end (or behind one that stays) stay.
    std::vector<std::size_t> order(cars().size());
    for (std::size_t i = 0; i < order.size(); ++i) order[i] = i;
    const auto one = [&](const std::size_t i, const std::size_t next) {
        if (is_chosen(order[i]) && !is_chosen(order[next])) std::swap(order[i], order[next]);
    };
    if (towards_tail)
        for (std::size_t i = order.size() - 1; i-- > 0;) one(i, i + 1);
    else
        for (std::size_t i = 1; i < order.size(); ++i) one(i, i - 1);
    return step(selection_.cars.size() == 1 ? tr("Move a car") : tr("Move cars"), after_order(order, selection_),
                [&](formats::ConsistDocument& document) { document.reorder(order); });
}

std::string ConsistModel::move_chosen(const std::size_t to) {
    if (auto error = no_cars(selection_.cars); !error.empty()) return error;
    if (to >= cars().size()) return tr("no such car in the consist");
    if (is_chosen(to)) return {};
    std::vector<std::size_t> order;
    for (std::size_t i = 0; i < cars().size(); ++i) {
        const bool here = i == to;
        if (here && selection_.active > to) order.insert(order.end(), selection_.cars.begin(), selection_.cars.end());
        if (!is_chosen(i)) order.push_back(i);
        if (here && selection_.active < to) order.insert(order.end(), selection_.cars.begin(), selection_.cars.end());
    }
    return step(selection_.cars.size() == 1 ? tr("Move a car") : tr("Move cars"), after_order(order, selection_),
                [&](formats::ConsistDocument& document) { document.reorder(order); });
}

std::string ConsistModel::move_chosen_to_joint(const std::size_t joint) {
    if (auto error = no_cars(selection_.cars); !error.empty()) return error;
    if (joint > cars().size()) return tr("no such car in the consist");
    // The cars not chosen ahead of the joint, the chosen ones, the rest.
    std::vector<std::size_t> order;
    order.reserve(cars().size());
    for (std::size_t i = 0; i < joint; ++i)
        if (!is_chosen(i)) order.push_back(i);
    order.insert(order.end(), selection_.cars.begin(), selection_.cars.end());
    for (std::size_t i = joint; i < cars().size(); ++i)
        if (!is_chosen(i)) order.push_back(i);
    bool moved = false;
    for (std::size_t i = 0; i < order.size() && !moved; ++i) moved = order[i] != i;
    if (!moved) return {};
    return step(selection_.cars.size() == 1 ? tr("Move a car") : tr("Move cars"), after_order(order, selection_),
                [&](formats::ConsistDocument& document) { document.reorder(order); });
}

std::string ConsistModel::copy_chosen() {
    if (auto error = no_cars(selection_.cars); !error.empty()) return error;
    clipboard_ = document_.blocks(selection_.cars);
    return {};
}

std::string ConsistModel::cut_chosen() {
    if (auto error = copy_chosen(); !error.empty()) return error;
    return remove_chosen();
}

std::string ConsistModel::paste(std::size_t at) {
    if (!open()) return tr("no consist is open");
    if (clipboard_.empty()) return tr("nothing is copied");
    at = (std::min)(at, cars().size());
    return step(tr("Paste cars"), run_of(at, clipboard_.size()), [&](formats::ConsistDocument& document) { document.insert_blocks(at, clipboard_); });
}

std::string ConsistModel::insert_bytes(std::size_t at, const std::string_view bytes, const std::string& from) {
    if (!open()) return tr("no consist is open");
    const auto other = formats::ConsistDocument::parse(bytes);
    if (!other.ok()) return trf("%s is not a consist: %s", from.c_str(), other.error().c_str());
    std::vector<std::size_t> all;
    for (std::size_t i = 0; i < other.cars().size(); ++i) all.push_back(i);
    const auto blocks = other.blocks(all);
    if (blocks.empty()) return trf("%s has no cars", from.c_str());
    at = (std::min)(at, cars().size());
    return step(tr("Insert a consist"), run_of(at, blocks.size()), [&](formats::ConsistDocument& document) { document.insert_blocks(at, blocks); });
}

std::string ConsistModel::insert_file(const std::size_t at, const std::filesystem::path& file) {
    std::ifstream input(file, std::ios::binary);
    if (!input) return trf("%s cannot be opened", core::path_text(file).c_str());
    const std::string bytes((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    return insert_bytes(at, bytes, core::path_text(file));
}

std::string ConsistModel::insert_game(const std::size_t at, const std::string_view name) {
    if (!vfs_) return tr("the game's files are not read yet");
    const auto path = formats::find_consist(*vfs_, name);
    if (!path) return trf("no consist %s among the game's files", std::string(name).c_str());
    std::string error;
    const auto bytes = vfs_->read(*path, &error);
    if (!bytes) return trf("%s cannot be opened", path->str().c_str()) + (error.empty() ? std::string() : ": " + error);
    return insert_bytes(at, *bytes, path->str());
}

std::string ConsistModel::set_max_velocity(const std::optional<float> value) {
    return step(tr("The consist's speed limit"), selection_, [&](formats::ConsistDocument& document) { document.set_max_velocity(value); });
}

std::string ConsistModel::set_durability(const std::optional<float> value) {
    return step(tr("The consist's durability"), selection_, [&](formats::ConsistDocument& document) { document.set_durability(value); });
}

std::string ConsistModel::set_title(const std::string_view title) {
    return step(tr("The consist's shown name"), selection_, [&](formats::ConsistDocument& document) { document.set_title(title); });
}

std::string ConsistModel::change(const std::span<const std::size_t> chosen, const ConsistCarChange& change) {
    const char* name = change.cold ? tr("Cold or running") : change.handbrake ? tr("The handbrake") : change.chocks ? tr("The chocks") : tr("The brake shoes");
    return each(name, chosen, [&](formats::ConsistDocument& document, const std::size_t i) {
        if (change.cold && document.cars()[i].engine) document.set_cold(i, *change.cold);
        if (change.handbrake) {
            auto percent = *change.handbrake;
            if (percent) percent = (std::clamp)(*percent, 0.0f, 100.0f);
            document.set_handbrake(i, percent);
        }
        if (change.chocks) document.set_place_drag(i, *change.chocks);
        if (change.shoe_front || change.shoe_rear) {
            auto shoes = document.settings(i).shoes;
            if (change.shoe_front) {
                // A rear one that only followed the front goes on following.
                if (shoes[1] == shoes[0]) shoes[1] = *change.shoe_front;
                shoes[0] = *change.shoe_front;
            }
            if (change.shoe_rear) shoes[1] = *change.shoe_rear;
            document.set_shoes(i, shoes);
        }
    });
}

std::string ConsistModel::add_load(const std::span<const std::size_t> chosen, const formats::ConsistFreight& load) {
    return each(tr("Add a load"), chosen, [&](formats::ConsistDocument& document, const std::size_t i) { document.add_freight(i, load); });
}

std::string ConsistModel::add_full_load(const std::span<const std::size_t> chosen, const std::string_view kind) {
    refresh();
    const auto* found = cargo().kinds.find(kind);
    if (!found) return trf("no such kind of cargo: %s", std::string(kind).c_str());
    return each(tr("Add a load"), chosen, [&](formats::ConsistDocument& document, const std::size_t i) {
        document.add_freight(i, full_load(cargo(), cars()[i], i < infos_.size() ? infos_[i] : ConsistCarInfo{}, *found));
    });
}

std::string ConsistModel::change_load(const std::span<const std::size_t> chosen, const std::size_t load, const LoadEdit& edit) {
    return each(tr("Change a load"), chosen, [&](formats::ConsistDocument& document, const std::size_t i) {
        const auto& loads = document.settings(i).freight;
        if (load >= loads.size()) return;
        auto value = loads[load];
        edit(i, value);
        document.set_freight(i, load, value);
    });
}

std::string ConsistModel::remove_load(const std::span<const std::size_t> chosen, const std::size_t load) {
    return each(tr("Take a load off"), chosen, [&](formats::ConsistDocument& document, const std::size_t i) { document.remove_freight(i, load); });
}

std::string ConsistModel::set_loads(const std::span<const std::size_t> chosen, const std::vector<formats::ConsistFreight>& loads) {
    return each(loads.empty() ? tr("Take the loads off") : tr("The same loads"), chosen, [&](formats::ConsistDocument& document, const std::size_t i) {
        const auto has = document.settings(i).freight.size();
        const auto kept = (std::min)(has, loads.size());
        for (std::size_t k = has; k-- > kept;) document.remove_freight(i, k);
        for (std::size_t k = 0; k < kept; ++k) document.set_freight(i, k, loads[k]);
        for (std::size_t k = kept; k < loads.size(); ++k) document.add_freight(i, loads[k]);
    });
}

const ConsistCargo& ConsistModel::cargo() {
    refresh(); // the game's files as they are now
    return cargo_read();
}

const ConsistCargo& ConsistModel::cargo_read() {
    if (!cargo_) cargo_ = vfs_ ? load_consist_cargo(*vfs_) : ConsistCargo{};
    return *cargo_;
}

const std::vector<double>& ConsistModel::loads() {
    refresh();
    return loads_;
}

void ConsistModel::refresh() {
    const auto generation = vfs_ ? vfs_->generation() : 0;
    const auto data_revision = car_data_ ? car_data_->revision() : 0;
    if (refreshed_ == revision_ && cache_generation_ == generation && car_data_revision_ == data_revision) return;
    car_data_revision_ = data_revision;
    if (cache_generation_ != generation) {
        cache_.clear();
        cargo_.reset();
        cache_generation_ = generation;
    }
    const auto* settings = car_data_ ? &car_data_->train_settings() : nullptr;
    if (car_data_ && train_settings_revision_ != car_data_->train_settings_revision()) {
        cache_.clear(); // checked with others
        train_settings_revision_ = car_data_->train_settings_revision();
    }
    refreshed_ = revision_;
    infos_.clear();
    for (const auto& car : cars()) {
        if (!vfs_) break; // nothing to read them from: the files are not checked
        if (car.name.empty()) {
            infos_.emplace_back();
            continue;
        }
        const auto key = core::fold_case(car.folder + "/" + car.name + (car.engine ? ".eng" : ".wag"));
        // With the open project's data, where it has any of the car.
        if (const StockItem item{.folder = car.folder, .name = car.name, .engine = car.engine}; car_data_ && car_data_->keeps(item)) {
            infos_.push_back(car_info(*vfs_, car.folder, car_data_->car(item), settings));
            continue;
        }
        auto it = cache_.find(key);
        if (it == cache_.end()) it = cache_.emplace(key, car_info(*vfs_, car.folder, car.name, car.engine, settings)).first;
        infos_.push_back(it->second);
    }
    issues_ = open() ? check_consist(cars(), infos_) : std::vector<ConsistIssue>{};
    for (std::size_t i = 0; i < infos_.size() && open(); ++i)
        for (const auto& text : infos_[i].data_issues)
            issues_.push_back({.kind = ConsistIssueKind::data, .warning = true, .car = i, .name = car_label(cars()[i]), .detail = text});
    // The loads: their mass, and those the game would not do as they say.
    loads_.assign(cars().size(), 0.0);
    for (std::size_t i = 0; i < cars().size() && vfs_; ++i) {
        const auto& car = cars()[i];
        for (const auto& freight : document_.settings(i).freight) {
            const auto load = consist_load(cargo_read(), car, infos_[i], freight);
            if (!freight.remove) loads_[i] += load.mass;
            if (freight.remove) continue;
            if (!load.why.empty()) {
                issues_.push_back({.kind = ConsistIssueKind::load_refused, .warning = true, .car = i, .name = car_label(car),
                                   .detail = load_text(cargo_read(), freight) + " (" + load.why + ")"});
            }
            if (!freight.shape.empty() && !load_shape_path(*vfs_, car.folder, freight.shape))
                issues_.push_back({.kind = ConsistIssueKind::load_model, .warning = true, .car = i, .name = car_label(car), .detail = freight.shape});
        }
    }
}

const std::vector<ConsistCarInfo>& ConsistModel::infos() {
    refresh();
    return infos_;
}

ConsistTotals ConsistModel::totals() {
    refresh();
    return consist_totals(cars(), infos_, loads_);
}

const std::vector<ConsistIssue>& ConsistModel::issues() {
    refresh();
    return issues_;
}

} // namespace openrts::editor
