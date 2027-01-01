// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/trainplugin/legacy_driver.hpp>

#include <openrts/core/installation.hpp>
#include <openrts/ui/text.hpp>

#include <filesystem>
#include <iostream>
#include <system_error>
#include <utility>

namespace openrts::trainplugin {

namespace {

// The folder holding rts1.exe (bass.dll and CC3260MT.DLL, which some DLLs
// import, live there; the DLL host adds it to the DLL search path). Looked
// for by the content root: the root itself, its RTS subfolder, any folder
// right under it with rts1.exe; else one of them with bass.dll; else
// openRTS's own folder with bass.dll beside it. Testers 2026-12-07: the
// ЧМЭ3's chme3.dll (it imports bass.dll) failed with LoadLibrary error 126
// where rts1.exe lay in neither the root nor RTS. Said in the log either
// way.
std::filesystem::path rts_program_folder(const core::Vfs& vfs, const std::vector<LegacyCarRef>& cars) {
    std::filesystem::path root;
    for (const auto& car : cars) {
        if (!car.definition) continue;
        const auto path = formats::wagon_path(car.folder, car.definition->name, car.definition->engine.has_value());
        const auto real = vfs.real_path(path, std::filesystem::temp_directory_path() / "openrts");
        if (!real) continue;
        // <root>/TRAINS/TRAINSET/<folder>/<file>
        root = real->parent_path().parent_path().parent_path().parent_path();
        break;
    }
    if (root.empty()) return {};
    std::error_code ec;
    std::vector<std::filesystem::path> candidates{root, root / "RTS"};
    for (std::filesystem::directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
        if (it->is_directory(ec) && it->path() != root / "RTS") candidates.push_back(it->path());
    }
    std::filesystem::path found;
    for (const auto& candidate : candidates)
        if (found.empty() && std::filesystem::exists(candidate / "rts1.exe", ec)) found = candidate;
    for (const auto& candidate : candidates)
        if (found.empty() && std::filesystem::exists(candidate / "bass.dll", ec)) found = candidate;
    if (found.empty()) {
        const auto own = core::program_directory();
        if (!own.empty() && std::filesystem::exists(own / "bass.dll", ec)) found = own;
    }
    static std::filesystem::path said;
    if (found != said || said.empty()) {
        said = found.empty() ? root : found;
        if (found.empty())
            std::cout << ui::trf("locomotive DLLs: no rts1.exe or bass.dll by %s: a DLL that needs bass.dll will not load (put bass.dll beside openRTS)",
                                 utf16_to_utf8(root.u16string()).c_str())
                      << std::endl;
        else
            std::cout << ui::trf("locomotive DLLs: RTS's program folder (bass.dll and the like) %s", utf16_to_utf8(found.u16string()).c_str()) << std::endl;
    }
    return found.empty() ? root : found;
}

std::vector<LegacyCar> legacy_cars(const std::vector<LegacyCarRef>& cars) {
    std::vector<LegacyCar> legacy;
    for (const auto& c : cars) {
        LegacyCar l;
        l.definition = c.definition;
        l.uid = c.uid;
        l.key = c.key;
        if (c.definition) l.file = formats::wagon_path(c.folder, c.definition->name, c.definition->engine.has_value());
        legacy.push_back(std::move(l));
    }
    return legacy;
}

} // namespace

std::unique_ptr<LegacyDriver> LegacyDriver::attach(const core::Vfs& vfs, const std::vector<LegacyCarRef>& cars,
                                                   simulation::Train& train, std::string& status, const int start_state,
                                                   const core::VirtualPath* route, const bool fresh) {
    status.clear();
    bool any = false;
    for (const auto& c : cars)
        if (c.definition && c.definition->engine && !c.definition->engine->library_module.empty()) any = true;
    if (!any) return nullptr;
    std::string error;
    auto consist = LegacyConsist::create(vfs, std::filesystem::temp_directory_path() / "openrts", legacy_cars(cars),
                                         rts_program_folder(vfs, cars), &error, {}, route);
    if (!consist) {
        status = error;
        return nullptr;
    }
    std::size_t player = SIZE_MAX;
    for (std::size_t i = 0; i < cars.size(); ++i) {
        if (!consist->has_dll(i)) continue;
        train.set_module(i, consist->controller(i));
        if (player == SIZE_MAX) player = i;
    }
    // A train just made takes its air from Init, as in RTS.
    const bool entered = fresh ? enter_new_train(*consist, player, train, true, start_state)
                               : consist->enter(player, train, true, start_state);
    if (!entered) {
        status = "enter: " + consist->error() + "\n" + consist->take_messages();
        return nullptr;
    }
    for (const auto& m : consist->modules()) {
        if (m.status < 0) status += "refused: " + utf16_to_utf8(m.path) + "\n";
    }
    std::unique_ptr<LegacyDriver> driver(new LegacyDriver());
    driver->consist_ = std::move(consist);
    driver->say(driver->consist_->take_messages());
    return driver;
}

bool LegacyDriver::reconsist(const core::Vfs& vfs, const std::vector<std::vector<LegacyCarRef>>& trains,
                             const std::vector<simulation::Train*>& sims) {
    if (trains.empty() || sims.size() != trains.size() || !sims[0]) return false;
    std::vector<std::vector<LegacyCar>> legacy;
    for (const auto& cars : trains) legacy.push_back(legacy_cars(cars));
    std::vector<const simulation::Train*> views(sims.begin(), sims.end());
    const bool ok = consist_->reconsist(vfs, std::move(legacy), views);
    say(consist_->take_messages());
    if (!ok) return false;
    auto& train = *sims[0];
    for (std::size_t i = 0; i < trains[0].size(); ++i)
        if (consist_->has_dll(i)) train.set_module(i, consist_->controller(i));
    return true;
}

bool LegacyDriver::enter(const std::size_t car, const simulation::Train& train, const int state) {
    if (!consist_->has_dll(car) || car == consist_->player()) return false;
    const bool ok = consist_->enter(car, train, state < 0, state);
    say(consist_->take_messages());
    return ok;
}

bool LegacyDriver::step(const std::vector<const simulation::Train*>& trains, std::vector<Triggers>& posted) {
    posted.assign(trains.size(), {});
    const bool stepped = consist_->step(simulation::train_step, trains, world_);
    world_.display_events.clear(); // given once
    if (!stepped) {
        say(consist_->take_messages());
        return false;
    }
    for (std::size_t t = 0; t < trains.size(); ++t) {
        if (!trains[t]) continue;
        auto& p = posted[t];
        const auto n = trains[t]->cars().size();
        p.exterior.resize(n);
        p.cab.resize(n);
        p.aux.resize(n);
        for (std::size_t i = 0; i < n; ++i) {
            const auto* out = consist_->output(t, i);
            if (!out) continue;
            for (const auto code : out->sound_ext) p.exterior[i].push_back(code);
            for (const auto code : out->sound_cab) p.cab[i].push_back(code);
            if (p.aux[i].size() < out->aux_sound.size()) p.aux[i].resize(out->aux_sound.size());
            for (std::size_t k = 0; k < out->aux_sound.size(); ++k)
                for (const auto code : out->aux_sound[k].triggers) p.aux[i][k].push_back(code);
            for (const auto& m : out->messages) {
                if (!m.text.empty()) say(utf16_to_utf8(m.text));
                // GM_SMS_POST id: that trigger in the sound of every car of the
                // train (RTS 0x424488 -> 0x46AF1C), e.g. the ED9M's door
                // sounds (105 opening, 106 closing).
                constexpr std::uint16_t gm_sms_post = 5;
                if (m.action == gm_sms_post && m.id != 0)
                    for (auto& each : p.exterior) each.push_back(m.id);
            }
        }
    }
    say(consist_->take_messages());
    return true;
}

std::vector<std::string> LegacyDriver::take_log() {
    // What the host said since (a switch worked, a drag): after the rest.
    if (consist_) say(consist_->take_messages());
    return std::exchange(log_, {});
}

void LegacyDriver::say(std::string text) {
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) text.pop_back();
    if (!text.empty()) log_.push_back(std::move(text));
}

const std::array<float, 8>* LegacyDriver::sound_variables(const std::size_t train, const std::size_t car) const {
    const auto* out = consist_->output(train, car);
    return out && out->has_engine ? &out->sms_ext : nullptr;
}

const std::array<float, 8>* LegacyDriver::cab_sound_variables(const std::size_t car) const {
    const auto* out = consist_->output(car);
    return out && out->has_engine ? &out->sms_cab : nullptr;
}

const std::array<float, 8>* LegacyDriver::aux_sound_variables(const std::size_t train, const std::size_t car, const std::size_t library) const {
    const auto* out = consist_->output(train, car);
    return out && library < out->aux_sound.size() ? &out->aux_sound[library].vars : nullptr;
}

} // namespace openrts::trainplugin
