// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// A train's cars made ready before the train is built (train_spawn.hpp).

#include <openrts/mods/train_spawn.hpp>

#include <algorithm>
#include <optional>
#include <utility>

#include <openrts/core/json5.hpp>
#include <openrts/ui/text.hpp>

namespace openrts::mods {

using ui::tr;
using ui::trf;

std::string car_data_refusal(const simulation::CarDataResult& result, const std::string_view path) {
    const std::string name(path);
    switch (result.error) {
    case simulation::CarDataError::none: return {};
    case simulation::CarDataError::path: return trf("a car's data has no field %s (%s)", name.c_str(), result.detail.c_str());
    case simulation::CarDataError::engine: return trf("a car's data: %s is a locomotive's, and the car is not one", name.c_str());
    case simulation::CarDataError::internal: return trf("a car's data: %s is the engine's own, not for mods", name.c_str());
    case simulation::CarDataError::spawn: return trf("a car's data: %s is set only as the car is made, not on a car there is", name.c_str());
    case simulation::CarDataError::whole: return trf("a car's data: %s is a list or a structure: set its values one by one", name.c_str());
    case simulation::CarDataError::value: return trf("a car's data: %s: the value does not fit (%s)", name.c_str(), result.detail.c_str());
    case simulation::CarDataError::finite: return trf("a car's data: %s: a finite number expected", name.c_str());
    case simulation::CarDataError::below: return trf("a car's data: %s: %g or more expected, %g given", name.c_str(), result.limit, result.given);
    case simulation::CarDataError::above: return trf("a car's data: %s: %g or less expected, %g given", name.c_str(), result.limit, result.given);
    }
    return {};
}

namespace {

// The draft the mods are shown: straight into the store, the car being made.
struct Draft final : TrainDraft {
    simulation::CarDataStore& store;
    const SpawnTrain& train;
    std::vector<std::uint64_t>& touched;
    bool changed = false;

    Draft(simulation::CarDataStore& s, const SpawnTrain& t, std::vector<std::uint64_t>& out) : store(s), train(t), touched(out) {}

    [[nodiscard]] const formats::WagonDefinition* now(const std::size_t car) const {
        if (car >= train.cars.size()) return nullptr;
        const auto* own = store.definition(train.cars[car].number);
        return own ? own : train.cars[car].file;
    }
    std::optional<core::json5::Value> car_data(const std::size_t car, const std::string_view path, std::string& error) const override {
        const auto* definition = now(car);
        if (!definition) return std::nullopt;
        simulation::CarDataResult result;
        auto value = simulation::CarDataStore::get(*definition, path, result);
        if (!value) error = car_data_refusal(result, path);
        return value;
    }
    bool set_car_data(const std::size_t car, const std::string_view path, const core::json5::Value& value, const std::string& mod,
                      std::string& error) override {
        const auto* definition = now(car);
        if (!definition) {
            error = tr("no cars");
            return false;
        }
        const auto result = store.set(train.cars[car].number, *definition, path, value, mod, true);
        if (!result.ok()) {
            error = car_data_refusal(result, path);
            return false;
        }
        touched.push_back(train.cars[car].number);
        changed = true;
        return true;
    }
    bool reset_car_data(const std::size_t car, const std::string_view path) override {
        if (car >= train.cars.size() || !store.reset(train.cars[car].number, path)) return false;
        touched.push_back(train.cars[car].number);
        changed = true;
        return true;
    }
};

} // namespace

SpawnOutcome spawn_train(simulation::CarDataStore& store, const SpawnTrain& train, const SpawnAsk& ask, const SpawnBuild& build) {
    SpawnOutcome out;
    const auto forget = [&] {
        for (const auto& car : train.cars) {
            if (!store.definition(car.number)) continue;
            store.forget(car.number);
            out.touched.push_back(car.number);
        }
    };
    // (1) A car made is its file's, then what its placement kept for it:
    // set as the car is made, so its Spawn fields too.
    const auto as_placed = [&](const bool tell) {
        forget();
        for (const auto& car : train.cars) {
            if (!car.file || car.kept.empty()) continue;
            const auto kept = core::json5::parse(car.kept);
            if (!kept.value) {
                if (tell) out.notes.push_back(trf("%s: its kept data: %s", car.file->name.c_str(), kept.error.c_str()));
                continue;
            }
            std::vector<std::pair<std::string, simulation::CarDataResult>> issues;
            store.restore(car.number, *car.file, *kept.value, &issues, nullptr, true);
            if (tell) {
                for (const auto& [path, why] : issues)
                    out.notes.push_back(trf("%s: its kept data: %s", car.file->name.c_str(), car_data_refusal(why, path).c_str()));
            }
            if (store.definition(car.number)) out.touched.push_back(car.number);
        }
    };
    const auto cars_now = [&] {
        std::vector<const formats::WagonDefinition*> cars;
        cars.reserve(train.cars.size());
        for (const auto& car : train.cars) {
            const auto* own = store.definition(car.number);
            cars.push_back(own ? own : car.file);
        }
        return cars;
    };
    const auto finish = [&] {
        std::sort(out.touched.begin(), out.touched.end());
        out.touched.erase(std::unique(out.touched.begin(), out.touched.end()), out.touched.end());
    };
    as_placed(true);
    // (2) The mods' say.
    if (ask) {
        Draft draft(store, train, out.touched);
        draft.number = train.number;
        draft.name = train.name;
        draft.kind = train.kind;
        for (const auto& car : train.cars) draft.cars.push_back({.id = car.number, .file = car.name, .flipped = car.flipped});
        ask(draft);
        out.changed = draft.changed;
    }
    // (3) The train built from what stands now.
    if (build(cars_now(), out.error)) {
        out.built = true;
        finish();
        return out;
    }
    // (4) Not built as the mods changed it: without their changes.
    if (out.changed) {
        out.refused = std::exchange(out.error, {});
        out.without_mods = true;
        as_placed(false);
        if (build(cars_now(), out.error)) {
            out.built = true;
            finish();
            return out;
        }
    }
    // (5) Its cars never were: nothing is kept for them.
    forget();
    finish();
    return out;
}

} // namespace openrts::mods
